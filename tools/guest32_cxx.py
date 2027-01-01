"""The C++ libraries of 32-bit (i386) Mac programs: they were a part of macOS until 10.14, no NDK makes i386 Mac code, and
nothing else of the system runs as the program's own code (runtime/x86/guest32.cpp).

    python tools/guest32_cxx.py [folder with the packages] [--check]

Result: android-app/src/main/assets/x86_32/*.dylib, committed, so that every build has them; a build only compares them with the
SHA-256 below and does not make them. They come out of two binary packages of MacPorts (https://packages.macports.org/libgcc15/
and /libcxx/), looked for in .deps/guest32-cxx or in the folder MACHLATOR_GUEST32_CXX names; nothing is downloaded here. Each
package is checked against its SHA-256; only the files named below are read out of it, and of a file for several processors only
its i386 part is kept. Nothing else is changed in them. --check: compares the packages' files with the committed ones.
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
RESULT = ROOT / "android-app" / "src" / "main" / "assets" / ASSETS
FILES = {
    "libstdc++.6.dylib": "3a8658d3e53216b6ca96f3ee2bd14dd303427e0d884615ea8df3f6d8ebf255c1",
    "libgcc_s.1.dylib": "fd8de8b7e03701af7df8776b67473c4bdfa8ab3e53bb08a0ab20346f55da5237",
    "libgcc_s.1.1.dylib": "425fee2a2efade32648e9b5372fe23af11d0834a51f999df762d57b4a2c76e33",
    "libgcc_ehs.1.1.dylib": "bf625e35e53a771510bc115386e1deb980fcebbee3547e7cc83822c9fc55991f",
    "libc++.1.dylib": "1f624e7fe5afab8f5c8216203fbd7dc3e58b2e964af8b18218a91b2f517f1915",
    "libc++abi.dylib": "50288d33d28161e7d6801a9c4edfd5052192b14178628247c23a6f6f0220a87f",
}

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


def libraries(folder: Path = RESULT) -> dict[str, bytes]:
    """The libraries by their file names, each compared with its SHA-256."""
    out = {}
    for name, digest in FILES.items():
        file = folder / name
        if not file.is_file() or hashlib.sha256(out.setdefault(name, file.read_bytes())).hexdigest() != digest:
            raise SystemExit(f"guest32_cxx: {file} is missing or is not the one recorded in tools/guest32_cxx.py")
    return out


def from_packages(folder: Path = FOLDER) -> dict[str, bytes]:
    """The i386 libraries out of the packages in the folder."""
    out: dict[str, bytes] = {}
    for package, digest, inner, names in PACKAGES:
        file = folder / package
        if not file.is_file():
            raise SystemExit(f"guest32_cxx: no {file}")
        data = file.read_bytes()
        if hashlib.sha256(data).hexdigest() != digest:
            raise SystemExit(f"guest32_cxx: {file} does not match its recorded SHA-256")
        if inner:
            data = _members(data, [inner], package)[0]
        for name, content in zip(names, _members(data, names, package)):
            leaf = name.rsplit("/", 1)[1]
            out[leaf] = _i386(content, leaf)
    return out


def write(to: Path) -> dict[str, bytes]:
    """Puts them into a folder for the tests, which holds nothing else afterwards."""
    found = libraries()
    to.mkdir(parents=True, exist_ok=True)
    for old in to.iterdir():
        old.unlink()
    for name, data in found.items():
        (to / name).write_bytes(data)
    return found


def check_apk(assets: Path) -> None:
    """The build's: the assets that go into the APK have all of them, or there is no APK."""
    found = libraries(assets / ASSETS)
    print(f"C++ libraries for 32-bit programs inside ({sum(map(len, found.values())) / (1 << 20):.1f} MiB)")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("folder", nargs="?", type=Path, default=FOLDER)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    made = from_packages(args.folder)
    if args.check:
        same = made == libraries()
        print("the committed files are those of the packages" if same else "the committed files are NOT those of the packages")
        return 0 if same else 1
    RESULT.mkdir(parents=True, exist_ok=True)
    for name, data in made.items():
        (RESULT / name).write_bytes(data)
        print(f'{len(data):9d}  {name}  {hashlib.sha256(data).hexdigest()}{"" if FILES.get(name) == hashlib.sha256(data).hexdigest() else "  <- put it into FILES"}')
    return 0


if __name__ == "__main__":
    sys.exit(main())
