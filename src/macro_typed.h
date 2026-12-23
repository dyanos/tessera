#pragma once

#include "token.h"
#include <string>
#include <vector>

namespace macros {

struct TypedDefinition {
    std::vector<std::string> parameters;
    std::string result;
    std::vector<Token> body;
};

const TypedDefinition* findTyped(const std::string& name);
bool registerTypedModule(const std::string& source);

}
