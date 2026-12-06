<p align="center">
  <img src="docs/assets/cassini-banner.png" alt="Cassini — a Windows browser with two engines, Blink and WebKit" width="100%">
</p>

<p align="center">
  <a href="../../releases/latest"><img alt="Download for Windows 10 and 11" src="https://img.shields.io/badge/download-Windows%2010%20%2F%2011-7446E2?style=for-the-badge"></a>
  <img alt="Version 0.1.1" src="https://img.shields.io/badge/version-0.1.1-2DD4BF?style=for-the-badge">
  <img alt="License: Apache 2.0" src="https://img.shields.io/badge/license-Apache%202.0-3B3486?style=for-the-badge">
</p>

**Cassini** is a web browser for Windows that runs on two engines: **Blink**,
the engine behind Chrome (through CEF), and **WebKit**, the engine behind
Safari. Every profile chooses its own engine, so you can keep everyday
browsing on Blink and open a profile on WebKit right next to it. Each engine
gets its own window icon and taskbar button.

Cassini continues **Orion for Windows**, which Kagi open-sourced in October
2026. It keeps Orion's native WinUI 3 interface and its shared core, and
builds on them.

<table>
  <tr>
    <td align="center" width="33%">
      <img src="docs/assets/icon-blink.png" width="88" alt=""><br>
      <b>Blink</b>
    </td>
    <td align="center" width="33%">
      <img src="docs/assets/icon-webkit.png" width="88" alt=""><br>
      <b>WebKit</b>
    </td>
    <td align="center" width="33%">
      <img src="docs/assets/icon-private.png" width="88" alt=""><br>
      <b>Private</b>
    </td>
  </tr>
  <tr>
    <td valign="top">Chromium's engine through CEF. The default for new
    profiles, with the widest site compatibility. 0 telemetry. </td>
    <td valign="top">Apple's engine, built for Windows. Plays YouTube and other
    streaming video in HD through Windows Media Foundation, and runs a first
    set of web extensions.</td>
    <td valign="top">A window that forgets. Cookies, cache and site data live
    in memory only, nothing goes to history, and all of it is gone when the
    window closes.</td>
  </tr>
</table>

## New in Cassini 0.1

- **HD video on WebKit.** Media Source Extensions and HLS now play through
  Windows Media Foundation, so YouTube plays in HD instead of stopping at
  360p. AV1, VP9 and HEVC are used only where the graphics card decodes
  them, so on older GPUs YouTube plays H.264 instead of decoding on the CPU,
  and frames are copied out without making the page wait. The engine change
  is [`ports/webkit-win/patches/0010-…`](ports/webkit-win/patches).
- **Private windows** on both engines: **☰ → Cassini → New Private Window**
  or **Ctrl+Shift+N**. Their downloads leave the Downloads list when the
  last private window closes; the files stay.
- **A cleaner toolbar.** The toolbar buttons sit next to the window controls,
  the tab-overview button is gone (**Ctrl+Shift+O** still opens it), and the
  address bar takes the freed space.
- **Google is the default search engine.** Kagi, Bing, DuckDuckGo and others
  are still in **Settings → Search**.
- **Its own name and icons.** Blink windows are violet, WebKit profiles get
  a turquoise taskbar button of their own, and private windows are night blue.

## Features

- **Tabs:** tab groups, a nested tab tree, pinned tabs, hover previews, tab
  overview, compact tabs, and undo for closed tabs.
- **Profiles:** as many as you like, each with its own data, engine, color and
  icon, plus profile snapshots.
- **Privacy:** built-in ad and tracker blocking on both engines (Brave's
  adblock-rust with EasyList-style filter lists and uBlock Origin scriptlets),
  tracking-prevention settings, per-site permissions and private windows.
- **Library:** history, bookmarks and a bookmarks bar, a reading list and a
  download manager.
- **Passwords:** a password manager with autofill, encrypted with Windows
  DPAPI, plus CSV import.
- **Web:** find in page, developer tools, the built-in PDF viewer, pop-up
  blocking and HTTP authentication.
- **Look:** light and dark themes that follow Windows, and a customizable
  toolbar.

The full feature status inherited from Orion, with Cassini's changes marked,
is in [docs/orion-for-windows.md](docs/orion-for-windows.md#browser-features).

## Install

1. Download `Cassini-Setup-0.1.1.exe` from
   [Releases](../../releases/latest).
2. Run it. It installs for your user account only and needs no administrator
   rights.
3. The installer is not code-signed yet, so Windows SmartScreen will say it
   protected your PC. Click **More info → Run anyway**.

Cassini needs 64-bit Windows 10 (version 1809 or later) or Windows 11. Your
profiles, history and settings are kept in `%LOCALAPPDATA%\com.kagi.orion`
(the folder name is inherited from Orion) and survive an uninstall.

## Build from source

First-time setup (Visual Studio, vcpkg, CEF, and a WebKit build that takes
about 3.5 hours once) is described under
[Development setup](docs/orion-for-windows.md#development-setup). Clone with
`--recursive` for the submodules, then:

```bat
ci\build_release.cmd
make_installer.bat
```

The first command builds `Cassini.exe` into
`Orion\bin\x64\Release\net10.0-windows10.0.26100.0\win-x64`. The second packs
it into `installer\Output\Cassini-Setup-<version>.exe` with
[Inno Setup](https://jrsoftware.org/isinfo.php).

## How it fits together

```mermaid
flowchart TB
    UI["<b>Cassini.exe</b><br/>C# · WinUI 3<br/>windows, tabs, settings"]
    CORE["<b>OrionBackend.dll</b><br/>C++ facade + the shared Orion core<br/>profiles · history · bookmarks · passwords · ad blocking"]
    BLINK["<b>engines/blink</b><br/>CEF (Chromium / Blink)"]
    WEBKIT["<b>engines/webkit</b><br/>WebKit + Media Foundation video"]
    UI -- "P/Invoke" --> CORE
    CORE -- "one engine per profile process" --> BLINK
    CORE -- "one engine per profile process" --> WEBKIT
```

Every profile runs in its own process with exactly one engine loaded. The
interface talks only to `OrionBackend.dll`, which loads the profile's engine
plugin at startup. Inside the code the Orion names stay as they are
(namespaces, `OrionBackend.dll`, the data folder), so changes from upstream
remain easy to bring over.

## Next up

- WebKit video at 60 fps without a CPU copy of every frame
- iCloud Passwords and other extensions on the Blink engine
- A Slovak translation of the interface
- A per-site switch for the ad blocker

## Pre testerov

Stiahni `Cassini-Setup-0.1.1.exe` z [Releases](../../releases/latest) a
spusti ho. Inštalácia nepotrebuje administrátorské práva. Windows upozorní, že
aplikáciu nepozná, lebo inštalátor zatiaľ nie je podpísaný: klikni na
**Ďalšie informácie → Spustiť aj tak**. Súkromné okno otvoríš klávesmi
**Ctrl+Shift+N**. Ak niečo nefunguje, napíš, čo si robil a na akej stránke.

## Credits and license

Cassini is based on [Orion for Windows](https://blog.kagi.com/update-orion-linux-windows)
by Kagi, released under the [Apache License 2.0](LICENSE). Cassini is an
independent community project and is not affiliated with or endorsed by Kagi.
Cassini's own changes use the same license. Bundled third-party components,
including Chromium/CEF and WebKit, keep their own licenses.
