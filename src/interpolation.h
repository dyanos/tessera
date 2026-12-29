#pragma once

#include <string>
#include <string_view>

namespace tess::lex {

struct Interpolation {
    size_t end = std::string::npos;
    size_t separator = std::string::npos;
};

inline Interpolation interpolationEnd(const std::string& text, size_t open);

inline size_t quotedEnd(const std::string& text, size_t quote) {
    size_t k = quote + 1;
    while (k < text.size() && text[k] != '"') {
        if (text[k] == '\n') return std::string::npos;
        if (text[k] == '\\') {
            k += 2;
            continue;
        }
        if (text[k] == '$' && k + 1 < text.size() && text[k + 1] == '{') {
            const size_t close = interpolationEnd(text, k + 1).end;
            if (close != std::string::npos) {
                k = close + 1;
                continue;
            }
        }
        ++k;
    }
    return k < text.size() ? k : std::string::npos;
}

inline size_t interpolationTokenEnd(const std::string& text, size_t k) {
    if (text[k] == '"') return quotedEnd(text, k);
    if (text[k] == '\'') {
        const size_t close = k + (text[k + 1] == '\\' ? 3 : 2);
        if (close < text.size() && text[close] == '\'') return close;
    }
    if (text[k] == '/' && text[k + 1] == '*') {
        const size_t close = text.find("*/", k + 2);
        if (close == std::string::npos) return close;
        return close + 1;
    }
    return k;
}

inline size_t formatEnd(const std::string& text, size_t start) {
    auto isAlign = [](char ch) { return ch == '<' || ch == '>' || ch == '^'; };
    auto isDigit = [](char ch) { return ch >= '0' && ch <= '9'; };
    size_t i = start;
    if (i < text.size() && isAlign(text[i + 1])) i += 2;
    else if (isAlign(text[i])) ++i;
    if (text[i] == '+' || text[i] == ' ') ++i;
    while (isDigit(text[i])) ++i;
    if (text[i] == '.') {
        const size_t digits = ++i;
        while (isDigit(text[i])) ++i;
        if (i == digits) return std::string::npos;
    }
    if (std::string_view("dxXobfFeEgGrs%").find(text[i]) != std::string_view::npos) ++i;
    return i != start && text[i] == '}' ? i : std::string::npos;
}

inline Interpolation interpolationEnd(const std::string& text, size_t open) {
    int braces = 1;
    int groups = 0;
    for (size_t k = open + 1; k < text.size(); ++k) {
        const char ch = text[k];
        if (ch == '\n') return {};
        const size_t end = interpolationTokenEnd(text, k);
        if (end != k) {
            if (end == std::string::npos) return {};
            k = end;
            continue;
        }
        if (ch == '{') ++braces;
        else if (ch == '}' && --braces == 0) return {k};
        else if (ch == '(' || ch == '[') ++groups;
        else if (ch == ')' || ch == ']') --groups;
        else if (ch == ':' && braces == 1 && groups == 0) {
            const size_t close = formatEnd(text, k + 1);
            if (close != std::string::npos) return {close, k};
        }
    }
    return {};
}

}
