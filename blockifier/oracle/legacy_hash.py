"""Legacy class identities for pinned Cairo 0 programs."""
import json


# Block 146 introduced these two unversioned programs. Pin the complete
# decoded RPC records as well as checking their Starknet class identities.
BLOCK_146 = {
    "0x2c3348ad109f7f3967df6494b3c48741d61675d9a7915b265aa7101a631dc33":
        "910c33e716539f48676fa6dc1fdcc501b79f3a2ed9f3263fe467bdaff01de52e",
    "0x74ddc960b4568092956dade86c2919a6f5c06524beefcb5a0a7b25ee3db250c":
        "12a09515b9ea905ccde1fe7595ca85075dd40bc30ae56b8065313c5d28b4d0b4",
}


def spaced(value):
    """Named tuples as compilers before 0.10 wrote them, "(a : felt)". Nodes drop the space."""
    if isinstance(value, dict):
        return {k: v.replace(": ", " : ").replace("  :", " :")
                if k in ("cairo_type", "value") and isinstance(v, str) else spaced(v)
                for k, v in value.items()}
    return [spaced(v) for v in value] if isinstance(value, list) else value


def hinted(program, abi, keccak=None):
    if keccak is None:
        from commitments import starknet_keccak as keccak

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
    if "compiler_version" not in clean:
        for part in ("identifiers", "reference_manager"):
            clean[part] = spaced(clean[part])
    text = json.dumps(dict(program=clean, abi=abi), sort_keys=True, allow_nan=False)
    return keccak(text)


def class_hash(raw, compute):
    if raw["program"].get("compiler_version") != "0.10.1":
        raise ValueError("expected Cairo 0.10.1")

    return _class_hash(raw, compute, None)


def unversioned_class_hash(raw, compute, keccak):
    if "compiler_version" in raw["program"]:
        raise ValueError("expected an unversioned Cairo 0 program")
    return _class_hash(raw, compute, keccak)


def _class_hash(raw, compute, keccak):
    program = raw["program"]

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
        hinted(program, raw["abi"], keccak), chain(int(x, 16) for x in program["data"]),
    ]))
