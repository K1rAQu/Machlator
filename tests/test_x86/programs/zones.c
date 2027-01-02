// The process's malloc zones, and a program that puts its own at the head of them as Chromium's allocator does: the default
// zone is taken away and registered again, and the last one of the list takes its place.
#include "bench.h"

typedef struct Zone Zone;
typedef struct {
    int (*enumerator)(unsigned, void*, unsigned, unsigned long, void*, void*);
    size_t (*good_size)(Zone*, size_t);
    int (*check)(Zone*);
    void (*print)(Zone*, int);
    void (*log)(Zone*, void*);
    void (*force_lock)(Zone*);
    void (*force_unlock)(Zone*);
    void (*statistics)(Zone*, void*);
    int (*zone_locked)(Zone*);
} Questions;
struct Zone {
    void *reserved1, *reserved2;
    size_t (*size)(Zone*, const void*);
    void* (*malloc)(Zone*, size_t);
    void* (*calloc)(Zone*, size_t, size_t);
    void* (*valloc)(Zone*, size_t);
    void (*free)(Zone*, void*);
    void* (*realloc)(Zone*, void*, size_t);
    void (*destroy)(Zone*);
    const char* name;
    void *batch_malloc, *batch_free;
    Questions* ask;
    unsigned version;
};
extern unsigned mach_task_self_;
int malloc_get_all_zones(unsigned, void*, Zone***, unsigned*);
Zone* malloc_default_zone(void);
Zone* malloc_create_zone(size_t, unsigned);
void malloc_destroy_zone(Zone*);
void malloc_zone_register(Zone*);
void malloc_zone_unregister(Zone*);

static unsigned zones(Zone*** list)
{
    unsigned n = 0;
    return malloc_get_all_zones(mach_task_self_, NULL, list, &n) == 0 ? n : 0;
}
int main(void)
{
    Zone** list = NULL;
    Zone* const first = malloc_default_zone();
    const unsigned before = zones(&list);
    check(before >= 1 && list && list[0] == first, "the default zone is the first");
    Questions* const ask = first->ask;
    check(first->version >= 5 && ask && ask->good_size(first, 20) >= 20 && ask->check(first) == 1, "it answers what is asked about it");
    ask->force_lock(first), ask->force_unlock(first);

    Zone* const made = malloc_create_zone(0, 0);
    check(made && zones(&list) == before + 1 && list[before] == made, "a zone that is made is in the list");
    malloc_destroy_zone(made);
    check(zones(&list) == before, "and gone with its end");

    static Zone own;
    own = *first;
    own.name = "Own";
    malloc_zone_register(&own);
    malloc_zone_register(&own);
    check(zones(&list) == before + 1 && list[0] == first && list[before] == &own, "the program's own, once");
    malloc_zone_unregister(first);
    malloc_zone_register(first);
    check(zones(&list) == before + 1 && list[0] == &own && list[before] == first, "is the first after the default one went and came back");
    void* const p = malloc(100);
    check(p && first->size(first, p) >= 100, "malloc goes on");
    free(p);
    malloc_zone_unregister(&own);
    check(zones(&list) == before && list[0] == first, "without it everything is as it was");
    return finish();
}
