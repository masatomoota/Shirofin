# SPDX-License-Identifier: GPL-2.0-or-later
"""Private build safeguards. Passing these checks is not redistribution clearance."""
from __future__ import annotations

import json
import re
import shutil
from pathlib import Path
from zipfile import ZipFile

VIDEO = "PlugIns/kf6/thumbcreator/ffmpegthumbs.so"
NOTICES = "Resources/LICENSES"
APPLE_VIDEO = b"/System/Library/Frameworks/AVFoundation.framework/"
FORBIDDEN = re.compile(r"^lib(?:avcodec|avformat|avutil|avfilter|avdevice|swresample|swscale|postproc|x264|x265)(?:[.-]|$)", re.I)
MARKERS = (b"--enable-nonfree", b"nonfree and unredistributable", b"avcodec_configuration", b"avutil_configuration")


def check_runtime(name, stream):
    if FORBIDDEN.match(Path(name).name):
        raise ValueError(f"Excluded video runtime: {name}")
    video = name == VIDEO
    found = False
    tail = b""
    while block := stream.read(1024 * 1024):
        data = tail + block
        if any(marker in data for marker in MARKERS):
            raise ValueError(f"FFmpeg configuration found in {name}")
        if video and APPLE_VIDEO in data:
            found = True
        tail = data[-128:]
    if video and not found:
        raise ValueError("Expected AVFoundation video thumbnailer")


def stage_notices(contents: Path, craft: Path):
    from mac_runtime_inventory import inventory

    root = Path(__file__).resolve().parents[1]
    dest = contents / NOTICES
    shutil.copytree(root / "LICENSES", dest)
    for item in (root / "COPYING", root / "COPYING.DOC", root / "REUSE.toml", root / "m-home/macos/NOTICE.txt"):
        shutil.copyfile(item, dest / item.name)
    report = inventory(contents.parent, craft)
    report["sourceStatus"] = "not-verified"
    report["sourceCommit"] = (contents / "Resources/source-version.txt").read_text().strip()
    for package in report["packages"].values():
        for rel in package["license_paths"]:
            # Craft receipts can also index headers or CMake build tooling called "License".
            src = craft / rel
            if not rel.startswith("share/") or ".." in Path(rel).parts or not src.resolve().is_relative_to(craft):
                continue
            target = dest / "craft" / rel
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(src, target)
    (dest / "runtime-inventory.json").write_text(json.dumps(report, indent=2, sort_keys=True) + "\n")


def check_zip(archive, revision):
    prefix = "Shirofin.app/Contents/"
    with ZipFile(archive) as bundle:
        names = set()
        for entry in bundle.infolist():
            if entry.is_dir():
                continue
            name = entry.filename.removeprefix(prefix)
            if not entry.filename.startswith(prefix) or ".." in name.split("/") or name in names:
                raise ValueError(f"Unexpected archive path: {entry.filename}")
            names.add(name)
            with bundle.open(entry) as stream:
                check_runtime(name, stream)
        required = {VIDEO, "MacOS/dolphin", "Resources/source-version.txt"}
        required.update(f"{NOTICES}/{item}" for item in ("COPYING", "COPYING.DOC", "NOTICE.txt", "runtime-inventory.json",
                                                          "GPL-2.0-or-later.txt", "GPL-3.0-only.txt", "LGPL-3.0-only.txt"))
        if not required <= names or any(not bundle.getinfo(prefix + name).file_size for name in required):
            raise ValueError("Incomplete Mac distribution contents or notices")
        report = json.loads(bundle.read(prefix + NOTICES + "/runtime-inventory.json"))
        if (bundle.read(prefix + "Resources/source-version.txt").decode().strip() != revision
                or report.get("sourceCommit") != revision or not report.get("binaries") or not report.get("packages")):
            raise ValueError("Missing runtime inventory or wrong source revision")
