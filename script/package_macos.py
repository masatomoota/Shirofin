#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Bundle the local Craft runtime needed by Dolphin into a relocatable app."""
from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

from mac_distribution import APPLE_VIDEO, VIDEO, check_runtime, stage_notices
from sign_macos import candidates, macho, sign_bundle
from verify_macos import KIO_LIBRARIES, verify_kio


def run(*args: str) -> str:
    return subprocess.check_output(args, text=True, stderr=subprocess.STDOUT)


def loads(path: Path) -> list[str]:
    output = run("otool", "-L", str(path))
    return [m.group(1) for line in output.splitlines()[1:] if (m := re.match(r"\s+(.+?) \(compatibility version", line))]


def rpaths(path: Path) -> list[str]:
    output = run("otool", "-l", str(path))
    return re.findall(r"cmd LC_RPATH\s+cmdsize \d+\s+path (.+?) \(offset \d+\)", output)


def framework_root(path: Path) -> Path | None:
    return next((parent for parent in path.parents if parent.name.endswith(".framework")), None)


def copy_runtime(source: Path, framework_dir: Path, lib_dir: Path, external: dict[Path, Path]) -> list[Path]:
    source = Path(os.path.abspath(source))
    root = framework_root(source)
    if root is not None:
        try:
            relative = root.relative_to(lib_dir)
        except ValueError:
            relative = Path(root.name)
        destination = framework_dir / relative
        if not destination.exists():
            def ignore(_directory: str, names: list[str]):
                return {name for name in names if name in {"Headers", "PrivateHeaders", "Modules", "Documentation"} or name.endswith((".dSYM", ".debug"))}
            shutil.copytree(root, destination, symlinks=True, ignore=ignore)
        copied = list(candidates(destination))
        for item in copied:
            relative_item = item.relative_to(framework_dir)
            external[item] = root / relative_item.relative_to(relative)
        return copied

    try:
        relative = source.relative_to(lib_dir)
    except ValueError:
        relative = Path(source.name)
    destination = framework_dir / relative
    destination.parent.mkdir(parents=True, exist_ok=True)
    actual_source = source.resolve()
    actual_destination = destination
    if source.is_symlink():
        actual_destination = destination.parent / actual_source.name
        if not destination.exists() and not destination.is_symlink():
            destination.symlink_to(actual_destination.name)
    if not actual_destination.exists():
        shutil.copy2(actual_source, actual_destination)
    external[actual_destination] = actual_source
    return [actual_destination] if macho(actual_destination) else []


def resolve_rpath_dependency(binary: Path, dependency: str, contents: Path, craft_lib: Path) -> Path | None:
    if not dependency.startswith("@rpath/"):
        return None
    relative = Path(dependency.removeprefix("@rpath/"))
    roots = [contents / "MacOS", binary.parent]
    for entry in rpaths(binary):
        if entry.startswith("@executable_path"):
            entry = str(contents / "MacOS") + entry.removeprefix("@executable_path")
        elif entry.startswith("@loader_path"):
            entry = str(binary.parent) + entry.removeprefix("@loader_path")
        roots.append(Path(entry))
    roots.append(craft_lib)
    for root in roots:
        candidate = Path(os.path.normpath(root / relative))
        if candidate.exists():
            return candidate
    return None


def main(app: Path, craft: Path) -> None:
    contents = app / "Contents"
    frameworks = contents / "Frameworks"
    plugins = contents / "PlugIns"
    resources = contents / "Resources"
    frameworks.mkdir(exist_ok=True)
    verify_kio(app)
    native = contents / VIDEO
    if native.is_symlink() or not native.is_file() or not any(d.startswith(APPLE_VIDEO.decode()) for d in loads(native)):
        raise ValueError("Rebuild with the local AVFoundation thumbnailer before packaging")
    resources.mkdir(exist_ok=True)

    # Qt/KIO's runtime search paths and worker/plugin discovery are app-relative.
    (resources / "qt.conf").write_text("[Paths]\nPrefix=.\nPlugins=PlugIns\nLibraries=Frameworks\n")
    for rel in (
        "kf6/kio",
        "kf6/thumbcreator",
        "kf6/ktranscript.so",
        "platforms",
        "imageformats",
        "iconengines",
        "kiconthemes6/iconengines/KIconEnginePlugin.so",
        "styles",
    ):
        src = craft / "plugins" / rel
        if src.is_file():
            dst = plugins / rel
            if not dst.exists() and not dst.is_symlink():
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(src, dst, follow_symlinks=False)
        elif src.is_dir():
            dst = plugins / rel
            for item in src.rglob("*"):
                relative = item.relative_to(src)
                target = dst / relative
                if target == native or target.exists() or target.is_symlink():
                    continue
                if item.is_dir() and not item.is_symlink():
                    target.mkdir(parents=True, exist_ok=True)
                else:
                    target.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(item, target, follow_symlinks=False)

    worker = craft / "lib/libexec/kf6/kioworker"
    if not worker.is_file():
        raise SystemExit(f"missing KIO worker: {worker}")
    worker_dst = contents / "MacOS/kioworker"
    shutil.copy2(worker, worker_dst)

    # KDE data contains the MIME database, service/plugin metadata, icons and translations.
    # Keep it inside Resources so KIO can operate without the external CraftRoot.
    share_src = craft / "share"
    share_dst = resources
    for rel in ("mime", "kservices6", "kservicetypes6", "kio", "kf6/searchproviders", "icons", "solid"):
        src = share_src / rel
        if src.exists():
            dst = share_dst / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            if src.is_dir():
                shutil.copytree(src, dst, dirs_exist_ok=True, symlinks=True)
            else:
                shutil.copy2(src, dst)

    lib_dir = craft / "lib"
    queue = list(candidates(contents))
    seen: set[Path] = set()
    external: dict[Path, Path] = {}
    while queue:
        binary = queue.pop()
        real = binary.resolve()
        if real in seen:
            continue
        seen.add(real)
        for dependency in loads(binary):
            if dependency.startswith(("/System/Library/", "/usr/lib/", "@loader_path", "@executable_path")):
                continue
            if dependency.startswith("@rpath/"):
                source = resolve_rpath_dependency(binary, dependency, contents, lib_dir)
                if source is None:
                    raise SystemExit(f"unresolved @rpath dependency {dependency} from {binary}")
                if source.is_relative_to(contents):
                    continue
            else:
                source = Path(dependency)
                if not source.is_absolute():
                    continue
            if not source.exists():
                raise SystemExit(f"unresolved dependency {dependency} from {binary}")
            if source.is_relative_to(contents):
                continue
            if source.is_relative_to(craft):
                queue.extend(copy_runtime(source, frameworks, lib_dir, external))
            else:
                raise SystemExit(f"external absolute dependency: {source} from {binary}")

    # Batch load-name and run-path updates into a single install_name_tool call per binary.
    binaries = list(candidates(contents))
    for binary in binaries:
        args = ["install_name_tool"]
        for dependency in loads(binary):
            if dependency.startswith("@rpath/"):
                relative = Path(dependency.removeprefix("@rpath/"))
            elif Path(dependency).is_relative_to(lib_dir):
                relative = Path(dependency).relative_to(lib_dir)
            elif Path(dependency).is_relative_to(craft):
                relative = Path(dependency).name
            else:
                continue
            # Hardened macOS checks that the requested leaf matches LC_ID_DYLIB.
            # Resolve the ABI symlink for both the provider and every consumer.
            target = (frameworks / relative).resolve(strict=True).relative_to(frameworks)
            name = f"@rpath/{target.as_posix()}"
            if name != dependency:
                args.extend(["-change", dependency, name])
        if binary in external or (binary.parent == frameworks and binary.name in KIO_LIBRARIES):
            args.extend(["-id", f"@rpath/{binary.relative_to(frameworks).as_posix()}"])
        current_rpaths = rpaths(binary)
        for entry in current_rpaths:
            if Path(entry).is_absolute():
                args.extend(["-delete_rpath", entry])
        if "@executable_path/../Frameworks" not in current_rpaths:
            args.extend(["-add_rpath", "@executable_path/../Frameworks"])
        if len(args) > 1:
            subprocess.check_call([*args, str(binary)])

    for binary in binaries:
        with binary.open("rb") as stream:
            check_runtime(binary.relative_to(contents).as_posix(), stream)
        remaining_loads = [d for d in loads(binary) if str(craft) in d]
        remaining_rpaths = [p for p in rpaths(binary) if Path(p).is_absolute()]
        if remaining_loads or remaining_rpaths:
            raise SystemExit(f"external Craft path remains in {binary}: loads={remaining_loads}, rpaths={remaining_rpaths}")

    libexec = frameworks / "libexec/kf6"
    libexec.mkdir(parents=True, exist_ok=True)
    worker_link = libexec / "kioworker"
    worker_link.symlink_to("../../../MacOS/kioworker")

    stage_notices(contents, craft)
    for path in contents.rglob("*"):
        if path.is_symlink() and (not path.resolve().is_relative_to(contents) or not path.exists()):
            raise SystemExit(f"broken or external symlink: {path}")
    # Local developer export only; no identity, notarization, or network access required.
    sign_bundle(app, "-")
    verify_kio(app)
    print(f"Packaged {app}; bundled {len(external)} Craft Mach-O files")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit("usage: package_macos.py APP CRAFT_ROOT")
    main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve())
