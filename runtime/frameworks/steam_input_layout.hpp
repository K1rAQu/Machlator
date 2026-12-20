// Steam Input's layout files and what a pad's state means under them (steam_input.cpp has the interface).
//
// A game that takes its pads from ISteamInput ships an "action manifest" (SetInputActionManifestFilePath): the names of its
// actions and, per kind of controller, the file with Valve's default layout for it. Such a file ("controller_mappings",
// KeyValues text) has groups (a mode, inputs with their bindings, the analog action of a stick or trigger) and a preset per
// action set that says which group belongs to which part of the pad ("button_diamond active"). An action set is the
// situation the game is in (menu, on foot, ship); layers lie over it and replace only the inputs they bind.
//
// Plain C++ without the runtime: tests/test_steam_input drives it.
#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace machlator::frameworks::steam_input {

inline std::string lower(std::string_view s) {
    std::string r(s);
    for (char& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return r;
}

// --- KeyValues text -------------------------------------------------------------------------------------------------
struct KeyValue {
    std::string key, value;
    bool block = false;
    std::vector<KeyValue> children;

    const KeyValue* find(std::string_view name) const {
        for (const KeyValue& c : children) {
            if (c.key.size() == name.size() && lower(c.key) == lower(name)) return &c;
        }
        return nullptr;
    }
    std::string text(std::string_view name) const {
        const KeyValue* c = find(name);
        return c && !c->block ? c->value : std::string();
    }
};

class KeyValueParser {
public:
    // The file's top level as the children of `out`. false: not KeyValues text (a block that never ends, too deep).
    static bool parse(std::string_view text, KeyValue& out) {
        KeyValueParser p(text);
        out = KeyValue{};
        out.block = true;
        return p.block(out, 0) && !out.children.empty();
    }

private:
    enum class Token { kEnd, kText, kOpen, kClose };
    explicit KeyValueParser(std::string_view t) : t_(t) {
        if (t_.size() >= 3 && t_.substr(0, 3) == "\xEF\xBB\xBF") at_ = 3;
    }
    Token next(std::string& out) {
        for (;;) {
            while (at_ < t_.size() && (std::isspace(static_cast<unsigned char>(t_[at_])) || t_[at_] == '\0')) ++at_;
            if (at_ >= t_.size()) return Token::kEnd;
            if (t_[at_] == '/' && at_ + 1 < t_.size() && t_[at_ + 1] == '/') {
                while (at_ < t_.size() && t_[at_] != '\n') ++at_;
                continue;
            }
            if (t_[at_] == '[') {  // a condition such as [$OSX]: taken as true
                while (at_ < t_.size() && t_[at_] != ']' && t_[at_] != '\n') ++at_;
                if (at_ < t_.size()) ++at_;
                continue;
            }
            break;
        }
        const char c = t_[at_];
        if (c == '{' || c == '}') {
            ++at_;
            return c == '{' ? Token::kOpen : Token::kClose;
        }
        out.clear();
        if (c == '"') {
            for (++at_; at_ < t_.size() && t_[at_] != '"'; ++at_) {
                if (t_[at_] == '\\' && at_ + 1 < t_.size()) ++at_;
                out.push_back(t_[at_]);
            }
            if (at_ < t_.size()) ++at_;
            return Token::kText;
        }
        while (at_ < t_.size() && !std::isspace(static_cast<unsigned char>(t_[at_])) && t_[at_] != '{' && t_[at_] != '}' &&
               t_[at_] != '"') {
            out.push_back(t_[at_++]);
        }
        return Token::kText;
    }
    bool block(KeyValue& into, int depth) {
        if (depth > 32) return false;
        std::string s;
        for (;;) {
            Token t = next(s);
            if (t == Token::kEnd) return depth == 0;
            if (t == Token::kClose) return depth != 0;
            if (t == Token::kOpen) return false;
            KeyValue kv;
            kv.key = s;
            t = next(s);
            if (t == Token::kOpen) {
                kv.block = true;
                if (!block(kv, depth + 1)) return false;
            } else if (t == Token::kText) {
                kv.value = s;
            } else {
                return false;
            }
            into.children.push_back(std::move(kv));
        }
    }
    std::string_view t_;
    size_t at_ = 0;
};

// --- The pad --------------------------------------------------------------------------------------------------------
// Every switch a layout can bind on an Xbox pad. The order is the one of the origins below.
enum Control : int {
    kA, kB, kX, kY, kLeftBumper, kRightBumper, kStart, kBack,
    kLeftTriggerEdge, kLeftTriggerClick, kRightTriggerEdge, kRightTriggerClick,
    kLeftStickClick, kLeftStickNorth, kLeftStickSouth, kLeftStickWest, kLeftStickEast,
    kRightStickClick, kRightStickNorth, kRightStickSouth, kRightStickWest, kRightStickEast,
    kDpadNorth, kDpadSouth, kDpadWest, kDpadEast,
    kControlCount
};
// EInputActionOrigin of the same controls on an Xbox One pad (isteaminput.h, k_EInputActionOrigin_XBoxOne_*).
constexpr int kOriginOf[kControlCount] = {114, 115, 116, 117, 118, 119, 120, 121, 122, 123, 124, 125, 127,
                                          128, 129, 130, 131, 133, 134, 135, 136, 137, 138, 139, 140, 141};
constexpr int kOriginFirst = 114, kOriginLast = 142;
constexpr int kOriginLeftTrigger = 122, kOriginRightTrigger = 124, kOriginLeftStick = 126, kOriginRightStick = 132;

struct Pad {
    bool a = false, b = false, x = false, y = false, lb = false, rb = false, start = false, back = false;
    bool ls = false, rs = false, up = false, down = false, left = false, right = false;
    float lx = 0, ly = 0, rx = 0, ry = 0, lt = 0, rt = 0;  // sticks -1..1 with +y up, triggers 0..1
};
// A trigger's soft pull ("edge") and its click: an Xbox trigger has no switch at its end, Steam takes a threshold.
constexpr float kTriggerEdge = 0.3f, kTriggerClick = 0.5f, kStickAsButtons = 0.5f;

inline uint32_t controls_down(const Pad& p) {
    const bool v[kControlCount] = {
        p.a, p.b, p.x, p.y, p.lb, p.rb, p.start, p.back,
        p.lt >= kTriggerEdge, p.lt >= kTriggerClick, p.rt >= kTriggerEdge, p.rt >= kTriggerClick,
        p.ls, p.ly >= kStickAsButtons, p.ly <= -kStickAsButtons, p.lx <= -kStickAsButtons, p.lx >= kStickAsButtons,
        p.rs, p.ry >= kStickAsButtons, p.ry <= -kStickAsButtons, p.rx <= -kStickAsButtons, p.rx >= kStickAsButtons,
        p.up, p.down, p.left, p.right};
    uint32_t bits = 0;
    for (int i = 0; i < kControlCount; ++i) bits |= v[i] ? 1u << i : 0u;
    return bits;
}

enum class Part : int { kNone, kLeftStick, kRightStick, kLeftTrigger, kRightTrigger };

// EInputSourceMode, as the game is told it with an analog action's value.
enum SourceMode : int {
    kModeNone = 0, kModeAbsoluteMouse = 4, kModeJoystickMove = 6, kModeJoystickMouse = 7,
    kModeJoystickCamera = 8, kModeTrigger = 10
};

// --- The layout -----------------------------------------------------------------------------------------------------
struct Binding {
    Control control = kA;
    bool long_press = false;
    bool analog = false;  // a button that drives an analog action (all or nothing)
    std::string action;   // lower case
};
struct AnalogBinding {
    Part part = Part::kNone;
    int mode = kModeNone;
    float inner = 0.0f, outer = 1.0f;  // dead zone
    std::string action;                // lower case
};
struct ActionSet {
    std::string name;  // lower case
    bool layer = false;
    std::vector<Binding> bindings;
    std::vector<AnalogBinding> analogs;
    uint32_t bound = 0;  // the controls it binds: a layer replaces these and no others
};

constexpr float kDefaultDeadZone = 0.15f;

class Layout {
public:
    std::vector<ActionSet> sets;
    std::vector<std::string> digital, analog;  // action names, lower case; a handle is the index + 1
    int skipped = 0;                           // bindings with an activator this does not know

    bool load(std::string_view text) {
        *this = Layout{};
        KeyValue root;
        if (!KeyValueParser::parse(text, root)) return false;
        const KeyValue* m = root.find("controller_mappings");
        if (!m || !m->block) return false;
        read_sets(*m, "actions", false);
        read_sets(*m, "action_layers", true);
        for (const KeyValue& p : m->children) {
            if (p.block && lower(p.key) == "preset") read_preset(*m, p);
        }
        return !sets.empty();
    }
    int set_index(std::string_view name) const { return index_of_set(lower(name)); }
    static int index_of(const std::vector<std::string>& v, std::string_view name) {
        const std::string n = lower(name);
        for (size_t i = 0; i < v.size(); ++i) {
            if (v[i] == n) return static_cast<int>(i);
        }
        return -1;
    }

private:
    int index_of_set(const std::string& n) const {
        for (size_t i = 0; i < sets.size(); ++i) {
            if (sets[i].name == n) return static_cast<int>(i);
        }
        return -1;
    }
    static void add_name(std::vector<std::string>& v, std::string_view name) {
        if (!name.empty() && index_of(v, name) < 0) v.push_back(lower(name));
    }
    void read_sets(const KeyValue& m, const char* key, bool layer) {
        const KeyValue* all = m.find(key);
        if (!all) return;
        for (const KeyValue& s : all->children) {
            if (!s.block || index_of_set(lower(s.key)) >= 0) continue;
            ActionSet set;
            set.name = lower(s.key);
            set.layer = layer;
            sets.push_back(std::move(set));
            for (const KeyValue& kind : s.children) {
                if (!kind.block) continue;
                const bool button = lower(kind.key) == "button";
                for (const KeyValue& a : kind.children) add_name(button ? digital : analog, a.key);
            }
        }
    }
    static float setting(const KeyValue& group, const char* name, float fallback) {
        const KeyValue* s = group.find("settings");
        const std::string v = s ? s->text(name) : std::string();
        return v.empty() ? fallback : std::clamp(static_cast<float>(std::atof(v.c_str())) / 32767.0f, 0.0f, 1.0f);
    }
    // The control an input of a group is, on the part of the pad the preset puts the group on; -1: none of ours.
    static int control_of(const std::string& source, const std::string& input) {
        struct Row {
            const char *source, *input;
            Control control;
        };
        static constexpr Row kRows[] = {
            {"switch", "button_escape", kStart}, {"switch", "button_menu", kBack},
            {"switch", "left_bumper", kLeftBumper}, {"switch", "right_bumper", kRightBumper},
            {"button_diamond", "button_a", kA}, {"button_diamond", "button_b", kB},
            {"button_diamond", "button_x", kX}, {"button_diamond", "button_y", kY},
            {"button_diamond", "dpad_south", kA}, {"button_diamond", "dpad_east", kB},
            {"button_diamond", "dpad_west", kX}, {"button_diamond", "dpad_north", kY},
            {"left_trigger", "edge", kLeftTriggerEdge}, {"left_trigger", "click", kLeftTriggerClick},
            {"right_trigger", "edge", kRightTriggerEdge}, {"right_trigger", "click", kRightTriggerClick},
            {"joystick", "click", kLeftStickClick}, {"joystick", "dpad_north", kLeftStickNorth},
            {"joystick", "dpad_south", kLeftStickSouth}, {"joystick", "dpad_west", kLeftStickWest},
            {"joystick", "dpad_east", kLeftStickEast},
            {"right_joystick", "click", kRightStickClick}, {"right_joystick", "dpad_north", kRightStickNorth},
            {"right_joystick", "dpad_south", kRightStickSouth}, {"right_joystick", "dpad_west", kRightStickWest},
            {"right_joystick", "dpad_east", kRightStickEast},
            {"dpad", "dpad_north", kDpadNorth}, {"dpad", "dpad_south", kDpadSouth},
            {"dpad", "dpad_west", kDpadWest}, {"dpad", "dpad_east", kDpadEast},
            {"dpad", "button_y", kDpadNorth}, {"dpad", "button_a", kDpadSouth},
            {"dpad", "button_x", kDpadWest}, {"dpad", "button_b", kDpadEast}};
        for (const Row& r : kRows) {
            if (source == r.source && input == r.input) return r.control;
        }
        return -1;
    }
    // "game_action OnFootControls jump, , " -> kind, action.
    static bool split_binding(const std::string& text, std::string& kind, std::string& action) {
        const std::string head = text.substr(0, text.find(','));
        std::string words[3];
        int n = 0;
        bool in = false;
        for (char c : head) {
            if (std::isspace(static_cast<unsigned char>(c))) {
                in = false;
                continue;
            }
            if (!in && ++n > 3) return false;
            in = true;
            words[n - 1].push_back(c);
        }
        kind = lower(words[0]);
        action = lower(words[2]);
        return n == 3;
    }
    void read_inputs(const KeyValue& group, const std::string& source, ActionSet& set) {
        const KeyValue* inputs = group.find("inputs");
        if (!inputs) return;
        for (const KeyValue& in : inputs->children) {
            const int control = control_of(source, lower(in.key));
            const KeyValue* acts = in.find("activators");
            if (control < 0 || !acts) continue;
            for (const KeyValue& act : acts->children) {
                const std::string how = lower(act.key);
                const KeyValue* list = act.find("bindings");
                if (!list) continue;
                const bool known = how == "full_press" || how == "start_press" || how == "soft_press" || how == "long_press";
                for (const KeyValue& b : list->children) {
                    std::string kind, action;
                    if (!split_binding(b.value, kind, action)) continue;
                    const bool analog_kind = kind == "game_action_analog";
                    if (!analog_kind && kind != "game_action") continue;
                    if (!known) {
                        ++skipped;
                        continue;
                    }
                    Binding nb;
                    nb.control = static_cast<Control>(control);
                    nb.long_press = how == "long_press";
                    nb.analog = analog_kind;
                    nb.action = action;
                    add_name(analog_kind ? analog : digital, action);
                    set.bindings.push_back(std::move(nb));
                    set.bound |= 1u << control;
                }
            }
        }
    }
    void read_analog(const KeyValue& group, const std::string& source, ActionSet& set) {
        const KeyValue* ga = group.find("gameactions");
        if (!ga || ga->children.empty()) return;
        AnalogBinding a;
        if (source == "joystick") a.part = Part::kLeftStick;
        else if (source == "right_joystick") a.part = Part::kRightStick;
        else if (source == "left_trigger") a.part = Part::kLeftTrigger;
        else if (source == "right_trigger") a.part = Part::kRightTrigger;
        else return;
        const std::string mode = lower(group.text("mode"));
        const bool stick = a.part == Part::kLeftStick || a.part == Part::kRightStick;
        a.mode = !stick ? kModeTrigger : mode == "joystick_mouse" ? kModeJoystickMouse
                 : mode == "joystick_camera" ? kModeJoystickCamera : kModeJoystickMove;
        a.inner = setting(group, "deadzone_inner_radius", stick ? kDefaultDeadZone : 0.0f);
        a.outer = setting(group, "deadzone_outer_radius", 1.0f);
        if (a.outer <= a.inner) a.outer = 1.0f;
        if (a.inner >= 1.0f) a.inner = 0.0f;
        for (const KeyValue& c : ga->children) {  // "the set" "the action"
            if (c.block || c.value.empty()) continue;
            a.action = lower(c.value);
            add_name(analog, a.action);
            set.analogs.push_back(a);
        }
    }
    void read_preset(const KeyValue& m, const KeyValue& preset) {
        const std::string name = lower(preset.text("name"));
        int at = index_of_set(name);
        if (at < 0) return;
        const KeyValue* src = preset.find("group_source_bindings");
        if (!src) return;
        for (const KeyValue& s : src->children) {
            // "button_diamond active"; "... inactive" and "... active modeshift" are not the part's usual group.
            const std::string v = lower(s.value);
            const size_t sp = v.find(' ');
            if (sp == std::string::npos || v.substr(sp + 1) != "active") continue;
            const std::string source = v.substr(0, sp);
            for (const KeyValue& g : m.children) {
                if (!g.block || lower(g.key) != "group" || g.text("id") != s.key) continue;
                read_inputs(g, source, sets[at]);
                read_analog(g, source, sets[at]);
                break;
            }
        }
    }
};

// --- What the game is answered --------------------------------------------------------------------------------------
struct DigitalValue {
    bool down = false, bound = false;
};
struct AnalogValue {
    int mode = kModeNone;
    float x = 0, y = 0;
    bool bound = false;
};
constexpr int64_t kLongPressNs = 450'000'000;

class Evaluator {
public:
    void set_layout(const Layout* l) {
        layout_ = l;
        set_ = -1;
        layers_.clear();
        if (!l) return;
        for (size_t i = 0; i < l->sets.size() && set_ < 0; ++i) {
            if (!l->sets[i].layer) set_ = static_cast<int>(i);  // until the game names one
        }
    }
    // false: the same set already (its layers stay).
    bool activate_set(int i) {
        if (!valid(i) || i == set_) return false;
        set_ = i;
        layers_.clear();  // layers belong to the set they were put over
        return true;
    }
    void activate_layer(int i) {
        if (!valid(i)) return;
        deactivate_layer(i);
        layers_.push_back(i);
    }
    void deactivate_layer(int i) { layers_.erase(std::remove(layers_.begin(), layers_.end(), i), layers_.end()); }
    void deactivate_layers() { layers_.clear(); }
    int active_set() const { return set_; }
    const std::vector<int>& layers() const { return layers_; }

    void feed(const Pad& p, int64_t now_ns) {
        const uint32_t down = controls_down(p);
        for (int c = 0; c < kControlCount; ++c) {
            if ((down & ~down_) >> c & 1u) since_[c] = now_ns;
        }
        down_ = down;
        pad_ = p;
        now_ns_ = now_ns;
    }
    DigitalValue digital(int action) const {
        DigitalValue v;
        if (!layout_ || action < 0 || action >= static_cast<int>(layout_->digital.size())) return v;
        const std::string& name = layout_->digital[action];
        each_binding([&](const Binding& b) {
            if (b.analog || b.action != name) return;
            v.bound = true;
            v.down = v.down || is_down(b);
        });
        return v;
    }
    AnalogValue analog(int action) const {
        AnalogValue v;
        if (!layout_ || action < 0 || action >= static_cast<int>(layout_->analog.size())) return v;
        const std::string& name = layout_->analog[action];
        uint32_t taken = 0;  // parts a layer above has given an action to
        const auto look = [&](const ActionSet& s) {
            uint32_t here = 0;
            for (const AnalogBinding& a : s.analogs) {
                const uint32_t bit = 1u << static_cast<int>(a.part);
                here |= bit;
                if ((taken & bit) || a.action != name) continue;
                AnalogValue n = value_of(a);
                if (!v.bound || std::fabs(n.x) + std::fabs(n.y) > std::fabs(v.x) + std::fabs(v.y)) v = n;
            }
            taken |= here;
        };
        for (size_t i = layers_.size(); i-- > 0;) look(layout_->sets[layers_[i]]);
        if (valid(set_)) look(layout_->sets[set_]);
        each_binding([&](const Binding& b) {
            if (!b.analog || b.action != name) return;
            if (!v.bound) v.mode = kModeTrigger;
            v.bound = true;
            if (is_down(b)) v.x = 1.0f;
        });
        return v;
    }
    // EInputActionOrigin values for an action in a set (the prompts a game draws), at most `max`.
    int digital_origins(int set, int action, int* out, int max) const {
        int n = 0;
        if (!valid(set) || action < 0 || action >= static_cast<int>(layout_->digital.size())) return 0;
        for (const Binding& b : layout_->sets[set].bindings) {
            if (!b.analog && b.action == layout_->digital[action]) n = add_origin(out, n, max, kOriginOf[b.control]);
        }
        return n;
    }
    int analog_origins(int set, int action, int* out, int max) const {
        int n = 0;
        if (!valid(set) || action < 0 || action >= static_cast<int>(layout_->analog.size())) return 0;
        const std::string& name = layout_->analog[action];
        for (const AnalogBinding& a : layout_->sets[set].analogs) {
            if (a.action != name) continue;
            n = add_origin(out, n, max, a.part == Part::kLeftStick ? kOriginLeftStick
                                        : a.part == Part::kRightStick ? kOriginRightStick
                                        : a.part == Part::kLeftTrigger ? kOriginLeftTrigger : kOriginRightTrigger);
        }
        for (const Binding& b : layout_->sets[set].bindings) {
            if (b.analog && b.action == name) n = add_origin(out, n, max, kOriginOf[b.control]);
        }
        return n;
    }

private:
    static int add_origin(int* out, int n, int max, int origin) {
        for (int i = 0; i < n; ++i) {
            if (out[i] == origin) return n;
        }
        if (n < max) out[n++] = origin;
        return n;
    }
    bool valid(int i) const { return layout_ && i >= 0 && i < static_cast<int>(layout_->sets.size()); }
    bool is_down(const Binding& b) const {
        return (down_ >> b.control & 1u) && (!b.long_press || now_ns_ - since_[b.control] >= kLongPressNs);
    }
    template <class F>
    void each_binding(F&& f) const {
        uint32_t taken = 0;
        const auto walk = [&](const ActionSet& s) {
            for (const Binding& b : s.bindings) {
                if (!(taken >> b.control & 1u)) f(b);
            }
            taken |= s.bound;
        };
        for (size_t i = layers_.size(); i-- > 0;) walk(layout_->sets[layers_[i]]);
        if (valid(set_)) walk(layout_->sets[set_]);
    }
    AnalogValue value_of(const AnalogBinding& a) const {
        AnalogValue v;
        v.mode = a.mode;
        v.bound = true;
        if (a.part == Part::kLeftTrigger || a.part == Part::kRightTrigger) {
            const float t = a.part == Part::kLeftTrigger ? pad_.lt : pad_.rt;
            v.x = t <= a.inner ? 0.0f : std::min(1.0f, (t - a.inner) / (a.outer - a.inner));
            return v;
        }
        const float x = a.part == Part::kLeftStick ? pad_.lx : pad_.rx, y = a.part == Part::kLeftStick ? pad_.ly : pad_.ry;
        const float len = std::sqrt(x * x + y * y);
        if (len <= a.inner || len <= 0.0f) return v;
        const float k = std::min(1.0f, (len - a.inner) / (a.outer - a.inner)) / len;
        v.x = x * k;
        v.y = y * k;
        return v;
    }

    const Layout* layout_ = nullptr;
    int set_ = -1;
    std::vector<int> layers_;  // the last one lies on top
    Pad pad_;
    uint32_t down_ = 0;
    int64_t since_[kControlCount] = {};
    int64_t now_ns_ = 0;
};

// The layout file the manifest names for an Xbox pad, as it is written there ("" = none).
inline std::string layout_path_from_manifest(std::string_view text) {
    KeyValue root;
    if (!KeyValueParser::parse(text, root) || root.children.empty()) return {};
    const KeyValue* all = root.children[0].find("configurations");
    if (!all) return {};
    const KeyValue* best = nullptr;
    for (const char* kind : {"controller_xboxone", "controller_xbox360", "controller_xboxelite", "controller_generic",
                             "controller_ps5", "controller_ps4", "controller_neptune"}) {
        if ((best = all->find(kind)) != nullptr) break;
    }
    if (!best) return {};
    for (const KeyValue& n : best->children) {
        const std::string p = n.text("path");
        if (!p.empty()) return p;
    }
    return {};
}

}  // namespace machlator::frameworks::steam_input
