#include "host_plist.hpp"

#include <cctype>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <vector>

namespace machlator::linux_host {
namespace {

std::string xml_unescape(std::string s) {
    static const std::pair<const char*, const char*> kEntities[] = {
        {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}, {"&amp;", "&"}};
    for (const auto& [from, to] : kEntities) {
        for (size_t p = 0; (p = s.find(from, p)) != std::string::npos; p += std::strlen(to)) {
            s.replace(p, std::strlen(from), to);
        }
    }
    return s;
}

// Top-level <key>K</key><string>V</string> pairs of an XML plist.
std::map<std::string, std::string> xml_strings(const std::string& text) {
    std::map<std::string, std::string> out;
    size_t p = 0;
    while ((p = text.find("<key>", p)) != std::string::npos) {
        const size_t ke = text.find("</key>", p);
        if (ke == std::string::npos) break;
        const std::string key = xml_unescape(text.substr(p + 5, ke - p - 5));
        size_t v = ke + 6;
        while (v < text.size() && std::isspace(static_cast<unsigned char>(text[v]))) ++v;
        if (text.compare(v, 8, "<string>") == 0) {
            const size_t ve = text.find("</string>", v);
            if (ve == std::string::npos) break;
            out.emplace(key, xml_unescape(text.substr(v + 8, ve - v - 8)));
        }
        p = ke;
    }
    return out;
}

// Binary plist ("bplist00"): the string values of the top-level dictionary.
struct BinaryPlist {
    const std::vector<uint8_t>& d;
    unsigned offset_size = 0, ref_size = 0;
    uint64_t num_objects = 0, top = 0, table = 0;

    uint64_t be(size_t at, unsigned n) const {
        uint64_t v = 0;
        for (unsigned i = 0; i < n && at + i < d.size(); ++i) v = (v << 8) | d[at + i];
        return v;
    }
    size_t object_offset(uint64_t ref) const { return static_cast<size_t>(be(table + ref * offset_size, offset_size)); }

    // Length of an object whose marker's low nibble is `n` (0xF: an int object follows).
    bool length(size_t& at, uint64_t& len) const {
        const unsigned n = d[at] & 0x0F;
        ++at;
        if (n != 0x0F) {
            len = n;
            return true;
        }
        if (at >= d.size() || (d[at] & 0xF0) != 0x10) return false;
        const unsigned bytes = 1u << (d[at] & 0x0F);
        len = be(at + 1, bytes);
        at += 1 + bytes;
        return true;
    }

    bool string_at(uint64_t ref, std::string& out) const {
        size_t at = object_offset(ref);
        if (at >= d.size()) return false;
        const unsigned type = d[at] >> 4;
        uint64_t len = 0;
        if ((type != 0x5 && type != 0x6) || !length(at, len)) return false;
        if (type == 0x5) {
            if (at + len > d.size()) return false;
            out.assign(reinterpret_cast<const char*>(d.data() + at), len);
            return true;
        }
        out.clear();
        for (uint64_t i = 0; i < len && at + 2 * i + 1 < d.size(); ++i) {
            const uint32_t c = (d[at + 2 * i] << 8) | d[at + 2 * i + 1];
            if (c < 0x80) {
                out.push_back(static_cast<char>(c));
            } else if (c < 0x800) {
                out.push_back(static_cast<char>(0xC0 | (c >> 6)));
                out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
            } else {
                out.push_back(static_cast<char>(0xE0 | (c >> 12)));
                out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
            }
        }
        return true;
    }

    std::map<std::string, std::string> strings() const {
        std::map<std::string, std::string> out;
        if (d.size() < 40 || std::memcmp(d.data(), "bplist00", 8) != 0) return out;
        const size_t t = d.size() - 32;
        BinaryPlist& self = const_cast<BinaryPlist&>(*this);
        self.offset_size = d[t + 6];
        self.ref_size = d[t + 7];
        self.num_objects = be(t + 8, 8);
        self.top = be(t + 16, 8);
        self.table = be(t + 24, 8);
        if (!offset_size || !ref_size || top >= num_objects) return out;
        size_t at = object_offset(top);
        if (at >= d.size() || (d[at] >> 4) != 0xD) return out;
        uint64_t count = 0;
        if (!length(at, count)) return out;
        for (uint64_t i = 0; i < count; ++i) {
            const uint64_t kref = be(at + i * ref_size, ref_size);
            const uint64_t vref = be(at + (count + i) * ref_size, ref_size);
            std::string k, v;
            if (string_at(kref, k) && string_at(vref, v)) out.emplace(k, v);
        }
        return out;
    }
};

}  // namespace

BundleInfo read_bundle_info(const std::string& bundle_dir) {
    BundleInfo info;
    std::ifstream f(bundle_dir + "/Contents/Info.plist", std::ios::binary);
    if (!f) return info;
    const std::vector<uint8_t> data{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    std::map<std::string, std::string> kv;
    if (data.size() >= 8 && std::memcmp(data.data(), "bplist00", 8) == 0) {
        kv = BinaryPlist{data}.strings();
    } else {
        kv = xml_strings(std::string(data.begin(), data.end()));
    }
    auto get = [&](const char* k) {
        auto it = kv.find(k);
        return it == kv.end() ? std::string() : it->second;
    };
    info.executable = get("CFBundleExecutable");
    info.identifier = get("CFBundleIdentifier");
    info.name = get("CFBundleName");
    if (info.name.empty()) info.name = get("CFBundleDisplayName");
    return info;
}

}  // namespace machlator::linux_host
