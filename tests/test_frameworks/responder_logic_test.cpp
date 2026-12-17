// runtime/frameworks/responder_logic.hpp: which object of the responder chain gets an event, and which method gets text.

#include "../../runtime/frameworks/responder_logic.hpp"

#include <cstdio>
#include <cstring>
#include <map>
#include <set>

namespace rl = machlator::frameworks::responder;

namespace {

int g_failed = 0;
#define CHECK(x) ((x) ? void() : (void)(++g_failed, std::printf("FAILED line %d: %s\n", __LINE__, #x)))

struct Links {
    std::map<void*, void*> explicit_, controller, view, window;
    static void* at(const std::map<void*, void*>& m, void* k) {
        const auto it = m.find(k);
        return it == m.end() ? nullptr : it->second;
    }
    void* explicit_next(void* r) const { return at(explicit_, r); }
    void* controller_of(void* r) const { return at(controller, r); }
    void* view_of(void* r) const { return at(view, r); }
    void* window_of(void* r) const { return at(window, r); }
};

char g_objects[5];
void *const kView = &g_objects[0], *const kController = &g_objects[1], *const kWindow = &g_objects[2], *const kOther = &g_objects[3];

void* who(const Links& l, void* from, std::set<void*> takers) {
    return rl::find(from, l, [&](void* o) { return takers.count(o) != 0; });
}
bool same(const char* a, const char* b) { return a && std::strcmp(a, b) == 0; }

}  // namespace

int main() {
    // A window whose content view belongs to a view controller (Path of Exile).
    Links l;
    l.controller[kView] = kController;
    l.view[kController] = kView;
    l.window[kView] = kWindow;
    CHECK(who(l, kView, {kController}) == kController);
    CHECK(who(l, kView, {kController, kWindow}) == kController);
    CHECK(who(l, kView, {kView, kController}) == kView);  // the view itself comes first
    CHECK(who(l, kView, {kWindow}) == kWindow);           // past a controller that does not take it
    CHECK(who(l, kController, {kWindow}) == kWindow);     // the controller is the first responder
    CHECK(who(l, kView, {}) == nullptr && who(l, nullptr, {kView}) == nullptr);

    // No controller: the window, as before.
    Links plain;
    plain.window[kView] = kWindow;
    CHECK(who(plain, kView, {kWindow, kController}) == kWindow);

    // -setNextResponder: (SDL puts its listener after the view and the window) goes before both.
    l.explicit_[kView] = kOther;
    CHECK(who(l, kView, {kOther, kController, kWindow}) == kOther);
    CHECK(who(l, kView, {kController, kWindow}) == nullptr);
    l.explicit_.clear();
    l.explicit_[kWindow] = kOther;
    CHECK(who(l, kView, {kOther}) == kOther);

    // A circle ends.
    l.explicit_[kOther] = kView;
    CHECK(who(l, kView, {}) == nullptr);
    l.explicit_.clear();
    l.controller[kView] = kView;
    CHECK(rl::next(kView, l) == kWindow);

    CHECK(same(rl::text_method(true, true, true), "insertText:replacementRange:"));  // UE's text view
    CHECK(same(rl::text_method(false, true, true), "insertText:"));                  // Path of Exile's controller
    CHECK(same(rl::text_method(false, true, false), "insertText:replacementRange:"));
    CHECK(same(rl::text_method(true, false, true), "insertText:"));
    CHECK(rl::text_method(true, false, false) == nullptr);

    std::printf(g_failed ? "responder_logic: FAILED (%d)\n" : "responder_logic: OK\n", g_failed);
    return g_failed ? 1 : 0;
}
