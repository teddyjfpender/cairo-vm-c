"""Build a deterministic local alpha source bundle from a committed tree.

Only Blood, its SDK and their public test inputs are included. The C and Rust peers, archives,
development checkout and locally generated files stay out of the bundle.
Run from the combined repo with Python 3.11+. No tag or upload is made.
"""
import argparse
import gzip
from hashlib import sha256
from io import BytesIO
from pathlib import Path
import re
import subprocess
import tarfile
import tomllib

ROOT = Path(__file__).resolve().parent.parent


def git(*args):
    return subprocess.check_output(["git", *args], cwd=ROOT)


def create(destination):
    commit = git("rev-parse", "--verify", "HEAD").decode().strip()
    manifest = git("show", f"{commit}:blood/rust/Cargo.toml")
    package = tomllib.loads(manifest.decode())["package"]
    version = package["version"]
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+-alpha\.[0-9]+", version):
        raise ValueError("expected a development version")
    prefix = f"cairo-vm-blood-{version}"
    inputs = git("archive", "--format=tar", commit, "--", "LICENSE", "blood/BUNDLE.md", "bench/real.words",
                 ":(glob)blood/*.blood", "blood/rust/build.rs",
                 "blood/rust/Cargo.lock", "blood/rust/Cargo.toml", "blood/rust/README.md",
                 ":(glob)blood/rust/**/*.rs", "blood/rust/tests/fixtures/batch.json",
                 "blood/rust/tests/fixtures/batch.words")
    url = f"https://github.com/teddyjfpender/cairo-vm-c/blob/{commit}/blood/"
    files = {"SOURCE": f"{commit}\n".encode()}
    with tarfile.open(fileobj=BytesIO(inputs), mode="r:") as source:
        for item in source:
            if item.isdir():
                continue
            if not item.isfile() or ".." in Path(item.name).parts or item.name.startswith("/"):
                raise ValueError(f"invalid archive entry {item.name}")
            name = item.name
            content = source.extractfile(item).read()
            if name == "blood/BUNDLE.md":
                name = "README.md"
                content = content.replace(b"](rust/", b"](blood/rust/")
            if name == "blood/rust/README.md":
                content = content.replace(b"../cairo-vm-c/blood/rust", f"../{prefix}/blood/rust".encode())
                for ref in ["stack/modern/chain.py", "WINDOW.md"]:
                    content = content.replace(f"](../{ref}".encode(), f"]({url}{ref}".encode())
            files[name] = content
    for required in ["LICENSE", "README.md", "bench/real.words", "blood/rust/Cargo.lock", "blood/rust/src/lib.rs",
                     "blood/rust/src/document.rs", "blood/rust/build.rs", "blood/chain.blood"]:
        if required not in files:
            raise ValueError(f"missing committed file {required}")
    compressed = BytesIO()
    with gzip.GzipFile(fileobj=compressed, mode="wb", mtime=0, filename="") as gzip_file:
        with tarfile.open(fileobj=gzip_file, mode="w|", format=tarfile.USTAR_FORMAT) as archive:
            for name, data in sorted(files.items()):
                entry = tarfile.TarInfo(f"{prefix}/{name}")
                entry.size = len(data)
                archive.addfile(entry, BytesIO(data))
    result = compressed.getvalue()
    digest = sha256(result).hexdigest()
    destination.mkdir(exist_ok=True, parents=True)
    path = destination / f"{prefix}-{commit[:12]}.tar.gz"
    if path.exists() and path.read_bytes() != result:
        raise ValueError(f"refusing to overwrite a different bundle at {path}")
    if not path.exists():
        with path.open("xb") as out:
            out.write(result)
    print(f"{digest}  {path}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, nargs="?", default=ROOT / "build")
    create(parser.parse_args().directory)
