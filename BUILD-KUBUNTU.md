# Kubuntu 26.04でShirofinをビルドする

対象はKubuntu 26.04のamd64版です。標準のDolphinを残したまま起動できます。設定やサービスを分けるには、別のユーザーアカウントを使ってください。同じターミナルで順番に実行し、エラーが出たところで止めます。

## 1. 依存パッケージを用意する

最初のコマンドはUbuntu標準のAPT設定でソースパッケージを有効にします。すでに `deb-src` があれば省略してください。独自の設定の場合は、環境に合わせてソースパッケージを有効にしてから進めます。この手順ではシステムに開発用パッケージをインストールし、テスト用に英語と日本語のロケールを生成します。

```sh
sudo sed -i 's/^Types: deb$/Types: deb deb-src/' /etc/apt/sources.list.d/ubuntu.sources
sudo apt update
sudo apt build-dep dolphin
sudo apt install git cmake ninja-build gettext dpkg-dev g++ locales xvfb xauth dbus-x11 kf6-breeze-icon-theme qt6-svg-plugins kio-extras kio6
sudo locale-gen en_US.UTF-8 ja_JP.UTF-8
```

## 2. ソースを新しく取得してビルドする

ビルドスクリプトは `MHOME_KUBUNTU=ON` を指定します。KubuntuのKDEライブラリを使い、Mac版やWindows版と同じファイル名の自然順ソートを有効にします。メモリ消費を抑えるため、並列数は2にしています。

```sh
git clone https://github.com/masatomoota/Shirofin.git
cd Shirofin
work="$(mktemp -d)"
JOBS=2 ./m-home/kubuntu/build.sh "$work"
"$work/build/bin/dolphin" --version
```

## 3. ファイルの並び順と表示設定を確認する

最小構成のCロケールには自然順ソートに必要な照合規則がないため、英語と日本語の両方でテストします。それぞれで2件とも合格したことを確認します。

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

## 4. KDE Plasmaで起動する

リポジトリとその中のsrcフォルダーが左右に開きます。実行ファイル名は `dolphin` です。この起動コマンドはビルドした日本語訳をシステムの翻訳より優先します。今回のビルドと画面の確認にはUbuntu 26.04のKDEパッケージと仮想ディスプレイを使用しました。Plasmaセッション全体の動作は未確認です。

```sh
XDG_DATA_DIRS="$work/build/bin/share:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}" \
  "$work/build/bin/dolphin" --new-window --split "$PWD" "$PWD/src"
```

アプリを使う間はビルド先のフォルダーを残してください。スクリプトは `/usr/bin/dolphin` を上書きせず、既定のファイルマネージャーも変更しません。CIではUbuntu 26.04のコンテナに同じディストリビューションのKDEパッケージを入れ、仮想ディスプレイで動作を確認します。
