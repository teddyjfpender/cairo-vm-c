"""Check Sierra debits and VM resource increments at the window syscall boundary."""

import re

from fees import U64
from journal import exact, expect, shape


def amounts(branch):
    # Extract only affine expressions in calldata length.
    pattern = r"(\d+)(?: \+ (?:(\d+) \* )?args\.len\(\))?(?=;| \}| if steps| s\.run\.|$)"
    result = []
    for target in ("meter.steps", "meter.range", "meter.hashes", "debit_amount"):
        assignment = " = " if target == "debit_amount" else " += "
        if target not in branch:
            result.append((0, 0))
            continue
        m = re.search(re.escape(target + assignment) + pattern, branch)
        if not m or branch.count(target) != 1:
            raise ValueError("unsupported syscall charge for " + target)
        result.append((int(m[1]), int(m[2] or 1) if "args.len" in m[0] else 0))
    return result


def compile_rows(source, system):
    fn = shape(source, "window_syscall")
    basic = shape(system, "syscall")
    storage = fn.split('short_string("StorageWrite")', 1)[1].split("syscall(mut", 1)[0]
    m = re.search(r'short_string\("StorageRead"\)\) \{ (\d+) \} else \{ (\d+) \} '
                  r's\.run\.meter\.range \+= (\d+)', storage)
    payment = basic.split('short_string("StorageWrite")', 1)[1].split('short_string("EmitEvent")', 1)[0]
    debits = re.findall(r"debit\(gas, (\d+)\)", payment)
    for i, name in enumerate(("StorageRead", "StorageWrite")):
        yield name, [(int(m[i + 1]), 0), (int(m[3]), 0), (0, 0), (int(debits[i]), 0)]
    for name in ("EmitEvent", "GetExecutionInfo", "GetBlockHash", "GetClassHashAt"):
        branch = fn.split(f'short_string("{name}")', 1)[1].split(" return }", 1)[0]
        values = amounts(branch)
        if name == "EmitEvent":
            branch = basic.split('short_string("EmitEvent")', 1)[1].split('short_string("CallContract")', 1)[0]
        debit = re.search(r"debit\(gas, (\d+)\)", branch)
        if debit:
            values[3] = (int(debit[1]), 0)
        elif not re.search(r"respond\(.*?, gas, false,", branch):
            raise ValueError(f"missing debit for {name}")
        yield name, values
    send = fn.split('short_string("SendMessageToL1")', 1)[1].split("respond(mut", 1)[0]
    yield "SendMessageToL1", amounts(send)
    base = re.search(r"let debit_amount = (\d+)u64", fn)
    deploy, rest = fn.split("if deploy {", 1)[1].split("} else if library {", 1)
    library, normal = rest.split("} else {", 1)
    yield "Deploy", amounts(deploy)
    yield "LibraryCall", amounts(library)
    values = amounts(normal.split("let call =", 1)[0])
    values[3] = (int(base[1]), 0)
    yield "CallContract", values


def charges(directory, calls):
    system = (directory / "system.blood").read_text()
    exact(system, "debit", "if gas < amount { fail .Limit } gas - amount")
    expect(calls, "window_syscall", "if gas > f.call.gas { fail .Assertion }",
           "gas: debit(gas, debit_amount)?", "let result = window_call(", "7, result.gas, false,",
           "6, result.gas, result.failed,")
    expect(calls, "run_frame", "let outcome = finish_call(", "if steps {", "outcome.gas = call.gas")
    expect((directory / "calls.blood").read_text(), "finish_call", "if gas > f.call.gas || flag > 1")
    expected = (directory.parent / "blockifier/schedules.h").read_text()
    schedule = expected.split("sys_0_14_4[] = {")[1].split("};")[0]
    schedule_rows = {}
    for row in schedule.strip().splitlines():
        data, name = row.strip().split(" /* ")
        st, rc, ped, bw, keccak, holes, st_arg, ped_arg, debit, cost, disabled = map(int, re.findall(r"\d+", data))
        if not any((bw, keccak, holes, disabled)):
            schedule_rows[name.split()[0]] = [(st, st_arg), (rc, 0), (ped, ped_arg), (debit, cost)]
    caps = re.search(r"mut args, (\d+)\)\?", shape(calls, "window_syscall"))
    defs = f"""
(declare-const n Int) (assert (<= 0 n {int(caps[1])}))
(declare-const gas Int) (assert (<= 0 gas {U64 - 1}))
(declare-const child Int)
"""
    cases = []
    for name, values in compile_rows(calls, system):
        goals = []
        for (a, b), (x, y) in zip(values, schedule_rows[name], strict=True):
            actual = f"(+ {a} (* {b} n))"
            goals.append(f"(= {actual} (+ {x} (* {y} n))) (< {actual} {U64})")
        cases.append((name, "true", "(and " + " ".join(goals) + ")"))
        if name in ("CallContract", "LibraryCall", "Deploy"):
            cases.append((name + " gas conservation",
                          f"(and (<= {actual} gas) (<= 0 child (- gas {actual})))",
                          f"(and (<= (+ child {actual}) gas) "
                          f"(= (- gas child) (+ {actual} (- (- gas {actual}) child))) "
                          f"(<= 0 (- gas {actual}) {U64 - 1}))"))
    return "syscalls", defs, cases


def keccak(directory, source):
    """Model successful round charges and the frame-local base separately."""
    fn = shape(source, "window_keccak")
    expect(source, "window_keccak", "mut words, 1048576)?", "let rounds = words.len() / 17",
           "if words.len() % 17 != 0 || gas < cost", "4, gas, true,", "return",
           "for i in 0..rounds", "for j in 0u64..17", "keccak_f(mut state)",
           "4, gas - cost, false", "if steps { if !f.used_keccak", "meter.keccak += rounds",
           "f.used_keccak = true")
    expect(source, "window_syscall", 'if eqf(op, short_string("Keccak"))',
           "window_keccak(mut e.code[i].vm, mut f, gas, steps, mut s.run.meter)?")
    schedule = (directory.parent / "blockifier/schedules.h").read_text()
    table = schedule.split("sys_0_14_4[] = {")[1].split("};")[0]

    def row(name):
        text = next(x for x in table.splitlines() if f"/* {name} */" in x)
        return list(map(int, re.findall(r"\d+", text)))

    base, per = row("Keccak"), row("KeccakRound")
    cost = re.search(r"let cost = rounds \* (\d+)", fn)[1]
    st, rounds, rc, bw = re.findall(r"meter\.(?:steps|range|bitwise) \+= (\d+)", fn)
    defs = f"""
(declare-const n Int) (assert (<= 0 n (div 1048576 17)))
(declare-const seen Bool)
(declare-const gas Int) (assert (<= (* n {cost}) gas {U64 - 1}))
"""
    return "keccak-syscall", defs, [
        ("gas per full block", "true", f"(= (- gas (* n {cost})) (- gas (* n {per[8]})))"),
        ("frame base and steps", "true",
         f"(= (+ (ite seen 0 {st}) (* n {rounds})) (+ (ite seen 0 {base[0]}) (* n {per[0]})))"),
        ("range bitwise and permutation counts", "true",
         f"(and (= (* n {rc}) (* n {per[1]})) (= (* n {bw}) (* n {per[3]})) (= n (* n {per[4]})))"),
    ]


def step_budget(calls, system):
    expect(system, "program_span",
           "if metered { return execute_span(mut vm, shared, first, sentinel, mut h, mut visits, true, budget)? }",
           "execute_span(mut vm, shared, first, sentinel, mut h, mut visits, false, budget)?")
    expect(system, "execute_span", "let remaining = budget", "let before = vm.regs",
           "let plan = if shared.is_empty() { vm.plans[before.pc.off] } else { shared[before.pc.off] }",
           "let n = run_plan(mut vm, shared, plan, fast, remaining)?", "h.steps += n",
           "if metered { if n == 1 { meter_one(vm, mut visits, before.ap, before.fp, plan.decoded)? } "
           "else { meter_group(vm, shared, mut visits, before, n) } }", "remaining -= n",
           "remaining == 0", "first[next.off].to_u64() != sentinel", "budget - remaining")
    fn = shape(calls, "run_frame")
    total = int(re.search(r"let remaining = (\d+) - s.run.host.steps", fn)[1])
    expect(calls, "run_frame", f"if s.run.host.steps >= {total} {{ fail .Limit }}",
           "if steps { if s.charged_steps >= s.step_limit { fail .Limit } "
           "remaining = std.num.min(remaining, s.step_limit - s.charged_steps) }",
           "program_span(mut e.code[index].vm, catalog[index].plans, catalog[index].first, "
           "catalog[index].hints.len(), mut s.run.host, mut visits, steps, remaining)",
           "if steps {", "s.charged_steps += count")
    defs = f"""
(declare-const host Int) (assert (<= 0 host {total-1}))
(declare-const steps Bool)
(declare-const cap Int) (assert (<= 0 cap {U64-1}))
(declare-const billed Int) (assert (<= 0 billed {U64-1}))
(assert (=> steps (< billed cap)))
(define-fun cpu () Int (- {total} host))
(define-fun gas () Int (- cap billed))
(define-fun available () Int (ite (and steps (< gas cpu)) gas cpu))
(declare-const count Int)
(declare-const left Int)
(define-fun spent () Int (- available left))
(define-fun nextLeft () Int (- left count))
"""
    return "step-budget", defs, [
        ("span accounts for every completed group", "(and (<= 1 left available) (<= 1 count left))",
         "(and (<= 0 nextLeft) (< nextLeft left) (= (+ spent count) (- available nextLeft)) "
         "(<= 1 (+ spent count) available))"),
        ("nonempty budget", "true", f"(<= 1 available {U64-1})"),
        ("group makes progress within CPU cap", "(<= 1 count available)",
         f"(and (< host (+ host count)) (<= (+ host count) {total}))"),
        ("group stays within charged step cap", "(and steps (<= 1 count available))",
         "(<= (+ billed count) cap)"),
    ]


def proofs(directory):
    source = re.sub(r"//[^\n]*", "", (directory / "window_calls.blood").read_text())
    yield charges(directory, source)
    yield keccak(directory, source)
    yield step_budget(source, (directory / "system.blood").read_text())
