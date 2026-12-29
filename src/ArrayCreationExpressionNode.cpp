#include "codegen.h"
#include "ArrayCreationExpressionNode.h"
#include "ASTVisitor.h"

#include <iostream>
#include "utils.h"
#include "type_utils.h"

void ArrayCreationExpressionNode::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

llvm::Value* IntRangeNode::codegen() {
    auto& cg = tessera::currentSession().codegen();
    auto* first = sizes[0]->codegen();
    auto* last = sizes[1]->codegen();
    auto* i32 = cg.builder.getInt32Ty();
    if (!first || !last || first->getType() != i32 || last->getType() != i32) {
        cg.reportError("Range bounds must be Int");
        return nullptr;
    }
    cg.requireSystemNative();
    auto fn = cg.module->getOrInsertFunction("csec_int_range",
        llvm::FunctionType::get(llvm::PointerType::getUnqual(cg.context), {i32, i32}, false));
    auto* result = cg.builder.CreateCall(fn, {first, last}, "range");
    cg.registerOwnedTemporary(result, cg.arrayFreeFunction());
    return result;
}

llvm::Value* ArrayCreationExpressionNode::codegen() {
    // sizes로 배열 크기를 받아서 처리하는데 이들은 4차원이 최대이므로, 이들을 곱한다.
    auto& cg = tessera::currentSession().codegen();
    llvm::Value* array_size = sizes.empty() ? cg.builder.getInt32(0) : sizes.front()->codegen();
    for (size_t i = 1; i < sizes.size(); ++i) {
        array_size = cg.builder.CreateMul(array_size, sizes[i]->codegen());
    }

    auto* i64Ty = llvm::Type::getInt64Ty(cg.context);

    // Arrays are heap allocated, not stack allocated, so a `new T[n]` value can escape the
    // function that created it (for example by being returned). A stack `alloca` would leave the
    // caller holding a pointer into a freed frame.
    auto heapAllocate = [&](llvm::Type* elementType) -> llvm::Value* {
        llvm::Value* count = cg.builder.CreateZExtOrTrunc(array_size, i64Ty, "array.count");
        return cg.allocateArray(elementType, count, CodeGenerator::ArrayStorage::Heap, typeName);
    };

    // primitive type인지, class type인지 확인, template type인지 확인
    if (isPrimitiveType(typeName)) {
		BasicType basicType(typeName);
        llvm::Type* type = cg.getLLVMType(&basicType);
        llvm::Value* memory = heapAllocate(type);
        if (memory && type && type->isPointerTy() && cg.isRefcountedType(&basicType)) {
            llvm::Value* count = cg.builder.CreateZExtOrTrunc(array_size, i64Ty, "array.count");
            llvm::Value* bytes = cg.builder.CreateMul(
                count, llvm::ConstantInt::get(i64Ty, cg.module->getDataLayout().getTypeAllocSize(type)), "array.bytes");
            cg.builder.CreateMemSet(memory, cg.builder.getInt8(0), bytes, llvm::MaybeAlign(8));
            cg.trackArrayElements(memory, count);
        }
        return memory;
    }

    // Template Class인지 확인은 나중에 코드 추가되면...

    // 클래스 심볼 찾기
    auto classSymbolOpt = tessera::currentSession().codegen().symbolTable.lookupClass(typeName);
    if (!classSymbolOpt) {
        tessera::codegenError() << "Error: Class '" << typeName << "' not found" << std::endl;
        return nullptr;
    }

    ClassType element(typeName);
    auto* storage = getABIStorageType(&element);
    if (!storage || !storage->isSized()) return nullptr;
    auto* allocatedMemory = heapAllocate(storage);
    auto* count = cg.builder.CreateZExtOrTrunc(array_size, i64Ty, "array.count");
    auto* bytes = cg.builder.CreateMul(count, cg.builder.getInt64(cg.module->getDataLayout().getTypeAllocSize(storage)));
    cg.builder.CreateMemSet(allocatedMemory, cg.builder.getInt8(0), bytes, llvm::MaybeAlign(8));
    if (cg.arrayDropFunction(getType().get())) cg.trackArrayElements(allocatedMemory, count);
    return allocatedMemory;
}

std::unique_ptr<Type> ArrayCreationExpressionNode::getType() {
    std::vector<std::unique_ptr<Type>> typeArgs;
    if (isPrimitiveType(typeName)) typeArgs.push_back(std::make_unique<BasicType>(typeName));
    else typeArgs.push_back(std::make_unique<ClassType>(typeName));
    std::unique_ptr<Type> baseType = std::make_unique<ClassType>("Array");
    return std::make_unique<GenericType>(baseType, typeArgs);
}
