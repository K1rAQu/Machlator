#!/usr/bin/env python3
"""PC test of the launcher's save export / import (SaveArchive.kt) and of the Files-app view of the saves (SavesTree.kt).

Compiles the Android-free source with tests/test_library/SaveArchiveTest.kt and runs it on this machine's JVM. All
files are made by the test; no game's files are read. Run after any change of SaveArchive.kt.

Usage: python tests/test_library/run_save_archive_test.py
Outputs go to work/test_save_archive/ (ignored by git).
"""
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import toolchain  # noqa: E402
import host_load  # noqa: E402

WORK = ROOT / "work" / "test_save_archive"
KT = ROOT / "android-app" / "src" / "main" / "kotlin" / "com" / "K1rAQu" / "Machlator"
SOURCES = [KT / "SaveArchive.kt", KT / "SavesTree.kt", Path(__file__).resolve().parent / "SaveArchiveTest.kt"]


def main() -> int:
    host_load.be_gentle()
    tc = toolchain.find()
    if WORK.exists():
        shutil.rmtree(WORK)
    WORK.mkdir(parents=True)
    jar = WORK / "save_archive_test.jar"
    cmd = [str(tc.kotlinc), "-jvm-target", "17", "-nowarn", "-d", str(jar), *[str(s) for s in SOURCES]]
    print(">>", " ".join(cmd), flush=True)
    subprocess.run(cmd, check=True, env=tc.env())
    java = Path(tc.env()["JAVA_HOME"]) / "bin" / ("java.exe" if sys.platform == "win32" else "java")
    run = [str(java), "-cp", f"{jar}{';' if sys.platform == 'win32' else ':'}{tc.kotlin_stdlib}", "SaveArchiveTestKt",
           str(WORK / "files")]
    print(">>", " ".join(run), flush=True)
    return subprocess.run(run).returncode


if __name__ == "__main__":
    sys.exit(main())
