#pragma once

#include <functional>
#include <string>
#include <vector>

class ASTNode;

namespace macros {

using RuntimeSymbol = std::function<void*(const std::string&)>;

std::vector<std::string>& procModulePaths();
void releaseProcModules();

bool loadProcModule(const std::string& irPath, const RuntimeSymbol& runtimeSymbol, std::string& error);

std::string procWrapperSource(ASTNode* program, std::string& error);

}
