// Steam's client as a 32-bit game meets it (mlr_m32_steam.c): opened with dlopen as libsteam_api does, its interfaces asked for
// by version and called by the place of the method. The client is made up: ../bench_steam.cpp.
#include "mac32.h"

void* dlopen(const char*, int);
void* dlsym(void*, const char*);
void bench_steam_said(char*);

typedef struct Steam { void** methods; } Steam;
#define CALL(object, place, type) ((type)(object)->methods[place])
#define SAME(a, b) (strcmp((a) ? (a) : "nothing", b) == 0)

typedef struct Answer { void** methods; } Answer;  // an object of the program's with virtual methods
static char g_heard[512];
static Answer* g_self;
static void hear(Answer* self, const char* what)
{
    if (self == g_self) snprintf(g_heard + strlen(g_heard), sizeof g_heard - strlen(g_heard), "%s;", what);
}

static void* g_request;
static void server_there(Answer* self, void* request, int which)
{
    char text[40];
    g_request = request;
    snprintf(text, sizeof text, "server %d", which);
    hear(self, text);
}
static void server_silent(Answer* self, void* request, int which)
{
    char text[40];
    snprintf(text, sizeof text, "silent %d %d", which, request == g_request);
    hear(self, text);
}
static void list_over(Answer* self, void* request, int how)
{
    char text[40];
    snprintf(text, sizeof text, "over %d %d", how, request == g_request);
    hear(self, text);
}
static void* g_list_methods[] = {server_there, server_silent, list_over};

static void pinged(Answer* self, const char* server) { hear(self, server[0] == 77 && SAME(server + 360, "the end") ? "pinged" : "wrong record"); }
static void no_ping(Answer* self) { hear(self, "no ping"); }
static void* g_ping_methods[] = {pinged, no_ping};

static void player(Answer* self, const char* name, int score, float seconds)
{
    char text[60];
    snprintf(text, sizeof text, "%s %d %.2f", name, score, seconds);
    hear(self, text);
}
static void players_failed(Answer* self) { hear(self, "failed"); }
static void players_over(Answer* self) { hear(self, "over"); }
static void* g_player_methods[] = {player, players_failed, players_over};

static void rule(Answer* self, const char* name, const char* value)
{
    char text[60];
    snprintf(text, sizeof text, "%s=%s", name, value);
    hear(self, text);
}
static void* g_rule_methods[] = {rule, players_failed, players_over};

#pragma pack(push, 1)
typedef struct Digital { char state, active; } Digital;
typedef struct Analog { int mode; float x, y; char active; } Analog;
#pragma pack(pop)
typedef struct Pair { char key[256], value[256]; } Pair;
typedef struct Texts { const char** text; int n; } Texts;
typedef struct Message { int user, number; unsigned char* record; int size; } Message;

static unsigned stack_now(void)
{
    unsigned at;
    __asm__ volatile("movl %%esp, %0" : "=r"(at));
    return at;
}

static void servers(Steam* s)
{
    static Pair pairs[2] = {{"map", "town"}, {"full", "no"}};
    Pair* first = pairs;
    Answer list = {g_list_methods}, ping = {g_ping_methods}, players = {g_player_methods}, rules = {g_rule_methods};
    g_self = &list;
    void* request = CALL(s, 0, void* (*)(Steam*, unsigned, Pair**, unsigned, Answer*))(s, 261640, &first, 2, &list);
    check(request && request == g_request, "a request for servers with two filters comes back as the number its answers had");
    check(SAME(g_heard, "server 3;silent 4 1;over 1 1;"), "the three answers to it reach the program's object");
    const char* one = CALL(s, 7, const char* (*)(Steam*, void*, int))(s, request, 42);
    check(one && one[0] == 42 && SAME(one + 360, "the end"), "a server's record is in the program's memory");
    g_heard[0] = 0;
    g_self = &ping;
    int n = CALL(s, 13, int (*)(Steam*, unsigned, unsigned, Answer*))(s, 0x7f000001, 27015, &ping);
    check(n == 21 && SAME(g_heard, "pinged;no ping;"), "a ping is answered with a record");
    g_heard[0] = 0;
    g_self = &players;
    n = CALL(s, 14, int (*)(Steam*, unsigned, unsigned, Answer*))(s, 1, 2, &players);
    check(n == 22 && SAME(g_heard, "Carl -12 3.50;failed;over;"), "players come with a name, a score and a time");
    g_heard[0] = 0;
    g_self = &rules;
    n = CALL(s, 15, int (*)(Steam*, unsigned, unsigned, Answer*))(s, 1, 2, &rules);
    check(n == 23 && SAME(g_heard, "gravity=800;failed;over;"), "rules come as two texts");
}

static void controller(Steam* s)
{
    unsigned before = stack_now();
    int good = 0, i;
    for (i = 0; i < 1000; i++) {
        Digital d = CALL(s, 9, Digital (*)(Steam*, uint64_t, uint64_t))(s, 1, 2);
        Analog a = CALL(s, 12, Analog (*)(Steam*, uint64_t, uint64_t))(s, 1, 6);
        good += d.state == 1 && d.active == 1 && a.mode == 6 && a.x == 0.5f && a.y == -0.25f && a.active == 1;
    }
    check(good == 1000, "records of 2 and of 13 bytes come back by value");
    check(stack_now() == before, "and the stack is where it was");
}

int main(void)
{
    void* lib = dlopen("/made/up/steam/steamclient.dylib", 1);
    check(lib != NULL, "steamclient.dylib opens, though there is no such file");
    if (!lib) return done();
    check(dlsym(lib, "NoSuchFunction") == NULL, "a function it does not have is not there");
    check(dlsym(lib, "Breakpad_SteamMiniDumpInit") != NULL, "its crash reports can be asked for");
    Steam* (*create)(const char*, int*) = (Steam * (*)(const char*, int*)) dlsym(lib, "CreateInterface");
    int code = -1;
    check(create && create("SteamClient999", &code) == NULL && code == 1, "a version the client does not know is refused");
    check(create("NotInTheTable001", &code) == NULL && code == 1, "and one the table does not have");
    Steam* client = create("SteamClient012", &code);
    check(client && code == 0, "SteamClient012 is there");
    if (!client) return done();
    check(create("SteamClient012", NULL) == client, "the same object the second time");

    int pipe = CALL(client, 0, int (*)(Steam*))(client), user = CALL(client, 2, int (*)(Steam*, int))(client, pipe);
    check(pipe == 7 && user == 5, "a pipe and a user");
    typedef Steam* (*Get)(Steam*, int, int, const char*);
    Steam* u = CALL(client, 5, Get)(client, user, pipe, "SteamUser016");
    Steam* f = CALL(client, 8, Get)(client, user, pipe, "SteamFriends013");
    Steam* m = CALL(client, 10, Get)(client, user, pipe, "SteamMatchMaking005");
    Steam* l = CALL(client, 11, Get)(client, user, pipe, "SteamMatchMakingServers002");
    Steam* st = CALL(client, 13, Get)(client, user, pipe, "STEAMUSERSTATS_INTERFACE_VERSION011");
    Steam* r = CALL(client, 17, Get)(client, user, pipe, "STEAMREMOTESTORAGE_INTERFACE_VERSION008");
    Steam* c = CALL(client, 12, Get)(client, user, pipe, "SteamController003");
    check(u && f && m && l && st && r && c, "its interfaces by version");
    check(CALL(client, 5, Get)(client, 1, 1, "SteamUser016") == NULL, "none for another user");
    if (!(u && f && m && l && st && r && c)) return done();
    CALL(client, 21, void (*)(Steam*, void*))(client, hear);
    check(1, "a method that is not carried over does nothing");

    char blob[80] = "";
    check((CALL(u, 1, int (*)(Steam*))(u) & 0xff) == 1, "a yes");
    check(CALL(u, 2, uint64_t(*)(Steam*))(u) == 0x0110000112345678ull, "the player's number has 64 bits");
    int n = CALL(u, 3, int (*)(Steam*, char*, int, uint64_t, unsigned, unsigned, int))(u, blob, sizeof blob, 0x0110000187654321ull,
                                                                                       0xc0a80001u, 27015, 1);
    check(n > 0 && SAME(blob, "110000187654321 c0a80001 27015 1"), "arguments of 64, 32, 16 and 8 bits after each other");

    const char* name = CALL(f, 0, const char* (*)(Steam*))(f);
    check(SAME(name, "Ann"), "the player's name");
    uint64_t call = CALL(f, 1, uint64_t(*)(Steam*, const char*))(f, "Eve");
    check(call == 0xfedcba9876543210ull, "the number of a call that is answered later");
    check(CALL(f, 0, const char* (*)(Steam*))(f) == name && SAME(name, "Eve"), "another name at the same address");
    CALL(f, 1, uint64_t(*)(Steam*, const char*))(f, "a name that is a good deal longer than the one before");
    check(SAME(CALL(f, 0, const char* (*)(Steam*))(f), "a name that is a good deal longer than the one before"), "and a longer one");
    check(SAME(CALL(f, 7, const char* (*)(Steam*, uint64_t))(f, 0x0110000100000002ull), "Bob"), "a friend's name");
    check(CALL(f, 7, const char* (*)(Steam*, uint64_t))(f, 1) == NULL, "no name at all");

    float speed = 0;
    typedef int (*WithFloat)(Steam*, const char*, float);
    check((CALL(st, 1, int (*)(Steam*, const char*, float*))(st, "speed", &speed) & 0xff) == 1 && speed == 2.5f, "a float through an address");
    check((CALL(st, 3, int (*)(Steam*, const char*, int))(st, "kills", -3) & 0xff) == 1, "a negative number");
    check((CALL(st, 4, WithFloat)(st, "speed", 0.75f) & 0xff) == 1, "a float");
    check((CALL(st, 5, int (*)(Steam*, const char*, float, double))(st, "rate", 1.5f, 1e100) & 0xff) == 1, "a float and a double");
    check(CALL(m, 30, float (*)(Steam*, uint64_t))(m, 9) == 12.25f, "a float comes back");

    servers(l);

    unsigned app = 0;
    const char* file = NULL;
    int size = 0;
    uint64_t owner = 0;
    typedef int (*Details)(Steam*, uint64_t, unsigned*, const char**, int*, uint64_t*);
    check((CALL(r, 23, Details)(r, 0x1122334455667788ull, &app, &file, &size, &owner) & 0xff) == 1 && app == 70 && SAME(file, "level.map") &&
              size == -5 && owner == 0x0110000100000003ull, "a text the client puts where the program says");
    check((CALL(r, 23, Details)(r, 0x1122334455667788ull, NULL, NULL, NULL, NULL) & 0xff) == 1, "or nowhere");
    const char* words[2] = {"big", "old"};
    Texts tags = {words, 2};
    char said[256] = "";
    uint64_t item = CALL(r, 27, uint64_t(*)(Steam*, const char*, const char*, unsigned, const char*, const char*, int, Texts*, int))(
        r, "a", "b", 9, "c", "d", -1, &tags, 8);
    bench_steam_said(said);
    check(item == 0x8877665544332211ull && SAME(said, "a b 9 c d -1 2:big,old 8"), "ten arguments, one of them a list of texts");

    controller(c);

    typedef int (*GetCallback)(int, Message*);
    GetCallback next = (GetCallback)dlsym(lib, "Steam_BGetCallback");
    int (*over)(int) = (int (*)(int))dlsym(lib, "Steam_FreeLastCallback");
    Message one = {0}, two = {0}, three = {0};
    int got = next(pipe, &one) & 0xff;
    check(got && one.user == 5 && one.number == 1003 && one.size == 40 && one.record && one.record[39] == 3, "a message with its record");
    over(pipe);
    got = next(pipe, &two) & 0xff;
    check(got && two.number == 1001 && two.record[0] == 1, "the next one, without the browser's");
    over(pipe);
    check((next(pipe, &three) & 0xff) == 0, "and no more");
    int (*result)(int, uint64_t, void*, int, int, char*) = (int (*)(int, uint64_t, void*, int, int, char*))dlsym(lib, "Steam_GetAPICallResult");
    unsigned char record[20] = {0};
    char failed = 1;
    check((result(pipe, call, record, sizeof record, 347, &failed) & 0xff) == 1 && !failed && record[19] == 0x5a, "the answer to the call");
    return done();
}
