# Build Shirofin from source on macOS

This is a source snapshot for an unofficial fork of KDE Dolphin. The repository contains no application bundle, updater or original development history. The bundled `sign_macos.py` is for local signing, and `mac_distribution.py` checks bundle contents. Homebrew is used to install build tools. No Shirofin Homebrew formula is required.

## Tested configurations

The instructions below use a native build on each platform. The base code was tested on both Apple Silicon and Intel. The Intel build was compiled and packaged with freshly installed dependencies in a separate working home. We also tested cross-compilation separately. That experiment used existing, version-pinned Craft environments on Apple Silicon and a temporary home. Both resulting builds ran on their respective CPUs.

The renamed Shirofin build was tested on Apple Silicon. These tests used Python 3.12 with service registration via `launchctl` suppressed in the isolated setup. The full procedure has not been tested with a new macOS user account.

## 1. Prepare the build environment

Use native environments on macOS 15 or later for Apple Silicon and Intel. Xcode or the Xcode Command Line Tools are required. Create a new working directory for each CPU and do not mix libraries from the two architectures. An internet connection and sufficient free disk space are required during the build.

Run the following commands in the same terminal from the root of this repository. Stop if any step reports an error. `SOURCE_REVISION` identifies the distributed source snapshot. It does not authenticate a build.

```sh
xcode-select -p
uname -m
sysctl -in sysctl.proc_translated
```

On Apple Silicon, a final output of `1` means the terminal is running under Rosetta. Restart in a native terminal. On Intel, this item may be empty.

```sh
source script/macos_target.sh
brew --prefix
brew install cmake ninja python@3.12
export PATH="$(brew --prefix python@3.12)/libexec/bin:$PATH"
python3 --version
export work="$(mktemp -d "$HOME/dolphin-build.XXXXXXXX")"
export CRAFT_ROOT="$work/CraftRoot"
export KIO_SOURCE_DIR="$work/kio"
export KIO_EXTRAS_SOURCE_DIR="$work/kio-extras"
export DOLPHIN_BUILD_DIR="$work/build"
echo "$work"
```

## 2. Set up KDE dependencies

[KDE Craft](https://community.kde.org/Craft) downloads development libraries and tools. This procedure uses CMake 3.30 or later, Python 3.12, Qt 6.12.x, KF6 KIO 6.32.0, Exiv2, and Craft installation records. If you already have a matching Craft environment, set `CRAFT_ROOT` to its absolute path and skip this section.

While installing dependencies, Craft attempts to register D-Bus services with the login session. Use a dedicated macOS user for setup to avoid affecting an existing working environment.

The commands below verify the setup script's version and SHA-256, then pin dependency definitions in a new environment. The default definitions install KIO 6.33.0, which does not match the patches for 6.32.0. Do not overwrite or downgrade an existing environment. Craft and its dependency cache can change, so stop if a hash does not match or a required version is missing.

```sh
(
  set -eu
  cd "$work"
  curl -fLSs https://invent.kde.org/packaging/craft/-/raw/c36b04b18e2b1b36744e8695852c8c07a375545d/setup/CraftBootstrap.py -o CraftBootstrap.py
  echo 'cd8d366fcc15113bb8e9e9342ad9bb6131f3dc425f2965711dc912b56ad910ac  CraftBootstrap.py' | shasum -a 256 -c -
  python3.12 CraftBootstrap.py --prefix "$CRAFT_ROOT" --use-defaults
  git -C "$CRAFT_ROOT/etc/blueprints/locations/craft-blueprints-kde" checkout --detach 4e8f662698001f898fa5f66a5191933e9a57f9fb
  bash -c 'source "$CRAFT_ROOT/craft/craftenv.sh" && craft --install-deps kde/applications/dolphin && craft libs/exiv2'
  archs="$(lipo -archs "$CRAFT_ROOT/lib/QtCore.framework/QtCore")"
  echo "$archs"
  test "$archs" = "$(uname -m)"
)
```

Confirm that Apple Silicon reports `arm64` and Intel reports `x86_64`. Craft may also download standard video plugins and other components. Do not distribute the Craft directory or copy its plugins into the application.

### If Craft initialization fails on Intel

An Intel cache has been found to contain an arm64-only 7-Zip. If Perl's Configure cannot be found and a KShim `Bad CPU type` error occurred immediately beforehand, use the steps below to investigate. Only use them with the new working directory created for this procedure. Do not change an existing Craft installation or system program.

In the observed case, the cause was the cached 7zip-base 26.06. The following recovery example is limited to the Intel build from the [official 7-Zip release](https://github.com/ip7z/7zip/releases/tag/26.06). Do not use it if initialization succeeded or if the cause or version differs.

```sh
(
  set -eu
  cd "$work"
  test "$(uname -m)" = x86_64
  test "$CRAFT_ROOT" = "$work/CraftRoot"
  tool="$CRAFT_ROOT/dev-utils/7z/7zz"
  test "$(lipo -archs "$tool")" = arm64
  test -f "$CRAFT_ROOT/craft-tmp/bin/craft.py"
  test ! -e "$work/cache7zz"
  mkdir native
  curl -fsSL https://github.com/ip7z/7zip/releases/download/26.06/7z2606-mac-x64.tar.xz -o native/7z.tar.xz
  echo '3af68b124052da7fc2a246c96b0bea6a68bfee389baa788f4cead1a133445586  native/7z.tar.xz' | shasum -a 256 -c -
  tar -xf native/7z.tar.xz -C native 7zz
  test "$(lipo -archs native/7zz)" = x86_64
  mv "$tool" "$work/cache7zz"
  cp native/7zz "$tool"
  "$CRAFT_ROOT/dev-utils/bin/7za" i >/dev/null
  py="$CRAFT_ROOT/etc/virtualenv/craft/bin/python3"
  "$py" "$CRAFT_ROOT/craft-tmp/bin/craft.py" craft
  "$py" "$CRAFT_ROOT/craft/bin/craft.py" --unshelve "$CRAFT_ROOT/etc/bootstrap.shelf"
  test "$(lipo -archs "$tool")" = x86_64
)
```

After it succeeds, run the commands in the section above starting at the `git -C` command that pins the KDE definitions, through the CPU architecture check. Do not rerun the setup script.

## 3. Fetch patched dependencies and build

Fetch the KIO and KIO Extras source separately. Exclude test data that collides on case-insensitive volumes. The build checks both commits, the working trees, and the CMake source paths. If the KIO version changes, validate the patches against the new version.

```sh
(
  set -eu
  git clone --depth 1 --branch v6.32.0 https://github.com/KDE/kio.git "$KIO_SOURCE_DIR"
  git clone --no-checkout --depth 1 --branch v26.12.0 https://github.com/KDE/kio-extras.git "$KIO_EXTRAS_SOURCE_DIR"
  git -C "$KIO_EXTRAS_SOURCE_DIR" sparse-checkout set --no-cone '/*' '!/filenamesearch/autotests/data/stringMatch/'
  git -C "$KIO_EXTRAS_SOURCE_DIR" checkout --detach v26.12.0
  bash script/build_and_run.sh --build-only
  bash script/package_macos.sh "$DOLPHIN_BUILD_DIR/install/dolphin.app" "$work/Shirofin.app"
)
```

Finally, check signing, dependencies, and the search worker. The launch test uses a temporary home. On success, `Isolated startup verified` is printed three times. The output is `$work/Shirofin.app`. Shirofin can share settings with existing Dolphin installations. Keep existing applications in place and use a separate macOS account for the first launch. Choose a new output path when retrying.

## Limitations and licensing

- Video thumbnails are limited to formats such as MP4 and MOV that AVFoundation can process. MKV and WebM are not supported.
- The app built by this procedure has a local ad hoc signature. It is not Developer ID-signed or notarized.
- Review `m-home/macos/NOTICE.txt` (changes and dependencies), `FORK-CHANGES.txt` (upstream differences and last change date), `COPYING`, `COPYING.DOC`, `REUSE.toml`, `LICENSES`, and the notices in individual files at the repository root. Available information is included in `Contents/Resources/LICENSES` in the generated app. Confirming rights to redistribute binaries and preparing corresponding source are separate tasks.
- The HEIF files in `src/tests/data` are for conversion tests. Two small files contain metadata used to confirm that GPS information and the manufacturer name (`Make`) are removed during conversion while the specified date and time are retained. Test purpose and expected results are in `src/tests/macheiftest.mm`.

## Origin of the small HEIF test images

`exif-orientation.hif` and `container-rotation.heic` are synthetic images made of differently colored regions, not photographs. Both have EXIF Orientation 6. Only the latter has container rotation metadata. GPS latitude and longitude are both zero, and the date and manufacturer name are test values.

The two files are marked CC0-1.0 in `REUSE.toml`. They were created using libheif 1.23.7 and ExifTool 13.66. To regenerate them, only if needed, install libheif's `heif-enc` and `heif-info`, plus ExifTool, then run `python3 script/generate_heif_test_fixtures.py NEW_DIRECTORY`. This is not required for a normal build. The encoded bytes may differ with the encoder version or settings. `45mp-10bit.hif` is not generated by this script.
