"""Translate the arithmetic subset used by charges.blood into integer terms."""

import ast
from functools import reduce
import re

FIELDS = ("calldata signature sierra event_keys event_data modified_contracts "
          "storage_updates allocated vm.steps vm.holes vm.range vm.hashes "
          "vm.ec vm.bitwise vm.permutations vm.keccak").split()
U64 = 1 << 64


def symbol(field):
    return field.replace(".", "_")


def body(source, name):
    _, fn = re.split(r"^(?:priv|pub) fn " + re.escape(name) + r"\(", source, flags=re.MULTILINE)
    return fn.split(" {\n", 1)[1].split("\n}", 1)[0].strip()


def guard(source):
    m = re.fullmatch(r"let sizes = ([\w.\s|]+)\s+if sizes >> (\d+) != 0 \{ fail \.Limit \}\n(.*)",
                     source, re.DOTALL)
    if not m:
        raise ValueError("unexpected price_signed guard")
    names = {"u." + field: symbol(field) for field in FIELDS}
    operands = [names[ident.strip()] for ident in m[1].split("|")]
    merged = reduce(lambda x, y: f"(bvor {x} {y})", operands)
    validation = f"(= (bvlshr {merged} (_ bv{int(m[2])} 64)) (_ bv0 64))"
    bounded = " ".join(f"(bvule {name} #x00000000ffffffff)" for name in names.values())
    decls = "\n".join(f"(declare-const {name} (_ BitVec 64))" for name in names.values())
    return m[3], ("usage-guard", decls, [
        ("guard accepts exactly u32 counts", "true", f"(= {validation} (and {bounded}))")])


class Arithmetic:
    """Each assignment becomes fresh SSA. Reject unsupported syntax."""

    def __init__(self, os_source, deploy):
        self.os_source = os_source
        self.deploy = deploy
        self.definitions = []
        self.operations = []

    def bind(self, term):
        name = f"v{len(self.definitions)}"
        self.definitions.append(f"(define-fun {name} () Int {term})")
        return name

    def op(self, op, lhs, rhs):
        term = self.bind(f"({op} {lhs} {rhs})")
        self.operations.append(f"(<= 0 {term} {U64 - 1})")
        return term

    def expression(self, expr, env):
        def walk(n):
            if isinstance(n, ast.Constant) and type(n.value) is int and 0 <= n.value < U64:
                return str(n.value)
            if isinstance(n, (ast.Name, ast.Attribute)):
                return env[ast.unparse(n)]
            if isinstance(n, ast.BinOp):
                op = {ast.Add: "+", ast.Sub: "-", ast.Mult: "*", ast.Mod: "mod", ast.Div: "div"}[type(n.op)]
                if op in ("div", "mod") and not (isinstance(n.right, ast.Constant) and n.right.value > 0):
                    raise ValueError("expected positive constant divisor")
                return self.op(op, walk(n.left), walk(n.right))
            if isinstance(n, ast.Call) and not n.keywords:
                fn = ast.unparse(n.func)
                if fn == "std.num.max":
                    a, b = map(walk, n.args)
                    return self.bind(f"(ite (> {a} {b}) {a} {b})")
                if fn == "charge_os" and [ast.unparse(a) for a in n.args] == [
                        "u.deploy", "u.calldata", "words", "u.vm"]:
                    args = {k[2:]: v for k, v in env.items() if k.startswith("u.vm.")}
                    args.update(calldata=env["u.calldata"], words=env["words"])
                    return self.block(self.os_source, args, False)
            raise ValueError("unsupported expression " + ast.unparse(n))

        conditional = re.fullmatch(r"if deploy \{ (.+) \} else \{ (.+) \}", expr)
        if conditional:
            expr = conditional[1 if self.deploy else 2]
        return walk(ast.parse(expr, mode="eval").body)

    def block(self, source, env, price):
        *statements, result = [line.strip() for line in source.splitlines() if line.strip()]
        for line in statements:
            if line == "if u.deploy { words += 1 }":
                if self.deploy:
                    env["words"] = self.op("+", env["words"], 1)
                continue
            cond = re.fullmatch(r"if (\w+) > units \{ units = \1 \}", line)
            if cond:
                env["units"] = self.expression(f"std.num.max(units, {cond[1]})", env)
                continue
            match = re.fullmatch(r"(let )?(\w+) (\+?=) (.+)", line)
            if not match:
                raise ValueError("unsupported statement " + line)
            let, name, op, expr = match.groups()
            if bool(let) == (name in env):
                raise ValueError("invalid binding " + line)
            term = self.expression(expr, env)
            env[name] = term if op == "=" else self.op("+", env[name], term)
        if not price:
            return self.expression(result, env)
        if not result.startswith("ChargeBill { ") or not result.endswith(" }"):
            raise ValueError("unexpected bill " + result)
        fields = {}
        for entry in result[13:-2].split(", "):
            key, _, expr = entry.partition(": ")
            fields[key] = self.expression(expr or key, env)
        return fields


def specification(schedule, deploy, window=False):
    # Read the numeric constants from blockifier/schedules.h. The equations
    # below follow overhead, vm_charge and bf_fee_gas_at in blockifier/fee.c.
    rows = schedule.split("tx_0_14_4[] = {")[1].split("};")[0]
    kind = "DeployAccount" if deploy else "InvokeFunction"
    row = next(line for line in rows.splitlines() if kind in line)
    steps, checks, ped, pose, sc, pc, qc, denom = map(int, re.findall(r"\d+", row))
    suffix = schedule.split('{"0.14.4", sys_0_14_4, tx_0_14_4, ')[1]
    params = list(map(int, re.findall(r"\d+", suffix.split("{128,")[0])))
    scale, *rates = params[:14]
    kzg, kzg_range, _, alloc_data, alloc_l2, archival, _, _, key_weight = params[14:]
    classes = "(- changes base)" if window else str(int(deploy))
    arena = "(* 10 arenas)" if window else "0"
    gas = "core"
    if window:
        for kind, idx in [("ranges96", 3), ("add_mods", 11), ("mul_mods", 12)]:
            gas = f"(maximum {gas} (ceilRatio (* {kind} {rates[idx]}) 100))"
    return f"""
(define-fun ceilRatio ((n Int) (d Int)) Int (div (+ n (- d 1)) d))
(define-fun maximum ((a Int) (b Int)) Int (ite (> a b) a b))
(define-fun nwords () Int (+ {classes} (* 2 modified_contracts) (* 2 storage_updates)))
(define-fun totalSteps () Int
  (+ vm_steps vm_holes {arena} {steps} (ceilRatio (* calldata {sc}) {denom})
     (* nwords {kzg}) (* 55 (div nwords 10)) (* 18 (div (mod nwords 10) 2))
     (* 3 (mod nwords 2)) 21))
(define-fun ranges () Int (+ vm_range {checks} (* {kzg_range} nwords)))
(define-fun pedersen () Int (+ vm_hashes {ped} (ceilRatio (* calldata {pc}) {denom})))
(define-fun poseidon () Int (+ vm_permutations {pose} (ceilRatio (* calldata {qc}) {denom}) (div nwords 2) 1))
(define-fun core () Int
  (maximum (ceilRatio totalSteps {scale})
  (maximum (ceilRatio (* ranges {rates[2]}) 100)
  (maximum (ceilRatio (* pedersen {rates[5]}) 100)
  (maximum (ceilRatio (* poseidon {rates[6]}) 100)
  (maximum (ceilRatio (* vm_bitwise {rates[4]}) 100) (maximum
    (ceilRatio (* vm_ec {rates[7]}) 100) (ceilRatio (* vm_keccak {rates[8]}) 100))))))))
(define-fun gas () Int {gas})
(define-fun l1 () Int {"(+ (* 1124 (+ (* 3 messages) payload)) (* 22012 messages) (* 256 payload))" if window else "0"})
(define-fun da () Int (* 32 nwords))
(define-fun data () Int (+ da (* {alloc_data} allocated)))
(define-fun l2 () Int
  (+ (* gas {scale * 100}) sierra (* {alloc_l2} allocated)
     (* {archival} (+ calldata signature)) (* {archival} (+ event_data (* {key_weight} event_keys)))))
(define-fun fee () Int (+ l2 data))
"""


def proofs(directory):
    source = re.sub(r"//[^\n]*", "", (directory / "charges.blood").read_text())
    source = re.sub(r"(?<=\d)u64\b", "", source)
    schedule = (directory.parent / "blockifier" / "schedules.h").read_text()
    price, sizes = guard(body(source, "price_signed"))
    yield sizes
    for deploy in (False, True):
        math = Arithmetic(body(source, "charge_os"), deploy)
        env = {"u." + k: symbol(k) for k in FIELDS}
        args = list(env.values())
        fields = math.block(price, env, True)
        if set(fields) != {"l1", "l2", "da", "data", "fee"}:
            raise ValueError("unexpected ChargeBill fields")
        available = "\n".join(f"(declare-const {k} Int) (assert (<= 0 {k} 4294967295))" for k in args)
        definitions = available + "\n" + "\n".join(math.definitions) + specification(schedule, deploy)
        cases = [("all u64 intermediates", "true", "(and " + " ".join(math.operations) + ")")]
        cases += [(k, "true", f"(= {k} {actual})") for k, actual in fields.items()]
        yield ("deploy" if deploy else "invoke"), definitions, cases
    yield window_quote(directory, body(source, "charge_os"), schedule)


def window_quote(directory, os_source, schedule):
    # The loop inputs here are aggregate counts. The log traversal that
    # produces them, and the resource tracking inside each VM, are separate.
    source = re.sub(r"//[^\n]*", "", (directory / "settlement.blood").read_text())
    price = body(source, "window_price").split("let words = ", 1)[1]
    match = re.fullmatch(
        r"([^\n]+)\s+let meter = s.run.meter\s+meter.steps \+= ([^\n]+)\s+"
        r"let vm = charge_os\(false, tx.data.len\(\), words, meter\)\s+"
        r"for count in \[([\w., ]+)\] \{\s+vm = ([^\n]+)\s+\}\s+"
        r"let archived = ([^\n]+)\s+for ev in h.events \{ archived \+= ([^}]+) \}\s+"
        r"let l2 = ([^\n]+)\s+let data = ([^\n]+)\s+"
        r"let payload = 0u64\s+for packet in s.messages \{ payload \+= packet.payload.len\(\) \}\s+"
        r"let l1 = ([^\n]+)\s+"
        r"if l1 > tx.limits\[0\] \|\| data > tx.limits\[2\] \|\| l2 > tx.limits\[1\] \{ fail .Transaction \}\s+"
        r"let a = mulf\(felt\(l2\), felt\(tx.prices\[1\] \+ tx.tip\)\)\s+"
        r"let b = mulf\(felt\(data\), felt\(tx.prices\[2\]\)\)\s+"
        r"let c = mulf\(felt\(l1\), felt\(tx.prices\[0\]\)\)\s+"
        r"ChargeBill \{ l1, l2, data, da: ([^,]+), fee: narrow\(addf\(addf\(a, b\), c\)\)\? \}", price)
    if not match:
        raise ValueError("review window_price arithmetic")
    words, arena, counts, heavier, header, event, cost, data, l1, da = match.groups()
    inputs = [symbol(k) for k in FIELDS] + [
        "arenas", "ranges96", "add_mods", "mul_mods", "changes", "base", "more_keys", "more_data", "payload", "messages"]
    limits = {k: 2**40 - 1 for k in inputs}
    limits["calldata"] = limits["signature"] = 4096
    available = "\n".join(f"(declare-const {k} Int) (assert (<= 0 {k} {v}))" for k, v in limits.items())
    available += "\n(assert (<= base changes))\n"
    math = Arithmetic(os_source, False)
    env = {k: k for k in inputs}
    env.update({"s." + k: k for k in ("arenas", "sierra", "ranges96", "add_mods", "mul_mods", "base")})
    env["writes"] = "storage_updates"
    env["words"] = math.expression(words.replace("contracts.len()", "modified_contracts")
                                   .replace("s.changes.len()", "changes"), env)
    vm = {k: symbol(k) for k in FIELDS if k.startswith("vm.")}
    vm.update(calldata="calldata", words=env["words"])
    vm["vm.steps"] = math.op("+", "vm_steps", math.expression(arena, env))
    env["vm"] = math.block(os_source, vm, False)
    for name in counts.split(", "):
        env["count"] = env[name]
        env["vm"] = math.expression(heavier, env)
    prefix = math.expression(header.replace("tx.signatures.len()", "signature")
                             .replace("tx.data.len()", "calldata"), env)
    env.update({"ev.nd": "event_data", "ev.nk": "event_keys"})
    env["archived"] = math.op("+", prefix, math.expression(event, env))
    env.update({"ev.nd": "more_data", "ev.nk": "more_keys"})
    enlarged = math.op("+", env["archived"], math.expression(event, env))
    fold = f"(= {enlarged} (+ calldata signature event_data more_data (* 2 (+ event_keys more_keys))))"
    fields = {"l1": math.expression(l1.replace("s.messages.len()", "messages"), env),
              "l2": math.expression(cost, env), "data": math.expression(data, env),
              "da": math.expression(da, env)}
    definitions = available + "\n".join(math.definitions) + specification(schedule, False, True)
    cases = [("all u64 intermediates", "true", "(and " + " ".join(math.operations) + ")"),
             ("event fold base", "true", f"(= {prefix} (+ calldata signature))"),
             ("event fold step", "true", fold)]
    cases.extend((name, "true", f"(= {name} {actual})") for name, actual in fields.items())
    return "window-price", definitions, cases
