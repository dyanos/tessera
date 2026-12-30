#pragma once

#include "BinaryExpressionNode.h"
#include "IdentifierNode.h"
#include "PrefixExpressionNode.h"
#include "UnaryExpressionNode.h"
#include "TensorRuntime.h"
#include "tensor_shape.h"
#include "ValueNode.h"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>

namespace GpuTensor {

inline llvm::Value* emitEval(CodeGenerator& cg, const std::vector<llvm::Value*>& tensors,
                             llvm::Value* result, const std::string& expr) {
    cg.requireSystemNative();
    auto& b = cg.builder;
    auto* ptr = b.getPtrTy();
    auto* inputs = cg.createEntryAlloca(llvm::ArrayType::get(ptr, tensors.size()), "gpu.inputs");
    for (size_t i = 0; i < tensors.size(); ++i) {
        b.CreateStore(TensorRuntime::loadData(cg, tensors[i]), b.CreateGEP(ptr, inputs, b.getInt64(i)));
    }
    auto eval = cg.module->getOrInsertFunction("csec_gpu_eval", b.getInt32Ty(),
        ptr, b.getInt64Ty(), b.getInt32Ty(), ptr, ptr);
    return b.CreateCall(eval, {b.CreateGlobalString(expr, "gpu.expr"), TensorRuntime::loadCount(cg, result),
        b.getInt32(static_cast<unsigned>(tensors.size())), inputs, TensorRuntime::loadData(cg, result)}, "gpu.status");
}

struct Instruction {
    std::string op;
    int left = -1;
    int right = -1;
    ValueNode* literal = nullptr;
    llvm::Value* constant = nullptr;
};

struct Kernel {
    std::vector<std::string> names;
    std::vector<IdentifierNode*> inputs;
    std::vector<Instruction> code;
    bool custom = false;
    int indexParam = -1;
    int ops = 0;
    size_t inputRank = 0;

    int parse(ASTNode* node) {
        if (auto* id = dynamic_cast<IdentifierNode*>(node)) {
            auto pos = std::find(names.begin(), names.end(), id->value);
            const int index = static_cast<int>(pos - names.begin());
            if (pos == names.end()) {
                if (custom || names.size() >= 64) return -1;
                auto type = id->getType();
                if (!type || !TensorRuntime::isTensorTypeName(type->getName())) return -1;
                auto* tensor = TensorShape::tensor(type.get());
                const size_t rank = tensor ? TensorShape::rank(*tensor) : 0;
                if (!inputs.empty() && (!rank || rank != inputRank)) return -1;
                inputRank = rank;
                names.push_back(id->value);
                inputs.push_back(id);
            }
            code.push_back({index == indexParam ? "index" : "input", index});
        } else if (auto* literal = dynamic_cast<ValueNode*>(node)) {
            switch (literal->valueType) {
            case TokenType::INTEGER_LITERAL:
            case TokenType::BINARY_LITERAL:
            case TokenType::OCTAL_LITERAL:
            case TokenType::HEX_LITERAL:
            case TokenType::FLOAT_LITERAL:
            case TokenType::EXPONENTIAL_LITERAL:
                code.push_back({"constant", -1, -1, literal});
                break;
            default: return -1;
            }
        } else if (auto* binary = dynamic_cast<BinaryExpressionNode*>(node)) {
            const auto& op = binary->op;
            if (binary->customOperator || binary->globalOperator ||
                (op != "+" && op != "-" && op != "*" && op != "/")) return -1;
            int l = parse(binary->left.get());
            if (l < 0) return -1;
            int r = parse(binary->right.get());
            if (r < 0 || (code[l].literal && code[r].literal)) return -1;
            code.push_back({op, l, r});
            ++ops;
        } else if (custom) {
            ASTNode* operand = nullptr;
            if (auto* prefix = dynamic_cast<PrefixExpressionNode*>(node); prefix && prefix->op == "-")
                operand = prefix->expression.get();
            if (auto* unary = dynamic_cast<UnaryExpressionNode*>(node); unary && unary->op == "-")
                operand = unary->expression.get();
            if (!operand) return -1;
            int input = parse(operand);
            if (input < 0) return -1;
            code.push_back({"negate", input});
            ++ops;
        } else return -1;
        return static_cast<int>(code.size() - 1);
    }

    bool parseCustom(const std::vector<std::string>& params, ASTNode* expr) {
        if (params.empty() || params.size() > 65) return false;
        for (const auto& name : params) {
            if (std::find(names.begin(), names.end(), name) != names.end()) return false;
            names.push_back(name);
        }
        custom = true;
        return parse(expr) >= 0;
    }

    std::string source(CodeGenerator& cg, int index) {
        auto& step = code[index];
        if (step.op == "input") return "x" + std::to_string(step.left) + "[i]";
        if (step.op == "index") return "((double)i)";
        if (step.literal) {
            auto* value = step.literal->codegen();
            if (!value) return {};
            auto* fp = llvm::dyn_cast<llvm::ConstantFP>(TensorRuntime::toDouble(cg, value));
            if (!fp) return {};
            step.constant = fp;
            double number = fp->getValueAPF().convertToDouble();
            if (!std::isfinite(number)) return std::signbit(number) ? "(-INFINITY)" : "INFINITY";
            std::ostringstream out;
            out.imbue(std::locale::classic());
            out << std::scientific << std::setprecision(16) << number;
            return out.str();
        }
        auto l = source(cg, step.left);
        if (step.op == "negate") return l.empty() ? l : "(-(" + l + "))";
        auto r = source(cg, step.right);
        if (l.empty() || r.empty()) return {};
        return "(" + l + step.op + r + ")";
    }

    llvm::Value* emit(CodeGenerator& cg, const std::vector<llvm::Value*>& tensors) {
        using namespace TensorRuntime;
        const auto expr = source(cg, static_cast<int>(code.size() - 1));
        if (expr.empty()) return nullptr;
        auto& b = cg.builder;
        for (size_t i = 1; i < tensors.size(); ++i) checkSameShape(cg, tensors.front(), tensors[i]);
        auto* rank = loadRank(cg, tensors.front());
        auto* count = loadCount(cg, tensors.front());
        auto* result = allocateTensor(cg, rank, count);
        b.CreateMemCpy(loadDims(cg, result), llvm::MaybeAlign(8), loadDims(cg, tensors.front()),
                       llvm::MaybeAlign(8), b.CreateMul(rank, b.getInt64(8)));
        cg.requireSystemNative();
        auto policyFn = cg.module->getOrInsertFunction("csec_gpu_policy", b.getInt32Ty(), b.getInt64Ty(), b.getInt32Ty());
        auto* policy = b.CreateCall(policyFn, {custom ? i64(cg, -1) : count, b.getInt32(ops)}, "gpu.policy");
        auto* fn = b.GetInsertBlock()->getParent();
        auto* gpu = llvm::BasicBlock::Create(cg.context, "tensor.gpu", fn);
        auto* cpu = llvm::BasicBlock::Create(cg.context, "tensor.cpu", fn);
        auto* done = llvm::BasicBlock::Create(cg.context, "tensor.done", fn);
        b.CreateCondBr(b.CreateICmpEQ(policy, b.getInt32(0)), cpu, gpu);
        b.SetInsertPoint(gpu);
        auto* status = emitEval(cg, tensors, result, expr);
        auto* failed = b.CreateICmpNE(status, b.getInt32(1));
        tensorFailIf(cg, b.CreateAnd(failed, b.CreateICmpEQ(policy, b.getInt32(2))),
                     "Tensor error: requested GPU kernel execution failed");
        b.CreateCondBr(failed, cpu, done);
        b.SetInsertPoint(cpu);
        std::vector<llvm::Value*> data;
        for (auto* input : tensors) data.push_back(loadData(cg, input));
        auto* dst = loadData(cg, result);
        auto* fp = b.getDoubleTy();
        emitCountedLoop(cg, count, "tensor.fused", [&](llvm::Value* index) {
            std::vector<llvm::Value*> values;
            for (const auto& step : code) {
                if (step.literal) values.push_back(step.constant);
                else if (step.op == "negate") values.push_back(b.CreateFNeg(values[step.left]));
                else if (step.op == "index") values.push_back(b.CreateUIToFP(index, fp));
                else if (step.op == "input")
                    values.push_back(b.CreateLoad(fp, b.CreateGEP(fp, data[step.left], index)));
                else values.push_back(applyElementwiseOp(cg, step.op, values[step.left], values[step.right]));
            }
            b.CreateStore(values.back(), b.CreateGEP(fp, dst, index));
        });
        b.CreateBr(done);
        b.SetInsertPoint(done);
        return result;
    }
};

inline bool validCustom(const std::vector<std::string>& params, ASTNode* expr) {
    return Kernel{}.parseCustom(params, expr);
}

inline llvm::Value* emitCustom(CodeGenerator& cg, const std::vector<llvm::Value*>& tensors,
                              const std::vector<std::string>& params, ASTNode* expr) {
    Kernel kernel;
    if (tensors.empty() || tensors.size() > 64) return nullptr;
    if (params.size() == tensors.size() + 1) kernel.indexParam = static_cast<int>(tensors.size());
    else if (params.size() != tensors.size()) return nullptr;
    if (!kernel.parseCustom(params, expr)) return nullptr;
    return kernel.emit(cg, tensors);
}

inline llvm::Value* emitAutomatic(CodeGenerator& cg, BinaryExpressionNode& node) {
    Kernel kernel;
    if (kernel.parse(&node) < 0 || kernel.inputs.empty()) return nullptr;
    std::vector<llvm::Value*> tensors;
    for (auto* input : kernel.inputs) {
        auto* tensor = input->codegen();
        if (!tensor) return nullptr;
        tensors.push_back(tensor);
    }
    return cg.borrowTensors(tensors, kernel.emit(cg, tensors));
}

}
