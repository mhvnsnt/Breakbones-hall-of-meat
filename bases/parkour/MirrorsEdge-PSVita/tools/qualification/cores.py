"""List coredumps in ux0:data and read back new dumps twice without deleting them."""
import argparse
import json
import re

import device


def check(ftp, out, label):
    out.mkdir(exist_ok=True)
    before_path = out / "before.json"
    before = None if label == "before" else json.loads(before_path.read_text())["all"]
    rows = [r for r in ftp.execute("list", "ux0:/data").splitlines() if r.endswith(".psp2dmp")]
    names = {r.split(None, 8)[8]: int(r.split()[4]) for r in rows}
    new = [] if before is None else sorted(name for name, size in names.items() if before.get(name) != size)
    fetched = {}
    for name in new:
        if not re.fullmatch(r"psp2core-\d+-0x[0-9a-f]+-eboot\.bin\.psp2dmp", name):
            raise ValueError(f"unrecognized new coredump name: {name}")
        first, second = out / name, out / (name + ".second")
        ftp.execute("get", f"ux0:/data/{name}", str(first))
        ftp.execute("get", f"ux0:/data/{name}", str(second))
        d1, d2 = (device.digest(p) for p in (first, second))
        if d1 != d2 or first.stat().st_size != names[name]:
            raise RuntimeError(f"coredump readbacks differ: {name}")
        second.unlink()
        fetched[name] = {"bytes": names[name], "sha256": d1}
    result = {"label": label, "all": names, "new": fetched}
    (out / f"{label}.json").write_text(json.dumps(result, indent=2) + "\n")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("label", help="before or after-ARM")
    label = parser.parse_args().label
    if not re.fullmatch(r"before|after-[\w-]+", label):
        parser.error("invalid coredump check label")

    from vita_ftp import Session, signal_safe

    device.preflight()
    with signal_safe(), Session(device.host, timeout=35, log=device.brief / "ftp.jsonl") as ftp:
        result = check(ftp, device.brief / "cores", label)
    print(json.dumps(result))
    return 3 if result["new"] else 0


if __name__ == "__main__":
    raise SystemExit(main())
