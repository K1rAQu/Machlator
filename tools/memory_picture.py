#!/usr/bin/env python3
"""Reads a memory picture of a 32-bit program (runtime/game/memory_picture.hpp).

  python tools/memory_picture.py FILE threads                 every thread: registers, and where its functions are
  python tools/memory_picture.py FILE words ADDRESS [COUNT]   that many 32-bit words from there (64)
  python tools/memory_picture.py FILE find WORD               where a word stands in the picture
Addresses are the program's, in hexadecimal. As a module: Picture(path).word(address)."""

from __future__ import annotations

import struct
import sys
from pathlib import Path

PAGE = 4096
REGISTERS = ("eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi")
THREAD = struct.Struct("<I16s8II24I")


class Picture:
    def __init__(self, path: str | Path) -> None:
        data = Path(path).read_bytes()
        if data[:8] != b"MLRMEM32":
            raise ValueError("not a memory picture")
        count, pages = struct.unpack_from("<II", data, 8)
        at = 16
        self.threads = []
        for _ in range(count):
            tid, name, *rest = THREAD.unpack_from(data, at)
            at += THREAD.size
            self.threads.append({"tid": tid, "name": name.split(b"\0")[0].decode("utf-8", "replace"),
                                 "registers": dict(zip(REGISTERS, rest[:8])), "calls": rest[9:9 + rest[8]]})
        self.pages = {}
        for _ in range(pages):
            (address,) = struct.unpack_from("<I", data, at)
            self.pages[address] = data[at + 4:at + 4 + PAGE]
            at += 4 + PAGE

    def word(self, address: int) -> int | None:
        """The 32-bit word there; None: not in the picture."""
        page = self.pages.get(address & ~(PAGE - 1))
        if page is None or address % PAGE > PAGE - 4:
            return None
        return struct.unpack_from("<I", page, address % PAGE)[0]

    def find(self, word: int) -> list[int]:
        raw = struct.pack("<I", word)
        out = []
        for address, page in sorted(self.pages.items()):
            i = page.find(raw)
            while i >= 0:
                if i % 4 == 0:
                    out.append(address + i)
                i = page.find(raw, i + 1)
        return out


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    p = Picture(sys.argv[1])
    what, rest = sys.argv[2], [int(a, 16) for a in sys.argv[3:4]]
    if what == "threads":
        print(f"{len(p.threads)} threads, {len(p.pages)} pages")
        for t in p.threads:
            print(f"{t['tid']} '{t['name']}' " + " ".join(f"{k}={v:x}" for k, v in t["registers"].items()))
            print("    " + " < ".join(f"{c:x}" for c in t["calls"]))
    elif what == "words" and rest:
        for i in range(0, int(sys.argv[4]) if len(sys.argv) > 4 else 64, 4):
            row = [p.word(rest[0] + 4 * (i + k)) for k in range(4)]
            print(f"{rest[0] + 4 * i:08x}: " + " ".join("--------" if w is None else f"{w:08x}" for w in row))
    elif what == "find" and rest:
        for a in p.find(rest[0]):
            print(f"{a:x}")
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
