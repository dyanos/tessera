#include "hot_reload_ir.h"

#include <llvm/ADT/SmallPtrSet.h>
#include <llvm/ADT/SmallVector.h>
#include <llvm/IR/DebugInfo.h>
#include <llvm/IR/InstIterator.h>
#include <llvm/IR/IntrinsicInst.h>
#include <llvm/IR/Verifier.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Transforms/Utils/Cloning.h>

namespace hot_reload {
namespace {

using Functions = llvm::SmallPtrSet<llvm::Function*, 16>;

bool scalar(const llvm::Type* type) {
    return type->isIntegerTy() || type->isFloatingPointTy();
}

bool scalarValue(const llvm::Value* value) {
    if (!scalar(value->getType())) return false;
    if (!llvm::isa<llvm::Constant>(value)) return true;
    return llvm::isa<llvm::ConstantInt, llvm::ConstantFP, llvm::UndefValue>(value);
}

bool scalarSignature(const llvm::Function& function) {
    const auto* type = function.getFunctionType();
    if (type->isVarArg() || function.getCallingConv() != llvm::CallingConv::C) return false;
    if (!type->getReturnType()->isVoidTy() && !scalar(type->getReturnType())) return false;
    for (const auto* parameter : type->params()) {
        if (!scalar(parameter)) return false;
    }
    return true;
}

bool plainABI(llvm::AttributeList attributes, unsigned parameters) {
    if (attributes.hasRetAttrs()) return false;
    for (unsigned index = 0; index < parameters; ++index) {
        if (attributes.hasParamAttrs(index)) return false;
    }
    return true;
}

bool directCall(const llvm::CallInst& call, const llvm::Function& function) {
    return call.getCalledFunction() == &function &&
           call.getFunctionType() == function.getFunctionType() &&
           call.getCallingConv() == function.getCallingConv() && !call.hasOperandBundles() &&
           !call.isMustTailCall() && plainABI(call.getAttributes(), call.arg_size());
}

bool localScalarSlot(const llvm::AllocaInst& slot) {
    return !slot.isArrayAllocation() && !slot.isUsedWithInAlloca() && !slot.isSwiftError() &&
           scalar(slot.getAllocatedType());
}

bool localScalarAccess(const llvm::Value* pointer, const llvm::Type* type, llvm::Align alignment) {
    const auto* slot = llvm::dyn_cast<llvm::AllocaInst>(pointer);
    return slot && localScalarSlot(*slot) && slot->getAllocatedType() == type && slot->getAlign() >= alignment;
}

bool scalarInstruction(const llvm::Instruction& instruction) {
    if (const auto* slot = llvm::dyn_cast<llvm::AllocaInst>(&instruction)) return localScalarSlot(*slot);
    if (const auto* load = llvm::dyn_cast<llvm::LoadInst>(&instruction)) {
        return load->isSimple() && localScalarAccess(load->getPointerOperand(), load->getType(), load->getAlign());
    }
    if (const auto* store = llvm::dyn_cast<llvm::StoreInst>(&instruction)) {
        const auto* value = store->getValueOperand();
        return store->isSimple() && scalarValue(value) &&
               localScalarAccess(store->getPointerOperand(), value->getType(), store->getAlign());
    }
    if (!llvm::isa<llvm::BinaryOperator, llvm::UnaryOperator, llvm::CastInst, llvm::CmpInst,
                   llvm::PHINode, llvm::SelectInst, llvm::FreezeInst, llvm::BranchInst,
                   llvm::SwitchInst, llvm::ReturnInst, llvm::UnreachableInst>(instruction)) return false;
    if (!instruction.getType()->isVoidTy() && !scalar(instruction.getType())) return false;
    for (const llvm::Use& operand : instruction.operands()) {
        if (!llvm::isa<llvm::BasicBlock>(operand.get()) && !scalarValue(operand.get())) return false;
    }
    return true;
}

bool collectFunctions(llvm::Function& entry, Functions& functions, std::string& error) {
    llvm::SmallVector<llvm::Function*> pending{&entry};
    while (!pending.empty()) {
        auto* function = pending.pop_back_val();
        if (!functions.insert(function).second) continue;
        if (function->isDeclaration() || function->getName() == "_main" || !scalarSignature(*function) ||
            !plainABI(function->getAttributes(), function->arg_size()) || function->hasPersonalityFn() ||
            function->hasPrefixData() || function->hasPrologueData() || function->hasGC()) {
            error = "unsupported hot-reload function: " + function->getName().str();
            return false;
        }
        for (auto& instruction : llvm::instructions(function)) {
            if (llvm::isa<llvm::DbgInfoIntrinsic>(instruction)) continue;
            if (auto* call = llvm::dyn_cast<llvm::CallInst>(&instruction)) {
                auto* callee = call->getCalledFunction();
                if (!callee || !directCall(*call, *callee) || callee->isDeclaration()) {
                    error = "unsupported hot-reload call in " + function->getName().str();
                    if (callee) error += ": " + callee->getName().str();
                    return false;
                }
                for (const llvm::Use& argument : call->args()) {
                    if (!scalarValue(argument.get())) {
                        error = "non-scalar hot-reload call argument in " + function->getName().str();
                        return false;
                    }
                }
                pending.push_back(callee);
            } else if (!scalarInstruction(instruction)) {
                error = "unsupported hot-reload instruction in " + function->getName().str() + ": " +
                        instruction.getOpcodeName();
                return false;
            }
        }
    }
    return true;
}

Functions sharedFunctions(llvm::Function& entry, const Functions& functions) {
    Functions shared;
    llvm::SmallVector<llvm::Function*> pending;
    for (auto* function : functions) {
        if (function == &entry) continue;
        for (const llvm::User* user : function->users()) {
            const auto* instruction = llvm::dyn_cast<llvm::Instruction>(user);
            if (!instruction || !functions.contains(instruction->getFunction())) {
                pending.push_back(function);
                break;
            }
        }
    }
    while (!pending.empty()) {
        auto* function = pending.pop_back_val();
        if (!shared.insert(function).second) continue;
        for (auto& instruction : llvm::instructions(function)) {
            if (auto* call = llvm::dyn_cast<llvm::CallInst>(&instruction)) {
                auto* callee = call->getCalledFunction();
                if (callee != &entry && functions.contains(callee)) pending.push_back(callee);
            }
        }
    }
    return shared;
}

std::unique_ptr<llvm::Module> makeLibrary(llvm::Module& host, llvm::Function& entry,
                                          const Functions& functions) {
    auto library = std::make_unique<llvm::Module>("tess.hot", host.getContext());
    library->setTargetTriple(host.getTargetTriple());
    library->setDataLayout(host.getDataLayout());
    llvm::ValueToValueMapTy values;
    for (auto& function : host) {
        if (!functions.contains(&function)) continue;
        const bool exported = &function == &entry;
        auto* copy = llvm::Function::Create(function.getFunctionType(),
            exported ? llvm::GlobalValue::ExternalLinkage : llvm::GlobalValue::InternalLinkage,
            exported ? llvm::StringRef(exportSymbol) : function.getName(), library.get());
        values[&function] = copy;
    }
    for (auto& function : host) {
        if (!functions.contains(&function)) continue;
        auto* copy = llvm::cast<llvm::Function>(values.lookup(&function));
        auto argument = copy->arg_begin();
        for (auto& original : function.args()) values[&original] = &*argument++;
        llvm::SmallVector<llvm::ReturnInst*> returns;
        llvm::CloneFunctionInto(copy, &function, values, llvm::CloneFunctionChangeType::DifferentModule, returns);
        const bool exported = &function == &entry;
        copy->setDLLStorageClass(exported ? llvm::GlobalValue::DLLExportStorageClass : llvm::GlobalValue::DefaultStorageClass);
        copy->setDSOLocal(true);
    }
    llvm::StripDebugInfo(*library);
    return library;
}

std::string stableIR(const llvm::Module& host) {
    auto canonical = llvm::CloneModule(host);
    llvm::StripDebugInfo(*canonical);
    canonical->setModuleIdentifier("");
    canonical->setSourceFileName("");
    for (auto& function : *canonical) {
        for (auto& argument : function.args()) argument.setName("");
        for (auto& block : function) {
            block.setName("");
            for (auto& instruction : block) instruction.setName("");
        }
    }
    std::string ir;
    llvm::raw_string_ostream output(ir);
    canonical->print(output, nullptr);
    return ir;
}

}

std::optional<Partition> partition(llvm::Module& host, llvm::StringRef entry,
                                   std::string& error, bool& restartRequired) {
    error.clear();
    restartRequired = true;
    if (entry.empty() || entry == "main" || entry.find_first_of("#.") != llvm::StringRef::npos) {
        error = "hot entry must name a defined top-level function other than main: " + entry.str();
        return std::nullopt;
    }
    const std::string symbol = ("_" + entry).str();
    const std::string overloadPrefix = symbol + ".";
    for (const auto& function : host) {
        if (function.getName().starts_with(overloadPrefix)) {
            error = "ambiguous hot entry: " + entry.str();
            return std::nullopt;
        }
    }
    auto* function = host.getFunction(symbol);
    if (!function || function->isDeclaration()) {
        error = "hot entry must name a defined top-level function other than main: " + entry.str();
        return std::nullopt;
    }
    if (!scalarSignature(*function) || !function->getReturnType()->isIntegerTy(32) ||
        function->arg_size() != 1 || !function->getArg(0)->getType()->isIntegerTy(32) ||
        !plainABI(function->getAttributes(), function->arg_size())) {
        error = "hot entry ABI requires Int(Int): " + entry.str();
        return std::nullopt;
    }
    restartRequired = false;
    if (host.getNamedValue(dispatchSymbol) || host.getNamedValue(exportSymbol)) {
        error = "reserved hot-reload symbol already present";
        return std::nullopt;
    }
    for (const llvm::Use& use : function->uses()) {
        const auto* call = llvm::dyn_cast<llvm::CallInst>(use.getUser());
        if (!call || !call->isCallee(&use) || !directCall(*call, *function)) {
            error = "hot entry address escapes or is called indirectly: " + entry.str();
            return std::nullopt;
        }
    }

    Functions functions;
    if (!collectFunctions(*function, functions, error)) return std::nullopt;
    const auto shared = sharedFunctions(*function, functions);
    bool calledByHost = false;
    for (const llvm::User* user : function->users()) {
        const auto* caller = llvm::cast<llvm::CallInst>(user)->getFunction();
        if (!functions.contains(caller) || shared.contains(caller)) calledByHost = true;
    }
    if (!calledByHost) {
        error = "hot entry has no direct call from stable code: " + entry.str();
        return std::nullopt;
    }

    auto library = makeLibrary(host, *function, functions);
    llvm::raw_string_ostream diagnostics(error);
    if (llvm::verifyModule(*library, &diagnostics)) return std::nullopt;

    auto* dispatch = llvm::Function::Create(function->getFunctionType(),
        llvm::GlobalValue::ExternalLinkage, dispatchSymbol, &host);
    function->replaceAllUsesWith(dispatch);
    for (auto* candidate : functions) {
        if (!shared.contains(candidate)) candidate->deleteBody();
    }
    for (auto* candidate : functions) {
        if (!shared.contains(candidate)) candidate->eraseFromParent();
    }
    return Partition{std::move(library), stableIR(host)};
}

}
