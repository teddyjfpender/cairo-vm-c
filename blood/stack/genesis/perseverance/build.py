"""Build the genesis replay adapter against a local Perseverance checkout."""
import argparse
import json
import os
import platform
from pathlib import Path
import shutil
import subprocess
import tomllib

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
PIN = "baafacf8c9a62832d825d9c4b7d08b05399e36e4"


def build(checkout):
    checkout = checkout.resolve(strict=True)
    destination = HERE / "build"
    destination.mkdir(exist_ok=True)
    execution = checkout / "protocol/execution"
    manifest = destination / "Cargo.toml"
    manifest.write_text(f'''[package]
name = "genesis-peer"
version = "0.1.0"
edition = "2021"
publish = false
[workspace]
[lib]
name = "oracle"
path = {json.dumps(str(ROOT / "blockifier/oracle/state.rs"))}
[[bin]]
name = "genesis"
path = "../genesis.rs"
[dependencies]
blockifier = {{ path = {json.dumps(str(execution / "blockifier"))}, features = ["reexecution"] }}
starknet_api = {{ path = {json.dumps(str(execution / "starknet_api"))} }}
starknet-types-core = {{ version = "0.2.4", features = ["hash"] }}
serde = {{ version = "1", features = ["derive"] }}
serde_json = "1"
sha2 = "0.10"
flate2 = "1"
''')
    # Run from the checkout so Cargo honors Perseverance's vendored compiler
    # and VM routes. Only the temporary build directory gets a new lockfile.
    lock = destination / "Cargo.lock"
    shutil.copyfile(checkout / "third_party/vendor/apollo/Cargo.lock", lock)
    env = os.environ.copy()
    target = Path(env.get("CARGO_TARGET_DIR", destination / "target")).resolve()
    env["CARGO_TARGET_DIR"] = str(target)
    cpu = "x86-64-v3" if platform.machine().lower() in ("x86_64", "amd64") else "native"
    env.setdefault("RUSTFLAGS", f"-Ctarget-cpu={cpu}")
    subprocess.run(["cargo", "build", "--release", "--manifest-path", manifest,
                    "-j", env.get("CARGO_BUILD_JOBS", "4"), "--bin", "genesis"],
                   cwd=checkout, env=env, check=True)
    vms = [p for p in tomllib.loads(lock.read_text())["package"] if p["name"] == "cairo-vm"]
    if len(vms) != 1 or "source" in vms[0] or vms[0]["version"] != "4.0.0":
        raise SystemExit(f"expected one local Perseverance VM 4.0.0, found {vms}")
    shutil.copy2(target / "release/genesis", destination / "genesis")
    print(destination / "genesis")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("checkout", type=Path, help=f"local Perseverance tree, measured at {PIN}")
    build(parser.parse_args().checkout)
