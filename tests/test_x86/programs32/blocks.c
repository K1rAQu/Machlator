// Blocks a 32-bit program gives to C functions of the system. Its blocks have fields of four bytes, those of the runtime eight;
// each has to run with what it holds, and nothing of it may stay when the last one who keeps it lets go.
#include "mac32.h"
typedef struct _opaque* queue_t;
extern void* _NSConcreteStackBlock[32];
extern void* _NSConcreteGlobalBlock[32];
void* _Block_copy(const void*);
void _Block_release(const void*);
queue_t dispatch_queue_create(const char*, void*);
queue_t dispatch_get_global_queue(long, unsigned long);
void dispatch_async(queue_t, void (^)(void));
void dispatch_sync(queue_t, void (^)(void));
void dispatch_async_f(queue_t, void*, void (*)(void*));
void dispatch_sync_f(queue_t, void*, void (*)(void*));
void dispatch_barrier_async(queue_t, void (^)(void));
void dispatch_barrier_sync(queue_t, void (^)(void));
void dispatch_apply(size_t, queue_t, void (^)(size_t));
void dispatch_after(uint64_t, queue_t, void (^)(void));
uint64_t dispatch_time(uint64_t, long long);
void* dispatch_group_create(void);
void dispatch_group_async(void*, queue_t, void (^)(void));
void dispatch_group_notify(void*, queue_t, void (^)(void));
long dispatch_group_wait(void*, uint64_t);
void* dispatch_semaphore_create(long);
long dispatch_semaphore_wait(void*, uint64_t);
long dispatch_semaphore_signal(void*);
void* dispatch_data_create(const void*, size_t, queue_t, void (^)(void));
_Bool dispatch_data_apply(void*, _Bool (^)(void*, size_t, const void*, size_t));
void dispatch_release(void*);
void* dispatch_block_create(unsigned long, void (^)(void));
long dispatch_block_wait(void*, uint64_t);
void qsort_b(void*, size_t, size_t, int (^)(const void*, const void*));
void* bsearch_b(const void*, const void*, size_t, size_t, int (^)(const void*, const void*));
int mergesort(void*, size_t, size_t, int (*)(const void*, const void*));
static int by_tens(const void* a, const void* b) { return *(const int*)a / 10 - *(const int*)b / 10; }
#define FOREVER (~0ULL)

typedef struct { int a, b; double c; } Three;

static _Bool comes_to(volatile int* what, int value)  // a worker lets go of a block after it has run it
{
    void* const never = dispatch_semaphore_create(0);
    for (int i = 0; i < 400 && __sync_add_and_fetch(what, 0) != value; i++) dispatch_semaphore_wait(never, dispatch_time(0, 5000000));
    return __sync_add_and_fetch(what, 0) == value;
}

__attribute__((noinline)) static void (^made(int first, volatile int* sum))(void)
{
    __block int times = 0;
    void (^const once)(void) = ^{ __sync_add_and_fetch(sum, first + ++times); };
    return _Block_copy((void*)once);
}

static void add_five(void* to) { *(volatile int*)to += 5; }

int main(int argc, char** argv)
{
    const queue_t serial = dispatch_queue_create("a queue", NULL), global = dispatch_get_global_queue(0, 0);
    volatile int count = 0;
    volatile int* const at = &count;
    const Three three = {3, 4, 0.5};

    dispatch_sync(serial, ^{ *at += three.a * 10 + three.b + (int)(three.c * 200); });
    check(count == 134, "dispatch_sync runs a block with a structure it holds");

    __block int inside = 1;
    __block double wide = 1.5;
    dispatch_sync(serial, ^{ inside += 5, wide *= 3; });
    check(inside == 6 && wide == 4.5, "__block variables are the program's own");
    dispatch_barrier_sync(serial, ^{ inside *= 2; });
    check(inside == 12, "dispatch_barrier_sync");

    void* const ready = dispatch_semaphore_create(0);
    for (int i = 0; i < 100; i++) dispatch_async(serial, ^{ inside += i; });
    dispatch_async(serial, ^{ dispatch_semaphore_signal(ready); });
    dispatch_semaphore_wait(ready, FOREVER);
    check(inside == 12 + 4950, "a hundred blocks from a frame that went on, with a __block variable among them");

    void* const group = dispatch_group_create();
    count = 0;
    for (int i = 1; i <= 50; i++) dispatch_group_async(group, global, ^{ __sync_add_and_fetch(at, i); });
    check(dispatch_group_wait(group, FOREVER) == 0 && count == 1275, "dispatch_group_async on several threads");
    dispatch_group_notify(group, serial, ^{ *at = -1, dispatch_semaphore_signal(ready); });
    dispatch_semaphore_wait(ready, FOREVER);
    check(count == -1, "dispatch_group_notify");

    count = 0;
    dispatch_apply(64, global, ^(size_t i) { __sync_add_and_fetch(at, (int)i); });
    check(count == 2016, "dispatch_apply tells each its number");

    dispatch_after(dispatch_time(0, 20000000), serial, ^{ *at = 7, dispatch_semaphore_signal(ready); });
    dispatch_semaphore_wait(ready, FOREVER);
    check(count == 7, "dispatch_after, whose time has eight bytes");
    dispatch_barrier_async(serial, ^{ *at = 8, dispatch_semaphore_signal(ready); });
    dispatch_semaphore_wait(ready, FOREVER);
    check(count == 8, "dispatch_barrier_async");
    dispatch_async_f(serial, (void*)at, add_five);
    dispatch_sync_f(serial, (void*)at, add_five);
    check(count == 18, "dispatch_async_f and dispatch_sync_f: a function in a block's place");

    int numbers[6] = {5, 1, 9, 3, 7, 2}, sign = -1, key = 7;
    qsort_b(numbers, 6, sizeof(int), ^(const void* a, const void* b) { return sign * (*(const int*)a - *(const int*)b); });
    check(numbers[0] == 9 && numbers[1] == 7 && numbers[4] == 2 && numbers[5] == 1, "qsort_b asks the block");
    const int* const found = bsearch_b(&key, numbers, 6, sizeof(int), ^(const void* a, const void* b) { return sign * (*(const int*)a - *(const int*)b); });
    check(found == numbers + 1, "bsearch_b as well");

    int tens[6] = {31, 12, 39, 11, 30, 19};
    check(mergesort(tens, 6, sizeof(int), by_tens) == 0 && tens[0] == 12 && tens[1] == 11 && tens[2] == 19 && tens[3] == 31 && tens[5] == 30,
          "mergesort shows the function the program's own memory and keeps the order of equals");

    // a block that holds another one, and a block that outlives the frame its __block variable was in
    count = 0;
    void (^const kept)(void) = made(10, at);
    kept(), kept();
    check(count == 23, "a copied block and its __block variable after the frame is gone");
    void (^const outer)(void) = _Block_copy((void*)^{ kept(), __sync_add_and_fetch(at, 100); });
    _Block_release((void*)kept);
    dispatch_sync(serial, outer);
    check(count == 23 + 13 + 100, "a block held by another one lives as long as that one");
    _Block_release((void*)outer);

    // what a block holds goes when the last one who keeps the block lets go of it: the destructor of some data says so
    volatile int freed = 0;
    volatile int* const gone = &freed;
    char* const bytes = malloc(64);
    memset(bytes, 5, 64);
    void* const data = dispatch_data_create(bytes, 64, NULL, ^{ __sync_add_and_fetch(gone, 1), free(bytes); });
    __block size_t seen = 0;
    dispatch_data_apply(data, ^_Bool(void* region, size_t offset, const void* p, size_t size) {
        seen = offset + size + ((const char*)p)[63];
        return 1;
    });
    check(seen == 69 && freed == 0, "dispatch_data_apply shows the block the program's bytes");
    dispatch_release(data);
    check(comes_to(gone, 1), "the destructor runs once the data goes");

    count = 0;
    void* const object = dispatch_block_create(0, ^{ __sync_add_and_fetch(at, 3); });
    dispatch_async(serial, object);
    check(dispatch_block_wait(object, FOREVER) == 0 && count == 3, "a block made by dispatch_block_create can be waited for");

    // many blocks with a large piece each: 200 000 of 4 KB would be 800 MB
    typedef struct { char c[4096]; } Large;
    static Large large;
    count = 0;
    void* const first = malloc(4200);
    free(first);
    for (int i = 0; i < 200; i++) {
        for (int k = 0; k < 20; k++) {
            large.c[4095] = (char)(k & 1);
            const Large mine = large;
            __block int own = k;
            dispatch_async(serial, ^{ own++, *at += mine.c[4095] + (own > 0); });
        }
        dispatch_sync(serial, ^{ });
    }
    check(count == 200 * 30, "4000 blocks with 4 KB each have run");
    char* const after = malloc(4200);
    const unsigned far = after > (char*)first ? after - (char*)first : (char*)first - after;
    check(far < (2u << 20), "and their memory is used again");
    return done();
}
