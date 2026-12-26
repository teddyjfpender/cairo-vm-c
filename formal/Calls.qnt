// Execute-phase projection of Perseverance #1181 txEffects (T1, T2, T4).
// Only work done by the handler, child entry debits and explicit ticks are
// counted. The compiler's CASM charges are not inferred from an instruction.
module Calls {
  type Slot = (int, int)
  type Mark = { id: int, address: int, writes: int, events: int, messages: int }
  type Undo = { at: Slot, old: int }
  type Op = { kind: str, at: Slot, value: int, inside: Set[int] }
  type Note = (int, int)
  pure val initial = Map((1,0) -> 5, (1,1) -> 0, (2,0) -> 0, (2,1) -> 0)
  pure val budget = 1000000

  // Implementation: one before-image per write, order-preserving output buffers.
  var storage: Slot -> int
  var undo: List[Undo]
  var events: List[Note]
  var messages: List[Note]
  var frames: List[Mark]
  var gas: int
  // Independent oracle: immutable history tagged by dynamic ancestor IDs.
  var history: List[Op]
  var failed: Set[int]

  action init = all {
    storage' = initial, undo' = [], events' = [], messages' = [],
    frames' = [{id: 0, address: 1, writes: 0, events: 0, messages: 0}],
    gas' = budget - 10000, history' = [], failed' = Set()
  }

  val top = frames[frames.length() - 1]
  def recordOp(kind: str, key: int, x: int): Op =
    { kind: kind, at: (top.address, key), value: x,
      inside: frames.foldl(Set(), (s, f) => s.union(Set(f.id))) }
  action unchangedEffects = all {
    storage' = storage, undo' = undo, events' = events, messages' = messages
  }

  // A one-word payload to a fixed L1 destination. Number is position in
  // its own list. A syscall out of gas has no effect and no handler debit.
  action issue(kind: str, key: int, x: int): bool = {
    val cost = if (kind == "write") 49970 else if (kind == "send") 3370
      else if (kind == "tick") x else 0
    val ok = gas >= cost
    val applyWrite = kind == "write" and ok
    val slot = (top.address, key)
    val note = (top.address, x)
    all {
      storage' = if (applyWrite) storage.set(slot, x) else storage,
      undo' = if (applyWrite) undo.append({at: slot, old: storage.get(slot)}) else undo,
      events' = if (kind == "emit" and ok) events.append(note) else events,
      messages' = if (kind == "send" and ok) messages.append(note) else messages,
      frames' = frames, gas' = if (ok) gas - cost else gas,
      history' = history.append(recordOp(if (ok) kind else if (kind == "write") "lowWrite"
        else if (kind == "send") "lowSend" else "lowTick", key, x)), failed' = failed
    }
  }

  // Crossing the syscall threshold alone pays the handler. The child does
  // not start below its own entry budget and returns the remaining gas.
  action enter(address: int): bool = {
    val opens = gas >= 91360
    val mark = { id: history.length()+1, address: address, writes: undo.length(),
                 events: events.length(), messages: messages.length() }
    all {
      frames.length() < 4, unchangedEffects, failed' = failed,
      frames' = if (opens) frames.append(mark) else frames,
      gas' = if (opens) gas-91360 else if (gas >= 81360) gas-81360 else gas,
      history' = history.append(recordOp(if (opens) "call" else if (gas >= 81360) "pre" else "lowCall", 0, address))
    }
  }

  // Reverse replay matters when the child and its descendants write the same key.
  // A partial refund of a frame's 10,000 reserve is legal on either outcome.
  action close(panic: bool, refund: int): bool = {
    val suffix = undo.slice(top.writes, undo.length())
    all {
      0 <= refund, refund <= 10000,
      storage' = if (panic) suffix.foldr(storage, (u, m) => m.set(u.at, u.old)) else storage,
      undo' = if (panic) undo.slice(0, top.writes) else undo,
      events' = if (panic) events.slice(0, top.events) else events,
      messages' = if (panic) messages.slice(0, top.messages) else messages,
      gas' = gas + refund, frames' = frames.slice(0, frames.length()-1),
      history' = history.append(recordOp(if (panic) "fail" else "return", 0, refund)),
      failed' = if (panic) failed.union(Set(top.id)) else failed
    }
  }

  action step = if (frames.length() == 0)
    all { unchangedEffects, gas' = gas, frames' = frames, failed' = failed, history' = history }
  else {
    nondet k = Set(0,1).oneOf()
    nondet v = Set(0,7,9).oneOf()
    nondet a = Set(1,2).oneOf()
    nondet r = Set(0,1,3210,10000).oneOf()
    any {
      issue("write",k,v), issue("send",0,v), issue("emit",0,v), enter(a),
      issue("tick",0,30000), close(true,r), close(false,r)
    }
  }

  // T1 and T2 filter whole subtrees by ancestry, without reading a checkpoint.
  val keep = history.select(o => o.inside.intersect(failed) == Set())
  val writes = keep.select(o => o.kind == "write")
  def notes(kind: str): List[Note] = keep.select(o => o.kind == kind).foldl([], (l, o) => l.append((o.at._1, o.value)))
  // Per 0.14.4 resources. Even dead subtrees pay. Check rejected attempts
  // independently, before each debit, using history rather than undo rows.
  pure def account(available: int, o: Op): int = {
    val debit = if (o.kind == "write") 599*100+70-10000
      else if (o.kind == "send") (127+6)*100+70-10000
      else if (o.kind == "call") 901*100+18*70
      else if (o.kind == "pre") 901*100+18*70-10000
      else if (o.kind == "tick") o.value
      else if (o.kind == "return" or o.kind == "fail") -o.value else 0
    val miss = (o.kind == "lowWrite" and available >= 49970)
      or (o.kind == "lowSend" and available >= 3370)
      or (o.kind == "lowCall" and available >= 81360)
      or (o.kind == "lowTick" and available >= o.value)
      or (o.kind == "pre" and available >= 91360)
    if (miss or available < debit or available < 0) -1 else available-debit
  }
  val inv = and {
    storage == writes.foldl(initial, (s, o) => s.set(o.at, o.value)),
    undo.length() == writes.length(), events == notes("emit"), messages == notes("send"),
    gas == history.foldl(budget-10000, (balance,o) => account(balance,o)), gas >= 0, gas + frames.length()*10000 <= budget
  }

// One address re-enters via another contract. The grandchild succeeds
// after rewriting its grandparent's key twice. Its parent then fails.
// Ordering checks distinguish caught failure, propagation and full success.
  run branch = init
    .then(issue("write",0,7)).then(issue("emit",0,7)).then(issue("send",0,7))
    .then(enter(2)).then(issue("write",0,8)).then(issue("emit",0,8)).then(issue("send",0,8))
    .then(enter(1)).then(issue("write",0,9)).then(issue("write",0,10))
    .then(issue("emit",0,10)).then(issue("send",0,10)).then(close(false,3210))
  run caughtTest = branch.then(close(true,41)).then(issue("emit",0,11)).then(issue("send",0,11))
    .then(close(false,0)).then(all { step, assert(inv and storage.get((1,0)) == 7 and messages == [(1,7),(1,11)]) })
  run propagateTest = branch.then(close(true,41)).then(close(true,9))
    .then(all { step, assert(inv and storage == initial and messages == [] and events == []) })
  run successTest = branch.then(close(false,41)).then(issue("send",0,11)).then(close(false,0))
    .then(all { step, assert(inv and storage.get((1,0)) == 10 and messages.length() == 4) })
  run afterSuccessTest = branch.then(close(false,41)).then(close(true,0))
    .then(all { step, assert(inv and storage == initial and messages == [] and events == []) })
  run siblingTest = branch.then(close(true,41)).then(enter(2)).then(issue("write",0,6))
    .then(issue("emit",0,6)).then(issue("send",0,6)).then(close(false,0)).then(close(false,0))
    .then(all { step, assert(inv and storage.get((2,0)) == 6 and messages == [(1,7),(2,6)]) })
  run lowWriteTest = init.then(issue("tick",0,990000-49969)).then(issue("write",0,6))
    .then(close(false,0)).then(all { step, assert(inv and storage == initial and gas == 49969) })
  run exactWriteTest = init.then(issue("tick",0,990000-49970)).then(issue("write",0,6))
    .then(close(false,0)).then(all { step, assert(inv and storage.get((1,0)) == 6 and gas == 0) })
  run lowSendTest = init.then(issue("tick",0,990000-3369)).then(issue("send",0,11))
    .then(close(false,0)).then(all { step, assert(inv and messages == [] and gas == 3369) })
  run exactSendTest = init.then(issue("tick",0,990000-3370)).then(issue("send",0,11))
    .then(close(false,0)).then(all { step, assert(inv and messages == [(1,11)] and gas == 0) })
  run lowCallTest = init.then(issue("tick",0,990000-81359)).then(enter(2))
    .then(close(false,0)).then(all { step, assert(inv and gas == 81359) })
  run exactCallTest = init.then(issue("tick",0,990000-81360)).then(enter(2))
    .then(close(false,0)).then(all { step, assert(inv and gas == 0) })
  run lowEntryTest = init.then(issue("tick",0,990000-91359)).then(enter(2))
    .then(close(false,0)).then(all { step, assert(inv and gas == 9999) })
  run exactEntryTest = init.then(issue("tick",0,990000-91360)).then(enter(2))
    .then(close(true,10000)).then(close(false,0)).then(all { step, assert(inv and gas == 10000) })
}
