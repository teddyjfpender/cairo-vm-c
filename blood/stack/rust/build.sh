#!/bin/sh
# Build only the existing standalone Rust transaction oracle. No C bridge,
# host executor or alternative Cairo VM is linked into this peer.
set -eu
cd "$(dirname "$0")/../../.."
work="$PWD/build/signed-rust"
mkdir -p "$work"
cat > "$work/Cargo.toml" <<'TOML'
[package]
name = "signed-blockifier"
version = "0.1.0"
edition = "2021"
publish = false
[workspace]
[lib]
name = "oracle"
path = "../../blockifier/oracle/state.rs"
[[bin]]
name = "signed-blockifier"
path = "../../blockifier/oracle/main.rs"
[dependencies]
blockifier = { version = "=0.21.0-rc.1", features = ["reexecution"] }
starknet_api = "=0.21.0-rc.1"
starknet-types-core = "0.2.4"
TOML

# The full oracle lock also contains two local C crates and a different
# binary. Keep every published package and checksum verbatim, replacing
# only the workspace entries. Cargo verifies the result with --locked.
python3 - "$work" <<'PY'
from pathlib import Path
import sys
import tomllib

work = Path(sys.argv[1])
source = Path("blockifier/oracle/Cargo.lock").read_text()
header, *packages = source.split("[[package]]")
locked = [header]
for section in packages:
    if "source" in tomllib.loads(section):
        locked.append(section)
manifest = tomllib.loads((work / "Cargo.toml").read_text())
deps = sorted(manifest["dependencies"])
locked.append('\nname = "signed-blockifier"\nversion = "0.1.0"\ndependencies = [\n'
              + "".join(f' "{name}",\n' for name in deps) + "]\n")
(work / "Cargo.lock").write_text("[[package]]".join(locked))
PY

export CARGO_TARGET_DIR="${CARGO_TARGET_DIR:-$work/target}"
case "$(uname -m)" in
    x86_64|amd64) cpu=x86-64-v3 ;;
    *) cpu=native ;;
esac
export RUSTFLAGS="${RUSTFLAGS--Ctarget-cpu=$cpu}"
cargo build --locked --release -j "${CARGO_BUILD_JOBS:-4}" \
    --manifest-path "$work/Cargo.toml" --bin signed-blockifier
cp "$CARGO_TARGET_DIR/release/signed-blockifier" build/signed-blockifier
{ rustc --version; printf '%s\n' "$RUSTFLAGS"; } > "$work/.flags"
