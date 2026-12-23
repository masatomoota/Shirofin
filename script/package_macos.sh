#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

repo=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
craft_root=${CRAFT_ROOT:-"$HOME/Developer/dolphin-mac/CraftRoot"}
static_only=
if [ "${1:-}" = --static-only ]; then
    static_only=--static-only
    shift
fi
[ "$#" -eq 2 ] || { echo "usage: $0 [--static-only] STAGED.app NEW.app" >&2; exit 2; }
source_app=$1
output_app=$2

test -d "$source_app/Contents/MacOS"
test -d "$craft_root/lib"
if [ -e "$output_app" ] || [ -L "$output_app" ]; then
    echo "Output already exists: $output_app" >&2
    exit 1
fi
mkdir -p "$(dirname -- "$output_app")"
ditto "$source_app" "$output_app"
python3 -B "$repo/script/package_macos.py" "$output_app" "$craft_root"
/usr/bin/swift "$repo/script/test_macos_icon.swift" "$output_app"
python3 -B "$repo/script/verify_macos.py" ${static_only:+"$static_only"} "$output_app"
