// locale_charset() (libiconv): what Mono's g_get_charset() reads and passes to strcmp. It must answer "UTF-8"
// (the code set nl_langinfo(CODESET) gives too), never nullptr.
#include <cstdio>
#include <cstring>

extern "C" const char* darwin_locale_charset();

int main() {
    const char* cs = darwin_locale_charset();
    if (!cs || std::strcmp(cs, "UTF-8") != 0) {
        std::printf("FAIL locale_charset() = %s\n", cs ? cs : "(null)");
        return 1;
    }
    std::printf("PASS locale_charset() = UTF-8\n");
    return 0;
}
