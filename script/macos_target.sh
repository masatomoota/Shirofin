# SPDX-License-Identifier: GPL-2.0-or-later
# Source from the build and test runners. Select the ABI from the Craft
# libraries, not the shell running CMake (which may be on another CPU).
# Choose the build tools for the host, independently of the Craft target.
# An Intel Mac can still have an unusable Apple Silicon prefix after migration.
case "$(uname -m)" in
    arm64) dolphin_brew=/opt/homebrew/bin/brew ;;
    x86_64) dolphin_brew=/usr/local/bin/brew ;;
    *) echo "Unsupported macOS build host" >&2; return 1 ;;
esac
if [[ ! -x "$dolphin_brew" ]] || ! dolphin_env=$("$dolphin_brew" shellenv) ||
   ! eval "$dolphin_env" || [[ $(command -v brew) != "$dolphin_brew" ]]; then
    echo "A working native Homebrew is required at $dolphin_brew" >&2
    return 1
fi
unset dolphin_brew dolphin_env

macos_minimum=15.0
macos_target() {
    local prefix="$1" arch
    arch=$(/usr/bin/lipo -archs "$prefix/lib/QtCore.framework/QtCore") || return 1
    case "$arch" in
        arm64|x86_64) ;;
        *) echo "Expected single-architecture Craft QtCore, got: $arch" >&2; return 1 ;;
    esac
    macos_cmake_args=("-DCMAKE_OSX_ARCHITECTURES=$arch" "-DCMAKE_OSX_DEPLOYMENT_TARGET=$macos_minimum")
}
