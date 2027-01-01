// C++ types of a header used by a program and two libraries, all three made from this file: what one throws another catches by
// its type, and dynamic_cast knows an object made elsewhere. On arm64 each of the three has a type_info of its own, marked as
// one of several, and the names are compared; for Intel the system makes the three one.
#include "bench.h"
extern "C" {
void* dlopen(const char*, int);
void* dlsym(void*, const char*);
char* dlerror(void);
}
struct Resume {
    int at;
};
struct Shape {
    virtual ~Shape() {}
    virtual int corners() { return 0; }
};
struct Box : Shape {
    int corners() override { return 4; }
};
struct Round : Shape {};
namespace {
struct Own {  // every file's another type, in spite of the name
    int at;
};
}

enum { kResume = 1, kBox, kShape, kPointer, kOwn, kOther };
#define PART extern "C" __attribute__((visibility("default")))
PART void part_throws(int what)
{
    switch (what) {
    case kResume: throw Resume{7};
    case kBox: throw Box();
    case kShape: throw Round();
    case kPointer: throw (Shape*)nullptr;
    case kOwn: throw Own{9};
    }
}
PART int part_catches(void (*throws)(int), int what)
{
    try {
        throws(what);
    } catch (const Resume& r) {
        return r.at == 7 ? kResume : 0;
    } catch (Box& b) {
        return b.corners() == 4 ? kBox : 0;
    } catch (Shape& s) {
        return s.corners() == 0 ? kShape : 0;
    } catch (Shape* p) {
        return p ? 0 : kPointer;
    } catch (const Own& o) {
        return o.at == 9 ? kOwn : 0;
    } catch (...) {
        return kOther;
    }
    return -1;
}
PART Shape* part_makes(int box) { return box ? static_cast<Shape*>(new Box) : new Round; }
PART int part_knows(Shape* s) { return dynamic_cast<Box*>(s) != nullptr; }

#ifndef LIBRARY
struct Part {
    decltype(&part_throws) throws;
    decltype(&part_catches) catches;
    decltype(&part_makes) makes;
    decltype(&part_knows) knows;
};
extern "C" int main(int argc, char** argv)
{
    Part parts[3] = {{part_throws, part_catches, part_makes, part_knows}};
    for (int i = 1; i < 3; i++) {
        void* const lib = argc > i ? dlopen(argv[i], 2) : nullptr;
        if (!lib) {
            printf("FAIL %s\n", argc > i ? dlerror() : "two libraries as arguments");
            return 1;
        }
        parts[i] = {(decltype(&part_throws))dlsym(lib, "part_throws"), (decltype(&part_catches))dlsym(lib, "part_catches"),
                    (decltype(&part_makes))dlsym(lib, "part_makes"), (decltype(&part_knows))dlsym(lib, "part_knows")};
    }
    const char* const names[3] = {"the program", "one library", "the other library"};
    for (int from = 0; from < 3; from++) {
        for (int to = 0; to < 3; to++) {
            char text[120];
            int good = 0;
            for (int what = kResume; what <= kPointer; what++) good += parts[to].catches(parts[from].throws, what) == what;
            snprintf(text, sizeof text, "%s throws, %s catches by type (%d of 4)", names[from], names[to], good);
            check(good == 4, text);
            snprintf(text, sizeof text, "a type of its own file that %s throws", names[from]);
            check(parts[to].catches(parts[from].throws, kOwn) == (from == to ? kOwn : kOther), text);
            snprintf(text, sizeof text, "an object made by %s is known to %s", names[from], names[to]);
            check(parts[to].knows(parts[from].makes(1)) && !parts[to].knows(parts[from].makes(0)), text);
        }
    }
    return finish();
}
#endif
