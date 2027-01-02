/*
 * Machlator: the seam between the 32-bit half (src/m32_*.c) and the runtime.
 *
 * Upstream asks macOS what a system function is: a database generated from Apple's headers gives its two notations
 * and dlsym its address. Here the runtime is asked, through the two pointers below, which it sets before anything
 * runs (runtime/x86/guest32.cpp). The rest are the few things the m32 files take from macOS by name.
 */
#ifndef OCERZ_M32_PORT_H
#define OCERZ_M32_PORT_H

#include <stddef.h>
#include <stdint.h>
#ifndef __cplusplus
#include <stdio.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ---- set by the runtime ------------------------------------------------------------------------------------------ */

/* the address of the runtime's function or variable with this symbol (leading underscore included), or NULL */
extern void *(*ocerz_m32_symbol)(const char *symbol);

/* What the runtime knows of a symbol. */
typedef struct OcerzM32Symbol {
    int kind;                 /* 0: unknown, 1: a function, 2: a variable, 3: cannot be crossed, `reason` says why */
    const char *guest, *host; /* a function's notations: the i386 caller's and the arm64 function's */
    const char *data_kind;    /* a variable: "obj", "ptr", "int", "blob" or "opaque" (src/m32_bridge.c) */
    int guest_size, host_size;
    const char *reason;
} OcerzM32Symbol;
extern int (*ocerz_m32_describe)(const char *symbol, OcerzM32Symbol *out);

/* What the runtime knows of an Objective-C method: `imp` is its implementation. The answer is 0 when nobody described
 * it, or the two notations; variadic is one of OCERZ_VA_* (mlr.h), 0 for a method with a fixed list. */
typedef struct OcerzM32Method {
    const char *guest, *host;
    int variadic;
} OcerzM32Method;
extern int (*ocerz_m32_method)(const void *imp, const char *selector, OcerzM32Method *out);
/* what is at an address a method gave or takes: 1 an object, 2 a class, 0 neither */
extern int (*ocerz_m32_object_kind)(const void *at);

/* ---- for the runtime ------------------------------------------------------------------------------------------------ */

/* Runs the i386 program in the file at path on this thread; what ocerz_mlr_start made must be there. Most programs
 * end the process; the answer is main's otherwise. A program that could not be started has said why in the log. */
#define OCERZ_M32_NOT_STARTED (-32)
int ocerz_m32_main(const char *path, int argc, char **argv, char **envp);
/* called when the program and its libraries are in place and none of their code has run; NULL: nobody asks */
extern void (*ocerz_m32_loaded)(void);
/* From then on: where the program's own function or variable of this name lies (leading underscore included), or NULL. Its own
 * table is read, so a stripped program has none. */
void *ocerz_m32_program_symbol(const char *symbol);
/* From ocerz_m32_loaded alone: each constant text of the program that is this one becomes empty. How many there were. */
int ocerz_m32_blank_text(const char *text);
/* From ocerz_m32_loaded alone: every function of the program whose name in its table begins so keeps the order of its loads and
 * stores when the rest of the program's are not kept in order (ocerz_mlr_start). How many they are. */
int ocerz_m32_keep_order(const char *prefix);
/* whether a fault's address lies in the 32-bit window; *guest becomes the address the program knows */
int ocerz_m32_guest_address(uint64_t host, uint32_t *guest);

/* ---- for the m32 files ---------------------------------------------------------------------------------------------- */

void *m32_rt(const char *symbol);        /* a missing name is said once and answered by a function returning 0 */
void *m32_rt_find(const char *symbol);   /* NULL for a missing name */
int m32_system_library(const char *path); /* whether the runtime stands in for this library */
int m32_guest_handles(int sig);           /* src/m32_libsystem.c: the program has a handler for a fault's signal */

/* for a file that otherwise keeps bionic's library; the others have ocerz/m32_host.h */
#if !defined(__cplusplus) && !defined(OCERZ_M32_HOST_H)
#include "ocerz/android_compat.h"   /* the clocks, the thread's port */
static inline int pthread_cpu_number_np(size_t *cpu)
{
    unsigned n = 0;
    syscall(SYS_getcpu, &n, NULL, NULL);
    *cpu = n;
    return 0;
}
#define malloc_zone_from_ptr(p) ((void)(p), 0)
#define RTLD_DEFAULT ((void *)0)
#define dlsym(handle, name) m32_port_dlsym(name)
static inline void *m32_port_dlsym(const char *name)
{
    char symbol[256];
    snprintf(symbol, sizeof symbol, "_%s", name);
    return m32_rt_find(symbol);
}
#endif

#ifdef __cplusplus
}
#endif

#endif
