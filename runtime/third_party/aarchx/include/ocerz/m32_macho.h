/*
 * Machlator: the numbers of the Mach-O file format the 32-bit loader (src/m32_dyld.c, src/m32_thread.c) names.
 * Upstream takes them from macOS's <mach-o/...> headers. They are the format's published constants, written down here
 * under the same names; the loader reads the structures by their byte offsets and needs no declarations of them.
 */
#ifndef OCERZ_M32_MACHO_H
#define OCERZ_M32_MACHO_H

#define MH_MAGIC      0xfeedfaceu
#define MH_MAGIC_64   0xfeedfacfu
#define FAT_MAGIC     0xcafebabeu
#define FAT_MAGIC_64  0xcafebabfu
#define MH_TWOLEVEL   0x80u

#define CPU_TYPE_I386   7
#define CPU_TYPE_X86_64 0x01000007

/* load commands */
#define LC_REQ_DYLD          0x80000000u
#define LC_SEGMENT           0x1
#define LC_SYMTAB            0x2
#define LC_UNIXTHREAD        0x5
#define LC_DYSYMTAB          0xb
#define LC_LOAD_DYLIB        0xc
#define LC_ID_DYLIB          0xd
#define LC_LOAD_DYLINKER     0xe
#define LC_LOAD_WEAK_DYLIB   (0x18 | LC_REQ_DYLD)
#define LC_SEGMENT_64        0x19
#define LC_RPATH             (0x1c | LC_REQ_DYLD)
#define LC_REEXPORT_DYLIB    (0x1f | LC_REQ_DYLD)
#define LC_LAZY_LOAD_DYLIB   0x20
#define LC_DYLD_INFO         0x22
#define LC_DYLD_INFO_ONLY    (0x22 | LC_REQ_DYLD)
#define LC_LOAD_UPWARD_DYLIB (0x23 | LC_REQ_DYLD)
#define LC_MAIN              (0x28 | LC_REQ_DYLD)

/* symbols */
#define N_TYPE     0x0e
#define N_EXT      0x01
#define N_SECT     0x0e
#define N_WEAK_REF 0x0040
#define INDIRECT_SYMBOL_LOCAL 0x80000000u
#define INDIRECT_SYMBOL_ABS   0x40000000u

/* sections */
#define SECTION_TYPE                0x000000ffu
#define S_ATTR_PURE_INSTRUCTIONS    0x80000000u
#define S_ATTR_SELF_MODIFYING_CODE  0x04000000u
#define S_ATTR_SOME_INSTRUCTIONS    0x00000400u
#define S_NON_LAZY_SYMBOL_POINTERS  0x6
#define S_LAZY_SYMBOL_POINTERS      0x7
#define S_SYMBOL_STUBS              0x8
#define S_MOD_INIT_FUNC_POINTERS    0x9
#define S_THREAD_LOCAL_REGULAR      0x11
#define S_THREAD_LOCAL_ZEROFILL     0x12

/* dyld info: rebasing */
#define REBASE_TYPE_POINTER                               1
#define REBASE_OPCODE_MASK                                0xf0
#define REBASE_IMMEDIATE_MASK                             0x0f
#define REBASE_OPCODE_DONE                                0x00
#define REBASE_OPCODE_SET_TYPE_IMM                        0x10
#define REBASE_OPCODE_SET_SEGMENT_AND_OFFSET_ULEB         0x20
#define REBASE_OPCODE_ADD_ADDR_ULEB                       0x30
#define REBASE_OPCODE_ADD_ADDR_IMM_SCALED                 0x40
#define REBASE_OPCODE_DO_REBASE_IMM_TIMES                 0x50
#define REBASE_OPCODE_DO_REBASE_ULEB_TIMES                0x60
#define REBASE_OPCODE_DO_REBASE_ADD_ADDR_ULEB             0x70
#define REBASE_OPCODE_DO_REBASE_ULEB_TIMES_SKIPPING_ULEB  0x80

/* binding */
#define BIND_TYPE_POINTER                                 1
#define BIND_TYPE_TEXT_PCREL32                            3
#define BIND_SPECIAL_DYLIB_SELF                           0
#define BIND_SPECIAL_DYLIB_MAIN_EXECUTABLE                (-1)
#define BIND_SPECIAL_DYLIB_FLAT_LOOKUP                    (-2)
#define BIND_SYMBOL_FLAGS_WEAK_IMPORT                     0x1
#define BIND_OPCODE_MASK                                  0xf0
#define BIND_IMMEDIATE_MASK                               0x0f
#define BIND_OPCODE_DONE                                  0x00
#define BIND_OPCODE_SET_DYLIB_ORDINAL_IMM                 0x10
#define BIND_OPCODE_SET_DYLIB_ORDINAL_ULEB                0x20
#define BIND_OPCODE_SET_DYLIB_SPECIAL_IMM                 0x30
#define BIND_OPCODE_SET_SYMBOL_TRAILING_FLAGS_IMM         0x40
#define BIND_OPCODE_SET_TYPE_IMM                          0x50
#define BIND_OPCODE_SET_ADDEND_SLEB                       0x60
#define BIND_OPCODE_SET_SEGMENT_AND_OFFSET_ULEB           0x70
#define BIND_OPCODE_ADD_ADDR_ULEB                         0x80
#define BIND_OPCODE_DO_BIND                               0x90
#define BIND_OPCODE_DO_BIND_ADD_ADDR_ULEB                 0xa0
#define BIND_OPCODE_DO_BIND_ADD_ADDR_IMM_SCALED           0xb0
#define BIND_OPCODE_DO_BIND_ULEB_TIMES_SKIPPING_ULEB      0xc0

/* the export trie */
#define EXPORT_SYMBOL_FLAGS_KIND_MASK          0x03
#define EXPORT_SYMBOL_FLAGS_KIND_ABSOLUTE      0x02
#define EXPORT_SYMBOL_FLAGS_REEXPORT           0x08
#define EXPORT_SYMBOL_FLAGS_STUB_AND_RESOLVER  0x10

#endif
