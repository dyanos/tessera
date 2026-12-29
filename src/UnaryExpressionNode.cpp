#include "codegen.h"
#include "FunctionCallNode.h"

#include "UnaryExpressionNode.h"
#include "ASTVisitor.h"

#include <iostream>

#include <llvm/IR/Constants.h>


void UnaryExpressionNode::accept(ASTVisitor& visitor)
{
	visitor.visit(*this);
}

namespace {
// `def operator -(): T` (also `+`, `!`, `~`) on a class or value struct: the zero-argument overload.
Symbol* findUnaryOperator(const std::string& op, ASTNode* operand) {
	auto& cg = tessera::currentSession().codegen();
	auto operandType = operand ? operand->getType() : nullptr;
	if (!operandType || operandType->getKind() != Type::Kind::CLASS) {
		return nullptr;
	}
	auto* classSymbol = cg.symbolTable.lookupClass(operandType->getName());
	if (!classSymbol) {
		return nullptr;
	}
	// A method is registered without its receiver while the program is type-checked and with it
	// (as an llvm::Function) once it is generated; the unary overload is the one without operands.
	const std::string name = "operator" + op;
	for (const ClassSymbol* cls = classSymbol; cls; cls = cls->superClassSymbol) {
		for (const auto& entry : cls->methods) {
			Symbol* candidate = entry.second.get();
			if (!candidate || candidate->name != name) continue;
			auto* funcType = dynamic_cast<FunctionType*>(candidate->type.get());
			if (!funcType) continue;
			if (auto* function = llvm::dyn_cast_or_null<llvm::Function>(candidate->value)) {
				if (function->arg_size() == 1) return candidate;
			}
			else if (funcType->parameterTypes.empty()) {
				return candidate;
			}
		}
	}
	return nullptr;
}
}

llvm::Value* UnaryExpressionNode::codegen()
{
    if (globalOperator) {
        FunctionCallNode call;
        call.functionName = "operator" + op;
        call.arguments.push_back(std::move(expression));
        auto* result = call.codegen();
        expression = std::move(call.arguments[0]);
        return result;
    }
	llvm::Value* value = expression->codegen();
	if (!value) {
		tessera::codegenError() << "Error: Unary expression failed" << std::endl;
		return nullptr;
	}

	if (customOperator || op == "-" || op == "+" || op == "!" || op == "~") {
		if (Symbol* method = findUnaryOperator(op, expression.get())) {
			auto& cg = tessera::currentSession().codegen();
			auto* function = llvm::dyn_cast_or_null<llvm::Function>(method->value);
			if (!function || function->arg_size() != 1) {
				tessera::codegenError() << "Error: Invalid unary operator overload 'operator" << op << "'" << std::endl;
				return nullptr;
			}
			// `this` is passed by address; a struct operand may arrive as a value (a call result).
			llvm::Type* selfType = function->getFunctionType()->getParamType(0);
			if (selfType->isPointerTy() && value->getType()->isStructTy()) {
				llvm::Value* slot = cg.createEntryAlloca(value->getType(), "unary.self");
				cg.builder.CreateStore(value, slot);
				value = slot;
			}
			else if (selfType->isStructTy() && value->getType()->isPointerTy()) {
				value = cg.builder.CreateLoad(selfType, value, "unary.self");
			}
			return cg.builder.CreateCall(function, {value}, function->getReturnType()->isVoidTy() ? "" : "unary.call");
		}
	}

	if (op == "-") {
		// Floating-point values need FP negation; CreateNeg is integer-only and asserts on a
		// double/float operand (e.g. the literal `-1.0`).
		if (value->getType()->isFloatingPointTy()) {
			return tessera::currentSession().codegen().builder.CreateFNeg(value, "fnegtmp");
		}
		return tessera::currentSession().codegen().builder.CreateNeg(value, "negtmp");
	}
	else if (op == "+") {
		return value;
	}
	else if (op == "!") {
		return tessera::currentSession().codegen().builder.CreateNot(value, "nottmp");
	}
	else if (op == "~") {
		// bitwise not
		return tessera::currentSession().codegen().builder.CreateNot(value, "bnottmp");
	}
	else if (op == "*") {
		if (!value->getType()->isPointerTy()) {
			tessera::codegenError() << "Error: Cannot dereference non-pointer value" << std::endl;
			return nullptr;
		}
		auto resultType = getType();
		auto* llvmResultType = tessera::currentSession().codegen().getLLVMType(resultType.get());
		if (!llvmResultType) {
			tessera::codegenError() << "Error: Unsupported raw pointer dereference type" << std::endl;
			return nullptr;
		}
		return tessera::currentSession().codegen().builder.CreateLoad(llvmResultType, value, "deref");
	}
	else if (op == "++") {
		// increment
		// byte, char, word, short, int, long, long long, float, double, long double만 가능하도록 변경
		if (value->getType()->isIntegerTy()) {
		    return tessera::currentSession().codegen().builder.CreateAdd(value, llvm::ConstantInt::get(value->getType(), 1));
		}
		else if (value->getType()->isFloatTy()) { // float
			return tessera::currentSession().codegen().builder.CreateFAdd(value, llvm::ConstantFP::get(tessera::currentSession().codegen().context, llvm::APFloat(1.0)), "inc");
		}
		else if (value->getType()->isDoubleTy()) { // double
			return tessera::currentSession().codegen().builder.CreateFAdd(value, llvm::ConstantFP::get(tessera::currentSession().codegen().context, llvm::APFloat(1.0)), "inc");
		}
		else {
			tessera::codegenError() << "Error: Increment operator not applicable to type" << std::endl;
			return nullptr;
		}
	}
	else if (op == "--") {
		// decrement
		// byte, char, word, short, int, long, long long, float, double, long double만 가능하도록 변경
		if (value->getType()->isIntegerTy()) {
		    return tessera::currentSession().codegen().builder.CreateSub(value, llvm::ConstantInt::get(value->getType(), 1));
		}
		else if (value->getType()->isFloatTy()) { // float
			return tessera::currentSession().codegen().builder.CreateFSub(value, llvm::ConstantFP::get(tessera::currentSession().codegen().context, llvm::APFloat(1.0)), "dec");
		}
		else if (value->getType()->isDoubleTy()) { // double
			return tessera::currentSession().codegen().builder.CreateFSub(value, llvm::ConstantFP::get(tessera::currentSession().codegen().context, llvm::APFloat(1.0)), "dec");
		}
		else if (value->getType()->isStructTy()) {
			// 구조체일 경우 구조체 안에 '++' 연산자가 정의되어 있는지 확인 후 사용할 수 있다면, 사용
			auto classType = llvm::cast<llvm::StructType>(value->getType());
			auto classSymbolOpt = tessera::currentSession().codegen().symbolTable.lookupClass(classType->getName().str());

			if (classSymbolOpt) {
				auto* classSymbol = classSymbolOpt;
				auto method = classSymbol->getMethod("operator++");
				if (method) {
					// '++' 연산자 메서드 호출
					std::vector<llvm::Value*> args;
					return tessera::currentSession().codegen().builder.CreateCall(llvm::FunctionCallee(method->function), args, "inc");
				}
				else {
					tessera::codegenError() << "Error: '++' operator not defined for class " << classType->getName().str() << std::endl;
					return nullptr;
				}
			}
			else {
				tessera::codegenError() << "Error: Class symbol not found for type " << classType->getName().str() << std::endl;
				return nullptr;
			}
		}
		else {
			tessera::codegenError() << "Error: Increment operator not applicable to type" << std::endl;
			return nullptr;
		}
	}
	else {
		tessera::codegenError() << "Unsupported unary operator: " << op << std::endl;
	}

	return nullptr;
}

std::unique_ptr<Type> UnaryExpressionNode::getType() {
    if (globalOperator && type) return type->clone();
    auto exprType = expression ? expression->getType() : std::make_unique<UnknownType>();
    if (!exprType) {
        return std::make_unique<UnknownType>();
    }
    if (customOperator || op == "-" || op == "+" || op == "!" || op == "~") {
        if (Symbol* method = findUnaryOperator(op, expression.get())) {
            auto* funcType = dynamic_cast<FunctionType*>(method->type.get());
            if (funcType && funcType->returnType) return funcType->returnType->clone();
        }
    }
    if (op == "!") {
        return std::make_unique<BasicType>("Boolean");
    }
    if (op == "+" || op == "-" || op == "~" || op == "++" || op == "--") {
        return exprType->clone();
    }
    if (op == "*") {
        auto unsafePointerType = dynamic_cast<UnsafePointerType*>(exprType.get());
        if (unsafePointerType && unsafePointerType->baseType) {
            return unsafePointerType->baseType->clone();
        }
    }
    return std::make_unique<UnknownType>();
}
