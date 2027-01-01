"""The C++ libraries of 32-bit (i386) Mac programs, for the APK: they were a part of macOS until 10.14, no NDK makes i386 Mac
code, and nothing else of the system runs as the program's own code (runtime/x86/guest32.cpp).

    python tools/guest32_cxx.py [folder with the packages] [--out folder]

They come out of two binary packages of MacPorts, which have to lie in .deps/guest32-cxx or in the folder MACHLATOR_GUEST32_CXX
names. NOTHING IS DOWNLOADED here: a build without the packages makes an APK whose 32-bit games in C++ do not start, and says
so. Each package is checked against its SHA-256; only the files named below are read out of it, and of a file for several
processors only its i386 part is kept. Nothing else is changed in them.
"""
from __future__ import annotations

import argparse
import hashlib
import io
import os
import struct
import sys
import tarfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FOLDER = Path(os.environ.get("MACHLATOR_GUEST32_CXX") or
              Path(os.environ.get("MACHLATOR_DEPS_DIR", ROOT / ".deps")) / "guest32-cxx").resolve()
ASSETS = "x86_32"  # the folder of the APK's assets; IntelGames.kt puts its files where the runtime reads them

# package, SHA-256, an archive inside of it, the files taken out. GCC's: GPL-3.0 with the GCC Runtime Library Exception 3.1;
# LLVM's: MIT or the University of Illinois' licence (THIRD_PARTY_NOTICES.md).
GCC = "opt/local/lib/libgcc/"
PACKAGES = [
    ("libgcc15-15.3.0_0+stdlib_flag.darwin_10.i386.tbz2", "dfd0a2124f7e774221559fabb7d853c6632b163e43109ce759a0b628daa82835", None,
     [GCC + "libstdc++.6.dylib", GCC + "libgcc_s.1.dylib", GCC + "libgcc_s.1.1.dylib", GCC + "libgcc_ehs.1.1.dylib"]),
    ("libcxx-5.0.1_5+emulated_tls+universal.darwin_10.i386-x86_64.tbz2",
     "2a1fc50fd469ab7aa2e4efe11574e7590fad186265b83bdc2f3e2ee9ae11e243", "opt/local/var/system_roots/libcxx-5.0.1-5.tgz",
     ["usr/lib/libc++.1.dylib", "usr/lib/libc++abi.dylib"]),
]


def _members(data: bytes, names: list[str], where: str) -> list[bytes]:
    found: dict[str, bytes] = {}
    with tarfile.open(fileobj=io.BytesIO(data)) as tar:
        for m in tar:
            name = m.name.removeprefix("./").lstrip("/")
            if name in names and m.isfile():
                found[name] = tar.extractfile(m).read()
    missing = [n for n in names if n not in found]
    if missing:
        raise SystemExit(f"guest32_cxx: {where} has no {', '.join(missing)}")
    return [found[n] for n in names]


def _i386(data: bytes, name: str) -> bytes:
    if data[:4] == b"\xca\xfe\xba\xbe":
        for i in range(struct.unpack_from(">I", data, 4)[0]):
            cpu, _, offset, size, _ = struct.unpack_from(">5I", data, 8 + 20 * i)
            if cpu == 7:
                data = data[offset:offset + size]
                break
    if struct.unpack_from("<2I", data) != (0xFEEDFACE, 7):
        raise SystemExit(f"guest32_cxx: {name} has no i386 code")
    return data


def libraries(folder: Path = FOLDER) -> dict[str, bytes]:
    """The i386 libraries by their file names, of the packages that are in the folder; {} when there are none."""
    out: dict[str, bytes] = {}
    for package, digest, inner, names in PACKAGES:
        file = folder / package
        if not file.is_file():
            continue
        data = file.read_bytes()
        if hashlib.sha256(data).hexdigest() != digest:
            raise SystemExit(f"guest32_cxx: {file} does not match its recorded SHA-256")
        if inner:
            data = _members(data, [inner], package)[0]
        for name, content in zip(names, _members(data, names, package)):
            leaf = name.rsplit("/", 1)[1]
            out[leaf] = _i386(content, leaf)
    return out


def write(to: Path, folder: Path = FOLDER) -> dict[str, bytes]:
    """Puts them into a folder, which holds nothing else afterwards; without packages there is no folder."""
    found = libraries(folder)
    if to.is_dir():
        for old in to.iterdir():
            old.unlink()
    if found:
        to.mkdir(parents=True, exist_ok=True)
        for name, data in found.items():
            (to / name).write_bytes(data)
    elif to.is_dir():
        to.rmdir()
    return found


def for_apk(assets: Path) -> None:
    found = write(assets / ASSETS)
    if len(found) == sum(len(p[3]) for p in PACKAGES):
        print(f"C++ libraries for 32-bit programs inside ({sum(map(len, found.values())) / (1 << 20):.1f} MiB)")
    else:
        print(f"C++ libraries for 32-bit programs: {', '.join(found) or 'none'}; 32-bit games in C++ will not all start "
              f"(put the packages named in tools/guest32_cxx.py into {FOLDER})")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("folder", nargs="?", type=Path, default=FOLDER)
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()
    found = write(args.out, args.folder) if args.out else libraries(args.folder)
    for name, data in found.items():
        print(f"{len(data):9d}  {name}")
    print(f"{sum(map(len, found.values())):9d}  in all" if found else f"no packages in {args.folder}")
    return 0 if found else 1


if __name__ == "__main__":
    sys.exit(main())
