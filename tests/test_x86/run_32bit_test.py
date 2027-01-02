"""32-bit (i386) Mac programs on the PC: programs32/*.c and *.m, compiled by the NDK's clang for i386-apple-macosx, linked by
link32.py and run by runtime_bench (run_runtime_test.py builds it) in WSL's qemu-aarch64. Each program runs four times: as a
file of the time before Mac OS X 10.8 and as one of the time after, translated and interpreted.

usage: python tests/test_x86/run_32bit_test.py --out <folder of run_runtime_test.py> [program ...]
A program ends with "all passed" and the exit code 0, or it says what is wrong. insns32.c is one more: its lines have to be
those of the same instructions on the PC's own processor, for which it is built as a Linux program.

The programs in C++ (programs32/*.cpp) run with the library of GCC and with that of LLVM, which the APK carries
(tools/guest32_cxx.py). The headers are those of MacPorts' package for the one, which is left out when that package is not on this
PC, and the NDK's for the other, both over programs32/c_library.h. unwind32_test.c looks at the unwind tables of the same files.
"""
import argparse
import hashlib
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tarfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / "tools"))
import guest32_cxx  # noqa: E402
NDK = pathlib.Path(os.environ.get("ANDROID_NDK_BIN") or pathlib.Path(os.environ["LOCALAPPDATA"]) / "Android" / "Sdk" / "ndk" /
                   "26.3.11579264" / "toolchains" / "llvm" / "prebuilt" / "windows-x86_64" / "bin")
FLAGS = ["--target=i386-apple-macosx10.6", "-w", "-O1", "-fblocks", "-ffreestanding", "-fno-builtin", "-nostdinc", "-I", str(HERE / "programs32")]
CXX_FLAGS = ["--target=i386-apple-macosx10.6", "-w", "-O1", "-nostdinc", "-nostdinc++", "-fno-stack-protector"]
SYSTEM_HEADERS = ("assert ctype errno fenv inttypes locale math nl_types pthread sched signal stdint stdio stdlib string time unistd "
                  "wchar wctype xlocale").split()
INTERPRETER = "OCERZ_INTERP_LO=0x1000 OCERZ_INTERP_HI=0xffffffff"


def wsl(path):
    path = pathlib.Path(path).resolve()
    return f"/mnt/{path.drive[0].lower()}{path.as_posix()[2:]}"


def build(source, folder, kind):
    folder.mkdir(parents=True, exist_ok=True)
    obj, exe = folder / (source.stem + ".o"), folder / f"{source.stem}_{kind}"
    subprocess.run([NDK / "clang.exe", *FLAGS, "-c", source, "-o", obj], check=True)
    subprocess.run([sys.executable, HERE / "link32.py", obj, exe, *(["--new"] if kind == "new" else [])], check=True)
    return exe


def cxx_headers(out):
    """include folders for the two C++ libraries, by the names link32.py has for them"""
    if (out / "include32").is_dir():
        shutil.rmtree(out / "include32")
    system, site, gnu = (out / "include32" / n for n in ("system", "llvm", "gnu"))
    for folder in (system, site):
        folder.mkdir(parents=True)
    for name in SYSTEM_HEADERS:
        (system / f"{name}.h").write_text('#include "c_library.h"\n')
    (site / "__config_site").write_text("#pragma once\n#define _LIBCPP_ABI_VERSION 1\n#define _LIBCPP_ABI_NAMESPACE __1\n"
                                        "#define _LIBCPP_HAS_NO_VENDOR_AVAILABILITY_ANNOTATIONS\n#define _LIBCPP_ENABLE_ASSERTIONS_DEFAULT 0\n")
    base = [system, HERE / "programs32", next((NDK.parent / "lib" / "clang").iterdir()) / "include"]
    found = {}
    package, digest = (guest32_cxx.FOLDER / guest32_cxx.PACKAGES[0][0]), guest32_cxx.PACKAGES[0][1]
    if package.is_file() and hashlib.sha256(package.read_bytes()).hexdigest() == digest:
        inside = "opt/local/include/gcc/c++/"
        with tarfile.open(package) as tar:
            for m in tar:
                name = m.name.removeprefix("./")
                if name.startswith(inside) and m.isfile() and ".." not in name:
                    to = gnu / name[len(inside):]
                    to.parent.mkdir(parents=True, exist_ok=True)
                    to.write_bytes(tar.extractfile(m).read())
        # a file stream has Apple's layout, which the inline functions of these headers do not know: the library's are called
        found["gnu"] = ["-std=gnu++98", "-D_GLIBCXX_USE_CXX11_ABI=0", "-fno-inline", gnu, gnu / "i386-apple-darwin10", *base]
    found["llvm"] = ["-std=gnu++11", site, NDK.parent / "sysroot" / "usr" / "include" / "c++" / "v1", *base]
    return {k: [x for f in v for x in (["-isystem", f] if isinstance(f, pathlib.Path) else [f])] for k, v in found.items()}


def build_cxx(source, folder, kind, library, headers):
    """old: frames with a frame pointer, described in __eh_frame; new: without one, in __unwind_info where it has a form for them"""
    folder.mkdir(parents=True, exist_ok=True)
    obj = folder / f"{source.stem}_{library}_{kind}.o"
    subprocess.run([NDK / "clang++.exe", *CXX_FLAGS, *headers, *(["-fomit-frame-pointer"] if kind == "new" else []), "-c", source, "-o", obj],
                   check=True)
    for exe, more in ((obj.with_suffix(""), ["--unwind=alone"]), (folder / f"{obj.stem}_tables", ["--unwind=beside"])):
        subprocess.run([sys.executable, HERE / "link32.py", obj, exe, f"--cxx={library}", *(["--new", *more] if kind == "new" else [])],
                       check=True)
    return obj.with_suffix("")


def unwind_tables(out, files):
    exe = out / "unwind32_test"
    subprocess.run([NDK / "clang.exe", "--target=aarch64-linux-android31", "-static", "-O1", "-w", "-march=armv8.2-a+lse+rcpc", "-std=gnu11",
                    "-I", HERE.parents[1] / "runtime" / "third_party" / "aarchx" / "include", HERE / "unwind32_test.c", "-o", exe], check=True)
    r = subprocess.run(["wsl", "-e", "bash", "-c", f"~/x86/qemu/usr/bin/qemu-aarch64 '{wsl(exe)}' " + " ".join(f"'{wsl(f)}'" for f in files)],
                       capture_output=True)
    print(r.stdout.decode("utf-8", "replace").rstrip())
    return r.returncode != 0


def run(bench, exe, env, *arguments):
    r = subprocess.run(["wsl", "-e", "bash", "-c", f"cd '{wsl(exe.parent)}' && OCERZ_JIT_CODE_MB=64 "
                        f"OCERZ_GUEST32_ROOT='{wsl(bench.parent / 'guest32')}' {env} timeout 120 "
                        f"~/x86/qemu/usr/bin/qemu-aarch64 '{wsl(bench)}' ./{' '.join([exe.name, *arguments])}"], capture_output=True)
    return r.returncode, r.stdout.decode("utf-8", "replace").splitlines(), r.stderr.decode("utf-8", "replace").splitlines()


def instructions(bench, folder):
    """The registers, flags and memory after each instruction, against the PC's processor; how many ways were wrong."""
    source = HERE / "insns32.c"
    exe = build(source, folder, "old")
    native = folder / "insns32_linux"
    subprocess.run([NDK / "clang.exe", "--target=i686-linux-gnu", "-O1", "-ffreestanding", "-fno-builtin", "-fno-pic", "-nostdlib", "-static",
                    "-fuse-ld=lld", "-w", source, "-o", native], check=True)
    want = subprocess.run(["wsl", "-e", wsl(native)], capture_output=True).stdout.decode().splitlines()
    if not want or want[-1] != "end":
        print(f"FAILED  insns32: the PC's processor did not finish it ({len(want)} lines)")
        return 1
    bad = 0
    for how, env in (("translated", ""), ("interpreted", INTERPRETER)):
        code, got, said = run(bench, exe, env)
        wrong = [(a, b) for a, b in zip(want, got + [""] * len(want)) if a != b]
        names = list(dict.fromkeys(a.split(" ")[0] for a, _ in wrong))
        print(f"{'FAILED' if wrong else 'passed'}  insns32, {how}: {len(want) - 1 - len(wrong)} of {len(want) - 1} lines as the processor's"
              + (f"; not {' '.join(names)}" if wrong else ""))
        if wrong:
            bad += 1
            shown = {}
            for a, b in wrong:
                if shown.setdefault(a.split(" ")[0], 0) < 2:
                    shown[a.split(" ")[0]] += 1
                    fields = [f"{i}: {x} not {y}" for i, (x, y) in enumerate(zip(a.split(" "), b.split(" ") + ["-"] * 30)) if x != y]
                    print("   ", *a.split(" ")[:2], *fields[:4])
            if len(got) < len(want):
                print(f"exit code {code}", *said[-12:], sep="\n")
    return bad


def reports(bench, folder):
    """What is said of a program that ends by a fault: the functions of its own by the file and the offset. (In interpreted
    code the report begins one function too late: it takes the interpreter for a function the program called.)"""
    exe = build(HERE / "crash32.c", folder, "old")
    symbols = subprocess.run([NDK / "llvm-nm.exe", "-n", folder / "crash32.o"], capture_output=True, text=True).stdout
    sections = subprocess.run([NDK / "llvm-objdump.exe", "-h", exe], capture_output=True, text=True).stdout
    text = next(int(l.split()[3], 16) for l in sections.splitlines() if " __text " in l) - 0x1000  # from the file's header
    places = {l.split()[2]: text + int(l.split()[0], 16) for l in symbols.splitlines() if len(l.split()) == 3 and l.split()[1] in "tT"}
    bad = 0
    for what, arguments, functions in (("in its own code", [], ["_look", "_compare", "the runtime", "_main"]),
                                       ("in the runtime", ["runtime"], ["_measure", "_main"])):
        code, _, said = run(bench, exe, "", *arguments)
        of = []
        for line in said:
            if line.startswith(("  32-bit program at ", "  by ")):
                _, _, offset = line.partition("crash32_old+0x")
                of.append(next((n for n, a in sorted(places.items(), key=lambda p: -p[1]) if a <= int(offset, 16)), "?") if offset
                          else "the runtime" if line == "  by called by the runtime" else line)
        good = code == 3 and of[:len(functions)] == functions
        bad += not good
        print(f"{'passed' if good else 'FAILED'}  the report of a fault {what}: {' < '.join(of) or 'nothing'}")
        if not good:
            print(f"exit code {code}", *said[-25:], sep="\n")
    return bad


def order_check(bench, folder):
    """Which loads and stores are emitted as ordered ones, with the rest of the program's in order and without."""
    names = ("frame_only", "shared_only", "other_base", "kept_one", "after_kept")
    bad = 0
    for kind in ("old", "new"):
        exe = build(HERE / "programs32" / "order.c", folder, kind)
        # one load more than the program's in each: a return loads where it goes on (jit.c, emit_ind_exit) in order
        for order, want in (("0", ((1, 0), (3, 2), (2, 1), (3, 2), (2, 1))), ("1", ((1, 0), (1, 0), (1, 0), (3, 2), (1, 0)))):
            code, lines, said = run(bench, exe, f"OCERZ_ORDER_LOG=1 MACHLATOR_X86_ORDER={order}")
            at = {l.split()[1]: int(l.split()[2], 16) for l in lines if l.startswith("AT ")}
            last = {}  # a block is made anew when the second thread comes, and when it is run often
            for l in said:
                if m := re.search(r"ORDER (0x[0-9a-f]+): \d+ instructions, (\d+) loads and (\d+) stores", l):
                    last[int(m[1], 16)] = (int(m[2]), int(m[3]))
            got = [last.get(at.get(n, 0)) for n in names]
            good = code == 0 and got == list(want)
            bad += not good
            print(f"{'passed' if good else 'FAILED'}  order, {kind} file, MACHLATOR_X86_ORDER={order}: "
                  + ", ".join(f"{n} {g}" for n, g in zip(names, got)) + ("" if good else f"; wanted {want}, exit code {code}"))
    return bad


def beside(exe):
    """The same program with a C++ library of its own, in a folder beside it, as games bring theirs."""
    own = exe.parent / "beside"
    (own / "b").mkdir(parents=True, exist_ok=True)
    shutil.copyfile(exe.parents[1] / "guest32" / "libstdc++.6.dylib", own / "b" / "c.dylib")
    before, after = b"/usr/lib/libstdc++.6.dylib\0", b"@executable_path/b/c.dylib\0"
    data = exe.read_bytes()
    assert len(before) == len(after) and data.count(before) == 1
    (own / exe.name).write_bytes(data.replace(before, after))
    return own / exe.name


def main():
    args = argparse.ArgumentParser()
    args.add_argument("--out", required=True)
    args.add_argument("programs", nargs="*")
    args = args.parse_args()
    out = pathlib.Path(args.out).resolve()
    bench = out / "runtime_bench"
    if not bench.exists():
        sys.exit(f"{bench} is missing: run_runtime_test.py --out {out} --build-only nothing")
    bad = 0
    if not args.programs or "insns32" in args.programs:
        bad += instructions(bench, out / "programs32")
    if not args.programs or "crash32" in args.programs:
        bad += reports(bench, out / "programs32")

    if not args.programs or "order" in args.programs:
        bad += order_check(bench, out / "programs32")

    def check(exe, name):
        wrong = 0
        for how, env in (("translated", ""), ("interpreted", INTERPRETER)):
            code, lines, said = run(bench, exe, env)
            good = code == 0 and "all passed" in lines
            wrong += not good
            print(f"{'passed' if good else 'FAILED'}  {name}, {how}: {sum(l.startswith('ok ') for l in lines)} checks", flush=True)
            if not good:
                print("\n".join(l for l in lines if not l.startswith("ok ")), f"exit code {code}")
                print("\n".join(said[-20:]))
        return wrong

    def wanted(suffixes):
        return sorted(p for p in (HERE / "programs32").glob("*.*") if p.suffix in suffixes and (not args.programs or p.stem in args.programs))
    for source in wanted((".c", ".m")):
        for kind in ("old", "new"):
            bad += check(build(source, out / "programs32", kind), f"{source.stem}, {kind} file")
    in_cxx = wanted((".cpp",))
    if in_cxx:
        libraries = guest32_cxx.write(out / "guest32")
        headers = cxx_headers(out)
        if "gnu" not in headers:
            print(f"left out: {', '.join(p.stem for p in in_cxx)} with GCC's library, no {guest32_cxx.PACKAGES[0][0]} in {guest32_cxx.FOLDER}")
        files = [out / "guest32" / n for n in libraries if n in ("libc++.1.dylib", "libc++abi.dylib", "libgcc_ehs.1.1.dylib")]
        for source in in_cxx:
            for library in headers:
                for kind in ("old", "new"):
                    exe = build_cxx(source, out / "programs32", kind, library, headers[library])
                    bad += check(exe, f"{source.stem}, {library}, {kind} file")
                    if (source.stem, library, kind) == ("cxx_throw", "gnu", "old"):
                        bad += check(beside(exe), f"{source.stem}, its library beside it")
                files.append(exe.with_name(exe.name + "_tables"))
        if files:
            bad += unwind_tables(out, files)
    return bad != 0


if __name__ == "__main__":
    sys.exit(main())
