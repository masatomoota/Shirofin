# Shirofin を Mac でソースからビルドする

KDE Dolphin を改変した非公式フォークの検証用ソースです。上流の公式配布物ではありません。配布バイナリ、更新ツール、元の開発履歴は含みません。同梱の sign_macos.py はローカル署名用、mac_distribution.py は同梱物の検査用です。Homebrew はビルドツールの導入に使います。Shirofin 用の Formula は不要です。

## 検証した範囲

以下は各CPUのMacでネイティブビルドする手順です。もとになったコードはApple SiliconとIntelの実機で検証しました。Intel Macでは新しい作業用ホームに依存ライブラリを導入し、コンパイルとパッケージ作成を行いました。別の試験では、Apple Silicon上で版を固定した既存のCraft環境と一時ホームを使い、arm64版とx86_64版を作成して各CPUの実機で起動しました。

Shirofinへの改名後はApple Siliconでビルドと起動を確認しました。セットアップにはPython 3.12を使い、隔離環境では `launchctl` によるサービス登録を抑止しました。新規のmacOSユーザーでの一連の手順は未検証です。

## 1. 作業環境

macOS 15 以降で、Apple Silicon と Intel それぞれのネイティブ環境を使います。Xcode または Command Line Tools が必要です。CPU ごとに新規の作業ディレクトリを用意し、両 CPU のライブラリを混ぜないでください。ビルド中はネット接続と十分なディスク空き容量が必要です。

このリポジトリのルートで、以下を同じターミナルで実行してください。各段階でエラーがあればそこで止めます。`SOURCE_REVISION` はビルドに使うソースの識別子です。署名や公証を示すものではありません。

```sh
xcode-select -p
uname -m
sysctl -in sysctl.proc_translated
```

Apple Silicon で最後の表示が `1` なら Rosetta で動作しています。ネイティブのターミナルでやり直してください。Intel ではこの項目が空でも構いません。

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

## 2. KDE の依存を用意する

[KDE Craft](https://community.kde.org/Craft) が開発用のライブラリやツールを取得します。ここでは CMake 3.30 以上、Python 3.12、Qt 6.12.x、KF6 KIO 6.32.0、Exiv2、Craft のインストール記録を使用します。既に一致する Craft 環境があれば `CRAFT_ROOT` をその絶対パスに変更し、この節を省略できます。

Craft は依存の導入中にログインセッションへ D-Bus サービスの登録を試みます。既存の作業環境への影響を避けるには専用の macOS ユーザーでセットアップしてください。

下記ではセットアップスクリプトの版と SHA-256 を照合し、新規環境で依存関係の定義を固定します。既定の定義では KIO 6.33.0 が導入され、6.32.0 向けのパッチと一致しません。既存の環境で上書きやダウングレードを行わないでください。Craft 自体や依存のキャッシュは変わるため、ハッシュ不一致や対象版の欠落があれば作業を止めます。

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

Apple Silicon は `arm64`、Intel は `x86_64` と表示されることを確認します。Craft は標準の動画プラグイン等も取得する場合があります。Craft ディレクトリを配布したり、そのプラグインをアプリにコピーしたりしないでください。

### Intel で Craft の初期化が失敗した場合

Intel 用キャッシュに arm64 専用の 7-Zip が入った例があります。Perl の Configure が見つからず、直前に KShim の Bad CPU type があった場合は下記の手順で確認します。対象はこの手順で作成した新しい作業ディレクトリだけです。既存の Craft やシステムのプログラムは変更しないでください。

具体的には 7zip-base 26.06 のキャッシュが原因でした。以下は [7-Zip の公式リリース](https://github.com/ip7z/7zip/releases/tag/26.06) の Intel 版に限定した復旧例です。初期化が成功している場合、原因や版が違う場合は使いません。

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

成功したら、上の節の `git -C` で KDE 定義を固定する行から CPU の確認までを実行してください。セットアップスクリプトは再実行しません。

## 3. パッチ対象を取得してビルドする

KIO と KIO Extras のソースを別途取得します。大文字小文字を区別しないボリュームで衝突するテストデータを除外します。ビルド中に両コミット、作業ツリーと CMake の参照先を検査します。KIO の版が変わった場合は、新しい版向けのパッチ検証が必要です。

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

最後に署名、依存、検索用ワーカーを検査します。起動テストには一時ホームを使い、成功すると `Isolated startup verified` が 3 回表示されます。出力先は `$work/Shirofin.app` です。通常起動では他の Dolphin と設定を共有する可能性があります。既存のアプリを置き換えず、初回は別ユーザーで試してください。再試行時は新しい出力先を指定します。

## 制約と権利表記

- 動画サムネイルは AVFoundation が処理できる MP4・MOV 等に限られます。MKV・WebM は対象外です。
- この手順で作るアプリはローカルのアドホック署名です。Developer ID 署名や公証は行いません。
- 展開先の `m-home/macos/NOTICE.txt`（変更点と依存先）、FORK-CHANGES.txt（上流との差分と最終変更日）、COPYING、COPYING.DOC、REUSE.toml、LICENSES、各ファイルの表示を確認してください。生成物の Contents/Resources/LICENSES に利用できた情報を収録します。バイナリを再配布するための権利確認と対応ソースの準備は別途必要です。
- `src/tests/data` の HEIF は変換テスト用です。小さな 2 ファイルには、変換時に GPS 情報とメーカー名（Make）が消え、指定日時は保持されることを確認するためのメタデータが入っています。テストの目的と期待値は `src/tests/macheiftest.mm` にあります。

## 小型 HEIF テスト画像の由来

`exif-orientation.hif` と `container-rotation.heic` は、写真を使わず色の異なる領域を描いた合成データです。両方とも EXIF Orientation は 6 で、後者だけにコンテナの回転情報を入れます。GPS は緯度・経度とも 0、日時とメーカー名もテスト用です。

2 枚の権利表示は REUSE.toml の CC0-1.0 です。作成時には libheif 1.23.7 と ExifTool 13.66 を使用しました。再生成が必要な場合だけ、libheif の heif-enc、heif-info と ExifTool を用意し、`python3 script/generate_heif_test_fixtures.py 新規ディレクトリ` を実行します。通常のビルドには不要です。用いたエンコーダーの版や設定によりバイト列が変わる可能性があります。45mp-10bit.hif はこのスクリプトの生成対象外です。
