// CoreFoundation's trees, and a document of XML as one of them: DiRT 3 keeps its lists that way (2027-01-01).
#if defined(__i386__)
#include "../programs32/mac32.h"
#define finish done
int strncmp(const char*, const char*, size_t);
#else
#include "bench.h"
#endif
typedef const void* CFTypeRef;
CFTypeRef CFStringCreateWithCString(CFTypeRef, const char*, uint32_t);
unsigned char CFStringGetCString(CFTypeRef, char*, long, uint32_t);
CFTypeRef CFDataCreate(CFTypeRef, const unsigned char*, long);
long CFDataGetLength(CFTypeRef);
const unsigned char* CFDataGetBytePtr(CFTypeRef);
void* CFDictionaryCreateMutable(CFTypeRef, long, const void*, const void*);
void CFDictionarySetValue(void*, CFTypeRef, CFTypeRef);
unsigned char CFDictionaryGetValueIfPresent(CFTypeRef, CFTypeRef, CFTypeRef*);
long CFDictionaryGetCount(CFTypeRef);
void* CFArrayCreateMutable(CFTypeRef, long, const void*);
void CFArrayAppendValue(void*, CFTypeRef);
CFTypeRef CFArrayGetValueAtIndex(CFTypeRef, long);
long CFArrayGetCount(CFTypeRef);
CFTypeRef CFRetain(CFTypeRef);
void CFRelease(CFTypeRef);
long CFGetRetainCount(CFTypeRef);
unsigned long CFGetTypeID(CFTypeRef);
unsigned long CFTreeGetTypeID(void);
extern const int kCFTypeDictionaryKeyCallBacks, kCFTypeDictionaryValueCallBacks, kCFTypeArrayCallBacks;
long CFTreeGetChildCount(CFTypeRef);
CFTypeRef CFTreeGetChildAtIndex(CFTypeRef, long);
CFTypeRef CFTreeGetParent(CFTypeRef);
CFTypeRef CFTreeGetFirstChild(CFTypeRef);
CFTypeRef CFTreeGetNextSibling(CFTypeRef);
CFTypeRef CFTreeFindRoot(CFTypeRef);
void CFTreeAppendChild(CFTypeRef, CFTypeRef);
void CFTreePrependChild(CFTypeRef, CFTypeRef);
void CFTreeRemove(CFTypeRef);
void CFTreeApplyFunctionToChildren(CFTypeRef, void (*)(const void*, void*), void*);
typedef struct {
    CFTypeRef attributes, order;
    unsigned char is_empty;
    char reserved[3];
} Element;
typedef struct {
    CFTypeRef source;
    uint32_t encoding;
} Document;
CFTypeRef CFXMLNodeCreate(CFTypeRef, long, CFTypeRef, const void*, long);
long CFXMLNodeGetTypeCode(CFTypeRef);
CFTypeRef CFXMLNodeGetString(CFTypeRef);
const void* CFXMLNodeGetInfoPtr(CFTypeRef);
CFTypeRef CFXMLTreeCreateWithNode(CFTypeRef, CFTypeRef);
CFTypeRef CFXMLTreeGetNode(CFTypeRef);
CFTypeRef CFXMLTreeCreateFromData(CFTypeRef, CFTypeRef, CFTypeRef, unsigned long, long);
CFTypeRef CFXMLTreeCreateXMLData(CFTypeRef, CFTypeRef);
CFTypeRef CFXMLCreateStringByUnescapingEntities(CFTypeRef, CFTypeRef, CFTypeRef);

static CFTypeRef text(const char* s) { return CFStringCreateWithCString(NULL, s, 0x08000100); }
static int is(CFTypeRef string, const char* s)
{
    char now[200] = "";
    return string && CFStringGetCString(string, now, sizeof now, 0x08000100) && !strcmp(now, s);
}
static CFTypeRef read(const char* s, unsigned long how)
{
    const CFTypeRef data = CFDataCreate(NULL, (const unsigned char*)s, (long)strlen(s)), tree = CFXMLTreeCreateFromData(NULL, data, NULL, how, 1);
    CFRelease(data);
    return tree;
}
static int written_is(CFTypeRef tree, const char* s)
{
    const CFTypeRef data = CFXMLTreeCreateXMLData(NULL, tree);
    const int same = data && CFDataGetLength(data) == (long)strlen(s) && !strncmp((const char*)CFDataGetBytePtr(data), s, strlen(s));
    if (data && !same) printf("     %.*s\n", (int)CFDataGetLength(data), (const char*)CFDataGetBytePtr(data));
    if (data) CFRelease(data);
    return same;
}
static int node_is(CFTypeRef tree, long type, const char* s) { return tree && CFXMLNodeGetTypeCode(CFXMLTreeGetNode(tree)) == type && is(CFXMLNodeGetString(CFXMLTreeGetNode(tree)), s); }
static int attribute_is(CFTypeRef tree, const char* name, const char* value)
{
    const Element* const e = CFXMLNodeGetInfoPtr(CFXMLTreeGetNode(tree));
    const CFTypeRef key = text(name);
    CFTypeRef v = NULL;
    const int there = e && e->attributes && CFDictionaryGetValueIfPresent(e->attributes, key, &v);
    CFRelease(key);
    return value ? there && is(v, value) : !there;
}
static void counts(const void* child, void* context) { *(int*)context = *(int*)context * 10 + (int)CFXMLNodeGetTypeCode(CFXMLTreeGetNode(child)); }

int main(void)
{
    static const char kPads[] = "<pads kind=\"two\" n=\"1 &amp; 2\"><pad id=\"1\"/><name>Left &lt;x&gt;</name><![CDATA[a<b]]></pads>";
    char whole[300];
    snprintf(whole, sizeof whole, "<?xml version=\"1.0\"?>\n<!-- a list -->\n%s\n", kPads);
    const CFTypeRef tree = read(whole, 8);
    check(tree && CFGetTypeID(tree) == CFTreeGetTypeID() && node_is(tree, 1, "") && CFTreeGetChildCount(tree) == 3, "a document of three parts");
    if (!tree) return finish();
    const Document* const d = CFXMLNodeGetInfoPtr(CFXMLTreeGetNode(tree));
    check(d && !d->source && d->encoding == 0x08000100, "in UTF-8, from nowhere");
    check(node_is(CFTreeGetChildAtIndex(tree, 0), 4, "xml") && node_is(CFTreeGetChildAtIndex(tree, 1), 5, " a list ") && !CFTreeGetChildAtIndex(tree, 3), "its heading and a remark");
    const CFTypeRef pads = CFTreeGetChildAtIndex(tree, 2);
    const Element* const e = CFXMLNodeGetInfoPtr(CFXMLTreeGetNode(pads));
    check(node_is(pads, 2, "pads") && attribute_is(pads, "kind", "two") && attribute_is(pads, "n", "1 & 2") && attribute_is(pads, "id", NULL), "an element with its attributes");
    check(e && !e->is_empty && CFDictionaryGetCount(e->attributes) == 2 && CFArrayGetCount(e->order) == 2 && is(CFArrayGetValueAtIndex(e->order, 0), "kind"), "in their order");
    const CFTypeRef pad = CFTreeGetFirstChild(pads), name = CFTreeGetNextSibling(pad);
    check(node_is(pad, 2, "pad") && ((const Element*)CFXMLNodeGetInfoPtr(CFXMLTreeGetNode(pad)))->is_empty && node_is(name, 2, "name") && node_is(CFTreeGetFirstChild(name), 6, "Left <x>") &&
          node_is(CFTreeGetNextSibling(name), 7, "a<b"), "what is in it");
    check(CFTreeGetParent(pad) == pads && CFTreeFindRoot(pad) == tree && !CFTreeGetParent(tree), "and whose it is");
    int seen = 0;
    CFTreeApplyFunctionToChildren(tree, counts, &seen);
    check(seen == 452, "a function for each part");
    check(written_is(pads, kPads), "written as it was read");

    // a list of the program's own
    void* const attributes = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    void* const order = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    const CFTypeRef id = text("id"), two = text("2"), tag = text("pad"), words = text("x &amp; y");
    CFDictionarySetValue(attributes, id, two);
    CFArrayAppendValue(order, id);
    const Element mine = {attributes, order, 0, {0, 0, 0}};
    const CFTypeRef node = CFXMLNodeCreate(NULL, 2, tag, &mine, 1), other = CFXMLTreeCreateWithNode(NULL, node), line = CFXMLNodeCreate(NULL, 6, words, NULL, 1),
                    inner = CFXMLTreeCreateWithNode(NULL, line);
    CFRelease(attributes), CFRelease(order), CFRelease(id), CFRelease(two), CFRelease(tag), CFRelease(words);
    CFTreeAppendChild(other, inner);
    check(!CFXMLNodeGetInfoPtr(line) && attribute_is(other, "id", "2") && written_is(other, "<pad id=\"2\">x &amp; y</pad>"), "one made by hand");
    CFTreeRemove(pad);
    CFTreePrependChild(pads, other);
    check(CFTreeGetChildCount(pads) == 3 && CFTreeGetFirstChild(pads) == other && CFTreeGetParent(other) == pads, "put in the place of another");
    CFRelease(node), CFRelease(line), CFRelease(other), CFRelease(inner);
    check(written_is(pads, "<pads kind=\"two\" n=\"1 &amp; 2\"><pad id=\"2\">x &amp; y</pad><name>Left &lt;x&gt;</name><![CDATA[a<b]]></pads>"), "and written");
    CFRelease(tree);

    const CFTypeRef plain = read("<a> <b/>\n</a>", 0), bare = read("<?xml version=\"1.0\"?><!-- x --><a> <b/></a>", 2 | 8);
    check(plain && CFTreeGetChildCount(CFTreeGetFirstChild(plain)) == 3 && node_is(CFTreeGetFirstChild(CFTreeGetFirstChild(plain)), 12, " "), "spaces are kept when nobody says otherwise");
    check(bare && CFTreeGetChildCount(bare) == 1 && CFTreeGetChildCount(CFTreeGetFirstChild(bare)) == 1, "and left out, with the remarks, when asked");
    check(!read("<a><b></a>", 0) && !read("no list", 0), "what is none gives none");
    const CFTypeRef hidden = text("&lt;&#65;&#x416;&gt; &none;"), shown = CFXMLCreateStringByUnescapingEntities(NULL, hidden, NULL);
    check(is(shown, "<A\xD0\x96> &none;"), "characters by their names");
    return finish();
}