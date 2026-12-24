# WindowsでShirofinをビルドする

64ビット版のWindows 10または11に [MSYS2](https://www.msys2.org/) を用意し、スタートメニューから **MSYS2 UCRT64** を開きます。以下のコマンドは、書き込み可能で空白のない短いパスから、このシェルで実行してください。既存のパッケージやDolphinの設定と分けるには、新しいMSYS2環境と別のユーザーアカウントを使います。

## 1. MSYS2を更新する

```sh
pacman -Syu
```

終了を求められたら **UCRT64** を開き直して、もう一度更新します。更新が終わったら、次のパッケージをインストールします。依存するパッケージも一緒に入ります。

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

## 2. ソースを新しく取得してビルドする

アプリとテストの出力先は `build-win` です。インストール先は作業フォルダー内に指定しますが、インストール操作は不要です。最後にQtがファイル形式を認識できるよう、MIME定義をコピーします。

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

## 3. 動作を確認する

設定、HEIF、ZIPのテストを実行します。画面を表示しない設定はテストにだけ適用します。

```sh
export QT_PLUGIN_PATH="$(cygpath -m /ucrt64/share/qt6/plugins)"
QT_QPA_PLATFORM=offscreen DBUS_SESSION_BUS_ADDRESS=disabled: \
  ctest --test-dir build-win --output-on-failure --no-tests=error --timeout 180 \
  -R '^(windowsprofiletest|windowsheiftest|windowsziptest)$'
```

## 4. 左右に分割して開く

3件とも合格したら、同じUCRT64のターミナルで次のコマンドを実行します。リポジトリとその中のsrcフォルダーが左右に開きます。

```sh
DBUS_SESSION_BUS_ADDRESS=disabled: ./build-win/bin/dolphin.exe --new-window --split . ./src
```

起動にはMSYS2のQtやKDEのライブラリとプラグインが必要です。実行ファイル単体では動作しません。一部の機能には追加のKIOワーカーが必要です。READMEの画像プレビューで使った追加のサムネイルプラグインは上記の手順には含まれません。WindowsのCIはソースのビルドとテストを行い、実行ファイルは配布しません。
