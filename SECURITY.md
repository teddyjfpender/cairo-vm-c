# Security

**This library is experimental and has not been audited.** Do not let it decide alone about anything
of value. [docs/node.md](docs/node.md#before-you-trust-it) says how to run it beside another VM.

## Report a fault in private

Use [Report a vulnerability](https://github.com/teddyjfpender/cairo-vm-c/security/advisories/new) on
GitHub. If that page does not let you, open an issue that says only that you have a private report, and
wait for an answer. Please put no details in public until there is a repair.

It helps to have the commit, the build flags, and the class and arguments or the input of the
[fuzzer](fuzz/README.md) that shows the fault.

## What counts

A contract, a class, a transaction or an answer of a callback that makes the library

- read or write outside of its memory, crash or run without end,
- give another result, gas, event or state change than Starknet for a call on which it gives a verdict,
- let one call see or change what belongs to another.

`CVM_UNSUPPORTED` is no fault. It is how the library says that another VM has to decide.

If the fault is in another VM or in Starknet, please report it there.

Only the newest commit on `main` gets repairs.
