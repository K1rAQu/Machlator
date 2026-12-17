#!/usr/bin/env python3
"""GoogleTest tests of runtime/frameworks/host_net_util.cpp on this PC (zig c++): certificate public keys, HTTP header
names, URLs as the log shows them, the game keychain's file format.

The certificates are made here for the test with Python's cryptography package (self-signed, thrown away); the test
compares what the runtime's DER reader takes out of them with what cryptography says the key is.

    python tests/test_darwin/run_host_net_test.py
Outputs go to work/host_net_test/ (ignored by git).
"""

from __future__ import annotations

import datetime
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TEST_DIR = Path(__file__).resolve().parent
WORK = ROOT / "work" / "host_net_test"

sys.path.insert(0, str(ROOT / "tools"))
import toolchain  # noqa: E402
import host_load  # noqa: E402


def run(cmd: list, check: bool = True, **kw) -> subprocess.CompletedProcess:
    str_cmd = [str(c) for c in cmd]
    print(">>", " ".join(str_cmd), flush=True)
    return subprocess.run(str_cmd, check=check, **kw)


def make_certs(out: Path) -> None:
    from cryptography import x509
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec, rsa
    from cryptography.x509.oid import NameOID

    keys = {
        "rsa2048": rsa.generate_private_key(public_exponent=65537, key_size=2048),
        "rsa3072": rsa.generate_private_key(public_exponent=65537, key_size=3072),
        "ec256": ec.generate_private_key(ec.SECP256R1()),
        "ec384": ec.generate_private_key(ec.SECP384R1()),
    }
    now = datetime.datetime.now(datetime.timezone.utc).replace(microsecond=0)
    cf_epoch = datetime.datetime(2001, 1, 1, tzinfo=datetime.timezone.utc)
    for stem, key in keys.items():
        name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, f"machlator test {stem}")])
        # ec384 ends after 2049: its notAfter is a GeneralizedTime (the others' are UTCTime).
        not_after = (datetime.datetime(2061, 3, 4, 5, 6, 7, tzinfo=datetime.timezone.utc) if stem == "ec384"
                     else now + datetime.timedelta(days=1))
        (out / f"{stem}.validity").write_text(
            f"{int((now - cf_epoch).total_seconds())} {int((not_after - cf_epoch).total_seconds())}")
        cert = (x509.CertificateBuilder().subject_name(name).issuer_name(name).public_key(key.public_key())
                .serial_number(x509.random_serial_number()).not_valid_before(now)
                .not_valid_after(not_after)
                .add_extension(x509.SubjectAlternativeName([x509.DNSName("test.invalid")]), critical=False)
                .sign(key, hashes.SHA256()))
        (out / f"{stem}.der").write_bytes(cert.public_bytes(serialization.Encoding.DER))
        pub = key.public_key()
        (out / f"{stem}.spki").write_bytes(
            pub.public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo))
        if stem.startswith("rsa"):
            raw = pub.public_bytes(serialization.Encoding.DER, serialization.PublicFormat.PKCS1)
        else:
            raw = pub.public_bytes(serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint)
        (out / f"{stem}.key").write_bytes(raw)


def main() -> int:
    host_load.be_gentle()
    zig = shutil.which("zig")
    if not zig:
        raise SystemExit("zig not found")
    tc = toolchain.find()
    gtest = tc.ndk / "sources" / "third_party" / "googletest"
    build = WORK / "host"
    build.mkdir(parents=True, exist_ok=True)
    objs = []
    for name in ("gtest-all", "gtest_main"):
        obj = build / f"{name}.o"
        if not obj.exists():
            run([zig, "c++", "-std=c++20", "-O2", "-I", gtest / "include", "-I", gtest, "-c",
                 gtest / "src" / f"{name}.cc", "-o", obj])
        objs.append(obj)
    exe = build / ("host_net_test.exe" if sys.platform == "win32" else "host_net_test")
    run([zig, "c++", "-std=c++20", "-O2", "-Wall", "-I", ROOT / "runtime", "-I", gtest / "include",
         TEST_DIR / "host_net_test.cpp", ROOT / "runtime" / "frameworks" / "host_net_util.cpp", *objs, "-o", exe])
    certs = WORK / "certs"
    if certs.exists():
        shutil.rmtree(certs)
    certs.mkdir(parents=True)
    make_certs(certs)
    return run([exe, "--gtest_color=no"], check=False, env={**os.environ, "MLR_HOST_NET_DIR": str(certs)}).returncode


if __name__ == "__main__":
    raise SystemExit(main())
