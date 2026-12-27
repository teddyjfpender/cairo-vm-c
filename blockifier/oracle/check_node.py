"""Compile the optional node composition and validate detached capture directories.

Requires a complete prepared Perseverance workspace on the same revision
as the fork oracle, including its VM patch and generated workspace files.
This check never opens a database, applies a block or starts a node.
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tomllib

from build import vm_override

HERE = Path(__file__).resolve().parent
RUST = HERE.parent / "rust"
BUILD = HERE.parent / "build" / "node-link"

CRATES = {
    "blockifier": "protocol/execution/blockifier",
    "starknet_api": "protocol/execution/starknet_api",
    "mc-db": "domains/state/mc-db",
    "mc-exec": "domains/execution/mc-exec",
    "mp-block": "protocol/types/mp-block",
    "mp-chain-config": "protocol/profiles/mp-chain-config",
    "mp-state-update": "protocol/types/mp-state-update",
    "mp-receipt": "protocol/types/mp-receipt",
    "generate-pie": "domains/execution/os-host/generate-pie",
    "cairo-vm": "third_party/vendor/registry/cairo-vm-4.0.0",
}


def prepare(root):
    files = BUILD / "src"
    files.mkdir(parents=True, exist_ok=True)
    for name in ("starknet", "node", "capture", "perseverance"):
        shutil.copyfile(RUST / (name + ".rs"), files / (name + ".rs"))
    for name in ("window_rust.rs", "state.rs"):
        shutil.copyfile(HERE / name, files / name)
    shutil.copyfile(HERE / "check_node.rs", files / "lib.rs")
    manifest = BUILD / "Cargo.toml"
    lines = ['[package]', 'name = "blockifier-c-node-link"', 'edition = "2021"',
             'version = "0.1.0"', 'publish = false', '[workspace]',
             '[features]', 'window-c = []', '[dependencies]',
             'serde = { version = "1", features = ["derive"] }',
             'serde_json = "1"', 'sha2 = "0.10"', 'starknet-types-core = "0.2.4"']
    for name, path in {**CRATES, "blockifier-c": RUST}.items():
        source = (root / path).resolve(strict=True)
        pkg = tomllib.loads((source / "Cargo.toml").read_text())["package"]
        if pkg["name"] != name:
            raise ValueError(f"expected {name} at {source}")
        options = {"blockifier": ', features = ["reexecution"]',
                   "cairo-vm": ", default-features = false"}.get(name, "")
        lines.append(f'{name} = {{ path = {json.dumps(str(source))}{options} }}')
    manifest.write_text("\n".join(lines) + "\n")
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("perseverance", type=Path)
    parser.add_argument("--replay", type=Path, required=True,
                        help="verified window.py --record-input JSONL from this fork")
    parser.add_argument("captures", type=Path, nargs="+",
                        help="one or more complete 100-block window capture directories")
    args = parser.parse_args()
    root = args.perseverance.resolve(strict=True)
    dirs = [str(path.resolve(strict=True)) for path in args.captures]
    env = dict(os.environ, BF_NODE_CAPTURES=json.dumps(dirs),
               BF_NODE_REPLAY=str(args.replay.resolve(strict=True)))
    subprocess.run(["cargo", "test", "--release", *vm_override(env),
                    "--manifest-path", str(prepare(root)), "--lib"],
                   cwd=root, env=env, check=True)


if __name__ == "__main__":
    main()
