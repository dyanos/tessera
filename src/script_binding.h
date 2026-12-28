#pragma once
#include "script_engine.h"
#include "script_members.h"
#include "script_value.h"
#include "NativeRuntime.h"
#include <map>

namespace tess_script {
using Error = std::runtime_error;

inline Value copyValue(TessValue value) {
    switch (value.type) {
        case 'v': return {};
        case 'i': return value.i;
        case 'o': return value.o;
        case 'f': return value.f;
        case 'd': return value.d;
        case 'b': if (value.b == 0 || value.b == 1) return value.b != 0; break;
        case 's': if (value.s) return std::string(value.s); break;
    }
    throw Error("Invalid host value");
}

inline TessValue view(const Value& value) {
    TessValue result{};
    result.type = kind(value);
    switch (result.type) {
        case 'i': result.i = std::get<int32_t>(value); break;
        case 'o': result.o = std::get<int64_t>(value); break;
        case 'f': result.f = std::get<float>(value); break;
        case 'd': result.d = std::get<double>(value); break;
        case 'b': result.b = std::get<bool>(value); break;
        case 's': result.s = std::get<std::string>(value).c_str(); break;
    }
    return result;
}

struct TypedBinding {
    std::string signature;
    TessCallback fn;
    void* context;
    int access;
    Value constant;
    std::string* failure;
    const std::map<int64_t, void*>* objects;
    bool active = false;

    Value invoke(const std::vector<Value>& args) const {
        if (!active || args.size() + 1 != signature.size()) throw Error("Invalid host call");
        if (!fn) return constant;
        TessValue inputs[32]{}, output{};
        for (size_t i = 0; i < args.size(); ++i) {
            if (kind(args[i]) != signature[i+1]) throw Error("Host argument type mismatch");
            if (signature[i+1] == 'o' && !objects->count(std::get<int64_t>(args[i])))
                throw Error("Unknown host object argument");
            inputs[i] = view(args[i]);
        }
        output.type = 'v';
        if (!fn(context, inputs, static_cast<int32_t>(args.size()), &output))
            throw Error("Host callback failed");
        if (output.type != signature.front()) throw Error("Host result type mismatch");
        if (output.type == 'o' && !objects->count(output.o)) throw Error("Unknown host object result");
        return copyValue(output);
    }

    static void dispatch(void* context, const uint64_t* bits, uint64_t* result) noexcept {
        auto& target = *static_cast<TypedBinding*>(context);
        try {
            if (!target.failure->empty()) throw Error("Previous host callback failed");
            std::vector<Value> args;
            for (size_t i = 1; i < target.signature.size(); ++i) {
                auto type = target.signature[i];
                auto raw = bits[i-1];
                if (type == 's') args.emplace_back(std::string(raw ? reinterpret_cast<const char*>(raw) : ""));
                else if (type == 'o') args.emplace_back(unpack<int64_t>(raw));
                else args.push_back(scalar(type, raw));
            }
            auto value = target.invoke(args);
            *result = kind(value) == 's' ? reinterpret_cast<uintptr_t>(
                csec_string_concat(std::get<std::string>(value).c_str(), "")) : pack(value);
            return;
        } catch (const std::exception& e) {
            if (target.failure->empty()) *target.failure = e.what();
        } catch (...) { *target.failure = "Host callback threw"; }
        *result = target.signature.front() == 's' ? reinterpret_cast<uintptr_t>(csec_string_concat("", "")) : 0;
    }
};

inline bool identifier(const std::string& id) {
    return !id.empty() && id.size() <= 128 && !(id[0] >= '0' && id[0] <= '9') &&
        id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") == id.npos &&
        id.rfind("tessHost", 0) != 0 && id != "main";
}

inline std::string bindingName(std::string name, const std::string& sig, bool constant, bool full) {
    if (sig.empty() || sig.size() > 33 || sig.find_first_not_of(full ? "ifdbsvo" : "ifdbsv") != sig.npos ||
        sig.find('v', 1) != sig.npos) throw Error("Invalid host signature");
    auto dot = name.find('.');
    if (dot == name.npos) {
        if (!identifier(name)) throw Error("Invalid host name");
        if (!constant) return name;
        name = memberName(name, "", false);
    } else {
        bool write = name.back() == '=';
        if (write) name.pop_back();
        auto root = name.substr(0, dot), field = name.substr(dot+1);
        if (!identifier(root) || (write && (sig.size() != 2 || sig[0] != 'v')))
            throw Error("Invalid host member");
        size_t start = 0;
        for (size_t n = 0; ; ++n) {
            auto end = field.find('.', start);
            if (n >= maxHostFields || !identifier(field.substr(start, end - start)))
                throw Error("Invalid host member path");
            if (end == field.npos) break;
            if (!full) throw Error("Nested host members require Full mode");
            start = end + 1;
        }
        name = memberName(root, field, write);
    }
    if (name.size() > 128) throw Error("Host name too long");
    return name;
}
}
