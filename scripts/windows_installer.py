#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Create per-user Windows setup programs from tested ZIP archives using NSIS 3.12."""

import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import zipfile

NSIS_SHA256 = "56581f90db321581c5381193d796fffcf2d24b2f8fed2160a6c6a3baa67f2c4f"


def installer(archive, nsis, work, output):
    match = re.fullmatch(r"FractureGet-([\d.]+)-windows-(arm64|x86_64)", archive.stem)
    if not match:
        raise ValueError("Expected a Windows release ZIP")
    version, arch = match.groups()
    with zipfile.ZipFile(archive) as package:
        package.extractall(work)
    payload = work / archive.stem
    for name in ("fractureget.exe", "fractureget-nmhost.exe"):
        with (payload / name).open("rb") as stream:
            stream.seek(0x3C)
            stream.seek(int.from_bytes(stream.read(4), "little") + 4)
            if int.from_bytes(stream.read(2), "little") != (0xAA64 if arch == "arm64" else 0x8664):
                raise ValueError("Unexpected machine type in " + name)
    shutil.copy2(nsis / "COPYING", payload / "LICENSES/NSIS.txt")
    paths = sorted(payload.rglob("*"), reverse=True)
    cleanup = "\n".join(f'  {"RMDir" if p.is_dir() else "Delete"} "$INSTDIR\\{p.relative_to(payload)}"'
                        for p in paths)
    key = r"Software\Microsoft\Windows\CurrentVersion\Uninstall\FractureGet"
    script = work / "setup.nsi"
    script.write_text(rf'''
Unicode true
Name "FractureGet {version} ({arch})"
OutFile "FractureGet.exe"
RequestExecutionLevel user
InstallDir "$LOCALAPPDATA\Programs\FractureGet"
SetCompressor /SOLID lzma
Page directory
Page instfiles
UninstPage uninstConfirm
UninstPage instfiles
Section
  SetOutPath "$INSTDIR"
  File /r "{archive.stem}\*"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  IfSilent done
  CreateShortCut "$SMPROGRAMS\FractureGet.lnk" "$INSTDIR\fractureget.exe"
  WriteRegStr HKCU "{key}" "DisplayName" "FractureGet"
  WriteRegStr HKCU "{key}" "DisplayVersion" "{version}"
  WriteRegStr HKCU "{key}" "Publisher" "Cyber System Technologies LLC"
  WriteRegStr HKCU "{key}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "{key}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegDWORD HKCU "{key}" "NoModify" 1
  WriteRegDWORD HKCU "{key}" "NoRepair" 1
  done:
SectionEnd
Section "Uninstall"
  ReadRegStr $0 HKCU "{key}" "InstallLocation"
  StrCmp $0 "$INSTDIR" 0 skip
  Delete "$SMPROGRAMS\FractureGet.lnk"
  DeleteRegKey HKCU "{key}"
  skip:
{cleanup}
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
SectionEnd
''', encoding="utf-8-sig")
    subprocess.run([nsis / "makensis.exe", "/V2", script], cwd=work, check=True)
    setup = work / "FractureGet.exe"
    dest = work / "test install"
    marker = dest / "FractureGetData/test-catalog"
    marker.parent.mkdir(parents=True)
    marker.write_bytes(b"preserve")
    for _ in range(2):
        # NSIS parses the final directory as the unquoted remainder of the command line.
        subprocess.run(f'"{setup}" /S /D={dest}', cwd=work, check=True, timeout=90)
        for path in paths:
            if path.is_file() and (dest / path.relative_to(payload)).read_bytes() != path.read_bytes():
                raise ValueError("Installed file mismatch: " + path.name)
    if arch == "x86_64" or os.environ.get("PROCESSOR_ARCHITECTURE", "").lower() == "arm64":
        result = subprocess.check_output([dest / "fractureget.exe", "--version"], text=True)
        if result.strip() != "FractureGet " + version:
            raise ValueError("Installed version mismatch")
    uninstaller = work / "remove.exe"
    shutil.copy2(dest / "Uninstall.exe", uninstaller)
    subprocess.run(f'"{uninstaller}" /S _?={dest}', cwd=work, check=True, timeout=90)
    if marker.read_bytes() != b"preserve" or list(p for p in dest.rglob("*") if p.is_file()) != [marker]:
        raise ValueError("Unexpected uninstall contents")
    print(archive.stem, "install, reinstall, uninstall and profile preservation passed")
    shutil.copy2(setup, output / (archive.stem + "-setup.exe"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--nsis", type=Path, help="Path to nsis-3.12.zip")
    parser.add_argument("--output", type=Path)
    parser.add_argument("archives", nargs="*", type=Path)
    args = parser.parse_args()
    inputs = Path(os.environ.get("BUILDLAB_INPUTS", "build/releases"))
    tools = args.nsis or next(inputs.rglob("nsis.zip"))
    archives = args.archives or sorted(inputs.rglob("FractureGet-*-windows-*.zip"))
    if not archives or hashlib.sha256(tools.read_bytes()).hexdigest() != NSIS_SHA256:
        parser.error("Missing Windows packages or incorrect NSIS checksum")
    output = args.output or Path(os.environ.get("BUILDLAB_ARTIFACTS", "build/releases"))
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        with zipfile.ZipFile(tools) as package:
            package.extractall(tmp)
        for archive in archives:
            with tempfile.TemporaryDirectory() as stage:
                installer(archive, Path(tmp) / "nsis-3.12", Path(stage), output)
