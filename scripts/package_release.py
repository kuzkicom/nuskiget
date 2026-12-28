#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Stage and smoke-test a release and write archives and checksums."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import plistlib
import shutil
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]


def run(*args):
    subprocess.run([str(x) for x in args], check=True)


def mac_bundle(stage, version, out):
    image = stage / "image"
    bundle = image / "FractureGet.app"
    contents = bundle / "Contents"
    binary = contents / "MacOS"
    resources = contents / "Resources"
    resources.mkdir(parents=True)
    icons = stage / "app.iconset"
    icons.mkdir()
    icon = binary / "assets/icons/fractureget_icon.png"
    for size in (16, 32, 128, 256, 512):
        for scale in (1, 2):
            name = f"icon_{size}x{size}" + ("@2x" if scale == 2 else "") + ".png"
            run("sips", "-z", size * scale, size * scale, icon, "--out", icons / name)
    run("iconutil", "-c", "icns", icons, "-o", resources / "FractureGet.icns")
    with (contents / "Info.plist").open("wb") as stream:
        plistlib.dump(dict(CFBundleName="FractureGet", CFBundlePackageType="APPL",
                          CFBundleIdentifier="com.fractureget.desktop",
                          CFBundleExecutable="fractureget", CFBundleVersion=version,
                          CFBundleShortVersionString=version, CFBundleIconFile="FractureGet",
                          NSHighResolutionCapable=True), stream)
    for item in list(binary.iterdir()):
        if item.name in ("fractureget", "fractureget-nmhost"):
            continue
        shutil.move(str(item), resources / item.name)
        item.symlink_to(Path("../Resources") / item.name)
    run("codesign", "--force", "--sign", "-", binary / "fractureget-nmhost")
    run("codesign", "--force", "--sign", "-", bundle)
    run("codesign", "--verify", "--strict", "--deep", bundle)
    (image / "Applications").symlink_to("/Applications")
    run("hdiutil", "create", "-ov", "-volname", "FractureGet", "-srcfolder", image, "-format",
        "UDZO", out)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("build_dir", type=Path)
    parser.add_argument("--output", type=Path)
    platforms = parser.add_mutually_exclusive_group()
    platforms.add_argument("--linux-arm64", action="store_true")
    platforms.add_argument("--universal", action="store_true")
    platforms.add_argument("--windows-arm64", action="store_true")
    args = parser.parse_args()
    build = args.build_dir.resolve()
    target = args.output or Path(os.environ.get("BUILDLAB_ARTIFACTS", ROOT / "build/releases"))
    target = target.resolve()
    target.mkdir(exist_ok=True, parents=True)
    os_name = {"darwin": "macos", "linux": "linux", "win32": "windows"}[sys.platform]
    arch = platform.machine().lower().replace("amd64", "x86_64").replace("aarch64", "arm64")
    prefix = []
    if args.windows_arm64:
        if os.name != "nt":
            parser.error("--windows-arm64 requires Windows")
        arch = "arm64"
    if args.linux_arm64:
        if sys.platform != "linux":
            parser.error("--linux-arm64 requires the Linux cross builder")
        arch = "arm64"
        prefix = ["qemu-aarch64", "-L", "/usr/aarch64-linux-gnu",
                  "-E", "LD_LIBRARY_PATH=/usr/lib/aarch64-linux-gnu"]
    if args.universal:
        if sys.platform != "darwin":
            parser.error("--universal requires macOS")
        arch = "universal"
    version = json.loads((ROOT / "extension/manifest.chromium.json").read_text())["version"]
    name = f"FractureGet-{version}-{os_name}-{arch}"
    artifacts = []
    with tempfile.TemporaryDirectory() as tmp:
        stage = Path(tmp)
        installed = (stage / "image/FractureGet.app/Contents/MacOS" if sys.platform == "darwin"
                     else stage / name)
        run("cmake", "--install", build, "--config", "Release", "--prefix", installed)
        for stem in ("fractureget", "fractureget-nmhost"):
            if args.universal:
                slices = subprocess.check_output(["lipo", "-archs", installed / stem], text=True).split()
                if set(slices) != {"arm64", "x86_64"}:
                    raise ValueError(f"Expected a universal {stem}, found {slices}")
                print(stem, "architectures:", *slices, flush=True)
            if os.name == "nt":
                with (installed / (stem + ".exe")).open("rb") as stream:
                    stream.seek(0x3C)
                    stream.seek(int.from_bytes(stream.read(4), "little") + 4)
                    machine = int.from_bytes(stream.read(2), "little")
                if machine != {"x86_64": 0x8664, "arm64": 0xAA64}[arch]:
                    raise ValueError(f"Unexpected Windows architecture for {stem}")
        for browser in ("chromium", "firefox"):
            folder = installed / "extensions" / browser
            manifest = json.loads((folder / "manifest.json").read_text())
            if manifest["version"] != version:
                raise ValueError("Extension version mismatch")
            archive = target / f"FractureGet-{version}-{browser}.zip"
            with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as package:
                for path in sorted(folder.iterdir()):
                    entry = zipfile.ZipInfo(path.name)
                    entry.create_system = 3
                    entry.external_attr = 0o100644 << 16
                    package.writestr(entry, path.read_bytes(), compress_type=zipfile.ZIP_DEFLATED)
            artifacts.append(archive)
        if sys.platform == "darwin":
            out = target / (name + ".dmg")
            mac_bundle(stage, version, out)
            run("hdiutil", "verify", out)
        else:
            out = Path(shutil.make_archive(str(target / name), "zip" if os.name == "nt" else "gztar",
                                           root_dir=stage, base_dir=name))
        artifacts.append(out)
        exe = installed / ("fractureget.exe" if os.name == "nt" else "fractureget")
        if subprocess.check_output([*prefix, exe, "--version"], text=True).strip() != "FractureGet " + version:
            raise ValueError("Binary version mismatch")
        run(*prefix, exe, "--headless-audit")
    sums = target / (name + ".sha256")
    sums.write_text("".join(f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}\n"
                             for p in artifacts), encoding="ascii")
    print(sums.read_text())


if __name__ == "__main__":
    main()
