#!/usr/bin/env python3
"""Writes runtime/profiles/cp2077/cp2077_sites.inc: where the Cyberpunk 2077 profile patches and reads the game's code,
as signatures that find the same code in another store's build (Epic, Steam), which is linked in another order.

    python tools/cp2077_signatures.py <Cyberpunk2077 of the GOG 2.5.0 build>       (only read)

A signature holds no code of the game: per block its length, one anchor word, which words address something relative to
themselves (they differ between builds) and a hash of the other words. Every block is checked to occur exactly once in
the GOG executable. Words are masked as follows: ADRP / ADR / B / BL keep the opcode (and the register), ADD / LDR / STR
whose base register an ADRP of the block has just set keep all but the 12-bit offset.
"""

from __future__ import annotations

import bisect
import struct
import sys
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "runtime" / "profiles" / "cp2077" / "cp2077_sites.inc"
GOG_SIZE = 164383488

# name, first and last offset (image base = 0) the profile uses in this block
BLOCKS = [
    ("memory pools", 0x0000EE28, 0x0000EEAC),
    ("engine watchdog report", 0x03C567CC, 0x03C567F8),
    ("config system creation", 0x012C3F30, 0x012C3F78),
    ("config bool setter", 0x00F9654C, 0x00F9656C),
    ("config float setter", 0x00F9163C, 0x00F9166C),
    ("config int setter", 0x0104E490, 0x0104E4C0),
    ("device capabilities: ray tracing", 0x03A71D20, 0x03A71D24),
    ("device capabilities: frame interpolation", 0x03A71DAC, 0x03A71DB8),
    ("frame generation accessor", 0x03A73618, 0x03A7362C),
    ("frame generation present loop", 0x03A969A8, 0x03A969CC),
    ("FSR 3 manager: reset", 0x043959F8, 0x043959FC),
    ("FSR 3 manager: upscale", 0x04395B40, 0x04395B94),
    ("FSR 3 manager: prepare", 0x04397800, 0x04397858),
    ("renderer global", 0x0458C6B4, 0x0458C6B8),
    ("FSR 3 start-up check", 0x0458C880, 0x0458C898),
    ("frame generation mode accessor", 0x04606C68, 0x04606C70),
    ("upscaler formula 1", 0x047BD4D0, 0x047BD4D4),
    ("upscaler formula 2", 0x047C03E4, 0x047C03E8),
    ("preset change", 0x047BF864, 0x047BF87C),
    ("first run: FSR 3 quality", 0x047C2B48, 0x047C2B88),
    ("first run: upscaler", 0x047C2BE0, 0x047C2C14),
    ("first run: frame generation", 0x047C2C6C, 0x047C2C98),
    ("texture quality", 0x047D46BC, 0x047D4794),
    ("preset mapping", 0x047D73D4, 0x047D7414),
    ("telemetry callback", 0x0160B704, 0x0160B77C),
    ("Wwise spatial gate", 0x00498FF4, 0x00499040),
]
MIN_WORDS = 12


def load_commands(data: np.ndarray):
    head = data[:65536].tobytes()
    n, off = struct.unpack_from("<I", head, 16)[0], 32
    text_end, starts = 0, (0, 0)
    for _ in range(n):
        cmd, size = struct.unpack_from("<II", head, off)
        if cmd == 0x19 and head[off + 8:off + 24].rstrip(b"\0") == b"__TEXT":
            q = off + 72  # __text is the first section
            addr, length = struct.unpack_from("<QQ", head, q + 32)
            text_begin, text_end = addr - 0x100000000, addr - 0x100000000 + length
        if cmd == 0x26:  # LC_FUNCTION_STARTS
            starts = struct.unpack_from("<II", head, off + 8)
        off += size
    return text_begin, text_end, starts


def function_starts(data: np.ndarray, where: tuple[int, int]) -> list[int]:
    raw, out, addr, i = data[where[0]:where[0] + where[1]].tobytes(), [], 0, 0
    while i < len(raw):
        v = shift = 0
        while True:
            b = raw[i]
            i += 1
            v |= (b & 0x7F) << shift
            shift += 7
            if not b & 0x80:
                break
        if v == 0:
            break
        addr += v
        out.append(addr)
    return out


def masks_of(words: list[int]) -> list[int]:
    """Kept bits of every word."""
    out, pages = [], set()
    for w in words:
        rd, rn = w & 31, (w >> 5) & 31
        if w & 0x1F000000 == 0x10000000:  # ADR / ADRP
            out.append(0x9F00001F)
            pages.add(rd)
            continue
        if w & 0x7C000000 == 0x14000000:  # B / BL
            out.append(0xFC000000)
            if w >> 31:
                pages = {r for r in pages if r >= 19}
            continue
        add = w & 0xFFC00000 == 0x91000000
        mem = w & 0x3B000000 == 0x39000000
        masked = (add or mem) and rn in pages
        out.append(0xFFC003FF if masked else 0xFFFFFFFF)
        load_store = w & 0x0A000000 == 0x08000000
        branch = w & 0x1C000000 == 0x14000000
        if not branch and not (load_store and not w >> 22 & 1):  # what writes a register ends its page address
            pages.discard(rd)
    return out


def fnv(words: list[int], masks: list[int]) -> int:
    h = 0xCBF29CE484222325
    for w, m in zip(words, masks):
        h = ((h ^ (w & m)) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def main() -> int:
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    data = np.memmap(sys.argv[1], dtype=np.uint8, mode="r")
    if len(data) != GOG_SIZE:
        raise SystemExit(f"not the GOG 2.5.0 executable ({len(data)} bytes)")
    begin, end, fs = load_commands(data)
    funcs = function_starts(data, fs)
    text = np.frombuffer(data[:end], dtype="<u4")
    first = begin // 4

    def matches(words, masks):
        # candidates by the rarest fully kept word, then all words
        best = None
        for i, (w, m) in enumerate(zip(words, masks)):
            if m == 0xFFFFFFFF:
                pos = np.nonzero(text[first:] == w)[0] + first - i
                if best is None or len(pos) < len(best[1]):
                    best = (i, pos)
        if best is None:
            return -1, []
        pos = best[1]
        pos = pos[(pos >= first) & (pos + len(words) <= len(text))]
        for i, (w, m) in enumerate(zip(words, masks)):
            pos = pos[(text[pos + i] & m) == (w & m)]
        return best[0], pos

    lines, bad = [], 0
    for name, lo, hi in BLOCKS:
        k = bisect.bisect_right(funcs, lo) - 1
        f_lo, f_hi = funcs[k], (funcs[k + 1] if k + 1 < len(funcs) else end)
        a, b = lo, hi + 4
        if b > f_hi:
            raise SystemExit(f"{name}: crosses a function boundary at {f_hi:#x}")
        while True:
            words = [int(x) for x in text[a // 4:b // 4]]
            # masks from the function's start, so that a page register set before the block is known
            lead = (a - f_lo) // 4
            masks = masks_of([int(x) for x in text[f_lo // 4:b // 4]])[lead:]
            anchor, pos = matches(words, masks)
            if len(pos) == 1 and (len(words) >= MIN_WORDS or (a == f_lo and b == f_hi)):
                break
            if a == f_lo and b == f_hi:
                break
            a, b = max(f_lo, a - 4), min(f_hi, b + 4)
        ok = len(pos) == 1
        bad += not ok
        n_masked = sum(m != 0xFFFFFFFF for m in masks)
        print(f"{'ok ' if ok else 'BAD'} {name}: {a:#x}..{b:#x} ({len(words)} words, {n_masked} relative), "
              f"{len(pos)} match(es); function {f_lo:#x}..{f_hi:#x}")
        kinds = {0xFFFFFFFF: 0, 0x9F00001F: 1, 0xFC000000: 2, 0xFFC003FF: 3}
        rel = ", ".join(f"{{{i}, {kinds[m]}}}" for i, m in enumerate(masks) if m != 0xFFFFFFFF)
        lines.append(f'    {{"{name}", 0x{a:08x}, {len(words)}, {anchor}, 0x{words[anchor]:08x}u, '
                     f"0x{fnv(words, masks):016x}ULL,\n     {{{rel}}}}},")
    if bad:
        raise SystemExit(f"{bad} block(s) without a unique signature: nothing written")
    OUT.write_text("// Written by tools/cp2077_signatures.py from the GOG 2.5.0 executable; do not edit.\n"
                   "// name, GOG offset, words, anchor index, anchor word, hash of the kept bits, {word, kind of its mask}\n"
                   + "\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    print(f"{OUT}: {len(lines)} blocks")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
