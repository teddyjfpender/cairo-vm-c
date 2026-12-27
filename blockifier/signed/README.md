# Signed transaction integration test

Run from the repository root with the ordinary VM build dependencies and
OpenSSL development files installed.

```sh
python3 -B blockifier/signed/run.py
python3 -B blockifier/signed/run.py --built --json
```

The first command builds the libraries, compiles a temporary C driver and
runs entirely offline. The second command uses the existing libraries and
prints the three committed receipts and final balances as JSON Lines. No
Rust toolchain, Cairo compiler, private archive, or signing key is needed
to run this test.

The synthetic chain `BF_SIGNED_TEST` uses the real Cairo account validator
and an ERC20 class as the fee token. The C executor receives V3 envelopes,
recomputes each transaction hash, runs Cairo signature verification, performs
nested calls, calculates charges and invokes the fee token. The driver seeds
the class declarations, the token mapping and the counterfactual account's
initial balance of 10^15. Only the constructor can set the account owner.

| Attempt | Required result |
| --- | --- |
| Deploy with altered signature | Validation rejects. No nonce, deployment, owner slot or fee survives |
| Candidate containing valid deploy then invalid payment | Fails at index 1 and rolls back the whole candidate |
| Signed DeployAccount | Constructor and validation succeed. Account nonce reaches 1 |
| Altered payment signature | Same digest, Cairo validation rejects |
| Altered amount with original signature | Different digest, Cairo validation rejects |
| Original payment | Seven units reach the recipient, followed by the fee transfer |
| Replay of the payment | Rejected by the nonce check before Cairo runs |
| Signed multicall | First payment succeeds, second overdraws. Both payload effects disappear. Only the nonce increment and fee transfer persist |

The checks cover balances, the public key slot, class mapping, nonce, changed
leaf counts, capacity counters, ordered events and validation results. The
three transactions that enter the ledger use the independent identifiers
and signatures in `vectors.h`. The first negative test uses the VM's
captured RandomEcPoint inputs. The host samples and verifies the points
on demand for subsequent attempts. The test also exercises preflight and
reads the resulting recipient balance through the ERC20 `balance_of`
entry point. Use `--json --rounds 9` to time additional fresh batches
of the three admitted transactions. Negative controls and the final
balance view run outside the timed loop.

## Rebuilding the inputs

The two gzip files contain the unedited CASM JSON for fixtures from
[starkware-libs/sequencer, revision 38ff83bf](https://github.com/starkware-libs/sequencer/tree/38ff83bf3baa20e5e9a3e4060efd0015d11c91c4/crates/blockifier_test_utils/resources)
(Apache-2.0). The runner verifies SHA-256 on decompressed bytes before
translating hints. The token is the precompiled `ERC20/ERC20_Cairo1` class
shipped there. The account was compiled from
`feature_contracts/cairo1/account_with_real_validate.cairo` with the pinned
Cairo 2.22.0-rc.0. To reproduce the artifacts and compare bytes, set
`SEQUENCER` to that checkout and add the release binaries to `PATH`.

```sh
assets="$SEQUENCER/crates/blockifier_test_utils/resources"
token="$assets/ERC20/ERC20_Cairo1/erc20"
testdir=blockifier/signed
mkdir -p build/sign-vectors/src
starknet-compile --single-file \
  "$assets/feature_contracts/cairo1/account_with_real_validate.cairo" \
  build/sign-vectors/account.sierra.json
starknet-sierra-compile build/sign-vectors/account.sierra.json build/sign-vectors/account.casm.json
gzip -dc "$testdir/account.casm.json.gz" | cmp - build/sign-vectors/account.casm.json
gzip -dc "$testdir/token.casm.json.gz" | cmp - "$token.casm.json"
```

For optional regeneration only, the Rust helper derives class hashes from
Sierra, calculates the address and transaction digests, signs with a public
test key and checks both valid and altered signatures independently of C.

```sh
cp "$testdir/vectors.rs" build/sign-vectors/src/main.rs
cp "$SEQUENCER/Cargo.lock" build/sign-vectors/Cargo.lock
cat > build/sign-vectors/Cargo.toml <<'TOML'
[package]
name = "signed-fixture"
version = "0.0.0"
edition = "2021"
publish = false
[dependencies]
starknet-crypto = "=0.8.1"
starknet-core = "=0.16.0"
serde_json = "1"
TOML
cargo run --manifest-path build/sign-vectors/Cargo.toml -- \
  build/sign-vectors/account.sierra.json "$token.sierra.json" > build/sign-vectors/vectors.h
cmp "$testdir/vectors.h" build/sign-vectors/vectors.h
```
