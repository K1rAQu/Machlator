#!/usr/bin/env python3
"""PC test of Machlator Host (tools/machlator_host.py): the protocol, pairing, path checks and that nothing is written.

    python tests\\test_nethost\\run_nethost_test.py [--work D:\\Ports\\Machlator_diag\\net_test]

Builds a folder of synthetic files (never a game's) in the work folder, starts the host on it with free ports, and
talks to it as the phone does (a Python client of the same protocol): discovery, pairing with the code typed into the
host's console (its stdin), an authenticated session, every read operation, reads of a 5 MiB file in blocks, refusals
of paths that leave the root (.., absolute paths, drive letters, device names, alternate data streams, a junction / a
symbolic link to a folder outside), tampered and replayed messages, an unknown operation. At the end every file of the
root must be unchanged (size, time, SHA-256) and the host must have written nothing but its settings file. Also
checks the Diffie-Hellman prime shared with runtime/vfs/net_crypto.cpp (a safe prime).

The work folder is emptied and rebuilt on each run; a lock file in it stops a second run in the same folder.
"""

from __future__ import annotations

import argparse
import ast
import hashlib
import hmac
import os
import random
import secrets
import shutil
import socket
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
HOST_PY = os.path.join(REPO, "tools", "machlator_host.py")
sys.path.insert(0, os.path.join(REPO, "tools"))
import machlator_host as mh  # noqa: E402

DEFAULT_WORK = r"D:\Ports\Machlator_diag\net_test"
FAILS: list[str] = []


def check(cond: bool, what: str) -> None:
    print(("  ok   " if cond else "  FAIL ") + what, flush=True)
    if not cond:
        FAILS.append(what)


# --- Synthetic game folder --------------------------------------------------------------------------------------------
def build_tree(work: str) -> tuple[str, str]:
    games = os.path.join(work, "games")
    outside = os.path.join(work, "outside")
    os.makedirs(outside)
    with open(os.path.join(outside, "secret.txt"), "w") as f:
        f.write("must never be served\n")
    app = os.path.join(games, "Synthetic Game", "Synthetic.app", "Contents")
    os.makedirs(os.path.join(app, "MacOS"))
    os.makedirs(os.path.join(app, "Resources", "nested", "deeper"))
    with open(os.path.join(app, "Info.plist"), "w") as f:
        f.write('<?xml version="1.0"?><plist version="1.0"><dict><key>CFBundleIdentifier</key>'
                '<string>test.machlator.synthetic</string><key>CFBundleExecutable</key><string>Synthetic</string>'
                '</dict></plist>\n')
    rnd = random.Random(1234)
    with open(os.path.join(app, "MacOS", "Synthetic"), "wb") as f:  # not a real Mach-O: a header-shaped start
        f.write(struct.pack("<II", 0xFEEDFACF, 0x0100000C) + bytes(rnd.getrandbits(8) for _ in range(300000)))
    with open(os.path.join(app, "Resources", "big.pak"), "wb") as f:
        f.write(bytes(rnd.getrandbits(8) for _ in range(5 * 1024 * 1024 + 123)))
    with open(os.path.join(app, "Resources", "nested", "deeper", "note.txt"), "w", encoding="utf-8") as f:
        f.write("вложенный файл\n")
    with open(os.path.join(app, "Resources", "empty.bin"), "wb"):
        pass
    os.makedirs(os.path.join(games, "Other", "NotAGame.app"))  # no Info.plist: not listed as a game
    # A junction (no rights needed on Windows) and a symbolic link to the outside folder: neither may be followed.
    links = []
    if sys.platform == "win32":
        r = subprocess.run(["cmd", "/c", "mklink", "/J", os.path.join(games, "junction_out"), outside],
                           capture_output=True)
        if r.returncode == 0:
            links.append("junction_out")
    try:
        os.symlink(outside, os.path.join(games, "symlink_out"), target_is_directory=True)
        links.append("symlink_out")
    except OSError:
        pass
    return games, outside, links


def snapshot(root: str) -> dict[str, tuple]:
    out = {}
    for dirpath, dirnames, filenames in os.walk(root):
        for n in dirnames + filenames:
            p = os.path.join(dirpath, n)
            st = os.lstat(p)
            digest = ""
            if os.path.isfile(p) and not os.path.islink(p):
                with open(p, "rb") as f:
                    digest = hashlib.sha256(f.read()).hexdigest()
            out[os.path.relpath(p, root)] = (st.st_size if digest else 0, st.st_mtime_ns, digest)
    return out


# --- Client -------------------------------------------------------------------------------------------------------------
class Client:
    def __init__(self, port: int):
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=30)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.key: bytes | None = None
        self.seq = 0

    def close(self) -> None:
        self.sock.close()

    def send(self, op: int, payload: bytes, seq: int | None = None) -> int:
        if seq is None:
            self.seq += 1
            seq = self.seq
        self.sock.sendall(mh.encode_frame(op, seq, payload, self.key, b"C"))
        return seq

    def recv(self) -> tuple[int, int, bytes]:
        return mh.read_frame(self.sock, self.key, b"S")

    def call(self, op: int, payload: bytes = b"") -> tuple[int, mh.Reader]:
        seq = self.send(op, payload)
        rop, rseq, body = self.recv()
        assert rop == (op | 0x80) and rseq == seq, (hex(rop), rseq, seq)
        r = mh.Reader(body)
        return r.i32(), r

    def hello(self, cid: str) -> tuple[int, str, bytes, bytes]:
        nonce_c = secrets.token_bytes(16)
        st, r = self.call(mh.OP_HELLO, struct.pack("<I", mh.VERSION) + mh.p_str(cid) + nonce_c)
        version, server_id, server_name, nonce_s, known = r.u32(), r.str(), r.str(), r.take(16), r.u8()
        return st, server_id, nonce_c, nonce_s if known else b""


def pair(port: int, proc: subprocess.Popen, typed: str | None) -> tuple[int, str, bytes]:
    c = Client(port)
    st, _, _, _ = c.hello("")
    a = secrets.randbits(256) | (1 << 255)
    a_bytes = pow(mh.DH_G, a, mh.DH_P).to_bytes(256, "big")
    st, r = c.call(mh.OP_PAIR, mh.p_str("Test phone") + mh.p_blob(a_bytes))
    b_bytes = r.blob()
    s_bytes = pow(int.from_bytes(b_bytes, "big"), a, mh.DH_P).to_bytes(256, "big")
    code = mh.sas_code(s_bytes, a_bytes, b_bytes)
    key = hmac.digest(s_bytes, b"mlr-pair-key-v1" + a_bytes + b_bytes, "sha256")
    proc.stdin.write(((typed if typed is not None else code) + "\n").encode())
    if typed is not None:  # wrong code: two more tries, then a refusal
        proc.stdin.write(b"000000\n\n")
    proc.stdin.flush()
    op, seq, body = c.recv()
    r = mh.Reader(body)
    status, cid, confirm = r.i32(), r.str(), r.take(32)
    c.close()
    if status == 0:
        want = hmac.digest(key, b"mlr-pair-ok-v1" + cid.encode(), "sha256")
        check(hmac.compare_digest(want, confirm), "pairing: the host proves it holds the same key")
    return status, cid, key


def session(port: int, cid: str, key: bytes) -> Client:
    c = Client(port)
    st, _, nonce_c, nonce_s = c.hello(cid)
    assert nonce_s, "host does not know this phone"
    c.key = hmac.digest(key, b"mlr-session-v1" + nonce_c + nonce_s, "sha256")
    c.seq = 1
    st, _ = c.call(mh.OP_AUTH)
    check(st == 0, "authenticated session (AUTH)")
    return c


def free_port(kind: int) -> int:
    s = socket.socket(socket.AF_INET, kind)
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def is_probable_prime(n: int, rounds: int = 24) -> bool:
    if n < 4:
        return n in (2, 3)
    d, s = n - 1, 0
    while d % 2 == 0:
        d, s = d // 2, s + 1
    rnd = random.Random(7)
    for _ in range(rounds):
        x = pow(rnd.randrange(2, n - 2), d, n)
        if x in (1, n - 1):
            continue
        for _ in range(s - 1):
            x = pow(x, 2, n)
            if x == n - 1:
                break
        else:
            return False
    return True


def static_write_check() -> None:
    """In the host's source, file-changing calls appear only in Settings.save."""
    tree = ast.parse(open(HOST_PY, encoding="utf-8").read())
    bad = []
    for cls_or_fn in ast.walk(tree):
        if not isinstance(cls_or_fn, ast.FunctionDef):
            continue
        for node in ast.walk(cls_or_fn):
            if not isinstance(node, ast.Call):
                continue
            f = node.func
            name = f.attr if isinstance(f, ast.Attribute) else (f.id if isinstance(f, ast.Name) else "")
            owner = f.value.id if isinstance(f, ast.Attribute) and isinstance(f.value, ast.Name) else ""
            if isinstance(f, ast.Attribute) and owner not in ("os", "shutil", "pathlib", "Path"):
                name = name if name in ("write_bytes", "write_text", "truncate") else ("" if name != "open" else name)
            if name in ("remove", "unlink", "rename", "replace", "rmdir", "removedirs", "makedirs", "mkdir",
                        "truncate", "write_bytes", "write_text", "symlink", "link", "chmod", "utime"):
                if cls_or_fn.name != "save":
                    bad.append(f"{cls_or_fn.name}: {name}()")
            if name == "open" and node.args:
                mode = node.args[1] if len(node.args) > 1 else None
                m = mode.value if isinstance(mode, ast.Constant) else "r"
                if any(ch in str(m) for ch in "wax+") and cls_or_fn.name != "save":
                    bad.append(f"{cls_or_fn.name}: open(mode={m})")
    check(not bad, "host source: no writing call outside Settings.save" + (f" ({bad})" if bad else ""))


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--work", default=DEFAULT_WORK)
    args = ap.parse_args()
    work = os.path.abspath(args.work)
    if not os.path.basename(work).startswith("net_test"):
        print("refusing: the work folder must be named net_test*")
        return 2
    lock = work + ".lock"
    if os.path.exists(lock):
        print(f"another run holds {lock}; not starting")
        return 2
    os.makedirs(os.path.dirname(work), exist_ok=True)
    open(lock, "x").close()
    proc = None
    try:
        if os.path.isdir(work):
            for p in ("games\\junction_out", "games\\symlink_out"):  # links first: rmtree must not walk into them
                q = os.path.join(work, p)
                if os.path.lexists(q):
                    os.rmdir(q) if os.path.isdir(q) else os.unlink(q)
            shutil.rmtree(work)
        os.makedirs(work)
        games, outside, links = build_tree(work)
        cfg_dir = os.path.join(work, "cfg")
        os.makedirs(cfg_dir)
        before_root = snapshot(games)
        before_out = snapshot(outside)

        print("DH prime (RFC 3526 group 14):")
        check(mh.DH_P.bit_length() == 2048 and is_probable_prime(mh.DH_P) and is_probable_prime((mh.DH_P - 1) // 2),
              "p and (p-1)/2 are prime")
        static_write_check()

        tcp, udp = free_port(socket.SOCK_STREAM), free_port(socket.SOCK_DGRAM)
        proc = subprocess.Popen([sys.executable, "-u", HOST_PY, games, "--config", os.path.join(cfg_dir, "host.json"),
                                 "--port", str(tcp), "--udp-port", str(udp), "--bind", "127.0.0.1", "--name", "Test PC"],
                                stdin=subprocess.PIPE, stdout=open(os.path.join(cfg_dir, "host_out.txt"), "wb"),
                                stderr=subprocess.STDOUT)
        for _ in range(100):
            try:
                socket.create_connection(("127.0.0.1", tcp), timeout=0.2).close()
                break
            except OSError:
                time.sleep(0.1)

        print("Discovery:")
        u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        u.settimeout(3)
        nonce = secrets.token_bytes(8)
        u.sendto(b"MLRDISC1" + nonce, ("127.0.0.1", udp))
        data, _ = u.recvfrom(512)
        r = mh.Reader(data[16:])
        port, version, sid, name = r.u16(), r.u32(), r.str(), r.str()
        check(data[:8] == b"MLRHOST1" and data[8:16] == nonce and port == tcp and name == "Test PC",
              f"reply: port {port}, version {version}, name {name}")

        print("Pairing:")
        c = Client(tcp)
        st, _, _, known = c.hello("")
        st, _ = c.call(mh.OP_ROOTS)
        check(st == mh.EACCES, "an unpaired phone gets nothing (EACCES)")
        c.close()
        status, _, _ = pair(tcp, proc, "123")
        check(status == mh.EACCES, "a wrong code is refused")
        status, cid, key = pair(tcp, proc, None)
        check(status == 0 and cid, f"the right code pairs (client id {cid})")

        print("Session:")
        c = session(tcp, cid, key)
        st, r = c.call(mh.OP_ROOTS)
        roots = [r.str() for _ in range(r.u32())]
        check(st == 0 and roots == ["games"], f"ROOTS {roots}")
        st, r = c.call(mh.OP_FIND_APPS, struct.pack("<II", 0, 4))
        apps = [r.str() for _ in range(r.u32())]
        check(apps == ["Synthetic Game/Synthetic.app"], f"FIND_APPS {apps}")
        st, r = c.call(mh.OP_TREE, struct.pack("<I", 0) + mh.p_str("Synthetic Game") + struct.pack("<I", 1000))
        truncated, n = r.u8(), r.u32()
        items = {}
        for _ in range(n):
            rp = r.str()
            t, size, mtime, mode = struct.unpack("<BQqI", r.take(21))
            if t == mh.T_LINK:
                r.str()
            items[rp] = (t, size)
        check(st == 0 and not truncated and items.get("Synthetic.app/Contents/Resources/big.pak") ==
              (mh.T_FILE, 5 * 1024 * 1024 + 123) and items.get("Synthetic.app/Contents/MacOS") == (mh.T_DIR, 0),
              f"TREE: {n} entries")
        st, r = c.call(mh.OP_TREE, struct.pack("<I", 0) + mh.p_str("") + struct.pack("<I", 3))
        check(st == 0 and r.u8() == 1 and r.u32() == 3, "TREE stops at max_entries and says so")
        st, r = c.call(mh.OP_STAT, struct.pack("<I", 0) + mh.p_str("Synthetic Game/Synthetic.app/Contents/Info.plist") + b"\0")
        t, size, _, _ = struct.unpack("<BQqI", r.take(21))
        check(st == 0 and t == mh.T_FILE and size > 0, "STAT of a file")
        st, _ = c.call(mh.OP_STAT, struct.pack("<I", 0) + mh.p_str("Synthetic Game/nope") + b"\0")
        check(st == mh.ENOENT, "STAT of a missing file: ENOENT")
        st, r = c.call(mh.OP_READDIR, struct.pack("<I", 0) + mh.p_str(""))
        names = []
        for _ in range(r.u32()):
            names.append(r.str())
            r.take(21)
        check(st == 0 and "Synthetic Game" in names and not any(x in names for x in links),
              f"READDIR of the root: {sorted(names)} (links out of the root hidden)")
        st, r = c.call(mh.OP_READDIR, struct.pack("<I", 0) + mh.p_str("Synthetic Game/Synthetic.app/Contents/Resources/nested/deeper"))
        n = r.u32()
        check(st == 0 and n == 1 and r.str() == "note.txt", "READDIR of a nested folder")

        print("Reading:")
        big_rel = "Synthetic Game/Synthetic.app/Contents/Resources/big.pak"
        st, r = c.call(mh.OP_OPEN, struct.pack("<I", 0) + mh.p_str(big_rel))
        h, size, _ = struct.unpack("<IQq", r.take(20))
        check(st == 0 and size == 5 * 1024 * 1024 + 123, "OPEN")
        got = bytearray()
        t0 = time.time()
        while len(got) < size:
            st, r = c.call(mh.OP_PREAD, struct.pack("<IQI", h, len(got), 1 << 20))
            chunk = r.blob()
            if st != 0 or not chunk:
                break
            got += chunk
        dt = time.time() - t0
        with open(os.path.join(games, big_rel), "rb") as f:
            want = f.read()
        check(bytes(got) == want, f"PREAD in 1 MiB blocks: whole file identical ({size / dt / 1e6:.0f} MB/s over loopback)")
        # Pipelined, as the phone reads (runtime/vfs/net_cache.cpp): every request first, then the replies in order.
        t0 = time.time()
        offs = list(range(0, size, 1 << 20))
        seqs = [c.send(mh.OP_PREAD, struct.pack("<IQI", h, o, 1 << 20)) for o in offs]
        piped = bytearray()
        in_order = True
        for s in seqs:
            rop, rseq, body = c.recv()
            in_order = in_order and rop == (mh.OP_PREAD | 0x80) and rseq == s
            r = mh.Reader(body)
            in_order = in_order and r.i32() == 0
            piped += r.blob()
        dt = time.time() - t0
        check(in_order and bytes(piped) == want,
              f"{len(seqs)} pipelined PREADs: answered in order, whole file identical ({size / dt / 1e6:.0f} MB/s)")
        st, r = c.call(mh.OP_PREAD, struct.pack("<IQI", h, 4096, 100))
        check(st == 0 and r.blob() == want[4096:4196], "PREAD at an offset")
        st, r = c.call(mh.OP_PREAD, struct.pack("<IQI", h, size + 10, 100))
        check(st == 0 and r.blob() == b"", "PREAD past the end: empty")
        st, _ = c.call(mh.OP_PREAD, struct.pack("<IQI", h, 0, (1 << 20) + 1))
        check(st == mh.EINVAL, "PREAD over 1 MiB: EINVAL")
        st, _ = c.call(mh.OP_CLOSE, struct.pack("<I", h))
        check(st == 0, "CLOSE")
        st, _ = c.call(mh.OP_PREAD, struct.pack("<IQI", h, 0, 10))
        check(st == mh.EBADF, "PREAD of a closed handle: EBADF")
        st, _ = c.call(mh.OP_OPEN, struct.pack("<I", 0) + mh.p_str("Synthetic Game"))
        check(st == mh.EISDIR, "OPEN of a folder: EISDIR")
        st, _ = c.call(mh.OP_STAT, struct.pack("<I", 7) + mh.p_str("") + b"\0")
        check(st == mh.ENOENT, "an unknown root: ENOENT")

        print("Paths out of the root:")
        bad = ["../outside/secret.txt", "Synthetic Game/../../outside/secret.txt", "/etc/passwd",
               "C:/Windows/win.ini", "Synthetic Game\\..\\..\\outside", "CON", "nul.txt", "Synthetic Game/aux",
               "Synthetic Game/Synthetic.app/Contents/Info.plist:stream", "Synthetic Game/.", "trailing. ",
               "a\0b"] + [f"{x}/secret.txt" for x in links]
        for p in bad:
            st, _ = c.call(mh.OP_OPEN, struct.pack("<I", 0) + mh.p_str(p))
            st2, _ = c.call(mh.OP_STAT, struct.pack("<I", 0) + mh.p_str(p) + b"\0")
            check(st in (mh.EPERM,) and st2 in (mh.EPERM,), f"refused: {p!r} (open {st}, stat {st2})")
        for x in links:
            st, _ = c.call(mh.OP_READDIR, struct.pack("<I", 0) + mh.p_str(x))
            check(st == mh.EPERM, f"READDIR through {x}: refused")

        print("Protocol misuse:")
        st, _ = c.call(0x5A)
        check(st == mh.ENOSYS, "unknown operation: ENOSYS")
        c.send(mh.OP_PING, b"", seq=1)  # replayed number
        try:
            c.recv()
            check(False, "a replayed message number closes the connection")
        except (ConnectionError, OSError):
            check(True, "a replayed message number closes the connection")
        c.close()
        c = session(tcp, cid, key)
        good_key = c.key
        c.key = bytes(32)  # wrong tag
        c.send(mh.OP_PING, b"")
        c.key = good_key
        try:
            c.recv()
            check(False, "a wrong tag closes the connection")
        except (ConnectionError, OSError):
            check(True, "a wrong tag closes the connection")
        c.close()
        c = Client(tcp)
        st, _, _, known = c.hello("0123456789abcdef")
        check(st == 0 and not known, "an unknown client id is not taken for a paired phone")
        c.close()
    finally:
        if proc:
            try:
                proc.stdin.close()
            except OSError:
                pass
            proc.terminate()
            proc.wait(10)
        os.remove(lock)

    print("Nothing written:")
    check(snapshot(games) == before_root, "every file and folder of the root unchanged (size, time, SHA-256)")
    check(snapshot(outside) == before_out, "the folder outside the root unchanged")
    written = sorted(os.listdir(os.path.join(work, "cfg")))
    check(written == ["host.json", "host_out.txt"], f"the host wrote only its settings file: {written}")
    top = sorted(os.listdir(work))
    check(top == ["cfg", "games", "outside"], f"nothing new in the work folder: {top}")

    print()
    if FAILS:
        print(f"FAILED: {len(FAILS)}")
        for f in FAILS:
            print("  " + f)
        return 1
    print("ALL OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
