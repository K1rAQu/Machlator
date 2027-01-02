/*
 * Machlator: the host the 32-bit half (src/m32_*.c) was written for.
 *
 * Upstream these files are built on macOS and call its C library: struct stat has Darwin's layout there, EAGAIN is
 * 35, a va_list is a pointer to 8-byte slots. This runtime has all of that, for arm64 programs, as functions
 * registered by name. A file that needs it includes this header instead of the system's: the names below then mean
 * the runtime's functions and Darwin's layouts and numbers, and the file can stay as it was written.
 *
 * What is the same on both sides (strings, math, malloc, the formatting of our own log lines) stays bionic's.
 * stderr is ocerz_stderr (ocerz/types.h), the runtime's log.
 *
 * The layouts and numbers are written down from their documented meaning; none of Apple's headers is used.
 */
#ifndef OCERZ_M32_HOST_H
#define OCERZ_M32_HOST_H

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ctype.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <netdb.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <sys/vfs.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

/* before the names below change their meaning: these declare structures with the host's own types in them */
#include "ocerz/types.h"
#include "ocerz/abi.h"
#include "ocerz/bridge.h"
#include "ocerz/cpu.h"
#include "ocerz/decode.h"
#include "ocerz/flags.h"
#include "ocerz/interp.h"
#include "ocerz/jit.h"
#include "ocerz/m32.h"
#include "ocerz/m32_image.h"
#include "ocerz/m32_objc.h"
#include "ocerz/mem.h"
#include "ocerz/mlr.h"
#include "ocerz/syscall.h"
#include "ocerz/vm.h"
#include "ocerz/x87.h"

/* The runtime's function or variable with this symbol (its leading underscore included). A name it does not have is
 * said once in the log and answered by a function that returns 0. */
void *m32_rt(const char *symbol);
/* the same, NULL for a name it does not have */
void *m32_rt_find(const char *symbol);

#define M32_RT(ret, name, args)                                                                                       \
    ((ret (*) args)({                                                                                                 \
        static void *at_;                                                                                             \
        void *p_ = __atomic_load_n(&at_, __ATOMIC_ACQUIRE);                                                           \
        if (!p_) {                                                                                                    \
            p_ = m32_rt("_" #name);                                                                                   \
            __atomic_store_n(&at_, p_, __ATOMIC_RELEASE);                                                             \
        }                                                                                                             \
        p_;                                                                                                           \
    }))

/* ---- errno ---- */
#undef errno
#define errno (*M32_RT(int *, __error, (void))())
#undef EAGAIN
#undef EDEADLK
#undef EMSGSIZE
#undef ENOTDIR
#undef ETIMEDOUT
#define EAGAIN 35
#define EDEADLK 11
#define EMSGSIZE 40
#define ENOTDIR 20
#define ETIMEDOUT 60

/* ---- files ---- */
#define dlsym(handle, name) m32_dlsym(name)
#define dlopen(path, mode) ((void *)NULL)   /* the system's libraries are the runtime, which dlsym asks */
static inline void *m32_dlsym(const char *name)
{
    char symbol[256];
    snprintf(symbol, sizeof symbol, "_%s", name);
    return m32_rt_find(symbol);
}

#undef MAP_ANON
#undef MAP_FIXED
#define MAP_ANON 0x1000
#define MAP_FIXED 0x10

#undef st_atime
#undef st_mtime
#undef st_ctime
struct d_stat {
    int32_t st_dev;
    uint16_t st_mode, st_nlink;
    uint64_t st_ino;
    uint32_t st_uid, st_gid;
    int32_t st_rdev, pad_;
    struct timespec st_atimespec, st_mtimespec, st_ctimespec, st_birthtimespec;
    int64_t st_size, st_blocks;
    int32_t st_blksize;
    uint32_t st_flags, st_gen;
    int32_t spare_;
    int64_t spare2_[2];
};
_Static_assert(sizeof(struct d_stat) == 144, "Darwin's struct stat");
struct d_statfs {
    uint32_t f_bsize;
    int32_t f_iosize;
    uint64_t f_blocks, f_bfree, f_bavail, f_files, f_ffree;
    int32_t f_fsid[2];
    uint32_t f_owner, f_type, f_flags, f_fssubtype;
    char f_fstypename[16], f_mntonname[1024], f_mntfromname[1024];
    uint32_t f_flags_ext, f_reserved[7];
};
_Static_assert(sizeof(struct d_statfs) == 2168, "Darwin's struct statfs");
struct d_dirent {
    uint64_t d_ino, d_seekoff;
    uint16_t d_reclen, d_namlen;
    uint8_t d_type;
    char d_name[1024];
};
struct d_timeval {
    long tv_sec;
    int32_t tv_usec;
};
struct d_rusage {
    struct d_timeval ru_utime, ru_stime;
    long ru_maxrss, rest_[13];
};

static inline int d_stat(const char *p, struct d_stat *s) { return M32_RT(int, stat, (const char *, struct d_stat *))(p, s); }
static inline int d_lstat(const char *p, struct d_stat *s) { return M32_RT(int, lstat, (const char *, struct d_stat *))(p, s); }
static inline int d_fstat(int f, struct d_stat *s) { return M32_RT(int, fstat, (int, struct d_stat *))(f, s); }
static inline int d_statfs(const char *p, struct d_statfs *s) { return M32_RT(int, statfs, (const char *, struct d_statfs *))(p, s); }
static inline int d_fstatfs(int f, struct d_statfs *s) { return M32_RT(int, fstatfs, (int, struct d_statfs *))(f, s); }
static inline void *d_opendir(const char *p) { return M32_RT(void *, opendir, (const char *))(p); }
static inline struct d_dirent *d_readdir(void *d) { return M32_RT(struct d_dirent *, readdir, (void *))(d); }
static inline int d_closedir(void *d) { return M32_RT(int, closedir, (void *))(d); }
#define stat d_stat
#define lstat d_lstat
#define fstat d_fstat
#define statfs d_statfs
#define fstatfs d_fstatfs
#define dirent d_dirent
#define opendir d_opendir
#define readdir d_readdir
#define closedir d_closedir

/* The variadic ones: named arguments in registers, the rest on the stack, as Apple's arm64 has it. A call with eight
 * register arguments and one more puts that one where they look for it. */
static inline int d_open(const char *p, int flags, int mode)
{
    return M32_RT(int, open, (const char *, int, long, long, long, long, long, long, long))(p, flags, mode, 0, 0, 0, 0, 0, mode);
}
static inline int d_openat(int at, const char *p, int flags, int mode)
{
    return M32_RT(int, openat, (int, const char *, int, long, long, long, long, long, long))(at, p, flags, mode, 0, 0, 0, 0, mode);
}
static inline int d_fcntl(int fd, int cmd, uintptr_t a)
{
    return M32_RT(int, fcntl, (int, int, uintptr_t, long, long, long, long, long, uintptr_t))(fd, cmd, a, 0, 0, 0, 0, 0, a);
}
static inline int d_ioctl(int fd, unsigned long req, void *a)
{
    return M32_RT(int, ioctl, (int, unsigned long, void *, long, long, long, long, long, void *))(fd, req, a, 0, 0, 0, 0, 0, a);
}
#define open(p, fl, ...) d_open(p, fl, (0, ##__VA_ARGS__))
#define openat d_openat
#define fcntl(fd, cmd, a) d_fcntl(fd, cmd, (uintptr_t)(a))
#define ioctl(fd, req, a) d_ioctl(fd, req, (void *)(a))
#undef F_GETLK
#undef F_SETLK
#undef F_SETLKW
#define F_GETLK 7
#define F_SETLK 8
#define F_SETLKW 9
#define F_PREALLOCATE 42
#define F_RDADVISE 44
#define F_GETPATH 50
#define IOC_OUT 0x40000000u
#define IOC_IN 0x80000000u

static inline char *d_realpath(const char *p, char *out) { return M32_RT(char *, realpath, (const char *, char *))(p, out); }
static inline char *d_getcwd(char *p, size_t n) { return M32_RT(char *, getcwd, (char *, size_t))(p, n); }
static inline int d_pipe(int *fds) { return M32_RT(int, pipe, (int *))(fds); }
static inline ssize_t d_pread(int f, void *p, size_t n, int64_t at) { return M32_RT(ssize_t, pread, (int, void *, size_t, int64_t))(f, p, n, at); }
static inline ssize_t d_readv(int f, const struct iovec *v, int n) { return M32_RT(ssize_t, readv, (int, const struct iovec *, int))(f, v, n); }
static inline ssize_t d_writev(int f, const struct iovec *v, int n) { return M32_RT(ssize_t, writev, (int, const struct iovec *, int))(f, v, n); }
static inline ssize_t d_preadv(int f, const struct iovec *v, int n, int64_t at) { return M32_RT(ssize_t, preadv, (int, const struct iovec *, int, int64_t))(f, v, n, at); }
static inline ssize_t d_pwritev(int f, const struct iovec *v, int n, int64_t at) { return M32_RT(ssize_t, pwritev, (int, const struct iovec *, int, int64_t))(f, v, n, at); }
/* aio.h, which bionic does not have: Darwin's control block */
#undef SIGEV_NONE
#define SIGEV_NONE 0
struct aiocb {
    int aio_fildes;
    int64_t aio_offset;
    void *aio_buf;
    size_t aio_nbytes;
    int aio_reqprio;
    struct { int sigev_notify, sigev_signo; uint64_t rest[3]; } aio_sigevent;
    int aio_lio_opcode;
};
_Static_assert(sizeof(struct aiocb) == 80, "Darwin's struct aiocb");
static inline int aio_read(struct aiocb *c) { return M32_RT(int, aio_read, (struct aiocb *))(c); }
static inline int aio_write(struct aiocb *c) { return M32_RT(int, aio_write, (struct aiocb *))(c); }
static inline int aio_error(const struct aiocb *c) { return M32_RT(int, aio_error, (const struct aiocb *))(c); }
static inline ssize_t aio_return(struct aiocb *c) { return M32_RT(ssize_t, aio_return, (struct aiocb *))(c); }
static inline int aio_cancel(int f, struct aiocb *c) { return M32_RT(int, aio_cancel, (int, struct aiocb *))(f, c); }
static inline int aio_suspend(const struct aiocb *const *l, int n, const struct timespec *t) { return M32_RT(int, aio_suspend, (const struct aiocb *const *, int, const struct timespec *))(l, n, t); }
static inline int d_select(int n, void *r, void *w, void *e, struct d_timeval *t) { return M32_RT(int, select, (int, void *, void *, void *, struct d_timeval *))(n, r, w, e, t); }
#define realpath d_realpath
#define getcwd d_getcwd
#define pipe d_pipe
#define pread d_pread
#define readv d_readv
#define writev d_writev
#define preadv d_preadv
#define pwritev d_pwritev
#undef select
#define select d_select

/* ---- streams: the runtime's FILEs, and its formatting over a list of 8-byte slots ---- */
#undef va_list
#define va_list void *
static inline int d_fileno(FILE *f) { return M32_RT(int, fileno, (FILE *))(f); }
static inline int d_getc(FILE *f) { return M32_RT(int, getc, (FILE *))(f); }
static inline int d_fflush(FILE *f) { return M32_RT(int, fflush, (FILE *))(f); }
static inline int d_vprintf(const char *f, void *a) { return M32_RT(int, vprintf, (const char *, void *))(f, a); }
static inline int d_vfprintf(FILE *o, const char *f, void *a) { return M32_RT(int, vfprintf, (FILE *, const char *, void *))(o, f, a); }
static inline int d_vdprintf(int o, const char *f, void *a) { return M32_RT(int, vdprintf, (int, const char *, void *))(o, f, a); }
static inline int d_vsprintf(char *o, const char *f, void *a) { return M32_RT(int, vsprintf, (char *, const char *, void *))(o, f, a); }
static inline int d_vsnprintf(char *o, size_t n, const char *f, void *a) { return M32_RT(int, vsnprintf, (char *, size_t, const char *, void *))(o, n, f, a); }
static inline int d_vasprintf(char **o, const char *f, void *a) { return M32_RT(int, vasprintf, (char **, const char *, void *))(o, f, a); }
static inline int d_vsscanf(const char *s, const char *f, void *a) { return M32_RT(int, vsscanf, (const char *, const char *, void *))(s, f, a); }
static inline int d_vfscanf(FILE *s, const char *f, void *a) { return M32_RT(int, vfscanf, (FILE *, const char *, void *))(s, f, a); }
static inline int d_vswprintf(wchar_t *o, size_t n, const wchar_t *f, void *a) { return M32_RT(int, vswprintf, (wchar_t *, size_t, const wchar_t *, void *))(o, n, f, a); }
static inline int d_vswscanf(const wchar_t *s, const wchar_t *f, void *a) { return M32_RT(int, vswscanf, (const wchar_t *, const wchar_t *, void *))(s, f, a); }
static inline void d_vsyslog(int p, const char *f, void *a) { M32_RT(void, vsyslog, (int, const char *, void *))(p, f, a); }
#undef getc
#define fileno d_fileno
#define getc d_getc
#define fflush d_fflush
#define vprintf d_vprintf
#define vfprintf d_vfprintf
#define vdprintf d_vdprintf
#define vsprintf d_vsprintf
#define vsnprintf d_vsnprintf
#define vasprintf d_vasprintf
#define vsscanf d_vsscanf
#define vfscanf d_vfscanf
#define vswprintf d_vswprintf
#define vswscanf d_vswscanf
#define vsyslog d_vsyslog
#undef stdin
#undef stdout
#define stdin (*(FILE **)m32_rt("___stdinp"))
#define stdout (*(FILE **)m32_rt("___stdoutp"))
#define __stdinp stdin
#define __stdoutp stdout
#define __stderrp (*(FILE **)m32_rt("___stderrp"))

__attribute__((noreturn)) static inline void d_exit(int c) { M32_RT(void, exit, (int))(c); __builtin_trap(); }
__attribute__((noreturn)) static inline void d__exit(int c) { M32_RT(void, _exit, (int))(c); __builtin_trap(); }
#define exit d_exit
#define _exit d__exit

/* ---- time, system ---- */
static inline int d_gettimeofday(struct d_timeval *t, void *z) { return M32_RT(int, gettimeofday, (struct d_timeval *, void *))(t, z); }
static inline int d_getrusage(int who, struct d_rusage *r) { return M32_RT(int, getrusage, (int, struct d_rusage *))(who, r); }
static inline int d_nanosleep(const struct timespec *a, struct timespec *b) { return M32_RT(int, nanosleep, (const struct timespec *, struct timespec *))(a, b); }
static inline uint64_t clock_gettime_nsec_np(int clock) { return M32_RT(uint64_t, clock_gettime_nsec_np, (int))(clock); }
static inline long d_sysconf(int name) { return M32_RT(long, sysconf, (int))(name); }
#define timeval d_timeval
#define gettimeofday d_gettimeofday
#define rusage d_rusage
#define getrusage d_getrusage
#define nanosleep d_nanosleep
#define sysconf d_sysconf
#define CLOCK_UPTIME_RAW 8
#undef _SC_PAGESIZE
#define _SC_PAGESIZE 29

/* ---- signals: Darwin's numbers, flags and struct sigaction ---- */
struct d_sigaction {
    void (*sa_handler)(int);
    uint32_t sa_mask;
    int sa_flags;
};
static inline int d_sigaction(int s, const struct d_sigaction *a, struct d_sigaction *o)
{
    return M32_RT(int, sigaction, (int, const struct d_sigaction *, struct d_sigaction *))(s, a, o);
}
#undef sa_handler
#undef sa_sigaction
#undef NSIG
#undef SIGBUS
#undef SIGSYS
#undef SIGURG
#undef SIGSTOP
#undef SIGTSTP
#undef SIGCONT
#undef SIGCHLD
#undef SIGIO
#undef SIGVTALRM
#undef SIGPROF
#undef SIGWINCH
#undef SIGUSR1
#undef SIGUSR2
#undef SA_ONSTACK
#undef SA_RESTART
#undef SA_RESETHAND
#undef SA_NOCLDSTOP
#undef SA_NODEFER
#undef SA_NOCLDWAIT
#undef SA_SIGINFO
#undef SS_ONSTACK
#undef SS_DISABLE
#define NSIG 32
#define SIGBUS 10
#define SIGSYS 12
#define SIGURG 16
#define SIGSTOP 17
#define SIGTSTP 18
#define SIGCONT 19
#define SIGCHLD 20
#define SIGIO 23
#define SIGVTALRM 26
#define SIGPROF 27
#define SIGWINCH 28
#define SIGINFO 29
#define SIGUSR1 30
#define SIGUSR2 31
#define SA_ONSTACK 0x01
#define SA_RESTART 0x02
#define SA_RESETHAND 0x04
#define SA_NOCLDSTOP 0x08
#define SA_NODEFER 0x10
#define SA_NOCLDWAIT 0x20
#define SA_SIGINFO 0x40
#define SS_ONSTACK 1
#define SS_DISABLE 4
#define sigaction d_sigaction

/* ---- threads ---- */
typedef struct { uint64_t sig; uint8_t rest[56]; } d_mutex;
typedef struct { uint64_t sig; uint8_t rest[40]; } d_cond;
typedef struct { uint64_t sig; uint8_t rest[192]; } d_rwlock;
typedef struct { uint64_t sig; uint8_t rest[56]; } d_attr;
typedef struct { uint64_t sig; uint8_t rest[8]; } d_mutexattr;
typedef struct { uint64_t sig; uint8_t rest[8]; } d_once_t;
#define M32_PTHREAD(name, args, call)                                                                                 \
    static inline int d_pthread_##name args { return M32_RT(int, pthread_##name, args) call; }
M32_PTHREAD(mutex_init, (d_mutex * m, const d_mutexattr *a), (m, a))
M32_PTHREAD(mutex_destroy, (d_mutex * m), (m))
M32_PTHREAD(mutex_lock, (d_mutex * m), (m))
M32_PTHREAD(mutex_trylock, (d_mutex * m), (m))
M32_PTHREAD(mutex_unlock, (d_mutex * m), (m))
M32_PTHREAD(mutexattr_init, (d_mutexattr * a), (a))
M32_PTHREAD(mutexattr_destroy, (d_mutexattr * a), (a))
M32_PTHREAD(mutexattr_settype, (d_mutexattr * a, int t), (a, t))
M32_PTHREAD(cond_init, (d_cond * c, const void *a), (c, a))
M32_PTHREAD(cond_destroy, (d_cond * c), (c))
M32_PTHREAD(cond_wait, (d_cond * c, d_mutex *m), (c, m))
M32_PTHREAD(cond_timedwait, (d_cond * c, d_mutex *m, const struct timespec *t), (c, m, t))
M32_PTHREAD(cond_timedwait_relative_np, (d_cond * c, d_mutex *m, const struct timespec *t), (c, m, t))
M32_PTHREAD(cond_signal, (d_cond * c), (c))
M32_PTHREAD(cond_broadcast, (d_cond * c), (c))
M32_PTHREAD(rwlock_init, (d_rwlock * l, const void *a), (l, a))
M32_PTHREAD(rwlock_rdlock, (d_rwlock * l), (l))
M32_PTHREAD(rwlock_wrlock, (d_rwlock * l), (l))
M32_PTHREAD(rwlock_tryrdlock, (d_rwlock * l), (l))
M32_PTHREAD(rwlock_trywrlock, (d_rwlock * l), (l))
M32_PTHREAD(rwlock_unlock, (d_rwlock * l), (l))
M32_PTHREAD(attr_init, (d_attr * a), (a))
M32_PTHREAD(attr_destroy, (d_attr * a), (a))
M32_PTHREAD(attr_setdetachstate, (d_attr * a, int s), (a, s))
M32_PTHREAD(attr_setstacksize, (d_attr * a, size_t n), (a, n))
M32_PTHREAD(create, (void **t, const d_attr *a, void *(*f)(void *), void *p), (t, a, f, p))
M32_PTHREAD(create_suspended_np, (void **t, const d_attr *a, void *(*f)(void *), void *p), (t, a, f, p))
M32_PTHREAD(join, (void *t, void **v), (t, v))
M32_PTHREAD(key_create, (unsigned long *k, void (*d)(void *)), (k, d))
M32_PTHREAD(key_delete, (unsigned long k), (k))
M32_PTHREAD(setspecific, (unsigned long k, const void *v), (k, v))
M32_PTHREAD(setname_np, (const char *n), (n))
M32_PTHREAD(set_qos_class_self_np, (unsigned q, int r), (q, r))
static inline void *d_pthread_self(void) { return M32_RT(void *, pthread_self, (void))(); }
static inline void *d_pthread_getspecific(unsigned long k) { return M32_RT(void *, pthread_getspecific, (unsigned long))(k); }
static inline uint32_t pthread_mach_thread_np(void *t) { return M32_RT(uint32_t, pthread_mach_thread_np, (void *))(t); }
static inline int d_sched_yield(void) { return M32_RT(int, sched_yield, (void))(); }
#define pthread_t d_thread_t
typedef void *d_thread_t;
#define pthread_key_t d_key_t
typedef unsigned long d_key_t;
#define pthread_mutex_t d_mutex
#define pthread_cond_t d_cond
#define pthread_rwlock_t d_rwlock
#define pthread_attr_t d_attr
#define pthread_mutexattr_t d_mutexattr
#undef PTHREAD_MUTEX_INITIALIZER
#undef PTHREAD_COND_INITIALIZER
#define PTHREAD_MUTEX_INITIALIZER { 0x32AAABA7, { 0 } }
#define PTHREAD_RECURSIVE_MUTEX_INITIALIZER { 0x32AAABA2, { 0 } }
#define PTHREAD_COND_INITIALIZER { 0x3CB0B1BB, { 0 } }
#define pthread_mutex_init d_pthread_mutex_init
#define pthread_mutex_destroy d_pthread_mutex_destroy
#define pthread_mutex_lock d_pthread_mutex_lock
#define pthread_mutex_trylock d_pthread_mutex_trylock
#define pthread_mutex_unlock d_pthread_mutex_unlock
#define pthread_mutexattr_init d_pthread_mutexattr_init
#define pthread_mutexattr_destroy d_pthread_mutexattr_destroy
#define pthread_mutexattr_settype d_pthread_mutexattr_settype
#define pthread_cond_init d_pthread_cond_init
#define pthread_cond_destroy d_pthread_cond_destroy
#define pthread_cond_wait d_pthread_cond_wait
#define pthread_cond_timedwait d_pthread_cond_timedwait
#define pthread_cond_timedwait_relative_np d_pthread_cond_timedwait_relative_np
#define pthread_cond_signal d_pthread_cond_signal
#define pthread_cond_broadcast d_pthread_cond_broadcast
#define pthread_rwlock_init d_pthread_rwlock_init
#define pthread_rwlock_rdlock d_pthread_rwlock_rdlock
#define pthread_rwlock_wrlock d_pthread_rwlock_wrlock
#define pthread_rwlock_tryrdlock d_pthread_rwlock_tryrdlock
#define pthread_rwlock_trywrlock d_pthread_rwlock_trywrlock
#define pthread_rwlock_unlock d_pthread_rwlock_unlock
#define pthread_attr_init d_pthread_attr_init
#define pthread_attr_destroy d_pthread_attr_destroy
#define pthread_attr_setdetachstate d_pthread_attr_setdetachstate
#define pthread_attr_setstacksize d_pthread_attr_setstacksize
#define pthread_create d_pthread_create
#define pthread_create_suspended_np d_pthread_create_suspended_np
#define pthread_join d_pthread_join
#define pthread_key_create d_pthread_key_create
#define pthread_key_delete d_pthread_key_delete
#define pthread_getspecific d_pthread_getspecific
#define pthread_setspecific d_pthread_setspecific
#define pthread_setname_np d_pthread_setname_np
#define pthread_set_qos_class_self_np d_pthread_set_qos_class_self_np
#define pthread_self d_pthread_self
#define sched_yield d_sched_yield
#undef PTHREAD_CREATE_JOINABLE
#undef PTHREAD_CREATE_DETACHED
#define PTHREAD_MUTEX_DEFAULT 0
#define PTHREAD_MUTEX_ERRORCHECK 1
#define PTHREAD_MUTEX_RECURSIVE 2
#define PTHREAD_CREATE_JOINABLE 1
#define PTHREAD_CREATE_DETACHED 2
#define QOS_CLASS_USER_INTERACTIVE 0x21

/* ---- the rest ---- */
/* ours is bionic's qsort_r with Darwin's order of arguments */
typedef struct { void *thunk; int (*cmp)(void *, const void *, const void *); } M32SortBy;
static __thread M32SortBy m32_sort_by;
static inline int m32_sort_cmp(const void *a, const void *b) { return m32_sort_by.cmp(m32_sort_by.thunk, a, b); }
static inline void qsort_r_d(void *base, size_t n, size_t size, void *thunk, int (*cmp)(void *, const void *, const void *))
{
    const M32SortBy before = m32_sort_by;
    m32_sort_by = (M32SortBy){ thunk, cmp };
    qsort(base, n, size, m32_sort_cmp);
    m32_sort_by = before;
}
#define qsort_r qsort_r_d

#endif
