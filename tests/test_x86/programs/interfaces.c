// The network interfaces as a program meets them: the search Sleeping Dogs makes for its identifier (the link entry of an
// address's interface, without a look at the end of the list), en0 by its name and number, ioctl's list, sysctl's.
#include "bench.h"
typedef unsigned short uint16_t;
struct ifaddrs {
    struct ifaddrs* ifa_next;
    char* ifa_name;
    unsigned ifa_flags;
    uint8_t *ifa_addr, *ifa_netmask, *ifa_dstaddr;
    void* ifa_data;
};
struct if_nameindex { unsigned if_index; char* if_name; };
#pragma pack(push, 4)
struct ifconf { int ifc_len; char* ifc_buf; };
#pragma pack(pop)
int getifaddrs(struct ifaddrs**);
void freeifaddrs(struct ifaddrs*);
unsigned if_nametoindex(const char*);
char* if_indextoname(unsigned, char*);
struct if_nameindex* if_nameindex(void);
void if_freenameindex(struct if_nameindex*);
int socket(int, int, int);
int close(int);
int ioctl(int, unsigned long, ...);
int sysctl(int*, unsigned, void*, size_t*, void*, size_t);
int* __error(void);

static uint16_t index_of(const uint8_t* dl) { uint16_t i; memcpy(&i, dl + 2, 2); return i; }

int main(void)
{
    struct ifaddrs* list = NULL;
    check(getifaddrs(&list) == 0 && list, "getifaddrs");
    int addresses = 0, order = 1;
    for (struct ifaddrs* a = list; a; a = a->ifa_next) {
        if (a->ifa_addr[1] == 18) continue;
        struct ifaddrs* p = list;
        while (strcmp(p->ifa_name, a->ifa_name) != 0 || p->ifa_addr[1] != 18) p = p->ifa_next;  // as the game does it
        addresses++;
        for (struct ifaddrs* q = a; q; q = q->ifa_next) if (q == p) order = 0;
    }
    check(addresses > 0, "each address has the link entry of its interface");
    check(order, "in front of it");
    struct ifaddrs* en0 = list;
    while (en0 && (strcmp(en0->ifa_name, "en0") != 0 || en0->ifa_addr[1] != 18)) en0 = en0->ifa_next;
    check(en0 && en0->ifa_addr[4] == 6 && en0->ifa_addr[5] == 3 && en0->ifa_addr[6] == 6 && !memcmp(en0->ifa_addr + 8, "en0", 3), "en0's link address");
    check(!strcmp(list->ifa_name, "lo0") && list->ifa_addr[4] == 0x18, "the loopback is lo0 and comes first");
    if (!en0) return finish();
    uint8_t hw[6];
    memcpy(hw, en0->ifa_addr + 11, 6);
    const unsigned index = index_of(en0->ifa_addr);

    char name[16] = "";
    check(index && if_nametoindex("en0") == index, "if_nametoindex");
    check(if_indextoname(index, name) == name && !strcmp(name, "en0"), "if_indextoname");
    check(if_nametoindex("nothing9") == 0 && *__error() == 6, "no such interface: ENXIO");
    check(if_indextoname(9999, name) == NULL && *__error() == 6, "no such number: ENXIO");
    struct if_nameindex* all = if_nameindex();
    int seen = 0;
    for (struct if_nameindex* i = all; i && i->if_index; i++) if (!strcmp(i->if_name, "en0") && i->if_index == index) seen++;
    check(seen == 1, "if_nameindex");
    if_freenameindex(all);

    int mib[6] = {4, 17, 0, 18, 3, (int)index};  // CTL_NET, PF_ROUTE, 0, AF_LINK, NET_RT_IFLIST
    char message[512];
    size_t n = 0;
    check(sysctl(mib, 6, NULL, &n, NULL, 0) == 0 && n >= 132 && n <= sizeof(message), "sysctl: how long the interface's message is");
    check(sysctl(mib, 6, message, &n, NULL, 0) == 0 && index_of((uint8_t*)message + 112) == index && !memcmp(message + 112 + 8 + 3, hw, 6),
          "the message has the same number and address");

    const int fd = socket(2, 2, 0);
    char room[4096];
    struct ifconf conf = {sizeof(room), room};
    memset(room, 0x55, sizeof(room));
    check(sizeof(conf) == 12 && ioctl(fd, 0xc00c6924ul, &conf) == 0 && conf.ifc_len >= 64 && conf.ifc_len < (int)sizeof(room), "SIOCGIFCONF");
    int found = 0, entries = 0, of_list = 0;
    for (int at = 0; at < conf.ifc_len; entries++) {
        const uint8_t* sa = (uint8_t*)room + at + 16;
        if (!strcmp(room + at, "en0") && sa[1] == 18) found += !memcmp(sa + 11, hw, 6);
        at += 16 + (sa[0] > 16 ? sa[0] : 16);
    }
    for (struct ifaddrs* a = list; a; a = a->ifa_next) of_list++;
    check(found == 1 && entries == of_list, "it names the same entries");
    char req[32] = "en0";
    uint16_t flags = 0;
    check(ioctl(fd, 0xc0206911ul, req) == 0 && (memcpy(&flags, req + 16, 2), flags == (uint16_t)en0->ifa_flags), "SIOCGIFFLAGS");
    char none[32] = "nothing9";
    check(ioctl(fd, 0xc0206911ul, none) == -1 && *__error() == 6, "of no interface: ENXIO");
    close(fd);
    check(ioctl(-1, 0xc0206911ul, req) == -1 && *__error() == 9, "of no descriptor: EBADF");
    freeifaddrs(list);
    exit(finish());
}
