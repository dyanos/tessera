#include "codegen.h"
#include "ArrayAccessNode.h"
#include "ASTVisitor.h"
#include "TensorRuntime.h"
#include "type_utils.h"

#include <iostream>
#include <vector>

namespace {
// A nested array element (`Array[Array[T]]` / `ArrayType` of arrays) is stored as a pointer to its
// element buffer, not inline. When indexing through such an intermediate level, the value loaded is
// that pointer, so the load/GEP type must be an opaque pointer rather than `getLLVMType`'s inline
// `[N x T]` aggregate — otherwise the next index GEPs on a non-pointer aggregate and asserts.
bool elementIsArrayLike(const Type* type) {
    if (!type) return false;
    if (dynamic_cast<const ArrayType*>(type) != nullptr) return true;
    if (type->getKind() == Type::Kind::GENERIC && type->getName() == "Array") return true;
    return false;
}

llvm::Value* toTensorIndex(CodeGenerator& cg, llvm::Value* value) {
    if (!value) return nullptr;
    auto* i64Ty = llvm::Type::getInt64Ty(cg.context);
    if (value->getType() == i64Ty) return value;
    if (value->getType()->isIntegerTy()) {
        unsigned bits = value->getType()->getIntegerBitWidth();
        if (bits < 64) return cg.builder.CreateSExt(value, i64Ty, "tensor.index.sext");
        if (bits > 64) return cg.builder.CreateTrunc(value, i64Ty, "tensor.index.trunc");
    }
    if (value->getType()->isFloatingPointTy()) {
        return cg.builder.CreateFPToSI(value, i64Ty, "tensor.index.fptosi");
    }
    return value;
}
}

void ArrayAccessNode::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

llvm::Value* ArrayAccessNode::codegen() {
    auto& cg = tessera::currentSession().codegen();
    {
        auto containerType = array ? array->getType() : nullptr;
        if (isDictType(containerType.get())) {
            ASTNode* key = index ? index.get()
                : (!indices.empty() && indices[0] ? indices[0]->index.get() : nullptr);
            if (!key) return nullptr;
            return codegenDictGet(array.get(), key);
        }
    }
    llvm::Value* arrayValue = array->codegen();
    if (!arrayValue) {
        return nullptr;
    }

    std::vector<ArrayIndexSpec*> specs;
    for (auto& spec : indices) {
        specs.push_back(spec.get());
    }
    if (specs.empty() && index) {
        auto fallback = std::make_unique<ArrayIndexSpec>();
        fallback->index = index->clone();
        specs.push_back(fallback.get());
        indices.push_back(std::move(fallback));
    }

    auto arrayTypeInfo = stripBorrow(array->getType());
    // `text[i]`: byte i of a String, read with a single load (no call, no scan), so byte loops compile
    // to tight machine code. Valid for 0 <= i <= text.length (index text.length is the terminating NUL);
    // other indices are out of bounds, as for a C string.
    if (arrayTypeInfo && arrayTypeInfo->isStringTy() && specs.size() == 1 && specs[0] && !specs[0]->isSlice && specs[0]->index) {
        auto* i8Ty = llvm::Type::getInt8Ty(cg.context);
        auto* ptrTy = llvm::PointerType::getUnqual(cg.context);
        llvm::Value* base = arrayValue;
        if (auto* slot = llvm::dyn_cast<llvm::AllocaInst>(base)) {
            if (slot->getAllocatedType()->isPointerTy()) base = cg.builder.CreateLoad(ptrTy, slot, "str.base");
        }
        llvm::Value* position = specs[0]->index->codegen();
        if (!position) return nullptr;
        position = toTensorIndex(cg, position);
        llvm::Value* address = cg.builder.CreateInBoundsGEP(i8Ty, base, position, "str.byte.ptr");
        return cg.builder.CreateLoad(i8Ty, address, "str.byte");
    }
    if (arrayTypeInfo && TensorRuntime::isTensorTypeName(arrayTypeInfo->getName())) {
        std::vector<bool> isSlice;
        std::vector<llvm::Value*> starts;
        std::vector<llvm::Value*> ends;
        std::vector<llvm::Value*> steps;
        size_t tensorRank = specs.size();
        if (auto* tensorType = dynamic_cast<GenericType*>(arrayTypeInfo.get())) {
            if (tensorType->typeArguments.size() > 1) {
                tensorRank = tensorType->typeArguments.size() - 1;
            }
        }

        if (viewRank) tensorRank = viewRank;
        for (size_t axis = 0; axis < tensorRank; ++axis) {
            auto* spec = axis < specs.size() ? specs[axis] : nullptr;
            if (!spec) {
                isSlice.push_back(true);
                starts.push_back(nullptr);
                ends.push_back(nullptr);
                steps.push_back(nullptr);
                continue;
            }
            isSlice.push_back(spec && spec->isSlice);
            if (spec && spec->isSlice) {
                starts.push_back(spec->start ? toTensorIndex(cg, spec->start->codegen()) : nullptr);
                ends.push_back(spec->end ? toTensorIndex(cg, spec->end->codegen()) : nullptr);
                steps.push_back(spec->step ? toTensorIndex(cg, spec->step->codegen()) : nullptr);
            }
            else {
                llvm::Value* scalarIndex = spec && spec->index ? toTensorIndex(cg, spec->index->codegen()) : nullptr;
                starts.push_back(scalarIndex);
                ends.push_back(nullptr);
                steps.push_back(nullptr);
            }
        }

        llvm::Value* element = viewRank ? TensorRuntime::readView(cg, arrayValue, starts)
            : TensorRuntime::sliceTensor(cg, arrayValue, isSlice, starts, ends, steps, createsView);
        cg.borrowTensors({ arrayValue }, element);
        // Elements are stored as doubles; an element of a Tensor<Int, ...>, Tensor<Long, ...> or
        // Tensor<Float, ...> reads as a value of that type.
        auto* tensorType = dynamic_cast<GenericType*>(arrayTypeInfo.get());
        if (element && element->getType()->isDoubleTy() && tensorType && !tensorType->typeArguments.empty()) {
            const Type* elementType = tensorType->typeArguments[0].get();
            if (elementType && (elementType->isIntegerTy() || elementType->getName() == "Long" ||
                                elementType->isFloatTy())) {
                if (llvm::Type* target = cg.getLLVMType(elementType)) {
                    element = target->isIntegerTy() ? cg.builder.CreateFPToSI(element, target, "tensor.elem.int")
                                                    : cg.builder.CreateFPTrunc(element, target, "tensor.elem.float");
                }
            }
        }
        return element;
    }

    llvm::Value* currentValue = arrayValue;
    std::unique_ptr<Type> currentType = stripBorrow(array->getType());
    for (auto* spec : specs) {
        if (!spec || spec->isSlice) {
            tessera::codegenError() << "Error: Slice syntax is only supported for Tensor values" << std::endl;
            return nullptr;
        }

        llvm::Value* indexValue = spec->index ? spec->index->codegen() : nullptr;
        if (!indexValue) {
            return nullptr;
        }

        std::unique_ptr<Type> elementTypeInfo;
        if (auto* arrayType = dynamic_cast<ArrayType*>(currentType.get())) {
            elementTypeInfo = arrayType->elementType ? arrayType->elementType->clone() : nullptr;
        }
        else if (auto* genericType = dynamic_cast<GenericType*>(currentType.get())) {
            if (genericType->typeArguments.size() == 1 && genericType->typeArguments[0]) {
                elementTypeInfo = genericType->typeArguments[0]->clone();
            }
        }

        if (!elementTypeInfo) {
            elementTypeInfo = getType();
        }

        llvm::Type* elementType = elementIsArrayLike(elementTypeInfo.get())
            ? static_cast<llvm::Type*>(llvm::PointerType::getUnqual(cg.context))
            : getABIStorageType(elementTypeInfo.get());
        if (!elementType) {
            tessera::codegenError() << "Error: Invalid array element type" << std::endl;
            return nullptr;
        }

        llvm::Value* elemPtr = cg.builder.CreateGEP(elementType, currentValue, indexValue, "arrayelem");
        currentValue = cg.builder.CreateLoad(elementType, elemPtr, "arrayload");
        currentType = std::move(elementTypeInfo);
    }

    return currentValue;
}

llvm::Value* ArrayAccessNode::codegenSliceAssign(llvm::Value* rhs, const Type* rhsType) {
    auto& cg = tessera::currentSession().codegen();
    if (!array || !rhs) return nullptr;
    auto arrayType = stripBorrow(array->getType());
    if (!arrayType || !TensorRuntime::isTensorTypeName(arrayType->getName())) {
        tessera::codegenError() << "Error: slice assignment is only supported for Tensor values" << std::endl;
        return nullptr;
    }
    if (indices.size() > 1 && hasSlice()) {
        auto* tensor = array->codegen();
        if (!tensor) return nullptr;
        auto& b = cg.builder;
        auto* word = b.getInt64Ty();
        auto* real = b.getDoubleTy();
        std::vector<bool> slices;
        std::vector<llvm::Value*> starts, ends, steps;
        size_t rank = 0;
        for (const auto& axis : indices) {
            if (!axis || (!axis->isSlice && !axis->index)) return nullptr;
            slices.push_back(axis->isSlice);
            if (axis->isSlice) ++rank;
            auto* first = axis->isSlice ? axis->start.get() : axis->index.get();
            starts.push_back(first ? toTensorIndex(cg, first->codegen()) : nullptr);
            ends.push_back(axis->end ? toTensorIndex(cg, axis->end->codegen()) : nullptr);
            steps.push_back(axis->step ? toTensorIndex(cg, axis->step->codegen()) : nullptr);
            if ((first && !starts.back()) || (axis->end && !ends.back()) || (axis->step && !steps.back()))
                return nullptr;
        }
        auto* view = TensorRuntime::sliceTensor(cg, tensor, slices, starts, ends, steps, true);
        auto* layout = llvm::StructType::get(cg.context, {b.getPtrTy(), word, llvm::ArrayType::get(word, 2 * rank)});
        auto* axes = b.CreateStructGEP(layout, view, 2);
        auto* data = b.CreateLoad(b.getPtrTy(), b.CreateStructGEP(layout, view, 0));
        auto* base = b.CreateLoad(word, b.CreateStructGEP(layout, view, 1));
        if (const auto* borrow = dynamic_cast<const BorrowType*>(rhsType)) rhsType = borrow->baseType.get();
        const bool matrix = rhsType && TensorRuntime::isTensorTypeName(rhsType->getName());
        if (!matrix && !rhs->getType()->isIntegerTy() && !rhs->getType()->isFloatingPointTy()) {
            tessera::codegenError() << "Error: tensor slice assignment requires a numeric value or tensor" << std::endl;
            return nullptr;
        }
        if (matrix) {
            TensorRuntime::tensorFailIf(cg, b.CreateICmpNE(TensorRuntime::loadRank(cg, rhs), b.getInt64(rank)),
                                        "Tensor error: slice assignment rank mismatch");
        }
        auto* dims = matrix ? TensorRuntime::loadDims(cg, rhs) : nullptr;
        auto* source = matrix ? TensorRuntime::loadData(cg, rhs) : nullptr;
        auto* scalar = matrix ? nullptr : TensorRuntime::toDouble(cg, rhs);
        std::vector<llvm::Value*> lengths, strides;
        for (size_t i = 0; i < rank; ++i) {
            auto* length = b.CreateLoad(word, b.CreateGEP(word, axes, b.getInt64(2 * i)));
            lengths.push_back(length);
            strides.push_back(b.CreateLoad(word, b.CreateGEP(word, axes, b.getInt64(2 * i + 1))));
            if (matrix) {
                auto* extent = b.CreateLoad(word, b.CreateGEP(word, dims, b.getInt64(i)));
                TensorRuntime::tensorFailIf(cg, b.CreateICmpNE(length, extent),
                                            "Tensor error: slice assignment shape mismatch");
            }
        }
        auto write = [&](auto&& self, size_t axis, llvm::Value* offset, llvm::Value* input) -> void {
            auto* start = b.CreateMul(input, lengths[axis]);
            if (matrix && axis + 1 == rank && slices.back() && !steps.back()) {
                b.CreateMemMove(b.CreateGEP(real, data, offset), llvm::MaybeAlign(8),
                                b.CreateGEP(real, source, start), llvm::MaybeAlign(8),
                                b.CreateMul(lengths[axis], b.getInt64(8)));
                return;
            }
            TensorRuntime::emitCountedLoop(cg, lengths[axis], "slice.write", [&](llvm::Value* i) {
                auto* at = b.CreateAdd(offset, b.CreateMul(i, strides[axis]));
                auto* index = b.CreateAdd(start, i);
                if (axis + 1 < rank) {
                    self(self, axis + 1, at, index);
                    return;
                }
                auto* value = matrix ? b.CreateLoad(real, b.CreateGEP(real, source, index)) : scalar;
                b.CreateStore(value, b.CreateGEP(real, data, at));
            });
        };
        write(write, 0, base, b.getInt64(0));
        return rhs;
    }
    if (indices.size() != 1 || !indices[0] || !indices[0]->isSlice) {
        tessera::codegenError() << "Error: only a single-axis tensor section can be assigned" << std::endl;
        return nullptr;
    }
    ArrayIndexSpec* spec = indices[0].get();

    llvm::Value* tensor = array->codegen();
    if (!tensor) return nullptr;
    auto* i64Ty = llvm::Type::getInt64Ty(cg.context);
    auto* f64Ty = llvm::Type::getDoubleTy(cg.context);
    llvm::Value* count = TensorRuntime::loadCount(cg, tensor);
    llvm::Value* data = TensorRuntime::loadData(cg, tensor);

    // Section bounds default to the whole array (`t[:]` = 0 .. count step 1).
    llvm::Value* start = spec->start ? toTensorIndex(cg, spec->start->codegen())
                                     : llvm::ConstantInt::get(i64Ty, 0);
    llvm::Value* end = spec->end ? toTensorIndex(cg, spec->end->codegen()) : count;
    llvm::Value* step = spec->step ? toTensorIndex(cg, spec->step->codegen())
                                   : llvm::ConstantInt::get(i64Ty, 1);

    // Never form sdiv by zero or access outside either buffer. Invalid dynamic sections lower to
    // a zero-iteration assignment; semantic diagnostics for statically invalid sections remain a
    // future improvement, but this preserves memory safety in emitted programs.
    llvm::Value* stepPositive = cg.builder.CreateICmpSGT(step, llvm::ConstantInt::get(i64Ty, 0), "slice.step.positive");
    llvm::Value* safeStep = cg.builder.CreateSelect(stepPositive, step, llvm::ConstantInt::get(i64Ty, 1), "slice.step.safe");
    llvm::Value* startInRange = cg.builder.CreateAnd(
        cg.builder.CreateICmpSGE(start, llvm::ConstantInt::get(i64Ty, 0)),
        cg.builder.CreateICmpSLE(start, count), "slice.start.valid");
    llvm::Value* endInRange = cg.builder.CreateAnd(
        cg.builder.CreateICmpSGE(end, start),
        cg.builder.CreateICmpSLE(end, count), "slice.end.valid");

    // Element count of the section: ceil((end - start) / step).
    llvm::Value* span = cg.builder.CreateSub(end, start, "slice.span");
    llvm::Value* n = cg.builder.CreateSDiv(
        cg.builder.CreateAdd(span, cg.builder.CreateSub(step, llvm::ConstantInt::get(i64Ty, 1))),
        safeStep, "slice.n");

    const bool rhsIsTensor = rhsType && TensorRuntime::isTensorTypeName(rhsType->getName());
    llvm::Value* rhsData = rhsIsTensor ? TensorRuntime::loadData(cg, rhs) : nullptr;
    llvm::Value* scalar = rhsIsTensor ? nullptr : TensorRuntime::toDouble(cg, rhs);
    llvm::Value* valid = cg.builder.CreateAnd(stepPositive, cg.builder.CreateAnd(startInRange, endInRange), "slice.valid");
    if (rhsIsTensor) {
        llvm::Value* rhsCount = TensorRuntime::loadCount(cg, rhs);
        valid = cg.builder.CreateAnd(valid, cg.builder.CreateICmpEQ(rhsCount, n, "slice.rhs.size"), "slice.rhs.valid");
    }
    n = cg.builder.CreateSelect(valid, n, llvm::ConstantInt::get(i64Ty, 0), "slice.safe.count");

    TensorRuntime::emitCountedLoop(cg, n, "slice.assign", [&](llvm::Value* k) {
        llvm::Value* idx = cg.builder.CreateAdd(start, cg.builder.CreateMul(k, step, "slice.k.step"), "slice.idx");
        llvm::Value* dst = cg.builder.CreateGEP(f64Ty, data, idx, "slice.dst");
        llvm::Value* value = scalar;
        if (rhsIsTensor) {
            value = cg.builder.CreateLoad(f64Ty, cg.builder.CreateGEP(f64Ty, rhsData, k, "slice.src"), "slice.srcval");
        }
        cg.builder.CreateStore(value, dst);
    });
    return rhs;
}

llvm::Value* ArrayAccessNode::codegenElementPointer() {
    auto& cg = tessera::currentSession().codegen();
    if (!array) return nullptr;
    llvm::Value* currentValue = array->codegen();
    std::unique_ptr<Type> currentType = stripBorrow(array->getType());
    if (!currentValue || !currentType || indices.empty()) return nullptr;

    // Tensor element write `t[i, j, ...] = v`: tensors are a { rank, dims, count, data } struct, not
    // a flat buffer, so compute the address into `data` via the same row-major linear index the read
    // path uses. Requires a full scalar index per axis (no slices).
    if (TensorRuntime::isTensorTypeName(currentType->getName())) {
        std::vector<llvm::Value*> tensorIndices;
        for (auto& spec : indices) {
            if (!spec || spec->isSlice || !spec->index) return nullptr;
            llvm::Value* idx = toTensorIndex(cg, spec->index->codegen());
            if (!idx) return nullptr;
            tensorIndices.push_back(idx);
        }
        return TensorRuntime::elementPointer(cg, currentValue, tensorIndices);
    }

    for (size_t position = 0; position < indices.size(); ++position) {
        ArrayIndexSpec* spec = indices[position].get();
        if (!spec || spec->isSlice || !spec->index) return nullptr;
        std::unique_ptr<Type> elementTypeInfo;
        if (auto* arrayType = dynamic_cast<ArrayType*>(currentType.get())) {
            if (arrayType->elementType) elementTypeInfo = arrayType->elementType->clone();
        }
        else if (auto* genericType = dynamic_cast<GenericType*>(currentType.get())) {
            if (genericType->typeArguments.size() == 1 && genericType->typeArguments[0]) {
                elementTypeInfo = genericType->typeArguments[0]->clone();
            }
        }
        if (!elementTypeInfo) return nullptr;
        llvm::Type* elementType = elementIsArrayLike(elementTypeInfo.get())
            ? static_cast<llvm::Type*>(llvm::PointerType::getUnqual(cg.context))
            : getABIStorageType(elementTypeInfo.get());
        llvm::Value* indexValue = spec->index->codegen();
        if (!elementType || !indexValue) return nullptr;
        llvm::Value* element = cg.builder.CreateGEP(elementType, currentValue, indexValue, "arrayelem.addr");
        if (position + 1 == indices.size()) return element;
        currentValue = cg.builder.CreateLoad(elementType, element, "arrayelem.nested");
        currentType = std::move(elementTypeInfo);
    }
    return nullptr;
}
