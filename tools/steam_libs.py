#!/usr/bin/env python3
"""EXPERIMENTAL (branch experimental/steam): the third-party Java libraries of the launcher's Steam client.

JavaSteam (MIT, https://github.com/Longi94/JavaSteam) with everything it needs at run time, and Bouncy Castle for its
cryptography. The list is what Gradle resolved for in.dragonbra:javasteam:1.8.0 and javasteam-depotdownloader:1.8.0 on
2026-12-06; versions are pinned, and each file is checked against the SHA-256 recorded then (of the file Maven Central
served that day). The files go to .deps/steam_libs (ignored by git) and from there into the APK's dex.

Run on its own to fetch and check them:  python tools/steam_libs.py
"""
from __future__ import annotations

import hashlib
import os
import sys
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEPS = Path(os.environ.get("MACHLATOR_DEPS_DIR", ROOT / ".deps")).resolve() / "steam_libs"
MAVEN = "https://repo1.maven.org/maven2"

# (group, artifact, version, file, bytes, sha256)
LIBS = [
    ("com.google.protobuf", "protobuf-java", "4.31.1", "protobuf-java-4.31.1.jar", 1873183, "d60dfe7c68a0d38a248cca96924f289dc7e1966a887ee7cae397701af08575ae"),
    ("com.squareup.okhttp3", "okhttp-coroutines", "5.3.2", "okhttp-coroutines-5.3.2.jar", 7037, "44371091a9a5821f58cc8149781f5f8a05691dc562fa3f96775f4310e6aa277e"),
    ("com.squareup.okhttp3", "okhttp-jvm", "5.3.2", "okhttp-jvm-5.3.2.jar", 868403, "c771f48075b763f6c322055e21129a94b7de4c1faf3f8f58ace320b0c9517a30"),
    ("com.squareup.okio", "okio-jvm", "3.16.4", "okio-jvm-3.16.4.jar", 383010, "2196b993cd34dbbd919e7e01f57a4781b58bee80f86106163e287c20343a96a7"),
    ("in.dragonbra", "javasteam", "1.8.0", "javasteam-1.8.0.jar", 16294791, "9ea43dba7bba3f7d8d4a689c62ca5dd986f2910ebb5556de3465bd5430de0721"),
    ("in.dragonbra", "javasteam-depotdownloader", "1.8.0", "javasteam-depotdownloader-1.8.0.jar", 223493, "ad85caa5f30e453e3cbc534611b304bd93264c8a413b86b0854a814e667a53c4"),
    ("io.ktor", "ktor-client-cio-jvm", "3.3.3", "ktor-client-cio-jvm-3.3.3.jar", 115969, "f07dc1b330fd8900b584d2101c41ae5a8652da8a13c0a26754203ef30ef811c0"),
    ("io.ktor", "ktor-client-core-jvm", "3.3.3", "ktor-client-core-jvm-3.3.3.jar", 894439, "6c403b39cac342892839c251275cc441b27c7f194983b9226cb46bc3a44259f9"),
    ("io.ktor", "ktor-client-websockets-jvm", "3.3.3", "ktor-client-websockets-jvm-3.3.3.jar", 1897, "aa073b8a48f5e57af1759a12fd65eb9d277f23f597ca6014b3c2ae75332d7f4e"),
    ("io.ktor", "ktor-events-jvm", "3.3.3", "ktor-events-jvm-3.3.3.jar", 6383, "0d786a12576309dedc16f9a2ff464016d51cfc1fe20d7890912200ff2abce0ea"),
    ("io.ktor", "ktor-http-cio-jvm", "3.3.3", "ktor-http-cio-jvm-3.3.3.jar", 125764, "ff43508bf8fcc179bf672ac6e5e058f8010a62adf944a1e0cf0982b6657e064f"),
    ("io.ktor", "ktor-http-jvm", "3.3.3", "ktor-http-jvm-3.3.3.jar", 416171, "7f70cf5011d9cbafc0a2cc8dc51943e47aea5b25d6fb20b2dfb8b5dc6d591085"),
    ("io.ktor", "ktor-io-jvm", "3.3.3", "ktor-io-jvm-3.3.3.jar", 286875, "c1bead8c0a2218456a3b7c2bdfea79ac1395ad5b20f2c502a7f39e35911b2710"),
    ("io.ktor", "ktor-network-jvm", "3.3.3", "ktor-network-jvm-3.3.3.jar", 198257, "f50c3898289c2bfb76aae862b4fa1b19de32e11ed5e3d8090b49eeb57ddf6626"),
    ("io.ktor", "ktor-network-tls-jvm", "3.3.3", "ktor-network-tls-jvm-3.3.3.jar", 199457, "dd5df7a441dce06f3f5b567b5590598bc4d2cf57793d85fb9a00b20e79ab8302"),
    ("io.ktor", "ktor-serialization-jvm", "3.3.3", "ktor-serialization-jvm-3.3.3.jar", 22934, "5a77106c9737f5abe3a13c41e567148eb9f3d7223fb2bc9613ec28175920fdf7"),
    ("io.ktor", "ktor-sse-jvm", "3.3.3", "ktor-sse-jvm-3.3.3.jar", 8383, "a87a8a0168671af46bdc762d9f345daca1ea8133a9c9d367334cc1e9b2c4ae2c"),
    ("io.ktor", "ktor-utils-jvm", "3.3.3", "ktor-utils-jvm-3.3.3.jar", 342783, "ad020bd9cd5cae0f5f5d743fc8786dfbffb9dc1d8efb76a6b1972b3578c81d7a"),
    ("io.ktor", "ktor-websocket-serialization-jvm", "3.3.3", "ktor-websocket-serialization-jvm-3.3.3.jar", 7234, "3fc9047c79ca3f174d86c37855ea846025d56341f7774addd1d369668fcb4f82"),
    ("io.ktor", "ktor-websockets-jvm", "3.3.3", "ktor-websockets-jvm-3.3.3.jar", 172115, "129cf6de3ee4ef12ad2a265acb932056eac9243ab6e5f053e8eb02e9cb14d894"),
    ("org.apache.commons", "commons-lang3", "3.20.0", "commons-lang3-3.20.0.jar", 713862, "69e5c9fa35da7a51a5fd2099dfe56a2d8d32cf233e2f6d770e796146440263f4"),
    ("org.bouncycastle", "bcprov-jdk18on", "1.83", "bcprov-jdk18on-1.83.jar", 8492458, "82cf3a2af766c3bc874f6d36b9f20a8b99a8f09762dc776e8a227a45d8daaafb"),
    ("org.jetbrains", "annotations", "23.0.0", "annotations-23.0.0.jar", 29371, "7b0f19724082cbfcbc66e5abea2b9bc92cf08a1ea11e191933ed43801eb3cd05"),
    ("org.jetbrains.kotlin", "kotlin-stdlib", "2.2.21", "kotlin-stdlib-2.2.21.jar", 1761445, "6558a3d233da56a20934b32159f9db5f86ed5816ef098f78a2c223dc6abb79dd"),
    ("org.jetbrains.kotlin", "kotlin-stdlib-jdk7", "2.2.21", "kotlin-stdlib-jdk7-2.2.21.jar", 945, "b785922f11e6d91a6dd1d75cb0aef1ce37b83f8de0e3a2139139dfb823bb8a2c"),
    ("org.jetbrains.kotlin", "kotlin-stdlib-jdk8", "2.2.21", "kotlin-stdlib-jdk8-2.2.21.jar", 951, "c62275c50ee591ca2f82c7ba42696b791600c25844f47e84bd9460302a0d5238"),
    ("org.jetbrains.kotlinx", "kotlinx-coroutines-core-jvm", "1.10.2", "kotlinx-coroutines-core-jvm-1.10.2.jar", 1479317, "5ca175b38df331fd64155b35cd8cae1251fa9ee369709b36d42e0a288ccce3fd"),
    ("org.jetbrains.kotlinx", "kotlinx-coroutines-slf4j", "1.10.2", "kotlinx-coroutines-slf4j-1.10.2.jar", 4383, "d65dee3cafa6f7bfaefedb493fc68b5c63abe750734fb8af92fac7a0d3101457"),
    ("org.jetbrains.kotlinx", "kotlinx-io-bytestring-jvm", "0.8.0", "kotlinx-io-bytestring-jvm-0.8.0.jar", 22535, "3da805e9da2ff3cb119f744dcd11de6a18e32a5b933518f17418ba5795cfa775"),
    ("org.jetbrains.kotlinx", "kotlinx-io-core-jvm", "0.8.0", "kotlinx-io-core-jvm-0.8.0.jar", 152882, "610770cc855edf1c57d9fcd7c69fd040af57adaf8834505f91805de680783d13"),
    ("org.jetbrains.kotlinx", "kotlinx-serialization-core-jvm", "1.9.0", "kotlinx-serialization-core-jvm-1.9.0.jar", 399128, "1f0afa172110e45a7231ef1b44ae8fd84c1ebaff96f3fc3ad68ef8c48120b59c"),
    ("org.jetbrains.kotlinx", "kotlinx-serialization-json-jvm", "1.9.0", "kotlinx-serialization-json-jvm-1.9.0.jar", 278414, "d94cc34cae39246a1af74fda63f9c4812ce12216ef641d5fa3bbbb539a6922d8"),
    ("org.slf4j", "slf4j-api", "2.0.17", "slf4j-api-2.0.17.jar", 69908, "7b751d952061954d5abfed7181c1f645d336091b679891591d63329c622eb832"),
    # Unpacking of downloaded chunks (JavaSteam leaves these two to the application). zstd-jni carries native code:
    # the .jar has it for desktop systems (the PC test), the .aar for Android (the APK).
    ("org.tukaani", "xz", "1.10", "xz-1.10.jar", 168569, "95c63c1a55b22dd6453890a419cc1a640f790bbf7d8ae82db1e30aefefb08888"),
    ("com.github.luben", "zstd-jni", "1.5.7-6", "zstd-jni-1.5.7-6.jar", 7404108, "8d6feb1da335f3ab13c584c613e23c7b3c61b392e37956872057baf8f0ca1d6f"),
    ("com.github.luben", "zstd-jni", "1.5.7-6", "zstd-jni-1.5.7-6.aar", 1143376, "7ceecc8bfc2f49817afc34965962c50b1c47ba5f60584e8a96efd4f813e46393"),
]
PC_ONLY = {"zstd-jni-1.5.7-6.jar"}
ANDROID_AAR = "zstd-jni-1.5.7-6.aar"
# Shown in the APK (assets/licenses/Steam-LIBRARIES.txt) beside the licence files the libraries carry themselves.
NOTICE = """Libraries of the experimental Steam client in this application, unmodified, from Maven Central:

JavaSteam 1.8.0 and its depot downloader (in.dragonbra) - MIT License - https://github.com/Longi94/JavaSteam
Bouncy Castle 1.83 (org.bouncycastle) - MIT License - https://www.bouncycastle.org/licence.html
Protocol Buffers 4.31.1 (com.google.protobuf) - BSD 3-Clause License - https://github.com/protocolbuffers/protobuf
SLF4J API 2.0.17 (org.slf4j) - MIT License - https://www.slf4j.org/license.html
XZ for Java 1.10 (org.tukaani) - BSD Zero Clause License - https://tukaani.org/xz/java.html
zstd-jni 1.5.7-6 with Zstandard (com.github.luben) - BSD 2-Clause License - https://github.com/luben/zstd-jni
Ktor 3.3.3 (io.ktor) - Apache License 2.0 - https://github.com/ktorio/ktor
OkHttp 5.3.2 and Okio 3.16.4 (com.squareup) - Apache License 2.0 - https://github.com/square
kotlinx.coroutines 1.10.2, kotlinx.serialization 1.9.0, kotlinx-io 0.8.0 (org.jetbrains.kotlinx) - Apache License 2.0
Apache Commons Lang 3.20.0 (org.apache.commons) - Apache License 2.0 - https://commons.apache.org/proper/commons-lang/

The text of the Apache License 2.0 is in Kotlin-Apache-2.0.txt; the other Steam-* files beside this one are the licence
and notice files found inside the libraries.
"""
# Not packed into the APK: the launcher is compiled against its own Kotlin standard library (the compiler's), and
# these are that library again or annotations nothing reads at run time.
NOT_IN_APK = {"kotlin-stdlib", "kotlin-stdlib-jdk7", "kotlin-stdlib-jdk8", "annotations"}


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def fetch(download: bool = True) -> list[Path]:
    """Every library, present and matching its checksum; downloads what is missing. Raises SystemExit otherwise."""
    DEPS.mkdir(parents=True, exist_ok=True)
    out = []
    for group, artifact, version, name, size, digest in LIBS:
        path = DEPS / name
        if not (path.is_file() and path.stat().st_size == size and sha256(path) == digest):
            if not download:
                raise SystemExit(f"steam_libs: {name} is missing or differs, and downloading is off")
            url = f"{MAVEN}/{group.replace('.', '/')}/{artifact}/{version}/{name}"
            print(f">> downloading {url}", flush=True)
            tmp = path.with_suffix(".part")
            req = urllib.request.Request(url, headers={"User-Agent": "machlator-build"})
            with urllib.request.urlopen(req) as r, open(tmp, "wb") as f:
                while block := r.read(1 << 20):
                    f.write(block)
            if sha256(tmp) != digest:
                tmp.unlink()
                raise SystemExit(f"steam_libs: {name} from {url} does not match its recorded SHA-256; nothing was kept")
            tmp.replace(path)
        out.append(path)
    return out


def for_pc(download: bool = True) -> list[Path]:
    """The class path of a PC test."""
    return [p for p in fetch(download) if p.suffix == ".jar"]


def one(artifact: str, download: bool = True) -> Path:
    """One library's jar, for a PC test that needs no other."""
    names = {name for _, a, _, name, _, _ in LIBS if a == artifact and name.endswith(".jar")}
    return next(p for p in fetch(download) if p.name in names)


def _from_aar(member: str, out: Path) -> Path:
    import zipfile
    aar = DEPS / ANDROID_AAR
    if not out.is_file() or out.stat().st_mtime < aar.stat().st_mtime:
        with zipfile.ZipFile(aar) as zf:
            out.write_bytes(zf.read(member))
    return out


def for_apk(download: bool = True) -> list[Path]:
    """The jars whose classes go into the APK's dex."""
    keep = {name for _, artifact, _, name, _, _ in LIBS if artifact not in NOT_IN_APK and name not in PC_ONLY}
    jars = [p for p in fetch(download) if p.name in keep and p.suffix == ".jar"]
    return jars + [_from_aar("classes.jar", DEPS / "zstd-jni-android-classes.jar")]


def native_for_apk(download: bool = True) -> list[Path]:
    """Native libraries of those jars for lib/arm64-v8a of the APK."""
    fetch(download)
    name = "libzstd-jni-1.5.7-6.so"
    return [_from_aar(f"jni/arm64-v8a/{name}", DEPS / name)]


if __name__ == "__main__":
    libs = fetch()
    print(f"{len(libs)} libraries, {sum(p.stat().st_size for p in libs) / (1 << 20):.1f} MiB, all match their checksums")