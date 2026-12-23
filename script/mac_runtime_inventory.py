#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Report macOS bundle Mach-O provenance against a local Craft installation."""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import sqlite3
import subprocess
from collections import defaultdict
from contextlib import closing
from pathlib import Path

from sign_macos import candidates


# build_and_run.sh stages these before package_macos.py copies the Craft runtime.
BUILD_INPUTS = {
    "MacOS/dolphin": "src/CMakeLists.txt",
    "Frameworks/libdolphinprivate.6.dylib": "src/CMakeLists.txt",
    "Frameworks/libdolphinvcs.6.dylib": "src/CMakeLists.txt",
    "Frameworks/libKF6KIOCore.6.32.0.dylib": "m-home/macos/file/CMakeLists.txt",
    "Frameworks/libKF6KIOFileWidgets.6.32.0.dylib": "m-home/macos/file/CMakeLists.txt",
    "PlugIns/dolphin/kcms/kcm_dolphingeneral.so": "src/CMakeLists.txt",
    "PlugIns/dolphin/kcms/kcm_dolphinviewmodes.so": "src/CMakeLists.txt",
    "PlugIns/kf6/kfileitemaction/hidefileitemaction.so": "src/itemactions/CMakeLists.txt",
    "PlugIns/kf6/kfileitemaction/movetonewfolderitemaction.so": "src/itemactions/CMakeLists.txt",
    "PlugIns/kf6/kfileitemaction/setfoldericonitemaction.so": "src/itemactions/CMakeLists.txt",
    "PlugIns/kf6/kio/kio_file.so": "m-home/macos/file/CMakeLists.txt",
    "PlugIns/kf6/kio/kio_trash.so": "m-home/macos/file/CMakeLists.txt",
    "PlugIns/kf6/kio/kio_filenamesearch.so": "m-home/search/CMakeLists.txt",
    "PlugIns/kf6/kio/thumbnail.so": "m-home/macos/preview/CMakeLists.txt",
    "PlugIns/kf6/parts/dolphinpart.so": "src/CMakeLists.txt",
    "PlugIns/kf6/thumbcreator/pdfthumbnail.so": "m-home/macos/preview/CMakeLists.txt",
}
VIDEO_PLUGIN = "PlugIns/kf6/thumbcreator/ffmpegthumbs.so"
AVFOUNDATION_LOAD = "/System/Library/Frameworks/AVFoundation.framework/"
FFMPEG_LOAD = re.compile(r"/lib(?:avcodec|avdevice|avfilter|avformat|avutil|postproc|swresample|swscale)\.")
PACKAGE_PATH = re.compile(r"[a-zA-Z0-9_+.-]+(?:/[a-zA-Z0-9_+.-]+)*")
VERSION = re.compile(r"[a-zA-Z0-9_+.-]+")
UUID_LINE = re.compile(r"UUID: ([A-Fa-f0-9-]{36}) \(([^)]+)\) (.*)")
SOURCE_RECIPE = re.compile(r"\b(?:svnTargets|targets|targetDigests|patchToApply|patchLevel)\[|"
                           r"^\s*(?:tarballUrl|tarballDigestUrl|gitUrl)\s*=")
LICENSE_FILE = re.compile(r"^(?:copying|copyright|licen[cs]e|notice)(?:$|[._-])", re.I)


def craft_path(bundle_path: Path) -> Path:
    directory, *rest = bundle_path.parts
    if directory == "Frameworks":
        return Path("lib", *rest)
    if directory == "PlugIns":
        return Path("plugins", *rest)
    if bundle_path.as_posix() == "MacOS/kioworker":
        return Path("lib/libexec/kf6/kioworker")
    return Path("bin", bundle_path.name)


def macho_uuids(paths: list[Path]) -> dict[Path, set[tuple[str, str]]]:
    result = defaultdict(set)
    for start in range(0, len(paths), 64):
        output = subprocess.check_output(
            ["/usr/bin/dwarfdump", "--uuid", *paths[start:start + 64]], stderr=subprocess.DEVNULL, text=True
        )
        for line in output.splitlines():
            if match := UUID_LINE.fullmatch(line):
                uuid, architecture, path = match.groups()
                result[Path(path)].add((architecture, uuid.lower()))
    return result


def installed_hash(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return "[SHA256]" + digest.hexdigest()


def package_metadata(craft: Path, package: str, version: str, revision: str, cache_version: str,
                     installed_licenses: list[str]) -> dict:
    name = Path(package).name
    roots = [*sorted((craft / "etc/blueprints/locations").glob("*")), craft / "craft/blueprints"]
    recipes = set()
    blueprints = []
    for root in roots:
        group = root / Path(package).parent
        # Craft hides platform/build-system groups such as libs/_unix in package IDs.
        for blueprint in [group / name / f"{name}.py", *group.glob(f"_*/{name}/{name}.py")]:
            if not blueprint.is_file() or not blueprint.resolve().is_relative_to(craft):
                continue
            blueprints.append(blueprint)
            recipes.add(blueprint)
            for parent in blueprint.relative_to(root).parents:
                recipes.update(root.glob(f"{parent}/version*.ini"))

    def relatives(paths) -> list[str]:
        return sorted(path.relative_to(craft).as_posix() for path in paths
                      if path.is_file() and path.resolve().is_relative_to(craft))

    source_metadata = []
    for path in relatives(recipes):
        lines = (craft / path).read_text(encoding="utf-8").splitlines()
        matching = [number for number, line in enumerate(lines, 1) if SOURCE_RECIPE.search(line)]
        if matching:
            source_metadata.append({"path": path, "lines": matching})
    archive_dir = craft / "download/archives" / package
    return {
        "version": version,
        "revision": revision,
        "cache_version": cache_version,
        "blueprint": relatives(blueprints),
        "source_metadata": source_metadata,
        "source_archives": relatives(archive_dir.glob("*")),
        "binary_cache_paths": relatives((craft / "download/cache").glob(
            f"{cache_version}/*/*/*/*/{package}/{name}-{version}-*.tar.7z"
        )),
        "license_paths": relatives(craft / file for file in installed_licenses),
        "sbom_paths": relatives((craft / "sbom").glob(f"{name}-{version}.spdx*")),
    }


def inventory(app: Path, craft: Path) -> dict:
    craft = craft.resolve(strict=True)
    contents = app.resolve(strict=True) / "Contents"
    if not (contents / "MacOS/dolphin").is_file():
        raise ValueError("expected a Dolphin app bundle")
    installed = defaultdict(list)
    licenses = defaultdict(list)
    db = craft / "etc/blueprints/install.db"
    with closing(sqlite3.connect(db.as_uri() + "?mode=ro", uri=True)) as conn:
        for file, digest, package, *fields in conn.execute(
            "SELECT filename,fileHash,packagePath,version,revision,cacheVersion "
            "FROM fileList JOIN packageList USING(packageId)"
        ):
            path = Path(file)
            if (path.is_absolute() or ".." in path.parts or not PACKAGE_PATH.fullmatch(package)
                    or ".." in Path(package).parts
                    or any(value and not VERSION.fullmatch(value) for value in fields)):
                continue
            owner = (package, *fields)
            installed[path].append((owner, digest))
            if LICENSE_FILE.match(path.name) or "LICENSES" in path.parts:
                licenses[owner].append(file)

    binaries = sorted(candidates(contents))
    mapped = {}
    for binary in binaries:
        location = craft_path(binary.relative_to(contents))
        source = (craft / location).resolve()
        if source.is_relative_to(craft) and source.is_file() and location in installed:
            mapped[binary] = (location, source)

    uuids = macho_uuids(binaries + sorted({source for _, source in mapped.values()}))
    packages = {}
    rows = []
    for binary in binaries:
        relative = binary.relative_to(contents)
        location = craft_path(relative)
        records = installed[location]
        row = {"path": relative.as_posix(), "status": "unmatched"}
        if len(records) > 1:
            row["status"] = "ambiguous_craft_path"
        elif records:
            owner, digest = records[0]
            package, version, revision, cache_version = owner
            row.update(craft_path=location.as_posix(), candidate=package)
            if binary not in mapped:
                row["status"] = "craft_file_missing"
            else:
                _, source = mapped[binary]
                identity = uuids.get(binary)
                if not identity or identity != uuids.get(source):
                    row["status"] = "craft_uuid_mismatch"
                elif installed_hash(source) != digest:
                    row["status"] = "craft_database_hash_mismatch"
                else:
                    row.update(status="craft_uuid_match", package=package)
                    if package not in packages:
                        packages[package] = package_metadata(craft, package, version, revision, cache_version,
                                                             licenses[owner])
        if len(records) > 1:
            row["candidates"] = sorted({owner[0] for owner, _ in records})
        hint = BUILD_INPUTS.get(row["path"])
        if row["path"] == VIDEO_PLUGIN and row["status"] != "craft_uuid_match":
            output = subprocess.check_output(
                ["/usr/bin/otool", "-L", binary], stderr=subprocess.DEVNULL, text=True
            )
            imports = [line.strip() for line in output.splitlines() if line.startswith("\t")]
            if (any(item.startswith(AVFOUNDATION_LOAD) for item in imports)
                    and not any(FFMPEG_LOAD.search(item) for item in imports)):
                hint = "m-home/macos/preview/CMakeLists.txt"
        if hint:
            row["build_recipe"] = hint
            if row["status"] in {"unmatched", "craft_uuid_mismatch"}:
                row["status"] = "local_build_hint"
        rows.append(row)

    return {
        "scope": "Mach-O files only. Matching UUID and Craft install receipt indicate provenance. "
                 "Recipe, archive, licence and SBOM paths are research leads, not compliance decisions.",
        "binaries": rows,
        "packages": packages,
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path)
    parser.add_argument("craft", type=Path)
    args = parser.parse_args()
    try:
        print(json.dumps(inventory(args.app.resolve(), args.craft.resolve()), indent=2, sort_keys=True))
    except (OSError, ValueError, sqlite3.Error, subprocess.CalledProcessError):
        parser.exit(1, "Could not inventory the app against the selected Craft installation.\n")
