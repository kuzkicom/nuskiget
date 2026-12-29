#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Convert a Linux release archive to AppImage, Debian, RPM and Arch packages."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import tarfile
import tempfile

# AppImage/type2-runtime release assets 657374641 and 657373827.
CHECKSUMS = {
    "runtime-x86_64": "617aa77314d57c8b8e4fae9c3f0b35af7b30d5529cb69e98f64f92510ed98a46",
    "runtime-aarch64": "9a72a744d221576c9347ec074243acc5c3c7568896b12714e0e82e9f0bf47900",
    "runtime-LICENSE": "aa154fc9070614bbe7921f89db11efd1dba7a1f3a41685958110e2230f9c0ca1",
}
DEPENDENCIES = {
    "deb": ["libc6 (>= 2.38)", "libstdc++6 (>= 13.2)", "libssl3 | libssl3t64",
            "ca-certificates", "libxcb1", "libwayland-client0", "libxkbcommon0", "libvulkan1"],
    "rpm": ["glibc >= 2.38", "libstdc++ >= 13.2", "openssl-libs", "ca-certificates",
            "libxcb", "libwayland-client", "libxkbcommon", "vulkan-loader"],
    "archlinux": ["glibc>=2.38", "gcc-libs", "openssl", "ca-certificates", "libxcb",
                  "wayland", "libxkbcommon", "vulkan-icd-loader"],
}


def verified(tools, name):
    data = (tools / name).read_bytes()
    if hashlib.sha256(data).hexdigest() != CHECKSUMS[name]:
        raise ValueError("Checksum mismatch for " + name)
    return data


def appimage(tools, root, arch, destination):
    runtime = verified(tools, "runtime-" + ("aarch64" if arch == "arm64" else arch))
    (root / "AppImage-LICENSE").write_bytes(verified(tools, "runtime-LICENSE"))
    (root / "nuskiget.desktop").symlink_to("usr/share/applications/nuskiget.desktop")
    (root / "nuskiget.png").symlink_to("usr/share/icons/hicolor/512x512/apps/nuskiget.png")
    (root / ".DirIcon").symlink_to("nuskiget.png")
    launcher = root / "AppRun"
    launcher.write_text('#!/bin/sh\nexec "$APPDIR/usr/lib/nuskiget/nuskiget" "$@"\n')
    launcher.chmod(0o755)
    image = root.parent / "app.squashfs"
    subprocess.run(["mksquashfs", root, image, "-noappend", "-all-root", "-comp", "gzip",
                    "-processors", "3", "-no-progress", "-quiet"], check=True)
    destination.write_bytes(runtime + image.read_bytes())
    destination.chmod(0o755)


def packages(archive, tools, work):
    match = re.fullmatch(r"NuskiGet-([\d.]+)-linux-(arm64|x86_64)\.tar\.gz", archive.name)
    if not match:
        raise ValueError("Expected a NuskiGet Linux release tarball")
    version, arch = match.groups()
    with tarfile.open(archive) as tar:
        tar.extractall(work, filter="data")
    stem = archive.name.removesuffix(".tar.gz")
    src = work / stem
    root = work / "AppDir"
    app = root / "usr/lib/nuskiget"
    shutil.copytree(src, app, ignore=shutil.ignore_patterns("install.sh", "nuskiget.desktop"))
    for name in ("nuskiget", "nuskiget-nmhost"):
        with (app / name).open("rb") as stream:
            header = stream.read(20)
        if header[:6] != b"\x7fELF\x02\x01" or int.from_bytes(header[18:], "little") != (
                183 if arch == "arm64" else 62):
            raise ValueError("Incorrect ELF architecture for " + name)
    for path, dst in [
        ("nuskiget.desktop", "usr/share/applications/nuskiget.desktop"),
        ("assets/icons/nuskiget_icon.png", "usr/share/icons/hicolor/512x512/apps/nuskiget.png"),
    ]:
        (root / dst).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src / path, root / dst)
    files = [{"src": str(f), "dst": "/" + f.relative_to(root).as_posix(),
              "file_info": {"mode": 0o755 if f.stat().st_mode & 0o111 else 0o644}}
             for f in sorted(root.rglob("*")) if f.is_file()]
    files.append({"type": "symlink", "src": "../lib/nuskiget/nuskiget",
                  "dst": "/usr/bin/nuskiget"})
    config = dict(name="nuskiget", version=version, release="1", platform="linux", section="net",
                  arch="amd64" if arch == "x86_64" else "arm64",
                  description="Desktop download manager with resumable HTTP and FTP transfers",
                  homepage="https://github.com/kuzkicom/nuskiget",
                  license="GPL-3.0-only OR LicenseRef-Nuski-Commercial",
                  maintainer="Cyber System Technologies LLC <licensing@kuzki.com>",
                  archlinux={"packager": "Cyber System Technologies LLC <licensing@kuzki.com>"},
                  contents=files)
    spec = work / "nfpm.yaml"
    for fmt, ext in [("deb", ".deb"), ("rpm", ".rpm"), ("archlinux", ".pkg.tar.zst")]:
        spec.write_text(json.dumps(dict(config, depends=DEPENDENCIES[fmt])))
        subprocess.run([tools / "nfpm", "package", "--config", spec, "--packager", fmt,
                        "--target", archive.with_name(stem + ext)], check=True)
    appimage(tools, root, arch, archive.with_name(stem + ".AppImage"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path, nargs="+")
    parser.add_argument("--tools", type=Path, required=True,
                        help="Directory with nfpm, AppImage runtimes and runtime-LICENSE")
    args = parser.parse_args()
    for item in args.archive:
        with tempfile.TemporaryDirectory() as temp:
            packages(item.resolve(), args.tools.resolve(), Path(temp))
