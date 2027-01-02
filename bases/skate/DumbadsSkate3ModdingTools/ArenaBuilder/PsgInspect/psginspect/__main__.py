"""Entry point: python -m psginspect <file.psg|file.rx2> [options]."""

import argparse
import sys

from .reader import PsgReader


def main(argv=None):
    ap = argparse.ArgumentParser(
        prog="psginspect",
        description="Visual + CLI inspector for Skate 3 RW4 PSG (PS3) / RX2 (Xbox360) files.",
    )
    ap.add_argument("file", nargs="?", help="Path to a .psg or .rx2 file")
    ap.add_argument("--dump", action="store_true", help="CLI text dump (struct fields + flow)")
    ap.add_argument("--json", action="store_true", help="Emit graph as JSON to stdout")
    ap.add_argument("--no-fields", action="store_true", help="Dump: omit per-object field decode")
    ap.add_argument("--gui", action="store_true", help="Force the visual node-graph view")
    ap.add_argument("--diff", metavar="OTHER", help="Object-by-object, field-by-field diff vs OTHER .psg/.rx2")
    ap.add_argument("--all", action="store_true", help="--diff: also list objects whose fields are identical")
    ap.add_argument("--strings", action="store_true", help="Dump printable ASCII runs with file offsets")
    ap.add_argument("--min-len", type=int, default=4, help="--strings: minimum run length (default 4)")
    args = ap.parse_args(argv)

    if not args.file:
        # No file: open the GUI with a file picker.
        from .gui import run_gui
        return run_gui(None)

    if args.strings:
        with open(args.file, "rb") as fh:
            data = fh.read()
        from .dump import dump_strings
        print(dump_strings(data, min_len=args.min_len))
        return 0

    if args.diff:
        a = PsgReader.parse_file(args.file)
        b = PsgReader.parse_file(args.diff)
        from .dump import dump_diff
        print(dump_diff(a, b, label_a=args.file, label_b=args.diff, only_diffs=not args.all))
        return 0

    if args.json:
        r = PsgReader.parse_file(args.file)
        from .dump import dump_json
        print(dump_json(r))
        return 0

    if args.dump:
        r = PsgReader.parse_file(args.file)
        from .dump import dump_text
        print(dump_text(r, show_fields=not args.no_fields))
        return 0

    # Default: visual view.
    from .gui import run_gui
    return run_gui(args.file)


if __name__ == "__main__":
    sys.exit(main())
