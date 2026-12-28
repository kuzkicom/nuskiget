# Rebuilding release packages

Start with the [build instructions](../README.md) and the same Git commit on each builder. Install Python 3, Ninja and Node.js alongside the native build tools. The `Platform builds` workflow runs manually on hosted Intel macOS, Linux ARM64 and Windows ARM64. It uploads test artifacts without publishing a release.

## Desktop archives

Run `python3 scripts/buildlab_build.py --release` in a native compiler environment. Use `--universal` on a Mac with the macOS 14 SDK or newer, or `--windows-arm64` in an ARM64 MSVC developer shell on Windows ARM64. The script runs CTest and stages the application, native messaging host, browser extensions, assets and license notices. It checks the installed version, architecture on Windows and universal macOS, and headless desktop layouts. The macOS package uses ad hoc signing and verifies the disk image.

For a BuildLab run, point `NUSKI_DIR` at the checked-out dependency or pass the Nuski source tree as an artifact input. BuildLab output goes to `BUILDLAB_ARTIFACTS`. Outside BuildLab the default is `build/releases`.

## Windows installers

Download [NSIS 3.12](https://downloads.sourceforge.net/project/nsis/NSIS%203/3.12/nsis-3.12.zip). On Windows, run `python scripts/windows_installer.py --nsis path/to/nsis-3.12.zip` with the release ZIPs in `build/releases`. The script checks the tool digest and PE architectures, builds a per-user installer for each archive, then tests silent installation, reinstallation and uninstallation. The test uses a temporary path containing a space and checks that a separate profile survives uninstallation. Interactive installs include the Start menu shortcut and the Windows uninstall entry.

## Linux packages

Use Python 3.12+, `mksquashfs`, and a tools directory containing the following files.

- `nfpm` from [nFPM 2.49.2](https://github.com/goreleaser/nfpm/releases/tag/v2.49.2)
- `runtime-x86_64` and `runtime-aarch64` from [AppImage type2-runtime](https://github.com/AppImage/type2-runtime/releases). The script pins the asset IDs and checksums.
- `runtime-LICENSE` from the [AppImage runtime license](https://github.com/AppImage/type2-runtime/blob/main/LICENSE)

Run `python3 scripts/linux_packages.py --tools path/to/tools build/releases/*-linux-*.tar.gz`. It verifies the ELF architecture of both executables before producing DEB, RPM, Arch and AppImage files next to the source tarballs. For browser registration, use an installed package or a stable extracted directory. An AppImage's temporary mount path can change across launches.

## Source and verification

Run `python3 scripts/package_source.py ../nuski` from a clean application checkout with Nuski v0.6.0 in the sibling repository. The archive uses committed files from both projects. Test the extracted copy in a new directory. Compare each platform's checksums before merging artifacts, publish one copy of each extension and generate a combined `SHA256SUMS` file over the final assets.
