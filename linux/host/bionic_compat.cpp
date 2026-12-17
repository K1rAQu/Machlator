// Bionic calls the runtime makes, on glibc (see linux/compat/mlr_linux_compat.h).
#include <dlfcn.h>
#include <pthread.h>
#include <sys/types.h>
#include <unistd.h>

extern "C" pid_t mlr_pthread_gettid_np(pthread_t thread) {
    using Fn = pid_t (*)(pthread_t);
    static const Fn real = reinterpret_cast<Fn>(dlsym(RTLD_DEFAULT, "pthread_gettid_np"));
    if (real) return real(thread);
    if (pthread_equal(thread, pthread_self())) return gettid();
    return -1;
}
