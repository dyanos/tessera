#pragma once

#include "ast.h"
#include <functional>

class CodeGenerator;
class PatternNode;
namespace llvm { class BasicBlock; }

namespace match_detail {
using ValueRef = std::function<std::unique_ptr<ASTNode>()>;
bool emitPatternTest(CodeGenerator&, PatternNode&, const ValueRef&, llvm::BasicBlock*);
bool emitPayloadTests(CodeGenerator&, PatternNode&, const ValueRef&, llvm::BasicBlock*);
void emitPatternBindings(PatternNode&, const ValueRef&);
}
