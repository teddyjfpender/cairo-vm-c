"""Local contracts for chain execution, nested frames and memoized pairs."""

import re

from journal import equal_felt, exact, expect, shape


def driver(directory):
    src = (directory / "chain.blood").read_text()
    expect(src, "read_nonces", "if rows.replace(address, value) is .Some(_) { fail .Conflict }")
    exact(src, "check_nonce", "let .Some(value) = nonces.get_cloned(tx.account) else { fail .Missing }",
          "if value != tx.previous { fail .Transaction }")
    expect(src, "replay_chain", "if height < 10 { fail .Operand }", "if k > 0 {",
           "if !block.bindings.is_empty() || !block.items[0].slots.is_empty() { fail .Conflict }",
           "if height == std.u64.MAX || block.items[0].height != height + 1 || "
           "block.items[0].timestamp < timestamp { fail .Transaction }", "height += 1",
           "check_nonce(nonces, tx)?", "start_next(mut s, block, i)?", "felt(height - 10)",
           "let bill = window_execute(mut e, mut s, tx)?", "nonces.insert(tx.account, s.run.host.nonce)",
           "output.push_bytes(row[..row.len() - 1])", "if !finished(mut r) { fail .Operand }", "output")
    expect(src, "chain_cli", "let output = replay_chain(", "std.sys.Stdio.write_out(output.view_of())?")
    expect((directory / "registry.blood").read_text(), "read_window", "if i != 0 {", "if !tx.slots.is_empty() ||")
    # Compose with start_next and window_execute in transaction.py.
    defs = """
(define-sort W () (_ BitVec 64))
(define-sort Address () (_ BitVec 256))
(declare-const known (Array Address Bool))
(declare-const nonces (Array Address W))
(declare-const a Address) (declare-const b Address)
(declare-const previous W) (declare-const supplied W)
(define-fun inserted () (Array Address Bool) (store known a true))
(define-fun canAppend () Bool (not (select inserted b)))
(define-fun maxW () W #xffffffffffffffff)
(define-fun inc ((x W)) W (bvadd x (_ bv1 64)))
(define-fun accepted () Bool (and (select known a) (= (select nonces a) previous)
                                  (= previous supplied) (distinct supplied maxW)))
(define-fun after () (Array Address W) (store nonces a (inc previous)))
(declare-const h W) (assert (bvuge h (_ bv10 64)))
(declare-const nextH W)
(declare-const t W) (declare-const nextT W)
(declare-const rows W) (declare-const slots W)
(define-fun advance () Bool (and (= rows (_ bv0 64)) (= slots (_ bv0 64))
  (distinct h maxW) (= nextH (inc h)) (bvuge nextT t)))
(define-fun delayed ((height W)) W (bvsub height (_ bv10 64)))
"""
    return "chain", defs, [
        ("append rejects new and earlier duplicates", "(not (select known a))",
         "(= canAppend (and (distinct a b) (not (select known b))))"),
        ("unknown sender rejected", "(not (select known a))", "(not accepted)"),
        ("cannot substitute a matching envelope and parent nonce",
         "(distinct supplied (select nonces a))", "(not accepted)"),
        ("nonce cannot wrap or replay", "accepted", "(bvugt (select after a) supplied)"),
        ("other senders retain state", "(and accepted (distinct a b))", "(= (select after b) (select nonces b))"),
        ("no initial state reinjection", "(or (distinct slots (_ bv0 64)) (distinct rows (_ bv0 64)))",
         "(not advance)"),
        ("heights and delayed keys increase without wrap", "advance",
         "(and (bvult h nextH) (bvult (delayed h) (delayed nextH)) (= (inc (delayed h)) (delayed nextH)))"),
        ("timestamp regression rejected", "(bvult nextT t)", "(not advance)"),
    ]


def frames(directory):
    src = (directory / "window_calls.blood").read_text()
    swap = "swap_memory(mut e.code[index].vm, mut e.spare[s.depth - 1])"
    expect(src, "window_call", "if s.depth >= 300 ||", "s.depth += 1", "activate(mut e, index)",
           "let nested = e.meta[index].busy", "if nested { while e.spare.len() < s.depth", swap,
           "e.meta[index].busy = true", "let f = begin_call(", "let outcome = finish_call(",
           "if nested { " + swap + " }", "e.meta[index].busy = nested", "s.depth -= 1")
    exact((directory / "registry.blood").read_text(), "swap_memory", "let last = vm.code.len() - 1",
          "frame.price = std.mem.replace(mut vm.code[last], frame.price)",
          *(f"frame.{k} = std.mem.replace(mut vm.{k}, frame.{k})" for k in ("regs", "gaps", "active")),
          *(f"frame.{k} = std.mem.replace(mut vm.{k}, std.mem.take(mut frame.{k}))" for k in ("cells", "extra")))
    defs = """
(declare-sort Memory 0)
(declare-const spare (Array Int Memory))
(declare-const caller Memory)
(declare-const child Memory)
(declare-const d Int) (assert (<= 0 d 299))
(declare-const older Int)
(define-fun depth () Int (+ d 1))
(define-fun slot () Int (- depth 1))
(define-fun parked () (Array Int Memory) (store spare slot caller))
(define-fun after () (Array Int Memory) (store parked slot child))
"""
    return "frames", defs, [
        ("saved frame is inside the grown vector", "true", "(and (<= 0 slot) (< slot depth) (<= depth 300))"),
        ("saved caller survives arbitrary child memory", "true",
         "(and (= (select parked slot) caller) (= (select after slot) child))"),
        ("deeper calls preserve ancestor frames", "(and (<= 0 older) (< older d))",
         "(and (= (select parked older) (select spare older)) (= (select after older) (select spare older)))"),
    ]


def cache(directory):
    src = re.sub(r"//[^\n]*", "", (directory / "memo.blood").read_text())
    fn = shape(src, "hash_pair")
    predicate = fn.split("let entry = cache.pairs[id - 1] if ")[1].split(" {")[0]
    checks = {"eqf(x, entry.x)": "(eqf x oldX)", "eqf(y, entry.y)": "(eqf y oldY)"}
    hit = " ".join(checks[k] for k in predicate.split(" && "))
    expect(src, "hash_pair", "let bucket = (x.a ^ x.b ^ x.c ^ x.d ^ y.a ^ y.b ^ y.c ^ y.d) & 1023",
           "let id = cache.index[bucket].to_u64() if id != 0 {", predicate,
           "return entry.value } } let value = table_hash(table, mut cache.left, x, y)",
           "let entry = HashEntry { x, y, value } if id != 0 { cache.pairs[id - 1] = entry }",
           "else { cache.pairs.push(entry) cache.index[bucket] = cache.pairs.len().to_u16() } value")
    # Overapproximate all bucket collisions. No properties of the hash beyond determinism.
    defs = f"""
(define-sort F () (_ BitVec 256))
(define-fun zero () (_ BitVec 64) (_ bv0 64))
{equal_felt(directory)}
(declare-fun digest (F F) F)
(declare-const x F) (declare-const y F) (declare-const oldX F) (declare-const oldY F)
(declare-const id Int) (declare-const n Int) (assert (<= 0 id n 1024))
(assert (=> (= id 0) (< n 1024)))
(define-fun same () Bool (and (= x oldX) (= y oldY)))
(define-fun hit () Bool (and (distinct id 0) {hit}))
(define-fun value () F (ite hit (digest oldX oldY) (digest x y)))
"""
    return "pair-cache", defs, [
        ("both operands required on collision", "(and (> id 0) (not same))", "(not hit)"),
        ("occupied full match hits", "(and (> id 0) same)", "hit"),
        ("collision replacement preserves result", "true", "(= value (digest x y))"),
        ("one-based hit index in range", "hit", "(and (<= 0 (- id 1)) (< (- id 1) n))"),
        ("fresh bucket label fits u16", "(= id 0)", "(<= 1 (+ n 1) 1024 65535)"),
    ]


def proofs(directory):
    yield driver(directory)
    yield frames(directory)
    yield cache(directory)
