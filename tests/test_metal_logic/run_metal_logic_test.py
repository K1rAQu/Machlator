#!/usr/bin/env python3
"""Builds the Metal layer's device-free logic tests and runs them on this PC, through WSL: no phone, GPU or game."""

from __future__ import annotations

import subprocess
import sys
from pathlib import Path, PureWindowsPath

ROOT = Path(__file__).resolve().parents[2]
TESTS = {
    "compile_governor": ["tests/test_metal_logic/compile_governor_test.cpp",
                         "runtime/graphics/metal/compile_governor.cpp"],
    "function_index": ["tests/test_metal_logic/function_index_test.cpp"],
    "open_cmdbufs": ["tests/test_metal_logic/open_cmdbufs_test.cpp"],
    "particles": ["tests/test_metal_logic/particles_test.cpp"],
    "present_pacing": ["tests/test_metal_logic/present_pacing_test.cpp"],
    "pso_wait": ["tests/test_metal_logic/pso_wait_test.cpp"],
    "scene_rule": ["tests/test_metal_logic/scene_rule_test.cpp"],
    "spirv_undef": ["tests/test_metal_logic/spirv_undef_test.cpp"],
}
OUT = "/tmp/mlr_metal_logic_test"


def wsl_path(p: Path) -> str:
    w = PureWindowsPath(p)
    return "/mnt/" + w.drive[0].lower() + "/" + "/".join(w.parts[1:])


def main() -> int:
    root = wsl_path(ROOT)
    script = ["set -e", f"mkdir -p {OUT}"]
    for name, sources in TESTS.items():
        srcs = " ".join(f"{root}/{s}" for s in sources)
        for kind, flags in (("O2", "-O2"), ("asan", "-O1 -fsanitize=address,undefined"), ("tsan", "-O1 -fsanitize=thread")):
            script.append(f"g++ -std=c++20 {flags} -Wall -Wextra -g -pthread -I{root}/runtime {srcs} -o {OUT}/{name}_{kind}")
            script.append(f"echo '== {name} {kind}' && {OUT}/{name}_{kind}")
    return subprocess.run(["wsl", "-e", "bash", "-c", "\n".join(script)]).returncode


if __name__ == "__main__":
    sys.exit(main())
