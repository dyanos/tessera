#include "codegen.h"
#include "ArrayCreationNode.h"
#include "ASTVisitor.h"

#include <iostream>
#include <llvm/IR/Function.h>
#include <llvm/IR/Constants.h>

void ArrayCreationNode::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

llvm::Value* ArrayCreationNode::codegen() {
    // 요소 타입의 LLVM 타입 가져오기
    llvm::Type* elementType = tessera::currentSession().codegen().getLLVMType(arrayType->typeArguments[0].get());
    if (!elementType) {
        tessera::codegenError() << "Error: Invalid array element type" << std::endl;
        return nullptr;
    }

    // 배열 크기 결정
    llvm::Value* arraySize = tessera::currentSession().codegen().builder.getInt32(elements.size());

    llvm::Value* arrayPtr = tessera::currentSession().codegen().allocateArray(
        elementType, arraySize, CodeGenerator::ArrayStorage::Heap, "malloccall");

    // 배열 요소 초기화
    for (size_t i = 0; i < elements.size(); ++i) {
        llvm::Value* elemValue = elements[i]->codegen();
        if (!elemValue) {
            return nullptr;
        }
        llvm::Value* index = llvm::ConstantInt::get(tessera::currentSession().codegen().builder.getInt32Ty(), i);
        llvm::Value* elemPtr = tessera::currentSession().codegen().builder.CreateGEP(elementType, arrayPtr, index);
        tessera::currentSession().codegen().builder.CreateStore(elemValue, elemPtr);
    }

    return arrayPtr;
}
