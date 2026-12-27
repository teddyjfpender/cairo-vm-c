"""Validate recorded samples and reproduce the summary tables."""
import json
from pathlib import Path
from statistics import median

DIR = Path(__file__).resolve().parent / "results"


def table(title, files, paired=False):
    rows = {}
    identity = None
    for name in files:
        data = json.loads((DIR / (name + ".json")).read_text())
        signature = tuple(data.get(k) for k in (
            "account_sha256", "token_sha256", "bridge_sha256", "oracle_sha256",
            "c_sha256", "vm_sha256", "cpu", "undeployed", "rust_class_steps",
            "checked_class_cost",
        ))
        if identity is None:
            identity = signature
        assert identity == signature
        for case in data["cases"]:
            count = case["count"]
            cases = rows.setdefault(count, ([], [], case.get("trace_sha256")))
            assert cases[2] == case.get("trace_sha256")
            observed = case["samples_ns"]
            for i, engine in enumerate(("c", "rust")):
                samples = observed[engine]
                assert len(samples) == data["rounds"] * data.get("batches", 1)
                assert all(type(n) is int and n > 0 for n in samples)
                assert median(samples) == case["median_ns"][engine]
                cases[i].extend(samples)
            assert case["speedup"] == median(observed["rust"]) / median(observed["c"])
    print(f"### {title}\n")
    print("| Transactions | Samples per engine | Rust ms | C ms | Rust / C |" +
          (" Median paired ratio | Faster pairs |" if paired else ""))
    print("| ---: | ---: | ---: | ---: | ---: |" + (" ---: | ---: |" if paired else ""))
    for count, (c, rust, _) in sorted(rows.items()):
        a, b = median(c) / 1e6, median(rust) / 1e6
        row = f"| {count} | {len(c)} | {b:.3f} | {a:.3f} | {b/a:.2f}× |"
        if paired:
            ratios = [y/x for x, y in zip(c, rust, strict=True)]
            row += f" {median(ratios):.2f}× | {sum(n > 1 for n in ratios)}/{len(ratios)} |"
        print(row)
    print()


if __name__ == "__main__":
    table("Signed candidates through the Rust adapter", ["signed-candidate", "repeat"], True)
    table("Candidates with a dummy validator", ["full", "short"])
    table("Undeployed target with a dummy validator", ["undeployed"])
    table("Signed deployment, transfer and reverting multicall", ["signed"])
