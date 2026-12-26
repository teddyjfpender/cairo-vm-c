#!/usr/bin/env python3
"""BLAKE2s kernels against hashlib and an RFC 7693 transcription."""
import ctypes as c
import hashlib
import tempfile
from random import Random

from field import Felt, P, library

IV = (0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A, 0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19)
SIGMA = ("0123456789abcdef", "ea489fd61c02b753", "b8c052fdae367194", "7931dcbe265a40f8",
         "905724afe1bc683d", "2c6a0b834d75fe19", "c51fed4a0763928b", "db7ec13950f4862a",
         "6fe9b308c2d714a5", "a2847615fb9e3cd0")
MIXES = ((0, 4, 8, 12), (1, 5, 9, 13), (2, 6, 10, 14), (3, 7, 11, 15),
         (0, 5, 10, 15), (1, 6, 11, 12), (2, 7, 8, 13), (3, 4, 9, 14))
U32 = c.c_uint32
MASK = 0xFFFFFFFF


class Message(c.Structure):
    _fields_ = [("data", c.POINTER(Felt)), ("count", c.c_size_t)]


def compress(h, m, count, last):
    v = [*h, *IV]
    v[12] ^= count
    if last:
        v[14] ^= MASK

    def rotate(x, n):
        return (x >> n | x << (32-n)) & MASK

    for order in SIGMA:
        order = [int(x, 16) for x in order]
        for i, (a, b, d, e) in enumerate(MIXES):
            for x, r, s in ((m[order[2*i]], 16, 12), (m[order[2*i+1]], 8, 7)):
                v[a] = (v[a]+v[b]+x) & MASK
                v[e] = rotate(v[e] ^ v[a], r)
                v[d] = (v[d]+v[e]) & MASK
                v[b] = rotate(v[b] ^ v[d], s)
    return [x ^ v[i] ^ v[i+8] for i, x in enumerate(h)]


def oracle(values):
    data = b""
    for x in values:
        words = [x >> 32, x & MASK] if x < 2**63 else [(x + 2**255) >> 32*i & MASK for i in range(7, -1, -1)]
        data += b"".join(w.to_bytes(4, "little") for w in words)
    return int.from_bytes(hashlib.blake2s(data).digest(), "little") % P


def felts(values):
    return (Felt * max(len(values), 1))(*map(Felt, values))


def check(lib):
    rng = Random(0x7693)
    edge = [0, 1, 2**32-1, 2**32, 2**63-1, 2**63, 2**64-1, 2**64, 2**128, 2**192, 2**251, P-1, P-2]

    def draw():
        kind = rng.randrange(4)
        return rng.choice(edge) if kind == 0 else rng.randrange(2**63) if kind == 1 else rng.randrange(P)

    lib.cvm_blake_compress.argtypes = [c.POINTER(U32)]*3 + [U32, c.c_int]
    lib.cvm_blake_compress.restype = None
    for i in range(1500):
        h, m = ([rng.choice((0, MASK, rng.getrandbits(32))) for _ in range(n)] for n in (8, 16))
        count, last = rng.choice((0, 1, MASK, rng.getrandbits(32))), i & 1
        state, out = (U32*8)(*h), (U32*8)()
        lib.cvm_blake_compress(out, state, (U32*16)(*m), count, last)
        want = compress(h, m, count, last)
        assert list(out) == want and list(state) == h
        lib.cvm_blake_compress(state, state, (U32*16)(*m), count, last)
        assert list(state) == want
    assert compress([IV[0] ^ 0x01010020, *IV[1:]], [0x636261]+[0]*15, 3, 1) == [
        int.from_bytes(hashlib.blake2s(b"abc").digest()[4*i:4*i+4], "little") for i in range(8)]

    hash_felts = lib.cvm_blake_felts
    hash_felts.argtypes, hash_felts.restype = [c.POINTER(Felt), c.POINTER(Felt), c.c_size_t], None
    # Published vectors of starknet-types-core 0.2.4.
    for data, want in (([0], 0x5768AF071A2F8DF7C9DF9DC4CA0E7A1C5908D5EFF88AF963C3264F412DBDF43),
                       ([1, 2], 0x5534C03A14B214436366F30E9C77B6E56C8835DE7DC5AEE36957D4384CCE66D)):
        assert oracle(data) == want
        out = Felt()
        hash_felts(out, felts(data), len(data))
        assert int(out) == want
    messages = [[draw() for _ in range(n)] for n in range(70) for _ in range(6)]
    messages += [[2**63]*n for n in range(9)] + [[7]*n for n in range(40)]
    for data in messages:
        out = Felt()
        hash_felts(out, felts(data), len(data))
        assert int(out) == oracle(data), data

    pairs = lib.cvm_blake_pairs
    pairs.argtypes, pairs.restype = [c.POINTER(Felt), c.POINTER(Felt), c.c_size_t], None
    for n in [*range(70), 257]:
        data = [draw() for _ in range(2*n)]
        want = [oracle(data[2*i:2*i+2]) for i in range(n)]
        source, out = felts(data), (Felt*(n+1))()
        out[n] = Felt(99)
        pairs(out, source, n)
        assert [int(x) for x in out[:n]] == want and int(out[n]) == 99
        pairs(source, source, n)
        assert [int(x) for x in source[:n]] == want

    many = lib.cvm_blake_many
    many.argtypes, many.restype = [c.POINTER(Felt), c.POINTER(Message), c.c_size_t], None
    for n in [*range(20), 31, 32, 33, 48, 49, 100, 300]:
        for longest in (0, 1, 5, 40):
            rows = [[draw() for _ in range(rng.randint(0, longest))] for _ in range(n)]
            keep = [felts(row) for row in rows]
            inputs = (Message*max(n, 1))(*(Message(k, len(r)) for k, r in zip(keep, rows)))
            out = (Felt*(n+1))()
            many(out, inputs, n)
            assert [int(x) for x in out[:n]] == [oracle(r) for r in rows], (n, longest)
    print("blake: compressions, encodings, messages, pairs in and out of place and mixed batches passed")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as temp:
        check(library(temp, "blake", "felt"))
