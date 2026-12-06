// Part of frameworks_core.cpp (included there at namespace machlator::frameworks level): Foundation / CoreFoundation
// classes and functions beyond what Cyberpunk 2077 needs. First user: Unreal Engine 4.27 (Lies of P); carried over
// from that game's port, where this code sat inside its copy of frameworks_core.cpp. Nothing here is registered
// unless an engine module asks for it (register_foundation_extras).

}  // namespace machlator::frameworks (reopened below; the stubs need C linkage)


// Variadic methods: Darwin arm64 passes the anonymous arguments on the stack, so each stub hands the impl a pointer
// to them (the stack as the caller left it: objc_msgSend tail-calls).
extern "C" void* ue4_fw_str_with_format(void*, const char*, void*, ...);
extern "C" void* ue4_fw_str_init_with_format(void*, const char*, void*, ...);
extern "C" void* ue4_fw_str_append_format(void*, const char*, void*, ...);
extern "C" void* ue4_fw_dict_with_objects_and_keys(void*, const char*, void*, ...);
extern "C" void* ue4_fw_arr_with_objects(void*, const char*, void*, ...);
extern "C" void ue4_fw_exc_raise_format(void*, const char*, void*, void*, ...);
extern "C" void ue4_fw_nslog(void*, ...);
#define UE4_FW_VA_STUB(name, reg)                    \
    ".globl " #name "\n"                             \
    ".type " #name ", %function\n"                   \
    ".p2align 2\n" #name ":\n"                       \
    "    mov " #reg ", sp\n"                         \
    "    b " #name "_impl\n"                         \
    ".size " #name ", .-" #name "\n"
__asm__(".text\n"
        UE4_FW_VA_STUB(ue4_fw_str_with_format, x3)
        UE4_FW_VA_STUB(ue4_fw_str_init_with_format, x3)
        UE4_FW_VA_STUB(ue4_fw_str_append_format, x3)
        UE4_FW_VA_STUB(ue4_fw_dict_with_objects_and_keys, x3)
        UE4_FW_VA_STUB(ue4_fw_arr_with_objects, x3)
        UE4_FW_VA_STUB(ue4_fw_exc_raise_format, x4)
        UE4_FW_VA_STUB(ue4_fw_nslog, x1));
#undef UE4_FW_VA_STUB

extern "C" int darwin_stat(const char*, machlator::darwin::DarwinStat*);
extern "C" int darwin_mkdir(const char*, mode_t);
extern "C" int darwin_unlink(const char*);
extern "C" int darwin_rmdir(const char*);
extern "C" int darwin_access(const char*, int);
extern "C" void* darwin_opendir(const char*);
extern "C" machlator::darwin::DarwinDirent* darwin_readdir(void*);
extern "C" int darwin_closedir(void*);

namespace machlator::frameworks {
namespace {

// --- Mutable CFDictionary, CFNumberCreate, CFEqual, CFBooleanGetValue (Lies of P: IOKit HID matching dictionaries,
// FMacPlatformMisc). Keys go through cf_dictionary_key like the immutable dictionaries; with key / value callbacks
// (kCFTypeDictionary*CallBacks) the dictionary retains its values until it is released.
std::mutex g_retaining_dicts_mtx;
std::unordered_set<const void*> g_retaining_dicts;  // mutable dictionaries created with value callbacks
void cf_dict_release_values(objc::ObjcObject* o) {
    auto* d = static_cast<CFDictObj*>(o);
    for (auto& kv : d->kv) objc::release_object(static_cast<objc::ObjcObject*>(kv.second));
    d->kv.~unordered_map();
    std::lock_guard lock(g_retaining_dicts_mtx);
    g_retaining_dicts.erase(o);
}
void* cf_dict_create_mutable(void*, long, const void* key_callbacks, const void* value_callbacks) {
    auto* d = static_cast<CFDictObj*>(objc::alloc_object(g_cls_nsmutable_dict, sizeof(CFDictObj)));
    new (&d->kv) std::unordered_map<std::string, void*>();
    if (value_callbacks) {
        objc::set_object_dtor(d, &cf_dict_release_values);
        std::lock_guard lock(g_retaining_dicts_mtx);
        g_retaining_dicts.insert(d);
    } else {
        objc::set_object_dtor(d, +[](objc::ObjcObject* o) { static_cast<CFDictObj*>(o)->kv.~unordered_map(); });
    }
    (void)key_callbacks;
    return d;
}
bool cf_dict_retains(const CFDictObj* d) {
    std::lock_guard lock(g_retaining_dicts_mtx);
    return g_retaining_dicts.count(d) != 0;
}
void cf_dict_put(void* dict, const void* key, const void* value, bool replace) {
    if (!dict || !key) return;
    if (cf_kind_of(dict) != CfKind::kDictionary) {
        cf_log_once_per_class("CFDictionarySetValue on a non-dictionary (ignored)", dict, __builtin_return_address(0));
        return;
    }
    auto* d = static_cast<CFDictObj*>(dict);
    const std::string k = cf_dictionary_key(key);
    auto it = d->kv.find(k);
    if (it != d->kv.end() && !replace) return;
    const bool retains = cf_dict_retains(d);
    if (retains) objc::retain_object(static_cast<objc::ObjcObject*>(const_cast<void*>(value)));
    if (it != d->kv.end()) {
        if (retains) objc::release_object(static_cast<objc::ObjcObject*>(it->second));
        it->second = const_cast<void*>(value);
    } else {
        d->kv.emplace(k, const_cast<void*>(value));
    }
}
void cf_dict_set_value(void* d, const void* k, const void* v) { cf_dict_put(d, k, v, true); }
void cf_dict_add_value(void* d, const void* k, const void* v) { cf_dict_put(d, k, v, false); }
bool cf_dict_contains_key(void* dict, const void* key) {
    if (!dict || !key || cf_kind_of(dict) != CfKind::kDictionary) return false;
    return static_cast<CFDictObj*>(dict)->kv.count(cf_dictionary_key(key)) != 0;
}
// The applier gets each key as a new string (the shim keeps key contents, not key objects); kept alive for good.
void cf_dict_apply(void* dict, void (*applier)(const void*, const void*, void*), void* ctx) {
    if (!dict || !applier || cf_kind_of(dict) != CfKind::kDictionary) return;
    std::vector<std::pair<std::string, void*>> items;
    for (auto& kv : static_cast<CFDictObj*>(dict)->kv) items.emplace_back(kv.first, kv.second);
    for (auto& it : items) applier(make_nsstring(it.first), it.second, ctx);
}
// CFNumberType: 1..4 SInt8/16/32/64, 5 Float32, 6 Float64, 7 char, 8 short, 9 int, 10 long, 11 long long, 12 float,
// 13 double, 14 CFIndex, 15 NSInteger, 16 CGFloat.
void* cf_number_create(void*, long type, const void* value) {
    if (!value) return nullptr;
    auto* num = static_cast<CFNumberObj*>(objc::alloc_object(g_cls_nsnumber, sizeof(CFNumberObj)));
    switch (type) {
        case 1: case 7: num->i64 = *static_cast<const int8_t*>(value); break;
        case 2: case 8: num->i64 = *static_cast<const int16_t*>(value); break;
        case 3: case 9: num->i64 = *static_cast<const int32_t*>(value); break;
        case 5: case 12: num->f64 = *static_cast<const float*>(value); num->is_float = true; break;
        case 6: case 13: case 16: num->f64 = *static_cast<const double*>(value); num->is_float = true; break;
        default: num->i64 = *static_cast<const int64_t*>(value); break;
    }
    if (num->is_float) {
        num->i64 = static_cast<int64_t>(num->f64);
    } else {
        num->f64 = static_cast<double>(num->i64);
    }
    return num;
}
bool cf_boolean_get_value(const void* b) {
    if (b == g_cf_boolean_true_ptr) return true;
    if (b == g_cf_boolean_false_ptr || !b) return false;
    CfNumberValue v;
    return cf_number_value(b, &v) && (v.is_float ? v.f != 0.0 : v.i != 0);
}
bool cf_equal(const void* a, const void* b) {
    if (a == b) return true;
    if (!a || !b) return false;
    const CfKind ka = cf_kind_of(a), kb = cf_kind_of(b);
    if (ka == CfKind::kString && kb == CfKind::kString) return cf_string_utf8(a) == cf_string_utf8(b);
    CfNumberValue va, vb;
    if (cf_number_value(a, &va) && cf_number_value(b, &vb)) {
        if (va.is_float || vb.is_float) {
            return (va.is_float ? va.f : static_cast<double>(va.i)) == (vb.is_float ? vb.f : static_cast<double>(vb.i));
        }
        return va.i == vb.i;
    }
    cf_log_once_per_class("CFEqual of two distinct objects that are neither strings nor numbers (false)", a,
                          __builtin_return_address(0));
    return false;
}



std::string ns_describe(const void* obj);

void append_utf32(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x110000) {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += "\xEF\xBF\xBD";
    }
}

// NSString format (printf plus %@ objects, %C unichar, %S unichar strings, %ls UTF-32 strings). `va` = the caller's
// anonymous arguments, one 8-byte slot each (Darwin arm64).
std::string ns_format(const char* fmt, const uint64_t* va) {
    std::string out;
    if (!fmt) return out;
    size_t ai = 0;
    auto next = [&]() -> uint64_t { return va ? va[ai++] : 0; };
    for (const char* p = fmt; *p; ++p) {
        if (*p != '%') {
            out += *p;
            continue;
        }
        ++p;
        if (*p == '%') {
            out += '%';
            continue;
        }
        std::string spec = "%";
        while (*p && std::strchr("-+ #0'", *p)) spec += *p++;
        if (*p == '*') {
            spec += std::to_string(static_cast<int>(next()));
            ++p;
        } else {
            while (*p >= '0' && *p <= '9') spec += *p++;
        }
        if (*p == '.') {
            spec += *p++;
            if (*p == '*') {
                spec += std::to_string(static_cast<int>(next()));
                ++p;
            } else {
                while (*p >= '0' && *p <= '9') spec += *p++;
            }
        }
        std::string len;
        while (*p && std::strchr("hlqLzjt", *p)) len += *p++;
        const char conv = *p;
        if (!conv) break;
        const bool wide = len.find('l') != std::string::npos || len.find('q') != std::string::npos ||
                          len.find('z') != std::string::npos || len.find('j') != std::string::npos ||
                          len.find('t') != std::string::npos;
        char buf[512];
        buf[0] = 0;
        switch (conv) {
            case '@':
                out += ns_describe(reinterpret_cast<void*>(next()));
                continue;
            case 'd': case 'i': {
                const uint64_t raw = next();
                long long v = wide ? static_cast<long long>(raw)
                                   : (len == "hh" ? static_cast<signed char>(raw)
                                      : len == "h" ? static_cast<short>(raw) : static_cast<int>(raw));
                std::snprintf(buf, sizeof(buf), (spec + "ll" + conv).c_str(), v);
                break;
            }
            case 'u': case 'x': case 'X': case 'o': {
                const uint64_t raw = next();
                unsigned long long v = wide ? raw
                                            : (len == "hh" ? static_cast<unsigned char>(raw)
                                               : len == "h" ? static_cast<unsigned short>(raw) : static_cast<uint32_t>(raw));
                std::snprintf(buf, sizeof(buf), (spec + "ll" + conv).c_str(), v);
                break;
            }
            case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A': {
                const uint64_t raw = next();
                double d;
                std::memcpy(&d, &raw, sizeof(d));
                std::snprintf(buf, sizeof(buf), (spec + conv).c_str(), d);
                break;
            }
            case 'c':
                std::snprintf(buf, sizeof(buf), (spec + 'c').c_str(), static_cast<int>(next()));
                break;
            case 'C': {
                std::string u;
                append_utf32(u, static_cast<uint16_t>(next()));
                out += u;
                continue;
            }
            case 'p':
                std::snprintf(buf, sizeof(buf), (spec + 'p').c_str(), reinterpret_cast<void*>(next()));
                break;
            case 's': {
                const uint64_t raw = next();
                if (wide) {  // %ls: wchar_t (UTF-32) string
                    std::string u;
                    for (const auto* w = reinterpret_cast<const uint32_t*>(raw); w && *w; ++w) append_utf32(u, *w);
                    std::snprintf(buf, sizeof(buf), (spec + 's').c_str(), u.c_str());
                } else {
                    const char* s = reinterpret_cast<const char*>(raw);
                    if (spec == "%") {  // no width / precision: no length limit
                        out += s ? s : "(null)";
                        continue;
                    }
                    std::snprintf(buf, sizeof(buf), (spec + 's').c_str(), s ? s : "(null)");
                }
                break;
            }
            case 'S': {  // unichar (UTF-16) string
                const auto* w = reinterpret_cast<const char16_t*>(next());
                size_t n = 0;
                while (w && w[n]) ++n;
                out += w ? utf16_to_utf8(w, n) : std::string("(null)");
                continue;
            }
            case 'n':
                next();
                continue;
            default:
                out += spec + len + conv;  // unknown conversion: kept as written
                continue;
        }
        out += buf;
    }
    return out;
}

std::string ns_describe(const void* obj) {
    if (!obj) return "(null)";
    switch (cf_kind_of(obj)) {
        case CfKind::kString: return cf_string_utf8(obj);
        case CfKind::kBoolean:
        case CfKind::kNumber: {
            CfNumberValue v;
            if (!cf_number_value(obj, &v)) break;
            char b[48];
            if (v.is_float) std::snprintf(b, sizeof(b), "%.17g", v.f);
            else if (v.is_unsigned) std::snprintf(b, sizeof(b), "%llu", static_cast<unsigned long long>(v.i));
            else std::snprintf(b, sizeof(b), "%lld", static_cast<long long>(v.i));
            return b;
        }
        case CfKind::kArray: {
            std::string s = "(";
            const auto* a = static_cast<const CFArrayObj*>(obj);
            for (size_t i = 0; i < a->items.size(); ++i) s += (i ? ", " : "") + ns_describe(a->items[i]);
            return s + ")";
        }
        default: break;
    }
    const auto* o = static_cast<const objc::ObjcObject*>(obj);
    // A game class with its own -description (NSObject's answers the same text as below, no recursion).
    if (o->isa && o->isa->name) {
        for (auto* c = o->isa; c && c != objc::lookup_class("NSObject"); c = c->superclass) {
            if (c->methods.count("description")) {
                using Fn = void* (*)(const void*, objc::SEL);
                void* d = reinterpret_cast<Fn>(&objc::mlr_objc_msgSend)(obj, objc::register_selector("description"));
                if (d && cf_is_string(d)) return cf_string_utf8(d);
                break;
            }
        }
    }
    char b[160];
    std::snprintf(b, sizeof(b), "<%s: %p>", o->isa && o->isa->name ? o->isa->name : "?", obj);
    return b;
}

template <typename R = void*, typename... A>
R fw_msg(const void* obj, const char* sel, A... args) {
    using Fn = R (*)(const void*, objc::SEL, A...);
    return reinterpret_cast<Fn>(&objc::mlr_objc_msgSend)(obj, objc::register_selector(sel), args...);
}

// String encodings (NSStringEncoding).
constexpr uint64_t kEncASCII = 1, kEncUTF8 = 4, kEncLatin1 = 5, kEncUnicode = 10, kEncUTF16BE = 0x90000100,
                   kEncUTF16LE = 0x94000100, kEncUTF32 = 0x8c000100, kEncUTF32BE = 0x98000100,
                   kEncUTF32LE = 0x9c000100, kEncMacRoman = 30, kEncWindowsLatin1 = 12;

// Bytes in `enc` -> UTF-8. false: an encoding not handled here (logged by the caller).
bool decode_bytes(const uint8_t* b, size_t n, uint64_t enc, std::string* out) {
    out->clear();
    if (!b) return true;
    switch (enc) {
        case kEncUTF8: case kEncASCII: case kEncMacRoman: case 0:
            out->assign(reinterpret_cast<const char*>(b), n);
            return true;
        case kEncLatin1: case kEncWindowsLatin1:
            for (size_t i = 0; i < n; ++i) append_utf32(*out, b[i]);
            return true;
        case kEncUnicode: case kEncUTF16LE: case kEncUTF16BE: {
            const bool be = enc == kEncUTF16BE;
            std::u16string u(n / 2, u'\0');
            for (size_t i = 0; i < n / 2; ++i) {
                u[i] = be ? static_cast<char16_t>((b[2 * i] << 8) | b[2 * i + 1])
                          : static_cast<char16_t>(b[2 * i] | (b[2 * i + 1] << 8));
            }
            size_t start = (!u.empty() && u[0] == 0xFEFF) ? 1 : 0;  // NSUnicodeStringEncoding may carry a BOM
            *out = utf16_to_utf8(u.data() + start, u.size() - start);
            return true;
        }
        case kEncUTF32: case kEncUTF32LE: case kEncUTF32BE: {
            const bool be = enc == kEncUTF32BE;
            for (size_t i = 0; i + 4 <= n; i += 4) {
                uint32_t cp = be ? (uint32_t(b[i]) << 24 | uint32_t(b[i + 1]) << 16 | uint32_t(b[i + 2]) << 8 | b[i + 3])
                                 : (uint32_t(b[i]) | uint32_t(b[i + 1]) << 8 | uint32_t(b[i + 2]) << 16 | uint32_t(b[i + 3]) << 24);
                if (i == 0 && cp == 0xFEFF) continue;
                append_utf32(*out, cp);
            }
            return true;
        }
        default:
            return false;
    }
}

// UTF-8 -> bytes in `enc` (no terminator). false: not handled.
bool encode_string(const std::string& s, uint64_t enc, std::string* out) {
    out->clear();
    switch (enc) {
        case kEncUTF8: case kEncASCII: case kEncMacRoman: case kEncLatin1: case kEncWindowsLatin1: case 0:
            *out = s;
            return true;
        case kEncUnicode: case kEncUTF16LE: case kEncUTF16BE: {
            const std::u16string u = utf8_to_utf16(s);
            for (char16_t c : u) {
                if (enc == kEncUTF16BE) { out->push_back(char(c >> 8)); out->push_back(char(c & 0xFF)); }
                else { out->push_back(char(c & 0xFF)); out->push_back(char(c >> 8)); }
            }
            return true;
        }
        case kEncUTF32: case kEncUTF32LE: case kEncUTF32BE: {
            const std::u16string u = utf8_to_utf16(s);
            for (size_t i = 0; i < u.size(); ++i) {
                uint32_t cp = u[i];
                if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < u.size() && u[i + 1] >= 0xDC00 && u[i + 1] < 0xE000) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (u[i + 1] - 0xDC00);
                    ++i;
                }
                for (int k = 0; k < 4; ++k) {
                    const int sh = enc == kEncUTF32BE ? (24 - 8 * k) : 8 * k;
                    out->push_back(char((cp >> sh) & 0xFF));
                }
            }
            return true;
        }
        default:
            return false;
    }
}

// The receiver of an -init... method: a fresh NSString from +alloc (zeroed: its std::string is constructed here).
void* str_init(void* self, const std::string& s) {
    if (!self) return nullptr;
    auto* o = static_cast<CFStringObj*>(self);
    if (!instance_of(o, g_cls_nsstring)) return make_nsstring(s);
    new (&o->utf8) std::string(s);
    return o;
}

CFArrayObj* new_array(objc::ObjcClass* cls = nullptr) {
    return static_cast<CFArrayObj*>(nsarr_cls_array(cls ? cls : g_cls_nsarray, nullptr));
}
CFDictObj* new_dict(objc::ObjcClass* cls = nullptr) {
    return static_cast<CFDictObj*>(nsdict_cls_dict(cls ? cls : g_cls_nsdict, nullptr));
}
CFNumberObj* new_number(int64_t i, double f, bool is_float) {
    auto* n = static_cast<CFNumberObj*>(objc::alloc_object(g_cls_nsnumber, sizeof(CFNumberObj)));
    n->i64 = i;
    n->f64 = f;
    n->is_float = is_float;
    return n;
}
// The key object of a stored dictionary key (strings are kept as text, numbers as "\x02<value>").
void* key_object(const std::string& k) {
    if (!k.empty() && k[0] == '\x02') {
        const char* t = k.c_str() + 1;
        if (std::strpbrk(t, ".eEn")) { const double d = std::strtod(t, nullptr); return new_number(int64_t(d), d, true); }
        const long long v = std::strtoll(t, nullptr, 10);
        return new_number(v, double(v), false);
    }
    if (!k.empty() && k[0] == '\x01') return reinterpret_cast<void*>(std::strtoull(k.c_str() + 1, nullptr, 16));
    return make_nsstring(k);
}

bool objects_equal(const void* a, const void* b) {
    if (a == b) return true;
    if (!a || !b) return false;
    const CfKind ka = cf_kind_of(a), kb = cf_kind_of(b);
    if (ka == CfKind::kString && kb == CfKind::kString) return cf_string_utf8(a) == cf_string_utf8(b);
    const bool na = ka == CfKind::kNumber || ka == CfKind::kBoolean, nb = kb == CfKind::kNumber || kb == CfKind::kBoolean;
    if (na && nb) return cf_dictionary_key(a) == cf_dictionary_key(b);
    return false;
}

std::string host_path(const void* ns_path) { return cf_string_utf8(ns_path); }

void set_error_out(void** error_out, int darwin_errno, const std::string& what);

// -[NSFileManager createDirectoryAtPath:withIntermediateDirectories:...] through the game's own mkdir (path remapping,
// letter case).
bool make_dirs(const std::string& path, bool intermediates) {
    if (path.empty()) return false;
    darwin::DarwinStat st{};
    if (darwin_stat(path.c_str(), &st) == 0) return (st.st_mode & 0170000) == 0040000;
    if (intermediates) {
        const auto slash = path.find_last_of('/');
        if (slash != std::string::npos && slash > 0) make_dirs(path.substr(0, slash), true);
    }
    return darwin_mkdir(path.c_str(), 0755) == 0 || (darwin_stat(path.c_str(), &st) == 0);
}

bool remove_tree(const std::string& path) {
    darwin::DarwinStat st{};
    if (darwin_stat(path.c_str(), &st) != 0) return false;
    if ((st.st_mode & 0170000) != 0040000) return darwin_unlink(path.c_str()) == 0;
    if (void* d = darwin_opendir(path.c_str())) {
        while (darwin::DarwinDirent* e = darwin_readdir(d)) {
            const std::string n = e->d_name;
            if (n == "." || n == "..") continue;
            remove_tree(path + "/" + n);
        }
        darwin_closedir(d);
    }
    return darwin_rmdir(path.c_str()) == 0;
}

// NSError: domain / code / userInfo in a side table (the class has no ivars of ours).
struct ErrorInfo {
    void* domain = nullptr;
    int64_t code = 0;
    void* user_info = nullptr;
};
std::mutex g_err_mtx;
std::unordered_map<const void*, ErrorInfo> g_errors;

void* make_error(void* domain, int64_t code, void* user_info) {
    auto* e = objc::alloc_object(g_cls_nserror, sizeof(objc::ObjcObject));
    std::lock_guard lock(g_err_mtx);
    g_errors[e] = ErrorInfo{domain, code, user_info};
    return e;
}
void set_error_out(void** error_out, int darwin_errno, const std::string& what) {
    if (!error_out) return;
    static void* s_posix = make_nsstring("NSPOSIXErrorDomain");
    auto* info = new_dict();
    info->kv["NSLocalizedDescription"] = make_nsstring(what);
    *error_out = make_error(s_posix, darwin_errno, info);
}

// NSCondition: a mutex and a condition variable per object (side table; the class has no ivars of ours).
struct CondInfo {
    std::mutex m;
    std::condition_variable_any cv;
};
std::mutex g_cond_mtx;
std::unordered_map<const void*, std::unique_ptr<CondInfo>> g_conds;
CondInfo& cond_of(const void* self) {
    std::lock_guard lock(g_cond_mtx);
    auto& p = g_conds[self];
    if (!p) p = std::make_unique<CondInfo>();
    return *p;
}

// NSUserDefaults: values set this run (nothing is persisted; the game keeps its settings in its own .ini files).
std::mutex g_defaults_mtx;
std::unordered_map<std::string, void*> g_defaults;

}  // namespace

extern "C" void* ue4_fw_str_with_format_impl(void*, objc::SEL, void* fmt, const uint64_t* va) {
    return make_nsstring(ns_format(cf_string_utf8(fmt).c_str(), va));
}
extern "C" void* ue4_fw_str_init_with_format_impl(void* self, objc::SEL, void* fmt, const uint64_t* va) {
    return str_init(self, ns_format(cf_string_utf8(fmt).c_str(), va));
}
extern "C" void* ue4_fw_str_append_format_impl(void* self, objc::SEL, void* fmt, const uint64_t* va) {
    return make_nsstring(cf_string_utf8(self) + ns_format(cf_string_utf8(fmt).c_str(), va));
}
extern "C" void* ue4_fw_dict_with_objects_and_keys_impl(void* cls, objc::SEL, void* first, const uint64_t* va) {
    auto* d = new_dict(static_cast<objc::ObjcClass*>(cls));
    void* obj = first;
    for (size_t i = 0; obj && i < 4096; i += 2) {
        void* key = reinterpret_cast<void*>(va[i]);
        if (!key) break;
        d->kv[cf_dictionary_key(key)] = obj;
        obj = reinterpret_cast<void*>(va[i + 1]);
    }
    return d;
}
extern "C" void* ue4_fw_arr_with_objects_impl(void* cls, objc::SEL, void* first, const uint64_t* va) {
    auto* a = new_array(static_cast<objc::ObjcClass*>(cls));
    if (!first) return a;
    a->items.push_back(first);
    for (size_t i = 0; i < 4096 && va[i]; ++i) a->items.push_back(reinterpret_cast<void*>(va[i]));
    return a;
}
extern "C" void ue4_fw_nslog_impl(void* fmt, const uint64_t* va) {
    std::string s = ns_format(cf_string_utf8(fmt).c_str(), va);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    MLR_LOGI(kTag, "[NSLog] %s", s.c_str());
    if (auto* fn = g_nslog_observer.load(std::memory_order_acquire)) fn(s);
}
extern "C" void ue4_fw_exc_raise_format_impl(void*, objc::SEL, void* name, void* fmt, const uint64_t* va) {
    MLR_LOGE(kTag, "+[NSException raise:%s format:] \"%s\" (called from %p): the game raised an Objective-C exception",
             cf_string_utf8(name).c_str(), ns_format(cf_string_utf8(fmt).c_str(), va).c_str(),
             __builtin_return_address(0));
    flush_log();
    std::abort();
}

namespace {

void register_foundation_extras_impl(loader::SymbolResolver& resolver) {
    using objc::IMP;
    using objc::ObjcClass;
    using objc::ObjcObject;
    using objc::SEL;
    ObjcClass* nsobj = objc::lookup_class("NSObject");
    auto cls_or_new = [&](const char* name, ObjcClass* super, size_t size = 0) {
        ObjcClass* c = objc::lookup_class(name);
        if (!c) c = size ? objc::register_class(name, super, size) : objc::register_class(name, super);
        resolver.register_host_symbol(std::string("_OBJC_CLASS_$_") + name, c);
        resolver.register_host_symbol(std::string("_OBJC_METACLASS_$_") + name, c->isa);
        return c;
    };
#define M(cls, sel, ...) objc::register_method(cls, sel, reinterpret_cast<IMP>(__VA_ARGS__))
#define CM(cls, sel, ...) objc::register_class_method(cls, sel, reinterpret_cast<IMP>(__VA_ARGS__))

    // --- NSObject ------------------------------------------------------------------------------------------------
    M(nsobj, "isEqual:", +[](ObjcObject* self, SEL, void* other) -> bool { return self == other; });
    M(nsobj, "hash", +[](ObjcObject* self, SEL) -> uint64_t { return reinterpret_cast<uintptr_t>(self) >> 4; });
    M(nsobj, "description", +[](ObjcObject* self, SEL) -> void* {
        char b[160];
        std::snprintf(b, sizeof(b), "<%s: %p>", self && self->isa && self->isa->name ? self->isa->name : "?", self);
        return make_nsstring(b);
    });
    M(nsobj, "debugDescription", +[](ObjcObject* self, SEL) -> void* { return make_nsstring(ns_describe(self)); });
    M(nsobj, "copy", +[](ObjcObject* self, SEL) -> void* { objc::retain_object(self); return self; });
    M(nsobj, "mutableCopy", +[](ObjcObject* self, SEL) -> void* { objc::retain_object(self); return self; });
    M(nsobj, "self", +[](ObjcObject* self, SEL) -> void* { return self; });
    M(nsobj, "retainCount", +[](ObjcObject*, SEL) -> uint64_t { return 1; });
    M(nsobj, "dealloc", +[](ObjcObject*, SEL) {});  // [super dealloc] of the game's classes; memory is freed by release
    M(nsobj, "zone", +[](ObjcObject*, SEL) -> void* { return nullptr; });
    M(nsobj, "isMemberOfClass:", +[](ObjcObject* self, SEL, ObjcClass* c) -> bool { return self && self->isa == c; });
    M(nsobj, "conformsToProtocol:", +[](ObjcObject*, SEL, void*) -> bool { return false; });
    M(nsobj, "performSelector:", +[](ObjcObject* self, SEL, SEL s) -> void* {
        using Fn = void* (*)(void*, SEL);
        return reinterpret_cast<Fn>(&objc::mlr_objc_msgSend)(self, s);
    });
    M(nsobj, "performSelector:withObject:", +[](ObjcObject* self, SEL, SEL s, void* o) -> void* {
        using Fn = void* (*)(void*, SEL, void*);
        return reinterpret_cast<Fn>(&objc::mlr_objc_msgSend)(self, s, o);
    });
    CM(nsobj, "allocWithZone:", +[](ObjcClass* c, SEL, void*) -> void* { return fw_msg(c, "alloc"); });
    CM(nsobj, "initialize", +[](ObjcClass*, SEL) {});
    CM(nsobj, "conformsToProtocol:", +[](ObjcClass*, SEL, void*) -> bool { return false; });

    // --- NSString ------------------------------------------------------------------------------------------------
    ObjcClass* s = g_cls_nsstring;
    M(s, "isEqual:", +[](void* self, SEL, void* other) -> bool { return objects_equal(self, other); });
    M(s, "hash", +[](void* self, SEL) -> uint64_t { return std::hash<std::string>{}(cf_string_utf8(self)); });
    M(s, "description", +[](void* self, SEL) -> void* { return self; });
    M(s, "copy", +[](void* self, SEL) -> void* { return make_nsstring(cf_string_utf8(self)); });
    M(s, "mutableCopy", +[](void* self, SEL) -> void* { return make_nsstring(cf_string_utf8(self)); });
    M(s, "precomposedStringWithCanonicalMapping", +[](void* self, SEL) -> void* { return self; });
    CM(s, "string", +[](ObjcClass*, SEL) -> void* { return make_nsstring(""); });
    CM(s, "stringWithString:", +[](ObjcClass*, SEL, void* o) -> void* { return make_nsstring(cf_string_utf8(o)); });
    CM(s, "stringWithFormat:", &ue4_fw_str_with_format);
    M(s, "initWithFormat:", &ue4_fw_str_init_with_format);
    M(s, "stringByAppendingFormat:", &ue4_fw_str_append_format);
    M(s, "initWithString:", +[](void* self, SEL, void* o) -> void* { return str_init(self, cf_string_utf8(o)); });
    M(s, "initWithBytes:length:encoding:", +[](void* self, SEL, const uint8_t* b, uint64_t n, uint64_t enc) -> void* {
        std::string out;
        if (!decode_bytes(b, n, enc, &out)) {
            MLR_LOGW(kTag, "-[NSString initWithBytes:length:encoding:] encoding 0x%llx not handled (read as UTF-8)",
                     static_cast<unsigned long long>(enc));
            out.assign(reinterpret_cast<const char*>(b), b ? n : 0);
        }
        return str_init(self, out);
    });
    M(s, "initWithBytesNoCopy:length:encoding:freeWhenDone:",
      +[](void* self, SEL, uint8_t* b, uint64_t n, uint64_t enc, bool free_when_done) -> void* {
          std::string out;
          if (!decode_bytes(b, n, enc, &out)) out.assign(reinterpret_cast<const char*>(b), b ? n : 0);
          if (free_when_done) std::free(b);
          return str_init(self, out);
      });
    M(s, "initWithCharacters:length:", +[](void* self, SEL, const char16_t* c, uint64_t n) -> void* {
        return str_init(self, c ? utf16_to_utf8(c, n) : std::string());
    });
    M(s, "initWithData:encoding:", +[](void* self, SEL, void* data, uint64_t enc) -> void* {
        std::string out;
        if (data && cf_kind_of(data) == CfKind::kData) {
            const auto* d = static_cast<const CFDataObj*>(data);
            if (!decode_bytes(d->bytes.data(), d->bytes.size(), enc, &out)) out.assign(d->bytes.begin(), d->bytes.end());
        }
        return str_init(self, out);
    });
    M(s, "initWithContentsOfFile:", +[](void* self, SEL, void* path) -> void* {
        std::string text;
        if (FILE* f = std::fopen(darwin::remap_darwin_path(cf_string_utf8(path).c_str()).c_str(), "rb")) {
            char buf[4096];
            size_t n;
            while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
            std::fclose(f);
        } else {
            return nullptr;
        }
        return str_init(self, text);
    });
    M(s, "writeToFile:atomically:", +[](void* self, SEL, void* path, bool) -> bool {
        FILE* f = std::fopen(darwin::remap_darwin_path(cf_string_utf8(path).c_str()).c_str(), "wb");
        if (!f) return false;
        const std::string t = cf_string_utf8(self);
        const bool ok = std::fwrite(t.data(), 1, t.size(), f) == t.size();
        std::fclose(f);
        return ok;
    });
    M(s, "getCString:maxLength:encoding:", +[](void* self, SEL, char* buf, uint64_t max, uint64_t enc) -> bool {
        std::string out;
        if (!buf || max == 0 || !encode_string(cf_string_utf8(self), enc, &out)) return false;
        const size_t unit = (enc == kEncUnicode || enc == kEncUTF16LE || enc == kEncUTF16BE) ? 2
                            : (enc == kEncUTF32 || enc == kEncUTF32LE || enc == kEncUTF32BE) ? 4 : 1;
        if (out.size() + unit > max) return false;
        std::memcpy(buf, out.data(), out.size());
        std::memset(buf + out.size(), 0, unit);
        return true;
    });
    M(s, "characterAtIndex:", +[](void* self, SEL, uint64_t i) -> uint16_t {
        const std::u16string u = cf_string_utf16(self);
        return i < u.size() ? static_cast<uint16_t>(u[i]) : 0;
    });
    M(s, "componentsSeparatedByString:", +[](void* self, SEL, void* sep_obj) -> void* {
        const std::string t = cf_string_utf8(self), sep = cf_string_utf8(sep_obj);
        auto* a = new_array();
        if (sep.empty()) {
            a->items.push_back(make_nsstring(t));
            return a;
        }
        size_t pos = 0;
        for (;;) {
            const size_t at = t.find(sep, pos);
            a->items.push_back(make_nsstring(t.substr(pos, at == std::string::npos ? std::string::npos : at - pos)));
            if (at == std::string::npos) break;
            pos = at + sep.size();
        }
        return a;
    });
    M(s, "stringByReplacingOccurrencesOfString:withString:", +[](void* self, SEL, void* a, void* b) -> void* {
        std::string t = cf_string_utf8(self);
        const std::string from = cf_string_utf8(a), to = cf_string_utf8(b);
        if (!from.empty()) {
            for (size_t pos = 0; (pos = t.find(from, pos)) != std::string::npos; pos += to.size()) t.replace(pos, from.size(), to);
        }
        return make_nsstring(t);
    });
    struct NSRange64 {
        uint64_t location, length;
    };
    static auto range_of = [](void* self, void* needle_obj, uint64_t opts) -> NSRange64 {
        // UTF-16 offsets, like Foundation. Options: 1 case-insensitive, 4 backwards, 8 anchored.
        std::u16string hay = cf_string_utf16(self), needle = cf_string_utf16(needle_obj);
        if (needle.empty() || needle.size() > hay.size()) return {static_cast<uint64_t>(INT64_MAX), 0};
        if (opts & 1) {
            auto low = [](std::u16string& x) { for (auto& c : x) if (c >= u'A' && c <= u'Z') c = c - u'A' + u'a'; };
            low(hay);
            low(needle);
        }
        size_t at;
        if (opts & 8) at = (opts & 4) ? (hay.compare(hay.size() - needle.size(), needle.size(), needle) == 0 ? hay.size() - needle.size() : std::u16string::npos)
                                      : (hay.compare(0, needle.size(), needle) == 0 ? 0 : std::u16string::npos);
        else at = (opts & 4) ? hay.rfind(needle) : hay.find(needle);
        if (at == std::u16string::npos) return {static_cast<uint64_t>(INT64_MAX), 0};
        return {at, needle.size()};
    };
    M(s, "rangeOfString:", +[](void* self, SEL, void* n) -> NSRange64 { return range_of(self, n, 0); });
    M(s, "rangeOfString:options:", +[](void* self, SEL, void* n, uint64_t o) -> NSRange64 { return range_of(self, n, o); });
    M(s, "substringFromIndex:", +[](void* self, SEL, uint64_t i) -> void* {
        const std::u16string u = cf_string_utf16(self);
        return make_nsstring(i < u.size() ? utf16_to_utf8(u.data() + i, u.size() - i) : std::string());
    });
    M(s, "substringToIndex:", +[](void* self, SEL, uint64_t i) -> void* {
        const std::u16string u = cf_string_utf16(self);
        return make_nsstring(utf16_to_utf8(u.data(), std::min<size_t>(i, u.size())));
    });
    M(s, "compare:", +[](void* self, SEL, void* o) -> int64_t {
        const int c = cf_string_utf8(self).compare(cf_string_utf8(o));
        return c < 0 ? -1 : (c > 0 ? 1 : 0);
    });
    M(s, "caseInsensitiveCompare:", +[](void* self, SEL, void* o) -> int64_t {
        const int c = strcasecmp(cf_string_utf8(self).c_str(), cf_string_utf8(o).c_str());
        return c < 0 ? -1 : (c > 0 ? 1 : 0);
    });
    M(s, "lowercaseString", +[](void* self, SEL) -> void* {
        std::string t = cf_string_utf8(self);
        for (auto& c : t) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        return make_nsstring(t);
    });
    M(s, "uppercaseString", +[](void* self, SEL) -> void* {
        std::string t = cf_string_utf8(self);
        for (auto& c : t) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
        return make_nsstring(t);
    });
    M(s, "intValue", +[](void* self, SEL) -> int { return std::atoi(cf_string_utf8(self).c_str()); });
    M(s, "integerValue", +[](void* self, SEL) -> int64_t { return std::atoll(cf_string_utf8(self).c_str()); });
    M(s, "longLongValue", +[](void* self, SEL) -> int64_t { return std::atoll(cf_string_utf8(self).c_str()); });
    M(s, "floatValue", +[](void* self, SEL) -> float { return std::strtof(cf_string_utf8(self).c_str(), nullptr); });
    M(s, "doubleValue", +[](void* self, SEL) -> double { return std::strtod(cf_string_utf8(self).c_str(), nullptr); });
    M(s, "boolValue", +[](void* self, SEL) -> bool {
        const std::string t = cf_string_utf8(self);
        const char c = t.empty() ? 0 : t.find_first_not_of(" \t") == std::string::npos ? 0 : t[t.find_first_not_of(" \t")];
        return c == 'Y' || c == 'y' || c == 'T' || c == 't' || (c >= '1' && c <= '9');
    });
    M(s, "isAbsolutePath", +[](void* self, SEL) -> bool {
        const std::string t = cf_string_utf8(self);
        return !t.empty() && (t[0] == '/' || t[0] == '~');
    });
    M(s, "stringByExpandingTildeInPath", +[](void* self, SEL) -> void* {
        std::string t = cf_string_utf8(self);
        if (!t.empty() && t[0] == '~') {
            const char* home = std::getenv("HOME");
            t = std::string(home ? home : "/Users/player") + t.substr(1);
        }
        return make_nsstring(t);
    });
    M(s, "stringByStandardizingPath", +[](void* self, SEL) -> void* {
        // Collapses "//", "/./" and "x/.." the way -stringByStandardizingPath does for absolute paths.
        const std::string t = cf_string_utf8(self);
        std::vector<std::string> parts;
        size_t pos = 0;
        while (pos <= t.size()) {
            size_t at = t.find('/', pos);
            if (at == std::string::npos) at = t.size();
            const std::string part = t.substr(pos, at - pos);
            if (part == "..") {
                if (!parts.empty() && parts.back() != "..") parts.pop_back();
                else if (t.empty() || t[0] != '/') parts.push_back(part);
            } else if (!part.empty() && part != ".") {
                parts.push_back(part);
            }
            pos = at + 1;
        }
        std::string out = (!t.empty() && t[0] == '/') ? "/" : "";
        for (size_t i = 0; i < parts.size(); ++i) out += (i ? "/" : "") + parts[i];
        return make_nsstring(out.empty() ? t : out);
    });
    M(s, "stringByResolvingSymlinksInPath", +[](void* self, SEL) -> void* { return make_nsstring(cf_string_utf8(self)); });
    M(s, "pathComponents", +[](void* self, SEL) -> void* {
        const std::string t = cf_string_utf8(self);
        auto* a = new_array();
        if (!t.empty() && t[0] == '/') a->items.push_back(make_nsstring("/"));
        size_t pos = 0;
        while (pos < t.size()) {
            size_t at = t.find('/', pos);
            if (at == std::string::npos) at = t.size();
            if (at > pos) a->items.push_back(make_nsstring(t.substr(pos, at - pos)));
            pos = at + 1;
        }
        return a;
    });
    M(s, "stringByRemovingPercentEncoding", +[](void* self, SEL) -> void* {
        const std::string t = cf_string_utf8(self);
        std::string out;
        for (size_t i = 0; i < t.size(); ++i) {
            if (t[i] == '%' && i + 2 < t.size() && std::isxdigit(uint8_t(t[i + 1])) && std::isxdigit(uint8_t(t[i + 2]))) {
                out += static_cast<char>(std::strtol(t.substr(i + 1, 2).c_str(), nullptr, 16));
                i += 2;
            } else {
                out += t[i];
            }
        }
        return make_nsstring(out);
    });
    M(s, "stringByAddingPercentEncodingWithAllowedCharacters:", +[](void* self, SEL, void*) -> void* {
        // URL path / query characters stay; everything else is escaped (the game builds http URLs with it).
        const std::string t = cf_string_utf8(self);
        std::string out;
        for (unsigned char c : t) {
            if (std::isalnum(c) || std::strchr("-._~/:?=&+@!$'()*,;", c)) {
                out += static_cast<char>(c);
            } else {
                char b[4];
                std::snprintf(b, sizeof(b), "%%%02X", c);
                out += b;
            }
        }
        return make_nsstring(out);
    });
    M(s, "dataUsingEncoding:", +[](void* self, SEL, uint64_t enc) -> void* {
        std::string out;
        if (!encode_string(cf_string_utf8(self), enc, &out)) out = cf_string_utf8(self);
        auto* d = static_cast<CFDataObj*>(objc::alloc_object(g_cls_nsdata, sizeof(CFDataObj)));
        new (&d->bytes) std::vector<uint8_t>(out.begin(), out.end());
        return d;
    });
    M(s, "canBeConvertedToEncoding:", +[](void*, SEL, uint64_t) -> bool { return true; });

    // --- NSNumber ------------------------------------------------------------------------------------------------
    ObjcClass* n = g_cls_nsnumber;
    CM(n, "numberWithBool:", +[](ObjcClass*, SEL, bool v) -> void* { return v ? g_cf_boolean_true_ptr : g_cf_boolean_false_ptr; });
    CM(n, "numberWithLong:", +[](ObjcClass*, SEL, int64_t v) -> void* { return new_number(v, double(v), false); });
    CM(n, "numberWithLongLong:", +[](ObjcClass*, SEL, int64_t v) -> void* { return new_number(v, double(v), false); });
    CM(n, "numberWithUnsignedLong:", +[](ObjcClass*, SEL, uint64_t v) -> void* { return new_number(int64_t(v), double(v), false); });
    CM(n, "numberWithUnsignedLongLong:", +[](ObjcClass*, SEL, uint64_t v) -> void* { return new_number(int64_t(v), double(v), false); });
    CM(n, "numberWithUnsignedInteger:", +[](ObjcClass*, SEL, uint64_t v) -> void* { return new_number(int64_t(v), double(v), false); });
    CM(n, "numberWithShort:", +[](ObjcClass*, SEL, int16_t v) -> void* { return new_number(v, double(v), false); });
    CM(n, "numberWithChar:", +[](ObjcClass*, SEL, int8_t v) -> void* { return new_number(v, double(v), false); });
    CM(n, "numberWithFloat:", +[](ObjcClass*, SEL, float v) -> void* { return new_number(int64_t(v), double(v), true); });
    CM(n, "numberWithDouble:", +[](ObjcClass*, SEL, double v) -> void* { return new_number(int64_t(v), v, true); });
    M(n, "longValue", +[](CFNumberObj* x, SEL) -> int64_t { return x ? (x->is_float ? int64_t(x->f64) : x->i64) : 0; });
    M(n, "longLongValue", +[](CFNumberObj* x, SEL) -> int64_t { return x ? (x->is_float ? int64_t(x->f64) : x->i64) : 0; });
    M(n, "unsignedLongValue", +[](CFNumberObj* x, SEL) -> uint64_t { return x ? (x->is_float ? uint64_t(x->f64) : uint64_t(x->i64)) : 0; });
    M(n, "unsignedLongLongValue", +[](CFNumberObj* x, SEL) -> uint64_t { return x ? (x->is_float ? uint64_t(x->f64) : uint64_t(x->i64)) : 0; });
    M(n, "isEqual:", +[](void* self, SEL, void* o) -> bool { return objects_equal(self, o); });
    M(n, "isEqualToNumber:", +[](void* self, SEL, void* o) -> bool { return objects_equal(self, o); });
    M(n, "hash", +[](void* self, SEL) -> uint64_t { return std::hash<std::string>{}(cf_dictionary_key(self)); });
    M(n, "stringValue", +[](void* self, SEL) -> void* { return make_nsstring(ns_describe(self)); });
    M(n, "description", +[](void* self, SEL) -> void* { return make_nsstring(ns_describe(self)); });

    // --- NSArray / NSMutableArray --------------------------------------------------------------------------------
    ObjcClass* a = g_cls_nsarray;
    CM(a, "arrayWithObject:", +[](ObjcClass* c, SEL, void* o) -> void* {
        auto* r = new_array(c);
        if (o) r->items.push_back(o);
        return r;
    });
    CM(a, "arrayWithObjects:", &ue4_fw_arr_with_objects);
    CM(a, "arrayWithObjects:count:", +[](ObjcClass* c, SEL, void* const* objs, uint64_t cnt) -> void* {
        auto* r = new_array(c);
        for (uint64_t i = 0; objs && i < cnt; ++i) if (objs[i]) r->items.push_back(objs[i]);
        return r;
    });
    CM(a, "arrayWithArray:", +[](ObjcClass* c, SEL, CFArrayObj* o) -> void* {
        auto* r = new_array(c);
        if (o && cf_kind_of(o) == CfKind::kArray) r->items = o->items;
        return r;
    });
    M(a, "initWithObjects:count:", +[](CFArrayObj* self, SEL, void* const* objs, uint64_t cnt) -> void* {
        nsarr_init(self, nullptr);
        for (uint64_t i = 0; self && objs && i < cnt; ++i) if (objs[i]) self->items.push_back(objs[i]);
        return self;
    });
    M(a, "initWithArray:", +[](CFArrayObj* self, SEL, CFArrayObj* o) -> void* {
        nsarr_init(self, nullptr);
        if (self && o && cf_kind_of(o) == CfKind::kArray) self->items = o->items;
        return self;
    });
    M(a, "copy", +[](CFArrayObj* self, SEL) -> void* {
        auto* r = new_array();
        if (self) r->items = self->items;
        return r;
    });
    M(a, "mutableCopy", +[](CFArrayObj* self, SEL) -> void* {
        auto* r = new_array(g_cls_nsmutable_array);
        if (self) r->items = self->items;
        return r;
    });
    M(a, "componentsJoinedByString:", +[](CFArrayObj* self, SEL, void* sep) -> void* {
        std::string out;
        const std::string sp = cf_string_utf8(sep);
        for (size_t i = 0; self && i < self->items.size(); ++i) out += (i ? sp : "") + ns_describe(self->items[i]);
        return make_nsstring(out);
    });
    M(a, "isEqualToArray:", +[](CFArrayObj* self, SEL, CFArrayObj* o) -> bool {
        if (!self || !o || self->items.size() != o->items.size()) return self == o;
        for (size_t i = 0; i < self->items.size(); ++i) if (!objects_equal(self->items[i], o->items[i])) return false;
        return true;
    });
    M(a, "description", +[](void* self, SEL) -> void* { return make_nsstring(ns_describe(self)); });
    // Membership by -isEqual: as in Foundation (strings by text). FCocoaRunLoopSource::Process keeps a task when its
    // run-mode array contains the current mode, a fresh string from CFRunLoopCopyCurrentMode: by address no
    // main-thread call ever ran and the game thread waited forever (run 0.1.6).
    M(a, "containsObject:", +[](CFArrayObj* self, SEL, void* o) -> bool {
        if (!self) return false;
        for (void* x : self->items) if (objects_equal(x, o)) return true;
        return false;
    });
    M(a, "indexOfObject:", +[](CFArrayObj* self, SEL, void* o) -> uint64_t {
        for (size_t i = 0; self && i < self->items.size(); ++i) if (objects_equal(self->items[i], o)) return i;
        return static_cast<uint64_t>(INT64_MAX);  // NSNotFound
    });
    ObjcClass* ma = g_cls_nsmutable_array;
    M(ma, "removeObject:", +[](CFArrayObj* self, SEL, void* o) {
        if (!self) return;
        auto& v = self->items;
        v.erase(std::remove_if(v.begin(), v.end(), [o](void* x) { return objects_equal(x, o); }), v.end());
    });
    M(ma, "addObjectsFromArray:", +[](CFArrayObj* self, SEL, CFArrayObj* o) {
        if (self && o && cf_kind_of(o) == CfKind::kArray) self->items.insert(self->items.end(), o->items.begin(), o->items.end());
    });
    M(ma, "insertObject:atIndex:", +[](CFArrayObj* self, SEL, void* o, uint64_t i) {
        if (self && o) self->items.insert(self->items.begin() + static_cast<ptrdiff_t>(std::min<size_t>(i, self->items.size())), o);
    });
    M(ma, "removeObjectAtIndex:", +[](CFArrayObj* self, SEL, uint64_t i) {
        if (self && i < self->items.size()) self->items.erase(self->items.begin() + static_cast<ptrdiff_t>(i));
    });
    M(ma, "removeLastObject", +[](CFArrayObj* self, SEL) { if (self && !self->items.empty()) self->items.pop_back(); });
    M(ma, "replaceObjectAtIndex:withObject:", +[](CFArrayObj* self, SEL, uint64_t i, void* o) {
        if (self && i < self->items.size() && o) self->items[i] = o;
    });
    M(ma, "setObject:atIndexedSubscript:", +[](CFArrayObj* self, SEL, void* o, uint64_t i) {
        if (!self || !o) return;
        if (i < self->items.size()) self->items[i] = o;
        else if (i == self->items.size()) self->items.push_back(o);
    });

    // --- NSDictionary / NSMutableDictionary ----------------------------------------------------------------------
    ObjcClass* d = g_cls_nsdict;
    CM(d, "dictionaryWithObject:forKey:", +[](ObjcClass* c, SEL, void* v, void* k) -> void* {
        auto* r = new_dict(c);
        if (v && k) r->kv[cf_dictionary_key(k)] = v;
        return r;
    });
    CM(d, "dictionaryWithObjects:forKeys:", +[](ObjcClass* c, SEL, CFArrayObj* vals, CFArrayObj* keys) -> void* {
        auto* r = new_dict(c);
        for (size_t i = 0; vals && keys && i < vals->items.size() && i < keys->items.size(); ++i) {
            if (keys->items[i] && vals->items[i]) r->kv[cf_dictionary_key(keys->items[i])] = vals->items[i];
        }
        return r;
    });
    CM(d, "dictionaryWithObjectsAndKeys:", &ue4_fw_dict_with_objects_and_keys);
    CM(d, "dictionaryWithDictionary:", +[](ObjcClass* c, SEL, CFDictObj* o) -> void* {
        auto* r = new_dict(c);
        if (o && cf_kind_of(o) == CfKind::kDictionary) r->kv = o->kv;
        return r;
    });
    M(d, "initWithObjects:forKeys:", +[](CFDictObj* self, SEL, CFArrayObj* vals, CFArrayObj* keys) -> void* {
        nsdict_init(self, nullptr);
        for (size_t i = 0; self && vals && keys && i < vals->items.size() && i < keys->items.size(); ++i) {
            if (keys->items[i] && vals->items[i]) self->kv[cf_dictionary_key(keys->items[i])] = vals->items[i];
        }
        return self;
    });
    M(d, "allKeys", +[](CFDictObj* self, SEL) -> void* {
        auto* r = new_array();
        if (self) for (auto& [k, v] : self->kv) r->items.push_back(key_object(k));
        return r;
    });
    M(d, "allValues", +[](CFDictObj* self, SEL) -> void* {
        auto* r = new_array();
        if (self) for (auto& [k, v] : self->kv) r->items.push_back(v);
        return r;
    });
    M(d, "valueForKey:", &nsdict_objectForKey);
    M(d, "copy", +[](CFDictObj* self, SEL) -> void* {
        auto* r = new_dict();
        if (self) r->kv = self->kv;
        return r;
    });
    M(d, "mutableCopy", +[](CFDictObj* self, SEL) -> void* {
        auto* r = new_dict(g_cls_nsmutable_dict);
        if (self) r->kv = self->kv;
        return r;
    });
    ObjcClass* md = g_cls_nsmutable_dict;
    M(md, "removeObjectForKey:", +[](CFDictObj* self, SEL, void* k) { if (self && k) self->kv.erase(cf_dictionary_key(k)); });
    M(md, "removeAllObjects", +[](CFDictObj* self, SEL) { if (self) self->kv.clear(); });
    M(md, "setValue:forKey:", &nsdict_setObjectForKey);
    M(md, "setObject:forKeyedSubscript:", &nsdict_setObjectForKey);
    M(md, "addEntriesFromDictionary:", +[](CFDictObj* self, SEL, CFDictObj* o) {
        if (self && o && cf_kind_of(o) == CfKind::kDictionary) for (auto& [k, v] : o->kv) self->kv[k] = v;
    });

    // --- NSFileManager (through the game's own stat / mkdir: path remapping and letter case) -------------------
    ObjcClass* fm = g_cls_nsfilemanager;
    M(fm, "fileExistsAtPath:", +[](void*, SEL, void* p) -> bool {
        darwin::DarwinStat st{};
        return darwin_stat(host_path(p).c_str(), &st) == 0;
    });
    M(fm, "fileExistsAtPath:isDirectory:", +[](void*, SEL, void* p, bool* is_dir) -> bool {
        darwin::DarwinStat st{};
        const bool ok = darwin_stat(host_path(p).c_str(), &st) == 0;
        if (is_dir) *is_dir = ok && (st.st_mode & 0170000) == 0040000;
        return ok;
    });
    M(fm, "isReadableFileAtPath:", +[](void*, SEL, void* p) -> bool { return darwin_access(host_path(p).c_str(), 4) == 0; });
    M(fm, "isWritableFileAtPath:", +[](void*, SEL, void* p) -> bool { return darwin_access(host_path(p).c_str(), 2) == 0; });
    M(fm, "isExecutableFileAtPath:", +[](void*, SEL, void* p) -> bool { return darwin_access(host_path(p).c_str(), 1) == 0; });
    M(fm, "isFilePackageAtPath:", +[](void*, SEL, void* p) -> bool {
        const std::string t = host_path(p);
        return t.size() > 4 && t.compare(t.size() - 4, 4, ".app") == 0;
    });
    M(fm, "createDirectoryAtPath:withIntermediateDirectories:attributes:error:",
      +[](void*, SEL, void* p, bool inter, void*, void** err) -> bool {
          const std::string t = host_path(p);
          if (make_dirs(t, inter)) return true;
          MLR_LOGW(kTag, "-[NSFileManager createDirectoryAtPath:] failed: '%s' (errno %d)", t.c_str(), *darwin::darwin_errno_ptr());
          set_error_out(err, *darwin::darwin_errno_ptr(), "cannot create " + t);
          return false;
      });
    M(fm, "removeItemAtPath:error:", +[](void*, SEL, void* p, void** err) -> bool {
        const std::string t = host_path(p);
        if (remove_tree(t)) return true;
        set_error_out(err, *darwin::darwin_errno_ptr(), "cannot remove " + t);
        return false;
    });
    M(fm, "contentsOfDirectoryAtPath:error:", +[](void*, SEL, void* p, void** err) -> void* {
        void* dir = darwin_opendir(host_path(p).c_str());
        if (!dir) {
            set_error_out(err, *darwin::darwin_errno_ptr(), "cannot list " + host_path(p));
            return nullptr;
        }
        auto* r = new_array();
        while (darwin::DarwinDirent* e = darwin_readdir(dir)) {
            const std::string nm = e->d_name;
            if (nm != "." && nm != "..") r->items.push_back(make_nsstring(nm));
        }
        darwin_closedir(dir);
        return r;
    });
    M(fm, "currentDirectoryPath", +[](void*, SEL) -> void* {
        char b[4096];
        return make_nsstring(::getcwd(b, sizeof(b)) ? b : "/");
    });
    M(fm, "changeCurrentDirectoryPath:", +[](void*, SEL, void* p) -> bool {
        return ::chdir(darwin::remap_darwin_path(host_path(p).c_str()).c_str()) == 0;
    });
    M(fm, "fileSystemRepresentationWithPath:", +[](void*, SEL, void* p) -> const char* {
        // An autoreleased C string in Foundation; kept for the run here (few calls).
        return strdup(host_path(p).c_str());
    });

    // --- NSProcessInfo ---------------------------------------------------------------------------------------------
    ObjcClass* pi = g_cls_nsprocessinfo;
    M(pi, "arguments", +[](void*, SEL) -> void* {
        auto* r = new_array();
        r->items.push_back(make_nsstring(g_bundle_dir + "/Contents/MacOS/" + g_executable_name));
        return r;
    });
    M(pi, "disableSuddenTermination", +[](void*, SEL) {});
    M(pi, "enableSuddenTermination", +[](void*, SEL) {});
    M(pi, "disableAutomaticTermination:", +[](void*, SEL, void*) {});
    M(pi, "beginActivityWithOptions:reason:", +[](void*, SEL, uint64_t, void*) -> void* {
        return objc::alloc_object(objc::lookup_class("NSObject"), sizeof(ObjcObject));
    });
    M(pi, "endActivity:", +[](void*, SEL, void*) {});
    M(pi, "processName", +[](void*, SEL) -> void* { return make_nsstring(g_executable_name); });
    M(pi, "processIdentifier", +[](void*, SEL) -> int { return ::getpid(); });
    M(pi, "hostName", +[](void*, SEL) -> void* { return make_nsstring("localhost"); });
    M(pi, "globallyUniqueString", +[](void*, SEL) -> void* {
        static std::atomic<uint64_t> s_n{0};
        char b[96];
        std::snprintf(b, sizeof(b), "LOPORT-%d-%llu-%llu", ::getpid(),
                      static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count()),
                      static_cast<unsigned long long>(s_n.fetch_add(1)));
        return make_nsstring(b);
    });
    M(pi, "environment", +[](void*, SEL) -> void* {
        auto* r = new_dict();
        for (char** e = environ; e && *e; ++e) {
            const char* eq = std::strchr(*e, '=');
            if (eq) r->kv[std::string(*e, static_cast<size_t>(eq - *e))] = make_nsstring(eq + 1);
        }
        return r;
    });
    M(pi, "isLowPowerModeEnabled", +[](void*, SEL) -> bool { return false; });
    M(pi, "thermalState", +[](void*, SEL) -> int64_t { return 0; });
    M(pi, "isOperatingSystemAtLeastVersion:", +[](void*, SEL, const int64_t* v) -> bool {
        return !v || v[0] < 15 || (v[0] == 15 && v[1] <= 5);
    });
    M(pi, "systemUptime", +[](void*, SEL) -> double {
        timespec ts{};
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return double(ts.tv_sec) + double(ts.tv_nsec) * 1e-9;
    });

    // --- NSError -------------------------------------------------------------------------------------------------
    ObjcClass* er = g_cls_nserror;
    CM(er, "errorWithDomain:code:userInfo:", +[](ObjcClass*, SEL, void* dom, int64_t code, void* info) -> void* {
        return make_error(dom, code, info);
    });
    M(er, "initWithDomain:code:userInfo:", +[](void* self, SEL, void* dom, int64_t code, void* info) -> void* {
        std::lock_guard lock(g_err_mtx);
        g_errors[self] = ErrorInfo{dom, code, info};
        return self;
    });
    M(er, "code", +[](void* self, SEL) -> int64_t {
        std::lock_guard lock(g_err_mtx);
        auto it = g_errors.find(self);
        return it == g_errors.end() ? 0 : it->second.code;
    });
    M(er, "domain", +[](void* self, SEL) -> void* {
        std::lock_guard lock(g_err_mtx);
        auto it = g_errors.find(self);
        return it == g_errors.end() ? nullptr : it->second.domain;
    });
    M(er, "userInfo", +[](void* self, SEL) -> void* {
        std::lock_guard lock(g_err_mtx);
        auto it = g_errors.find(self);
        return it == g_errors.end() ? nullptr : it->second.user_info;
    });
    M(er, "localizedDescription", +[](void* self, SEL) -> void* {
        ErrorInfo info;
        {
            std::lock_guard lock(g_err_mtx);
            auto it = g_errors.find(self);
            if (it != g_errors.end()) info = it->second;
        }
        if (info.user_info && cf_kind_of(info.user_info) == CfKind::kDictionary) {
            auto& kv = static_cast<CFDictObj*>(info.user_info)->kv;
            auto it = kv.find("NSLocalizedDescription");
            if (it != kv.end()) return it->second;
        }
        char b[256];
        std::snprintf(b, sizeof(b), "The operation couldn't be completed. (%s error %lld.)",
                      cf_string_utf8(info.domain).c_str(), static_cast<long long>(info.code));
        return make_nsstring(b);
    });
    for (const char* sel : {"localizedFailureReason", "localizedRecoverySuggestion", "localizedRecoveryOptions"}) {
        M(er, sel, +[](void*, SEL) -> void* { return nullptr; });
    }

    // --- NSURL -----------------------------------------------------------------------------------------------------
    ObjcClass* url = g_cls_nsurl;
    CM(url, "fileURLWithPath:isDirectory:", +[](ObjcClass* c, SEL, void* p, bool) -> void* {
        return nsurl_fileURLWithPath(c, nullptr, p);
    });
    CM(url, "URLWithString:", +[](ObjcClass* c, SEL, void* str) -> void* {
        std::string t = cf_string_utf8(str);
        if (t.rfind("file://", 0) == 0) t = t.substr(7);
        auto* u = static_cast<CFStringObj*>(objc::alloc_object(c ? c : g_cls_nsurl, sizeof(CFStringObj)));
        new (&u->utf8) std::string(t);
        return u;
    });
    M(url, "absoluteString", +[](CFStringObj* self, SEL) -> void* {
        if (!self) return nullptr;
        const std::string& t = self->utf8;
        return make_nsstring(t.find("://") == std::string::npos ? "file://" + t : t);
    });
    M(url, "scheme", +[](CFStringObj* self, SEL) -> void* {
        if (!self) return nullptr;
        const auto at = self->utf8.find("://");
        return make_nsstring(at == std::string::npos ? std::string("file") : self->utf8.substr(0, at));
    });
    M(url, "isFileURL", +[](CFStringObj* self, SEL) -> bool { return self && self->utf8.find("://") == std::string::npos; });

    // --- NSBundle ------------------------------------------------------------------------------------------------
    if (ObjcClass* b = objc::lookup_class("NSBundle")) {
        M(b, "bundleURL", +[](void* self, SEL) -> void* { return nsurl_fileURLWithPath(g_cls_nsurl, nullptr, fw_msg(self, "bundlePath")); });
        M(b, "executableURL", +[](void* self, SEL) -> void* { return nsurl_fileURLWithPath(g_cls_nsurl, nullptr, fw_msg(self, "executablePath")); });
        M(b, "localizedStringForKey:value:table:", +[](void*, SEL, void* key, void* value, void*) -> void* {
            return (value && !cf_string_utf8(value).empty()) ? value : key;
        });
        CM(b, "bundleWithPath:", +[](ObjcClass* c, SEL, void* p) -> void* {
            // Only the game's own bundle exists here.
            const std::string t = cf_string_utf8(p);
            if (t == g_bundle_dir || t == g_bundle_dir + "/") return fw_msg(c, "mainBundle");
            MLR_LOGW(kTag, "+[NSBundle bundleWithPath:'%s']: not the game's bundle, nil", t.c_str());
            return nullptr;
        });
        CM(b, "bundleWithURL:", +[](ObjcClass* c, SEL, CFStringObj* u) -> void* {
            const std::string t = u ? u->utf8 : std::string();
            if (t == g_bundle_dir || t == g_bundle_dir + "/") return fw_msg(c, "mainBundle");
            return nullptr;
        });
    }

    // --- NSLocale (CoreFoundation) -------------------------------------------------------------------------------
    ObjcClass* loc = cls_or_new("NSLocale", nsobj);
    CM(loc, "currentLocale", +[](ObjcClass* c, SEL) -> void* {
        static ObjcObject* s_loc = objc::alloc_object(c, sizeof(ObjcObject));
        return s_loc;
    });
    CM(loc, "systemLocale", +[](ObjcClass* c, SEL) -> void* { return fw_msg(c, "currentLocale"); });
    CM(loc, "autoupdatingCurrentLocale", +[](ObjcClass* c, SEL) -> void* { return fw_msg(c, "currentLocale"); });
    CM(loc, "preferredLanguages", +[](ObjcClass*, SEL) -> void* {
        auto* r = new_array();
        r->items.push_back(make_nsstring("en-US"));
        return r;
    });
    M(loc, "localeIdentifier", +[](void*, SEL) -> void* { return make_nsstring("en_US"); });
    M(loc, "languageCode", +[](void*, SEL) -> void* { return make_nsstring("en"); });
    M(loc, "countryCode", +[](void*, SEL) -> void* { return make_nsstring("US"); });
    M(loc, "objectForKey:", +[](void*, SEL, void* key) -> void* {
        const std::string k = cf_string_utf8(key);
        if (k == "kCFLocaleLanguageCodeKey" || k == "languageCode") return make_nsstring("en");
        if (k == "kCFLocaleCountryCodeKey" || k == "countryCode") return make_nsstring("US");
        if (k == "currency") return make_nsstring("USD");
        if (k == "currencySymbol") return make_nsstring("$");
        if (k == "locale:identifier" || k == "kCFLocaleIdentifierKey") return make_nsstring("en_US");
        MLR_LOGW(kTag, "-[NSLocale objectForKey:'%s']: nil", k.c_str());
        return nullptr;
    });

    // --- NSUserDefaults --------------------------------------------------------------------------------------------
    ObjcClass* ud = cls_or_new("NSUserDefaults", nsobj);
    CM(ud, "standardUserDefaults", +[](ObjcClass* c, SEL) -> void* {
        static ObjcObject* s_ud = objc::alloc_object(c, sizeof(ObjcObject));
        return s_ud;
    });
    static auto ud_get = [](void* key) -> void* {
        std::lock_guard lock(g_defaults_mtx);
        auto it = g_defaults.find(cf_string_utf8(key));
        return it == g_defaults.end() ? nullptr : it->second;
    };
    M(ud, "objectForKey:", +[](void*, SEL, void* k) -> void* { return ud_get(k); });
    M(ud, "stringForKey:", +[](void*, SEL, void* k) -> void* { void* v = ud_get(k); return cf_is_string(v) ? v : nullptr; });
    M(ud, "boolForKey:", +[](void*, SEL, void* k) -> bool {
        CfNumberValue v;
        return cf_number_value(ud_get(k), &v) && (v.is_float ? v.f != 0 : v.i != 0);
    });
    M(ud, "integerForKey:", +[](void*, SEL, void* k) -> int64_t {
        CfNumberValue v;
        return cf_number_value(ud_get(k), &v) ? (v.is_float ? int64_t(v.f) : v.i) : 0;
    });
    M(ud, "setObject:forKey:", +[](void*, SEL, void* v, void* k) {
        std::lock_guard lock(g_defaults_mtx);
        if (v) g_defaults[cf_string_utf8(k)] = v;
        else g_defaults.erase(cf_string_utf8(k));
    });
    M(ud, "setBool:forKey:", +[](void*, SEL, bool v, void* k) {
        std::lock_guard lock(g_defaults_mtx);
        g_defaults[cf_string_utf8(k)] = v ? g_cf_boolean_true_ptr : g_cf_boolean_false_ptr;
    });
    M(ud, "setInteger:forKey:", +[](void*, SEL, int64_t v, void* k) {
        std::lock_guard lock(g_defaults_mtx);
        g_defaults[cf_string_utf8(k)] = new_number(v, double(v), false);
    });
    M(ud, "removeObjectForKey:", +[](void*, SEL, void* k) {
        std::lock_guard lock(g_defaults_mtx);
        g_defaults.erase(cf_string_utf8(k));
    });
    M(ud, "registerDefaults:", +[](void*, SEL, CFDictObj* dict) {
        if (!dict || cf_kind_of(dict) != CfKind::kDictionary) return;
        std::lock_guard lock(g_defaults_mtx);
        for (auto& [k, v] : dict->kv) g_defaults.emplace(k, v);
    });
    M(ud, "synchronize", +[](void*, SEL) -> bool { return true; });

    // --- NSCondition / NSLock ------------------------------------------------------------------------------------
    for (const char* name : {"NSCondition", "NSLock", "NSRecursiveLock"}) {
        ObjcClass* c = cls_or_new(name, nsobj);
        M(c, "lock", +[](void* self, SEL) { cond_of(self).m.lock(); });
        M(c, "unlock", +[](void* self, SEL) { cond_of(self).m.unlock(); });
        M(c, "tryLock", +[](void* self, SEL) -> bool { return cond_of(self).m.try_lock(); });
    }
    if (ObjcClass* c = objc::lookup_class("NSCondition")) {
        M(c, "wait", +[](void* self, SEL) {
            CondInfo& ci = cond_of(self);
            std::unique_lock<std::mutex> lk(ci.m, std::adopt_lock);
            ci.cv.wait(lk);
            lk.release();
        });
        M(c, "waitUntilDate:", +[](void* self, SEL, void* date) -> bool {
            // NSDate here holds seconds from now (see +[NSDate dateWithTimeIntervalSinceNow:]).
            struct NSDateObj : ObjcObject { double abs_time; };
            double sec = date ? static_cast<NSDateObj*>(date)->abs_time : 0.0;
            sec = std::clamp(sec, 0.0, 3600.0 * 24);
            CondInfo& ci = cond_of(self);
            std::unique_lock<std::mutex> lk(ci.m, std::adopt_lock);
            const bool signaled = ci.cv.wait_for(lk, std::chrono::duration<double>(sec)) == std::cv_status::no_timeout;
            lk.release();
            return signaled;
        });
        M(c, "signal", +[](void* self, SEL) { cond_of(self).cv.notify_one(); });
        M(c, "broadcast", +[](void* self, SEL) { cond_of(self).cv.notify_all(); });
    }

    // --- NSAppleEventManager (Apple events do not exist here: handlers are accepted and never called) -------------
    ObjcClass* aem = cls_or_new("NSAppleEventManager", nsobj);
    CM(aem, "sharedAppleEventManager", +[](ObjcClass* c, SEL) -> void* {
        static ObjcObject* s_mgr = objc::alloc_object(c, sizeof(ObjcObject));
        return s_mgr;
    });
    M(aem, "setEventHandler:andSelector:forEventClass:andEventID:", +[](void*, SEL, void*, SEL, uint32_t, uint32_t) {});
    M(aem, "removeEventHandlerForEventClass:andEventID:", +[](void*, SEL, uint32_t, uint32_t) {});

    // --- NSException -----------------------------------------------------------------------------------------------
    ObjcClass* exc = cls_or_new("NSException", nsobj);
    CM(exc, "raise:format:", &ue4_fw_exc_raise_format);
#undef M
#undef CM
    MLR_LOGI(kTag, "Foundation for UE4 registered (NSObject / NSString / NSNumber / NSArray / NSDictionary / "
             "NSFileManager / NSProcessInfo / NSError / NSURL / NSBundle / NSLocale / NSUserDefaults / NSCondition)");
}

}  // namespace

void register_foundation_extras(loader::SymbolResolver& resolver) {
    register_foundation_extras_impl(resolver);
    auto reg_cf = [&](const char* name, auto ptr) {
        resolver.register_host_library_symbol("CoreFoundation", name, reinterpret_cast<void*>(ptr));
    };
    reg_cf("_CFDictionaryCreateMutable", &cf_dict_create_mutable);
    reg_cf("_CFDictionarySetValue", &cf_dict_set_value);
    reg_cf("_CFDictionaryAddValue", &cf_dict_add_value);
    reg_cf("_CFDictionaryContainsKey", &cf_dict_contains_key);
    reg_cf("_CFDictionaryApplyFunction", &cf_dict_apply);
    reg_cf("_CFNumberCreate", &cf_number_create);
    reg_cf("_CFBooleanGetValue", &cf_boolean_get_value);
    reg_cf("_CFEqual", &cf_equal);
    // NSLog that formats its arguments (the core's prints the format string only): UE4 writes its whole log through
    // NSLog(@"[UE4] %s", ...), and the engine module's observer reads the fatal-error text from those lines.
    resolver.register_host_library_symbol("Foundation", "_NSLog", reinterpret_cast<void*>(&ue4_fw_nslog));
}

