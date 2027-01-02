// Between guest.cpp, which has libocerz.so open, and guest32.cpp, which runs a 32-bit program with it.
#pragma once

#include <cstdint>
#include <string>

#include "guest.hpp"

struct OcerzM32Method;
struct OcerzM32Symbol;
struct OcerzHostFn;

namespace machlator::x86 {

// What of the library is used, by the names there: ocerz_m32_main, ocerz_host_find, ocerz_host_code, ocerz_m32_symbol,
// ocerz_m32_describe, ocerz_m32_method, ocerz_m32_object_kind, ocerz_m32_address, ocerz_m32_object, ocerz_m32_loaded,
// ocerz_m32_program_symbol, ocerz_m32_blank_text, ocerz_m32_keep_order.
struct Library32 {
    int (*main)(const char* path, int argc, char** argv, char** envp) = nullptr;
    OcerzHostFn* (*host_find)(uint64_t fn) = nullptr;
    int (*host_code)(uint64_t at) = nullptr;
    void* (**symbol)(const char* name) = nullptr;
    int (**describe)(const char* name, OcerzM32Symbol* out) = nullptr;
    int (**method)(const void* imp, const char* selector, OcerzM32Method* out) = nullptr;
    int (**object_kind)(const void* at) = nullptr;
    uint32_t (*address)(void* host) = nullptr;
    void* (*object)(uint32_t guest) = nullptr;
    void (**loaded)(void) = nullptr;
    void* (*program_symbol)(const char* name) = nullptr;
    int (*blank_text)(const char* text) = nullptr;
    int (*keep_order)(const char* prefix) = nullptr;
};
void prepare_guest32(const Library32& library);

}  // namespace machlator::x86
