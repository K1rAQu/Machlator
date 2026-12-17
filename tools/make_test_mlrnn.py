#!/usr/bin/env python3
"""Writes a test FSR 4 package (.mlrnn, format: runtime/graphics/nn/nn_vk.hpp) with random weights, for checking the
runtime's loader and the network's speed on the phone (install it through launcher -> Components -> FSR 4).

    python tools/make_test_mlrnn.py out.mlrnn [--strength-zero] [--seed N]

The architecture is the benchmark's: 4->16 s2; 16->32 s2; 32->32; 32->32; up+concat T1->16; up+concat T0->8; 1x1 8->4.
--strength-zero writes all-zero weights and bias in the last layer, so the picture stays FSR 3.1's exactly.
Random weights only: no trained weights are made or shipped by this tool.
"""

from __future__ import annotations

import argparse
import random
import struct
import sys
from pathlib import Path

NONE = 0xFFFFFFFF
TENSORS = [(4, 1, 1 / 127), (16, 2, 1 / 32), (32, 4, 1 / 32), (32, 4, 1 / 32), (32, 4, 1 / 32),
           (16, 2, 1 / 32), (8, 1, 1 / 32), (4, 1, 1 / 32)]
LAYERS = [(0, NONE, 1, 3, 2, 1), (1, NONE, 2, 3, 2, 1), (2, NONE, 3, 3, 1, 1), (3, NONE, 4, 3, 1, 1),
          (4, 1, 5, 3, 1, 1), (5, 0, 6, 3, 1, 1), (6, NONE, 7, 1, 1, 0)]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("out", type=Path)
    ap.add_argument("--strength-zero", action="store_true")
    ap.add_argument("--seed", type=int, default=1)
    a = ap.parse_args()
    rnd = random.Random(a.seed)
    name = b"test (random weights)"
    out = bytearray(b"MLRNN01\0" + struct.pack("<III", 1, len(TENSORS), len(LAYERS)) + name.ljust(64, b"\0"))
    for ch, div, scale in TENSORS:
        out += struct.pack("<IIf", ch, div, scale)
    for in0, in1, o, k, stride, relu in LAYERS:
        out += struct.pack("<7I", in0, in1, o, k, stride, relu, 0)
    for i, (in0, in1, o, k, _, _) in enumerate(LAYERS):
        cin = TENSORS[in0][0] + (TENSORS[in1][0] if in1 != NONE else 0)
        cout = TENSORS[o][0]
        zero = a.strength_zero and i == len(LAYERS) - 1
        fan = k * k * cin
        out += bytes(0 if zero else rnd.randint(-127, 127) & 0xFF for _ in range(cout * fan))
        out += struct.pack(f"<{cout}f", *([0.0 if zero else 1 / (73 * fan ** 0.5)] * cout))
        out += struct.pack(f"<{cout}f", *([0.0] * cout))
    a.out.write_bytes(out)
    print(f"{a.out}: {len(out)} bytes, {len(TENSORS)} tensors, {len(LAYERS)} layers")
    return 0


if __name__ == "__main__":
    sys.exit(main())
