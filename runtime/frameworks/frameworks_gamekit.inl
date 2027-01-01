// Part of frameworks_core.cpp, after frameworks_cloudkit.inl (cloud_later): Game Center beyond the local player, its
// achievements and its saved games (frameworks_core_extra.inl), and DeviceCheck.
//
// Found with NBA 2K27 Arcade Edition by ctrlaltrand-byte (pull request 246): the classes were placeholders that answered nil
// and called nobody back, so a game waited for its answer for good. Nobody is signed in to Game Center here, and nothing
// pretends otherwise: every request ends with "not authenticated", as on a Mac whose player is signed out, and App Attest
// says that it is not supported, as on a Mac without it. What a game sets on a score or a request reads back.
namespace {

// GKErrorNotAuthenticated, owned by the caller. Its domain is the very object of the game's _GKErrorDomain.
void* game_center_error() {
    static void* const s_domain = framework_string_constant("GKErrorDomain");
    auto* info = new_dict();
    info->kv["NSLocalizedDescription"] = make_nsstring("Game Center is not available on this device");
    return error_with(s_domain, 6, info);
}
// Once for each request: a game may ask again and again.
void game_center_log(const char* what) {
    static std::mutex s_mtx;
    static std::unordered_set<std::string> s_told;
    std::lock_guard lock(s_mtx);
    if (s_told.insert(what).second) MLR_LOGI(kTag, "GameKit: %s: nobody is signed in to Game Center here, the game is told so", what);
}
// The handler of a request gets `nothing` and the error, on the main queue and never inside the call.
template <typename... Nothing>
void game_center_refuse(const char* what, void* blk, Nothing... nothing) {
    game_center_log(what);
    if (!blk) return;
    void* const copy = darwin_Block_copy(blk);
    on_main_queue([copy, nothing...] {
        void* const error = game_center_error();
        invoke_block(copy, nothing..., error);
        release_any(error);
        darwin_Block_release(copy);
    });
}

struct GameScore : objc::ObjcObject {
    void* leaderboard = nullptr;  // NSString, retained
    int64_t value = 0;
    uint64_t context = 0;
    ~GameScore() { release_any(leaderboard); }
};
struct GameLeaderboard : objc::ObjcObject {
    void* identifier = nullptr;  // NSString, retained
    int64_t player_scope = 0;
    int64_t time_scope = 2;  // GKLeaderboardTimeScopeAllTime
    uint64_t first = 1, count = 25;
    ~GameLeaderboard() { release_any(identifier); }
};
struct GameMatchRequest : objc::ObjcObject {
    uint64_t min_players = 2, max_players = 2, default_players = 0, group = 0;
    uint32_t attributes = 0;
    void* message = nullptr;  // both retained
    void* recipients = nullptr;
    ~GameMatchRequest() {
        release_any(message);
        release_any(recipients);
    }
};
// GKMatchmakerViewController and GKGameCenterViewController. A game may have a subclass of its own.
struct GameCenterController : objc::ObjcObject {
    void* delegate = nullptr;  // weak, as in GameKit
    void* request = nullptr;   // retained
    ~GameCenterController() {
        objc::weak_store(&delegate, nullptr);
        release_any(request);
    }
};

// Game Center's windows are never on the screen here. Whoever shows one hears at once what ends it: that no match can be
// made, or that the player has closed the dashboard. false: `controller` is not one of Game Center's.
bool game_center_shown(void* controller) {
    const bool match = instance_of(controller, objc::lookup_class("GKMatchmakerViewController"));
    if (!match && !instance_of(controller, objc::lookup_class("GKGameCenterViewController"))) return false;
    game_center_log(match ? "GKMatchmakerViewController" : "GKGameCenterViewController");
    retain_any(controller);
    on_main_queue([controller, match] {
        void* const d = objc::weak_load_retained(&static_cast<GameCenterController*>(controller)->delegate);
        const char* const sel = match ? "matchmakerViewController:didFailWithError:" : "gameCenterViewControllerDidFinish:";
        if (fw_responds(d, sel)) {
            void* const error = match ? game_center_error() : nullptr;
            if (match) fw_msg<void>(d, sel, controller, error);
            else fw_msg<void>(d, sel, controller);
            release_any(error);
        }
        release_any(d);
        release_any(controller);
    });
    return true;
}

// DCErrorFeatureUnsupported. Not on the main queue: a game may hold its main thread until the answer has come.
void device_check_refuse(const char* what, void* blk) {
    MLR_LOGI(kTag, "DeviceCheck: %s: not supported here, the game is told so", what);
    if (!blk) return;
    void* const copy = darwin_Block_copy(blk);
    cloud_later([copy] {
        static void* const s_domain = framework_string_constant("com.apple.devicecheck.error");
        auto* info = new_dict();
        info->kv["NSLocalizedDescription"] = make_nsstring("DeviceCheck is not supported on this device");
        void* const error = error_with(s_domain, 1, info);
        invoke_block(copy, static_cast<void*>(nullptr), error);
        release_any(error);
        darwin_Block_release(copy);
    });
}

void register_gamekit(loader::SymbolResolver& resolver) {
    using objc::ObjcClass;
    using objc::ObjcObject;
    using objc::SEL;
    ObjcClass* const nsobj = objc::lookup_class("NSObject");
    const auto cls = [&](const char* name, ObjcClass* super, size_t size) {
        ObjcClass* c = objc::register_class(name, super, size);
        resolver.register_host_symbol(std::string("_OBJC_CLASS_$_") + name, c);
        resolver.register_host_symbol(std::string("_OBJC_METACLASS_$_") + name, c->isa);
        return c;
    };
#define M(cls, sel, ...) objc::register_method(cls, sel, ::machlator::x86::host_fn(__VA_ARGS__))
#define CM(cls, sel, ...) objc::register_class_method(cls, sel, ::machlator::x86::host_fn(__VA_ARGS__))
    static constexpr void* kNone = nullptr;

    // --- Scores and leaderboards ---------------------------------------------------------------------------------
    ObjcClass* const score = cls("GKScore", nsobj, sizeof(GameScore));
    objc::set_object_type<GameScore>(score);
    static auto score_init = +[](GameScore* s, SEL, void* id) -> void* {
        if (s) release_any(std::exchange(s->leaderboard, retain_any(id)));
        return s;
    };
    for (const char* s : {"initWithLeaderboardIdentifier:", "initWithCategory:"}) M(score, s, score_init);
    M(score, "initWithLeaderboardIdentifier:player:", +[](GameScore* s, SEL sel, void* id, void*) { return score_init(s, sel, id); });
    for (const char* s : {"leaderboardIdentifier", "category"}) M(score, s, +[](GameScore* s, SEL) -> void* { return s ? s->leaderboard : nullptr; });
    for (const char* s : {"setLeaderboardIdentifier:", "setCategory:"}) M(score, s, +[](GameScore* s, SEL sel, void* id) { score_init(s, sel, id); });
    M(score, "value", +[](GameScore* s, SEL) -> int64_t { return s ? s->value : 0; });
    M(score, "setValue:", +[](GameScore* s, SEL, int64_t v) { if (s) s->value = v; });
    M(score, "context", +[](GameScore* s, SEL) -> uint64_t { return s ? s->context : 0; });
    M(score, "setContext:", +[](GameScore* s, SEL, uint64_t v) { if (s) s->context = v; });
    M(score, "rank", +[](GameScore*, SEL) -> int64_t { return 0; });
    for (const char* s : {"formattedValue", "date", "player"}) M(score, s, +[](GameScore*, SEL) -> void* { return nullptr; });
    M(score, "setShouldSetDefaultLeaderboard:", +[](GameScore*, SEL, bool) {});
    CM(score, "reportScores:withCompletionHandler:", +[](ObjcClass*, SEL, void*, void* blk) { game_center_refuse("a score", blk); });
    M(score, "reportScoreWithCompletionHandler:", +[](GameScore*, SEL, void* blk) { game_center_refuse("a score", blk); });

    ObjcClass* const board = cls("GKLeaderboard", nsobj, sizeof(GameLeaderboard));
    objc::set_object_type<GameLeaderboard>(board);
    for (const char* s : {"initWithPlayers:", "initWithPlayerIDs:"}) M(board, s, +[](GameLeaderboard* b, SEL, void*) -> void* { return b; });
    for (const char* s : {"identifier", "category", "baseLeaderboardID"}) M(board, s, +[](GameLeaderboard* b, SEL) -> void* { return b ? b->identifier : nullptr; });
    for (const char* s : {"setIdentifier:", "setCategory:"}) {
        M(board, s, +[](GameLeaderboard* b, SEL, void* id) {
            if (b) release_any(std::exchange(b->identifier, retain_any(id)));
        });
    }
    M(board, "playerScope", +[](GameLeaderboard* b, SEL) -> int64_t { return b ? b->player_scope : 0; });
    M(board, "setPlayerScope:", +[](GameLeaderboard* b, SEL, int64_t v) { if (b) b->player_scope = v; });
    M(board, "timeScope", +[](GameLeaderboard* b, SEL) -> int64_t { return b ? b->time_scope : 0; });
    M(board, "setTimeScope:", +[](GameLeaderboard* b, SEL, int64_t v) { if (b) b->time_scope = v; });
    struct Range { uint64_t location, length; };  // NSRange
    M(board, "range", +[](GameLeaderboard* b, SEL) -> Range { return b ? Range{b->first, b->count} : Range{0, 0}; });
    M(board, "setRange:", +[](GameLeaderboard* b, SEL, Range r) {
        if (b) b->first = r.location, b->count = r.length;
    });
    M(board, "maxRange", +[](GameLeaderboard*, SEL) -> uint64_t { return 0; });
    M(board, "type", +[](GameLeaderboard*, SEL) -> int64_t { return 0; });
    M(board, "isLoading", +[](GameLeaderboard*, SEL) -> bool { return false; });
    for (const char* s : {"title", "groupIdentifier", "scores", "localPlayerScore"}) M(board, s, +[](GameLeaderboard*, SEL) -> void* { return nullptr; });
    for (const char* s : {"loadScoresWithCompletionHandler:", "loadImageWithCompletionHandler:"}) {
        M(board, s, +[](GameLeaderboard*, SEL, void* blk) { game_center_refuse("a leaderboard", blk, kNone); });
    }
    M(board, "loadEntriesForPlayers:timeScope:completionHandler:", +[](GameLeaderboard*, SEL, void*, int64_t, void* blk) {
        game_center_refuse("a leaderboard", blk, kNone, kNone);
    });
    M(board, "loadEntriesForPlayerScope:timeScope:range:completionHandler:", +[](GameLeaderboard*, SEL, int64_t, int64_t, Range, void* blk) {
        game_center_refuse("a leaderboard", blk, kNone, kNone, int64_t{0});
    });
    M(board, "submitScore:context:player:completionHandler:", +[](GameLeaderboard*, SEL, int64_t, uint64_t, void*, void* blk) {
        game_center_refuse("a score", blk);
    });
    CM(board, "submitScore:context:player:leaderboardIDs:completionHandler:",
       +[](ObjcClass*, SEL, int64_t, uint64_t, void*, void*, void* blk) { game_center_refuse("a score", blk); });
    CM(board, "loadLeaderboardsWithCompletionHandler:", +[](ObjcClass*, SEL, void* blk) { game_center_refuse("the leaderboards", blk, kNone); });
    CM(board, "loadLeaderboardsWithIDs:completionHandler:", +[](ObjcClass*, SEL, void*, void* blk) {
        game_center_refuse("the leaderboards", blk, kNone);
    });

    // --- Matches -------------------------------------------------------------------------------------------------
    ObjcClass* const request = cls("GKMatchRequest", nsobj, sizeof(GameMatchRequest));
    objc::set_object_type<GameMatchRequest>(request);
    M(request, "minPlayers", +[](GameMatchRequest* r, SEL) -> uint64_t { return r ? r->min_players : 0; });
    M(request, "setMinPlayers:", +[](GameMatchRequest* r, SEL, uint64_t v) { if (r) r->min_players = v; });
    M(request, "maxPlayers", +[](GameMatchRequest* r, SEL) -> uint64_t { return r ? r->max_players : 0; });
    M(request, "setMaxPlayers:", +[](GameMatchRequest* r, SEL, uint64_t v) { if (r) r->max_players = v; });
    M(request, "defaultNumberOfPlayers", +[](GameMatchRequest* r, SEL) -> uint64_t { return r ? r->default_players : 0; });
    M(request, "setDefaultNumberOfPlayers:", +[](GameMatchRequest* r, SEL, uint64_t v) { if (r) r->default_players = v; });
    M(request, "playerGroup", +[](GameMatchRequest* r, SEL) -> uint64_t { return r ? r->group : 0; });
    M(request, "setPlayerGroup:", +[](GameMatchRequest* r, SEL, uint64_t v) { if (r) r->group = v; });
    M(request, "playerAttributes", +[](GameMatchRequest* r, SEL) -> uint32_t { return r ? r->attributes : 0; });
    M(request, "setPlayerAttributes:", +[](GameMatchRequest* r, SEL, uint32_t v) { if (r) r->attributes = v; });
    M(request, "inviteMessage", +[](GameMatchRequest* r, SEL) -> void* { return r ? r->message : nullptr; });
    M(request, "setInviteMessage:", +[](GameMatchRequest* r, SEL, void* v) { if (r) release_any(std::exchange(r->message, retain_any(v))); });
    M(request, "recipients", +[](GameMatchRequest* r, SEL) -> void* { return r ? r->recipients : nullptr; });
    M(request, "setRecipients:", +[](GameMatchRequest* r, SEL, void* v) { if (r) release_any(std::exchange(r->recipients, retain_any(v))); });
    for (const char* s : {"setRecipientResponseHandler:", "setInviteeResponseHandler:"}) M(request, s, +[](GameMatchRequest*, SEL, void*) {});
    // GKMatchTypePeerToPeer (0): four; hosted and turn-based ones: sixteen.
    CM(request, "maxPlayersAllowedForMatchOfType:", +[](ObjcClass*, SEL, uint64_t type) -> uint64_t { return type == 0 ? 4 : 16; });

    ObjcClass* const maker = cls("GKMatchmaker", nsobj, sizeof(ObjcObject));
    CM(maker, "sharedMatchmaker", +[](ObjcClass* c, SEL) -> void* {
        static ObjcObject* const s_maker = objc::alloc_object(c, sizeof(ObjcObject));
        return s_maker;
    });
    // (a match or the players, error)
    for (const char* s : {"findMatchForRequest:withCompletionHandler:", "matchForInvite:completionHandler:",
                          "findPlayersForHostedRequest:withCompletionHandler:", "findPlayersForHostedMatchRequest:withCompletionHandler:"}) {
        M(maker, s, +[](void*, SEL, void*, void* blk) { game_center_refuse("a match", blk, kNone); });
    }
    M(maker, "addPlayersToMatch:matchRequest:completionHandler:", +[](void*, SEL, void*, void*, void* blk) { game_center_refuse("a match", blk); });
    M(maker, "queryActivityWithCompletionHandler:", +[](void*, SEL, void* blk) { game_center_refuse("players looking for a match", blk, int64_t{0}); });
    M(maker, "queryPlayerGroupActivity:withCompletionHandler:", +[](void*, SEL, uint64_t, void* blk) {
        game_center_refuse("players looking for a match", blk, int64_t{0});
    });
    for (const char* s : {"cancel", "stopBrowsingForNearbyPlayers"}) M(maker, s, +[](void*, SEL) {});
    for (const char* s : {"cancelPendingInviteToPlayer:", "finishMatchmakingForMatch:", "setInviteHandler:", "startBrowsingForNearbyPlayersWithHandler:"}) {
        M(maker, s, +[](void*, SEL, void*) {});
    }
    M(maker, "inviteHandler", +[](void*, SEL) -> void* { return nullptr; });

    // --- Game Center's windows -----------------------------------------------------------------------------------
    ObjcClass* const controller = objc::lookup_class("NSViewController");
    ObjcClass* const match_window = cls("GKMatchmakerViewController", controller, sizeof(GameCenterController));
    ObjcClass* const dashboard = cls("GKGameCenterViewController", controller, sizeof(GameCenterController));
    static auto get_delegate = +[](GameCenterController* c, SEL) -> void* {
        void* const d = c ? objc::weak_load_retained(&c->delegate) : nullptr;
        release_any(d);  // the game's own reference keeps it
        return d;
    };
    static auto set_delegate = +[](GameCenterController* c, SEL, void* d) { if (c) objc::weak_store(&c->delegate, d); };
    for (ObjcClass* c : {match_window, dashboard}) {
        objc::set_object_type<GameCenterController>(c);
        M(c, "viewWillAppear", +[](GameCenterController* c, SEL) { if (c) game_center_shown(c); });  // as the content of a window
    }
    for (const char* s : {"initWithMatchRequest:", "initWithInvite:"}) {
        M(match_window, s, +[](GameCenterController* c, SEL, void* r) -> void* {
            if (c) release_any(std::exchange(c->request, retain_any(r)));
            return c;
        });
    }
    M(match_window, "matchRequest", +[](GameCenterController* c, SEL) -> void* { return c ? c->request : nullptr; });
    M(match_window, "matchmakerDelegate", get_delegate);
    M(match_window, "setMatchmakerDelegate:", set_delegate);
    for (const char* s : {"setHosted:", "setShowExistingMatches:", "setCanStartWithMinimumPlayers:"}) M(match_window, s, +[](void*, SEL, bool) {});
    M(match_window, "setMatchmakingMode:", +[](void*, SEL, int64_t) {});
    M(match_window, "addPlayersToMatch:", +[](void*, SEL, void*) {});
    M(dashboard, "gameCenterDelegate", get_delegate);
    M(dashboard, "setGameCenterDelegate:", set_delegate);
    M(dashboard, "initWithState:", +[](GameCenterController* c, SEL, int64_t) -> void* { return c; });
    M(dashboard, "initWithLeaderboardID:playerScope:timeScope:", +[](GameCenterController* c, SEL, void*, int64_t, int64_t) -> void* { return c; });
    M(dashboard, "initWithLeaderboard:playerScope:", +[](GameCenterController* c, SEL, void*, int64_t) -> void* { return c; });
    M(dashboard, "initWithAchievementID:", +[](GameCenterController* c, SEL, void*) -> void* { return c; });
    for (const char* s : {"setViewState:", "setLeaderboardTimeScope:"}) M(dashboard, s, +[](void*, SEL, int64_t) {});
    for (const char* s : {"setLeaderboardIdentifier:", "setLeaderboardCategory:"}) M(dashboard, s, +[](void*, SEL, void*) {});

    // How a Mac program shows one: on its window, or through GameKit's own controller of them.
    for (const char* s : {"presentViewControllerAsSheet:", "presentViewControllerAsModalWindow:"}) {
        M(controller, s, +[](void*, SEL sel, void* shown) {
            if (shown && !game_center_shown(shown)) MLR_LOGW(kTag, "-[NSViewController %s%s]: nothing is shown here", sel, objc_class_name(shown));
        });
    }
    for (const char* s : {"dismissController:", "dismissViewController:"}) M(controller, s, +[](void*, SEL, void*) {});
    ObjcClass* const responder = objc::lookup_class("NSResponder");
    ObjcClass* const dialogs = cls("GKDialogController", responder ? responder : nsobj, sizeof(ObjcObject));
    CM(dialogs, "sharedDialogController", +[](ObjcClass* c, SEL) -> void* {
        static ObjcObject* const s_dialogs = objc::alloc_object(c, sizeof(ObjcObject));
        return s_dialogs;
    });
    M(dialogs, "presentViewController:", +[](void*, SEL, void* shown) -> bool {
        if (shown) game_center_shown(shown);
        return false;
    });
    for (const char* s : {"dismiss:", "setParentWindow:"}) M(dialogs, s, +[](void*, SEL, void*) {});
    M(dialogs, "parentWindow", +[](void*, SEL) -> void* { return nullptr; });

    // --- DeviceCheck ---------------------------------------------------------------------------------------------
    ObjcClass* const attest = cls("DCAppAttestService", nsobj, sizeof(ObjcObject));
    ObjcClass* const device = cls("DCDevice", nsobj, sizeof(ObjcObject));
    CM(attest, "sharedService", +[](ObjcClass* c, SEL) -> void* {
        static ObjcObject* const s_service = objc::alloc_object(c, sizeof(ObjcObject));
        return s_service;
    });
    CM(device, "currentDevice", +[](ObjcClass* c, SEL) -> void* {
        static ObjcObject* const s_device = objc::alloc_object(c, sizeof(ObjcObject));
        return s_device;
    });
    for (ObjcClass* c : {attest, device}) M(c, "isSupported", +[](void*, SEL) -> bool { return false; });
    M(attest, "generateKeyWithCompletionHandler:", +[](void*, SEL, void* blk) { device_check_refuse("a key for App Attest", blk); });
    for (const char* s : {"attestKey:clientDataHash:completionHandler:", "generateAssertion:clientDataHash:completionHandler:"}) {
        M(attest, s, +[](void*, SEL, void*, void*, void* blk) { device_check_refuse("App Attest", blk); });
    }
    M(device, "generateTokenWithCompletionHandler:", +[](void*, SEL, void* blk) { device_check_refuse("a token of the device", blk); });
#undef M
#undef CM

    resolver.register_host_library_symbol("GameKit", "_GKErrorDomain", new void*(framework_string_constant("GKErrorDomain")));
    resolver.register_host_library_symbol("DeviceCheck", "_DCErrorDomain", new void*(framework_string_constant("com.apple.devicecheck.error")));
}
}  // namespace
