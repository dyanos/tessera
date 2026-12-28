#pragma once

#include "script_value.h"
#include <cstdint>
#include <memory>
#include <string>

namespace tess_script {
class FullSession {
public:
    FullSession();
    ~FullSession();
    bool execute(const std::string& source, std::string& error);
    bool evaluate(const std::string& expression, int32_t& result, std::string& error);
    bool evaluateTyped(const std::string& expression, Value& result, std::string& error);
    bool bindTyped(const std::string& name, const std::string& signature, void* context,
                   void (*dispatch)(void*, const uint64_t*, uint64_t*), std::string& error);
    bool bind(const std::string& name, int32_t (*fn)(int32_t), std::string& error,
              int32_t (*contextual)(void*, int32_t), void* context);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
