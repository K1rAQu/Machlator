// runtime/frameworks/curl_shims.cpp against a network of this test's own (host_http_request below): what a game gets from
// the easy and multi interfaces. Calls go through the names the runtime registers. Run by run_curl_test.py.
#include <unistd.h>

#include <array>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/logger.hpp"
#include "frameworks/curl_shims.hpp"
#include "loader/symbol_resolver.hpp"

using machlator::frameworks::HostHttpRequest;
using machlator::frameworks::HostHttpResponse;

namespace machlator {
void log_msg(LogLevel, const char*, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::printf("    [log] ");
    std::vprintf(fmt, ap);
    std::printf("\n");
    va_end(ap);
}
namespace darwin {
std::string remap_darwin_path(const char* p) { return p ? p : ""; }
}  // namespace darwin
}  // namespace machlator

static std::mutex g_mtx;
static std::vector<HostHttpRequest> g_requests;
static HostHttpRequest last_request() {
    std::lock_guard lock(g_mtx);
    return g_requests.empty() ? HostHttpRequest{} : g_requests.back();
}

// The "server".
void machlator::frameworks::host_http_request(const HostHttpRequest& req, HostHttpResponse& resp) {
    {
        std::lock_guard lock(g_mtx);
        g_requests.push_back(req);
    }
    const auto is = [&](const char* url) { return req.url == url; };
    const auto body = [&](const std::string& s) { resp.body.assign(s.begin(), s.end()); };
    resp.status = 200;
    resp.headers = {{"Content-Type", "text/plain"}};
    if (is("https://a.test/hello")) {
        body("hello");
    } else if (is("https://a.test/big")) {
        body(std::string(100000, 'x'));
    } else if (is("https://a.test/moved")) {
        resp.status = 302;
        resp.headers = {{"Location", "../dir/hello?x=1"}};
    } else if (is("https://a.test/dir/hello?x=1")) {
        body(req.method + " after the move");
    } else if (is("https://a.test/x/y/z")) {
        resp.status = 307;
        resp.headers = {{"Location", "./folder/../dir/"}};
    } else if (is("https://a.test/x/y/dir/")) {
        body(req.method + " folder");
    } else if (is("https://a.test/away")) {
        resp.status = 301;
        resp.headers = {{"Location", "http://b.test/there"}};
    } else if (is("http://b.test/there")) {
        body("there");
    } else if (is("https://a.test/loop")) {
        resp.status = 302;
        resp.headers = {{"Location", "/loop"}};
    } else if (is("https://a.test/404")) {
        resp.status = 404;
        body("not here");
    } else if (is("https://nowhere.test/")) {
        resp.error = -1003;
        resp.message = "no such host";
    } else if (is("https://badcert.test/")) {
        resp.error = -1202;
        resp.message = "not trusted";
    } else if (is("https://a.test/slow")) {
        std::this_thread::sleep_for(std::chrono::milliseconds(900));
        body("slow");
    } else if (is("https://a.test/download")) {
        // 4 x 25000 bytes over about 1.2 s, told to the request's counter as the host's reader does (HostNet.readAll).
        if (req.progress) req.progress->expected = 100000;
        for (int i = 1; i <= 4; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            if (req.progress) req.progress->received = 25000 * i;
        }
        body(std::string(100000, 'd'));
    } else if (is("https://a.test/echo")) {
        resp.body = req.body;
    } else {
        resp.status = 500;
    }
}

struct Slist {
    char* data;
    Slist* next;
};
struct Msg {
    int msg;
    void* easy;
    union {
        void* whatever;
        int result;
    } data;
};

static int g_checks = 0, g_failed = 0;
#define CHECK(x)                                                \
    do {                                                        \
        ++g_checks;                                             \
        if (!(x)) {                                             \
            ++g_failed;                                         \
            std::printf("  FAILED line %d: %s\n", __LINE__, #x); \
        }                                                       \
    } while (0)

static machlator::loader::SymbolResolver g_resolver;
template <typename R, typename... A>
R call(const char* name, A... args) {
    void* p = g_resolver.resolve("/usr/lib/libcurl.4.dylib", name, true);
    if (!p) {
        std::printf("no %s\n", name);
        _exit(2);
    }
    return reinterpret_cast<R (*)(A...)>(p)(args...);
}
template <typename T>
void set(void* easy, int option, T value) {
    uint64_t v = 0;
    if constexpr (std::is_pointer_v<T>) v = reinterpret_cast<uint64_t>(value);
    else v = static_cast<uint64_t>(static_cast<int64_t>(value));
    CHECK(call<int>("_curl_easy_setopt", easy, option, v) == 0);
}

static size_t collect(char* p, size_t size, size_t n, void* user) {
    CHECK(size * n <= 16384);
    static_cast<std::string*>(user)->append(p, size * n);
    return size * n;
}
static size_t refuse(char*, size_t, size_t, void*) { return 0; }
static size_t supply(char* p, size_t size, size_t n, void* user) {
    auto* s = static_cast<std::string*>(user);
    const size_t k = std::min(size * n, s->size());
    std::memcpy(p, s->data(), k);
    s->erase(0, k);
    return k;
}
static int stop_at_once(void*, int64_t, int64_t, int64_t, int64_t) { return 1; }
// What a game's progress function saw: (total, now) and how much of the body its write callback had by then.
struct Seen {
    const std::string* body = nullptr;
    std::vector<std::array<int64_t, 3>> calls;
};
static int watch_xfer(void* user, int64_t total, int64_t now, int64_t, int64_t) {
    auto* s = static_cast<Seen*>(user);
    s->calls.push_back({total, now, static_cast<int64_t>(s->body->size())});
    return 0;
}
static int watch_old(void* user, double total, double now, double, double) {
    return watch_xfer(user, static_cast<int64_t>(total), static_cast<int64_t>(now), 0, 0);
}
static std::string header(const HostHttpRequest& r, const char* name) {
    for (const auto& [k, v] : r.headers) if (!strcasecmp(k.c_str(), name)) return v;
    return "(none)";
}

struct Easy {
    void* h = call<void*>("_curl_easy_init");
    std::string body, headers;
    char error[256] = "?";
    explicit Easy(const char* url) {
        set(h, 10002, url);
        set(h, 20011, &collect);
        set(h, 10001, &body);
        set(h, 20079, &collect);
        set(h, 10029, &headers);
        set(h, 10010, static_cast<char*>(error));
    }
    ~Easy() { call<void>("_curl_easy_cleanup", h); }
    int perform() { return call<int>("_curl_easy_perform", h); }
    long status() {
        long v = -1;
        CHECK(call<int>("_curl_easy_getinfo", h, 0x200002, &v) == 0);
        return v;
    }
};

static void easy() {
    {
        Easy e("https://a.test/hello");
        CHECK(e.perform() == 0 && e.body == "hello" && e.status() == 200 && !e.error[0]);
        CHECK(e.headers.rfind("HTTP/1.1 200", 0) == 0 && e.headers.find("Content-Type: text/plain\r\n") != std::string::npos);
        CHECK(e.headers.ends_with("\r\n\r\n"));
        const HostHttpRequest r = last_request();
        CHECK(r.method == "GET" && !r.follow_redirects && header(r, "Accept") == "*/*");
        double size = 0;
        const char* type = nullptr;
        CHECK(call<int>("_curl_easy_getinfo", e.h, 0x300008, &size) == 0 && size == 5);
        CHECK(call<int>("_curl_easy_getinfo", e.h, 0x100012, &type) == 0 && !std::strcmp(type, "text/plain"));
        e.body.clear();
        CHECK(e.perform() == 0 && e.body == "hello");  // a handle is used again
        call<void>("_curl_easy_reset", e.h);
        CHECK(e.perform() == 3);  // no URL any more
    }
    {
        Easy e("https://a.test/big");
        CHECK(e.perform() == 0 && e.body.size() == 100000);
        set(e.h, 20011, &refuse);
        CHECK(e.perform() == 23);
    }
    {
        Easy e("https://a.test/moved");
        CHECK(e.perform() == 0 && e.status() == 302);  // libcurl does not follow by itself
        const char* to = nullptr;
        CHECK(call<int>("_curl_easy_getinfo", e.h, 0x10001f, &to) == 0 && to && !std::strcmp(to, "https://a.test/dir/hello?x=1"));
        set(e.h, 52, 1);
        set(e.h, 10015, "a=b");
        e.headers.clear();
        CHECK(e.perform() == 0 && e.body == "GET after the move" && e.status() == 200);
        CHECK(e.headers.find("302") != std::string::npos && e.headers.find("200") != std::string::npos);
    }
    {
        Easy e("https://a.test/x/y/z");
        set(e.h, 52, 1);
        set(e.h, 47, 1);
        CHECK(e.perform() == 0 && e.body == "POST folder");
    }
    {
        Easy e("https://a.test/away");
        set(e.h, 52, 1);
        set(e.h, 10005, "me:secret");
        CHECK(e.perform() == 0 && e.body == "there");
        CHECK(header(last_request(), "Authorization") == "(none)");  // another host
        {
            std::lock_guard lock(g_mtx);
            CHECK(header(g_requests[g_requests.size() - 2], "Authorization") == "Basic bWU6c2VjcmV0");
        }
        set(e.h, 10002, "https://a.test/loop");
        set(e.h, 68, 3);
        CHECK(e.perform() == 47);
    }
    {
        Easy e("https://a.test/404");
        CHECK(e.perform() == 0 && e.status() == 404 && e.body == "not here");
        set(e.h, 45, 1);
        e.body.clear();
        CHECK(e.perform() == 22 && e.body.empty() && std::strstr(e.error, "404"));
        set(e.h, 10002, "https://nowhere.test/");
        CHECK(e.perform() == 6 && !std::strcmp(e.error, "no such host"));
        set(e.h, 10002, "https://badcert.test/");
        CHECK(e.perform() == 60);
        set(e.h, 10002, "ftp://a.test/");
        CHECK(e.perform() == 1);
        CHECK(!std::strcmp(call<const char*>("_curl_easy_strerror", 7), "Couldn't connect to server"));
    }
    {
        Easy e("https://a.test/slow");
        set(e.h, 155, 200);
        CHECK(e.perform() == 28);
        set(e.h, 155, 0);
        set(e.h, 43, 0);
        set(e.h, 20219, &stop_at_once);
        CHECK(e.perform() == 42);
    }
    // The download's progress while it runs (Path of Exile's updater shows it from CURLOPT_PROGRESSFUNCTION): numbers
    // between 0 and the end before the body is there, never "all of it" before the write callback has it, then the end.
    for (const int option : {20219, 20056}) {
        Easy e("https://a.test/download");
        Seen seen;
        seen.body = &e.body;
        set(e.h, 43, 0);
        if (option == 20219) set(e.h, option, &watch_xfer);
        else set(e.h, option, &watch_old);
        set(e.h, 10057, &seen);
        CHECK(e.perform() == 0 && e.body.size() == 100000);
        int moving = 0;
        bool early_end = false;
        for (const auto& [total, now, had] : seen.calls) {
            if (had == 0 && total == 100000 && now > 0 && now < 100000) ++moving;
            if (had < 100000 && now >= 100000) early_end = true;
        }
        std::printf("  progress option %d: %zu calls, %d while the body was on its way\n", option, seen.calls.size(), moving);
        CHECK(moving >= 2);
        CHECK(!early_end);
        CHECK(!seen.calls.empty() && seen.calls.back()[0] == 100000 && seen.calls.back()[1] == 100000);
    }
    {
        Easy e("https://a.test/echo");
        Slist* list = call<Slist*>("_curl_slist_append", static_cast<Slist*>(nullptr), "X-One: 1");
        list = call<Slist*>("_curl_slist_append", list, "Accept:");
        list = call<Slist*>("_curl_slist_append", list, "Content-Type: application/json");
        CHECK(list && list->next && !std::strcmp(list->next->data, "Accept:"));
        set(e.h, 10023, list);
        set(e.h, 10018, "Game/1");
        set(e.h, 60, 4);
        set(e.h, 10165, "{}\0x");
        CHECK(e.perform() == 0 && e.body == std::string("{}\0x", 4));
        const HostHttpRequest r = last_request();
        CHECK(r.method == "POST" && header(r, "X-One") == "1" && header(r, "Accept") == "(none)");
        CHECK(header(r, "Content-Type") == "application/json" && header(r, "User-Agent") == "Game/1");
        call<void>("_curl_slist_free_all", list);

        std::string file = std::string(40000, 'u');
        e.body.clear();
        set(e.h, 10023, static_cast<Slist*>(nullptr));
        set(e.h, 46, 1);
        set(e.h, 20012, &supply);
        set(e.h, 10009, &file);
        CHECK(e.perform() == 0 && e.body.size() == 40000 && last_request().method == "PUT");
    }
    {
        Easy e("https://a.test/hello");
        set(e.h, 10007, "10-19");
        CHECK(e.perform() == 0 && header(last_request(), "Range") == "bytes=10-19");
        CHECK(call<int>("_curl_easy_setopt", e.h, 10230, reinterpret_cast<uint64_t>("sha256//x")) == 4);
    }
    {
        Easy e("https://a.test/echo");
        void *first = nullptr, *last = nullptr;
        const auto u = [](const char* s) { return reinterpret_cast<uint64_t>(s); };
        const uint64_t text[] = {1, u("field"), 4, u("value"), 17};
        const uint64_t blob[] = {1, u("file"), 11, u("log.txt"), 12, u("abcdef"), 13, 3, 14, u("text/x-log"), 17};
        CHECK(machlator::frameworks::mlr_curl_formadd_args(&first, &last, text) == 0);
        CHECK(machlator::frameworks::mlr_curl_formadd_args(&first, &last, blob) == 0 && first && first != last);
        set(e.h, 10024, first);
        CHECK(e.perform() == 0);
        CHECK(e.body.find("name=\"field\"\r\n\r\nvalue\r\n") != std::string::npos);
        CHECK(e.body.find("name=\"file\"; filename=\"log.txt\"\r\nContent-Type: text/x-log\r\n\r\nabc\r\n") != std::string::npos);
        CHECK(header(last_request(), "Content-Type").rfind("multipart/form-data; boundary=", 0) == 0);
        call<void>("_curl_formfree", first);
    }
    char* esc = call<char*>("_curl_easy_escape", static_cast<void*>(nullptr), "a b/\xd0\xb0", 0);
    CHECK(esc && !std::strcmp(esc, "a%20b%2F%D0%B0"));
    int n = 0;
    char* back = call<char*>("_curl_easy_unescape", static_cast<void*>(nullptr), static_cast<const char*>(esc), 0, &n);
    CHECK(back && n == 6 && !std::strcmp(back, "a b/\xd0\xb0"));
    call<void>("_curl_free", esc);
    call<void>("_curl_free", back);
}

static void multi() {
    void* m = call<void*>("_curl_multi_init");
    CHECK(call<int>("_curl_multi_setopt", m, 13, uint64_t(4)) == 0);
    std::vector<std::unique_ptr<Easy>> all;
    for (int i = 0; i < 20; ++i) all.push_back(std::make_unique<Easy>(i % 5 ? "https://a.test/hello" : "https://a.test/slow"));
    all.push_back(std::make_unique<Easy>("https://nowhere.test/"));
    for (auto& e : all) CHECK(call<int>("_curl_multi_add_handle", m, e->h) == 0);
    CHECK(call<int>("_curl_multi_add_handle", m, all[0]->h) == 7);
    int running = -1, rounds = 0;
    std::map<void*, int> results;
    long wait_ms = -2;
    CHECK(call<int>("_curl_multi_timeout", m, &wait_ms) == 0 && wait_ms == 0);
    do {
        CHECK(call<int>("_curl_multi_perform", m, &running) == 0);
        int left = 0;
        while (Msg* msg = call<Msg*>("_curl_multi_info_read", m, &left)) {
            CHECK(msg->msg == 1);
            results[msg->easy] = msg->data.result;
        }
        int max_fd = 5;
        CHECK(call<int>("_curl_multi_fdset", m, static_cast<void*>(nullptr), static_cast<void*>(nullptr),
                        static_cast<void*>(nullptr), &max_fd) == 0 && max_fd == -1);
        int fds = 0;
        if (running) CHECK(call<int>("_curl_multi_wait", m, static_cast<void*>(nullptr), 0u, 1000, &fds) == 0);
        ++rounds;
    } while (running > 0 && rounds < 10000);
    CHECK(running == 0 && results.size() == 21 && rounds < 200);  // woken by what finishes, not spinning
    int ok = 0;
    for (auto& [h, code] : results) ok += code == 0;
    CHECK(ok == 20 && results[all.back()->h] == 6);
    for (size_t i = 0; i < 20; ++i) CHECK(all[i]->body == (i % 5 ? "hello" : "slow"));
    CHECK(call<int>("_curl_multi_remove_handle", m, all[0]->h) == 0);
    all[0]->body.clear();
    CHECK(call<int>("_curl_multi_add_handle", m, all[0]->h) == 0);  // added again: a new transfer
    CHECK(call<int>("_curl_multi_perform", m, &running) == 0 && running == 1);
    CHECK(call<int>("_curl_multi_remove_handle", m, all[0]->h) == 0);  // taken out while it runs
    CHECK(call<int>("_curl_multi_perform", m, &running) == 0 && running == 0 && all[0]->body.empty());
    all.clear();
    CHECK(call<int>("_curl_multi_cleanup", m) == 0);
    CHECK(!std::strcmp(call<const char*>("_curl_multi_strerror", 0), "No error"));
    void* share = call<void*>("_curl_share_init");
    CHECK(share && call<int>("_curl_share_setopt", share, 1, uint64_t(3)) == 0 && call<int>("_curl_share_cleanup", share) == 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(1200));  // abandoned workers end by themselves
}

// A program with its own event loop: called when the timer it was given runs out, never with a socket.
static void multi_by_timer() {
    static std::vector<long> s_asked;
    void* m = call<void*>("_curl_multi_init");
    int (*const timer)(void*, long, void*) = +[](void*, long ms, void* kept) {
        static_cast<std::vector<long>*>(kept)->push_back(ms);
        return 0;
    };
    CHECK(call<int>("_curl_multi_setopt", m, 20004, reinterpret_cast<uint64_t>(timer)) == 0);
    CHECK(call<int>("_curl_multi_setopt", m, 10005, reinterpret_cast<uint64_t>(&s_asked)) == 0);
    Easy e("https://a.test/slow");
    CHECK(call<int>("_curl_multi_add_handle", m, e.h) == 0 && s_asked == std::vector<long>{0});
    int running = 1, rounds = 0;
    while (s_asked.back() >= 0 && ++rounds < 1000) {
        std::this_thread::sleep_for(std::chrono::milliseconds(s_asked.back()));
        CHECK(call<int>("_curl_multi_socket_action", m, -1, 0, &running) == 0);
    }
    int left = 0;
    Msg* const msg = call<Msg*>("_curl_multi_info_read", m, &left);
    CHECK(running == 0 && rounds > 1 && rounds < 1000 && msg && msg->easy == e.h && msg->data.result == 0 && e.body == "slow");
    CHECK(call<int>("_curl_multi_remove_handle", m, e.h) == 0 && call<int>("_curl_multi_cleanup", m) == 0);
}

int main() {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    machlator::frameworks::register_curl_shims(g_resolver);
    easy();
    multi();
    multi_by_timer();
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
