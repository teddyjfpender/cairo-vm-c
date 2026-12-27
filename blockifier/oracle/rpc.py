"""Read-only Starknet JSON-RPC for the optional replay captures. No writes to a node."""
import json
from pathlib import Path
from urllib.request import Request, urlopen


ENDPOINT = "https://mainnet.nodes.starknet.org/rpc/v0_10"


def unique(pairs):
    obj = dict(pairs)
    if len(pairs) != len(obj):
        raise ValueError("duplicate JSON key")
    return obj


class TraceTimeout(TimeoutError):
    """The RPC backend timed out fetching a historical feeder-gateway trace."""


def read(batch):
    requests = [dict(jsonrpc="2.0", id=i, method="starknet_" + method, params=args)
                for i, (method, *args) in enumerate(batch, 1)]
    request = Request(ENDPOINT, data=json.dumps(requests).encode(),
                      headers={"Content-Type": "application/json"})
    with urlopen(request, timeout=45) as response:
        replies = json.load(response, object_pairs_hook=unique)
    if not isinstance(replies, list) or len(replies) != len(batch):
        raise ValueError("truncated RPC batch")
    rows = {}
    for row in replies:
        key = row["id"]
        error = row.get("error", {})
        if (len(batch) == 1 and batch[0][0] == "traceBlockTransactions" and
                isinstance(error, dict) and error.get("code") == -32603 and
                "Timed out fetching block traces" in str(error.get("data"))):
            raise TraceTimeout(error)
        if (type(key) is not int or not 1 <= key <= len(batch) or key in rows or
                row["jsonrpc"] != "2.0" or "error" in row or "result" not in row):
            raise ValueError(f"invalid RPC reply {key}: {row.get('error')}")
        rows[key] = row["result"]
    return [rows[i] for i in range(1, len(batch) + 1)]


def complete_commitment(block, at):
    # Some archival backends return 0x0 for the pre-0.7 commitment, even
    # for nonempty blocks. Ask for the same header in its other RPC form.
    if not block["transactions"] or block["transaction_commitment"] != "0x0":
        return
    for _ in range(8):
        header, = read([("getBlockWithTxHashes", at)])
        if (header["block_hash"] != block["block_hash"] or
                header["transactions"] != [t["receipt"]["transaction_hash"]
                                           for t in block["transactions"]]):
            raise ValueError(f"mismatched transaction list at {at}")
        if header["transaction_commitment"] != "0x0":
            block["transaction_commitment"] = header["transaction_commitment"]
            return
    raise ValueError(f"RPC missing historical transaction commitment at {at}")


def capture(directory, first, last):
    if read([("chainId",)]) != ["0x534e5f4d41494e"]:
        raise ValueError("expected SN_MAIN")
    directory.mkdir(parents=True, exist_ok=True)
    for height in range(first, last + 1):
        path = directory / f"{height}.json"
        if path.exists():
            continue
        at = {"block_number": height}
        block, update = read([("getBlockWithReceipts", at), ("getStateUpdate", at)])
        if block["block_number"] != height or block["block_hash"] != update["block_hash"]:
            raise ValueError(f"inconsistent RPC data at height {height}")
        complete_commitment(block, at)
        data = json.dumps(dict(block=block, update=update), separators=(",", ":"))
        with path.open("x") as output:
            output.write(data)


def capture_traces(directory, first, last):
    for height in range(first, last + 1):
        path = directory / f"traces-{height}.json"
        if path.exists():
            continue
        for attempt in range(6):
            try:
                traces, = read([("traceBlockTransactions", {"block_number": height})])
                break
            except TimeoutError:
                if attempt == 5:
                    raise
        record = json.loads((directory / f"{height}.json").read_bytes(), object_pairs_hook=unique)
        hashes = [row["receipt"]["transaction_hash"] for row in record["block"]["transactions"]]
        if [row["transaction_hash"] for row in traces] != hashes:
            raise ValueError(f"mismatched traces at {height}")
        with path.open("x") as output:
            json.dump(traces, output, separators=(",", ":"))


if __name__ == "__main__":
    import argparse

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--traces", action="store_true",
                        help="also fetch historical transaction traces for call-tree checks")
    args = parser.parse_args()
    capture(args.directory, 100, 145)
    if args.traces:
        capture_traces(args.directory, 100, 145)
