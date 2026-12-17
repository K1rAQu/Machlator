// runtime/darwin/icmp_dgram.hpp: a ping's reply as Linux gives it, turned into what a Mac program expects. The receiving half
// below accepts a reply by the rules of a real game (Path of Exile, 0x102c46dcc): IPv4 header, ICMP, a valid checksum, type
// and code 0, its own identifier and sequence number.

#include "../../runtime/darwin/icmp_dgram.hpp"

#include <cstdio>
#include <vector>

namespace icmp = machlator::darwin::icmp;

namespace {

int g_failed = 0;
#define CHECK(x) ((x) ? void() : (void)(++g_failed, std::printf("FAILED line %d: %s\n", __LINE__, #x)))

std::vector<uint8_t> message(uint8_t type, uint16_t id, uint16_t seq, size_t payload) {
    std::vector<uint8_t> m(8 + payload, 0xAA);
    m[0] = type;
    m[1] = m[2] = m[3] = 0;
    m[4] = static_cast<uint8_t>(id >> 8);
    m[5] = static_cast<uint8_t>(id);
    m[6] = static_cast<uint8_t>(seq >> 8);
    m[7] = static_cast<uint8_t>(seq);
    const uint16_t s = icmp::checksum(m.data(), m.size());
    m[2] = static_cast<uint8_t>(s >> 8);
    m[3] = static_cast<uint8_t>(s);
    return m;
}

bool accepted(const std::vector<uint8_t>& d, uint16_t id, uint16_t seq) {
    if (d.size() < 28 || (d[0] & 0xF0) != 0x40 || d[9] != 1) return false;
    const size_t head = (d[0] & 15) * 4u;
    if (head + 8 > d.size()) return false;
    std::vector<uint8_t> m(d.begin() + static_cast<std::ptrdiff_t>(head), d.end());
    const uint16_t sum = icmp::EchoIds::word(&m[2]);
    m[2] = m[3] = 0;
    return sum == icmp::checksum(m.data(), m.size()) && m[0] == 0 && m[1] == 0 && icmp::EchoIds::word(&m[4]) == id &&
           icmp::EchoIds::word(&m[6]) == seq;
}

std::vector<uint8_t> convert(const std::vector<uint8_t>& m, const icmp::EchoIds& ids, size_t cap = 65535) {
    std::vector<uint8_t> out(cap, 0xCC);
    out.resize(icmp::to_darwin(out.data(), cap, m.data(), m.size(), ids, 0x04030201u, 0x08070605u));
    return out;
}

}  // namespace

int main() {
    // RFC 1071's example, and an odd length.
    const uint8_t rfc[] = {0x00, 0x01, 0xF2, 0x03, 0xF4, 0xF5, 0xF6, 0xF7};
    CHECK(icmp::checksum(rfc, 8) == static_cast<uint16_t>(~0xDDF2));
    CHECK(icmp::checksum(rfc, 7) == static_cast<uint16_t>(~0xDCFB));

    icmp::EchoIds ids;
    const auto request = message(8, 0x1234, 0, 56);
    ids.sent(request.data(), request.size());
    // The kernel's number instead of the program's.
    const auto reply = message(0, 0xBEEF, 0, 56);
    CHECK(!accepted(reply, 0x1234, 0));  // as it was until now
    const auto mac = convert(reply, ids);
    CHECK(mac.size() == 84);
    CHECK(accepted(mac, 0x1234, 0));
    CHECK(!accepted(mac, 0xBEEF, 0));
    CHECK(mac[12] == 1 && mac[15] == 4 && mac[16] == 5 && mac[19] == 8);
    CHECK(mac[2] + (mac[3] << 8) == 64);  // host order, without the header

    // Several identifiers on one socket, answered out of order; one that was forgotten falls back to the last.
    for (uint16_t i = 1; i <= 100; ++i) {
        const auto r = message(8, static_cast<uint16_t>(0x100 + i), i, 9);
        ids.sent(r.data(), r.size());
    }
    for (uint16_t i : {uint16_t{100}, uint16_t{40}, uint16_t{99}}) {
        CHECK(accepted(convert(message(0, 7, i, 9), ids), static_cast<uint16_t>(0x100 + i), i));
    }
    CHECK(accepted(convert(message(0, 7, 3, 9), ids), 0x100 + 100, 3));

    // A short buffer is filled and no more; a message too short for an identifier stays as it is.
    CHECK(convert(reply, ids, 30).size() == 30);
    CHECK(convert(reply, ids, 10).size() == 10);
    const std::vector<uint8_t> stub = {0, 0, 1, 2};
    const std::vector<uint8_t> whole = {0x45, 0, 4, 0, 0, 0, 0, 0, 64, 1, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 0, 0, 1, 2};
    CHECK(convert(stub, ids) == whole);
    std::printf(g_failed ? "icmp_dgram: FAILED (%d)\n" : "icmp_dgram: OK\n", g_failed);
    return g_failed ? 1 : 0;
}
