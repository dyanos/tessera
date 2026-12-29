#pragma once

#include "FunctionCallNode.h"

namespace llvm { class FunctionType; }
class CodeGenerator;
class FunctionDeclarationNode;

namespace call_ir {
llvm::Function* getOrCreateRuntimeFunction(
    CodeGenerator& cg,
    const std::string& name,
    llvm::Type* returnType,
    const std::vector<llvm::Type*>& paramTypes);
llvm::Value* coerceMathValueToDouble(CodeGenerator& cg, llvm::Value* value);
llvm::Value* coerceMathValueToI64(CodeGenerator& cg, llvm::Value* value);
llvm::Value* asCStringPointer(CodeGenerator& cg, llvm::Value* value);
llvm::Value* codegenNativeIOCall(
    const std::string& functionName,
    const std::vector<llvm::Value*>& argValues,
    const std::vector<std::unique_ptr<Type>>& argTypes);
llvm::Value* codegenNativeNetworkCall(
    const std::string& functionName,
    const std::vector<llvm::Value*>& argValues,
    const std::vector<std::unique_ptr<Type>>& argTypes);
llvm::Value* codegenNativePosixCall(
    const std::string& functionName,
    const std::vector<llvm::Value*>& argValues);
llvm::Value* codegenNativeMicrothreadCall(
    const std::string& functionName,
    const std::vector<std::unique_ptr<ASTNode>>& arguments,
    const std::vector<llvm::Value*>& argValues);
llvm::Value* codegenNativeParallelCall(
    const std::string& functionName,
    const std::vector<llvm::Value*>& argValues);
llvm::Value* codegenNativeSystemFileCall(
    const std::string& functionName,
    const std::vector<llvm::Value*>& argValues);
llvm::Value* codegenNativeDynamicLibraryCall(
    const std::string& functionName,
    const std::vector<llvm::Value*>& rawArgValues,
    const std::vector<std::unique_ptr<Type>>& argTypes);
llvm::Value* codegenNativeScalarMathCall(
    const std::string& functionName,
    const std::vector<llvm::Value*>& rawArgValues,
    const std::vector<std::unique_ptr<Type>>& argTypes);
llvm::Value* codegenNativeSimulationCall(const std::string& functionName, const std::vector<llvm::Value*>& argValues);
llvm::Value* codegenBuiltinOdeCall(const std::string& functionName, const std::vector<llvm::Value*>& argValues);
void substituteTypes(FunctionDeclarationNode* funcDecl,
                           const std::vector<std::string>& typeParams,
                           const std::vector<std::unique_ptr<Type>>& concreteTypes);
std::unique_ptr<Type> inferTypeFromLLVM(llvm::Value* val);
llvm::Value* coerceArgumentToParameterType(llvm::Value* value, llvm::Type* targetType);
llvm::Value* codegenNativeProcessCall(
    const std::string& functionName,
    const std::vector<llvm::Value*>& argValues);
llvm::Value* defaultValueForReturnType(llvm::Type* returnType);
llvm::Value* createCallWithAdjustedArgs(llvm::Function* function, const std::vector<llvm::Value*>& argValues);
llvm::Value* createTypedCallWithAdjustedArgs(
    llvm::FunctionType* functionType,
    llvm::Value* callee,
    const std::vector<llvm::Value*>& argValues);
void emitAxisCheck(CodeGenerator& cg, const std::string& functionName,
                          const TensorShape::AxisCheck& check, const std::vector<llvm::Value*>& args);
}
