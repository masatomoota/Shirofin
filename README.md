<p align="center">
  <img src="docs/images/shirofin.svg" width="100%" alt="Shirofin — File manager for macOS">
</p>

<p align="center">
  <strong>English</strong> · <a href="README.ja.md">日本語</a> &nbsp; / &nbsp;
  <a href="BUILD-MAC.en.md">Build on macOS</a> · <a href="FORK-CHANGES.txt">Changes from Dolphin</a> · <a href="m-home/macos/NOTICE.txt">Credits</a>
</p>

**Shirofin puts two folders side by side on your Mac.** Keep a list of project folders open on the left while you browse image previews on the right. Each pane has its own location and view.

![Shirofin on macOS with Finder tag colors in the Coastal Atlas list and 16 illustrated postcards in the other pane](docs/images/shirofin-en.png)

### Try it with your files

- **Organize a project.** Open Split View with <kbd>F3</kbd>. Use Details in one pane and Icons in the other. Select a local file and press <kbd>Space</kbd> for Quick Look.
- **Follow your Finder tags.** In Details, Shirofin uses a file or folder’s existing tag color across the row. Reading the color leaves your tags intact.
- **Browse a network share.** Mount an SMB share in Finder, then open it alongside a local folder. Shirofin keeps view settings for the share on your Mac.
- **Preview media.** Video thumbnails use Apple’s AVFoundation. The previewer supports compatible MP4 and MOV files. MKV and WebM are outside its scope.

### Build for your Mac

**[English build guide](BUILD-MAC.en.md) &nbsp; · &nbsp; [日本語のビルド手順](BUILD-MAC.md)**

This repository contains source and build instructions for macOS 15 or later. Build for Apple Silicon or Intel in separate native environments. You’ll need Xcode or Command Line Tools, Homebrew and KDE Craft. The guide pins the dependencies and checks the finished app.

The result is a locally signed `Shirofin.app`. There is no binary download or auto-updater here. Use a separate macOS account for your first build and launch. Craft may register services, and Shirofin can share preferences with an existing Dolphin installation.

### About the project

Shirofin is an independent fork of [KDE Dolphin](https://apps.kde.org/dolphin/) 26.12.0. The name combines **shiro** (白, Japanese for “white”) and **fin**, a nod to the white dolphin. The screenshot shows a running build with sample files and original illustrations.

The Dolphin developers and KDE contributors created the file manager and its interface. KDE does not publish or endorse this fork. See the [upstream changes](FORK-CHANGES.txt) and [attribution notes](m-home/macos/NOTICE.txt).

Dolphin is licensed under [GPL-2.0-or-later](COPYING). See the [documentation license](COPYING.DOC), [file-specific notices](REUSE.toml), individual SPDX headers and [license texts](LICENSES/) for the terms that apply to each file.
