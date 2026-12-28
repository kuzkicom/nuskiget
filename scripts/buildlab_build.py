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
    parser.add_argument("--release", action="store_true")
    platforms = parser.add_mutually_exclusive_group()
    platforms.add_argument("--windows-arm64", action="store_true", help="Expect the ARM64 MSVC toolchain")
    platforms.add_argument("--universal", action="store_true", help="macOS universal build")
    platforms.add_argument("--linux-arm64", action="store_true", help="BuildLab Linux cross toolchain")
    parser.add_argument("--copy-artifacts", nargs="*", default=[], help="Relative paths under build-dir to copy to BUILDLAB_ARTIFACTS")
    args = parser.parse_args()

    repo = pathlib.Path(__file__).resolve().parent.parent
    build_dir = repo / args.build_dir
    nuski = find_nuski_path()

    package_args = ["--windows-arm64"] if args.windows_arm64 else []
    if args.preset and (args.universal or args.linux_arm64):
        parser.error("Set the architecture in the preset or omit --preset")
    if args.preset:
        build_dir = repo / "build" / args.preset
        cfg = ["cmake", "--preset", args.preset]
        if nuski:
            cfg.append(f"-DNUSKI_DIR={nuski}")
        run(cfg, repo)
        bld = ["cmake", "--build", "--preset", args.preset, "--parallel", "6"]
        if args.targets:
            bld += ["--target", *args.targets]
        run(bld, repo)
        if not args.skip_tests:
            tst = ["ctest", "--preset", args.preset, "--output-on-failure", "-j", "3"]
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
        if args.universal:
            cfg.extend(["-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64", "-DCMAKE_OSX_DEPLOYMENT_TARGET=14.0"])
            package_args.append("--universal")
        if args.linux_arm64:
            cfg.extend(["-DCMAKE_TOOLCHAIN_FILE=/opt/buildlab/linux-arm64.cmake",
                        "-DCMAKE_CROSSCOMPILING_EMULATOR=qemu-aarch64;-L;/usr/aarch64-linux-gnu;"
                        "-E;LD_LIBRARY_PATH=/usr/lib/aarch64-linux-gnu"])
            package_args.append("--linux-arm64")
        run(cfg, repo)
        bld = ["cmake", "--build", str(build_dir), "--parallel", "4" if args.linux_arm64 else "6"]
        if args.targets:
            bld += ["--target", *args.targets]
        run(bld, repo)
        if not args.skip_tests:
            tst = ["ctest", "--test-dir", str(build_dir), "--output-on-failure", "-V", "-j", "4"]
            if args.ctest_regex:
                tst += ["-R", args.ctest_regex]
            run(tst, repo)

    if args.release:
        run([sys.executable, "scripts/package_release.py", str(build_dir), *package_args], repo)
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
