#!/usr/bin/env python3
"""PC test of the paths of storage volumes (StoragePaths.kt): phone, memory card, USB drive.

Run after any change of StoragePaths.kt.

Usage: python tests/test_library/run_storage_paths_test.py
Outputs go to work/test_storage_paths/ (ignored by git).
"""
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import toolchain  # noqa: E402
import host_load  # noqa: E402

WORK = ROOT / "work" / "test_storage_paths"
KT = ROOT / "android-app" / "src" / "main" / "kotlin" / "com" / "K1rAQu" / "Machlator"
SOURCES = [KT / "StoragePaths.kt", Path(__file__).resolve().parent / "StoragePathsTest.kt"]


def main() -> int:
    host_load.be_gentle()
    tc = toolchain.find()
    if WORK.exists():
        shutil.rmtree(WORK)
    WORK.mkdir(parents=True)
    jar = WORK / "storage_paths_test.jar"
    subprocess.run([str(tc.kotlinc), "-jvm-target", "17", "-nowarn", "-d", str(jar), *[str(s) for s in SOURCES]],
                   check=True, env=tc.env())
    java = Path(tc.env()["JAVA_HOME"]) / "bin" / ("java.exe" if sys.platform == "win32" else "java")
    sep = ";" if sys.platform == "win32" else ":"
    return subprocess.run([str(java), "-cp", f"{jar}{sep}{tc.kotlin_stdlib}", "StoragePathsTestKt"]).returncode


if __name__ == "__main__":
    sys.exit(main())
