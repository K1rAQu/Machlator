#include "ue4_shims.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <malloc.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/statvfs.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <random>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "../../core/logger.hpp"
#include "../../darwin/darwin_abi.hpp"
#include "../../objc/objc_runtime.hpp"
#include "../../frameworks/frameworks_core.hpp"

extern "C" void* darwin_Block_copy(void* blk);
extern "C" void darwin_Block_release(void* blk);
extern "C" void darwin_os_unfair_lock_lock_with_flags(uint32_t* lock, uint32_t options);
extern "C" uint64_t darwin_mach_absolute_time();

// ioctl is variadic: Darwin arm64 passes the third argument on the stack, not in x2.
extern "C" int ue4_ioctl_impl(int fd, unsigned long request, void* arg);
extern "C" int ue4_darwin_ioctl(int fd, unsigned long request, ...);
__asm__(
    ".text\n"
    ".globl ue4_darwin_ioctl\n"
    ".type ue4_darwin_ioctl, %function\n"
    ".p2align 2\n"
    "ue4_darwin_ioctl:\n"
    "    ldr x2, [sp]\n"
    "    b ue4_ioctl_impl\n"
    ".size ue4_darwin_ioctl, .-ue4_darwin_ioctl\n");

namespace machlator::frameworks {
namespace {

constexpr const char* kTag = "MLR_UE4";

loader::DyldRuntime* g_dyld = nullptr;
pthread_t g_main_pthread{};

bool on_main_thread() { return pthread_equal(pthread_self(), g_main_pthread) != 0; }

// "game vm 0x..." or the host address, for log lines.
std::string caller_text(const void* caller) {
    char text[48];
    if (const uint64_t vm = objc::game_vm_address(caller)) {
        std::snprintf(text, sizeof(text), "game vm 0x%llx", static_cast<unsigned long long>(vm));
    } else {
        std::snprintf(text, sizeof(text), "%p", caller);
    }
    return text;
}

// One log line per (name) for a shim that answers with a fallback (not implemented / not supported here).
void log_once(const char* name, const void* caller, const char* what) {
    static std::mutex s_mtx;
    static std::unordered_set<std::string> s_seen;
    {
        std::lock_guard lock(s_mtx);
        if (s_seen.size() > 4096 || !s_seen.insert(name).second) return;
    }
    MLR_LOGW(kTag, "%s: %s (called from %s; logged once)", name, what, caller_text(caller).c_str());
}
#define UE4_ONCE(name, what) log_once(name, __builtin_return_address(0), what)

void set_errno_darwin(int darwin_err) { *darwin::darwin_errno_ptr() = darwin_err; }
int fail_with_host_errno() {
    darwin::sync_darwin_errno_from_host();
    return -1;
}

// --- objc_msgSend from host code ------------------------------------------------------------------------------------
template <typename R = void*, typename... A>
R msg(const void* obj, const char* sel, A... args) {
    using Fn = R (*)(const void*, objc::SEL, A...);
    return reinterpret_cast<Fn>(&objc::mlr_objc_msgSend)(obj, objc::register_selector(sel), args...);
}

// CoreFoundation functions of the shared runtime, taken from the resolver once at registration.
void* (*g_cf_array_create)(void*, const void**, long, const void*) = nullptr;
void* (*g_cf_dict_create)(void*, const void**, const void**, long, const void*, const void*) = nullptr;
const int g_retain_callbacks_tag = 1;  // any non-NULL callbacks pointer: the array retains its values

void* make_array(const std::vector<void*>& items) {
    if (!g_cf_array_create) return nullptr;
    return g_cf_array_create(nullptr, const_cast<const void**>(items.data()), static_cast<long>(items.size()),
                             &g_retain_callbacks_tag);
}
void* make_empty_dict() {
    return g_cf_dict_create ? g_cf_dict_create(nullptr, nullptr, nullptr, 0, nullptr, nullptr) : nullptr;
}

// A plain host object for opaque CF / IOKit / CoreGraphics handles (CFRelease frees it).
objc::ObjcClass* g_cls_opaque = nullptr;
void* make_opaque() { return objc::alloc_object(g_cls_opaque, sizeof(objc::ObjcObject)); }

// =====================================================================================================================
// libSystem
// =====================================================================================================================

// Darwin -> Linux signal numbers (1..6, 8, 9, 11, 13..15, 21, 22, 24..28 are the same).
int darwin_sig_to_host(int sig) {
    switch (sig) {
        case 7: return -1;   // SIGEMT
        case 10: return SIGBUS;
        case 12: return SIGSYS;
        case 16: return SIGURG;
        case 17: return SIGSTOP;
        case 18: return SIGTSTP;
        case 19: return SIGCONT;
        case 20: return SIGCHLD;
        case 23: return SIGIO;
        case 29: return -1;  // SIGINFO
        case 30: return SIGUSR1;
        case 31: return SIGUSR2;
        default: return (sig >= 0 && sig < 32) ? sig : -1;
    }
}

int ue4_kill(pid_t pid, int sig) {
    const int hs = darwin_sig_to_host(sig);
    if (hs < 0) {
        set_errno_darwin(darwin::kDarwinEINVAL);
        return -1;
    }
    if (sig != 0) {
        MLR_LOGW(kTag, "kill(pid %d, Darwin signal %d -> %d) from %s", pid, sig, hs,
                 caller_text(__builtin_return_address(0)).c_str());
    }
    return ::kill(pid, hs) == 0 ? 0 : fail_with_host_errno();
}
int ue4_raise(int sig) {
    const int hs = darwin_sig_to_host(sig);
    MLR_LOGW(kTag, "raise(Darwin signal %d -> %d) from %s", sig, hs, caller_text(__builtin_return_address(0)).c_str());
    if (hs < 0) {
        set_errno_darwin(darwin::kDarwinEINVAL);
        return -1;
    }
    return ::raise(hs) == 0 ? 0 : fail_with_host_errno();
}
int ue4_pthread_kill(pthread_t t, int sig) {
    const int hs = darwin_sig_to_host(sig);
    if (hs < 0) return darwin::kDarwinEINVAL;
    if (sig != 0) {
        MLR_LOGW(kTag, "pthread_kill(Darwin signal %d -> %d) from %s", sig, hs,
                 caller_text(__builtin_return_address(0)).c_str());
    }
    return darwin::linux_errno_to_darwin(::pthread_kill(t, hs));
}

// RLIMIT: Darwin AS/RSS 5, MEMLOCK 6, NPROC 7, NOFILE 8; Linux RSS 5, NPROC 6, NOFILE 7, MEMLOCK 8, AS 9.
int darwin_rlimit_to_host(int res) {
    res &= ~0x1000;  // _RLIMIT_POSIX_FLAG
    switch (res) {
        case 5: return RLIMIT_AS;
        case 6: return RLIMIT_MEMLOCK;
        case 7: return RLIMIT_NPROC;
        case 8: return RLIMIT_NOFILE;
        default: return (res >= 0 && res <= 4) ? res : -1;
    }
}
constexpr uint64_t kDarwinRlimInfinity = 0x7fffffffffffffffULL;
int ue4_getrlimit(int res, uint64_t* out) {
    const int hr = darwin_rlimit_to_host(res);
    if (hr < 0 || !out) {
        set_errno_darwin(darwin::kDarwinEINVAL);
        return -1;
    }
    rlimit rl{};
    if (::getrlimit(hr, &rl) != 0) return fail_with_host_errno();
    out[0] = rl.rlim_cur == RLIM_INFINITY ? kDarwinRlimInfinity : rl.rlim_cur;
    out[1] = rl.rlim_max == RLIM_INFINITY ? kDarwinRlimInfinity : rl.rlim_max;
    return 0;
}
int ue4_setrlimit(int res, const uint64_t* in) {
    const int hr = darwin_rlimit_to_host(res);
    if (hr < 0 || !in) {
        set_errno_darwin(darwin::kDarwinEINVAL);
        return -1;
    }
    rlimit cur{};
    ::getrlimit(hr, &cur);
    rlimit rl{};
    rl.rlim_cur = in[0] >= kDarwinRlimInfinity ? RLIM_INFINITY : in[0];
    rl.rlim_max = in[1] >= kDarwinRlimInfinity ? RLIM_INFINITY : in[1];
    // Darwin lets a process ask for more than the hard limit and clamps (OPEN_MAX); Linux refuses.
    if (rl.rlim_max != RLIM_INFINITY && cur.rlim_max != RLIM_INFINITY && rl.rlim_max > cur.rlim_max) rl.rlim_max = cur.rlim_max;
    if (rl.rlim_cur > rl.rlim_max) rl.rlim_cur = rl.rlim_max;
    if (::setrlimit(hr, &rl) != 0) {
        MLR_LOGW(kTag, "setrlimit(Darwin %d -> %d, %llu / %llu) failed: errno %d", res, hr,
                 static_cast<unsigned long long>(in[0]), static_cast<unsigned long long>(in[1]), errno);
        return fail_with_host_errno();
    }
    return 0;
}

int ue4_getrusage(int who, rusage* ru) {  // Darwin struct rusage has the Linux layout on arm64 (timeval usec is int)
    return ::getrusage(who, ru) == 0 ? 0 : fail_with_host_errno();
}
int ue4_setpriority(int which, int who, int prio) {
    return ::setpriority(which, static_cast<id_t>(who), prio) == 0 ? 0 : fail_with_host_errno();
}
int ue4_flock(int fd, int op) { return ::flock(fd, op) == 0 ? 0 : fail_with_host_errno(); }
pid_t ue4_getppid() { return ::getppid(); }
int ue4_pause() { return ::pause(); }
void ue4_exit_now(int code) {
    // UE4 ends a run this way (FMacPlatformMisc::RequestExit(true) and fatal-error paths): name the call chain, and
    // write the log before the process is gone (the logger writes from its own thread).
    std::string chain;
    auto* fp = static_cast<void**>(__builtin_frame_address(0));
    for (int i = 0; i < 16 && fp; ++i) {
        void* ret = fp[1];
        if (!ret) break;
        chain += (i ? " <- " : "") + caller_text(ret);
        auto* next = static_cast<void**>(fp[0]);
        if (next <= fp) break;
        fp = next;
    }
    MLR_LOGW(kTag, "Guest called _Exit(%d); call chain: %s", code, chain.c_str());
    machlator::flush_log();
    ::_exit(code);
}
const char* ue4_getprogname() { return app_executable_name().c_str(); }

int ue4_mkstemp(char* tmpl) {
    if (!tmpl) {
        set_errno_darwin(darwin::kDarwinEINVAL);
        return -1;
    }
    std::string host = darwin::remap_darwin_path(tmpl);
    std::vector<char> buf(host.begin(), host.end());
    buf.push_back('\0');
    const int fd = ::mkstemp(buf.data());
    if (fd < 0) return fail_with_host_errno();
    // Write the generated suffix (the X's) back into the caller's template.
    const size_t n = std::strlen(tmpl), m = buf.size() - 1;
    for (size_t i = 0; i < 6 && i < n && i < m; ++i) tmpl[n - 1 - i] = buf[m - 1 - i];
    return fd;
}

// Darwin struct statfs (arm64, 64-bit inodes): 2168 bytes.
struct DarwinStatfs {
    uint32_t f_bsize;
    int32_t f_iosize;
    uint64_t f_blocks;
    uint64_t f_bfree;
    uint64_t f_bavail;
    uint64_t f_files;
    uint64_t f_ffree;
    int32_t f_fsid[2];
    uint32_t f_owner;
    uint32_t f_type;
    uint32_t f_flags;
    uint32_t f_fssubtype;
    char f_fstypename[16];
    char f_mntonname[1024];
    char f_mntfromname[1024];
    uint32_t f_flags_ext;
    uint32_t f_reserved[7];
};
static_assert(sizeof(DarwinStatfs) == 2168, "Darwin struct statfs is 2168 bytes");
int ue4_statfs(const char* path, DarwinStatfs* out) {
    if (!path || !out) {
        set_errno_darwin(darwin::kDarwinEFAULT);
        return -1;
    }
    const std::string host = darwin::remap_darwin_path(path);
    struct statvfs sv {};
    if (::statvfs(host.c_str(), &sv) != 0) return fail_with_host_errno();
    std::memset(out, 0, sizeof(*out));
    out->f_bsize = static_cast<uint32_t>(sv.f_frsize ? sv.f_frsize : sv.f_bsize);
    out->f_iosize = static_cast<int32_t>(sv.f_bsize);
    out->f_blocks = sv.f_blocks;
    out->f_bfree = sv.f_bfree;
    out->f_bavail = sv.f_bavail;
    out->f_files = sv.f_files;
    out->f_ffree = sv.f_ffree;
    out->f_type = 0x1a;  // apfs
    std::strncpy(out->f_fstypename, "apfs", sizeof(out->f_fstypename) - 1);
    std::strncpy(out->f_mntonname, "/", sizeof(out->f_mntonname) - 1);
    std::strncpy(out->f_mntfromname, "/dev/disk1s1", sizeof(out->f_mntfromname) - 1);
    return 0;
}

int ue4_tc_enotty(int, void*) {
    set_errno_darwin(darwin::kDarwinENOTTY);
    return -1;
}
int ue4_waitid(int, int, void*, int) {
    set_errno_darwin(darwin::kDarwinECHILD);
    return -1;
}

// posix_spawn: no child processes here (crash reporter, shell helpers). The game gets an error, not a hang.
int ue4_posix_spawn(pid_t* pid, const char* path, const void*, const void*, char* const argv[], char* const[]) {
    MLR_LOGW(kTag, "posix_spawn('%s', argv[1]='%s') from %s: not supported, returns ENOTSUP", path ? path : "(null)",
             (argv && argv[0] && argv[1]) ? argv[1] : "", caller_text(__builtin_return_address(0)).c_str());
    if (pid) *pid = -1;
    return darwin::kDarwinENOTSUP;
}
int ue4_spawn_obj_init(void** obj) {
    if (obj) *obj = nullptr;
    return 0;
}
int ue4_spawn_ok() { return 0; }

// --- ioctl ------------------------------------------------------------------------------------------------------------
}  // namespace
}  // namespace machlator::frameworks

extern "C" int ue4_ioctl_impl(int fd, unsigned long request, void* arg) {
    using namespace machlator;
    unsigned long host = 0;
    switch (static_cast<uint32_t>(request)) {
        case 0x8004667e: host = FIONBIO; break;
        case 0x4004667f: host = FIONREAD; break;
        case 0x40087468: host = TIOCGWINSZ; break;
        case 0x20006601: host = FIOCLEX; break;
        case 0x20006602: host = FIONCLEX; break;
        default: {
            static std::atomic<int> s_logs{0};
            if (s_logs.fetch_add(1) < 16) {
                MLR_LOGW("MLR_UE4", "ioctl(fd %d, request 0x%lx): Darwin request not mapped, returns ENOTTY", fd,
                         request);
            }
            *darwin::darwin_errno_ptr() = darwin::kDarwinENOTTY;
            return -1;
        }
    }
    const int rc = ::ioctl(fd, host, arg);
    if (rc < 0) darwin::sync_darwin_errno_from_host();
    return rc;
}

namespace machlator::frameworks {
namespace {

// --- Sockets: option names and sockaddr layout (sa_len byte, AF_INET6 30) -------------------------------------------
constexpr int kDarwinSolSocket = 0xffff;
bool darwin_sockopt_to_host(int level, int name, int& hlevel, int& hname) {
    hlevel = level;
    hname = name;
    if (level == kDarwinSolSocket) {
        hlevel = SOL_SOCKET;
        switch (name) {
            case 0x0001: hname = SO_DEBUG; return true;
            case 0x0004: hname = SO_REUSEADDR; return true;
            case 0x0008: hname = SO_KEEPALIVE; return true;
            case 0x0010: hname = SO_DONTROUTE; return true;
            case 0x0020: hname = SO_BROADCAST; return true;
            case 0x0080: hname = SO_LINGER; return true;
            case 0x0100: hname = SO_OOBINLINE; return true;
            case 0x0200: hname = SO_REUSEPORT; return true;
            case 0x1001: hname = SO_SNDBUF; return true;
            case 0x1002: hname = SO_RCVBUF; return true;
            case 0x1003: hname = SO_SNDLOWAT; return true;
            case 0x1004: hname = SO_RCVLOWAT; return true;
            case 0x1005: hname = SO_SNDTIMEO; return true;
            case 0x1006: hname = SO_RCVTIMEO; return true;
            case 0x1007: hname = SO_ERROR; return true;
            case 0x1008: hname = SO_TYPE; return true;
            default: return false;  // SO_NOSIGPIPE 0x1022, SO_NREAD 0x1020, ...
        }
    }
    if (level == IPPROTO_TCP) {
        if (name == 0x10) hname = 4;  // TCP_KEEPALIVE -> TCP_KEEPIDLE
        return true;
    }
    if (level == IPPROTO_IP) {
        switch (name) {
            case 3: hname = 1; return true;    // IP_TOS
            case 4: hname = 2; return true;    // IP_TTL
            case 9: hname = 32; return true;   // IP_MULTICAST_IF
            case 10: hname = 33; return true;  // IP_MULTICAST_TTL
            case 11: hname = 34; return true;  // IP_MULTICAST_LOOP
            case 12: hname = 35; return true;  // IP_ADD_MEMBERSHIP
            case 13: hname = 36; return true;  // IP_DROP_MEMBERSHIP
            default: return false;
        }
    }
    if (level == IPPROTO_IPV6) {
        switch (name) {
            case 4: hname = 16; return true;   // IPV6_UNICAST_HOPS
            case 9: hname = 17; return true;   // IPV6_MULTICAST_IF
            case 10: hname = 18; return true;  // IPV6_MULTICAST_HOPS
            case 11: hname = 19; return true;  // IPV6_MULTICAST_LOOP
            case 12: hname = 20; return true;  // IPV6_JOIN_GROUP
            case 13: hname = 21; return true;  // IPV6_LEAVE_GROUP
            case 27: hname = 26; return true;  // IPV6_V6ONLY
            default: return false;
        }
    }
    return true;
}
int ue4_setsockopt(int fd, int level, int name, const void* val, socklen_t len) {
    int hl = 0, hn = 0;
    if (!darwin_sockopt_to_host(level, name, hl, hn)) {
        UE4_ONCE("setsockopt", "Darwin-only socket option ignored (returns 0)");
        return 0;
    }
    return ::setsockopt(fd, hl, hn, val, len) == 0 ? 0 : fail_with_host_errno();
}
int ue4_getsockopt(int fd, int level, int name, void* val, socklen_t* len) {
    int hl = 0, hn = 0;
    if (!darwin_sockopt_to_host(level, name, hl, hn)) {
        if (level == kDarwinSolSocket && name == 0x1020 && val && len && *len >= 4) {  // SO_NREAD
            int n = 0;
            if (::ioctl(fd, FIONREAD, &n) != 0) return fail_with_host_errno();
            *static_cast<int*>(val) = n;
            *len = 4;
            return 0;
        }
        UE4_ONCE("getsockopt", "Darwin-only socket option (returns ENOPROTOOPT)");
        set_errno_darwin(darwin::kDarwinENOPROTOOPT);
        return -1;
    }
    return ::getsockopt(fd, hl, hn, val, len) == 0 ? 0 : fail_with_host_errno();
}

int darwin_af_to_host(int af) { return af == 30 ? AF_INET6 : af; }
int host_af_to_darwin(int af) { return af == AF_INET6 ? 30 : af; }
// host sockaddr -> Darwin sockaddr in the caller's buffer (cap bytes); returns the full Darwin length.
socklen_t host_sockaddr_to_darwin(const sockaddr_storage& h, socklen_t hlen, void* out, socklen_t cap) {
    uint8_t tmp[sizeof(sockaddr_storage)] = {};
    std::memcpy(tmp, &h, std::min<size_t>(hlen, sizeof(tmp)));
    tmp[0] = static_cast<uint8_t>(hlen);
    tmp[1] = static_cast<uint8_t>(host_af_to_darwin(h.ss_family));
    if (out && cap > 0) std::memcpy(out, tmp, std::min<socklen_t>(cap, hlen));
    return hlen;
}
socklen_t darwin_sockaddr_to_host(const void* in, socklen_t len, sockaddr_storage& h) {
    std::memset(&h, 0, sizeof(h));
    if (!in || len < 2) return 0;
    const auto* b = static_cast<const uint8_t*>(in);
    const socklen_t n = std::min<socklen_t>(len, sizeof(h));
    std::memcpy(&h, b, n);
    h.ss_family = static_cast<sa_family_t>(darwin_af_to_host(b[1]));
    return n;
}
int ue4_getsockname(int fd, void* addr, socklen_t* len) {
    sockaddr_storage h{};
    socklen_t hl = sizeof(h);
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&h), &hl) != 0) return fail_with_host_errno();
    if (len) *len = host_sockaddr_to_darwin(h, hl, addr, *len);
    return 0;
}
int ue4_getpeername(int fd, void* addr, socklen_t* len) {
    sockaddr_storage h{};
    socklen_t hl = sizeof(h);
    if (::getpeername(fd, reinterpret_cast<sockaddr*>(&h), &hl) != 0) return fail_with_host_errno();
    if (len) *len = host_sockaddr_to_darwin(h, hl, addr, *len);
    return 0;
}
int ue4_getnameinfo(const void* sa, socklen_t salen, char* host, socklen_t hostlen, char* serv, socklen_t servlen,
                    int flags) {
    sockaddr_storage h{};
    const socklen_t hl = darwin_sockaddr_to_host(sa, salen, h);
    int hf = 0;
    if (flags & 0x01) hf |= NI_NOFQDN;
    if (flags & 0x02) hf |= NI_NUMERICHOST;
    if (flags & 0x04) hf |= NI_NAMEREQD;
    if (flags & 0x08) hf |= NI_NUMERICSERV;
    if (flags & 0x10) hf |= NI_DGRAM;
    return ::getnameinfo(reinterpret_cast<const sockaddr*>(&h), hl, host, hostlen, serv, servlen, hf);
}
// Darwin struct msghdr: iovlen and controllen are 32-bit. Control messages are not converted (their header differs).
struct DarwinMsghdr {
    void* msg_name;
    socklen_t msg_namelen;
    iovec* msg_iov;
    int msg_iovlen;
    void* msg_control;
    socklen_t msg_controllen;
    int msg_flags;
};
int darwin_msg_flags_to_host(int f) {
    int h = f & (MSG_OOB | MSG_PEEK);
    if (f & 0x40) h |= MSG_WAITALL;
    if (f & 0x80) h |= MSG_DONTWAIT;
    if (f & 0x80000) h |= MSG_NOSIGNAL;
    return h;
}
int host_msg_flags_to_darwin(int h) {
    int f = h & (MSG_OOB | MSG_PEEK);
    if (h & MSG_TRUNC) f |= 0x10;
    if (h & MSG_CTRUNC) f |= 0x20;
    return f;
}
ssize_t ue4_recvmsg(int fd, DarwinMsghdr* m, int flags) {
    if (!m) {
        set_errno_darwin(darwin::kDarwinEFAULT);
        return -1;
    }
    sockaddr_storage name{};
    msghdr hm{};
    hm.msg_name = m->msg_name ? &name : nullptr;
    hm.msg_namelen = m->msg_name ? sizeof(name) : 0;
    hm.msg_iov = m->msg_iov;
    hm.msg_iovlen = static_cast<size_t>(std::max(m->msg_iovlen, 0));
    if (m->msg_control && m->msg_controllen) UE4_ONCE("recvmsg", "control messages are not passed (controllen 0)");
    const ssize_t n = ::recvmsg(fd, &hm, darwin_msg_flags_to_host(flags));
    if (n < 0) return fail_with_host_errno();
    if (m->msg_name) m->msg_namelen = host_sockaddr_to_darwin(name, hm.msg_namelen, m->msg_name, m->msg_namelen);
    m->msg_controllen = 0;
    m->msg_flags = host_msg_flags_to_darwin(hm.msg_flags) | ((m->msg_control) ? 0x20 : 0);
    return n;
}

// --- sigaltstack: Darwin stack_t {sp, size, flags}, SS_ONSTACK 1, SS_DISABLE 4 ----------------------------------------
struct DarwinStackT {
    void* ss_sp;
    size_t ss_size;
    int ss_flags;
};
int ue4_sigaltstack(const DarwinStackT* ss, DarwinStackT* old) {
    stack_t hn{}, ho{};
    if (ss) {
        hn.ss_sp = ss->ss_sp;
        hn.ss_size = ss->ss_size;
        hn.ss_flags = (ss->ss_flags & 4) ? SS_DISABLE : 0;
    }
    if (::sigaltstack(ss ? &hn : nullptr, old ? &ho : nullptr) != 0) return fail_with_host_errno();
    if (old) {
        old->ss_sp = ho.ss_sp;
        old->ss_size = ho.ss_size;
        old->ss_flags = ((ho.ss_flags & SS_ONSTACK) ? 1 : 0) | ((ho.ss_flags & SS_DISABLE) ? 4 : 0);
    }
    return 0;
}

int ue4_pthread_atfork(void*, void*, void*) { return 0; }
void* ue4_pthread_from_mach_thread_np(uint32_t) { return nullptr; }
int ue4_pthread_getschedparam(pthread_t, int* policy, int* param) {
    if (policy) *policy = 1;  // SCHED_OTHER
    if (param) *param = 31;   // default priority
    return 0;
}

// --- backtrace: frame-pointer walk (every Darwin arm64 frame keeps x29) ------------------------------------------------
int ue4_backtrace(void** buf, int size) {
    if (!buf || size <= 0) return 0;
    int n = 0;
    auto* fp = static_cast<uintptr_t*>(__builtin_frame_address(0));
    buf[n++] = __builtin_return_address(0);
    for (int guard = 0; n < size && fp && guard < 256; ++guard) {
        const uintptr_t* next = reinterpret_cast<uintptr_t*>(fp[0]);
        const uintptr_t lr = fp[1];
        if (!next || next <= fp || (reinterpret_cast<uintptr_t>(next) & 0xf) != 0 ||
            reinterpret_cast<uintptr_t>(next) - reinterpret_cast<uintptr_t>(fp) > (64u << 20)) {
            break;
        }
        fp = const_cast<uintptr_t*>(next);
        if (fp[1] == 0) break;
        buf[n++] = reinterpret_cast<void*>(fp[1]);
        (void)lr;
    }
    return n;
}

void ue4_uuid_generate(uint8_t* out) {
    if (!out) return;
    static std::mutex s_mtx;
    static std::mt19937_64 s_rng{std::random_device{}()};
    std::lock_guard lock(s_mtx);
    for (int i = 0; i < 16; i += 8) {
        const uint64_t r = s_rng();
        std::memcpy(out + i, &r, 8);
    }
    out[6] = static_cast<uint8_t>((out[6] & 0x0f) | 0x40);
    out[8] = static_cast<uint8_t>((out[8] & 0x3f) | 0x80);
}

// --- CC_SHA256 (CommonCrypto) -------------------------------------------------------------------------------------------
struct Sha256 {
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint8_t block[64] = {};
    size_t used = 0;
    uint64_t total = 0;
    static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    void compress(const uint8_t* p) {
        static constexpr uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (uint32_t(p[i * 4]) << 24) | (uint32_t(p[i * 4 + 1]) << 16) | (uint32_t(p[i * 4 + 2]) << 8) | p[i * 4 + 3];
        }
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t t1 = hh + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
            const uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    void update(const uint8_t* p, size_t n) {
        total += n;
        while (n > 0) {
            const size_t take = std::min(n, 64 - used);
            std::memcpy(block + used, p, take);
            used += take;
            p += take;
            n -= take;
            if (used == 64) {
                compress(block);
                used = 0;
            }
        }
    }
    void finish(uint8_t* out) {
        const uint64_t bits = total * 8;
        const uint8_t one = 0x80, zero = 0;
        update(&one, 1);
        while (used != 56) update(&zero, 1);
        uint8_t len[8];
        for (int i = 0; i < 8; ++i) len[i] = static_cast<uint8_t>(bits >> (56 - 8 * i));
        update(len, 8);
        for (int i = 0; i < 8; ++i) {
            out[i * 4] = static_cast<uint8_t>(h[i] >> 24);
            out[i * 4 + 1] = static_cast<uint8_t>(h[i] >> 16);
            out[i * 4 + 2] = static_cast<uint8_t>(h[i] >> 8);
            out[i * 4 + 3] = static_cast<uint8_t>(h[i]);
        }
    }
};
uint8_t* ue4_cc_sha256(const void* data, uint32_t len, uint8_t* md) {
    if (!md) return nullptr;
    Sha256 s;
    if (data && len) s.update(static_cast<const uint8_t*>(data), len);
    s.finish(md);
    return md;
}

// --- OSAtomic queues and spin locks -------------------------------------------------------------------------------------
std::mutex g_osqueue_mtx;
void ue4_osatomic_enqueue(void** head, void* item, size_t offset) {
    std::lock_guard lock(g_osqueue_mtx);
    *reinterpret_cast<void**>(static_cast<char*>(item) + offset) = head[0];
    head[0] = item;
}
void* ue4_osatomic_dequeue(void** head, size_t offset) {
    std::lock_guard lock(g_osqueue_mtx);
    void* item = head[0];
    if (item) head[0] = *reinterpret_cast<void**>(static_cast<char*>(item) + offset);
    return item;
}
void ue4_osspinlock_lock(int32_t* lock) {
    auto* a = reinterpret_cast<std::atomic<int32_t>*>(lock);
    for (int spins = 0;; ++spins) {
        int32_t expected = 0;
        if (a->compare_exchange_weak(expected, 1, std::memory_order_acquire)) return;
        if (spins > 64) sched_yield();
    }
}
void ue4_osspinlock_unlock(int32_t* lock) {
    reinterpret_cast<std::atomic<int32_t>*>(lock)->store(0, std::memory_order_release);
}

// --- dispatch -----------------------------------------------------------------------------------------------------------
void ue4_dispatch_retain(void* obj) { objc::retain_object(static_cast<objc::ObjcObject*>(obj)); }
// dispatch_time_t: bit 63 clear = uptime ns (mach_absolute_time, timebase 1/1 here); bits 63..62 = 11 = wall clock as
// -ns (DISPATCH_WALLTIME_NOW = ~1). See darwin_dispatch.cpp (dispatch_timeout_remaining_ns).
uint64_t ue4_dispatch_time(uint64_t when, int64_t delta) {
    constexpr uint64_t kForever = ~0ULL;
    if (when == kForever) return kForever;
    if (static_cast<int64_t>(when) < 0) {  // wall clock
        if (when & (1ULL << 62)) {
            int64_t ns;
            if (when == ~1ULL) {
                timespec now{};
                clock_gettime(CLOCK_REALTIME, &now);
                ns = static_cast<int64_t>(now.tv_sec) * 1000000000LL + now.tv_nsec;
            } else {
                ns = -static_cast<int64_t>(when);
            }
            ns += delta;
            return ns <= 1 ? ~1ULL : static_cast<uint64_t>(-ns);
        }
        return when + static_cast<uint64_t>(delta);  // continuous clock
    }
    const uint64_t base = when == 0 ? darwin_mach_absolute_time() : when;
    if (delta < 0) return base > static_cast<uint64_t>(-delta) ? base + delta : 1;
    const uint64_t r = base + static_cast<uint64_t>(delta);
    return (r < base || static_cast<int64_t>(r) < 0) ? kForever : r;
}
void ue4_os_unfair_lock_lock(uint32_t* lock) { darwin_os_unfair_lock_lock_with_flags(lock, 0); }

// --- dyld image API: index 0 is the main executable, as on macOS --------------------------------------------------------
uint32_t dyld_main_index() {
    const uint32_t n = g_dyld->image_count();
    for (uint32_t i = 0; i < n; ++i) {
        const auto* h = static_cast<const uint32_t*>(g_dyld->image_header(i));
        if (h && h[3] == 2 /* MH_EXECUTE */) return i;
    }
    return 0;
}
uint32_t dyld_public_to_internal(uint32_t idx) {
    const uint32_t main = dyld_main_index();
    if (idx == 0) return main;
    return idx <= main ? idx - 1 : idx;
}
uint32_t ue4_dyld_image_count() { return g_dyld ? g_dyld->image_count() : 0; }
const void* ue4_dyld_get_image_header(uint32_t idx) {
    if (!g_dyld || idx >= g_dyld->image_count()) return nullptr;
    return g_dyld->image_header(dyld_public_to_internal(idx));
}
const char* ue4_dyld_get_image_name(uint32_t idx) {
    if (!g_dyld || idx >= g_dyld->image_count()) return nullptr;
    return g_dyld->image_name(dyld_public_to_internal(idx));
}
void ue4_dyld_register_add_image(void (*cb)(const void*, intptr_t)) {
    if (!g_dyld || !cb) return;
    const uint32_t n = g_dyld->image_count();
    MLR_LOGI(kTag, "_dyld_register_func_for_add_image(%p) from %s: called for the %u loaded images (images loaded later "
             "are not reported)", reinterpret_cast<void*>(cb), caller_text(__builtin_return_address(0)).c_str(), n);
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t k = dyld_public_to_internal(i);
        cb(g_dyld->image_header(k), g_dyld->image_vmaddr_slide(k));
    }
}
void ue4_dyld_register_remove_image(void (*)(const void*, intptr_t)) {}

int ue4_proc_pidpath(int pid, char* buf, uint32_t size) {
    if (!buf || size == 0 || !g_dyld) return 0;
    if (pid != getpid()) {
        set_errno_darwin(darwin::kDarwinESRCH);
        return 0;
    }
    const char* path = ue4_dyld_get_image_name(0);
    if (!path) return 0;
    const size_t n = std::min<size_t>(std::strlen(path), size - 1);
    std::memcpy(buf, path, n);
    buf[n] = '\0';
    return static_cast<int>(n);
}

// --- Mach: ports, exception ports, task / host info, VM -------------------------------------------------------------------
// PLCrashReporter (the game's crash reporter) sets up a Mach exception server: ports and exception port swaps answer
// success with names nobody can send to; its server thread then waits in mach_msg for a message that never comes.
constexpr int kKernSuccess = 0, kKernInvalidAddress = 1, kKernNoSpace = 3, kKernInvalidArgument = 4,
              kKernFailure = 5;
std::atomic<uint32_t> g_next_port{0x1103};
uint32_t new_port_name() { return g_next_port.fetch_add(4, std::memory_order_relaxed); }

uint32_t ue4_mach_host_self() { return 0x0b03; }
uint32_t ue4_mach_thread_self() { return static_cast<uint32_t>(gettid()); }
int ue4_mach_port_allocate(uint32_t, uint32_t right, uint32_t* name) {
    if (!name) return kKernInvalidArgument;
    *name = new_port_name();
    MLR_LOGI(kTag, "mach_port_allocate(right %u) -> 0x%x (no Mach IPC here) from %s", right, *name,
             caller_text(__builtin_return_address(0)).c_str());
    return kKernSuccess;
}
int ue4_mach_port_ok2(uint32_t, uint32_t) { return kKernSuccess; }
int ue4_mach_port_ok3(uint32_t, uint32_t, uint32_t) { return kKernSuccess; }
int ue4_mach_port_ok4(uint32_t, uint32_t, uint32_t, uint32_t) { return kKernSuccess; }
int ue4_mach_port_request_notification(uint32_t, uint32_t, int, uint32_t, uint32_t, uint32_t, uint32_t* previous) {
    if (previous) *previous = 0;
    return kKernSuccess;
}
uint32_t ue4_mig_get_reply_port() {
    thread_local uint32_t t_port = new_port_name();
    return t_port;
}
void ue4_mig_port_noop(uint32_t) {}

// mach_msg(msg, option, send_size, rcv_size, rcv_name, timeout, notify)
constexpr int kMachSendMsg = 0x1, kMachRcvMsg = 0x2, kMachRcvTimeout = 0x100;
constexpr int kMachRcvTimedOut = 0x10004003, kMachSendInvalidDest = 0x10000003;
int ue4_mach_msg(void* msg, int option, uint32_t, uint32_t, uint32_t rcv_name, uint32_t timeout, uint32_t) {
    (void)msg;
    if (option & kMachRcvMsg) {
        if (option & kMachSendMsg) {
            UE4_ONCE("mach_msg (send + receive)", "no Mach IPC here: MACH_SEND_INVALID_DEST");
            return kMachSendInvalidDest;
        }
        if (option & kMachRcvTimeout) {
            std::this_thread::sleep_for(std::chrono::milliseconds(std::min<uint32_t>(timeout, 60000)));
            return kMachRcvTimedOut;
        }
        MLR_LOGI(kTag, "mach_msg: receive on port 0x%x without a timeout from %s: no Mach message ever arrives here, "
                 "this thread waits for good", rcv_name, caller_text(__builtin_return_address(0)).c_str());
        for (;;) std::this_thread::sleep_for(std::chrono::hours(24));
    }
    return kKernSuccess;  // a send: nobody listens, the message is dropped
}
void ue4_mach_msg_destroy(void*) {}
int ue4_voucher_mach_msg_set(void*) { return 0; }

// task_get_exception_ports(task, mask, masks, *count, ports, behaviors, flavors)
int ue4_get_exception_ports(uint32_t, uint32_t, uint32_t*, uint32_t* count, uint32_t*, int*, int*) {
    if (count) *count = 0;
    return kKernSuccess;
}
// task_swap_exception_ports(task, mask, new_port, behavior, flavor, masks, *count, ports, behaviors, flavors)
int ue4_swap_exception_ports(uint32_t, uint32_t, uint32_t, int, int, uint32_t*, uint32_t* count, uint32_t*, int*,
                             int*) {
    if (count) *count = 0;
    UE4_ONCE("task/thread_swap_exception_ports", "accepted; no Mach exception is ever delivered here");
    return kKernSuccess;
}
int ue4_kern_failure() { return kKernFailure; }

// /proc/meminfo in KiB.
bool read_meminfo(uint64_t& total_kib, uint64_t& avail_kib) {
    total_kib = avail_kib = 0;
    FILE* f = std::fopen("/proc/meminfo", "re");
    if (!f) return false;
    char line[128];
    while (std::fgets(line, sizeof(line), f)) {
        unsigned long long v = 0;
        if (std::sscanf(line, "MemTotal: %llu", &v) == 1) total_kib = v;
        else if (std::sscanf(line, "MemAvailable: %llu", &v) == 1) avail_kib = v;
    }
    std::fclose(f);
    return total_kib != 0;
}
bool read_self_rss(uint64_t& rss_bytes, uint64_t& peak_bytes, uint64_t& vsize_bytes) {
    rss_bytes = peak_bytes = vsize_bytes = 0;
    FILE* f = std::fopen("/proc/self/status", "re");
    if (!f) return false;
    char line[128];
    while (std::fgets(line, sizeof(line), f)) {
        unsigned long long v = 0;
        if (std::sscanf(line, "VmRSS: %llu", &v) == 1) rss_bytes = v * 1024;
        else if (std::sscanf(line, "VmHWM: %llu", &v) == 1) peak_bytes = v * 1024;
        else if (std::sscanf(line, "VmSize: %llu", &v) == 1) vsize_bytes = v * 1024;
    }
    std::fclose(f);
    return rss_bytes != 0;
}

// host_statistics(host, flavor, info, *count): HOST_VM_INFO (2) = vm_statistics (15 natural_t), HOST_CPU_LOAD_INFO (3).
int ue4_host_statistics(uint32_t, int flavor, uint32_t* info, uint32_t* count) {
    if (!info || !count) return kKernInvalidArgument;
    if (flavor == 2) {
        uint32_t st[15] = {};
        uint64_t total = 0, avail = 0;
        read_meminfo(total, avail);
        const uint64_t page_kib = static_cast<uint64_t>(getpagesize()) / 1024;
        st[0] = static_cast<uint32_t>(avail / page_kib);            // free_count
        st[1] = static_cast<uint32_t>((total - avail) / page_kib);  // active_count
        const uint32_t n = std::min<uint32_t>(*count, 15);
        std::memcpy(info, st, n * 4);
        *count = n;
        return kKernSuccess;
    }
    if (flavor == 3) {
        const uint32_t n = std::min<uint32_t>(*count, 4);
        std::memset(info, 0, n * 4);
        *count = n;
        return kKernSuccess;
    }
    UE4_ONCE("host_statistics", "flavor not supported (KERN_INVALID_ARGUMENT)");
    return kKernInvalidArgument;
}

// task_info(task, flavor, info, *count)
int ue4_task_info(uint32_t, int flavor, uint32_t* info, uint32_t* count) {
    if (!info || !count) return kKernInvalidArgument;
    uint64_t rss = 0, peak = 0, vsize = 0;
    read_self_rss(rss, peak, vsize);
    rusage ru{};
    ::getrusage(RUSAGE_SELF, &ru);
    auto put = [&](const void* src, size_t bytes, uint32_t natural_count) {
        const uint32_t n = std::min<uint32_t>(*count, natural_count);
        std::memset(info, 0, n * 4);
        std::memcpy(info, src, std::min<size_t>(bytes, n * 4));
        *count = n;
    };
    if (flavor == 20) {  // MACH_TASK_BASIC_INFO
        struct {
            uint64_t virtual_size, resident_size, resident_size_max;
            int32_t user_sec, user_usec, sys_sec, sys_usec;
            int32_t policy, suspend_count;
        } bi{vsize, rss, peak, static_cast<int32_t>(ru.ru_utime.tv_sec), static_cast<int32_t>(ru.ru_utime.tv_usec),
             static_cast<int32_t>(ru.ru_stime.tv_sec), static_cast<int32_t>(ru.ru_stime.tv_usec), 1, 0};
        static_assert(sizeof(bi) == 48);
        put(&bi, sizeof(bi), 12);
        return kKernSuccess;
    }
    if (flavor == 5) {  // TASK_BASIC_INFO_64 (packed 4)
#pragma pack(push, 4)
        struct {
            int32_t suspend_count;
            uint64_t virtual_size, resident_size;
            int32_t user_sec, user_usec, sys_sec, sys_usec;
            int32_t policy;
        } bi{0, vsize, rss, static_cast<int32_t>(ru.ru_utime.tv_sec), static_cast<int32_t>(ru.ru_utime.tv_usec),
             static_cast<int32_t>(ru.ru_stime.tv_sec), static_cast<int32_t>(ru.ru_stime.tv_usec), 1};
#pragma pack(pop)
        static_assert(sizeof(bi) == 40);
        put(&bi, sizeof(bi), 10);
        return kKernSuccess;
    }
    if (flavor == 22) {  // TASK_VM_INFO: virtual_size @0, page_size @12, resident @16, peak @24, phys_footprint @144
        uint8_t vi[93 * 4] = {};
        const uint32_t page = static_cast<uint32_t>(getpagesize());
        std::memcpy(vi + 0, &vsize, 8);
        std::memcpy(vi + 12, &page, 4);
        std::memcpy(vi + 16, &rss, 8);
        std::memcpy(vi + 24, &peak, 8);
        std::memcpy(vi + 48, &rss, 8);   // internal
        std::memcpy(vi + 56, &peak, 8);  // internal_peak
        std::memcpy(vi + 144, &rss, 8);  // phys_footprint
        put(vi, sizeof(vi), 93);
        return kKernSuccess;
    }
    if (flavor == 3) {  // TASK_THREAD_TIMES_INFO: user_time, system_time of live threads
        int32_t tt[4] = {static_cast<int32_t>(ru.ru_utime.tv_sec), static_cast<int32_t>(ru.ru_utime.tv_usec),
                         static_cast<int32_t>(ru.ru_stime.tv_sec), static_cast<int32_t>(ru.ru_stime.tv_usec)};
        put(tt, sizeof(tt), 4);
        return kKernSuccess;
    }
    MLR_LOGW(kTag, "task_info(flavor %d) from %s: not supported (KERN_INVALID_ARGUMENT)", flavor,
             caller_text(__builtin_return_address(0)).c_str());
    return kKernInvalidArgument;
}
int ue4_task_threads(uint32_t, void** list, uint32_t* count) {
    if (list) *list = nullptr;
    if (count) *count = 0;
    UE4_ONCE("task_threads", "not supported (KERN_FAILURE)");
    return kKernFailure;
}

// VM: VM_FLAGS_ANYWHERE 0x1 (else fixed), VM_FLAGS_OVERWRITE 0x4000; the upper byte is a tag.
constexpr int kVmFlagsAnywhere = 0x1, kVmFlagsOverwrite = 0x4000;
size_t round_page(uint64_t size) {
    const uint64_t pg = static_cast<uint64_t>(getpagesize());
    return static_cast<size_t>((size + pg - 1) & ~(pg - 1));
}
int vm_alloc(uint64_t* addr, uint64_t size, int flags, uint64_t mask) {
    if (!addr || size == 0) return kKernInvalidArgument;
    const size_t len = round_page(size);
    if (!(flags & kVmFlagsAnywhere)) {
        int mf = MAP_PRIVATE | MAP_ANONYMOUS | ((flags & kVmFlagsOverwrite) ? MAP_FIXED : 0x100000 /* NOREPLACE */);
        void* want = reinterpret_cast<void*>(*addr);
        void* p = ::mmap(want, len, PROT_READ | PROT_WRITE, mf, -1, 0);
        if (p == MAP_FAILED) return kKernNoSpace;
        if (p != want) {
            ::munmap(p, len);
            return kKernNoSpace;
        }
        return kKernSuccess;
    }
    const uint64_t pg = static_cast<uint64_t>(getpagesize());
    const uint64_t align = std::max<uint64_t>(mask + 1, pg);
    const size_t span = len + (align > pg ? align : 0);
    void* p = ::mmap(nullptr, span, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return kKernNoSpace;
    uintptr_t start = reinterpret_cast<uintptr_t>(p);
    if (align > pg) {
        const uintptr_t aligned = (start + align - 1) & ~(align - 1);
        if (aligned > start) ::munmap(p, aligned - start);
        const uintptr_t end = start + span, aend = aligned + len;
        if (end > aend) ::munmap(reinterpret_cast<void*>(aend), end - aend);
        start = aligned;
    }
    *addr = start;
    return kKernSuccess;
}
int ue4_mach_vm_allocate(uint32_t, uint64_t* addr, uint64_t size, int flags) { return vm_alloc(addr, size, flags, 0); }
int ue4_mach_vm_deallocate(uint32_t, uint64_t addr, uint64_t size) {
    if (size == 0) return kKernSuccess;
    return ::munmap(reinterpret_cast<void*>(addr), round_page(size)) == 0 ? kKernSuccess : kKernInvalidArgument;
}
// mach_vm_map(task, *addr, size, mask, flags, object, offset, copy, cur_prot, max_prot, inheritance)
int ue4_mach_vm_map(uint32_t, uint64_t* addr, uint64_t size, uint64_t mask, int flags, uint32_t object, uint64_t,
                    int, int cur_prot, int, int) {
    if (object != 0) {
        MLR_LOGW(kTag, "mach_vm_map of memory object 0x%x (size %llu) from %s: not supported (KERN_FAILURE)", object,
                 static_cast<unsigned long long>(size), caller_text(__builtin_return_address(0)).c_str());
        return kKernFailure;
    }
    const int rc = vm_alloc(addr, size, flags, mask);
    if (rc == kKernSuccess && (cur_prot & 7) != 3) {
        ::mprotect(reinterpret_cast<void*>(*addr), round_page(size), cur_prot & 7);
    }
    return rc;
}
int ue4_mach_make_memory_entry_64(uint32_t, uint64_t* size, uint64_t, int, uint32_t* handle, uint32_t) {
    if (handle) *handle = 0;
    (void)size;
    UE4_ONCE("mach_make_memory_entry_64", "no Mach memory objects here (KERN_FAILURE)");
    return kKernFailure;
}
// mach_vm_read_overwrite(task, addr, size, data, *outsize): PLCrashReporter's fault-safe memory read.
int ue4_mach_vm_read_overwrite(uint32_t, uint64_t addr, uint64_t size, uint64_t data, uint64_t* outsize) {
    iovec local{reinterpret_cast<void*>(data), static_cast<size_t>(size)};
    iovec remote{reinterpret_cast<void*>(addr), static_cast<size_t>(size)};
    const ssize_t n = ::process_vm_readv(getpid(), &local, 1, &remote, 1, 0);
    if (n < 0 || static_cast<uint64_t>(n) != size) {
        if (outsize) *outsize = n > 0 ? static_cast<uint64_t>(n) : 0;
        return kKernInvalidAddress;
    }
    if (outsize) *outsize = size;
    return kKernSuccess;
}
int ue4_vm_allocate(uint32_t t, uint64_t* addr, uint64_t size, int flags) { return ue4_mach_vm_allocate(t, addr, size, flags); }

// --- malloc zones: one zone record whose functions are the process heap ---------------------------------------------------
struct DarwinMallocZone {
    void* reserved1;
    void* reserved2;
    size_t (*size)(DarwinMallocZone*, const void*);
    void* (*malloc)(DarwinMallocZone*, size_t);
    void* (*calloc)(DarwinMallocZone*, size_t, size_t);
    void* (*valloc)(DarwinMallocZone*, size_t);
    void (*free)(DarwinMallocZone*, void*);
    void* (*realloc)(DarwinMallocZone*, void*, size_t);
    void (*destroy)(DarwinMallocZone*);
    const char* zone_name;
    unsigned (*batch_malloc)(DarwinMallocZone*, size_t, void**, unsigned);
    void (*batch_free)(DarwinMallocZone*, void**, unsigned);
    void* introspect;
    unsigned version;
    void* (*memalign)(DarwinMallocZone*, size_t, size_t);
    void (*free_definite_size)(DarwinMallocZone*, void*, size_t);
    size_t (*pressure_relief)(DarwinMallocZone*, size_t);
};
size_t zone_size(DarwinMallocZone*, const void* p) { return p ? malloc_usable_size(const_cast<void*>(p)) : 0; }
void* zone_malloc(DarwinMallocZone*, size_t n) { return std::malloc(n); }
void* zone_calloc(DarwinMallocZone*, size_t a, size_t b) { return std::calloc(a, b); }
void* zone_valloc(DarwinMallocZone*, size_t n) {
    void* p = nullptr;
    return posix_memalign(&p, static_cast<size_t>(getpagesize()), n) == 0 ? p : nullptr;
}
void zone_free(DarwinMallocZone*, void* p) { std::free(p); }
void* zone_realloc(DarwinMallocZone*, void* p, size_t n) { return std::realloc(p, n); }
void zone_destroy(DarwinMallocZone*) {}
void* zone_memalign(DarwinMallocZone*, size_t align, size_t n) {
    void* p = nullptr;
    return posix_memalign(&p, std::max<size_t>(align, sizeof(void*)), n) == 0 ? p : nullptr;
}
void zone_free_definite(DarwinMallocZone*, void* p, size_t) { std::free(p); }
size_t zone_pressure_relief(DarwinMallocZone*, size_t) { return 0; }
DarwinMallocZone* new_zone(const char* name) {
    auto* z = new DarwinMallocZone{};
    z->size = &zone_size;
    z->malloc = &zone_malloc;
    z->calloc = &zone_calloc;
    z->valloc = &zone_valloc;
    z->free = &zone_free;
    z->realloc = &zone_realloc;
    z->destroy = &zone_destroy;
    z->zone_name = name;
    z->version = 8;
    z->memalign = &zone_memalign;
    z->free_definite_size = &zone_free_definite;
    z->pressure_relief = &zone_pressure_relief;
    return z;
}
DarwinMallocZone* ue4_malloc_create_zone(size_t, unsigned) { return new_zone("MachlatorZone"); }
void ue4_malloc_destroy_zone(DarwinMallocZone*) {}  // the record stays: memory from it may still be freed
size_t ue4_malloc_size(const void* p) { return p ? malloc_usable_size(const_cast<void*>(p)) : 0; }
int ue4_malloc_zone_check(DarwinMallocZone*) { return 1; }

int ue4_notify_register_dispatch(const char* name, int* token, void*, void*) {
    static std::atomic<int> s_next{1};
    if (token) *token = s_next.fetch_add(1);
    MLR_LOGI(kTag, "notify_register_dispatch('%s'): registered, never posted here", name ? name : "(null)");
    return 0;
}
int ue4_notify_cancel(int) { return 0; }
void ue4_os_log_internal(void*, void*, uint8_t, const char*, ...) {}
int ue4_check_fd_set_overflow(int, const void*, int) { return 1; }

// =====================================================================================================================
// CFRunLoop / NSRunLoop / NSThread (UE4 Mac: FCocoaGameThread, FCocoaRunLoopSource, MainThreadCall / GameThreadCall)
// =====================================================================================================================
// A real run loop per thread: version-0 sources with the schedule / cancel / perform callbacks, signalled from any
// thread, performed on the run loop's own thread while it runs in a matching mode. The main thread's run loop is
// driven by -[NSApplication run] (frameworks_core: the extra tick) and by CFRunLoopRunInMode on the main thread.

struct RlSource;
struct RunLoopObj : objc::ObjcObject {
    std::mutex mtx;
    std::condition_variable cv;
    std::vector<std::pair<RlSource*, std::string>> sources;
    std::vector<std::string> mode_stack;
    bool woken = false;
    bool is_main = false;
};
struct RlSource : objc::ObjcObject {
    uintptr_t ctx[10] = {};  // CFRunLoopSourceContext version 0
    std::atomic<bool> signaled{false};
    std::mutex mtx;
    std::vector<RunLoopObj*> loops;
    ~RlSource() {
        if (ctx[3]) reinterpret_cast<void (*)(const void*)>(ctx[3])(reinterpret_cast<const void*>(ctx[1]));
    }
    void* info() const { return reinterpret_cast<void*>(ctx[1]); }
};

objc::ObjcClass* g_cls_runloop = nullptr;
objc::ObjcClass* g_cls_rl_source = nullptr;
RunLoopObj* g_main_rl = nullptr;
thread_local RunLoopObj* t_rl = nullptr;
std::atomic<uint64_t> g_main_handled{0};

constexpr const char* kDefaultMode = "kCFRunLoopDefaultMode";
constexpr const char* kCommonModes = "kCFRunLoopCommonModes";
constexpr int32_t kRunFinished = 1, kRunTimedOut = 3, kRunHandledSource = 4;

RunLoopObj* new_run_loop(bool is_main) {
    auto* rl = objc::make_object<RunLoopObj>(g_cls_runloop);
    rl->is_main = is_main;
    return rl;  // never released: a thread's run loop lives as long as the process
}
RunLoopObj* current_run_loop() {
    if (t_rl) return t_rl;
    t_rl = on_main_thread() ? g_main_rl : new_run_loop(false);
    return t_rl;
}
RunLoopObj* as_run_loop(void* rl) {
    if (!rl) return nullptr;
    if (objc::object_class(rl) != g_cls_runloop) {
        UE4_ONCE("CFRunLoop function", "called with an object that is not a run loop of this runtime (ignored)");
        return nullptr;
    }
    return static_cast<RunLoopObj*>(rl);
}
bool mode_matches(const std::string& added, const std::string& running) {
    if (added == running) return true;
    if (added == kCommonModes) {
        return running == kDefaultMode || running == "NSModalPanelRunLoopMode" || running == "NSEventTrackingRunLoopMode";
    }
    return false;
}
bool any_signaled_locked(RunLoopObj* rl, const std::string& mode) {
    for (auto& [s, m] : rl->sources) {
        if (s->signaled.load(std::memory_order_acquire) && mode_matches(m, mode)) return true;
    }
    return false;
}
// Performs the signalled sources of `mode` (all of them, or only the first); returns how many ran.
int perform_signaled(RunLoopObj* rl, const std::string& mode, bool only_one) {
    std::vector<RlSource*> todo;
    {
        std::lock_guard lock(rl->mtx);
        for (auto& [s, m] : rl->sources) {
            if (!mode_matches(m, mode)) continue;
            if (s->signaled.exchange(false, std::memory_order_acq_rel)) {
                objc::retain_object(s);
                todo.push_back(s);
                if (only_one) break;
            }
        }
    }
    static std::atomic<bool> s_logged_main{false}, s_logged_other{false};
    if (!todo.empty() && !(rl->is_main ? s_logged_main : s_logged_other).exchange(true)) {
        MLR_LOGI(kTag, "Run loop source performed for the first time on %s (mode '%s', perform %s)",
                 rl->is_main ? "the main thread" : "a game thread", mode.c_str(),
                 caller_text(reinterpret_cast<void*>(todo[0]->ctx[9])).c_str());
    }
    for (RlSource* s : todo) {
        if (s->ctx[9]) reinterpret_cast<void (*)(void*)>(s->ctx[9])(s->info());
        objc::release_object(s);
    }
    return static_cast<int>(todo.size());
}

// The main thread's sources, at every turn of the main run loop (frameworks_core extra tick).
void main_loop_extra_tick() {
    if (!g_main_rl) return;
    static bool s_checked = false;
    if (!s_checked) {
        s_checked = true;
        if (!on_main_thread()) {
            MLR_LOGW(kTag, "The main run loop turns on a thread that is not the one recorded as main at start-up");
        }
    }
    std::string mode = kDefaultMode;
    {
        std::lock_guard lock(g_main_rl->mtx);
        if (!g_main_rl->mode_stack.empty()) mode = g_main_rl->mode_stack.back();
    }
    const int n = perform_signaled(g_main_rl, mode, false);
    if (n > 0) g_main_handled.fetch_add(static_cast<uint64_t>(n), std::memory_order_relaxed);
}

void* ue4_cf_runloop_get_current() { return current_run_loop(); }
void* ue4_cf_runloop_get_main() { return g_main_rl; }

void* ue4_cf_runloop_source_create(void*, long, const uintptr_t* context) {
    if (!context) return nullptr;
    if (context[0] != 0) {
        MLR_LOGW(kTag, "CFRunLoopSourceCreate: version %lu context (Mach port source) is not supported, from %s",
                 static_cast<unsigned long>(context[0]), caller_text(__builtin_return_address(0)).c_str());
        return nullptr;
    }
    auto* s = objc::make_object<RlSource>(g_cls_rl_source);
    std::memcpy(s->ctx, context, sizeof(s->ctx));
    if (s->ctx[2]) {  // retain(info) returns the info to keep
        s->ctx[1] = reinterpret_cast<uintptr_t>(
            reinterpret_cast<const void* (*)(const void*)>(s->ctx[2])(reinterpret_cast<const void*>(s->ctx[1])));
    }
    return s;
}
void ue4_cf_runloop_add_source(void* rl_raw, void* src_raw, void* mode_obj) {
    RunLoopObj* rl = as_run_loop(rl_raw);
    if (!rl || !src_raw) return;
    auto* s = static_cast<RlSource*>(src_raw);
    const std::string mode = mode_obj ? cf_string_utf8(mode_obj) : kDefaultMode;
    {
        std::lock_guard lock(rl->mtx);
        for (auto& [es, em] : rl->sources) {
            if (es == s && em == mode) return;
        }
        objc::retain_object(s);
        rl->sources.emplace_back(s, mode);
    }
    {
        std::lock_guard lock(s->mtx);
        if (std::find(s->loops.begin(), s->loops.end(), rl) == s->loops.end()) s->loops.push_back(rl);
    }
    if (s->ctx[7]) reinterpret_cast<void (*)(void*, void*, void*)>(s->ctx[7])(s->info(), rl, mode_obj);
}
void ue4_cf_runloop_remove_source(void* rl_raw, void* src_raw, void* mode_obj) {
    RunLoopObj* rl = as_run_loop(rl_raw);
    if (!rl || !src_raw) return;
    auto* s = static_cast<RlSource*>(src_raw);
    const std::string mode = mode_obj ? cf_string_utf8(mode_obj) : kDefaultMode;
    bool removed = false;
    {
        std::lock_guard lock(rl->mtx);
        for (auto it = rl->sources.begin(); it != rl->sources.end(); ++it) {
            if (it->first == s && it->second == mode) {
                rl->sources.erase(it);
                removed = true;
                break;
            }
        }
    }
    if (!removed) return;
    if (s->ctx[8]) reinterpret_cast<void (*)(void*, void*, void*)>(s->ctx[8])(s->info(), rl, mode_obj);
    objc::release_object(s);
}
void wake_loop(RunLoopObj* rl) {
    {
        std::lock_guard lock(rl->mtx);
        rl->woken = true;
    }
    rl->cv.notify_all();
    if (rl->is_main) wake_main_run_loop_now();
}
void ue4_cf_runloop_source_signal(void* src_raw) {
    if (!src_raw) return;
    auto* s = static_cast<RlSource*>(src_raw);
    s->signaled.store(true, std::memory_order_release);
    std::vector<RunLoopObj*> loops;
    {
        std::lock_guard lock(s->mtx);
        loops = s->loops;
    }
    for (RunLoopObj* rl : loops) {
        rl->cv.notify_all();  // CFRunLoopWakeUp is still the caller's job; a waiting loop re-checks its sources
        if (rl->is_main) wake_main_run_loop_now();
    }
}
void ue4_cf_runloop_wakeup(void* rl_raw) {
    if (RunLoopObj* rl = as_run_loop(rl_raw)) wake_loop(rl);
}
void* ue4_cf_runloop_copy_current_mode(void* rl_raw) {
    RunLoopObj* rl = as_run_loop(rl_raw);
    if (!rl) return nullptr;
    std::lock_guard lock(rl->mtx);
    if (!rl->mode_stack.empty()) return cf_make_string(rl->mode_stack.back());
    return rl->is_main ? cf_make_string(kDefaultMode) : nullptr;  // the main thread runs -[NSApplication run]
}

int32_t run_in_mode(const std::string& mode, double seconds, bool return_after_source) {
    RunLoopObj* rl = current_run_loop();
    if (!rl->is_main) {
        std::lock_guard lock(rl->mtx);
        bool any = false;
        for (auto& [s, m] : rl->sources) any = any || mode_matches(m, mode);
        if (!any) return kRunFinished;
    }
    using clock = std::chrono::steady_clock;
    const double secs = std::isfinite(seconds) ? std::clamp(seconds, 0.0, 1.0e7) : 1.0e7;
    const auto deadline = clock::now() + std::chrono::microseconds(static_cast<int64_t>(secs * 1e6));
    {
        std::lock_guard lock(rl->mtx);
        rl->mode_stack.push_back(mode);
    }
    int32_t result = kRunTimedOut;
    for (;;) {
        int handled = 0;
        if (rl->is_main) {
            const uint64_t before = g_main_handled.load(std::memory_order_relaxed);
            main_run_loop_tick();  // its extra tick performs this mode's sources
            handled = static_cast<int>(g_main_handled.load(std::memory_order_relaxed) - before);
        } else {
            handled = perform_signaled(rl, mode, return_after_source);
        }
        if (handled > 0 && return_after_source) {
            result = kRunHandledSource;
            break;
        }
        const auto now = clock::now();
        if (now >= deadline) break;
        const auto left_ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        if (rl->is_main) {
            main_run_loop_wait(std::max<int64_t>(1, std::min<int64_t>(left_ms, 50)));
        } else {
            std::unique_lock lock(rl->mtx);
            rl->cv.wait_until(lock, std::min(deadline, now + std::chrono::milliseconds(100)),
                              [&] { return rl->woken || any_signaled_locked(rl, mode); });
            rl->woken = false;
        }
    }
    {
        std::lock_guard lock(rl->mtx);
        rl->mode_stack.pop_back();
    }
    return result;
}
int32_t ue4_cf_runloop_run_in_mode(void* mode_obj, double seconds, bool return_after_source) {
    return run_in_mode(mode_obj ? cf_string_utf8(mode_obj) : kDefaultMode, seconds, return_after_source);
}

// NSRunLoop: the CFRunLoop objects are of class NSRunLoop (-getCFRunLoop answers self).
void* nsrl_current(objc::ObjcClass*, objc::SEL) { return current_run_loop(); }
void* nsrl_main(objc::ObjcClass*, objc::SEL) { return g_main_rl; }
void* nsrl_get_cf(objc::ObjcObject* self, objc::SEL) { return self; }
constexpr double kCfAbsoluteEpochOffset = 978307200.0;  // 2001-01-01 in Unix time
double cf_absolute_now() {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<double>(ts.tv_sec) + ts.tv_nsec / 1e9 - kCfAbsoluteEpochOffset;
}
bool nsrl_run_mode_before_date(objc::ObjcObject* self, objc::SEL, void* mode, void* date) {
    double secs = 0.0;
    if (date) {
        struct NSDateObj : objc::ObjcObject {
            double abs_time;
        };
        secs = static_cast<NSDateObj*>(date)->abs_time - cf_absolute_now();
    }
    if (self != current_run_loop()) UE4_ONCE("-[NSRunLoop runMode:beforeDate:]", "run loop of another thread");
    return run_in_mode(mode ? cf_string_utf8(mode) : kDefaultMode, secs, true) != kRunFinished;
}
void nsrl_run(objc::ObjcObject*, objc::SEL) {
    for (;;) {
        if (run_in_mode(kDefaultMode, 1.0e7, false) == kRunFinished) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}
void* nsrl_current_mode(objc::ObjcObject* self, objc::SEL) { return ue4_cf_runloop_copy_current_mode(self); }

// NSThread: state in a side table (a guest subclass, FCocoaGameThread, lays its ivars out after Apple's NSThread).
struct ThreadInfo {
    void* target = nullptr;
    objc::SEL selector = nullptr;
    void* argument = nullptr;
    size_t stack_size = 0;
    std::string name;
    std::atomic<bool> cancelled{false}, started{false}, finished{false};
    bool is_main = false;
};
objc::ObjcClass* g_cls_nsthread = nullptr;
std::mutex g_thread_mtx;
std::unordered_map<const void*, ThreadInfo*> g_thread_infos;
objc::ObjcObject* g_main_nsthread = nullptr;
thread_local objc::ObjcObject* t_current_nsthread = nullptr;

ThreadInfo* thread_info(const void* self) {
    std::lock_guard lock(g_thread_mtx);
    ThreadInfo*& info = g_thread_infos[self];
    if (!info) info = new ThreadInfo();
    return info;
}
objc::ObjcObject* current_nsthread() {
    if (t_current_nsthread) return t_current_nsthread;
    if (on_main_thread()) {
        if (!g_main_nsthread) {
            g_main_nsthread = objc::alloc_object(g_cls_nsthread, sizeof(objc::ObjcObject));
            ThreadInfo* i = thread_info(g_main_nsthread);
            i->is_main = true;
            i->name = "main";
            i->started = true;
        }
        t_current_nsthread = g_main_nsthread;
    } else {
        t_current_nsthread = objc::alloc_object(g_cls_nsthread, sizeof(objc::ObjcObject));
        thread_info(t_current_nsthread)->started = true;
    }
    return t_current_nsthread;
}
void* nsthread_current(objc::ObjcClass*, objc::SEL) { return current_nsthread(); }
void* nsthread_main_thread(objc::ObjcClass*, objc::SEL) {
    if (!g_main_nsthread) {
        g_main_nsthread = objc::alloc_object(g_cls_nsthread, sizeof(objc::ObjcObject));
        ThreadInfo* i = thread_info(g_main_nsthread);
        i->is_main = true;
        i->name = "main";
        i->started = true;
    }
    return g_main_nsthread;
}
bool nsthread_cls_is_main(objc::ObjcClass*, objc::SEL) { return on_main_thread(); }
bool nsthread_is_main(objc::ObjcObject* self, objc::SEL) { return thread_info(self)->is_main; }
void* nsthread_init(objc::ObjcObject* self, objc::SEL) {
    if (self) thread_info(self);
    return self;
}
void* nsthread_init_target(objc::ObjcObject* self, objc::SEL, void* target, objc::SEL sel, void* arg) {
    if (!self) return nullptr;
    ThreadInfo* i = thread_info(self);
    i->target = target;
    i->selector = sel;
    i->argument = arg;
    objc::retain_object(static_cast<objc::ObjcObject*>(target));
    objc::retain_object(static_cast<objc::ObjcObject*>(arg));
    return self;
}
void nsthread_set_stack_size(objc::ObjcObject* self, objc::SEL, uint64_t size) { thread_info(self)->stack_size = size; }
uint64_t nsthread_stack_size(objc::ObjcObject* self, objc::SEL) {
    const size_t s = thread_info(self)->stack_size;
    return s ? s : 512 * 1024;
}
void nsthread_set_name(objc::ObjcObject* self, objc::SEL, void* name) {
    ThreadInfo* i = thread_info(self);
    i->name = name ? cf_string_utf8(name) : "";
    if (self == t_current_nsthread && !i->name.empty()) {
        char n[16];
        std::snprintf(n, sizeof(n), "%s", i->name.c_str());
        pthread_setname_np(pthread_self(), n);
    }
}
void* nsthread_name(objc::ObjcObject* self, objc::SEL) { return cf_make_string(thread_info(self)->name); }
void nsthread_cancel(objc::ObjcObject* self, objc::SEL) { thread_info(self)->cancelled = true; }
bool nsthread_is_cancelled(objc::ObjcObject* self, objc::SEL) { return thread_info(self)->cancelled; }
bool nsthread_is_finished(objc::ObjcObject* self, objc::SEL) { return thread_info(self)->finished; }
bool nsthread_is_executing(objc::ObjcObject* self, objc::SEL) {
    ThreadInfo* i = thread_info(self);
    return i->started && !i->finished;
}
// -[NSThread main]: the target / selector given at init (a subclass overrides it and calls super).
void nsthread_main(objc::ObjcObject* self, objc::SEL) {
    ThreadInfo* i = thread_info(self);
    if (i->target && i->selector) msg<void>(i->target, i->selector, i->argument);
}
void* nsthread_entry(void* arg) {
    auto* self = static_cast<objc::ObjcObject*>(arg);
    t_current_nsthread = self;
    ThreadInfo* i = thread_info(self);
    if (!i->name.empty()) {
        char n[16];
        std::snprintf(n, sizeof(n), "%s", i->name.c_str());
        pthread_setname_np(pthread_self(), n);
    }
    MLR_LOGI(kTag, "NSThread %p (class %s, '%s') running -main on tid %d", static_cast<void*>(self),
             (objc::object_class(self) && objc::object_class(self)->name) ? objc::object_class(self)->name : "?",
             i->name.c_str(), static_cast<int>(gettid()));
    {
        objc::AutoreleasePoolScope pool;
        msg<void>(self, "main");
    }
    i->finished = true;
    MLR_LOGI(kTag, "NSThread %p finished -main", static_cast<void*>(self));
    objc::release_object(self);
    return nullptr;
}
void nsthread_start(objc::ObjcObject* self, objc::SEL) {
    ThreadInfo* i = thread_info(self);
    if (i->started.exchange(true)) return;
    objc::retain_object(self);
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    size_t stack = i->stack_size ? i->stack_size : 8u << 20;
    stack = std::max<size_t>(stack, 1u << 20);
    stack = (stack + 0xffff) & ~static_cast<size_t>(0xffff);
    pthread_attr_setstacksize(&attr, stack);
    pthread_t t{};
    const int rc = pthread_create(&t, &attr, &nsthread_entry, self);
    pthread_attr_destroy(&attr);
    MLR_LOGI(kTag, "-[NSThread start] %p (class %s, stack %zu KiB) -> rc %d", static_cast<void*>(self),
             (objc::object_class(self) && objc::object_class(self)->name) ? objc::object_class(self)->name : "?",
             stack / 1024, rc);
    if (rc != 0) {
        i->started = false;
        objc::release_object(self);
    }
}
void nsthread_detach_new(objc::ObjcClass*, objc::SEL, objc::SEL sel, void* target, void* arg) {
    objc::ObjcObject* t = objc::alloc_object(g_cls_nsthread, sizeof(objc::ObjcObject));
    nsthread_init_target(t, nullptr, target, sel, arg);
    nsthread_start(t, nullptr);
}
void nsthread_sleep(objc::ObjcClass*, objc::SEL, double secs) {
    if (secs > 0) std::this_thread::sleep_for(std::chrono::microseconds(static_cast<int64_t>(secs * 1e6)));
}

// =====================================================================================================================
// CoreFoundation: CFBundle, CFLocale, CFUUID, CFURL
// =====================================================================================================================
void* main_bundle() {
    objc::ObjcClass* cls = objc::lookup_class("NSBundle");
    return cls ? msg(cls, "mainBundle") : nullptr;
}
std::string bundle_dir() {
    void* b = main_bundle();
    void* p = b ? msg(b, "bundlePath") : nullptr;
    return p ? cf_string_utf8(p) : std::string();
}
// Top-level <key>/<string> pairs of Contents/Info.plist (XML, as the game ships it).
const std::unordered_map<std::string, std::string>& info_plist() {
    static const std::unordered_map<std::string, std::string> s_map = [] {
        std::unordered_map<std::string, std::string> m;
        const std::string path = bundle_dir() + "/Contents/Info.plist";
        std::ifstream f(path);
        if (!f) {
            MLR_LOGW(kTag, "Info.plist not readable at %s: CFBundle / NSBundle info keys answer nil", path.c_str());
            return m;
        }
        std::stringstream ss;
        ss << f.rdbuf();
        const std::string text = ss.str();
        static const std::regex re(R"(<key>([^<]*)</key>\s*<string>([^<]*)</string>)");
        for (auto it = std::sregex_iterator(text.begin(), text.end(), re); it != std::sregex_iterator(); ++it) {
            m.emplace((*it)[1].str(), (*it)[2].str());
        }
        MLR_LOGI(kTag, "Info.plist: %zu string keys (CFBundleIdentifier '%s', CFBundleShortVersionString '%s')",
                 m.size(), m.count("CFBundleIdentifier") ? m.at("CFBundleIdentifier").c_str() : "",
                 m.count("CFBundleShortVersionString") ? m.at("CFBundleShortVersionString").c_str() : "");
        return m;
    }();
    return s_map;
}
void* info_value(void* key) {
    if (!key) return nullptr;
    const auto& m = info_plist();
    auto it = m.find(cf_string_utf8(key));
    return it == m.end() ? nullptr : cf_make_string(it->second);
}
void* nsbundle_object_for_info_key(objc::ObjcObject*, objc::SEL, void* key) { return info_value(key); }
void* nsbundle_info_dictionary(objc::ObjcObject*, objc::SEL) {
    static void* s_dict = [] {
        std::vector<const void*> keys, vals;
        for (const auto& [k, v] : info_plist()) {
            keys.push_back(cf_make_string(k));
            vals.push_back(cf_make_string(v));
        }
        return g_cf_dict_create ? g_cf_dict_create(nullptr, keys.data(), vals.data(), static_cast<long>(keys.size()),
                                                   nullptr, nullptr)
                                : nullptr;
    }();
    return s_dict;
}
void* resource_path_for(void* name, void* type, void* subdir) {
    std::string file = name ? cf_string_utf8(name) : "";
    const std::string ext = type ? cf_string_utf8(type) : "";
    if (!ext.empty()) file += (ext[0] == '.' ? "" : ".") + ext;
    std::string dir = bundle_dir() + "/Contents/Resources";
    if (subdir) dir += "/" + cf_string_utf8(subdir);
    const std::string path = dir + "/" + file;
    if (::access(path.c_str(), F_OK) != 0) return nullptr;
    return cf_make_string(path);
}
void* nsbundle_path_for_resource(objc::ObjcObject*, objc::SEL, void* name, void* type) {
    return resource_path_for(name, type, nullptr);
}
void* nsbundle_path_for_resource_dir(objc::ObjcObject*, objc::SEL, void* name, void* type, void* dir) {
    return resource_path_for(name, type, dir);
}
void* path_to_url(void* path) {
    objc::ObjcClass* url_cls = objc::lookup_class("NSURL");
    return (path && url_cls) ? msg(url_cls, "fileURLWithPath:", path) : nullptr;
}

void* ue4_cf_bundle_get_main() { return main_bundle(); }
void* ue4_cf_bundle_get_info_value(void*, void* key) { return info_value(key); }
void* ue4_cf_bundle_copy_resource_url(void*, void* name, void* type, void* subdir) {
    return path_to_url(resource_path_for(name, type, subdir));
}
void* ue4_cf_bundle_create(void*, void* url) {
    MLR_LOGW(kTag, "CFBundleCreate(%s) from %s: other bundles are not supported (NULL)",
             url ? cf_string_utf8(msg(url, "path")).c_str() : "(null)", caller_text(__builtin_return_address(0)).c_str());
    return nullptr;
}
void* ue4_cf_bundle_get_function(void*, void* name) {
    MLR_LOGW(kTag, "CFBundleGetFunctionPointerForName('%s') from %s: NULL", name ? cf_string_utf8(name).c_str() : "",
             caller_text(__builtin_return_address(0)).c_str());
    return nullptr;
}
void* ue4_cf_url_copy_file_system_path(void* url, long) {
    if (!url) return nullptr;
    void* p = msg(url, "path");
    if (p) objc::retain_object(static_cast<objc::ObjcObject*>(p));
    return p;
}

void* g_locale = nullptr;
void* ue4_cf_locale_copy_current() {
    if (!g_locale) g_locale = make_opaque();
    objc::retain_object(static_cast<objc::ObjcObject*>(g_locale));
    return g_locale;
}
void* ue4_cf_locale_get_value(void*, void* key) {
    const std::string k = key ? cf_string_utf8(key) : "";
    static std::unordered_map<std::string, void*> s_cache;
    static std::mutex s_mtx;
    std::lock_guard lock(s_mtx);
    void*& v = s_cache[k];
    if (v) return v;
    if (k.find("LanguageCode") != std::string::npos) v = cf_make_string("en");
    else if (k.find("CountryCode") != std::string::npos) v = cf_make_string("US");
    else if (k.find("Identifier") != std::string::npos) v = cf_make_string("en_US");
    else if (k.find("DecimalSeparator") != std::string::npos) v = cf_make_string(".");
    else if (k.find("GroupingSeparator") != std::string::npos) v = cf_make_string(",");
    else if (k.find("CurrencyCode") != std::string::npos) v = cf_make_string("USD");
    else if (k.find("UsesMetric") != std::string::npos) v = nullptr;
    else {
        MLR_LOGW(kTag, "CFLocaleGetValue('%s'): not known here (NULL)", k.c_str());
        return nullptr;
    }
    return v;
}

struct CfUuidObj : objc::ObjcObject {
    uint8_t bytes[16];
};
void* ue4_cf_uuid_create(void*) {
    auto* u = static_cast<CfUuidObj*>(objc::alloc_object(g_cls_opaque, sizeof(CfUuidObj)));
    ue4_uuid_generate(u->bytes);
    return u;
}
struct CfUuidBytes {
    uint8_t b[16];
};
CfUuidBytes ue4_cf_uuid_get_bytes(void* uuid) {
    CfUuidBytes r{};
    if (uuid) std::memcpy(r.b, static_cast<CfUuidObj*>(uuid)->bytes, 16);
    return r;
}

// =====================================================================================================================
// Foundation / AppKit functions
// =====================================================================================================================
struct NSRectD {
    double x, y, w, h;
};
bool ue4_ns_contains_rect(NSRectD a, NSRectD b) {
    return b.w > 0 && b.h > 0 && a.x <= b.x && a.y <= b.y && a.x + a.w >= b.x + b.w && a.y + a.h >= b.y + b.h;
}
bool ue4_ns_equal_rects(NSRectD a, NSRectD b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }
NSRectD ue4_ns_intersection_rect(NSRectD a, NSRectD b) {
    const double x0 = std::max(a.x, b.x), y0 = std::max(a.y, b.y);
    const double x1 = std::min(a.x + a.w, b.x + b.w), y1 = std::min(a.y + a.h, b.y + b.h);
    if (x1 <= x0 || y1 <= y0) return NSRectD{0, 0, 0, 0};
    return NSRectD{x0, y0, x1 - x0, y1 - y0};
}
NSRectD ue4_ns_union_rect(NSRectD a, NSRectD b) {
    if (a.w <= 0 || a.h <= 0) return b;
    if (b.w <= 0 || b.h <= 0) return a;
    const double x0 = std::min(a.x, b.x), y0 = std::min(a.y, b.y);
    const double x1 = std::max(a.x + a.w, b.x + b.w), y1 = std::max(a.y + a.h, b.y + b.h);
    return NSRectD{x0, y0, x1 - x0, y1 - y0};
}
std::string home_dir() {
    const char* h = getenv("HOME");
    return h ? h : "/data/local/tmp";
}
void* ue4_ns_home_directory() { return cf_make_string(home_dir()); }
void* ue4_ns_user_name() { return cf_make_string("player"); }
void* ue4_ns_string_from_selector(objc::SEL sel) { return sel ? cf_make_string(sel) : nullptr; }
void (*g_uncaught_handler)(void*) = nullptr;
void ue4_ns_set_uncaught_exception_handler(void (*fn)(void*)) { g_uncaught_handler = fn; }
// NSSearchPathForDirectoriesInDomains(directory, domainMask, expandTilde): the user domain under HOME.
void* ue4_ns_search_path(uint64_t dir, uint64_t, bool) {
    const std::string home = home_dir();
    std::string path;
    switch (dir) {
        case 5: path = home + "/Library"; break;                          // NSLibraryDirectory
        case 9: path = home + "/Documents"; break;                        // NSDocumentDirectory
        case 12: path = home + "/Desktop"; break;                         // NSDesktopDirectory
        case 13: path = home + "/Library/Caches"; break;                  // NSCachesDirectory
        case 14: path = home + "/Library/Application Support"; break;     // NSApplicationSupportDirectory
        case 15: path = home + "/Downloads"; break;                       // NSDownloadsDirectory
        case 99: path = home + "/Library/Caches/TemporaryItems"; break;  // NSItemReplacementDirectory
        default:
            MLR_LOGW(kTag, "NSSearchPathForDirectoriesInDomains(%llu): not mapped, answers HOME",
                     static_cast<unsigned long long>(dir));
            path = home;
    }
    return make_array({cf_make_string(path)});
}
void ue4_ns_accessibility_noop(void*, void*) {}
void ue4_ns_accessibility_noop3(void*, void*, void*) {}
void* ue4_ns_accessibility_role_description(void*, void*) { return cf_make_string(""); }
long ue4_ns_run_informational_alert_panel(void* title, void* fmt, void*, void*, void*) {
    MLR_LOGW(kTag, "NSRunInformationalAlertPanel('%s': '%s') from %s: logged, answers the default button",
             title ? cf_string_utf8(title).c_str() : "", fmt ? cf_string_utf8(fmt).c_str() : "",
             caller_text(__builtin_return_address(0)).c_str());
    return 1;
}

// =====================================================================================================================
// CoreGraphics
// =====================================================================================================================
int ue4_cg_acquire_fade(float, uint32_t* token) {
    if (token) *token = 1;
    return 0;
}
int ue4_cg_ok1(uint32_t) { return 0; }
int ue4_cg_display_fade(uint32_t, float, float, float, float, float, float, int) { return 0; }
void* ue4_cg_color_create(void*, const double*) { return make_opaque(); }
void* ue4_cg_color_space_rgb() { return make_opaque(); }
bool ue4_cg_cursor_is_visible() { return cursor_mode() != kCursorLocked; }
void* ue4_cg_display_mode_retain(void* mode) {
    objc::retain_object(static_cast<objc::ObjcObject*>(mode));
    return mode;
}
int ue4_cg_register_reconfig(void*, void*) { return 0; }
struct CGSizeD {
    double w, h;
};
CGSizeD ue4_cg_display_screen_size(uint32_t) { return CGSizeD{527.0, 296.0}; }  // a 24" panel, in millimetres
int ue4_cg_display_set_mode(uint32_t display, void*, void*) {
    MLR_LOGI(kTag, "CGDisplaySetDisplayMode(display %u): accepted, the Android screen keeps its mode", display);
    return 0;
}
void* ue4_cg_null1(void*) { return nullptr; }
void* ue4_cg_null2(void*, uint32_t) { return nullptr; }
void* ue4_cg_session_dict() { return make_empty_dict(); }

// =====================================================================================================================
// CoreVideo: CVDisplayLink (UE4's frame pacer), CVMetalTextureCache / CVPixelBuffer (movie paths: not supported)
// =====================================================================================================================
struct CVTimeStampD {
    uint32_t version;
    int32_t video_time_scale;
    int64_t video_time;
    uint64_t host_time;
    double rate_scalar;
    int64_t video_refresh_period;
    uint8_t smpte[24];
    uint64_t flags;
    uint64_t reserved;
};
static_assert(sizeof(CVTimeStampD) == 80, "CVTimeStamp is 80 bytes");
using CVOutputCallback = int32_t (*)(void*, const CVTimeStampD*, const CVTimeStampD*, uint64_t, uint64_t*, void*);
struct DisplayLinkObj : objc::ObjcObject {
    std::atomic<CVOutputCallback> callback{nullptr};
    std::atomic<void*> context{nullptr};
    std::atomic<bool> running{false};
    uint32_t display = 1;
};
objc::ObjcClass* g_cls_display_link = nullptr;
double refresh_hz() {
    const float hz = get_display_config().refresh_hz;
    return hz >= 20.0f ? hz : 60.0;
}
int32_t ue4_cv_display_link_create(void** out) {
    if (!out) return -6661;  // kCVReturnInvalidArgument
    *out = objc::make_object<DisplayLinkObj>(g_cls_display_link);
    return 0;
}
int32_t ue4_cv_display_link_set_callback(void* link, CVOutputCallback cb, void* ctx) {
    if (!link) return -6661;
    auto* l = static_cast<DisplayLinkObj*>(link);
    l->context.store(ctx);
    l->callback.store(cb);
    return 0;
}
int32_t ue4_cv_display_link_start(void* link) {
    if (!link) return -6661;
    auto* l = static_cast<DisplayLinkObj*>(link);
    if (l->running.exchange(true)) return 0;
    objc::retain_object(l);
    MLR_LOGI(kTag, "CVDisplayLinkStart(%p): callback %p at %.1f Hz", link, reinterpret_cast<void*>(l->callback.load()),
             refresh_hz());
    std::thread([l] {
        pthread_setname_np(pthread_self(), "CVDisplayLink");
        using clock = std::chrono::steady_clock;
        auto next = clock::now();
        int64_t frame = 0;
        while (l->running.load(std::memory_order_relaxed)) {
            const double hz = refresh_hz();
            const auto period = std::chrono::nanoseconds(static_cast<int64_t>(1e9 / hz));
            next += period;
            const auto now = clock::now();
            if (next < now) next = now + period;
            std::this_thread::sleep_until(next);
            CVOutputCallback cb = l->callback.load();
            if (!cb) continue;
            ++frame;
            CVTimeStampD t_now{}, t_out{};
            for (CVTimeStampD* t : {&t_now, &t_out}) {
                t->video_time_scale = 1000000000;
                t->video_refresh_period = period.count();
                t->rate_scalar = 1.0;
                t->flags = 0x1 | 0x2 | 0x8 | 0x10;  // video time, host time, rate scalar, refresh period valid
            }
            t_now.host_time = darwin_mach_absolute_time();
            t_now.video_time = frame * period.count();
            t_out.host_time = t_now.host_time + static_cast<uint64_t>(period.count());
            t_out.video_time = (frame + 1) * period.count();
            uint64_t flags_out = 0;
            objc::AutoreleasePoolScope pool;
            cb(l, &t_now, &t_out, 0, &flags_out, l->context.load());
        }
        objc::release_object(l);
    }).detach();
    return 0;
}
int32_t ue4_cv_display_link_stop(void* link) {
    if (link) static_cast<DisplayLinkObj*>(link)->running.store(false);
    return 0;
}
double ue4_cv_display_link_period(void*) { return 1.0 / refresh_hz(); }
uint32_t ue4_cv_display_link_get_display(void* link) { return link ? static_cast<DisplayLinkObj*>(link)->display : 0; }
int32_t ue4_cv_display_link_set_display(void* link, uint32_t d) {
    if (link) static_cast<DisplayLinkObj*>(link)->display = d;
    return 0;
}
int32_t ue4_cv_texture_cache_create(void*, void*, void*, void*, void** out) {
    if (out) *out = nullptr;
    UE4_ONCE("CVMetalTextureCacheCreate", "not supported (kCVReturnUnsupported)");
    return -6668;
}
int32_t ue4_cv_texture_from_image(void*, void*, void*, void*, int, size_t, size_t, size_t, void** out) {
    if (out) *out = nullptr;
    return -6668;
}
void* ue4_cv_null1(void*) { return nullptr; }
size_t ue4_cv_zero1(void*) { return 0; }
size_t ue4_cv_zero2(void*, size_t) { return 0; }
bool ue4_cv_false1(void*) { return false; }
void ue4_cv_release(void* obj) { objc::release_object(static_cast<objc::ObjcObject*>(obj)); }

// =====================================================================================================================
// IOKit: HID manager without devices, power management, registry (errors)
// =====================================================================================================================
constexpr int32_t kIOReturnError = static_cast<int32_t>(0xE00002BC);
void* ue4_iohid_manager_create(void*, uint32_t) {
    MLR_LOGI(kTag, "IOHIDManagerCreate: HID manager without devices (controllers come through GameController)");
    return make_opaque();
}
int32_t ue4_io_ok2(void*, uint32_t) { return 0; }
void ue4_io_void3(void*, void*, void*) {}
void ue4_io_void2(void*, void*) {}
void* ue4_io_null1(void*) { return nullptr; }
void* ue4_io_null2(void*, void*) { return nullptr; }
void* ue4_io_null3(void*, void*, uint32_t) { return nullptr; }
int32_t ue4_io_value_get(void*, void*, void** out) {
    if (out) *out = nullptr;
    return kIOReturnError;
}
long ue4_io_zero1(void*) { return 0; }
int32_t ue4_iohid_accel(void*, void*, double* out) {
    if (out) *out = 0.0;
    return kIOReturnError;
}
int32_t ue4_iohid_set_accel(void*, void*, double) { return kIOReturnError; }
int32_t ue4_io_master_port(uint32_t, uint32_t* out) {
    if (out) *out = 0x0c03;
    return 0;
}
int32_t ue4_iopm_assertion_create(void* type, uint32_t, void* name, uint32_t* id) {
    static std::atomic<uint32_t> s_next{1};
    if (id) *id = s_next.fetch_add(1);
    MLR_LOGI(kTag, "IOPMAssertionCreateWithName(%s, '%s'): accepted", type ? cf_string_utf8(type).c_str() : "",
             name ? cf_string_utf8(name).c_str() : "");
    return 0;
}
int32_t ue4_iopm_assertion_release(uint32_t) { return 0; }
void* ue4_iops_copy_info() { return make_empty_dict(); }
void* ue4_iops_copy_list(void*) { return make_array({}); }
void* ue4_iops_get_description(void*, void*) { return nullptr; }
// --- A two-entry IORegistry: the GPU of an Apple-silicon Mac --------------------------------------------------------
// FMacPlatformGPUManager (behind FMacPlatformMisc::GetGPUDescriptors) lists IOServiceMatching("AppleARMIODevice"),
// keeps the entry whose "device_type" data starts with "sgx", walks its IOService children for the one whose
// IOMatchCategory is "IOAccelerator" and reads CFBundleIdentifier, vendor-id, MetalPluginName, IOGLBundleName and
// model from it (disassembly of LiesofP 1.5.0 at 0x1019eb248 / 0x1019eb590). FMetalDynamicRHI indexes that array
// without a check, so an empty registry is a crash in its constructor. The values are those of an M1 Mac (the only
// GPU family the Mac build supports); the Vulkan device behind Metal is the phone's.
constexpr uint32_t kIoGpuEntry = 0x5001;   // AppleARMIODevice "sgx"
constexpr uint32_t kIoAccelEntry = 0x5002; // its IOAccelerator child (AGXAcceleratorG13G)
constexpr uint64_t kIoAccelRegistryId = 0x100000a1cULL;
void* (*g_cf_data_create)(void*, const uint8_t*, long) = nullptr;
const void* (*g_cf_dict_get_value)(const void*, const void*) = nullptr;
std::mutex g_io_mtx;
struct IoIterator {
    std::vector<uint32_t> items;
    size_t pos = 0;
};
std::unordered_map<uint32_t, IoIterator> g_io_iterators;  // guarded by g_io_mtx
uint32_t g_io_next_iterator = 0x6001;

uint32_t io_make_iterator(std::vector<uint32_t> items) {
    std::lock_guard<std::mutex> lock(g_io_mtx);
    const uint32_t h = g_io_next_iterator++;
    g_io_iterators[h] = IoIterator{std::move(items), 0};
    return h;
}
void* io_make_dict(const std::vector<std::pair<const char*, void*>>& entries) {
    if (!g_cf_dict_create) return nullptr;
    std::vector<void*> keys;
    std::vector<void*> vals;
    for (const auto& [k, v] : entries) {
        if (!v) continue;
        keys.push_back(cf_make_string(k));
        vals.push_back(v);
    }
    return g_cf_dict_create(nullptr, const_cast<const void**>(keys.data()), const_cast<const void**>(vals.data()),
                            static_cast<long>(keys.size()), nullptr, nullptr);
}
void* io_data(const void* bytes, size_t len) {
    return g_cf_data_create ? g_cf_data_create(nullptr, static_cast<const uint8_t*>(bytes), static_cast<long>(len))
                            : nullptr;
}
// The properties of one entry (a new dictionary per call: the caller owns and releases it).
void* io_entry_properties(uint32_t entry) {
    if (entry == kIoGpuEntry) {
        static const char kSgx[] = "sgx";
        return io_make_dict({{"device_type", io_data(kSgx, sizeof(kSgx))}, {"name", io_data("gpu", 4)}});
    }
    if (entry == kIoAccelEntry) {
        const uint32_t vendor = 0x106b;  // Apple
        return io_make_dict({{"IOMatchCategory", cf_make_string("IOAccelerator")},
                             {"IOClass", cf_make_string("AGXAcceleratorG13G")},
                             {"CFBundleIdentifier", cf_make_string("com.apple.AGXG13G")},
                             {"vendor-id", io_data(&vendor, sizeof(vendor))},
                             {"MetalPluginName", cf_make_string("AGXMetalG13G")},
                             {"model", cf_make_string("Apple M1")}});
    }
    return nullptr;
}
void* ue4_io_service_matching(const char* name) {
    return io_make_dict({{"IOProviderClass", cf_make_string(name ? name : "")}});
}
int32_t ue4_io_service_get_matching_services(uint32_t, void* matching, uint32_t* it) {
    const void* cls = (matching && g_cf_dict_get_value) ? g_cf_dict_get_value(matching, cf_make_string("IOProviderClass")) : nullptr;
    const std::string name = cls ? cf_string_utf8(cls) : std::string();
    std::vector<uint32_t> items;
    if (name == "AppleARMIODevice") items.push_back(kIoGpuEntry);
    MLR_LOGI(kTag, "IOServiceGetMatchingServices(%s): %zu entr%s", name.c_str(), items.size(),
             items.size() == 1 ? "y" : "ies");
    if (it) *it = io_make_iterator(std::move(items));
    return 0;
}
uint32_t ue4_io_iterator_next(uint32_t it) {
    std::lock_guard<std::mutex> lock(g_io_mtx);
    auto found = g_io_iterators.find(it);
    if (found == g_io_iterators.end() || found->second.pos >= found->second.items.size()) return 0;
    return found->second.items[found->second.pos++];
}
int32_t ue4_io_object_release(uint32_t obj) {
    std::lock_guard<std::mutex> lock(g_io_mtx);
    g_io_iterators.erase(obj);
    return 0;
}
int32_t ue4_io_registry_create_properties(uint32_t entry, void** props, void*, uint32_t) {
    void* d = io_entry_properties(entry);
    if (props) *props = d;
    return d ? 0 : kIOReturnError;
}
int32_t ue4_io_registry_child_iterator(uint32_t entry, const char*, uint32_t* it) {
    std::vector<uint32_t> items;
    if (entry == kIoGpuEntry) items.push_back(kIoAccelEntry);
    if (it) *it = io_make_iterator(std::move(items));
    return 0;
}
void* ue4_io_registry_search_property(uint32_t entry, const char*, void* key, void*, uint32_t) {
    void* d = io_entry_properties(entry);
    if (!d || !key) return nullptr;
    void* v = g_cf_dict_get_value ? const_cast<void*>(g_cf_dict_get_value(d, key)) : nullptr;
    if (v) objc::retain_object(static_cast<objc::ObjcObject*>(v));  // a Copy-rule result
    objc::release_object(static_cast<objc::ObjcObject*>(d));
    return v;
}
int32_t ue4_io_registry_entry_id(uint32_t entry, uint64_t* id) {
    const bool known = entry == kIoGpuEntry || entry == kIoAccelEntry;
    if (id) *id = !known ? 0 : (entry == kIoAccelEntry ? kIoAccelRegistryId : kIoAccelRegistryId - 1);
    return known ? 0 : kIOReturnError;
}
int32_t ue4_io_service_open(uint32_t, uint32_t, uint32_t, uint32_t* connect) {
    if (connect) *connect = 0;
    UE4_ONCE("IOServiceOpen", "no IOKit services here (kIOReturnError)");
    return kIOReturnError;
}

// =====================================================================================================================
// Carbon / CoreServices: keyboard layout
// =====================================================================================================================
void* ue4_tis_copy_current_layout() { return make_opaque(); }
void* ue4_tis_get_property(void*, void* key) {
    UE4_ONCE("TISGetInputSourceProperty", "no keyboard layout data here (NULL)");
    (void)key;
    return nullptr;
}
uint8_t ue4_lm_get_kbd_type() { return 40; }  // ANSI
int32_t ue4_uc_key_translate(const void*, uint16_t, uint16_t, uint32_t, uint32_t, uint32_t, uint32_t* dead_key_state,
                             unsigned long, unsigned long* actual_length, uint16_t*) {
    if (dead_key_state) *dead_key_state = 0;
    if (actual_length) *actual_length = 0;
    return -50;  // paramErr: no layout
}

// =====================================================================================================================
// CoreMedia / MediaToolbox / Security / AudioToolbox / CoreAudio
// =====================================================================================================================
struct CMTimeD {
    int64_t value;
    int32_t timescale;
    uint32_t flags;
    int64_t epoch;
};
static_assert(sizeof(CMTimeD) == 24);
CMTimeD ue4_cm_time_make_with_seconds(double seconds, int32_t timescale) {
    CMTimeD t{};
    if (timescale <= 0) timescale = 600;
    if (!std::isfinite(seconds)) {
        t.flags = std::isnan(seconds) ? 0 : (seconds > 0 ? 0x5 : 0x9);  // invalid, +inf, -inf
        return t;
    }
    t.value = static_cast<int64_t>(std::llround(seconds * timescale));
    t.timescale = timescale;
    t.flags = 1;  // kCMTimeFlags_Valid
    return t;
}
double ue4_cm_time_get_seconds(CMTimeD t) {
    if (!(t.flags & 1)) return NAN;
    if (t.flags & 0x4) return INFINITY;
    if (t.flags & 0x8) return -INFINITY;
    return t.timescale ? static_cast<double>(t.value) / t.timescale : 0.0;
}
void* ue4_cm_null1(void*) { return nullptr; }
uint32_t ue4_cm_zero1(void*) { return 0; }
int32_t ue4_mt_tap_create(void*, void*, uint32_t, void** out) {
    if (out) *out = nullptr;
    UE4_ONCE("MTAudioProcessingTapCreate", "not supported (error)");
    return -50;
}
int32_t ue4_mt_tap_get_source_audio(void*, long, void*, void*, void*, void*) { return -50; }
void* ue4_mt_tap_get_storage(void*) { return nullptr; }

constexpr int32_t kErrSecCSUnimplemented = -67072;
int32_t ue4_sec_code_create(void*, uint32_t, void** out) {
    if (out) *out = nullptr;
    UE4_ONCE("SecStaticCodeCreateWithPath / SecRequirementCreateWithString", "code signing is not available here");
    return kErrSecCSUnimplemented;
}
int32_t ue4_sec_check_validity(void*, uint32_t, void*, void** errors) {
    if (errors) *errors = nullptr;
    return kErrSecCSUnimplemented;
}
void* ue4_sec_null1(void*) { return nullptr; }
void* ue4_sec_null2(void*, void** error) {
    if (error) *error = nullptr;
    return nullptr;
}
void* ue4_sec_policy_basic() { return make_opaque(); }
int32_t ue4_sec_trust_create(void*, void*, void** out) {
    if (out) *out = nullptr;
    return -25300;  // errSecItemNotFound
}
bool ue4_sec_trust_evaluate(void*, void** error) {
    if (error) *error = nullptr;
    return false;
}

constexpr int32_t kAudioUnspecifiedError = 0x77686174;  // 'what'
int32_t ue4_au_ok1(void*) { return 0; }
int32_t ue4_au_ok2(void*, int32_t) { return 0; }
int32_t ue4_au_ok3(void*, int32_t, uint32_t) { return 0; }
int32_t ue4_au_graph_update(void*, int32_t* out) {
    if (out) *out = 0;
    return 0;
}
void* ue4_audio_component_register(const void*, void*, uint32_t, void*) { return nullptr; }
int32_t ue4_audio_converter_new(const void*, const void*, void** out) {
    if (out) *out = nullptr;
    UE4_ONCE("AudioConverterNew", "not supported ('fmt?')");
    return 0x666d743f;  // 'fmt?'
}
int32_t ue4_audio_converter_fill(void*, void*, void*, uint32_t*, void*, void*) { return 0x666d743f; }
int32_t ue4_audio_unit_render(void*, uint32_t*, const void*, uint32_t, uint32_t, void*) { return -10867; }
int32_t ue4_audio_device_create_ioproc(uint32_t, void*, void*, void** out) {
    if (out) *out = nullptr;
    UE4_ONCE("AudioDeviceCreateIOProcID", "not supported (audio goes through the AudioUnit path)");
    return kAudioUnspecifiedError;
}
int32_t ue4_audio_device_ok2(uint32_t, void*) { return 0; }
bool ue4_audio_object_has_property(uint32_t, const void*) { return false; }
int32_t ue4_audio_object_listener(uint32_t, const void*, void*, void*) { return 0; }

// =====================================================================================================================
// Steam API (libsteam_api.dylib is never mapped): no Steam client, the game runs offline
// =====================================================================================================================
bool ue4_steam_restart_app(uint32_t appid) {
    MLR_LOGI(kTag, "SteamAPI_RestartAppIfNecessary(%u) -> false (no Steam client here)", appid);
    return false;
}
bool ue4_steam_init() {
    MLR_LOGI(kTag, "SteamAPI_Init -> false: Steam is not available, the game runs without it");
    return false;
}
void ue4_steam_void() {}
void ue4_steam_void2(void*, int) {}
void ue4_steam_void1(void*) {}
int32_t ue4_steam_zero() { return 0; }
bool ue4_steam_false4(uint32_t, uint16_t, uint16_t, int) { return false; }
void* ue4_steam_null2(int32_t, const char*) { return nullptr; }
void* ue4_steam_null1(const char*) { return nullptr; }
// SteamInternal_ContextInit: { void (*init)(void* ctx); uintptr_t counter; ctx }: the init runs once (it asks for the
// interfaces, which are all NULL here) and the context address is returned.
void* ue4_steam_context_init(void* data) {
    if (!data) return nullptr;
    auto* words = static_cast<uintptr_t*>(data);
    if (words[1] != 1) {
        words[1] = 1;
        if (words[0]) reinterpret_cast<void (*)(void*)>(words[0])(&words[2]);
    }
    return &words[2];
}

// UE4 keeps the text of a fatal error in GErrorHist (TCHAR = UTF-32 on Mac) and only NSLogs "Spinning after fatal
// error.." once a second after it (Shipping writes no log file). Logged once, from the game's exported globals.
// The globals are private (N_PEXT) in the shipped binary, so they are found by their address in the LiesofP 1.5.0
// symbol table (nlist: _GErrorHist 0x10638b5e0, _GErrorExceptionDescription 0x1063b4190) plus the image slide.
std::string read_tchar_global(const char* symbol, uint64_t vmaddr_1_5_0, size_t max_chars) {
    if (!g_dyld) return {};
    loader::LoadedImage* img = g_dyld->find_loaded(app_executable_name());
    if (!img) return {};
    const auto* p = static_cast<const uint32_t*>(g_dyld->lookup_symbol(img, symbol));
    if (!p) {
        const uintptr_t a = static_cast<uintptr_t>(vmaddr_1_5_0 + img->slide);
        if (a < img->span_start || a + max_chars * 4 > img->span_start + img->span_size) {
            return "<" + std::string(symbol) + " outside the image>";
        }
        p = reinterpret_cast<const uint32_t*>(a);
    }
    std::string out;
    // First bytes in hex, so the character width is visible in the log whatever it is.
    char hex[3 * 16 + 1] = {};
    const auto* raw = reinterpret_cast<const uint8_t*>(p);
    for (int i = 0; i < 16; ++i) snprintf(hex + i * 3, 4, "%02x ", raw[i]);
    MLR_LOGI(kTag, "%s at %p starts with: %s", symbol, static_cast<const void*>(p), hex);
    // Two ASCII characters in the first 32-bit word mean 2-byte TCHARs (UTF-16).
    const bool utf16 = (p[0] >> 16) != 0 && (p[0] >> 16) < 0x80 && (p[0] & 0xFFFF) < 0x80;
    const auto* p16 = reinterpret_cast<const uint16_t*>(p);
    for (size_t i = 0; i < max_chars && (utf16 ? p16[i] : p[i]); ++i) {
        const uint32_t c = utf16 ? p16[i] : p[i];
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += static_cast<char>(0xE0 | (c >> 12));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else {
            out += '?';
        }
    }
    return out;
}
void ue4_nslog_observer(const std::string& text) {
    static std::atomic<bool> s_reported{false};
    if (text.find("fatal error") == std::string::npos || s_reported.exchange(true)) return;
    const std::string hist = read_tchar_global("_GErrorHist", 0x10638b5e0ULL, 16384);
    const std::string desc = read_tchar_global("_GErrorExceptionDescription", 0x1063b4190ULL, 4096);
    MLR_LOGE(kTag, "UE4 fatal error. GErrorExceptionDescription: %s", desc.empty() ? "(empty)" : desc.c_str());
    // Line by line: the history holds the message and the call stack UE4 walked.
    size_t pos = 0;
    int lines = 0;
    while (pos < hist.size() && lines < 80) {
        size_t nl = hist.find('\n', pos);
        if (nl == std::string::npos) nl = hist.size();
        std::string line = hist.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) {
            MLR_LOGE(kTag, "UE4 GErrorHist: %s", line.c_str());
            ++lines;
        }
        pos = nl + 1;
    }
    if (hist.empty()) MLR_LOGE(kTag, "UE4 GErrorHist: (empty)");
    flush_log();
}

// --- AppKit pieces UE4's Mac application layer asks for (selectors from the device logs) ----------------------------
// NSBitmapImageRep with its own pixel buffer: FMacCursor::CreateCursorFromRGBABuffer makes one with
// initWithBitmapDataPlanes:NULL ..., copies the cursor PNG's pixels to -bitmapData and hands it to NSImage / NSCursor
// (cursors are not drawn on the phone: the touch scheme has no pointer). A nil -bitmapData was a crash in that copy.
struct Ue4BitmapRep : objc::ObjcObject {
    uint8_t* data;
    bool owns_data;
    uint64_t width;
    uint64_t height;
    uint64_t bytes_per_row;
    uint64_t bits_per_pixel;
    uint64_t samples_per_pixel;
};
struct Ue4Size {
    double w;
    double h;
};
void* ue4_bitmap_init_planes(Ue4BitmapRep* self, objc::SEL, uint8_t** planes, int64_t w, int64_t h, int64_t bps,
                             int64_t spp, bool /*has_alpha*/, bool is_planar, void* /*color_space*/,
                             uint64_t /*format*/, int64_t bytes_per_row, int64_t bits_per_pixel) {
    if (!self || w <= 0 || h <= 0 || w > 16384 || h > 16384 || bps <= 0 || spp <= 0) {
        MLR_LOGW(kTag, "-[NSBitmapImageRep initWithBitmapDataPlanes:...]: unsupported %lldx%lld bps=%lld spp=%lld "
                 "(answered nil)", static_cast<long long>(w), static_cast<long long>(h), static_cast<long long>(bps),
                 static_cast<long long>(spp));
        return nullptr;
    }
    if (is_planar) UE4_ONCE("NSBitmapImageRep planar", "planar bitmap reps are kept as one meshed buffer");
    self->width = static_cast<uint64_t>(w);
    self->height = static_cast<uint64_t>(h);
    self->samples_per_pixel = static_cast<uint64_t>(spp);
    self->bits_per_pixel = bits_per_pixel > 0 ? static_cast<uint64_t>(bits_per_pixel) : static_cast<uint64_t>(bps * spp);
    self->bytes_per_row = bytes_per_row > 0 ? static_cast<uint64_t>(bytes_per_row)
                                            : (self->width * self->bits_per_pixel + 7) / 8;
    if (planes && planes[0]) {
        self->data = planes[0];
        self->owns_data = false;
    } else {
        self->data = static_cast<uint8_t*>(calloc(self->height, self->bytes_per_row));
        self->owns_data = true;
    }
    objc::set_object_dtor(self, +[](objc::ObjcObject* o) {
        auto* rep = static_cast<Ue4BitmapRep*>(o);
        if (rep->owns_data) free(rep->data);
        rep->data = nullptr;
    });
    return self;
}

void register_ue4_appkit_extras(loader::SymbolResolver& resolver, objc::ObjcClass* nsobj) {
    objc::ObjcClass* rep = objc::lookup_class("NSBitmapImageRep");
    if (!rep) rep = objc::register_class("NSBitmapImageRep", nsobj, sizeof(Ue4BitmapRep));
    resolver.register_host_library_symbol("AppKit", "_OBJC_CLASS_$_NSBitmapImageRep", rep);
    resolver.register_host_library_symbol("AppKit", "_OBJC_METACLASS_$_NSBitmapImageRep", rep->isa);
    objc::register_method(rep, "initWithBitmapDataPlanes:pixelsWide:pixelsHigh:bitsPerSample:samplesPerPixel:hasAlpha:"
                          "isPlanar:colorSpaceName:bitmapFormat:bytesPerRow:bitsPerPixel:",
                          reinterpret_cast<objc::IMP>(&ue4_bitmap_init_planes));
    objc::register_method(rep, "initWithBitmapDataPlanes:pixelsWide:pixelsHigh:bitsPerSample:samplesPerPixel:hasAlpha:"
                          "isPlanar:colorSpaceName:bytesPerRow:bitsPerPixel:",
                          reinterpret_cast<objc::IMP>(+[](Ue4BitmapRep* self, objc::SEL s, uint8_t** planes, int64_t w,
                                                          int64_t h, int64_t bps, int64_t spp, bool alpha, bool planar,
                                                          void* cs, int64_t bpr, int64_t bpp) -> void* {
                              return ue4_bitmap_init_planes(self, s, planes, w, h, bps, spp, alpha, planar, cs, 0, bpr, bpp);
                          }));
    objc::register_method(rep, "bitmapData", reinterpret_cast<objc::IMP>(+[](Ue4BitmapRep* r, objc::SEL) -> void* { return r ? r->data : nullptr; }));
    objc::register_method(rep, "pixelsWide", reinterpret_cast<objc::IMP>(+[](Ue4BitmapRep* r, objc::SEL) -> int64_t { return r ? static_cast<int64_t>(r->width) : 0; }));
    objc::register_method(rep, "pixelsHigh", reinterpret_cast<objc::IMP>(+[](Ue4BitmapRep* r, objc::SEL) -> int64_t { return r ? static_cast<int64_t>(r->height) : 0; }));
    objc::register_method(rep, "bytesPerRow", reinterpret_cast<objc::IMP>(+[](Ue4BitmapRep* r, objc::SEL) -> int64_t { return r ? static_cast<int64_t>(r->bytes_per_row) : 0; }));
    objc::register_method(rep, "bitsPerPixel", reinterpret_cast<objc::IMP>(+[](Ue4BitmapRep* r, objc::SEL) -> int64_t { return r ? static_cast<int64_t>(r->bits_per_pixel) : 0; }));
    objc::register_method(rep, "samplesPerPixel", reinterpret_cast<objc::IMP>(+[](Ue4BitmapRep* r, objc::SEL) -> int64_t { return r ? static_cast<int64_t>(r->samples_per_pixel) : 0; }));
    objc::register_method(rep, "size", reinterpret_cast<objc::IMP>(+[](Ue4BitmapRep* r, objc::SEL) -> Ue4Size {
        return r ? Ue4Size{static_cast<double>(r->width), static_cast<double>(r->height)} : Ue4Size{0.0, 0.0};
    }));
    objc::register_method(rep, "setSize:", reinterpret_cast<objc::IMP>(+[](Ue4BitmapRep*, objc::SEL, Ue4Size) {}));

    if (objc::ObjcClass* img = objc::lookup_class("NSImage")) {
        // The image keeps no pixels here: nothing draws it.
        objc::register_method(img, "addRepresentation:", reinterpret_cast<objc::IMP>(+[](void*, objc::SEL, void*) {}));
        objc::register_method(img, "removeRepresentation:", reinterpret_cast<objc::IMP>(+[](void*, objc::SEL, void*) {}));
        objc::register_method(img, "setSize:", reinterpret_cast<objc::IMP>(+[](void*, objc::SEL, Ue4Size) {}));
    }

    if (objc::ObjcClass* cur = objc::lookup_class("NSCursor")) {
        // The system cursors UE4's FMacCursor loads at start: one shared object per kind (nothing is drawn).
        for (const char* sel : {"IBeamCursor", "resizeLeftRightCursor", "resizeUpDownCursor", "crosshairCursor",
                                "pointingHandCursor", "openHandCursor", "closedHandCursor", "operationNotAllowedCursor",
                                "disappearingItemCursor", "dragCopyCursor", "dragLinkCursor", "contextualMenuCursor",
                                "IBeamCursorForVerticalLayout", "resizeLeftCursor", "resizeRightCursor",
                                "resizeUpCursor", "resizeDownCursor"}) {
            objc::register_class_method(cur, sel, reinterpret_cast<objc::IMP>(+[](objc::ObjcClass* c, objc::SEL) -> void* {
                static objc::ObjcObject* const s_cursor = objc::alloc_object(c, sizeof(objc::ObjcObject));
                return s_cursor;
            }));
        }
    }

    if (objc::ObjcClass* app = objc::lookup_class("NSApplication")) {
        // The game is the only, frontmost application on the phone.
        objc::register_method(app, "isActive", reinterpret_cast<objc::IMP>(+[](void*, objc::SEL) -> bool { return true; }));
        objc::register_method(app, "windowWithWindowNumber:", reinterpret_cast<objc::IMP>(+[](void*, objc::SEL, int64_t n) -> void* {
            UE4_ONCE("windowWithWindowNumber", "-[NSApplication windowWithWindowNumber:] answers nil (window lookup by "
                     "number is not kept here)");
            (void)n;
            return nullptr;
        }));
    }
    if (objc::ObjcClass* win = objc::lookup_class("NSWindow")) {
        objc::register_method(win, "setHasShadow:", reinterpret_cast<objc::IMP>(+[](void*, objc::SEL, bool) {}));
        objc::register_method(win, "hasShadow", reinterpret_cast<objc::IMP>(+[](void*, objc::SEL) -> bool { return false; }));
        objc::register_method(win, "center", reinterpret_cast<objc::IMP>(+[](void*, objc::SEL) {}));
        // UE4 (FMacApplication) skips mouse events for a window that ignores them: the game window never does.
        objc::register_method(win, "ignoresMouseEvents", reinterpret_cast<objc::IMP>(+[](void*, objc::SEL) -> bool { return false; }));
        objc::register_method(win, "setIgnoresMouseEvents:", reinterpret_cast<objc::IMP>(+[](void*, objc::SEL, bool) {}));
        // Class method: the window under a screen point. 0 = none (UE4 then asks its own windows by frame).
        objc::register_class_method(win, "windowNumberAtPoint:belowWindowWithWindowNumber:",
                                    reinterpret_cast<objc::IMP>(+[](void*, objc::SEL, double, double, int64_t) -> int64_t { return 0; }));
    }
    if (objc::ObjcClass* ev = objc::lookup_class("NSEvent")) {
        // Global monitors see events of other applications: there are none.
        objc::register_class_method(ev, "addGlobalMonitorForEventsMatchingMask:handler:",
                                    reinterpret_cast<objc::IMP>(+[](void*, objc::SEL, uint64_t, void*) -> void* {
                                        return reinterpret_cast<void*>(2);
                                    }));
    }
    objc::ObjcClass* opq = objc::lookup_class("NSOperationQueue");
    if (opq) {
        // UE4 asks for the queues only to compare / keep them (logged if it ever adds operations).
        objc::register_class_method(opq, "mainQueue", reinterpret_cast<objc::IMP>(+[](objc::ObjcClass* c, objc::SEL) -> void* {
            static objc::ObjcObject* const s_main = objc::alloc_object(c, sizeof(objc::ObjcObject));
            return s_main;
        }));
        objc::register_class_method(opq, "currentQueue", reinterpret_cast<objc::IMP>(+[](objc::ObjcClass* c, objc::SEL) -> void* {
            static objc::ObjcObject* const s_main = reinterpret_cast<objc::ObjcObject*>(
                objc::mlr_objc_msgSend(c, objc::register_selector("mainQueue")));
            return pthread_equal(pthread_self(), g_main_pthread) ? s_main : nullptr;
        }));
    }
}

}  // namespace

// =====================================================================================================================
void register_ue4_shims(loader::SymbolResolver& resolver, loader::DyldRuntime& dyld) {
    g_dyld = &dyld;
    g_main_pthread = pthread_self();
    set_nslog_observer(&ue4_nslog_observer);
    g_cf_array_create = reinterpret_cast<decltype(g_cf_array_create)>(
        resolver.resolve("CoreFoundation", "_CFArrayCreate", true));
    g_cf_dict_create = reinterpret_cast<decltype(g_cf_dict_create)>(
        resolver.resolve("CoreFoundation", "_CFDictionaryCreate", true));
    g_cf_data_create = reinterpret_cast<decltype(g_cf_data_create)>(
        resolver.resolve("CoreFoundation", "_CFDataCreate", true));
    g_cf_dict_get_value = reinterpret_cast<decltype(g_cf_dict_get_value)>(
        resolver.resolve("CoreFoundation", "_CFDictionaryGetValue", true));

    objc::ObjcClass* nsobj = objc::lookup_class("NSObject");
    g_cls_opaque = objc::register_class("__MachlatorOpaqueCF", nsobj);
    g_cls_display_link = objc::register_class("__CVDisplayLink", nsobj, sizeof(DisplayLinkObj));
    g_cls_rl_source = objc::register_class("__NSCFRunLoopSource", nsobj, sizeof(RlSource));

    auto reg = [&](const char* lib, const char* name, auto fn) {
        resolver.register_host_library_symbol(lib, name, reinterpret_cast<void*>(fn));
    };
    const char* sys = "libSystem.B.dylib";

    // --- Data imports (run 0.1.2: bound to function stubs, so the game read code bytes as values) --------------------
    // FMacPlatformMemory::GetConstants reads vm_page_size: a stub address there made BinnedPageSize ~0x72a0..., the
    // first mmap failed and the game aborted with out-of-memory. The symbol's address is the variable's address.
    {
        static uintptr_t s_vm_page_size = static_cast<uintptr_t>(getpagesize());
        static uintptr_t s_vm_page_mask = s_vm_page_size - 1;
        static int s_vm_page_shift = __builtin_ctzl(s_vm_page_size);
        reg(sys, "_vm_page_size", &s_vm_page_size);
        reg(sys, "_vm_page_mask", &s_vm_page_mask);
        reg(sys, "_vm_page_shift", &s_vm_page_shift);
        reg(sys, "_environ", &environ);
        // NDR_record_t: mig_vers, if_vers, reserved1, mig_encoding, int_rep (1 = little endian), char_rep, float_rep,
        // reserved2.
        static uint8_t s_ndr_record[8] = {0, 0, 0, 0, 1, 0, 0, 0};
        reg(sys, "_NDR_record", s_ndr_record);
        static in6_addr s_in6_loopback = IN6ADDR_LOOPBACK_INIT;  // same 16-byte layout on both
        reg(sys, "_in6addr_loopback", &s_in6_loopback);
    }
    // String constants: the symbol is an NSString* variable. Values are Apple's where code compares them with text
    // from elsewhere (Info.plist keys, locale keys); notification and attribute names only have to be distinct.
    auto reg_str = [&](const char* lib, const char* sym, const char* text) {
        auto** slot = new void*(cf_make_string(text));
        resolver.register_host_library_symbol(lib, sym, slot);
    };
    auto reg_str_named = [&](const char* lib, const char* sym) { reg_str(lib, sym, sym + 1); };
    reg_str("CoreFoundation", "_kCFBundleVersionKey", "CFBundleVersion");
    reg_str("CoreFoundation", "_kCFLocaleCountryCode", "kCFLocaleCountryCodeKey");
    reg_str("CoreFoundation", "_kCFLocaleLanguageCode", "kCFLocaleLanguageCodeKey");
    reg_str("CoreFoundation", "_kCFRunLoopDefaultMode", "kCFRunLoopDefaultMode");
    reg_str("CoreFoundation", "_NSLocaleCurrencyCode", "currency");
    reg_str("CoreFoundation", "_NSLocaleCurrencySymbol", "currencySymbol");
    for (const char* s : {"_NSURLContentModificationDateKey", "_NSURLVolumeSupportsCaseSensitiveNamesKey"}) {
        reg_str_named("CoreFoundation", s);
    }
    {
        static void* s_system_allocator = nullptr;  // CFAllocatorRef NULL = the default allocator
        reg("CoreFoundation", "_kCFAllocatorSystemDefault", &s_system_allocator);
    }
    reg_str("Foundation", "_NSFilePosixPermissions", "NSFilePosixPermissions");
    reg_str("Foundation", "_NSKeyValueChangeNewKey", "new");
    reg_str("Foundation", "_NSURLAuthenticationMethodServerTrust", "NSURLAuthenticationMethodServerTrust");
    reg_str("AppKit", "_NSModalPanelRunLoopMode", "NSModalPanelRunLoopMode");
    reg_str("AppKit", "_NSPasteboardTypeString", "public.utf8-plain-text");
    reg_str("AppKit", "_NSPasteboardTypeFileURL", "public.file-url");
    for (const char* s : {"_NSApplicationDidBecomeActiveNotification", "_NSApplicationWillResignActiveNotification",
                          "_NSViewBoundsDidChangeNotification", "_NSViewFrameDidChangeNotification",
                          "_NSWindowDidEndLiveResizeNotification", "_NSWindowDidEnterFullScreenNotification",
                          "_NSWindowDidExitFullScreenNotification", "_NSWindowDidMoveNotification",
                          "_NSWindowWillMoveNotification", "_NSWindowWillStartLiveResizeNotification",
                          "_NSWorkspaceActiveSpaceDidChangeNotification",
                          "_NSWorkspaceSessionDidBecomeActiveNotification",
                          "_NSWorkspaceSessionDidResignActiveNotification", "_NSBackgroundColorAttributeName",
                          "_NSCalibratedRGBColorSpace", "_NSDocumentTypeDocumentAttribute", "_NSGlyphInfoAttributeName",
                          "_NSMarkedClauseSegmentAttributeName", "_NSParagraphStyleAttributeName",
                          "_NSPlainTextDocumentType", "_NSStrokeColorAttributeName", "_NSStrokeWidthAttributeName",
                          "_NSUnderlineStyleAttributeName", "_NSAccessibilityAnnouncementKey",
                          "_NSAccessibilityAnnouncementRequestedNotification", "_NSAccessibilityPriorityKey",
                          "_NSAccessibilityUIElementDestroyedNotification", "_NSAccessibilityValueChangedNotification",
                          "_NSAccessibilityButtonRole", "_NSAccessibilityCheckBoxRole", "_NSAccessibilityComboBoxRole",
                          "_NSAccessibilityImageRole", "_NSAccessibilityLayoutAreaRole", "_NSAccessibilityLinkRole",
                          "_NSAccessibilitySecureTextFieldSubrole", "_NSAccessibilitySliderRole",
                          "_NSAccessibilityStaticTextRole", "_NSAccessibilityTextFieldRole",
                          "_NSAccessibilityTextLinkSubrole", "_NSAccessibilityUnknownRole",
                          "_NSAccessibilityWindowRole"}) {
        reg_str_named("AppKit", s);
    }
    reg_str("AVFoundation", "_AVMediaTypeAudio", "soun");
    reg_str("AVFoundation", "_AVMediaTypeVideo", "vide");
    reg_str("AVFoundation", "_AVMediaTypeClosedCaption", "clcp");
    reg_str("AVFoundation", "_AVMediaTypeSubtitle", "sbtl");
    reg_str("AVFoundation", "_AVMediaTypeText", "text");
    reg_str("AVFoundation", "_AVMediaTypeTimecode", "tmcd");
    reg_str_named("AVFoundation", "_AVPlayerItemDidPlayToEndTimeNotification");
    reg_str("CoreVideo", "_kCVPixelBufferPixelFormatTypeKey", "PixelFormatType");
    reg_str("CoreVideo", "_kCVPixelBufferMetalCompatibilityKey", "MetalCompatibility");
    reg_str("CoreVideo", "_kCVPixelBufferBytesPerRowAlignmentKey", "BytesPerRowAlignment");
    reg_str("CoreMedia", "_kCMFormatDescriptionExtension_FullRangeVideo", "FullRangeVideo");
    reg_str("QuartzCore", "_kCAFilterNearest", "nearest");
    reg_str("Carbon", "_kTISPropertyUnicodeKeyLayoutData", "TISPropertyUnicodeKeyLayoutData");
    reg_str("Security", "_kSecAttrKeyType", "type");
    reg_str("Security", "_kSecAttrKeySizeInBits", "bsiz");
    reg_str("Security", "_kSecAttrKeyTypeRSA", "42");
    reg_str("Security", "_kSecAttrKeyTypeECSECPrimeRandom", "73");
    {
        static uint32_t s_io_master_port = 0;  // mach_port_t MACH_PORT_NULL: "the default master port"
        reg("IOKit", "_kIOMasterPortDefault", &s_io_master_port);
    }
    // CFHash / CFCopyDescription: strings and numbers by value (the dictionaries' key text), other objects by address.
    reg("CoreFoundation", "_CFHash", +[](const void* obj) -> uint64_t {
        return obj ? std::hash<std::string>{}(cf_dictionary_key(obj)) : 0;
    });
    reg("CoreFoundation", "_CFCopyDescription", +[](const void* obj) -> void* {
        return cf_make_string(obj ? cf_dictionary_key(obj) : std::string("(null)"));
    });

    // --- libSystem: C library ----------------------------------------------------------------------------------------
    reg(sys, "___isfinitef", +[](float f) -> int { return std::isfinite(f) ? 1 : 0; });
    reg(sys, "_putchar", &::putchar);
    reg(sys, "_inet_addr", &::inet_addr);
    // hostent has the same layout; only AF_INET6 differs (Darwin 30, Linux 10). Lookups are offline-only anyway.
    reg(sys, "_gethostbyname", +[](const char* name) -> hostent* {
        UE4_ONCE("gethostbyname", "host resolver used");
        hostent* h = ::gethostbyname(name);
        if (h && h->h_addrtype == AF_INET6) h->h_addrtype = 30;
        return h;
    });
    reg(sys, "_gethostbyaddr", +[](const void* addr, socklen_t len, int type) -> hostent* {
        UE4_ONCE("gethostbyaddr", "host resolver used");
        hostent* h = ::gethostbyaddr(addr, len, type == 30 ? AF_INET6 : type);
        if (h && h->h_addrtype == AF_INET6) h->h_addrtype = 30;
        return h;
    });
    reg(sys, "_abs", static_cast<int (*)(int)>(&::abs));
    reg(sys, "_bsearch", &::bsearch);
    reg(sys, "_frexpf", static_cast<float (*)(float, int*)>(&::frexpf));
    reg(sys, "_sinhf", static_cast<float (*)(float)>(&::sinhf));
    reg(sys, "_srand", &::srand);
    reg(sys, "_getppid", &ue4_getppid);
    reg(sys, "_pause", &ue4_pause);
    reg(sys, "__Exit", &ue4_exit_now);
    reg(sys, "_flock", &ue4_flock);
    reg(sys, "_mkstemp", &ue4_mkstemp);
    reg(sys, "_getrusage", &ue4_getrusage);
    reg(sys, "_getprogname", &ue4_getprogname);
    reg(sys, "_kill", &ue4_kill);
    reg(sys, "_raise", &ue4_raise);
    reg(sys, "_pthread_kill", &ue4_pthread_kill);
    reg(sys, "_getrlimit", &ue4_getrlimit);
    reg(sys, "_setrlimit", &ue4_setrlimit);
    reg(sys, "_setpriority", &ue4_setpriority);
    reg(sys, "_statfs", &ue4_statfs);
    reg(sys, "_ioctl", &ue4_darwin_ioctl);
    reg(sys, "_tcgetattr", &ue4_tc_enotty);
    reg(sys, "_tcsetattr", +[](int, int, void*) -> int {
        set_errno_darwin(darwin::kDarwinENOTTY);
        return -1;
    });
    reg(sys, "_waitid", &ue4_waitid);
    reg(sys, "_posix_spawn", &ue4_posix_spawn);
    reg(sys, "_posix_spawn_file_actions_init", &ue4_spawn_obj_init);
    reg(sys, "_posix_spawn_file_actions_destroy", &ue4_spawn_ok);
    reg(sys, "_posix_spawn_file_actions_adddup2", &ue4_spawn_ok);
    reg(sys, "_posix_spawn_file_actions_addchdir_np", &ue4_spawn_ok);
    reg(sys, "_posix_spawnattr_init", &ue4_spawn_obj_init);
    reg(sys, "_posix_spawnattr_destroy", &ue4_spawn_ok);
    reg(sys, "_posix_spawnattr_setflags", &ue4_spawn_ok);
    reg(sys, "_setsockopt", &ue4_setsockopt);
    reg(sys, "_getsockopt", &ue4_getsockopt);
    reg(sys, "_getsockname", &ue4_getsockname);
    reg(sys, "_getpeername", &ue4_getpeername);
    reg(sys, "_getnameinfo", &ue4_getnameinfo);
    reg(sys, "_recvmsg", &ue4_recvmsg);
    reg(sys, "_sigaltstack", &ue4_sigaltstack);
    reg(sys, "_pthread_atfork", &ue4_pthread_atfork);
    reg(sys, "_pthread_from_mach_thread_np", &ue4_pthread_from_mach_thread_np);
    reg(sys, "_pthread_getschedparam", &ue4_pthread_getschedparam);
    reg(sys, "_backtrace", &ue4_backtrace);
    reg(sys, "_uuid_generate", &ue4_uuid_generate);
    reg(sys, "_CC_SHA256", &ue4_cc_sha256);
    reg(sys, "_OSAtomicEnqueue", &ue4_osatomic_enqueue);
    reg(sys, "_OSAtomicDequeue", &ue4_osatomic_dequeue);
    reg(sys, "_OSSpinLockLock", &ue4_osspinlock_lock);
    reg(sys, "_OSSpinLockUnlock", &ue4_osspinlock_unlock);
    reg(sys, "__Block_copy", &darwin_Block_copy);
    reg(sys, "__Block_release", &darwin_Block_release);
    reg(sys, "_dispatch_retain", &ue4_dispatch_retain);
    reg(sys, "_dispatch_time", &ue4_dispatch_time);
    reg(sys, "_os_unfair_lock_lock", &ue4_os_unfair_lock_lock);
    reg(sys, "__os_log_internal", &ue4_os_log_internal);
    reg(sys, "___darwin_check_fd_set_overflow", &ue4_check_fd_set_overflow);
    reg(sys, "_voucher_mach_msg_set", &ue4_voucher_mach_msg_set);
    reg(sys, "_notify_register_dispatch", &ue4_notify_register_dispatch);
    reg(sys, "_notify_cancel", &ue4_notify_cancel);
    reg(sys, "_proc_pidpath", &ue4_proc_pidpath);
    // dyld
    reg(sys, "__dyld_image_count", &ue4_dyld_image_count);
    reg(sys, "__dyld_get_image_header", &ue4_dyld_get_image_header);
    reg(sys, "__dyld_get_image_name", &ue4_dyld_get_image_name);
    reg(sys, "__dyld_register_func_for_add_image", &ue4_dyld_register_add_image);
    reg(sys, "__dyld_register_func_for_remove_image", &ue4_dyld_register_remove_image);
    // Mach
    reg(sys, "_mach_host_self", &ue4_mach_host_self);
    reg(sys, "_mach_thread_self", &ue4_mach_thread_self);
    reg(sys, "_mach_port_allocate", &ue4_mach_port_allocate);
    reg(sys, "_mach_port_deallocate", &ue4_mach_port_ok2);
    reg(sys, "_mach_port_insert_right", &ue4_mach_port_ok4);
    reg(sys, "_mach_port_mod_refs", &ue4_mach_port_ok4);
    reg(sys, "_mach_port_move_member", &ue4_mach_port_ok3);
    reg(sys, "_mach_port_request_notification", &ue4_mach_port_request_notification);
    reg(sys, "_mig_get_reply_port", &ue4_mig_get_reply_port);
    reg(sys, "_mig_put_reply_port", &ue4_mig_port_noop);
    reg(sys, "_mig_dealloc_reply_port", &ue4_mig_port_noop);
    reg(sys, "_mach_msg", &ue4_mach_msg);
    reg(sys, "_mach_msg_destroy", &ue4_mach_msg_destroy);
    reg(sys, "_task_get_exception_ports", &ue4_get_exception_ports);
    reg(sys, "_thread_get_exception_ports", &ue4_get_exception_ports);
    reg(sys, "_task_swap_exception_ports", &ue4_swap_exception_ports);
    reg(sys, "_thread_swap_exception_ports", &ue4_swap_exception_ports);
    reg(sys, "_exception_raise", &ue4_kern_failure);
    reg(sys, "_exception_raise_state", &ue4_kern_failure);
    reg(sys, "_exception_raise_state_identity", &ue4_kern_failure);
    reg(sys, "_thread_get_state", &ue4_kern_failure);
    reg(sys, "_thread_suspend", &ue4_kern_failure);
    reg(sys, "_thread_resume", &ue4_kern_failure);
    reg(sys, "_task_threads", &ue4_task_threads);
    reg(sys, "_task_info", &ue4_task_info);
    reg(sys, "_host_statistics", &ue4_host_statistics);
    reg(sys, "_mach_vm_allocate", &ue4_mach_vm_allocate);
    reg(sys, "_mach_vm_deallocate", &ue4_mach_vm_deallocate);
    reg(sys, "_vm_allocate", &ue4_vm_allocate);
    reg(sys, "_vm_deallocate", &ue4_mach_vm_deallocate);
    reg(sys, "_mach_vm_map", &ue4_mach_vm_map);
    reg(sys, "_mach_make_memory_entry_64", &ue4_mach_make_memory_entry_64);
    reg(sys, "_mach_vm_read_overwrite", &ue4_mach_vm_read_overwrite);
    // malloc zones
    reg(sys, "_malloc_create_zone", &ue4_malloc_create_zone);
    reg(sys, "_malloc_destroy_zone", &ue4_malloc_destroy_zone);
    reg(sys, "_malloc_size", &ue4_malloc_size);
    reg(sys, "_malloc_zone_check", &ue4_malloc_zone_check);
    reg(sys, "_malloc_zone_malloc", &zone_malloc);
    reg(sys, "_malloc_zone_free", &zone_free);
    reg(sys, "_malloc_zone_realloc", &zone_realloc);
    reg(sys, "_malloc_zone_memalign", &zone_memalign);

    // --- CoreFoundation ---------------------------------------------------------------------------------------------
    const char* cf = "CoreFoundation";
    reg(cf, "_CFRunLoopGetCurrent", &ue4_cf_runloop_get_current);
    reg(cf, "_CFRunLoopGetMain", &ue4_cf_runloop_get_main);
    reg(cf, "_CFRunLoopSourceCreate", &ue4_cf_runloop_source_create);
    reg(cf, "_CFRunLoopAddSource", &ue4_cf_runloop_add_source);
    reg(cf, "_CFRunLoopRemoveSource", &ue4_cf_runloop_remove_source);
    reg(cf, "_CFRunLoopSourceSignal", &ue4_cf_runloop_source_signal);
    reg(cf, "_CFRunLoopWakeUp", &ue4_cf_runloop_wakeup);
    reg(cf, "_CFRunLoopCopyCurrentMode", &ue4_cf_runloop_copy_current_mode);
    reg(cf, "_CFRunLoopRunInMode", &ue4_cf_runloop_run_in_mode);
    reg(cf, "_CFBundleGetMainBundle", &ue4_cf_bundle_get_main);
    reg(cf, "_CFBundleGetValueForInfoDictionaryKey", &ue4_cf_bundle_get_info_value);
    reg(cf, "_CFBundleCopyResourceURL", &ue4_cf_bundle_copy_resource_url);
    reg(cf, "_CFBundleCreate", &ue4_cf_bundle_create);
    reg(cf, "_CFBundleGetFunctionPointerForName", &ue4_cf_bundle_get_function);
    reg(cf, "_CFURLCopyFileSystemPath", &ue4_cf_url_copy_file_system_path);
    reg(cf, "_CFLocaleCopyCurrent", &ue4_cf_locale_copy_current);
    reg(cf, "_CFLocaleGetValue", &ue4_cf_locale_get_value);
    reg(cf, "_CFUUIDCreate", &ue4_cf_uuid_create);
    reg(cf, "_CFUUIDGetUUIDBytes", &ue4_cf_uuid_get_bytes);

    // --- Foundation / AppKit ----------------------------------------------------------------------------------------
    const char* fnd = "Foundation";
    reg(fnd, "_NSContainsRect", &ue4_ns_contains_rect);
    reg(fnd, "_NSEqualRects", &ue4_ns_equal_rects);
    reg(fnd, "_NSIntersectionRect", &ue4_ns_intersection_rect);
    reg(fnd, "_NSUnionRect", &ue4_ns_union_rect);
    reg(fnd, "_NSHomeDirectory", &ue4_ns_home_directory);
    reg(fnd, "_NSUserName", &ue4_ns_user_name);
    reg(fnd, "_NSStringFromSelector", &ue4_ns_string_from_selector);
    reg(fnd, "_NSSetUncaughtExceptionHandler", &ue4_ns_set_uncaught_exception_handler);
    reg(fnd, "_NSSearchPathForDirectoriesInDomains", &ue4_ns_search_path);
    const char* ak = "AppKit";
    reg(ak, "_NSAccessibilityPostNotification", &ue4_ns_accessibility_noop);
    reg(ak, "_NSAccessibilityPostNotificationWithUserInfo", &ue4_ns_accessibility_noop3);
    reg(ak, "_NSAccessibilityRoleDescription", &ue4_ns_accessibility_role_description);
    reg(ak, "_NSRunInformationalAlertPanel", &ue4_ns_run_informational_alert_panel);

    // --- CoreGraphics -----------------------------------------------------------------------------------------------
    const char* cg = "CoreGraphics";
    reg(cg, "_CGAcquireDisplayFadeReservation", &ue4_cg_acquire_fade);
    reg(cg, "_CGReleaseDisplayFadeReservation", &ue4_cg_ok1);
    reg(cg, "_CGDisplayFade", &ue4_cg_display_fade);
    reg(cg, "_CGColorCreate", &ue4_cg_color_create);
    reg(cg, "_CGColorSpaceCreateDeviceRGB", &ue4_cg_color_space_rgb);
    reg(cg, "_CGCursorIsVisible", &ue4_cg_cursor_is_visible);
    reg(cg, "_CGDisplayHideCursor", &ue4_cg_ok1);
    reg(cg, "_CGDisplayShowCursor", &ue4_cg_ok1);
    reg(cg, "_CGDisplayModeRetain", &ue4_cg_display_mode_retain);
    reg(cg, "_CGDisplayRegisterReconfigurationCallback", &ue4_cg_register_reconfig);
    reg(cg, "_CGDisplayRemoveReconfigurationCallback", &ue4_cg_register_reconfig);
    reg(cg, "_CGDisplayScreenSize", &ue4_cg_display_screen_size);
    reg(cg, "_CGDisplaySetDisplayMode", &ue4_cg_display_set_mode);
    reg(cg, "_CGFontCreateWithFontName", &ue4_cg_null1);
    reg(cg, "_CGFontCopyTableTags", &ue4_cg_null1);
    reg(cg, "_CGFontCopyTableForTag", &ue4_cg_null2);
    reg(cg, "_CGSessionCopyCurrentDictionary", &ue4_cg_session_dict);

    // --- CoreVideo --------------------------------------------------------------------------------------------------
    const char* cv = "CoreVideo";
    reg(cv, "_CVDisplayLinkCreateWithActiveCGDisplays", &ue4_cv_display_link_create);
    reg(cv, "_CVDisplayLinkSetOutputCallback", &ue4_cv_display_link_set_callback);
    reg(cv, "_CVDisplayLinkStart", &ue4_cv_display_link_start);
    reg(cv, "_CVDisplayLinkStop", &ue4_cv_display_link_stop);
    reg(cv, "_CVDisplayLinkRelease", &ue4_cv_release);
    reg(cv, "_CVDisplayLinkGetActualOutputVideoRefreshPeriod", &ue4_cv_display_link_period);
    reg(cv, "_CVDisplayLinkGetCurrentCGDisplay", &ue4_cv_display_link_get_display);
    reg(cv, "_CVDisplayLinkSetCurrentCGDisplay", &ue4_cv_display_link_set_display);
    reg(cv, "_CVMetalTextureCacheCreate", &ue4_cv_texture_cache_create);
    reg(cv, "_CVMetalTextureCacheCreateTextureFromImage", &ue4_cv_texture_from_image);
    reg(cv, "_CVMetalTextureGetTexture", &ue4_cv_null1);
    reg(cv, "_CVPixelBufferGetBytesPerRow", &ue4_cv_zero1);
    reg(cv, "_CVPixelBufferGetHeight", &ue4_cv_zero1);
    reg(cv, "_CVPixelBufferGetWidth", &ue4_cv_zero1);
    reg(cv, "_CVPixelBufferGetHeightOfPlane", &ue4_cv_zero2);
    reg(cv, "_CVPixelBufferGetWidthOfPlane", &ue4_cv_zero2);
    reg(cv, "_CVPixelBufferIsPlanar", &ue4_cv_false1);
    reg(cv, "_CVPixelBufferRelease", &ue4_cv_release);

    // --- IOKit ------------------------------------------------------------------------------------------------------
    const char* io = "IOKit";
    reg(io, "_IOHIDManagerCreate", &ue4_iohid_manager_create);
    reg(io, "_IOHIDManagerOpen", &ue4_io_ok2);
    reg(io, "_IOHIDManagerRegisterDeviceMatchingCallback", &ue4_io_void3);
    reg(io, "_IOHIDManagerRegisterDeviceRemovalCallback", &ue4_io_void3);
    reg(io, "_IOHIDManagerScheduleWithRunLoop", &ue4_io_void3);
    reg(io, "_IOHIDManagerSetDeviceMatchingMultiple", &ue4_io_void2);
    reg(io, "_IOHIDDeviceOpen", &ue4_io_ok2);
    reg(io, "_IOHIDDeviceClose", &ue4_io_ok2);
    reg(io, "_IOHIDDeviceCopyMatchingElements", &ue4_io_null3);
    reg(io, "_IOHIDDeviceGetProperty", &ue4_io_null2);
    reg(io, "_IOHIDDeviceGetValue", &ue4_io_value_get);
    reg(io, "_IOHIDElementGetLogicalMax", &ue4_io_zero1);
    reg(io, "_IOHIDElementGetLogicalMin", &ue4_io_zero1);
    reg(io, "_IOHIDElementGetType", &ue4_io_zero1);
    reg(io, "_IOHIDElementGetUsage", &ue4_io_zero1);
    reg(io, "_IOHIDElementGetUsagePage", &ue4_io_zero1);
    reg(io, "_IOHIDValueGetIntegerValue", &ue4_io_zero1);
    reg(io, "_IOHIDValueGetLength", &ue4_io_zero1);
    reg(io, "_IOHIDGetAccelerationWithKey", &ue4_iohid_accel);
    reg(io, "_IOHIDSetAccelerationWithKey", &ue4_iohid_set_accel);
    reg(io, "_IOMasterPort", &ue4_io_master_port);
    reg(io, "_IOPMAssertionCreateWithName", &ue4_iopm_assertion_create);
    reg(io, "_IOPMAssertionRelease", &ue4_iopm_assertion_release);
    reg(io, "_IOPSCopyPowerSourcesInfo", &ue4_iops_copy_info);
    reg(io, "_IOPSCopyPowerSourcesList", &ue4_iops_copy_list);
    reg(io, "_IOPSGetPowerSourceDescription", &ue4_iops_get_description);
    reg(io, "_IORegistryEntryCreateCFProperties", &ue4_io_registry_create_properties);
    reg(io, "_IORegistryEntrySearchCFProperty", &ue4_io_registry_search_property);
    reg(io, "_IOServiceMatching", &ue4_io_service_matching);
    reg(io, "_IOServiceGetMatchingServices", &ue4_io_service_get_matching_services);
    reg(io, "_IOIteratorNext", &ue4_io_iterator_next);
    reg(io, "_IOObjectRelease", &ue4_io_object_release);
    reg(io, "_IORegistryEntryGetChildIterator", &ue4_io_registry_child_iterator);
    reg(io, "_IORegistryEntryGetRegistryEntryID", &ue4_io_registry_entry_id);
    reg(io, "_IOServiceOpen", &ue4_io_service_open);
    reg(io, "_KextManagerCopyLoadedKextInfo", &ue4_io_null2);
    reg(io, "_KextManagerCreateURLForBundleIdentifier", &ue4_io_null2);

    // --- Carbon / CoreServices --------------------------------------------------------------------------------------
    reg("Carbon", "_TISCopyCurrentKeyboardLayoutInputSource", &ue4_tis_copy_current_layout);
    reg("Carbon", "_TISGetInputSourceProperty", &ue4_tis_get_property);
    reg("Carbon", "_LMGetKbdType", &ue4_lm_get_kbd_type);
    reg("CoreServices", "_UCKeyTranslate", &ue4_uc_key_translate);

    // --- CoreMedia / MediaToolbox / Security --------------------------------------------------------------------------
    reg("CoreMedia", "_CMTimeMakeWithSeconds", &ue4_cm_time_make_with_seconds);
    reg("CoreMedia", "_CMTimeGetSeconds", &ue4_cm_time_get_seconds);
    reg("CoreMedia", "_CMFormatDescriptionGetExtensions", &ue4_cm_null1);
    reg("CoreMedia", "_CMFormatDescriptionGetMediaSubType", &ue4_cm_zero1);
    reg("CoreMedia", "_CMAudioFormatDescriptionGetStreamBasicDescription", &ue4_cm_null1);
    reg("MediaToolbox", "_MTAudioProcessingTapCreate", &ue4_mt_tap_create);
    reg("MediaToolbox", "_MTAudioProcessingTapGetSourceAudio", &ue4_mt_tap_get_source_audio);
    reg("MediaToolbox", "_MTAudioProcessingTapGetStorage", &ue4_mt_tap_get_storage);
    const char* sec = "Security";
    reg(sec, "_SecStaticCodeCreateWithPath", &ue4_sec_code_create);
    reg(sec, "_SecRequirementCreateWithString", &ue4_sec_code_create);
    reg(sec, "_SecStaticCodeCheckValidityWithErrors", &ue4_sec_check_validity);
    reg(sec, "_SecKeyCopyAttributes", &ue4_sec_null1);
    reg(sec, "_SecKeyCopyExternalRepresentation", &ue4_sec_null2);
    reg(sec, "_SecPolicyCreateBasicX509", &ue4_sec_policy_basic);
    reg(sec, "_SecTrustCreateWithCertificates", &ue4_sec_trust_create);
    reg(sec, "_SecTrustEvaluateWithError", &ue4_sec_trust_evaluate);

    // --- AudioToolbox / CoreAudio: what the shared audio shim does not cover ---------------------------------------
    const char* at = "AudioToolbox";
    reg(at, "_AUGraphDisconnectNodeInput", &ue4_au_ok3);
    reg(at, "_AUGraphRemoveNode", &ue4_au_ok2);
    reg(at, "_AUGraphUpdate", &ue4_au_graph_update);
    reg(at, "_AudioComponentRegister", &ue4_audio_component_register);
    reg(at, "_AudioConverterNew", &ue4_audio_converter_new);
    reg(at, "_AudioConverterDispose", &ue4_au_ok1);
    reg(at, "_AudioConverterReset", &ue4_au_ok1);
    reg(at, "_AudioConverterFillComplexBuffer", &ue4_audio_converter_fill);
    reg(at, "_AudioUnitRender", &ue4_audio_unit_render);
    const char* ca = "CoreAudio";
    reg(ca, "_AudioDeviceCreateIOProcID", &ue4_audio_device_create_ioproc);
    reg(ca, "_AudioDeviceDestroyIOProcID", &ue4_audio_device_ok2);
    reg(ca, "_AudioDeviceStart", &ue4_audio_device_ok2);
    reg(ca, "_AudioDeviceStop", &ue4_audio_device_ok2);
    reg(ca, "_AudioObjectHasProperty", &ue4_audio_object_has_property);
    reg(ca, "_AudioObjectAddPropertyListener", &ue4_audio_object_listener);
    reg(ca, "_AudioObjectRemovePropertyListener", &ue4_audio_object_listener);

    // --- Steam API --------------------------------------------------------------------------------------------------
    dyld.add_host_provided_dylib("libsteam_api.dylib");
    const char* st = "libsteam_api.dylib";
    reg(st, "_SteamAPI_RestartAppIfNecessary", &ue4_steam_restart_app);
    reg(st, "_SteamAPI_Init", &ue4_steam_init);
    reg(st, "_SteamAPI_Shutdown", &ue4_steam_void);
    reg(st, "_SteamAPI_RunCallbacks", &ue4_steam_void);
    reg(st, "_SteamAPI_RegisterCallback", &ue4_steam_void2);
    reg(st, "_SteamAPI_UnregisterCallback", &ue4_steam_void1);
    reg(st, "_SteamAPI_GetHSteamUser", &ue4_steam_zero);
    reg(st, "_SteamGameServer_GetHSteamUser", &ue4_steam_zero);
    reg(st, "_SteamGameServer_RunCallbacks", &ue4_steam_void);
    reg(st, "_SteamGameServer_Shutdown", &ue4_steam_void);
    reg(st, "_SteamInternal_ContextInit", &ue4_steam_context_init);
    reg(st, "_SteamInternal_FindOrCreateUserInterface", &ue4_steam_null2);
    reg(st, "_SteamInternal_FindOrCreateGameServerInterface", &ue4_steam_null2);
    reg(st, "_SteamInternal_GameServer_Init", &ue4_steam_false4);

    // --- Run loops and threads --------------------------------------------------------------------------------------
    g_cls_runloop = objc::lookup_class("NSRunLoop");
    if (!g_cls_runloop) g_cls_runloop = objc::register_class("NSRunLoop", nsobj);
    g_main_rl = new_run_loop(true);
    set_main_run_loop_extra_tick(&main_loop_extra_tick);
    objc::register_class_method(g_cls_runloop, "currentRunLoop", reinterpret_cast<objc::IMP>(&nsrl_current));
    objc::register_class_method(g_cls_runloop, "mainRunLoop", reinterpret_cast<objc::IMP>(&nsrl_main));
    objc::register_method(g_cls_runloop, "getCFRunLoop", reinterpret_cast<objc::IMP>(&nsrl_get_cf));
    objc::register_method(g_cls_runloop, "runMode:beforeDate:", reinterpret_cast<objc::IMP>(&nsrl_run_mode_before_date));
    objc::register_method(g_cls_runloop, "run", reinterpret_cast<objc::IMP>(&nsrl_run));
    objc::register_method(g_cls_runloop, "currentMode", reinterpret_cast<objc::IMP>(&nsrl_current_mode));

    g_cls_nsthread = objc::lookup_class("NSThread");
    if (!g_cls_nsthread) {
        g_cls_nsthread = objc::register_class("NSThread", nsobj);
        resolver.register_host_symbol("_OBJC_CLASS_$_NSThread", g_cls_nsthread);
        resolver.register_host_symbol("_OBJC_METACLASS_$_NSThread", g_cls_nsthread->isa);
    }
    register_ue4_appkit_extras(resolver, nsobj);
    objc::register_class_method(g_cls_nsthread, "currentThread", reinterpret_cast<objc::IMP>(&nsthread_current));
    objc::register_class_method(g_cls_nsthread, "mainThread", reinterpret_cast<objc::IMP>(&nsthread_main_thread));
    objc::register_class_method(g_cls_nsthread, "isMainThread", reinterpret_cast<objc::IMP>(&nsthread_cls_is_main));
    objc::register_class_method(g_cls_nsthread, "detachNewThreadSelector:toTarget:withObject:",
                                reinterpret_cast<objc::IMP>(&nsthread_detach_new));
    objc::register_class_method(g_cls_nsthread, "sleepForTimeInterval:", reinterpret_cast<objc::IMP>(&nsthread_sleep));
    objc::register_method(g_cls_nsthread, "init", reinterpret_cast<objc::IMP>(&nsthread_init));
    objc::register_method(g_cls_nsthread, "initWithTarget:selector:object:",
                          reinterpret_cast<objc::IMP>(&nsthread_init_target));
    objc::register_method(g_cls_nsthread, "setStackSize:", reinterpret_cast<objc::IMP>(&nsthread_set_stack_size));
    objc::register_method(g_cls_nsthread, "stackSize", reinterpret_cast<objc::IMP>(&nsthread_stack_size));
    objc::register_method(g_cls_nsthread, "setName:", reinterpret_cast<objc::IMP>(&nsthread_set_name));
    objc::register_method(g_cls_nsthread, "name", reinterpret_cast<objc::IMP>(&nsthread_name));
    objc::register_method(g_cls_nsthread, "start", reinterpret_cast<objc::IMP>(&nsthread_start));
    objc::register_method(g_cls_nsthread, "main", reinterpret_cast<objc::IMP>(&nsthread_main));
    objc::register_method(g_cls_nsthread, "cancel", reinterpret_cast<objc::IMP>(&nsthread_cancel));
    objc::register_method(g_cls_nsthread, "isCancelled", reinterpret_cast<objc::IMP>(&nsthread_is_cancelled));
    objc::register_method(g_cls_nsthread, "isFinished", reinterpret_cast<objc::IMP>(&nsthread_is_finished));
    objc::register_method(g_cls_nsthread, "isExecuting", reinterpret_cast<objc::IMP>(&nsthread_is_executing));
    objc::register_method(g_cls_nsthread, "isMainThread", reinterpret_cast<objc::IMP>(&nsthread_is_main));

    if (objc::ObjcClass* bundle = objc::lookup_class("NSBundle")) {
        objc::register_method(bundle, "objectForInfoDictionaryKey:",
                              reinterpret_cast<objc::IMP>(&nsbundle_object_for_info_key));
        objc::register_method(bundle, "infoDictionary", reinterpret_cast<objc::IMP>(&nsbundle_info_dictionary));
        objc::register_method(bundle, "pathForResource:ofType:", reinterpret_cast<objc::IMP>(&nsbundle_path_for_resource));
        objc::register_method(bundle, "pathForResource:ofType:inDirectory:",
                              reinterpret_cast<objc::IMP>(&nsbundle_path_for_resource_dir));
    }

    MLR_LOGI(kTag, "Lies of P shims registered: libSystem / Mach / malloc zones, CFRunLoop + NSThread (main thread tid "
             "%d), CoreVideo display link, IOKit, Carbon, CoreMedia, Security, Steam API (offline)",
             static_cast<int>(gettid()));
}

}  // namespace machlator::frameworks
