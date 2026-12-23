#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Run an isolated search and inspect the actual exported GUI and worker loads."""

import json
import os
import plistlib
import re
import stat
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from sign_macos import candidates, macho

VERSION_TIMEOUT = 15
KIO_CORE = "libKF6KIOCore.6.32.0.dylib"
KIO_FILE_WIDGETS = "libKF6KIOFileWidgets.6.32.0.dylib"
KIO_LIBRARIES = {
    KIO_CORE: "libKF6KIOCore.6.dylib",
    KIO_FILE_WIDGETS: "libKF6KIOFileWidgets.6.dylib",
}
KIO_FILE_WORKER = "PlugIns/kf6/kio/kio_file.so"


def app_architecture(contents: Path) -> str:
    """Select the architecture from the app's main executable."""
    binary = contents / "MacOS/dolphin"
    result = subprocess.check_output(["/usr/bin/lipo", "-archs", binary], text=True).split()
    if len(result) != 1 or result[0] not in {"arm64", "x86_64"}:
        raise RuntimeError(f"Expected one arm64 or x86_64 slice in {binary.name}: {' '.join(result)}")
    return result[0]


def minimum_os(commands: str) -> tuple[int, ...] | None:
    blocks = re.split(r"(?=\s+cmd LC_)", commands)
    for block in blocks:
        if "cmd LC_BUILD_VERSION" in block:
            match = re.search(r"\bminos ([0-9.]+)", block)
            if match:
                return tuple(int(part) for part in match[1].split("."))
        elif "cmd LC_VERSION_MIN_MACOSX" in block:
            match = re.search(r"\bversion ([0-9.]+)", block)
            if match:
                return tuple(int(part) for part in match[1].split("."))
    return None


def declared_minimum_os(contents: Path) -> tuple[str, tuple[int, ...]] | None:
    info = contents / "Info.plist"
    if not info.is_file():
        return None
    declared = plistlib.loads(info.read_bytes()).get("LSMinimumSystemVersion")
    if declared is None:
        return None
    limit = tuple(int(part) for part in str(declared).split("."))
    limit = (limit + (0, 0, 0))[:3]
    return str(declared), limit


def kio_uuids(app: Path) -> dict[str, str]:
    """LC_UUID survives install_name_tool and signing, unlike a file digest."""
    result = {}
    architecture = app_architecture(app / "Contents")
    for name in (
        *(f"Frameworks/{library}" for library in KIO_LIBRARIES),
        KIO_FILE_WORKER,
        "PlugIns/kf6/kio/kio_trash.so",
        "PlugIns/kf6/kio/thumbnail.so",
    ):
        binary = app / "Contents" / name
        if not binary.is_file() or binary.is_symlink():
            raise RuntimeError(f"Missing local KIO build: {name}")
        alias = KIO_LIBRARIES.get(binary.name)
        if alias is not None:
            link = binary.with_name(alias)
            if not link.is_symlink() or link.readlink() != Path(binary.name):
                raise RuntimeError(f"Missing or incorrect staged KIO ABI symlink: {alias}")
        if name in (f"Frameworks/{KIO_CORE}", KIO_FILE_WORKER):
            data = binary.read_bytes()
            for feature in ("online-only", "smb-hidden"):
                if f"m-home/{feature}".encode("utf-16-le") not in data:
                    raise RuntimeError(f"Missing {feature} support: {name}")
        info = subprocess.check_output(["/usr/bin/otool", "-arch", architecture, "-l", binary], text=True)
        match = re.search(r"cmd LC_UUID\s+cmdsize [0-9]+\s+uuid ([A-Fa-f0-9-]{36})", info)
        if not match:
            raise RuntimeError(f"Missing {architecture} UUID: {name}")
        result[name] = match[1]
    return result


def verify_kio(app: Path) -> None:
    expected = json.loads((app / "Contents/Resources/kio-uuids.json").read_text())
    if kio_uuids(app) != expected:
        raise RuntimeError("KIO libraries or workers differ from the staged build")


def verify_links(app: Path) -> str:
    """Check every image, including unexercised plugins, and return the verified CPU."""
    contents = app / "Contents"
    worker = contents / "MacOS/kioworker"
    if worker.is_symlink() or not worker.is_file() or not os.access(worker, os.X_OK):
        raise RuntimeError("Expected a regular executable at Contents/MacOS/kioworker")
    declared_minimum = declared_minimum_os(contents)
    architecture = app_architecture(contents)
    verify_kio(app)
    frameworks = contents / "Frameworks"
    messages = contents / "Resources/locale/ja/LC_MESSAGES"
    catalogs = [messages / f"{name}_qt.qm" for name in ("kconfig6", "kcoreaddons6", "kitemviews6", "kwidgetsaddons6")]
    if any(frameworks.glob("libKF6UserFeedbackWidgets*.dylib")):
        catalogs.append(messages / "userfeedbackprovider6_qt.qm")
    catalogs.append(contents / "Resources/translations/qtbase_ja.qm")
    for catalog in catalogs:
        if not catalog.is_file() or catalog.is_symlink() or not catalog.stat().st_size:
            raise RuntimeError(f"Missing Japanese translations: {catalog.name}")
    ids = {}
    links = []
    run_paths = {}
    binaries = list(candidates(contents))
    if worker not in binaries:
        raise RuntimeError("Expected Mach-O at Contents/MacOS/kioworker")
    worker_dependency = f"@rpath/{KIO_CORE}"
    for binary in binaries:
        slices = subprocess.check_output(["/usr/bin/lipo", "-archs", binary], text=True).split()
        if slices != [architecture]:
            raise RuntimeError(f"Expected a single {architecture} slice in {binary.name}: {' '.join(slices)}")
        commands = subprocess.check_output(["/usr/bin/otool", "-arch", architecture, "-l", binary], text=True)
        minimum = minimum_os(commands)
        if declared_minimum is not None:
            declared, limit = declared_minimum
            if minimum is None:
                raise RuntimeError(f"Missing macOS deployment target in {binary.name} despite LSMinimumSystemVersion {declared}")
            if (minimum + (0, 0, 0))[:3] > limit:
                raise RuntimeError(f"{binary.name} requires macOS {'.'.join(map(str, minimum))}, above LSMinimumSystemVersion {declared}")
        run_paths[binary] = []
        if "path @executable_path/../Frameworks (offset " not in commands:
            raise RuntimeError(f"Missing bundled framework search path: {binary.name}")
        load_commands = re.findall(r"cmd (LC_[A-Z_]+)\s+cmdsize [0-9]+\s+(?:name|path) (.+?) \(offset [0-9]+\)", commands)
        if binary == worker and ("LC_LOAD_DYLIB", worker_dependency) not in load_commands:
            raise RuntimeError(f"Missing direct KIOCore dependency in {worker.name}: {worker_dependency}")
        for kind, name in load_commands:
            if kind == "LC_RPATH":
                if name != "@loader_path" and not name.startswith(("@executable_path/", "@loader_path/")):
                    raise RuntimeError(f"Unexpected run path in {binary.name}: {name}")
                run_paths[binary].append(name)
            elif kind == "LC_ID_DYLIB":
                expected = "@rpath/" + binary.relative_to(frameworks).as_posix()
                if name != expected:
                    raise RuntimeError(f"Library ID differs from its file: {name} versus {expected}")
                ids[binary] = name
            elif not str(Path(name).resolve()).startswith(("/System/", "/usr/lib/")):
                if not name.startswith("@rpath/"):
                    raise RuntimeError(f"External load in {binary.name}: {name}")
                links.append((binary, name))
    for executable in (contents / "MacOS/dolphin", worker):
        # All images include a direct Frameworks path. Require a unique target
        # even if an ancestor in dyld's run-path stack adds another directory.
        roots = {}
        for image, paths in run_paths.items():
            roots[image] = [Path(s.replace("@executable_path", str(executable.parent)).replace("@loader_path", str(image.parent))).resolve() for s in paths]
        all_roots = {root for paths in roots.values() for root in paths}
        for binary, name in links:
            suffix = name.removeprefix("@rpath/")
            expected = (frameworks / suffix).resolve(strict=True)
            found = next(((root / suffix).resolve() for root in roots[binary] if (root / suffix).is_file()), None)
            if found != expected or ids.get(found) != name:
                raise RuntimeError(f"Incorrect first match for {binary.name} via {executable.name}: {name}")
            for root in all_roots:
                other = root / suffix
                if other.is_file() and other.resolve() != expected:
                    raise RuntimeError(f"Ambiguous run path for {name} via {executable.name}")
    if not ids or not links:
        raise RuntimeError("Missing Mach-O dependency information")
    print(f"Checked {len(binaries)} Mach-O files, {len(ids)} library IDs and {len(links)} bundled dependencies for {architecture} executables")
    return architecture


def workers(exe: Path) -> set[int]:
    rows = subprocess.check_output(["/bin/ps", "-axo", "pid=,comm="], text=True)
    return {int(row.split()[0]) for row in rows.splitlines() if row.strip().endswith(" " + str(exe))}


def protected_system_data(path: Path) -> bool:
    """Recognize only the known non-code mappings that macOS denies us."""
    if path == Path("/private/var/db/analyticsd/events.allowlist"):
        return True
    if not re.fullmatch(r"com\.apple\.LaunchServices-[0-9]+-v[0-9]+\.csstore", path.name):
        return False
    user_dir = subprocess.check_output(["/usr/bin/getconf", "DARWIN_USER_DIR"], text=True).strip()
    return bool(user_dir) and path.parent == Path(user_dir).resolve() / "com.apple.LaunchServices.dv"


def loaded(pid: int, app: Path) -> set[Path]:
    result = subprocess.run(["/usr/sbin/lsof", "-nP", "-p", str(pid), "-a", "-d", "txt", "-Fn"], capture_output=True, text=True)
    files = {line[1:] for line in result.stdout.splitlines() if line.startswith("n/")}
    translated = "/usr/libexec/rosetta/runtime" in files
    for name in files:
        if Path(name).is_relative_to(app):
            continue
        # lsof also lists memory-mapped caches, locale data and fonts as txt.
        # Only the bundle and operating system may supply executable code.
        path = Path(name)
        # Rosetta maps its runtime and protected translations on Apple Silicon.
        resolved = str(path.resolve())
        if translated and (
            resolved in {"/usr/libexec/rosetta/runtime", "/Library/Apple/usr/libexec/oah/libRosettaRuntime"}
            or re.fullmatch(r"/private/var/db/oah/[0-9a-f]{64}/[0-9a-f]{64}/[^/]+\.aot", resolved)
        ):
            continue
        if resolved.startswith(("/System/", "/usr/lib/")):
            continue
        try:
            # Path.is_file() suppresses permission errors on newer Python.
            if stat.S_ISREG(path.stat().st_mode) and macho(path):
                raise RuntimeError(f"External executable code: {name}")
        except FileNotFoundError:
            # A mapped temporary file may have been removed since lsof ran.
            continue
        except PermissionError:
            if not protected_system_data(path):
                raise
    return {Path(name).resolve() for name in files if Path(name).is_relative_to(app)}


def verify(app: Path, home: Path, *, version_timeout: int = VERSION_TIMEOUT) -> None:
    # Keep the launch path as supplied. ps and lsof report the physical bundle.
    binary = app / "Contents/MacOS/dolphin"
    linked = app.is_symlink()
    app = app.resolve(strict=True)
    worker = app / "Contents/MacOS/kioworker"
    before = workers(worker)
    env = {"PATH": "/usr/bin:/bin", "HOME": str(home), "CFFIXED_USER_HOME": str(home)}
    # If cwd is Contents, Qt can find PlugIns before construction but lose it
    # when QApplication rebuilds its search paths. Test both working directories.
    subprocess.run([binary, "--version"], cwd=app / "Contents" if linked else home, env=env, check=True, timeout=version_timeout)
    for folder in (".Trash", "Desktop", "Downloads", "Library/Application Support", "Library/Preferences", "Library/Caches", "probe"):
        (home / folder).mkdir(parents=True, exist_ok=True)
    (home / "probe/match.txt").write_text("test")
    url = f"filenamesearch:/?search=match&url={(home / 'probe').as_uri()}&checkContent=no&src=internal"
    with (home / "stderr").open("w") as log:
        proc = subprocess.Popen([binary, url], cwd=home, env=env, stderr=log)
        try:
            required = {"dolphin", "kioworker", "QtCore", KIO_CORE, "libqcocoa.dylib", "kio_filenamesearch.so", "kio_file.so"}
            gui_required = app / "Contents/Frameworks" / KIO_FILE_WIDGETS
            gui_images = set()
            modules = set()
            deadline = time.monotonic() + 15
            while time.monotonic() < deadline and proc.poll() is None:
                time.sleep(0.5)
                children = workers(worker) - before
                gui_images = loaded(proc.pid, app)
                modules = {image.name for image in gui_images}
                if gui_required not in gui_images or "KIconEnginePlugin.so" not in modules:
                    continue
                for pid in children:
                    modules.update(image.name for image in loaded(pid, app))
                if children and required <= modules and proc.poll() is None:
                    break
            else:
                missing = (required | {"KIconEnginePlugin.so"}) - modules
                if gui_required not in gui_images:
                    missing.add(f"GUI Contents/Frameworks/{KIO_FILE_WIDGETS}")
                raise RuntimeError(f"Missing GUI or bundled search modules for {len(bytes(home))}-byte HOME: {missing}")
        finally:
            if proc.poll() is None:
                proc.terminate()
                proc.wait(timeout=10)
    stderr = (home / "stderr").read_bytes()
    if b"Could not find the Qt platform plugin" in stderr:
        raise RuntimeError("The packaged Qt platform plugin was not found")
    if b"ConnectionServer::listenForRemote failed" in stderr or b"KIO Connection server not listening" in stderr:
        raise RuntimeError("Failed to create the KIO worker socket in the isolated profile")
    if b'Invalid URL: QUrl("/")' in stderr:
        raise RuntimeError("The search window tried to list a root without a URL scheme")
    print(f"Isolated startup verified with {len(children)} bundled KIO workers and {len(modules)} loaded files ({len(bytes(home))}-byte HOME)")


def verify_bundle(bundle: Path, *, static_only: bool = False) -> None:
    architecture = verify_links(bundle)
    if static_only:
        print(f"Static checks only ({architecture}). Native startup verification still required.")
        return
    # A translated Python reports x86_64 even on Apple silicon. Check hardware
    # before launching any Dolphin executable, including the version probe.
    arm = subprocess.check_output(["/usr/sbin/sysctl", "-in", "hw.optional.arm64"], text=True).strip()
    if arm not in {"0", "1", ""}:
        raise RuntimeError("Unexpected hw.optional.arm64 value")
    native = "arm64" if arm == "1" else os.uname().machine
    if architecture != native:
        raise RuntimeError(f"Run startup verification on a native {architecture} Mac (host: {native})")
    # Exercise both sides of macOS's Unix socket path limit in independent profiles.
    with tempfile.TemporaryDirectory(prefix="dp.", dir="/tmp") as tmp:
        verify(bundle, Path(tmp))
    with tempfile.TemporaryDirectory(prefix="長いホーム" * 8, dir="/tmp") as tmp:
        verify(bundle, Path(tmp))
    # /Applications may contain an app symlink to the user's installation.
    with tempfile.TemporaryDirectory(prefix="dp-link.", dir="/tmp") as tmp:
        link = Path(tmp) / "Linked Dolphin.app"
        link.symlink_to(bundle, target_is_directory=True)
        verify(link, Path(tmp))


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--record-kio":
        bundle = Path(sys.argv[2]).resolve()
        (bundle / "Contents/Resources/kio-uuids.json").write_text(json.dumps(kio_uuids(bundle), indent=2) + "\n")
        sys.exit(0)
    if len(sys.argv) == 3 and sys.argv[1] == "--static-only":
        verify_bundle(Path(sys.argv[2]).resolve(), static_only=True)
    elif len(sys.argv) == 2 and not sys.argv[1].startswith("--"):
        verify_bundle(Path(sys.argv[1]).resolve())
    else:
        raise SystemExit("usage: verify_macos.py [--static-only | --record-kio] APP")
