#include "codegen.h"

#include "ParameterNode.h"
#include "ASTVisitor.h"

#include <iostream>


void ParameterNode::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

llvm::Value* ParameterNode::codegen() {
    // 함수의 Parameter는 local변수로 처리
    if (!type) {
        tessera::codegenError() << "Error: Parameter type is null for '" << name << "'" << std::endl;
        return nullptr;
    }

    llvm::Type* paramType = tessera::currentSession().codegen().getLLVMType(type.get());
    if (!paramType) {
        tessera::codegenError() << "Error: Unsupported parameter type '" << type->getName() << "' in parameter '" << name << "'" << std::endl;
        return nullptr;
    }

    auto symbol = tessera::currentSession().codegen().symbolTable.lookup(name);
    if (!symbol) {
        tessera::codegenError() << "Error: Symbol not found for parameter '" << name << "'" << std::endl;
        return nullptr;
    }

    return symbol ? symbol->value : nullptr;
}