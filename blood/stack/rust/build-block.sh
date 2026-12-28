#!/bin/sh
# Reuse the stock oracle's registry packages, checksums and release objects.
set -eu
cd "$(dirname "$0")/../../.."
work=$PWD/build/block-rust
mkdir -p "$work"
cat > "$work/Cargo.toml" <<'TOML'
[package]
name = "signed-block"
version = "0.1.0"
edition = "2021"
publish = false
[workspace]
[lib]
name = "oracle"
path = "../../blockifier/oracle/state.rs"
[[bin]]
name = "block-peer"
path = "../../blood/stack/rust/block.rs"
[[bin]]
name = "sign-block"
path = "../../blood/stack/rust/sign.rs"
[dependencies]
blockifier = { version = "=0.21.0-rc.1", features = ["reexecution"] }
starknet_api = "=0.21.0-rc.1"
starknet-types-core = "0.2.4"
starknet-core = "0.16.0"
starknet-crypto = "0.8.1"
serde_json = "1"
TOML

python3 - "$work" <<'PY'
from pathlib import Path
import sys
import tomllib

work = Path(sys.argv[1])
header, *packages = Path("blockifier/oracle/Cargo.lock").read_text().split("[[package]]")
locked = [header] + [p for p in packages if "source" in tomllib.loads(p)]
deps = sorted(tomllib.loads((work / "Cargo.toml").read_text())["dependencies"])
locked.append('\nname = "signed-block"\nversion = "0.1.0"\ndependencies = [\n'
              + "".join(f' "{name}",\n' for name in deps) + "]\n")
(work / "Cargo.lock").write_text("[[package]]".join(locked))
PY

export CARGO_TARGET_DIR="${CARGO_TARGET_DIR:-$PWD/build/signed-rust/target}"
case "$(uname -m)" in
    x86_64|amd64) cpu=x86-64-v3 ;;
    *) cpu=native ;;
esac
export RUSTFLAGS="${RUSTFLAGS--Ctarget-cpu=$cpu}"
cargo build --locked --release -j "${CARGO_BUILD_JOBS:-4}" \
    --manifest-path "$work/Cargo.toml" --bins
cp "$CARGO_TARGET_DIR/release/sign-block" "$CARGO_TARGET_DIR/release/block-peer" build/
{ rustc --version; printf '%s\n' "$RUSTFLAGS"; } > "$work/.flags"
