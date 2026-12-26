"""Negative controls on a prefix of the pinned mainnet window."""
import argparse
import ctypes as c
from contextlib import closing, ExitStack
from copy import deepcopy
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "bench/contracts"))
from window import Window, balance_slot, check, checked, compare, envelope, meter, prepayment_gas
from window import vm, window_roots
from window_gas import Charge


def reject(observed, index, replacement):
    mutated = observed.copy()
    mutated[index] = replacement
    try:
        compare(mutated, observed, "negative control")
    except ValueError as exc:
        check(exc.args[0][1:3] == ("first difference", index), "wrong divergence")
        return
    raise AssertionError(("accepted mutation", index))


def meter_controls():
    # Two identical [[fp-3] + 1] loads, then ret. The same address is
    # charged only once. The unused argument is OS-marked and the complete
    # but untouched segment 3 contributes no holes.
    words = [0x480280017FFD8000, 0x480280017FFD8000, 0x208B7FFF7FFF7FFE]
    code = (vm.Felt * len(words))(*(vm.Felt.parse(str(x)) for x in words))
    with ExitStack() as cleanup:
        image = vm.program(code, len(words))
        check(image, "meter program")
        cleanup.callback(vm.release, image)
        handle = vm.new(image, (vm.Word * 5)(3, 8, 3, 3, 1), 5, 0)
        check(handle, "meter allocation")
        cleanup.callback(vm.free, handle)
        cells = [{"felt": str(i)} for i in range(3)]
        vm.load([[cells[1], {"ptr": [2, 0]}, cells[0], {"ptr": [4, 0]}], cells, cells], handle)
        initial = vm.Regs(vm.Addr(0, 0), 4, 4)
        vm.start(handle, initial)
        steps, holes = vm.Word(), vm.Word()
        checked(vm.execute(handle, 3, None, None, c.byref(steps), True))
        final = vm.regs(handle).row()
        check(steps.value == 3 and final == [4, 0, 6, 0], "meter fixture")
        checked(meter(handle, initial, 3, None, 0, c.byref(holes)))
        check(holes.value == 2, "initialized but unaccessed cells")
        checked(meter(handle, initial, 3, (vm.Word * 1)(2), 1, c.byref(holes)))
        check(holes.value == 0, "OS read-only marks")
        for count, seg in [(2, 2), (4, 2), (3, 1), (3, 5)]:
            check(meter(handle, initial, count, (vm.Word * 1)(seg), 1, c.byref(holes)),
                  ("accepted malformed meter input", count, seg))
        check(vm.regs(handle).row() == final, "meter mutated registers")


def fee_controls(chain, expected_log, sierra_log):
    block = dict(starknet_version="0.14.4", l1_da_mode="BLOB")
    sender = 42
    fee_key = envelope.STRK, balance_slot(sender)
    parent = {fee_key: 100, (17, 3): 0, (17, 5): 11}

    # The nonce header and payer's low slot are present even on a revert.
    # Cover a restored write, fee slot overlap, deallocation, allocation,
    # and constructor storage on a contract that already has a header.
    tx = dict(calldata=[], signature=[])
    for changes, deployments, cost, l2 in [
        ({}, {}, 128, 560000),
        ({(17, 5): 11}, {}, 128, 560000),
        ({fee_key: 80}, {}, 128, 560000),
        ({(17, 5): 0}, {}, 256, 600000),
        ({(17, 3): 1}, {}, 288, 1002000),
        ({(17, 3): 1}, {"0x11": "0x10"}, 320, 1002000),
    ]:
        gas = prepayment_gas(block, sender, parent, changes, deployments, chain.prices, tx, [], [])
        check(gas == dict(l1_gas=0, l1_data_gas=cost, l2_gas=l2), (changes, deployments, gas))

    # 5,288 OS steps + 312 live steps sits exactly at 14 blocks of 400.
    # One hole raises the charge. A reverted body keeps steps and Sierra gas,
    # dropping holes, syscall overhead and the builtin footprint.
    charge = Charge()
    charge.frame(312, 0, [], [], {})
    charge.sierra = 37

    def l2(events=()):
        return prepayment_gas(block, sender, parent, {}, {}, chain.prices, tx, events, [charge])["l2_gas"]

    check(l2() == 560037, "step boundary")
    charge.frame(0, 1, [], [], {})
    check(l2() == 600037, "hole over boundary")
    charge.frame(0, 0, ["ec_op"], [(2, 70)], chain.prices.syscall("CallContract")[0])
    check(l2() == 26*40000 + 37, "maximum builtin weight")
    charge.revert()
    check(l2() == 560037 and l2([(42, [1, 2], [3])]) == 560037 + 5*5120,
          "reverted charge and event cost")
    for name, n, expected in (("CallContract", 0, 81360), ("LibraryCall", 0, 78660),
                              ("GetBlockHash", 0, 810), ("Deploy", 2, 146820)):
        check(chain.prices.syscall(name, n)[1] == expected, name)

    # Change both copies in the archive so a receipt-vs-trace comparison
    # alone would pass. The first transaction, including fee payment, must
    # remain byte-for-byte identical until the postcondition rejects it.
    original = chain.modern["20061000.json"]
    try:
        for field in ("l1_gas", "l1_data_gas", "l2_gas", "messages_sent", "l1_da_mode", "call"):
            data = chain.modern["20061000.json"] = deepcopy(original)
            receipt = data["block"]["transactions"][0]["receipt"]
            trace = data["traces"][0]["trace_root"]
            if field == "l1_da_mode":
                data["block"][field] = "CALLDATA"
                reason = "unsupported prepayment profile"
            elif field == "call":
                trace["validate_invocation"]["execution_resources"]["l2_gas"] += 1
                reason = "call resources"
            elif field == "messages_sent":
                receipt[field] = [{}]
                reason = "message outside supported profile"
            else:
                for record in (receipt, trace):
                    record["execution_resources"][field] += 1
                reason = "prepayment resource mismatch"
            try:
                next(chain.sweep())
            except ValueError as exc:
                if field == "call":
                    check(reason in exc.args[0], (field, exc))
                else:
                    check(str(exc) == reason, (field, exc))
                if field != "l1_da_mode":
                    compare(chain.log, expected_log, field)
            else:
                raise AssertionError(("accepted mutation", field))
    finally:
        chain.modern["20061000.json"] = original
    # Repeat the paired L2 forgery on the first all-Sierra invocation.
    key = "20061006.json"
    original = chain.modern[key]
    try:
        data = chain.modern[key] = deepcopy(original)
        for record in (data["block"]["transactions"][2]["receipt"], data["traces"][2]["trace_root"]):
            record["execution_resources"]["l2_gas"] += 1
        try:
            for h, *_ in chain.sweep():
                check(h < 20061006, "forged Sierra fee accepted")
        except ValueError as exc:
            check(str(exc) == "prepayment resource mismatch", exc)
            compare(chain.log, sierra_log, "Sierra fee")
    finally:
        chain.modern[key] = original
    print("prepayment, rounding, rollback and syscall controls passed, 7 invalid profiles rejected")


def controls(chain, roots):
    observed, first, discarded = [], [], None
    for block, _, _, _, logs, _ in chain.sweep():
        if block == 20061000:
            first = deepcopy(chain.deltas)
            first_logs = logs
        if block == 20061006:
            sierra_log = logs[2]
            check(all(row[8] for row in sierra_log if row[0] == "enter"
                      and ".fee_transfer" not in row[1]), "all-Sierra control")
        for log in logs:
            observed.extend(log)
            if any(row[0] == "rollback" and row[1].endswith(".execute") for row in log):
                for i, row in enumerate(log):
                    if row[0] == "write" and ".execute" in log[i-2][1]:
                        discarded = len(observed) - len(log) + i
                        break
        if discarded is not None and block >= 20061006:
            break
    # Alter one observed return's gas, tag, step count, holes and builtin stop.
    index = next(i for i, r in enumerate(observed) if r[0] == "return" and r[7])
    row = observed[index]
    for pos, replacement in [(3, row[3]+1), (4, 1-row[4]), (5, row[5]+1), (8, row[8]+1),
                             (7, [(row[7][0][0], row[7][0][1]+1), *row[7][1:]])]:
        reject(observed, index, (*row[:pos], replacement, *row[pos+1:]))
    # A discarded write is absent from the final diff, but it must still be detected.
    check(discarded is not None, "missing discarded write")
    index = discarded
    row = observed[index]
    reject(observed, index, (*row[:3], row[3]+1))
    index = next(i for i, r in enumerate(observed) if r[0] == "rollback")
    reject(observed, index, ("commit", observed[index][1]))
    index = next(i for i, r in enumerate(observed) if r[0] == "response")
    row = observed[index]
    reject(observed, index, (*row[:2], [row[2][0]+1, *row[2][1:]]))
    # Retry from the immutable parent with all reusable VM pools still resident.
    _, _, _, _, retry, _ = next(chain.sweep())
    check(retry == first_logs and chain.deltas == first, "warm retry changed execution")
    print("8 chronological faults rejected and warm prefix reproduced")
    if roots:
        # A forged final nonce must also fail the authenticated block comparison.
        for key in first[-1]["nonces"]:
            first[-1]["nonces"][key] += 1
        try:
            roots.block(chain.modern["20061000.json"], first, chain.state[1, 20060990])
        except ValueError as exc:
            check(exc.args[0][:2] == (20061000, "state root"), "wrong root diagnostic")
        else:
            raise AssertionError("forged nonce accepted")
        print("forged final nonce rejected by the Patricia root check")
    fee_controls(chain, first_logs[0], sierra_log)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("fixtures", type=Path)
    p.add_argument("--constants", type=Path, required=True)
    p.add_argument("--oracle", type=Path)
    args = p.parse_args()
    meter_controls()
    with closing(Window(args.fixtures, args.constants, True)) as chain:
        roots = window_roots.Roots(args.oracle, args.fixtures, chain) if args.oracle else None
        controls(chain, roots)


if __name__ == "__main__":
    main()
