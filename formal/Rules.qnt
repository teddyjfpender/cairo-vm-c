// End-of-execution pointer rules. Two reserved temporary segments.
// Walk the rules in either order, caching completed paths. Check this
// implementation against direct substitution without caching. Offsets
// are 64-bit, endpoints are two ordinary segments of capacity four.
module Rules {
  type Addr = { seg: int, off: int }
  pure val max = 2^64 - 1
  pure val empty = {seg: 0, off: 0}
  pure val offsets = Set(0,1,2,3,4,max-1,max)
  pure val targets = Set(-3,-2,-1,0,1,2,3)
  pure def live(x: Addr): bool = x.seg == 1 or x.seg == 2
  pure def fits(x: Addr, n: int): bool =
    live(x) and x.off <= max and (n == 0 or x.off + n <= 4)

  var raw: List[Addr]
  var sizes: List[int]
  var flat: List[Addr]
  var phase: str

  action init = all {
    raw' = [empty,empty], sizes' = [0,0], flat' = [empty,empty], phase' = "new"
  }
  action supply(r: List[Addr], ns: List[int]): bool = all {
    raw' = r, sizes' = ns, flat' = flat, phase' = "resolve"
  }
  pure def plus(x: Addr, k: int): Addr = {seg: x.seg, off: x.off+k}
  // The mathematical table has either a permanent destination or exactly
  // one hop via its sibling. Self loops and mutual cycles have no solution.
  def expected(i: int): Addr =
    if (raw[i].seg == i-2) plus(raw[1-i],raw[i].off) else raw[i]

  action resolve(i: int): bool = {
    val e = raw[i]
    val j = 0-e.seg-1
    val target = if (live(e)) e
      else if (j < 0 or j > 1 or j == i) empty
      else if (live(flat[j])) plus(flat[j],e.off)
      else if (live(raw[j])) plus(raw[j],e.off)
      else empty
    val success = fits(target,sizes[i])
    all {
      flat[i] == empty, raw' = raw, sizes' = sizes,
      flat' = if (success) flat.replaceAt(i,target) else [empty,empty],
      phase' = if (not(success)) "error" else if (live(flat[1-i])) "done" else "resolve"
    }
  }
  action hold = all { raw' = raw, sizes' = sizes, flat' = flat, phase' = phase }
  action step = if (phase == "new") {
    nondet s = targets.oneOf()
    nondet t = targets.oneOf()
    nondet a = offsets.oneOf()
    nondet b = offsets.oneOf()
    nondet n = 0.to(2).oneOf()
    nondet m = 0.to(2).oneOf()
    supply([{seg:s,off:a},{seg:t,off:b}],[n,m])
  } else if (phase == "resolve") any { resolve(0), resolve(1) } else hold

  val allowed = Set(0,1).forall(i => fits(expected(i), sizes[i]))
  val inv = and {
    phase != "done" or (allowed and flat == [expected(0),expected(1)]),
    phase != "error" or (not(allowed) and flat == [empty,empty]),
    Set(0,1).forall(i => flat[i] == empty or
      (flat[i] == expected(i) and fits(flat[i],sizes[i])))
  }

  run chainTest = init.then(supply([{seg:-2,off:2},{seg:2,off:1}],[1,2]))
    .then(resolve(1)).then(resolve(0))
    .then(all { hold, assert(inv and phase == "done" and flat[0].off == 3) })
  run cycleTest = init.then(supply([{seg:-2,off:0},{seg:-1,off:0}],[0,0]))
    .then(resolve(0)).then(all { hold, assert(inv and phase == "error") })
  run overflowTest = init.then(supply([{seg:1,off:max},{seg:-1,off:1}],[0,0]))
    .then(resolve(0)).then(resolve(1)).then(all { hold, assert(inv and phase == "error") })
  run holeTest = init.then(supply([{seg:1,off:3},{seg:2,off:4}],[2,0]))
    .then(resolve(1)).then(resolve(0)).then(all { hold, assert(inv and phase == "error") })
}
