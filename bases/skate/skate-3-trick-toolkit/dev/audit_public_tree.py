#!/usr/bin/env python3
"""Reject accidental private, generated, proprietary, or secret material."""

from __future__ import annotations

import argparse
from pathlib import Path
import re
import subprocess
import sys


IGNORED_DIRS = {
    ".git",
    ".idea",
    ".pytest_cache",
    ".vscode",
    "__pycache__",
    "build",
    "dist",
    "logs",
    "out",
    "results",
    "runs",
    "runtime",
}
PROHIBITED_SUFFIXES = {
    ".7z",
    ".abin",
    ".avi",
    ".big",
    ".blend",
    ".dll",
    ".dmp",
    ".exe",
    ".i64",
    ".idb",
    ".iso",
    ".mkv",
    ".mp4",
    ".pdb",
    ".rx2",
    ".sav",
    ".toc",
    ".viv",
    ".xex",
    ".zip",
}
MAX_FILE_BYTES = 10 * 1024 * 1024
TEXT_SUFFIXES = {
    "",
    ".cmake",
    ".cmd",
    ".cpp",
    ".h",
    ".in",
    ".json",
    ".md",
    ".ps1",
    ".py",
    ".toml",
    ".txt",
    ".yml",
    ".yaml",
}
PATTERNS = {
    "Windows user path": re.compile(rb"(?i)[A-Z]:[\\/]+Users[\\/]+[^\\/\s]+"),
    "macOS user path": re.compile(b"/" + rb"Users/[^/\s]+/"),
    "private key": re.compile(rb"-----BEGIN (?:RSA |EC |OPENSSH )?PRIVATE KEY-----"),
    "GitHub token": re.compile(rb"\b(?:ghp|github_pat)_[A-Za-z0-9_]{20,}\b"),
    "OpenAI key": re.compile(rb"\bsk-[A-Za-z0-9_-]{20,}\b"),
    "AWS access key": re.compile(rb"\bAKIA[0-9A-Z]{16}\b"),
}
NESTED_REPOSITORIES = {Path("third_party/rexglue-sdk")}


def iter_files(root: Path):
    result = subprocess.run(
        [
            "git",
            "-C",
            str(root),
            "ls-files",
            "--cached",
            "--others",
            "--exclude-standard",
            "-z",
        ],
        check=True,
        stdout=subprocess.PIPE,
    )
    for encoded_relative in result.stdout.split(b"\0"):
        if not encoded_relative:
            continue
        relative = Path(encoded_relative.decode("utf-8", errors="strict"))
        if any(
            relative == nested or nested in relative.parents
            for nested in NESTED_REPOSITORIES
        ):
            continue
        if any(part in IGNORED_DIRS for part in relative.parts[:-1]):
            continue
        path = root / relative
        if not path.is_file():
            continue
        yield path, relative


def audit(root: Path) -> list[str]:
    failures: list[str] = []
    for path, relative in iter_files(root):
        suffix = path.suffix.lower()
        if suffix in PROHIBITED_SUFFIXES:
            failures.append(f"{relative}: prohibited asset/binary extension")
            continue
        size = path.stat().st_size
        if size > MAX_FILE_BYTES:
            failures.append(
                f"{relative}: {size} bytes exceeds {MAX_FILE_BYTES}-byte limit"
            )
        if suffix not in TEXT_SUFFIXES:
            continue
        try:
            data = path.read_bytes()
        except OSError as error:
            failures.append(f"{relative}: could not read ({error})")
            continue
        for label, pattern in PATTERNS.items():
            if pattern.search(data):
                failures.append(f"{relative}: contains {label}")
    return failures


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("root", nargs="?", default=".")
    args = parser.parse_args()
    root = Path(args.root).resolve()
    failures = audit(root)
    if failures:
        print("Public-tree audit failed:", file=sys.stderr)
        for failure in failures:
            print(f"- {failure}", file=sys.stderr)
        return 1
    count = sum(1 for _ in iter_files(root))
    print(f"Public-tree audit passed: {count} files")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
