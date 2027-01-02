// CFTree, and the XML of CoreFoundation made of it (CFXMLNode.h, CFXMLParser.h): a document is a tree whose nodes say what they
// are, an element's attributes being in a structure beside it. Included by core_foundation_more.inl, inside its namespaces.
// DiRT 3 (Feral's layer over the system) reads and writes its lists so; without it the game ended by itself at the start.
//
// The reading is done by darwin/xml_reader.cpp. Entities are always put in place: kCFXMLParserReplacePhysicalEntities is taken as
// given. Not here: CFXMLParser with the program's own callbacks, and the declarations inside a DOCTYPE.

constexpr uint64_t kTypeIdTree = 0x118, kTypeIdXmlNode = 0x119;
objc::ObjcClass *g_tree = nullptr, *g_xml_node = nullptr;

void let_go(void* object) {
    if (object) objc::release_object(static_cast<objc::ObjcObject*>(object));
}

// ---- CFTree
struct TreeContext {
    long version = 0;
    void* info = nullptr;
    const void* (*retain)(const void*) = nullptr;
    void (*release)(const void*) = nullptr;
    const void* (*describe)(const void*) = nullptr;
};
struct Tree : objc::ObjcObject {
    Tree* parent = nullptr;
    std::vector<Tree*> children;  // each has one reference
    TreeContext context;
    bool of_xml = false;          // the info is an XmlNode with a reference
    void forget_info() {
        if (of_xml) let_go(context.info);
        else if (context.release && context.info) x86::callable(context.release)(context.info);
        of_xml = false;
        context = {};
    }
    void set(const TreeContext& from) {
        TreeContext now = from;
        if (now.retain && now.info) now.info = const_cast<void*>(x86::callable(now.retain)(now.info));
        forget_info();
        context = now;
    }
    void clear() {
        for (Tree* c : std::exchange(children, {})) {
            c->parent = nullptr;
            let_go(c);
        }
    }
    ~Tree() {
        clear();
        forget_info();
    }
};
void insert_tree(Tree* into, size_t at, Tree* child) {
    if (!into || !child || child->parent || child == into) return;
    child->parent = into;
    into->children.insert(into->children.begin() + static_cast<std::ptrdiff_t>(std::min(at, into->children.size())), static_cast<Tree*>(cf_more::kept(child)));
}
Tree* tree_at(const Tree* t, long at) { return t && at >= 0 && at < static_cast<long>(t->children.size()) ? t->children[static_cast<size_t>(at)] : nullptr; }
Tree* next_tree(const Tree* t) {
    if (!t || !t->parent) return nullptr;
    const auto& all = t->parent->children;
    const auto it = std::find(all.begin(), all.end(), t);
    return it == all.end() || it + 1 == all.end() ? nullptr : *(it + 1);
}

void register_trees(auto& reg) {
    const char* const cf = "CoreFoundation";
    reg(cf, "_CFTreeGetTypeID", +[]() -> uint64_t { return kTypeIdTree; });
    reg(cf, "_CFTreeCreate", +[](void*, const TreeContext* context) -> void* {
        auto* const t = objc::make_object<Tree>(g_tree);
        if (context && x86::g_guest.load(std::memory_order_relaxed) == x86::Guest::kIntel32) {
            const auto* const words = reinterpret_cast<const uint32_t*>(context);  // {version, info, callbacks}, of four bytes each
            t->context.info = x86::address64(words[1]);
            if (words[2] || words[3]) UE4_ONCE("CFTreeCreate", "a 32-bit program's callbacks for a tree are not called");
        } else if (context) {
            t->set(*context);
        }
        return t;
    });
    reg(cf, "_CFTreeSetContext", +[](Tree* t, const TreeContext* context) {
        if (t && context && x86::g_guest.load(std::memory_order_relaxed) != x86::Guest::kIntel32) t->set(*context);
    });
    reg(cf, "_CFTreeGetContext", +[](Tree* t, TreeContext* context) {
        if (t && context && x86::g_guest.load(std::memory_order_relaxed) != x86::Guest::kIntel32) *context = t->context;
    });
    reg(cf, "_CFTreeGetParent", +[](Tree* t) -> void* { return t ? t->parent : nullptr; });
    reg(cf, "_CFTreeGetNextSibling", +[](Tree* t) -> void* { return next_tree(t); });
    reg(cf, "_CFTreeGetFirstChild", +[](Tree* t) -> void* { return tree_at(t, 0); });
    reg(cf, "_CFTreeGetChildAtIndex", +[](Tree* t, long at) -> void* { return tree_at(t, at); });
    reg(cf, "_CFTreeGetChildCount", +[](Tree* t) -> long { return t ? static_cast<long>(t->children.size()) : 0; });
    reg(cf, "_CFTreeFindRoot", +[](Tree* t) -> void* {
        while (t && t->parent) t = t->parent;
        return t;
    });
    reg(cf, "_CFTreeApplyFunctionToChildren", +[](Tree* t, void (*fn)(const void*, void*), void* context) {
        if (!t || !fn) return;
        const std::vector<Tree*> all = t->children;  // the function may take them out
        for (Tree* c : all) cf_more::kept(c);
        for (Tree* c : all) {
            x86::callable(fn)(c, context);
            let_go(c);
        }
    });
    reg(cf, "_CFTreePrependChild", +[](Tree* t, Tree* child) { insert_tree(t, 0, child); });
    reg(cf, "_CFTreeAppendChild", +[](Tree* t, Tree* child) { insert_tree(t, SIZE_MAX, child); });
    reg(cf, "_CFTreeInsertSibling", +[](Tree* t, Tree* sibling) {
        if (!t || !t->parent) return;
        const auto& all = t->parent->children;
        insert_tree(t->parent, static_cast<size_t>(std::find(all.begin(), all.end(), t) - all.begin()) + 1, sibling);
    });
    reg(cf, "_CFTreeRemove", +[](Tree* t) {
        if (!t || !t->parent) return;
        auto& all = t->parent->children;
        all.erase(std::remove(all.begin(), all.end(), t), all.end());
        t->parent = nullptr;
        let_go(t);
    });
    reg(cf, "_CFTreeRemoveAllChildren", +[](Tree* t) {
        if (t) t->clear();
    });
    reg(cf, "_CFTreeSortChildren", +[](Tree* t, long (*compare)(const void*, const void*, void*), void* context) {
        if (!t || !compare) return;
        const auto fn = x86::callable(compare);
        std::stable_sort(t->children.begin(), t->children.end(), [&](const Tree* a, const Tree* b) { return fn(a, b, context) < 0; });
    });
}

// ---- the nodes
enum XmlType : long {
    kXmlDocument = 1, kXmlElement = 2, kXmlInstruction = 4, kXmlComment = 5, kXmlText = 6, kXmlCdata = 7, kXmlEntityReference = 10,
    kXmlDoctype = 11, kXmlWhitespace = 12, kXmlNotation = 13
};
// What CFXMLNodeGetInfoPtr leads to, all of the kinds in one: an element's {attributes, their order, isEmpty}, a document's
// {URL, encoding}, an instruction's {data}, a DOCTYPE's and a notation's {system's URL, public name}, an entity's {its kind}.
struct XmlInfo {
    void* first = nullptr;
    union {
        void* second = nullptr;
        uint32_t encoding;
    };
    uint8_t is_empty = 0, rest[3] = {};
};
int objects_in(long type) {  // how many of the two are objects
    return type == kXmlElement || type == kXmlDoctype || type == kXmlNotation ? 2 : type == kXmlDocument || type == kXmlInstruction ? 1 : 0;
}
struct XmlNode : objc::ObjcObject {
    long type = 0, version = 1;
    void* text = nullptr;
    XmlInfo info;
    bool has_info = false;
    bool was_read = false;  // out of a document: its characters are plain, and written as entities where they must be
    ~XmlNode() {
        let_go(text);
        if (objects_in(type) > 0) let_go(info.first);
        if (objects_in(type) > 1) let_go(info.second);
    }
};
XmlNode* new_xml_node(long type, const std::string& text) {
    auto* const n = objc::make_object<XmlNode>(g_xml_node);
    n->type = type;
    n->text = cf_make_string(text);
    return n;
}
// Takes the reference to the node.
Tree* tree_of(XmlNode* n) {
    auto* const t = objc::make_object<Tree>(g_tree);
    t->context.info = n;
    t->of_xml = true;
    return t;
}
XmlNode* node_of(const Tree* t) { return t && t->of_xml ? static_cast<XmlNode*>(t->context.info) : nullptr; }

struct XmlBuilder final : xml::Events {
    static constexpr uint64_t kSkipMetaData = 2, kSkipWhitespace = 8;
    uint64_t options;
    Tree* const document;
    std::vector<Tree*> open;
    std::string held;  // text that has come in pieces
    bool in_cdata = false;
    size_t nodes = 1;

    XmlBuilder(uint64_t how, void* source) : options(how), document(tree_of(new_xml_node(kXmlDocument, ""))) {
        XmlNode* const n = node_of(document);
        n->info.first = cf_more::kept(source);
        n->info.encoding = 0x08000100;
        n->has_info = n->was_read = true;
        open.push_back(document);
    }
    XmlNode* add(long type, const std::string& text, bool stays_open = false) {
        XmlNode* const n = new_xml_node(type, text);
        n->was_read = true;
        Tree* const t = tree_of(n);
        insert_tree(open.back(), SIZE_MAX, t);
        let_go(t);  // the parent has it
        if (stays_open) open.push_back(t);
        ++nodes;
        return n;
    }
    void tell_held() {
        if (held.empty()) return;
        const std::string now = std::exchange(held, {});
        const bool blank = now.find_first_not_of(" \t\r\n") == std::string::npos;
        if (blank && (options & kSkipWhitespace)) return;
        if (blank && open.size() == 1) return;  // between the parts of the document
        add(blank ? kXmlWhitespace : kXmlText, now);
    }
    void start_element(const char* name, const char** attributes) override {
        tell_held();
        XmlNode* const n = add(kXmlElement, name, true);
        n->has_info = true;
        n->info.first = msg(msg(objc::lookup_class("NSMutableDictionary"), "alloc"), "init");
        n->info.second = msg(msg(objc::lookup_class("NSMutableArray"), "alloc"), "init");
        for (; attributes && attributes[0] && attributes[1]; attributes += 2) {
            void *const k = cf_make_string(attributes[0]), *const v = cf_make_string(attributes[1]);
            msg<void>(n->info.first, "setObject:forKey:", v, k);
            msg<void>(n->info.second, "addObject:", k);
            let_go(k), let_go(v);
        }
    }
    void end_element(const char*) override {
        tell_held();
        Tree* const t = open.back();
        if (open.size() > 1) open.pop_back();
        if (XmlNode* const n = node_of(t); t->children.empty()) n->info.is_empty = 1;
    }
    void text(const char* s, int n) override { held.append(s, static_cast<size_t>(std::max(n, 0))); }
    void comment(const char* s) override {
        tell_held();
        if (!(options & kSkipMetaData)) add(kXmlComment, s);
    }
    void instruction(const char* target, const char* data) override {
        tell_held();
        if (options & kSkipMetaData) return;
        XmlNode* const n = add(kXmlInstruction, target);
        n->info.first = cf_make_string(data ? data : "");
        n->has_info = true;
    }
    void cdata(bool begins) override {
        if (begins) {
            tell_held();
        } else {
            add(kXmlCdata, std::exchange(held, {}));
        }
    }
    void declaration(const char* version, const char* encoding, int standalone) override {
        std::string data = "version=\"" + std::string(version ? version : "1.0") + "\"";
        if (encoding) data += " encoding=\"" + std::string(encoding) + "\"";
        if (standalone >= 0) data += standalone ? " standalone=\"yes\"" : " standalone=\"no\"";
        instruction("xml", data.c_str());
    }
    void doctype(const char* name, const char* system_id, const char* public_id, bool) override {
        tell_held();
        if (options & kSkipMetaData) return;
        XmlNode* const n = add(kXmlDoctype, name ? name : "");
        n->info.first = system_id ? new_url(system_id) : nullptr;
        n->info.second = public_id ? cf_make_string(public_id) : nullptr;
        n->has_info = true;
    }
    void doctype_end() override {}
};
Tree* read_xml(const void* data, void* source, uint64_t options) {
    if (!data) return nullptr;
    const auto* const bytes = msg<const char*>(data, "bytes");
    const auto size = msg<unsigned long>(data, "length");
    XmlBuilder to(options, source);
    xml::Reader reader(to, nullptr);
    if (size && bytes && reader.feed(bytes, size, true) && reader.error() == xml::Error::kNone) {
        static std::atomic<bool> s_said{false};
        if (!s_said.exchange(true)) MLR_LOGI(kTag, "The program reads XML through CoreFoundation: the first document has %zu nodes", to.nodes);
        return to.document;
    }
    MLR_LOGW(kTag, "CFXMLTreeCreateFromData: %lu bytes are no XML document, line %llu: %s", size, static_cast<unsigned long long>(reader.line()),
             xml::Reader::error_text(static_cast<int>(size ? reader.error() : xml::Error::kNoElements)));
    let_go(to.document);
    return nullptr;
}

std::string with_entities(const std::string& from, bool quotes) {
    std::string out;
    for (const char c : from) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"' && quotes) out += "&quot;";
        else if (c == '\'' && quotes) out += "&apos;";
        else out += c;
    }
    return out;
}
std::string without_entities(const std::string& from) {
    std::string out;
    for (size_t i = 0; i < from.size(); ++i) {
        const size_t end = from[i] == '&' ? from.find(';', i) : std::string::npos;
        const std::string name = end == std::string::npos ? std::string() : from.substr(i + 1, end - i - 1);
        static constexpr std::pair<const char*, char> kNamed[] = {{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}};
        const auto* const named = std::find_if(std::begin(kNamed), std::end(kNamed), [&](const auto& e) { return name == e.first; });
        uint32_t code = 0;
        if (named != std::end(kNamed)) code = static_cast<unsigned char>(named->second);
        else if (name.size() > 1 && name[0] == '#') code = static_cast<uint32_t>(std::strtoul(name.c_str() + (name[1] == 'x' ? 2 : 1), nullptr, name[1] == 'x' ? 16 : 10));
        if (code == 0 || code > 0x10FFFF) {
            out += from[i];
            continue;
        }
        if (code < 0x80) out += static_cast<char>(code);
        else if (code < 0x800) out += static_cast<char>(0xC0 | code >> 6), out += static_cast<char>(0x80 | (code & 0x3F));
        else {
            if (code < 0x10000) out += static_cast<char>(0xE0 | code >> 12);
            else out += static_cast<char>(0xF0 | code >> 18), out += static_cast<char>(0x80 | (code >> 12 & 0x3F));
            out += static_cast<char>(0x80 | (code >> 6 & 0x3F)), out += static_cast<char>(0x80 | (code & 0x3F));
        }
        i = end;
    }
    return out;
}
void write_xml(const Tree* t, std::string& out) {
    const XmlNode* const n = node_of(t);
    if (!n) return;
    const std::string text = text_of(n->text);
    const auto children = [&] {
        for (const Tree* c : t->children) write_xml(c, out);
    };
    switch (n->type) {
        case kXmlElement: {
            out += "<" + text;
            const long count = n->info.second ? msg<long>(n->info.second, "count") : 0;
            for (long i = 0; i < count; ++i) {
                void* const key = msg(n->info.second, "objectAtIndex:", i);
                const std::string value = text_of(msg(n->info.first, "objectForKey:", key));
                const char quote = !n->was_read && value.find('"') != std::string::npos ? '\'' : '"';
                out += " " + text_of(key) + "=" + quote + (n->was_read ? with_entities(value, true) : value) + quote;
            }
            if (n->info.is_empty && t->children.empty()) {
                out += "/>";
                break;
            }
            out += ">";
            children();
            out += "</" + text + ">";
            break;
        }
        case kXmlInstruction: {
            const std::string data = text_of(n->info.first);
            out += "<?" + text + (data.empty() ? "" : " " + data) + "?>";
            break;
        }
        case kXmlComment: out += "<!--" + text + "-->"; break;
        case kXmlCdata: out += "<![CDATA[" + text + "]]>"; break;
        case kXmlEntityReference: out += "&" + text + ";"; break;
        case kXmlDoctype: {
            const std::string where = text_of(n->info.first ? msg(n->info.first, "absoluteString") : nullptr), name = text_of(n->info.second);
            out += "<!DOCTYPE " + text + (name.empty() ? where.empty() ? "" : " SYSTEM" : " PUBLIC \"" + name + "\"") + (where.empty() ? "" : " \"" + where + "\"") + ">";
            break;
        }
        case kXmlText: out += n->was_read ? with_entities(text, false) : text; break;
        case kXmlWhitespace: out += text; break;
        default: children();
    }
}

void register_xml(auto& reg) {
    const char* const cf = "CoreFoundation";
    register_trees(reg);
    reg(cf, "_CFXMLNodeGetTypeID", +[]() -> uint64_t { return kTypeIdXmlNode; });
    // A 32-bit program's structure comes as ours, and ours goes back as its own (third_party/aarchx/src/m32_cf.c).
    reg(cf, "_CFXMLNodeCreate", +[](void*, long type, const void* text, const XmlInfo* info, long version) -> void* {
        XmlNode* const n = new_xml_node(type, text_of(text));
        n->version = version;
        if (!info) return n;
        n->has_info = true;
        if (type == kXmlElement) {  // the program goes on changing its own lists
            n->info.first = info->first ? msg(info->first, "mutableCopy") : msg(msg(objc::lookup_class("NSMutableDictionary"), "alloc"), "init");
            n->info.second = info->second ? msg(info->second, "mutableCopy") : KEPT(msg(msg(n->info.first, "allKeys"), "mutableCopy"));
            n->info.is_empty = info->is_empty;
        } else if (type == kXmlDocument) {
            n->info.first = cf_more::kept(info->first);
            n->info.encoding = info->encoding;
        } else if (const int objects = objects_in(type); objects > 0) {
            n->info.first = cf_more::kept(info->first);
            if (objects > 1) n->info.second = cf_more::kept(info->second);
        } else if (type == kXmlEntityReference) {
            n->info.first = info->first;
        } else {
            n->has_info = false;
        }
        return n;
    });
    reg(cf, "_CFXMLNodeCreateCopy", +[](void*, XmlNode* n) -> void* { return cf_more::kept(n); });  // a node does not change
    reg(cf, "_CFXMLNodeGetTypeCode", +[](XmlNode* n) -> long { return n ? n->type : 0; });
    reg(cf, "_CFXMLNodeGetString", +[](XmlNode* n) -> void* { return n ? n->text : nullptr; });
    reg(cf, "_CFXMLNodeGetInfoPtr", +[](XmlNode* n) -> const void* { return n && n->has_info ? &n->info : nullptr; });
    reg(cf, "_CFXMLNodeGetVersion", +[](XmlNode* n) -> long { return n ? n->version : 0; });
    reg(cf, "_CFXMLTreeCreateWithNode", +[](void*, XmlNode* n) -> void* { return n ? tree_of(static_cast<XmlNode*>(cf_more::kept(n))) : nullptr; });
    reg(cf, "_CFXMLTreeGetNode", +[](Tree* t) -> void* { return node_of(t); });
    reg(cf, "_CFXMLTreeCreateFromData", +[](void*, const void* data, void* source, uint64_t options, long) -> void* { return read_xml(data, source, options); });
    reg(cf, "_CFXMLTreeCreateFromDataWithError", +[](void*, const void* data, void* source, uint64_t options, long, void** error) -> void* {
        Tree* const t = read_xml(data, source, options);
        if (error) *error = t ? nullptr : msg(msg(objc::lookup_class("NSMutableDictionary"), "alloc"), "init");
        return t;
    });
    reg(cf, "_CFXMLTreeCreateWithDataFromURL", +[](void*, void* source, uint64_t options, long) -> void* {
        objc::AutoreleasePoolScope pool;
        return source ? read_xml(msg(objc::lookup_class("NSData"), "dataWithContentsOfURL:", source), source, options) : nullptr;
    });
    reg(cf, "_CFXMLTreeCreateXMLData", +[](void*, Tree* t) -> void* {
        std::string out;
        write_xml(t, out);
        return t ? data_of(out) : nullptr;
    });
    reg(cf, "_CFXMLCreateStringByEscapingEntities", +[](void*, const void* s, const void*) -> void* { return cf_make_string(with_entities(text_of(s), true)); });
    reg(cf, "_CFXMLCreateStringByUnescapingEntities", +[](void*, const void* s, const void*) -> void* { return cf_make_string(without_entities(text_of(s))); });
}