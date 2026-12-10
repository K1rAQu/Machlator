#!/usr/bin/env python3
"""Compiles the network upscaler's compute shaders (runtime/graphics/nn/shaders/*.comp) into SPIR-V word lists
(<name>.spv.inc, included by runtime/graphics/nn/nn_vk.cpp) and validates them with spirv-val.

    nn_conv_dot.spv.inc    nn_conv.comp with NN_DOT (OpSDot, needs shaderIntegerDotProduct; SPIR-V for Vulkan 1.3)
    nn_conv_plain.spv.inc  nn_conv.comp without it (Vulkan 1.1)
    nn_conv_ref.spv.inc    nn_conv_ref.comp: the 0.1.88 kernel, the bit-for-bit reference of the self-check (Vulkan 1.1)
    nn_check.spv.inc       nn_check.comp: counts differing words of two tensors (Vulkan 1.1)
    nn_pack.spv.inc        nn_io.comp with NN_PACK
    nn_apply.spv.inc       nn_io.comp with NN_APPLY

Run after any change of those .comp files; the .spv.inc files are part of the source tree. After a change of
nn_conv.comp / nn_conv_ref.comp also run tests/test_nn/run_nn_conv_test.py.
"""

from __future__ import annotations

import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import host_load  # noqa: E402
import toolchain  # noqa: E402

SRC = Path(__file__).resolve().parents[1] / "runtime" / "graphics" / "nn" / "shaders"

BUILDS = [
    ("nn_conv_dot", "nn_conv.comp", ["-DNN_DOT"], "vulkan1.3"),
    ("nn_conv_plain", "nn_conv.comp", [], "vulkan1.1"),
    ("nn_conv_ref", "nn_conv_ref.comp", [], "vulkan1.1"),
    ("nn_check", "nn_check.comp", [], "vulkan1.1"),
    ("nn_pack", "nn_io.comp", ["-DNN_PACK"], "vulkan1.1"),
    ("nn_apply", "nn_io.comp", ["-DNN_APPLY"], "vulkan1.1"),
]


def main() -> int:
    host_load.be_gentle()
    tc = toolchain.find()
    glslc = tc.shader_tool("glslc")
    val = tc.shader_tool("spirv-val")
    with tempfile.TemporaryDirectory() as tmp:
        for name, src, defs, env in BUILDS:
            spv = Path(tmp) / f"{name}.spv"
            subprocess.run([str(glslc), "-fshader-stage=compute", f"--target-env={env}", "-O", *defs, str(SRC / src),
                            "-o", str(spv)], check=True)
            subprocess.run([str(val), "--target-env", env, str(spv)], check=True)
            data = spv.read_bytes()
            words = [int.from_bytes(data[i:i + 4], "little") for i in range(0, len(data), 4)]
            lines = [",".join(f"0x{w:08x}" for w in words[j:j + 4]) for j in range(0, len(words), 4)]
            (SRC / f"{name}.spv.inc").write_text(",\n".join(lines) + "\n", encoding="ascii", newline="\n")
            print(f"{name}: {len(data)} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
