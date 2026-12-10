#!/usr/bin/env python3
"""Builds runtime/frameworks/discord_stub_table.inl: how each function of the Discord Social SDK's C API
(libdiscord_partner_sdk.dylib, cdiscord.h) is answered by the runtime's offline stub (discord_stub.cpp).

Input: the text of the SDK's generated C++ wrapper discordpp.h (Discord's public documentation page
"discordpp_8h_source.html", saved and stripped of HTML; only function signatures and how the wrapper calls them are read,
nothing of it is copied into the runtime). The wrapper shows for every C function whether it returns a value, a bool
"optional present", or fills an out parameter, and that parameter's type.

Usage: python tools\\gen_discord_stub.py <discordpp.txt> [imports.txt ...]
       imports.txt: one imported symbol per line (llvm-objdump --bind of a game); missing ones are reported.
"""
import re
import sys
from pathlib import Path

OUT = Path(__file__).resolve().parent.parent / "runtime" / "frameworks" / "discord_stub_table.inl"

# Out-parameter types whose layout is {pointer, size}: an empty string / span is written (pointer from Discord_Alloc so
# the wrapper's Discord_Free of it is valid).
BUF_SUFFIXES = ("Span",)
BUF_TYPES = {"Discord_String"}
ZERO24_TYPES = {"Discord_Properties"}          # {size, keys, values}: zeroed, Discord_FreeProperties ignores it
SCALAR_OUT = {"uint64_t": 8, "int64_t": 8, "uint32_t": 4, "int32_t": 4, "bool": 1, "float": 4, "double": 8}
FLOAT_RET = {"float", "double"}


def statement(lines, i, col):
    """The call starting at lines[i][col:] up to its closing parenthesis."""
    text, depth, j, k = "", 0, i, col
    started = False
    while j < len(lines):
        s = lines[j]
        while k < len(s):
            ch = s[k]
            text += ch
            if ch == "(":
                depth += 1
                started = True
            elif ch == ")":
                depth -= 1
                if started and depth == 0:
                    return text
            k += 1
        text += " "
        j += 1
        k = 0
    return text


def split_args(call):
    inner = call[call.index("(") + 1:-1]
    args, depth, cur = [], 0, ""
    for ch in inner:
        if ch in "(<[{":
            depth += 1
        elif ch in ")>]}":
            depth -= 1
        if ch == "," and depth == 0:
            args.append(cur.strip())
            cur = ""
        else:
            cur += ch
    if cur.strip():
        args.append(cur.strip())
    return args


def decl_type(lines, i, var):
    for j in range(i, max(-1, i - 12), -1):
        m = re.match(r"\s*([\w:]+)\s+" + re.escape(var) + r"\s*(?:;|\{\}|=)", lines[j])
        if m:
            return m.group(1)
    return None


def main():
    lines = Path(sys.argv[1]).read_text(encoding="utf-8").splitlines()
    table = {}
    conflicts = []
    call_re = re.compile(r"(?:(\w+)\s*=\s*)?\bDiscord_(\w+)\(")
    for i, line in enumerate(lines):
        for m in call_re.finditer(line):
            name = "Discord_" + m.group(2)
            if line[:m.start()].rstrip().endswith(("<", "::")):
                continue
            call = statement(lines, i, m.start(0) + (len(m.group(0)) - len(name) - 1))
            args = split_args(call)
            target = m.group(1)
            if target is None and line[:m.start()].rstrip().endswith("return"):
                target = "return"   # Discord_InstallAllocator: an enum status
            if name == "Discord_Alloc":
                ent = ("kAlloc", 0, 0)
            elif name == "Discord_Free":
                ent = ("kFree", 0, 0)
            elif target in ("returnIsNonNull__",):
                ent = ("kRetZero", 0, 0)
            elif target is not None:
                t = decl_type(lines, i, target) or ""
                ent = ("kRetFloat", 0, 0) if t in FLOAT_RET else ("kRetZero", 0, 0)
            elif re.search(r"_(Init|InitWithBases|InitWithOptions|Clone)$", name):
                ent = ("kInit", 0, 0)
            else:
                ent = ("kVoid", 0, 0)
                for idx, a in enumerate(args):
                    am = re.fullmatch(r"&(\w+)", a)
                    if not am or am.group(1) in ("instance_",):
                        continue
                    t = decl_type(lines, i, am.group(1))
                    if t is None:
                        continue
                    # The register of the out parameter: a Discord_String / span passed by value (the wrapper's
                    # x__str / x__span) takes two (16-byte struct in x[n], x[n+1]).
                    idx = sum(2 if re.search(r"__(str|span)$", p) else 1 for p in args[:idx])
                    if t in BUF_TYPES or t.endswith(BUF_SUFFIXES):
                        ent = ("kOutBuf", idx, 16)
                    elif t in ZERO24_TYPES:
                        ent = ("kOutZero", idx, 24)
                    elif t in SCALAR_OUT:
                        ent = ("kOutZero", idx, SCALAR_OUT[t])
                    elif t.startswith("Discord_") and t[8:9].isupper() and not t.endswith(("Type", "Types")):
                        ent = ("kOutObject", idx, 8)
                    else:
                        ent = ("kOutZero", idx, 4)   # an enum
                    break
            if name in table and table[name] != ent:
                conflicts.append((name, table[name], ent))
                # A returning use wins over a statement use (the wrapper ignores some results).
                if table[name][0] in ("kRetZero", "kRetFloat"):
                    continue
            table[name] = ent
    for extra in ("Discord_FreeProperties", "Discord_RunCallbacks", "Discord_SetFreeThreaded"):
        table.setdefault(extra, ("kVoid", 0, 0))

    for c in conflicts:
        print("note: two uses of", c, file=sys.stderr)
    missing = []
    for imp in sys.argv[2:]:
        for s in Path(imp).read_text(encoding="utf-8-sig").split():
            s = s.strip()
            if s.startswith("_Discord_") and s[1:] not in table:
                missing.append(s)
    for s in missing:
        print("not in the wrapper:", s, file=sys.stderr)

    out = ["// Generated by tools/gen_discord_stub.py from the Discord Social SDK's discordpp.h (signatures only). Do not edit.",
           "// { C symbol, how the stub answers, out-parameter index, out-parameter size }"]
    for name in sorted(table):
        k, idx, size = table[name]
        out.append(f'{{"_{name}", StubKind::{k}, {idx}, {size}}},')
    OUT.write_text("\n".join(out) + "\n", encoding="utf-8", newline="\n")
    kinds = {}
    for k, _, _ in table.values():
        kinds[k] = kinds.get(k, 0) + 1
    print(f"{len(table)} functions -> {OUT}; {kinds}; {len(missing)} imports missing")


if __name__ == "__main__":
    main()
