"""Check Invoke v3 identifiers and fee payments in the pinned 0.14.4 window.

The C VM supplies the Poseidon permutation. Python packs RPC fields, applies
the rate-two sponge and prices the archived resource counts. This tool does
not derive protocol resource usage, execute contracts or check signatures.
"""
import argparse
from collections import Counter
from copy import deepcopy
import ctypes as c
from pathlib import Path

from frames import check, hexes, read_archive, vm
from routes import selector

CHAIN = int.from_bytes(b"SN_MAIN", "big")
STRK = 0x4718F5A0FC34CC1AF16A1CDEE98FFB20C31F5CD61D6AB07201858F4287C938D
RESOURCES = (("l1_gas", b"L1_GAS"), ("l2_gas", b"L2_GAS"), ("l1_data_gas", b"L1_DATA"))
TX_FIELDS = {"type", "version", "sender_address", "tip", "resource_bounds", "paymaster_data",
             "nonce", "nonce_data_availability_mode", "fee_data_availability_mode",
             "account_deployment_data", "calldata", "signature"}
poseidon = vm.bind("poseidon", c.c_int, c.POINTER(vm.Felt), c.POINTER(vm.Felt))


def word(text, upper=vm.P):
    check(isinstance(text, str) and text.startswith("0x"), "hexadecimal word required")
    value = int(text, 16)
    check(0 <= value < upper, "out-of-range word")
    return value


def digest(words):
    # Absorb two felts per permutation, append one then zero-pad the rate.
    data = [*words, 1]
    if len(data) % 2:
        data.append(0)
    state = (vm.Felt * 3)()
    for i in range(0, len(data), 2):
        for j in range(2):
            state[j] = vm.Felt.parse(str((int(state[j]) + data[i+j]) % vm.P))
        check(poseidon(state, state), "Poseidon permutation")
    return int(state[0])


def invoke_hash(tx):
    check(TX_FIELDS <= tx.keys() <= TX_FIELDS | {"proof_facts"}, "unsupported Invoke fields")
    check(tx["type"] == "INVOKE" and tx["version"] == "0x3", "expected Invoke v3")
    check(tx["nonce_data_availability_mode"] == tx["fee_data_availability_mode"] == "L1",
          "expected L1 data availability")
    check(tx["paymaster_data"] == tx["account_deployment_data"] == tx.get("proof_facts", []) == [],
          "unsupported auxiliary data")
    bounds = tx["resource_bounds"]
    check(bounds.keys() == {k for k, _ in RESOURCES}, "unexpected gas resources")
    costs = [word(tx["tip"], 1 << 64)]
    for key, tag in RESOURCES:
        spec = bounds[key]
        check(spec.keys() == {"max_amount", "max_price_per_unit"}, "unexpected resource fields")
        amount = word(spec["max_amount"], 1 << 64)
        price = word(spec["max_price_per_unit"], 1 << 128)
        costs.append((int.from_bytes(tag, "big") << 192) | (amount << 128) | price)
    empty = digest([])
    return digest([int.from_bytes(b"invoke", "big"), 3, word(tx["sender_address"], 1 << 251),
                   digest(costs), empty, CHAIN, word(tx["nonce"]), 0, empty,
                   digest(map(word, tx["calldata"]))])


def fee_amount(block, tx, gas):
    check(gas.keys() == {k for k, _ in RESOURCES}, "unexpected gas vector")
    total = 0
    for key, _ in RESOURCES:
        amount = vm.natural(gas[key])
        price = word(block[key + "_price"]["price_in_fri"], 1 << 128)
        cap = tx["resource_bounds"][key]
        check(amount <= word(cap["max_amount"], 1 << 64), "resource quantity above cap")
        check(0 < price <= word(cap["max_price_per_unit"], 1 << 128), "gas price outside cap")
        if key == "l2_gas":
            price += word(tx["tip"], 1 << 64)
            check(price < 1 << 128, "tipped gas price overflow")
        total += price * amount
        check(total < 1 << 128, "fee overflow")
    return total


def verify(data, index):
    block = data["block"]
    check(block["starknet_version"] == "0.14.4" and block["l1_da_mode"] == "BLOB",
          "wrong block version or DA mode")
    record = block["transactions"][index]
    tx, receipt = record["transaction"], record["receipt"]
    trace = data["traces"][index]
    root = trace["trace_root"]
    digest_value = invoke_hash(tx)
    check(digest_value == word(data["hashes"]["transactions"][index])
          == word(receipt["transaction_hash"]) == word(trace["transaction_hash"]),
          "Invoke v3 transaction hash")
    check(root["execution_resources"] == receipt["execution_resources"], "trace/receipt gas")
    amount = fee_amount(block, tx, root["execution_resources"])
    fee = receipt["actual_fee"]
    check(fee["unit"] == "FRI" and word(fee["amount"], 1 << 128) == amount, "receipt fee")

    sender = word(tx["sender_address"], 1 << 251)
    sequencer = word(block["sequencer_address"], 1 << 251)
    call = root["fee_transfer_invocation"]
    check(word(call["caller_address"]) == sender and word(call["contract_address"]) == STRK
          and word(call["entry_point_selector"]) == selector("transfer")
          and hexes(call["calldata"]) == [sequencer, amount, 0], "fee transfer arguments")
    check(not call["is_reverted"] and not call["calls"] and hexes(call["result"]) == [1],
          "fee transfer failed")
    event, = call["events"]
    final = receipt["events"][-1]
    check(word(final["from_address"]) == STRK and event["order"] == 0, "fee event origin")
    for e in (event, final):
        check(hexes(e["keys"]) == [selector("Transfer"), sender, sequencer]
              and hexes(e["data"]) == [amount, 0], "fee event payload")
    return digest_value, amount


def controls(first):
    # Check that changing a single field is detected by the appropriate
    # independent comparison. No negative case mutates the archived inputs.
    block, trace = first["block"], first["traces"][0]["trace_root"]
    record = block["transactions"][0]
    tx = record["transaction"]
    cases = [
        (tx, "nonce", hex(word(tx["nonce"]) + 1), "Invoke v3 transaction hash"),
        (tx, "calldata", tx["calldata"] + ["0x0"], "Invoke v3 transaction hash"),
        (tx, "tip", "0x1", "Invoke v3 transaction hash"),
        (tx["resource_bounds"]["l2_gas"], "max_amount", hex(1 << 64), "out-of-range word"),
        (tx, "fee_data_availability_mode", "L2", "expected L1 data availability"),
        (trace["execution_resources"], "l2_gas", 0, "trace/receipt gas"),
        (block["l2_gas_price"], "price_in_fri", "0x1", "receipt fee"),
        (record["receipt"]["actual_fee"], "amount", "0x0", "receipt fee"),
        (trace["fee_transfer_invocation"], "calldata", [], "fee transfer arguments"),
        (record["receipt"]["events"][-1], "data", [], "fee event payload"),
    ]
    for obj, key, invalid, reason in cases:
        saved = obj[key]
        obj[key] = invalid
        try:
            verify(first, 0)
        except ValueError as error:
            check(str(error) == reason, error)
        else:
            raise AssertionError(("accepted mutation", key))
        finally:
            obj[key] = saved
    print(len(cases), "invalid envelope and fee controls rejected")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("fixtures", type=Path)
    args = p.parse_args()
    modern = read_archive(args.fixtures, "modern")
    controls(deepcopy(modern["20061000.json"]))
    totals = Counter()
    for height in range(20061000, 20061100):
        data = modern[f"{height}.json"]
        block = data["block"]
        check(block["block_number"] == height, "wrong block number")
        rows = block["transactions"]
        check(len(rows) == len(data["traces"]) == len(data["hashes"]["transactions"])
              == block["transaction_count"], "transaction count")
        for index, row in enumerate(rows):
            verify(data, index)
            totals[row["receipt"]["execution_status"]] += 1
            totals["tipped"] += bool(word(row["transaction"]["tip"]))
    check(totals == {"SUCCEEDED": 279, "REVERTED": 95, "tipped": 188}, "coverage")
    print("374 Invoke v3 hashes, fee charges, transfer arguments and events matched", dict(totals))


if __name__ == "__main__":
    main()
