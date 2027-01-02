"""Write or verify the local kit manifest. No device I/O."""
import argparse
import hashlib
from pathlib import Path

KIT = Path(__file__).resolve().parent
MANIFEST = KIT / "SHA256SUMS"

def digest(path):
    with path.open("rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest()

def members():
    files = [*KIT.glob("*.cfg"), *KIT.glob("*.py"), *KIT.glob("*.sh"),
             KIT / "README.md", KIT / "STAGE-STATUS.json"]
    for folder in ("stage", "expected"):
        files.extend(path for path in (KIT / folder).rglob("*") if path.is_file())
    return sorted(files)

def content():
    return "".join(f"{digest(path)}  {path.relative_to(KIT).as_posix()}\n" for path in members())

def verify():
    if MANIFEST.read_text() != content():
        raise RuntimeError("Kit files differ from SHA256SUMS")
    print(f"Kit manifest verified, SHA-256 {digest(MANIFEST)}", flush=True)

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--write", action="store_true", help="create the host assembly manifest")
    if parser.parse_args().write:
        MANIFEST.write_text(content())
    verify()
