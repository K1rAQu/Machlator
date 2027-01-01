#!/usr/bin/env python3
"""Tests of small native pieces that need no phone, each a program of its own, built with zig c++ and run on this PC:
jni_text_test.cpp (android-app/src/main/cpp/jni_text.hpp), callback_gate_test.cpp (runtime/frameworks/callback_gate.hpp),
movie_planes_test.cpp (runtime/frameworks/movie_planes.hpp).
These need a Linux system: g++, through WSL on Windows: image_decode_test.cpp (runtime/frameworks/image_decode.cpp),
tests/test_darwin/net_interfaces_test.cpp (runtime/darwin/net_interfaces.hpp), own_memory_test.cpp (runtime/core/own_memory.hpp)
and steam_add_ons_test.cpp (runtime/frameworks/steam_bridge.cpp with a made-up Steam client, steam_add_ons_client.cpp).

    python tests/test_frameworks/run_small_pieces_test.py
"""

from __future__ import annotations

import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
WORK = ROOT / "work" / "small_pieces_test"
TESTS = ["jni_text_test.cpp", "callback_gate_test.cpp", "movie_planes_test.cpp"]


ON_LINUX = [
    "g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined tests/test_frameworks/image_decode_test.cpp "
    "runtime/frameworks/image_decode.cpp -ldl -o $d/t\n"
    "ASAN_OPTIONS=allocator_may_return_null=1 $d/t\n",
    "g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Iruntime tests/test_darwin/net_interfaces_test.cpp -o $d/t\n"
    "$d/t\n",
    "for f in address,undefined thread; do\n"
    "g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=$f -Iruntime tests/test_frameworks/own_memory_test.cpp -o $d/t && $d/t\n"
    "done\n",
    "g++ -std=c++20 -O1 -g -Wall -Wextra -shared -fPIC tests/test_frameworks/steam_add_ons_client.cpp -o $d/steamclient.so\n"
    "g++ -std=c++20 -O1 -g -Wall -Wextra -Iruntime -Iruntime/third_party tests/test_frameworks/steam_add_ons_test.cpp "
    "runtime/frameworks/steam_bridge.cpp -ldl -o $d/t\n"
    "$d/t $d\n",
]


def linux_failed(commands: str) -> bool:
    here = ROOT.as_posix()
    if sys.platform == "win32":
        here = f"/mnt/{here[0].lower()}{here[2:]}"
    script = f"set -e; d=$(mktemp -d); trap 'rm -rf $d' EXIT; cd '{here}'\n" + commands
    shell = ["wsl", "-e", "bash", "-s"] if sys.platform == "win32" else ["bash", "-s"]
    return subprocess.run(shell, input=script.encode()).returncode != 0


def main() -> int:
    zig = shutil.which("zig")
    if not zig:
        raise SystemExit("zig not found")
    WORK.mkdir(parents=True, exist_ok=True)
    failed = 0
    for name in TESTS:
        exe = WORK / (Path(name).stem + (".exe" if sys.platform == "win32" else ""))
        subprocess.run([zig, "c++", "-std=c++20", "-O1", "-Wall", "-Wextra", "-I", str(ROOT / "runtime"),
                        "-I", str(ROOT / "android-app" / "src" / "main" / "cpp"),
                        str(ROOT / "tests" / "test_frameworks" / name), "-o", str(exe)], check=True)
        failed += subprocess.run([str(exe)]).returncode != 0
    failed += sum(linux_failed(c) for c in ON_LINUX)
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
