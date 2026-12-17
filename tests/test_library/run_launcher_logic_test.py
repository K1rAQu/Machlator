#!/usr/bin/env python3
"""PC test of the launcher's launch-script reading (LaunchScript.kt), per-store installed state (StoreInstalls.kt),
the library's keys (LibraryIds.kt), the words of the running-game notification (RunningGameNotice.kt) and the choice
of an update (AppRelease.kt).

Compiles the five Android-free sources with tests/test_library/LauncherLogicTest.kt and runs them on this machine's JVM.
No game files are read: the script samples are in the test. Run after any change of LaunchScript.kt, StoreInstalls.kt,
LibraryIds.kt, RunningGameNotice.kt or AppRelease.kt.

Usage: python tests/test_library/run_launcher_logic_test.py
Outputs go to work/test_launcher_logic/ (ignored by git).
"""
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import toolchain  # noqa: E402
import host_load  # noqa: E402

WORK = ROOT / "work" / "test_launcher_logic"
KT = ROOT / "android-app" / "src" / "main" / "kotlin" / "com" / "K1rAQu" / "Machlator"
SOURCES = [KT / "LaunchScript.kt", KT / "StoreInstalls.kt", KT / "LibraryIds.kt", KT / "RunningGameNotice.kt", KT / "AppRelease.kt",
           Path(__file__).resolve().parent / "LauncherLogicTest.kt"]


def main() -> int:
    host_load.be_gentle()
    tc = toolchain.find()
    if WORK.exists():
        shutil.rmtree(WORK)
    WORK.mkdir(parents=True)
    jar = WORK / "launcher_logic_test.jar"
    cmd = [str(tc.kotlinc), "-jvm-target", "17", "-nowarn", "-d", str(jar), *[str(s) for s in SOURCES]]
    print(">>", " ".join(cmd), flush=True)
    subprocess.run(cmd, check=True, env=tc.env())
    java = Path(tc.env()["JAVA_HOME"]) / "bin" / ("java.exe" if sys.platform == "win32" else "java")
    run = [str(java), "-cp", f"{jar}{';' if sys.platform == 'win32' else ':'}{tc.kotlin_stdlib}", "LauncherLogicTestKt"]
    print(">>", " ".join(run), flush=True)
    return subprocess.run(run).returncode


if __name__ == "__main__":
    sys.exit(main())
