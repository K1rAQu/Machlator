// Force-included into every runtime file of the Linux build (linux/build_linux.py): Bionic calls glibc lacks, or has only
// in releases newer than the build's sysroot. Implemented in linux/host/bionic_compat.cpp.
#pragma once

#ifndef __ANDROID__
#include <pthread.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

// glibc 2.42 added it; the sysroot is older. Resolved from the running glibc, else the calling thread's own tid.
pid_t mlr_pthread_gettid_np(pthread_t thread);
#define pthread_gettid_np mlr_pthread_gettid_np

#ifdef __cplusplus
}
#endif
#endif
