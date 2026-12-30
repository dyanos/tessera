// tensor_builtins.cpp -- reductions along an axis, extrema, argmax/argmin, *Like constructors and
// random fills for tensors. Implemented by the runtime (native_runtime/tensor_runtime.inc), which
// shares tess's tensor layout { i64 rank, i64* dims, i64 count, double* data }.
//
//   sum(t, 0)  mean(t, 1)  max(t, -1)  min(t, 0)  prod(t, 0)   -- a tensor without that axis
//   max(t)  min(t)  prod(t)                                    -- a Real
//   argmax(t)  argmin(t)                                       -- the flat (row-major) index, a Long
//   zerosLike(t)  onesLike(t)  fullLike(t, v)                  -- a tensor of t's shape
//   fillUniform(t, low, high[, rng])  fillNormal(t, mean, sd[, rng])   -- in place
#include "codegen.h"

#include "tensor_builtins.h"
#include "FunctionCallNode.h"
#include "PrefixExpressionNode.h"
#include "UnaryExpressionNode.h"
#include "ValueNode.h"
#include "TensorRuntime.h"
#include "type_utils.h"
#include "LambdaExpressionNode.h"
#include "ParameterNode.h"
#include "BlockNode.h"
#include "ReturnStatementNode.h"
#include "tensor_shape.h"
#include "GpuTensor.h"

#include <charconv>
#include <iostream>

namespace {

ASTNode* kernelBody(FunctionCallNode& node, std::vector<std::string>& params) {
    if (node.arguments.size() < 2 || node.arguments.size() > 65) return nullptr;
    auto* lambda = dynamic_cast<LambdaExpressionNode*>(node.arguments.back().get());
    if (!lambda || lambda->capturesByReference || !lambda->captureVariables.empty()) return nullptr;
    const size_t inputs = node.arguments.size() - 1;
    if (lambda->arguments.size() != inputs && lambda->arguments.size() != inputs + 1) return nullptr;
    for (auto& arg : lambda->arguments) {
        auto* param = dynamic_cast<ParameterNode*>(arg.get());
        if (!param || !param->type || param->type->getName() != "Double" || param->defaultValue) return nullptr;
        params.push_back(param->name);
    }
    auto* body = dynamic_cast<BlockNode*>(lambda->body.get());
    if (!body || body->statements.size() != 1) return nullptr;
    auto* ret = dynamic_cast<ReturnStatementNode*>(body->statements.front().get());
    return ret ? ret->expression.get() : nullptr;
}

bool isTensor(const Type* type) {
    return type && TensorRuntime::isTensorTypeName(type->getName());
}

// The axis argument as a constant: `1`, `-1`.
bool constantAxis(ASTNode* node, long long* axis) {
    if (auto* value = dynamic_cast<ValueNode*>(node)) {
        if (value->valueType != TokenType::INTEGER_LITERAL) return false;
        *axis = std::stoll(value->value);
        return true;
    }
    auto negate = [&](ASTNode* inner) {
        long long v = 0;
        if (!constantAxis(inner, &v)) return false;
        *axis = -v;
        return true;
    };
    if (auto* unary = dynamic_cast<UnaryExpressionNode*>(node)) { if (unary->op == "-") return negate(unary->expression.get()); }
    if (auto* prefix = dynamic_cast<PrefixExpressionNode*>(node)) { if (prefix->op == "-") return negate(prefix->expression.get()); }
    return false;
}

const char* unaryTensorMath(const std::string& name) {
    if (name == "sqrt") return "csec_math_sqrt";
    if (name == "exp") return "csec_math_exp";
    if (name == "tanh") return "csec_math_tanh";
    if (name == "ln") return "csec_math_log";
    return nullptr;
}

int reductionOp(const std::string& name) {
    if (name == "sum") return 0;
    if (name == "mean") return 1;
    if (name == "max") return 2;
    if (name == "min") return 3;
    if (name == "prod") return 4;
    return -1;
}

llvm::FunctionCallee runtime(CodeGenerator& cg, const char* name, llvm::Type* ret, std::vector<llvm::Type*> params) {
    cg.requireSystemNative();
    return cg.module->getOrInsertFunction(name, llvm::FunctionType::get(ret, params, false));
}

}  // namespace

std::string validateGpuKernel(FunctionCallNode& node) {
    std::vector<std::string> params;
    auto* body = kernelBody(node, params);
    if (!body || !GpuTensor::validCustom(params, body))
        return "requires 1 to 64 tensors and a capture-free lambda with a Double per input, an optional Double index and a single arithmetic return";
    auto first = node.arguments.front()->getType();
    auto* shape = TensorShape::tensor(first.get());
    for (size_t i = 0; i + 1 < node.arguments.size(); ++i) {
        auto type = node.arguments[i]->getType();
        auto* tensor = TensorShape::tensor(type.get());
        if (!shape || !tensor || type->getName() != "Tensor" || tensor->typeArguments.empty() ||
            tensor->typeArguments.front()->getName() != "Double")
            return "requires Tensor<Double, ...> inputs";
        if (shape->typeArguments.size() != tensor->typeArguments.size()) return "requires equal ranks";
        for (size_t j = 1; j < tensor->typeArguments.size(); ++j) {
            auto a = TensorShape::literal(shape->typeArguments[j].get());
            auto b = TensorShape::literal(tensor->typeArguments[j].get());
            if (a && b && a != b) return "requires equal input shapes";
        }
    }
    return {};
}

std::unique_ptr<Type> tensorBuiltinType(FunctionCallNode& node) {
    const std::string& name = node.functionName;
    const size_t n = node.arguments.size();
    if (n == 0 || !node.arguments[0]) return nullptr;
    auto first = node.arguments[0]->getType();
    if (name == "reshape" && n >= 2 && !tessera::currentSession().codegen().symbolTable.lookup(name)) {
        auto* source = TensorShape::tensor(first.get());
        if (!source || source->typeArguments.empty()) return nullptr;
        std::vector<std::unique_ptr<Type>> args;
        args.push_back(source->typeArguments.front()->clone());
        int64_t count = 1;
        for (size_t i = 1; i < n; ++i) {
            auto* literal = dynamic_cast<ValueNode*>(node.arguments[i].get());
            if (!literal || (literal->valueType != TokenType::INTEGER_LITERAL &&
                             literal->valueType != TokenType::FLOAT_LITERAL)) return nullptr;
            int64_t extent = 0;
            const char* end = literal->value.data() + literal->value.size();
            const auto parsed = std::from_chars(literal->value.data(), end, extent);
            if (parsed.ec != std::errc{} || parsed.ptr != end || extent <= 0 ||
                extent > TensorLimits::maxElements / count) return nullptr;
            count *= extent;
            args.push_back(std::make_unique<TypeVariableType>(std::to_string(extent)));
        }
        return std::make_unique<GenericType>(std::make_unique<BasicType>("Tensor"), args);
    }
    if (name == "frac" && n == 2 && !tessera::currentSession().codegen().symbolTable.lookup(name)) {
        auto second = node.arguments[1]->getType();
        auto* lhs = TensorShape::tensor(first.get());
        auto* rhs = TensorShape::tensor(second.get());
        if (!lhs && !rhs) return nullptr;
        auto supported = [](const GenericType* tensor, const Type* type) {
            if (tensor) return !tensor->typeArguments.empty() && tensor->typeArguments[0]->getName() == "Double";
            return type && (type->isIntegerTy() || type->isDoubleTy() || type->isFloatTy() || type->getName() == "Real");
        };
        if (!supported(lhs, first.get()) || !supported(rhs, second.get())) return nullptr;
        return !lhs || (rhs && TensorShape::rank(*rhs) > TensorShape::rank(*lhs)) ? std::make_unique<GenericType>(*rhs) : std::make_unique<GenericType>(*lhs);
    }
    if (n == 1 && unaryTensorMath(name) && !tessera::currentSession().codegen().symbolTable.lookup(name)) {
        auto* tensor = TensorShape::tensor(first.get());
        if (tensor && !tensor->typeArguments.empty() && tensor->typeArguments[0]->getName() == "Double")
            return std::make_unique<GenericType>(*tensor);
        return nullptr;
    }
    if (name == "mmContiguous" && n == 2 && !tessera::currentSession().codegen().symbolTable.lookup(name)) {
        auto second = node.arguments[1]->getType();
        auto* a = TensorShape::tensor(first.get());
        auto* b = TensorShape::tensor(second.get());
        if (!a || !b || TensorShape::rank(*a) != 2 || TensorShape::rank(*b) != 2 ||
            a->typeArguments[0]->getName() != "Double" || b->typeArguments[0]->getName() != "Double")
            return nullptr;
        auto result = std::make_unique<GenericType>(*a);
        result->typeArguments[2] = b->typeArguments[2]->clone();
        return result;
    }
    if (!isTensor(first.get())) return nullptr;
    if (name == "gpuKernel" && n >= 2 && !tessera::currentSession().codegen().symbolTable.lookup(name)) return first;
    if (name == "addAxis" && n == 3 && !tessera::currentSession().codegen().symbolTable.lookup(name)) return first;
    const int op = reductionOp(name);
    if (op >= 0 && n == 1 && name != "sum" && name != "mean") return std::make_unique<BasicType>("Real");
    if (op >= 0 && n == 2) {
        long long axis = 0;
        auto* generic = dynamic_cast<GenericType*>(first.get());
        if (!generic || !constantAxis(node.arguments[1].get(), &axis)) return nullptr;
        const long long rank = static_cast<long long>(generic->typeArguments.size()) - 1;
        if (axis < 0) axis += rank;
        if (rank <= 0 || axis < 0 || axis >= rank) return nullptr;
        std::vector<std::unique_ptr<Type>> args;
        args.push_back(generic->typeArguments[0]->clone());
        for (long long i = 0; i < rank; ++i) {
            if (i != axis) args.push_back(generic->typeArguments[static_cast<size_t>(i + 1)]->clone());
        }
        if (args.size() == 1) args.push_back(std::make_unique<TypeVariableType>("1"));
        return std::make_unique<GenericType>(std::make_unique<BasicType>("Tensor"), args);
    }
    if ((name == "argmax" || name == "argmin") && n == 1) return std::make_unique<BasicType>("Long");
    if ((name == "zerosLike" || name == "onesLike") && n == 1) return first;
    if (name == "fullLike" && n == 2) return first;
    if ((name == "fillUniform" || name == "fillNormal") && (n == 3 || n == 4)) return std::make_unique<BasicType>("Unit");
    return nullptr;
}

llvm::Value* codegenTensorBuiltin(FunctionCallNode& node, bool* handled) {
    *handled = false;
    auto resultType = tensorBuiltinType(node);
    if (!resultType) return nullptr;
    *handled = true;
    auto& cg = tessera::currentSession().codegen();
    auto* ptrTy = llvm::PointerType::getUnqual(cg.context);
    auto* f64 = llvm::Type::getDoubleTy(cg.context);
    auto* i64 = llvm::Type::getInt64Ty(cg.context);
    auto* i32 = llvm::Type::getInt32Ty(cg.context);
    const std::string& name = node.functionName;
    if (name == "gpuKernel") {
        std::vector<std::string> params;
        auto* body = kernelBody(node, params);
        if (!body) return nullptr;
        std::vector<llvm::Value*> inputs;
        for (size_t i = 0; i + 1 < node.arguments.size(); ++i) {
            auto* value = node.arguments[i]->codegen();
            if (!value) return nullptr;
            inputs.push_back(value);
        }
        auto* result = GpuTensor::emitCustom(cg, inputs, params, body);
        return result ? cg.borrowTensors(inputs, result) : nullptr;
    }
    llvm::Value* tensor = node.arguments[0]->codegen();
    if (!tensor) return nullptr;
    if (name == "reshape") {
        const auto* shape = TensorShape::tensor(resultType.get());
        const size_t rank = TensorShape::rank(*shape);
        std::vector<int64_t> dims;
        int64_t count = 1;
        for (size_t i = 0; i < rank; ++i) {
            dims.push_back(*TensorShape::literal(shape->typeArguments[i + 1].get()));
            count *= dims.back();
        }
        auto& b = cg.builder;
        auto* expected = b.getInt64(count);
        TensorRuntime::tensorFailIf(cg, b.CreateICmpNE(TensorRuntime::loadCount(cg, tensor), expected),
                                    "Tensor error: reshape element count mismatch");
        auto* result = TensorRuntime::allocateTensor(cg, b.getInt64(rank), expected);
        auto* axes = TensorRuntime::loadDims(cg, result);
        for (size_t i = 0; i < rank; ++i)
            b.CreateStore(b.getInt64(dims[i]), b.CreateGEP(i64, axes, b.getInt64(i)));
        b.CreateMemCpy(TensorRuntime::loadData(cg, result), llvm::MaybeAlign(8),
                       TensorRuntime::loadData(cg, tensor), llvm::MaybeAlign(8), b.getInt64(count * 8));
        return cg.borrowTensors({tensor}, result);
    }
    if (name == "frac") {
        auto* right = node.arguments[1]->codegen();
        if (!right) return nullptr;
        const bool lhs = TensorShape::tensor(node.arguments[0]->getType().get()) != nullptr;
        const bool rhs = TensorShape::tensor(node.arguments[1]->getType().get()) != nullptr;
        auto* result = lhs && rhs
            ? TensorRuntime::elementwiseTensorTensor(cg, tensor, right, "/", -1, true)
            : TensorRuntime::elementwiseTensorScalar(cg, lhs ? tensor : right, lhs ? right : tensor, "/", lhs);
        return cg.borrowTensors({tensor, right}, result);
    }
    if (const char* symbol = unaryTensorMath(name)) {
        cg.requireSystemNative();
        auto* unary = TensorRuntime::getOrCreateUnaryDoubleRuntime(cg, symbol);
        return cg.borrowTensors({tensor}, TensorRuntime::mapTensor(cg, tensor, name, unary));
    }
    if (name == "mmContiguous") {
        auto* right = node.arguments[1]->codegen();
        if (!right) return nullptr;
        return cg.borrowTensors({tensor, right}, TensorRuntime::matrixProduct(cg, tensor, right, true));
    }
    if (name == "addAxis") {
        long long axis = 0;
        if (!constantAxis(node.arguments[2].get(), &axis) || axis < 0 || axis > 1) return nullptr;
        auto* bias = node.arguments[1]->codegen();
        if (!bias) return nullptr;
        auto* result = TensorRuntime::elementwiseTensorTensor(cg, tensor, bias, "+", static_cast<int>(axis));
        return cg.borrowTensors({tensor, bias}, result);
    }
    auto toDouble = [&](llvm::Value* v) { return coerceValueToLLVMType(v, f64); };
    auto borrowed = [&](llvm::Value* result) { return cg.borrowTensors({ tensor }, result); };

    const int op = reductionOp(name);
    if (op >= 0 && node.arguments.size() == 1) {
        return borrowed(cg.builder.CreateCall(runtime(cg, "csec_tensor_reduce_all", f64, {ptrTy, i32}),
                                              {tensor, llvm::ConstantInt::get(i32, op)}, name + ".all"));
    }
    if (op >= 0) {
        long long axis = 0;
        constantAxis(node.arguments[1].get(), &axis);
        llvm::Value* result = cg.builder.CreateCall(runtime(cg, "csec_tensor_reduce_axis", ptrTy, {ptrTy, i64, i32}),
                                                    {tensor, llvm::ConstantInt::get(i64, axis, true), llvm::ConstantInt::get(i32, op)},
                                                    name + ".axis");
        cg.markFreshTensor(result);
        return borrowed(result);
    }
    if (name == "argmax" || name == "argmin") {
        return borrowed(cg.builder.CreateCall(runtime(cg, "csec_tensor_argext", i64, {ptrTy, i32}),
                                              {tensor, llvm::ConstantInt::get(i32, name == "argmax" ? 1 : 0)}, name));
    }
    if (name == "zerosLike" || name == "onesLike" || name == "fullLike") {
        llvm::Value* value = name == "zerosLike" ? llvm::ConstantFP::get(f64, 0.0)
                           : name == "onesLike"  ? llvm::ConstantFP::get(f64, 1.0)
                                                 : toDouble(node.arguments[1]->codegen());
        llvm::Value* like = cg.builder.CreateCall(runtime(cg, "csec_tensor_full_like", ptrTy, {ptrTy, f64}), {tensor, value}, name);
        cg.markFreshTensor(like);
        return borrowed(like);
    }
    // fillUniform / fillNormal
    llvm::Value* a = toDouble(node.arguments[1]->codegen());
    llvm::Value* b = toDouble(node.arguments[2]->codegen());
    llvm::Value* rng = node.arguments.size() == 4 ? coerceValueToLLVMType(node.arguments[3]->codegen(), i64)
                                                  : llvm::ConstantInt::get(i64, 0);
    cg.builder.CreateCall(runtime(cg, "csec_tensor_fill_random", llvm::Type::getVoidTy(cg.context), {ptrTy, i64, i32, f64, f64}),
                          {tensor, rng, llvm::ConstantInt::get(i32, name == "fillNormal" ? 1 : 0), a, b});
    return llvm::ConstantInt::get(i32, 0);
}
