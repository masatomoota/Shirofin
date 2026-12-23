#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${DOLPHIN_BUILD_DIR:-$ROOT_DIR/build-macos}"
INSTALL_DIR="$BUILD_DIR/install"
APP_BUNDLE="$INSTALL_DIR/dolphin.app"
APP_EXECUTABLE="$APP_BUNDLE/Contents/MacOS/dolphin"
CRAFT_ROOT="${CRAFT_ROOT:-${HOME}/Developer/dolphin-mac/CraftRoot}"
BUILD_TESTING="${BUILD_TESTING:-OFF}"
MODE="run"
FOLDER=""

usage() {
    cat >&2 <<'EOF'
Usage:
  script/build_and_run.sh [--build-only]
  script/build_and_run.sh --verify [folder]

CRAFT_ROOT may point to a different KDE Craft prefix.
EOF
}

if [[ $# -gt 0 ]]; then
    case "$1" in
        --build-only)
            MODE="build-only"
            shift
            ;;
        --verify)
            MODE="verify"
            shift
            if [[ $# -gt 0 ]]; then
                FOLDER="$1"
                shift
            fi
            ;;
        *)
            usage
            exit 2
            ;;
    esac
fi

if [[ $# -gt 0 ]]; then
    usage
    exit 2
fi

if [[ "$(uname -s)" != "Darwin" ]]; then
    echo "This development runner is macOS-only." >&2
    exit 1
fi

source "$ROOT_DIR/script/macos_target.sh"
BREW_PREFIX="$(brew --prefix)"
if [[ ! -x "$BREW_PREFIX/bin/cmake" || ! -x "$BREW_PREFIX/bin/ninja" ]]; then
    echo "Homebrew cmake and ninja are required under $BREW_PREFIX/bin." >&2
    exit 1
fi

if [[ ! -d "$CRAFT_ROOT" ]]; then
    echo "KDE Craft prefix not found: $CRAFT_ROOT" >&2
    exit 1
fi

if [[ -n "$FOLDER" ]]; then
    if [[ ! -d "$FOLDER" ]]; then
        echo "Verification folder not found: $FOLDER" >&2
        exit 1
    fi
    FOLDER="$(cd "$FOLDER" && pwd)"
fi

macos_target "$CRAFT_ROOT"

KIO="${KIO_SOURCE_DIR:-$(dirname "$CRAFT_ROOT")/kio}"
EXTRAS="${KIO_EXTRAS_SOURCE_DIR:-$(dirname "$CRAFT_ROOT")/kio-extras}"
# Keep this stricter preflight local to exported sources.
check_source_deps() {
    if [[ -f "$ROOT_DIR/SOURCE_REVISION" ]]; then
        python3 -B "$ROOT_DIR/script/mac_source_deps.py" "$CRAFT_ROOT" "$@"
    fi
}
check_source_deps "$KIO" "$EXTRAS"
if [[ "$(git -C "$EXTRAS" rev-parse HEAD)" != "1018f69dcdf491cd16c8897c44a57da6bdecd524" ]]; then
    echo "Expected KDE kio-extras v26.12.0 at $EXTRAS. See BUILD-MAC.md in the snapshot or m-home/macos/SOURCE-BUILD.md in Git." >&2
    exit 1
fi
mkdir -p "$BUILD_DIR"
"$BREW_PREFIX/bin/cmake" -S "$ROOT_DIR" -B "$BUILD_DIR" -G Ninja \
    -DCMAKE_MAKE_PROGRAM="$BREW_PREFIX/bin/ninja" \
    -DCMAKE_PREFIX_PATH="$CRAFT_ROOT" \
    -DCMAKE_INSTALL_PREFIX="$INSTALL_DIR" \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DCMAKE_BUILD_RPATH="$CRAFT_ROOT/lib" \
    -DKDE_SKIP_RPATH_SETTINGS=ON \
    -DCMAKE_INSTALL_NAME_DIR="@rpath" \
    -DCMAKE_INSTALL_RPATH="@executable_path/../Frameworks;$CRAFT_ROOT/lib" \
    -DKDE_INSTALL_BUNDLEDIR=. \
    -DKDE_INSTALL_USE_QT_SYS_PATHS=OFF \
    -DAPPLE_SUPPRESS_X11_WARNING=ON \
    "${macos_cmake_args[@]}" \
    -DCMAKE_DISABLE_FIND_PACKAGE_KF6DocTools=ON \
    -DBUILD_TESTING="$BUILD_TESTING"

check_source_deps "$BUILD_DIR"
"$BREW_PREFIX/bin/cmake" --build "$BUILD_DIR" --parallel 8
# Install into a fresh directory. Never merge a previous build's plugins into this one.
stage="$(mktemp -d "$BUILD_DIR/stage.XXXXXX")"
"$BREW_PREFIX/bin/cmake" --install "$BUILD_DIR" --prefix "$stage"
touch "$stage/.dolphin-generated"
staged_app="$stage/dolphin.app"
[[ -x "$staged_app/Contents/MacOS/dolphin" ]] || exit 1

for project in search preview file; do
    source_dir="$ROOT_DIR/m-home/macos/$project"
    extra_args=("-DKIO_EXTRAS_SOURCE_DIR=$EXTRAS")
    case "$project" in
        search)
            source_dir="$ROOT_DIR/m-home/search"
            targets=(kio_filenamesearch)
            ;;
        preview)
            extra_args+=("-DBUILD_TESTING=OFF" "-DDOLPHIN_MAC_PREVIEW_SMOKE=OFF")
            targets=(pdfthumbnail ffmpegthumbs kio_thumbnail)
            ;;
        file)
            extra_args=("-DKIO_SOURCE_DIR=$KIO" "-DCMAKE_INSTALL_PREFIX=$BUILD_DIR/file/stage")
            targets=(kio_file kio_trash KF6KIOCore KF6KIOFileWidgets)
            ;;
    esac
    cmake -S "$source_dir" -B "$BUILD_DIR/$project" -G Ninja "${macos_cmake_args[@]}" -DCMAKE_PREFIX_PATH="$CRAFT_ROOT" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_BUILD_RPATH="$CRAFT_ROOT/lib" "${extra_args[@]}"
    check_source_deps "$BUILD_DIR/$project"
    cmake --build "$BUILD_DIR/$project" --target "${targets[@]}" --parallel 6
done

plugins="$staged_app/Contents/PlugIns/kf6"
resources="$staged_app/Contents/Resources"
frameworks="$staged_app/Contents/Frameworks"
mkdir -p "$frameworks" "$plugins/kio" "$plugins/thumbcreator" "$resources/locale" "$resources/mime/packages"
for library in libdolphinprivate.6.dylib libdolphinvcs.6.dylib; do
    cp -L "$stage/lib/$library" "$frameworks/$library"
    codesign --force --sign - "$frameworks/$library"
done
# Stage the patched KIO libraries ahead of Craft's copies.
for library in KF6KIOCore KF6KIOFileWidgets; do
    versioned="lib$library.6.32.0.dylib"
    cp "$BUILD_DIR/file/bin/$versioned" "$frameworks/$versioned"
    ln -s "$versioned" "$frameworks/lib$library.6.dylib"
    codesign --force --sign - "$frameworks/$versioned"
done
cp "$BUILD_DIR/search/lib/kf6/kio/kio_filenamesearch.so" "$plugins/kio/"
cp "$BUILD_DIR/preview/lib/kf6/kio/thumbnail.so" "$plugins/kio/"
cp "$BUILD_DIR/file/lib/kf6/kio/kio_file.so" "$plugins/kio/"
cp "$BUILD_DIR/file/bin/kf6/kio/kio_trash.so" "$plugins/kio/"
cp "$BUILD_DIR/preview/lib/kf6/thumbcreator/pdfthumbnail.so" "$plugins/thumbcreator/"
cp "$BUILD_DIR/preview/lib/kf6/thumbcreator/ffmpegthumbs.so" "$plugins/thumbcreator/"
cp -R "$stage/lib/plugins/." "$staged_app/Contents/PlugIns/"
cp -R "$stage/share/locale/." "$resources/locale/"
# On macOS KI18n locates framework catalogs under the app's Resources.
cp "$CRAFT_ROOT/share/locale/ja/LC_MESSAGES/"k*.mo "$resources/locale/ja/LC_MESSAGES/"
# ECM's Qt loader uses AppLocalDataLocation/locale, just like KFormat.
for catalog in kconfig6 kcoreaddons6 kitemviews6 kwidgetsaddons6; do
    cp "$CRAFT_ROOT/share/locale/ja/LC_MESSAGES/${catalog}_qt.qm" "$resources/locale/ja/LC_MESSAGES/"
done
feedback="$CRAFT_ROOT/share/locale/ja/LC_MESSAGES/userfeedbackprovider6_qt.qm"
if [[ -f "$feedback" ]]; then
    cp "$feedback" "$resources/locale/ja/LC_MESSAGES/"
fi
# Qt's own dialogs use a separate application-installed translator.
mkdir -p "$resources/translations"
cp "$CRAFT_ROOT/translations/qtbase_ja.qm" "$resources/translations/"
# Japanese menu labels call ~setProps in the corresponding KI18n script.
mkdir -p "$resources/locale/ja/LC_SCRIPTS/ki18n6"
cp "$CRAFT_ROOT/share/locale/ja/LC_SCRIPTS/ki18n6/ki18n6.js" "$resources/locale/ja/LC_SCRIPTS/ki18n6/"
cp "$CRAFT_ROOT/share/mime/packages/"*.xml "$resources/mime/packages/"

/usr/bin/plutil -replace LSMinimumSystemVersion -string "$macos_minimum" "$staged_app/Contents/Info.plist"
if [[ -e "$ROOT_DIR/.git" && ! -e "$ROOT_DIR/SOURCE_REVISION" ]]; then
    git -C "$ROOT_DIR" rev-parse HEAD > "$resources/source-version.txt"
    if [[ -n "$(git -C "$ROOT_DIR" status --porcelain)" ]]; then
        echo "uncommitted changes" >> "$resources/source-version.txt"
    fi
else
    # A source-only build may be inside a different Git checkout. Never use its HEAD
    # or let an unverifiable source snapshot pass the private archive checks.
    revision="$(cat "$ROOT_DIR/SOURCE_REVISION")"
    [[ "$revision" =~ ^[0-9a-f]{40}$ ]] || exit 1
    printf '%s\n%s\n' "$revision" "source export (unverified)" > "$resources/source-version.txt"
fi
cat >"$staged_app/Contents/Resources/qt.conf" <<EOF
[Paths]
Prefix=$CRAFT_ROOT
Plugins=plugins
EOF

python3 -B "$ROOT_DIR/script/verify_macos.py" --record-kio "$staged_app"
# The GUI can start other applications. Avoid passing them a library override.
if [[ "$MODE" != "build-only" ]]; then
    python3 -B "$ROOT_DIR/script/package_macos.py" "$staged_app" "$CRAFT_ROOT"
else
    # Unlike arm64, the Intel linker can leave loadable modules unsigned.
    while IFS= read -r -d '' plugin; do
        /usr/bin/codesign --force --sign - "$plugin"
    done < <(find "$staged_app/Contents/PlugIns" -type f -name '*.so' -print0)
    /usr/bin/codesign --force --sign - "$staged_app"
fi
/usr/bin/codesign --verify --strict "$staged_app"

# Only publish a fully assembled and signed bundle. Preserve the last good
# build if the compiler, an auxiliary plugin or signing failed.
previous=""
if [[ -e "$INSTALL_DIR" || -L "$INSTALL_DIR" ]]; then
    if [[ -L "$INSTALL_DIR" || ! -d "$INSTALL_DIR/dolphin.app" ]]; then
        echo "Unexpected installation directory: $INSTALL_DIR" >&2
        exit 1
    fi
    previous="$(mktemp -d "$BUILD_DIR/previous.XXXXXX")"
    mv "$INSTALL_DIR" "$previous/install"
fi
if ! mv "$stage" "$INSTALL_DIR"; then
    if [[ -n "${previous:-}" ]]; then mv "$previous/install" "$INSTALL_DIR"; fi
    exit 1
fi
if [[ -n "${previous:-}" && -f "$previous/install/.dolphin-generated" ]]; then
    rm -rf -- "$previous"
fi

if [[ "$MODE" == "build-only" ]]; then
    echo "Build complete: $APP_BUNDLE"
    exit 0
fi

previous_pids="$(/usr/bin/pgrep -x dolphin || true)"
if [[ -n "$FOLDER" ]]; then
    /usr/bin/open -n "$APP_BUNDLE" --args "$FOLDER"
else
    /usr/bin/open -n "$APP_BUNDLE"
fi

if [[ "$MODE" == "verify" ]]; then
    for _ in {1..15}; do
        while IFS= read -r pid; do
            [[ -n "$pid" ]] || continue
            if grep -Fxq "$pid" <<<"$previous_pids"; then
                continue
            fi
            if [[ "$(ps -p "$pid" -o comm=)" == "$APP_EXECUTABLE" ]]; then
                sleep 2
                if [[ "$(ps -p "$pid" -o comm=)" == "$APP_EXECUTABLE" ]]; then
                    echo "Verified running app: $APP_BUNDLE${FOLDER:+ ($FOLDER)}"
                    exit 0
                fi
            fi
        done < <(/usr/bin/pgrep -x dolphin || true)
        sleep 1
    done
    echo "Could not confirm a new process from $APP_EXECUTABLE" >&2
    exit 1
fi
