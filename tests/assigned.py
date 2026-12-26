"""Positive round trip and corruptions of an assigned frame."""
import io
import json
from hashlib import sha256
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import assigned


def line(row):
    return json.dumps(row).encode() + b"\n"


image = line(dict(profile=assigned.PROFILE, image=0, class_hash="0x42",
                  words=[0x482480017fff8000, 3, 0x208b7fff7fff7ffe]))
data = dict(block=1, transaction=0, transaction_hash="0x22", path="execute",
            class_hash="0x42", profile=assigned.PROFILE, image=0,
            image_sha256=sha256(image).hexdigest(), initial=[0, 0, 3, 2],
            stop_pc=[2, 0], segments=[[0, [2, 0]], [[1, 0], [2, 0], 4, 7], []])
for fast in (False, True):
    for mutation in [{}, {"image_sha256": "00"*32}, {"class_hash": "wrong"},
                     {"segments": [[0, [2, 0]], [[1, 0], [2, 0], 4, None], []]},
                     {"segments": [[0, [2, 0]], [[1, 0], [2, 0], 4, 8], []]}]:
        frame = line(dict(data, **mutation))
        try:
            result, = assigned.answer(io.BytesIO(image + frame), fast)
        except ValueError:
            if not mutation:
                raise
        else:
            assert not mutation, mutation
            assert result["registers"] == [[0, 0, 3, 2], [0, 2, 4, 2], [2, 0, 4, 0]]
            assert result["request_sha256"] == sha256(frame).hexdigest()
print("assigned CPU: both engines, identity, conflicting value and missing witness checked")
