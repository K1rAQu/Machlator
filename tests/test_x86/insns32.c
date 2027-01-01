// Instructions of a 32-bit program, each with eight sets of values. The same file is built twice: as a Mac program for the
// translator and as a Linux program for the PC's own processor (run_32bit_test.py); both print the registers, the flags that
// are defined and the memory, and the lines have to be the same.
#ifdef __linux__
typedef unsigned uint32_t;
typedef unsigned long long uint64_t;
static int sys(int n, int a, const void* b, int c)
{
    int r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "b"(a), "c"(b), "d"(c) : "memory");
    return r;
}
static void put(const char* s, int n) { sys(4, 1, s, n); }
static void end(void) { for (;;) sys(1, 0, 0, 0); }
#define NAME(x) #x
#else
#include "mac32.h"
static void put(const char* s, int n) { write(1, s, (size_t)n); }
static void end(void) { exit(0); }
#define NAME(x) "_" #x
#endif

typedef struct {
    uint32_t a, c, d, b, si, di, flags;
    void* body;
    uint32_t saved;  // the stack pointer
    uint32_t pad[7];
    unsigned char m[192] __attribute__((aligned(16)));
} __attribute__((aligned(16))) State;
_Static_assert(__builtin_offsetof(State, m) == 64, "the bodies say 64(%ebp)");

// run(state): loads everything, calls the body with ebp at the state, stores everything
void run(State*);
__asm__(".text\n.globl " NAME(run) "\n" NAME(run) ":\n"
        "pushl %ebp\npushl %ebx\npushl %esi\npushl %edi\n"
        "movl 20(%esp), %ebp\n"
        "movl %esp, 32(%ebp)\nandl $-16, %esp\nsubl $64, %esp\n"
        "fninit\nmovw $0x27f, 36(%ebp)\nfldcw 36(%ebp)\n"  // as precise as a double: the translator's x87 has no more
        "pushl 24(%ebp)\npopfl\n"
        "movl 0(%ebp), %eax\nmovl 4(%ebp), %ecx\nmovl 8(%ebp), %edx\nmovl 12(%ebp), %ebx\nmovl 16(%ebp), %esi\nmovl 20(%ebp), %edi\n"
        "call *28(%ebp)\n"
        "pushfl\npopl 24(%ebp)\ncld\n"
        "movl %eax, 0(%ebp)\nmovl %ecx, 4(%ebp)\nmovl %edx, 8(%ebp)\nmovl %ebx, 12(%ebp)\nmovl %esi, 16(%ebp)\nmovl %edi, 20(%ebp)\n"
        "fninit\n"
        "movl 32(%ebp), %esp\n"
        "popl %edi\npopl %esi\npopl %ebx\npopl %ebp\nret\n");

enum { CF = 1, PF = 4, AF = 16, ZF = 64, SF = 128, DF = 1024, OF = 2048, ALL = CF | PF | AF | ZF | SF | OF, LOGIC = ALL & ~AF, NONE = 0 };
#define BODIES(X) \
    /* the one-byte forms 64-bit code has given up */ \
    X(inc_dec, ALL & ~CF, "incl %eax\n decl %ecx\n incw %dx\n decw %bx\n incl %esi\n decl %edi") \
    X(push_pop, ALL, "pushl %eax\n pushw %cx\n pushw $0x1234\n popl %ebx\n popl %edx\n pushl $-5\n popl %esi\n pushl 64(%ebp)\n popl 68(%ebp)") \
    X(pushal_popal, ALL, "pushal\n addl $1, 28(%esp)\n addl $2, (%esp)\n movl $77, 12(%esp)\n popal") \
    X(pushaw_popaw, ALL, "pushaw\n incw 14(%esp)\n popaw") \
    X(pushf_popf, ALL, "pushfl\n xorl $0x8d5, (%esp)\n popfl") \
    X(pushfw, ALL, "pushfw\n popw %ax\n andw $0x8d5, %ax") \
    X(daa, ALL & ~OF, "daa") \
    X(das, ALL & ~OF, "das") \
    X(aaa, CF | AF, "aaa") \
    X(aas, CF | AF, "aas") \
    X(aam, ZF | SF | PF, "aam") \
    X(aad, ZF | SF | PF, "aad") \
    X(aam_16, ZF | SF | PF, ".byte 0xd4, 16") \
    X(salc, ALL, ".byte 0xd6") \
    X(lahf_sahf, ALL, "lahf\n movb %ah, %cl\n movb %dl, %ah\n sahf\n lahf") \
    X(enter_leave, ALL, "enter $16, $0\n movl %esp, %eax\n subl %ebp, %eax\n leave") \
    X(enter_nested, NONE, "enter $8, $2\n movl (%ebp), %eax\n subl -4(%ebp), %eax\n leave\n movl $0, %eax") \
    X(ret_n, ALL, "pushl %eax\n pushl %ecx\n movl %esp, %esi\n call 1f\n subl %esp, %esi\n jmp 2f\n 1: movl 4(%esp), %edx\n ret $8\n 2:") \
    X(call_pop, NONE, "call 1f\n 1: popl %eax\n call 2f\n 2: popl %ecx\n subl %eax, %ecx\n movl $0, %eax") \
    X(jump_table, NONE, "andl $3, %eax\n call 9f\n 9: popl %edx\n leal 1f-9b(%edx,%eax,8), %edx\n jmp *%edx\n .balign 1\n" \
                        " 1: movl $11, %ecx\n jmp 2f\n nop\n movl $22, %ecx\n jmp 2f\n nop\n movl $33, %ecx\n jmp 2f\n nop\n movl $44, %ecx\n jmp 2f\n nop\n" \
                        " 2: movl $0, %edx") \
    X(jcxz, NONE, "xorl %eax, %eax\n jcxz 1f\n incl %eax\n 1: jecxz 2f\n addl $2, %eax\n 2:") \
    X(loops, NONE, "andl $15, %ecx\n incl %ecx\n xorl %eax, %eax\n 1: addl %ecx, %eax\n loop 1b\n movl $9, %ecx\n 2: decl %edx\n testl $3, %edx\n loopne 2b") \
    X(segments, ALL, "movl %ds, %eax\n movl %es, %ecx\n subl %ecx, %eax\n pushl %ds\n popl %es\n movl %ss:(%esp), %edx\n subl %ss:(%esp), %edx\n movl %ds:64(%ebp), %ecx") \
    X(lea_16, ALL, ".byte 0x67\n .byte 0x8d, 0x40, 0x10\n .byte 0x67, 0x66, 0x8d, 0x4c, 0xf0") \
    X(lea_forms, ALL, "leal (%eax,%ecx,4), %eax\n leal -3(,%edx,8), %ecx\n leaw 5(%ebx,%esi), %dx\n leal 0x12345678, %edi") \
    X(moffs, ALL, "movl %eax, %edx\n xchgl %eax, %esi\n xchgw %ax, %di\n xchgb %al, %bh") \
    X(high_bytes, ALL, "addb %ah, %cl\n subb %dh, %bl\n xorb %ch, %ah\n movb %bh, %dl\n movzbl %ah, %esi\n movsbl %ch, %edi") \
    /* arithmetic */ \
    X(add_adc, ALL, "addl %ecx, %eax\n adcl %ebx, %edx\n adcw %si, %di") \
    X(sub_sbb, ALL, "subl %ecx, %eax\n sbbl %ebx, %edx\n sbbb %cl, %ah") \
    X(cmp_set, ALL, "cmpl %ecx, %eax\n setg %cl\n setb %dl\n seto %bl\n setle %ch\n setp %dh\n setns %bh") \
    X(cmov, ALL, "cmpl %ecx, %eax\n cmovgl %edx, %ebx\n cmovbl %esi, %edi\n cmovpw %cx, %dx") \
    X(neg_not, ALL, "notl %ecx\n negl %eax") \
    X(and_or_xor, LOGIC, "andl %ecx, %eax\n orw %dx, %bx\n xorb $0x5a, %al") \
    X(imul, CF | OF, "imull %ecx, %eax\n imull $1000, %edx, %ebx\n imulw $-7, %si, %di\n imull %edx") \
    X(mul, CF | OF, "mull %ecx\n movl %edx, %esi\n mulb %bl\n mulw %cx") \
    X(div, NONE, "xorl %edx, %edx\n orl $1, %ecx\n divl %ecx\n orl $1, %ebx\n pushl %edx\n cdq\n idivl %ebx\n popl %esi\n cwtd\n orw $3, %si\n idivw %si\n") \
    X(div_64, NONE, "andl $0xffff, %edx\n orl $0x10000, %ecx\n divl %ecx") \
    X(sign, ALL, "cwtl\n movl %eax, %ecx\n cbtw\n cltd\n movswl %bx, %esi\n movzwl %bx, %edi") \
    X(shifts, NONE, "shll %cl, %eax\n shrl %cl, %edx\n sarl %cl, %ebx\n shlw $3, %si\n sarb $2, %al\n shrw $9, %di") \
    X(shift_flags, CF | ZF | SF | PF, "shll $5, %eax\n sarl $1, %edx\n shrl $7, %ecx") \
    X(rotates, NONE, "roll %cl, %eax\n rorl %cl, %edx\n rolw $5, %bx\n rorb $3, %al") \
    X(rotate_carry, CF, "rcll $1, %eax\n rcrl $1, %edx\n rcll %cl, %ebx\n rcrw $3, %si\n rclb $2, %al") \
    X(shld_shrd, NONE, "shldl $7, %edx, %eax\n shrdl %cl, %ebx, %esi\n shldl %cl, %eax, %edi") \
    X(bits, CF, "btl %ecx, %eax\n btsl $5, %edx\n btrl %ecx, %ebx\n btcl $31, %esi") \
    X(bits_memory, CF, "andl $255, %ecx\n btsl %ecx, 64(%ebp)\n btrl $3, 72(%ebp)") \
    X(scan, ZF, "orl $16, %eax\n bsfl %eax, %ecx\n bsrl %eax, %edx\n testl %ebx, %ebx") \
    X(bswap_xadd, ALL, "bswap %eax\n xaddl %ecx, %edx\n xaddb %bl, %bh") \
    X(cmpxchg, ALL, "cmpxchgl %ecx, 64(%ebp)\n lock cmpxchgl %edx, 68(%ebp)") \
    X(cmpxchg8b, ZF, "movl 64(%ebp), %eax\n movl 68(%ebp), %edx\n lock cmpxchg8b 64(%ebp)\n incl %ecx\n cmpxchg8b 72(%ebp)") \
    /* strings */ \
    X(rep_movs, NONE, "leal 64(%ebp), %esi\n leal 130(%ebp), %edi\n movl $13, %ecx\n rep movsb\n leal 65(%ebp), %esi\n movl $5, %ecx\n rep movsl\n subl %ebp, %esi\n subl %ebp, %edi") \
    X(rep_down, NONE, "std\n leal 90(%ebp), %esi\n leal 93(%ebp), %edi\n movl $11, %ecx\n rep movsb\n cld\n subl %ebp, %esi\n subl %ebp, %edi") \
    X(rep_stos, NONE, "leal 80(%ebp), %edi\n movl $7, %ecx\n rep stosw\n stosl\n subl %ebp, %edi") \
    X(scas_cmps, NONE, "leal 64(%ebp), %edi\n movl $60, %ecx\n repne scasb\n movl %ecx, %edx\n leal 64(%ebp), %esi\n leal 72(%ebp), %edi\n movl $6, %ecx\n repe cmpsb\n pushfl\n popl %ebx\n andl $0x8d5, %ebx\n subl %ebp, %esi\n subl %ebp, %edi") \
    X(lods_xlat, NONE, "leal 64(%ebp), %esi\n lodsl\n movl %eax, %ecx\n lodsb\n leal 64(%ebp), %ebx\n andb $63, %al\n xlatb\n subl %ebp, %esi\n subl %ebp, %ebx") \
    /* the x87, which holds every float of an i386 call's result */ \
    X(x87_load, NONE, "flds 96(%ebp)\n fstpl 128(%ebp)\n fldl 104(%ebp)\n fstps 136(%ebp)\n fildl 64(%ebp)\n fstpl 144(%ebp)\n filds 66(%ebp)\n fstpl 152(%ebp)") \
    X(x87_int64, NONE, "fildll 64(%ebp)\n fistpll 128(%ebp)\n fildll 72(%ebp)\n fistpll 136(%ebp)") \
    X(x87_arith, NONE, "fldl 104(%ebp)\n fldl 112(%ebp)\n fadd %st(1), %st\n fstpl 128(%ebp)\n fldl 112(%ebp)\n fmul %st(1), %st\n fstpl 136(%ebp)\n" \
                       " fldl 112(%ebp)\n fsub %st(1), %st\n fstpl 144(%ebp)\n fdivrl 112(%ebp)\n fstpl 152(%ebp)") \
    X(x87_memory, NONE, "fldl 104(%ebp)\n fadds 96(%ebp)\n fsubl 112(%ebp)\n fimull 120(%ebp)\n fidivs 124(%ebp)\n fsubrs 100(%ebp)\n fstpl 128(%ebp)") \
    X(x87_pop, NONE, "fldl 104(%ebp)\n fldl 112(%ebp)\n fld %st(1)\n fsubrp %st, %st(1)\n fxch\n fdivp %st, %st(1)\n fstpl 128(%ebp)\n fnstsw %ax\n andl $0x3800, %eax") \
    X(x87_compare, NONE, "fldl 104(%ebp)\n fcoml 112(%ebp)\n fnstsw %ax\n movl %eax, %ecx\n andl $0x4500, %ecx\n fldl 112(%ebp)\n fucompp\n fnstsw %ax\n andl $0x4500, %eax\n movl %eax, %edx\n sahf\n seta %bl") \
    X(x87_fcomi, CF | ZF | PF, "fldl 104(%ebp)\n fldl 112(%ebp)\n fcomip %st(1), %st\n fstp %st(0)") \
    X(x87_cmov, NONE, "fldl 104(%ebp)\n fldl 112(%ebp)\n cmpl %ecx, %eax\n fcmovb %st(1), %st\n fcmovne %st(1), %st\n fstpl 128(%ebp)\n fstp %st(0)") \
    X(x87_round, NONE, "fldl 104(%ebp)\n fistl 128(%ebp)\n fnstcw 132(%ebp)\n movw 132(%ebp), %ax\n orw $0xc00, %ax\n movw %ax, 134(%ebp)\n fldcw 134(%ebp)\n" \
                       " fistl 136(%ebp)\n frndint\n fstpl 144(%ebp)\n fldcw 132(%ebp)\n fldl 104(%ebp)\n fisttpl 152(%ebp)\n fldl 112(%ebp)\n fistps 156(%ebp)") \
    X(x87_floor_ceil, NONE, "movw $0x77f, 128(%ebp)\n movw $0xb7f, 130(%ebp)\n fldl 104(%ebp)\n fld %st(0)\n fldcw 128(%ebp)\n frndint\n fstpl 136(%ebp)\n fldcw 130(%ebp)\n frndint\n fstpl 144(%ebp)") \
    X(x87_misc, NONE, "fldl 104(%ebp)\n fabs\n fsqrt\n fchs\n fstps 128(%ebp)\n fld1\n fldpi\n fmulp\n fstps 132(%ebp)\n fldl2e\n fldln2\n fmulp\n fstps 136(%ebp)\n fldz\n fstps 140(%ebp)") \
    X(x87_parts, NONE, "fldl 104(%ebp)\n fxtract\n fstpl 128(%ebp)\n fstpl 136(%ebp)\n fld1\n fldl 112(%ebp)\n fscale\n fstpl 144(%ebp)\n fstp %st(0)\n fldl 112(%ebp)\n fldl 104(%ebp)\n fprem\n fstps 152(%ebp)\n fstp %st(0)") \
    X(x87_functions, NONE, "flds 96(%ebp)\n fsin\n fstps 128(%ebp)\n flds 96(%ebp)\n fcos\n fstps 132(%ebp)\n flds 96(%ebp)\n fptan\n fstp %st(0)\n fstps 136(%ebp)\n" \
                           " flds 96(%ebp)\n flds 100(%ebp)\n fpatan\n fstps 140(%ebp)\n flds 96(%ebp)\n fsincos\n fstps 144(%ebp)\n fstps 148(%ebp)") \
    X(x87_powers, NONE, "fld1\n flds 100(%ebp)\n fabs\n fyl2x\n fstps 128(%ebp)\n fldl2e\n fld %st(0)\n frndint\n fsubrp %st, %st(1)\n f2xm1\n fstps 132(%ebp)") \
    X(x87_precision, NONE, "movw $0x37f, 128(%ebp)\n fldcw 128(%ebp)\n fldl 104(%ebp)\n fdivl 112(%ebp)\n fstps 136(%ebp)") \
    X(x87_long_double, NONE, "fldl 104(%ebp)\n fstpt 128(%ebp)\n fldt 128(%ebp)\n fstpl 144(%ebp)\n fnstsw %ax\n andl $0x3800, %eax") \
    X(x87_stack, NONE, "fld1\n fldz\n fldpi\n fincstp\n fdecstp\n fxch %st(2)\n fstps 128(%ebp)\n ffree %st(1)\n fstps 132(%ebp)\n fnstsw %ax\n andl $0x3800, %eax") \
    X(x87_save, NONE, "fldl 104(%ebp)\n fldl 112(%ebp)\n subl $112, %esp\n fnsave (%esp)\n fld1\n frstor (%esp)\n addl $112, %esp\n faddp\n fstpl 128(%ebp)") \
    X(x87_wait, NONE, "fldl 104(%ebp)\n fwait\n fstpl 128(%ebp)\n fnclex\n fnstsw %ax\n andl $0x38ff, %eax") \
    /* vectors: what every Mac with an Intel processor had */ \
    X(sse_float, NONE, "movups 96(%ebp), %xmm0\n movss 100(%ebp), %xmm1\n shufps $0, %xmm1, %xmm1\n mulps %xmm1, %xmm0\n addps %xmm1, %xmm0\n movups %xmm0, 128(%ebp)\n cvttss2si %xmm1, %eax\n movmskps %xmm0, %ecx") \
    X(sse_double, NONE, "movsd 104(%ebp), %xmm0\n movhpd 112(%ebp), %xmm0\n sqrtpd %xmm0, %xmm1\n subsd 112(%ebp), %xmm0\n movapd %xmm0, 128(%ebp)\n cvtsd2ss %xmm0, %xmm2\n movss %xmm2, 144(%ebp)\n cvttsd2si 104(%ebp), %eax") \
    X(sse_to_x87, NONE, "movsd 104(%ebp), %xmm0\n addsd 112(%ebp), %xmm0\n subl $8, %esp\n movsd %xmm0, (%esp)\n fldl (%esp)\n addl $8, %esp\n fstps 128(%ebp)") \
    X(sse_integer, NONE, "movd %eax, %xmm0\n movd %ecx, %xmm1\n punpckldq %xmm1, %xmm0\n movdqu 64(%ebp), %xmm2\n paddd %xmm0, %xmm2\n pshufd $0x1b, %xmm2, %xmm3\n pcmpgtd %xmm0, %xmm3\n movdqa %xmm2, 128(%ebp)\n movdqa %xmm3, 144(%ebp)\n pmovmskb %xmm3, %edx\n movd %xmm2, %esi") \
    X(sse_move_64, NONE, "movq 64(%ebp), %xmm0\n movq %xmm0, 128(%ebp)\n movlps 72(%ebp), %xmm0\n movlps %xmm0, 136(%ebp)\n movdqa %xmm0, 144(%ebp)") \
    X(ssse3, NONE, "movdqu 64(%ebp), %xmm0\n movdqu 80(%ebp), %xmm1\n pshufb %xmm1, %xmm0\n palignr $5, %xmm1, %xmm0\n movdqa %xmm0, 128(%ebp)") \
    X(mmx, NONE, "movq 64(%ebp), %mm0\n paddw 72(%ebp), %mm0\n pmaddwd 80(%ebp), %mm0\n movq %mm0, 128(%ebp)\n movd %mm0, %eax\n pcmpgtb 64(%ebp), %mm0\n movq %mm0, 136(%ebp)\n emms") \
    X(fxsave, NONE, "subl $528, %esp\n movl %esp, %esi\n addl $15, %esi\n andl $-16, %esi\n movdqu 64(%ebp), %xmm5\n fldl 104(%ebp)\n fxsave (%esi)\n pxor %xmm5, %xmm5\n fstp %st(0)\n fxrstor (%esi)\n" \
                    " movdqa %xmm5, 128(%ebp)\n fstpl 144(%ebp)\n addl $528, %esp\n movl $0, %esi")

#define BODY(name, mask, text) \
    void b_##name(void); \
    __asm__(".text\n" NAME(b_##name) ":\n" text "\n ret\n");
BODIES(BODY)

static const struct { const char* name; uint32_t mask; void (*body)(void); } kTests[] = {
#define ROW(name, mask, text) {#name, mask, b_##name},
    BODIES(ROW)
};
static const uint32_t kValues[8][6] = {
    {0, 0, 0, 0, 0, 0},
    {1, 2, 3, 4, 5, 6},
    {0xffffffff, 1, 0xffffffff, 0x80000000, 0x7fffffff, 0xffff},
    {0x80000000, 0xffffffff, 0x7fffffff, 0x12345678, 0x9abcdef0, 0x8000},
    {0x12345678, 0x9abcdef0, 0x0fedcba9, 0x87654321, 0xdeadbeef, 0xcafebabe},
    {0x99, 33, 0x9999, 0x66, 0x6a6b, 0x10000},
    {0x7fffffff, 31, 0x80000001, 0xff00ff00, 0x00ff00ff, 0x55555555},
    {0xfffffff5, 17, 0xaaaaaaaa, 0x0a0a0a0a, 0xf5f5f5f5, 0x80808080},
};
static const float kFloats[8][2] = {{0.5f, 1.25f}, {1.0f, -2.0f}, {-0.75f, 100.0f}, {3.0f, 0.001f}, {1e-3f, 7.5f}, {2.5f, 3.5f}, {-1.5f, 1e6f}, {0.1f, 0.3f}};
static const double kDoubles[8][2] = {{1.5, 2.5}, {-2.5, 0.1}, {1e9, 3.0}, {0.3, -7.25}, {123456.789, 1e-3}, {-0.5, 4.0}, {2147483646.75, 11.0}, {3.5, 3.5}};

static State g;
static char g_line[1200];

#ifdef __linux__
__attribute__((used)) static void test(void)
#else
int main(int argc, char** argv, char** envp)
#endif
{
    for (unsigned t = 0; t < sizeof(kTests) / sizeof(kTests[0]); t++) {
        for (int v = 0; v < 8; v++) {
            uint32_t* const r = &g.a;
            for (int i = 0; i < 6; i++) r[i] = kValues[v][i];
            g.flags = 0x202 | (v & 1 ? CF | AF : 0) | (v & 2 ? ZF | OF : 0) | (v & 4 ? SF | PF : 0);
            g.body = (void*)kTests[t].body;
            for (int i = 0; i < 192; i++) g.m[i] = i < 64 ? (unsigned char)(i * 37 + v * 91 + (v & 1 ? 0 : i * i)) : 0;
            __builtin_memcpy(g.m + 32, kFloats[v], 8);
            __builtin_memcpy(g.m + 40, kDoubles[v], 16);
            *(int*)(g.m + 56) = 3 - v;
            *(short*)(g.m + 60) = (short)(v * 5 + 1);
            run(&g);
            int n = 0;
            for (const char* s = kTests[t].name; *s; s++) g_line[n++] = *s;
            g_line[n++] = ' ';
            g_line[n++] = (char)('0' + v);
            g.flags &= kTests[t].mask;
            const unsigned char* const bytes = (const unsigned char*)&g;
            for (int i = 0; i < 28; i++) {
                if (i % 4 == 0) g_line[n++] = ' ';
                const unsigned char x = bytes[i - i % 4 + 3 - i % 4];
                g_line[n++] = "0123456789abcdef"[x >> 4];
                g_line[n++] = "0123456789abcdef"[x & 15];
            }
            for (int i = 0; i < 192; i++) {
                if (i % 16 == 0) g_line[n++] = ' ';
                g_line[n++] = "0123456789abcdef"[g.m[i] >> 4];
                g_line[n++] = "0123456789abcdef"[g.m[i] & 15];
            }
            g_line[n++] = '\n';
            put(g_line, n);
        }
    }
    put("end\n", 4);
    end();
#ifndef __linux__
    return 0;
}
#else
}
__asm__(".globl _start\n_start: andl $-16, %esp\n call test\n");
#endif
