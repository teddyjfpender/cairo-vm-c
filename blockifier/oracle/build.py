"""Build the same Rust workload against a local sequencer or Perseverance checkout."""

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tomllib


HERE = Path(__file__).resolve().parent


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("checkout", type=Path)
    parser.add_argument("--perseverance", action="store_true",
                        help="resolve protocol/execution and require the vendored VM")
    parser.add_argument("--fees", action="store_true", help="also build the gas vector oracle")
    parser.add_argument("--full", action="store_true", help="also build the candidate oracle")
    parser.add_argument("--bridge", action="store_true",
                        help="check the typed Rust to C candidate adapter")
    args = parser.parse_args()
    root = args.checkout.resolve(strict=True)
    if args.perseverance:
        crates = root / "protocol/execution"
        lock = root / "third_party/vendor/apollo/Cargo.lock"
        profile = "perseverance"
    else:
        crates = root / "crates"
        lock = root / "Cargo.lock"
        profile = "sequencer"

    # Honor the fork’s VM patch config. Upstream config assumes sccache.
    # Generate outside the source checkout and never update its lockfile.
    build = HERE.parents[1] / "build" / ("oracle-" + profile)
    (build / "src").mkdir(parents=True, exist_ok=True)
    manifest = build / "Cargo.toml"
    dependencies = []
    for name, features in (("blockifier", ["testing", "reexecution"]),
                           ("blockifier_test_utils", []), ("starknet_api", ["testing"])):
        path = (crates / name).resolve(strict=True)
        dependencies.append(f'{name} = {{ path = {json.dumps(str(path))}, '
                            f'features = {json.dumps(features)} }}')
    bridge = build / "src/bin/bridge"
    if args.bridge:
        bridge.mkdir(exist_ok=True, parents=True)
        for module in ("casm.rs", "starknet.rs"):
            shutil.copyfile(HERE.parent / module, bridge / module)
        binding = HERE.parents[1] / "bindings/rust"
        dependencies.extend(['serde_json = "1"', 'starknet-crypto = "0.8.1"', 'cairo-vm-c = { path = ' +
                              json.dumps(str(binding)) + ', features = ["blockifier"] }'])
    extra = {"bridge": (args.bridge, "bridge.rs"), "fees": (args.fees, "fees.rs"), "full": (args.full, "full/main.rs")}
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
                        'publish=false\n[workspace]\n[dependencies]\n'
                        'starknet-types-core="0.2.4"\n' + "\n".join(dependencies) + "\n")
    shutil.copyfile(lock, build / "Cargo.lock")
    shutil.copyfile(HERE / "main.rs", build / "src/main.rs")
    env = dict(os.environ)
    target = Path(env.get("CARGO_TARGET_DIR", build / "target")).resolve()
    env["CARGO_TARGET_DIR"] = str(target)
    subprocess.run(["cargo", "build", "--release", "--manifest-path", str(manifest)],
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
