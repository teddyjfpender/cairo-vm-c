"""Public adapter tests. Run with Python alone, without a VM or any archive.

    python3 -B blood/stack/modern/chain_tests.py

The synthetic CASM exercises the image format. The class hash and signatures
are placeholders and are never submitted as valid Starknet transactions.
"""
from copy import deepcopy
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from unittest import TestCase, main
from unittest.mock import patch

import chain


def transaction(nonce):
    return dict(type="INVOKE", version="0x3", sender_address="0x80", nonce=hex(nonce), tip="0x6",
                signature=["0x7", "0x8"], calldata=["0x9"], account_deployment_data=[],
                paymaster_data=[], nonce_data_availability_mode="L1", fee_data_availability_mode="L1",
                resource_bounds={k: dict(max_amount="0x4", max_price_per_unit="0x5") for k in chain.GAS})


def block(height, *nonces):
    return dict(block_number=height, timestamp=height + 100, sequencer_address="0x20",
                parent_hash=hex(height + 15), block_hash=hex(height + 16),
                starknet_version="0.14.4", l1_da_mode="BLOB", transaction_count=len(nonces),
                transactions=[transaction(n) for n in nonces],
                l1_gas_price=dict(price_in_fri="0x1"), l2_gas_price=dict(price_in_fri="0x2"),
                l1_data_gas_price=dict(price_in_fri="0x3"))


def example():
    parent = dict(height=9, hash="0x19", history={str(i): hex(i + 16) for i in range(10)},
                  reads=[["H", "0x80", "0x0", "0x42"], ["H", chain.STRK, "0x0", "0x42"],
                         ["N", "0x80", "0x0", "0x7"], ["S", "0x2", "0x0", "0x80"]])
    entry = dict(selector="0x2a", offset=0, builtins=["pedersen", "range_check"])
    casm = dict(prime=hex(chain.PRIME), bytecode=["0x208b7fff7fff7ffe"],
                hints=[[0, [{"AllocSegment": {"dst": {"register": "AP", "offset": 0}}}]]],
                entry_points_by_type=dict(CONSTRUCTOR=[], EXTERNAL=[entry], L1_HANDLER=[]))
    classes = {"0x42": {"version": [1, 7, 0], "class": casm}}
    return dict(chain_id="SN_MAIN", parent=parent, classes=classes,
                blocks=[block(10, 7, 8), block(11, 9)])


def expected_words():
    # Independent golden encoding. Only the first block binds classes and
    # only the very first envelope carries parent storage.
    token = int(chain.STRK, 16)
    header = [0x534e5637, token, 1, 0x42, 1, 1, 0x208b7fff7fff7ffe,
              1, 0, 0, 32768, 0, 1, 1, 0x2a, 0, 2, 2, 1,
              1, 0x80, 7, 2, 2, token, 0x42, 0x80, 0x42, 2]

    def tx(h, nonce, slots):
        return [h, h + 100, 0x20, 1, 2, 3, 0x80, nonce, 6, 4, 5, 4, 5, 4, 5,
                2, 7, 8, 1, 9, nonce, *slots, h + 6]

    return header + tx(10, 7, [1, 2, 0, 128]) + tx(10, 8, [0]) + [0, 1] + tx(11, 9, [0])


class Adapter(TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.directory = Path(temp.name)
        self.source = self.directory / "example.json"
        self.image = self.directory / "example.words"

    def invoke(self, text, *extra):
        self.source.write_text(text)
        return subprocess.run([sys.executable, "-B", chain.__file__, "--json", self.source, self.image,
                               *extra], capture_output=True, text=True)

    def test_cli_round_trip_and_words(self):
        document = example()
        export = self.directory / "export.json"
        result = self.invoke(json.dumps(document), "--export", export)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(export.read_bytes()), document)
        self.assertEqual(self.image.read_text(), "".join(f"{n:#x}\n" for n in expected_words()))
        document["classes"]["0x42"]["version"] = [1, 6, 99]
        expected = expected_words()
        expected[4] = 0
        self.assertEqual(list(chain.words(document)), expected)

    @patch.object(chain, "HEIGHTS", range(10, 12))
    def test_projection_requires_no_state_updates_traces_or_receipts(self):
        doc = example()
        parent = doc["parent"]
        anchor = dict(height=9, parent=parent["hash"], root="0x55", reads=parent["reads"][:-1],
                      classes=doc["classes"])
        archive = {"history.json": dict(root="0x55", hashes=parent["history"], alias_counter="0x80"),
                   "aliases.json": dict(height=9, aliases={})}
        for row in doc["blocks"]:
            wrapped = [dict(transaction=tx) for tx in row["transactions"]]
            archive[f"{row['block_number']}.json"] = dict(block=dict(row, transactions=wrapped))
        self.assertEqual(chain.inputs(archive, anchor), doc)
        self.assertEqual(list(chain.words(chain.inputs(archive, anchor))), expected_words())
        archive["10.json"]["update"] = {"state_diff": "poison"}
        archive["10.json"]["traces"] = ["poison"]
        archive["10.json"]["block"]["transactions"][0]["receipt"] = "poison"
        self.assertEqual(chain.inputs(archive, anchor), doc)
        self.assertEqual(chain.inputs(archive, anchor, prefix=1)["blocks"], doc["blocks"][:1])

    def test_history_switches_to_the_first_new_hash_after_ten_heights(self):
        document = example()
        document["blocks"].extend(block(height, height - 2) for height in range(12, 21))
        self.assertEqual(list(chain.words(document))[-1], 0x1a)

    def test_malformed_json_preserves_outputs(self):
        raw = json.dumps(example())
        export = self.directory / "export.json"
        self.image.write_bytes(b"old image")
        export.write_bytes(b"old export")
        malformed = {
            "truncated": raw[:-1],
            "duplicate key": raw.replace('"nonce": "0x7"', '"nonce": "0x7", "nonce": "0x7"'),
            "non-finite": raw.replace('"timestamp": 110', '"timestamp": NaN'),
            "late invalid nonce": raw.replace('"nonce": "0x9"', '"nonce": "0x8"'),
        }
        for label, text in malformed.items():
            with self.subTest(case=label):
                result = self.invoke(text, "--export", export)
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(result.stdout, "")
                self.assertEqual(self.image.read_bytes(), b"old image")
                self.assertEqual(export.read_bytes(), b"old export")
                self.assertEqual(set(self.directory.iterdir()), {self.image, self.source, export})

    def test_overlapping_export_paths_are_rejected(self):
        raw = json.dumps(example())
        for path in (self.source, self.image):
            with self.subTest(export=path.name):
                result = self.invoke(raw, "--export", path)
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(self.source.read_text(), raw)
                self.assertFalse(self.image.exists())

    def test_atomic_rejection(self):
        base = example()
        parent = ("parent",)
        casm = ("classes", "0x42", "class")
        last = ("blocks", 1)
        tx = (*last, "transactions", 0)
        bounds = (*tx, "resource_bounds", "l2_gas")
        cases = [
            (("chain_id",), "SN_OTHER"),
            ((*parent, "height"), 8),
            ((*parent, "hash"), "0x17"),
            ((*parent, "history", "4"), "0x0"),
            ((*parent, "reads"), base["parent"]["reads"] * 2),
            ((*parent, "reads"), base["parent"]["reads"][:-1]),
            ((*parent, "reads", 3, 3), "0x7f"),
            ((*parent, "reads", 0, 3), "0x43"),
            (("classes", "0x42", "version"), [1, 7]),
            (("classes", "0x42", "version"), [True, 7, 0]),
            ((*casm, "prime"), "0x7"),
            ((*casm, "bytecode"), []),
            ((*casm, "bytecode"), [hex(chain.PRIME)]),
            ((*casm, "hints", 0, 0), 1),
            ((*casm, "entry_points_by_type", "EXTERNAL", 0, "offset"), 1),
            ((*last, "starknet_version"), "0.14.3"),
            ((*last, "block_number"), 10),
            ((*last, "block_number"), 12),
            ((*last, "parent_hash"), "0x19"),
            ((*last, "timestamp"), 109),
            ((*last, "l1_da_mode"), "CALLDATA"),
            ((*last, "transaction_count"), True),
            ((*last, "transaction_count"), 2),
            ((*last, "transactions"), []),
            ((*last, "l1_gas_price", "price_in_fri"), "0x0"),
            (("blocks", 0, "transactions", 1, "nonce"), "0x7"),
            ((*tx, "nonce"), "0x8"),
            ((*tx, "nonce"), "0xa"),
            ((*tx, "version"), "0x1"),
            ((*tx, "type"), "DECLARE"),
            ((*tx, "sender_address"), "0x81"),
            ((*tx, "signature"), ["0x01"]),
            ((*tx, "calldata"), ["0x0"] * 4097),
            ((*tx, "paymaster_data"), ["0x1"]),
            ((*tx, "account_deployment_data"), ["0x1"]),
            ((*tx, "nonce_data_availability_mode"), "L2"),
            ((*tx, "fee_data_availability_mode"), "L2"),
            ((*tx, "receipt"), {}),
            ((*bounds, "max_amount"), hex(1 << 32)),
            ((*bounds, "max_price_per_unit"), hex(1 << 63)),
        ]
        self.image.write_bytes(b"prior image")
        for path, bad in cases:
            with self.subTest(path=path, value=str(bad)[:24]):
                doc = deepcopy(base)
                node = doc
                for key in path[:-1]:
                    node = node[key]
                node[path[-1]] = bad
                with self.assertRaises(ValueError):
                    chain.write_image(doc, self.image)
                self.assertEqual(self.image.read_bytes(), b"prior image")
                self.assertEqual(list(self.directory.iterdir()), [self.image])

    def test_bad_last_transaction_never_creates_destination(self):
        doc = example()
        doc["blocks"][-1]["transactions"][0]["nonce"] = "0x0"
        with self.assertRaisesRegex(ValueError, "parent nonce"):
            chain.write_image(doc, self.image)
        self.assertFalse(self.image.exists())
        self.assertEqual(list(self.directory.iterdir()), [])


if __name__ == "__main__":
    main()
