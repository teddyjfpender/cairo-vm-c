"""Check public byte hashes and complete SHA-2 chains, including padding.

Pass --blake3 for an additional independent randomized comparison with the
Python blake3 package. The default checks need only the standard library.
"""
import argparse
import ctypes as c
import hashlib
import random
import secrets
from pathlib import Path


def check(condition, detail):
    if not condition:
        raise ValueError(detail)


def sha2(lib, width, msg):
    iv = (0x6a09e667f3bcc908, 0xbb67ae8584caa73b, 0x3c6ef372fe94f82b, 0xa54ff53a5f1d36f1,
          0x510e527fade682d1, 0x9b05688c2b3e6c1f, 0x1f83d9abfb41bd6b, 0x5be0cd19137e2179)
    state = (c.c_ulong * 8)(*(x >> (64-width) for x in iv))
    word, block = width // 8, 2 * width
    n = len(msg)
    padded = msg + b"\x80" + bytes((-n-1-2*word) % block) + (8*n).to_bytes(2*word, "big")
    f = getattr(lib, f"cvm_sha{width * 8}_block")
    f.restype = None
    for start in range(0, len(padded), block):
        words = (c.c_ulong * 16)(*(int.from_bytes(padded[i:i+word], "big")
                                   for i in range(start, start+block, word)))
        f(state, words)
    return b"".join(x.to_bytes(word, "big") for x in state)


def digest(lib, name, msg, n=32):
    # Misaligned, aliased input and output with canaries on both sides.
    buf = c.create_string_buffer(b"!" + msg.ljust(n, b"?") + b"#")
    data = c.byref(buf, 1)
    f = getattr(lib, "cvm_" + name)
    f.restype = None
    args = [data if msg else None, c.c_size_t(len(msg))]
    if name.startswith("shake"):
        args.insert(0, c.c_size_t(n))
    rest = buf.raw[1+n:]
    f(data if n else None, *args)
    check(buf.raw[0:1] == b"!" and buf.raw[n+1:] == rest, (name, len(msg), n, "overwrite"))
    return buf.raw[1:n+1]


def verify(lib, seed, extended):
    rng = random.Random(seed)
    # Python blake3 1.0.12, with the upstream repeated 0..250 input pattern.
    vectors = {
        0: "af1349b9f5f9a1a6a0404dea36dcc9499bcb25c9adc112b7cc9a93cae41f3262",
        1: "2d3adedff11b61f14c886e35afa036736dcd87a74d27b5c1510225d0f592e213",
        63: "e9bc37a594daad83be9470df7f7b3798297c3d834ce80ba85d6e207627b7db7b",
        64: "4eed7141ea4a5cd4b788606bd23f46e212af9cacebacdc7d1f4c6dc7f2511b98",
        65: "de1e5fa0be70df6d2be8fffd0e99ceaa8eb6e8c93a63f2d8d1c30ecb6b263dee",
        1023: "10108970eeda3eb932baac1428c7a2163b0e924c9a9e25b35bba72b28f70bd11",
        1024: "42214739f095a406f3fc83deb889744ac00df831c10daa55189b5d121c855af7",
        1025: "d00278ae47eb27b34faecf67b4fe263f82d5412916c1ffd97c8cb7fb814b8444",
        2048: "e776b6028c7cd22a4d0ba182a8bf62205d2ef576467e838ed6f2529b85fba24a",
        3072: "b98cb0ff3623be03326b373de6b9095218513e64f1ee2edd2525c7ad1e5cffd2",
        4097: "9b4052b38f1c5fc8b1f9ff7ac7b27cd242487b3d890d15c96a1c25b8aa0fb995",
        8193: "bab6c09cb8ce8cf459261398d2e7aef35700bf488116ceb94a36d0f5f1b7bc3b",
        16384: "f875d6646de28985646f34ee13be9a576fd515f76b5b0a26bb324735041ddde4",
        16385: "1dabe216be2578830263b049de1639f39f05a4da616b9b78c7a5e4e41662fd1f",
        31744: "62b6960e1a44bcc1eb1a611a8d6235b6b4b78f32e7abc4fb4c6cdcce94895c47",
        102400: "bc3e3d41a1146b069abffad3c0d44860cf664390afce4d9661f7902e7943e085",
    }
    for n, wanted in vectors.items():
        msg = bytes(i % 251 for i in range(n))
        check(digest(lib, "blake3", msg).hex() == wanted, ("blake3", n))
    sizes = [0, 1] + [x+d for x in [56, 64, 112, 128, 136, 168, 272, 336, 1024,
                                  2048, 4096, 8192, 16384, 32768] for d in (-1, 0, 1)]
    for n in sizes + [rng.randrange(4096) for _ in range(80)]:
        msg = rng.randbytes(n)
        for width in (32, 64):
            want = hashlib.new(f"sha{width*8}", msg).digest()
            check(sha2(lib, width, msg) == want, ("sha2", width, n))
        check(digest(lib, "sha3_256", msg) == hashlib.sha3_256(msg).digest(), ("sha3", n))
        for width in (128, 256):
            ref = getattr(hashlib, f"shake_{width}")(msg)
            for m in [0, 1, 32, 135, 136, 137, 167, 168, 169, 509]:
                check(digest(lib, f"shake{width}", msg, m) == ref.digest(m), ("shake", width, n, m))
    if extended:
        import blake3
        for n in sizes + [rng.randrange(200000) for _ in range(512)] + [2**20, 2**20+1]:
            msg = rng.randbytes(n)
            check(digest(lib, "blake3", msg) == blake3.blake3(msg).digest(), ("blake3", n))
    print("passed byte hash and SHA-2 comparisons", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--blake3", action="store_true")
    parser.add_argument("--seed", type=int, default=secrets.randbits(64))
    parser.add_argument("lib", type=Path, nargs="?", default=Path("build/libcvm.so"))
    args = parser.parse_args()
    print(args.lib, "seed", args.seed, flush=True)
    verify(c.CDLL(str(args.lib.resolve())), args.seed, args.blake3)
