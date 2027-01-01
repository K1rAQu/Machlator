// OpenGL for Carbon's windows (AGL) the way Unity 4.3 and older games begin with it: the display as a graphics device, a pixel
// format for it, a context without a window, CGL's names for the same things; and a thread's own values of the same age.
#if defined(__i386__)
#include "../programs32/mac32.h"
#define finish done
typedef int int32_t;
#else
#include "bench.h"
#endif
typedef struct Format* AGLPixelFormat;
typedef struct Context* AGLContext;
typedef void** GDHandle;
GDHandle GetMainDevice(void);
GDHandle DMGetFirstScreenDevice(unsigned char);
GDHandle DMGetNextScreenDevice(GDHandle, unsigned char);
short DMGetGDeviceByDisplayID(uint32_t, GDHandle*, unsigned char);
short DMGetDisplayIDByGDevice(GDHandle, uint32_t*, unsigned char);
#if defined(__i386__)
GDHandle GetDeviceList(void);
GDHandle GetNextDevice(GDHandle);
unsigned char TestDeviceAttribute(GDHandle, short);
size_t CGDisplayPixelsWide(uint32_t);
size_t CGDisplayPixelsHigh(uint32_t);
#endif
AGLPixelFormat aglChoosePixelFormat(const GDHandle*, int, const int*);
AGLPixelFormat aglCreatePixelFormat(const int*);
AGLPixelFormat aglNextPixelFormat(AGLPixelFormat);
unsigned char aglDescribePixelFormat(AGLPixelFormat, int, int*);
void aglDestroyPixelFormat(AGLPixelFormat);
AGLContext aglCreateContext(AGLPixelFormat, AGLContext);
unsigned char aglDestroyContext(AGLContext);
unsigned char aglSetCurrentContext(AGLContext);
AGLContext aglGetCurrentContext(void);
unsigned char aglGetCGLContext(AGLContext, void**);
unsigned char aglSetFullScreen(AGLContext, int, int, int, int);
unsigned char aglSetInteger(AGLContext, uint32_t, const int*);
unsigned char aglGetInteger(AGLContext, uint32_t, int*);
unsigned char aglEnable(AGLContext, uint32_t);
unsigned char aglDisable(AGLContext, uint32_t);
unsigned char aglIsEnabled(AGLContext, uint32_t);
void aglSwapBuffers(AGLContext);
uint32_t aglGetError(void);
const char* aglErrorString(uint32_t);
void* CGLGetCurrentContext(void);
const unsigned char* glGetString(uint32_t);
void glClear(uint32_t);
uint32_t glGetError(void);
void glMatrixMode(uint32_t);
void glLoadIdentity(void);
void glGetDoublev(uint32_t, double*);
void glViewport(int, int, int, int);
void gluPerspective(double, double, double, double);
void gluLookAt(double, double, double, double, double, double, double, double, double);
void gluOrtho2D(double, double, double, double);
int gluProject(double, double, double, const double*, const double*, const int*, double*, double*, double*);
int gluUnProject(double, double, double, const double*, const double*, const int*, double*, double*, double*);
int gluBuild2DMipmaps(uint32_t, int, int, int, uint32_t, uint32_t, const void*);
const unsigned char* gluErrorString(uint32_t);
unsigned char gluCheckExtension(const unsigned char*, const unsigned char*);
void glGenTextures(int, uint32_t*);
void glBindTexture(uint32_t, uint32_t);
void glGetTexLevelParameteriv(uint32_t, int, uint32_t, int*);
int MPAllocateTaskStorageIndex(size_t*);
int MPDeallocateTaskStorageIndex(size_t);
int MPSetTaskStorageValue(size_t, void*);
void* MPGetTaskStorageValue(size_t);
void* MPCurrentTaskID(void);
int pthread_create(void**, const void*, void* (*)(void*), void*);
int pthread_join(void*, void**);

static size_t g_index;
static void* other(void* mine)
{
    int good = MPGetTaskStorageValue(g_index) == NULL && MPSetTaskStorageValue(g_index, &good) == 0 && MPGetTaskStorageValue(g_index) == &good;
    return good && MPCurrentTaskID() != mine ? &g_index : NULL;
}

static int near_to(double a, double b) { return a - b < 1e-4 && b - a < 1e-4; }
// GLU: a camera at (0, 0, 5) that looks at the middle, a square picture
static void utility(void)
{
    double projection[16], model[16], x = 0, y = 0, z = 0, a = 0, b = 0, c = 0;
    const int view[4] = {0, 0, 200, 100};
    glMatrixMode(0x1701);
    glLoadIdentity();
    gluPerspective(90, 2, 1, 11);
    glGetDoublev(0x0BA7, projection);
    glMatrixMode(0x1700);
    glLoadIdentity();
    gluLookAt(0, 0, 5, 0, 0, 0, 0, 1, 0);
    glGetDoublev(0x0BA6, model);
    check(near_to(projection[0], 0.5) && near_to(projection[5], 1) && near_to(projection[10], -1.2) && near_to(projection[14], -2.2) && projection[11] == -1,
          "GLU: a perspective");
    check(near_to(model[0], 1) && near_to(model[5], 1) && near_to(model[10], 1) && near_to(model[14], -5), "a camera");
    check(gluProject(0, 0, 0, model, projection, view, &x, &y, &z) && near_to(x, 100) && near_to(y, 50) && z > 0 && z < 1, "the middle is in the middle");
    check(gluProject(5, 5, 0, model, projection, view, &x, &y, &z) && near_to(x, 150) && near_to(y, 100), "another place");
    check(gluUnProject(x, y, z, model, projection, view, &a, &b, &c) && near_to(a, 5) && near_to(b, 5) && near_to(c, 0), "and back");
    glLoadIdentity();
    gluOrtho2D(0, 200, 0, 100);
    glGetDoublev(0x0BA6, model);
    check(near_to(model[0], 0.01) && near_to(model[5], 0.02) && near_to(model[12], -1), "a flat picture");
    glLoadIdentity();
    static unsigned char pixels[12 * 8 * 4];
    uint32_t texture = 0;
    int width = 0, height = 0;
    glGenTextures(1, &texture);
    glBindTexture(0x0DE1, texture);
    check(gluBuild2DMipmaps(0x0DE1, 4, 12, 8, 0x1908, 0x1401, pixels) == 0 && gluBuild2DMipmaps(0x0DE1, 4, 0, 8, 0x1908, 0x1401, pixels) != 0, "a texture");
    glGetTexLevelParameteriv(0x0DE1, 2, 0x1000, &width);
    glGetTexLevelParameteriv(0x0DE1, 2, 0x1001, &height);
    check(width == 3 && height == 2, "with its smaller pictures");
    glBindTexture(0x0DE1, 0);
    check(!strcmp((const char*)gluErrorString(0x0502), "invalid operation") &&
              gluCheckExtension((const unsigned char*)"GL_b", (const unsigned char*)"GL_a GL_b GL_c") &&
              !gluCheckExtension((const unsigned char*)"GL_", (const unsigned char*)"GL_a GL_b GL_c"),
          "texts");
}

int main(void)
{
    const GDHandle main_device = GetMainDevice();
    GDHandle device = NULL;
    uint32_t display = 0;
    check(main_device && *main_device && DMGetFirstScreenDevice(1) == main_device && !DMGetNextScreenDevice(main_device, 1), "the display is a device, the only one");
    check(DMGetDisplayIDByGDevice(main_device, &display, 1) == 0 && display && DMGetGDeviceByDisplayID(display, &device, 1) == 0 && device == main_device,
          "its number leads to it and back");

#if defined(__i386__)
    const short* const edges = (const short*)((const char*)*main_device + 34);  // top, left, bottom, right
    const char* const pixels = **(const char***)((const char*)*main_device + 22);
    check(edges[0] == 0 && edges[1] == 0 && edges[2] == (int)CGDisplayPixelsHigh(display) && edges[3] == (int)CGDisplayPixelsWide(display) && edges[3] > 0 &&
              *(const short*)(pixels + 32) == 32 && GetDeviceList() == main_device && !GetNextDevice(main_device) && TestDeviceAttribute(main_device, 13),
          "and has the screen's rectangle in it");
#endif
    const int wanted[] = {4 /* RGBA */, 73 /* accelerated */, 5 /* double buffer */, 50 /* pixel size */, 32, 11 /* alpha */, 8, 12 /* depth */, 24,
                          13 /* stencil */, 8, 8 /* red */, 8, 0};
    AGLPixelFormat format = aglChoosePixelFormat(&main_device, 1, wanted);
    int depth = 0, red = 0, buffers = 0, rgba = 0;
    check(format && aglDescribePixelFormat(format, 12, &depth) && depth >= 16 && aglDescribePixelFormat(format, 8, &red) && red == 8 &&
              aglDescribePixelFormat(format, 5, &buffers) && buffers == 1 && aglDescribePixelFormat(format, 4, &rgba) && rgba == 1,
          "a pixel format with what was asked for");
    check(!aglNextPixelFormat(format), "there is one");
    AGLPixelFormat second = aglCreatePixelFormat(wanted);
    check(second != NULL, "the same without a device");
    aglDestroyPixelFormat(second);

    AGLContext context = aglCreateContext(format, NULL);
    void* cgl = NULL;
    check(context && aglSetCurrentContext(context) && aglGetCurrentContext() == context, "a context without a window, current");
    check(aglGetCGLContext(context, &cgl) && cgl && cgl == CGLGetCurrentContext(), "CGL knows it by the same name");
    const char* const version = (const char*)glGetString(0x1F02);
    check(version && version[0] >= '1' && version[0] <= '9', "OpenGL answers in it");
    utility();
    AGLContext loader = aglCreateContext(format, context);
    check(loader && aglSetCurrentContext(loader) && aglSetCurrentContext(context) && aglDestroyContext(loader), "a second one that shares with it");
    aglDestroyPixelFormat(format);
    const int interval = 1;
    int back = -1;
    check(aglSetInteger(context, 222, &interval) && aglGetInteger(context, 222, &back) && back == 1, "the swap interval");
    const int size[2] = {800, 600};
    check(aglSetInteger(context, 304, size) && aglEnable(context, 305) && aglIsEnabled(context, 305) && aglDisable(context, 305) && !aglIsEnabled(context, 305),
          "a picture of its own size");
    check(aglSetFullScreen(context, 1024, 768, 60, 0), "the whole screen");
    for (int i = 0; i < 3; i++) {
        glClear(0x4000);
        aglSwapBuffers(context);
    }
    check(glGetError() == 0 && aglGetError() == 0, "three frames without an error");
    check(!aglSetCurrentContext(context) || aglSetCurrentContext(NULL), "it is let go");
    check(!aglGetCurrentContext() && !aglDestroyContext(NULL), "no context is none");
    const uint32_t error = aglGetError();
    check(error && aglErrorString(error) && aglErrorString(error)[0] && aglGetError() == 0, "which is an error with a text, told once");
    check(aglDestroyContext(context), "the end of the context");

    int value = 0;
    void *thread, *good = NULL;
    check(MPAllocateTaskStorageIndex(&g_index) == 0 && MPSetTaskStorageValue(g_index, &value) == 0 && MPGetTaskStorageValue(g_index) == &value, "a value of the thread's");
    pthread_create(&thread, NULL, other, MPCurrentTaskID());
    pthread_join(thread, &good);
    check(good == &g_index && MPGetTaskStorageValue(g_index) == &value, "another thread has another");
    check(MPDeallocateTaskStorageIndex(g_index) == 0, "and the place for it is given back");
    return finish();
}
