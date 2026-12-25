<p align="center">
  <img src="docs/images/shirofin.svg" width="100%" alt="Shirofin（シロフィン）">
</p>

<p align="center"><a href="README.md">English</a> · <strong>日本語</strong></p>

## Macで付けたタグの色を、WindowsでもKubuntuでも

Finderで「01 Brief」に赤、「05 Mixes」に青のタグを付けると、**Shirofin（シロフィン）の詳細表示**では、3つのOSで行全体に同じ色が付きます。ファイルもフォルダーも、色を目印に探せます。

<table>
  <tr><th width="33%">macOS</th><th width="33%">Windows</th><th width="33%">Kubuntu</th></tr>
  <tr>
    <td valign="top"><a href="docs/images/shirofin-tags-macos.png"><img src="docs/images/shirofin-tags-macos.png" width="100%" alt="macOS版Shirofinの詳細表示。上から赤、オレンジ、黄、緑、青、紫、グレー、タグなしの8フォルダー"></a></td>
    <td valign="top"><a href="docs/images/shirofin-tags-windows.png"><img src="docs/images/shirofin-tags-windows.png" width="100%" alt="Windows版Shirofinの詳細表示。上から赤、オレンジ、黄、緑、青、紫、グレー、タグなしの8フォルダー"></a></td>
    <td valign="top"><a href="docs/images/shirofin-tags-kubuntu.png"><img src="docs/images/shirofin-tags-kubuntu.png" width="100%" alt="Kubuntu版Shirofinの詳細表示。上から赤、オレンジ、黄、緑、青、紫、グレー、タグなしの8フォルダー"></a></td>
  </tr>
</table>

画像をクリックすると拡大できます。Macで用意した7色のタグ情報をWindowsとKubuntuの同名フォルダーにコピーし、それぞれの実画面を撮影しました。最後の「08 Notes」はタグなしです。

### 色が表示される条件

SMB共有やDropboxでは、端末からFinderのタグ情報を読み取れる項目に色が付きます。Shirofinはタグの書き込みや同期を行いません。WindowsのDropboxでは、中のファイルがオンラインのみでも、フォルダー自体のタグ情報が端末に残っていれば、その色を表示できます。

## 3つのOSで、使い慣れた分割表示を

ShirofinはKDE Dolphinをベースにしたファイルマネージャーです。OSを行き来しても、左右の分割表示、タブ、フォルダーの移動をほぼ同じ画面と操作で使えます。

<table>
  <tr><th width="33%">Kubuntu</th><th width="33%">Windows</th><th width="33%">macOS</th></tr>
  <tr>
    <td><a href="docs/images/shirofin-kubuntu.png"><img src="docs/images/shirofin-kubuntu.png" width="100%" alt="Kubuntuで左右にフォルダーを並べたShirofinの画面"></a></td>
    <td><a href="docs/images/shirofin-windows.png"><img src="docs/images/shirofin-windows.png" width="100%" alt="Windowsで左右にフォルダーを並べたShirofinの画面"></a></td>
    <td><a href="docs/images/shirofin-ja.png"><img src="docs/images/shirofin-ja.png" width="100%" alt="macOSで左右にフォルダーを並べたShirofinの画面"></a></td>
  </tr>
  <tr>
    <td align="center"><a href="BUILD-KUBUNTU.md">Kubuntuでビルド</a></td>
    <td align="center"><a href="BUILD-WINDOWS.md">Windowsでビルド</a></td>
    <td align="center"><a href="BUILD-MAC.md">macOSでビルド</a></td>
  </tr>
</table>

クリックすると拡大できます。いずれもサンプルを開いた実画面です。Kubuntu向けはUbuntu 26.04のKDEパッケージと仮想ディスプレイで撮影しました。Windowsでは撮影用の補助コードでウィンドウを整えて保存しました。

### 2つのフォルダーを並べて作業する

<kbd>F3</kbd> で画面を分割します。左でプロジェクトのフォルダーを詳細表示にし、右で絵はがきの画像をアイコン表示にしてみてください。右で画像を探している間も、左には整理先の一覧が残ります。左右で場所や表示方法を別々に選べます。

### ソースからビルドする

公開しているのはソースコードとビルド手順です。ビルド済みアプリの配布や自動更新はありません。既存のDolphinと設定を共有する場合があるため、初回の起動には別のユーザーアカウントをおすすめします。

- **[Kubuntu 26.04](BUILD-KUBUNTU.md)**　KDE Plasmaで利用できます。システムのDolphinを置き換えずに、ビルド先から起動できます。
- **[Windows](BUILD-WINDOWS.md)**　MSYS2のUCRT64環境を使います。エクスプローラーの右クリックメニューに対応しています。上の画像では、ビルド手順に含まれない追加のKIOプラグインで画像をプレビューしています。
- **[macOS 15以降](BUILD-MAC.md)**　Apple SiliconとIntelの各Macでビルドします。詳細表示ではFinderタグの色が行全体に付きます。ローカルファイルを選び、スペースキーでクイックルックを開けます。

テーマやアイコン、プレビューできる形式はOSとインストール済みのプラグインによって異なります。

### プロジェクトについて

Shirofinは [KDE Dolphin](https://apps.kde.org/dolphin/) 26.12.0をベースにした独立したフォークです。白いイルカをイメージし、日本語の「白（しろ）」と、英語でひれを意味する「fin」を組み合わせました。画面は、サンプルのファイルと描き下ろしの絵はがきを使って実際のアプリを撮影したものです。

ファイルマネージャーと画面のもとになったのは、Dolphinの開発者とKDEの貢献者の皆さんの仕事です。KDEによる公式配布や推奨を受けたものではありません。[変更したファイルの一覧](FORK-CHANGES.txt)と[クレジット](m-home/macos/NOTICE.txt)をご覧ください。

Dolphinのライセンスは [GPL-2.0-or-later](COPYING) です。[文書のライセンス](COPYING.DOC)、[ファイルごとの権利表記](REUSE.toml)、各ファイルのSPDXヘッダー、[ライセンス本文](LICENSES/)もご確認ください。
