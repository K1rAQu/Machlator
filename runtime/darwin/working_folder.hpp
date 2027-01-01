// The working folder's path, also in a moment in which the kernel does not give it.
//
// Shared storage (FUSE) makes no difference between "Data" and "data". When a folder is looked up in another letter case than
// before, the kernel throws away the name it knew the folder by and puts the new one in its place, and in between the folder
// counts as deleted: getcwd() fails with ENOENT although nothing happened to it (7 of 500 calls on a phone while two other
// programs looked). macOS has no such moment. Hearts of Iron III asked in one, could not open its font and drew with a null one
// (2027-01-01). /proc/self/cwd has the name even then, with " (deleted)" behind it, and whether that is still the folder the
// process is in can be asked.
#pragma once

#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <string_view>

namespace machlator::darwin {

namespace working_folder_impl {

// What /proc/self/cwd says, without the word for a folder that counts as deleted.
inline std::string_view name_of(std::string_view link) {
    constexpr std::string_view kDeleted = " (deleted)";
    if (link.ends_with(kDeleted)) link.remove_suffix(kDeleted.size());
    return link;
}
// A folder that is really gone has no links any more, or something else stands in its place.
inline bool is_here(const char* path) {
    struct stat here {}, there {};
    return ::stat(".", &here) == 0 && ::stat(path, &there) == 0 && S_ISDIR(there.st_mode) && here.st_nlink != 0 &&
           here.st_dev == there.st_dev && here.st_ino == there.st_ino;
}

// `ask` is getcwd(); a test has one that fails.
inline char* ask(char* out, size_t size, char* (*ask)(char*, size_t)) {
    for (int attempt = 0;; ++attempt) {
        if (char* const answer = ask(out, size)) return answer;
        if (errno != ENOENT || attempt == 3) return nullptr;
        char path[PATH_MAX + 16];
        const ssize_t n = ::readlink("/proc/self/cwd", path, sizeof(path) - 1);
        if (n <= 0) continue;
        const size_t length = name_of({path, static_cast<size_t>(n)}).size();
        path[length] = '\0';
        if (!is_here(path)) continue;
        if (!out) {
            if (size == 0) size = length + 1;
            if (length < size) out = static_cast<char*>(std::malloc(size));
        }
        if (!out || length >= size) {
            errno = length >= size ? ERANGE : ENOMEM;
            return nullptr;
        }
        std::memcpy(out, path, length + 1);
        return out;
    }
}

}  // namespace working_folder_impl

// getcwd().
inline char* working_folder(char* out, size_t size) { return working_folder_impl::ask(out, size, &::getcwd); }

}  // namespace machlator::darwin
