#!/usr/bin/env python3
"""The table of Steam's interfaces for 32-bit Mac programs (runtime/third_party/aarchx/src/mlr_steam_table.inc).

A 32-bit game's libsteam_api asks Steam's client for its interfaces by version ("SteamUser016") and calls their virtual
methods by their place in the class. Valve has no 32-bit client any more: the calls go to the 64-bit one, and for that the
bridge (mlr_m32_steam.c) has to know what every method of every version takes and answers. This tool reads that out of the
Steamworks headers with clang and writes it down in a notation of our own, without the headers' text, names of methods or
comments.

  python tools/steam_interfaces.py <folder with steamworks_sdk_* folders> [--out <file>]

The headers are Valve's (Steamworks SDK licence): they are only read, from a folder outside the repository. An SDK later than
1.48a is left out: libsteam_api for the Mac has no i386 half since then.

A version is a line of words, one for each place in the class, a virtual destructor taking two of them:
  -                     not crossed (a function pointer, a record by value, 64-bit-only types): it answers 0
  <result><arguments>   'this' is understood
Letters: v nothing; b B char and bool, h H 16 bits, i u 32 bits, l L 64 bits (the small ones unsigned); f d; p an address.
Results only:   S a C string, I an interface whose version is the last address among the arguments,
                D<n>: the address of a record of n bytes, R<n><x|f|d>: a record of n bytes by value and how arm64 returns it.
Arguments only: A addresses of records, as many as the next argument says; Z where the address of a string is put;
                T a SteamParamStringArray_t; 1 to 5 an object the client calls back (ISteamMatchmaking...Response).
"""
import argparse
import collections
import concurrent.futures
import json
import os
import pathlib
import re
import subprocess
import sys
import tempfile

LAST_SDK = (1, 48)
BUILTIN = {
    'void': 'v', 'bool': 'B', 'char': 'b', 'signed char': 'b', 'unsigned char': 'B', 'short': 'h', 'unsigned short': 'H', 'int': 'i',
    'unsigned int': 'u', 'long long': 'l', 'unsigned long long': 'L', 'float': 'f', 'double': 'd',
}
BY_VALUE = {'CSteamID': 'L', 'CGameID': 'L'}  # 8 bytes, copied as such: one register, edx:eax
ANSWERS = {
    'ISteamMatchmakingPingResponse': '3', 'ISteamMatchmakingPlayersResponse': '4', 'ISteamMatchmakingRulesResponse': '5',
}
# Mac programs of 32 bits and the arm64 client see the same bytes; a record that differs would have to be taken apart.
SYSTEM = {
    'string.h': '#define NULL 0\ntypedef __SIZE_TYPE__ size_t;\nextern "C" { size_t strlen(const char*); void* memcpy(void*, const void*, size_t);'
                ' void* memset(void*, int, size_t); int memcmp(const void*, const void*, size_t); int strcmp(const char*, const char*);'
                ' int strncmp(const char*, const char*, size_t); char* strncpy(char*, const char*, size_t); char* strcpy(char*, const char*); }\n',
    'stdio.h': 'typedef __SIZE_TYPE__ size_t;\nextern "C" { int snprintf(char*, size_t, const char*, ...); int sprintf(char*, const char*, ...);'
               ' int sscanf(const char*, const char*, ...); }\n',
    'assert.h': '#define assert(x) ((void)0)\n',
    'stdlib.h': 'typedef __SIZE_TYPE__ size_t;\n',
}


def find_clang():
    if os.environ.get('CLANG'):
        return os.environ['CLANG']
    ndk = pathlib.Path(os.environ.get('LOCALAPPDATA', '')) / 'Android/Sdk/ndk'
    found = sorted(ndk.glob('*/toolchains/llvm/prebuilt/*/bin/clang++*')) if ndk.is_dir() else []
    found = [f for f in found if f.name in ('clang++', 'clang++.exe')]
    return str(found[-1]) if found else 'clang++'


def version_of(name):
    """steamworks_sdk_099u -> (0, 99), _135a -> (1, 35)"""
    m = re.search(r'_(\d)(\d\d)[a-z]?$', name)
    return (int(m.group(1)), int(m.group(2))) if m else None


class Sdk:
    def __init__(self, clang, folder, system):
        self.clang, self.folder, self.system, self.name = clang, folder, system, folder.name.replace('steamworks_sdk_', '')
        self.notes = []
        heads = []
        for h in sorted(folder.glob('isteam*.h')):
            if "#error \"This file isn't used" not in h.read_text('latin-1') and h.name != 'isteamps3overlayrenderer.h':
                heads.append(h.name)
        if (folder / 'steam_gameserver.h').exists():
            heads.append('steam_gameserver.h')
        self.source = '#include "steam_api.h"\n' + ''.join(f'#include "{h}"\n' for h in heads)

    def run(self, target, text, *more):
        with tempfile.TemporaryDirectory() as t:
            f = pathlib.Path(t) / 'x.cpp'
            f.write_text(text)
            r = subprocess.run([self.clang, '--target=' + target, '-ffreestanding', '-std=c++11', '-w', '-nostdinc++', '-nostdlibinc', '-I',
                                str(self.system), '-I', str(self.folder), '-DPOSIX', '-DOSX', *more, str(f)], capture_output=True)
        if r.returncode:
            raise SystemExit(f'{self.name}: {target}: ' + r.stderr.decode('utf-8', 'replace')[:2000])
        return r.stdout

    @staticmethod
    def declared(node):
        for c in node.get('inner', []):
            if c.get('kind') in ('NamespaceDecl', 'LinkageSpecDecl'):
                yield from Sdk.declared(c)
            else:
                yield c

    def read(self):
        tree = json.loads(self.run('i386-apple-macosx10.7', self.source, '-fsyntax-only', '-Xclang', '-ast-dump=json'))
        self.typedefs, self.records, self.classes, enums = {}, set(), {}, {}
        for c in self.declared(tree):
            kind, name = c.get('kind'), c.get('name')
            if kind in ('TypedefDecl', 'TypeAliasDecl'):
                self.typedefs[name] = c['type']['qualType']
            elif kind == 'EnumDecl' and name:
                enums[name] = c.get('fixedUnderlyingType', {}).get('qualType', 'int')
            elif kind == 'CXXRecordDecl' and name and c.get('completeDefinition'):
                self.records.add(name)
                if name.startswith('ISteam'):
                    self.classes[name] = c
                    for e in c['inner']:
                        if e.get('kind') == 'EnumDecl' and e.get('name'):
                            enums[e['name']] = enums[name + '::' + e['name']] = e.get('fixedUnderlyingType', {}).get('qualType', 'int')
        for name, t in self.typedefs.items():
            if t == 'enum ' + name:  # typedef enum { ... } name;
                enums.setdefault(name, 'int')
        self.typedefs.update(enums)
        self.wanted = set()  # records a method gives or takes by address or by value
        self.methods = {n: self.methods_of(n, c) for n, c in self.classes.items()}
        self.sizes()
        return self

    # 'this' and the destructors aside: (result, [arguments]) with our letters; a record's size stands as {name}
    def methods_of(self, cls, node):
        if node.get('bases'):
            self.notes.append(f'{cls} derives from another class: left out')
            return None
        out = []
        for m in node['inner']:
            if not m.get('virtual'):
                continue
            if m['kind'] == 'CXXDestructorDecl':
                out += ['v', 'v']
            elif m['kind'] == 'CXXMethodDecl':
                out.append(self.word(cls, m))
        return out

    def plain(self, t):
        """(type without const and typedefs, number of addresses on the way to it)"""
        depth = 0
        while True:
            t = re.sub(r'\b(const|volatile|struct|class|enum)\b', '', t).strip()
            if '(' in t:
                return t, depth
            if t[-1:] in '*&':
                t, depth = t[:-1], depth + 1
            elif t in self.typedefs and self.typedefs[t].split()[-1] != t:  # not "typedef struct T T"
                t = self.typedefs[t]
            else:
                return t, depth

    def word(self, cls, m):
        q = m['type']['qualType']
        args = [p['type']['qualType'] for p in m.get('inner', []) if p['kind'] == 'ParmVarDecl']
        if '(*' in q:
            return '-'
        name = m['name']
        t, depth = self.plain(q[:q.index('(')])
        if '(' in t:
            return '-'
        if depth == 0:
            result = BUILTIN.get(t) or BY_VALUE.get(t)
            if result is None and t in self.records:
                self.wanted.add(t)
                result = 'R{%s}' % t
        elif depth == 1 and t == 'char':
            result = 'S'
        elif depth == 1 and (t.startswith('ISteam') or 'GetISteam' in name):
            result = 'I'
        elif depth == 1 and t in self.records:
            self.wanted.add(t)
            result = 'D{%s}:' % t
        elif depth == 1:
            result = 'p'
        else:
            result = None
        if result is None:
            self.notes.append(f'{cls}::{name}: result {q}')
            return '-'
        out = result
        for a in args:
            letter = self.argument(cls, a)
            if letter is None:
                self.notes.append(f'{cls}::{name}: argument {a}')
                return '-'
            out += letter
        return out

    def argument(self, cls, a):
        t, depth = self.plain(a)
        if '(' in t:
            return None
        if depth == 0:
            return BUILTIN.get(t) or BY_VALUE.get(t)
        if t == 'ISteamMatchmakingServerListResponse':
            # Up to SDK 1.05 its methods have no request among their arguments.
            return '2' if 'HServerListRequest' in self.typedefs else '1'
        if t in ANSWERS:
            return ANSWERS[t]
        if t.startswith('ISteam') or t in ('unsigned long', 'long'):
            return None
        if depth == 2:
            return 'A' if t == 'MatchMakingKeyValuePair_t' else 'Z' if t == 'char' and 'const' not in a else None
        if depth > 2:
            return None
        if t == 'SteamParamStringArray_t':
            return 'T'
        if t in self.records:
            self.wanted.add(t)
            return 'p{%s}' % t
        return 'p'

    def sizes(self):
        names = sorted(self.wanted)
        text = self.source + ''.join(f'extern "C" {{ extern const unsigned size_{n} = sizeof({n}); {n} give_{n}({n}* p) {{ return *p; }} }}\n'
                                     for n in names)
        self.size = {}
        for target in ('i386-apple-macosx10.7', 'aarch64-linux-android29'):
            ir = self.run(target, text, '-S', '-emit-llvm', '-O0', '-o', '-').decode('utf-8', 'replace')
            for n, size in re.findall(r'^@size_(\w+) = .*?constant i32 (\d+)', ir, re.M):
                self.size.setdefault(n, []).append(int(size))
            if target.startswith('aarch64'):
                self.how = {}
                for n in names:
                    line = re.search(r'^define .*@give_%s\(.*$' % re.escape(n), ir, re.M)
                    head = line.group(0) if line else ''
                    self.how[n] = ('f' if re.search(r'\bfloat\b|%"?(struct|class)[^*(]*@give', head) and 'i64' not in head.split('@')[0]
                                   and 'void' not in head.split('@')[0] else 'x')

    def finish(self, packed):
        for cls, words in self.methods.items():
            if words:
                self.methods[cls] = [self.sized(cls, w, packed) for w in words]

    def sized(self, cls, w, packed):
        for n in re.findall(r'\{(\w+)\}', w):
            guest, host = self.size[n]
            if guest != host and n not in packed:
                self.notes.append(f'{cls}: {n} has {guest} bytes in a 32-bit program, {host} in the client')
                return '-'
        w = re.sub(r'p\{\w+\}', 'p', w)
        w = re.sub(r'D\{(\w+)\}', lambda m: 'D%d' % self.size[m.group(1)][0], w)
        w = re.sub(r'R\{(\w+)\}', lambda m: 'R%d%s' % (self.size[m.group(1)][0], self.how[m.group(1)]), w)
        return w

    def versions(self):
        by_upper = {c[1:].upper(): c for c in self.classes}
        seen = {}
        for h in sorted(self.folder.glob('*.h')):
            for base, version in re.findall(r'^\s*#\s*define\s+([A-Za-z0-9]+)_INTERFACE_VERSION\w*\s+"([^"]+)"', h.read_text('latin-1'), re.M):
                cls = by_upper.get(base.upper())
                if cls and self.methods.get(cls):
                    seen[version] = self.methods[cls]
                elif h.name.startswith('isteam') and not cls:
                    self.notes.append(f'no class for {version}')
        return seen


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('sdks', type=pathlib.Path)
    ap.add_argument('--out', type=pathlib.Path,
                    default=pathlib.Path(__file__).resolve().parent.parent / 'runtime/third_party/aarchx/src/mlr_steam_table.inc')
    ap.add_argument('--notes', action='store_true', help='say what is not crossed')
    a = ap.parse_args()
    clang = find_clang()
    folders = [d for d in sorted(a.sdks.iterdir()) if d.is_dir() and version_of(d.name) and version_of(d.name) <= LAST_SDK]
    if not folders:
        sys.exit('no steamworks_sdk_* folders there')
    with tempfile.TemporaryDirectory() as t:
        system = pathlib.Path(t)
        for name, text in SYSTEM.items():
            if text:
                (system / name).write_text(text)
        with concurrent.futures.ThreadPoolExecutor(max(2, (os.cpu_count() or 4) // 2)) as pool:
            read = list(pool.map(lambda d: Sdk(clang, d, system).read(), folders))
    # Since 1.23 the SDK packs its records for Macs to 4 bytes, which is how a 32-bit program always saw them, and the client is
    # newer than that: what an older SDK says of a 64-bit program does not count.
    packed = {}
    for sdk in read:
        packed.update({n: guest == host for n, (guest, host) in sdk.size.items()})
    packed = {n for n, same in packed.items() if same}
    for sdk in read:
        sdk.finish(packed)
    table, origin, notes = {}, {}, collections.Counter()
    for sdk in read:
        for version, words in sdk.versions().items():
            old = table.get(version)
            # Valve appends methods without a new version: the longest list wins.
            if old is None or len(words) > len(old):
                if old is not None and words[:len(old)] != old:
                    notes[f'{version}: {sdk.name} is not {origin[version]} with methods appended'] += 1
                table[version], origin[version] = words, sdk.name
            elif old[:len(words)] != words:
                notes[f'{version}: {sdk.name} differs from {origin[version]}, which is kept: '
                      + ' '.join(f'{i}:{x}/{y}' for i, (x, y) in enumerate(zip(words, old)) if x != y)] += 1
        for n in sdk.notes:
            notes[n] += 1
    lines = ['/* Steam\'s interfaces as 32-bit Mac programs call them: version, and for every place in the class what its method',
             ' * answers and takes. Made by tools/steam_interfaces.py, which explains the letters; not to be edited. */']
    for version in sorted(table):
        words = ' '.join(table[version])
        rows = re.findall(r'.{1,120}(?:\s|$)', words)
        lines.append('{ "%s",' % version)
        lines += ['  "%s"%s' % (r, ' },' if i == len(rows) - 1 else '') for i, r in enumerate(rows)]
    a.out.write_bytes(('\n'.join(lines) + '\n').encode('ascii'))
    count = sum(len(w) for w in table.values())
    print(f'{len(folders)} SDKs, {len(table)} versions, {count} methods, {sum(w.count("-") for w in table.values())} not crossed: {a.out}')
    if a.notes:
        for n, c in sorted(notes.items()):
            print(f'  {c:3d} x {n}')


if __name__ == '__main__':
    main()
