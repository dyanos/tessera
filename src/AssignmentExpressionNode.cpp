#include "codegen.h"
#include "fixed_integer_ir.h"
#include "type_checker.h"
#include "AssignmentExpressionNode.h"
#include "ASTVisitor.h"
#include "IdentifierNode.h"
#include "ArrayAccessNode.h"
#include "AccessFieldNode.h"
#include "type_utils.h"
#include "dict_support.h"

#include <iostream>
#include <llvm/IR/DataLayout.h>

void AssignmentExpressionNode::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

llvm::Value* AssignmentExpressionNode::codegen() {
    if (rebindsStackTensor) {
        auto& cg = tessera::currentSession().codegen();
        auto* target = cg.symbolTable.lookup(static_cast<IdentifierNode*>(left.get())->value);
        auto* tensor = right->codegen();
        if (!tensor || !target || !target->isMutable || !target->value) {
            cg.reportError("Cannot reassign a stack Tensor");
            return nullptr;
        }
        cg.builder.CreateStore(tensor, target->value);
        return cg.builder.getInt32(0);
    }
    if (isNamedArgument) {
        // Every named argument is rewritten into a positional one before code generation; one left
        // here belongs to a call whose parameters were never matched.
        tessera::currentSession().codegen().error("named argument '",
            dynamic_cast<IdentifierNode*>(left.get()) ? static_cast<IdentifierNode*>(left.get())->value : std::string("?"),
            "' could not be matched to a parameter",
            line > 0 ? " (line " + std::to_string(line) + ")" : std::string());
        return nullptr;
    }
    // `d[key] = value` (and `d[key] op= value`) stores into a dictionary; the left side is not an
    // address, so it must not be evaluated as a read (which would raise KeyError for a new key).
    if (auto* access = dynamic_cast<ArrayAccessNode*>(left.get())) {
        auto containerType = access->array ? access->array->getType() : nullptr;
        if (isDictType(containerType.get())) {
            ASTNode* key = access->index ? access->index.get()
                : (!access->indices.empty() && access->indices[0] ? access->indices[0]->index.get() : nullptr);
            if (!key) return nullptr;
            return codegenDictSet(access->array.get(), key, right.get(), op);
        }
        if (access->hasSlice()) {
            llvm::Value* rightValue = right->codegen();
            if (!rightValue) {
                tessera::codegenError() << "Error: Assignment failed" << std::endl;
                return nullptr;
            }
            auto rightType = right->getType();
            llvm::Value* assigned = access->codegenSliceAssign(rightValue, rightType.get());
            tessera::currentSession().codegen().dropTemporary(rightValue);
            return assigned;
        }
    }
    llvm::Value* leftValue = left->codegen();
    llvm::Value* rightValue = right->codegen();
    if (!leftValue || !rightValue) {
        tessera::codegenError() << "Error: Assignment failed" << std::endl;
        return nullptr;
    }

    llvm::Value* targetPtr = leftValue;
    if (op == "<-") {
        auto& cg = tessera::currentSession().codegen();
        auto sourceType = right->getType();
        if (sourceType && !typeIsCopy(sourceType.get()) && sourceType->getKind() != Type::Kind::BOX) {
            cg.noteMoved(rightValue);
            if (auto* id = dynamic_cast<IdentifierNode*>(right.get())) {
                if (auto* symbol = cg.symbolTable.lookup(id->value)) cg.noteMoved(symbol->value);
            }
        }
    }
    if (auto* id = dynamic_cast<IdentifierNode*>(left.get())) {
        auto symbolOpt = tessera::currentSession().codegen().symbolTable.lookup(id->value);
        if (!symbolOpt || !symbolOpt->value) {
            tessera::codegenError() << "Error: Invalid assignment target" << std::endl;
            return nullptr;
        }
        targetPtr = symbolOpt->value;
        // A Nat variable holds its handle in a slot: promote an integer RHS to a handle and store it.
        if (symbolOpt->type && symbolOpt->type->getName() == "Nat" &&
            symbolOpt->value && llvm::isa<llvm::AllocaInst>(symbolOpt->value)) {
            rightValue = coerceToNat(rightValue, symbolOpt->type.get(), right.get());
            if (rightValue && rightValue->getType()->isPointerTy()) {
                auto& cg = tessera::currentSession().codegen();
                rightValue = cg.takeOwnedString(rightValue);
                llvm::Value* previous = cg.builder.CreateLoad(rightValue->getType(), symbolOpt->value, "nat.previous");
                cg.builder.CreateStore(rightValue, symbolOpt->value);
                cg.releaseString(previous);
                return rightValue;
            }
            tessera::codegenError() << "Type error: Assignment value for Nat variable '" << id->value << "' is not a Nat" << std::endl;
            return nullptr;
        }
        if (isStructClassType(symbolOpt->type.get())) {
            llvm::Type* targetType = tessera::currentSession().codegen().getLLVMType(symbolOpt->type.get());
            rightValue = coerceValueToLLVMType(rightValue, targetType);
            if (!rightValue || rightValue->getType() != targetType) {
                tessera::codegenError() << "Type error: Assignment value does not match struct variable '" << id->value << "'" << std::endl;
                return nullptr;
            }
        }
    }
    else if (auto* access = dynamic_cast<ArrayAccessNode*>(left.get())) {
        // A colon section on the left (`t[:] = v`, `t[i:j] = v`) assigns the whole section -- a scalar
        // broadcast to every element, or an element-wise copy from another tensor (Fortran `:`).
        if (access->hasSlice()) {
            auto rightType = right ? right->getType() : nullptr;
            llvm::Value* assigned = access->codegenSliceAssign(rightValue, rightType.get());
            if (!assigned) {
                return nullptr;
            }
            return assigned;
        }
        targetPtr = access->codegenElementPointer();
        if (!targetPtr) {
            tessera::codegenError() << "Error: Invalid array assignment target" << std::endl;
            return nullptr;
        }
    }
    else if (auto* field = dynamic_cast<AccessFieldNode*>(left.get())) {
        targetPtr = field->codegenFieldPointer();
        if (!targetPtr) {
            tessera::codegenError() << "Error: Invalid field assignment target" << std::endl;
            return nullptr;
        }
    }

    if (!targetPtr->getType()->isPointerTy()) {
        tessera::codegenError() << "Error: Left-hand side of assignment is not assignable" << std::endl;
        return nullptr;
    }

    // Move-assignment `target <- source` between owned box variables copies the source box's payload
    // into the target box. Both allocations stay valid and are each freed once at scope exit, and the
    // type checker has already marked `source` moved. The generic store below would instead write the
    // source *pointer* (pointer-sized) into the target box's payload-sized allocation — an overflow
    // that corrupts the heap and hangs the allocator on the next free (e.g. `box Int`/empty classes).
    if (op == "<-") {
        auto boxNodeType = left->getType();
        if (boxNodeType && boxNodeType->getKind() == Type::Kind::BOX &&
            leftValue->getType()->isPointerTy() && rightValue->getType()->isPointerTy()) {
            auto& cg = tessera::currentSession().codegen();
            auto* boxType = dynamic_cast<BoxType*>(boxNodeType.get());
            llvm::Type* payloadType =
                boxType && boxType->baseType ? cg.getLLVMType(boxType->baseType.get()) : nullptr;
            if (payloadType) {
                uint64_t size = cg.module->getDataLayout().getTypeAllocSize(payloadType);
                if (size > 0) {
                    cg.builder.CreateMemCpy(leftValue, llvm::MaybeAlign(), rightValue,
                                            llvm::MaybeAlign(), size);
                }
                return leftValue;
            }
        }
    }

    llvm::Type* targetType = tessera::currentSession().codegen().getLLVMType(left->getType().get());
    if (auto leftType = left->getType(); leftType && leftType->getKind() == Type::Kind::ARRAY) {
        targetType = llvm::PointerType::getUnqual(tessera::currentSession().codegen().context);
    }
    if (auto leftType = left->getType(); leftType && leftType->getKind() == Type::Kind::CLASS && !isStructClassType(leftType.get())) {
        targetType = getABIStorageType(leftType.get());
    }
    // Tensor elements are stored as doubles whatever the declared element type.
    if (auto* access = dynamic_cast<ArrayAccessNode*>(left.get())) {
        auto container = access->array ? access->array->getType() : nullptr;
        if (container && container->getName() == "Tensor" && targetType && !targetType->isDoubleTy() &&
            (targetType->isIntegerTy() || targetType->isFloatTy())) {
            targetType = llvm::Type::getDoubleTy(tessera::currentSession().codegen().context);
        }
    }
    rightValue = coerceValueToLLVMType(rightValue, targetType);
    if (!rightValue || !targetType || rightValue->getType() != targetType) {
        tessera::codegenError() << "Type error: Assignment value does not match its target type" << std::endl;
        return nullptr;
    }

    if (op == "+=" || op == "-=" || op == "*=" || op == "/=" || op == "%=") {
        llvm::Value* oldValue = tessera::currentSession().codegen().builder.CreateLoad(targetType, targetPtr, "assign.old");
        if (targetType->isFloatingPointTy()) {
            if (op == "+=") rightValue = tessera::currentSession().codegen().builder.CreateFAdd(oldValue, rightValue, "assign.next");
            else if (op == "-=") rightValue = tessera::currentSession().codegen().builder.CreateFSub(oldValue, rightValue, "assign.next");
            else if (op == "*=") rightValue = tessera::currentSession().codegen().builder.CreateFMul(oldValue, rightValue, "assign.next");
            else if (op == "/=") rightValue = tessera::currentSession().codegen().builder.CreateFDiv(oldValue, rightValue, "assign.next");
            else {
                tessera::codegenError() << "Type error: Remainder assignment is not supported for floating-point values" << std::endl;
                return nullptr;
            }
        } else if (op == "+=") rightValue = tessera::currentSession().codegen().builder.CreateAdd(oldValue, rightValue, "assign.next");
        else if (op == "-=") rightValue = tessera::currentSession().codegen().builder.CreateSub(oldValue, rightValue, "assign.next");
        else if (op == "*=") rightValue = tessera::currentSession().codegen().builder.CreateMul(oldValue, rightValue, "assign.next");
        else if (auto t = left->getType(); t && fixedIntegerWidth(t->getName()))
            rightValue = fixedIntegerDivRem(tessera::currentSession().codegen(), oldValue, rightValue, isUnsignedInteger(t->getName()), op == "%=");
        else if (op == "/=") rightValue = tessera::currentSession().codegen().builder.CreateSDiv(oldValue, rightValue, "assign.next");
        else rightValue = tessera::currentSession().codegen().builder.CreateSRem(oldValue, rightValue, "assign.next");
    }
    if (op == "<<=" || op == ">>=" || op == "&=" || op == "|=" || op == "^=") {
        auto& builder = tessera::currentSession().codegen().builder;
        if (!targetType->isIntegerTy()) {
            tessera::currentSession().codegen().error("operator '" + op + "' needs an integer target");
            return nullptr;
        }
        llvm::Value* oldValue = builder.CreateLoad(targetType, targetPtr, "assign.old");
        if (op == "<<=") rightValue = builder.CreateShl(oldValue, rightValue, "assign.next");
        else if (op == ">>=" && isUnsignedInteger(left->getType()->getName())) rightValue = builder.CreateLShr(oldValue, rightValue);
        else if (op == ">>=") rightValue = builder.CreateAShr(oldValue, rightValue, "assign.next");
        else if (op == "&=") rightValue = builder.CreateAnd(oldValue, rightValue, "assign.next");
        else if (op == "|=") rightValue = builder.CreateOr(oldValue, rightValue, "assign.next");
        else rightValue = builder.CreateXor(oldValue, rightValue, "assign.next");
    }
    if ((op == "=" || op == "<-") && targetType->isPointerTy()) {
        auto& cg = tessera::currentSession().codegen();
        bool fieldTarget = dynamic_cast<AccessFieldNode*>(left.get()) != nullptr;
        bool stringLocal = false;
        if (auto* id = dynamic_cast<IdentifierNode*>(left.get())) {
            Symbol* symbol = cg.symbolTable.lookup(id->value);
            fieldTarget = symbol && symbol->symbolType == SymbolType::FIELD;
            stringLocal = symbol && !fieldTarget && symbol->value &&
                (llvm::isa<llvm::AllocaInst>(symbol->value) || (cg.repl && llvm::isa<llvm::GlobalVariable>(symbol->value)));
        }
        auto fieldType = left->getType();
        if (!fieldType || !cg.isRefcountedType(fieldType.get())) rightValue = cg.takeOwned(rightValue, fieldType.get());
        const bool arrayTarget = fieldType && (fieldType->getKind() == Type::Kind::ARRAY ||
            (fieldType->getKind() == Type::Kind::GENERIC && (fieldType->getName() == "Array" || fieldType->getName() == "Vector")));
        if (arrayTarget && cg.stackArrayBase(rightValue)) {
            rightValue = cg.copyStackBufferToHeap(rightValue);
            if (cg.arrayDropFunction(fieldType.get())) cg.trackArrayElements(rightValue, cg.arrayLength(rightValue));
        }
        if (arrayTarget && dynamic_cast<IdentifierNode*>(left.get()) && !fieldTarget) {
            auto* slot = llvm::dyn_cast<llvm::AllocaInst>(targetPtr);
            if (!slot || !slot->getAllocatedType()->isPointerTy() || !cg.hasDropFlag(slot)) {
                cg.reportError("Cannot rebind an array without an owning slot");
                return nullptr;
            }
            auto* previous = cg.builder.CreateLoad(targetType, targetPtr, "array.previous");
            auto* flag = cg.dropFlagInCurrentFunction(slot);
            auto* live = cg.builder.CreateLoad(cg.builder.getInt1Ty(), flag);
            cg.builder.CreateStore(rightValue, targetPtr);
            cg.builder.CreateStore(cg.builder.getTrue(), flag);
            cg.emitOwnedValueDrop(cg.builder.CreateSelect(live, previous, llvm::Constant::getNullValue(targetType)), fieldType.get());
            return rightValue;
        }
        if (stringLocal && fieldType && fieldType->getKind() == Type::Kind::GENERIC &&
            (fieldType->getName() == "Dict" || fieldType->getName() == "Set") && isStrictOwnership()) {
            llvm::Value* previous = cg.builder.CreateLoad(targetType, targetPtr, "dict.previous");
            cg.builder.CreateStore(rightValue, targetPtr);
            cg.builder.CreateCall(cg.dictFreeFunction(), { previous });
            return rightValue;
        }
        if (stringLocal && fieldType && fieldType->getName() == "Tensor" && isStrictOwnership()) {
            llvm::Value* previous = cg.builder.CreateLoad(targetType, targetPtr, "tensor.previous");
            cg.builder.CreateStore(rightValue, targetPtr);
            CodeGenerator::clearFreshTensor(rightValue);
            cg.dropTensorValue(previous);
            return rightValue;
        }
        if (stringLocal && fieldType && fieldType->getKind() == Type::Kind::CLASS && !typeIsCopy(fieldType.get()) &&
            !isStructClassType(fieldType.get()) && isStrictOwnership()) {
            llvm::Value* previous = cg.builder.CreateLoad(targetType, targetPtr, "object.previous");
            cg.builder.CreateStore(rightValue, targetPtr);
            if (llvm::Function* drop = cg.classDropFunction(fieldType.get())) cg.builder.CreateCall(drop, { previous });
            return rightValue;
        }
        bool arrayElementTarget = false;
        if (auto* access = dynamic_cast<ArrayAccessNode*>(left.get())) {
            auto container = access->array ? access->array->getType() : nullptr;
            const Type* base = container.get();
            if (auto* borrowed = dynamic_cast<const BorrowType*>(base)) base = borrowed->baseType.get();
            arrayElementTarget = base && (base->getKind() == Type::Kind::ARRAY ||
                (base->getKind() == Type::Kind::GENERIC && base->getName() == "Array"));
        }
        if (fieldType && cg.isRefcountedType(fieldType.get())) {
            rightValue = cg.takeOwnedString(rightValue);
            if (fieldTarget || stringLocal || arrayElementTarget) {
                llvm::Value* previous = cg.builder.CreateLoad(targetType, targetPtr, "string.previous");
                cg.builder.CreateStore(rightValue, targetPtr);
                cg.releaseString(previous);
                return rightValue;
            }
            cg.builder.CreateStore(rightValue, targetPtr);
            return rightValue;
        }
        if ((fieldTarget || arrayElementTarget) && fieldType && !typeIsCopy(fieldType.get())) {
            rightValue = cg.copyStackBufferToHeap(rightValue);
            llvm::Value* previous = cg.builder.CreateLoad(targetType, targetPtr, "field.previous");
            cg.builder.CreateStore(rightValue, targetPtr);
            cg.emitOwnedValueDrop(previous, fieldType.get());
            CodeGenerator::clearFreshTensor(rightValue);
            return rightValue;
        }
    }
    if (op == "=" || op == "<-") {
        auto& cg = tessera::currentSession().codegen();
        auto assignedType = left->getType();
        if (cg.structHoldsCounted(assignedType.get())) {
            cg.takeOwned(rightValue, assignedType.get());
            cg.emitStructCount(targetPtr, assignedType.get(), false);
        }
    }
    tessera::currentSession().codegen().builder.CreateStore(rightValue, targetPtr);
    CodeGenerator::clearFreshTensor(rightValue);
    return rightValue;
}

std::unique_ptr<Type> AssignmentExpressionNode::getType() {
    if (rebindsStackTensor) return std::make_unique<BasicType>("Unit");
    return left ? left->getType() : std::make_unique<UnknownType>();
}
