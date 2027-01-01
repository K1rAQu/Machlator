#!/usr/bin/env python3
"""Links one i386 Mach-O object of clang's into a program for 32-bit Intel Macs, which no linker at hand does any more.

usage: link32.py OBJECT PROGRAM [--new] [--cxx=gnu | --cxx=llvm] [--unwind=alone | --unwind=beside]

Without --new the file is what Xcode 3 made for Mac OS X 10.4 to 10.6: a start routine in LC_UNIXTHREAD, external
relocations and an indirect symbol table for dyld, calls to other libraries through __IMPORT,__jump_table, whose five bytes
an entry dyld turns into a jump. With --new it is what later versions made up to 10.13: LC_MAIN, and bind opcodes for
pointers that calls go through. --cxx says whose library the names of C++ come from. --unwind=alone gives the functions
frames in __unwind_info, as Xcode does for programs that need 10.10 and later: only those that have no such form are in
__eh_frame. With --unwind=beside all of them are there as well, which older programs have; without either only there.
"""
import struct
import sys

PAGE = 0x1000
N_EXT, N_TYPE, N_SECT, N_ABS, N_STAB = 1, 0x0E, 0x0E, 0x02, 0xE0
S_TYPE = 0xFF
S_ZEROFILL, S_NON_LAZY, S_LAZY, S_STUBS = 1, 6, 7, 8
LOCAL, ABSOLUTE = 0x80000000, 0x40000000
LIBRARIES = [  # a symbol's library is told from its name; the first is for everything else
    ("/usr/lib/libSystem.B.dylib", ()),
    ("/usr/lib/libobjc.A.dylib", ("_objc_", "_class_", "_sel_", "_object_", ".objc_class_name_Object")),
    ("/System/Library/Frameworks/Foundation.framework/Versions/C/Foundation", ("_NS", ".objc_class_name_NS")),
    ("/System/Library/Frameworks/CoreFoundation.framework/Versions/A/CoreFoundation", ("_CF", "_kCF", "___CF")),
    ("/System/Library/Frameworks/OpenGL.framework/Versions/A/OpenGL", ("_gl", "_CGL")),
    ("/System/Library/Frameworks/IOKit.framework/Versions/A/IOKit", ("_IO",)),
]
CXX = ("__Z", "___cxa_", "___gxx_", "___dynamic_cast")
CXX_LIBRARIES = {"gnu": [("/usr/lib/libstdc++.6.dylib", CXX), ("/usr/lib/libgcc_s.1.dylib", ("__Unwind_",))],
                 "llvm": [("/usr/lib/libc++.1.dylib", CXX)]}


def up(v: int, a: int) -> int:
    return (v + a - 1) & ~(a - 1)


def name16(b: bytes) -> str:
    return b.split(b"\0")[0].decode()


def uleb(v: int) -> bytes:
    out = b""
    while True:
        out += bytes([v & 0x7F | (0x80 if v > 0x7F else 0)])
        v >>= 7
        if not v:
            return out


class Section:
    pass


class Symbol:
    pass


def read_object(d: bytes):
    magic, cpu, _, kind, ncmds, _, _ = struct.unpack_from("<7I", d, 0)
    if magic != 0xFEEDFACE or cpu != 7 or kind != 1:
        sys.exit("not an i386 object")
    at, sections, symbols, indirect = 28, [], [], []
    for _ in range(ncmds):
        cmd, size = struct.unpack_from("<2I", d, at)
        if cmd == 1:  # LC_SEGMENT
            n = struct.unpack_from("<I", d, at + 48)[0]
            for i in range(n):
                q = at + 56 + 68 * i
                s = Section()
                s.name, s.seg = name16(d[q:q + 16]), name16(d[q + 16:q + 32])
                s.old, s.size, off, s.align, s.reloff, s.nreloc, s.flags, s.res1, s.res2 = struct.unpack_from("<9I", d, q + 32)
                s.data = bytearray(s.size) if s.flags & S_TYPE == S_ZEROFILL else bytearray(d[off:off + s.size])
                sections.append(s)
        elif cmd == 2:  # LC_SYMTAB
            symoff, nsyms, stroff, _ = struct.unpack_from("<4I", d, at + 8)
            for i in range(nsyms):
                y = Symbol()
                strx, y.type, y.sect, y.desc, y.value = struct.unpack_from("<IBBHI", d, symoff + 12 * i)
                y.name = d[stroff + strx:d.index(b"\0", stroff + strx)].decode()
                symbols.append(y)
        elif cmd == 11:  # LC_DYSYMTAB
            off, n = struct.unpack_from("<2I", d, at + 56)
            indirect = list(struct.unpack_from(f"<{n}I", d, off))
        at += size
    # a tentative definition (int x;) gets room of its own
    common = [y for y in symbols if y.type & N_EXT and y.type & N_TYPE == 0 and y.value]
    if common:
        s = Section()
        s.name, s.seg, s.align, s.flags, s.nreloc, s.reloff, s.res1, s.res2 = "__common", "__DATA", 4, S_ZEROFILL, 0, 0, 0, 0
        s.old, s.size = up(max(t.old + t.size for t in sections), 16), 0
        sections.append(s)
        for y in common:
            s.size = up(s.size, 16)
            y.type, y.sect, y.value, size = N_SECT | N_EXT, len(sections), s.old + s.size, y.value
            s.size += size
        s.data = bytearray(s.size)
    return sections, symbols, indirect


def move_frames(s: Section, moved, elsewhere) -> None:
    """The frame descriptions name their function and its table by distances, which the assembler wrote without a relocation.
    elsewhere: the functions, by their address in the object, whose description is taken away (its length becomes zero)."""
    def number(at):
        v = shift = 0
        while True:
            v |= (s.data[at] & 0x7F) << shift
            shift += 7
            at += 1
            if not s.data[at - 1] & 0x80:
                return v, at

    def move(at):
        have = struct.unpack_from("<i", s.data, at)[0]
        if have:
            struct.pack_into("<i", s.data, at, moved(s.old + at + have) - (s.new + at))
    at, tables = 0, {}  # whether the descriptions of a common part have a table
    while at + 8 <= s.size:
        size, cie = struct.unpack_from("<2I", s.data, at)
        if not size:
            break
        if not cie:
            tables[at] = b"L" in s.data[at + 9:s.data.index(b"\0", at + 9)]
        else:
            if s.old + at + 8 + struct.unpack_from("<i", s.data, at + 8)[0] in elsewhere:
                struct.pack_into("<I", s.data, at + 12, 0)
            move(at + 8)
            if tables[at + 4 - cie]:
                n, where = number(at + 16)
                if n == 4:
                    move(where)
        at += 4 + size


def unwind_info(rows, personalities, base: int) -> bytes:
    """__unwind_info of (address, length, encoding, address of the language's table), sorted: one regular page to 400 functions"""
    head = struct.pack("<I", 1)
    pages = [rows[i:i + 400] for i in range(0, len(rows), 400)]
    at = 28 + 4 * len(personalities)
    index_at = at
    at += 12 * (len(pages) + 1)
    lsdas = [(a - base, t - base) for a, _, _, t in rows if t]
    lsda_at = at
    at += 8 * len(lsdas)
    index = body = b""
    done = 0
    for page in pages:
        index += struct.pack("<3I", page[0][0] - base, at + len(body), lsda_at + 8 * done)
        done += sum(1 for r in page if r[3])
        body += struct.pack("<IHH", 2, 8, len(page)) + b"".join(struct.pack("<2I", a - base, e) for a, _, e, _ in page)
    index += struct.pack("<3I", rows[-1][0] + rows[-1][1] - base, 0, lsda_at + 8 * done)
    head += struct.pack("<6I", 28, 0, 28, len(personalities), index_at, len(pages) + 1)
    return head + b"".join(struct.pack("<I", p - base) for p in personalities) + index + b"".join(struct.pack("<2I", *l) for l in lsdas) + body


def link(obj: bytes, new: bool, cxx: str = "", compact: str = "") -> bytes:
    sections, symbols, indirect = read_object(obj)
    libraries_known = LIBRARIES + CXX_LIBRARIES.get(cxx, [])
    outside = [y for y in symbols if y.type & N_EXT and y.type & N_TYPE == 0]
    far_away, seen = {id(y) for y in outside}, set()
    called = []  # in the order of their stubs
    for s in sections:
        for i in range(s.nreloc):
            a, w = struct.unpack_from("<2I", obj, s.reloff + 8 * i)
            if not a & 0x80000000 and w >> 27 & 1 and w >> 24 & 1 and id(symbols[w & 0xFFFFFF]) in far_away:
                if id(symbols[w & 0xFFFFFF]) not in seen:
                    seen.add(id(symbols[w & 0xFFFFFF]))
                    called.append(symbols[w & 0xFFFFFF])

    def made(seg, name, data, flags, align, res2=0):
        s = Section()
        s.seg, s.name, s.data, s.flags, s.align, s.res2 = seg, name, bytearray(data), flags, align, res2
        s.old, s.size, s.nreloc, s.reloff, s.res1 = None, len(data), 0, 0, 0
        return s
    stubs = lazy = None
    everything = list(sections)
    if called and new:
        stubs = made("__TEXT", "__symbol_stub", bytes(6 * len(called)), S_STUBS | 0x80000400, 1, 6)
        lazy = made("__DATA", "__la_symbol_ptr", bytes(4 * len(called)), S_LAZY, 2)
        everything += [stubs, lazy]
    elif called:
        stubs = made("__IMPORT", "__jump_table", b"\xf4" * 5 * len(called), S_STUBS | 0x84000400, 6, 5)
        everything.append(stubs)

    frames = next((s for s in sections if s.name == "__compact_unwind"), None)
    info_section = None
    if frames:
        everything.remove(frames)
        frames.new = 0
        obj_frames = bytes(frames.data)
    if frames and compact:
        info_section = made("__TEXT", "__unwind_info", bytes(4096 + frames.size), 0, 2)
        everything.append(info_section)
        pointer = next((s for s in sections if s.flags & S_TYPE == S_NON_LAZY), None)
    names = ["__TEXT", "__DATA", "__OBJC", "__IMPORT"]
    segments = [(n, sorted([s for s in everything if s.seg == n], key=lambda s: s.flags & S_TYPE == S_ZEROFILL)) for n in names]
    segments = [(n, l) for n, l in segments if l or n == "__TEXT"]
    for s in everything:
        if s.seg not in names:
            sys.exit(f"a section of segment {s.seg}")

    libraries = [l for l in libraries_known if l is LIBRARIES[0] or any(y.name.startswith(l[1]) for y in outside)]

    def ordinal(name):
        if name == "___cxa_atexit":
            return 1
        return next((i + 1 for i, l in enumerate(libraries) if l[1] and name.startswith(l[1])), 1)

    room = 0x1000  # the header and the load commands
    addr, off, place = PAGE, 0, {}
    for n, l in segments:
        lo, file_lo = addr, off
        at = room if n == "__TEXT" else 0
        file_size = at
        for s in l:
            at = up(at, 1 << s.align)
            s.new = lo + at
            s.fileoff = file_lo + at
            at += s.size
            if s.flags & S_TYPE != S_ZEROFILL:
                file_size = at
        file_size = up(file_size, PAGE)
        place[n] = (lo, up(at, PAGE), file_lo, file_size)
        addr, off = lo + up(at, PAGE), file_lo + file_size
    order = [n for n, _ in segments]

    def moved(old, sect=None):
        s = sections[sect - 1] if sect else next(
            (s for s in sections if s.old <= old < s.old + s.size), None) or next(s for s in sections if old == s.old + s.size)
        return old - s.old + s.new

    for y in symbols:
        y.at = moved(y.value, y.sect) if y.type & N_TYPE == N_SECT and not y.type & N_STAB else y.value
    for i, y in enumerate(called):
        y.stub = stubs.new + i * stubs.res2
        if new:
            stubs.data[6 * i:6 * i + 6] = b"\xff\x25" + struct.pack("<I", lazy.new + 4 * i)
            struct.pack_into("<I", lazy.data, 4 * i, y.stub)

    known = {id(y) for y in outside}
    absolute = []  # (address, symbol): a word that dyld adds a symbol's address to
    for s in sections:
        i = 0
        while i < s.nreloc:
            a, w = struct.unpack_from("<2I", obj, s.reloff + 8 * i)
            i += 1
            scattered = a >> 31
            if scattered:
                pcrel, length, kind, value, a = a >> 30 & 1, a >> 28 & 3, a >> 24 & 15, w, a & 0xFFFFFF
            else:
                num, pcrel, length, extern, kind = w & 0xFFFFFF, w >> 24 & 1, w >> 25 & 3, w >> 27 & 1, w >> 28
            form = ("<b", "<h", "<i")[length]
            have = struct.unpack_from(form, s.data, a)[0]
            size = 1 << length
            shift = (s.new - s.old) if pcrel else 0
            if kind in (2, 4):  # the difference of two addresses
                pair = struct.unpack_from("<2I", obj, s.reloff + 8 * i)[1]
                i += 1
                v = have + (moved(value) - value) - (moved(pair) - pair)
            elif kind != 0:
                sys.exit(f"relocation of kind {kind}")
            elif scattered:
                v = have + (moved(value) - value) - shift
            elif not extern:
                target = have + (s.old + a + size if pcrel else 0) & 0xFFFFFFFF
                v = have + (moved(target, num) - target if num else 0) - shift
            else:
                y = symbols[num]
                if id(y) in known:
                    if pcrel:
                        v = y.stub + have - shift
                    else:
                        absolute.append((s.new + a, y))
                        v = have
                else:
                    v = y.at + have - shift
            v &= (1 << 8 * size) - 1
            s.data[a:a + size] = v.to_bytes(size, "little")

    for s in everything:
        if s.name == "__eh_frame":
            rows = struct.iter_unpack("<5I", obj_frames) if compact == "alone" else ()
            move_frames(s, moved, {a for a, _, e, _, _ in rows if e >> 24 & 15 != 4})
    if info_section:  # five words a function: address, length, encoding, personality routine, language's table
        absolute = [(w, y) for w, y in absolute if w >= PAGE]  # the personality of a row is a symbol from outside
        routine = [indirect[pointer.res1 + k] for k in range(pointer.size // 4)] if pointer else []
        routine = [pointer.new + 4 * k for k, i in enumerate(routine) if not i & LOCAL and symbols[i].name == "___gxx_personality_v0"]
        rows = [struct.unpack_from("<5I", frames.data, 20 * i) for i in range(frames.size // 20)]
        rows = sorted((a, n, e | (1 << 28 | 1 << 30 if t else 0), t) for a, n, e, _, t in rows)
        b = unwind_info(rows, routine[:1], place["__TEXT"][0])
        if len(b) > info_section.size:
            sys.exit("__unwind_info needs more room")
        info_section.data[:len(b)] = b

    # symbols: those of the file, its own external ones, the ones from outside
    own = [y for y in symbols if id(y) not in known and not y.type & N_STAB]
    local, ext = [y for y in own if not y.type & N_EXT], [y for y in own if y.type & N_EXT]
    strings, table = bytearray(b"\0"), bytearray()
    for i, y in enumerate(local + ext + outside):
        y.index = i
        sect = 0
        if y.type & N_TYPE == N_SECT:
            s = sections[y.sect - 1]
            sect = 1 + next((i for i, t in enumerate(t for _, l in segments for t in l) if t is s), 0)
        far = id(y) in known
        desc = ordinal(y.name) << 8 if far else y.desc & 0x80  # N_WEAK_DEF
        table += struct.pack("<IBBHI", len(strings), y.type, sect, desc, 0 if far else y.at)
        strings += y.name.encode() + b"\0"
    pointers = []  # indirect symbols, by section
    binds = list(absolute)
    for _, l in segments:
        for s in l:
            kind = s.flags & S_TYPE
            if s is stubs or s is lazy:
                s.res1 = len(pointers)
                pointers += [y.index for y in called]
            elif kind in (S_NON_LAZY, S_LAZY):
                first, s.res1 = s.res1, len(pointers)
                for k in range(s.size // 4):
                    which = indirect[first + k]
                    if which & (LOCAL | ABSOLUTE):
                        pointers.append(which)
                        continue
                    y = symbols[which]
                    if id(y) in known:
                        pointers.append(y.index)
                        struct.pack_into("<I", s.data, 4 * k, 0)
                        binds.append((s.new + 4 * k, y))
                    else:
                        pointers.append(LOCAL)
                        struct.pack_into("<I", s.data, 4 * k, y.at)

    # what dyld reads
    link_lo = addr
    tail = bytearray()

    def append(b):
        at = off + len(tail)
        tail.extend(b)
        tail.extend(bytes(-len(tail) % 4))
        return at

    def opcodes(items, each_done):
        o = bytearray()
        for where, y in items:
            seg = next(i for i, n in enumerate(order) if place[n][0] <= where < place[n][0] + place[n][1])
            o += bytes([0x70 | seg + 1]) + uleb(where - place[order[seg]][0]) + bytes([0x10 | ordinal(y.name), 0x40])
            o += y.name.encode() + b"\0" + b"\x51"  # a pointer
            if not each_done:
                addend = struct.unpack("<i", word_at(where))[0]
                o += b"\x60" + sleb(addend)
            o += b"\x90" + (b"\0" if each_done else b"")
        return bytes(o + b"\0")

    def word_at(where):
        s = next(s for s in everything if s.new <= where < s.new + s.size)
        return bytes(s.data[where - s.new:where - s.new + 4])

    def sleb(v):
        out = b""
        while True:
            b, v = v & 0x7F, v >> 7
            if (v == 0 and not b & 0x40) or (v == -1 and b & 0x40):
                return out + bytes([b])
            out += bytes([b | 0x80])

    commands = []
    info = None
    if new:
        b = opcodes(binds, False)
        l = opcodes([(lazy.new + 4 * i, y) for i, y in enumerate(called)], True) if called else b""
        info = (append(b), len(b), append(l) if l else 0, len(l))
    symoff = append(table)
    # by address less that of the first segment, which is the zero page
    external = b"".join(struct.pack("<2I", w, y.index | 2 << 25 | 1 << 27) for w, y in absolute) if not new else b""
    extoff = append(external) if external else 0
    indoff = append(struct.pack(f"<{len(pointers)}I", *pointers)) if pointers else 0
    stroff = append(strings)

    def segment(name, lo, size, fo, fs, prot, l):
        c = struct.pack("<2I16s8I", 1, 56 + 68 * len(l), name.encode(), lo, size, fo, fs, 7 if prot else 0, prot, len(l), 0)
        for s in l:
            zero = s.flags & S_TYPE == S_ZEROFILL
            c += struct.pack("<16s16s9I", s.name.encode(), name.encode(), s.new, s.size, 0 if zero else s.fileoff, s.align, 0, 0,
                             s.flags, s.res1, s.res2)
        return c
    commands.append(segment("__PAGEZERO", 0, PAGE, 0, 0, 0, []))
    for n, l in segments:
        commands.append(segment(n, *place[n], {"__TEXT": 5, "__IMPORT": 7}.get(n, 3), l))
    commands.append(segment("__LINKEDIT", link_lo, up(len(tail), PAGE), off, len(tail), 1, []))
    if new:
        commands.append(struct.pack("<12I", 0x80000022, 48, 0, 0, info[0], info[1], 0, 0, info[2], info[3], 0, 0))
    commands.append(struct.pack("<6I", 2, 24, symoff, len(local) + len(ext) + len(outside), stroff, len(strings)))
    commands.append(struct.pack("<20I", 11, 80, 0, len(local), len(local), len(ext), len(local) + len(ext), len(outside),
                                0, 0, 0, 0, 0, 0, indoff, len(pointers), extoff, len(external) // 8, 0, 0))

    def text(cmd, s, *numbers):
        head = 12 + 4 * len(numbers)
        b = s.encode() + b"\0"
        size = up(head + len(b), 4)
        return struct.pack(f"<{3 + len(numbers)}I", cmd, size, head, *numbers) + b.ljust(size - head, b"\0")
    commands.append(text(14, "/usr/lib/dyld"))
    entry = {y.name: y.at for y in own}
    if new:
        commands.append(struct.pack("<4I", 0x24, 16, 10 << 16 | 8 << 8, 0))  # for 10.8
        commands.append(struct.pack("<2IQQ", 0x80000028, 24, entry["_main"] - PAGE, 0))
    else:
        state = [0] * 16
        state[10] = entry["start"]
        commands.append(struct.pack("<4I16I", 5, 80, 1, 16, *state))
    for path, _ in libraries:
        commands.append(text(12, path, 2, 0x10000, 0x10000))
    head = struct.pack("<7I", 0xFEEDFACE, 7, 3, 2, len(commands), sum(map(len, commands)), 0x85)
    head += b"".join(commands)
    if len(head) > room:
        sys.exit("the load commands need more room")
    out = bytearray(off)
    out[:len(head)] = head
    for s in everything:
        if s.flags & S_TYPE != S_ZEROFILL:
            out[s.fileoff:s.fileoff + s.size] = s.data
    return bytes(out + tail)


def main() -> None:
    files = [a for a in sys.argv[1:] if not a.startswith("--")]
    cxx = next((a[6:] for a in sys.argv if a.startswith("--cxx=")), "")
    with open(files[0], "rb") as f:
        program = link(f.read(), "--new" in sys.argv, cxx, next((a[9:] for a in sys.argv if a.startswith("--unwind=")), ""))
    with open(files[1], "wb") as f:
        f.write(program)


if __name__ == "__main__":
    main()
