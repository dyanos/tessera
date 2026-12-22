#pragma once

#include "source_map.h"
#include <fstream>
#include <llvm/ADT/StringRef.h>
#include <llvm/Support/Unicode.h>

inline std::string caretPadding(llvm::StringRef prefix) {
    std::string padding;
    while (!prefix.empty()) {
        auto parts = prefix.split('\t');
        int width = llvm::sys::unicode::columnWidthUTF8(parts.first);
        padding.append(width < 0 ? parts.first.size() : width, ' ');
        if (parts.first.size() < prefix.size()) padding += '\t';
        prefix = parts.second;
    }
    return padding;
}

struct DiagnosticSource {
    SourceLocation location;
    size_t column;
    std::string excerpt;
};

inline DiagnosticSource diagnosticSource(int line, int column, bool eof = false) {
    auto location = sourceLocationOf(line);
    bool afterNewline = eof && location.file.empty() && line > 1;
    if (afterNewline) location = sourceLocationOf(line - 1);
    std::string source;
    if (location.file.empty()) return {location, 0, {}};

    std::ifstream input(location.file);
    for (int i = 0; i < location.line; ++i) {
        if (!std::getline(input, source)) return {location, column > 0 ? size_t(column) : 1, {}};
    }
    if (location.line == 1 && source.rfind("\xEF\xBB\xBF", 0) == 0) source.erase(0, 3);
    size_t offset = column > 0 ? column - 1 : source.find_first_not_of(" \t");
    if (afterNewline) offset = source.size();
    if (offset > source.size()) offset = 0;
    source += "\n" + caretPadding(llvm::StringRef(source).take_front(offset)) + "^";
    return {location, offset + 1, source};
}
