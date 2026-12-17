// The part of the NDK's <android/native_window.h> (Apache-2.0, Android Open Source Project) the runtime uses. On Linux an
// ANativeWindow is the xcb window of runtime/core/host_window.hpp.
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ANativeWindow ANativeWindow;

void ANativeWindow_release(ANativeWindow* window);
int32_t ANativeWindow_getBuffersDataSpace(ANativeWindow* window);

#ifdef __cplusplus
}
#endif
