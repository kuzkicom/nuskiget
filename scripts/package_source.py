#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Archive the committed application and the matching Nuski sources side by side."""

import argparse
import gzip
from io import BytesIO
import json
from pathlib import Path
import subprocess
import tarfile

NUSKI = "ae4c56dc05997dfe86fa7398e2ab105407e316b8"
ROOT = Path(__file__).resolve().parents[1]


def git(repo, *args):
    return subprocess.check_output(["git", "-C", repo, *args])


def add_project(tar, name, repo, revision, *paths):
    data = git(repo, "archive", "--format=tar", revision, *paths)
    with tarfile.open(fileobj=BytesIO(data)) as src:
        for entry in src:
            if entry.isdir():
                continue
            if not entry.isfile():
                raise ValueError("Unexpected archive member " + entry.name)
            body = src.extractfile(entry)
            entry.name = name + "/" + entry.name
            entry.pax_headers.clear()
            tar.addfile(entry, body)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("nuski", type=Path, help="Nuski Git checkout containing v0.6.0")
    parser.add_argument("--output", type=Path, default=ROOT / "build/releases")
    args = parser.parse_args()
    rev = git(ROOT, "rev-parse", "HEAD").decode().strip()
    version = json.loads(git(ROOT, "show", rev + ":extension/manifest.chromium.json"))["version"]
    name = f"FractureGet-{version}-source"
    args.output.mkdir(parents=True, exist_ok=True)
    path = args.output / (name + ".tar.gz")
    guide = f"""# FractureGet {version}

Application commit {rev}
Nuski commit {NUSKI}

Use CMake 3.24 or newer and a C++20 compiler. The build automatically finds the
included framework. Run these commands in this directory.

    cmake -S fractureget -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build --config Release --parallel 4
    ctest --test-dir build -C Release --output-on-failure
    python3 fractureget/scripts/package_release.py build

See [the application README](fractureget/README.md) for dependencies and instructions.
Both projects include their license files and third-party notices.
""".encode()
    with path.open("wb") as fp, gzip.GzipFile(filename="", fileobj=fp, mode="wb", mtime=0) as gz:
        with tarfile.open(mode="w", fileobj=gz) as tar:
            info = tarfile.TarInfo(name + "/BUILD.md")
            info.size = len(guide)
            tar.addfile(info, BytesIO(guide))
            add_project(tar, name + "/fractureget", ROOT, rev)
            add_project(tar, name + "/nuski", args.nuski, NUSKI, "CMakeLists.txt", "cmake",
                        "include", "src", "scripts", "LICENSE", "LICENSES", "legal",
                        "LICENSING.md", "COMMERCIAL-LICENSE.md", "THIRD_PARTY_NOTICES.md")
    print(path)


if __name__ == "__main__":
    main()
