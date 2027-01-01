#pragma once

// The network interfaces as a Mac lists them: for getifaddrs, if_nametoindex, if_indextoname, if_nameindex, sysctl's
// NET_RT_IFLIST and the interface requests of ioctl.
//
// Android gives an app the addresses alone (since Android 11 no link-layer entry of any interface), under Linux's names. A
// Mac has a link entry (AF_LINK) for every interface, in front of its addresses; its loopback is lo0 and the network it uses
// is en0. Programs rely on both. Sleeping Dogs makes an identifier from the link address: for every address it searches the
// list for the link entry of the same interface, without a look at the end of the list, and fell off it (0.6.73). Others ask
// for "en0" by its name.
//
// What is made from the host's list is tested on the PC with lists written by hand: tests/test_darwin/net_interfaces_test.cpp.

#include <ifaddrs.h>
#include <linux/if_link.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netpacket/packet.h>
#include <sys/socket.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "darwin_abi.hpp"

namespace machlator::darwin::netif {

constexpr uint8_t kAfInet = 2, kAfLink = 18, kAfInet6 = 30;          // Darwin's address families
constexpr uint8_t kTypeEther = 6, kTypeLoop = 0x18, kTypeOther = 1;  // IFT_*
constexpr unsigned kMadeUpIndex = 0x7fff;                            // en0's number while the host has no network
constexpr uint8_t kHiddenAddress[6] = {0x02, 0, 0, 0, 0, 0};         // what Android tells apps for any interface

// Darwin's struct ifaddrs: the same order of the fields as Linux's.
struct Ifaddrs {
    Ifaddrs* ifa_next;
    char* ifa_name;
    uint32_t ifa_flags;
    void* ifa_addr;
    void* ifa_netmask;
    void* ifa_dst;  // ifa_dstaddr / ifa_broadaddr (a macro name in Bionic's ifaddrs.h)
    void* ifa_data_;
};

// "wlan0:1", a second address with a label of its own, belongs to wlan0.
inline std::string_view interface_of(const char* label) {
    const std::string_view n = label ? label : "";
    return n.substr(0, n.find(':'));
}

// The host's interface that is en0 here: the one whose network is in use; empty when there is none.
inline std::string main_interface(const ifaddrs* host) {
    std::string_view best;
    int best_rank = 0;
    for (const ifaddrs* h = host; h; h = h->ifa_next) {
        const std::string_view name = interface_of(h->ifa_name);
        if (name == "en0") return "en0";
        if (name.empty() || (h->ifa_flags & IFF_LOOPBACK) || !h->ifa_addr) continue;
        int address = 0;
        if (h->ifa_addr->sa_family == AF_INET) {
            address = 2;
        } else if (h->ifa_addr->sa_family == AF_INET6) {
            const auto* a = reinterpret_cast<const sockaddr_in6*>(h->ifa_addr);
            address = IN6_IS_ADDR_LINKLOCAL(&a->sin6_addr) ? 0 : 1;  // Android's dummy0 has one of those and leads nowhere
        }
        if (!address) continue;
        // A network cable or Wi-Fi before a mobile connection or a VPN, which are lines between two points.
        const int rank = ((h->ifa_flags & IFF_RUNNING) ? 16 : 0) + ((h->ifa_flags & IFF_UP) ? 8 : 0) + address * 2 +
                         ((h->ifa_flags & IFF_BROADCAST) ? 1 : 0);
        if (rank > best_rank) {
            best = name;
            best_rank = rank;
        }
    }
    return std::string(best);
}

inline std::string loopback_interface(const ifaddrs* host) {
    for (const ifaddrs* h = host; h; h = h->ifa_next) {
        if (h->ifa_name && (h->ifa_flags & IFF_LOOPBACK)) return std::string(interface_of(h->ifa_name));
    }
    return "lo";
}

inline size_t darwin_sockaddr_size(const sockaddr* sa) {
    if (!sa) return 0;
    return sa->sa_family == AF_INET ? sizeof(sockaddr_in) : sa->sa_family == AF_INET6 ? sizeof(sockaddr_in6) : 0;
}

constexpr size_t round8(size_t n) { return (n + 7) & ~size_t{7}; }

// One entry of the list, freed with free(). `link`: the interface's link entry, with `hw` (alen bytes) and `stats`.
struct LinkInfo {
    unsigned index = 0;
    uint8_t type = kTypeOther, alen = 0;
    uint8_t hw[8] = {};
    const rtnl_link_stats* stats = nullptr;
};
inline Ifaddrs* make_entry(const std::string& name, uint32_t host_flags, const ifaddrs* from, const LinkInfo* link) {
    const sockaddr* addrs[3] = {from ? from->ifa_addr : nullptr, from ? from->ifa_netmask : nullptr, from ? from->ifa_dstaddr : nullptr};
    const size_t nlen = std::min<size_t>(name.size(), IFNAMSIZ - 1);
    const size_t dl = link ? 8 + std::max<size_t>(12, nlen + link->alen) : 0;
    size_t total = round8(sizeof(Ifaddrs)) + round8(dl) + (link ? sizeof(DarwinIfData) : 0) + name.size() + 1;
    if (!link) {
        for (const sockaddr* sa : addrs) total += round8(darwin_sockaddr_size(sa));
    }
    auto* block = static_cast<uint8_t*>(std::calloc(1, total));
    if (!block) return nullptr;
    auto* d = reinterpret_cast<Ifaddrs*>(block);
    size_t off = round8(sizeof(Ifaddrs));
    if (link) {
        uint8_t* out = block + off;  // struct sockaddr_dl: length, family, index, type, lengths of the name and address, both
        const uint16_t index = static_cast<uint16_t>(link->index);
        out[0] = static_cast<uint8_t>(dl);
        out[1] = kAfLink;
        std::memcpy(out + 2, &index, 2);
        out[4] = link->type;
        out[5] = static_cast<uint8_t>(nlen);
        out[6] = link->alen;
        std::memcpy(out + 8, name.data(), nlen);
        std::memcpy(out + 8 + nlen, link->hw, link->alen);
        d->ifa_addr = out;
        off += round8(dl);
        auto* id = reinterpret_cast<DarwinIfData*>(block + off);
        id->ifi_type = link->type;
        id->ifi_addrlen = link->alen;
        id->ifi_hdrlen = link->type == kTypeEther ? 14 : 0;
        id->ifi_mtu = link->type == kTypeLoop ? 16384 : 1500;
        if (const rtnl_link_stats* st = link->stats) {
            id->ifi_ipackets = st->rx_packets;
            id->ifi_opackets = st->tx_packets;
            id->ifi_ibytes = st->rx_bytes;
            id->ifi_obytes = st->tx_bytes;
            id->ifi_ierrors = st->rx_errors;
            id->ifi_oerrors = st->tx_errors;
            id->ifi_iqdrops = st->rx_dropped;
            id->ifi_imcasts = st->multicast;
            id->ifi_collisions = st->collisions;
        }
        d->ifa_data_ = id;
        off += sizeof(DarwinIfData);
    } else {
        void** slots[3] = {&d->ifa_addr, &d->ifa_netmask, &d->ifa_dst};
        for (int i = 0; i < 3; ++i) {
            const size_t n = darwin_sockaddr_size(addrs[i]);
            if (!n) continue;
            std::memcpy(block + off, addrs[i], n);
            block[off] = static_cast<uint8_t>(n);
            block[off + 1] = addrs[i]->sa_family == AF_INET6 ? kAfInet6 : kAfInet;
            *slots[i] = block + off;
            off += round8(n);
        }
    }
    d->ifa_name = reinterpret_cast<char*>(block + off);
    std::memcpy(d->ifa_name, name.c_str(), name.size() + 1);
    d->ifa_flags = (host_flags & 0x3ff) | ((host_flags & IFF_MULTICAST) ? 0x8000u : 0u);  // the rest has the same numbers
    return d;
}

inline void free_list(Ifaddrs* list) {
    while (list) {
        Ifaddrs* next = list->ifa_next;
        std::free(list);
        list = next;
    }
}

// The Mac's list made from the host's. `en0_address`: six bytes the player set for en0, null: the host's own, or what
// Android tells apps. `index_of`: the number of a host's interface. Each interface: its link entry, then its addresses;
// the loopback first, then en0, which a Mac has without a network too.
inline Ifaddrs* make_list(const ifaddrs* host, const uint8_t* en0_address, unsigned (*index_of)(const char*)) {
    struct Found {
        std::string host, name;
        uint32_t flags = 0;
        const ifaddrs* link = nullptr;
        std::vector<const ifaddrs*> addresses;
    };
    const std::string main = main_interface(host), loop = loopback_interface(host);
    std::vector<Found> all;
    for (const ifaddrs* h = host; h; h = h->ifa_next) {
        const std::string_view n = interface_of(h->ifa_name);
        if (n.empty()) continue;
        auto f = std::find_if(all.begin(), all.end(), [n](const Found& x) { return x.host == n; });
        if (f == all.end()) {
            Found made;
            made.host = n;
            made.name = made.host == main ? "en0" : made.host == loop ? "lo0" : made.host;
            made.flags = h->ifa_flags;
            all.push_back(std::move(made));
            f = all.end() - 1;
        }
        if (h->ifa_addr && h->ifa_addr->sa_family == AF_PACKET) f->link = h;
        else if (darwin_sockaddr_size(h->ifa_addr)) f->addresses.push_back(h);  // other families: none a Mac lists
    }
    if (main.empty()) {
        Found made;
        made.name = "en0";
        made.flags = IFF_UP | IFF_BROADCAST | IFF_RUNNING | IFF_MULTICAST;
        all.push_back(std::move(made));
    }
    const auto place = [](const Found& f) { return f.name == "lo0" ? 0 : f.name == "en0" ? 1 : 2; };
    std::stable_sort(all.begin(), all.end(), [&place](const Found& a, const Found& b) { return place(a) < place(b); });

    Ifaddrs* first = nullptr;
    Ifaddrs** tail = &first;
    const auto add = [&tail](Ifaddrs* e) {
        if (!e) return;
        *tail = e;
        tail = &e->ifa_next;
    };
    for (const Found& f : all) {
        LinkInfo link;
        const auto* ll = f.link ? reinterpret_cast<const sockaddr_ll*>(f.link->ifa_addr) : nullptr;
        const bool en0 = f.name == "en0";
        if (!f.host.empty()) link.index = ll ? static_cast<unsigned>(ll->sll_ifindex) : index_of(f.host.c_str());
        if (en0 && !link.index) link.index = kMadeUpIndex;
        if (f.flags & IFF_LOOPBACK) {
            link.type = kTypeLoop;
        } else if (en0 || (f.flags & IFF_BROADCAST)) {
            link.type = kTypeEther;
            link.alen = 6;
            const bool known = ll && ll->sll_halen == 6;
            std::memcpy(link.hw, en0 && en0_address ? en0_address : known ? ll->sll_addr : kHiddenAddress, 6);
        }
        if (f.link) link.stats = static_cast<const rtnl_link_stats*>(f.link->ifa_data);
        add(make_entry(f.name, f.flags, nullptr, &link));
        for (const ifaddrs* a : f.addresses) add(make_entry(f.name, a->ifa_flags ? a->ifa_flags : f.flags, a, nullptr));
    }
    return first;
}

// The list as it is now; null with errno set when the host gives none.
inline Ifaddrs* current_list(const uint8_t* en0_address) {
    ifaddrs* host = nullptr;
    if (::getifaddrs(&host) != 0) return nullptr;
    Ifaddrs* list = make_list(host, en0_address, &::if_nametoindex);
    ::freeifaddrs(host);
    if (!list) errno = ENOMEM;
    return list;
}

inline const Ifaddrs* link_entry(const Ifaddrs* list, std::string_view name) {
    for (const Ifaddrs* e = list; e; e = e->ifa_next) {
        if (name == e->ifa_name && e->ifa_addr && static_cast<const uint8_t*>(e->ifa_addr)[1] == kAfLink) return e;
    }
    return nullptr;
}
inline unsigned index_in(const Ifaddrs* link) {
    uint16_t i = 0;
    if (link) std::memcpy(&i, static_cast<const uint8_t*>(link->ifa_addr) + 2, 2);
    return i;
}

// A program's name for an interface ("en0", "lo0") -> its number, 0: none. A host's name is taken too.
inline unsigned index_of_name(const char* name) {
    if (!name) return 0;
    const std::string_view n = name;
    if (n == "en0" || n == "lo0") {
        Ifaddrs* list = current_list(nullptr);
        const unsigned index = index_in(link_entry(list, n));
        free_list(list);
        if (index) return index;
        if (n == "en0") return kMadeUpIndex;
    }
    return ::if_nametoindex(name);
}

// The other way; `out` has room for IFNAMSIZ (16) characters. False: no such interface.
inline bool name_of_index(unsigned index, char* out) {
    Ifaddrs* list = current_list(nullptr);
    bool found = false;
    for (const Ifaddrs* e = list; e && !found; e = e->ifa_next) {
        if (index && index_in(link_entry(e, e->ifa_name)) == index) {
            const size_t n = std::min<size_t>(std::strlen(e->ifa_name), IFNAMSIZ - 1);
            std::memcpy(out, e->ifa_name, n);
            out[n] = '\0';
            found = true;
        }
    }
    free_list(list);
    return found || (index && ::if_indextoname(index, out) != nullptr);
}

// if_nameindex: pairs of a number and a name, a zeroed pair at the end; one block, freed with free().
struct NameIndex {
    unsigned index;
    char* name;
};
inline NameIndex* name_index(const Ifaddrs* list) {
    size_t n = 1, text = 0;
    const auto is_link = [](const Ifaddrs* e) { return static_cast<const uint8_t*>(e->ifa_addr)[1] == kAfLink; };
    for (const Ifaddrs* e = list; e; e = e->ifa_next) {
        if (is_link(e)) ++n, text += std::strlen(e->ifa_name) + 1;
    }
    auto* out = static_cast<NameIndex*>(std::calloc(1, n * sizeof(NameIndex) + text));
    if (!out) return nullptr;
    char* at = reinterpret_cast<char*>(out + n);
    size_t i = 0;
    for (const Ifaddrs* e = list; e; e = e->ifa_next) {
        if (!is_link(e)) continue;
        const size_t len = std::strlen(e->ifa_name) + 1;
        std::memcpy(at, e->ifa_name, len);
        out[i++] = {index_in(e), at};
        at += len;
    }
    return out;
}

// ioctl's requests about interfaces, by Darwin's numbers.
constexpr uint32_t kGetList = 0xc00c6924;       // SIOCGIFCONF: struct ifconf, 12 bytes: length, then the buffer's address
constexpr uint32_t kGetFlags = 0xc0206911;      // the rest: struct ifreq, 32 bytes: a name of 16, then the value
constexpr uint32_t kGetAddress = 0xc0206921;
constexpr uint32_t kGetPeer = 0xc0206922;
constexpr uint32_t kGetBroadcast = 0xc0206923;
constexpr uint32_t kGetNetmask = 0xc0206925;
constexpr uint32_t kGetMtu = 0xc0206933;
constexpr bool is_request(uint32_t r) {
    return r == kGetList || r == kGetFlags || r == kGetAddress || r == kGetPeer || r == kGetBroadcast || r == kGetNetmask || r == kGetMtu;
}

// Answers one of them from the list; 0 or Darwin's errno.
inline int request(uint32_t what, void* arg, const Ifaddrs* list) {
    if (!arg) return 14;  // EFAULT
    auto* a = static_cast<uint8_t*>(arg);
    if (what == kGetList) {
        int32_t room = 0;
        uint8_t* out = nullptr;
        std::memcpy(&room, a, 4);
        std::memcpy(&out, a + 4, 8);
        if (!out && room > 0) return 14;
        int32_t left = room;
        // As macOS counts: an entry is written while more than one plain entry's room is left.
        for (const Ifaddrs* e = list; e && left > 32; e = e->ifa_next) {
            const auto* sa = static_cast<const uint8_t*>(e->ifa_addr);
            const int32_t n = 16 + std::max<int32_t>(16, sa[0]);
            if (n > left) break;
            std::memset(out, 0, static_cast<size_t>(n));
            std::memcpy(out, e->ifa_name, std::min<size_t>(std::strlen(e->ifa_name), 15));
            std::memcpy(out + 16, sa, sa[0]);
            out += n;
            left -= n;
        }
        const int32_t used = room > 0 ? room - left : 0;
        std::memcpy(a, &used, 4);
        return 0;
    }
    char name[17] = {};
    std::memcpy(name, a, 16);
    bool known = false;
    for (const Ifaddrs* e = list; e; e = e->ifa_next) {
        if (std::strcmp(e->ifa_name, name) != 0) continue;
        known = true;
        const uint8_t family = static_cast<const uint8_t*>(e->ifa_addr)[1];
        if (what == kGetFlags) {
            const uint16_t flags = static_cast<uint16_t>(e->ifa_flags);
            std::memcpy(a + 16, &flags, 2);
            return 0;
        }
        if (what == kGetMtu && family == kAfLink) {
            const int32_t mtu = static_cast<int32_t>(static_cast<const DarwinIfData*>(e->ifa_data_)->ifi_mtu);
            std::memcpy(a + 16, &mtu, 4);
            return 0;
        }
        if (what == kGetMtu || family != kAfInet) continue;
        const void* from = what == kGetAddress ? e->ifa_addr : what == kGetNetmask ? e->ifa_netmask : e->ifa_dst;
        if (!from) return 22;  // EINVAL: an interface without a broadcast address, or without a peer
        std::memcpy(a + 16, from, 16);
        return 0;
    }
    return known ? 49 : 6;  // EADDRNOTAVAIL, ENXIO
}

}  // namespace machlator::darwin::netif
