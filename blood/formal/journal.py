"""Local proof rules for the Blood journal, linear probing and transaction boundary."""

import re

from fees import body


def shape(code, name):
    return " ".join(body(code, name).split())


def expect(code, name, *actions):
    """Require this control-flow shape at the boundary to the hand-written model."""
    cursor = shape(code, name)
    for action in actions:
        if action not in cursor:
            raise ValueError(f"review {name} in the journal model: expected {action}")
        cursor = cursor.split(action, 1)[1]


def exact(code, name, *actions):
    """Reject any unmatched code inside a checked journal primitive."""
    if shape(code, name) != " ".join(actions):
        raise ValueError(f"review {name} in the journal model")


def storage_layout(code):
    if "index: Vec<u16> = Vec.filled<u16>(8192, 0)" not in code:
        raise ValueError("review the default index size")
    exact(code, "slot_bucket",
           "let mask = h.index.len() - 1",
           "let j = (contract.a ^ key.a ^ key.b ^ key.c ^ key.d) & mask",
           "while h.index[j] != 0 { let i = h.index[j].to_u64() - 1",
           "if eqf(h.storage[i].contract, contract) && eqf(h.storage[i].key, key) { break }",
           "j = (j + 1) & mask } j")
    exact(code, "set_slot",
           "let j = slot_bucket(h, contract, key) if h.index[j] != 0 { let i = h.index[j].to_u64() - 1",
           "let old = h.storage[i].value if !eqf(old, value) { h.writes.push(Change { index: i, old }) "
           "h.storage[i].value = value } return }",
           "if iszero(value) { return }",
           "if h.storage.len() >= h.index.len() / 2 { fail .Limit }",
           "h.writes.push(Change { index: h.storage.len(), old: felt(0) }) "
           "h.storage.push(Slot { contract, key, value }) h.index[j] = h.storage.len().to_u16()")
    exact(code, "lookup", "let i = h.index[slot_bucket(h, contract, key)].to_u64() "
           "if i == 0 { return felt(0) } h.storage[i - 1].value")
    exact(code, "mark", "Mark { writes: h.writes.len(), slots: h.storage.len(), events: h.events.len(), "
           "nonce: h.nonce, class_hash: h.class_hash, fees: h.fees }")
    exact(code, "restore", "let i = h.writes.len() while i > m.writes { i -= 1 "
           "let j = h.writes[i].index h.storage[j].value = h.writes[i].old } h.writes.truncate(m.writes)",
           "let k = h.storage.len() while k > m.slots { k -= 1 "
           "let bucket = slot_bucket(h, h.storage[k].contract, h.storage[k].key) h.index[bucket] = 0 }",
           "h.storage.truncate(m.slots) h.events.truncate(m.events) h.nonce = m.nonce "
           "h.class_hash = m.class_hash h.fees = m.fees")


def equal_felt(directory):
    # Generate this predicate from the paired limb reads in field.blood.
    code = (directory / "field.blood").read_text()
    raw = re.fullmatch(r"\((.*)\) == 0", shape(code, "eqf"))
    diffs = []
    for term in raw[1].split(" | "):
        pair = re.fullmatch(r"\(x\.([abcd]) \^ y\.([abcd])\)", term)
        i, j = [64 * "abcd".index(k) for k in pair.groups()]
        diffs.append(f"(bvxor ((_ extract {i+63} {i}) x) ((_ extract {j+63} {j}) y))")
    bits = diffs[0]
    for diff in diffs[1:]:
        bits = f"(bvor {bits} {diff})"
    return f"(define-fun eqf ((x (_ BitVec 256)) (y (_ BitVec 256))) Bool (= {bits} zero))"


def probes(capacity, bound, eqf):
    # A probe orbit starts at an arbitrary hash. For every existing key,
    # all buckets preceding its unique position in that orbit are occupied.
    # An insertion at a free bucket preserves each one. On rollback only
    # the last insertion is removed, so it has the very same occupied prefix.
    defs = f"""
(define-sort Word () (_ BitVec 64))
(define-sort Pair () (_ BitVec 512))
(define-sort Table () (Array Word Word))
(define-sort Keys () (Array Word Pair))
(define-fun mask () Word (_ bv{capacity - 1} 64))
(define-fun limit () Word (_ bv{bound} 64))
(define-fun zero () Word (_ bv0 64))
(define-fun one () Word (_ bv1 64))
{eqf}
(define-fun hit ((p Pair) (q Pair)) Bool
  (and (eqf ((_ extract 511 256) p) ((_ extract 511 256) q))
       (eqf ((_ extract 255 0) p) ((_ extract 255 0) q))))
(define-fun hash ((p Pair)) Word
  (bvand mask (bvxor ((_ extract 319 256) p)
    (bvxor ((_ extract 63 0) p) (bvxor ((_ extract 127 64) p)
      (bvxor ((_ extract 191 128) p) ((_ extract 255 192) p)))))))
(define-fun probe ((h Word) (step Word)) Word (bvand (bvadd h step) mask))
(define-fun next ((b Word)) Word (bvand (bvadd b one) mask))
(declare-const pair Pair)
(declare-const other Pair)
(declare-const home Word)
(declare-const step Word)
(declare-const distance Word)
(declare-const n Word)
(declare-const index Table)
(declare-const keys Keys)
(declare-const b Word)
(define-fun pos () Word (probe (hash pair) distance))
(define-fun insertable () Bool
  (and (bvult n limit) (bvule distance n) (= (select index pos) zero)))
(define-fun after () Table (store index pos (bvadd n one)))
(define-fun appended () Keys (store keys n pair))
(define-fun existing () Bool
  (and (bvugt (select index b) zero) (bvule (select index b) n)))
(define-fun readKey ((xs Keys) (tab Table) (j Word)) Pair
  (select xs (bvsub (select tab j) one)))
"""
    return "probe", defs, [
        ("full equality", "true", "(= (hit pair other) (= pair other))"),
        ("masked home", "true", "(bvule (hash pair) mask)"),
        ("orbit base", "(bvule home mask)", "(= (probe home zero) home)"),
        ("orbit step", "(and (bvule home mask) (bvult step mask))",
         "(= (next (probe home step)) (probe home (bvadd step one)))"),
        ("no repeated probe before wrap", "(and (bvult step distance) (bvule distance mask))",
         "(distinct (probe home step) (probe home distance))"),
        ("n+1 distinct probes fit inside one orbit", "(bvule n limit)", "(bvule (bvadd n one) mask)"),
        ("new u16 label in range", "insertable",
         "(and (bvugt (select after pos) zero) (bvule (select after pos) limit) "
         "(= ((_ zero_extend 48) ((_ extract 15 0) (select after pos))) (select after pos)))"),
        ("append lookup", "insertable", "(= (readKey appended after pos) pair)"),
        ("preserve every older occupied bucket and probe prefix", "(and insertable existing)",
         "(and (= (select after b) (select index b)) "
         "(= (readKey appended after b) (readKey keys index b)))"),
        ("preserve an earlier nonmatching probe", """(and insertable existing
           (= b (probe (hash pair) step)) (bvult step distance)
           (distinct (readKey keys index b) pair))""",
         "(and (distinct (select after b) zero) (distinct (readKey appended after b) pair))"),
        ("reject a different full pair on a bucket collision", """(and existing
          (distinct other pair) (= (hash pair) (hash other))
          (= (readKey keys index b) other))""", "(not (hit (readKey keys index b) pair))"),
        ("clearing the newest bucket restores the table", "insertable",
         "(= (store after pos zero) index)"),
    ]


def journal():
    # The log is only the suffix beyond a checkpoint, newest first.
    # Inactive value cells have a logical value zero. Their physical bytes
    # cease to be observable when h.storage is truncated.
    defs = """
(define-sort Mem () (Array Int Int))
(declare-datatypes ((Log 0)) (((empty) (pushWrite (slot Int) (prior Int) (rest Log)))))
(define-fun-rec undo ((live Mem) (log Log)) Mem
  (ite (= log empty) live (undo (store live (slot log) (prior log)) (rest log))))
(declare-const log Log)
(declare-const original Mem)
(declare-const live Mem)
(declare-const i Int)
(declare-const j Int)
(declare-const value Int)
(declare-const childValue Int)
(define-fun updated () Mem (store live i value))
(define-fun logged () Log (pushWrite i (select live i) log))
(define-fun invariant () Bool (= (undo live log) original))
(declare-const events (Seq Int))
(declare-const emitted (Seq Int))
(declare-const checkpoint Int)
(declare-const cursor Int)
"""
    return "journal", defs, [
        ("induction base", "true", "(= (undo original empty) original)"),
        ("arbitrary overwrite extends the reversible suffix", "invariant",
         "(= (undo updated logged) original)"),
        ("insertion extends the reversible suffix", "(and invariant (= (select live i) 0))",
         "(= (undo updated (pushWrite i 0 log)) original)"),
        ("child commit followed by parent rollback, including aliases", "invariant",
         "(= (undo (store updated j childValue) (pushWrite j (select updated j) logged)) original)"),
        ("undo retains the original log suffix", "true", "(= (rest logged) log)"),
        ("truncate preserves earlier events", "true",
         "(= (seq.extract (seq.++ events emitted) 0 (seq.len events)) events)"),
        ("reverse loop decreases remaining length without unsigned underflow",
         "(and (<= 0 checkpoint) (< checkpoint cursor) (< cursor 18446744073709551616))",
         "(and (<= checkpoint (- cursor 1)) (< (- cursor 1 checkpoint) (- cursor checkpoint)))"),
    ]


def proofs(directory):
    code = re.sub(r"//[^\n]*", "", (directory / "calls.blood").read_text())
    storage_layout(code)
    modern = (directory / "modern.blood").read_text()
    expect(modern, "read_invocation", "let count = reader_size(mut r, 32768)?")
    expect(modern, "mainnet_host",
           "if tx.slots.len() > 3072 { h.index = Vec.filled<u16>(65536, 0) }",
           "for row in tx.slots", "if h.index[j] != 0 { fail .Conflict }",
           "h.storage.push(row.clone())", "h.index[j] = h.storage.len().to_u16()")
    for capacity in (8192, 65536):
        _, definitions, cases = probes(capacity, capacity // 2, equal_felt(directory))
        yield f"probe-{capacity}", definitions, cases
    yield journal()
    yield net_changes(directory)
    yield aliases(directory)


def net_changes(directory):
    """Loop rule for window_price's first-touch filter vs. unsplit fee counts."""
    code = re.sub(r"//[^\n]*", "", (directory / "settlement.blood").read_text())
    prefix = shape(code, "window_price").split(" let words =", 1)[0]
    expected = """
    let h = s.run.host
    let touched = Vec.filled<bool>(h.storage.len(), false)
    let contracts = Vec.with_capacity<Felt>(16)
    contracts.push(tx.account)
    for i in s.base..s.changes.len() { contracts.push(s.changes[i].address) }
    let writes = 1u64
    let allocated = 0u64
    for w in h.writes {
        if touched[w.index] { continue }
        touched[w.index] = true
        let slot = h.storage[w.index]
        if eqf(slot.value, w.old) || eqf(slot.contract, felt(1)) { continue }
        let token = eqf(slot.contract, s.run.token)
        if !token || !eqf(slot.key, payer) { writes += 1 }
        if iszero(w.old) { allocated += 1 }
        if !token {
            let found = for address in contracts { if eqf(address, slot.contract) { break true } } else { false }
            if !found { contracts.push(slot.contract) }
        }
    }"""
    if prefix != " ".join(expected.split()):
        raise ValueError("review window_price storage walk")
    # blockifier/state.c counts(..., split=0) adds an absent balance key at
    # the end. Blood pre-charges it and skips that key in the storage walk.
    # Each (address, key) occurs at most once in the slot vector. History
    # is written outside the C transaction journal and skipped here.
    defs = """
(define-sort MemberSet () (Array Int Bool))
(declare-const seen MemberSet)
(declare-const contracts MemberSet)
(declare-const index Int)
(declare-const other Int)
(declare-const owner Int)
(declare-const token Int) (assert (distinct token 1))
(declare-const key Int)
(declare-const payer Int)
(declare-const old Int)
(declare-const final Int)
(declare-const pending Bool)
(declare-const storage Int) (assert (<= 0 storage 32768))
(declare-const allocated Int) (assert (<= 0 allocated storage))
(define-fun first () Bool (not (select seen index)))
(define-fun seenNext () MemberSet (store seen index true))
(define-fun changed () Bool (and first (distinct final old) (distinct owner 1)))
(define-fun feeSlot () Bool (and (= owner token) (= key payer)))
(assert (=> (and changed feeSlot) pending))
(define-fun addContract () Bool (and changed (distinct owner token) (not (select contracts owner))))
(define-fun contractsNext () MemberSet (ite addContract (store contracts owner true) contracts))
(define-fun writes () Int (+ storage (ite pending 1 0)))
(define-fun writesNext () Int (+ writes (ite (and changed (not feeSlot)) 1 0)))
(define-fun allocNext () Int (+ allocated (ite (and changed (= old 0)) 1 0)))
(define-fun cNext () Int (+ storage (ite changed 1 0)))
(define-fun cPending () Bool (and pending (not (and changed feeSlot))))
"""
    return "net-changes", defs, [
        ("fee slot precharged once at entry", "(and (= storage 0) pending)", "(= writes 1)"),
        ("fee slot invariant, including explicit payer writes", "true",
         "(= writesNext (+ cNext (ite cPending 1 0)))"),
        ("first touch marks exactly one index", "true",
         "(= (select seenNext other) (or (= index other) (select seen other)))"),
        ("no double charge on later touches", "(not first)",
         "(and (= writesNext writes) (= allocNext allocated) (= contractsNext contracts))"),
        ("ignore net reversals and block history", "(or (= old final) (= owner 1))",
         "(and (= writesNext writes) (= allocNext allocated) (= contractsNext contracts))"),
        ("allocation iff net zero to nonzero", "true",
         "(= allocNext (+ allocated (ite (and first (distinct owner 1) (= old 0) (distinct final 0)) 1 0)))"),
        ("touched contract set excludes token", "true",
         "(= (select contractsNext other) (or (select contracts other) "
         "(and changed (= owner other) (distinct owner token))))"),
        ("storage and allocation counts fit", "true", "(<= 0 allocNext writesNext 32770)"),
    ]


def aliases(directory):
    """Freshness and idempotence of a single consensus-order allocation."""
    code = re.sub(r"//[^\n]*", "", (directory / "aliases.blood").read_text())
    exact(code, "alias_less", "if eqf(a.owner, b.owner) { return less_word(a.key, b.key) }",
          "less_word(a.owner, b.owner)")
    exact(code, "assign_alias",
          "if less_word(key, felt(128)) { return next } let slot = alias_slot(h, key)?",
          "let value = h.storage[slot].value if iszero(value) { h.storage[slot].value = next",
          "edits.push(AliasEdit { key, value: next }) let after = addf(next, felt(1))",
          "if after.d >> 59 != 0 { fail .Limit } return after }",
          "if less_word(value, felt(128)) || !less_word(value, next) { fail .Assertion } next")
    expect(code, "allocate_aliases", "sort_keys(mut keys)",
           "let next = if iszero(initial) { felt(128) } else { initial }",
           "if next.d >> 59 != 0 || less_word(next, felt(128)) { fail .Operand }",
           "next = assign_alias(mut h, row.key, next, mut edits)?",
           "if i + 1 == keys.len() || !eqf(row.owner, keys[i + 1].owner) {",
           "next = assign_alias(mut h, row.owner, next, mut edits)?",
           "if !eqf(next, initial) { h.storage[counter].value = next")
    defs = f"""
(declare-const key Int)
(declare-const other Int)
(declare-const owner Int)
(declare-const second Int)
(declare-const old (Array Int Int))
(declare-const next Int) (assert (<= 128 next {2**251-1}))
(define-fun valid ((v Int) (n Int)) Bool (or (= v 0) (and (<= 128 v) (< v n))))
(assert (valid (select old key) next))
(assert (valid (select old other) next))
(define-fun fresh ((k Int) (v Int)) Bool (and (>= k 128) (= v 0)))
(define-fun add () Bool (fresh key (select old key)))
(define-fun after () Int (ite add (+ next 1) next))
(define-fun updated () (Array Int Int) (ite add (store old key next) old))
(define-fun less () Bool (ite (= owner second) (< key other) (< owner second)))
"""
    return "aliases", defs, [
        ("owner then key order", "true", "(= less (or (< owner second) (and (= owner second) (< key other))))"),
        ("skip small keys", "(< key 128)", "(and (= after next) (= updated old))"),
        ("fresh allocation", "add", "(and (= (select updated key) next) (= after (+ 1 next)))"),
        ("second encounter reuses the same alias", "true",
         "(and (valid (select updated key) after) (not (fresh key (select updated key))))"),
        ("new alias differs from every prior alias", "(and add (distinct key other))",
         "(and (= (select old other) (select updated other)) (distinct (select updated other) next))"),
        ("monotone counter under successful allocation", f"(< after {2**251})",
         f"(and (<= 128 next after {2**251-1}) (valid (select updated other) after))"),
        ("reject exhausted counter before publication", f"(and add (= next {2**251-1}))",
         f"(= after {2**251})"),
    ]
