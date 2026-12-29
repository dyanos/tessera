#include "compiler_session.h"
#include "codegen.h"

#include "MatchExpressionNode.h"
#include "match_codegen_internal.h"
#include "ASTVisitor.h"
#include "UnitNode.h"
#include "ValueNode.h"
#include "AccessFieldNode.h"
#include "BinaryExpressionNode.h"
#include "IdentifierNode.h"
#include "VariableDeclarationNode.h"
#include "enum_nodes.h"
#include "enums.h"
#include "type_utils.h"
#include "type_checker.h"

#include <functional>
#include <iostream>
#include <sstream>

#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>

namespace {
llvm::Function* getOrCreateStringMatchRuntime(
    CodeGenerator& cg,
    const std::string& name,
    llvm::Type* i32Ty,
    llvm::Type* i8PtrTy) {
    cg.requireSystemNative();
    if (auto* function = cg.module->getFunction(name)) {
        return function;
    }

    return llvm::Function::Create(
        llvm::FunctionType::get(i32Ty, { i8PtrTy, i8PtrTy }, false),
        llvm::Function::ExternalLinkage,
        name,
        cg.module.get());
}

void emitNoMatch(CodeGenerator& cg) {
    cg.requireSystemNative();
    auto* i8PtrTy = llvm::PointerType::getUnqual(cg.context);
    auto failFn = cg.module->getOrInsertFunction("csec_assert_fail",
        llvm::FunctionType::get(llvm::Type::getVoidTy(cg.context), {i8PtrTy, i8PtrTy}, false));
    cg.builder.CreateCall(failFn, {llvm::ConstantPointerNull::get(i8PtrTy),
                                   cg.builder.CreateGlobalString("no case of the match matched the value")});
    cg.builder.CreateUnreachable();
}
}

void MatchExpressionNode::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

namespace match_detail {

llvm::Value* toCondition(CodeGenerator& cg, llvm::Value* value) {
    if (!value) return nullptr;
    if (value->getType()->isIntegerTy(1)) return value;
    if (value->getType()->isIntegerTy()) {
        return cg.builder.CreateICmpNE(value, llvm::ConstantInt::get(value->getType(), 0), "match.bool");
    }
    return nullptr;
}

ValueRef fieldOf(const ValueRef& base, const std::string& field) {
    return [base, field]() -> std::unique_ptr<ASTNode> {
        return std::make_unique<AccessFieldNode>(base(), std::make_unique<IdentifierNode>(field));
    };
}

// Emits the test of `pattern` against the value `ref` denotes. Branches to `fail` on a mismatch and
// leaves the insertion point in the block reached on success.
bool emitPatternTest(CodeGenerator& cg, PatternNode& pattern, const ValueRef& ref, llvm::BasicBlock* fail) {
    llvm::Function* function = cg.builder.GetInsertBlock()->getParent();
    auto branchOn = [&](llvm::Value* condition) {
        auto* next = llvm::BasicBlock::Create(cg.context, "match.test", function);
        cg.builder.CreateCondBr(condition, next, fail);
        cg.builder.SetInsertPoint(next);
    };
    switch (pattern.kind) {
        case PatternNode::Kind::Wildcard:
        case PatternNode::Kind::Binding:
            return true;
        case PatternNode::Kind::Literal: {
            if (!pattern.literal) {
                cg.error("missing match literal");
                return false;
            }
            auto* literal = dynamic_cast<ValueNode*>(pattern.literal.get());
            if (literal && literal->valueType == TokenType::REGEX_LITERAL) {
                auto* i32Ty = llvm::Type::getInt32Ty(cg.context);
                auto* i8PtrTy = llvm::PointerType::getUnqual(cg.context);
                llvm::Value* subject = ref()->codegen();
                llvm::Value* regex = literal->codegen();
                if (!subject || !regex || !subject->getType()->isPointerTy() || !regex->getType()->isPointerTy()) {
                    cg.error("regex patterns require a string subject and pattern");
                    return false;
                }
                cg.requireSystemNative();
                auto fn = cg.module->getOrInsertFunction("csec_string_regex_match", llvm::FunctionType::get(i32Ty, {i8PtrTy, i8PtrTy}, false));
                llvm::Value* raw = cg.builder.CreateCall(fn, {subject, regex}, "match.regex");
                branchOn(cg.builder.CreateICmpNE(raw, llvm::ConstantInt::get(i32Ty, 0), "match.cond"));
                return true;
            }
            BinaryExpressionNode equal(ref(), "==", pattern.literal->clone());
            llvm::Value* condition = toCondition(cg, equal.codegen());
            if (!condition) {
                tessera::currentSession().codegen().error("cannot compare the matched value with a pattern");
                return false;
            }
            branchOn(condition);
            return true;
        }
        case PatternNode::Kind::Variant: {
            AccessFieldNode tagAccess(ref(), std::make_unique<IdentifierNode>(enumTagField()));
            llvm::Value* tag = tagAccess.codegen();
            if (!tag) return false;
            branchOn(cg.builder.CreateICmpEQ(tag, llvm::ConstantInt::get(tag->getType(), pattern.tag), "match.variant"));
            return emitPayloadTests(cg, pattern, ref, fail);
        }
        default:
            cg.error("invalid match pattern kind");
            return false;
    }
}

bool emitPayloadTests(CodeGenerator& cg, PatternNode& pattern, const ValueRef& ref, llvm::BasicBlock* fail) {
    if (pattern.subpatterns.size() > pattern.fieldNames.size()) {
        cg.error("match pattern has more payloads than fields");
        return false;
    }
    for (size_t k = 0; k < pattern.subpatterns.size(); ++k) {
        if (!pattern.subpatterns[k] || pattern.subpatterns[k]->isIrrefutable()) continue;
        if (!emitPatternTest(cg, *pattern.subpatterns[k], fieldOf(ref, pattern.fieldNames[k]), fail)) return false;
    }
    return true;
}

// Declares the variables `pattern` binds, reading them from the value `ref` denotes.
void emitPatternBindings(PatternNode& pattern, const ValueRef& ref) {
    if (pattern.kind == PatternNode::Kind::Binding) {
        VariableDeclarationNode binding(pattern.name, pattern.valueType ? pattern.valueType->clone() : std::make_unique<UnknownType>(),
                                        ref(), false);
        binding.hasExplicitType = pattern.valueType && pattern.valueType->getKind() != Type::Kind::UNKNOWN;
        binding.borrowsValue = true;
        binding.codegen();
        return;
    }
    if (pattern.kind == PatternNode::Kind::Variant) {
        const auto count = std::min(pattern.subpatterns.size(), pattern.fieldNames.size());
        for (size_t k = 0; k < count; ++k) {
            if (pattern.subpatterns[k]) emitPatternBindings(*pattern.subpatterns[k], fieldOf(ref, pattern.fieldNames[k]));
        }
    }
}
}  // namespace

// Matching with resolved patterns: the value is bound once to a hidden local; each case tests its
// patterns in turn (a variant's tag, then its sub-patterns), binds its variables, checks its guard
// and evaluates its result. A value no case matches stops the program.
llvm::Value* MatchExpressionNode::codegenResolved() {
    auto& cg = tessera::currentSession().codegen();
    using namespace match_detail;
    auto& counter = tessera::currentSession().names.match;
    auto valueType = expression ? stripBorrow(expression->getType()) : nullptr;
    if (!valueType || valueType->getKind() == Type::Kind::UNKNOWN) {
        tessera::currentSession().codegen().error("cannot determine the type of the matched value");
        return nullptr;
    }
    const std::string name = "__match_" + std::to_string(counter++);
    VariableDeclarationNode temporary(name, valueType->clone(), std::move(expression), false);
    temporary.hasExplicitType = true;
    temporary.codegen();
    expression = std::move(temporary.initializer);
    const ValueRef ref = [name]() -> std::unique_ptr<ASTNode> { return std::make_unique<IdentifierNode>(name); };

    llvm::Function* function = cg.builder.GetInsertBlock()->getParent();
    llvm::BasicBlock* mergeBB = llvm::BasicBlock::Create(cg.context, "match.end", function);
    llvm::Type* resultLLVMType = nullptr;
    if (type && type->getKind() != Type::Kind::UNKNOWN && !type->isVoidTy() && type->getName() != "Unit") {
        resultLLVMType = getABIStorageType(type.get());
        if (!resultLLVMType) {
            cg.error("cannot determine the LLVM type of the match result");
            return nullptr;
        }
    }
    std::vector<std::pair<llvm::Value*, llvm::BasicBlock*>> incoming;

    for (size_t i = 0; i < cases.size(); ++i) {
        auto* first = dynamic_cast<PatternNode*>(cases[i].first.get());
        if (!first) return nullptr;
        llvm::BasicBlock* nextCase = llvm::BasicBlock::Create(cg.context, "match.next", function);
        llvm::BasicBlock* matched = llvm::BasicBlock::Create(cg.context, "match.case", function);
        std::vector<PatternNode*> patterns{first};
        for (auto& alternative : alternatives[i]) patterns.push_back(static_cast<PatternNode*>(alternative.get()));
        for (size_t a = 0; a < patterns.size(); ++a) {
            const bool last = a + 1 == patterns.size();
            llvm::BasicBlock* altFail = last ? nextCase : llvm::BasicBlock::Create(cg.context, "match.alt", function);
            if (!emitPatternTest(cg, *patterns[a], ref, altFail)) return nullptr;
            cg.builder.CreateBr(matched);
            if (!last) cg.builder.SetInsertPoint(altFail);
        }

        cg.builder.SetInsertPoint(matched);
        cg.symbolTable.enterScope();
        // Bindings alias parts of the matched value, which keeps ownership of them: no drops here.
        cg.enterCleanupScope();
        emitPatternBindings(*first, ref);
        cg.exitCleanupScope();
        if (guards[i]) {
            llvm::Value* condition = toCondition(cg, guards[i]->codegen());
            if (!condition) {
                tessera::currentSession().codegen().error("a match guard must be a Boolean");
                cg.symbolTable.exitScope();
                return nullptr;
            }
            auto* guarded = llvm::BasicBlock::Create(cg.context, "match.guarded", function);
            cg.builder.CreateCondBr(condition, guarded, nextCase);
            cg.builder.SetInsertPoint(guarded);
        }
        llvm::Value* result = cases[i].second ? cases[i].second->codegen() : nullptr;
        if (!csec_llvm::terminatorOrNull(cg.builder.GetInsertBlock()) && statementDiverges(cases[i].second.get())) {
            cg.builder.CreateUnreachable();
        }
        if (!csec_llvm::terminatorOrNull(cg.builder.GetInsertBlock())) {
            if (resultLLVMType) {
                result = coerceValueToLLVMType(result, resultLLVMType);
                if (!result || result->getType() != resultLLVMType) {
                    tessera::currentSession().codegen().error("match case result has an unexpected type");
                    cg.symbolTable.exitScope();
                    return nullptr;
                }
                incoming.push_back({result, cg.builder.GetInsertBlock()});
            }
            cg.builder.CreateBr(mergeBB);
        }
        cg.symbolTable.exitScope();
        cg.builder.SetInsertPoint(nextCase);
    }

    // No case matched.
    emitNoMatch(cg);

    cg.builder.SetInsertPoint(mergeBB);
    if (mergeBB->hasNPredecessors(0)) {
        cg.builder.CreateUnreachable();
        return nullptr;
    }
    if (!resultLLVMType) return nullptr;
    auto* phi = cg.builder.CreatePHI(resultLLVMType, static_cast<unsigned>(incoming.size()), "match.result");
    for (const auto& in : incoming) phi->addIncoming(in.first, in.second);
    return phi;
}

llvm::Value* MatchExpressionNode::codegen() {
    auto& cg = tessera::currentSession().codegen();
    if (patternsResolved) {
        return codegenResolved();
    }

    llvm::Value* matchValue = expression ? expression->codegen() : nullptr;
    if (!matchValue) {
        return nullptr;
    }

    auto* currentBlock = cg.builder.GetInsertBlock();
    if (!currentBlock || csec_llvm::terminatorOrNull(currentBlock)) {
        return nullptr;
    }

    llvm::Function* function = currentBlock->getParent();
    llvm::BasicBlock* mergeBB = llvm::BasicBlock::Create(cg.context, "match.end", function);

    llvm::Type* resultLLVMType = nullptr;
    if (type && type->getKind() != Type::Kind::UNKNOWN) {
        resultLLVMType = cg.getLLVMType(type.get());
    }

    llvm::PHINode* phi = nullptr;
    if (resultLLVMType && !resultLLVMType->isVoidTy()) {
        phi = llvm::PHINode::Create(resultLLVMType, static_cast<unsigned>(cases.size()), "match.result", mergeBB);
    }

    llvm::BasicBlock* unmatched = mergeBB;
    if (phi) {
        unmatched = llvm::BasicBlock::Create(cg.context, "match.unmatched", function);
        cg.builder.SetInsertPoint(unmatched);
        emitNoMatch(cg);
    }
    llvm::BasicBlock* nextTestBB = currentBlock;

    if (cases.empty()) {
        cg.builder.SetInsertPoint(currentBlock);
        cg.builder.CreateBr(unmatched);
    }
    for (size_t i = 0; i < cases.size(); ++i) {
        auto& casePair = cases[i];
        auto* caseBB = llvm::BasicBlock::Create(cg.context, "match.case", function);
        const bool isWildcard = dynamic_cast<UnitNode*>(casePair.first.get()) != nullptr;
        llvm::BasicBlock* nextBB = (i + 1 < cases.size())
            ? llvm::BasicBlock::Create(cg.context, "match.next", function)
            : unmatched;

        cg.builder.SetInsertPoint(nextTestBB);
        if (isWildcard) {
            cg.builder.CreateBr(caseBB);
        }
        else {
            llvm::Value* caseValue = casePair.first ? casePair.first->codegen() : nullptr;
            if (!caseValue) {
                return nullptr;
            }

            llvm::Value* condition = nullptr;
            auto* patternValue = dynamic_cast<ValueNode*>(casePair.first.get());
            const bool isStringPattern = patternValue &&
                (patternValue->valueType == TokenType::STRING_LITERAL ||
                 patternValue->valueType == TokenType::REGEX_LITERAL);
            if (isStringPattern) {
                auto* i32Ty = llvm::Type::getInt32Ty(cg.context);
                auto* i8PtrTy = llvm::PointerType::getUnqual(cg.context);
                const char* runtimeName = patternValue->valueType == TokenType::REGEX_LITERAL
                    ? "csec_string_regex_match"
                    : "csec_string_equals";
                if (matchValue->getType() != i8PtrTy || caseValue->getType() != i8PtrTy) {
                    cg.error("string patterns require a string subject and pattern");
                    return nullptr;
                }
                llvm::Value* raw = cg.builder.CreateCall(
                    getOrCreateStringMatchRuntime(cg, runtimeName, i32Ty, i8PtrTy),
                    { matchValue, caseValue },
                    "match.str.raw");
                condition = cg.builder.CreateICmpNE(raw, llvm::ConstantInt::get(i32Ty, 0), "match.cond");
            }
            else {
                if (matchValue->getType() != caseValue->getType() ||
                    !matchValue->getType()->isIntOrPtrTy()) {
                    cg.error("cannot compare the matched value with a pattern");
                    return nullptr;
                }
                condition = cg.builder.CreateICmpEQ(matchValue, caseValue, "match.cond");
            }
            cg.builder.CreateCondBr(condition, caseBB, nextBB);
        }

        cg.builder.SetInsertPoint(caseBB);
        llvm::Value* caseResult = casePair.second ? casePair.second->codegen() : nullptr;
        auto* finishedCaseBB = cg.builder.GetInsertBlock();
        if (!csec_llvm::terminatorOrNull(finishedCaseBB)) {
            if (phi) {
                caseResult = coerceValueToLLVMType(caseResult, resultLLVMType);
                if (!caseResult || caseResult->getType() != resultLLVMType) {
                    cg.error("match case result has an unexpected type");
                    return nullptr;
                }
                phi->addIncoming(caseResult, finishedCaseBB);
            }
            cg.builder.CreateBr(mergeBB);
        }

        nextTestBB = nextBB;
    }

    cg.builder.SetInsertPoint(mergeBB);
    if (mergeBB->hasNPredecessors(0)) {
        if (phi) phi->eraseFromParent();
        cg.builder.CreateUnreachable();
        return nullptr;
    }
    return phi;
}
