# Definitions that a faster VM has to match

These Lean files say what a Cairo step, a field operation, Pedersen, EC_OP and
Blake2s are. They are written from public documents, not from the C code, so
that they can disagree with it. On top of them stand the theorems that a new
shortcut needs, and a program that answers questions from the same text.

```sh
make check-spec           # proofs, published answers, and the C library compared with the definitions
make check-spec-planted   # 18 planted mistakes, each has to be refused
```

Both need the Lean version of [lean-toolchain](../../lean-toolchain) and a C
compiler. On Linux x86-64 `make proof-tools TOOLS=lean` fetches Lean.

## You want to make something faster

| Your idea | What to do |
| --- | --- |
| Run several instructions at once | Prove one lemma: one iteration of your loop is one step. Copy `append` or `indirect` in [Shortcuts.lean](Shortcuts.lean), they are the two loops of `src/class_loop.h`. `loop_sound` and `mixed_eq` give the rest: exits, step limits and errors at the same step, next to any other shortcut |
| Reduce less often in a field formula | Write the formula as a list as in [Formulas.lean](Formulas.lean). `check` follows the bounds and refuses a step that could wrap |
| Another window or digit form for a multiple of a point | `windows`: if the parts add up to the scalar and each table entry is the multiple of its part, the sum is right. `digits_exact` does the arithmetic for signed digits, last carry included |
| Another walk for EC_OP | It must give P + mQ, and must decline when P is one of the points of `Hit`. `window_check` turns that into the comparisons for each window |
| Blake2s in lanes, or in another order | `lanes_rounds`, `rows_rounds`, `half_any_order` |
| One inversion for many divisions | `share_eq`. One zero turns all results into zero without a sign (`share_zero`), so take it out first, as `divideAll` does |

Then run `make check-spec`. A proof is about the Lean text. That the C code does
the same is compared on samples, not proven.

## The files

| File | Defines | Written from |
| --- | --- | --- |
| [Field.lean](Field.lean) | The field, inverse, shared inversion | Starknet documentation |
| [Reduce.lean](Reduce.lean) | Montgomery reduction and delayed reduction on 256-bit words | Montgomery, 1985 |
| [Curve.lean](Curve.lean) | Point addition, Pedersen, EC_OP | SEC 1, Starknet documentation, the parameters in `starkware-libs/cairo-lang`. Which inputs EC_OP refuses: `ec_op.rs` of cairo-vm 4.0.0 |
| [Blake.lean](Blake.lean) | Blake2s, and Starknet's hash of field elements | RFC 7693, Starknet documentation |
| [Step.lean](Step.lean) | One Cairo step, with every refusal | The Cairo paper, section 4, and cairo-vm 4.0.0 where the paper leaves a choice |
| [Block.lean](Block.lean), [Group.lean](Group.lean) | Fast blocks, and sums of multiples, in general | |
| [Formulas.lean](Formulas.lean), [Shortcuts.lean](Shortcuts.lean) | Worked examples from today's C code | |
| [Known.lean](Known.lean) | Published answers. They are the only test of the definitions themselves | RFC 7693, the tests of cairo-lang and cairo-vm |
| [Oracle.lean](Oracle.lean) | The program | |

## The theorems, and what each one stops

[audit.py](../audit.py) lists all names and refuses any axiom beyond the three of
Lean's own logic. The ones to know:

| Theorem | Stops a shortcut that |
| --- | --- |
| `Block.mixed_eq` | reports another state, step count or error than single steps would, at any limit or exit |
| `Block.loop_sound` | runs over an exit or a hint, or publishes other registers than it computed with |
| `Block.traced_run` | returns more or fewer trace rows than steps |
| `Shortcuts.append_exact`, `indirect_exact` | writes to a cell that is taken, reads an empty one, or trusts a pointer that moved |
| `Reduce.formula` | lets a sum pass 2^256 or a difference go below zero |
| `Reduce.reduce_unique` | clears the bits in another order and gets another word |
| `Reduce.out_eq`, `zero_iff` | hands out P for 0, or tests a number that is not reduced against 0 only |
| `Formulas.join_words`, `twice_words` | uses a formula that is not the addition or doubling of points, or whose bounds do not hold again after it |
| `Group.windows`, `digits_exact`, `digits_small` | loses a carry of signed digits or reads the wrong table entry |
| `Group.walk_some`, `other_walk`, `window_check`, `Curve.ecOp_iff` | accepts an EC_OP input that the builtin refuses, because its own walk never met the equal x |
| `Curve.pedersen_windows` | groups the parts of the hash in a way that changes the sum |
| `Blake.half_any_order`, `rows_rounds`, `lanes_rounds` | mixes in an order that matters, or shuffles rows wrongly |
| `Field.divide_iff`, `share_eq`, `share_zero`, `divideAll_eq` | proposes a wrong quotient, or lets one zero spoil the other divisions |

That P is prime is proven, not assumed.

## What is assumed

**The addition on the curve is associative.** It is the definition
`Curve.Associative`, and the theorems that use it take it as an argument:
`curve_sign`, `times_eq`, `pedersen_windows` and `ecOp_iff`. The rest of the
group law is proven: the sum stays on the curve, the order of two points does
not matter, every point has an opposite, and equal x means equal or opposite.

## What is left out

- Builtins that fill a cell when it is read, the QM31 instructions, temporary
  segments, gas and syscalls. `Step` refuses QM31 as an extension that is off.
- Hints are any function in the theorems. The program has none: put the cells that
  a hint would write into the segments.
- `limit` depends on the capacity that the caller chose, not on Cairo.
- `make check-spec` compares samples, other ones with `SEED=0x1f`: 5,000 random programs through the four loops
  of the library, 2,000 field operations, 2,000 unreduced products, 60 hashes,
  about 415 EC_OP inputs in two ways, most of them on or next to a refusal or with a base
  that shares one coordinate with one seen before, 800 Blake2s inputs.

## The program

`make build/oracle` compiles it. It reads one request per line and answers each
with one line. [Oracle.lean](Oracle.lean) lists every request.

```text
$ build/oracle
mul 3 0x10
ok 0x30
div 1 0
refused zero
run steps=2 trace=1 pc=0:0 ap=2 fp=2 seg=9/0x480680017fff8000,7,0x208b7fff7fff7ffe seg=9/1:2,0:2
ok done=2 error=none pc=0:2 ap=3 fp=2 trace=0,2,2;2,3,2 seg=0x480680017fff8000,0x7,0x208b7fff7fff7ffe seg=1:2,0:2,0x7
```

On an Apple laptop it takes 0.03 s for a run of 10,000 steps, 2 s for 100,000, and
about 70 ms for a Pedersen hash of large inputs, 35 ms for an EC_OP with a large m
and 0.02 ms for a Blake2s compression.
`lean --run` without compiling is two to thirty times slower.
