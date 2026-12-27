#pragma once

#include <cstddef>
#include <string_view>

namespace tess::lex {

inline bool isContinuation(unsigned char byte) {
    return (byte & 0xc0) == 0x80;
}

inline bool isMathOperator(std::string_view text, std::size_t pos) {
    if (pos + 3 > text.size() || static_cast<unsigned char>(text[pos]) != 0xe2) return false;
    const unsigned char middle = text[pos + 1];
    return ((middle >= 0x88 && middle <= 0x8b) || (middle >= 0xa8 && middle <= 0xab))
        && isContinuation(text[pos + 2]);
}

inline int identifierWidth(std::string_view text, std::size_t pos) {
    const unsigned char lead = text[pos];
    if (lead < 0xc2 || lead > 0xf4) return 0;
    const int width = lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
    if (pos + width > text.size()) return 0;
    for (int i = 1; i < width; ++i) {
        if (!isContinuation(text[pos + i])) return 0;
    }
    const unsigned char second = text[pos + 1];
    if ((lead == 0xe0 && second < 0xa0) || (lead == 0xed && second >= 0xa0) ||
        (lead == 0xf0 && second < 0x90) || (lead == 0xf4 && second >= 0x90)) return 0;
    return width;
}

}
