#pragma once

#include "import_alias.h"
#include "source_map.h"
#include <string_view>

namespace csec_imports {

inline bool mergePartialTypes(std::string& source, std::string& error,
                              std::vector<SourceLocation>* origins = nullptr) {
    if (source.find("partial") == std::string::npos) return true;

    struct Word {
        std::string_view text;
        size_t pos;
        int depth;
    };
    std::vector<Word> words;
    scanCode(source, [&](size_t i, int depth) -> size_t {
        if (depth > 1 || std::isspace(static_cast<unsigned char>(source[i]))) return 1;
        size_t end = i + 1;
        if (isIdentStart(source[i])) {
            while (end < source.size() && isIdentPart(source[end])) ++end;
        }
        words.push_back({std::string_view(source).substr(i, end - i), i, depth});
        return end - i;
    }, true);

    struct Part {
        size_t start, kind, open, close;
        std::string parameters;
        bool marked;
    };
    std::map<std::string, std::vector<Part>> groups;
    const size_t n = words.size();
    auto at = [&](size_t i) -> std::string_view {
        return i < n ? words[i].text : std::string_view{};
    };
    for (size_t i = 0; i + 1 < n; ++i) {
        if (words[i].depth || (at(i) != "class" && at(i) != "struct")) continue;
        if (at(i - 1) == "<" || at(i - 1) == ",") continue;
        bool marked = at(i - 1) == "partial";
        size_t start = marked ? i - 1 : i;
        std::string parameters;
        if (at(start - 1) == ">") {
            size_t k = start - 1;
            while (k && at(k) != "<" && at(k) != ";" && at(k) != "}") --k;
            if (k && at(k - 1) == "template") {
                for (size_t j = k; j < start; ++j) {
                    parameters += at(j);
                    parameters += ' ';
                }
                start = k - 1;
            }
        }
        std::string name(at(i + 1));
        size_t open = i + 2;
        while (open < n && at(open) != "{" && at(open) != ";" && at(open) != "partial" &&
               at(open) != "class" && at(open) != "struct" && at(open) != "def") ++open;
        size_t close = open;
        if (at(open) == "{") {
            while (++close < n && words[close].depth != 0) {}
        }
        if (marked && (at(open) != "{" || at(close) != "}" || at(start - 1) == "external")) {
            error = "partial type " + name + " requires a body";
            return false;
        }
        groups[name].push_back({start, i, open, close, parameters, marked});
    }

    struct Span { size_t begin, end; };
    struct Edit { size_t end; std::vector<Span> spans; };
    std::map<size_t, Edit> edits;
    for (const auto& [name, parts] : groups) {
        if (std::none_of(parts.begin(), parts.end(), [](const Part& p) { return p.marked; })) continue;
        const auto& first = parts.front();
        const Part* layout = nullptr;
        std::set<std::string> methods;
        for (const auto& p : parts) {
            if (!p.marked || at(p.kind) != at(first.kind) || p.parameters != first.parameters) {
                error = "all declarations of " + name + " must be partial with matching kind and template parameters";
                return false;
            }
            bool hasLayout = p.open != p.kind + 2;
            for (size_t j = p.open + 1; j < p.close; ++j) {
                if (at(j) == "val" || at(j) == "var") hasLayout = true;
                if (at(j) != "def" || at(j + 2) != "(") continue;
                std::string key(at(j + 1));
                int nesting = 0;
                bool inType = false;
                for (j += 3; j < p.close; ++j) {
                    auto t = at(j);
                    if (!nesting && t == ")") break;
                    if (!nesting && (t == "," || t == "=")) inType = false;
                    if (!nesting && t == ":") inType = true;
                    if (inType) key += t;
                    if (t == "(" || t == "[" || (inType && t == "<")) ++nesting;
                    if (t == ")" || t == "]" || (inType && t == ">")) --nesting;
                }
                if (!methods.insert(key).second) {
                    error = "duplicate method in partial type " + name + ": " + key;
                    return false;
                }
            }
            if (hasLayout && layout) {
                error = "partial type " + name + " must keep constructor, bases and fields in one declaration";
                return false;
            }
            if (hasLayout) layout = &p;
            edits[words[p.start].pos].end = words[p.close].pos + 1;
        }
        if (!layout) layout = &first;
        auto& spans = edits[words[first.start].pos].spans;
        spans.push_back({words[layout->start].pos, words[layout->kind - 1].pos});
        spans.push_back({words[layout->kind].pos, words[layout->open].pos + 1});
        for (const auto& p : parts) spans.push_back({words[p.open].pos + 1, words[p.close].pos});
        spans.push_back({words[first.close].pos, words[first.close].pos + 1});
    }
    if (edits.empty()) return true;

    std::vector<size_t> lines{0};
    if (origins) {
        for (size_t i = 0; i < source.size(); ++i) if (source[i] == '\n') lines.push_back(i + 1);
    }
    std::vector<SourceLocation> updated;
    std::string output;
    auto append = [&](Span span) {
        if (span.begin == span.end) return;
        if (origins) {
            size_t line = std::upper_bound(lines.begin(), lines.end(), span.begin) - lines.begin() - 1;
            for (size_t i = span.begin; i < span.end; ++i) {
                if (i == span.begin ? output.empty() || output.back() == '\n' : source[i - 1] == '\n')
                    updated.push_back(line < origins->size() ? (*origins)[line] : SourceLocation{});
                if (source[i] == '\n') ++line;
            }
        }
        output.append(source, span.begin, span.end - span.begin);
    };
    size_t cursor = 0;
    for (const auto& [begin, edit] : edits) {
        append({cursor, begin});
        for (auto span : edit.spans) {
            if (!output.empty() && output.back() != '\n' && span.begin != begin) output += '\n';
            append(span);
        }
        cursor = edit.end;
    }
    append({cursor, source.size()});
    if (origins) origins->swap(updated);
    source.swap(output);
    return true;
}

}
