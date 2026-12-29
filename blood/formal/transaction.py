"""Source-derived compatibility sets, admission arithmetic and payment contracts."""

import re

from fees import U64
from journal import exact, expect, shape


def account_views(directory):
    constants = (directory.parent / "blockifier" / "constants.h").read_text()
    code = (directory / "window_info.blood").read_text()
    limb = r"(0x[\da-fA-F]+)"
    test = re.compile(r"if hash.a == " + limb + r" && eqf\(hash, Felt \{ a: " + limb +
                      ", b: " + limb + ", c: " + limb + ", d: " + limb + r" \}\) \{ return true \} ")
    cases = []

    def packed(limbs):
        return f"(_ bv{sum(int(n, 16) << (64 * i) for i, n in enumerate(limbs))} 256)"

    for name, table in (("version_one", "v1_bound_accounts_cairo1"), ("two_bounds", "data_gas_accounts")):
        rows = constants.split(f"{table}[] = {{")[1].split("};")[0]
        want = []
        for row in rows.strip().splitlines():
            limbs = re.findall(limb + "UL", row)
            if len(limbs) != 4:
                raise ValueError("unexpected class record")
            want.append(f"(= h {packed(limbs)})")
        source = shape(code, name)
        actual = []
        while source != "false":
            match = test.match(source)
            if not match:
                raise ValueError("unsupported class comparison in " + name)
            low, *limbs = match.groups()
            actual.append(f"(and (= ((_ extract 63 0) h) (_ bv{int(low, 16)} 64)) (= h {packed(limbs)}))")
            source = source[match.end():]
        cases.append((name, "true", f"(= (or {' '.join(want)}) (or {' '.join(actual)}))"))
    info = shape(code, "window_info")
    threshold = re.search(r"if tx.tip <= " + limb + r" && version_one\(hash\) \{ felt\(1\) \} else \{ felt\(3\) \}", info)
    cmax = re.search("#define V1_BOUND_MAX_TIP " + limb + "UL", constants)
    actual = int(threshold[1], 16)
    target = int(cmax[1], 16)
    cases.append(("account tip threshold", "true", f"(= (<= tip {actual}) (<= tip {target}))"))
    expect(code, "window_info", "let n: u64 = if two_bounds(hash) { 2 } else { 3 }",
           "let start = 27 + tx.signatures.len() let end = start + 3 * n", "for word in tx.signatures",
           "for i in 0..n { vm.extra[id - 2].cells.push(tags[i]) vm.extra[id - 2].cells.push(felt(tx.limits[i])) "
           "vm.extra[id - 2].cells.push(felt(tx.caps[i]))")
    expect((directory / "modern.blood").read_text(), "read_invocation",
           "let signature = if dynamic { let len = reader_size(mut r, 4096)?")
    cases.append(("signature and resource slices fit", "(and (<= 0 len 4096) (or (= n 2) (= n 3)))",
                  "(and (<= 27 start end 4132) (= (- start 27) len) (= (- end start) (* n 3)))"))
    return "account-views", f"""
(declare-const h (_ BitVec 256))
(declare-const tip Int) (assert (<= 0 tip {U64-1}))
(declare-const len Int)
(declare-const n Int)
(define-fun start () Int (+ 27 len))
(define-fun end () Int (+ start (* 3 n)))
""", cases


def admission(directory):
    code = (directory / "modern.blood").read_text()
    reader = shape(code, "read_invocation")

    def limit(name):
        return int(re.search(re.escape(name) + r" = reader_size\(mut r, (0x[0-9a-f]+)\)\?", reader)[1], 16)

    price, cap, tip, amount = map(limit, ("prices[i]", "caps[i]", "tip", "limits[i]"))
    expect(code, "coverage", "let x = lookup(h, token, payer) let y = lookup(h, token, high)",
           "if (x.d | x.c | y.d | y.c) != 0 || (iszero(y) && less_word(x, amount)) { fail .Transaction }")
    exact((directory / "casm.blood").read_text(), "reader_size",
          "let n = narrow(take_word(mut r)?)? if n > cap { fail .Limit } n")
    expect(code, "read_invocation", "let height = narrow(take_word(mut r)?)?",
           "let nonce = narrow(take_word(mut r)?)?", "let n = reader_size(mut r, 4096)?",
           "let previous = narrow(take_word(mut r)?)?")

    defs = f"""
(declare-const price Int) (assert (<= 0 price {price}))
(declare-const cap Int) (assert (<= 0 cap {cap}))
(declare-const tip Int) (assert (<= 0 tip {tip}))
(declare-const amount Int) (assert (<= 0 amount {amount}))
(declare-const usage Int) (assert (<= 0 usage amount))
(declare-const low Int) (assert (<= 0 low {2**128 - 1}))
(declare-const high Int) (assert (<= 0 high {2**128 - 1}))
(declare-const demand Int) (assert (<= 0 demand {3 * amount * (tip + cap)}))
(define-fun balance () Int (+ (* high {2**128}) low))
(declare-const dataLimit Int) (assert (<= 0 dataLimit {amount}))
(declare-const dataUsed Int) (assert (<= 0 dataUsed dataLimit))
(declare-const dataPrice Int) (assert (<= 0 dataPrice {price}))
(declare-const dataCap Int) (assert (<= 0 dataCap {cap}))
(declare-const l1Limit Int) (assert (<= 0 l1Limit {amount}))
(declare-const l1Used Int) (assert (<= 0 l1Used l1Limit))
(declare-const l1Price Int) (assert (<= 0 l1Price {price}))
(declare-const l1Cap Int) (assert (<= 0 l1Cap {cap}))
(define-fun charge () Int (+ (* l1Used l1Price) (* usage (+ price tip)) (* dataUsed dataPrice)))
(define-fun reserved () Int (+ (* l1Limit l1Cap) (* amount (+ cap tip)) (* dataLimit dataCap)))
"""
    return "admission", defs, [
        ("price plus tip fits u64", "(<= price cap)", f"(< (+ price tip) {U64})"),
        ("cap plus tip fits u64", "true", f"(< (+ cap tip) {U64})"),
        ("each charge is bounded by its reservation", "(<= price cap)",
         "(<= (* usage (+ price tip)) (* amount (+ cap tip)))"),
        ("reservation upper bound per resource", "true",
         f"(<= (* amount (+ cap tip)) {amount * (cap + tip)})"),
        ("three reservations fit the low limb", "true", f"(< demand {2**128})"),
        ("billed L1, L2 and data fit reservation before narrowing",
         "(and (<= price cap) (<= dataPrice dataCap) (<= l1Price l1Cap))",
         f"(<= 0 charge reserved {2**128-1})"),
        ("low-limb comparison has exact u256 semantics", "true",
         "(= (and (= high 0) (< low demand)) (< balance demand))"),
    ]


def settlement(directory):
    # Authenticate the relative order of actions at the signed Invoke
    # boundary. The journal proof discharges the restoration contract.
    code = re.sub(r"//[^\n]*", "", (directory / "blockifier.blood").read_text())
    expect(code, "transact", "let save = mark(h)", "match try apply_tx(", ".Ok(r) => r",
           ".Err(e) => { restore(mut h, save) fail e")
    expect(code, "apply_tx", "if h.nonce != nonce", "if validation.failed", "let save = mark(h)",
           "let outcome = invoke(", "if outcome.failed { restore(mut h, save) reverted = true }",
           "let bill = price_signed(", "if bill.data > 100000 || bill.l2 > 100000000",
           "let paid = invoke(", "if paid.failed { fail .Transaction }", "h.fees += bill.fee", "h.nonce += 1")
    expect(code, "load_block", "count > 10000")
    window = re.sub(r"//[^\n]*", "", (directory / "settlement.blood").read_text())
    exact(window, "window_execute", "admit(mut e, catalog, mut s, tx)?",
          "execute_admitted(mut e, catalog, mut s, tx)?")
    expect(window, "admit",
           "if tx.nonce != s.run.host.nonce || tx.nonce == std.u64.MAX || tx.height < 10 { fail .Transaction }",
           "if tx.prices[i] > tx.caps[i] || tx.prices[i] == 0 { fail .Transaction }",
           "let price = tx.caps[i] + (if i == 1 { tx.tip } else { 0 })",
           "maximum = addf(maximum, mulf(felt(price), felt(tx.limits[i])))",
           "coverage(s.run.host, e.token, payer, maximum)?", "s.run.host.nonce += 1", "if valid.failed")
    expect(window, "execute_admitted", "let saved = mark(s.run.host)", "let result = window_call(", "if result.failed {",
           "restore(mut s.run.host, saved)", "s.changes.truncate(s.base)", "s.messages.truncate(sent)", "s.reverted = true",
           "let bill = window_price(", "coverage(s.run.host, e.token, payer, felt(bill.fee))?",
           "if s.speculative { return bill }", "pay_fee(mut e, catalog, mut s, tx, token_hash, bill)?")
    expect(window, "pay_fee", "let paid = window_call(", "if paid.failed { fail .Transaction }")
    if shape(window, "admit").count("s.run.host.nonce") != 2:
        raise ValueError("unexpected window nonce access")
    expect((directory / "registry.blood").read_text(), "read_window", "for i in 0..count {",
           "previous.push(latest.replace(tx.account, i) ?? i)", "items.push(move tx)")
    expect((directory / "window_cli.blood").read_text(), "start_next",
           "let j = block.previous[i] if j != i { let previous = block.items[j]",
           "if previous.nonce == std.u64.MAX || previous.nonce + 1 != tx.previous { fail .Transaction } }",
           "s.run.host.nonce = tx.previous")
    expect((directory / "window_calls.blood").read_text(), "window_syscall",
           "let saved = mark(s.run.host)", "let previous = s.changes.len()",
           "if result.failed {", "restore(mut s.run.host, saved)", "s.changes.truncate(previous)", "s.messages.truncate(sent)")
    defs = f"""
(define-sort State () (Array Int Int))
(declare-const initial State)
(declare-const validated State)
(declare-const executed State)
(declare-const account Int)
(declare-const sequencer Int)
(declare-const key Int)
(declare-const nonce Int) (assert (<= 0 nonce {U64 - 2}))
(declare-const supplied Int)
(declare-const validationOK Bool)
(declare-const reverted Bool)
(declare-const feeOK Bool)
(declare-const fee Int) (assert (<= 0 fee {U64 - 1}))
(define-fun included () Bool (and (= nonce supplied) validationOK feeOK))
(define-fun beforeFee () State (ite reverted validated executed))
(define-fun debit () State (store beforeFee account (- (select beforeFee account) fee)))
(define-fun paid () State (store debit sequencer (+ (select debit sequencer) fee)))
(define-fun committed () State (ite included paid initial))
(define-fun afterNonce () Int (ite included (+ nonce 1) nonce))
(declare-const n Int) (assert (<= 0 n 9999))
(declare-const total Int) (assert (<= 0 total (* n 100100000)))
"""
    return "settlement", defs, [
        ("rejected transactions have no published effects", "(not included)",
         "(and (= committed initial) (= afterNonce nonce))"),
        ("nonce consumed once even on paid revert", "(and included reverted)",
         f"(and (= afterNonce (+ supplied 1)) (< afterNonce {U64}))"),
        ("success consumes nonce once", "(and included (not reverted))", "(= afterNonce (+ supplied 1))"),
        ("replay rejected", "(distinct nonce supplied)", "(not included)"),
        ("payer charged once", "(and included (distinct account sequencer))",
         "(= (select committed account) (- (select beforeFee account) fee))"),
        ("fee transfer conserves funds", "included",
         "(= (+ (select committed account) (select committed sequencer)) "
         "(+ (select beforeFee account) (select beforeFee sequencer)))"),
        ("self-payment is identity", "(and included (= account sequencer))", "(= committed beforeFee)"),
        ("only validation and payment survive paid revert",
         "(and included reverted (distinct key account) (distinct key sequencer))",
         "(= (select committed key) (select validated key))"),
        ("success keeps other writes",
         "(and included (not reverted) (distinct key account) (distinct key sequencer))",
         "(= (select committed key) (select executed key))"),
        ("signed fixture total fee bound, inductive step", "(<= fee 100100000)",
         f"(and (<= (+ total fee) (* (+ n 1) 100100000)) (< (+ total fee) {U64}))"),
    ]


def proofs(directory):
    yield account_views(directory)
    yield admission(directory)
    yield coverage(directory)
    yield settlement(directory)
    yield widths(directory)
    yield window_budget(directory)


def widths(directory):
    exact((directory / "vm.blood").read_text(), "narrow",
          "if (x.b | x.c | x.d) != 0 { fail .Address } x.a")
    defs = """
(declare-const x (_ BitVec 256))
(define-fun high () (_ BitVec 64)
  (bvor ((_ extract 127 64) x) (bvor ((_ extract 191 128) x) ((_ extract 255 192) x))))
(declare-const prev (_ BitVec 64))
(declare-const current (_ BitVec 64))
(define-fun accepts () Bool
  (and (distinct prev #xffffffffffffffff) (= current (bvadd prev (_ bv1 64)))
       (distinct current #xffffffffffffffff)))
"""
    return "widths", defs, [
        ("narrow accepts exactly u64 values", "true",
         "(= (= high (_ bv0 64)) (bvult x (_ bv18446744073709551616 256)))"),
        ("no silent truncation", "(= high (_ bv0 64))",
         "(= ((_ zero_extend 192) ((_ extract 63 0) x)) x)"),
        ("consecutive sender nonces increase without wrap", "accepts",
         "(and (bvult prev current) (bvult current (bvadd current (_ bv1 64))))"),
        ("cannot replay accepted same-sender transaction", "(= current prev)", "(not accepts)"),
    ]


def window_budget(directory):
    window = re.sub(r"//[^\n]*", "", (directory / "settlement.blood").read_text())
    expect(window, "admit",
           "gas: std.num.min(tx.limits[1], 100000000)", "s.sierra = call.gas - valid.gas")
    expect(window, "execute_admitted", "let spent = validation.steps + 4779 + (tx.data.len() * 11 + 1) / 2",
           "let cap = std.num.min(tx.limits[1] / 100, 10000000)",
           "s.step_limit = if cap > spent { cap - spent } else { 0 }",
           "call.gas = std.num.min(tx.limits[1] - s.sierra, 1110000000)",
           "s.sierra += call.gas - result.gas", "if result.failed {",
           "s.run.meter = validation s.run.meter.steps += s.charged_steps")
    defs = """
(declare-const limit Int) (assert (<= 0 limit 4294967295))
(declare-const calldata Int) (assert (<= 0 calldata 4096))
(declare-const validationSteps Int) (assert (<= 0 validationSteps 1099511627775))
(define-fun minimum ((x Int) (y Int)) Int (ite (< x y) x y))
(define-fun validationGas () Int (minimum limit 100000000))
(declare-const rem1 Int) (assert (<= 0 rem1 validationGas))
(define-fun used () Int (- validationGas rem1))
(define-fun callGas () Int (minimum (- limit used) 1110000000))
(declare-const rem2 Int) (assert (<= 0 rem2 callGas))
(define-fun total () Int (+ used (- callGas rem2)))
(define-fun cap () Int (minimum (div limit 100) 10000000))
(define-fun overhead () Int (+ 4779 (div (+ (* calldata 11) 1) 2)))
(define-fun spent () Int (+ validationSteps overhead))
(define-fun granted () Int (ite (> cap spent) (- cap spent) 0))
(declare-const guest Int) (assert (<= 0 guest granted))
(define-fun revertedSteps () Int (+ validationSteps guest))
"""
    return "gas-budget", defs, [
        ("validation subtraction safe", "true", "(<= 0 used limit)"),
        ("Sierra bill within declared limit including failed execute", "true", "(<= used total limit)"),
        ("step budget saturates", "(<= cap spent)", "(= guest 0)"),
        ("revert accounts for all authorized guest steps", "(< spent cap)",
         "(<= (+ overhead revertedSteps) cap)"),
        ("arithmetic cannot overflow on a saturated cap", "true",
         f"(and (< spent {U64}) (< revertedSteps {U64}))"),
    ]


def coverage(directory):
    exact((directory / "casm.blood").read_text(), "less_word",
          "if x.d != y.d { return x.d < y.d } if x.c != y.c { return x.c < y.c }",
          "if x.b != y.b { return x.b < y.b } x.a < y.a")
    if "pub fn iszero(x: Felt) -> bool { (x.a | x.b | x.c | x.d) == 0 }" not in (
            directory / "field.blood").read_text():
        raise ValueError("review iszero")
    defs = """
(define-sort Felt () (_ BitVec 256))
(define-sort Limb () (_ BitVec 64))
(define-fun a ((x Felt)) Limb ((_ extract 63 0) x))
(define-fun b ((x Felt)) Limb ((_ extract 127 64) x))
(define-fun c ((x Felt)) Limb ((_ extract 191 128) x))
(define-fun d ((x Felt)) Limb ((_ extract 255 192) x))
(define-fun zero () Limb (_ bv0 64))
(define-fun less ((x Felt) (y Felt)) Bool
    (ite (distinct (d x) (d y)) (bvult (d x) (d y))
    (ite (distinct (c x) (c y)) (bvult (c x) (c y))
    (ite (distinct (b x) (b y)) (bvult (b x) (b y)) (bvult (a x) (a y))))))
(define-fun iszero ((x Felt)) Bool (= zero (bvor (a x) (bvor (b x) (bvor (c x) (d x))))))
(declare-const x Felt)
(declare-const y Felt)
(declare-const amount Felt)
(define-fun low128 ((z Felt)) Bool (= ((_ extract 255 128) z) (_ bv0 128)))
(define-fun malformed () Bool (distinct zero (bvor (d x) (bvor (c x) (bvor (d y) (c y))))))
(define-fun reject () Bool (or malformed (and (iszero y) (less x amount))))
(define-fun balance () Felt (concat ((_ extract 127 0) y) ((_ extract 127 0) x)))
"""
    return "coverage", defs, [
        ("unsigned word order", "true", "(= (less x y) (bvult x y))"),
        ("word zero predicate", "true", "(= (iszero x) (= x (_ bv0 256)))"),
        ("malformed balance rejected", "(or (not (low128 x)) (not (low128 y)))", "reject"),
        ("sufficient two-limb balance", "(low128 amount)",
         "(= (not reject) (and (low128 x) (low128 y) (bvuge balance amount)))"),
    ]
