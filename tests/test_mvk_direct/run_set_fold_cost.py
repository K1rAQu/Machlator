#!/usr/bin/env python3
"""Measures what the folding of descriptor sets costs a game's recording threads (set_fold_cost.cpp), on this PC in WSL with
the phone's C library: an x86_64 Android program that needs nothing but the kernel. No phone.

    python tests/test_mvk_direct/run_set_fold_cost.py [--source other_set_fold.cpp] [--draws N]
"""

from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path, PureWindowsPath

ROOT = Path(__file__).resolve().parents[2]
WORK = ROOT / "work" / "mvk_direct_test"
sys.path.insert(0, str(ROOT / "tools"))
import toolchain  # noqa: E402


def wsl_path(p: Path) -> str:
    w = PureWindowsPath(p)
    return "/mnt/" + w.drive[0].lower() + "/" + "/".join(w.parts[1:])


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--source", default=str(ROOT / "runtime/graphics/mvk/set_fold.cpp"), help="to compare with another version")
    ap.add_argument("--draws", type=int, default=200000)
    args = ap.parse_args()
    clang = toolchain.find().ndk / "toolchains/llvm/prebuilt/windows-x86_64/bin/clang++.exe"
    WORK.mkdir(parents=True, exist_ok=True)
    exe = WORK / (Path(args.source).stem + "_cost")
    subprocess.run([str(clang), "--target=x86_64-linux-android29", "-std=c++20", "-O2", "-static", "-Wall",
                    "-Wno-missing-field-initializers", "-I", str(ROOT / "runtime/graphics/mvk"),
                    str(ROOT / "tests/test_mvk_direct/set_fold_cost.cpp"), args.source, "-o", str(exe)], check=True)
    local = f"/tmp/mlr_{exe.name}"
    return subprocess.run(["wsl", "-e", "sh", "-c", f"cp {wsl_path(exe)} {local} && chmod +x {local} && {local} {args.draws}"]).returncode


if __name__ == "__main__":
    raise SystemExit(main())
