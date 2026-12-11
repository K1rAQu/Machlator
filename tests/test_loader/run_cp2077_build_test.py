#!/usr/bin/env python3
"""Test of runtime/profiles/cp2077/cp2077_build.cpp on this PC (zig c++): the profile's places in the GOG build, in a
relinked copy of it and with the Steam build's words. Run after a change of cp2077_build.cpp, of the signatures or of an
offset in the profile.

    python tests/test_loader/run_cp2077_build_test.py <Cyberpunk2077 of the GOG 2.5.0 build>       (only read)
"""

from __future__ import annotations

import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
WORK = ROOT / "work" / "cp2077_build_test"
PROFILE = ROOT / "runtime" / "profiles" / "cp2077"

sys.path.insert(0, str(ROOT / "tools"))
import host_load  # noqa: E402


def used_offsets() -> list[str]:
    """Every offset the profile's code patches, checks or reads (comments left out)."""
    out = {"0x00498ff4", "0x00499010", "0x03a969a8", "0x03a969bc",  # cp2077_engine.cpp
           "0x077a6a08", "0x00f9654c", "0x00f9163c", "0x0104e490"}  # cp2077_cvars.cpp
    text = re.sub(r"//[^\n]*", "", (PROFILE / "cp2077_profile.cpp").read_text(encoding="utf-8"))
    out |= {m.lower() for m in re.findall(r"\b(0x0[0-9a-fA-F]{7})ULL", text)}
    return sorted(out)


def main() -> int:
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    host_load.be_gentle()
    zig = shutil.which("zig")
    if not zig:
        raise SystemExit("zig not found")
    WORK.mkdir(parents=True, exist_ok=True)
    exe = WORK / ("cp2077_build_test.exe" if sys.platform == "win32" else "cp2077_build_test")
    subprocess.run([zig, "c++", "-std=c++20", "-O2", "-Wall", "-Wextra", "-I", str(ROOT / "runtime"),
                    str(ROOT / "tests" / "test_loader" / "cp2077_build_test.cpp"), str(PROFILE / "cp2077_build.cpp"),
                    "-o", str(exe)], check=True)
    return subprocess.run([str(exe), sys.argv[1], *used_offsets()]).returncode


if __name__ == "__main__":
    raise SystemExit(main())
