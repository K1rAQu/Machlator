#include <cstdio>
#include <cstring>
#include <set>
#include <string>

#include "../../runtime/core/logger.hpp"
#include "../../runtime/darwin/darwin_crt.hpp"
#include "../../runtime/darwin/libcxx_bridge.hpp"
#include "../../runtime/frameworks/frameworks_core.hpp"
#include "../../runtime/loader/dyld_compat.hpp"
#include "../../runtime/loader/symbol_resolver.hpp"
#include "../../runtime/objc/objc_runtime.hpp"

// A literal @{key: value} keeps its value after the maker released its own reference (Control's rumble patterns).
static bool literal_dictionary_retains() {
    namespace objc = machlator::objc;
    namespace fw = machlator::frameworks;
    auto send = [](void* obj, const char* sel, auto... args) {
        using Fn = void* (*)(void*, objc::SEL, decltype(args)...);
        return reinterpret_cast<Fn>(&objc::mlr_objc_msgSend)(obj, objc::register_selector(sel), args...);
    };
    void* arr = send(objc::lookup_class("NSMutableArray"), "array");
    const int64_t before = objc::retain_count(static_cast<objc::ObjcObject*>(arr));
    void* key = fw::cf_make_string("pattern");
    void* dict = send(objc::lookup_class("NSDictionary"), "dictionaryWithObjects:forKeys:count:",
                      static_cast<void* const*>(&arr), static_cast<void* const*>(&key), uint64_t{1});
    if (objc::retain_count(static_cast<objc::ObjcObject*>(arr)) != before + 1) return false;
    objc::release_object(static_cast<objc::ObjcObject*>(arr));
    void* got = send(dict, "objectForKey:", key);
    return got == arr && fw::cf_kind_of(got) == fw::CfKind::kArray;
}

// A string from +stringWithUTF8String: is released by the pool that was open when it was made, but only after a use
// that keeps no pointer vouched for it (0.3.65: a Unity game names every pass, buffer and texture with such a string).
static int g_owed_dtors = 0;
static bool owed_strings_follow_their_pool() {
    namespace objc = machlator::objc;
    auto send = [](void* obj, const char* sel, auto... args) {
        using Fn = void* (*)(void*, objc::SEL, decltype(args)...);
        return reinterpret_cast<Fn>(&objc::mlr_objc_msgSend)(obj, objc::register_selector(sel), args...);
    };
    auto make = [&](const char* text) {  // short text: the counting destructor below leaves nothing behind
        auto* s = static_cast<objc::ObjcObject*>(send(objc::lookup_class("NSString"), "stringWithUTF8String:", text));
        objc::set_object_dtor(s, +[](objc::ObjcObject*) { ++g_owed_dtors; });
        return s;
    };
    g_owed_dtors = 0;
    void* pool = objc::autorelease_pool_push();
    objc::ObjcObject* used = make("a");       // used as a label only
    objc::ObjcObject* unused = make("b");     // nobody vouched
    objc::ObjcObject* stored = make("c");     // used as a label, and kept by a container that does not retain
    objc::ObjcObject* held = make("d");       // used as a label while the game holds its own reference
    objc::vouch_unkept(used);
    objc::vouch_unkept(used);                 // twice is once
    objc::vouch_unkept(stored);
    objc::keep_owed(stored);
    objc::vouch_unkept(held);
    objc::retain_object(held);
    objc::vouch_unkept(nullptr);
    void* inner = objc::autorelease_pool_push();
    objc::ObjcObject* inner_used = make("e");
    objc::vouch_unkept(inner_used);
    objc::autorelease_pool_pop(inner);
    if (g_owed_dtors != 1) return false;      // only the inner pool's string went with the inner pool
    objc::autorelease_pool_pop(pool);
    if (g_owed_dtors != 2) return false;      // `used` went with its own pool
    if (objc::retain_count(unused) != 1 || objc::retain_count(stored) != 1 || objc::retain_count(held) != 1) return false;
    objc::ObjcObject* no_pool = make("f");    // no pool open: nothing is owed
    objc::vouch_unkept(no_pool);
    pool = objc::autorelease_pool_push();
    objc::autorelease_pool_pop(pool);
    return g_owed_dtors == 2 && objc::retain_count(no_pool) == 1;
}

static bool receipt_foundation_helpers_work() {
    namespace objc = machlator::objc;
    namespace fw = machlator::frameworks;
    auto send = [](void* obj, const char* sel, auto... args) {
        using Fn = void* (*)(void*, objc::SEL, decltype(args)...);
        return reinterpret_cast<Fn>(&objc::mlr_objc_msgSend)(obj, objc::register_selector(sel), args...);
    };
    auto send_b = [](void* obj, const char* sel, auto... args) {
        using Fn = bool (*)(void*, objc::SEL, decltype(args)...);
        return reinterpret_cast<Fn>(&objc::mlr_objc_msgSend)(obj, objc::register_selector(sel), args...);
    };
    void* md = send(objc::lookup_class("NSMutableData"), "data");
    if (!md || fw::cf_kind_of(md) != fw::CfKind::kData) return false;
    const uint8_t part1[3] = {0x61, 0x62, 0x63};
    send(md, "appendBytes:length:", static_cast<const void*>(part1), size_t{3});
    const uint8_t part2[2] = {0x64, 0x65};
    void* d2 = send(objc::lookup_class("NSData"), "dataWithBytes:length:", static_cast<const void*>(part2), size_t{2});
    send(md, "appendData:", d2);
    if (reinterpret_cast<size_t (*)(void*, objc::SEL)>(objc::mlr_objc_msgSend)(md, objc::register_selector("length")) != 5) {
        return false;
    }

    void* digest = send(objc::lookup_class("NSMutableData"), "dataWithLength:", size_t{5});
    void* mbytes = send(digest, "mutableBytes");
    if (!digest || !mbytes) return false;
    std::memcpy(mbytes, "abcde", 5);
    if (!send_b(md, "isEqualToData:", digest)) return false;

    void* b64 = send(md, "base64EncodedStringWithOptions:", uint64_t{0});
    if (!b64 || fw::cf_string_utf8(b64) != "YWJjZGU=") return false;

    void* num = send(send(objc::lookup_class("NSNumber"), "alloc"), "initWithUnsignedInteger:", uint64_t{42});
    if (!num || reinterpret_cast<uint64_t (*)(void*, objc::SEL)>(objc::mlr_objc_msgSend)(
                   num, objc::register_selector("unsignedIntegerValue")) != 42) {
        return false;
    }

    void* a1 = send(objc::lookup_class("NSArray"), "arrayWithObject:", num);
    void* a2 = send(a1, "arrayByAddingObjectsFromArray:", a1);
    if (!a2 || reinterpret_cast<size_t (*)(void*, objc::SEL)>(objc::mlr_objc_msgSend)(
                   a2, objc::register_selector("count")) != 2) {
        return false;
    }
    return true;
}

int main(int argc, char** argv) {
    machlator::set_min_log_level(machlator::LogLevel::Info);
    if (argc < 2) {
        std::fprintf(stderr, "Usage: %s [--audit-cp2077] <binary>\n", argv[0]);
        return 2;
    }

    bool audit_only = (std::strcmp(argv[1], "--audit-cp2077") == 0);
    const char* target = audit_only ? argv[2] : argv[1];

    machlator::loader::SymbolResolver resolver;
    machlator::loader::DyldRuntime dyld(resolver);

    machlator::darwin::register_darwin_symbols(resolver, &dyld, target);
    machlator::darwin::register_libcxx_symbols(resolver);
    machlator::objc::register_objc_runtime(resolver);
    machlator::frameworks::register_framework_shims(resolver);

    if (!literal_dictionary_retains()) {
        std::fprintf(stderr, "FAIL: a literal NSDictionary does not retain its values\n");
        return 1;
    }
    if (!owed_strings_follow_their_pool()) {
        std::fprintf(stderr, "FAIL: +stringWith... strings are not released with their pool as expected\n");
        return 1;
    }
    if (!receipt_foundation_helpers_work()) {
        std::fprintf(stderr, "FAIL: NSData/NSMutableData/NSNumber/NSArray receipt helpers failed\n");
        return 1;
    }

    if (audit_only) {
        resolver.set_unresolved_handler([](const std::string&, const std::string&, machlator::loader::ImportUse) -> void* {
            return reinterpret_cast<void*>(0xDEAD0001ULL);
        });
    }

    std::string err;
    auto* img = dyld.load_image(target, err, !audit_only);
    if (!img) {
        std::fprintf(stderr, "FAIL load_image: %s\n", err.c_str());
        return 1;
    }

    if (audit_only) {
        std::set<std::string> unique_unres(resolver.unresolved_log().begin(), resolver.unresolved_log().end());
        std::printf("CP2077 AUDIT: loaded %u images, unique unresolved symbols across all 5 images = %zu\n",
                    dyld.image_count(), unique_unres.size());
        int shown = 0;
        for (const auto& u : unique_unres) {
            if (shown++ < 80) std::printf("  UNRES: %s\n", u.c_str());
        }
        return 0;
    }

    if (!resolver.unresolved_log().empty()) {
        std::fprintf(stderr, "FAIL unresolved (%zu):\n", resolver.unresolved_log().size());
        for (const auto& s : resolver.unresolved_log()) {
            std::fprintf(stderr, "  %s\n", s.c_str());
        }
        return 1;
    }

    machlator::objc::register_macho_objc_metadata(*img);
    auto* entry = reinterpret_cast<int (*)(int, char**)>(img->entry_point());
    int res = entry(1, argv);
    std::printf("objc_guest returned: %d (expected 2077)\n", res);
    if (res != 2077) return 1;
    std::printf("ALL STAGE 4 OBJC + LIBCXX + FRAMEWORKS TESTS PASSED!\n");
    return 0;
}
