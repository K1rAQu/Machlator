#!/usr/bin/env python3
"""The memory picture of a standstill (runtime/game/memory_picture.hpp) written on this PC, through WSL, from a made-up 32-bit
memory, and read with tools/memory_picture.py: threads, their stacks, the pages reached from them, and none that cannot be read."""

from __future__ import annotations

import subprocess
import sys
from pathlib import Path, PureWindowsPath

ROOT = Path(__file__).resolve().parents[2]
WORK = ROOT / "work" / "memory_picture_test"
sys.path.insert(0, str(ROOT / "tools"))
from memory_picture import Picture  # noqa: E402

PROGRAM = r"""
#include "game/memory_picture.hpp"
#include <map>
using namespace machlator::game;
static std::map<uint32_t, std::vector<uint32_t>> g_pages;
static uint32_t& at(uint32_t a) {
    auto& p = g_pages[a & ~4095u];
    p.resize(1024);
    return p[(a & 4095) / 4];
}
static size_t read(void* to, uint32_t from, size_t n) {
    const auto it = g_pages.find(from);
    if (it == g_pages.end() || n != 4096) return 0;
    std::memcpy(to, it->second.data(), n);
    return n;
}
int main(int, char** argv) {
    std::vector<PictureThread> t(2);
    t[0].tid = 7; std::strcpy(t[0].name, "main"); t[0].gpr[4] = 0xbffff010; t[0].count = 2; t[0].calls[0] = 0x1234; t[0].calls[1] = 0x5678;
    t[1].tid = 8; std::strcpy(t[1].name, "worker"); t[1].gpr[4] = 0xfffff000;  // the last page there is
    at(0xbffff020) = 0x00a00104;  // an object, which points to another
    at(0xbffff024) = 0x00dead00;  // a place that cannot be read
    at(0xbffff028) = 5;           // a number
    at(0x00a00108) = 0x00b00ffc;
    at(0x00b00ffc) = 0x0badcafe;
    at(0xfffff100) = 0x00c00000;
    at(0x00c00000) = 0x11223344;
    at(0x00d00000) = 1;           // nobody points there
    const size_t all = write_memory_picture(argv[1], t, read, 100), few = write_memory_picture(argv[2], t, read, 3);
    return all == 5 && few == 3 && write_memory_picture("/nowhere/at/all", t, read, 3) == 0 ? 0 : 1;
}
"""


def wsl_path(p: Path) -> str:
    w = PureWindowsPath(p)
    return "/mnt/" + w.drive[0].lower() + "/" + "/".join(w.parts[1:])


def main() -> int:
    WORK.mkdir(parents=True, exist_ok=True)
    (WORK / "t.cpp").write_text(PROGRAM, encoding="utf-8", newline="\n")
    d = wsl_path(WORK)
    script = f"set -e\ng++ -std=c++20 -O1 -Wall -Wextra -fsanitize=address,undefined -I{wsl_path(ROOT)}/runtime {d}/t.cpp -o /tmp/mlr_picture\n" \
             f"/tmp/mlr_picture {d}/all.bin {d}/few.bin\nrm /tmp/mlr_picture"
    if subprocess.run(["wsl", "-e", "bash", "-c", script]).returncode:
        print("FAILED: the program")
        return 1
    p, few = Picture(WORK / "all.bin"), Picture(WORK / "few.bin")
    checks = {
        "threads": [(t["tid"], t["name"], t["calls"]) for t in p.threads] == [(7, "main", [0x1234, 0x5678]), (8, "worker", [])],
        "registers": p.threads[0]["registers"]["esp"] == 0xBFFFF010,
        "an object of an object": p.word(p.word(0xBFFFF020) + 4) == 0x00B00FFC and p.word(0x00B00FFC) == 0x0BADCAFE,
        "the last page": p.word(0xFFFFF100) == 0x00C00000 and p.word(0x00C00000) == 0x11223344,
        "what nobody points to": p.word(0x00D00000) is None and p.word(0x00DEAD00) is None,
        "find": p.find(0x0BADCAFE) == [0x00B00FFC],
        "stacks first": set(few.pages) == {0xBFFFF000, 0xFFFFF000, 0x00A00000},
    }
    for name, good in checks.items():
        if not good:
            print("FAILED:", name)
    print(f"{len(checks)} checks, {sum(not g for g in checks.values())} failed")
    return 0 if all(checks.values()) else 1


if __name__ == "__main__":
    sys.exit(main())
