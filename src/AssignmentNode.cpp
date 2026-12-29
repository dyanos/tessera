#include "codegen.h"
#include "AssignmentNode.h"
#include "ASTVisitor.h"
#include "type_utils.h"

#include <iostream>


void AssignmentNode::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

llvm::Value* AssignmentNode::codegen() {
    // C/C++의 '=' 연산자는 오른쪽 값을 왼쪽에 대입하는 연산자이다.
    // 왼쪽 값은 변수이어야 한다.
    // 오른쪽 값은 변수이거나 메서드 호출 결과이어야 한다.
    auto symbolOpt = tessera::currentSession().codegen().symbolTable.lookup(name);
    if (!symbolOpt) {
        tessera::codegenError() << "Undefined variable: " << name << std::endl;
        return nullptr;
    }

    auto* symbol = symbolOpt;
    if (!symbol->isMutable) {
        tessera::codegenError() << "Cannot assign to immutable variable: " << name << std::endl;
        return nullptr;
    }

    llvm::Value* exprValue = expression->codegen();
    if (!exprValue) {
        return nullptr;
    }

    if (isStructClassType(symbol->type.get())) {
        llvm::Type* targetType = tessera::currentSession().codegen().getLLVMType(symbol->type.get());
        exprValue = coerceValueToLLVMType(exprValue, targetType);
        if (!exprValue || exprValue->getType() != targetType) {
            tessera::codegenError() << "Type error: Assignment value does not match struct variable '" << name << "'" << std::endl;
            return nullptr;
        }
    }

    auto& cg = tessera::currentSession().codegen();
    if (symbol->type && symbol->type->getName() == "String" &&
        (llvm::isa<llvm::AllocaInst>(symbol->value) || (cg.repl && llvm::isa<llvm::GlobalVariable>(symbol->value))) &&
        exprValue->getType()->isPointerTy()) {
        exprValue = cg.takeOwnedString(exprValue);
        llvm::Value* previous = cg.builder.CreateLoad(exprValue->getType(), symbol->value, name + ".previous");
        cg.builder.CreateStore(exprValue, symbol->value);
        cg.releaseString(previous);
        return exprValue;
    }
    if (exprValue->getType()->isPointerTy()) exprValue = cg.takeOwned(exprValue, symbol->type.get());
    if (cg.structHoldsCounted(symbol->type.get()) && !exprValue->getType()->isPointerTy()) {
        cg.takeOwned(exprValue, symbol->type.get());
        cg.emitStructCount(symbol->value, symbol->type.get(), false);
    }
    tessera::currentSession().codegen().builder.CreateStore(exprValue, symbol->value);
    CodeGenerator::clearFreshTensor(exprValue);

    return exprValue;
}
