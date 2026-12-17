#!/usr/bin/env python3
"""GoogleTest of how a game's own Vulkan functions are led to the phone's driver, on this PC (zig c++):
  mvk_direct_test.cpp  names and code patterns (runtime/graphics/mvk/mvk_names.hpp);
  set_fold_test.cpp    more descriptor sets than the driver has (runtime/graphics/mvk/set_fold.cpp), on this PC's Vulkan
                       GPU; skipped without one;
  pipeline_book_test.cpp  the pipelines written down for the next starts (runtime/graphics/mvk/pipeline_book.cpp): against
                       a made-up driver, then on the GPU;
  late_pipelines_test.cpp  pipelines built in the order the picture needs them (runtime/graphics/mvk/late_pipelines.cpp): the
                       same way.

    python tests/test_mvk_direct/run_mvk_direct_test.py [--build-only]
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TEST_DIR = Path(__file__).resolve().parent
WORK = ROOT / "work" / "mvk_direct_test"

sys.path.insert(0, str(ROOT / "tools"))
import toolchain  # noqa: E402

TC = toolchain.find()
GTEST = TC.ndk / "sources" / "third_party" / "googletest"


def run(cmd: list, check: bool = True) -> subprocess.CompletedProcess:
    str_cmd = [str(c) for c in cmd]
    print(">>", " ".join(str_cmd[:6]), "...", flush=True)
    return subprocess.run(str_cmd, check=check)


def build() -> Path:
    zig = shutil.which("zig")
    if not zig:
        raise SystemExit("zig not found")
    WORK.mkdir(parents=True, exist_ok=True)
    objs = []
    for name in ("gtest-all", "gtest_main"):
        obj = WORK / f"{name}.o"
        if not obj.exists():
            run([zig, "c++", "-target", "x86_64-windows-gnu", "-std=c++20", "-O2", "-I", GTEST / "include", "-I", GTEST,
                 "-c", GTEST / "src" / f"{name}.cc", "-o", obj])
        objs.append(obj)
    exe = WORK / "mvk_direct_test.exe"
    run([zig, "c++", "-target", "x86_64-windows-gnu", "-std=c++20", "-O1", "-Wall", "-Wextra",
         "-Wno-missing-field-initializers", "-isystem", GTEST / "include",
         "-idirafter", TC.ndk / "toolchains" / "llvm" / "prebuilt" / "windows-x86_64" / "sysroot" / "usr" / "include",
         *(TEST_DIR / f"{name}_test.cpp" for name in ("mvk_direct", "set_fold", "pipeline_book", "late_pipelines")),
         *(ROOT / "runtime" / "graphics" / "mvk" / f"{name}.cpp" for name in ("set_fold", "pipeline_book", "late_pipelines")), *objs, "-o", exe])
    glslc = TC.ndk / "shader-tools" / "windows-x86_64" / "glslc.exe"
    shaders = [("vert", "vertex", ["-DVERTEX"])]
    for sets in (3, 8, 10):
        shaders += [(f"comp{sets}", "compute", ["-DCOMPUTE", f"-DSETS={sets}"]), (f"frag{sets}", "fragment", [f"-DSETS={sets}"])]
    for name, stage, defines in shaders:
        run([glslc, f"-fshader-stage={stage}", *defines, TEST_DIR / "set_fold.glsl", "-o", WORK / f"{name}.spv"])
    for name, stage, defines in (("late_vert", "vertex", ["-DVERTEX"]), ("late_frag", "fragment", [])):
        run([glslc, f"-fshader-stage={stage}", *defines, TEST_DIR / "late.glsl", "-o", WORK / f"{name}.spv"])
    return exe


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-only", action="store_true")
    args = ap.parse_args()
    exe = build()
    if args.build_only:
        print(f"Built {exe}")
        return 0
    os.environ["MLR_SET_FOLD_SPV"] = str(WORK)
    return run([exe, "--gtest_color=no"], check=False).returncode


if __name__ == "__main__":
    raise SystemExit(main())
