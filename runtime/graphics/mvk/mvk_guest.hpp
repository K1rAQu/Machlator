#pragma once

// The Vulkan functions as an Intel program is given them. It calls the driver's own functions, through the translator, which
// has to know how each takes its arguments: that comes from Vulkan's headers. And it may bring functions of its own to
// allocate memory with (VkAllocationCallbacks): the driver, which would call them as arm64 code, never hears of them. An
// implementation may allocate with whatever it likes, so nothing is missing.
// Include after vk_context.hpp or <vulkan/vulkan_core.h>.

#include <atomic>
#include <string_view>
#include <type_traits>
#include <unordered_map>

#include "../../x86/guest.hpp"

namespace machlator::gfx::mvk::guest {

template <typename Name, typename F> struct Command;
template <typename Name, typename R, typename... A>
struct Command<Name, R(VKAPI_PTR*)(A...)> {
    using Fn = R(VKAPI_PTR*)(A...);
    static constexpr bool kTakesCallbacks = (std::is_same_v<A, const VkAllocationCallbacks*> || ...);
    static inline std::atomic<Fn> s_real{nullptr};

    template <typename T> static T without(T v) {
        if constexpr (std::is_same_v<T, const VkAllocationCallbacks*>) return nullptr;
        else return v;
    }
    static VKAPI_ATTR R VKAPI_CALL call(A... a) { return s_real.load(std::memory_order_relaxed)(without<A>(a)...); }

    static PFN_vkVoidFunction given(PFN_vkVoidFunction fn) {
        if constexpr (kTakesCallbacks) {
            s_real.store(reinterpret_cast<Fn>(fn), std::memory_order_relaxed);
            fn = reinterpret_cast<PFN_vkVoidFunction>(&call);
        }
        x86::host_fn_noted(reinterpret_cast<const void*>(fn), x86::notation<R, A...>());
        return fn;
    }
};

struct Known {
    PFN_vkVoidFunction (*given)(PFN_vkVoidFunction fn);
    const char* notation;
    bool takes_callbacks;
};
template <typename Name, typename F> struct Notation;
template <typename Name, typename R, typename... A> struct Notation<Name, R(VKAPI_PTR*)(A...)> {
    static const char* text() { return x86::notation<R, A...>(); }
};

inline const Known* known(std::string_view name) {
    static const auto* const table = [] {
        auto* t = new std::unordered_map<std::string_view, Known>;
#define MLR_VK(fn)                                                                                                      \
    {                                                                                                                   \
        struct Name;                                                                                                    \
        t->emplace(#fn, Known{&Command<Name, PFN_##fn>::given, Notation<Name, PFN_##fn>::text(),                        \
                              Command<Name, PFN_##fn>::kTakesCallbacks});                                               \
    }
#include "mvk_functions.inc"
#undef MLR_VK
        return t;
    }();
    const auto it = table->find(name);
    return it != table->end() ? &it->second : nullptr;
}

// What the program gets for `fn`, the function that `name` leads to. `ours`: one of the runtime's, which looks at no
// callbacks. Null: the driver's function would be given the program's callbacks, and what else it takes is not known here.
inline PFN_vkVoidFunction given(std::string_view name, PFN_vkVoidFunction fn, bool ours) {
    if (!fn) return nullptr;
    if (const Known* k = known(name)) return k->given(fn);
    if (!ours && (name.starts_with("vkCreate") || name.starts_with("vkDestroy") || name.starts_with("vkRegister"))) return nullptr;
    x86::host_fn_any(reinterpret_cast<const void*>(fn));  // integers, pointers and floats: Vulkan passes no structure by value
    return fn;
}

}  // namespace machlator::gfx::mvk::guest
