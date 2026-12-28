# Distribute the SNOS-C SDK

Use `make -j3 check-dist` from the repository's `snos/` directory in a clean,
trusted Linux checkout. This produces `build/snos-c-sdk.tar.gz` and
`build/snos-c-sdk.tar.gz.sha256`. Set `OUT=build/release` to change the output
directory. `make dist` only builds and packages. Neither command needs RPC
access, mainnet fixtures, Rust or Stwo.

The archive contains five executables, three static archives, the public
headers, pkg-config metadata, C and C++ clients, source-tree documentation
and the project license. The file list is explicit. Stale files in the SDK
staging directory stay out. The package targets the build host's architecture,
ABI and library versions. Use a compatible 64-bit Linux environment and the
development dependencies in [README.md](README.md), including `libzstd-dev`.
Install system libraries separately. Source and results links in the documentation refer
to the corresponding checkout.

## Verify and integrate

Send the archive SHA-256 and corresponding reviewed commit through a trusted
channel. A checksum supplied alongside the archive alone cannot establish
its origin. From a directory containing the verified checksum file and the
archive, run

```sh
set -eu
sha256sum --check --strict snos-c-sdk.tar.gz.sha256
work=$(mktemp -d)
tar -xzf snos-c-sdk.tar.gz -C "$work"
cd "$work/snos-c-sdk"
sha256sum --check --strict SHA256SUMS
export PKG_CONFIG_PATH="$PWD/lib/pkgconfig:${PKG_CONFIG_PATH:-}"
pkg-config --modversion snos-c
cc -std=c11 -O2 test_block.c $(pkg-config --cflags --libs snos-c) -o client
./client
c++ -std=c++17 test_sdk.cpp $(pkg-config --cflags --libs snos-c) -o cpp-client
./cpp-client
bin/snos-prepare --help
```

Keep the entire directory together and use a path without spaces for the
shell commands above. Include `<snos_sdk.h>` first. Recompile consumers
against each new SDK. The interface is experimental. The archive contains
no input data or proof keys. The scope and remaining OS work are described
in [README.md](README.md) and [DISPATCH.md](DISPATCH.md).

## What the check covers

`check-dist` repacks the same input files and requires byte-identical output,
checks both sets of SHA-256 digests, extracts into a temporary directory and
builds and runs both consumers there. It also exercises the installed CLI.
Packaging fixes file order, ownership, permissions and timestamps. This
guarantee applies to identical input bytes and packaging tools. Compiler
flags, toolchains and changes to the documentation can change archive bytes.
