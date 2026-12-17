#!/usr/bin/env python3
"""Build (zig c++) and run the test of the SPIR-V disk cache (shader_cache_test.cpp)."""
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run_air_corpus as corpus  # noqa: E402  (the translator's source list)

WORK = corpus.ROOT / "work" / "shader_cache_test"


def main() -> int:
    WORK.mkdir(parents=True, exist_ok=True)
    exe = WORK / "shader_cache_test.exe"
    sources = [corpus.ROOT / "tests" / "test_shaders" / "shader_cache_test.cpp"] + corpus.SOURCES[1:]
    cmd = ["zig", "c++", "-target", "x86_64-windows-gnu", "-std=c++20", "-O1", "-g0", "-w",
           "-I", str(corpus.ROOT / "runtime")] + [str(s) for s in sources] + ["-o", str(exe)]
    print(">>", " ".join(cmd[:8]), "...", flush=True)
    subprocess.run(cmd, check=True)
    return subprocess.run([str(exe), str(WORK / "cache")]).returncode


if __name__ == "__main__":
    sys.exit(main())
