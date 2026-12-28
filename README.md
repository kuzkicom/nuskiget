# FractureGet 1.0.0

FractureGet (repository name **nuskiget**) is a desktop download manager built in C++20 with Nuski. It supports HTTP, HTTPS, FTP and explicit FTP over TLS. Use `ftps://` for explicit TLS on the FTP control port, normally 21. Downloads can use multiple connections when a server supports byte ranges.

## Install

[Download a release](https://github.com/kuzkicom/nuskiget/releases/latest) and verify it against `SHA256SUMS`. Keep the executable, assets and native messaging host together.

- **Linux x86-64 and ARM64** — extract the tarball and run `./fractureget` or use `./install.sh` for a per-user menu entry and launcher in `~/.local/bin`. Builds target modern glibc Linux such as Ubuntu 24.04. HTTPS needs OpenSSL and the desktop uses system graphics and font libraries.
- **Windows x64 and ARM64** — extract the ZIP and run `fractureget.exe`. The optional `Install.ps1` copies the application into your local Programs directory and creates a Start menu shortcut. Binaries are unsigned.
- **macOS on Apple Silicon and Intel** — open the universal DMG and drag FractureGet to Applications. The app uses an ad hoc signature and has no Apple notarization.

Exit FractureGet before upgrading and back up your existing catalog first. For a separate profile, run `fractureget --data-dir PATH --endpoint PATH_TO_SOCKET`. On Linux and Windows, `--portable` keeps a profile in `FractureGetData` beside the executable. Choose a writable location. Download destinations and system credential storage remain separate.

## Use the queue

1. Add a URL. Choose Automatic for category rules, or pick a category and save directory. The duplicate prompt offers skip, resume, keep both or replace a completed download. Replacement uses the existing path. Supply an expected SHA-256 when you have one.
2. Use the status bar to change the bandwidth mode and adjust the selected jobs’ connection counts. Set individual priorities and speed caps in download properties. Options includes a weekly schedule with a stop time and a bandwidth cap. Set a job or collection to Scheduled to use it.
3. To download a directory, use Site Explorer and open the folder preview. Check the proposed files and choose whether to preserve subfolders. The walk stays within the selected origin and directory. It stops at 10,000 entries or 32 levels. An HTTP server must provide a readable directory index.
4. Paste links or HTML into Link Grabber. Filter the results, select the rows and review the filenames before downloading. Checking sizes makes network requests to the listed servers. It is optional and limited to 512 links per check.
5. Use Collections for batch actions and URL lists. The download library can find missing files, repeated verified hashes, update candidates and failures. Locate a moved file to reconnect it to its record. A remote update check never installs a file.

### Recovery and backup

Pause a transfer before editing its URL. If the replacement URL supports resuming and its strong ETag, length and modification header match, FractureGet checks the saved ranges before continuing. A mismatch leaves the partial file in place. Use a separate new download if the server cannot confirm identity. Restart discards partial progress. Keep the staging file and its sidecar together until the transfer is complete.

Use **File → Import and backup** for catalog backup, restore, merge, URL lists and local files. A catalog contains settings, URLs and download records. Keep it private, especially if URLs contain access tokens. Back up the actual files separately. Pause active jobs before merging or restoring. Restore replaces the current records and settings. Merge preserves existing records on key conflicts. Check credentials on a new machine. Optional individual job logs are saved under the profile’s `logs` folder.

## Browser integration

Open the installed desktop application and register your browser under **Tools → Browser integration**. Use the default desktop profile. The native host can launch the desktop app when it is closed.

- In Chrome, Chromium, Edge or Brave, open the extensions page, enable developer mode and load the unpacked `extensions/chromium` folder.
- In Firefox, use **This Firefox → Load Temporary Add-on** in `about:debugging` and choose `extensions/firefox/manifest.json`. This development install lasts until the browser exits.
- Separate extension ZIP files are provided for convenience. Extract the appropriate ZIP first. On macOS the included folders are in the application’s Contents/Resources directory.

Enable browser capture in desktop Options. Try the link context menu and confirm the destination in the desktop dialog. Automatic interception in the extension is opt-in. It pauses eligible browser downloads while the desktop responds. Cancellation, timeout or a failed handoff lets the browser continue. Cookie forwarding is separately opt-in. Unregister the native host before moving or removing the desktop application.

## Command line

```sh
fractureget --add-url https://example.org/file.zip --save-dir ./downloads
fractureget --download https://example.org/file.zip --save-dir ./downloads \
  --connections 4 --limit-kib 2048 --output-name archive.zip
fractureget --download --import-list urls.txt --collection nightly --data-dir ./state
```

The first command opens or forwards to the desktop. With `--download`, the command runs independently and writes a JSON result per transfer. Exit codes are 0 for success, 1 for a failed transfer or runtime error and 2 for invalid arguments. A single URL can take `--sha256` with a 64-digit hexadecimal digest. The default output directory is the current directory. Existing names are kept by choosing a new filename. A persistent `--data-dir` keeps automation state under its own `automation` directory for interrupted transfers. Use one process per state directory at a time.

## Build and test

Use CMake 3.24+, a C++20 compiler, the system dependencies for Nuski and a compatible Nuski source checkout or SDK. The release uses [Nuski v0.6.0](https://github.com/kuzkicom/nuski/tree/ae4c56dc05997dfe86fa7398e2ab105407e316b8). The combined source archive includes this version in a sibling directory. For a Git checkout, use `git clone --branch v0.6.0 --depth 1 https://github.com/kuzkicom/nuski.git ../nuski`. Python 3 runs packaging and the command-line integration test. Node.js runs the browser handoff test.

```sh
cmake -S . -B build/release -DNUSKI_DIR=../nuski -DCMAKE_BUILD_TYPE=Release
cmake --build build/release --config Release --parallel 4
ctest --test-dir build/release -C Release --output-on-failure
python3 scripts/package_release.py build/release
```

The packaging script stages a native install, checks versions, exercises the installed application headlessly and writes archives and checksums to `build/releases`. To build a universal DMG on macOS, run `python3 scripts/buildlab_build.py --universal --release` with the same sibling Nuski checkout.

## License

FractureGet uses the same dual license as Nuski, `GPL-3.0-only OR LicenseRef-Nuski-Commercial`. See [licensing](LICENSING.md) and [third-party notices](THIRD_PARTY_NOTICES.md).
