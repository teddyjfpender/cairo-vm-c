"""Legacy class identities for the two pinned Cairo 0.10.1 programs."""
import json


def hinted(program, abi):
    from commitments import starknet_keccak

    # The compiler sorts hints by numeric PC before serializing the
    # dictionary, excludes debug information and elides empty attributes.
    clean = dict(program, debug_info=None)
    clean["hints"] = {int(pc): rows for pc, rows in program["hints"].items()}
    if len(clean["hints"]) != len(program["hints"]):
        raise ValueError("duplicate hint PC")
    if not clean.get("attributes"):
        clean.pop("attributes", None)
    else:
        clean["attributes"] = [dict(a) for a in clean["attributes"]]
        for attr in clean["attributes"]:
            if not attr.get("accessible_scopes"):
                attr.pop("accessible_scopes", None)
            if attr.get("flow_tracking_data") is None:
                attr.pop("flow_tracking_data", None)
    text = json.dumps(dict(program=clean, abi=abi), sort_keys=True, allow_nan=False)
    return starknet_keccak(text)


def class_hash(raw, compute):
    program = raw["program"]
    if program["compiler_version"] != "0.10.1":
        raise ValueError("expected Cairo 0.10.1")

    def chain(words):
        acc, size = 0, 0
        for value in words:
            acc = compute("ped", acc, value)
            size += 1
        return compute("ped", acc, size)

    def entries(kind):
        return chain(int(row[key], 16) for row in raw["entry_points_by_type"][kind]
                     for key in ("selector", "offset"))

    return hex(chain([
        0, entries("EXTERNAL"), entries("L1_HANDLER"), entries("CONSTRUCTOR"),
        chain(int.from_bytes(name.encode("ascii"), "big") for name in program["builtins"]),
        hinted(program, raw["abi"]), chain(int(x, 16) for x in program["data"]),
    ]))
