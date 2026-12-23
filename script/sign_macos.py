#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Sign a freshly assembled local Dolphin export, always from the inside out."""

import argparse
import subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path


def macho(path: Path) -> bool:
    # Check magic first, including fat binaries, without invoking file for every translation.
    with path.open("rb") as f:
        magic = f.read(4)
    if magic.hex() not in {"feedface", "feedfacf", "cafebabe", "cafebabf", "cefaedfe", "cffaedfe", "bebafeca", "bfbafeca"}:
        return False
    return subprocess.check_output(["/usr/bin/file", "-b", path]).startswith(b"Mach-O")


def candidates(contents: Path):
    return (p for p in contents.rglob("*") if not p.is_symlink() and p.is_file() and macho(p))


def verify_identity(target: Path) -> None:
    result = subprocess.run(["/usr/bin/codesign", "-d", "--verbose=4", target], capture_output=True, text=True, check=True)
    if not all(token in result.stderr for token in ("(runtime)", "Timestamp=", "Authority=Developer ID Application:")):
        raise RuntimeError(f"Missing Developer ID, hardened runtime or secure timestamp on {target.name}")


def sign_bundle(app: Path, identity: str, keychain: str | None = None) -> None:
    app = app.resolve(strict=True)
    contents = app / "Contents"
    worker = contents / "MacOS/kioworker"
    if not worker.is_file() or not (contents / "MacOS/dolphin").is_file():
        raise ValueError("Expected an exported Dolphin app with its own KIO worker")
    command = ["/usr/bin/codesign", "--force", "--sign", identity]
    if identity != "-":
        command += ["--options", "runtime", "--timestamp"]
    if keychain:
        command += ["--keychain", keychain]

    def sign(target: Path) -> None:
        result = subprocess.run([*command, target], capture_output=True, text=True)
        if result.returncode:
            raise RuntimeError(f"Signing failed for {target.name}: {result.stderr.strip()}")

    binaries = list(candidates(contents))
    frameworks = [p for p in (contents / "Frameworks").glob("*.framework") if not p.is_symlink()]
    # Signing the enclosing bundles covers their primary executable.
    primary = {(f / f.stem).resolve(strict=True) for f in frameworks}
    primary.add(contents / "MacOS/dolphin")
    libraries = [p for p in binaries if p not in primary]
    if not primary.issubset(binaries) or worker not in libraries:
        raise ValueError("Missing primary Mach-O executable in app or framework")
    with ThreadPoolExecutor(max_workers=4) as pool:
        list(pool.map(sign, libraries))
        list(pool.map(sign, frameworks))
    sign(app)
    subprocess.run(["/usr/bin/codesign", "--verify", "--deep", "--strict", app], check=True)
    if identity != "-":
        with ThreadPoolExecutor(max_workers=4) as pool:
            list(pool.map(verify_identity, binaries))
    print(f"Verified {len(binaries)} Mach-O files including {len(frameworks)} frameworks, worker and app")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path)
    parser.add_argument("--identity", required=True, help="Developer ID Application signing identity, or - for ad hoc")
    parser.add_argument("--keychain")
    args = parser.parse_args()
    sign_bundle(args.app, args.identity, args.keychain)
