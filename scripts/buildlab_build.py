#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Cross-platform BuildLab helper for FractureGet (Linux, macOS, Windows)."""

import argparse
import os
import pathlib
import platform
import shutil
import subprocess
import sys


def find_nuski_path() -> str:
    env_dir = os.environ.get("NUSKI_DIR", "")
    if env_dir and pathlib.Path(env_dir).exists():
        return env_dir
    inputs = os.environ.get("BUILDLAB_INPUTS", "")
    if inputs and pathlib.Path(inputs).exists():
        root = pathlib.Path(inputs)
        for marker in root.rglob("event_loop.h"):
            cand = marker.parent.parent.parent.parent
            if (cand / "CMakeLists.txt").exists() and (cand / "include" / "nuski").exists():
                return str(cand)
        for cfg in root.rglob("NuskiConfig.cmake"):
            return str(cfg.parent.parent.parent.parent)
    return ""


def run(cmd: list[str], cwd: pathlib.Path) -> None:
    print("+", " ".join(cmd), flush=True)
    subprocess.run(cmd, cwd=str(cwd), check=True)


def main() -> int:
    parser = argparse.ArgumentParser(description="Build and test FractureGet in BuildLab")
    parser.add_argument("--preset", default="", help="CMake preset name")
    parser.add_argument("--build-dir", default="build/buildlab", help="Build directory")
    parser.add_argument("--build-type", default="Release", help="CMake build type")
    parser.add_argument("--targets", nargs="*", default=[], help="Specific build targets")
    parser.add_argument("--ctest-regex", default="", help="Optional CTest -R regex")
    parser.add_argument("--skip-tests", action="store_true")
    parser.add_argument("--copy-artifacts", nargs="*", default=[], help="Relative paths under build-dir to copy to BUILDLAB_ARTIFACTS")
    args = parser.parse_args()

    repo = pathlib.Path(__file__).resolve().parent.parent
    build_dir = repo / args.build_dir
    nuski = find_nuski_path()

    if args.preset:
        cfg = ["cmake", "--preset", args.preset]
        if nuski:
            cfg.append(f"-DNUSKI_DIR={nuski}")
        run(cfg, repo)
        bld = ["cmake", "--build", "--preset", args.preset, "--parallel"]
        if args.targets:
            bld += ["--target", *args.targets]
        run(bld, repo)
        if not args.skip_tests:
            tst = ["ctest", "--preset", args.preset, "--output-on-failure"]
            if args.ctest_regex:
                tst += ["-R", args.ctest_regex]
            run(tst, repo)
    else:
        gen = ["-G", "Ninja"] if shutil.which("ninja") else []
        cfg = [
            "cmake", "-S", str(repo), "-B", str(build_dir),
            *gen,
            f"-DCMAKE_BUILD_TYPE={args.build_type}",
            "-DFG_BUILD_TESTS=ON",
            "-DFG_BUILD_SPIKES=ON",
        ]
        if nuski:
            cfg.append(f"-DNUSKI_DIR={nuski}")
        run(cfg, repo)
        bld = ["cmake", "--build", str(build_dir), "--parallel"]
        if args.targets:
            bld += ["--target", *args.targets]
        run(bld, repo)
        if not args.skip_tests:
            tst = ["ctest", "--test-dir", str(build_dir), "--output-on-failure", "-V", "-j", "4"]
            if args.ctest_regex:
                tst += ["-R", args.ctest_regex]
            run(tst, repo)

    art_dir = os.environ.get("BUILDLAB_ARTIFACTS", "")
    if art_dir and args.copy_artifacts:
        dst_root = pathlib.Path(art_dir)
        dst_root.mkdir(parents=True, exist_ok=True)
        for rel in args.copy_artifacts:
            src = build_dir / rel
            if src.exists():
                dst = dst_root / src.name
                if src.is_dir():
                    shutil.copytree(src, dst, dirs_exist_ok=True)
                else:
                    shutil.copy2(src, dst)
    print(f"BuildLab completed cleanly on {platform.system()} {platform.machine()}", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
