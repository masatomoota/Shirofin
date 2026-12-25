<p align="center">
  <img src="docs/images/shirofin.svg" width="100%" alt="Shirofin">
</p>

<p align="center"><strong>English</strong> · <a href="README.ja.md">日本語</a></p>

## Finder tag colors on Mac, Windows and Kubuntu

Tag **01 Brief** red and **05 Mixes** blue in Finder. In **Shirofin’s Details view**, the same colors highlight the entire row for each tagged file or folder on all three desktops.

<table>
  <tr><th width="33%">macOS</th><th width="33%">Windows</th><th width="33%">Kubuntu</th></tr>
  <tr>
    <td valign="top"><a href="docs/images/shirofin-tags-macos.png"><img src="docs/images/shirofin-tags-macos.png" width="100%" alt="Shirofin on macOS showing eight folders in order, red, orange, yellow, green, blue, purple, gray and untagged"></a></td>
    <td valign="top"><a href="docs/images/shirofin-tags-windows.png"><img src="docs/images/shirofin-tags-windows.png" width="100%" alt="Shirofin on Windows showing eight folders in order, red, orange, yellow, green, blue, purple, gray and untagged"></a></td>
    <td valign="top"><a href="docs/images/shirofin-tags-kubuntu.png"><img src="docs/images/shirofin-tags-kubuntu.png" width="100%" alt="Shirofin on Kubuntu showing eight folders in order, red, orange, yellow, green, blue, purple, gray and untagged"></a></td>
  </tr>
</table>

Click any screenshot to enlarge it. We copied the tag metadata from the Mac to identically named sample folders on Windows and Kubuntu. Each screenshot shows seven colors and one untagged folder, **08 Notes**.

### When do colors appear?

For SMB shares and Dropbox, the device needs access to the Finder tag metadata. Shirofin reads existing tags without changing or syncing them. On Windows, even a Dropbox folder with online-only files can show its color if the folder’s own tags are available locally.

## One familiar file manager for Kubuntu, Windows and macOS

Shirofin brings KDE Dolphin’s split view, tabs and folder navigation to all three desktops.

<table>
  <tr><th width="33%">Kubuntu</th><th width="33%">Windows</th><th width="33%">macOS</th></tr>
  <tr>
    <td><a href="docs/images/shirofin-kubuntu.png"><img src="docs/images/shirofin-kubuntu.png" width="100%" alt="Shirofin showing two folders side by side on Kubuntu"></a></td>
    <td><a href="docs/images/shirofin-windows.png"><img src="docs/images/shirofin-windows.png" width="100%" alt="Shirofin showing two folders side by side on Windows"></a></td>
    <td><a href="docs/images/shirofin-en.png"><img src="docs/images/shirofin-en.png" width="100%" alt="Shirofin showing two folders side by side on macOS"></a></td>
  </tr>
  <tr>
    <td align="center"><a href="BUILD-KUBUNTU.en.md">Build on Kubuntu</a></td>
    <td align="center"><a href="BUILD-WINDOWS.en.md">Build on Windows</a></td>
    <td align="center"><a href="BUILD-MAC.en.md">Build on macOS</a></td>
  </tr>
</table>

Click to enlarge. All three are running builds with sample files. The Kubuntu build ran on a virtual display with Ubuntu 26.04’s KDE packages. The Windows build used a capture helper to arrange and save the live window.

### Work with two folders side by side

Press <kbd>F3</kbd> to split the window. Set the left pane to Details for your project folders and the right pane to Icons for the postcards. As you browse pictures on the right, the destination folders stay in view on the left. Each pane remembers its own location and view.

### Build from source

This project publishes source and build instructions only. There are no binary downloads or automatic updates. Shirofin can share preferences with an existing Dolphin installation, so try it in a separate user account first.

- **[Kubuntu 26.04](BUILD-KUBUNTU.en.md)** — Run directly from the build directory in KDE Plasma and keep the system Dolphin installed.
- **[Windows](BUILD-WINDOWS.en.md)** — Build in MSYS2 UCRT64. Right-click a local file to open the Windows Explorer context menu. The image previews shown above use additional KIO plugins outside the Windows build steps.
- **[macOS 15 or later](BUILD-MAC.en.md)** — Build natively on Apple Silicon or Intel. See Finder tag colors across each row in Details and press Space for Quick Look on local files.

Themes, icons and available previews vary by operating system and installed plugins.

### About the project

Shirofin is an independent fork of [KDE Dolphin](https://apps.kde.org/dolphin/) 26.12.0. The name combines **shiro** (白, Japanese for “white”) and **fin**, a nod to the white dolphin. The sample project uses original postcard illustrations.

The Dolphin developers and KDE contributors created the file manager and its interface. KDE does not publish or endorse this fork. See the [upstream changes](FORK-CHANGES.txt) and [attribution notes](m-home/macos/NOTICE.txt).

Dolphin is licensed under [GPL-2.0-or-later](COPYING). See the [documentation license](COPYING.DOC), [file-specific notices](REUSE.toml), individual SPDX headers and [license texts](LICENSES/) for the terms that apply to each file.
