#!/usr/bin/env python3
"""Machlator Host: lends the phone the macOS games kept on this PC, over the local network, read-only.

    python tools\\machlator_host.py "D:\\Games\\Mac" "E:\\More games"

Every folder named on the command line (and every folder of the settings file, see --config) is a "root": the phone
lists its games (*.app), reads their files block by block and keeps what it read in its own cache. Nothing on this PC is
ever written except the settings file of this program: the protocol has no operation that writes, deletes or renames,
files are opened read-only, and every path the phone sends is checked to stay inside its root (no "..", no drive
letters, no Windows device names, no symbolic link or junction leading out of the root).

Pairing: the phone shows a six-digit code; this console asks for it. The phone and this program agree on a key with a
Diffie-Hellman exchange (RFC 3526 group 14); the code is a hash of that exchange, so typing it here proves that both ends
see the same exchange (no one in between). The key itself never crosses the network. Afterwards every message in both
directions carries an HMAC-SHA256 tag made with a per-connection key derived from it.

Only the Python 3 standard library is used. Protocol: see PROTOCOL below (the phone's side: runtime/vfs/net_client.cpp).
"""

from __future__ import annotations

import argparse
import hashlib
import hmac
import json
import os
import queue
import secrets
import socket
import socketserver
import stat as stat_mod
import struct
import sys
import threading
import time

# --- Protocol ---------------------------------------------------------------------------------------------------------
PROTOCOL = """
Frame (both directions, little-endian): u32 len | u8 op | u32 seq | payload | tag[16]
  len  = bytes after the len field (op + seq + payload + tag).
  tag  = only once the connection is authenticated: HMAC-SHA256(session_key, dir + u32 len + u8 op + u32 seq + payload),
         first 16 bytes; dir = b"C" (phone -> PC) or b"S" (PC -> phone). Requests carry seq 1, 2, 3 ... (strictly
         increasing); a reply carries the seq of its request and op | 0x80. The phone may send several requests
         before reading the replies (it pipelines PREADs); the host answers each connection's requests in order.
  str  = u16 length + UTF-8; blob = u32 length + bytes; Entry = u8 type (1 file, 2 folder, 3 link) u64 size
         i64 mtime_ns u32 mode. Every reply payload starts with i32 status (0 or a Linux errno number).
Ops:
  0x01 HELLO     u32 version, str client_id ("" = not paired), 16B nonce_c
                 -> u32 version, str server_id, str server_name, 16B nonce_s, u8 known
                 known: session_key = HMAC(pair_key, b"mlr-session-v1" + nonce_c + nonce_s); every later frame is tagged.
  0x02 AUTH      (tagged) -> status: both ends prove they hold the key.
  0x03 PAIR      str phone_name, blob A (256 B, g^a mod p) -> blob B; later an unrequested 0x84 PAIR_RESULT:
                 i32 status, str client_id, 32B confirm = HMAC(pair_key, b"mlr-pair-ok-v1" + client_id).
                 S = A^b mod p; pair_key = HMAC(S, b"mlr-pair-key-v1" + A + B);
                 code = int(SHA-256(b"mlr-sas-v1" + S + A + B)[0:4], big-endian) % 1000000, six digits.
  0x10 ROOTS     -> u32 n, n x str name
  0x11 STAT      u32 root, str path, u8 nofollow -> Entry
  0x12 READDIR   u32 root, str path -> u32 n, n x (str name, Entry)
  0x13 READLINK  u32 root, str path -> str target (relative, '/' separated, inside the root)
  0x14 OPEN      u32 root, str path -> u32 handle, u64 size, i64 mtime_ns
  0x15 CLOSE     u32 handle
  0x16 PREAD     u32 handle, u64 offset, u32 length (<= 1 MiB) -> blob data
  0x17 TREE      u32 root, str path, u32 max_entries -> u8 truncated, u32 n, n x (str relpath, Entry, [str target if link])
  0x18 FIND_APPS u32 root, u32 max_depth -> u32 n, n x str relpath of a *.app folder with Contents/Info.plist
  0x19 PING
Discovery (UDP 47631): b"MLRDISC1" + 8B nonce -> b"MLRHOST1" + nonce + u16 tcp_port + u32 version + str id + str name.
"""

VERSION = 1
TCP_PORT = 47632
UDP_PORT = 47631
MAX_FRAME = 32 << 20
MAX_READ = 1 << 20
MAX_HANDLES = 512
TAG_LEN = 16

OP_HELLO, OP_AUTH, OP_PAIR, OP_PAIR_RESULT = 0x01, 0x02, 0x03, 0x84
OP_ROOTS, OP_STAT, OP_READDIR, OP_READLINK, OP_OPEN, OP_CLOSE, OP_PREAD, OP_TREE, OP_FIND_APPS, OP_PING = (
    0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19)

EPERM, ENOENT, EIO, EBADF, EACCES, ENOTDIR, EISDIR, EINVAL, EMFILE, ENAMETOOLONG, ENOSYS, ELOOP = (
    1, 2, 5, 9, 13, 20, 21, 22, 24, 36, 38, 40)

T_FILE, T_DIR, T_LINK = 1, 2, 3

# RFC 3526, 2048-bit MODP group (group 14), generator 2.
DH_P = int(
    "FFFFFFFFFFFFFFFFC90FDAA22168C234C4C6628B80DC1CD129024E088A67CC74020BBEA63B139B22514A08798E3404DD"
    "EF9519B3CD3A431B302B0A6DF25F14374FE1356D6D51C245E485B576625E7EC6F44C42E9A637ED6B0BFF5CB6F406B7ED"
    "EE386BFB5A899FA5AE9F24117C4B1FE649286651ECE45B3DC2007CB8A163BF0598DA48361C55D39A69163FA8FD24CF5F"
    "83655D23DCA3AD961C62F356208552BB9ED529077096966D670C354E4ABC9804F1746C08CA18217C32905E462E36CE3B"
    "E39E772C180E86039B2783A2EC07A28FB5C55DF06F4C52C9DE2BCBF6955817183995497CEA956AE515D2261898FA0510"
    "15728E5A8AACAA68FFFFFFFFFFFFFFFF", 16)
DH_G = 2
DH_BYTES = 256

WINDOWS_DEVICE_NAMES = {"con", "prn", "aux", "nul", "conin$", "conout$"} | \
    {f"com{i}" for i in range(10)} | {f"lpt{i}" for i in range(10)}


def log(msg: str) -> None:
    print(time.strftime("%H:%M:%S ") + msg, flush=True)


# --- Settings -----------------------------------------------------------------------------------------------------------
class Settings:
    """machlator_host.json: roots, port, this PC's id and the paired phones with their keys. The only file written."""

    def __init__(self, path: str):
        self.path = path
        self.lock = threading.Lock()
        self.data = {"roots": [], "port": TCP_PORT, "server_id": "", "name": "", "clients": {}}
        if os.path.isfile(path):
            with open(path, "r", encoding="utf-8") as f:
                self.data.update(json.load(f))
        if not self.data.get("server_id"):
            self.data["server_id"] = secrets.token_hex(8)
            self.save()

    def save(self) -> None:
        with self.lock:
            tmp = self.path + ".tmp"
            with open(tmp, "w", encoding="utf-8") as f:
                json.dump(self.data, f, indent=1, ensure_ascii=False)
            os.replace(tmp, self.path)

    def client_key(self, client_id: str) -> bytes | None:
        c = self.data["clients"].get(client_id)
        return bytes.fromhex(c["key"]) if c else None

    def add_client(self, name: str, key: bytes) -> str:
        cid = secrets.token_hex(8)
        with self.lock:
            self.data["clients"][cid] = {"name": name, "key": key.hex(), "paired": time.strftime("%Y-%m-%d %H:%M:%S")}
        self.save()
        return cid


# --- Roots and path checks ------------------------------------------------------------------------------------------------
class Root:
    def __init__(self, name: str, path: str):
        self.name = name
        self.path = os.path.realpath(path)
        self.norm = os.path.normcase(self.path)

    def inside(self, real: str) -> bool:
        n = os.path.normcase(real)
        return n == self.norm or n.startswith(self.norm.rstrip("\\/") + os.sep)


class PathError(Exception):
    def __init__(self, status: int):
        super().__init__(status)
        self.status = status


def split_rel(rel: str) -> list[str]:
    """The phone's relative path as components; anything that could name something outside the root is refused."""
    if len(rel) > 4096:
        raise PathError(ENAMETOOLONG)
    if rel.startswith("/") or "\0" in rel or "\\" in rel or ":" in rel:
        raise PathError(EPERM)
    parts = [p for p in rel.split("/") if p != ""]
    for p in parts:
        if p in (".", ".."):
            raise PathError(EPERM)
        base = p.split(".")[0].lower().rstrip(" ")
        if base in WINDOWS_DEVICE_NAMES:
            raise PathError(EPERM)
        if p.endswith(" ") or p.endswith("."):
            raise PathError(EPERM)  # Windows drops them: another name than the one checked
    return parts


def resolve(root: Root, rel: str, follow: bool = True) -> str:
    """The host path of `rel` in `root`; PathError when it is not there or leads out of the root."""
    parts = split_rel(rel)
    path = os.path.join(root.path, *parts) if parts else root.path
    if follow:
        real = os.path.realpath(path)
        if not root.inside(real):
            raise PathError(EPERM)
        return real
    # lstat semantics: the folder holding the last component must be inside; the entry itself may be a link.
    parent = os.path.realpath(os.path.dirname(path)) if parts else root.path
    if not root.inside(parent):
        raise PathError(EPERM)
    return os.path.join(parent, parts[-1]) if parts else root.path


def errno_of(e: OSError) -> int:
    if isinstance(e, FileNotFoundError):
        return ENOENT
    if isinstance(e, NotADirectoryError):
        return ENOTDIR
    if isinstance(e, IsADirectoryError):
        return EISDIR
    if isinstance(e, PermissionError):
        return EACCES
    return e.errno if e.errno in (EPERM, ENOENT, EIO, EACCES, ENOTDIR, EISDIR, EINVAL, ENAMETOOLONG, ELOOP) else EIO


def entry_of(st: os.stat_result) -> tuple[int, int, int, int]:
    if stat_mod.S_ISDIR(st.st_mode):
        t, mode = T_DIR, 0o755
    elif stat_mod.S_ISLNK(st.st_mode):
        t, mode = T_LINK, 0o777
    elif stat_mod.S_ISREG(st.st_mode):
        t, mode = T_FILE, 0o644
    else:
        t, mode = 0, 0
    return t, (st.st_size if t == T_FILE else 0), st.st_mtime_ns, mode


def link_target_inside(root: Root, link_path: str) -> str | None:
    """A link's target as a relative '/' path when it resolves inside the root, else None."""
    real = os.path.realpath(link_path)
    if not root.inside(real) or not os.path.exists(real):
        return None
    parent = os.path.realpath(os.path.dirname(link_path))
    try:
        rel = os.path.relpath(real, parent)
    except ValueError:  # another drive
        return None
    return rel.replace("\\", "/")


# --- Wire helpers ---------------------------------------------------------------------------------------------------------
class Reader:
    def __init__(self, b: bytes):
        self.b, self.o = b, 0

    def take(self, n: int) -> bytes:
        if self.o + n > len(self.b):
            raise ValueError("short payload")
        v = self.b[self.o:self.o + n]
        self.o += n
        return v

    def u8(self) -> int: return self.take(1)[0]
    def u16(self) -> int: return struct.unpack("<H", self.take(2))[0]
    def u32(self) -> int: return struct.unpack("<I", self.take(4))[0]
    def i32(self) -> int: return struct.unpack("<i", self.take(4))[0]
    def u64(self) -> int: return struct.unpack("<Q", self.take(8))[0]
    def i64(self) -> int: return struct.unpack("<q", self.take(8))[0]
    def str(self) -> str: return self.take(self.u16()).decode("utf-8", "strict")
    def blob(self) -> bytes: return self.take(self.u32())


def p_str(s: str) -> bytes:
    b = s.encode("utf-8", "surrogateescape")
    if len(b) > 0xFFFF:
        raise ValueError("string too long")
    return struct.pack("<H", len(b)) + b


def p_blob(b: bytes) -> bytes:
    return struct.pack("<I", len(b)) + b


def p_entry(t: int, size: int, mtime: int, mode: int) -> bytes:
    return struct.pack("<BQqI", t, size, mtime, mode)


def recv_exact(sock: socket.socket, n: int) -> bytes:
    buf = bytearray()
    while len(buf) < n:
        chunk = sock.recv(min(n - len(buf), 1 << 20))
        if not chunk:
            raise ConnectionError("connection closed")
        buf += chunk
    return bytes(buf)


def frame_tag(key: bytes, direction: bytes, length: int, op: int, seq: int, payload: bytes) -> bytes:
    return hmac.digest(key, direction + struct.pack("<IBI", length, op, seq) + payload, "sha256")[:TAG_LEN]


def encode_frame(op: int, seq: int, payload: bytes, key: bytes | None, direction: bytes) -> bytes:
    length = 1 + 4 + len(payload) + (TAG_LEN if key else 0)
    head = struct.pack("<IBI", length, op, seq)
    tag = frame_tag(key, direction, length, op, seq, payload) if key else b""
    return head + payload + tag


def read_frame(sock: socket.socket, key: bytes | None, direction: bytes) -> tuple[int, int, bytes]:
    (length,) = struct.unpack("<I", recv_exact(sock, 4))
    tl = TAG_LEN if key else 0
    if length < 5 + tl or length > MAX_FRAME:
        raise ConnectionError(f"bad frame length {length}")
    body = recv_exact(sock, length)
    op, seq = struct.unpack("<BI", body[:5])
    payload = body[5:length - tl]
    if key:
        want = frame_tag(key, direction, length, op, seq, payload)
        if not hmac.compare_digest(want, body[length - tl:]):
            raise ConnectionError("bad message tag")
    return op, seq, payload


def sas_code(s: bytes, a: bytes, b: bytes) -> str:
    v = int.from_bytes(hashlib.sha256(b"mlr-sas-v1" + s + a + b).digest()[:4], "big") % 1000000
    return f"{v:06d}"


# --- Pairing console ---------------------------------------------------------------------------------------------------
class PairRequest:
    def __init__(self, phone: str, addr: str, code: str):
        self.phone, self.addr, self.code = phone, addr, code
        self.done = threading.Event()
        self.accepted = False


PAIR_QUEUE: "queue.Queue[PairRequest]" = queue.Queue()


def console_loop(stop: threading.Event) -> None:
    """The main thread: asks for the code of each pairing request in turn (stdin)."""
    while not stop.is_set():
        try:
            req = PAIR_QUEUE.get(timeout=0.5)
        except queue.Empty:
            continue
        print(f"\nТелефон «{req.phone}» ({req.addr}) просит сопряжение.", flush=True)
        accepted = False
        for attempt in range(3):
            print("Введите код с экрана телефона (пусто — отказать): ", end="", flush=True)
            line = sys.stdin.readline()
            if not line:
                break
            typed = "".join(ch for ch in line if ch.isdigit())
            if not typed:
                break
            if hmac.compare_digest(typed, req.code):
                accepted = True
                break
            print("Код не совпал.", flush=True)
        req.accepted = accepted
        req.done.set()
        print("Сопряжение принято." if accepted else "Сопряжение отклонено.", flush=True)


# --- Connection handler --------------------------------------------------------------------------------------------------
class Handler(socketserver.BaseRequestHandler):
    server: "HostServer"

    def setup(self) -> None:
        self.request.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        try:  # room for a few blocks: the next one is read from disk while the last ones are still on the wire
            self.request.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 4 << 20)
        except OSError:
            pass
        self.request.settimeout(600)
        self.key: bytes | None = None
        self.last_seq = 0
        self.handles: dict[int, tuple] = {}
        self.next_handle = 1
        self.peer = f"{self.client_address[0]}:{self.client_address[1]}"
        self.client_name = "?"

    def finish(self) -> None:
        for h in self.handles.values():
            try:
                h[0].close()
            except OSError:
                pass
        self.handles.clear()

    def send(self, op: int, seq: int, payload: bytes) -> None:
        self.request.sendall(encode_frame(op, seq, payload, self.key, b"S"))

    def reply(self, op: int, seq: int, status: int, body: bytes = b"") -> None:
        self.send(op | 0x80, seq, struct.pack("<i", status) + body)

    def handle(self) -> None:
        try:
            self.serve()
        except (ConnectionError, OSError, ValueError, struct.error) as e:
            if not isinstance(e, ConnectionError) or str(e) != "connection closed":
                log(f"{self.peer} ({self.client_name}): соединение закрыто: {e}")

    def serve(self) -> None:
        nonce_s = secrets.token_bytes(16)
        while True:
            op, seq, payload = read_frame(self.request, self.key, b"C")
            r = Reader(payload)
            if self.key is None:
                if op == OP_HELLO:
                    version, cid, nonce_c = r.u32(), r.str(), r.take(16)
                    key = self.server.settings.client_key(cid) if cid else None
                    body = struct.pack("<I", VERSION) + p_str(self.server.settings.data["server_id"]) + \
                        p_str(self.server.name) + nonce_s + bytes([1 if key else 0])
                    self.reply(op, seq, 0 if version == VERSION else EINVAL, body)
                    if version != VERSION:
                        return
                    if key:
                        self.key = hmac.digest(key, b"mlr-session-v1" + nonce_c + nonce_s, "sha256")
                        self.client_name = self.server.settings.data["clients"][cid]["name"]
                        self.last_seq = seq
                    continue
                if op == OP_PAIR:
                    self.pair(seq, r)
                    return
                self.reply(op, seq, EACCES)
                return
            if seq <= self.last_seq:
                raise ConnectionError("repeated message number")
            self.last_seq = seq
            try:
                self.dispatch(op, seq, r)
            except PathError as e:
                self.reply(op, seq, e.status)
            except OSError as e:
                self.reply(op, seq, errno_of(e))
            except (ValueError, struct.error, UnicodeDecodeError):
                self.reply(op, seq, EINVAL)

    def pair(self, seq: int, r: Reader) -> None:
        phone, a_bytes = r.str(), r.blob()
        a = int.from_bytes(a_bytes, "big")
        if len(a_bytes) != DH_BYTES or not (1 < a < DH_P - 1):
            self.reply(OP_PAIR, seq, EINVAL)
            return
        b = secrets.randbits(256) | (1 << 255)
        b_bytes = pow(DH_G, b, DH_P).to_bytes(DH_BYTES, "big")
        s_bytes = pow(a, b, DH_P).to_bytes(DH_BYTES, "big")
        pair_key = hmac.digest(s_bytes, b"mlr-pair-key-v1" + a_bytes + b_bytes, "sha256")
        code = sas_code(s_bytes, a_bytes, b_bytes)
        self.reply(OP_PAIR, seq, 0, p_blob(b_bytes))
        req = PairRequest(phone, self.client_address[0], code)
        PAIR_QUEUE.put(req)
        if not req.done.wait(180):
            log(f"Сопряжение с «{phone}»: время ожидания вышло")
        if req.accepted:
            cid = self.server.settings.add_client(phone, pair_key)
            confirm = hmac.digest(pair_key, b"mlr-pair-ok-v1" + cid.encode(), "sha256")
            self.send(OP_PAIR_RESULT, seq, struct.pack("<i", 0) + p_str(cid) + confirm)
            log(f"Телефон «{phone}» сопряжён (id {cid})")
        else:
            self.send(OP_PAIR_RESULT, seq, struct.pack("<i", EACCES) + p_str("") + bytes(32))

    def root(self, r: Reader) -> Root:
        i = r.u32()
        if i >= len(self.server.roots):
            raise PathError(ENOENT)
        return self.server.roots[i]

    def dispatch(self, op: int, seq: int, r: Reader) -> None:
        if op == OP_AUTH or op == OP_PING:
            self.reply(op, seq, 0)
        elif op == OP_ROOTS:
            body = struct.pack("<I", len(self.server.roots)) + b"".join(p_str(x.name) for x in self.server.roots)
            self.reply(op, seq, 0, body)
        elif op == OP_STAT:
            root, rel, nofollow = self.root(r), r.str(), r.u8()
            path = resolve(root, rel, follow=not nofollow)
            st = os.lstat(path) if nofollow else os.stat(path)
            if nofollow and stat_mod.S_ISLNK(st.st_mode) and link_target_inside(root, path) is None:
                raise PathError(EPERM)
            self.reply(op, seq, 0, p_entry(*entry_of(st)))
        elif op == OP_READDIR:
            root, rel = self.root(r), r.str()
            path = resolve(root, rel)
            out = []
            with os.scandir(path) as it:
                for de in it:
                    e = self.listed_entry(root, de)
                    if e:
                        out.append(p_str(de.name) + p_entry(*e))
            self.reply(op, seq, 0, struct.pack("<I", len(out)) + b"".join(out))
        elif op == OP_READLINK:
            root, rel = self.root(r), r.str()
            path = resolve(root, rel, follow=False)
            if not os.path.islink(path):
                raise PathError(EINVAL)
            t = link_target_inside(root, path)
            if t is None:
                raise PathError(EPERM)
            self.reply(op, seq, 0, p_str(t))
        elif op == OP_OPEN:
            root, rel = self.root(r), r.str()
            path = resolve(root, rel)
            if len(self.handles) >= MAX_HANDLES:
                raise PathError(EMFILE)
            st = os.stat(path)
            if stat_mod.S_ISDIR(st.st_mode):
                raise PathError(EISDIR)
            if not stat_mod.S_ISREG(st.st_mode):
                raise PathError(EINVAL)
            f = open(path, "rb", buffering=0)  # read-only, always
            h = self.next_handle
            self.next_handle += 1
            self.handles[h] = (f, rel)
            self.reply(op, seq, 0, struct.pack("<IQq", h, st.st_size, st.st_mtime_ns))
        elif op == OP_CLOSE:
            h = r.u32()
            entry = self.handles.pop(h, None)
            if entry is None:
                raise PathError(EBADF)
            entry[0].close()
            self.reply(op, seq, 0)
        elif op == OP_PREAD:
            h, off, n = r.u32(), r.u64(), r.u32()
            entry = self.handles.get(h)
            if entry is None:
                raise PathError(EBADF)
            if n > MAX_READ:
                raise PathError(EINVAL)
            f = entry[0]
            t0 = time.perf_counter()
            f.seek(off)
            data = f.read(n)
            t1 = time.perf_counter()
            self.reply(op, seq, 0, p_blob(data))
            self.server.count_read(len(data), t1 - t0, time.perf_counter() - t1)
        elif op == OP_TREE:
            root, rel, limit = self.root(r), r.str(), r.u32()
            self.reply(op, seq, 0, self.tree(root, rel, min(limit, 500000)))
        elif op == OP_FIND_APPS:
            root, depth = self.root(r), r.u32()
            apps = find_apps(root, min(depth, 8))
            self.reply(op, seq, 0, struct.pack("<I", len(apps)) + b"".join(p_str(a) for a in apps))
        else:
            log(f"{self.peer}: неизвестная операция 0x{op:02x} (ответ ENOSYS)")
            self.reply(op, seq, ENOSYS)

    def listed_entry(self, root: Root, de: os.DirEntry):
        """An entry for a listing; None for one that must not be shown (a link out of the root, a device)."""
        try:
            st = de.stat(follow_symlinks=False)
        except OSError:
            return None
        e = entry_of(st)
        if e[0] == T_LINK and link_target_inside(root, de.path) is None:
            return None
        if e[0] == 0:
            return None
        if e[0] == T_DIR and getattr(st, "st_file_attributes", 0) & 0x400:  # FILE_ATTRIBUTE_REPARSE_POINT: junction
            real = os.path.realpath(de.path)
            if not root.inside(real):
                return None
            return (T_LINK, 0, e[2], 0o777)
        return e

    def tree(self, root: Root, rel: str, limit: int) -> bytes:
        base = resolve(root, rel)
        if not os.path.isdir(base):
            raise PathError(ENOTDIR)
        out: list[bytes] = []
        truncated = 0
        stack = [("", base)]
        while stack:
            prefix, path = stack.pop()
            try:
                with os.scandir(path) as it:
                    items = sorted(it, key=lambda d: d.name)
            except OSError:
                continue
            for de in items:
                e = self.listed_entry(root, de)
                if not e:
                    continue
                if len(out) >= limit:
                    truncated = 1
                    break
                rp = prefix + de.name
                item = p_str(rp) + p_entry(*e)
                if e[0] == T_LINK:
                    item += p_str(link_target_inside(root, de.path) or "")
                out.append(item)
                if e[0] == T_DIR:
                    stack.append((rp + "/", de.path))
            if truncated:
                break
        return bytes([truncated]) + struct.pack("<I", len(out)) + b"".join(out)


def find_apps(root: Root, max_depth: int) -> list[str]:
    out = []

    def walk(path: str, rel: str, depth: int) -> None:
        if rel.lower().endswith(".app") and os.path.isfile(os.path.join(path, "Contents", "Info.plist")):
            out.append(rel)
            return
        if depth >= max_depth:
            return
        try:
            with os.scandir(path) as it:
                items = sorted((d for d in it if d.is_dir(follow_symlinks=False) and not d.name.startswith(".")),
                               key=lambda d: d.name.lower())
        except OSError:
            return
        for d in items:
            walk(d.path, (rel + "/" if rel else "") + d.name, depth + 1)

    walk(root.path, "", 0)
    return out


class HostServer(socketserver.ThreadingTCPServer):
    daemon_threads = True
    allow_reuse_address = False

    def __init__(self, addr, settings: Settings, roots: list[Root], name: str):
        self.settings, self.roots, self.name = settings, roots, name
        self.read_bytes = 0
        self.read_count = 0
        self.disk_s = 0.0  # time in reading the disk
        self.send_s = 0.0  # time in handing the reply to the network (long: the network, not this PC, is the limit)
        self.read_lock = threading.Lock()
        super().__init__(addr, Handler)

    def count_read(self, n: int, disk_s: float = 0.0, send_s: float = 0.0) -> None:
        with self.read_lock:
            self.read_bytes += n
            self.read_count += 1
            self.disk_s += disk_s
            self.send_s += send_s


def stats_loop(server: HostServer, stop: threading.Event, every: float = 10.0) -> None:
    """Every `every` seconds while the phone reads: MB/s, and where a block's time went on this PC."""
    prev = (0, 0, 0.0, 0.0)
    t_prev = time.monotonic()
    while not stop.wait(every):
        with server.read_lock:
            cur = (server.read_bytes, server.read_count, server.disk_s, server.send_s)
        now = time.monotonic()
        db, dn, dd, ds = (cur[0] - prev[0], cur[1] - prev[1], cur[2] - prev[2], cur[3] - prev[3])
        if dn:
            mb = db / 1e6
            log(f"Отдано за {now - t_prev:.0f} с: {mb:.1f} МБ ({mb / (now - t_prev):.1f} МБ/с), блоков {dn}; на МБ: "
                f"диск {dd * 1000 / max(mb, 1e-9):.1f} мс, отправка {ds * 1000 / max(mb, 1e-9):.1f} мс "
                f"(отправка много дольше диска — предел в сети, не в ПК)")
        prev, t_prev = cur, now


def discovery_loop(settings: Settings, tcp_port: int, name: str, udp_port: int, stop: threading.Event) -> None:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    try:
        s.bind(("0.0.0.0", udp_port))
    except OSError as e:
        log(f"Поиск в сети недоступен (UDP {udp_port}: {e}); на телефоне можно ввести адрес вручную")
        return
    s.settimeout(0.5)
    reply_tail = struct.pack("<HI", tcp_port, VERSION) + p_str(settings.data["server_id"]) + p_str(name)
    while not stop.is_set():
        try:
            data, addr = s.recvfrom(512)
        except socket.timeout:
            continue
        except OSError:
            continue
        if len(data) == 16 and data[:8] == b"MLRDISC1":
            try:
                s.sendto(b"MLRHOST1" + data[8:16] + reply_tail, addr)
            except OSError:
                pass


def unique_names(paths: list[str]) -> list[Root]:
    roots, seen = [], set()
    for p in paths:
        base = os.path.basename(os.path.realpath(p).rstrip("\\/")) or p
        name, k = base, 2
        while name.lower() in seen:
            name, k = f"{base} ({k})", k + 1
        seen.add(name.lower())
        roots.append(Root(name, p))
    return roots


def local_addresses() -> list[str]:
    out = []
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            a = info[4][0]
            if a not in out and not a.startswith("127."):
                out.append(a)
    except OSError:
        pass
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description="Machlator Host: macOS games of this PC for the phone, read-only.")
    ap.add_argument("roots", nargs="*", help="folders with games (each is offered to the phone as a root)")
    ap.add_argument("--config", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "machlator_host.json"),
                    help="settings file (roots, port, paired phones); the only file this program writes")
    ap.add_argument("--save", action="store_true", help="remember the folders given on the command line")
    ap.add_argument("--port", type=int, default=0, help=f"TCP port (default {TCP_PORT})")
    ap.add_argument("--udp-port", type=int, default=UDP_PORT, help=f"UDP discovery port (default {UDP_PORT})")
    ap.add_argument("--bind", default="0.0.0.0", help="address to listen on")
    ap.add_argument("--name", default="", help="name shown on the phone (default: this PC's name)")
    args = ap.parse_args()

    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    settings = Settings(args.config)
    paths = list(settings.data.get("roots", []))
    for p in args.roots:
        ap_ = os.path.abspath(p)
        if ap_ not in paths:
            paths.append(ap_)
    if args.save and args.roots:
        settings.data["roots"] = paths
        settings.save()
    missing = [p for p in paths if not os.path.isdir(p)]
    for p in missing:
        log(f"Папка не найдена, пропущена: {p}")
    roots = unique_names([p for p in paths if os.path.isdir(p)])
    if not roots:
        print("Не указано ни одной папки с играми. Пример: python tools\\machlator_host.py \"D:\\Games\\Mac\"")
        return 2
    name = args.name or settings.data.get("name") or socket.gethostname()
    port = args.port or int(settings.data.get("port") or TCP_PORT)

    server = HostServer((args.bind, port), settings, roots, name)
    stop = threading.Event()
    threading.Thread(target=server.serve_forever, daemon=True).start()
    threading.Thread(target=discovery_loop, args=(settings, port, name, args.udp_port, stop), daemon=True).start()
    threading.Thread(target=stats_loop, args=(server, stop), daemon=True).start()
    log(f"Machlator Host {VERSION}: «{name}», порт {port}, адреса: {', '.join(local_addresses()) or '?'}")
    for r in roots:
        log(f"  папка «{r.name}»: {r.path} (только чтение)")
    log(f"Сопряжённых телефонов: {len(settings.data['clients'])}. Ctrl+C — остановить.")
    try:
        console_loop(stop)
    except KeyboardInterrupt:
        pass
    stop.set()
    server.shutdown()
    log(f"Остановлен. Отдано {server.read_bytes / 1e6:.1f} МБ.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
