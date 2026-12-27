#!/usr/bin/env python3
"""Do what README.md says, as a stranger would: every block of the quick start, in an
empty folder with an empty home. This checkout stands in for the repository on GitHub.

    python3 tests/readme.py          all of it. Needs Cargo and, for serde_json, the network
    python3 tests/readme.py C        only one language"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
URL = "https://github.com/teddyjfpender/cairo-vm-c"
SAYS = {"Rust": "returned [0x2a]", "C": "returned 42, used 10000 gas"}


def blocks(text):
    """(language of the section, kind of block, its text, the file it belongs into)"""
    text = text.split("## Quick start\n")[1].split("\n## ")[0]
    out, section = [], None
    for part in re.split(r"(?m)^### ", text):
        end = 0
        for m in re.finditer(r"^```(\w+)\n(.*?)^```$", part, re.M | re.S):
            file = re.findall(r"Put this into `([^`]+)`", part[end:m.start()])
            out.append((section or part.split("\n")[0], m[1], m[2], file[-1] if file else None))
            end = m.end()
        section = None
    return out


def main(wanted):
    parts = blocks((ROOT/"README.md").read_text())
    names = [name for name, *_ in parts]
    assert set(names[1:]) == set(SAYS) and names[0] not in SAYS, names
    with tempfile.TemporaryDirectory() as tmp:
        work, home = Path(tmp)/"work", Path(tmp)/"home"
        work.mkdir()
        home.mkdir()
        user = Path.home()
        env = dict(os.environ, HOME=str(home), GIT_CONFIG_COUNT="1", GIT_CONFIG_VALUE_0=URL,
                   GIT_CONFIG_KEY_0=f"url.{ROOT.as_uri()}.insteadOf", CARGO_NET_GIT_FETCH_WITH_CLI="true",
                   CARGO_HOME=os.environ.get("CARGO_HOME", str(user/".cargo")),
                   RUSTUP_HOME=os.environ.get("RUSTUP_HOME", str(user/".rustup")))
        for name in ("CARGO_TARGET_DIR", "PKG_CONFIG_PATH", "PREFIX", "MAKEFLAGS", "CC", "CFLAGS"):
            env.pop(name, None)
        for language in wanted:
            script = ["set -e"]
            for section, kind, text, file in parts:
                if section not in (names[0], language):
                    continue
                if kind == "sh":
                    script.append(text if section != names[0] else f"[ -d cairo-vm-c ] || {text}")
                else:
                    assert file, f"the README does not say where this {kind} belongs"
                    script.append(f"cat > {file} <<'END_OF_FILE'\n{text}END_OF_FILE")
            if language == "Rust":
                script.append("cargo run")      # the sentence below the program
            print("\n".join(script), flush=True)
            done = subprocess.run(["bash", "-c", "\n".join(script)], cwd=work, env=env, text=True,
                                  stdout=subprocess.PIPE)
            print(done.stdout)
            assert done.returncode == 0 and SAYS[language] in done.stdout, language
    print("readme: the quick start works in", " and ".join(wanted))


if __name__ == "__main__":
    main(sys.argv[1:] or list(SAYS))
