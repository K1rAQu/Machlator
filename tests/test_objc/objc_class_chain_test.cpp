// A class-chain walk must never dereference a class pointer the runtime did not create, and a host object whose isa the
// game wrote over must still reach its methods. No Man's Sky 4.70 (Steam) died in its first second inside
// mlr_objc_lookup_imp: normalize_class() handed back a pointer it did not know, cur->methods.find("level") read it as a
// libc++ hash table, and the window object's isa had been overwritten with 1.0f (0.4.53,
// mac-experiment/recon/02-fault-2026-12-17.md).
//
// Runs on this PC (tests/test_objc/run_objc_class_chain_test.py) against the ObjC runtime alone; the message stubs are
// arm64 assembly, so this test calls the C lookup entry point rather than sending messages.
#include <cstdio>
#include <cstdlib>

#include "runtime/objc/objc_runtime.hpp"

namespace objc = machlator::objc;

extern "C" objc::IMP mlr_objc_lookup_imp(objc::ObjcObject* self, objc::SEL op);
extern "C" void mlr_objc_unimplemented_sel();

static int g_checks = 0;
static int g_failed = 0;

static void check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) {
        ++g_failed;
        std::fprintf(stderr, "FAIL: %s\n", what);
    }
}

// A method pointer that only has to be recognisable: the lookups return it, nothing calls it.
static objc::IMP named(const char* text) {
    return reinterpret_cast<objc::IMP>(reinterpret_cast<void*>(const_cast<char*>(text)));
}

int main() {
    const objc::IMP unimplemented = reinterpret_cast<objc::IMP>(&mlr_objc_unimplemented_sel);

    objc::ObjcClass* base = objc::register_class("ChainTestBase", nullptr, sizeof(objc::ObjcObject));
    objc::ObjcClass* sub = objc::register_class("ChainTestSub", base, sizeof(objc::ObjcObject));
    const objc::IMP level = named("ChainTestBase level");
    objc::register_method(base, "level", level);

    check(objc::is_host_class(base), "register_class returns a class the runtime knows");
    check(objc::is_host_class(base->isa), "its metaclass is one too");
    check(objc::is_host_class(sub), "a second class is one too");
    check(!objc::is_host_class(nullptr), "nullptr is not a class");
    check(!objc::is_host_class(reinterpret_cast<void*>(0x1000)), "a small address is not a class");

    objc::ObjcObject* sub_obj = objc::alloc_object(sub, sub->instance_size);
    check(mlr_objc_lookup_imp(sub_obj, "level") == level, "a method is found through a real superclass link");
    check(mlr_objc_lookup_imp(sub_obj, "noSuchSelector") == unimplemented,
          "an unknown selector answers \"not implemented\"");

    // The crash: a superclass link that is not a class of the runtime (a raw guest class object that never got
    // normalized, a stale pointer). The walk must stop, not read cur->methods out of it.
    objc::ObjcClass* const real_super = sub->superclass;
    sub->superclass = reinterpret_cast<objc::ObjcClass*>(0xaaab3f800000ULL);  // page-aligned; the fault address of 4.70
    check(mlr_objc_lookup_imp(sub_obj, "level") == unimplemented,
          "a foreign superclass link is refused, not dereferenced");
    sub->superclass = real_super;
    check(mlr_objc_lookup_imp(sub_obj, "level") == level, "the chain works again once the link is real");

    // A pointer that is not a host object at all: memory whose first word looks like an isa but whose header (32 bytes
    // in front) has no magic. The runtime answers "not implemented" instead of reading a class out of it.
    auto* raw = static_cast<uint8_t*>(std::calloc(64, 1));
    auto* fake = reinterpret_cast<objc::ObjcObject*>(raw + 32);
    fake->isa = reinterpret_cast<objc::ObjcClass*>(0xaaab3f800000ULL);
    check(mlr_objc_lookup_imp(fake, "level") == unimplemented, "a pointer that is not a host object is refused");
    std::free(raw);

    // What No Man's Sky 4.70 does to its window: 1.0f written over the low half of the isa of a host object. The header
    // in front of the object still says which class it was allocated with, so the message finds its method and the isa
    // is put back (the game then keeps going instead of crashing).
    objc::ObjcObject* window = objc::alloc_object(base, base->instance_size);
    const uintptr_t ptr = reinterpret_cast<uintptr_t>(window);
    window->isa = reinterpret_cast<objc::ObjcClass*>((ptr & 0xFFFFFFFF00000000ULL) | 0x3F800000ULL);  // the 1.0f write
    check(mlr_objc_lookup_imp(window, "level") == level,
          "a host object whose isa the game wrote over still finds its method");
    check(window->isa == base, "and its isa is back to the class it was allocated with");

    std::printf("class chain: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
