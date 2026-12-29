#pragma once

// Import aliases, shared by the native compiler (main.cpp) and the self-hosted compiler's import
// expansion (native_runtime/runtime_services.inc):
//
//     import std.dataframe = df;
//     val t = df.readParquet("sales.parquet");
//
// Imports are textual, so a module's top-level functions are always visible unqualified. An alias
// adds qualified access: in the importing file, `alias.name` is rewritten to `name` when `name` is a
// top-level function (def or external def) of the aliased module. Anything else is left alone, so a
// variable that happens to share the alias name keeps working (`df.length`). The rewrite skips
// comments, string and char literals (string contents are never rewritten), and the import lines.

#include <algorithm>
#include <cctype>
#include <map>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

namespace csec_imports {

inline std::filesystem::path findLibraryModule(const std::string& target,
                                               const std::vector<std::filesystem::path>& roots) {
    if (target.empty() || target.find('/') != std::string::npos || target.find('\\') != std::string::npos) return {};
    std::string relative = target;
    for (char& ch : relative) {
        if (ch == '.') ch = static_cast<char>(std::filesystem::path::preferred_separator);
    }
    std::error_code ec;
    for (const auto& root : roots) {
        for (const char* extension : {".t", ".csec"}) {
            auto candidate = root / std::filesystem::u8path(relative + extension);
            if (std::filesystem::is_regular_file(candidate, ec)) return candidate;
        }
    }
    return {};
}

inline bool isIdentStart(unsigned char c) { return std::isalpha(c) || c == '_' || c >= 0x80; }
inline bool isIdentPart(unsigned char c) { return std::isalnum(c) || c == '_' || c >= 0x80; }

inline std::string trimAscii(const std::string& text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return std::string();
    const auto last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

inline bool isIdentifier(const std::string& text) {
    if (text.empty() || !isIdentStart(static_cast<unsigned char>(text[0]))) return false;
    for (unsigned char c : text) {
        if (!isIdentPart(c)) return false;
    }
    return true;
}

struct ImportSpec {
    std::string target;  // dotted name or path, quotes removed
    std::string alias;   // "" when the import has no alias
    std::string error;   // malformed alias
};

// Parse the text after the `import` keyword (any trailing ';' already removed or not):
//   std.dataframe            -> target
//   std.dataframe = df       -> target + alias
//   "lib/x.csec" = x         -> quoted target + alias
inline ImportSpec splitImport(std::string rest) {
    ImportSpec spec;
    rest = trimAscii(rest);
    size_t search = 0;
    if (!rest.empty() && (rest.front() == '"' || rest.front() == '\'')) {
        const auto close = rest.find(rest.front(), 1);
        search = close == std::string::npos ? rest.size() : close + 1;
    }
    const auto comment = (std::min)(rest.find("//", search), rest.find("/*", search));
    if (comment != std::string::npos) rest = trimAscii(rest.substr(0, comment));
    if (!rest.empty() && rest.back() == ';') rest = trimAscii(rest.substr(0, rest.size() - 1));
    const size_t equals = rest.find('=', search);
    std::string target = equals == std::string::npos ? rest : trimAscii(rest.substr(0, equals));
    if (equals != std::string::npos) {
        spec.alias = trimAscii(rest.substr(equals + 1));
        if (!isIdentifier(spec.alias)) {
            spec.error = "invalid import alias '" + spec.alias + "' (expected an identifier after '=')";
            spec.alias.clear();
        }
    }
    if (target.size() >= 2 && ((target.front() == '"' && target.back() == '"') || (target.front() == '\'' && target.back() == '\''))) {
        target = target.substr(1, target.size() - 2);
    }
    spec.target = target;
    return spec;
}

// Is `line` (any indentation) an import line?
inline bool isImportLine(const std::string& line) {
    const std::string trimmed = trimAscii(line);
    if (trimmed.rfind("import", 0) != 0) return false;
    if (trimmed.size() == 6) return true;
    const char next = trimmed[6];
    return next == ' ' || next == '\t' || next == '"' || next == '\'';
}

// Scanner over csec source. Calls `onCode(pos, braceDepth)` at each position of code (not inside a
// comment, string, or char literal); it returns how many characters it consumed (0 = one). String
// contents, including "${...}" (which interpolates a plain variable), are never code.
template <typename OnCode>
void scanCode(const std::string& src, OnCode onCode, bool includeBraces = false) {
    int depth = 0;
    size_t i = 0;
    const size_t n = src.size();
    while (i < n) {
        const char c = src[i];
        if (c == '/' && i + 1 < n && src[i + 1] == '/') {
            const auto end = src.find('\n', i);
            i = end == std::string::npos ? n : end;
        } else if (c == '/' && i + 1 < n && src[i + 1] == '*') {
            const auto end = src.find("*/", i + 2);
            i = end == std::string::npos ? n : end + 2;
        } else if ((c == 'r' || c == 'R') && i + 1 < n && src[i + 1] == '"' && (i == 0 || !isIdentPart(static_cast<unsigned char>(src[i - 1])))) {
            const auto end = src.find('"', i + 2);  // raw string: no escapes
            i = end == std::string::npos ? n : end + 1;
        } else if (c == '"') {
            ++i;
            while (i < n && src[i] != '"') i += (src[i] == '\\' && i + 1 < n) ? 2 : 1;
            ++i;
        } else if (c == '\'') {
            // Char literal ('a', '\n'); a lone quote is skipped.
            size_t j = i + 1;
            j += (j < n && src[j] == '\\') ? 2 : 1;
            i = (j < n && src[j] == '\'') ? j + 1 : i + 1;
        } else if (c == '{') {
            if (includeBraces) onCode(i, depth);
            ++depth;
            ++i;
        } else if (c == '}') {
            if (depth > 0) --depth;
            if (includeBraces) onCode(i, depth);
            ++i;
        } else {
            const size_t used = onCode(i, depth);
            i += used > 0 ? used : 1;
        }
    }
}

// Top-level function names (`def f`, `external def f`, with or without attributes) of a module.
inline std::set<std::string> topLevelFunctions(const std::string& src) {
    std::set<std::string> names;
    scanCode(src, [&](size_t i, int depth) -> size_t {
        if (!isIdentStart(static_cast<unsigned char>(src[i])) || (i > 0 && isIdentPart(static_cast<unsigned char>(src[i - 1])))) return 0;
        size_t j = i;
        while (j < src.size() && isIdentPart(static_cast<unsigned char>(src[j]))) ++j;
        if (depth == 0 && src.compare(i, j - i, "def") == 0) {
            size_t k = j;
            while (k < src.size() && (src[k] == ' ' || src[k] == '\t')) ++k;
            size_t e = k;
            while (e < src.size() && isIdentPart(static_cast<unsigned char>(src[e]))) ++e;
            if (e > k) names.insert(src.substr(k, e - k));
        }
        return j - i;
    });
    return names;
}

struct Visibility {
    std::map<std::string, bool> functions;
    std::set<size_t> modifiers;
};

inline Visibility visibility(const std::string& src, std::vector<std::string>& errors) {
    Visibility result;
    if (src.find("public") == std::string::npos && src.find("private") == std::string::npos) return result;
    std::set<std::string> plain;
    scanCode(src, [&](size_t i, int depth) -> size_t {
        if (depth || !isIdentStart(src[i])) return 0;
        auto endWord = [&](size_t pos) {
            while (pos < src.size() && isIdentPart(src[pos])) ++pos;
            return pos;
        };
        size_t end = endWord(i);
        auto word = src.substr(i, end - i);
        bool marked = word == "public" || word == "private";
        if (!marked && word != "def") return end - i;
        auto pos = src.find_first_not_of(" \t", end);
        if (marked) {
            if (pos == std::string::npos || src.compare(pos, 3, "def") || pos + 3 >= src.size()
                || (src[pos + 3] != ' ' && src[pos + 3] != '\t')) return end - i;
            result.modifiers.insert(i);
            pos = src.find_first_not_of(" \t", pos + 3);
        }
        if (pos == std::string::npos || !isIdentStart(src[pos])) return end - i;
        auto name = src.substr(pos, endWord(pos) - pos);
        if (marked) {
            auto entry = result.functions.emplace(name, word == "public");
            if ((!entry.second && entry.first->second != (word == "public")) || plain.count(name))
                errors.push_back("inconsistent visibility for function '" + name + "'");
        } else {
            plain.insert(name);
            if (result.functions.count(name)) errors.push_back("inconsistent visibility for function '" + name + "'");
        }
        return endWord(pos) - i;
    });
    return result;
}

struct ImportContext {
    std::vector<std::filesystem::path> active;
    std::set<std::filesystem::path> included;
    std::map<std::filesystem::path, std::string> identities;

    static std::filesystem::path key(const std::filesystem::path& path) {
        std::error_code ec;
        auto canonical = std::filesystem::weakly_canonical(path, ec);
        return ec ? path : canonical;
    }

    void library(const std::filesystem::path& path, const std::string& target) {
        if (target.rfind("std.", 0) != 0) return;
        auto name = target;
        std::replace(name.begin(), name.end(), '.', '/');
        identities.try_emplace(key(path), name + path.extension().generic_u8string());
    }

    std::string prefix(const std::filesystem::path& path) {
        const auto canonical = key(path);
        const auto& identity = identities.try_emplace(canonical, canonical.generic_u8string()).first->second;
        std::string result = "__tess_module_";
        constexpr char hex[] = "0123456789abcdef";
        for (unsigned char c : identity) {
            result += hex[c >> 4];
            result += hex[c & 15];
        }
        return result + "_";
    }
};

struct Alias {
    Visibility api;
    std::string prefix;
    std::string module;            // the import target, for messages
    std::set<std::string> members;  // its top-level functions
};

// Rewrite `alias.member` to `member` in `src` (import lines excluded). `alias.other`, where `other`
// is not a function of the module, is left unchanged (it may be a member access on a variable).
inline std::string rewriteAliases(const std::string& src, const std::map<std::string, Alias>& aliases,
        const Visibility& local, const std::string& prefix, std::vector<std::string>& errors) {
    if (aliases.empty() && local.functions.empty() && src.find("__tess_module_") == std::string::npos) return src;
    // Byte ranges of import lines, which are copied verbatim.
    std::vector<std::pair<size_t, size_t>> importLines;
    for (size_t start = 0; start <= src.size();) {
        size_t end = src.find('\n', start);
        if (end == std::string::npos) end = src.size();
        if (isImportLine(src.substr(start, end - start))) importLines.emplace_back(start, end);
        if (end == src.size()) break;
        start = end + 1;
    }
    auto inImportLine = [&](size_t pos) {
        for (const auto& range : importLines) {
            if (pos >= range.first && pos < range.second) return true;
        }
        return false;
    };
    struct Edit { size_t start, end; std::string replacement; };
    std::vector<Edit> edits;
    scanCode(src, [&](size_t i, int) -> size_t {
        const unsigned char c = static_cast<unsigned char>(src[i]);
        if (!isIdentStart(c) || (i > 0 && (isIdentPart(static_cast<unsigned char>(src[i - 1])) || src[i - 1] == '.'))) return 0;
        size_t j = i;
        while (j < src.size() && isIdentPart(static_cast<unsigned char>(src[j]))) ++j;
        const auto name = src.substr(i, j - i);
        if (name.rfind("__tess_module_", 0) == 0) errors.push_back("reserved module symbol '" + name + "'");
        if (inImportLine(i)) return j - i;
        if (local.modifiers.count(i)) {
            edits.push_back({i, j, ""});
            return j - i;
        }
        if (j < src.size() && src[j] == '.' && j + 1 < src.size() && isIdentStart(static_cast<unsigned char>(src[j + 1]))) {
            const auto alias = aliases.find(src.substr(i, j - i));
            if (alias != aliases.end()) {
                size_t k = j + 1;
                while (k < src.size() && isIdentPart(static_cast<unsigned char>(src[k]))) ++k;
                const std::string member = src.substr(j + 1, k - j - 1);
                if (alias->second.members.count(member)) {
                    const auto& api = alias->second.api.functions;
                    const auto found = api.find(member);
                    if (found != api.end() && !found->second)
                        errors.push_back("private function '" + member + "' in module '" + alias->second.module + "'");
                    edits.push_back({i, j + 1, found == api.end() ? "" : alias->second.prefix});
                    return k - i;
                }
            }
        }
        if (local.functions.count(name)) edits.push_back({i, i, prefix});
        return j - i;
    });
    if (edits.empty()) return src;
    std::string out;
    out.reserve(src.size());
    size_t from = 0;
    for (const auto& cut : edits) {
        out.append(src, from, cut.start - from);
        out += cut.replacement;
        from = cut.end;
    }
    out.append(src, from, std::string::npos);
    return out;
}


// The import target of an import line ("" if `line` is not one), without any alias.
inline std::string importTarget(const std::string& line) {
    if (!isImportLine(line)) return std::string();
    return splitImport(trimAscii(line).substr(6)).target;
}

// Collect the aliases that `source` declares and apply them to it. `resolve(target)` returns the
// module's path ("" if not found) and `read(path)` its text. Problems are appended to `errors`.
template <typename Resolve, typename Read>
std::string applyImportAliases(const std::string& source, Resolve resolve, Read read, std::vector<std::string>& errors,
                               const std::filesystem::path& file, ImportContext& imports) {
    auto local = visibility(source, errors);
    std::map<std::string, Alias> aliases;
    for (size_t start = 0; start <= source.size();) {
        size_t end = source.find('\n', start);
        if (end == std::string::npos) end = source.size();
        const std::string line = source.substr(start, end - start);
        if (isImportLine(line)) {
            const ImportSpec spec = splitImport(trimAscii(line).substr(6));
            if (!spec.error.empty()) {
                errors.push_back(spec.error);
            } else if (!spec.alias.empty()) {
                const auto path = resolve(spec.target);
                if (path.empty()) {
                    errors.push_back("import alias '" + spec.alias + "': cannot find module '" + spec.target + "'");
                } else if (aliases.count(spec.alias)) {
                    errors.push_back("import alias '" + spec.alias + "' is already used for '" + aliases[spec.alias].module + "'");
                } else {
                    const auto text = read(path);
                    aliases[spec.alias] = Alias{visibility(text, errors), imports.prefix(path), spec.target, topLevelFunctions(text)};
                }
            }
        }
        if (end == source.size()) break;
        start = end + 1;
    }
    return rewriteAliases(source, aliases, local, local.functions.empty() ? "" : imports.prefix(file), errors);
}

} // namespace csec_imports
