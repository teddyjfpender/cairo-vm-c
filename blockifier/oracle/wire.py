"""One answer from an executor process. Loads no native code."""
import json
import subprocess


def receive(proc, height, stage):
    line = proc.stdout.readline()
    if not line:
        # A killed executor and a wrong receipt are distinct failures. Never
        # advance the parent on EOF, even when the worker exited cleanly.
        try:
            code = proc.wait(timeout=2)
        except subprocess.TimeoutExpired:
            raise ValueError((height, stage, "executor closed its output")) from None
        cause = f"signal {-code}" if code < 0 else f"exit {code}"
        raise ValueError((height, stage, cause))
    try:
        return json.loads(line)
    except json.JSONDecodeError as error:
        raise ValueError((height, stage, "malformed executor output")) from error
