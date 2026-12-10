#pragma once

// The network the game reaches through Foundation and Security (frameworks_net.inl): NSURLConnection's HTTP(S)
// requests and the certificate checks of SecTrust go to the host's own network stack, which the launcher provides
// (android-app/.../HostNet.kt through jni_bridge.cpp): Android's HTTP client with the phone's TLS and its trusted
// certificate authorities. runtime/ itself has no TLS and does not know Android: without a provider every request
// fails as "not connected to the internet" and every certificate check as "not trusted".

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace machlator {
namespace loader {
class SymbolResolver;
}

namespace frameworks {

using HttpHeaders = std::vector<std::pair<std::string, std::string>>;

struct HostHttpRequest {
    std::string method = "GET";
    std::string url;
    HttpHeaders headers;
    std::vector<uint8_t> body;
    int timeout_ms = 60000;
};

struct HostHttpResponse {
    int status = 0;         // the HTTP status when a response came
    std::string url;        // the final URL (after redirects)
    HttpHeaders headers;
    std::vector<uint8_t> body;
    int error = 0;          // 0 = a response came; else an NSURLError code (-1001 timed out, -1003 no host, ...)
    std::string message;    // why, in words, when error != 0
};

// Certificates of a chain (DER, the server's first), the host name to check it for ("" = any), the game's own
// anchors (empty = the system's) and whether only those anchors count. true = trusted; `why` says why not.
struct HostTrustQuery {
    std::vector<std::vector<uint8_t>> chain;
    std::string host;
    std::vector<std::vector<uint8_t>> anchors;
    bool anchors_only = false;
};

using HostHttpFn = void (*)(const HostHttpRequest& req, HostHttpResponse& resp);
using HostTrustFn = bool (*)(const HostTrustQuery& q, std::string& why);

// Set by the launcher before the game starts (nullptr = no provider).
void set_host_net(HostHttpFn http, HostTrustFn trust);

// NSURLConnection, NSHTTPURLResponse, SecCertificate / SecPolicy / SecTrust / SecKey of a server's chain and the
// keychain's generic passwords (kept in the game's home folder). Registered after the other framework shims: these
// replace their fallbacks of the same name.
void register_host_net_shims(loader::SymbolResolver& resolver);

}  // namespace frameworks
}  // namespace machlator
