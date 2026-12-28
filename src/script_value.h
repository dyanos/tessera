#pragma once
#include <charconv>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>

namespace tess_script {
using Value = std::variant<std::monostate, int32_t, float, double, bool, std::string, int64_t>;

inline char kind(const Value& value) {
    return "vifdbso"[value.index()];
}

template<class T>
T unpack(uint64_t bits) {
    T result;
    using Bits = std::conditional_t<sizeof(T) == 4, uint32_t, uint64_t>;
    Bits raw = static_cast<Bits>(bits);
    std::memcpy(&result, &raw, sizeof result);
    return result;
}

inline uint64_t pack(const Value& value) {
    return std::visit([](const auto& item) -> uint64_t {
        using T = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<T, std::string>) return reinterpret_cast<uintptr_t>(item.c_str());
        else if constexpr (std::is_same_v<T, std::monostate>) return 0;
        else if constexpr (std::is_same_v<T, bool>) return item;
        else {
            std::conditional_t<sizeof(T) == 4, uint32_t, uint64_t> bits;
            std::memcpy(&bits, &item, sizeof item);
            return bits;
        }
    }, value);
}

inline Value scalar(char type, uint64_t bits) {
    if (type == 'd') return unpack<double>(bits);
    if (bits <= UINT32_MAX) {
        if (type == 'i') return unpack<int32_t>(bits);
        if (type == 'f') return unpack<float>(bits);
        if (type == 'b' && bits <= 1) return bits != 0;
        if (type == 'v' && !bits) return {};
    }
    throw std::runtime_error("Invalid script value");
}

inline std::string encode(const Value& value) {
    if (kind(value) == 'o') throw std::runtime_error("Host objects require Full mode");
    if (auto text = std::get_if<std::string>(&value)) {
        if (text->size() > 65520 || text->find('\0') != std::string::npos)
            throw std::runtime_error("Invalid script string");
        return "s" + std::to_string(text->size()) + ":" + *text;
    }
    return kind(value) + std::to_string(pack(value)) + ":";
}

inline Value decode(std::string_view& data) {
    auto end = data.find(':');
    if (end == data.npos || end < 2) throw std::runtime_error("Invalid script value frame");
    auto type = data.front();
    uint64_t bits;
    auto parsed = std::from_chars(data.data() + 1, data.data() + end, bits);
    if (parsed.ec != std::errc{} || parsed.ptr != data.data() + end)
        throw std::runtime_error("Invalid script value payload");
    data.remove_prefix(end + 1);
    if (type != 's') return scalar(type, bits);
    if (bits > data.size() || bits > 65520) throw std::runtime_error("Invalid script string length");
    std::string text(data.substr(0, bits));
    data.remove_prefix(bits);
    if (text.find('\0') != text.npos) throw std::runtime_error("Embedded NUL in script string");
    return text;
}
}
