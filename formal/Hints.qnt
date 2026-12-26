// Sierra u64_safe_divmod, Cairo 2.19.0. PC is the next *check* in the
// concrete image. Pure field computations between checks are folded here.
module Hints {
  pure val p = 2^251 + 17 * 2^192 + 1
  pure val rcBound = 2^128
  pure val maxWord = 2^64 - 1
  type Case = { a: int, b: int, q: int, r: int }
  var trial: Case
  var pc: int

  pure def correct(c: Case): bool = c.q == c.a / c.b and c.r == c.a % c.b

  // The slack cell is deduced in the field, never by truncated subtraction.
  pure def guard(c: Case, k: int): bool =
    if (k == 0) c.r < rcBound
    else if (k == 4) (c.b + p - ((c.r + 1) % p)) % p < rcBound
    else if (k == 5) c.q < rcBound
    else k == 7 and ((c.b * c.q) % p + c.r) % p == c.a

  pure val checks = Set(0, 4, 5, 7)
  pure def accepts(c: Case, omit: int): bool = checks.forall(k => k == omit or guard(c,k))

  action init = all { trial' = { a: 0, b: 1, q: 0, r: 0 }, pc' = -1 }
  action propose(c: Case): bool = all { pc == -1, trial' = c, pc' = 0 }

  // An attacker chooses the pair, including field representatives that
  // satisfy reconstruction but would not fit in a range check.
  action choose = {
    nondet a = 0.to(7).union(Set(maxWord)).oneOf()
    nondet b = 1.to(7).union(Set(maxWord)).oneOf()
    val candidates = 0.to(7).union(Set(maxWord,rcBound-1,rcBound,(p+1)/2,p-1,a/b,a%b))
    nondet q = candidates.oneOf()
    nondet r = candidates.oneOf()
    propose({a:a,b:b,q:q,r:r})
  }

  action advance = all {
    checks.contains(pc), trial' = trial,
    pc' = if (not(guard(trial,pc))) -2
      else if (pc == 0) 4 else if (pc == 4) 5 else if (pc == 5) 7 else 13
  }
  action step = if (pc == -1) choose else if (checks.contains(pc)) advance
    else all { trial' = trial, pc' = pc }

  val inv = and {
    pc == -1 or pc == -2 or pc == 13 or checks.contains(pc),
    pc != 13 or correct(trial), pc != -2 or not(correct(trial)),
    checks.forall(k => pc <= k or guard(trial,k))
  }

  // A deterministic exhaustive check independent of the random run length.
  run smallTest = init.then(all {
    init,
    assert(0.to(7).forall(a => 1.to(7).forall(b =>
      0.to(7).forall(q => 0.to(7).forall(r => {
        val c = {a:a,b:b,q:q,r:r}
        accepts(c,-1) == correct(c)
      })))))
  })

  pure def exposed(c: Case, omit: int): bool =
    not(correct(c)) and not(accepts(c,-1)) and accepts(c,omit)
  run mutationsTest = init.then(all {
    init,
    assert(exposed({a:1,b:2,q:1,r:p-1},0)),
    assert(exposed({a:5,b:3,q:0,r:5},4)),
    assert(exposed({a:1,b:2,q:(p+1)/2,r:0},5)),
    assert(exposed({a:3,b:2,q:0,r:0},7))
  })
  run honestTest = init.then(propose({a:maxWord,b:1,q:maxWord,r:0}))
    .then(advance).then(advance).then(advance).then(advance)
    .then(all { init, assert(pc == 13 and inv) })
  run wrapTest = init.then(propose({a:1,b:2,q:(p+1)/2,r:0}))
    .then(advance).then(advance).then(advance)
    .then(all { init, assert(pc == -2 and inv) })
}
