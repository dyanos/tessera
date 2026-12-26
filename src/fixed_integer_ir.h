#pragma once

#include "codegen.h"
#include "type.h"

inline llvm::Value* fixedIntegerString(CodeGenerator& cg, llvm::Value* value, const std::string& typeName) {
    auto& b = cg.builder;
    auto* storage = cg.createEntryAlloca(value->getType(), "fixed.value");
    b.CreateStore(value, storage);
    auto* ptr = llvm::PointerType::getUnqual(cg.context);
    auto* i32 = b.getInt32Ty();
    auto format = cg.module->getOrInsertFunction("csec_to_string_fixed", ptr, ptr, i32, i32);
    return b.CreateCall(format, {storage, b.getInt32(fixedIntegerWidth(typeName)),
                                 b.getInt32(isUnsignedInteger(typeName))}, "fixed.text");
}

inline llvm::Value* fixedIntegerDivRem(CodeGenerator& cg, llvm::Value* lhs, llvm::Value* rhs,
                                       bool isUnsigned, bool remainder) {
    auto& b = cg.builder;
    auto* ty = lhs->getType();
    unsigned bits = ty->getIntegerBitWidth();
    if (bits <= 64) {
        if (isUnsigned) return remainder ? b.CreateURem(lhs, rhs) : b.CreateUDiv(lhs, rhs);
        auto* minusOne = b.CreateICmpEQ(rhs, llvm::ConstantInt::getSigned(ty, -1));
        auto* divisor = b.CreateSelect(minusOne, llvm::ConstantInt::get(ty, 1), rhs);
        if (remainder) return b.CreateSRem(lhs, divisor);
        return b.CreateSelect(minusOne, b.CreateNeg(lhs), b.CreateSDiv(lhs, divisor));
    }
    auto* a = cg.createEntryAlloca(ty, "fixed.lhs");
    auto* d = cg.createEntryAlloca(ty, "fixed.rhs");
    auto* result = cg.createEntryAlloca(ty, "fixed.result");
    b.CreateStore(lhs, a);
    b.CreateStore(rhs, d);
    auto* ptr = llvm::PointerType::getUnqual(cg.context);
    auto* i32 = b.getInt32Ty();
    auto divide = cg.module->getOrInsertFunction("csec_divrem_fixed", b.getVoidTy(), ptr, ptr, ptr, i32, i32, i32);
    b.CreateCall(divide, {result, a, d, b.getInt32(bits), b.getInt32(isUnsigned), b.getInt32(remainder)});
    return b.CreateLoad(ty, result, "fixed.divrem");
}
