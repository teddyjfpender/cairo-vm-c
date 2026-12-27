// Joined steps. An engine may take Cairo steps one at a time, or several in
// one go with their results held in registers. The caller must not notice.
// Rules of a step: "Cairo - a Turing-complete STARK-friendly CPU architecture"
// (ePrint 2021/1063), sections 3 and 4: write-once memory, assert, jump. Which
// unknown side an assert fills in, and hints: the public Cairo documentation.
module Loop {
  // const k:  [ap] = k; ap++          dup:    [ap] = [ap-1]; ap++
  // expect k: assert [ap-1] = k       jnz t:  jump to t if [ap-1] != 0
  // put i:    assert input i of a hash = [ap-1]
  // hash:     [ap] = the output of that hash; ap++
  // bump:     ap += 1
  // A hint runs before its instruction. It asks the host, who sees how far the
  // program is and writes 0 or 1 to [ap], or refuses (2). -1: no hint.
  type Ins = { op: str, arg: int, hint: int }
  // What a caller sees. rows: pc and ap before each step. asks: pc, ap and
  // steps done at each question to the host. The last three count from the call.
  type Run = { pc: int, ap: int, cells: int -> int, err: str,
               done: int, rows: List[(int, int)], asks: List[(int, int, int)] }
  pure val empty = -1
  pure val lines = 5        // instructions in a program
  pure val most = 5         // steps in a call
  pure val room = 10        // stack cells that a run may use
  pure val input = 20       // cells of the hash: input, input+1, output
  pure val output = 22
  pure val addresses = 0.to(13).union(20.to(22))

  // ---- The definition: single steps ----
  // A builtin cell nobody wrote follows from its inputs. The number stands for
  // the hash: different for different inputs, order included.
  pure def look(c: int -> int, at: int): int =
    if (at == output and c.get(at) == empty and c.get(input) != empty and c.get(input+1) != empty)
      10 + 2*c.get(input) + c.get(input+1)
    else c.get(at)
  // assert dst = src. One unknown side takes the value of the other.
  pure def equate(s: Run, dst: int, src: int, imm: int): Run = {
    val a = s.cells.get(dst)
    val b = if (src < 0) imm else look(s.cells, src)
    val v = if (a == empty) b else a
    if (v == empty) { ...s, err: "missing" }
    else if (b != empty and b != v) { ...s, err: "assert" }
    else { ...s, cells: if (src < 0) s.cells.set(dst, v) else s.cells.set(dst, v).set(src, v) }
  }
  // An instruction that fails changes nothing and does not count.
  pure def advance(s: Run, r: Run, pc: int, ap: int): Run =
    if (r.err != "") r
    else { ...r, pc: pc, ap: ap, done: s.done+1, rows: s.rows.append((s.pc, s.ap)) }
  pure def one(prog: List[Ins], s: Run): Run =
    if (s.pc >= lines) { ...s, err: "missing" }
    else {
      val i = prog[s.pc]
      val top = s.ap-1
      if (i.op == "const") advance(s, equate(s, s.ap, -1, i.arg), s.pc+1, s.ap+1)
      else if (i.op == "dup") advance(s, equate(s, s.ap, top, 0), s.pc+1, s.ap+1)
      else if (i.op == "hash") advance(s, equate(s, s.ap, output, 0), s.pc+1, s.ap+1)
      else if (i.op == "expect") advance(s, equate(s, top, -1, i.arg), s.pc+1, s.ap)
      else if (i.op == "put") advance(s, equate(s, top, input+i.arg, 0), s.pc+1, s.ap)
      else if (i.op == "bump") advance(s, s, s.pc+1, s.ap+1)
      else if (s.cells.get(top) == empty) { ...s, err: "missing" }
      else advance(s, s, if (s.cells.get(top) != 0) i.arg else s.pc+1, s.ap)
    }
  // The host is shown one state and its answer goes to [ap] of another. They
  // differ only in a careless engine.
  pure def answer(s: Run, shown: Run, v: int): Run = {
    val asked = { ...s, asks: s.asks.append((shown.pc, shown.ap, shown.done)) }
    val old = s.cells.get(s.ap)
    if (v == 2) { ...asked, err: "refused" }
    else if (old != empty and old != v) { ...asked, err: "conflict" }
    else { ...asked, cells: s.cells.set(s.ap, v) }
  }
  pure def hinted(prog: List[Ins], s: Run): bool = s.pc < lines and prog[s.pc].hint >= 0
  // The stop address and the limit are tested before the hint.
  pure def over(s: Run, budget: int, stop: int): bool =
    s.err != "" or s.done >= budget or s.pc == stop
  pure def tick(prog: List[Ins], s: Run, budget: int, stop: int): Run =
    if (over(s, budget, stop)) s
    else {
      val t = if (hinted(prog, s)) answer(s, s, prog[s.pc].hint) else s
      if (t.err != "") t else one(prog, t)
    }

  // ---- The engine ----
  var flaw: str             // "none", or the one mistake this engine makes
  var prog: List[Ins]
  var budget: int
  var stop: int
  var inside: bool          // between a call and its exit
  var want: Run             // the definition, one tick for each step of the engine
  var mine: Run             // the state that is written back: seen at an exit
  var held: Run             // the state in registers, ahead of it by a block
  var open: int             // steps in that block
  var top: int              // what the engine believes about [ap-1], or empty
  var served: bool          // the hint at this pc has run

  // One more step of a block, on the values in registers. Whatever is not
  // plain sailing is left to a single step ("no").
  pure def quick(p: List[Ins], s: Run, known: int, f: str): { to: Run, top: int } = {
    val i = p[s.pc]
    val x = if (known != empty) known else s.cells.get(s.ap-1)
    val no = { to: { ...s, err: "no" }, top: empty }
    def go(c: int -> int, pc: int, ap: int, t: int): { to: Run, top: int } =
      { to: { ...s, cells: c, pc: pc, ap: ap, done: s.done+1, rows: s.rows.append((s.pc, s.ap)) }, top: t }
    if (i.op == "bump") go(s.cells, s.pc+1, s.ap+1, if (f == "stale") x else empty)
    else if (i.op == "const" or i.op == "dup" or i.op == "hash") {
      val v = if (i.op == "const") i.arg else if (i.op == "dup") x else look(s.cells, output)
      val old = s.cells.get(s.ap)
      if (v == empty or (f != "fresh" and old != empty and old != v)) no
      else {
        val c = s.cells.set(s.ap, v)
        go(if (i.op == "hash" and f != "hole") c.set(output, v) else c, s.pc+1, s.ap+1, v)
      }
    }
    else if (x == empty) no
    else if (i.op == "jnz") go(s.cells, if (x != 0) i.arg else s.pc+1, s.ap, x)
    else if (i.op == "expect") {
      val after = go(s.cells, s.pc+1, s.ap, x)
      if (x == i.arg) after else if (f == "late") { ...after, to: { ...after.to, err: "assert" } } else no
    }
    else if (Set(empty, x).contains(s.cells.get(input+i.arg)))
      go(s.cells.set(input+i.arg, x), s.pc+1, s.ap, x)
    else no
  }
  // What is known about [ap-1] when a block begins: nothing.
  pure def belief(p: List[Ins], pc: int, f: str): int =
    if (f == "jump" and pc > 0 and pc <= lines and p[pc-1].op == "const") p[pc-1].arg else empty

  action keep = all { flaw' = flaw, prog' = prog, budget' = budget, stop' = stop }
  // The engine only sets the pace. The definition stops by its own rules, and
  // an exit is right only where it has stopped too.
  action same = want' = want
  action onward = want' = tick(prog, want, budget, stop)
  // Between blocks the registers and the written state are the same.
  action settled(s: Run): bool =
    all { mine' = s, held' = s, open' = 0, top' = belief(prog, s.pc, flaw) }

  action call(n: int, at: int): bool = {
    val s = { ...mine, done: 0, rows: [], asks: [] }
    all {
      not(inside), mine.err == "", mine.ap+n <= room,
      settled(s), want' = s, budget' = n, stop' = at,
      inside' = true, served' = false, flaw' = flaw, prog' = prog
    }
  }
  action single = all {
    inside, open == 0, not(over(mine, budget, stop)), not(hinted(prog, mine)) or served,
    settled(one(prog, mine)), served' = false, inside' = inside, onward, keep
  }
  // The host looks at the written state, so a block ends before a hint.
  action hint = {
    val asked = answer(held, mine, prog[held.pc].hint)
    all {
      inside, not(over(held, budget, stop)), hinted(prog, held),
      open == 0 or flaw == "hint", not(served) or flaw == "again",
      held' = asked, mine' = if (open == 0) asked else mine,
      open' = open, top' = top, served' = true, inside' = inside, same, keep
    }
  }
  action join = {
    val after = quick(prog, held, top, flaw)
    all {
      inside, held.pc < lines, held.ap <= room+1,
      held.err == "" or flaw == "late",
      held.done < budget or flaw == "limit",
      held.pc != stop or flaw == "stop",
      not(hinted(prog, held)) or served,
      after.to.err != "no",
      held' = after.to, top' = after.top, open' = open+1, served' = false,
      mine' = mine, inside' = inside, onward, keep
    }
  }
  val written = if (flaw == "count" and open > 0) { ...held, done: mine.done+1 } else held
  action cut = all {
    inside, open > 0, settled(written), served' = served, inside' = inside, same, keep
  }
  action leave = all {
    inside, over(written, budget, stop),
    settled(if (flaw == "flush") { ...written, cells: mine.cells } else written),
    inside' = false, served' = false, onward, keep
  }
  // Only a careless engine has this one: a step fails, the whole block is lost.
  action drop = all {
    flaw == "undo", inside, open > 0, not(over(held, budget, stop)), not(hinted(prog, held)),
    one(prog, held).err != "",
    settled({ ...mine, err: one(prog, held).err }), inside' = false, served' = false, onward, keep
  }

  action load(f: str, p: List[Ins], arg: int, left: int, right: int): bool = {
    val s = { pc: 0, ap: 1, err: "", done: 0, rows: [], asks: [],
              cells: addresses.mapBy(a => if (a == 0) arg else if (a == input) left
                                          else if (a == input+1) right else empty) }
    all {
      flaw' = f, prog' = p, budget' = 0, stop' = lines, inside' = false, want' = s,
      mine' = s, held' = s, open' = 0, top' = empty, served' = false
    }
  }
  pure val kinds = Set(("const", 0), ("const", 1), ("dup", 0), ("expect", 0), ("expect", 1),
    ("put", 0), ("put", 1), ("hash", 0), ("bump", 0)).union(0.to(lines).map(t => ("jnz", t)))
  pure def ins(k: (str, int), h: int): Ins = { op: k._1, arg: k._2, hint: if (h > 2) -1 else h }
  // Any program of that length. Three of ten instructions have a hint.
  action start(f: str): bool = {
    nondet a = kinds.oneOf()
    nondet b = kinds.oneOf()
    nondet c = kinds.oneOf()
    nondet d = kinds.oneOf()
    nondet e = kinds.oneOf()
    nondet h = 0.to(9).oneOf()
    nondet i = 0.to(9).oneOf()
    nondet j = 0.to(9).oneOf()
    nondet k = 0.to(9).oneOf()
    nondet l = 0.to(9).oneOf()
    nondet arg = Set(0, 1).oneOf()
    nondet left = Set(empty, 0, 1).oneOf()
    nondet right = Set(empty, 0, 1).oneOf()
    load(f, [ins(a, h), ins(b, i), ins(c, j), ins(d, k), ins(e, l)], arg, left, right)
  }
  action init = start("none")
  action step = {
    nondet n = 1.to(most).oneOf()
    nondet at = 0.to(lines).oneOf()
    any { call(n, at), single, hint, join, cut, leave, drop }
  }

  val inv = inside or (mine == want and over(want, budget, stop))

  // ---- Weakened engines. Each makes one mistake that is tempting for speed. ----
  action weakLimit = start("limit")     // tests the step limit only where a block begins
  action weakStop = start("stop")       // tests the stop address only there
  action weakHint = start("hint")       // calls the host before writing registers back
  action weakAgain = start("again")     // starts an instruction over, hint included
  action weakUndo = start("undo")       // forgets the good steps before a failing one
  action weakLate = start("late")       // looks at the asserts at the end of a block
  action weakJump = start("jump")       // trusts the step before, also after a jump
  action weakStale = start("stale")     // keeps [ap-1] in a register when ap moves
  action weakFlush = start("flush")     // leaves with cells that are not written back
  action weakHole = start("hole")       // does not store a builtin cell it only read
  action weakFresh = start("fresh")     // takes the cell at ap for empty
  action weakCount = start("count")     // counts a block as one step

  pure def on(op: str, arg: int): Ins = { op: op, arg: arg, hint: -1 }
  pure def ask(op: str, arg: int, v: int): Ins = { op: op, arg: arg, hint: v }
  pure val line = [on("const", 1), on("dup", 0), on("const", 0), on("dup", 0), on("const", 1)]
  pure val asking = [on("const", 1), ask("bump", 0, 1), on("dup", 0), on("dup", 0), on("dup", 0)]
  pure val failing = [on("const", 1), on("expect", 0), on("const", 1), on("dup", 0), on("dup", 0)]
  pure val target = [on("jnz", 2), on("const", 0), on("dup", 0), on("dup", 0), on("dup", 0)]
  pure val gap = [on("const", 1), on("bump", 0), on("dup", 0), on("dup", 0), on("dup", 0)]
  pure val digest = [on("hash", 0), on("dup", 0), on("dup", 0), on("dup", 0), on("dup", 0)]
  pure val taken = [ask("const", 0, 1), on("dup", 0), on("dup", 0), on("dup", 0), on("dup", 0)]
  action try(f: str, p: List[Ins], n: int, at: int): bool = load(f, p, 1, 0, 1).then(call(n, at))
  action rest = all { settled(mine), inside' = inside, served' = served, same, keep }

  // The sound engine on the same programs: joined, cut and single steps.
  run blockTest = try("none", line, 3, 5).then(join).then(join).then(join).then(leave)
    .then(call(3, 4)).then(single).then(leave)
    .then(all { rest, assert(inv and mine.pc == 4 and mine.done == 1) })
  run hintTest = try("none", asking, 3, 5).then(join).then(cut).then(hint).then(join).then(join).then(leave)
    .then(all { rest, assert(inv and mine.asks == [(1, 2, 1)] and mine.cells.get(3) == 1) })
  run failTest = try("none", failing, 3, 5).then(join).then(cut).then(single).then(leave)
    .then(all { rest, assert(inv and mine.err == "assert" and (mine.pc, mine.done) == (1, 1)) })
  run middleTest = try("none", target, 3, 5).then(join).then(join).then(join).then(leave)
    .then(all { rest, assert(inv and mine.pc == 4 and mine.cells.get(2) == 1) })
  run gapTest = try("none", gap, 3, 5).then(join).then(join).then(cut).then(single).then(leave)
    .then(all { rest, assert(inv and mine.err == "missing" and mine.done == 2) })
  run readTest = try("none", digest, 2, 5).then(join).then(join).then(leave)
    .then(all { rest, assert(inv and mine.cells.get(output) == 11) })
  run conflictTest = try("none", taken, 1, 5).then(hint).then(single).then(leave)
    .then(all { rest, assert(inv and mine.err == "assert" and mine.done == 0) })
  // Around a loop in one block, out in its middle, and on from there.
  run roundTest = try("none", [on("const", 1), on("dup", 0), on("jnz", 0), on("dup", 0), on("dup", 0)], 5, 5)
    .then(5.reps(_ => join)).then(leave).then(call(2, 5)).then(join).then(join).then(leave)
    .then(all { rest, assert(inv and mine.rows == [(2, 5), (0, 5)] and mine.ap == 6) })

  // The shortest way to notice each mistake.
  run weakLimitTest = try("limit", line, 1, 5).then(join).then(join).then(leave).then(all { rest, assert(not(inv)) })
  run weakStopTest = try("stop", line, 2, 1).then(join).then(join).then(leave).then(all { rest, assert(not(inv)) })
  run weakHintTest = try("hint", asking, 2, 5).then(join).then(hint).then(join).then(leave)
    .then(all { rest, assert(not(inv)) })
  run weakAgainTest = try("again", asking, 2, 5).then(single).then(hint).then(hint).then(single).then(leave)
    .then(all { rest, assert(not(inv)) })
  run weakUndoTest = try("undo", failing, 2, 5).then(join).then(drop).then(all { rest, assert(not(inv)) })
  run weakLateTest = try("late", failing, 3, 5).then(join).then(join).then(join).then(leave)
    .then(all { rest, assert(not(inv)) })
  run weakJumpTest = try("jump", target, 2, 5).then(join).then(cut).then(join).then(leave)
    .then(all { rest, assert(not(inv)) })
  run weakStaleTest = try("stale", gap, 3, 5).then(join).then(join).then(join).then(leave)
    .then(all { rest, assert(not(inv)) })
  run weakFlushTest = try("flush", line, 1, 5).then(join).then(leave).then(all { rest, assert(not(inv)) })
  run weakHoleTest = try("hole", digest, 1, 5).then(join).then(leave).then(all { rest, assert(not(inv)) })
  run weakFreshTest = try("fresh", taken, 1, 5).then(hint).then(join).then(leave).then(all { rest, assert(not(inv)) })
  run weakCountTest = try("count", line, 2, 2).then(join).then(join).then(leave).then(all { rest, assert(not(inv)) })
}
