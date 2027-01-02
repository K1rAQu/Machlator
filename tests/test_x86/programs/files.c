// Carbon's File Manager: files by reference, forks by number, folders by iterator. The Pre-Sequel opens all its files so.
#if defined(__i386__)
#include "../programs32/mac32.h"
#define finish done
typedef unsigned char uint8_t;
typedef int int32_t;
typedef long long int64_t;
int memcmp(const void*, const void*, size_t);
typedef short Number;  // of a fork
#else
#include "bench.h"
typedef int Number;
#endif
typedef unsigned short UniChar;
typedef struct { uint8_t hidden[80]; } FSRef;
typedef struct { unsigned short length; UniChar unicode[255]; } Name;
#pragma pack(push, 2)
typedef struct { unsigned short highSeconds; uint32_t lowSeconds; unsigned short fraction; } UTCDateTime;
typedef struct {
    unsigned short nodeFlags;
    short volume;
    uint32_t parentDirID, nodeID;
    uint8_t sharingFlags, userPrivileges, reserved1, reserved2;
    UTCDateTime createDate, contentModDate, attributeModDate, accessDate, backupDate;
    uint32_t user, group;
    uint8_t reserved3, access;
    unsigned short mode;
    void* security;
    uint8_t finderInfo[16], extFinderInfo[16];
    uint64_t dataLogicalSize, dataPhysicalSize, rsrcLogicalSize, rsrcPhysicalSize;
    uint32_t valence, textEncodingHint;
} FSCatalogInfo;
#pragma pack(pop)
_Static_assert(sizeof(FSCatalogInfo) == (sizeof(void*) == 4 ? 144 : 148), "FSCatalogInfo");

int FSPathMakeRef(const char*, FSRef*, uint8_t*);
int FSRefMakePath(const FSRef*, char*, uint32_t);
short FSMakeFSRefUnicode(const FSRef*, size_t, const UniChar*, uint32_t, FSRef*);
short FSCompareFSRefs(const FSRef*, const FSRef*);
short FSGetCatalogInfo(const FSRef*, uint32_t, FSCatalogInfo*, Name*, void*, FSRef*);
short FSSetCatalogInfo(const FSRef*, uint32_t, const FSCatalogInfo*);
short FSOpenIterator(const FSRef*, uint32_t, void**);
short FSCloseIterator(void*);
short FSGetCatalogInfoBulk(void*, size_t, size_t*, uint8_t*, uint32_t, FSCatalogInfo*, FSRef*, void*, Name*);
short FSCreateFileUnicode(const FSRef*, size_t, const UniChar*, uint32_t, const FSCatalogInfo*, FSRef*, void*);
short FSCreateDirectoryUnicode(const FSRef*, size_t, const UniChar*, uint32_t, const FSCatalogInfo*, FSRef*, void*, uint32_t*);
short FSDeleteObject(const FSRef*);
short FSRenameUnicode(const FSRef*, size_t, const UniChar*, uint32_t, FSRef*);
int FSCopyObjectSync(const FSRef*, const FSRef*, const void* name, FSRef*, uint32_t);
short FSGetDataForkName(Name*);
short FSOpenFork(const FSRef*, size_t, const UniChar*, signed char, Number*);
short FSCloseFork(Number);
short FSReadFork(Number, unsigned short, int64_t, size_t, void*, size_t*);
short FSWriteFork(Number, unsigned short, int64_t, size_t, const void*, size_t*);
short FSFlushFork(Number);
short FSGetForkSize(Number, int64_t*);
short FSSetForkSize(Number, unsigned short, int64_t);
short FSGetForkPosition(Number, int64_t*);
short FSSetForkPosition(Number, unsigned short, int64_t);
short FSFindFolder(short, uint32_t, uint8_t, FSRef*);
short Gestalt(uint32_t, int32_t*);
int GetNextProcess(uint32_t*);
char* strstr(const char*, const char*);
int getpid(void);
char* getcwd(char*, size_t);

static size_t wide(const char* s, UniChar* to)
{
    size_t n = 0;
    for (; s[n]; n++) to[n] = (uint8_t)s[n];
    return n;
}
static int named(const Name* n, const char* s)
{
    if (n->length != strlen(s)) return 0;
    for (unsigned i = 0; i < n->length; i++) {
        if (n->unicode[i] != (uint8_t)s[i]) return 0;
    }
    return 1;
}
static FSCatalogInfo g_infos[8];
static Name g_names[8];

int main(void)
{
    char here[1024], folder[1100], text[1200], name[64];
    UniChar w[64];
    FSRef top, dir, file, other, again;
    uint8_t is_folder = 9;
    check(getcwd(here, sizeof here) && FSPathMakeRef(here, &top, &is_folder) == 0 && is_folder == 1, "a folder by its path");
    snprintf(text, sizeof text, "%s/no such file", here);
    check(FSPathMakeRef(text, &file, NULL) == -43, "a file that is not there");
    snprintf(text, sizeof text, "%s/no such folder/file", here);
    check(FSPathMakeRef(text, &file, NULL) == -120, "a folder that is not there");

    snprintf(name, sizeof name, "files_%d_%d", (int)sizeof(void*), getpid());
    snprintf(folder, sizeof folder, "%s/%s", here, name);
    uint32_t id = 0;
    check(FSCreateDirectoryUnicode(&top, wide(name, w), w, 0, NULL, &dir, NULL, &id) == 0 && id != 0, "a folder is made");
    check(FSRefMakePath(&dir, text, sizeof text) == 0 && !strcmp(text, folder) && FSRefMakePath(&dir, text, 5) == -2110, "its path");
    check(FSCreateFileUnicode(&dir, wide("One.ini", w), w, 0, NULL, &file, NULL) == 0, "a file is made");
    check(FSCreateFileUnicode(&dir, wide("One.ini", w), w, 0, NULL, &file, NULL) == -48, "but not twice");

    Name fork;
    fork.length = 7;
    Number a[2] = {0x5555, 0x5555};
    check(FSGetDataForkName(&fork) == 0 && fork.length == 0, "the name of the data fork");
    check(FSOpenFork(&file, fork.length, fork.unicode, 3, a) == 0 && a[0] > 0 && a[1] == 0x5555, "it is opened");
    size_t cells[2] = {77, 77};
    check(FSWriteFork(a[0], 0, 0, 10, "0123456789", cells) == 0 && cells[0] == 10 && cells[1] == 77, "written");
    check(FSWriteFork(a[0], 0, 0, 6, "abcdef", NULL) == 0, "and written on from there");
    int64_t at = 0;
    check(FSGetForkPosition(a[0], &at) == 0 && at == 16 && FSGetForkSize(a[0], &at) == 0 && at == 16, "position and size");
    char got[32];
    memset(got, 0, sizeof got);
    check(FSReadFork(a[0], 1, 4, 8, got, cells) == 0 && cells[0] == 8 && !memcmp(got, "456789ab", 8), "read from the start");
    check(FSReadFork(a[0], 0, 0, 2, got, NULL) == 0 && !memcmp(got, "cd", 2), "and on");
    check(FSReadFork(a[0], 0x20 | 2, -3, 8, got, cells) == -39 && cells[0] == 3 && !memcmp(got, "def", 3), "from the end, past it");
    check(FSReadFork(a[0], 3, -5, 1, got, cells) == 0 && got[0] == 'b', "from the mark");
    check(FSSetForkPosition(a[0], 1, -1) == -40 && FSSetForkPosition(a[0], 1, 20) == -39 && FSSetForkPosition(a[0], 1, 3) == 0 &&
              FSReadFork(a[0], 0, 0, 1, got, NULL) == 0 && got[0] == '3', "the mark is set");
    check(FSSetForkSize(a[0], 1, 12) == 0 && FSGetForkSize(a[0], &at) == 0 && at == 12 && FSFlushFork(a[0]) == 0, "a shorter file");
    check(FSCloseFork(a[0]) == 0 && FSCloseFork(a[0]) == -51 && FSReadFork(a[0], 0, 0, 1, got, NULL) == -51, "it is closed once");
    check(FSOpenFork(&dir, 0, NULL, 1, a) == -1302 && FSOpenFork(&file, wide("RESOURCE_FORK", w), w, 1, a) == -1409, "what has no such fork");
    check(FSOpenFork(&file, 0, NULL, 1, a) == 0 && FSWriteFork(a[0], 0, 0, 1, "x", NULL) != 0 && FSCloseFork(a[0]) == 0, "only to read");

    FSCatalogInfo* info = g_infos;
    Name leaf;
    check(FSGetCatalogInfo(&file, 0x4be2, info, &leaf, NULL, &other) == 0 && named(&leaf, "One.ini") && FSCompareFSRefs(&other, &dir) == 0,
          "a file's name and folder");
    check(info->dataLogicalSize == 12 && info->dataPhysicalSize == 4096 && (info->nodeFlags & 0x10) == 0, "its size");
    const uint64_t changed = (uint64_t)info->contentModDate.highSeconds << 32 | info->contentModDate.lowSeconds;
    check(changed > 3850000000ull && changed < 6000000000ull, "when it was changed");
    info->contentModDate.lowSeconds -= 86400;
    check(FSSetCatalogInfo(&file, 0x40, info) == 0 && FSGetCatalogInfo(&file, 0x40, info, NULL, NULL, NULL) == 0 &&
              info->contentModDate.lowSeconds == (uint32_t)(changed - 86400), "another date");

    check(FSRenameUnicode(&file, wide("two.INI", w), w, 0, &again) == 0 && FSCompareFSRefs(&file, &again) == 0, "another name");
    check(FSMakeFSRefUnicode(&dir, wide("One.ini", w), w, 0, &other) == -43 && FSMakeFSRefUnicode(&dir, wide("two.INI", w), w, 0, &other) == 0,
          "found by the new one only");
    check(FSCreateDirectoryUnicode(&dir, wide("Folder", w), w, 0, NULL, &other, NULL, NULL) == 0 &&
              FSCopyObjectSync(&file, &other, NULL, &again, 0) == 0 && FSCopyObjectSync(&file, &other, NULL, &again, 0) == -48 &&
              FSCopyObjectSync(&file, &other, NULL, &again, 1) == 0, "a copy");
    check(FSCreateFileUnicode(&dir, wide("a/b.c", w), w, 0, NULL, NULL, NULL) == 0, "a name with a slash");
    check(FSCreateFileUnicode(&dir, wide("..:x", w), w, 0, NULL, NULL, NULL) == -37 &&
              FSCreateFileUnicode(&dir, wide("..", w), w, 0, NULL, NULL, NULL) == -37, "names that are none");

    void* cell[2] = {NULL, (void*)0x77};
    uint8_t container = 5;
    size_t n = 0, total = 0;
    check(FSOpenIterator(&file, 0, cell) == -1407 && FSOpenIterator(&dir, 0, cell) == 0 && cell[0] && cell[1] == (void*)0x77, "a folder's iterator");
    short why = FSGetCatalogInfoBulk(cell[0], 2, &n, &container, 0x4002, g_infos, NULL, NULL, g_names);
    check((why == 0 || why == -1417) && n == 2 && container == 0 && named(&g_names[0], "a/b.c") && named(&g_names[1], "Folder"), "two names");
    check(g_infos[0].nodeFlags == 0 && g_infos[1].nodeFlags == 0x10, "what they are");
    FSRef refs[4];
    why = FSGetCatalogInfoBulk(cell[0], 4, &n, NULL, 0x4002, g_infos, refs, NULL, g_names);
    check((why == 0 || why == -1417) && n == 1 && named(&g_names[0], "two.INI") && g_infos[0].dataLogicalSize == 12 &&
              FSCompareFSRefs(&refs[0], &file) == 0, "the last one");
    if (why == 0) why = FSGetCatalogInfoBulk(cell[0], 4, &n, NULL, 0, NULL, NULL, NULL, g_names);
    check(why == -1417 && FSCloseIterator(cell[0]) == 0, "and no more");
    check(FSOpenIterator(&dir, 1, cell) == 0, "everything below it");
    while ((why = FSGetCatalogInfoBulk(cell[0], 1, &n, NULL, 0, NULL, NULL, NULL, NULL)) == 0) total += n;
    check(why == -1417 && total == 4 && FSCloseIterator(cell[0]) == 0, "four of them");
    check(FSGetCatalogInfo(&dir, 0x2002, info, NULL, NULL, NULL) == 0 && info->valence == 3 && info->nodeFlags == 0x10, "a folder's count");

    check(FSDeleteObject(&dir) == -47, "a full folder stays");
    check(FSDeleteObject(&again) == 0 && FSDeleteObject(&other) == 0 && FSDeleteObject(&file) == 0 && FSDeleteObject(&file) == -43, "taken away");
    check(FSMakeFSRefUnicode(&dir, wide("a/b.c", w), w, 0, &other) == 0 && FSDeleteObject(&other) == 0 && FSDeleteObject(&dir) == 0, "all of it");

    check(FSFindFolder(-32767, 'fram', 1, &other) == 0 && FSRefMakePath(&other, text, sizeof text) == 0 &&
              !strcmp(text, "/System/Library/Frameworks"), "the frameworks' folder");
    check(FSFindFolder(-32763, 'pref', 1, &other) == 0 && FSRefMakePath(&other, text, sizeof text) == 0 && strlen(text) > 20 &&
              FSFindFolder(-32763, '????', 1, &other) == -43, "the settings' folder");
    int32_t megabytes = 0;
    check(Gestalt('ramm', &megabytes) == 0 && megabytes > 256, "how much memory there is");
    check(FSFindFolder(-32763, 'down', 1, &other) == 0 && FSRefMakePath(&other, text, sizeof text) == 0 && strstr(text, "/Downloads"),
          "the downloads' folder");
    int32_t processors = 0, kind = 0, features = 0;
    check(Gestalt('cpus', &processors) == 0 && processors >= 1, "how many processors");
#if defined(__x86_64__) || defined(__i386__)
    check(Gestalt('cput', &kind) == 0 && kind == 'i5iv' && Gestalt('x86f', &features) == 0 && (features >> 26 & 1), "and which");
#else
    check(Gestalt('cput', &kind) == -5551 && Gestalt('x86f', &features) == -5551, "which is no Intel one");
#endif
    uint32_t one[2] = {0, 0};
    check(GetNextProcess(one) == 0 && one[1] == 2 && GetNextProcess(one) == -600, "the list of processes has an end");
    return finish();
}
