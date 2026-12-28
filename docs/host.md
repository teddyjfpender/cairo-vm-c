# Embedding interface 3

[include/engine.h](../include/engine.h) runs one Starknet entry point and everything it calls. It decodes syscalls, charges gas, keeps the call stack
and undoes failed calls. Your program, the *host*, answers typed questions about its state and gets one receipt. Start with
[examples/echo.c](../examples/echo.c), which `make example` runs. To run whole transactions, go on with [executor.md](executor.md). [Rust](../bindings/rust/README.md) has a safe interface with the same names.

## Concepts

- **Engine**: tables shared by everything. **Class**: compiled code. Neither changes, so threads share them. Classes of every Cairo 1 compiler
  from 1.0.0-alpha.6 on load. What cannot run is refused here with its position and reason, never in a call. [hints.md](hints.md) has the hints.
- **Worker**: the memory for one running transaction call. One per thread. It works for any class.
- **Rules**: a constant table of prices and protocol limits, for example [examples/starknet_0_14_4.h](../examples/starknet_0_14_4.h). The library itself knows no version.
- **Callbacks**: the questions the library cannot answer itself. All but the ones you need may be NULL.
- **Request** and **receipt**: one call in, one result out. Nothing is ever written to your state.

**Cairo 0.** Compile an old class with `cvm_legacy_compile` and run it with `CVM_BY_STEPS`. Its hints are Python text, which the library never reads: your
loader turns each one that it knows into a `CvmLegacyHint` and refuses the class otherwise. [tests/legacy](../tests/legacy/README.md) has such a loader in
Python and says what it checks. Old and new classes call each other in one `cvm_worker_call`.

## Life of a call

1. `cvm_worker_call` checks the request and rules. A mistake gives `CVM_BAD_REQUEST` and nothing runs; `failure.field` names the field.
2. A call starts in this order: class of the address (not asked for the outermost call), depth, class code, entry point, entry charge. An unknown
   entry point panics with `ENTRYPOINT_NOT_FOUND`; less gas than the entry charge panics with `Out of gas`. Both use 0 gas.
3. The machine for this depth is cleared, bound to the class and run. It gets its gas minus the entry charge.
4. At a syscall the library counts it, reads the whole request, compares the gas in the packet with the price, charges, acts and writes the answer. A
   malformed request ends the transaction even if gas is short.
5. A nested call gets all gas that its caller has left and repeats steps 2 to 7 one level deeper.
6. Writes, deployments and class changes go to one journal in the worker. Reads see it first and ask the host only for a value that is not there. The
   host is asked at most once per slot, contract, class and block.
7. When a call returns, its return shape and builtin pointers are checked. If it panicked, the journal goes back to where the call began, its events
   and messages are dropped, and the caller gets the failure words followed by `ENTRYPOINT_FAILED`. The caller pays the gas used and may go on.
8. After the outermost call the receipt is complete, and on `CVM_RETURNED` the host makes the changes. A host with its own journal (Blockifier's
   cached state, for example) keeps it: it is only read during the call and gets the surviving changes once, here.

## What zero means

Set each struct to zero, then fill it. What you forget is then refused before the first step (`CVM_BAD_REQUEST`), or it stops the contract that
asks for it without a verdict (`CVM_UNSUPPORTED`), and `failure.field` has its name. Some fields can truly be zero, and the library cannot tell. They
are the last row: check those yourself, or a contract may be judged by a zero that you did not mean.

| Field | Zero or NULL |
| --- | --- |
| `rules`, `rules.*`, `rules.syscalls[].base` | Refused. No price or limit is a plain zero: "no such syscall or builtin" is `CVM_NO_PRICE`, "costs nothing" is `CVM_FREE`, "no limit" is a large number, "not rounded" is 1 |
| `rules.syscalls[].item` | Refused for Deploy, MetaTxV0, SendMessageToL1 and Keccak, which have items. Must be zero for all others |
| `code.image`, `code.metering`, `mode`, `kind`, `contract` | Refused. Nothing can be deployed at address zero |
| `args`, `tx.signature`, `tx.paymaster`, `tx.deployment`, `tx.proof_facts` | Refused, unless the count is 0 too: the empty list |
| `tx.version`, `tx.bounds`, `tx.bound_count` | Refused when only one of them is zeroed in a version 3 transaction. All three zero is a transaction of version 0. Version 0 with three bounds is Starknet's default view, if nothing else is set |
| `tx.chain_id`, `tx.bounds[].resource` | Refused |
| `host` | `CVM_UNSUPPORTED` when a contract needs one of the callbacks. The same for each callback that is NULL, but `witness` is optional |
| `selector` | `CVM_UNSUPPORTED`. A constructor needs none, and Cairo 0 permits a zero selector |
| `gas` | `CVM_UNSUPPORTED`, unless the class is metered by steps |
| `steps` | `CVM_UNSUPPORTED` when a class metered by steps is called |
| `block` | `CVM_UNSUPPORTED` when a contract calls GetExecutionInfo or GetBlockHash |
| `block.number` | `CVM_UNSUPPORTED` when a contract calls GetBlockHash. **GetExecutionInfo shows the zero**, which is true for the first block |
| `tx` | `CVM_UNSUPPORTED` when a contract calls GetExecutionInfo or MetaTxV0 |
| `seed` | `CVM_UNSUPPORTED` when a contract needs a random point |
| `class_hash`, `flags`, `code.shown` | No hash in the receipt, no option, a class that is shown what most are shown |
| `count`, `caller`, `block.timestamp`, `block.sequencer`, `tx.account`, `tx.max_fee`, `tx.signature_count`, `tx.hash`, `tx.nonce`, `tx.tip`, `tx.paymaster_count`, `tx.nonce_da_mode`, `tx.fee_da_mode`, `tx.deployment_count`, `tx.proof_fact_count`, `tx.bounds[].max_amount`, `tx.bounds[].max_price` | **Can be the truth.** The contract sees the zero or the empty list |

In `CvmLimits` zero is the default. A callback that says `CVM_HOST_OK` must have written its answer, also if that is zero: the library looks whether it
did, and `CVM_HOST_FAILED` says which callback did not. In Rust the structs above have no `Default`, so a forgotten field does not compile.
`tests/given.c` sets every field to zero, one at a time, and `make check` compares its answers with this table.

**Transactions.** A contract sees one of two forms. With `bounds` it is the form of version 3: `max_fee` is 0 and every list is a pair of pointers, also an
empty one. The default view, a call outside any transaction, uses this layout with version 0. Without `bounds` it is the form of versions 0, 1 and 2: the signature is a pair of pointers and everything after `nonce` is zero. The
library refuses a transaction that has something of both, an unknown version, and fewer than two bounds. What to fill in:

| Running | `version` | `account`, `signature`, `nonce` | `bounds` and what follows |
| --- | --- | --- | --- |
| Invoke or declare, or deploy account, version 3 | 3 | its own | its own |
| The same, version 0, 1 or 2 | its own | its own | none, but `max_fee` |
| L1 handler | 0 | the called contract, none, its own | none, `max_fee` 0 |
| A view call in Starknet's default context | 0 | zero, empty, zero | three bounds (L1 gas, L2 gas, L1 data) with amount and price pairs (0, 1), (10000000000, 0), (0, 1). Both DA modes are 1. Other fields except the chain ID are empty or zero |
| A simulation of any of these | plus 2^128 | the same | the same |
| MetaTxV0 inside any of these | the library fills in all but the hash | | |

`code.shown` is for the few old account classes that Starknet shows something else than the rest when the transaction has version 3:
`CVM_SHOW_VERSION_1`, version 1 with the bounds of version 3, or `CVM_SHOW_TWO_BOUNDS`, only the first two bounds. The constants of a protocol version list
these classes (`v1_bound_accounts_cairo1`, `data_gas_accounts`). Version 1 is shown only up to `v1_bound_accounts_max_tip`: compare the tip before you set
the flag. An older transaction, and everything inside MetaTxV0, is shown as it is whatever the flags say.

## Statuses, limits and metering

| Status | Meaning | What the host does |
| --- | --- | --- |
| `CVM_RETURNED` | Success | Apply the changes |
| `CVM_PANICKED` | The outermost contract failed; `result` has its words | Revert, charge from the receipt |
| `CVM_ENDED` | A protocol rule stopped the whole transaction; no contract can catch this | Revert, charge from `failure` |
| `CVM_UNSUPPORTED` | This library gives no verdict | Run the same call on your other VM |
| `CVM_HOST_FAILED` | A callback failed or gave a value out of range | Handle your own error; try again or stop |
| `CVM_BAD_REQUEST` | Wrong use | Fix the calling code. `failure.field` says where |

Whenever the library is not certain what Starknet would do, it answers `CVM_UNSUPPORTED`, never a contract failure. `failure.reason` is precise;
`cvm_status_text` and `cvm_reason_text` say what to do. After the last four the receipt has `status`, `failure` and the call records for an
error trace. Counts of calls still open at the stop are incomplete. Only `CVM_ENDED` also preserves the ordered access log.
Every entry in that log has `undone` set and `apply` clear. The OS needs the old value of a slot even when a write to it was undone.

Limits come in two kinds. Protocol limits give `CVM_ENDED`: depth and events (`CvmRules`), steps of all steps-metered calls together
(`request.steps`). Limits of this library give `CVM_UNSUPPORTED`: steps of all calls, memory, records and segment sizes (`CvmLimits`). Gas is neither:
`Out of gas` is a failure that a caller can catch.

If a constructor called by Deploy fails for any reason, the transaction ends, as in Starknet; an outermost constructor panics normally. Constructors are
found by their kind, whatever their selector. A class without one deploys only without arguments. A Cairo error
at any depth (failed assertion, bad address, wrong builtin) also ends the transaction.

A gas-metered class pays with the Sierra gas counter. A steps-metered one (Starknet: Sierra older than 1.7.0) starts with `rules.steps_call_gas`,
costs its caller no gas and takes its steps from `request.steps`; every call below it is steps-metered too. Gas-metered calls do not debit
`request.steps`. If a child exhausts a supplied step budget, the gas-metered caller must stop before its next instruction. Entry charge and syscall prices apply to the gas counter in both cases.

## How far the limits reach

The library takes its memory from the C heap. Built on Linux with `-DCVM_USE_MMAP`, it takes reservations of 8 MiB or more from `mmap` instead, whose pages
need no clearing, and falls back to `calloc` if that fails. Destroy the worker to give its pages back.

A worker reserves its memory before the call, so that nothing is allocated while a contract runs. The defaults fit calls of usual size, not the largest
that Starknet allows: 1,110,000,000 gas, or 10,000,000 steps for old classes. A call that needs more gets `CVM_WHY_LIMIT`, and `failure.field` has the
name of the limit, such as `limits.stack`. `cvm_large_limits` are for these calls:

| What one contract call can do | Default | `cvm_large_limits` | Limit |
| --- | --- | --- | --- |
| Compute or hash with Pedersen, Poseidon or Keccak | about 80,000 steps, which is 10 to 20 million gas | all gas and steps | `stack`, `builtin_cells` |
| Make arrays and dictionaries | about 110 | about 1,000 | `segments` |
| Fill one array or dictionary | 8,192 felts, a dictionary 3 for each access | 65,536 | `cells` |
| Hash with Blake2s | 1,024 blocks | 8,192 | `cells` |

So there are still calls that Starknet can run and this library cannot. A node needs its other VM for them.

Keep a worker with the defaults for each thread. After `CVM_WHY_LIMIT`, run the call again on a worker that you make with `&cvm_large_limits`, and
destroy that one afterwards: it reserves about 5 GB of address space for each depth, and what a call touches stays in memory, up to some gigabytes. If you
want no such calls in this process, go to your other VM at once.

**Writing behind an array.** A class can write behind the end of an array that it was given. Starknet lets it go on, and looks only when it is done:

| Array | At the end |
| --- | --- |
| The program | The transaction ends: `CVM_WHY_VM` with the error `CVM_ADDRESS`. Starknet looks at this first |
| Cairo 0: calldata, signature, transaction info, the result of a call | The same, but Starknet looks at this last. If the class does something else wrong, that is the reason |
| Cairo 1: calldata, the result of a call | Nothing. The call goes through, and cells that nobody touched there are holes |
| The segment of the return address | Nothing |

So the steps, and the fee that is made from them, are those of the whole run. A write through the frame pointer of the caller fails at once, as it is no pointer
in Starknet. Each array may grow to `limits.cells`, the program by as many. Beyond that the call gets `CVM_WHY_LIMIT`.

Four things differ, and compilers make none of them. The execution info of a Cairo 1 class is eight segments in Starknet and one here, because every
account reads it and seven more segments would cost each of them. A write behind it, or a comparison in it that fails, gets `CVM_WHY_RETURN` and no verdict. A *read*
behind one of its parts finds the next part here, and fails in Starknet. A write behind the builtin prices gets `CVM_WHY_PRICE`.
A syscall of a Cairo 0 class whose array begins in the code and ends in what the class wrote behind it gets `CVM_WHY_RETURN`.
After a write behind a SHA state the next state lies behind that cell, while Starknet writes it to where the last state ended.

```text
status = cvm_worker_call(worker, &request, &receipt);
if (status == CVM_UNSUPPORTED && receipt.failure.reason == CVM_WHY_LIMIT) → a worker with &cvm_large_limits, the same request
```

`make check-starknet` runs calls that use up all gas or steps with the large limits, and compares them with Starknet's implementation.

## Callbacks

| Callback | Asked when | Answer | `NONE` means |
| --- | --- | --- | --- |
| `storage` | First read of a slot that was not written in this call | Value; write 0 if there is none | not allowed |
| `class_hash` | First use of an address, except the outermost | Class hash; write 0 if there is no contract | not allowed |
| `class_code` | First use of a class hash, also by Deploy and ReplaceClass | Image, metering, `shown` | Undeclared: ends |
| `block_hash` | GetBlockHash after the lag check | Hash | not allowed |
| `deploy_address` | Deploy | Address, never 0; `cvm_deploy_address` has Starknet's formula | not allowed |
| `meta_tx` | MetaTxV0 | The hash of the version 0 invoke. `info` already has the version (0, or 2^128 if `tx` has that simulation bit), account, signature and chain id; nonce and fee are 0 | not allowed |
| `secp` | A curve syscall except GetXy, and except New at infinity. Coordinates were checked to be below the prime | Point | Not on the curve, or no such x |
| `witness` | A call that ran has ended, successfully or not | Nothing. For tests and debuggers | not allowed |

- Every callback gets `context` first and returns `CVM_HOST_OK`, `NONE`, `CANNOT` or `FAIL`. `CANNOT` gives `CVM_UNSUPPORTED`; `FAIL`, any other
  number, a forbidden `NONE`, an answer out of range or none at all gives `CVM_HOST_FAILED`. `failure.field` names the callback, as in `host.storage`.
- Answer `CANNOT` for a class that the relevant compiler refused or one requiring rules the host cannot supply.
- Arguments are lent until the callback returns. Images must stay valid until `cvm_worker_call` returns, not longer.
- No `longjmp`, C++ exception or Rust panic may leave a callback: catch it, return `CVM_HOST_FAIL`, raise it again after `cvm_worker_call`. Using the
  same worker inside a callback gives that inner call `CVM_BAD_REQUEST` and changes nothing. Another worker is fine.

## Syscalls

A packet is `[selector, gas, request...]` and the answer `[gas left, 0, answer...]` or `[gas left, 1, start, end]` with the failure words. The
selector is the name as a short string. *Price* is Starknet 0.14.4's full price, base + item × count; the debit is the price minus `syscall_prepaid`
(10,000), which compiled code has already paid. All syscalls answer `Out of gas` with the gas unchanged when the debit is not covered; the last
columns list what else can go wrong. Only the four syscalls with a second price below may have one in the rules.

| Syscall | Request → answer | Price | Caller can catch | Ends the transaction |
| --- | --- | ---: | --- | --- |
| StorageRead | domain, key → value | 24,070 | | domain ≠ 0, key ≥ 2^251 |
| StorageWrite | domain, key, value → | 59,970 | | same |
| EmitEvent | keys span, data span → | 10,000 | | event limits |
| CallContract | address, selector, args span → result span | 91,360 | child's words; `Invalid argument` for `__execute__` if `rules.call_execute` is `CVM_FORBIDDEN` | no contract, no class, depth; another address while validating |
| LibraryCall | class hash, selector, args span → result span | 88,660 | child's words | no class, depth |
| Deploy | class hash, salt, args span, from zero (0/1) → address, result span | 147,120 + 4,850 per argument | | constructor failed, arguments without constructor, address in use, no class, depth; validating |
| ReplaceClass | class hash → | 10,000 | | no class |
| GetClassHashAt | address → class hash or 0 | 10,000 | | validating |
| GetBlockHash | number → hash | 10,810 | `Block number out of range` if number > current − lag | number ≥ 2^64; too recent while validating |
| GetExecutionInfo | → pointer | 11,240 | | |
| SendMessageToL1 | to, payload span → | 12,770 + 600 per felt | | to ≥ 2^160, unless `rules.any_l1_address` is `CVM_ALLOWED` |
| MetaTxV0 | address, selector, args span, signature span → result span | 168,550 + 4,850 per argument | child's words; `Invalid argument` if not `__execute__` | as CallContract; validating |
| Keccak | span of 64-bit words → low, high | 10,000 + 165,137 per round | `Invalid input length` unless a multiple of 17; `Out of gas` for the rounds after the base was charged | word ≥ 2^64, checked before the length |
| Sha256ProcessBlock | state pointer, block pointer (16) → state pointer (8) | 839,995 | | word ≥ 2^32 |
| Sha512ProcessBlock | same with 64-bit words | 2,413,810 | | word ≥ 2^64 |
| Secp256k1New / r1 | x, y (each low, high) → 0, point or 1, 0 | 46,950 / 59,830 | `Invalid argument` if x or y ≥ prime | half ≥ 2^128 |
| …GetPointFromX | x, odd (0/1) → 0, point or 1, 0 | 40,500 / 53,380 | same | same, odd > 1 |
| …Add | point, point → point | 42,030 / 62,490 | | unknown point |
| …Mul | point, scalar → point | 8,142,650 / 13,510,870 | | unknown point, half ≥ 2^128 |
| …GetXy | point → x, y | 20,470 / 20,670 | | unknown point |

- GetExecutionInfo versions 1, 2 and 3 have one selector: each struct is a prefix of the next, so the library always builds the longest, once per
  call: `{block, tx, caller, contract, selector}`, `{number, timestamp, sequencer}` and `{version, account, max_fee, signature span, hash, chain_id,
  nonce, bounds span, tip, paymaster span, nonce_da_mode, fee_da_mode, deployment span, proof_facts span}`. While validating, the library shows the
  contract block number and timestamp rounded down to `validate_block_unit` and `validate_time_unit`, and sequencer 0. The host always passes the
  real block, which the lag check needs.
- Bad pointers and spans end the transaction; two equal felts are an empty span. LibraryCall keeps caller and contract and changes only the class. A
  constructor's caller is the deployer. MetaTxV0's caller is 0. Deploy without a constructor makes a call record with 0 steps and no entry charge.
- Curve points are pointers without memory behind them. A contract can pass on only those that it got in the same call and for the same curve.
- An unknown selector, or one whose base price is `CVM_NO_PRICE`, gives `CVM_UNSUPPORTED`. So does a program that reads a builtin price that is
  `CVM_NO_PRICE` or lies behind the seven known ones, with `CVM_WHY_PRICE`: it was compiled for a newer protocol version. One that writes a number there
  itself gets the same answer, however it ends.
- `mode` `CVM_VALIDATE` turns on the rules marked validating; for Deploy only if `rules.validate_deploy` is `CVM_FORBIDDEN`.

## Receipt

| Field | Exact definition |
| --- | --- |
| `gas_used`, `gas_left` | Gas given minus the final counter; the sum is `request.gas`. 0 used if the outermost call is steps-metered |
| `steps` | Cairo instructions executed, without anything for the Starknet OS |
| `builtins[k]` | Used cells of the builtin's segment, divided by cells per instance and rounded up: range_check and range_check96 1, pedersen 3, bitwise 5, poseidon 6, ec_op, add_mod and mul_mod 7. range_check96 cells that a failed circuit left empty count, up to the pointer that the program returns. Segment arena: cells beyond the 3 initial ones, divided by 3 |
| `blakes` | Blake2s instructions executed |
| `holes` | Over all segments that are no builtin and have a touched cell: cells up to the last written one that were not touched. See below |
| `syscalls[k].count` | Requests with this selector, also those that got a failure answer. Keccak: successful ones only |
| `syscalls[k].items` | Arguments, payload felts or Keccak rounds, for requests that passed the gas check |
| `own` / `total` / `by_steps` | One call without its children / all calls that ran, undone ones too / the steps-metered ones among them |
| `accesses` | Every read, write, GetClassHashAt, deployment, class change and block hash, over the whole tree in order. Undone entries stay, with `undone` 1, because fees and block limits count them. Contracts that were only called are in the call records. `apply` is 1 for the changes that the host has to make, in order |
| `events`, `messages` | Only those that no failure dropped, in order: the index is Starknet's order number |
| `cvm_call_at(i)` | All calls in order of their start, a parent before its children. `result` holds the call's own words, without `ENTRYPOINT_FAILED`. A call that failed before its first step has 0 `gas_used` |
| `failure.gas_left` | `request.gas`, then the counter right after the charge of each syscall by a gas-metered call, and again after each gas-metered constructor that Deploy ran: the basis for the fee of an ended transaction. The entry charge alone does not move it |
| `failure.steps` | Steps taken from `request.steps` |
| `failure.call`, `depth`, `pc`, `class_hash`, `contract`, `syscall` | The innermost open call and where it stood. `call` is `CVM_NO_CALL` if none was open |
| `failure.refused` | The call that was wanted and never began: address, class, selector, and the syscall that wanted it. `kind` is 0 if there was none |
| `failure.cell`, `failure.value` | What was wrong: a cell of the syscall's request and its felt, the size of an event, or an undeclared class. The comment in the header lists them |
| `pc`, `frames` of a call record | Where an open call stood, and the call instruction of each open Cairo function, innermost first, at most 20. Metered by gas or by steps |

**Holes.** Touched are: dst, op0, op1 and the instruction word of every step; what Blake writes; the program with
its trailer; the entry arguments, but not the saved frame pointer and stop address; builtin prices; calldata; execution info; results of successful
nested calls. A segment arena is a builtin, its info segment is not. Failure words and SHA states are touched only if the program reads them.

Marking costs about 80 instructions per step, 55% more in a loop of plain arithmetic, so gas-metered calls count holes only with
`CVM_COUNT_HOLES`; without it `holes` is `CVM_NOT_COUNTED`, also in a sum that has such a call. Steps-metered calls always count, since their fee needs it. Marking lives in a second copy of the loop,
compiled from the same source, so the normal loop has no test for it.

## Three stories

Joined, the blocks are one C file. (a) A leaf ERC-20 transfer needs one callback.

```c
#include "engine.h"
#include "starknet_0_14_4.h"
#include "node.h"      /* yours: my_slot, my_class_hash, my_class_code, my_change */
static int storage(void *db, const Felt *contract, const Felt *key, Felt *value)
{
    return my_slot(db,contract,key,value) ? CVM_HOST_OK : CVM_HOST_FAIL;
}
CvmStatus transfer(CvmWorker *w, const CvmClass *token, const Felt *address, const Felt args[3], void *db)
{
    CvmCallbacks host = {0};
    CvmRequest call = {0};
    CvmReceipt r;
    host.context = db;
    host.storage = storage;
    call.rules = &starknet_0_14_4;
    call.host = &host;
    call.code.image = token;
    call.code.metering = CVM_BY_GAS;                /* Sierra 1.7 or later */
    call.mode = CVM_EXECUTE;
    call.kind = CVM_EXTERNAL;
    call.contract = *address;
    felt_parse(&call.selector,"0x83afd3f4caedc6eebf44246fe54e38c95e3179a5ec9ea81740eca5b482d12e");
    call.args = args;                               /* to, amount low, amount high */
    call.count = 3;
    call.gas = 10000000;
    return cvm_worker_call(w,&call,&r);             /* r: gas used, writes, events */
}
```

(b) A shop calls a bank. The bank writes a slot and panics with `NO MONEY`. The shop gets the words `NO MONEY` and `ENTRYPOINT_FAILED`, writes a slot
of its own and returns. The host has no part in the undo and sees this.

```c
int shop_went_on(const CvmWorker *worker, const CvmReceipt *r)
{
    const CvmCall *bank = cvm_call_at(worker,1);
    return r->status == CVM_RETURNED && r->calls == 2 &&
        bank->parent == 0 && bank->status == CVM_PANICKED && bank->result_count == 1 &&
        r->access_count == 2 &&                     /* one write of each */
        r->accesses[0].call == 1 && r->accesses[0].undone && !r->accesses[0].apply &&
        r->accesses[1].call == 0 && r->accesses[1].apply;
}
```

(c) A node runs `__execute__` on its own state. `call` has the fields of (a) and also `block`, `tx` and `seed`.

```c
CvmStatus execute(CvmWorker *w, CvmRequest *call, CvmCallbacks *host, void *db, CvmReceipt *r)
{
    size_t i;
    host->context = db;
    host->storage = storage;
    host->class_hash = my_class_hash;               /* 0: nothing deployed */
    host->class_code = my_class_code;               /* NONE: undeclared, CANNOT: unsupported class */
    host->deploy_address = cvm_deploy_address;      /* also block_hash, meta_tx, secp */
    call->host = host;
    call->steps = 10000000;                         /* less what validation took */
    cvm_worker_call(w,call,r);                      /* UNSUPPORTED: use your other VM */
    for (i = 0; i < r->access_count; ++i)
        if (r->accesses[i].apply && !my_change(db,&r->accesses[i])) return CVM_HOST_FAILED;
    return r->status;
}
```

## What stays with the node

Admission, nonces, the phases of a transaction and its fee transfer; the choice of metering per class; fallback for refused classes;
authentic classes and a cache of compiled ones; transaction hashes; curve arithmetic; the resources of the Starknet OS per syscall, fees, gas vectors
and block limits, all from the receipt; its state, state diff and proofs; a fresh `seed`. The text of error traces is not in the library, but
[examples/revert_text.c](../examples/revert_text.c) writes it. [executor.md](executor.md) has the order of all this.

## Decisions

| Decision | Reason |
| --- | --- |
| A new interface replaces the old one | Two interfaces would need every test twice, and a leaf call is as short as before |
| Hints are data with fixed numbers, listed once | A loader in any language reads names, arguments and reasons from the library and cannot drift from it |
| A class with an unknown hint does not load | A call that fails in the middle on something the network can run would split a node from it |
| A worker has no class | Nested calls choose their classes while running |
| The journal is the library's, the host only reads | One owner of the undo; no callback can see or keep half-done state |
| Storage only through a callback | A sorted snapshot works only when all keys are known in advance |
| Zero is refused, not a default, where it could change a verdict | A forgotten price must not look like a failed contract |
| A name for each builtin price, no array | A table cannot be too short or in the wrong order, and in Rust a missing price does not compile |
| `CVM_NO_PRICE` stands for "not in this version" | A program that needs it is one for the other VM, not a wrong one |
| `CVM_FREE` instead of zero | Before 0.13.4 most builtins cost nothing, and Blake until 0.14.1. A zero could also be forgotten |
| Flags for what a class is shown, no second transaction | It cannot differ from the real one in anything else, so nothing in it can be forgotten |
| Two fields of the same truth are compared | `version` and `bounds` say the same thing twice, so one of them cannot be forgotten |
| Typed questions, no raw syscall hook | Packet parsing, order of checks and charging are where hosts would drift from Starknet |
| Prices and limits in one table | A protocol upgrade is new data, not new code |
| SHA and Keccak inside, curves outside | The hashes are small; a node already links an audited curve library |
| `CVM_UNSUPPORTED` is a status of its own | Taking our limit for a contract failure would split a node from the network |
| `CVM_ENDED` apart from `CVM_PANICKED` | Only one of them can be caught, and their fees have a different basis |
| Flat records with a parent index | They copy into any language without recursion |
| A seed instead of curve points | Nobody knows the number of points in advance, and predictable ones would let an author pick who fails |
| The version is passed once, at creation | A program that was compiled with another header is refused before it can misread a struct |
| Compile the caller again for each version | Promises about old struct sizes would need a test for each pair of versions, and a static library gains nothing by them |

**Growth.** `CVM_ABI_VERSION` is major × 65,536 + minor. The library accepts only its own version: compile again after an update. If the major number is the
same, nothing in your code has to change. The start of the header says what a minor version may add. `src/rules.c` does not compile for a new
version until someone has decided what a caller that does not know its new fields gets.

## Memory and speed

- A worker makes one machine per depth when that depth is first reached and binds it to each class in turn. After that no call allocates anything,
  unless a deeper one comes. Cairo 0 has one exception: a machine makes room for signatures and for the scopes of hints when a hint first needs it, and
  for more of them when a call needs more. That counts towards `limits.bytes`, and later calls use the same room.
- Workers retain public builtin inputs across calls. Each keeps up to 128 Poseidon permutations
  (fewer if `cache_pairs` is smaller). With `CVM_ENGINE_TABLES` a worker also reserves 32 EC_OP base
  tables, populated only for recurring points, and with `cache_pairs` of 1024 or more it keeps the curve points of 64 left
  and 64 right Pedersen inputs (17 KiB). Each worker also keeps 64 results of the FieldSqrt hint. Workers never share these mutable caches. A lookup
  compares the complete input and stop validation still checks every supplied result.
- Each machine reserves address space for its limits, about 57 MB with the defaults, but only the cells that calls touch become real memory.
  `CvmLimits.bytes` bounds the sum ([more](#how-far-the-limits-reach)): fifty depths fit in the default of 2^32. `CVM_WORKER_TRACE` reserves a register row for each of `steps`, so
  lower `steps` with it.
- Calls recurse on the C stack: 50 deep fit in 512 KiB. `make check-stack` runs that.
- `make check-speed` counts the instructions of compiled calls and of small loops, two of them with a system call and a dictionary, and fails when one
  needs 0.1% more than the stored count. [bench/MEASURING.md](../bench/MEASURING.md) explains it.
- A random curve point is the first x on the curve among the Starknet Blake2s hashes of (seed low half, seed high half, number of the point,
  attempt), with the smaller root as y. A zero seed gives `CVM_WHY_SEED` when a contract asks for one.
- Machine errors `INSTRUCTION`, `OPERAND`, `ADDRESS`, `MISSING`, `CONFLICT`, `ASSERT` and `MATH` end the transaction, as they would on any Cairo VM.
  Every other one is `CVM_UNSUPPORTED`.

## Moving from 1

`cvm_execute_call` is `cvm_worker_call`, `state` is `storage`, `writes` is `accesses`, `cvm_result_word` is `receipt.result`, `cvm_witness_export` is
`witness`, `points` is `seed`, `cvm_worker_reset` is destroy and create. Profiles are rules tables. The profile of the Cairo 2.22 test runner is gone:
it was no protocol version.
