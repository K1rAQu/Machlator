#!/usr/bin/env python3
"""Writes runtime/graphics/gl/gl_entries.inc: the GL functions macOS exports and how each is bound.

Usage: python tools/gen_gl_entries.py <OpenGL.tbd> <libGL.tbd> <gl.xml> <out.inc>

The names are the gl* functions OpenGL.framework (and its libGL.dylib) export in the macOS SDK, so dlsym answers NULL
for what a Mac does not have (glu* and Apple's private glc* are not among them). Signatures come from Khronos gl.xml.
A function is bound straight to the host's GL entry point unless the Apple arm64 and AAPCS64 calling conventions
disagree for it:
  - a return narrower than 32 bits (GLboolean ...): the Apple caller relies on the callee extending it;
  - GLhandleARB, a pointer on macOS and a 32-bit integer elsewhere: returned zero-extended;
  - two or more stack arguments not all 8 bytes wide: Apple packs them at their natural size, AAPCS64 gives each an
    8-byte slot, so a thunk moves them.
Names gl.xml does not have, and the APPLE / ATI(X) extensions, are bound to nothing (the host GL does not implement
them; each is added when a game is seen to use one).

It also lists the extensions a Mac cannot have: those with a desktop GL function (gl.xml) that is not bound here. The
runtime leaves them out of the host GL's extension list, as a game looks their functions up when they are listed.
"""
import re
import sys
import xml.etree.ElementTree as ET

INT_SIZE = {
    'GLenum': 4, 'GLboolean': 1, 'GLbitfield': 4, 'GLbyte': 1, 'GLubyte': 1, 'GLshort': 2, 'GLushort': 2, 'GLint': 4,
    'GLuint': 4, 'GLsizei': 4, 'GLchar': 1, 'GLcharARB': 1, 'GLhalf': 2, 'GLhalfARB': 2, 'GLhalfNV': 2, 'GLfixed': 4,
    'GLclampx': 4, 'GLintptr': 8, 'GLsizeiptr': 8, 'GLintptrARB': 8, 'GLsizeiptrARB': 8, 'GLint64': 8, 'GLuint64': 8,
    'GLint64EXT': 8, 'GLuint64EXT': 8, 'GLsync': 8, 'GLhandleARB': 8, 'GLvdpauSurfaceNV': 8, 'GLeglImageOES': 8,
    'GLeglClientBufferEXT': 8, 'GLDEBUGPROC': 8, 'GLDEBUGPROCARB': 8, 'GLDEBUGPROCKHR': 8, 'GLDEBUGPROCAMD': 8,
    'GLVULKANPROCNV': 8, 'void': 0,
}
FLOAT_SIZE = {'GLfloat': 4, 'GLclampf': 4, 'GLdouble': 8, 'GLclampd': 8}
SMALL_RETURNS = {'GLboolean', 'GLbyte', 'GLubyte', 'GLshort', 'GLushort', 'GLchar'}


def tbd_symbols(path):
    text = open(path, encoding='utf-8').read()
    out = set()
    for m in re.finditer(r'symbols:\s*\[([^\]]*)\]', text):
        out.update(s.strip() for s in m.group(1).replace('\n', ' ').split(',') if s.strip())
    return out


def type_of(elem, name):
    text = ''.join(elem.itertext())
    return text[:text.rfind(name)].strip()


def arg_class(t):
    """('i' | 'f', size, C type) of one parameter."""
    if '*' in t:
        return 'i', 8, 'void*'
    base = t.replace('const', '').strip()
    if base in FLOAT_SIZE:
        return 'f', FLOAT_SIZE[base], 'float' if FLOAT_SIZE[base] == 4 else 'double'
    if base in INT_SIZE:
        size = INT_SIZE[base]
        return 'i', size, 'uint64_t' if size == 8 else 'uint32_t'
    raise SystemExit(f'unknown GL type {t!r}')


def stack_layouts(params):
    """Apple and AAPCS64 offsets of the stack arguments: [(size, apple_off, aapcs_off)]."""
    ni = nf = 0
    stack = []
    for t in params:
        k, size, _ = arg_class(t)
        if k == 'i' and ni < 8:
            ni += 1
        elif k == 'f' and nf < 8:
            nf += 1
        else:
            stack.append(size)
    apple = aapcs = 0
    out = []
    for size in stack:
        apple = (apple + size - 1) // size * size
        out.append((size, apple, aapcs))
        apple += size
        aapcs += 8
    return out


def main():
    ogl, libgl, xml_path, out_path = sys.argv[1:5]
    names = sorted(s[1:] for s in tbd_symbols(ogl) | tbd_symbols(libgl) if re.match(r'_gl[A-Z]', s))
    root = ET.parse(xml_path).getroot()
    cmds = {}
    for c in root.find('commands').findall('command'):
        proto = c.find('proto')
        name = proto.find('name').text
        cmds[name] = (type_of(proto, name), [type_of(p, p.find('name').text) for p in c.findall('param')])

    entries, small, handles, stacks = [], [], [], []
    for n in names:
        if n not in cmds or re.search(r'(APPLE|ATIX?)$', n):
            entries.append((n, 'kNone', -1))
            continue
        ret, params = cmds[n]
        base_ret = ret.replace('const', '').strip()
        layout = stack_layouts(params)
        stack_differs = len(layout) >= 2 and any(a != b for _, a, b in layout)
        if stack_differs and (base_ret in SMALL_RETURNS or base_ret == 'GLhandleARB'):
            raise SystemExit(f'{n}: a narrow return and stack arguments to move: no thunk does both')
        if base_ret in SMALL_RETURNS:
            entries.append((n, 'kThunk', -1))
            small.append((n, params))
        elif base_ret == 'GLhandleARB':
            entries.append((n, 'kThunk', -1))
            handles.append((n, params))
        elif stack_differs:
            entries.append((n, 'kThunk', -1))
            stacks.append((n, layout))
        else:
            entries.append((n, 'kDirect', -1))
    i = next((k for k, e in enumerate(entries) if e[0] == 'glGetAttachedObjectsARB'), None)
    if i is not None:
        entries[i] = ('glGetAttachedObjectsARB', 'kThunk', -1)
        handles.append(('glGetAttachedObjectsARB', None))

    bound = {n for n, k, _ in entries if k != 'kNone'}
    without_mac = []
    for ext in root.find('extensions').findall('extension'):
        if not {'gl', 'glcore'} & set(ext.get('supported', '').split('|')):
            continue
        need = {c.get('name') for r in ext.findall('require') if r.get('api') in (None, 'gl', 'glcore')
                for c in r.findall('command')}
        if need - bound:
            without_mac.append(ext.get('name'))
    without_mac.sort()

    order = [n for n, _ in small] + [n for n, _ in handles] + [n for n, _ in stacks]
    entries = [(n, k, order.index(n) if k == 'kThunk' else -1) for n, k, _ in entries]

    def proto(params):
        decl = ', '.join(f'{arg_class(t)[2]} a{i}' for i, t in enumerate(params))
        call = ', '.join(f'a{i}' for i in range(len(params)))
        return decl, call

    lines = [
        '// Generated by tools/gen_gl_entries.py from the macOS SDK\'s OpenGL.tbd / libGL.tbd and Khronos gl.xml: do not',
        '// edit. Included by gl_entry.cpp: kGlEntries, the thunks and kGlThunks (by thunk index).',
        f'// {len(names)} names: {sum(e[1] == "kDirect" for e in entries)} direct, '
        f'{len(small)} narrow returns, {len(handles)} GLhandleARB, {len(stacks)} stack layouts, '
        f'{sum(e[1] == "kNone" for e in entries)} bound to nothing.',
        '',
        'constexpr GlEntry kGlEntries[] = {',
    ]
    lines += [f'    {{"{n}", GlBind::{k}, {i}}},' for n, k, i in entries]
    lines += ['};', '']
    lines.append(f'// {len(without_mac)} extensions with a function a Mac does not export (left out of the host\'s list).')
    lines.append('constexpr const char* kGlExtensionsWithoutMacFunctions[] = {')
    lines += [f'    "{n}",' for n in without_mac]
    lines += ['};', '']
    idx = 0
    thunk_names = []
    for n, params in small:
        decl, call = proto(params)
        lines.append(f'extern "C" uint32_t mlr_gl_{n}({decl}) {{')
        lines.append(f'    using F = uint8_t (*)({", ".join(arg_class(t)[2] for t in params)});')
        lines.append(f'    return reinterpret_cast<F>(g_gl_thunk_targets[{idx}])({call});')
        lines.append('}')
        thunk_names.append(n)
        idx += 1
    for n, params in handles:
        if params is None:
            # Written in gl_entry.cpp: it widens an array of handles.
            lines.append(f'extern "C" void mlr_gl_{n}(uint32_t, int32_t, int32_t*, void**);')
            thunk_names.append(n)
            idx += 1
            continue
        decl, call = proto(params)
        lines.append(f'extern "C" uint64_t mlr_gl_{n}({decl}) {{')
        lines.append(f'    using F = uint32_t (*)({", ".join(arg_class(t)[2] for t in params)});')
        lines.append(f'    return reinterpret_cast<F>(g_gl_thunk_targets[{idx}])({call});')
        lines.append('}')
        thunk_names.append(n)
        idx += 1
    for n, layout in stacks:
        frame = (len(layout) * 8 + 16 + 15) // 16 * 16
        body = [f'"    .globl mlr_gl_{n}\\n"', f'"    .p2align 2\\n"', f'"mlr_gl_{n}:\\n"',
                f'"    sub sp, sp, #{frame}\\n"', f'"    stp x29, x30, [sp, #{frame - 16}]\\n"',
                f'"    add x29, sp, #{frame - 16}\\n"']
        for size, apple, aapcs in layout:
            ld = {1: 'ldrb w9', 2: 'ldrh w9', 4: 'ldr w9', 8: 'ldr x9'}[size]
            body.append(f'"    {ld}, [sp, #{frame + apple}]\\n"')
            body.append(f'"    str x9, [sp, #{aapcs}]\\n"')
        body += [f'"    adrp x16, g_gl_thunk_targets\\n"', f'"    add x16, x16, :lo12:g_gl_thunk_targets\\n"',
                 f'"    ldr x16, [x16, #{idx * 8}]\\n"', '"    blr x16\\n"',
                 f'"    ldp x29, x30, [sp, #{frame - 16}]\\n"', f'"    add sp, sp, #{frame}\\n"', '"    ret\\n"']
        lines.append(f'// {n}: stack arguments (size, Apple offset, AAPCS64 offset) {layout}')
        lines.append('asm(".text\\n"')
        lines += ['    ' + b for b in body]
        lines.append(');')
        lines.append(f'extern "C" void mlr_gl_{n}();')
        thunk_names.append(n)
        idx += 1
    lines += ['', f'constexpr size_t kGlThunkCount = {idx};', 'void* const kGlThunks[kGlThunkCount] = {']
    lines += [f'    reinterpret_cast<void*>(&mlr_gl_{n}),' for n in thunk_names]
    lines += ['};', '']
    open(out_path, 'w', encoding='utf-8').write('\n'.join(lines))
    print(f'{out_path}: {len(names)} names, {idx} thunks')


if __name__ == '__main__':
    main()
