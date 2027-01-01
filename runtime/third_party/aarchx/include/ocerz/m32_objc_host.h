/*
 * Machlator: the Objective-C runtime m32's Objective-C files (src/m32_objc*.c, src/m32_blocks.c) are written against,
 * as our runtime has it: the public functions of objc/runtime.h they use, each asked for by its symbol. It stands in
 * for upstream's m32_objcrt.h, which asks macOS's.
 *
 * The runtime's methods have no type encodings. What is known of one is the signature its C++ function was registered
 * with, and its name; runtime/x86/guest32.cpp makes the two notations of the method out of that (ocerz_m32_method).
 * They travel through these files in the place of encodings, with a '=' in front; "!" is a method nobody described.
 */
#ifndef OCERZ_M32_OBJC_HOST_H
#define OCERZ_M32_OBJC_HOST_H

#include <stdbool.h>

#include "ocerz/m32_host.h"
#include "ocerz/m32_port.h"

typedef struct objc_object { void *isa; } *id;
typedef struct objc_class *Class;
typedef const struct objc_selector *SEL;
typedef void (*IMP)(void);
typedef struct objc_method *Method;
typedef struct objc_object Protocol;
typedef bool BOOL;
#define YES 1
#define NO 0
#define nil ((id)0)
struct objc_super { id receiver; Class super_class; };
typedef BOOL (*objc_hook_getImageName)(Class cls, const char **out);
enum { OBJC_ASSOCIATION_RETAIN_NONATOMIC = 1 };

#define M32_OBJC(ret, name, params, args)                                                                             \
    static inline ret name params { return M32_RT(ret, name, params) args; }
M32_OBJC(BOOL, class_addMethod, (Class c, SEL s, IMP i, const char *t), (c, s, i, t))
M32_OBJC(BOOL, class_addProtocol, (Class c, Protocol *p), (c, p))
M32_OBJC(id, class_createInstance, (Class c, size_t extra), (c, extra))
M32_OBJC(Method, class_getInstanceMethod, (Class c, SEL s), (c, s))
M32_OBJC(size_t, class_getInstanceSize, (Class c), (c))
M32_OBJC(const char *, class_getName, (Class c), (c))
M32_OBJC(Class, class_getSuperclass, (Class c), (c))
M32_OBJC(BOOL, class_isMetaClass, (Class c), (c))
M32_OBJC(IMP, class_replaceMethod, (Class c, SEL s, IMP i, const char *t), (c, s, i, t))
M32_OBJC(BOOL, class_respondsToSelector, (Class c, SEL s), (c, s))
M32_OBJC(void, method_exchangeImplementations, (Method a, Method b), (a, b))
M32_OBJC(IMP, method_getImplementation, (Method m), (m))
M32_OBJC(SEL, method_getName, (Method m), (m))
M32_OBJC(IMP, method_setImplementation, (Method m, IMP i), (m, i))
M32_OBJC(Class, object_getClass, (id o), (o))
M32_OBJC(const char *, object_getClassName, (id o), (o))
M32_OBJC(void *, object_getIndexedIvars, (id o), (o))
M32_OBJC(Class, objc_allocateClassPair, (Class s, const char *n, size_t e), (s, n, e))
M32_OBJC(Protocol *, objc_allocateProtocol, (const char *n), (n))
M32_OBJC(Class, objc_getClass, (const char *n), (n))
M32_OBJC(Protocol *, objc_getProtocol, (const char *n), (n))
M32_OBJC(void, objc_registerClassPair, (Class c), (c))
M32_OBJC(void, objc_registerProtocol, (Protocol *p), (p))
M32_OBJC(void, objc_setAssociatedObject, (id o, const void *k, id v, uintptr_t how), (o, k, v, how))
M32_OBJC(void, objc_setHook_getImageName, (objc_hook_getImageName n, objc_hook_getImageName *o), (n, o))
M32_OBJC(int, objc_sync_enter, (id o), (o))
M32_OBJC(int, objc_sync_exit, (id o), (o))
M32_OBJC(void, protocol_addProtocol, (Protocol *p, Protocol *q), (p, q))
M32_OBJC(const char *, protocol_getName, (Protocol *p), (p))
M32_OBJC(const char *, sel_getName, (SEL s), (s))
M32_OBJC(SEL, sel_registerName, (const char *n), (n))
M32_OBJC(int, pthread_main_np, (void), ())
M32_OBJC(void, dispatch_sync_f, (void *q, void *ctx, void (*f)(void *)), (q, ctx, f))
M32_OBJC(void, dispatch_async_f, (void *q, void *ctx, void (*f)(void *)), (q, ctx, f))
M32_OBJC(void *, dispatch_queue_create, (const char *label, void *how), (label, how))
#undef M32_OBJC
#define dispatch_get_main_queue() m32_rt("__dispatch_main_q")

static inline int m32_object_kind(const void *p) { return ocerz_m32_object_kind ? ocerz_m32_object_kind(p) : 0; }
static inline BOOL object_isClass(id o) { return m32_object_kind(o) == 2; }

uint32_t m32_bytes_to_guest(const uint8_t *p, long n);   /* src/m32_cf.c */
/* src/m32_objc_types.c: the "=..." of a method of the host, or what m32 itself put there */
const char *m32_method_encoding(Method m);
#define method_getTypeEncoding m32_method_encoding
void m32_method_installed(void *imp, const char *sel, const char *notation);
/* The notations of a method an image brings, whose encoding is `types`: as the program calls it, and as the host does
 * where it overrides the host's method `over` (NULL: the program's alone). 0, or -1 for a type that cannot cross. */
int m32_own_method(const char *types, Method over, const char *sel, char *gn, char *hn, size_t n);

#define m32rt_sym(name) m32_rt("_" name)
#define M32_MSGSEND m32_rt("_objc_msgSend")
#define M32_MSGSENDSUPER m32_rt("_objc_msgSendSuper")
#define objc_msgSendSuper M32_MSGSENDSUPER
#define send m32_objc_send   /* a function of m32_objc.c; the sockets' is the C library's */

#endif