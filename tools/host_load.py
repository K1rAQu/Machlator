"""Keeps the PC responsive while builds and long test runs work: below-normal priority and half the logical cores.

The heavy scripts (tools/build_apk.py, tests/test_shaders/run_shader_regression.py) call be_gentle() first. On Windows
the script's own process drops to BELOW_NORMAL_PRIORITY_CLASS, which every compiler, linker and validator it starts
inherits (a child of a below-normal or idle process gets its class); elsewhere the process is niced. worker_count()
is the parallelism they use: half the logical cores, at least one.
"""

from __future__ import annotations

import os
import sys

_BELOW_NORMAL_PRIORITY_CLASS = 0x00004000
_done = False


def be_gentle() -> None:
    global _done
    if _done or os.environ.get("MACHLATOR_FULL_SPEED") == "1":
        return
    _done = True
    try:
        if sys.platform == "win32":
            import ctypes

            k32 = ctypes.windll.kernel32
            k32.SetPriorityClass(k32.GetCurrentProcess(), _BELOW_NORMAL_PRIORITY_CLASS)
        else:
            os.nice(10)
    except Exception as e:  # never stop a build over this
        print(f"(host_load: could not lower the priority: {e})")


def worker_count() -> int:
    if os.environ.get("MACHLATOR_FULL_SPEED") == "1":
        return max(1, (os.cpu_count() or 4) - 1)
    return max(1, (os.cpu_count() or 2) // 2)


# 2026-12-07: the PC froze (hard reset) while the shader regression ran 4 translators and up to 16 validators beside a
# game that held 6 of the 16 GB. Heavy steps now wait for free memory first.
MIN_FREE_MB = int(os.environ.get("MACHLATOR_MIN_FREE_MB", "3072"))

# The JVM tools (kotlinc, d8, apksigner) get a capped heap instead of a quarter of the RAM each.
JAVA_OPTS = "-Xmx1536m -XX:TieredStopAtLevel=1 -XX:CICompilerCount=2"


def available_mb() -> int | None:
    """Memory the system can hand out now (free + standby), in MiB; None where it cannot be read."""
    try:
        if sys.platform == "win32":
            import ctypes

            class MEMORYSTATUSEX(ctypes.Structure):
                _fields_ = [("dwLength", ctypes.c_ulong), ("dwMemoryLoad", ctypes.c_ulong),
                            ("ullTotalPhys", ctypes.c_ulonglong), ("ullAvailPhys", ctypes.c_ulonglong),
                            ("ullTotalPageFile", ctypes.c_ulonglong), ("ullAvailPageFile", ctypes.c_ulonglong),
                            ("ullTotalVirtual", ctypes.c_ulonglong), ("ullAvailVirtual", ctypes.c_ulonglong),
                            ("ullAvailExtendedVirtual", ctypes.c_ulonglong)]

            st = MEMORYSTATUSEX()
            st.dwLength = ctypes.sizeof(st)
            if not ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(st)):
                return None
            return int(st.ullAvailPhys // (1024 * 1024))
        with open("/proc/meminfo", encoding="ascii") as f:
            for line in f:
                if line.startswith("MemAvailable:"):
                    return int(line.split()[1]) // 1024
    except Exception:
        return None
    return None


def wait_for_ram(what: str, need_mb: int | None = None, max_wait_s: int = 3600) -> None:
    """Waits (polling every 15 s, at most max_wait_s) until need_mb MiB are available, then lets the step start."""
    if os.environ.get("MACHLATOR_FULL_SPEED") == "1":
        return
    import time

    need = need_mb or MIN_FREE_MB
    waited = 0
    while True:
        avail = available_mb()
        if avail is None or avail >= need:
            if waited:
                print(f"(host_load: {avail} MiB free now, starting {what})", flush=True)
            return
        if waited == 0:
            print(f"(host_load: only {avail} MiB free, {what} needs {need}: waiting)", flush=True)
        if waited >= max_wait_s:
            raise SystemExit(f"host_load: still only {avail} MiB free after {waited} s, {what} not started")
        time.sleep(15)
        waited += 15
