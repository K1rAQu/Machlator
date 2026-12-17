#!/usr/bin/env python3
"""Runs runtime/frameworks/curl_shims.cpp (the system libcurl of the games that use it) on this PC through WSL, against a
network made up by the test: no connection is opened. A static x86_64 Android executable, as in tests/test_libcxx."""

from __future__ import annotations

import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TEST_DIR = Path(__file__).resolve().parent
WORK = ROOT / "work" / "curl_test"

sys.path.insert(0, str(ROOT / "tools"))
import toolchain  # noqa: E402


def wsl_path(p: Path) -> str:
    s = str(p.resolve())
    return f"/mnt/{s[0].lower()}/" + s[3:].replace("\\", "/") if s[1] == ":" else s


def main() -> int:
    tc = toolchain.find()
    WORK.mkdir(parents=True, exist_ok=True)
    exe = WORK / "curl_test"
    subprocess.run([str(c) for c in (
        tc.ndk_tool("clang++"), "--target=x86_64-linux-android34", "-std=c++20", "-O1", "-g", "-Wall", "-static",
        "-I", ROOT / "runtime", TEST_DIR / "curl_test.cpp", ROOT / "runtime" / "frameworks" / "curl_shims.cpp",
        ROOT / "runtime" / "frameworks" / "host_net_util.cpp", ROOT / "runtime" / "loader" / "symbol_resolver.cpp",
        "-o", exe)], check=True)
    script = f"d=$(mktemp -d) && cp '{wsl_path(exe)}' $d/ && chmod +x $d/curl_test && $d/curl_test; r=$?; rm -rf $d; exit $r"
    rc = subprocess.run(["wsl", "-e", "bash", "-c", script]).returncode
    print("libcurl test:", "PASS" if rc == 0 else f"FAIL (exit code {rc})")
    return rc


if __name__ == "__main__":
    raise SystemExit(main())
