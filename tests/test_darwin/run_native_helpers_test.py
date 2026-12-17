#!/usr/bin/env python3
"""Builds self-contained helpers of the runtime for the phone (arm64) and runs them over adb:

  fork_in_place_test      runtime/darwin/fork_in_place.hpp: fork() whose child's part runs in the same thread
  steam_sem_compat_test   runtime/frameworks/steam_sem_compat.hpp: named semaphores for Valve's Steam client
  vsync_pacer_test        runtime/frameworks/vsync_pacer.hpp: display link ticks on the panel's refreshes
  thread_placement_test   runtime/darwin/thread_placement_logic.hpp: cores and clock for the frame threads
  wake_chain_test         runtime/darwin/darwin_sync.cpp: who wakes a semaphore's sleepers, under load

None needs a game or the rest of the runtime. Without a phone on adb the tests are only built (the build itself
checks that they compile for arm64); the sources also run on a Linux PC:
  g++ -std=c++20 -O2 -fno-omit-frame-pointer -pthread tests/test_darwin/fork_in_place_test.cpp && ./a.out

Usage: python tests/test_darwin/run_native_helpers_test.py [--build-only]
Outputs go to work/native_helpers_test/ (ignored by git).
"""

from __future__ import annotations

import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TEST_DIR = Path(__file__).resolve().parent
WORK = ROOT / "work" / "native_helpers_test"

sys.path.insert(0, str(ROOT / "tools"))
import toolchain  # noqa: E402

TESTS = ["fork_in_place_test", "steam_sem_compat_test", "vsync_pacer_test", "thread_placement_test", "wake_chain_test"]


def run(cmd: list[str | Path]) -> None:
    str_cmd = [str(c) for c in cmd]
    print(">>", " ".join(str_cmd), flush=True)
    subprocess.run(str_cmd, check=True)


def main() -> int:
    tc = toolchain.find()
    clangxx = tc.ndk_wrapper("aarch64-linux-android34-clang++")
    if WORK.exists():
        shutil.rmtree(WORK)
    WORK.mkdir(parents=True)
    for name in TESTS:
        # The runtime's own code generation: optimised, frame pointers kept (fork_in_place follows them).
        run([clangxx, "-std=c++20", "-O2", "-fno-omit-frame-pointer", "-Wall", "-Wextra", "-static-libstdc++",
             TEST_DIR / f"{name}.cpp", "-o", WORK / name])
    if "--build-only" in sys.argv[1:]:
        print("built for arm64; not run (--build-only)")
        return 0
    adb = tc.adb
    devices = subprocess.run([str(adb), "devices"], capture_output=True, text=True).stdout.splitlines()[1:]
    if not any(line.strip().endswith("device") for line in devices):
        print("built for arm64; no phone on adb, so the tests were not run")
        return 0
    remote = "/data/local/tmp/mlr_native_helpers"
    run([adb, "shell", f"rm -rf {remote} && mkdir -p {remote}"])
    failed = 0
    for name in TESTS:
        run([adb, "push", WORK / name, f"{remote}/{name}"])
        rc = subprocess.run([str(adb), "shell", f"chmod 755 {remote}/{name} && {remote}/{name}"]).returncode
        failed += 1 if rc else 0
    run([adb, "shell", f"rm -rf {remote}"])
    print("native helpers: OK" if not failed else f"native helpers: FAILED ({failed})")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
