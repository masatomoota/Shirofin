# Build Shirofin on Kubuntu 26.04

Use a 64-bit x86 Kubuntu 26.04 system. You can run the build alongside the system file manager. Use a separate user account to keep Dolphin settings and services separate. Run the commands in order in the same terminal and stop on any error.

## 1. Install dependencies

The first command enables source packages in Ubuntu’s standard APT configuration. Skip it if the file already lists `deb-src`. If your sources are managed differently, enable source packages for your distribution before continuing. This step changes system packages and generates the two locales used by the tests.

```sh
sudo sed -i 's/^Types: deb$/Types: deb deb-src/' /etc/apt/sources.list.d/ubuntu.sources
sudo apt update
sudo apt build-dep dolphin
sudo apt install git cmake ninja-build gettext dpkg-dev g++ locales xvfb xauth dbus-x11 kf6-breeze-icon-theme qt6-svg-plugins kio-extras kio6
sudo locale-gen en_US.UTF-8 ja_JP.UTF-8
```

## 2. Build from a fresh checkout

The build uses `MHOME_KUBUNTU=ON` for the KDE libraries shipped with Kubuntu and the same natural filename ordering as the Mac and Windows builds. Two parallel jobs limit memory use.

```sh
git clone https://github.com/masatomoota/Shirofin.git
cd Shirofin
work="$(mktemp -d)"
JOBS=2 ./m-home/kubuntu/build.sh "$work"
"$work/build/bin/dolphin" --version
```

## 3. Test sorting and view settings

Run both test suites in English and Japanese. The minimal C locale lacks the collation rules needed by the natural sorting tests. Check that CTest reports two passing tests in each language.

```sh
(
set -eu
for lang in en_US.UTF-8 ja_JP.UTF-8; do
  testhome="$(mktemp -d)"
  HOME="$testhome" LANG="$lang" LC_ALL="$lang" xvfb-run -a dbus-run-session -- \
    ctest --test-dir "$work/build" --output-on-failure --no-tests=error --timeout 180 \
    -R '^(kfileitemmodeltest|viewpropertiestest)$'
done
)
```

## 4. Launch in KDE Plasma

This opens the repository and its source folder side by side. The executable keeps the name `dolphin`. The command places the built Japanese translation ahead of the system copy for this process. The source build and screenshot were tested with Ubuntu 26.04 packages and a virtual display. The full Plasma session was not part of that test.

```sh
XDG_DATA_DIRS="$work/build/bin/share:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}" \
  "$work/build/bin/dolphin" --new-window --split "$PWD" "$PWD/src"
```

Keep the build directory while using the program. The script does not install anything over `/usr/bin/dolphin` or change the default file manager. The Kubuntu workflow uses an Ubuntu 26.04 container with the distribution’s KDE packages and a virtual display.
