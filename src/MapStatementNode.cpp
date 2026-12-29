#include "codegen.h"
#include "MapStatementNode.h"
#include "ASTVisitor.h"
#include "ArrayLiteralNode.h"
#include "array_methods.h"
#include "AccessFieldNode.h"
#include "IdentifierNode.h"
#include "type_utils.h"
#include "type_checker.h"

#include <iostream>
#include <llvm/IR/Function.h>
#include <llvm/IR/Constants.h>

namespace array_methods {
const Type* element(const Type* type) {
    if (auto* a = dynamic_cast<const ArrayType*>(type)) return a->elementType.get();
    auto* g = dynamic_cast<const GenericType*>(type);
    if (g && g->getName() == "Array" && g->typeArguments.size() == 1) return g->typeArguments[0].get();
    return nullptr;
}

bool isFlattenProperty(ASTNode* node) {
    auto* access = dynamic_cast<AccessFieldNode*>(node);
    auto* field = access ? dynamic_cast<IdentifierNode*>(access->field.get()) : nullptr;
    return field && field->value == "flatten" && access->base && element(stripBorrow(access->base->getType()).get());
}

std::unique_ptr<Type> arrayOf(const Type* item) {
    std::vector<std::unique_ptr<Type>> args;
    args.push_back(const_cast<Type*>(item)->clone());
    std::unique_ptr<Type> base = std::make_unique<ClassType>("Array");
    return std::make_unique<GenericType>(base, args);
}

std::unique_ptr<Type> flattened(const Type* type) {
    auto* item = element(element(type));
    return item ? arrayOf(item) : nullptr;
}

llvm::Value* sourceBuffer(ASTNode& source, const Type* type) {
    auto& cg = tessera::currentSession().codegen();
    auto* data = source.codegen();
    if (data && dynamic_cast<ArrayLiteralNode*>(&source) && cg.stackArrayBase(data)) {
        if (auto* drop = cg.arrayDropFunction(type)) {
            data = cg.copyStackBufferToHeap(data);
            cg.trackArrayElements(data, cg.arrayLength(data));
            cg.registerOwnedTemporary(data, drop);
        }
    }
    return data;
}

llvm::Value* flatten(ASTNode& source) {
    auto& cg = tessera::currentSession().codegen();
    auto type = stripBorrow(source.getType());
    auto* item = element(element(type.get()));
    if (!item || (!item->isStringTy() && (item->getKind() != Type::Kind::BASIC || !typeIsCopy(item)))) {
        cg.reportError("flatten requires an array of scalar or String arrays");
        return nullptr;
    }
    auto* rows = sourceBuffer(source, type.get());
    if (!rows) return nullptr;
    auto* storage = getABIStorageType(item);
    if (!storage || !storage->isSized()) return nullptr;
    const auto width = cg.module->getDataLayout().getTypeAllocSize(storage).getFixedValue();
    auto& b = cg.builder;
    cg.requireSystemNative();
    auto fn = cg.module->getOrInsertFunction("csec_array_flatten", llvm::FunctionType::get(
        b.getPtrTy(), {b.getPtrTy(), b.getInt64Ty(), b.getInt32Ty()}, false));
    auto* result = b.CreateCall(fn, {rows, b.getInt64(width), b.getInt32(item->isStringTy())}, "flatten");
    auto* drop = cg.arrayDropFunction(flattened(type.get()).get());
    cg.registerOwnedTemporary(result, drop ? drop : cg.arrayFreeFunction());
    return result;
}
}

namespace {
std::unique_ptr<Type> mapElementSourceType(const std::unique_ptr<Type>& type) {
    if (!type) return std::make_unique<UnknownType>();
    if (auto* arrType = dynamic_cast<ArrayType*>(type.get())) {
        return arrType->elementType ? arrType->elementType->clone() : std::make_unique<UnknownType>();
    }
    if (auto* genType = dynamic_cast<GenericType*>(type.get())) {
        if (genType->baseType && genType->baseType->getName() == "Array" && !genType->typeArguments.empty()) {
            return genType->typeArguments[0] ? genType->typeArguments[0]->clone() : std::make_unique<UnknownType>();
        }
    }
    return std::make_unique<UnknownType>();
}
}

void MapStatementNode::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

llvm::Value* MapStatementNode::codegen() {
    auto& cg = tessera::currentSession().codegen();
    llvm::Function* function = cg.builder.GetInsertBlock()->getParent();

    const bool method = variable == array_methods::parameter;
    auto iterType = stripBorrow(iterableExpr->getType());
    if (!iterType) return nullptr;
    llvm::Value* arrayPtr = method ? array_methods::sourceBuffer(*iterableExpr, iterType.get()) : iterableExpr->codegen();
    if (!arrayPtr) return nullptr;

    // Extract element type and array size
    llvm::Type* elementType = nullptr;
    int arraySize = 0;
    bool sizeKnown = false;

    if (auto* arrType = dynamic_cast<ArrayType*>(iterType.get())) {
        elementType = cg.getLLVMType(arrType->elementType.get());
        arraySize = arrType->size;
        sizeKnown = true;
    } else if (auto* genType = dynamic_cast<GenericType*>(iterType.get())) {
        if (genType->baseType && genType->baseType->getName() == "Array" && !genType->typeArguments.empty()) {
            elementType = cg.getLLVMType(genType->typeArguments[0].get());
            if (iterableExpr && iterableExpr->nodeType == ASTNodeType::ARRAY_LITERAL) {
                auto* arrayLiteral = static_cast<ArrayLiteralNode*>(iterableExpr.get());
                arraySize = static_cast<int>(arrayLiteral->elements.size());
                sizeKnown = true;
            }
        }
    }

    if (array_methods::element(array_methods::element(iterType.get()))) elementType = cg.builder.getPtrTy();

    // Accept both array values and pointers-to-array by decaying to element pointer.
    if (auto* llvmArrayTy = llvm::dyn_cast<llvm::ArrayType>(arrayPtr->getType())) {
        if (!elementType) {
            elementType = llvmArrayTy->getElementType();
        }
        if (!sizeKnown) {
            arraySize = static_cast<int>(llvmArrayTy->getNumElements());
            sizeKnown = true;
        }
        llvm::Value* tmpArray = cg.builder.CreateAlloca(llvmArrayTy, nullptr, "map_arr_tmp");
        cg.builder.CreateStore(arrayPtr, tmpArray);
        llvm::Value* zero = cg.builder.getInt32(0);
        arrayPtr = cg.builder.CreateInBoundsGEP(llvmArrayTy, tmpArray, { zero, zero }, "map_arr_decay");
    }
    else if (arrayPtr->getType()->isPointerTy() && elementType && sizeKnown) {
        auto* llvmArrayTy = llvm::ArrayType::get(elementType, arraySize);
        llvm::Value* zero = cg.builder.getInt32(0);
        arrayPtr = cg.builder.CreateInBoundsGEP(llvmArrayTy, arrayPtr, { zero, zero }, "map_arr_decay");
    }

    if (!elementType || !arrayPtr->getType()->isPointerTy() || arraySize < 0) {
        tessera::codegenError() << "Error: Cannot determine array element type or size for map" << std::endl;
        return nullptr;
    }

    llvm::Value* length = cg.builder.getInt32(arraySize);
    if (!sizeKnown) length = cg.builder.CreateTrunc(cg.arrayLength(arrayPtr), cg.builder.getInt32Ty());

    // Allocate loop counter and element variable before the loop
    llvm::Value* counterPtr = cg.createEntryAlloca(cg.builder.getInt32Ty(), "map_i");
    cg.builder.CreateStore(cg.builder.getInt32(0), counterPtr);
    llvm::Value* varPtr = cg.createEntryAlloca(elementType, variable + "_ptr");

    // Bind loop variable in scope (once, outside loop)
    cg.symbolTable.enterScope();
    std::unique_ptr<Type> varType;
    varType = mapElementSourceType(iterType);
    cg.symbolTable.addSymbol(variable, std::make_unique<Symbol>(
        variable, std::move(varType), varPtr, false, SymbolType::VARIABLE));

    // Determine result element type after loop variable binding (supports T -> U map)
    auto bodyType = body->getType();
    llvm::Type* resultElementType = bodyType ? cg.getLLVMType(bodyType.get()) : nullptr;
    if (!resultElementType) {
        tessera::codegenError() << "Type error: Cannot determine map result element type" << std::endl;
        cg.symbolTable.exitScope();
        return nullptr;
    }

    if (method && array_methods::element(bodyType.get())) resultElementType = cg.builder.getPtrTy();
    auto storage = method ? CodeGenerator::ArrayStorage::Heap : CodeGenerator::ArrayStorage::Stack;
    llvm::Value* resultPtr = cg.allocateArray(resultElementType, length, storage, "mapresult");
    if (method) {
        auto resultType = array_methods::arrayOf(bodyType.get());
        auto* drop = cg.arrayDropFunction(resultType.get());
        if (drop) cg.trackArrayElements(resultPtr, length);
        cg.registerOwnedTemporary(resultPtr, drop ? drop : cg.arrayFreeFunction());
    }

    llvm::BasicBlock* condBB = llvm::BasicBlock::Create(cg.context, "mapcond", function);
    llvm::BasicBlock* bodyBB = llvm::BasicBlock::Create(cg.context, "mapbody", function);
    llvm::BasicBlock* afterBB = llvm::BasicBlock::Create(cg.context, "aftermap", function);

    cg.builder.CreateBr(condBB);

    // Condition
    cg.builder.SetInsertPoint(condBB);
    llvm::Value* counter = cg.builder.CreateLoad(cg.builder.getInt32Ty(), counterPtr, "i");
    llvm::Value* cond = cg.builder.CreateICmpSLT(counter, length, "mapcmp");
    cg.builder.CreateCondBr(cond, bodyBB, afterBB);

    // Body
    cg.builder.SetInsertPoint(bodyBB);
    llvm::Value* idx = cg.builder.CreateLoad(cg.builder.getInt32Ty(), counterPtr, "idx");

    // Load current element and store into loop variable
    llvm::Value* elemPtr = cg.builder.CreateGEP(elementType, arrayPtr, idx, "elemptr");
    llvm::Value* elemValue = cg.builder.CreateLoad(elementType, elemPtr, "elem");
    if (array_methods::element(array_methods::element(iterType.get()))) {
        cg.symbolTable.lookup(variable)->value = elemValue;
    } else {
        cg.builder.CreateStore(elemValue, varPtr);
    }

    // Evaluate body
    if (method) cg.enterTemporaryFrame();
    llvm::Value* bodyResult = body->codegen();
    if (method && !bodyResult) cg.exitTemporaryFrame();
    if (!bodyResult) {
        tessera::codegenError() << "Error: map body evaluation failed" << std::endl;
        cg.symbolTable.exitScope();
        return nullptr;
    }

    // Store result
    if (method) {
        if (cg.stackArrayBase(bodyResult)) {
            bodyResult = cg.copyStackBufferToHeap(bodyResult);
            if (cg.arrayDropFunction(bodyType.get())) cg.trackArrayElements(bodyResult, cg.arrayLength(bodyResult));
        }
        bodyResult = cg.takeOwned(bodyResult, bodyType.get());
        cg.exitTemporaryFrame();
    }
    if (bodyResult->getType()->isPointerTy() && !resultElementType->isPointerTy()) {
        bodyResult = cg.builder.CreateLoad(resultElementType, bodyResult, "map_body_load");
    }
    if (bodyResult->getType() != resultElementType) {
        tessera::codegenError() << "Type error: map body result type mismatch" << std::endl;
        cg.symbolTable.exitScope();
        return nullptr;
    }
    llvm::Value* resultElemPtr = cg.builder.CreateGEP(resultElementType, resultPtr, idx, "resultptr");
    cg.builder.CreateStore(bodyResult, resultElemPtr);

    // Increment counter
    llvm::Value* nextIdx = cg.builder.CreateAdd(idx, cg.builder.getInt32(1), "next_i");
    cg.builder.CreateStore(nextIdx, counterPtr);
    cg.builder.CreateBr(condBB);

    // After
    cg.builder.SetInsertPoint(afterBB);
    cg.symbolTable.exitScope();

    // Record the result length so a downstream collection op can iterate the right count even
    // though the bare pointer carries none. `map` preserves the source length.
    cg.arrayRuntimeLength[resultPtr] = length;

    return resultPtr;
}
