# Building an executor on this library

One `cvm_worker_call` runs one contract call and everything below it. A transaction is two or three such calls and some rules around them. This page
says who does what, and in which order. [examples/transaction.c](../examples/transaction.c) does it in one file that you can copy from, with a
host that has its own undo log. `make example` runs it as C and as C++. [host.md](host.md) has the details of a single call.

## Who does what

| The library | You |
| --- | --- |
| Runs Cairo code, decodes syscalls, checks and charges them | Read and write the state, compile classes and keep them |
| Nested calls, with the undo of the ones that fail | The undo between the calls of one transaction |
| Gas of the call, steps, builtins, holes, syscall counts | Turn these into a fee: prices, data, state diff, the Starknet OS |
| Events and messages that count, in order | Give them their place in the block |
| What was called, read and written, and how it failed | Nonces, balances, bounds, block limits, hashes, signatures of blocks |
| Says when it has no verdict | Run that transaction on another VM |

## One transaction, in order

An invoke of version 3. Before the first: one `CvmEngine` for the program, one `CvmClass` for each class, one `CvmWorker` for each thread, one
`CvmRules` table for each protocol version.

1. **Check** what needs no contract: nonce, bounds, and that the account can pay the highest possible fee. If not, reject. Note where your undo log
   stands, then raise the nonce.
2. **Validate.** Call `__validate__` of the account: `mode` `CVM_VALIDATE`, caller 0, the gas that validation may use. It must return the one word
   `VALID`. Otherwise go back to the start and reject: nobody pays.
3. **Make its changes**: the accesses marked `apply`, in order. Note where the undo log stands now.
4. **Execute.** Call `__execute__`: `mode` `CVM_EXECUTE`, caller 0, the same calldata, and the gas that is left. Three statuses are verdicts:
   - `CVM_RETURNED`: make its changes.
   - `CVM_PANICKED`: the execution is reverted. It has no change marked `apply`, so there is nothing to undo. It pays for
     `gas_used`, and for `by_steps` if classes metered by steps ran.
   - `CVM_ENDED` gives no result. Retain the initial values of all slots in the access log for the OS. All changes are undone.
     Charge `request.gas - failure.gas_left` and `failure.steps` if classes metered by steps ran.
5. **Compute the fee**, and compare it with the bounds and with the balance *as it is now*. If the money is gone, go back to the note of step 3. The
   transaction is reverted and still pays.
6. **Pay.** Call `transfer` of the fee token: `contract` the token, `caller` the account, `mode` `CVM_EXECUTE`, gas of your own. Make its changes.

Any other status, in any step, is no verdict. Go back to the start and do what [the table of statuses](host.md#statuses-limits-and-metering) says.
**Never charge anybody for it.**

Other kinds of transactions differ in few places. A *deploy account* runs the constructor first (`kind` `CVM_CONSTRUCTOR`, `mode` `CVM_VALIDATE`), and
only then validates. A *declare* has no step 4: you store the class. An *L1 handler* (`kind` `CVM_L1_HANDLER`) has only steps 4 and 5.

## Easy to get wrong

- **The library does not look up the outermost contract.** Find its class yourself and put it into `code` and `class_hash`. If there is none, or if a
  constructor is missing, that is your verdict.
- **One call sees the state before it.** Callbacks answer from the state with all changes so far, also those of step 3. The library asks each question
  once per `cvm_worker_call` and remembers nothing for the next one.
- **A receipt lives until the next call of its worker.** Copy the events, messages and records that you keep before step 6.
- **Limits belong to the transaction, not to the call.** Subtract what validation used from `gas` and `steps`. The library counts events and depth
  per call, as Starknet does.
- **Blocks while validating.** Always pass the real block. The library shows a validating contract the rounded one.
- **A seed must be fresh.** If a contract can know it, it can choose who fails.
- **To run transactions side by side**, give each its own worker, and record in your callbacks what each one read. The library asks for nothing else,
  so if these answers still hold, so does the receipt.

## The text of a revert

Starknet puts a text into the receipt of a reverted transaction, and its hash into the block. [examples/revert_text.c](../examples/revert_text.c)
writes it from the receipt and the call records, so copy it too. `make check` compares it with 108 texts that Starknet's own implementation wrote:
contract failures at every level, missing contracts and classes, depth, steps, constructors, events, messages, and syscalls forbidden while validating.

The formatter shortens oversized panic data and frames before applying the limit on the full error stack.
[tests/reverts.c](../tests/reverts.c) checks both limits at their exact boundaries.

If a receipt lacks details needed for the text, the formatter returns 0. Treat the transaction like one without a verdict in these cases.

- **A Cairo instruction failed** (`CVM_WHY_VM`) and `cvm_worker_fault` has no detail about it. Starknet prints its operands, like `An ASSERT_EQ instruction failed: 1:5 != 3.` Pointers in it have the
  segment numbers of the Rust VM. This library has its segments in another order and has others, so it cannot know them. The receipt has the error, the
  class, `pc` and the open functions, which name the instruction, and the `witness` callback sees the memory. Code from the Sierra compiler
  does not fail like this.
- **A Cairo 0 class has an error message** (`with_attr error_message`) where a call stands. Starknet puts its words into the text. Give the places to
  `cvm_legacy_compile`, and `CvmCall.message` is 1 for such a call. The library does not keep the words. If you leave a place out, the text is wrong and nothing notices.
- **A Cairo 0 hint failed**. `cvm_worker_fault` has no detail about hints, and Starknet prints their own errors.
- **A malformed syscall** (`CVM_WHY_ARGUMENT`) without such a detail, except a message to a felt that is no L1 address. The same code never makes one. `failure.cell` and
  `failure.value` say what was wrong.

If a text is your own, such as the one for step 5, it is yours to write in Starknet's words.
