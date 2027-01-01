// The interfaces as a Mac lists them (runtime/darwin/net_interfaces.hpp), made from lists of a phone written by hand, and
// once from this system's own. Run by tests/test_frameworks/run_small_pieces_test.py.
#include "darwin/net_interfaces.hpp"

#include <arpa/inet.h>

#include <cstdio>
#include <deque>

using namespace machlator::darwin;

namespace {
int g_checks = 0, g_failed = 0;
void check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) {
        ++g_failed;
        std::printf("FAIL  %s\n", what);
    }
}

// A host's list under construction.
struct Host {
    std::deque<ifaddrs> entries;
    std::deque<sockaddr_storage> addresses;
    std::deque<std::string> names;
    sockaddr* address(int family, const char* text) {
        addresses.emplace_back();
        auto* s = &addresses.back();
        s->ss_family = static_cast<sa_family_t>(family);
        if (family == AF_INET) inet_pton(AF_INET, text, &reinterpret_cast<sockaddr_in*>(s)->sin_addr);
        else inet_pton(AF_INET6, text, &reinterpret_cast<sockaddr_in6*>(s)->sin6_addr);
        return reinterpret_cast<sockaddr*>(s);
    }
    ifaddrs& push(const char* name, unsigned flags, sockaddr* a) {
        names.emplace_back(name);
        if (!entries.empty()) entries.back().ifa_next = nullptr;
        entries.emplace_back();
        ifaddrs& e = entries.back();
        e.ifa_name = names.back().data();
        e.ifa_flags = flags;
        e.ifa_addr = a;
        if (entries.size() > 1) entries[entries.size() - 2].ifa_next = &e;
        return e;
    }
    void add(const char* name, unsigned flags, int family, const char* text, const char* mask = nullptr, const char* other = nullptr) {
        ifaddrs& e = push(name, flags, address(family, text));
        if (mask) e.ifa_netmask = address(family, mask);
        if (other) e.ifa_dstaddr = address(family, other);
    }
    void link(const char* name, unsigned flags, int index, const uint8_t (&hw)[6]) {
        addresses.emplace_back();
        auto* ll = reinterpret_cast<sockaddr_ll*>(&addresses.back());
        ll->sll_family = AF_PACKET;
        ll->sll_ifindex = index;
        ll->sll_hatype = 1;
        ll->sll_halen = 6;
        std::memcpy(ll->sll_addr, hw, 6);
        push(name, flags, reinterpret_cast<sockaddr*>(ll));
    }
    const ifaddrs* list() const { return entries.empty() ? nullptr : &entries.front(); }
};

unsigned index_of(const char* name) {
    if (!std::strcmp(name, "lo")) return 1;
    if (!std::strcmp(name, "dummy0")) return 2;
    if (!std::strcmp(name, "wlan0")) return 31;
    if (!std::strcmp(name, "rmnet_data2")) return 17;
    if (!std::strcmp(name, "tun0")) return 40;
    return 0;
}

std::string text_of(const netif::Ifaddrs* list) {
    std::string out;
    for (const auto* e = list; e; e = e->ifa_next) {
        const uint8_t family = static_cast<const uint8_t*>(e->ifa_addr)[1];
        out += (out.empty() ? "" : " ") + std::string(e->ifa_name) + (family == 18 ? "/link" : family == 2 ? "/4" : family == 30 ? "/6" : "/?");
    }
    return out;
}

// What Sleeping Dogs does: for each address the link entry of the same name, searched without an end.
bool every_address_has_its_link(const netif::Ifaddrs* list) {
    for (const auto* e = list; e; e = e->ifa_next) {
        const auto* p = list;
        while (p && (std::strcmp(p->ifa_name, e->ifa_name) != 0 || static_cast<const uint8_t*>(p->ifa_addr)[1] != 18)) p = p->ifa_next;
        if (!p) return false;
    }
    return true;
}

constexpr unsigned kUp = IFF_UP | IFF_RUNNING, kLan = kUp | IFF_BROADCAST | IFF_MULTICAST, kLine = kUp | IFF_POINTOPOINT;
constexpr uint8_t kMask[6] = {0x02, 0, 0, 0, 0, 0};

void phone_with_wifi() {
    Host h;  // Android 11 and later: no link entry at all
    h.add("dummy0", kUp | IFF_BROADCAST | IFF_NOARP, AF_INET6, "fe80::1", "ffff:ffff:ffff:ffff::");
    h.add("lo", kUp | IFF_LOOPBACK, AF_INET, "127.0.0.1", "255.0.0.0");
    h.add("rmnet_data2", kUp, AF_INET, "10.1.2.3", "255.255.255.252");
    h.add("wlan0", kLan, AF_INET, "192.168.1.7", "255.255.255.0", "192.168.1.255");
    h.add("lo", kUp | IFF_LOOPBACK, AF_INET6, "::1", "ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff");
    h.add("wlan0", kLan, AF_INET6, "fe80::2", "ffff:ffff:ffff:ffff::");
    check(netif::main_interface(h.list()) == "wlan0", "Wi-Fi is the network in use");
    netif::Ifaddrs* l = netif::make_list(h.list(), nullptr, &index_of);
    check(text_of(l) == "lo0/link lo0/4 lo0/6 en0/link en0/4 en0/6 dummy0/link dummy0/6 rmnet_data2/link rmnet_data2/4", "the list of a phone with Wi-Fi");
    if (text_of(l).empty()) return;
    check(every_address_has_its_link(l), "each address has its link entry");
    const auto* en0 = netif::link_entry(l, "en0");
    const auto* dl = static_cast<const uint8_t*>(en0->ifa_addr);
    check(netif::index_in(en0) == 31 && dl[0] == 20 && dl[4] == 6 && dl[5] == 3 && dl[6] == 6, "en0's link address: number, lengths, Ethernet");
    check(!std::memcmp(dl + 8, "en0", 3) && !std::memcmp(dl + 11, kMask, 6), "en0's name and address");
    check(en0->ifa_flags == (0x1u | 0x2u | 0x40u | 0x8000u), "en0's flags with Darwin's numbers");
    const auto* data = static_cast<const DarwinIfData*>(en0->ifa_data_);
    check(data->ifi_type == 6 && data->ifi_addrlen == 6 && data->ifi_mtu == 1500, "en0's data");
    const auto* lo = static_cast<const uint8_t*>(netif::link_entry(l, "lo0")->ifa_addr);
    check(lo[4] == 0x18 && lo[6] == 0 && lo[2] == 1, "the loopback's link entry has no address");
    const auto* line = static_cast<const uint8_t*>(netif::link_entry(l, "rmnet_data2")->ifa_addr);
    check(line[0] == 8 + 12 && line[6] == 0 && line[5] == 11, "a mobile connection's link entry");
    const auto* a = en0->ifa_next;
    const auto* sin = static_cast<const uint8_t*>(a->ifa_addr);
    check(sin[0] == 16 && sin[1] == 2 && sin[4] == 192 && sin[7] == 7, "an address with its length and family");
    check(static_cast<const uint8_t*>(a->ifa_netmask)[6] == 255 && static_cast<const uint8_t*>(a->ifa_dst)[7] == 255, "its mask and broadcast address");
    check(static_cast<const uint8_t*>(a->ifa_next->ifa_addr)[0] == 28 && static_cast<const uint8_t*>(a->ifa_next->ifa_addr)[1] == 30, "an address of version 6");

    // ioctl
    uint8_t buffer[400], conf[12];
    const auto ask = [&](int32_t room) {
        std::memset(buffer, 0xee, sizeof(buffer));
        uint8_t* at = buffer;
        std::memcpy(conf, &room, 4);
        std::memcpy(conf + 4, &at, 8);
        const int rc = netif::request(netif::kGetList, conf, l);
        int32_t used = -1;
        std::memcpy(&used, conf, 4);
        return rc == 0 ? used : -rc;
    };
    // Ten entries: 32 bytes each, 44 for an address of version 6 and 36 where a name of 11 makes no difference (12 + 8 = 20 > 16).
    const int32_t all = ask(400);
    std::string names;
    for (int32_t at = 0; at < all;) {
        names += std::string(reinterpret_cast<char*>(buffer + at)) + " ";
        at += 16 + std::max<int32_t>(16, buffer[at + 16]);
    }
    check(names == "lo0 lo0 lo0 en0 en0 en0 dummy0 dummy0 rmnet_data2 rmnet_data2 ", "SIOCGIFCONF names every entry");
    check(all < 400 && buffer[all] == 0xee, "and writes no further than it says");
    check(ask(32) == 0 && buffer[0] == 0xee, "no room for more than one: nothing, as on a Mac");
    check(ask(0) == 0, "no room at all");
    const int32_t some = ask(100);
    check(some > 32 && some <= 100 && buffer[some] == 0xee, "a small buffer gets the first ones");
    uint8_t req[32] = {};
    std::strcpy(reinterpret_cast<char*>(req), "en0");
    uint16_t flags = 0;
    check(netif::request(netif::kGetFlags, req, l) == 0 && (std::memcpy(&flags, req + 16, 2), flags == 0x8043), "SIOCGIFFLAGS");
    check(netif::request(netif::kGetAddress, req, l) == 0 && req[16] == 16 && req[17] == 2 && req[20] == 192 && req[23] == 7, "SIOCGIFADDR");
    check(netif::request(netif::kGetNetmask, req, l) == 0 && req[22] == 255 && req[23] == 0, "SIOCGIFNETMASK");
    check(netif::request(netif::kGetBroadcast, req, l) == 0 && req[23] == 255, "SIOCGIFBRDADDR");
    int32_t mtu = 0;
    check(netif::request(netif::kGetMtu, req, l) == 0 && (std::memcpy(&mtu, req + 16, 4), mtu == 1500), "SIOCGIFMTU");
    std::strcpy(reinterpret_cast<char*>(req), "dummy0");
    check(netif::request(netif::kGetAddress, req, l) == 49, "an interface without an address of version 4");
    std::strcpy(reinterpret_cast<char*>(req), "en7");
    check(netif::request(netif::kGetFlags, req, l) == 6, "no such interface");
    check(netif::request(netif::kGetFlags, nullptr, l) == 14 && netif::is_request(0xc00c6924) && !netif::is_request(0x4004667f), "which requests are these");

    auto* names_of = netif::name_index(l);
    check(names_of && !std::strcmp(names_of[0].name, "lo0") && names_of[1].index == 31 && !std::strcmp(names_of[3].name, "rmnet_data2") &&
              names_of[4].index == 0 && !names_of[4].name, "if_nameindex");
    std::free(names_of);
    netif::free_list(l);

    const uint8_t mine[6] = {0xa0, 1, 2, 3, 4, 5};
    l = netif::make_list(h.list(), mine, &index_of);
    check(!std::memcmp(static_cast<const uint8_t*>(netif::link_entry(l, "en0")->ifa_addr) + 11, mine, 6), "the address the player gave");
    netif::free_list(l);
}

void other_networks() {
    Host mobile;
    mobile.add("lo", kUp | IFF_LOOPBACK, AF_INET, "127.0.0.1", "255.0.0.0");
    mobile.add("rmnet_data2", kUp, AF_INET, "10.1.2.3", "255.255.255.252");
    netif::Ifaddrs* l = netif::make_list(mobile.list(), nullptr, &index_of);
    check(text_of(l) == "lo0/link lo0/4 en0/link en0/4", "a mobile connection alone is en0");
    check(static_cast<const uint8_t*>(netif::link_entry(l, "en0")->ifa_addr)[6] == 6, "with a link address of six bytes, as every Mac's");
    netif::free_list(l);

    Host vpn;
    vpn.add("tun0", kLine | IFF_MULTICAST, AF_INET, "10.8.0.2", "255.255.255.255", "10.8.0.1");
    vpn.add("wlan0", kLan, AF_INET, "192.168.1.7", "255.255.255.0");
    vpn.add("wlan0:1", kLan, AF_INET, "192.168.1.8", "255.255.255.0");
    l = netif::make_list(vpn.list(), nullptr, &index_of);
    check(text_of(l) == "en0/link en0/4 en0/4 tun0/link tun0/4", "Wi-Fi before a VPN; a labelled address belongs to its interface");
    netif::free_list(l);

    Host none;
    none.add("lo", kUp | IFF_LOOPBACK, AF_INET, "127.0.0.1", "255.0.0.0");
    none.add("dummy0", kUp | IFF_BROADCAST, AF_INET6, "fe80::1");
    check(netif::main_interface(none.list()).empty(), "an address that leads nowhere is no network");
    l = netif::make_list(none.list(), nullptr, &index_of);
    check(text_of(l) == "lo0/link lo0/4 en0/link dummy0/link dummy0/6", "without a network en0 is there, without an address");
    check(netif::index_in(netif::link_entry(l, "en0")) == netif::kMadeUpIndex, "with a number of its own");
    netif::free_list(l);
    l = netif::make_list(nullptr, nullptr, &index_of);
    check(text_of(l) == "en0/link", "an empty list");
    netif::free_list(l);

    Host pc;  // a Linux computer names its link entries
    const uint8_t hw[6] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60}, docker[6] = {2, 2, 2, 2, 2, 2};
    pc.link("enp5s0", kLan, 3, hw);
    pc.link("docker0", IFF_UP | IFF_BROADCAST | IFF_MULTICAST, 4, docker);
    pc.add("docker0", IFF_UP | IFF_BROADCAST | IFF_MULTICAST, AF_INET, "172.17.0.1", "255.255.0.0");
    pc.add("enp5s0", kLan, AF_INET, "192.168.1.9", "255.255.255.0");
    l = netif::make_list(pc.list(), nullptr, &index_of);
    check(text_of(l) == "en0/link en0/4 docker0/link docker0/4", "a computer: the running network is en0");
    const auto* e = netif::link_entry(l, "en0");
    check(netif::index_in(e) == 3 && !std::memcmp(static_cast<const uint8_t*>(e->ifa_addr) + 11, hw, 6), "with the number and address its system gives");
    netif::free_list(l);

    Host mac;
    mac.add("en1", kLan, AF_INET, "10.0.0.1");
    mac.add("en0", kLan, AF_INET, "10.0.0.2");
    check(netif::main_interface(mac.list()) == "en0", "one that is called en0 already");
}

void this_system() {
    netif::Ifaddrs* l = netif::current_list(nullptr);
    check(l && every_address_has_its_link(l) && netif::link_entry(l, "lo0") && netif::link_entry(l, "en0"), "this system's own list");
    netif::free_list(l);
    char name[16] = {};
    const unsigned lo = netif::index_of_name("lo0"), en0 = netif::index_of_name("en0");
    check(lo && lo == ::if_nametoindex("lo") && netif::name_of_index(lo, name) && !std::strcmp(name, "lo0"), "lo0 by its name and its number");
    check(en0 && (en0 == netif::kMadeUpIndex || (netif::name_of_index(en0, name) && !std::strcmp(name, "en0"))), "en0 by its name and its number");
    check(!netif::index_of_name("nothing9") && !netif::index_of_name(nullptr) && !netif::name_of_index(0, name) && !netif::name_of_index(9999, name), "what is not there");
}
}  // namespace

int main() {
    phone_with_wifi();
    other_networks();
    this_system();
    std::printf("net interfaces: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
