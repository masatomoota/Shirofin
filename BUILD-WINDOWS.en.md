# Build Shirofin on Windows

Use a 64-bit Windows 10 or 11 machine with [MSYS2](https://www.msys2.org/). Open **MSYS2 UCRT64** from the Start menu. Run these commands in that shell, in a short writable path without spaces. A fresh environment and a separate user account avoid conflicts with existing packages and Dolphin preferences.

## 1. Update MSYS2

```sh
pacman -Syu
```

If prompted to close the terminal, reopen **UCRT64** and run the update again. Once up to date, install these packages. The package manager also installs their dependencies.

```sh
pacman -S --needed git \
 mingw-w64-ucrt-x86_64-breeze \
 mingw-w64-ucrt-x86_64-breeze-icons \
 mingw-w64-ucrt-x86_64-cmake \
 mingw-w64-ucrt-x86_64-extra-cmake-modules \
 mingw-w64-ucrt-x86_64-ffmpeg \
 mingw-w64-ucrt-x86_64-gcc \
 mingw-w64-ucrt-x86_64-gettext-tools \
 mingw-w64-ucrt-x86_64-icoutils \
 mingw-w64-ucrt-x86_64-kbookmarks \
 mingw-w64-ucrt-x86_64-kcmutils \
 mingw-w64-ucrt-x86_64-kcodecs \
 mingw-w64-ucrt-x86_64-kcolorscheme \
 mingw-w64-ucrt-x86_64-kcompletion \
 mingw-w64-ucrt-x86_64-kconfig \
 mingw-w64-ucrt-x86_64-kcoreaddons \
 mingw-w64-ucrt-x86_64-kcrash \
 mingw-w64-ucrt-x86_64-kdbusaddons \
 mingw-w64-ucrt-x86_64-kfilemetadata \
 mingw-w64-ucrt-x86_64-kguiaddons \
 mingw-w64-ucrt-x86_64-ki18n \
 mingw-w64-ucrt-x86_64-kiconthemes \
 mingw-w64-ucrt-x86_64-kimageformats \
 mingw-w64-ucrt-x86_64-kio \
 mingw-w64-ucrt-x86_64-knewstuff \
 mingw-w64-ucrt-x86_64-knotifications \
 mingw-w64-ucrt-x86_64-kparts \
 mingw-w64-ucrt-x86_64-ktextwidgets \
 mingw-w64-ucrt-x86_64-kwidgetsaddons \
 mingw-w64-ucrt-x86_64-kwindowsystem \
 mingw-w64-ucrt-x86_64-libarchive \
 mingw-w64-ucrt-x86_64-libexif \
 mingw-w64-ucrt-x86_64-libheif \
 mingw-w64-ucrt-x86_64-ninja \
 mingw-w64-ucrt-x86_64-pkgconf \
 mingw-w64-ucrt-x86_64-python \
 mingw-w64-ucrt-x86_64-qt6-base \
 mingw-w64-ucrt-x86_64-qt6-imageformats \
 mingw-w64-ucrt-x86_64-qt6-multimedia \
 mingw-w64-ucrt-x86_64-qt6-multimedia-ffmpeg \
 mingw-w64-ucrt-x86_64-qt6-pdf \
 mingw-w64-ucrt-x86_64-qt6-tools \
 mingw-w64-ucrt-x86_64-qt6-translations \
 mingw-w64-ucrt-x86_64-shared-mime-info \
 mingw-w64-ucrt-x86_64-solid \
 mingw-w64-ucrt-x86_64-syntax-highlighting
```

## 2. Build from a new checkout

The application and tests go into `build-win`. The install prefix is local to the checkout. No installation step is needed. Copy the MIME definitions so that Qt can recognize file types.

```sh
git clone https://github.com/masatomoota/Shirofin.git
cd Shirofin
cmake -S . -B build-win -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS_RELEASE="-O1 -DNDEBUG" \
  -DCMAKE_INSTALL_PREFIX="$PWD/build-stage" \
  -DBUILD_TESTING=ON
cmake --build build-win --target dolphin windowsprofiletest windowsheiftest windowsziptest --parallel 2
mkdir -p build-win/bin/data/mime/packages
cp /ucrt64/share/mime/packages/*.xml build-win/bin/data/mime/packages/
```

## 3. Check the build

Run the profile, HEIF and ZIP tests. Offscreen mode applies only to CTest.

```sh
export QT_PLUGIN_PATH="$(cygpath -m /ucrt64/share/qt6/plugins)"
QT_QPA_PLATFORM=offscreen DBUS_SESSION_BUS_ADDRESS=disabled: \
  ctest --test-dir build-win --output-on-failure --no-tests=error --timeout 180 \
  -R '^(windowsprofiletest|windowsheiftest|windowsziptest)$'
```

## 4. Open a split window

After all three tests pass, launch the executable in the same UCRT64 terminal. This opens the repository and its source folder side by side.

```sh
DBUS_SESSION_BUS_ADDRESS=disabled: ./build-win/bin/dolphin.exe --new-window --split . ./src
```

Keep MSYS2 available at runtime. Copying the executable alone leaves out the Qt and KDE libraries and plugins. Some features need additional KIO workers. For example, the optional image thumbnail plugins used for the README screenshot are outside these steps. The Windows workflow builds and tests the source without distributing the executable.
