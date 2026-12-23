# SPDX-FileCopyrightText: 2026 Dolphin m-home contributors
# SPDX-License-Identifier: GPL-2.0-or-later

"""Generate the small synthetic HEIF inputs used by macheiftest.mm.

Requires libheif's heif-enc and ExifTool on PATH. Files are created only in a
new/empty output directory. No source image or existing fixture is read.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import struct
import subprocess
import sys
import zlib
from pathlib import Path


WIDTH = 80
HEIGHT = 48
DATE = "2026:12:19 13:14:15"
OFFSET = "+09:00"
SUBSEC = "123"


def chunk(kind: bytes, data: bytes) -> bytes:
    payload = kind + data
    return struct.pack(">I", len(data)) + payload + struct.pack(">I", zlib.crc32(payload) & 0xFFFFFFFF)


def write_source_png(path: Path) -> None:
    # EXIF orientation 6 / HEIF irot 90 CW maps this left/right split to top/bottom.
    # The post-transform pixel checks in macheiftest.mm expect green at y=10,
    # and a non-green colour at y=70, for the same x coordinate.
    raw = b"".join(
        b"\0" + b"".join(
            (b"\x20\xe0\x30" if x < WIDTH // 2 else b"\xe0\x20\x20")
            for x in range(WIDTH)
        )
        for _ in range(HEIGHT)
    )
    ihdr = struct.pack(">IIBBBBB", WIDTH, HEIGHT, 8, 2, 0, 0, 0)
    path.write_bytes(
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(raw, level=9))
        + chunk(b"IEND", b"")
    )


def run(*args: str) -> None:
    subprocess.run(args, check=True, stdout=subprocess.DEVNULL)


def add_source_exif(path: Path) -> None:
    run(
        "exiftool",
        "-overwrite_original",
        "-IFD0:Orientation#=1",
        f"-EXIF:DateTimeOriginal={DATE}",
        f"-EXIF:OffsetTimeOriginal={OFFSET}",
        f"-EXIF:SubSecTimeOriginal={SUBSEC}",
        "-EXIF:Make=Private",
        "-GPS:GPSLatitude=0",
        "-GPS:GPSLatitudeRef=N",
        "-GPS:GPSLongitude=0",
        "-GPS:GPSLongitudeRef=E",
        str(path),
    )


def set_exif_orientation(path: Path) -> None:
    # First let libheif create a normal, valid Exif item at offset zero. Then
    # change only the already-present SHORT value so Exiv2 retains the item.
    run("exiftool", "-overwrite_original", "-IFD0:Orientation#=6", str(path))


def validate(path: Path) -> None:
    result = subprocess.check_output(["exiftool", "-j", "-n", "-G1", "-a", str(path)], text=True)
    metadata = json.loads(result)[0]
    tags = {key.rsplit(":", 1)[-1]: value for key, value in metadata.items()}
    expected = {
        "Orientation": 6,
        "DateTimeOriginal": DATE,
        "OffsetTimeOriginal": OFFSET,
        "SubSecTimeOriginal": int(SUBSEC),
        "Make": "Private",
    }
    for name, value in expected.items():
        if tags.get(name) != value:
            raise ValueError(f"{path.name}: generated EXIF tag {name} did not match")
    if tags.get("GPSLatitude") != 0 or tags.get("GPSLongitude") != 0:
        raise ValueError(f"{path.name}: generated dummy GPS fields did not match")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output_dir", type=Path)
    args = parser.parse_args()
    out = args.output_dir.expanduser()
    if os.path.lexists(out):
        parser.error("output path already exists; choose a fresh directory")
    out.mkdir(parents=True, exist_ok=False)

    for tool in ("heif-enc", "heif-info", "exiftool"):
        if shutil.which(tool) is None:
            parser.error(f"required tool not found on PATH: {tool}")

    source = out / "synthetic-orientation.png"
    hif = out / "exif-orientation.hif"
    heic = out / "container-rotation.heic"
    write_source_png(source)
    add_source_exif(source)
    run("heif-enc", "-q", "90", "-o", str(hif), str(source))
    run("heif-enc", "-q", "90", "--rotate-cw", "90", "-o", str(heic), str(source))
    set_exif_orientation(hif)
    set_exif_orientation(heic)
    validate(hif)
    validate(heic)

    dump = subprocess.check_output(["heif-info", "-d", str(heic)], text=True, stderr=subprocess.STDOUT)
    if "irot" not in dump.lower():
        raise ValueError("container-rotation.heic: HEIF irot property not found")
    summaries = {
        "exif-orientation.hif": subprocess.check_output(["heif-info", str(hif)], text=True),
        "container-rotation.heic": subprocess.check_output(["heif-info", str(heic)], text=True),
    }
    if "image: 80x48" not in summaries["exif-orientation.hif"]:
        raise ValueError("exif-orientation.hif: unexpected display dimensions")
    if "image: 48x80" not in summaries["container-rotation.heic"]:
        raise ValueError("container-rotation.heic: unexpected display dimensions")

    print("Generated synthetic EXIF-only HIF and HEIF-rotation fixture pair.")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, subprocess.CalledProcessError, ValueError) as error:
        print(f"fixture generation failed: {error}", file=sys.stderr)
        raise SystemExit(1)
