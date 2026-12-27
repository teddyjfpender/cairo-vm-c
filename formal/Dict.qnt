// Cairo 1 Felt252Dict (one dictionary, single-cell felt values).
// Compare source ownership and the CASM squash loop with direct replay.
// "reject" denotes an invalid history, not a promised C hint error code.
module Dict {
  type Entry = { id: int, key: int, old: int }
  type Row = { id: int, key: int, old: int, fresh: int }
  pure val empty = { id: -1, key: 0, old: 0 }
  pure val cap = 4

  var phase: str
  var issued: int
  var pending: Entry
  var rows: List[Row]
  var cursor: List[int]

  action init = all {
    phase' = "owned", issued' = 0, pending' = empty, rows' = [], cursor' = []
  }
  action status(nextPhase: str): bool = all {
    phase' = nextPhase, issued' = issued, pending' = pending, rows' = rows, cursor' = cursor
  }

  // EntryInit proposes the old word. A successful open alone cannot
  // certify it. Finalize is what fills the third cell of the access.
  action take(k: int, guess: int): bool =
    if (phase != "owned") status("reject")
    else all {
      issued < cap, phase' = "pending", issued' = issued + 1,
      pending' = { id: issued, key: k, old: guess }, rows' = rows, cursor' = cursor
    }

  // Destruct<Entry> finalizes to zero and destructs the returned dictionary.
  action finish(id: int, v: int, destroy: bool): bool =
    if (phase != "pending" or id != pending.id) status("reject")
    else all {
      phase' = if (destroy) "checking" else "owned",
      issued' = issued, pending' = empty, cursor' = cursor,
      rows' = rows.append({ id: id, key: pending.key, old: pending.old,
                            fresh: if (destroy) 0 else v })
    }

  // Before Cairo 1.0.0-rc0 one hint read or wrote the whole access, without
  // an open entry. A read proposes one word as both old and new. A write
  // proposes only the old word. The squash is the same.
  action access(k: int, guess: int, v: int): bool =
    if (phase != "owned") status("reject")
    else all {
      issued < cap, phase' = phase, issued' = issued + 1, pending' = pending,
      rows' = rows.append({ id: issued, key: k, old: guess, fresh: v }), cursor' = cursor
    }
  action read(k: int, guess: int): bool = access(k, guess, guess)
  action write(k: int, guess: int, v: int): bool = access(k, guess, v)

  action squash = status(if (phase == "owned") "checking" else "reject")

  // An arbitrary proposed access index represents the first index of a
  // key, or the next index derived from the checked delta plus one.
  // There is no visited bitset in the transition. Order and count must
  // suffice to enforce exact coverage.
  def validNext(i: int): bool =
    if (not(rows.indices().contains(i))) false
    else if (cursor.length() == 0) rows[i].old == 0
    else {
      val j = cursor[cursor.length()-1]
      if (rows[i].key == rows[j].key) i > j and rows[i].old == rows[j].fresh
      else rows[i].key > rows[j].key and rows[i].old == 0
    }
  action visit(i: int): bool =
    if (phase != "checking" or not(validNext(i))) status("reject")
    else all {
      phase' = phase, issued' = issued, rows' = rows, pending' = pending,
      cursor' = cursor.append(i)
    }
  action publish = status(if (phase == "checking" and cursor.length() == rows.length())
                          "sealed" else "reject")

  // A direct dictionary ignores the witness cursor entirely.
  pure def replay(xs: List[Row], k: int): int =
    xs.foldl(0, (v, r) => if (r.key == k) r.fresh else v)

  val linear = and {
    issued == rows.length() + (if (pending.id == -1) 0 else 1),
    pending.id == -1 or pending.id == rows.length(),
    rows.indices().forall(i => rows[i].id == i)
  }
  val accepted = and {
    pending.id == -1,
    cursor.foldl(Set(), (seen, i) => seen.union(Set(i))) == rows.indices(),
    rows.indices().forall(i => rows[i].old == replay(rows.slice(0,i), rows[i].key)),
    Set(0,1).forall(k => replay(rows, k) == replay(cursor.foldl([], (xs, i) => xs.append(rows[i])), k))
  }
  val inv = and {
    linear,
    phase == "reject" or ((phase == "pending") == (pending.id != -1)),
    cursor.foldl(Set(), (seen, i) => seen.union(Set(i))).size() == cursor.length(),
    phase != "sealed" or accepted
  }

  action step = {
    nondet k = Set(0,1).oneOf()
    nondet v = Set(0,1,2).oneOf()
    nondet i = 0.to(cap).oneOf()
    if (phase == "owned") any {
      take(k, v), take(k, replay(rows, k)), squash,
      read(k, v), read(k, replay(rows, k)),
      write(k, i, v), write(k, replay(rows, k), v)
    } else if (phase == "pending") any {
      finish(pending.id, v, false), finish(i, v, false),
      finish(pending.id, 0, true), squash, take(k,v)
    } else if (phase == "checking" and cursor.length() < rows.length())
      any { visit(i), visit(cursor.length()), publish }
    else if (phase == "checking") publish
    else status(phase)
  }

  run interleaveTest = init
    .then(take(1,0)).then(finish(0,2,false))
    .then(take(0,0)).then(finish(1,1,false))
    .then(take(1,2)).then(finish(2,2,false))
    .then(squash).then(visit(1)).then(visit(0)).then(visit(2)).then(publish)
    .expect(phase == "sealed" and inv)
  run destroyTest = init.then(take(1,0)).then(finish(0,1,false))
    .then(take(1,1)).then(finish(1,2,true)).then(visit(0)).then(visit(1)).then(publish)
    .expect(phase == "sealed" and rows[1].fresh == 0 and inv)
  run oldAccessTest = init.then(read(1,0)).then(write(1,0,2)).then(take(0,0))
    .then(finish(2,1,false)).then(read(1,2)).then(squash)
    .then(visit(2)).then(visit(0)).then(visit(1)).then(visit(3)).then(publish)
    .expect(phase == "sealed" and rows[0].fresh == 0 and rows[3].fresh == 2 and inv)
  run forgedReadTest = init.then(write(1,0,2)).then(read(1,1)).then(squash)
    .then(visit(0)).then(visit(1)).expect(phase == "reject")
  run forgedWriteTest = init.then(write(1,2,2)).then(squash).then(visit(0))
    .expect(phase == "reject")
  run oldOpenTest = init.then(take(0,0)).then(read(0,0)).expect(phase == "reject")
  run emptyTest = init.then(squash).then(publish).expect(phase == "sealed" and inv)
  run reopenTest = init.then(squash).then(publish).then(take(0,0))
    .expect(phase == "reject" and issued == 0)
  run badIndexTest = init.then(take(0,0)).then(finish(0,0,false))
    .then(squash).then(visit(1)).expect(phase == "reject")
  run staleTest = init.then(take(1,0)).then(finish(0,1,false))
    .then(take(1,1)).then(finish(0,2,false)).expect(phase == "reject" and linear)
  run duplicateCloseTest = init.then(take(0,0)).then(finish(0,0,false))
    .then(finish(0,1,false)).expect(phase == "reject" and linear)
  run unclosedTest = init.then(take(0,0)).then(squash).expect(phase == "reject")
  run doubleOpenTest = init.then(take(0,0)).then(take(1,0)).expect(phase == "reject")
  run forgedOldTest = init.then(take(0,1)).then(finish(0,0,false)).then(squash)
    .then(visit(0)).expect(phase == "reject")
  run brokenChainTest = init.then(take(0,0)).then(finish(0,2,false))
    .then(take(0,1)).then(finish(1,0,false)).then(squash)
    .then(visit(0)).then(visit(1)).expect(phase == "reject")
  run duplicateVisitTest = init.then(take(0,0)).then(finish(0,0,false))
    .then(take(1,0)).then(finish(1,0,false)).then(squash)
    .then(visit(0)).then(visit(0)).expect(phase == "reject")
  run outOfOrderTest = init.then(take(1,0)).then(finish(0,2,false))
    .then(take(0,0)).then(finish(1,1,false)).then(squash)
    .then(visit(0)).then(visit(1)).expect(phase == "reject")
  run omittedTest = init.then(take(0,0)).then(finish(0,0,false))
    .then(squash).then(publish).expect(phase == "reject")
}
