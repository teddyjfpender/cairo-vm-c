# Curve arithmetic and permutations

cairo-vm-c decodes the cryptographic syscalls, charges them and owns the
handles of points. It computes Keccak, SHA-256 and SHA-512 itself. For
secp256k1 and secp256r1 it asks its host, which is [crypto.c](crypto.c) with
the EC functions of OpenSSL 3.

| Question | Answer | No answer |
| --- | --- | --- |
| New | The point with these coordinates, with (0, 0) encoding infinity | `CVM_HOST_NONE` off the curve |
| GetPointFromX | The point selected by y parity | `CVM_HOST_NONE` without such a point |
| Add, Mul | The sum, or the product with a scalar of 256 bits | |

The library checks before it asks that coordinates are below the prime.
Points of Add and Mul are answers of an earlier New, so an operand off the
curve is a fault and no verdict. So is every other error of OpenSSL: it
gives `BF_LOCAL` and never a Cairo result. The groups are made once per
executor.

The library takes a seed for RandomEcPoint and for the order of squashed
dictionaries instead of a list of points. Each call gets 32 new bytes of
`RAND_bytes`: a contract author who could predict them could choose who
fails. Without random bytes the attempt is `BF_LOCAL`.

[permute.c](permute.c) calls the VM's Keccak-f[1600] and Poseidon
functions from `engine.h` for selectors and transaction hashes.
[test_crypto.c](test_crypto.c) retains independent scalar implementations.
`make check` compares all output lanes on 1,024 inputs and regenerates the
reference Poseidon constants with `poseidon_keys.py`.

One- and two-block Keccak expectations were computed independently with
Nettle's SHA3 permutation. Point fixtures and expected failures are adapted
from `crates/blockifier_test_utils/resources/feature_contracts/cairo1/test_contract.cairo`
of [Blockifier v0.21.0-rc.1](https://github.com/starkware-libs/sequencer/tree/38ff83bf3baa20e5e9a3e4060efd0015d11c91c4)
(Apache-2.0). [test_calls.c](test_calls.c) and the [comparison](oracle/README.md)
run the syscalls from a contract.
