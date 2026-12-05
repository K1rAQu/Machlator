#pragma once

// An engine module: what the runtime does for every game built on one engine family (Unreal Engine 4, later 5),
// between the core (all games) and a game profile (one game). It lives in runtime/engines/<id>/ and registers itself
// (EngineRegistration at namespace scope of its own source file), so the core holds no reference to any engine and
// builds without them.
//
// The runner picks the module whose matches() recognises the game's bundle; at most one is active.

#include <string>

namespace machlator::loader {
class SymbolResolver;
class DyldRuntime;
}

namespace machlator::game {

class EngineModule {
public:
    virtual ~EngineModule() = default;

    virtual const char* id() const = 0;            // "ue4"
    virtual const char* display_name() const = 0;  // for the log

    // True when the bundle (the .app folder, absolute path) is a game of this engine. Looks at the bundle's layout
    // only (the same evidence the launcher shows on the game's card).
    virtual bool matches(const std::string& app_bundle_dir) const = 0;

    // Host implementations of what games of this engine import beyond the core's. Called after every core shim is
    // registered: a module only fills names nobody else provides.
    virtual void register_host_symbols(loader::SymbolResolver& resolver, loader::DyldRuntime& dyld) = 0;
};

void register_engine(EngineModule* engine);

struct EngineRegistration {
    explicit EngineRegistration(EngineModule* engine) { register_engine(engine); }
};

// The registered module that recognises the bundle; null when none does.
EngineModule* find_engine_for(const std::string& app_bundle_dir);

}  // namespace machlator::game
