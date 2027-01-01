// Apple's uniform types: what a file is ("public.png", "com.apple.application-bundle"), which type is a kind of which,
// and which one belongs to a file's name or a MIME type. The class UTType, the functions UTType... of CoreServices, their
// constants and a file URL's content type all answer from this one table. No Android and no Objective-C in here.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace machlator::frameworks::types {

struct Type {
    const char* id;
    const char* symbol;   // the constant is UTType<symbol>, nullptr: it has none
    const char* old_symbol;  // the constant of CoreServices is kUTType<old_symbol>
    const char* extension;
    const char* mime;
    const char* parents;  // the types it is a kind of, one blank between them
};

inline constexpr Type kTypes[] = {
    {"public.item", "Item", "Item", "", "", ""},
    {"public.content", "Content", "Content", "", "", ""},
    {"public.composite-content", "CompositeContent", "CompositeContent", "", "", "public.content"},
    {"public.data", "Data", "Data", "", "application/octet-stream", "public.item"},
    {"public.directory", "Directory", "Directory", "", "", "public.item"},
    {"public.folder", "Folder", "Folder", "", "", "public.directory"},
    {"public.volume", "Volume", "Volume", "", "", "public.folder"},
    {"public.symlink", "SymbolicLink", "SymLink", "", "", "public.item"},
    {"com.apple.package", "Package", "Package", "", "", "public.directory"},
    {"com.apple.bundle", "Bundle", "Bundle", "bundle", "", "public.directory"},
    {"com.apple.plugin", "PluginBundle", "PluginBundle", "plugin", "", "com.apple.bundle com.apple.package"},
    {"com.apple.framework", "Framework", "Framework", "framework", "", "com.apple.bundle"},
    {"public.executable", "Executable", "Executable", "", "", "public.item"},
    {"com.apple.application", "Application", "Application", "", "", "public.executable"},
    {"com.apple.application-bundle", "ApplicationBundle", "ApplicationBundle", "app", "",
     "com.apple.application com.apple.bundle com.apple.package"},
    {"public.unix-executable", "UnixExecutable", "UnixExecutable", "", "", "public.data public.executable"},
    {"public.text", "Text", "Text", "", "", "public.data public.content"},
    {"public.plain-text", "PlainText", "PlainText", "txt", "text/plain", "public.text"},
    {"public.utf8-plain-text", "UTF8PlainText", "UTF8PlainText", "", "text/plain;charset=utf-8", "public.plain-text"},
    {"public.utf16-plain-text", "UTF16PlainText", "UTF16PlainText", "", "text/plain;charset=utf-16", "public.plain-text"},
    {"public.rtf", "RTF", "RTF", "rtf", "text/rtf", "public.text"},
    {"public.html", "HTML", "HTML", "html", "text/html", "public.text"},
    {"public.xml", "XML", "XML", "xml", "application/xml", "public.text"},
    {"public.json", "JSON", "JSON", "json", "application/json", "public.text"},
    {"public.source-code", "SourceCode", "SourceCode", "", "", "public.plain-text"},
    {"public.script", "Script", "Script", "", "", "public.source-code"},
    {"public.shell-script", "ShellScript", "ShellScript", "sh", "", "public.script"},
    {"public.comma-separated-values-text", "CommaSeparatedText", "CommaSeparatedText", "csv", "text/csv", "public.text"},
    {"com.apple.property-list", "PropertyList", "PropertyList", "plist", "", "public.data"},
    {"public.url", "URL", "URL", "", "", "public.data"},
    {"public.file-url", "FileURL", "FileURL", "", "", "public.url"},
    {"public.image", "Image", "Image", "", "", "public.data public.content"},
    {"public.png", "PNG", "PNG", "png", "image/png", "public.image"},
    {"public.jpeg", "JPEG", "JPEG", "jpeg", "image/jpeg", "public.image"},
    {"public.tiff", "TIFF", "TIFF", "tiff", "image/tiff", "public.image"},
    {"com.compuserve.gif", "GIF", "GIF", "gif", "image/gif", "public.image"},
    {"com.microsoft.bmp", "BMP", "BMP", "bmp", "image/bmp", "public.image"},
    {"com.microsoft.ico", "ICO", "ICO", "ico", "image/vnd.microsoft.icon", "public.image"},
    {"com.apple.icns", "ICNS", "AppleICNS", "icns", "", "public.image"},
    {"public.heic", "HEIC", nullptr, "heic", "image/heic", "public.image"},
    {"org.webmproject.webp", "WebP", nullptr, "webp", "image/webp", "public.image"},
    {"com.adobe.pdf", "PDF", "PDF", "pdf", "application/pdf", "public.data public.composite-content"},
    {"public.audiovisual-content", "AudiovisualContent", "AudiovisualContent", "", "", "public.data public.content"},
    {"public.movie", "Movie", "Movie", "", "", "public.audiovisual-content"},
    {"public.video", "Video", "Video", "", "", "public.movie"},
    {"public.audio", "Audio", "Audio", "", "", "public.audiovisual-content"},
    {"com.apple.quicktime-movie", "QuickTimeMovie", "QuickTimeMovie", "mov", "video/quicktime", "public.movie"},
    {"public.mpeg-4", "MPEG4Movie", "MPEG4", "mp4", "video/mp4", "public.movie"},
    {"public.avi", "AVI", "AVIMovie", "avi", "video/avi", "public.movie"},
    {"public.mp3", "MP3", "MP3", "mp3", "audio/mpeg", "public.audio"},
    {"public.mpeg-4-audio", "MPEG4Audio", "MPEG4Audio", "m4a", "audio/mp4", "public.audio"},
    {"com.microsoft.waveform-audio", "WAV", "WaveformAudio", "wav", "audio/vnd.wave", "public.audio"},
    {"public.aiff-audio", "AIFF", "AudioInterchangeFileFormat", "aiff", "audio/aiff", "public.audio"},
    {"public.archive", "Archive", "Archive", "", "", "public.data"},
    {"public.zip-archive", "ZIP", "ZipArchive", "zip", "application/zip", "public.archive"},
    {"org.gnu.gnu-zip-archive", "GZIP", "GNUZipArchive", "gz", "application/x-gzip", "public.archive"},
    {"public.disk-image", "DiskImage", "DiskImage", "", "", "public.archive"},
};
inline constexpr size_t kTypeCount = sizeof(kTypes) / sizeof(kTypes[0]);

inline bool same_letters(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    const auto low = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
    for (size_t i = 0; i < a.size(); ++i) {
        if (low(a[i]) != low(b[i])) return false;
    }
    return true;
}

inline const Type* by_id(std::string_view id) {
    for (const Type& t : kTypes) {
        if (same_letters(id, t.id)) return &t;
    }
    return nullptr;
}

inline const Type* by_extension(std::string_view ext) {
    if (same_letters(ext, "jpg")) ext = "jpeg";
    if (same_letters(ext, "tif")) ext = "tiff";
    if (same_letters(ext, "htm")) ext = "html";
    if (same_letters(ext, "aif")) ext = "aiff";
    for (const Type& t : kTypes) {
        if (*t.extension && same_letters(ext, t.extension)) return &t;
    }
    return nullptr;
}

inline const Type* by_mime(std::string_view mime) {
    for (const Type& t : kTypes) {
        if (*t.mime && same_letters(mime, t.mime)) return &t;
    }
    return nullptr;
}

// A type nobody declared is some data, as Apple makes one up for it ("dyn.").
inline bool conforms(std::string_view id, std::string_view to) {
    if (same_letters(id, to)) return true;
    const Type* const t = by_id(id);
    std::string_view parents = t ? t->parents : "public.data";
    while (!parents.empty()) {
        const size_t end = parents.find(' ');
        if (conforms(parents.substr(0, end), to)) return true;
        parents = end == std::string_view::npos ? std::string_view() : parents.substr(end + 1);
    }
    return false;
}

// The type of the file at `path`, an existing one.
inline std::string of_file(std::string_view path, bool directory, bool executable) {
    while (path.size() > 1 && path.back() == '/') path.remove_suffix(1);
    const std::string_view name = path.substr(path.find_last_of('/') + 1);  // npos + 1 = 0: all of it
    const size_t dot = name.find_last_of('.');
    const std::string_view ext = dot == std::string_view::npos || dot == 0 ? std::string_view() : name.substr(dot + 1);
    const Type* const t = by_extension(ext);
    if (directory) return t && conforms(t->id, "public.directory") ? t->id : "public.folder";
    if (t && !conforms(t->id, "public.directory")) return t->id;
    if (!ext.empty()) return "dyn." + std::string(ext);
    return executable ? "public.unix-executable" : "public.data";
}

}  // namespace machlator::frameworks::types
