// A gamepad as older games read it, through the HID manager: it is found, and a pressed button reaches the callback. The
// callbacks are i386 functions called with the values of the other side (iokit_hid.cpp). programs/sound_and_pad.cpp is the same
// for 64-bit programs.
#include "mac32.h"

typedef const void* CFTypeRef;
typedef long CFIndex;  // four bytes
extern const CFTypeRef kCFRunLoopDefaultMode;
void* CFRunLoopGetCurrent(void);
int CFRunLoopRunInMode(CFTypeRef, double, unsigned char);
void* IOHIDManagerCreate(const void*, uint32_t);
int IOHIDManagerOpen(void*, uint32_t);
void IOHIDManagerSetDeviceMatchingMultiple(void*, CFTypeRef);
void IOHIDManagerRegisterDeviceMatchingCallback(void*, void (*)(void*, int, void*, void*), void*);
void IOHIDManagerScheduleWithRunLoop(void*, void*, CFTypeRef);
void IOHIDDeviceRegisterInputValueCallback(void*, void (*)(void*, int, void*, void*), void*);
void* IOHIDValueGetElement(void*);
CFIndex IOHIDValueGetIntegerValue(void*);
uint32_t IOHIDElementGetUsagePage(void*);
uint32_t IOHIDElementGetUsage(void*);
void bench_pad_present(void);
void bench_pad_press(void);

static int g_devices, g_presses, g_contexts;
static uint32_t g_usage;

static void on_value(void* context, int result, void* sender, void* value)
{
    void* const element = IOHIDValueGetElement(value);
    if (context == &g_presses && result == 0) g_contexts++;
    if (IOHIDElementGetUsagePage(element) != 9 || IOHIDValueGetIntegerValue(value) == 0) return;
    g_usage = IOHIDElementGetUsage(element);
    g_presses++;
}

static void on_device(void* context, int result, void* sender, void* device)
{
    if (context == &g_devices && result == 0) g_contexts++;
    g_devices++;
    IOHIDDeviceRegisterInputValueCallback(device, on_value, &g_presses);
}

int main(int argc, char** argv)
{
    bench_pad_present();
    void* const manager = IOHIDManagerCreate(NULL, 0);
    check(manager != NULL, "IOHIDManagerCreate");
    IOHIDManagerSetDeviceMatchingMultiple(manager, NULL);
    IOHIDManagerRegisterDeviceMatchingCallback(manager, on_device, &g_devices);
    IOHIDManagerScheduleWithRunLoop(manager, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
    check(IOHIDManagerOpen(manager, 0) == 0, "IOHIDManagerOpen");
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, 0);
    printf("     %d gamepad\n", g_devices);
    check(g_devices == 1, "the gamepad is found once");

    bench_pad_press();
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, 0);
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, 0);
    printf("     %d press of button %u\n", g_presses, g_usage);
    check(g_presses == 1 && g_usage >= 1, "the pressed button is told once");
    check(g_contexts >= 2, "the callbacks get their contexts");
    return done();
}
