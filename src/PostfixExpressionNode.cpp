#include "codegen.h"

#include "PostfixExpressionNode.h"
#include "ASTVisitor.h"

#include <iostream>
#include <llvm/IR/Constants.h>

void PostfixExpressionNode::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

llvm::Value* PostfixExpressionNode::codegen() {
    llvm::Value* value = expression->codegen();
    if (!value) {
        tessera::codegenError() << "Error: Unary expression failed" << std::endl;
        return nullptr;
    }

    if (op == "++") {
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
        else if (value->getType()->isStructTy()) {
            // 구조체일 경우 구조체 안에 '++' 연산자가 정의되어 있는지 확인 후 사용할 수 있다면, 사용
            auto classType = llvm::cast<llvm::StructType>(value->getType());
            auto classSymbolOpt = tessera::currentSession().codegen().symbolTable.lookupClass(classType->getName().str());

            if (classSymbolOpt) {
                auto* classSymbol = classSymbolOpt;
                auto method = classSymbol->getMethod("operator--");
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

std::unique_ptr<Type> PostfixExpressionNode::getType() {
    if (!expression) {
        return std::make_unique<UnknownType>();
    }
    return expression->getType();
}
