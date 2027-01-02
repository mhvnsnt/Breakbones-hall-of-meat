"""Run the cooked RES-0061 fixtures and compare deterministic traces."""
import difflib
import hashlib
import os
import re
import subprocess
import sys
import tempfile


def run(exe, lane, mode):
    with tempfile.TemporaryDirectory(prefix="amr-w2final-") as save:
        result = subprocess.run([exe, lane, mode], text=True, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, env=dict(os.environ, AMR_W2_FINAL_SAVE_DIR=save))
    if result.returncode == 77:
        raise SystemExit(77)
    if result.returncode or not all(line in result.stdout.splitlines() for line in
                                    ("gameplay package reopens 0", "script error groups 0")):
        print(result.stdout, end="")
        raise AssertionError(f"{lane} {mode} did not qualify")
    return result.stdout


def parity(exe, lane):
    traces = []
    for mode in ("retained", "nrm1"):
        text = run(exe, lane, mode)
        rows = (line.strip() for line in text.splitlines())
        lines = [line for line in rows if line.startswith(
            ("w2final witness ", "graph ", "stream f", "matinee ")) or re.match(r"f[0-9]+ ", line)]
        if lane == "graph":
            lines = sorted(line for line in lines if line.startswith("graph "))
        else:
            witness = [line for line in lines if line.startswith("w2final witness ")]
            assert len(witness) == 1, (lane, mode, witness)
            print(f"{mode} {witness[0]}")
        assert lines, (lane, mode)
        traces.append("\n".join(lines).encode())
    if traces[0] != traces[1]:
        delta = difflib.unified_diff(*(trace.decode().splitlines() for trace in traces), n=2)
        raise AssertionError(f"{lane} retained and NRM1 differ\n" + "\n".join(list(delta)[:60]))
    print(f"{lane}: byte-for-byte parity, SHA-256 {hashlib.sha256(traces[0]).hexdigest()}")
    return traces[0].decode()


if __name__ == "__main__":
    parity(sys.argv[1], sys.argv[2])
