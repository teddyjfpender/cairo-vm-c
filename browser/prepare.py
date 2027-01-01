"""Generate a wasm32 copy with 64-bit Cairo words. Leave size_t native."""
from pathlib import Path
import re

for folder in ('src', 'include'):
    out = Path('build/wasm') / folder
    out.mkdir(parents=True, exist_ok=True)
    for path in Path(folder).iterdir():
        s = path.read_text()
        s = re.sub(r"__builtin_(clz|ctz|popcount)l\b", r"__builtin_\1ll", s)
        s = re.sub(r'\blong\b', 'long long', s)
        s = re.sub(r'\b(U?)LONG_(MAX|MIN)\b', r'\1LLONG_\2', s)
        s = re.sub(r'\b(0x[\da-fA-F]+|\d+)(U?)L\b', r'\1\2LL', s)
        (out / path.name).write_text(s)
