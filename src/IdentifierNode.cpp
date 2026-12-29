#include "codegen.h"
#include "AccessFieldNode.h"

#include "IdentifierNode.h"
#include "ASTVisitor.h"
#include "type_utils.h"

#include <iostream>
#include <cctype>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Constants.h>

namespace {
// A top-level function used as a first-class value must be presented as the uniform { code, env }
// closure the call sites consume (they load `code` and call `code(env, args...)`), not as a raw
// function pointer whose signature has no env parameter. Build (once) an env-ignoring thunk
// `thunk(ptr env, args...) -> fn(args...)` and return a { thunk, null } closure. Without this,
// passing a named function to a `(T...) => R` parameter reinterprets the function's code as a
// closure struct and crashes.
llvm::Value* wrapFunctionAsClosure(llvm::Function* fn) {
    auto& cg = tessera::currentSession().codegen();
    auto* opaquePtr = llvm::PointerType::getUnqual(cg.context);

    const std::string thunkName = fn->getName().str() + "$closure_thunk";
    llvm::Function* thunk = cg.module->getFunction(thunkName);
    if (!thunk) {
        std::vector<llvm::Type*> thunkParams;
        thunkParams.push_back(opaquePtr); // env slot (ignored)
        for (auto& param : fn->args()) {
            thunkParams.push_back(param.getType());
        }
        auto* thunkType = llvm::FunctionType::get(fn->getReturnType(), thunkParams, false);
        thunk = llvm::Function::Create(thunkType, llvm::Function::InternalLinkage, thunkName, cg.module.get());

        auto savedIP = cg.builder.saveIP();
        auto* entry = llvm::BasicBlock::Create(cg.context, "entry", thunk);
        cg.builder.SetInsertPoint(entry);
        std::vector<llvm::Value*> callArgs;
        auto argIt = thunk->arg_begin();
        ++argIt; // skip the env parameter
        for (; argIt != thunk->arg_end(); ++argIt) {
            callArgs.push_back(&*argIt);
        }
        llvm::Value* result = cg.builder.CreateCall(fn, callArgs);
        if (fn->getReturnType()->isVoidTy()) {
            cg.builder.CreateRetVoid();
        } else {
            cg.builder.CreateRet(result);
        }
        cg.builder.restoreIP(savedIP);
    }

    auto* closureType = llvm::StructType::get(cg.context, { opaquePtr, opaquePtr });
    llvm::Value* closure = cg.createEntryAlloca(closureType, "fn.closure");
    cg.builder.CreateStore(thunk, cg.builder.CreateStructGEP(closureType, closure, 0, "closure.code"));
    cg.builder.CreateStore(llvm::ConstantPointerNull::get(opaquePtr),
        cg.builder.CreateStructGEP(closureType, closure, 1, "closure.env"));
    return closure;
}

bool isIntegerLiteralText(const std::string& text) {
    if (text.empty()) {
        return false;
    }

    size_t start = 0;
    if (text[0] == '+' || text[0] == '-') {
        start = 1;
    }
    if (start >= text.size()) {
        return false;
    }

    for (size_t i = start; i < text.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(text[i]))) {
            return false;
        }
    }
    return true;
}
}

void IdentifierNode::accept(ASTVisitor& visitor) {
	visitor.visit(*this);
}

llvm::Value* IdentifierNode::codegen() {
	auto symbolOpt = tessera::currentSession().codegen().symbolTable.lookup(value);
	if (const size_t dot = value.find('.'); dot != std::string::npos && dot > 0) {
		Symbol* root = tessera::currentSession().codegen().symbolTable.lookup(value.substr(0, dot));
		if (root && (root->symbolType == SymbolType::VARIABLE || root->symbolType == SymbolType::FIELD)) {
			std::unique_ptr<ASTNode> chain = std::make_unique<IdentifierNode>(value.substr(0, dot));
			size_t start = dot + 1;
			while (start <= value.size()) {
				const size_t next = value.find('.', start);
				const std::string part = value.substr(start, next == std::string::npos ? std::string::npos : next - start);
				chain = std::make_unique<AccessFieldNode>(std::move(chain), std::make_unique<IdentifierNode>(part));
				if (next == std::string::npos) break;
				start = next + 1;
			}
			return chain->codegen();
		}
	}
	if (!symbolOpt) {
        auto& cg = tessera::currentSession().codegen();
        if (value == "true" || value == "false") {
            return llvm::ConstantInt::get(llvm::Type::getInt1Ty(cg.context), value == "true" ? 1 : 0);
        }
        if (isIntegerLiteralText(value)) {
            // strtoll never throws (std::stoi throws on a literal beyond 2^31). A literal too large for
            // this scalar is only meaningful when the target is Nat, where coerceToNat() reparses the
            // exact text via from_decimal and ignores this (truncated) placeholder.
            long long parsed = std::strtoll(value.c_str(), nullptr, 10);
            // Text beyond the Int range (e.g. a substituted `Long` template argument) is a Long.
            if (parsed < INT32_MIN || parsed > INT32_MAX) {
                return llvm::ConstantInt::get(llvm::Type::getInt64Ty(cg.context), parsed, true);
            }
            return llvm::ConstantInt::get(llvm::Type::getInt32Ty(cg.context), static_cast<int32_t>(parsed));
        }
		tessera::codegenError() << "Error: Undefined variable: " << value << std::endl;
		return llvm::ConstantFP::get(llvm::Type::getDoubleTy(cg.context), 0.0);
	}

	auto* symbol = symbolOpt;

	// A Nat variable is a slot holding its arbitrary-precision handle; reading it yields the handle.
	// (A Nat parameter is bound to the bare handle directly, not an alloca, so it is returned as-is.)
	if (symbol->type && symbol->type->getName() == "Nat" && symbol->value &&
		llvm::isa<llvm::AllocaInst>(symbol->value)) {
		auto& cg = tessera::currentSession().codegen();
		auto* handleTy = llvm::PointerType::getUnqual(cg.context);
		return cg.builder.CreateLoad(handleTy, symbol->value, value + ".nat");
	}

	// A bare reference to a top-level function (used as a value: passed as an argument, assigned to
	// a function-typed variable, returned) becomes a { code, env } closure so it matches the uniform
	// callable representation the call sites expect. Direct calls resolve the callee by name in
	// FunctionCallNode and never reach here, so this only fires for value uses.
	if (symbol->symbolType == SymbolType::FUNCTION && symbol->value &&
		llvm::isa<llvm::Function>(symbol->value)) {
		return wrapFunctionAsClosure(llvm::cast<llvm::Function>(symbol->value));
	}

	if (!symbol->value) {
        auto& cg = tessera::currentSession().codegen();
        if (symbol->type && symbol->type->isIntegerTy()) {
            return llvm::ConstantInt::get(cg.getLLVMType(symbol->type.get()), 0);
        }
        if (symbol->type && (symbol->type->isFloatTy() || symbol->type->isDoubleTy())) {
            return llvm::ConstantFP::get(cg.getLLVMType(symbol->type.get()), 0.0);
        }
        if (symbol->type && (symbol->type->getName() == "Boolean" || symbol->type->getName() == "Bool")) {
            return llvm::ConstantInt::getFalse(cg.context);
        }
		return llvm::ConstantFP::get(llvm::Type::getDoubleTy(cg.context), 0.0);
	}

    const bool isAddressLike =
        llvm::isa<llvm::AllocaInst>(symbol->value) ||
        llvm::isa<llvm::GlobalVariable>(symbol->value) ||
        llvm::isa<llvm::GetElementPtrInst>(symbol->value);

    if ((symbol->symbolType == SymbolType::VARIABLE || symbol->symbolType == SymbolType::FIELD) &&
        symbol->value->getType()->isPointerTy() &&
        isAddressLike) {
        // An array/vector local is bound directly to its element buffer (see
        // VariableDeclarationNode::bindPointerBackedValueDirectly), so return that pointer rather than
        // loading through it. `Array` and `Vector` are aliases: without recognising `Vector`, an
        // annotated `val v: Vector[Int] = [..]` loads a pointer out of the buffer's first element
        // (reading data as an address) and segfaults on the next index.
        if (symbol->type && (symbol->type->getName() == "Array" ||
            symbol->type->getName() == "Vector" ||
            dynamic_cast<ArrayType*>(symbol->type.get()) != nullptr)) {
            auto& cg = tessera::currentSession().codegen();
            if (auto* slot = llvm::dyn_cast<llvm::AllocaInst>(symbol->value);
                slot && slot->getAllocatedType()->isPointerTy() && cg.hasDropFlag(slot)) {
                return cg.builder.CreateLoad(slot->getAllocatedType(), slot, value + ".array");
            }
            auto* fieldSlot = llvm::dyn_cast<llvm::GetElementPtrInst>(symbol->value);
            if (fieldSlot && fieldSlot->getSourceElementType()->isStructTy() &&
                fieldSlot->getResultElementType()->isPointerTy()) {
                return cg.builder.CreateLoad(llvm::PointerType::getUnqual(cg.context), symbol->value, value + ".buffer");
            }
            return symbol->value;
        }
        // A lambda value is a { code, env } closure pointer bound directly; return the pointer
        // itself rather than loading through it, so the whole closure is passed and called.
        if (symbol->type && symbol->type->getKind() == Type::Kind::FUNCTION) {
            if (auto* slot = llvm::dyn_cast<llvm::AllocaInst>(symbol->value);
                slot && slot->getAllocatedType()->isPointerTy()) {
                return tessera::currentSession().codegen().builder.CreateLoad(slot->getAllocatedType(), slot, value + ".closure");
            }
            return symbol->value;
        }
        if (symbol->type && symbol->type->getKind() == Type::Kind::CLASS) {
            if (isStructClassType(symbol->type.get())) {
                return symbol->value;
            }
            auto valueType = getABIStorageType(symbol->type.get());
            if (!valueType) {
                return nullptr;
            }
            return tessera::currentSession().codegen().builder.CreateLoad(valueType, symbol->value, value + ".load");
        }
        auto valueType = tessera::currentSession().codegen().getLLVMType(symbol->type.get());
        if (!valueType) {
            return nullptr;
        }
        return tessera::currentSession().codegen().builder.CreateLoad(valueType, symbol->value, value + ".load");
	}

	return symbol->value;
}

std::unique_ptr<Type> IdentifierNode::getType() {
	if (type) return type->clone();

	auto symbolOpt = tessera::currentSession().codegen().symbolTable.lookup(value);
	if (symbolOpt && symbolOpt->type) {
		if (auto* borrow = dynamic_cast<BorrowType*>(symbolOpt->type.get())) {
			if (borrow->baseType && (borrow->baseType->getName() == "Tensor" ||
			                         borrow->baseType->getName().rfind("Tensor$", 0) == 0)) {
				return borrow->baseType->clone();
			}
		}
		return symbolOpt->type->clone();
	}

    if (value == "true" || value == "false") {
        return std::make_unique<BasicType>("Boolean");
    }
    if (isIntegerLiteralText(value)) {
        const long long parsed = std::strtoll(value.c_str(), nullptr, 10);
        return std::make_unique<BasicType>(parsed < INT32_MIN || parsed > INT32_MAX ? "Long" : "Int");
    }

	return std::make_unique<BasicType>("Real");
}
