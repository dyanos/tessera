#pragma once

#include <functional>
#include <string>

namespace llvm { class TargetMachine; }

int runRepl(llvm::TargetMachine& target, const std::function<void*(const std::string&)>& resolve);
