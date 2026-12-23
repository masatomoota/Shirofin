<p align="center">
  <img src="docs/images/shirofin.svg" width="100%" alt="Shirofin（シロフィン） — Mac用ファイルマネージャー">
</p>

<p align="center">
  <a href="README.md">English</a> · <strong>日本語</strong> &nbsp; / &nbsp;
  <a href="BUILD-MAC.md">Macでビルド</a> · <a href="FORK-CHANGES.txt">Dolphinからの変更点</a> · <a href="m-home/macos/NOTICE.txt">クレジット</a>
</p>

**Shirofin（シロフィン）は、2つのフォルダーを左右に並べて使えるMac用ファイルマネージャーです。** 左には制作中のフォルダーを一覧で、右には絵はがきをサムネイルで。左右それぞれで、開く場所と表示方法を選べます。

![Macで動作するShirofin。左にはFinderタグで色分けした「海辺の図鑑」の一覧、右には16枚の絵はがきのプレビュー](docs/images/shirofin-ja.png)

### こんな使い方ができます

- **整理しながら中身を確認する**　<kbd>F3</kbd> で画面を分割し、片方を詳細表示、もう片方をアイコン表示に。Mac上のファイルを選んで <kbd>スペース</kbd> を押すと、クイックルックで中身を確認できます。
- **Finderの色を目印にする**　詳細表示では、ファイルやフォルダーに付けたタグの色が行全体に付きます。Finderのタグは書き換えません。
- **NASとMacのフォルダーを並べる**　Finderで接続したSMB共有を、Mac上のフォルダーと並べて開けます。共有先の表示設定はMac側に保存します。
- **動画をサムネイルで探す**　AppleのAVFoundationで読み込めるMP4やMOVに対応しています。MKVとWebMは対象外です。

### 自分のMacでビルドする

**[日本語のビルド手順](BUILD-MAC.md) &nbsp; · &nbsp; [English build guide](BUILD-MAC.en.md)**

このリポジトリには、macOS 15以降向けのソースコードとビルド手順を収録しています。Apple SiliconとIntelで環境を分け、それぞれのMacでビルドします。XcodeまたはCommand Line Tools、Homebrew、KDE Craftを使います。手順では依存ライブラリの版を指定し、最後にアプリの起動まで確認します。

完成するのはローカル署名の `Shirofin.app` です。ビルド済みアプリの配布と自動更新は行っていません。Craftがサービスを登録したり、既存のDolphinと設定を共有したりする場合があるため、初回のビルドと起動には別のmacOSユーザーをおすすめします。

### プロジェクトについて

Shirofinは [KDE Dolphin](https://apps.kde.org/dolphin/) 26.12.0をベースにした独立したフォークです。白いイルカをイメージし、日本語の「白（しろ）」と、英語でひれを意味する「fin」を組み合わせました。画面は、サンプルのファイルと描き下ろしの絵はがきを使って実際のアプリを撮影したものです。

ファイルマネージャーと画面のもとになったのは、Dolphinの開発者とKDEの貢献者の皆さんの仕事です。KDEによる公式配布や推奨を受けたものではありません。[変更したファイルの一覧](FORK-CHANGES.txt)と[クレジット](m-home/macos/NOTICE.txt)をご覧ください。

Dolphinのライセンスは [GPL-2.0-or-later](COPYING) です。[文書のライセンス](COPYING.DOC)、[ファイルごとの権利表記](REUSE.toml)、各ファイルのSPDXヘッダー、[ライセンス本文](LICENSES/)もご確認ください。
