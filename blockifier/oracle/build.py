"""Build the Rust workload on the published Blockifier, or on a local checkout of one.

With --public it needs nothing but cargo: Cargo.lock here pins all packages."""

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tomllib


HERE = Path(__file__).resolve().parent


def vm_override(env):
    """Resolve before Cargo changes directory. The C and Rust ABIs must match."""
    if "CAIRO_VM_C" not in env:
        return []
    vm_root = Path(env["CAIRO_VM_C"]).resolve(strict=True)
    binding = (vm_root / "bindings/rust").resolve(strict=True)
    env["CAIRO_VM_C"] = str(vm_root)
    return ["--config", "paths=" + json.dumps([str(binding)])]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("checkout", type=Path, nargs="?")
    parser.add_argument("--public", action="store_true",
                        help="build all on blockifier 0.21.0-rc.1 from crates.io")
    parser.add_argument("--perseverance", action="store_true",
                        help="resolve protocol/execution and require the vendored VM")
    parser.add_argument("--fees", action="store_true", help="also build the gas vector oracle")
    parser.add_argument("--full", action="store_true", help="also build the candidate oracle")
    parser.add_argument("--bridge", action="store_true",
                        help="check the typed Rust to C candidate adapter")
    args = parser.parse_args()
    if args.public == bool(args.checkout):
        parser.error("give either a checkout or --public")
    root = args.checkout.resolve(strict=True) if args.checkout else HERE
    if args.public:
        args.fees = args.full = args.bridge = True      # Cargo.lock is for all of them
        crates = None
        lock = HERE / "Cargo.lock"
        profile = "public"
    elif args.perseverance:
        crates = root / "protocol/execution"
        lock = root / "third_party/vendor/apollo/Cargo.lock"
        profile = "perseverance"
    else:
        crates = root / "crates"
        lock = root / "Cargo.lock"
        profile = "sequencer"

    # Honor the fork’s VM patch config. Upstream config assumes sccache.
    # Generate outside the source checkout and never update its lockfile.
    build = HERE.parent / "build" / ("oracle-" + profile)
    (build / "src").mkdir(parents=True, exist_ok=True)
    manifest = build / "Cargo.toml"
    dependencies = []
    for name, features in (("blockifier", ["reexecution"]), ("starknet_api", [])):
        if crates:
            path = (crates / name).resolve(strict=True)
            source = f"path = {json.dumps(str(path))}"
        else:
            source = 'version = "=0.21.0-rc.1"'
        dependencies.append(f"{name} = {{ {source}, features = {json.dumps(features)} }}")
    bridge = build / "src/bin/bridge"
    if args.bridge:
        bridge.mkdir(exist_ok=True, parents=True)
        for module in (HERE / "check.rs", HERE / "trees.rs", HERE / "payment.rs",
                       HERE / "receipt_pair.rs", HERE.parent / "rust/full.rs", HERE.parent / "rust/node.rs",
                       HERE.parent / "rust/capture.rs", HERE.parent / "rust/starknet.rs"):
            shutil.copyfile(module, bridge / module.name)
        binding = HERE.parent / "rust"
        dependencies.extend(['serde = { version = "1", features = ["derive"] }', 'sha2 = "0.10"',
                             'serde_json = "1"', 'starknet-crypto = "0.8.1"', 'blockifier-c = { path = ' +
                              json.dumps(str(binding)) + ' }'])
    extra = {"bridge": (args.bridge, "bridge.rs"), "window_rust": (args.bridge, "window_rust.rs"),
              "fees": (args.fees, "fees.rs"), "full": (args.full, "full/main.rs")}
    for binary, (enabled, source) in extra.items():
        dest = build / "src/bin" / (binary + ".rs")
        if enabled:
            dest.parent.mkdir(exist_ok=True)
            shutil.copyfile(HERE / source, dest)
        else:
            dest.unlink(missing_ok=True)
    if args.fees or args.full or args.bridge:
        version = "4.0.0" if args.perseverance else "3.2.0"
        dependencies.append('cairo-vm = { version = "' + version + '", default-features = false }')
    manifest.write_text('[package]\nname="compare"\nversion="0.1.0"\nedition="2021"\n'
                        'publish=false\n[lib]\nname="oracle"\npath="src/state.rs"\n'
                        '[[bin]]\nname="compare"\npath="src/main.rs"\n'
                        '[workspace]\n[features]\ndefault = ["window-c"]\nwindow-c = []\n[dependencies]\n'
                        'starknet-types-core="0.2.4"\n' + "\n".join(dependencies) + "\n")
    if lock.exists():
        shutil.copyfile(lock, build / "Cargo.lock")
    shutil.copyfile(HERE / "state.rs", build / "src/state.rs")
    shutil.copyfile(HERE / "main.rs", build / "src/main.rs")
    env = dict(os.environ)
    target = Path(env.get("CARGO_TARGET_DIR", build / "target")).resolve()
    env["CARGO_TARGET_DIR"] = str(target)
    locked = ["--locked"] if args.public else []
    overrides = vm_override(env) if args.bridge else []
    subprocess.run(["cargo", "build", "--release", *locked, *overrides, "--manifest-path", str(manifest)],
                   cwd=root if args.perseverance else build, env=env, check=True)
    packages = tomllib.loads((build / "Cargo.lock").read_text())["package"]
    vms = [p for p in packages if p["name"] == "cairo-vm"]
    if len(vms) != 1:
        raise SystemExit(f"Expected one VM dependency. Resolved {vms}")
    vm = vms[0]
    if args.perseverance and ("source" in vm or vm["version"] != "4.0.0"):
        raise SystemExit(f"Expected Perseverance's local cairo-vm 4.0.0. Resolved {vm}")
    print(f"cairo-vm {vm['version']} ({vm.get('source', 'local')})")
    print(target / "release/compare")
    for binary, (enabled, _) in extra.items():
        if enabled:
            print(target / "release" / binary)


if __name__ == "__main__":
    main()
