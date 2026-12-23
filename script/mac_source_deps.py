# SPDX-License-Identifier: GPL-2.0-or-later
"""Reject known incompatible dependencies in a macOS source snapshot."""
from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path


def check_checkout(repo: Path, revision: str) -> None:
    def git(*args):
        return subprocess.check_output(["git", "-C", repo, *args], text=True).strip()

    if (Path(git("rev-parse", "--show-toplevel")).resolve() != repo.resolve()
            or git("rev-parse", "HEAD") != revision
            or git("status", "--porcelain", "--untracked-files=normal")):
        raise ValueError(f"Use a fresh checkout of {revision} at {repo}")


def check_prefix(prefix: Path) -> None:
    for package, version, suffix in (("KF6KIO", "6.32.0", ""), ("Qt6Core", "6.12.", "Impl")):
        config = prefix / "lib/cmake" / package / f"{package}ConfigVersion{suffix}.cmake"
        match = re.search(r'(?m)^set\(PACKAGE_VERSION "([0-9.]+)"\)', config.read_text())
        if not match or not (match[1].startswith(version) if version.endswith(".") else match[1] == version):
            raise ValueError(f"Expected {package} {version.rstrip('.')} in {prefix}. Use a matching Craft prefix.")
    for relative in ("etc/blueprints/install.db", "lib/cmake/exiv2/exiv2Config.cmake"):
        if not (prefix / relative).is_file():
            raise ValueError(f"Missing {relative} in {prefix}. Check Craft setup and libs/exiv2.")


def check_cache(prefix: Path, build: Path) -> None:
    # Check where CMake actually found packages, including paths cached on a previous run.
    prefix = prefix.resolve(strict=True)
    for line in (build / "CMakeCache.txt").read_text().splitlines():
        match = re.fullmatch(r"((?:Qt6\w*|KF6\w*|ECM|exiv2)_DIR):[^=]+=(.*)", line)
        if not match or match[2].endswith("-NOTFOUND"):
            continue
        folder = Path(match[2])
        if not folder.is_absolute() or not folder.resolve(strict=True).is_relative_to(prefix):
            raise ValueError(f"{match[1]} points outside {prefix}: {folder}. Use a fresh build and one Craft prefix.")


if __name__ == "__main__":
    try:
        prefix, *paths = map(Path, sys.argv[1:])
        if len(paths) == 1:
            check_cache(prefix, paths[0])
        else:
            kio, extras = paths
            check_prefix(prefix)
            check_checkout(kio, "4a93c0a703bd132da1628b73c22f4a5a08ae988f")
            check_checkout(extras, "1018f69dcdf491cd16c8897c44a57da6bdecd524")
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        raise SystemExit(f"Mac source dependency check failed: {error}")
