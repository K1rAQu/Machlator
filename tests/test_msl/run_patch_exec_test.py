#!/usr/bin/env python3
"""Draws patches with exec_draw/patch_exec.metal, whose vertex function reads attributes of the whole patch, on this PC's
graphics card (tests/test_shaders/draw_exec.c): the vertex and the control stage are the ones a pipeline generates
(runtime/graphics/metal/metal_tess.cpp), and what the function gets is compared with the buffers' contents, format by format,
on words and inside them. Several patches are drawn over one another from a number on: the last one is seen.

Says so and passes without a graphics card.

    python tests/test_msl/run_patch_exec_test.py
"""

import random
import struct
import subprocess
import sys

import run_draw_exec_test as draws
import run_msl_bench
from run_stage_in_exec_test import FORMATS, read

WORK = run_msl_bench.ROOT / "work" / "msl_bench" / "patch_exec"
START, PATCHES, PAGE = 2, 3, 4096  # the one seen is START + PATCHES - 1
SEEN = START + PATCHES - 1

# What each layout gives the attributes 1, 2, 3 and 5: float4, uint2, float, int3 as (format, buffer, offset), and the buffers'
# strides. A buffer that is not there keeps the first element for all patches.
LAYOUTS = [
    ("on words, one buffer", {1: ("Float4", 1, 0), 2: ("UInt2", 1, 16), 3: ("Float1", 1, 24), 5: ("Int3", 1, 28)}, {1: 40}),
    ("small formats", {1: ("UCharN4", 2, 0), 2: ("UShort2", 2, 4), 3: ("Half2", 2, 8), 5: ("Char3", 2, 12)}, {2: 16}),
    ("buffers past the eighth", {1: ("Half4", 9, 0), 2: ("UChar2", 14, 4), 3: ("ShortN2", 9, 8), 5: ("Short3", 14, 8)}, {9: 12, 14: 16}),
    ("packed", {1: ("UInt1010102N", 1, 0), 2: ("UInt1", 1, 4), 3: ("CharN2", 1, 8), 5: ("Short2", 1, 12)}, {1: 16}),
    ("packed, signed", {1: ("Int1010102N", 1, 0), 2: ("UChar4", 1, 4), 3: ("UShortN2", 1, 8), 5: ("Int1", 1, 12)}, {1: 16}),
    ("BGRA, integers as floats", {1: ("UChar4N_BGRA", 1, 0), 2: ("UInt2", 1, 4), 3: ("Short2", 1, 12), 5: ("Int2", 1, 16)}, {1: 24}),
    ("inside words", {1: ("Half4", 1, 2), 2: ("UShort2", 1, 10), 3: ("UChar2", 1, 15), 5: ("Short3", 1, 17)}, {1: 23}),
    ("words at odd bytes", {1: ("Float4", 1, 1), 2: ("UInt2", 1, 17), 3: ("Float1", 1, 25), 5: ("Int3", 1, 29)}, {1: 41}),
    ("one element for all", {1: ("Float3", 1, 0), 2: ("UInt2", 1, 16), 3: ("Float1", 1, 24), 5: ("Int3", 1, 28)}, {}),
    ("nothing described", {}, {}),
]


def main() -> int:
    if sys.platform != "win32":
        print("runs on Windows only (draw_exec.c): not run")
        return 0
    WORK.mkdir(parents=True, exist_ok=True)
    bench, exe, validate = draws.tools(WORK)
    if exe is None:
        return 1
    module = lambda name: WORK / f"patch_exec.{name}@none.spv"
    rnd, bad, ran = random.Random(29), 0, 0
    for name, layout, strides in LAYOUTS:
        data = bytearray(rnd.randrange(256) for _ in range(65536))
        struct.pack_into("<2048H", data, 15 * PAGE, *([0x3C00] * 2048))  # every factor is 1
        for patch in range(8):  # only the last patch covers the target with what it reads; the earlier ones do too, and lose
            struct.pack_into("<12f", data, patch * 48, -1, 1, 0.5, 1, 3, 1, 0.5, 1, -1, -3, 0.5, 1)
        config, want = [], {}
        for loc in (1, 2, 3, 5):
            whole = loc in (2, 5)
            if loc not in layout:
                config.append(f"{loc}.0.0.0.0.0.0.0")
                want[loc] = [0, 0, 0, 0]
                continue
            fmt, buffer, offset = layout[loc]
            n, kind, packed, code = FORMATS[fmt][:4]
            stride = strides.get(buffer, 0)
            at = buffer * PAGE + offset + SEEN * stride
            if code[-1] in "fe":  # numbers, not bits that may be none
                struct.pack_into(code, data, at, *(round(rnd.uniform(-1000, 1000), 2) for _ in range(n)))
            config.append(f"{loc}.{buffer}.{n}.{kind}.{packed}.{int(buffer not in strides)}.{offset}.{stride}")
            want[loc] = read(fmt, data, at)
            if whole:
                want[loc] = [int(v) for v in want[loc]]
        vs, tcs, tes, out = WORK / "vertex.spv", WORK / "control.spv", WORK / "linked.spv", WORK / "out.bin"
        r = subprocess.run([str(bench), "--tess", str(module("patch_v")), str(vs), str(tcs), *config], capture_output=True, text=True)
        if r.stdout.strip() != "domain 1 cps 3 inputs 2f int 24 sint 20":
            print(f"{name}: the function's inputs are '{r.stdout.strip()}' {r.stderr}")
            return 1
        (WORK / "data.bin").write_bytes(data)
        halves = lambda v: [v & 0xFFFF, v >> 16 & 0xFFFF]
        a, b, c, d = (want[k] for k in (1, 2, 3, 5))
        pixels = {"a_f": a, "b_f": halves(b[0]) + halves(b[1]), "c_f": [c[0], PATCHES - 1] + halves(d[2]), "d_f": halves(d[0]) + halves(d[1])}
        for fragment, pixel in pixels.items():
            subprocess.run([str(bench), "--link", str(module("patch_v")), str(module(fragment)), str(tes)], check=True, capture_output=True)
            bad += sum(not validate(p) for p in (vs, tcs, tes, module(fragment)))
            r = subprocess.run([str(exe), str(vs), str(module(fragment)), str(out), str(tcs), str(tes)], capture_output=True, text=True, timeout=60,
                               env={**draws.os.environ, "DATA": str(WORK / "data.bin"), "PATCHES": str(PATCHES), "PATCH_START": str(START)})
            if r.returncode == 3:
                print(f"no graphics card here: not run ({r.stderr.strip()})")
                return 1 if bad else 0
            ran += 1
            if r.returncode:
                bad += 1
                print(f"{name}, {fragment}: failed ({r.returncode}) {r.stderr.strip()}")
                continue
            got = struct.unpack(f"<{draws.SIDE ** 2 * 4}f", out.read_bytes())
            wrong = [got[i:i + 4] for i in range(0, len(got), 4) if any(not abs(g - w) <= 1e-6 * max(1, abs(w)) for g, w in zip(got[i:i + 4], pixel))]
            if wrong:
                bad += 1
                print(f"{name}, {fragment}: {len(wrong)} wrong pixels, the first {wrong[0]}, not {pixel}")
    print(f"patches: {ran} draws of {len(LAYOUTS)} layouts: " + ("FAILED" if bad else "PASSED"))
    return 1 if bad else 0


if __name__ == "__main__":
    raise SystemExit(main())