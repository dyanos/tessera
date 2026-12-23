#pragma once
#include "TensorRuntime.h"
#include <cstdlib>

namespace TensorRuntime {

struct VectorView {
    llvm::Value *data, *offset, *length, *stride;

    static VectorView load(CodeGenerator& cg, llvm::Value* view) {
        auto& b = cg.builder;
        auto* word = b.getInt64Ty();
        auto* layout = llvm::StructType::get(cg.context, {b.getPtrTy(), word, llvm::ArrayType::get(word, 2)});
        auto* axes = b.CreateStructGEP(layout, view, 2);
        return {b.CreateLoad(b.getPtrTy(), b.CreateStructGEP(layout, view, 0)),
                b.CreateLoad(word, b.CreateStructGEP(layout, view, 1)),
                b.CreateLoad(word, axes, "view.length"),
                b.CreateLoad(word, b.CreateGEP(word, axes, b.getInt64(1)), "view.stride")};
    }

    llvm::Value* readInRange(CodeGenerator& cg, llvm::Value* i) const {
        auto& b = cg.builder;
        auto* index = b.CreateAdd(offset, b.CreateMul(i, stride), "view.index");
        return b.CreateLoad(b.getDoubleTy(), b.CreateGEP(b.getDoubleTy(), data, index));
    }
};

inline llvm::Value* reduceView(CodeGenerator& cg, llvm::Value* lhs, llvm::Value* rhs) {
    auto& b = cg.builder;
    auto* real = b.getDoubleTy();
    auto* ptr = b.getPtrTy();
    auto* signature = llvm::FunctionType::get(real, {ptr, ptr}, false);
    const char* name = rhs ? "view.dot" : "view.sum";
    if (auto* existing = cg.module->getFunction(name); existing && existing->hasInternalLinkage() &&
        existing->getFunctionType() == signature && existing->hasFnAttribute("tessera.view"))
        return b.CreateCall(existing, {lhs, rhs ? rhs : lhs});
    auto* fn = llvm::Function::Create(signature, llvm::Function::InternalLinkage, name, cg.module.get());
    fn->addFnAttr("tessera.view");
    {
        llvm::IRBuilderBase::InsertPointGuard guard(b);
        b.SetInsertPoint(llvm::BasicBlock::Create(cg.context, "entry", fn));
        auto left = VectorView::load(cg, fn->getArg(0));
        auto* total = cg.createEntryAlloca(real, "view.total");
        b.CreateStore(llvm::ConstantFP::get(real, 0.0), total);
        auto add = [&](llvm::Value* x) {
            b.CreateStore(b.CreateFAdd(b.CreateLoad(real, total), x), total);
        };
        if (!rhs) {
            emitCountedLoop(cg, left.length, "view.sum", [&](llvm::Value* i) {
                add(left.readInRange(cg, i));
            });
        }
        else {
            auto right = VectorView::load(cg, fn->getArg(1));
            auto* n = b.CreateSelect(b.CreateICmpULT(left.length, right.length), left.length, right.length);
            auto product = [&](llvm::Value* i) {
                return b.CreateFMul(left.readInRange(cg, i), right.readInRange(cg, i));
            };
            auto* bytes = b.CreateMul(n, b.getInt64(8), "view.bytes");
            auto* material = llvm::BasicBlock::Create(cg.context, "view.material", fn);
            auto* fused = llvm::BasicBlock::Create(cg.context, "view.direct", fn);
            auto* done = llvm::BasicBlock::Create(cg.context, "view.done", fn);
            auto traffic = [&](llvm::Value* stride) {
                auto* words = b.CreateSelect(b.CreateICmpULT(stride, b.getInt64(8)), stride, b.getInt64(8));
                auto* pageWalk = b.CreateSelect(b.CreateICmpUGE(stride, b.getInt64(512)), b.getInt64(8), b.getInt64(0));
                return b.CreateMul(b.CreateAdd(words, pageWalk), bytes);
            };
            auto* reads = b.CreateAdd(traffic(left.stride), traffic(right.stride), "view.read.bytes");
            auto* extra = b.CreateAdd(b.CreateMul(bytes, b.getInt64(3)), b.getInt64(4096), "view.buffer.cost");
            auto* latency = b.CreateLShr(reads, 3, "view.serial.cost");
            llvm::Value* useBuffer = b.CreateICmpUGT(latency, extra, "view.prefer.buffer");
            if (const char* mode = std::getenv("TESS_VIEW_PLAN")) {
                if (std::string(mode) == "fused") useBuffer = b.getFalse();
                if (std::string(mode) == "material") useBuffer = b.getTrue();
            }
            auto* valid = b.CreateICmpULE(n, b.getInt64(INT64_MAX / 256));
            b.CreateCondBr(b.CreateAnd(valid, b.CreateAnd(useBuffer, b.CreateICmpNE(n, b.getInt64(0)))), material, fused);

            b.SetInsertPoint(material);
            auto* buffer = b.CreateCall(cg.mallocFunction, bytes, "view.buffer");
            auto* fill = llvm::BasicBlock::Create(cg.context, "view.fill", fn);
            b.CreateCondBr(b.CreateIsNull(buffer), fused, fill);
            b.SetInsertPoint(fill);
            emitCountedLoop(cg, n, "view.multiply", [&](llvm::Value* i) {
                b.CreateStore(product(i), b.CreateGEP(real, buffer, i));
            });
            emitCountedLoop(cg, n, "view.reduce", [&](llvm::Value* i) {
                add(b.CreateLoad(real, b.CreateGEP(real, buffer, i)));
            });
            b.CreateCall(cg.freeFunction, buffer);
            b.CreateBr(done);

            b.SetInsertPoint(fused);
            emitCountedLoop(cg, n, "view.fused", [&](llvm::Value* i) { add(product(i)); });
            b.CreateBr(done);
            b.SetInsertPoint(done);
        }
        b.CreateRet(b.CreateLoad(real, total));
    }
    return b.CreateCall(fn, {lhs, rhs ? rhs : lhs});
}

}
