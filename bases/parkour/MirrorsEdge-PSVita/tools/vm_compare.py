"""Run one command with the original and with the decoded script code, and compare every script call.

    python tools/vm_compare.py [--world N] -- build/me_auto_player ...

Both runs write one row per script call: function, object, steps, calls and natives so far, and a
digest of the result, the parameters and locals, all properties of the object, the last lvalue and
the log. Every N calls the digest covers the properties of every object that exists. The rows are
compared while the two programs run. The command must be deterministic (fixed seed). In an argument
or in the environment, "@@" becomes "original" or "decoded", for output files.
"""
import argparse
import os
import struct
import subprocess
import sys
import tempfile
import threading

ROW = struct.Struct("<QQIIII")
NAMES = ("digest", "steps", "calls", "natives", "function", "object")


def read(stream, size):
    data = stream.read(size)
    while len(data) % ROW.size:
        more = stream.read(ROW.size - len(data) % ROW.size)
        if not more:
            break
        data += more
    return data


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--world", type=int, default=100000, help="calls between two digests of every object")
    parser.add_argument("--show", nargs=2, metavar=("CALL", "FILE"),
                        help="write what the digest of one call covers to FILE.original and FILE.decoded")
    parser.add_argument("command", nargs=argparse.REMAINDER)
    options = parser.parse_args()
    command = options.command[1:] if options.command[:1] == ["--"] else options.command
    if not command:
        parser.error("no command")
    rows = 0
    difference = None
    with tempfile.TemporaryDirectory() as folder:
        runs, streams = [], []
        for name in ("original", "decoded"):
            pipe = os.path.join(folder, name)
            os.mkfifo(pipe)
            env = {k: v.replace("@@", name) for k, v in os.environ.items() if k != "ME_VM_ORIGINAL"}
            env.update(ME_VM_TRACE=pipe, ME_VM_TRACE_WORLD=str(options.world))
            if name == "original":
                env["ME_VM_ORIGINAL"] = "1"
            if options.show:
                env["ME_VM_TRACE_SHOW"] = str(options.show[0])
                errors = open(f"{options.show[1]}.{name}", "w")
            else:
                errors = subprocess.DEVNULL
            runs.append(subprocess.Popen([a.replace("@@", name) for a in command], env=env,
                                         stdout=subprocess.DEVNULL, stderr=errors))
            # A program that stops before it opens its pipe must not block the open below.
            threading.Thread(target=lambda run=runs[-1], pipe=pipe: (run.wait(), unblock(pipe)), daemon=True).start()
            streams.append(open(pipe, "rb"))
        while True:
            a, b = (read(stream, ROW.size << 15) for stream in streams)
            if a != b:
                count = min(len(a), len(b)) // ROW.size
                at = next((i for i in range(count)
                           if a[i * ROW.size:(i + 1) * ROW.size] != b[i * ROW.size:(i + 1) * ROW.size]), count)
                difference = [ROW.unpack_from(x, at * ROW.size) if at < len(x) // ROW.size else None for x in (a, b)]
                rows += at
                break
            if not a:
                break
            rows += len(a) // ROW.size
        for stream in streams:
            stream.close()
        codes = [run.wait() for run in runs]
    if difference:
        print(f"DIFFERENT at call {rows + 1}")
        for name, row in zip(("original", "decoded"), difference):
            print(f"  {name:9}", "no more calls" if row is None else
                  " ".join(f"{k}={v:x}" if k == "digest" else f"{k}={v}" for k, v in zip(NAMES, row)))
        return 1
    print(f"same: {rows} calls, exit codes {codes[0]} and {codes[1]}")
    return 0 if rows and codes[0] == codes[1] else 1


def unblock(pipe):
    try:
        os.close(os.open(pipe, os.O_WRONLY | os.O_NONBLOCK))
    except OSError:
        pass


if __name__ == "__main__":
    sys.exit(main())
