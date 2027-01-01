// How a test program counts its checks, and where it begins: included after the declarations of printf, puts and exit.
#pragma once
static int g_failed;
static void check(int good, const char* what)
{
    printf("%s %s\n", good ? "ok  " : "FAIL", what);
    if (!good) g_failed++;
}
static int done(void)
{
    puts(g_failed ? "failed" : "all passed");
    return g_failed != 0;
}

// Where a program for Mac OS X 10.7 and older begins: argc is at the stack pointer, argv, envp and apple follow it.
#ifdef __cplusplus
extern "C" {
#endif
int program_main(int, char**, char**) __asm__("_main");
__attribute__((used)) static void begin(long* words) __asm__("_begin");
#ifdef __cplusplus
}
#endif
static void begin(long* words)
{
    char** argv = (char**)(words + 1);
    exit(program_main((int)words[0], argv, argv + words[0] + 1));
}
__asm__(".globl start\n"
        "start: xorl %ebp, %ebp\n"
        " movl %esp, %eax\n"
        " andl $-16, %esp\n"
        " subl $16, %esp\n"
        " movl %eax, (%esp)\n"
        " call _begin\n"
        " hlt\n");