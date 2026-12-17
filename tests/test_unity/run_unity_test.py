#!/usr/bin/env python3
"""Runs the search for Unity's native script calls on this PC, through WSL. Arguments: UnityPlayer.dylib files to try it
on (read only; none are kept in this repository). Without arguments only made-up data is checked."""

from __future__ import annotations

import subprocess
import sys
from pathlib import Path, PureWindowsPath

ROOT = Path(__file__).resolve().parents[2]
OUT = "/tmp/mlr_unity_test"


def wsl_path(p: Path) -> str:
    w = PureWindowsPath(p)
    return "/mnt/" + w.drive[0].lower() + "/" + "/".join(w.parts[1:])


def main() -> int:
    root = wsl_path(ROOT)
    players = " ".join(f"'{wsl_path(Path(a).resolve())}'" for a in sys.argv[1:])
    script = (f"set -e\nmkdir -p {OUT}\n"
              f"g++ -std=c++20 -O1 -fsanitize=address,undefined -Wall -Wextra -g -I{root}/runtime "
              f"{root}/tests/test_unity/unity_script_calls_test.cpp -o {OUT}/t\n{OUT}/t {players}")
    return subprocess.run(["wsl", "-e", "bash", "-c", script]).returncode


if __name__ == "__main__":
    sys.exit(main())
