// Flat slot numbers 0..3 denote (2,off), 4..5 denote (-1,off) and
// 6..7 denote (-2,off). This is raw segmented memory, not AIR addresses.
// Values are a hole (-1), felts 0/1, or pointers tagged 10+slot.
module Memory {
  pure val empty = [-1,-1,-1,-1,-1,-1,-1,-1]
  pure val slots = 0.to(7)
  pure val values = Set(0,1,10,11,12,13,14,15,16,17)
  var cells: List[int]
  var frozen: List[int]
  var done: bool
  var op: List[int]
  var rc: int
  // The functional specification quantifies over translated pairs.
  pure def dest(i: int, a: int, b: int): int =
    if (i < 4) i else if (i < 6) i-4+a else i-6+b
  pure def translate(x: int, a: int, b: int): int =
    if (x < 10) x else 10+dest(x-10,a,b)
  pure def compatible(m: List[int], a: int, b: int): bool =
    slots.forall(i => slots.forall(j => m[i] == -1 or m[j] == -1 or
      dest(i,a,b) != dest(j,a,b) or translate(m[i],a,b) == translate(m[j],a,b)))

  action init = all {
    cells' = empty, frozen' = empty, done' = false, op' = [], rc' = 0
  }
  action assignCell(i: int, x: int): bool = all {
    not(done), op' = [i,x],
    cells' = if (cells[i] == -1) cells.replaceAt(i,x) else cells,
    frozen' = if (frozen[i] == -1) frozen.replaceAt(i,x) else frozen,
    rc' = if (cells[i] == -1 or cells[i] == x) 0 else 5, done' = false
  }
  // Independent implementation builds a tentative image. Never publish a
  // prefix if the last transfer discovers a conflicting assignment.
  action finish(a: int, b: int): bool = {
    val r = [0,1,2,3,a,a+1,b,b+1]
    val staged = [0,1,2,3,6,7,4,5].foldl({ok: true, mem: empty}, (s,i) => {
      val k = r[i]
      val x = translate(cells[i],a,b)
      if (x == -1) s else {
        ok: s.ok and (s.mem[k] == -1 or s.mem[k] == x),
        mem: s.mem.replaceAt(k,x)
      }
    })
    all {
      not(done), op' = [8,a,b], done' = staged.ok, frozen' = frozen,
      rc' = if (staged.ok) 0 else 5, cells' = if (staged.ok) staged.mem else cells
    }
  }
  action stutter = all {
    done' = done, op' = op, cells' = cells, frozen' = frozen, rc' = rc
  }
  action step = if (done) stutter else {
    nondet i = slots.oneOf()
    nondet x = values.oneOf()
    nondet a = 0.to(2).oneOf()
    nondet b = 0.to(2).oneOf()
    nondet choice = 0.to(6).oneOf()
    if (choice == 0) finish(a,b) else assignCell(i,x)
  }
  val inv = if (op.length() == 3) {
    val a = op[1]
    val b = op[2]
    and {
      done == compatible(frozen,a,b), rc == (if (done) 0 else 5),
      if (done) and {
        slots.forall(i => frozen[i] == -1 or cells[dest(i,a,b)] == translate(frozen[i],a,b)),
        slots.forall(j => cells[j] == -1 or (j < 4 and slots.exists(i =>
          frozen[i] != -1 and dest(i,a,b) == j and translate(frozen[i],a,b) == cells[j])))
      } else cells == frozen
    }
  } else cells == frozen and not(done) and
    (if (op.length() == 0) rc == 0 else rc == (if (frozen[op[0]] == op[1]) 0 else 5))

  run retryTest = init.then(assignCell(4,0)).then(assignCell(4,0)).then(assignCell(4,1))
    .then(all { stutter, assert(inv and rc == 5 and cells[4] == 0) })
  run lateConflictTest = init.then(assignCell(5,1)).then(assignCell(6,1)).then(assignCell(7,0))
    .then(finish(0,0)).then(all { stutter, assert(inv and rc == 5 and cells[0] == -1) })
    .then(finish(2,0)).then(all { stutter, assert(inv and done and cells[3] == 1) })
  run aliasTest = init.then(assignCell(0,14)).then(assignCell(5,16)).then(assignCell(7,14))
    .then(finish(1,1)).then(all { stutter, assert(inv and done and cells[0] == 11 and cells[2] == 11) })
}
