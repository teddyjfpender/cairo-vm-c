"""Write poseidon_keys.h from the definition of the Starknet Poseidon constants.

    poseidon_keys.py            write the file
    poseidon_keys.py --check    fail if it differs

Constant i of the 91 rounds is SHA-256("Hades" i) modulo the field prime. In a
partial round only the third element is cubed, so what is added to the other two
moves through the matrix into the next round. That leaves 107 of 273 constants."""
from hashlib import sha256
from pathlib import Path
import sys

P = 2**251 + 17 * 2**192 + 1
FILE = Path(__file__).with_name("poseidon_keys.h")


def keys():
    raw = [int(sha256(f"Hades{i}".encode()).hexdigest(), 16) % P for i in range(3 * 91)]
    out, moved = [], (0, 0, 0)
    for r in range(91):
        a, b, c = ((x + y) % P for x, y in zip(raw[3*r:3*r+3], moved))
        if 4 <= r < 87:
            out.append(c)
            moved = 3*a + b, a - b, a + b      # rows (3,1,1), (1,-1,1), (1,1,-2)
        else:
            out += [a, b, c]
            moved = 0, 0, 0
    return out


def main():
    rows = ["    {{" + ", ".join(f"{k >> 64*i & 2**64-1:#x}UL" for i in range(4)) + "}}" for k in keys()]
    text = "/* Written by poseidon_keys.py. */\nstatic const Felt keys[] = {\n" + ",\n".join(rows) + "\n};\n"
    if sys.argv[1:] == ["--check"]:
        sys.exit(FILE.read_text() != text and "poseidon_keys.h is not what poseidon_keys.py writes")
    FILE.write_text(text)


if __name__ == "__main__":
    main()
