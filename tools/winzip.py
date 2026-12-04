#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.10"
# dependencies = []
# ///
"""Pack the Windows program, signed, as a zip holding Magog.exe.

  uv run tools/winzip.py EXE LICENSES ZIP

Magog.exe sits at the zip's top, beside LICENSES.txt (from
tools/licenses.sh), so that it unpacks over an older copy, as
Magog.app is dragged over the old one on macOS. The zip is
deterministic: two members, deflated, at a fixed date.
"""

import os
import sys
import zipfile


def add(z, name, data, mode):
    info = zipfile.ZipInfo(name, date_time=(1980, 1, 1, 0, 0, 0))
    info.compress_type = zipfile.ZIP_DEFLATED
    info.external_attr = mode << 16
    z.writestr(info, data, compresslevel=9)


def main():
    if len(sys.argv) != 4:
        sys.exit("usage: winzip.py EXE LICENSES ZIP")
    exe, licenses, dst = sys.argv[1:]
    with open(exe, "rb") as f:
        data = f.read()
    if data[:2] != b"MZ":
        sys.exit(f"winzip: {exe}: not a Windows program")
    with open(licenses, "rb") as f:
        text = f.read()
    if not text:
        sys.exit(f"winzip: {licenses}: empty")
    with zipfile.ZipFile(dst + ".tmp", "w") as z:
        add(z, "Magog.exe", data, 0o100755)
        add(z, "LICENSES.txt", text, 0o100644)
    os.replace(dst + ".tmp", dst)
    print(f"winzip: {dst}: {os.path.getsize(dst)} bytes", file=sys.stderr)


if __name__ == "__main__":
    main()
