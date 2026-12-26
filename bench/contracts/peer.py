"""Controls for the serial-block comparison. No VM or external fixtures needed."""

# (C pair entries, C component entries per side). An off run keeps
# per-frame builtin validation memoization in both virtual machines.
PROFILES = {"off": (0, 0), "matched": (512, 0), "full": (1024, 512)}


def verify(peer, profile, result, samples):
    """Reject a swapped binary, a stale driver or a configured but idle table."""
    if peer == "stock" and profile in ("full", "off"):
        expected = dict(engine="stock", loop="step", pedersen_budget=0)
    elif peer == "perseverance" and profile in PROFILES:
        expected = dict(engine=peer, loop="run_until_pc",
                        pedersen_budget=0 if profile == "off" else 65536)
    else:
        raise ValueError("matched tables require Perseverance")
    if result.get("peer") != expected:
        raise ValueError(("unexpected Rust peer or cache mode, rebuild live", result.get("peer"), expected))
    stats = result.get("reuse_stats")
    if not isinstance(stats, list) or len(stats) != samples or samples <= 0:
        raise ValueError("missing Rust cache observations")
    if not expected["pedersen_budget"]:
        if any(s is not None for s in stats):
            raise ValueError("unexpected Rust result cache")
        return None
    s = stats[0]
    # All calls in blocks.py are deterministic and use Pedersen. A table
    # handle alone does not establish that the fork actually consulted it.
    if (not isinstance(s, dict) or any(item != s for item in stats)
            or any(type(s.get(k)) is not int for k in
                   ("bytes", "entries", "hits", "misses", "replacements"))
            or s["entries"] != 512 or not 512 * 112 <= s["bytes"] <= expected["pedersen_budget"]
            or s["hits"] < 0 or not 0 <= s["replacements"] < s["misses"]
            or s["misses"] - s["replacements"] > s["entries"]):
        raise ValueError(("invalid or inconsistent Perseverance cache", stats))
    return s
