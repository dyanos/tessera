#include "type_checker.h"
#include "sugar.h"
#include "match_codegen_internal.h"
#include <iostream>
#include <sstream>
#include "all_ast.h"
#include "codegen.h"
#include "compiler_services.h"
#include "CallExpressionNode.h"
#include "AssignmentNode.h"
#include "enum_nodes.h"
#include <llvm/IR/Verifier.h>
#include <stdexcept>

struct CleanupTestAccess {
    static bool ownsStringOnce(CodeGenerator& cg, llvm::Value* value) {
        const auto& frame = cg.temporaryFrames.back();
        return frame.strings.count(value) == 1 && frame.stringSlots.size() == 1;
    }

    static bool withoutOwner(CodeGenerator& cg, llvm::Value* slot) {
        if (cg.transferTemporary(nullptr)) return false;
        auto ip = cg.builder.saveIP();
        cg.builder.ClearInsertionPoint();
        bool transferred = cg.transferTemporary(slot);
        cg.builder.restoreIP(ip);
        cg.emitCleanupBody(slot, CodeGenerator::CleanupKind::OwnedSlotDrop);
        return !transferred && llvm::isa<llvm::LoadInst>(cg.builder.GetInsertBlock()->back());
    }
};

namespace {
using Node = std::unique_ptr<ASTNode>;
using T = TokenType;

void requireIR(bool ok, const std::string& name) {
    if (!ok) throw std::runtime_error("IR test failed for " + name);
}

struct FunctionScope {
    CodeGenerator& cg;
    llvm::Function* fn;
    FunctionScope() : cg(tessera::currentSession().codegen()) {
        auto& b = cg.builder;
        auto* sig = llvm::FunctionType::get(b.getInt32Ty(), { b.getInt32Ty(), b.getPtrTy() }, false);
        fn = llvm::Function::Create(sig, llvm::Function::InternalLinkage, "probe", cg.module.get());
        b.SetInsertPoint(llvm::BasicBlock::Create(cg.context, "entry", fn));
        cg.symbolTable.enterScope();
    }

    void verify(const std::string& name) {
        auto& b = cg.builder;
        if (!csec_llvm::terminatorOrNull(b.GetInsertBlock())) b.CreateRet(b.getInt32(1));
        requireIR(!llvm::verifyFunction(*fn, &llvm::errs()), name);
    }

    ~FunctionScope() {
        cg.symbolTable.exitScope();
        tessera::currentSession().takeCodegen();
    }
};

Node literal(std::string text = "3", T kind = T::INTEGER_LITERAL) {
    return std::make_unique<ValueNode>(text, kind);
}

struct Operand final : UnitNode {
    llvm::Value* value;
    explicit Operand(llvm::Value* v) : value(v) {}
    llvm::Value* codegen() override { return value; }
};

void checkSessionErrors() {
    struct NestedFailure final : UnitNode {
        llvm::Value* codegen() override {
            tessera::CompilerSession nested;
            CallExpressionNode missing;
            requireIR(!tessera::passes::generateIR(&missing), "inner error rejected");
            requireIR(nested.codegen().errorCount == 1, "one error for the inner invocation");
            return nullptr;
        }
    };
    {
        tessera::CompilerSession session;
        CallExpressionNode query;
        query.callee = literal();
        query.getType();
        requireIR(session.codegen().errorCount == 0, "type query before generation");
        AssignmentNode unknown("notDeclared", literal());
        requireIR(!tessera::passes::generateIR(&unknown), "invalid assignment without error prefix");
        requireIR(session.codegen().errorCount == 1, "invalid assignment counted once");
    }
    tessera::CompilerSession outer;
    NestedFailure node;
    requireIR(tessera::passes::generateIR(&node), "inner diagnostic ignored by outer invocation");
    requireIR(outer.codegen().errorCount == 0, "outer invocation error count");
    outer.codegen().reportError("prior diagnostic");
    UnitNode valid;
    requireIR(!tessera::passes::generateIR(&valid), "retain prior errors");
    requireIR(outer.codegen().errorCount == 1, "prior error counted once");
}

void checkConditions() {
    for (int i = 0; i < 6; ++i) {
        FunctionScope scope;
        auto& cg = scope.cg;
        IfStatementNode node;
        if (i == 0) node.condition = std::make_unique<UnitNode>();
        if (i == 1 || i == 2) {
            node.isConstexpr = true;
            node.condition = literal(i == 1 ? "1" : "0");
        }
        if (i == 3 || i == 4) {
            node.condition = std::make_unique<Operand>(scope.fn->getArg(i - 3));
            node.thenBlock = std::make_unique<BlockNode>();
        }
        if (i == 5) node.condition = literal("2.5", T::FLOAT_LITERAL);
        node.codegen();
        requireIR((cg.errorCount != 0) == (i == 5), "condition type");
        requireIR(scope.fn->size() == (i == 3 || i == 4 ? 3u : 1u), "branch count");
        scope.verify("if " + std::to_string(i));
    }
    for (bool missing : {true, false}) {
        FunctionScope scope;
        ReturnStatementNode ret;
        if (!missing) ret.expression = std::make_unique<Operand>(llvm::ConstantAggregateZero::get(
            llvm::ArrayType::get(scope.cg.builder.getInt32Ty(), 2)));
        ret.codegen();
        requireIR(scope.cg.errorCount == 1, "invalid return rejected");
        scope.verify("invalid return");
    }
}

void rawMatches() {
    for (int i = 0; i < 14; ++i) {
        FunctionScope scope;
        auto& cg = scope.cg;
        MatchExpressionNode m;
        m.expression = literal();
        m.type = std::make_unique<BasicType>("Int");
        switch (i) {
        case 0: m.expression.reset(); break;
        case 1: cg.builder.ClearInsertionPoint(); break;
        case 2:
            m.cases.emplace_back(literal(), literal("21"));
            break;
        case 3:
            m.expression = literal("x", T::STRING_LITERAL);
            for (auto t : {T::STRING_LITERAL, T::STRING_LITERAL, T::REGEX_LITERAL})
                m.cases.emplace_back(literal("x", t), literal());
            m.cases.emplace_back(std::make_unique<UnitNode>(), literal("4"));
            break;
        case 4:
            m.type.reset();
            m.cases.emplace_back(std::make_unique<UnitNode>(), nullptr);
            break;
        case 5: m.type = std::make_unique<UnknownType>(); break;
        case 6: m.type = std::make_unique<BasicType>("Unit"); break;
        case 7: m.cases.emplace_back(nullptr, literal()); break;
        case 8: m.cases.emplace_back(literal(), nullptr); break;
        case 9: m.cases.emplace_back(literal("s", T::STRING_LITERAL), literal()); break;
        case 10: m.cases.emplace_back(literal("2.5", T::FLOAT_LITERAL), literal()); break;
        case 11:
            m.expression = literal("2.5", T::FLOAT_LITERAL);
            m.cases.emplace_back(literal("2.5", T::FLOAT_LITERAL), literal());
            break;
        case 12: {
            auto ret = std::make_unique<ReturnStatementNode>();
            ret->expression = literal("1");
            m.cases.emplace_back(std::make_unique<UnitNode>(), std::move(ret));
            break;
        }
        case 13: m.cases.emplace_back(std::make_unique<UnitNode>(), std::make_unique<Operand>(
            llvm::ConstantAggregateZero::get(llvm::ArrayType::get(cg.builder.getInt32Ty(), 2)))); break;
        }
        auto* result = m.codegen();
        if (i == 2 || i == 3) {
            auto* phi = llvm::dyn_cast_or_null<llvm::PHINode>(result);
            requireIR(phi && phi->getNumIncomingValues() == (i == 2 ? 1u : 4u), "match incoming edges");
        } else requireIR(!result, "no match value");
        if ((i >= 8 && i <= 11) || i == 13) requireIR(cg.errorCount != 0, "bad match type");
        if ((i >= 2 && i <= 6) || i == 12) scope.verify("raw match " + std::to_string(i));
    }
}

void resolvedMatches() {
    for (int i = 0; i < 12; ++i) {
        FunctionScope scope;
        MatchExpressionNode m;
        m.patternsResolved = true;
        m.expression = literal();
        m.type = std::make_unique<BasicType>("Int");
        auto p = std::make_unique<PatternNode>();
        if (i == 0) m.expression.reset();
        if (i == 1) m.expression->type = std::make_unique<UnknownType>();
        if (i == 2) p.reset();
        if (i == 3) m.type.reset();
        if (i == 4 || i == 5) {
            p->kind = PatternNode::Kind::Binding;
            p->name = "item";
            if (i == 5) p->valueType = std::make_unique<UnknownType>();
        }
        if (i == 6) m.type = std::make_unique<BasicType>("Unregistered");
        m.cases.emplace_back(std::move(p), i == 7 ? nullptr : literal());
        m.normalizeCaseData();
        if (i == 8) m.guards[0] = std::make_unique<UnitNode>();
        if (i == 9) m.guards[0] = literal("1.0", T::FLOAT_LITERAL);
        if (i == 10) m.guards[0] = literal("5");
        if (i == 11) m.cases[0].second = std::make_unique<Operand>(
            llvm::ConstantAggregateZero::get(llvm::ArrayType::get(scope.cg.builder.getInt32Ty(), 2)));
        auto* result = m.codegen();
        if (i == 4 || i == 5 || i == 10) {
            requireIR(result != nullptr, "resolved result");
            scope.verify("resolved match");
        } else requireIR(!result, "invalid or void match");
        if (i < 2 || i == 7 || i == 8 || i == 9 || i == 11)
            requireIR(scope.cg.errorCount != 0, "invalid resolved match");
    }
}

void types() {
    FunctionScope scope;
    auto& cg = scope.cg;
    std::unique_ptr<Type> bad = std::make_unique<UnknownType>();
    std::unique_ptr<Type> integer = std::make_unique<BasicType>("Int");
    std::vector<std::unique_ptr<Type>> invalid;
    invalid.push_back(bad->clone());
    auto reject = [&](const Type& t) {
        requireIR(!cg.getLLVMType(&t), "invalid LLVM type " + t.getName());
    };
    reject(FunctionType(invalid, integer));
    reject(FunctionType({}, bad));
    reject(ArrayType(bad, 1));
    reject(TupleType(std::move(invalid)));
    reject(PointerType(bad));
    reject(BoxType(bad));
    reject(BorrowType(bad, true));
    reject(UnsafePointerType(bad));
    reject(ClassType("MissingClass"));
    reject(StructType("MissingStruct"));
    reject(BasicType("Invalid"));
    PointerType ptr(integer);
    requireIR(cg.getLLVMType(&ptr)->isPointerTy(), "typed pointer");
    ClassType tensor("Tensor");
    requireIR(cg.getLLVMType(&tensor)->isPointerTy(), "tensor");
    GenericType empty(std::make_unique<ClassType>("Array"), {});
    reject(empty);
    requireIR(!cg.arrayDropFunction(&empty), "array missing element");
    empty.typeArguments.push_back(bad->clone());
    reject(empty);
    requireIR(!cg.arrayDropFunction(&empty), "array of unknown type");
    requireIR(!cg.arrayDropFunction(nullptr), "untyped array");
    requireIR(!cg.structHoldsCounted(nullptr) && !cg.structHoldsCounted(integer.get(), 9), "count depth");
    requireIR(cg.structFieldTypes(nullptr).empty() && cg.structFieldTypes(integer.get()).empty(), "no fields");
    requireIR(!cg.isRefcountedType(nullptr) && !cg.ownedValueDropFunction(nullptr), "untyped storage");
    BasicType text("String");
    requireIR(!cg.enumFieldReleaseFunction(&text) && !cg.enumFieldReleaseFunction(integer.get()), "non enum");
    auto& b = cg.builder;
    requireIR(!cg.sharedPayloadDropFunction(nullptr, b.getPtrTy()) &&
        !cg.sharedPayloadDropFunction(&text, nullptr) && !cg.sharedPayloadDropFunction(&text, b.getInt32Ty()),
        "invalid shared payload");
    auto* drop = cg.sharedPayloadDropFunction(&text, b.getPtrTy());
    requireIR(drop && drop == cg.sharedPayloadDropFunction(&text, b.getPtrTy()), "shared drop cache");
    scope.verify("types");
}

void cleanups() {
    FunctionScope scope;
    auto& cg = scope.cg;
    auto& b = cg.builder;
    auto* ptr = scope.fn->getArg(1);
    auto* num = scope.fn->getArg(0);
    auto* nullPtr = llvm::ConstantPointerNull::get(b.getPtrTy());
    BasicType integer("Int");
    BasicType text("String");
    auto names = cg.externalLinkLibraries;
    cg.addExternalLinkLibrary("");
    requireIR(cg.externalLinkLibraries == names, "empty library");
    cg.exitCleanupScope();
    cg.exitTemporaryFrame();
    cg.registerCleanup(ptr);
    cg.registerCleanup(nullptr);
    cg.releaseFromCurrentScope(ptr);
    cg.emitCurrentScopeCleanups();
    requireIR(!cg.hasCleanup(ptr) && !cg.hasCleanup(nullptr) && !cg.forgetCleanup(nullptr), "inactive cleanup");
    cg.enterCleanupScope();
    cg.registerCleanup(ptr);
    requireIR(cg.hasCleanup(ptr) && !cg.hasCleanup(num) && cg.hasDropFlag(ptr), "drop flag");
    cg.releaseFromCurrentScope(nullptr);
    cg.registerStructCleanup(nullptr, cg.freeFunction);
    cg.registerStructCleanup(ptr, nullptr);
    cg.registerOwnedSlotCleanup(nullptr, cg.freeFunction);
    cg.registerOwnedSlotCleanup(ptr, nullptr);
    cg.registerArrayElementsCleanup(nullptr, &integer, 1);
    cg.registerArrayElementsCleanup(ptr, nullptr, 1);
    cg.registerArrayElementsCleanup(ptr, &integer, 0);
    cg.registerArrayElementsCleanup(ptr, &integer, 1);
    cg.registerOwnedValueCleanup(nullptr, &integer);
    cg.registerOwnedValueCleanup(num, nullptr);
    cg.emitOwnedValueDrop(nullptr, &integer);
    cg.emitOwnedValueDrop(ptr, nullptr);
    cg.emitStructCount(ptr, &integer, true);
    cg.trackArrayElements(nullptr, num);
    cg.trackArrayElements(ptr, nullptr);
    cg.dropTensorValue(nullptr);
    cg.markStringFunction("", true);
    cg.markStringFunction("probe_string", true);
    cg.markOwnedResultFunction("", cg.freeFunction);
    cg.markOwnedResultFunction("ignored", nullptr);
    cg.markOwnedParameters("", {true});
    cg.markOwnedParameters("f", {true, false});
    requireIR(cg.ownsParameter("f", 0) && !cg.ownsParameter("f", 1) && !cg.ownsParameter("f", 2), "ownership mask");
    cg.registerStringTemporary(nullptr);
    cg.registerOwnedTemporary(nullptr, cg.freeFunction);
    cg.registerOwnedTemporary(ptr, nullptr);
    cg.registerOwnedTemporary(num, cg.freeFunction);
    cg.registerOwnedTemporary(ptr, cg.freeFunction);
    cg.promoteTemporaryString(nullptr);
    cg.promoteTemporaryString(ptr);
    requireIR(!cg.takeOwnedString(nullptr) && cg.takeOwnedString(num) == num && cg.takeOwnedString(nullPtr) == nullPtr,
              "non-string input");
    requireIR(!cg.adoptRuntimeString(nullptr) && cg.adoptRuntimeString(num) == num, "adopt non-pointer");
    requireIR(!cg.takeOwned(nullptr, &integer), "null ownership");
    cg.releaseString(nullptr);
    cg.releaseString(num);
    cg.enterTemporaryFrame();
    cg.enterTemporaryFrame();
    cg.promoteTemporaryString(ptr);
    cg.exitTemporaryFrame();
    cg.exitTemporaryFrame();
    auto* array = cg.allocateArray(b.getInt32Ty(), num, CodeGenerator::ArrayStorage::EntryStack, "array");
    auto* base = cg.stackArrayBase(array);
    requireIR(base != nullptr, "dynamic stack array");
    auto* data = llvm::ConstantAggregateZero::get(llvm::ArrayType::get(b.getInt8Ty(), 7));
    requireIR(llvm::cast<llvm::ConstantInt>(cg.arrayLength(data))->getZExtValue() == 7, "aggregate length");
    auto* slot = b.CreateAlloca(b.getInt32Ty());
    requireIR(cg.copyStackBufferToHeap(slot) != slot, "stack escape");
    cg.stackArrayBases[slot] = base;
    requireIR(!cg.stackArrayBase(slot), "non array slot");
    cg.stackArrayBases[array] = slot;
    requireIR(!cg.stackArrayBase(array), "stale array slot");
    cg.stackArrayBases[array] = base;
    requireIR(!cg.isTensorAllocation(nullptr) && !cg.isTensorAllocation(slot), "unmarked tensor");
    cg.markFreshTensor(nullptr);
    cg.markFreshTensor(slot);
    requireIR(cg.isTensorAllocation(slot) && cg.isFreshTensor(slot), "tensor marks");
    requireIR(!cg.borrowTensors({}, nullptr), "no borrowed result");
    cg.dropTemporary(nullptr);
    cg.dropTemporary(slot, slot);
    cg.dropTemporary(slot);
    auto ip = b.saveIP();
    b.ClearInsertionPoint();
    requireIR(!cg.hasDropFlag(ptr) && !cg.stackArrayBase(array), "no active block");
    requireIR(cg.copyStackBufferToHeap(slot) == slot, "detached slot");
    cg.enterTemporaryFrame();
    cg.dropTemporary(slot);
    cg.exitTemporaryFrame();
    cg.emitTemporaryDropsAbove(0);
    cg.emitCurrentScopeCleanups();
    cg.registerCleanup(slot);
    cg.trackArrayElements(ptr, num);
    cg.emitOwnedValueDrop(ptr, &text);
    cg.registerOwnedTemporary(ptr, cg.freeFunction);
    requireIR(cg.takeOwnedString(ptr) == ptr && cg.takeOwned(ptr, &text) == ptr && cg.adoptRuntimeString(ptr) == ptr,
              "detached ownership");
    cg.releaseString(ptr);
    cg.dropTensorValue(ptr);
    b.restoreIP(ip);
    cg.clearFreshTensor(slot);
    cg.forgetCleanup(slot);
    cg.forgetCleanup(ptr);
    cg.exitCleanupScope();
    scope.verify("cleanup");
}

void ownedKinds() {
    for (std::string name : {"Dict", "Set", "Shared", "Weak", "Future", "Unmanaged", "String", "Int"}) {
        FunctionScope scope;
        auto& cg = scope.cg;
        auto* ptr = scope.fn->getArg(1);
        std::unique_ptr<Type> t = std::make_unique<GenericType>(std::make_unique<ClassType>(name), std::vector<std::unique_ptr<Type>>{});
        if (name == "String" || name == "Int") t = std::make_unique<BasicType>(name);
        cg.enterCleanupScope();
        cg.registerOwnedValueCleanup(ptr, t.get());
        bool owned = name != "Int" && name != "Unmanaged";
        requireIR(cg.hasCleanup(ptr) == owned, "owned " + name);
        cg.forgetCleanup(ptr);
        cg.emitOwnedValueDrop(ptr, t.get());
        cg.exitCleanupScope();
        scope.verify(name);
    }
}

struct BogusLiteral : ValueNode {
    llvm::Value* ir;
    BogusLiteral(T token, llvm::Value* ir) : ValueNode("x", token), ir(ir) {}
    llvm::Value* codegen() override { return ir; }
};

void patternErrors() {
    using K = PatternNode::Kind;
    FunctionScope scope;
    auto& cg = scope.cg;
    auto& b = cg.builder;
    auto* fail = llvm::BasicBlock::Create(cg.context, "fail", scope.fn);
    auto stringRef = [] { return literal("abc", T::STRING_LITERAL); };
    auto intRef = [] { return literal(); };
    auto emptyRef = [] { return std::make_unique<UnitNode>(); };
    PatternNode p;
    auto reject = [&](const match_detail::ValueRef& ref) {
        requireIR(!match_detail::emitPatternTest(cg, p, ref, fail), "invalid pattern accepted");
    };
    p.kind = K::Literal;
    reject(intRef);
    p.literal = std::make_unique<UnitNode>();
    reject(intRef);
    p.literal = literal("x", T::REGEX_LITERAL);
    reject(emptyRef);
    reject(intRef);
    p.literal = std::make_unique<BogusLiteral>(T::REGEX_LITERAL, nullptr);
    reject(stringRef);
    p.literal = std::make_unique<BogusLiteral>(T::REGEX_LITERAL, b.getInt32(2));
    reject(stringRef);
    p.kind = K::Variant;
    reject(intRef);
    p.subpatterns.emplace_back(nullptr);
    requireIR(!match_detail::emitPayloadTests(cg, p, intRef, fail), "missing field");
    p.fieldNames.push_back("field");
    requireIR(match_detail::emitPayloadTests(cg, p, intRef, fail), "empty payload");
    match_detail::emitPatternBindings(p, intRef);
    auto bad = std::make_unique<PatternNode>();
    bad->kind = static_cast<K>(-1);
    p.subpatterns[0] = std::move(bad);
    requireIR(!match_detail::emitPayloadTests(cg, p, intRef, fail), "bad nested payload");
    b.CreateBr(fail);
    b.SetInsertPoint(fail);
    scope.verify("pattern validation");
}

void edgeMatches() {
    for (int i = 0; i < 7; ++i) {
        FunctionScope scope;
        auto& cg = scope.cg;
        MatchExpressionNode m;
        m.expression = literal();
        m.type = std::make_unique<BasicType>("Int");
        m.cases.emplace_back(std::make_unique<PatternNode>(), literal());
        m.patternsResolved = i < 3;
        if (i == 0) m.type = std::make_unique<ClassType>("Unit");
        if (i == 1) static_cast<PatternNode&>(*m.cases[0].first).kind = PatternNode::Kind::Literal;
        if (i == 2) m.cases[0].second = std::make_unique<ReturnStatementNode>();
        if (i == 3) {
            cg.builder.CreateRet(cg.builder.getInt32(2));
        }
        if (i == 4) m.cases[0].first = std::make_unique<BinaryExpressionNode>(literal(), "+", literal());
        if (i == 5) {
            m.expression = literal("x", T::STRING_LITERAL);
            m.cases[0].first = std::make_unique<BogusLiteral>(T::STRING_LITERAL, cg.builder.getInt32(3));
        }
        if (i == 6) {
            m.type.reset();
            auto ret = std::make_unique<ReturnStatementNode>();
            ret->expression = literal();
            m.cases[0].second = std::move(ret);
            m.cases[0].first = std::make_unique<UnitNode>();
        }
        m.normalizeCaseData();
        auto* v = m.codegen();
        requireIR((v != nullptr) == (i == 4), "match control flow " + std::to_string(i));
        if (i == 1 || i == 2 || i == 5) requireIR(cg.errorCount > 0, "missing match diagnostic");
        else scope.verify("match edge");
    }
}

void layouts() {
    FunctionScope scope;
    auto& cg = scope.cg;
    auto& b = cg.builder;
    const bool strict = isStrictOwnership();
    setStrictOwnership(false);
    ClassType record("Record");
    requireIR(!cg.structHoldsCounted(&record), "relaxed ownership");
    setStrictOwnership(true);
    auto* layout = llvm::StructType::create(cg.context, {b.getInt32Ty(), b.getPtrTy()}, "Record");
    auto addClass = [&](const std::string& name, llvm::Type* ir, bool isStruct) {
        auto symbol = std::make_unique<ClassSymbol>(name, ir, "");
        symbol->isStruct = isStruct;
        auto* result = symbol.get();
        requireIR(cg.symbolTable.addSymbol(name, std::move(symbol)), "class registration " + name);
        return result;
    };
    addClass("Record", layout, true);
    auto& fields = cg.declaredStructFields["Record"];
    fields.emplace_back(nullptr);
    fields.emplace_back(std::make_unique<BasicType>("String"));
    fields.emplace_back(std::make_unique<BasicType>("Int"));
    requireIR(cg.structHoldsCounted(&record), "counted field");
    auto* release = cg.structHeapDropFunction(&record);
    requireIR(release && release == cg.structHeapDropFunction(&record), "heap drop cache");
    cg.emitStructCount(nullptr, &record, true);
    auto* slot = b.CreateAlloca(layout);
    auto saved = b.saveIP();
    b.ClearInsertionPoint();
    cg.emitStructCount(slot, &record, true);
    b.restoreIP(saved);
    cg.enterCleanupScope();
    cg.registerArrayElementsCleanup(slot, &record, 1);
    requireIR(cg.hasCleanup(slot), "array struct cleanup");
    cg.forgetCleanup(slot);
    cg.registerOwnedValueCleanup(slot, &record);
    cg.exitCleanupScope();
    ProgramNode program;
    auto decl = std::make_unique<ClassDeclarationNode>();
    decl->name = "Record";
    decl->isStruct = true;
    decl->body = std::make_unique<ClassBodyNode>();
    decl->constructorParams.push_back(std::make_unique<ParameterNode>("payload",
        std::make_unique<BoxType>(std::make_unique<BasicType>("Int"))));
    program.statements.push_back(std::move(decl));
    requireIR(lowerSugar(&program) && isMoveOnlyStruct("Record"), "move-only record");
    requireIR(cg.takeOwned(slot, &record) == slot, "direct move");
    auto* plain = b.CreateLoad(b.getInt32Ty(), b.CreateStructGEP(layout, slot, 0));
    requireIR(cg.takeOwned(plain, &record) == plain, "scalar storage");
    for (std::string name : {"Option$Record", "Result$Record", "Other", ""}) {
        std::vector<llvm::Type*> members = {b.getInt32Ty(), layout};
        auto* wrapper = name.empty() ? llvm::StructType::get(cg.context, members)
                                     : llvm::StructType::create(cg.context, members, name);
        auto* object = b.CreateAlloca(wrapper);
        auto* payload = b.CreateStructGEP(wrapper, object, 1);
        auto* loaded = b.CreateLoad(layout, payload);
        requireIR(cg.takeOwned(loaded, &record) == loaded, "payload transfer");
        auto* store = llvm::dyn_cast<llvm::StoreInst>(&b.GetInsertBlock()->back());
        bool invalidated = store && store->getValueOperand() == b.getInt32(-1);
        requireIR(invalidated == (name == "Option$Record" || name == "Result$Record"), "discriminant after move");
    }
    ProgramNode emptyProgram;
    requireIR(lowerSugar(&emptyProgram), "reset record classification");
    BasicType nat("Nat");
    requireIR(!cg.enumFieldReleaseFunction(&nat), "absent reference layout");
    StructType native("NativeRecord");
    cg.symbolTable.addSymbol("NativeRecord", std::make_unique<StructSymbol>("NativeRecord", layout));
    requireIR(cg.getLLVMType(&native) == layout, "struct type");
    ClassType forward("Forward");
    auto* opaque = llvm::StructType::create(cg.context, "Forward");
    auto* symbol = addClass("Forward", opaque, false);
    cg.generatingCode = true;
    requireIR(cg.getLLVMType(&forward) == opaque && !cg.classDropFunction(&forward), "opaque class");
    symbol->classType = nullptr;
    requireIR(!cg.getLLVMType(&forward) && !cg.classDropFunction(&forward), "incomplete class");
    symbol->classType = b.getPtrTy();
    requireIR(cg.getLLVMType(&forward) == b.getPtrTy(), "opaque handle");
    auto* dropType = llvm::FunctionType::get(b.getVoidTy(), { b.getPtrTy() }, false);
    for (bool isEnum : {false, true}) {
        for (std::string name : {"Incomplete", "Missing", "Forward"}) {
            if (name == "Incomplete" && !cg.symbolTable.lookupClass(name)) addClass(name, opaque, false);
            auto* drop = llvm::Function::Create(dropType, llvm::Function::InternalLinkage, "drop", cg.module.get());
            cg.pendingBodies.push_back({drop, std::make_unique<ClassType>(name), isEnum});
        }
    }
    cg.finalizeOwnershipFunctions();
    cg.finalizeOwnershipFunctions();
    for (const auto& pending : cg.pendingBodies)
        requireIR(!pending.function->empty() && !llvm::verifyFunction(*pending.function, &llvm::errs()), "drop fallback");
    auto templ = std::make_unique<TemplateSymbol>();
    templ->name = "Container";
    cg.symbolTable.addSymbol("Container", std::move(templ));
    GenericType generic(std::make_unique<ClassType>("Container"), {});
    requireIR(!cg.getLLVMType(&generic), "missing generic");
    generic.typeArguments.emplace_back(std::make_unique<BasicType>("Int"));
    auto* inst = addClass("Container$Int", nullptr, true);
    requireIR(!cg.getLLVMType(&generic), "unavailable generic layout");
    inst->classType = layout;
    requireIR(cg.getLLVMType(&generic) == layout, "instantiated generic");
    ArrayType array;
    requireIR(!cg.arrayDropFunction(&array), "missing array element");
    TypeVariableType variable;
    requireIR(!cg.getLLVMType(&variable), "unresolved type variable");
    setStrictOwnership(strict);
    scope.verify("layouts");
}

void sharedSelectResult() {
    struct StringChoice final : UnitNode {
        llvm::Value* codegen() override {
            auto& cg = tessera::currentSession().codegen();
            auto* fn = cg.builder.GetInsertBlock()->getParent();
            auto* text = cg.adoptRuntimeString(fn->getArg(1));
            auto* condition = cg.builder.CreateIsNull(fn->getArg(0));
            return cg.builder.Insert(llvm::SelectInst::Create(condition, text, text));
        }
    };
    FunctionScope scope;
    auto& cg = scope.cg;
    cg.enterTemporaryFrame();
    BlockNode block;
    block.statements.push_back(std::make_unique<StringChoice>());
    requireIR(llvm::isa<llvm::SelectInst>(block.codegen()), "pointer select returned from block");
    requireIR(CleanupTestAccess::ownsStringOnce(cg, scope.fn->getArg(1)), "shared string promoted once");
    cg.exitTemporaryFrame();
    scope.verify("shared select result");
}

void nestedFrames() {
    FunctionScope scope;
    auto& cg = scope.cg;
    auto& b = cg.builder;
    auto* outer = scope.fn;
    auto* ptr = outer->getArg(1);
    auto* slot = b.CreateAlloca(b.getInt8Ty());
    auto* data = cg.allocateArray(b.getInt8Ty(), b.getInt32(3), CodeGenerator::ArrayStorage::Stack, "data");
    cg.markFreshTensor(slot);
    cg.enterCleanupScope();
    cg.registerCleanup(ptr);
    cg.enterTemporaryFrame();
    auto* nested = llvm::Function::Create(outer->getFunctionType(), llvm::Function::InternalLinkage, "nested", cg.module.get());
    auto ip = b.saveIP();
    b.SetInsertPoint(llvm::BasicBlock::Create(cg.context, "entry", nested));
    requireIR(!cg.stackArrayBase(data) && !cg.hasDropFlag(ptr), "isolate stack allocation");
    cg.dropTemporary(slot);
    cg.registerOwnedTemporary(nested->getArg(1), cg.freeFunction);
    cg.adoptRuntimeString(nested->getArg(1));
    cg.enterTemporaryFrame();
    cg.promoteTemporaryString(nested->getArg(1));
    cg.exitTemporaryFrame();
    cg.exitTemporaryFrame();
    b.CreateRet(nested->getArg(0));
    requireIR(!llvm::verifyFunction(*nested, &llvm::errs()), "nested scope");
    b.restoreIP(ip);
    cg.forgetCleanup(ptr);
    cg.exitCleanupScope();
    auto* cond = b.CreateICmpEQ(outer->getArg(0), b.getInt32(0));
    auto* select = b.CreateSelect(cond, ptr, slot);
    ClassType resource("Resource");
    requireIR(cg.takeOwned(select, &resource) == select, "ownership through select");
    cg.adoptRuntimeString(ptr);
    cg.enterTemporaryFrame();
    b.CreateRet(b.getInt32(1));
    cg.dropTemporary(slot);
    cg.emitTemporaryDropsAbove(0);
    cg.exitTemporaryFrame();
    scope.verify("outer scope");
}

void cachedLayouts() {
    FunctionScope scope;
    auto& cg = scope.cg;
    auto& b = cg.builder;
    auto* ptr = b.getPtrTy();
    auto* layout = llvm::StructType::create(cg.context, {ptr, ptr, ptr}, "Payload");
    auto* signature = llvm::FunctionType::get(b.getVoidTy(), {ptr}, false);
    auto drop = [&] { return llvm::Function::Create(signature, llvm::Function::InternalLinkage, "release", cg.module.get()); };
    auto& table = cg.symbolTable;
    auto add = [&](const std::string& name, llvm::Type* ir, bool record) {
        auto owned = std::make_unique<ClassSymbol>(name, ir, "");
        auto* cls = owned.get();
        cls->isStruct = record;
        requireIR(table.addSymbol(name, std::move(owned)), name);
        return cls;
    };
    auto field = [](ClassSymbol* cls, const std::string& name, std::unique_ptr<Type> type) {
        cls->constructorParamOrder.push_back(name);
        auto arg = std::make_unique<Symbol>();
        arg->name = name;
        arg->type = std::move(type);
        cls->constructorParams.emplace(name, std::move(arg));
    };
    ClassType payload("Payload");
    auto* cls = add("Payload", layout, false);
    field(cls, "string", std::make_unique<BasicType>("String"));
    field(cls, "int", std::make_unique<BasicType>("Int"));
    field(cls, "boxed", std::make_unique<BoxType>(std::make_unique<BasicType>("Int")));
    field(cls, "extra", std::make_unique<BasicType>("String"));
    field(cls, "untyped", nullptr);
    cls->constructorParamOrder.push_back("removed");
    cls->constructorParamOrder.push_back("empty");
    cls->constructorParams["empty"] = nullptr;
    llvm::Function::Create(llvm::FunctionType::get(b.getVoidTy(), false),
                           llvm::Function::ExternalLinkage, "Payload_drop", cg.module.get());
    auto* release = drop();
    cg.emitEnumReleaseBody(release, &payload);
    requireIR(!llvm::verifyFunction(*release, &llvm::errs()), "enum payload");
    auto* destroy = drop();
    cg.emitClassDropBody(destroy, &payload);
    requireIR(!llvm::verifyFunction(*destroy, &llvm::errs()), "class payload");
    struct MissingArray final : Type {
        MissingArray() : Type(Kind::ARRAY, "Array") {}
        std::unique_ptr<Type> clone() override { return std::make_unique<MissingArray>(); }
    } incompleteArray;
    requireIR(!cg.arrayDropFunction(&incompleteArray), "missing array metadata");
    auto pair = std::make_unique<TupleType>();
    pair->elementTypes.emplace_back(std::make_unique<BoxType>(std::make_unique<BasicType>("Int")));
    std::unique_ptr<Type> tuple = std::move(pair);
    ArrayType tuples(tuple, 1);
    requireIR(!cg.arrayDropFunction(&tuples), "non-pointer owned elements");
    auto* mixed = llvm::StructType::create(cg.context, {ptr, cg.getLLVMType(tuple.get())}, "MixedFields");
    add("MixedFields", mixed, true);
    auto& fields = cg.declaredStructFields["MixedFields"];
    fields.emplace_back(std::make_unique<BasicType>("String"));
    fields.emplace_back(std::move(tuple));
    ClassType mixedType("MixedFields");
    auto* count = cg.structCountFunction(&mixedType, false);
    requireIR(count && !llvm::verifyFunction(*count, &llvm::errs()), "non-pointer owned fields");
    ClassType absent("NoLayout");
    std::unique_ptr<Type> unknownClass = std::make_unique<ClassType>("NoLayout");
    ArrayType unknownElements(unknownClass, 1);
    requireIR(!cg.arrayDropFunction(&unknownElements), "unresolved array layout");
    FunctionType missingClosure;
    requireIR(!cg.enumFieldReleaseFunction(&missingClosure), "closure lacks enum layout");
    requireIR(!cg.classDropFunction(nullptr) && !cg.classDropFunction(&absent), "absent drop");
    cg.enterCleanupScope();
    cg.registerOwnedValueCleanup(scope.fn->getArg(1), &absent);
    requireIR(cg.forgetCleanup(scope.fn->getArg(1)), "reference fallback");
    cg.exitCleanupScope();
    ClassType nat("Nat");
    requireIR(!cg.enumFieldReleaseFunction(&nat) && !cg.classDropFunction(&nat), "missing native layout");
    auto* opaque = llvm::StructType::create(cg.context, "Deferred");
    add("Deferred", opaque, true);
    ClassType deferred("Deferred");
    requireIR(cg.getLLVMType(&deferred) == opaque, "defer generation");
    cg.declaredStructFields["Deferred"].emplace_back(std::make_unique<BasicType>("String"));
    requireIR(cg.structCountFunction(&deferred, false), "opaque counted struct");
    add("NoStorage", nullptr, true);
    cg.declaredStructFields["NoStorage"].emplace_back(std::make_unique<BasicType>("String"));
    ClassType noStorage("NoStorage");
    requireIR(cg.structCountFunction(&noStorage, false), "missing counted layout");
    table.addSymbol("IncompleteValue", std::make_unique<StructSymbol>("IncompleteValue", nullptr));
    ClassType incomplete("IncompleteValue");
    requireIR(!cg.getLLVMType(&incomplete), "missing value layout");
    GenericType nonTemplate(std::make_unique<ClassType>("Payload"), {});
    requireIR(cg.getLLVMType(&nonTemplate)->isPointerTy(), "library reference");
    table.enterScope();
    auto tmpl = std::make_unique<TemplateSymbol>();
    tmpl->name = "CacheProbe";
    tmpl->typeParameters = {"T", "U"};
    auto model = std::make_unique<ClassDeclarationNode>();
    auto* declaration = model.get();
    tmpl->declaration = std::move(model);
    table.addSymbol("CacheProbe", std::move(tmpl));
    std::vector<std::unique_ptr<Type>> args;
    args.emplace_back(std::make_unique<BasicType>("Int"));
    auto name = templateInstanceName("CacheProbe", args);
    auto* instance = add(name, layout, true);
    field(instance, "item", std::make_unique<TypeVariableType>("T"));
    field(instance, "size", std::make_unique<BasicType>("Int"));
    ClassType applied(name);
    requireIR(instantiateTemplateClass("CacheProbe", args) == instance, "cached generic");
    declaration->constructorParams.emplace_back(std::make_unique<UnitNode>());
    declaration->constructorParams.emplace_back(std::make_unique<ParameterNode>());
    requireIR(cg.structFieldTypes(&applied).size() == 1, "untyped parameter");
    auto body = std::make_unique<ClassBodyNode>();
    body->fields.emplace_back(std::make_unique<UnitNode>());
    auto member = std::make_unique<VariableDeclarationNode>();
    member->type = std::make_unique<BasicType>("Int");
    body->fields.push_back(std::move(member));
    declaration->body = std::move(body);
    requireIR(cg.structFieldTypes(&applied).size() == 2, "generic fields");
    auto* generated = drop();
    cg.emitClassDropBody(generated, &applied);
    requireIR(!llvm::verifyFunction(*generated, &llvm::errs()), "generic destruction");
    auto* cache = dynamic_cast<TemplateSymbol*>(table.lookup("CacheProbe"));
    cache->classInstantiations.erase(name);
    instance->classType = nullptr;
    auto* uncached = drop();
    cg.emitClassDropBody(uncached, &applied);
    requireIR(uncached->empty(), "unavailable generic storage");
    uncached->eraseFromParent();
    instance->classType = layout;
    table.exitScope();
    auto* orphan = drop();
    cg.emitClassDropBody(orphan, &applied);
    requireIR(orphan->empty(), "missing generic");
    orphan->eraseFromParent();
    add(name, layout, true);
    requireIR(cg.structFieldTypes(&applied).empty(), "stale layout");
    generated = drop();
    cg.emitClassDropBody(generated, &applied);
    requireIR(!llvm::verifyFunction(*generated, &llvm::errs()), "orphan destruction");
    scope.verify("cached layouts");
}

void hooks() {
    FunctionScope scope;
    auto& cg = scope.cg;
    auto& b = cg.builder;
    auto* ptr = scope.fn->getArg(1);
    auto* cond = b.CreateICmpEQ(scope.fn->getArg(0), b.getInt32(1));
    auto* selected = b.CreateSelect(cond, ptr, ptr);
    cg.emitAllCleanupsExcept(selected);
    auto* nullPtr = llvm::ConstantPointerNull::get(b.getPtrTy());
    cg.enterCleanupScope();
    auto ip = b.saveIP();
    b.ClearInsertionPoint();
    cg.registerCleanup(nullPtr);
    b.restoreIP(ip);
    cg.emitCurrentScopeCleanups();
    cg.exitCleanupScope();
    cg.enterTemporaryFrame();
    cg.enterTemporaryFrame();
    cg.adoptRuntimeString(ptr);
    cg.promoteTemporaryString(ptr);
    cg.exitTemporaryFrame();
    cg.exitTemporaryFrame();
    auto* pair = llvm::StructType::get(cg.context, {b.getInt32Ty(), b.getInt32Ty()});
    auto* sig = llvm::FunctionType::get(pair, {b.getPtrTy(), b.getPtrTy()}, false);
    auto* fn = llvm::Function::Create(sig, llvm::Function::ExternalLinkage, "make_pair", cg.module.get());
    cg.markOwnedParameters("make_pair", {true});
    cg.structResultFunctions["make_pair"] = cg.freeFunction;
    cg.structResultFunctions["free"] = cg.freeFunction;
    auto* v = b.CreateCall(fn, {ptr, ptr});
    cg.registerStringTemporary(v);
    b.CreateCall(cg.freeFunction, {nullPtr});
    cg.enterTemporaryFrame();
    auto* nested = llvm::Function::Create(scope.fn->getFunctionType(), llvm::Function::InternalLinkage, "inner", cg.module.get());
    ip = b.saveIP();
    b.SetInsertPoint(llvm::BasicBlock::Create(cg.context, "entry", nested));
    b.CreateCall(fn, {nullPtr, nullPtr});
    b.CreateRet(nested->getArg(0));
    b.restoreIP(ip);
    cg.exitTemporaryFrame();
    requireIR(!llvm::verifyFunction(*nested, &llvm::errs()), "isolated result hook");
    auto* ownerSlot = b.CreateAlloca(b.getPtrTy());
    b.CreateStore(nullPtr, ownerSlot);
    requireIR(CleanupTestAccess::withoutOwner(cg, ownerSlot), "incomplete cleanup metadata");
    auto* release = cg.rcReleaseFunction();
    auto* callback = new llvm::GlobalVariable(*cg.module, b.getPtrTy(), true,
        llvm::GlobalValue::InternalLinkage, release, "release.callback");
    auto* consumer = llvm::Function::Create(release->getFunctionType(), llvm::Function::ExternalLinkage,
        "consume.callback", cg.module.get());
    b.CreateCall(consumer, {release});
    release->setName("original.release");
    auto* variable = llvm::Function::Create(llvm::FunctionType::get(b.getVoidTy(), true),
        llvm::Function::ExternalLinkage, "csec_rc_release", cg.module.get());
    auto* empty = b.CreateCall(variable, {});
    cg.elideConstantRefcounts();
    requireIR(empty->getParent() && callback->getInitializer() == release, "nonstandard release");
    variable->setName("variable.release");
    release->setName("csec_rc_release");
    auto* extra = llvm::FunctionType::get(b.getVoidTy(), {b.getPtrTy(), b.getInt32Ty()}, false);
    auto* other = b.CreateCall(extra, release, {ptr, b.getInt32(1)});
    cg.elideConstantRefcounts();
    requireIR(other->getParent() == b.GetInsertBlock(), "preserve incompatible call signatures");
    other->eraseFromParent();
    scope.verify("hooks");
}
}
void testCodegen() {
    struct Diagnostics {
        std::ostringstream text;
        std::streambuf* saved = std::cerr.rdbuf(text.rdbuf());
        ~Diagnostics() { std::cerr.rdbuf(saved); }
    } errors;
    checkSessionErrors();
    patternErrors();
    edgeMatches();
    checkConditions();
    rawMatches();
    resolvedMatches();
    types();
    layouts();
    cachedLayouts();
    hooks();
    sharedSelectResult();
    nestedFrames();
    cleanups();
    ownedKinds();
}
