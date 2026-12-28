#!/bin/sh
# Keep the registry-only C baseline lock and the user's node checkout untouched.
set -eu
cd "$(dirname "$0")/.."
if [ -n "${CAIRO_VM_PATH:-}" ]; then
    vm=$CAIRO_VM_PATH
else
    : "${PERSEVERANCE:?Set PERSEVERANCE to a checkout of the node}"
    vm=$PERSEVERANCE/third_party/vendor/registry/cairo-vm-4.0.0
    git -C "$PERSEVERANCE" rev-parse HEAD
fi
vm=$(cd "$vm" && pwd -P)
test -f "$vm/Cargo.toml"
work=$PWD/build/blood-peer
mkdir -p "$work/src/bin"
cp bench/rust/Cargo.toml "$work/"
cp bench/rust/src/bin/blood_peer.rs "$work/src/bin/"
cp blood/perseverance.lock "$work/Cargo.lock"
export CARGO_TARGET_DIR="${CARGO_TARGET_DIR:-$work/target}"
case "$(uname -m)" in
    x86_64|amd64) cpu=x86-64-v3 ;;
    *) cpu=native ;;
esac
export RUSTFLAGS="${RUSTFLAGS--Ctarget-cpu=$cpu}"
cargo build --locked --release --manifest-path "$work/Cargo.toml" \
    --config "patch.crates-io.cairo-vm.path='$vm'" --features perseverance --bin blood_peer
cp "$CARGO_TARGET_DIR/release/blood_peer" build/blood_peer
