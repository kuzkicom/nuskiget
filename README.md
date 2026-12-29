<div align="center">

<img src="assets/icons/nuskiget_icon.png" alt="NuskiGet" width="96" height="96">

# NuskiGet

**Native C++20 Multi-Jet Download Workbench, Site Explorer & Scriptable Transfer Engine**

Built on [Nuski](https://github.com/kuzkicom/nuski) with **zero third-party networking, TLS, database, or UI libraries** — combining segmented multi-connection acceleration, crash-safe CRC32C `.ngm` sidecar recovery, live protocol inspection, MV3 browser handoff, and headless JSON automation in one fast native binary.

[![Release](https://img.shields.io/github/v/release/kuzkicom/nuskiget?style=flat-square&label=Release&color=2563eb)](https://github.com/kuzkicom/nuskiget/releases/latest)
[![Total Downloads](https://img.shields.io/github/downloads/kuzkicom/nuskiget/total?style=flat-square&label=Downloads&color=0f766e)](https://github.com/kuzkicom/nuskiget/releases)
[![C++20 + Nuski](https://img.shields.io/badge/Built_with-C%2B%2B20_%2B_Nuski-1d4ed8?style=flat-square)](https://github.com/kuzkicom/nuski)
[![0 3rd-Party Net/TLS Libs](https://img.shields.io/badge/Net%2FTLS_Libs-0_3rd--Party-059669?style=flat-square)](#architecture--security-by-design)
[![Platforms](https://img.shields.io/badge/Platform-Linux_%C2%B7_Windows_%C2%B7_macOS-334155?style=flat-square)](#download--install)
[![License](https://img.shields.io/badge/License-GPL--3.0_%7C_Commercial-7c3aed?style=flat-square)](LICENSING.md)

**[Download](#download--install)** · **[Screenshots](#desktop-screenshots-showcase)** · **[Why NuskiGet](#why-nuskiget)** · **[Themes](#themes-auto-dark-mode--appearance)** · **[Browser Bridge](#browser-integration)** · **[CLI](#scriptable-cli--automation)** · **[Architecture](#architecture--security-by-design)** · **[Build](#build-test--regenerate-screenshots)**

<br>

<a href="docs/screenshots/hero-workbench-dark.png">
  <img src="docs/screenshots/hero-workbench-dark.png" alt="NuskiGet Midnight Workbench — multi-jet transfers, real-time speed graph, and segmented Jet Block Map" width="100%">
</a>

<sub><b>Midnight Workbench</b> — live throughput graph, segmented <b>Jet Block Map</b> (free · active · stopping · sealed), category tree, and status-bar bandwidth &amp; split controls. <i>(Screenshots depict simulated sample transfers.)</i></sub>

</div>

---

## Why NuskiGet?

Modern download managers usually force an uncomfortable trade-off: heavy JVM or Electron runtimes carrying hundreds of megabytes of dependencies, command-line daemons bolted onto third-party web frontends, or bare-bones browser download bars that lose multi-gigabyte progress when a connection drops.

**NuskiGet** is engineered from scratch in standard **C++20** atop the GPU-accelerated [Nuski](https://github.com/kuzkicom/nuski) UI framework. It pairs an ergonomic desktop workbench with OS-native TLS, deterministic crash recovery, and an isolated JSON CLI — without bundling a single third-party networking or cryptography library.

| Capability | What NuskiGet Delivers |
| :--- | :--- |
| **Multi-Jet Transfers** | Up to **10 concurrent byte-range jets** and **256 fragments** per job (`HTTP/1.1`, `HTTPS`, `FTP`, explicit `FTPS` on port 21) with dynamic range splitting, mirror latency testing & failover, and a live segmented **Jet Block Map**. |
| **Crash-Safe `.ngm` Resume & Rollback** | Dual-slot 8 KiB (`NGM1`) `.ngm` sidecars protected by **CRC32C** checksums, monotonic sequences, `ETag` / `Last-Modified` identity checks, **4 KiB boundary rollback**, `.jc!` staging, and journaled finalization. |
| **Site Explorer & Folder Preview** | Built-in `HTTPS` directory index and `FTP`/`FTPS` tree browser (`Ctrl+E` / `Cmd+E`) with site favorites, Unix permissions, protocol log, and recursive **Folder Preview** (bounded to origin/subtree, up to 10,000 entries or 32 levels). |
| **HTML Link Grabber & Filters** | Paste raw HTML or link lists, filter by host and file extension, apply naming filters, highlight selections, detect existing queue entries, and optionally probe remote file sizes (up to 512 links per check). |
| **Batch Wildcard & Collections** | Expand numeric or alphabetic wildcard patterns such as `sentinel-tile-(*).tar.zst` (`01..16`) (`Ctrl+B` / `Cmd+B`) with instant URL preview directly into named **Collections** for grouped queue control. |
| **Download Library & SHA-256** | Streaming SHA-256 verification against expected 64-hex digests, plus **Download Library** auditing for missing local files, duplicate verified hashes, failed jobs, moved-file relocation, and non-destructive update checks. |
| **Weekly Scheduler & Bandwidth Modes** | Token-bucket global (`Unlimited` / `Manual` / `Automatic`) and per-job KiB/s caps, priority tiers, per-host connection rules, and a 7-day **Weekly Scheduler** with start/stop windows and scheduled speed caps. |
| **Appearance & Auto Dark Mode** | Live OS dark/light tracking (`Auto`), **8 curated themes** (`Midnight`, `Graphite`, `Nord`, `Solarized Dark`, `Daylight`, `Paper`, `Sage`, `Amber`) + **Native OS palette**, 8 accents, 6 interface styles, 7 button styles, 3 densities, tear-off panels, and a floating **Drop Zone**. |
| **MV3 Browser Bridge** | Manifest V3 **NuskiGet Download Bridge** for Chrome, Chromium, Edge, Brave, and Firefox via `com.nuskiget.host` (`nuskiget-nmhost`) with context-menu capture, opt-in download interception, and opt-in memory-only cookie handoff. |
| **Standalone JSON CLI** | Enqueue into a running desktop session (`--add-url`) or run standalone headless batch transfers (`--download`) emitting structured per-job JSON lines with deterministic exit codes (`0` / `1` / `2`). |

---

## Desktop Screenshots Showcase

Click any screenshot to inspect it at full native resolution. Every frame is rendered directly from `nuskiget` with theme-matched window chrome.

<table>
  <tr>
    <td width="50%" valign="top">
      <a href="docs/screenshots/site-explorer.png">
        <img src="docs/screenshots/site-explorer.png" alt="NuskiGet Site Explorer" width="100%">
      </a>
      <p align="center"><b>Site Explorer</b> — Browse remote HTTP/FTP directory trees, permissions &amp; TLS 1.3 session logs</p>
    </td>
    <td width="50%" valign="top">
      <a href="docs/screenshots/link-grabber.png">
        <img src="docs/screenshots/link-grabber.png" alt="NuskiGet HTML Link Grabber" width="100%">
      </a>
      <p align="center"><b>HTML Link Grabber</b> — Extract links from pasted HTML, filter by host/extension &amp; probe sizes</p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <a href="docs/screenshots/batch-wildcard.png">
        <img src="docs/screenshots/batch-wildcard.png" alt="NuskiGet Batch Wildcard Download" width="100%">
      </a>
      <p align="center"><b>Batch Wildcard Download</b> — Expand <code>(*)</code> numeric or alphabetic ranges live into a Collection</p>
    </td>
    <td width="50%" valign="top">
      <a href="docs/screenshots/workbench-compact-log.png">
        <img src="docs/screenshots/workbench-compact-log.png" alt="NuskiGet Compact Chrome and Live Protocol Log" width="100%">
      </a>
      <p align="center"><b>Classic Compact Chrome &amp; Live Log</b> — Color-coded <code>[STATE]</code> / <code>[CMD]</code> / <code>[SRV]</code> / <code>[ERR]</code> per-jet events</p>
    </td>
  </tr>
</table>

### Themes, Auto Dark Mode & Appearance

NuskiGet follows your desktop polarity automatically or locks to Light/Dark mode across **8 built-in palettes** plus a **Native OS palette** option, enforcing WCAG contrast floors across every accent, button preset, and UI density.

<p align="center">
  <a href="docs/screenshots/themes-showcase.png">
    <img src="docs/screenshots/themes-showcase.png" alt="NuskiGet Theme Showcase — Midnight, Nord, Daylight, and Paper" width="100%">
  </a>
</p>

<table>
  <tr>
    <td width="50%" valign="top">
      <a href="docs/screenshots/options-appearance.png">
        <img src="docs/screenshots/options-appearance.png" alt="NuskiGet Options Appearance Tab" width="100%">
      </a>
      <p align="center"><b>10-Tab Fixed-Height Options</b> — Live preview across themes, 8 accents, 6 interface &amp; 7 button styles</p>
    </td>
    <td width="50%" valign="top">
      <a href="docs/screenshots/workbench-light.png">
        <img src="docs/screenshots/workbench-light.png" alt="NuskiGet Daylight Light Workbench" width="100%">
      </a>
      <p align="center"><b>Daylight Light Workbench</b> — Crisp high-contrast light palette for bright studio &amp; office displays</p>
    </td>
  </tr>
</table>

<div align="center">
  <a href="docs/screenshots/drop-zone.png">
    <img src="docs/screenshots/drop-zone.png" alt="NuskiGet Floating Drop Zone Widgets in Midnight and Daylight" width="520">
  </a>
  <p><b>Floating Drop Zone</b> — Always-on-top sparkline &amp; progress widget accepting dragged URLs, HTML selections, and <code>.lst</code> / <code>.html</code> files.</p>
</div>

<details>
  <summary><strong>More screenshots · Individual themes &amp; fixed-height settings</strong></summary>
  <br>
  <table>
    <tr>
      <td width="50%" valign="top">
        <a href="docs/screenshots/theme-nord.png">
          <img src="docs/screenshots/theme-nord.png" alt="NuskiGet Nord Theme with Sculpted Chrome and Pill Buttons" width="100%">
        </a>
        <p align="center"><b>Nord + Teal + Sculpted + Pill Buttons</b> — Detailed Info tab with verified SHA-256 digest</p>
      </td>
      <td width="50%" valign="top">
        <a href="docs/screenshots/theme-paper.png">
          <img src="docs/screenshots/theme-paper.png" alt="NuskiGet Warm Paper Theme with Mirrors Tab" width="100%">
        </a>
        <p align="center"><b>Paper + Amber + Soft Buttons</b> — Mirrors tab with probed latencies &amp; failover status</p>
      </td>
    </tr>
    <tr>
      <td width="50%" valign="top">
        <a href="docs/screenshots/theme-solarized.png">
          <img src="docs/screenshots/theme-solarized.png" alt="NuskiGet Solarized Dark Theme with Modern Flat Buttons" width="100%">
        </a>
        <p align="center"><b>Solarized Dark + Modern Flat</b> — Low-glare terminal-inspired palette with flat controls</p>
      </td>
      <td width="50%" valign="top">
        <a href="docs/screenshots/options-general.png">
          <img src="docs/screenshots/options-general.png" alt="NuskiGet Options General Tab" width="100%">
        </a>
        <p align="center"><b>Options · General Tab</b> — Identical pixel frame across all 10 tabs with zero layout bounce</p>
      </td>
    </tr>
  </table>
</details>

---

## How NuskiGet Compares

| Dimension | **NuskiGet 1.0** | **JDownloader 2** | **aria2 + WebUI** | **Browser Built-in** |
| :--- | :--- | :--- | :--- | :--- |
| **Runtime & Memory Footprint** | **Native C++20 + Nuski** (single fast binary, minimal RAM) | Java / Swing JVM runtime (high RAM & startup cost) | Lightweight C++ daemon + separate browser/Electron UI | Bundled inside browser process |
| **3rd-Party Net / TLS Libraries** | **Zero bundled** (OS-native Schannel, Network.framework, system `dlopen` OpenSSL) | Java TLS + bundled JAR ecosystem | Links OpenSSL / GnuTLS / c-ares / libxml2 | Browser network stack (BoringSSL / NSS) |
| **Multi-Jet Splitting & Block Map** | **Up to 10 jets / 256 fragments** + live visual **Jet Block Map** | Multi-chunk connections; no per-block extent map | Up to 16 connections per server; CLI/RPC status only | Single stream per download |
| **Crash-Safe Sidecar & Rollback** | **Dual-slot CRC32C `.ngm` sidecar** + **4 KiB rollback** + finalize journal | Periodic config serialization | `.aria2` control file (no dual-slot CRC32C + rollback) | Fragile; expired sessions often restart from 0% |
| **Site Explorer & Link Grabber** | **Integrated HTTP/FTP Site Explorer**, Folder Preview & HTML Link Grabber | Deep link decrypter plugins; no FTP/HTTP tree explorer | None built into core daemon | None |
| **Unified GUI + Scriptable CLI** | **Same binary**: full desktop workbench + `--download` JSONL CLI | Desktop/headless Java + MyJDownloader cloud | Strong RPC/CLI; no official native desktop GUI | GUI shelf only |
| **Auto Dark Mode & Theming** | **Live OS dark/light sync**, 8 themes + Native OS palette, 8 accents, 7 button styles | Legacy Swing Look & Feel themes | Depends entirely on 3rd-party frontend | Follows browser chrome only |
| **Cross-Browser MV3 Bridge** | **Local Native Messaging (`com.nuskiget.host`)** for Chromium & Firefox; opt-in cookies | Cloud relay or local extension + companion | Requires community 3rd-party RPC extensions | Native (no external handoff) |
| **Security Hardening** | **OS credential vaults**, MOTW/quarantine, **BatBadBut-hardened** scanner, redacted logs | Encrypted local config files; plugin scripts | Plaintext RPC secrets/config unless wrapped externally | OS MOTW / Safe Browsing; no custom scanner rules |
| **License** | **`GPL-3.0-only` or Commercial** (100% auditable source, zero adware) | Core open/mixed with proprietary update & ad-bundle history | `GPL-2.0-or-later` | Browser license (MPL / BSD / proprietary) |

---

## Download & Install

Grab the latest prebuilt release from **[GitHub Releases](https://github.com/kuzkicom/nuskiget/releases/latest)** and verify your download against `SHA256SUMS`. Always keep `nuskiget`, `assets/`, and `nuskiget-nmhost` together in the same directory.

| Platform | Architecture | Packages & Installers | Notes |
| :--- | :--- | :--- | :--- |
| **Linux** | `x86_64`, `arm64` | `.deb` · `.rpm` · `.pkg.tar.zst` · `.AppImage` · `.tar.gz` (`install.sh`) | Targets modern glibc Linux (e.g. Ubuntu 24.04+, `glibc >= 2.38`); loads system `libssl.so.3`, Wayland/X11, and Vulkan at runtime. For browser registration, prefer `.deb`/`.rpm`/`.pkg.tar.zst` or a fixed tarball directory over `.AppImage` temporary mounts. |
| **Windows** | `x86_64`, `arm64` | `-setup.exe` (NSIS per-user installer) · `.zip` (`Install.ps1`) | Setup installs to `%LOCALAPPDATA%\Programs\NuskiGet` with Start Menu & Windows Uninstall entries and preserves `NuskiGetData` on uninstall. Binaries are unsigned. |
| **macOS** | `universal` (Apple Silicon & Intel) | `NuskiGet-1.0.0-macos-universal.dmg` | Universal2 `arm64` + `x86_64` bundle (`NuskiGet.app`). Drag to `/Applications`. Uses an ad-hoc code signature without Apple notarization. |

### Verify Checksums

```sh
# Linux / macOS
sha256sum --check --ignore-missing SHA256SUMS
# or on macOS without GNU coreutils:
shasum -a 256 -c SHA256SUMS 2>/dev/null | grep OK
```

```powershell
# Windows PowerShell
Get-FileHash .\NuskiGet-1.0.0-windows-x86_64-setup.exe -Algorithm SHA256
```

### Portable Mode, Isolated Profiles & Upgrades

- **Portable mode (`--portable`)**: Stores the catalog, logs, and layout inside a sibling `NuskiGetData` folder next to the executable (choose a user-writable directory; download destinations and OS credential vault entries remain separate).
- **Custom profile (`--data-dir` & `--endpoint`)**: Run completely independent desktop instances with `nuskiget --data-dir /path/to/profile --endpoint /path/to/ipc.sock`.
- **Upgrading safely**: Exit NuskiGet completely before upgrading and export a `.ngdb` catalog backup via **File → Import and backup** first.

---

## Browser Integration

NuskiGet ships a zero-telemetry **Manifest V3** WebExtension (**NuskiGet Download Bridge**) paired with the local native messaging binary `nuskiget-nmhost` (`com.nuskiget.host`). When closed, the native host automatically launches the desktop application on demand.

1. **Register the Native Host**: Launch the installed desktop app (using your default profile) and open **Tools → Browser integration** to register **Chrome**, **Chromium**, **Edge**, **Brave**, or **Firefox** with one click.
2. **Load the Extension**:
   - **Chrome / Chromium / Edge / Brave**: Open `chrome://extensions` (or `edge://extensions` / `brave://extensions`), enable **Developer mode**, click **Load unpacked**, and select the installed `extensions/chromium` directory (or extract `NuskiGet-1.0.0-chromium.zip`).
   - **Firefox**: Open `about:debugging`, choose **This Firefox → Load Temporary Add-on…**, and select `extensions/firefox/manifest.json` (or extract `NuskiGet-1.0.0-firefox.zip`; temporary add-ons last until Firefox exits).
   - *macOS path note*: Inside `NuskiGet.app`, the unpacked folders reside under `NuskiGet.app/Contents/Resources/extensions/`.
3. **Configure Handoff & Privacy**:
   - Enable browser capture under **Tools → Options → Monitor** and right-click any link or selection to send it to NuskiGet.
   - **Automatic download interception** in the extension popup is **opt-in**: eligible browser downloads pause briefly during desktop handoff and automatically resume in the browser if you cancel, time out, or close the prompt.
   - **Session cookie forwarding** is **separately opt-in**: forwarded cookies are held strictly in volatile memory for that transfer and are never persisted to `.ngdb` or disk logs.
   - Unregister the native host in **Tools → Browser integration** before moving or uninstalling the desktop app.

---

## Scriptable CLI & Automation

The `nuskiget` executable serves both as the desktop workbench client and as an independent headless transfer tool:

```sh
# Forward a URL (or --import-list) to a running desktop session, or launch it if closed
nuskiget --add-url https://example.org/releases/sdk-2026.tar.zst --save-dir ./downloads

# Run a standalone headless multi-jet download with speed cap & SHA-256 verification
nuskiget --download https://example.org/releases/sdk-2026.tar.zst \
  --save-dir ./downloads \
  --connections 6 \
  --limit-kib 4096 \
  --output-name sdk-2026.tar.zst \
  --sha256 4f9c2e8a71b05d6c3e9a1f4b8c2d7e5a0b3c6d9e1f2a4b6c8d0e2f4a6b8c0d1e

# Batch-download a URL list with persistent resumable automation state
nuskiget --download --import-list nightly-urls.txt \
  --save-dir ./artifacts \
  --collection nightly \
  --connections 4 \
  --data-dir ./ci-state

# Launch the desktop workbench in self-contained portable mode or minimized to tray
nuskiget --portable --minimized
```

### CLI Output & Exit Codes

In `--download` mode, NuskiGet runs an isolated catalog (under `<data-dir>/automation` when `--data-dir` is supplied, allowing interrupted batch runs to resume cleanly — run one process per state directory at a time), disables GUI post-actions, auto-renames filename collisions, and prints one JSON object per finished transfer to `stdout`:

```json
{"bytes":104857600,"error":"","file":"sdk-2026.tar.zst","folder":"/srv/downloads","id":"...","ok":true,"sha256":"4f9c2e8a..."}
```

| Exit Code | Meaning |
| :---: | :--- |
| `0` | All requested CLI operations or `--download` transfers completed (and passed `--sha256` verification when specified). |
| `1` | One or more transfers failed, checksum verification mismatched, or a runtime I/O error occurred. |
| `2` | Invalid command-line flags, malformed URL, or bad 64-digit hexadecimal `--sha256` argument. |

---

## Architecture & Security by Design

Headless libraries (`ng_core`, `ng_net`, `ng_storage`, `ng_engine`, `ng_nmhost`) are strictly isolated at the CMake target level from `Nuski::ui`, allowing every protocol parser, extent allocator, and recovery path to be fuzz- and unit-tested independently of windowing APIs.

```mermaid
flowchart TD
    Ext["MV3 WebExtension (Chromium / Firefox)"] -->|"Native Messaging stdio"| NM["nuskiget-nmhost (com.nuskiget.host)"]
    CLI["nuskiget CLI (--add-url / --import-list)"] -->|"Local authenticated socket / pipe"| IPC["IpcBridge (Single-Instance Handoff)"]
    NM -->|"Frame validation + auto-launch"| IPC
    IPC --> App["AppController & Nuski Workbench UI"]
    AutoCLI["nuskiget --download (Isolated JSON CLI)"] --> Engine["LiveDownloadEngine & JobSupervisor"]
    App --> Engine
    Engine --> Net["ng_net · HTTP/1.1, FTP/FTPS, Proxies & OS-Native TLS"]
    Engine --> Store["ng_storage · DiskExecutor, CRC32C .ngm, .ngdb, OS Vault & MOTW"]
    Net --> TLS["Windows Schannel · macOS Network.framework · Linux dlopen libssl.so.3"]
    Store --> Disk["Staging (.jc!) + Dual-Slot .ngm -> Journaled Atomic Finalize"]
```

### Defense-in-Depth Highlights

- **Zero Linked 3rd-Party Net/TLS Stack**: Uses **Windows Schannel / CryptoAPI**, **macOS `Network.framework` / `Security.framework`**, and **Linux runtime `dlopen` of system `libssl.so.3` / `libcrypto.so.3`** (with `.so.1.1` fallback) — eliminating vendored TLS CVE lag.
- **OS Credential Vault Integration**: Site logins, HTTP Basic/Digest credentials, and authenticated proxy passwords are stored exclusively in **Windows Credential Manager**, **macOS Keychain**, or **Linux Secret Service (`libsecret`)**, referenced only by opaque IDs in `.ngdb`.
- **Secret-Redacting Logs (`RedactingLog`)**: Strips URL `user:pass@` authorities (including malformed URLs) and masks `Authorization`, `Cookie`, and password headers across folded continuations before writing to memory, UI toasts, or optional job log files.
- **Path-Traversal, Symlink & Device-Name Hardening (`pathsafe`)**: Enforces canonical target directories, blocks symlinks and Windows reparse points, strips Unicode bidi overrides and control characters, decodes RFC 5987 `filename*`, fits 255-byte UTF-8 limits, and neutralizes reserved Windows device names (`CON`, `PRN`, `AUX`, `NUL`, `COM1..9`, `LPT1..9`) even after NFKC normalization and stem clipping.
- **Mark-of-the-Web & Quarantine Tagging**: Tags completed internet downloads with NTFS `:Zone.Identifier` (`ZoneId=3`) on Windows and `com.apple.quarantine` on macOS directly on the open file handle before close.
- **BatBadBut-Hardened Virus Scanner & Safe Auto-Open**: Rejects batch wrappers, shells, and script interpreters (`cmd`, `powershell`, `pwsh`, `bash`, `python`, `node`, `osascript`, `.bat`, `.cmd`, etc.), verifies canonical native binary headers (`MZ`, Mach-O, `ELF`), passes `{file}` via direct `argv` without shell interpolation, blocks auto-open on 38 executable/script extensions or `+x` POSIX bits (using `O_NOFOLLOW` + XDG Desktop Portal on Linux), and never auto-opens a file if a virus scan fails or times out.
- **Crash-Safe Finalize Journal**: Records a `FinalizeIntent` inside the `.ngdb` catalog before renaming `<file>.jc!` to its final path and reconciles interrupted renames deterministically on startup.

---

## Recovery, Catalog Backup & Library

- **Refreshing Expired Signed URLs**: Pause the transfer first (`Jobs → Pause`), open **Properties** (`Ctrl+P` / `Cmd+P`), and replace the URL. If the new endpoint supports byte ranges and its strong `ETag`, `Content-Length`, and `Last-Modified` validators match, NuskiGet verifies saved extents and resumes seamlessly; on mismatch, partial data is left untouched rather than silently corrupted. Keep the `.jc!` staging file and its `.ngm` sidecar together until completion.
- **Catalog Backup, Restore & Merge (`.ngdb`)**: Use **File → Import and backup** to back up, restore, or merge `.ngdb` catalogs, as well as import/export plain URL lists. Pause active transfers first. **Restore** replaces current records and settings; **Merge** preserves existing entries on key conflicts. Treat `.ngdb` backups as private data (URLs may contain signed query tokens) and back up downloaded payload files separately.
- **Download Library Hygiene**: Open **File → Download library** to filter transfers with missing local files, duplicate verified SHA-256 digests, failed attempts, or remote update candidates. Use **Locate** to reconnect a moved file to its catalog record without re-downloading; remote update checks never overwrite or execute files automatically.

---

## Build, Test & Regenerate Screenshots

### Prerequisites

- **CMake 3.24+**, Ninja (recommended), and a **C++20** compiler (GCC 13+, Clang 16+, Apple Clang, or Visual Studio 2022 MSVC)
- **[Nuski v0.6.0](https://github.com/kuzkicom/nuski)** checked out in a sibling `../nuski` directory (or passed via `-DNUSKI_DIR=/path/to/nuski`)
- **Python 3** (release staging, packaging, CLI integration tests, and screenshot framing with `Pillow`) and **Node.js** (MV3 browser handoff integration test)

```sh
# 1. Clone Nuski v0.6.0 alongside nuskiget
git clone --branch v0.6.0 --depth 1 https://github.com/kuzkicom/nuski.git ../nuski

# 2. Configure & build Release
cmake -S . -B build/release -DNUSKI_DIR=../nuski -DCMAKE_BUILD_TYPE=Release
cmake --build build/release --config Release --parallel 4

# 3. Run the automated CTest suite (unit, TLS/HTTP/FTP, sidecar crash-recovery, IPC & headless UI audit)
ctest --test-dir build/release -C Release --output-on-failure

# 4. Stage a release archive, run headless layout audit & emit SHA-256 checksums to build/releases/
python3 scripts/package_release.py build/release
```

Preset builds for GCC Release, Clang ASan+UBSan, Clang TSan, macOS Clang, and Windows MSVC are also included in [CMakePresets.json](CMakePresets.json). For multi-architecture builders, Windows NSIS installers, Linux `.deb` / `.rpm` / `.pkg.tar.zst` / `.AppImage` generation, universal macOS DMGs, and combined source archives, see **[packaging/README.md](packaging/README.md)**.

### Regenerate Documentation Screenshots

All 13 framed desktop PNGs in `docs/screenshots/` are deterministically captured offscreen from the live UI and composited with supersampled theme-matched title bars and drop shadows:

```sh
python3 scripts/render_docs_screenshots.py \
  --binary build/release/nuskiget \
  --out docs/screenshots
```

---

## Licensing

Copyright © 2026 Cyber System Technologies LLC.

NuskiGet is dual-licensed under the same model as [Nuski](https://github.com/kuzkicom/nuski):

`SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial`

- **Open Source License**: GNU General Public License v3.0 only — see **[LICENSE](LICENSE)** and **[LICENSING.md](LICENSING.md)**.
- **Commercial License**: For proprietary distribution or commercial terms without GPLv3 copyleft obligations, see **[COMMERCIAL-LICENSE.md](COMMERCIAL-LICENSE.md)** and contact `licensing@kuzki.com`.
- **Runtime & Attribution Inventory**: Zero bundled third-party C/C++ networking/TLS/UI libraries; Unicode/CLDR data notices and OS runtime dependencies are documented in **[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)**.
