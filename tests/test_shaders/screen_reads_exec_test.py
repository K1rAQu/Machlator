#!/usr/bin/env python3
"""Kernels that read a picture smaller than the screen texel by texel (graphics/metal/spirv_screen_reads.hpp), by their results.

A kernel of our own copies texture(0) into texture(1), one texel a thread, for every thread left of the screen's width, which
it takes from word 92 of its constants. It is translated, changed as the runtime changes the kernels a game's profile names,
and run on Mesa's software driver inside WSL (screen_reads_exec.c):
  - texture as large as the screen: the changed kernel writes what the unchanged one writes, every thread its own texel;
  - texture half as large: the unchanged kernel gets 0 outside the texture (the fault), the changed one the texel at the same
    place of the screen;
  - 853x480 for 1280x720: the same, with sizes that do not divide;
  - asked for with a word the kernel does not read: the module stays as it is.

Needs gcc, g++, libvulkan-dev and mesa-vulkan-drivers in WSL; without them the kernel is only translated.

    python tests/test_shaders/screen_reads_exec_test.py [a translated .spv ...]   (those are changed and validated too)
"""
import array
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parents[1] / "tools"))
import field_checks_exec_test as fields_test  # noqa: E402
import run_air_corpus as corpus  # noqa: E402
import toolchain  # noqa: E402
from local_ptr_phi_contract_test import PRELUDE, wrap_bitcode  # noqa: E402

KERNEL = PRELUDE + """
%scene = type { [96 x float] }
declare { <4 x float>, i8 } @air.read_texture_2d.v4f32(ptr addrspace(1) nocapture readonly, ptr addrspace(2), <2 x i32>, <2 x i32>, i32, i32)
declare void @air.write_texture_2d.v4f32(ptr addrspace(1) nocapture, <2 x i32>, <4 x float>, i32, i32)
declare ptr addrspace(2) @air.get_read_sampler()
declare i32 @air.convert.u.i32.f.f32(float)
define void @k(ptr addrspace(2) nocapture readonly align 4 dereferenceable(384) "air-buffer-no-alias" %scene, ptr addrspace(1) %in, ptr addrspace(1) %out, <3 x i32> %tid) {
entry:
  %x = extractelement <3 x i32> %tid, i64 0
  %p = getelementptr inbounds %scene, ptr addrspace(2) %scene, i64 0, i32 0, i64 92
  %w = load float, ptr addrspace(2) %p, align 4
  %wi = tail call i32 @air.convert.u.i32.f.f32(float %w)
  %inside = icmp ugt i32 %wi, %x
  br i1 %inside, label %copy, label %end
copy:
  %xy = shufflevector <3 x i32> %tid, <3 x i32> undef, <2 x i32> <i32 0, i32 1>
  %s = tail call ptr addrspace(2) @air.get_read_sampler()
  %r = tail call { <4 x float>, i8 } @air.read_texture_2d.v4f32(ptr addrspace(1) nocapture readonly %in, ptr addrspace(2) %s, <2 x i32> %xy, <2 x i32> zeroinitializer, i32 0, i32 0)
  %v = extractvalue { <4 x float>, i8 } %r, 0
  tail call void @air.write_texture_2d.v4f32(ptr addrspace(1) nocapture %out, <2 x i32> %xy, <4 x float> %v, i32 0, i32 2)
  br label %end
end:
  ret void
}
!air.kernel = !{!0}
!0 = !{ptr @k, !1, !2}
!1 = !{}
!2 = !{!3, !5, !6, !7}
!3 = !{i32 0, !"air.buffer", !"air.buffer_size", i32 384, !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.struct_type_info", !4, !"air.arg_type_size", i32 384, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"Scene", !"air.arg_name", !"scene"}
!4 = !{i32 0, i32 4, i32 96, !"float", !"_m0"}
!5 = !{i32 1, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<float, sample>", !"air.arg_name", !"in"}
!6 = !{i32 2, !"air.texture", !"air.location_index", i32 1, i32 1, !"air.write", !"air.arg_type_name", !"texture2d<float, write>", !"air.arg_name", !"out"}
!7 = !{i32 3, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint3", !"air.arg_name", !"tid"}
"""
SIZES = (((96, 64), (96, 64)), ((48, 32), (96, 64)), ((853, 480), (1280, 720)))


def red(path: Path) -> list:
    return array.array("f", path.read_bytes())[0::4].tolist()


def expected(tex: tuple, screen: tuple, scaled: bool) -> list:
    out = []
    for y in range(screen[1]):
        ty = (2 * y + 1) * tex[1] // (2 * screen[1]) if scaled else y
        for x in range(screen[0]):
            tx = (2 * x + 1) * tex[0] // (2 * screen[0]) if scaled else x
            out.append(float(tx + 4096 * ty + 1) if tx < tex[0] and ty < tex[1] else 0.0)
    return out


def main() -> int:
    work = corpus.WORK / "screen_reads"
    in_dir = work / "in"
    in_dir.mkdir(parents=True, exist_ok=True)
    for old in in_dir.glob("*"):
        old.unlink()
    ll, bc = work / "k.ll", work / "k.bc"
    ll.write_text(KERNEL, encoding="utf-8")
    subprocess.run([str(toolchain.find().ndk_tool("llvm-as")), str(ll), "-o", str(bc)], check=True)
    name = "0000_cs_k_cs_abcdef0123456789"
    (in_dir / f"{name}.air.bc").write_bytes(wrap_bitcode(bc.read_bytes()))
    out = work / "out"
    out.mkdir(exist_ok=True)
    plain = out / f"{name}.spv"
    plain.unlink(missing_ok=True)
    res = subprocess.run([str(corpus.build()), str(in_dir), str(out)], capture_output=True, text=True)
    if not plain.is_file():
        print("FAILED: the kernel was not translated\n" + res.stdout + res.stderr)
        return 1
    if not shutil.which("wsl"):
        print("no WSL here: translated only")
        return 0
    posix, wsl = fields_test.posix, fields_test.wsl
    change, run = "/tmp/mlr_screen_reads_main", "/tmp/mlr_screen_reads_exec"
    r = wsl(f"g++ -std=c++20 -Wall -Wextra -O1 -o {change} '{posix(HERE)}/screen_reads_main.cpp' && "
            f"cc -O1 -o {run} '{posix(HERE)}/screen_reads_exec.c' -lvulkan")
    if r.returncode:
        print("no compiler with Vulkan in WSL: translated only\n" + r.stderr[:600])
        return 0
    bad, val = 0, corpus.find_spirv_val()

    def check(ok: bool, what: str) -> None:
        nonlocal bad
        print(("ok      " if ok else "FAILED  ") + what)
        bad += not ok

    def changed(spv: Path, word: int) -> tuple:
        to = work / (spv.stem[:40] + f"_{word}.spv")
        r = wsl(f"{change} '{posix(spv)}' '{posix(to)}' {word}")
        v = subprocess.run([str(val), "--target-env", "vulkan1.3", "--scalar-block-layout", str(to)], capture_output=True, text=True)
        return to, r.stdout.strip() if r.returncode == 0 else f"exit {r.returncode}", v.returncode == 0, v.stdout + v.stderr

    scaled, count, valid, why = changed(plain, 92)
    check(count == "1" and valid, f"the kernel's read is changed ({count}), the module is valid {why[:300]}")
    same, count, valid, why = changed(plain, 17)
    check(count == "0" and same.read_bytes() == plain.read_bytes(), "asked for with a word it does not read: left as it is")
    for tex, screen in SIZES:
        for spv, is_scaled in ((plain, False), (scaled, True)):
            got = work / "picture.bin"
            got.unlink(missing_ok=True)
            r = wsl(f"CONST0=92:{screen[0]},93:{screen[1]} VK_DRIVER_FILES=$(ls /usr/share/vulkan/icd.d/lvp_icd*.json | head -1) {run} "
                    f"'{posix(spv)}' '{posix(got)}' {tex[0]} {tex[1]} {screen[0]} {screen[1]} 8 8 {(screen[0] + 7) // 8} {(screen[1] + 7) // 8}")
            have = red(got) if r.returncode == 0 and got.is_file() else []
            want = expected(tex, screen, is_scaled)
            wrong = sum(a != b for a, b in zip(have, want)) if len(have) == len(want) else -1
            check(wrong == 0, f"texture {tex[0]}x{tex[1]}, screen {screen[0]}x{screen[1]}, {'changed' if is_scaled else 'as written'}: "
                  f"{wrong} texels differ, {sum(v == 0 for v in have)} read outside {r.stderr[:200]}")
    for path in sys.argv[1:]:
        _, count, valid, why = changed(Path(path), 92)
        check(count not in ("", "0") and valid, f"{Path(path).name[:40]}: {count} reads changed {why[:300]}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
