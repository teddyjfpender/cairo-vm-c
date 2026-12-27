// Remembered results and work that is put off. An engine may look a hash or a
// curve result up instead of computing it, prepare parts of one, and collect
// several to finish them together, since they can share one field division.
// Nobody outside may notice: not in a result, a receipt, an error or a question.
// Rules: Pedersen and EC_OP are functions, and EC_OP refuses some inputs (public
// Cairo and Starknet documentation). A refusal ends the transaction. A panic
// undoes the storage of its call and nothing else.
module Reuse {
  // A contract here works on one value x, the last thing it computed.
  // wait: the number of the operation that will supply x, 0 if x is there.
  type Frame = { class: int, x: int, wait: int, saved: int, hashes: int, curves: int }
  // What the outside learns: a question to the host for a class ("ask"), a change
  // of storage ("write"), the end of a call ("return", "panic") with its counts,
  // or the refusal ("ended"), where x is the number of the refused operation.
  type Seen = { what: str, x: int, hashes: int, curves: int, store: int }
  type World = { frames: List[Frame], store: int, n: int, seen: List[Seen] }
  // A result, or a part of one, and the depth at which it was computed.
  type Entry = { what: str, a: int, b: int, res: int, depth: int }
  type Job = { id: int, depth: int, what: str, a: int, b: int, slot: int }
  type Op = { what: str, a: int, b: int }
  pure val slots = Set(0, 1)
  pure val nothing = { what: "none", a: 0, b: 0, res: 0, depth: 0 }

  // Numbers that stand for the values: all different, and built from parts as
  // the real ones are. The part of an operand depends on its side.
  pure def part(side: str, x: int): int = if (side == "left") 2*x else if (side == "right") x else 3*x
  pure def value(what: str, a: int, b: int): int =
    if (what == "hash") 10 + part("left", a) + part("right", b) else 20 + part("point", a) + b
  pure def refused(what: str, a: int, b: int): bool = what == "curve" and a == 1 and b == 1
  pure def constant(class: int): int = 30 + class

  // ---- The definition: every operation at once, nothing remembered ----
  pure def over(w: World): bool = w.frames.length() == 0
  pure def last(w: World): Frame = w.frames[w.frames.length()-1]
  pure def withLast(w: World, f: Frame): World =
    { ...w, frames: w.frames.replaceAt(w.frames.length()-1, f) }
  pure def noted(w: World, what: str, x: int): World =
    { ...w, seen: w.seen.append({ what: what, x: x, hashes: 0, curves: 0, store: 0 }) }
  pure def ended(w: World, id: int): World = noted({ ...w, frames: [], store: 0 }, "ended", id)
  pure def counted(f: Frame, what: str): Frame =
    if (what == "hash") { ...f, hashes: f.hashes+1 } else { ...f, curves: f.curves+1 }
  pure def begun(class: int, x: int): World =
    { frames: [{ class: class, x: x, wait: 0, saved: 0, hashes: 0, curves: 0 }], store: 0, n: 0, seen: [] }
  pure def entered(w: World, class: int): World = noted({ ...w,
    frames: w.frames.append({ class: class, x: last(w).x, wait: 0, saved: w.store, hashes: 0, curves: 0 }) },
    "ask", class)
  pure def stored(w: World): World = noted({ ...w, store: last(w).x }, "write", last(w).x)
  pure def left(w: World, panic: bool): World = {
    val f = last(w)
    val store = if (panic) f.saved else w.store
    val rest = w.frames.slice(0, w.frames.length()-1)
    val note = { what: if (panic) "panic" else "return", x: f.x, hashes: f.hashes, curves: f.curves, store: store }
    { ...w, store: store, seen: w.seen.append(note),
      frames: if (rest.length() == 0) rest
              else rest.replaceAt(rest.length()-1, { ...rest[rest.length()-1], x: f.x, wait: 0 }) }
  }
  pure def plain(w: World, op: Op): World =
    if (over(w)) w      // the transaction has ended
    else {
      val t = { ...w, n: w.n+1 }
      if (op.what == "constant") withLast(t, { ...last(t), x: constant(last(t).class) })
      else if (op.what == "store") stored(t)
      else if (op.what == "enter") entered(t, op.a)
      else if (op.what == "leave") left(t, op.a == 1)
      else if (refused(op.what, op.a, op.b)) ended(t, t.n)
      else withLast(t, { ...counted(last(t), op.what), x: value(op.what, op.a, op.b) })
    }

  // ---- The engine ----
  var flaw: str               // "none", or the one mistake this engine makes
  var real: World             // the definition
  var mine: World             // the engine
  var memo: int -> Entry      // survives calls, failures and requests
  var jobs: List[Job]         // work that is put off
  var bound: int              // the class whose read-only table is in use
  var script: List[Op]        // the operations of this request, for the replay

  action follow(op: Op): bool = all {
    real' = plain(real, op), script' = if (over(real)) script else script.append(op), flaw' = flaw
  }
  val depth = mine.frames.length()
  val top = last(mine)
  val step1 = { ...mine, n: mine.n+1 }
  // An operation gives x a new value. An older job for x must still be done: it
  // may be refused.
  def without(f: Frame): List[Job] =
    if (flaw == "dead") jobs.select(j => j.id != f.wait) else jobs
  def finish(all_jobs: List[Job], noticed: int): World = {
    val bad = all_jobs.select(j => refused(j.what, j.a, j.b))
    if (bad.length() > 0)
      ended(mine, if (flaw == "blame") all_jobs[0].id else if (flaw == "when") noticed else bad[0].id)
    else { ...mine, frames: all_jobs.foldl(mine.frames, (fs, j) =>
      if (j.depth > fs.length()) fs
      else {
        val f = fs[j.depth-1]
        val v = if (flaw == "evict" and j.slot >= 0)
            value(j.what, 0, j.b) + memo.get(j.slot).res
          else value(j.what, j.a, j.b)
        if (f.wait == j.id or flaw == "frame") fs.replaceAt(j.depth-1, { ...f, x: v, wait: 0 }) else fs
      }) }
  }
  // Does this entry answer the question, or help with it?
  def answers(e: Entry, op: Op): bool = e.what == op.what and
    if (flaw == "place") e.depth == depth else e.a == op.a and (e.b == op.b or flaw == "key")
  def helps(e: Entry, op: Op): bool = and {
    e.a == op.a,
    e.what == (if (op.what == "hash") "left" else "point")
      or (flaw == "side" and op.what == "hash" and e.what == "right")
  }

  action begin(class: int, x: int): bool = all {
    over(mine), real' = begun(class, x), mine' = begun(class, x), bound' = class,
    script' = [{ what: "begin", a: class, b: x }], memo' = memo, jobs' = jobs, flaw' = flaw
  }
  // Compute now: from a remembered result (from >= 0), from a prepared part, or
  // from nothing (-1). Remember the result in any place (keep >= 0), full or not.
  action now(op: Op, from: int, keep: int): bool = {
    val hit = from >= 0 and answers(memo.get(from), op)
    val v = if (hit) memo.get(from).res
      else if (from >= 0) value(op.what, 0, op.b) + memo.get(from).res
      else value(op.what, op.a, op.b)
    val bad = refused(op.what, op.a, op.b) and not(hit)
    val order = without(top)
    val this = { id: step1.n, depth: depth, what: op.what, a: op.a, b: op.b, slot: -1 }
    val f = if (hit and flaw == "count") top else counted(top, op.what)
    all {
      not(over(mine)), from < 0 or hit or helps(memo.get(from), op),
      follow(op), bound' = bound,
      mine' = if (bad) finish(order.append(this), step1.n) else withLast(step1, { ...f, x: v, wait: 0 }),
      jobs' = if (bad) [] else order,
      memo' = if (keep < 0 or (bad and flaw != "failed")) memo
              else memo.set(keep, { what: op.what, a: op.a, b: op.b, res: v, depth: depth })
    }
  }
  // Put it off. The job has its own copy of what it needs.
  action later(op: Op, from: int): bool = all {
    not(over(mine)), jobs.length() < 3, from < 0 or helps(memo.get(from), op),
    follow(op), bound' = bound, memo' = memo,
    mine' = withLast(step1, { ...counted(top, op.what), x: 0, wait: step1.n }),
    jobs' = without(top).append({ id: step1.n, depth: depth, what: op.what, a: op.a, b: op.b, slot: from })
  }
  // Finish all waiting work together. Allowed at any time.
  action settle = all {
    not(over(mine)), jobs.length() > 0, mine' = finish(jobs, mine.n), jobs' = [],
    real' = real, script' = script, memo' = memo, bound' = bound, flaw' = flaw
  }
  // Prepare a part ahead of time, or throw an entry out ("none").
  action prepare(side: str, x: int, slot: int): bool = all {
    memo' = memo.set(slot, if (side == "none") nothing
                           else { what: side, a: x, b: 0, res: part(side, x), depth: depth }),
    real' = real, mine' = mine, jobs' = jobs, script' = script, bound' = bound, flaw' = flaw
  }
  action load_constant = all {
    not(over(mine)), follow({ what: "constant", a: 0, b: 0 }),
    mine' = withLast(step1, { ...top, x: constant(bound), wait: 0 }),
    jobs' = without(top), memo' = memo, bound' = bound
  }
  // From here on somebody reads x, or sees that the program got this far. All
  // waiting work has to be finished first.
  action store = all {
    not(over(mine)), jobs.length() == 0, follow({ what: "store", a: 0, b: 0 }),
    mine' = stored(step1), jobs' = jobs, memo' = memo, bound' = bound
  }
  action enter(class: int): bool = all {
    not(over(mine)), depth < 3, jobs.length() == 0 or (Set("late", "frame").contains(flaw) and top.wait == 0),
    follow({ what: "enter", a: class, b: 0 }),
    mine' = entered(step1, class), jobs' = jobs, memo' = memo, bound' = class
  }
  action leave(panic: bool): bool = all {
    not(over(mine)),
    jobs.length() == 0 or flaw == "result" or (flaw == "frame" and top.wait == 0),
    follow({ what: "leave", a: if (panic) 1 else 0, b: 0 }),
    mine' = left(step1, panic), jobs' = if (flaw == "frame") jobs else [], memo' = memo,
    bound' = if (depth > 1 and flaw != "class") mine.frames[depth-2].class else bound
  }

  action load(f: str, class: int, x: int): bool = all {
    flaw' = f, real' = begun(class, x), mine' = begun(class, x), bound' = class,
    script' = [{ what: "begin", a: class, b: x }], memo' = slots.mapBy(_ => nothing), jobs' = []
  }
  action start(f: str): bool = {
    nondet class = Set(0, 1).oneOf()
    nondet x = Set(0, 1).oneOf()
    load(f, class, x)
  }
  action init = start("none")
  action step = {
    nondet what = Set("hash", "curve").oneOf()
    nondet a = Set(0, 1).oneOf()
    nondet b = Set(0, 1).oneOf()
    nondet from = Set(-1, 0, 1).oneOf()
    nondet keep = Set(-1, 0, 1).oneOf()
    nondet side = Set("none", "left", "right", "point").oneOf()
    nondet slot = slots.oneOf()
    nondet panic = Set(true, false).oneOf()
    any {
      begin(a, b), now({ what: what, a: a, b: b }, from, keep), later({ what: what, a: a, b: b }, from),
      settle, prepare(side, a, slot), load_constant, store, enter(a), leave(panic)
    }
  }

  // The engine may be behind only while it does not know of a refusal yet. Then
  // the outside has learned nothing since. Nothing waits when no call is open.
  val behind = over(real) and not(over(mine))
  val inv = and {
    mine.seen == if (behind) real.seen.slice(0, real.seen.length()-1) else real.seen,
    not(over(mine)) or jobs.length() == 0
  }

  // ---- Weakened engines. Each makes one mistake that is tempting for speed. ----
  action weakKey = start("key")         // compares a part of the key only
  action weakPlace = start("place")     // knows a result by its place, not its inputs
  action weakSide = start("side")       // forgets on which side a prepared part belongs
  action weakFailed = start("failed")   // remembers a refused operation as a result
  action weakCount = start("count")     // does not count an operation it remembered
  action weakClass = start("class")     // keeps the table of the called class on return
  action weakEvict = start("evict")     // lets waiting work point into the cache
  action weakDead = start("dead")       // drops waiting work whose result is not needed
  action weakBlame = start("blame")     // lets one refusal spoil the whole batch
  action weakWhen = start("when")       // reports a refusal where it is noticed
  action weakLate = start("late")       // starts a nested call with work waiting
  action weakResult = start("result")   // hands a result over before it is there
  action weakFrame = start("frame")     // lets waiting work outlive its call

  pure def hash(a: int, b: int): Op = { what: "hash", a: a, b: b }
  pure def curve(a: int, b: int): Op = { what: "curve", a: a, b: b }
  action rest = all {
    real' = real, mine' = mine, memo' = memo, jobs' = jobs, script' = script, bound' = bound, flaw' = flaw
  }
  action try(f: str): bool = load(f, 0, 0)

  // The sound engine: a full cache, a late refusal, a batch across a failed call.
  run fullTest = try("none").then(now(hash(0, 1), -1, 0)).then(now(hash(1, 0), -1, 1)).then(now(hash(1, 1), -1, 0))
    .then(now(hash(0, 1), -1, -1)).then(leave(false)).then(begin(1, 0)).then(now(hash(1, 1), 0, -1)).then(leave(false))
    .then(all { rest, assert(inv and mine.seen[0].x == 13 and mine.seen[0].hashes == 1) })
  run lateTest = try("none").then(later(hash(0, 1), -1)).then(later(curve(1, 1), -1)).then(later(hash(1, 1), -1))
    .then(all { settle, assert(inv and behind) })
    .then(all { rest, assert(inv and over(mine) and mine.seen[0].x == 2) })
  run nestedTest = try("none").then(later(hash(1, 1), -1)).then(settle).then(store).then(enter(1))
    .then(later(curve(1, 0), -1)).then(later(hash(0, 1), -1)).then(settle).then(store).then(leave(true))
    .then(load_constant).then(leave(false))
    .then(all { rest, assert(inv and mine.store == 13 and mine.seen[3].x == 11 and mine.seen[4].x == 30) })
  run againTest = try("none").then(now(curve(1, 1), -1, 0)).then(begin(1, 1)).then(prepare("point", 1, 1))
    .then(now(curve(1, 0), 1, 0)).then(now(curve(1, 1), 1, 0)).then(all { rest, assert(inv and mine.seen[0].x == 2) })
  // More operations in one call than a small table of recent results has places.
  run longTest = try("none").then(12.reps(i => now(curve(0, if (i < 8) 0 else 1), -1, i % 2))).then(leave(false))
    .then(begin(1, 0)).then(9.reps(i => now(curve(0, i % 2), -1, 0))).then(now(curve(1, 1), -1, 1))
    .then(all { rest, assert(inv and mine.seen[0].x == 10) })

  // The shortest way to notice each mistake, up to the end of the request.
  run weakKeyTest = try("key").then(now(hash(1, 0), -1, 0)).then(now(hash(1, 1), 0, -1)).then(leave(false))
    .then(all { rest, assert(not(inv)) })
  run weakPlaceTest = try("place").then(now(hash(1, 0), -1, 0)).then(leave(false)).then(begin(0, 0))
    .then(now(hash(0, 1), 0, -1)).then(leave(false)).then(all { rest, assert(not(inv)) })
  run weakSideTest = try("side").then(prepare("right", 1, 0)).then(now(hash(1, 0), 0, -1)).then(leave(false))
    .then(all { rest, assert(not(inv)) })
  run weakFailedTest = try("failed").then(now(curve(1, 1), -1, 0)).then(begin(0, 0)).then(now(curve(1, 1), 0, -1))
    .then(leave(false)).then(all { rest, assert(not(inv)) })
  run weakCountTest = try("count").then(now(hash(1, 0), -1, 0)).then(now(hash(1, 0), 0, -1)).then(leave(false))
    .then(all { rest, assert(not(inv)) })
  run weakClassTest = try("class").then(enter(1)).then(leave(false)).then(load_constant).then(leave(false))
    .then(all { rest, assert(not(inv)) })
  run weakEvictTest = try("evict").then(prepare("left", 1, 0)).then(later(hash(1, 0), 0)).then(prepare("left", 0, 0))
    .then(settle).then(leave(false)).then(all { rest, assert(not(inv)) })
  run weakDeadTest = try("dead").then(later(curve(1, 1), -1)).then(load_constant).then(leave(false))
    .then(all { rest, assert(not(inv)) })
  run weakBlameTest = try("blame").then(later(hash(0, 1), -1)).then(later(curve(1, 1), -1)).then(settle)
    .then(all { rest, assert(not(inv)) })
  run weakWhenTest = try("when").then(later(curve(1, 1), -1)).then(load_constant).then(settle)
    .then(all { rest, assert(not(inv)) })
  run weakLateTest = try("late").then(later(curve(1, 1), -1)).then(load_constant).then(enter(1)).then(settle)
    .then(all { rest, assert(not(inv)) })
  run weakResultTest = try("result").then(later(hash(0, 1), -1)).then(leave(false)).then(all { rest, assert(not(inv)) })
  run weakFrameTest = try("frame").then(enter(1)).then(later(hash(0, 1), -1)).then(load_constant).then(leave(true))
    .then(enter(0)).then(settle).then(leave(false)).then(leave(false)).then(all { rest, assert(not(inv)) })
}
