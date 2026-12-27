# Cairo 1 cryptographic syscalls

The dispatcher uses the ABI of
[Blockifier v0.21.0-rc.1](https://github.com/starkware-libs/sequencer/tree/38ff83bf3baa20e5e9a3e4060efd0015d11c91c4/crates/blockifier/src/execution/syscalls).
These routines operate on public VM values. The Blockifier target links OpenSSL
3 libcrypto with EC and the low-level SHA transforms enabled. The VM itself
has no new library dependency.

| Request | Success | Failure semantics |
| --- | --- | --- |
| Keccak | Two u128 felts for the first four lanes | Partial 17-lane block or insufficient round gas returns a revert span |
| Sha256ProcessBlock, Sha512ProcessBlock | Pointer to eight state words | Missing cells, invalid pointers or word widths abort execution |
| Secp256k1New, Secp256r1New | Option of a point handle, with (0, 0) encoding infinity | Off-curve gives None. A coordinate outside the base field reverts |
| GetPointFromX for either curve | Option of a point handle selected by y parity | Missing point gives None. Out-of-field x reverts. Invalid parity aborts execution |
| Add, Mul, GetXy for either curve | New handle, new handle, or two u256 coordinates | Unknown or cross-curve point handle aborts execution |

Keccak uses the VM permutation without padding. Each successful round debits
the versioned round cost independently of the compiler precharge. The SHA
calls import the supplied state, process exactly one block of 16 big-endian
words, and return the new state in a per-algorithm append-only segment. This
requires raw compression, so the implementation uses the OpenSSL 3 deprecated
Transform entry points. Builds configured to remove those APIs are unsupported.

Secp handles are pointers spaced six cells apart in one segment for both
curves. Each frame owns its own OpenSSL group objects, context and points.
A local library error aborts the attempt. Malformed VM inputs, Cairo Option
results, and recoverable syscall errors remain distinct.

The C tests call these handlers against VM memory. SHA covers all eight
digest words for the padded message `abc`. One- and two-block Keccak
expectations were computed independently with Nettle's SHA3 permutation.
Point fixtures and expected failures are adapted from
`crates/blockifier_test_utils/resources/feature_contracts/cairo1/test_contract.cairo`
at the revision above (Apache-2.0). The tests also check mixed-curve
allocation, pointer alignment and the distinction between Sierra and
CairoSteps round accounting.

## Running the upstream test contract

These six entry points ran through the C dispatcher without a panic,
returned empty data and matched all six gas values in upstream
`crates/blockifier/src/execution/syscalls/syscall_tests`. The contract
exercises signature verification as well as direct calls. These
are contract executions without account or fee processing. Gas depends
on the compiled artifact. Use the referenced sequencer revision and its
pinned Cairo 2.22.0-rc.0 release for both compiler commands.

From the repository root, set `SEQUENCER` to the checkout root and put the
Cairo release binaries on `PATH`. The Python adapter translates CASM into
typed operands. The test then calls a C worker for each selector.

```sh
make all blockifier
starknet-compile --single-file \
  "$SEQUENCER/crates/blockifier_test_utils/resources/feature_contracts/cairo1/test_contract.cairo" \
  build/test-crypto.sierra.json
starknet-sierra-compile build/test-crypto.sierra.json build/test-crypto.casm.json
cc -std=c89 -pedantic-errors -fPIC -shared -Iinclude -Isrc -DBF_CRYPTO_CONTRACT \
  blockifier/test_crypto.c build/libblockifier.a build/libcvm.a -lcrypto \
  -o build/test-crypto.so
PYTHONPATH=tests python3 -B - build/test-crypto.so build/test-crypto.casm.json <<'PY'
import ctypes as c
import json
import sys
import metered as m

run = c.CDLL(sys.argv[1]).bf_test_crypto_contract
run.argtypes, run.restype = [c.c_void_p, c.c_char_p], c.c_ulong
engine = m.Ptr()
m.check(m.create(1, 0, c.byref(engine)) == 0, "engine")
with open(sys.argv[2]) as stream:
    image = m.image(engine, json.load(stream))
expected = {
    "test_keccak": 221287, "test_sha256": 850445, "test_sha512": 9695030,
    "test_secp256k1": 16987209, "test_secp256r1": 27563720,
    "test_secp256k1_point_from_x": 175210,
}
try:
    for name, gas in expected.items():
        actual = run(image, name.encode())
        print(name, actual)
        m.check(gas == actual, (name, gas, actual))
finally:
    m.release(image)
    m.destroy(engine)
PY
```
