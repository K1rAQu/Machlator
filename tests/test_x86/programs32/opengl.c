// OpenGL from an i386 program: a context through CGL, strings, floats and doubles, shaders whose texts come as an array of
// 4-byte pointers, buffers that are mapped (the driver's memory lies outside the program's window), arrays in the program's
// memory and offsets into a buffer in the same argument. The bench's OpenGL draws nothing and keeps what it is told.
#include "mac32.h"

typedef struct Context* CGLContextObj;
typedef struct Format* CGLPixelFormatObj;
int CGLChoosePixelFormat(const int*, CGLPixelFormatObj*, int*);
int CGLDestroyPixelFormat(CGLPixelFormatObj);
int CGLCreateContext(CGLPixelFormatObj, CGLContextObj, CGLContextObj*);
int CGLDestroyContext(CGLContextObj);
int CGLSetCurrentContext(CGLContextObj);
CGLContextObj CGLGetCurrentContext(void);
int CGLFlushDrawable(CGLContextObj);
int CGLLockContext(CGLContextObj);
int CGLUnlockContext(CGLContextObj);
const unsigned char* glGetString(uint32_t);
uint32_t glGetError(void);
void glGetIntegerv(uint32_t, int*);
void glGetFloatv(uint32_t, float*);
void glClearColor(float, float, float, float);
void glClearDepth(double);
void glClear(uint32_t);
void glViewport(int, int, int, int);
void glMatrixMode(uint32_t);
void glLoadIdentity(void);
void glOrtho(double, double, double, double, double, double);
void glEnableClientState(uint32_t);
void glDisableClientState(uint32_t);
void glVertexPointer(int, uint32_t, int, const void*);
void glDrawArrays(uint32_t, int, int);
void glDrawElements(uint32_t, int, uint32_t, const void*);
void glGenBuffers(int, uint32_t*);
void glDeleteBuffers(int, const uint32_t*);
void glBindBuffer(uint32_t, uint32_t);
void glBufferData(uint32_t, long, const void*, uint32_t);
void glBufferSubData(uint32_t, long, long, const void*);
void* glMapBuffer(uint32_t, uint32_t);
unsigned char glUnmapBuffer(uint32_t);
void glGetBufferParameteriv(uint32_t, uint32_t, int*);
uint32_t glCreateShader(uint32_t);
void glShaderSource(uint32_t, int, const char* const*, const int*);
void glCompileShader(uint32_t);
void glGetShaderiv(uint32_t, uint32_t, int*);
uint32_t glCreateProgram(void);
void glAttachShader(uint32_t, uint32_t);
void glLinkProgram(uint32_t);
void glGetProgramiv(uint32_t, uint32_t, int*);
void glUseProgram(uint32_t);
void glGenTextures(int, uint32_t*);
void glBindTexture(uint32_t, uint32_t);
void glTexImage2D(uint32_t, int, int, int, int, int, uint32_t, uint32_t, const void*);
void glFinish(void);

enum { kArray = 0x8892, kElements = 0x8893, kFloat = 0x1406, kUShort = 0x1403, kTriangles = 4, kVertexArray = 0x8074 };

static uint32_t shader(uint32_t kind, const char* head, const char* body)
{
    const char* const texts[2] = {head, body};
    const uint32_t made = glCreateShader(kind);
    glShaderSource(made, 2, texts, NULL);
    glCompileShader(made);
    int good = 0;
    glGetShaderiv(made, 0x8B81, &good);
    return good ? made : 0;
}

int main(int argc, char** argv, char** envp)
{
    const int wanted[] = {73, 8, 24, 11, 8, 12, 24, 0};  // hardware, colour, alpha, depth
    CGLPixelFormatObj format = NULL;
    CGLContextObj context = NULL;
    int formats = 0;
    check(CGLChoosePixelFormat(wanted, &format, &formats) == 0 && format && formats > 0, "a pixel format");
    check(CGLCreateContext(format, NULL, &context) == 0 && context, "a context");
    CGLDestroyPixelFormat(format);
    check(CGLSetCurrentContext(context) == 0 && CGLGetCurrentContext() == context, "it is current, and the same one");
    CGLLockContext(context);

    const char* const version = (const char*)glGetString(0x1F02);
    check(version && version[0] >= '1' && version[0] <= '9' && strlen(version) >= 3, "glGetString");
    int size = 0;
    glGetIntegerv(0x0D33, &size);
    check(size >= 1024, "glGetIntegerv");

    glViewport(0, 0, 640, 480);
    glClearColor(0.25f, 0.5f, 0.75f, 1.0f);
    glClearDepth(1.0);
    glClear(0x4100);
    glMatrixMode(0x1701);
    glLoadIdentity();
    glOrtho(0, 640, 480, 0, -1, 1);

    // buffers: the program writes where glMapBuffer says and finds it there again
    static float corners[] = {0, 0, 0, 100, 0, 0, 0, 100, 0, 100, 100, 0};
    static const unsigned short order[] = {0, 1, 2, 2, 1, 3};
    uint32_t buffers[2] = {0, 0};
    glGenBuffers(2, buffers);
    check(buffers[0] && buffers[1] && buffers[0] != buffers[1], "glGenBuffers");
    glBindBuffer(kArray, buffers[0]);
    glBufferData(kArray, sizeof corners, NULL, 0x88E8);
    float* at = glMapBuffer(kArray, 0x88B9);
    check(at != NULL, "glMapBuffer");
    if (at) memcpy(at, corners, sizeof corners);
    check(glUnmapBuffer(kArray), "glUnmapBuffer");
    const float moved = 7.5f;
    glBufferSubData(kArray, 12, 4, &moved);
    at = glMapBuffer(kArray, 0x88B8);
    check(at && at[3] == 7.5f && at[7] == 100 && at[10] == 100, "what was written is in the buffer");
    glUnmapBuffer(kArray);
    int held = 0;
    glGetBufferParameteriv(kArray, 0x8764, &held);
    check(held == sizeof corners, "glGetBufferParameteriv");

    // one argument, two meanings
    glEnableClientState(kVertexArray);
    glVertexPointer(3, kFloat, 0, (const void*)0);  // an offset into the buffer
    glBindBuffer(kElements, buffers[1]);
    glBufferData(kElements, sizeof order, order, 0x88E4);
    glDrawElements(kTriangles, 6, kUShort, (const void*)0);
    glBindBuffer(kArray, 0);
    glBindBuffer(kElements, 0);
    glVertexPointer(3, kFloat, 0, corners);  // the program's own memory
    glDrawArrays(kTriangles, 0, 3);
    glDrawElements(kTriangles, 6, kUShort, order);
    glDisableClientState(kVertexArray);
    check(glGetError() == 0, "draws from a buffer and from memory");

    const uint32_t vertex = shader(0x8B31, "#version 120\n", "void main() { gl_Position = ftransform(); }\n");
    const uint32_t fragment = shader(0x8B30, "#version 120\nuniform sampler2D t;\n", "void main() { gl_FragColor = texture2D(t, vec2(0.5)); }\n");
    const uint32_t program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glLinkProgram(program);
    int linked = 0;
    glGetProgramiv(program, 0x8B82, &linked);
    check(vertex && fragment && linked, "shaders out of an array of texts");
    glUseProgram(program);

    static unsigned char pixels[16 * 16 * 4];
    memset(pixels, 128, sizeof pixels);
    uint32_t texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(0x0DE1, texture);
    glTexImage2D(0x0DE1, 0, 0x8058, 16, 16, 0, 0x1908, 0x1401, pixels);
    glDrawArrays(kTriangles, 0, 3);
    check(texture && glGetError() == 0, "a texture");

    for (int frame = 0; frame < 3; frame++) {
        glClear(0x4100);
        CGLFlushDrawable(context);
    }
    glDeleteBuffers(2, buffers);
    glFinish();
    CGLUnlockContext(context);
    check(CGLSetCurrentContext(NULL) == 0 && CGLGetCurrentContext() == NULL && CGLDestroyContext(context) == 0, "the end of the context");
    return done();
}
