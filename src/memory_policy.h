#pragma once

#include "NativeRuntime.h"
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

namespace tessmem {

struct Region {
    std::string name, kind, type, mode;
    uint64_t base = 0, bytes = 0;
};

inline uint64_t parseUnsigned(const std::string& text) {
    const char* first = text.data();
    const char* last = first + text.size();
    int radix = 10;
    if (text.size() >= 2 && text[0] == '0') {
        switch (text[1]) {
        case 'x': case 'X': radix = 16; break;
        case 'o': case 'O': radix = 8; break;
        case 'b': case 'B': radix = 2; break;
        }
        if (radix != 10) first += 2;
    }
    uint64_t value = 0;
    auto result = std::from_chars(first, last, value, radix);
    if (result.ec != std::errc{} || result.ptr != last)
        throw std::runtime_error("expected an unsigned 64-bit integer, got '" + text + "'");
    return value;
}

inline unsigned widthOf(const std::string& type) {
    if (type == "ui8") return 1;
    if (type == "ui16") return 2;
    if (type == "ui32") return 4;
    if (type == "ui64") return 8;
    throw std::runtime_error("unsupported memory access type '" + type + "'");
}

class Policy {
    using Path = std::filesystem::path;
    using Key = std::pair<Path, std::string>;
    std::map<Key, Region> grants;

    static std::string take(char* raw) {
        if (!raw) throw std::runtime_error("memory map: cannot allocate JSON string");
        std::unique_ptr<char, decltype(&csec_string_release)> owner(raw, csec_string_release);
        return std::string(raw);
    }

    struct Document {
        long long handle;
        explicit Document(const std::string& text) : handle(csec_json_parse_strict(text.c_str())) {
            if (!handle) throw std::runtime_error("memory map: " + take(csec_json_last_error()));
        }
        Document(const Document&) = delete;
        Document& operator=(const Document&) = delete;
        ~Document() { csec_json_free(handle); }

        void expect(const std::string& path, const std::string& kind) const {
            if (take(csec_json_type(handle, path.c_str())) != kind)
                throw std::runtime_error("memory map: expected " + kind + " at " + (path.empty() ? "root" : path));
        }

        void object(const std::string& path, long long fields) const {
            expect(path, "object");
            if (csec_json_length(handle, path.c_str()) != fields)
                throw std::runtime_error("memory map: unknown or missing field at " + (path.empty() ? "root" : path));
        }

        std::string field(const std::string& path, const std::string& kind = "string") const {
            expect(path, kind);
            return take(csec_json_get_string(handle, path.c_str()));
        }
    };

    static uint64_t targetLimit(const std::string& triple) {
        const auto arch = triple.substr(0, triple.find('-'));
        if (triple.find("ilp32") == std::string::npos && triple.find("x32") == std::string::npos) {
            if (arch == "x86_64" || arch == "aarch64" || arch == "arm64") return UINT64_MAX;
            if (arch == "x86" || arch == "i386" || arch == "i486" || arch == "i586" || arch == "i686")
                return UINT32_MAX;
        }
        throw std::runtime_error("memory map: unsupported target '" + triple + "'");
    }

    static void validate(const Region& r, uint64_t limit) {
        const unsigned width = widthOf(r.type);
        if (r.name.empty() || (r.kind != "ram" && r.kind != "mmio") ||
            (r.mode != "ro" && r.mode != "wo" && r.mode != "rw"))
            throw std::runtime_error("memory map: invalid name, kind or mode for '" + r.name + "'");
        if (r.kind == "mmio" && limit == UINT32_MAX && width == 8)
            throw std::runtime_error("memory map: ui64 MMIO requires a supported 64-bit target");
        if (!r.base || r.base > limit || r.bytes < width || r.bytes - 1 > limit - r.base)
            throw std::runtime_error("memory map: invalid address range for '" + r.name + "'");
        if (r.base % width || r.bytes % width)
            throw std::runtime_error("memory map: misaligned base or size for '" + r.name + "'");
    }

    static Path sourceFile(const Path& root, const std::string& file) {
        const Path relative = std::filesystem::u8path(file);
        if (relative.empty() || relative.has_root_path())
            throw std::runtime_error("memory map: expected relative file path, got '" + file + "'");
        const auto source = std::filesystem::canonical(root / relative);
        const auto within = source.lexically_relative(root);
        if (within.empty() || *within.begin() == ".." || !std::filesystem::is_regular_file(source))
            throw std::runtime_error("memory map: file outside map root or not a regular file: " + file);
        return source;
    }

public:
    void load(const std::string& path, const std::string& triple) {
        grants.clear();
        if (path.empty()) return;
        const auto mapFile = std::filesystem::canonical(std::filesystem::u8path(path));
        if (!std::filesystem::is_regular_file(mapFile))
            throw std::runtime_error("memory map: expected a regular file");
        std::ifstream input(mapFile, std::ios::binary | std::ios::ate);
        const std::streamoff size = input.tellg();
        if (size <= 0 || size > 16 * 1024 * 1024)
            throw std::runtime_error("memory map: empty, too large or unreadable: " + path);
        std::string text(static_cast<size_t>(size), '\0');
        if (!input.seekg(0).read(text.data(), size) || input.peek() != std::ifstream::traits_type::eof() ||
            text.find('\0') != std::string::npos)
            throw std::runtime_error("memory map: invalid file contents: " + path);
        const Document doc(text);
        doc.object("", 3);
        if (doc.field("version", "number") != "1")
            throw std::runtime_error("memory map: unsupported version");
        if (doc.field("target") != triple)
            throw std::runtime_error("memory map: target mismatch, expected '" + triple + "'");
        const auto limit = targetLimit(triple);
        doc.expect("regions", "array");
        const auto count = csec_json_length(doc.handle, "regions");
        std::map<Key, Region> checked;
        std::map<uint64_t, uint64_t> ranges;
        for (long long i = 0; i < count; ++i) {
            const auto entry = "regions[" + std::to_string(i) + "]";
            doc.object(entry, 7);
            auto field = [&](const char* name) { return doc.field(entry + "." + name); };
            const auto file = sourceFile(mapFile.parent_path(), field("file"));
            Region r{field("name"), field("kind"), field("type"), field("mode"),
                     parseUnsigned(field("base")), parseUnsigned(field("bytes"))};
            validate(r, limit);
            if (!checked.emplace(Key{file, r.name}, r).second)
                throw std::runtime_error("memory map: duplicate region '" + r.name + "'");
            const auto end = r.base + (r.bytes - 1);
            auto next = ranges.lower_bound(r.base);
            if ((next != ranges.end() && next->first <= end) ||
                (next != ranges.begin() && std::prev(next)->second >= r.base))
                throw std::runtime_error("memory map: overlapping region '" + r.name + "'");
            ranges.emplace_hint(next, r.base, end);
        }
        grants.swap(checked);
    }

    void require(const std::string& absoluteSourcePath, const Region& region) const {
        const auto file = std::filesystem::u8path(absoluteSourcePath);
        if (!file.is_absolute() || !std::filesystem::is_regular_file(file))
            throw std::runtime_error("memory map: expected an absolute source file path");
        const auto found = grants.find({std::filesystem::canonical(file), region.name});
        if (found == grants.end())
            throw std::runtime_error("region '" + region.name + "' not authorized by --memory-map for " + absoluteSourcePath);
        const auto& grant = found->second;
        const bool narrower = grant.mode == "rw" && (region.mode == "ro" || region.mode == "wo");
        if (grant.kind != region.kind || grant.type != region.type || grant.base != region.base ||
            grant.bytes != region.bytes || (grant.mode != region.mode && !narrower))
            throw std::runtime_error("region '" + region.name + "' does not match --memory-map permissions");
    }
};

}
