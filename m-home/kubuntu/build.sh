#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build Shirofin for Kubuntu out of tree. This script never installs files.
set -euo pipefail

src=$(cd "$(dirname "$0")/../.." && pwd)
work=${1:?usage: build.sh WORK_DIR}
mkdir -p "$work"
build=$(cd "$work" && pwd)/build

export DEB_BUILD_MAINT_OPTIONS=hardening=+all
export CXXFLAGS="$(dpkg-buildflags --get CXXFLAGS) $(dpkg-buildflags --get CPPFLAGS) -g0"
export LDFLAGS="$(dpkg-buildflags --get LDFLAGS)"

cmake -S "$src" -B "$build" -G Ninja \
    -DCMAKE_INSTALL_PREFIX=/usr \
    -DMHOME_KUBUNTU=ON \
    -DBUILD_TESTING=ON \
    -DCMAKE_DISABLE_FIND_PACKAGE_KF6DocTools=ON \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" \
    -DKDE_SKIP_RPATH_SETTINGS=ON \
    -DCMAKE_BUILD_WITH_INSTALL_RPATH=ON \
    -DCMAKE_INSTALL_RPATH='$ORIGIN'
cmake --build "$build" --parallel "${JOBS:-$(nproc)}" \
    --target dolphin kfileitemmodeltest viewpropertiestest

locale_dir="$build/bin/share/locale/ja/LC_MESSAGES"
mkdir -p "$locale_dir"
msgfmt --check -o "$locale_dir/dolphin.mo" "$src/po/ja/dolphin.po"
printf 'Built Shirofin for Kubuntu: %s\n' "$build/bin/dolphin"
