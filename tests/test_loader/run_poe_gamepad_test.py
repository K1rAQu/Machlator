#!/usr/bin/env python3
"""Test of the search for Path of Exile's controller support (runtime/profiles/pathofexile/poe_gamepad_find.hpp) on this PC
(zig c++). Run after a change of it or of runtime/game/code_signature.hpp.

    python tests/test_loader/run_poe_gamepad_test.py [the game's program]          (only read)
    python tests/test_loader/run_poe_gamepad_test.py --print <the game's program>  (the hashes for the header)
"""

from __future__ import annotations

import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
WORK = ROOT / "work" / "poe_gamepad_test"


def main() -> int:
    zig = shutil.which("zig")
    if not zig:
        raise SystemExit("zig not found")
    WORK.mkdir(parents=True, exist_ok=True)
    exe = WORK / ("poe_gamepad_test.exe" if sys.platform == "win32" else "poe_gamepad_test")
    subprocess.run([zig, "c++", "-std=c++20", "-O2", "-Wall", "-Wextra", "-I", str(ROOT / "runtime"),
                    str(ROOT / "tests" / "test_loader" / "poe_gamepad_test.cpp"), "-o", str(exe)], check=True)
    return subprocess.run([str(exe), *sys.argv[1:]]).returncode


if __name__ == "__main__":
    raise SystemExit(main())
