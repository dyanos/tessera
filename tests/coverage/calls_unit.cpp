#include "type_checker.h"
#include "dict_support.h"
#include "LambdaExpressionNode.h"
#include "call_ir_internal.h"
#include "FunctionDeclarationNode.h"
#include "ValueNode.h"
#include "IdentifierNode.h"
#include "codegen.h"
#include "intrinsics.h"
#include "dispatch.h"
#include "lexer.h"
#include "parser.h"
#include "ProgramNode.h"
#include <llvm/IR/Verifier.h>
#include <iostream>
#include <iterator>
#include <sstream>

namespace {
struct Argument final : ValueNode {
    llvm::Value* raw;
    std::string declared;
    Argument(llvm::Value* value, std::string name) : raw(value), declared(std::move(name)) {}
    llvm::Value* codegen() override { return raw; }
    std::unique_ptr<Type> getType() override {
        if (declared.empty()) return nullptr;
        return std::make_unique<BasicType>(declared);
    }
};

struct Diagnostics {
    std::ostringstream text;
    std::streambuf* saved = std::cerr.rdbuf(text.rdbuf());
    ~Diagnostics() { std::cerr.rdbuf(saved); }
};

void require(bool result, const std::string& message) {
    if (!result) throw std::runtime_error("call lowering: " + message);
}

void checkCall(const std::string& name, const std::string& signature, const std::string& expected) {
    auto& cg = tessera::currentSession().codegen();
    auto& ir = cg.builder;
    FunctionCallNode call;
    call.functionName = name;
    for (char arg : signature) {
        switch (arg) {
            case 's': call.arguments.emplace_back(std::make_unique<Argument>(llvm::ConstantPointerNull::get(ir.getPtrTy()), "String")); break;
            case 'd': call.arguments.emplace_back(std::make_unique<Argument>(llvm::ConstantFP::get(ir.getDoubleTy(), 1), "Double")); break;
            case 'l': call.arguments.emplace_back(std::make_unique<Argument>(ir.getInt64(1), "Long")); break;
            case 'i': call.arguments.emplace_back(std::make_unique<Argument>(ir.getInt32(1), "Int")); break;
            case 'p': call.arguments.emplace_back(std::make_unique<Argument>(ir.CreateAlloca(ir.getInt64Ty()), "Long")); break;
            case 'w': call.arguments.emplace_back(std::make_unique<Argument>(llvm::ConstantInt::get(ir.getIntNTy(128), 2), "Long")); break;
            default: throw std::logic_error("invalid call fixture");
        }
    }
    auto type = call.getType();
    if (!expected.empty()) {
        require(type && type->getName() == expected, name + " expected " + expected + ", got " + (type ? type->getName() : "null"));
        auto* result = call.codegen();
        require(result && result->getType() == cg.getLLVMType(type.get()), name + " LLVM type");
    }
    Diagnostics errors;
    call.arguments.clear();
    if (signature.empty()) call.arguments.push_back(std::make_unique<Argument>(ir.getInt32(0), "Int"));
    require(!call.codegen() && !errors.text.str().empty(), name + " invalid arity");
}

void fallbackCalls() {
    auto& ir = tessera::currentSession().codegen().builder;
    auto* number = ir.getInt32(42);
    auto* pointer = llvm::ConstantPointerNull::get(ir.getPtrTy());
    auto generate = [&](std::string name, std::vector<std::string> types) {
        FunctionCallNode call;
        call.functionName = name;
        for (auto& type : types) {
            llvm::Value* argument = number;
            if (type == "Tensor" || type == "String") argument = pointer;
            if (type == "Unit" || type.empty()) argument = nullptr;
            call.arguments.push_back(std::make_unique<Argument>(argument, type));
        }
        auto type = call.getType();
        require(type != nullptr, name + " inferred type");
        return call.codegen();
    };
    for (auto name : {"print", "println"}) {
        require(!generate(name, {"Bool", "Char", "Nat", "Unit", "", "Int"}), name);
    }
    auto* predicate = generate("__token_matches", {"String", "Int", "Int", "String"});
    require(predicate && predicate->getType()->isIntegerTy(1), "token predicate");
    for (auto name : {"clone", "Weak"}) {
        Diagnostics errors;
        require(generate(name, {"Int"}) == number && !errors.text.str().empty(), name);
    }
    require(!generate("print", {"Unit"}), "void argument");
    require(generate("$expanded", {"Int"}) == number, "macro expansion result");
    require(!generate("$validated", {"Int"}), "validated block");
    auto* integer = generate("Int", {"ui32"});
    auto* wide = generate("Long", {"ui32"});
    require(integer && integer->getType()->isIntegerTy(32), "fixed integer conversion");
    require(wide && wide->getType()->isIntegerTy(64), "fixed integer widening");
    for (auto name : {"outerProduct", "tensorProduct", "innerProduct", "mse"}) {
        for (auto first : {"Int", "Tensor"}) {
            Diagnostics errors;
            require(!generate(name, {first, "Int"}) && !errors.text.str().empty(), name);
        }
    }
    for (auto name : {"sum", "norm", "mean", "transpose", "adjoint", "conjugate", "relu", "softmax", "gcd"}) {
        Diagnostics errors;
        require(!generate(name, {"Int"}) && !errors.text.str().empty(), name);
    }
    for (auto name : {"Shared", "Weak", "clone"}) {
        Diagnostics errors;
        require(!generate(name, {}), name);
    }
    for (auto name : {"unknownFunction", "free"}) {
        Diagnostics errors;
        generate(name, {"Int"});
        require(!errors.text.str().empty(), name);
    }
}

void adjustedCalls(CodeGenerator& cg) {
    using namespace call_ir;
    auto& b = cg.builder;
    auto* aggregate = llvm::ArrayType::get(b.getInt8Ty(), 2);
    auto* array = llvm::Constant::getNullValue(aggregate);
    auto* i = b.getInt32(4);
    auto* ptr = llvm::ConstantPointerNull::get(b.getPtrTy());
    for (const auto& [value, expected] : std::vector<std::pair<llvm::Value*, std::string>>{
        {i, "Int"}, {b.getInt64(1), "Long"}, {b.getInt16(1), "Short"}, {b.getInt8(1), "Byte"},
        {b.getTrue(), "Boolean"}, {llvm::ConstantFP::get(b.getFloatTy(), 1), "Float"},
        {llvm::ConstantFP::get(b.getDoubleTy(), 1), "Double"}, {ptr, "String"}})
        require(inferTypeFromLLVM(value)->getName() == expected, "infer " + expected);
    for (auto* v : std::vector<llvm::Value*>{nullptr, array})
        require(inferTypeFromLLVM(v)->getKind() == Type::Kind::UNKNOWN, "unknown LLVM type");
    for (auto* t : std::vector<llvm::Type*>{b.getInt32Ty(), b.getDoubleTy(), b.getPtrTy(), aggregate})
        require(defaultValueForReturnType(t) == llvm::Constant::getNullValue(t), "zero initializer");
    require(!defaultValueForReturnType(nullptr) && !defaultValueForReturnType(b.getVoidTy()), "no return value");
    require(!createCallWithAdjustedArgs(nullptr, {}), "missing function");
    require(!createTypedCallWithAdjustedArgs(nullptr, nullptr, {}), "missing signature");
    require(coerceArgumentToParameterType(i, nullptr) == i, "missing parameter type");
    for (auto* value : {i, b.getInt64(3)})
        require(coerceArgumentToParameterType(value, b.getPtrTy())->getType()->isPointerTy(), "Nat conversion");
    auto* type = llvm::FunctionType::get(b.getInt32Ty(), {b.getInt32Ty()}, false);
    auto* callee = llvm::Function::Create(type, llvm::Function::ExternalLinkage, "check_adjustment", cg.module.get());
    require(createTypedCallWithAdjustedArgs(type, nullptr, {}) == b.getInt32(0), "missing callee");
    for (auto args : std::vector<std::vector<llvm::Value*>>{{}, {nullptr}, {array}}) {
        require(createCallWithAdjustedArgs(callee, args) == b.getInt32(0), "bad direct argument");
        require(createTypedCallWithAdjustedArgs(type, callee, args) == b.getInt32(0), "bad indirect argument");
    }
    require(llvm::isa<llvm::CallInst>(createTypedCallWithAdjustedArgs(type, callee, {b.getInt8(4)})), "promote byte");
    auto* empty = llvm::FunctionType::get(b.getVoidTy(), false);
    auto* action = llvm::Function::Create(empty, llvm::Function::ExternalLinkage, "check_action", cg.module.get());
    require(createTypedCallWithAdjustedArgs(empty, action, {})->getType()->isVoidTy(), "void indirect call");
}

void nativeEdges(CodeGenerator& cg) {
    using namespace call_ir;
    for (auto lower : {codegenNativeIOCall, codegenNativeScalarMathCall, codegenNativeDynamicLibraryCall})
        require(!lower("unsupported", {}, {}), "unknown typed call");
    require(call_resolution::builtin("unsupported").family == call_resolution::Family::None, "unknown runtime call");
    for (auto lower : {codegenNativeSimulationCall, codegenBuiltinOdeCall})
        require(!lower("unsupported", {}), "unknown native call");
    require(!codegenNativeMicrothreadCall("unsupported", {}, {}), "unknown microthread call");
    auto& b = cg.builder;
    auto* ptr = llvm::ConstantPointerNull::get(b.getPtrTy());
    auto* num = b.getInt32(1);
    for (auto* bad : std::vector<llvm::Value*>{nullptr, num}) {
        Diagnostics errors;
        require(!codegenNativeMicrothreadCall("spawn", {}, {bad}) && !errors.text.str().empty(), "missing closure");
    }
    for (auto* value : std::vector<llvm::Value*>{nullptr, ptr}) {
        require(codegenNativeScalarMathCall("sin", {value}, {})->getType()->isDoubleTy(), "numeric default");
        require(codegenNativeDynamicLibraryCall("callNative0", {value}, {})->getType()->isIntegerTy(64), "handle default");
    }
    std::vector<std::unique_ptr<Type>> types;
    types.push_back(nullptr);
    types.push_back(std::make_unique<BasicType>("Tensor"));
    types.push_back(std::make_unique<BasicType>("Int"));
    for (auto lower : {codegenNativeScalarMathCall, codegenNativeDynamicLibraryCall})
        require(!lower("unknown", {ptr, ptr, nullptr}, types), "incomplete argument metadata");
    const auto& connect = call_resolution::builtin("tcpConnect").runtime;
    for (auto* value : std::vector<llvm::Value*>{nullptr, num, llvm::ConstantPointerNull::get(b.getPtrTy(1))})
        require(codegenRuntimeCall("tcpConnect", connect, {value, num})->getType()->isIntegerTy(64), "host coercion");
    {
        Diagnostics errors;
        require(!codegenRuntimeCall("tcpConnect", connect, {ptr}) &&
                errors.text.str().find("tcpConnect(host, port) requires two arguments") != std::string::npos,
                "network argument count");
    }
    {
        Diagnostics errors;
        auto four = connect;
        four.display = "host, port, timeout, attempts";
        four.parameters.resize(4, connect.parameters.back());
        require(!codegenRuntimeCall("retryConnect", four, {ptr, num}) &&
                errors.text.str().find("requires 4 arguments") != std::string::npos, "long runtime signature");
    }
    {
        auto* promoted = llvm::ConstantFP::get(b.getDoubleTy(), 1.25);
        call_resolution::Types declared;
        declared.push_back(std::make_unique<BasicType>("Float"));
        codegenNativeIOCall("print", {promoted}, declared);
        auto* print = llvm::dyn_cast<llvm::CallInst>(&*std::prev(b.GetInsertPoint()));
        require(print && print->getCalledFunction()->getName() == "csec_print_double" &&
                print->getArgOperand(0) == promoted, "promoted Float uses the Double ABI");
    }
    require(!codegenNativeIOCall("print", {num}, {}), "untyped printing");
    types.clear();
    types.push_back(std::make_unique<BasicType>("ui32"));
    types.push_back(std::make_unique<BasicType>("Nat"));
    require(!codegenNativeIOCall("print", {num, ptr}, types), "integer printing");
    auto* fn = llvm::Function::Create(llvm::FunctionType::get(b.getVoidTy(), false), llvm::Function::ExternalLinkage,
                                      "check_integral", cg.module.get());
    llvm::IRBuilderBase::InsertPointGuard guard(b);
    b.SetInsertPoint(llvm::BasicBlock::Create(cg.context, "entry", fn));
    auto* integrand = llvm::Function::Create(llvm::FunctionType::get(b.getDoubleTy(), {b.getDoubleTy()}, false),
        llvm::Function::ExternalLinkage, "integrand", cg.module.get());
    require(codegenBuiltinOdeCall("integral", {integrand, b.getInt32(0), num, b.getInt64(8)})->getType()->isDoubleTy(), "integral");
    emitAxisCheck(cg, "fixed", {{0, 0}, {0, 1}, 4, "axis"}, {ptr});
    b.CreateRetVoid();
}

void checkDispatchBorrow() {
    for (bool eligible : {false, true}) {
        tessera::CompilerSession session;
        dispatch::options().experimental = true;
        auto tokens = Lexer(std::string(
            "external def retainTensor(a: &Tensor<Float, 2>): Int;\n"
            "[@Dispatch] def copyTensor(a: &Tensor<Float, 2>, n: Int): Tensor<Float, 2> = clone(a)\n"
            "[@Specialize(copyTensor, 1)] def saveTensor(a: &Tensor<Float, 2>, n: Int): Tensor<Float, 2>\n"
            "requires n == 2 { retainTensor(&a); return clone(a); }\n"
            "def main(): Int { val local = Tensor<Float, 2>(); val out = copyTensor(&local, ") +
            (eligible ? "2" : "1") + "); return 0; }").tokenize();
        auto root = Parser(tokens).parse();
        require(dispatch::prepare(root.get(), ""), "register tensor specialization");
        Diagnostics diagnostics;
        TypeChecker checker;
        root->accept(checker);
        require(checker.hasErrors() == eligible && (!eligible ||
                diagnostics.text.str().find("a stack Tensor cannot escape") != std::string::npos),
                "reject escaping stack tensor only for an eligible specialization: " + diagnostics.text.str());
    }
}

void checkDispatch() {
    tessera::CompilerSession session;
    auto& cg = session.codegen();
    auto& b = cg.builder;
    auto tokens = Lexer(
        "[@Dispatch] def guarded(n: Int): Int = n\n"
        "[@Specialize(guarded, 1)] def positive(n: Int): Int requires n > 0 { return n; }\n").tokenize();
    auto root = Parser(tokens).parse();
    dispatch::options().experimental = true;
    dispatch::options().runtime = true;
    require(dispatch::prepare(root.get(), ""), "register guarded specialization");
    auto& declarations = static_cast<ProgramNode&>(*root).statements;
    auto& general = static_cast<FunctionDeclarationNode&>(*declarations.at(0));
    auto& fast = static_cast<FunctionDeclarationNode&>(*declarations.at(1));
    auto* ordinary = general.declarePrototype();
    require(ordinary != nullptr, "general dispatch prototype");
    auto* caller = llvm::Function::Create(ordinary->getFunctionType(), llvm::Function::ExternalLinkage,
                                          "checkedDispatch", cg.module.get());
    b.SetInsertPoint(llvm::BasicBlock::Create(cg.context, "entry", caller));
    auto* input = caller->getArg(0);
    FunctionCallNode dynamic, direct;
    dynamic.functionName = direct.functionName = general.name;
    dynamic.arguments.push_back(std::make_unique<Argument>(input, "Int"));
    direct.arguments.push_back(std::make_unique<ValueNode>("7", TokenType::INTEGER_LITERAL));
    dispatch::bind(dynamic, &general);
    dispatch::bind(direct, &general);
    require(dispatch::finish(false), "resolve static and runtime dispatch");
    auto rejectTarget = [&]() {
        Diagnostics diagnostics;
        require(!dynamic.codegen() && diagnostics.text.str().find("Invalid dispatch target 'positive'") != std::string::npos,
                "reject missing or incompatible specialization");
    };
    rejectTarget();
    auto target = std::make_unique<FunctionSymbol>(fast.name, fast.getType(), nullptr, false, SymbolType::FUNCTION);
    auto* selected = target.get();
    require(cg.symbolTable.addSymbol(fast.name, std::move(target)), "register specialization signature");
    rejectTarget();
    selected->function = cg.mainFunction;
    rejectTarget();
    auto* specialized = llvm::Function::Create(ordinary->getFunctionType(), llvm::Function::ExternalLinkage,
                                               fast.name, cg.module.get());
    selected->function = specialized;
    auto* call = llvm::dyn_cast_or_null<llvm::CallInst>(direct.codegen());
    require(call && call->getCalledFunction() == specialized, "constant selects specialization directly");
    auto* result = llvm::dyn_cast_or_null<llvm::PHINode>(dynamic.codegen());
    require(result && result->getNumIncomingValues() == 2, "runtime dispatch merges both values");
    for (unsigned i = 0; i < 2; ++i) {
        auto* branch = llvm::dyn_cast<llvm::CallInst>(result->getIncomingValue(i));
        require(branch && branch->getCalledFunction() == (i == 0 ? specialized : ordinary) &&
                branch->getArgOperand(0) == input, "guard routes the original argument");
    }
    using Cmp = llvm::CmpInst;
    for (auto [op, predicate] : std::vector<std::pair<std::string, Cmp::Predicate>>{
            {"==", Cmp::ICMP_EQ}, {"!=", Cmp::ICMP_NE}, {"<", Cmp::ICMP_SLT},
            {"<=", Cmp::ICMP_SLE}, {">", Cmp::ICMP_SGT}, {">=", Cmp::ICMP_SGE}}) {
        auto* entry = b.GetInsertBlock();
        require(call_ir::emitGuardedCall(ordinary, specialized, {0, op, -3}, {input}), "comparison " + op);
        auto* comparison = llvm::dyn_cast<llvm::ICmpInst>(entry->getTerminator()->getOperand(0));
        require(comparison && comparison->getPredicate() == predicate && comparison->getOperand(0) == input &&
                comparison->getOperand(1) == b.getInt32(-3), "signed dispatch comparison " + op);
    }
    auto action = [&](const char* name) {
        return llvm::Function::Create(llvm::FunctionType::get(b.getVoidTy(), {b.getInt32Ty()}, false),
                                      llvm::Function::ExternalLinkage, name, cg.module.get());
    };
    auto* before = b.GetInsertBlock();
    require(!call_ir::emitGuardedCall(action("slowAction"), action("fastAction"), {0, "!=", 0}, {input}) &&
            b.GetInsertBlock() != before && b.GetInsertBlock()->empty(), "void dispatch needs no phi");
    for (auto guard : std::vector<dispatch::Guard>{{1, "==", 0}, {0, "==", 0}, {0, "+", 0}}) {
        Diagnostics diagnostics;
        auto* value = guard.argument == 0 && guard.op == "==" ? b.getInt64(0) : static_cast<llvm::Value*>(input);
        auto count = caller->size();
        require(!call_ir::emitGuardedCall(ordinary, specialized, guard, {value}) && caller->size() == count &&
                diagnostics.text.str().find(guard.op == "+" ? "Invalid dispatch guard operator" :
                                            "Dispatch guard requires an Int argument") != std::string::npos,
                "invalid guard rejected before branching");
    }
    b.CreateRet(result);
    require(!llvm::verifyModule(*cg.module, &llvm::errs()), "invalid dispatch module");
}

void templateCalls(CodeGenerator& cg) {
    auto& symbols = cg.symbolTable;
    symbols.enterScope();
    auto makeTemplate = [&](const std::string& name) {
        auto symbol = std::make_unique<TemplateSymbol>();
        symbol->name = name;
        symbol->typeParameters = {"T", "U"};
        auto* result = symbol.get();
        require(symbols.addSymbol(name, std::move(symbol)), name);
        return result;
    };
    FunctionCallNode call;
    call.functionName = "testGeneric";
    auto* symbol = makeTemplate(call.functionName);
    require(call.getType()->getKind() == Type::Kind::UNKNOWN, "missing template body");
    {
        Diagnostics errors;
        require(!call.codegen() && !errors.text.str().empty(), "invalid template");
    }
    symbol->declaration = std::make_unique<FunctionDeclarationNode>();
    auto& function = dynamic_cast<FunctionDeclarationNode&>(*symbol->declaration);
    function.returnType.reset();
    require(call.getType()->getKind() == Type::Kind::UNKNOWN, "missing result type");
    function.returnType = std::make_unique<TypeVariableType>("T");
    require(call.getType()->getKind() == Type::Kind::UNKNOWN, "missing arguments");
    function.parameters.push_back(std::make_unique<ValueNode>());
    auto addParameter = [&](std::unique_ptr<Type> type) {
        auto param = std::make_unique<ParameterNode>();
        param->type = std::move(type);
        function.parameters.push_back(std::move(param));
    };
    addParameter(nullptr);
    addParameter(std::make_unique<BasicType>("Int"));
    addParameter(std::make_unique<TypeVariableType>("T"));
    addParameter(std::make_unique<TypeVariableType>("T"));
    addParameter(std::make_unique<TypeVariableType>("U"));
    require(call.getType()->getKind() == Type::Kind::UNKNOWN, "unbound template");
    call.explicitTypeArgs.push_back(nullptr);
    call.arguments.resize(function.parameters.size());
    require(call.getType()->getKind() == Type::Kind::UNKNOWN, "missing actual");
    call.explicitTypeArgs.clear();
    for (auto& arg : call.arguments) arg = std::make_unique<Argument>(cg.builder.getInt32(1), "Int");
    require(call.getType()->getName() == "Int", "inferred return");
    function.returnType = std::make_unique<TypeVariableType>("R");
    require(call.getType()->getName() == "R", "unresolved return");
    symbol->templateParams.emplace_back("T");
    require(call.getType()->getName() == "R", "partial type metadata");
    call.explicitTypeArgs.push_back(std::make_unique<BasicType>("Long"));
    require(call.getType()->getName() == "R", "independent return");
    call.explicitTypeArgs.push_back(std::make_unique<BasicType>("Double"));
    require(call.getType()->getName() == "R", "extra type argument");
    function.returnType = std::make_unique<GenericType>(std::make_unique<BasicType>("Array"), call.explicitTypeArgs);
    call.arguments.clear();
    call.explicitTypeArgs.clear();
    require(call.getType()->getKind() == Type::Kind::GENERIC, "generic result");
    function.body = std::make_unique<BlockNode>();
    auto nested = std::make_unique<FunctionCallNode>();
    nested->explicitTypeArgs.push_back(std::make_unique<TypeVariableType>("T"));
    auto* inner = nested.get();
    function.body->statements.push_back(std::move(nested));
    call_ir::substituteTypes(&function, {"T", "U"}, {});
    call_ir::substituteTypes(&function, {"T", "U"}, std::vector<std::unique_ptr<Type>>(2));
    std::vector<std::unique_ptr<Type>> types;
    types.push_back(std::make_unique<BasicType>("Double"));
    call_ir::substituteTypes(&function, {"T", "U"}, types);
    require(inner->explicitTypeArgs[0]->getName() == "Double", "nested type substitution");
    symbols.exitScope();
}

void malformedCalls(CodeGenerator& cg) {
    auto& b = cg.builder;
    auto* number = b.getInt32(1);
    for (auto name : {"clone", "Shared", "Weak"}) {
        FunctionCallNode call;
        call.functionName = name;
        call.arguments.push_back(nullptr);
        require(call.getType() != nullptr, name);
    }
    struct BoxArg final : ValueNode {
        llvm::Value* codegen() override { return tessera::currentSession().codegen().builder.getInt32(0); }
        std::unique_ptr<Type> getType() override { return std::make_unique<BoxType>(std::make_unique<BasicType>("Int")); }
    };
    FunctionCallNode clone;
    clone.functionName = "clone";
    clone.arguments.push_back(std::make_unique<BoxArg>());
    {
        Diagnostics errors;
        clone.codegen();
        require(errors.text.str().find("box T") != std::string::npos, "invalid box storage");
    }
    FunctionCallNode missing;
    missing.functionName = "$constexpr";
    missing.arguments.push_back(std::make_unique<FunctionCallNode>());
    require(!missing.codegen(), "missing constant literal");
    FunctionCallNode reduction;
    reduction.viewReduction = true;
    reduction.arguments.push_back(std::make_unique<Argument>(nullptr, "Int"));
    require(!reduction.codegen(), "missing left reduction operand");
    reduction.arguments.insert(reduction.arguments.begin(), std::make_unique<Argument>(number, "Int"));
    require(!reduction.codegen(), "missing right reduction operand");
    FunctionCallNode token;
    token.functionName = "__token_matches";
    auto* ptr = llvm::ConstantPointerNull::get(b.getPtrTy());
    token.arguments.push_back(std::make_unique<Argument>(ptr, "String"));
    token.arguments.push_back(std::make_unique<Argument>(b.getInt64(2), "Long"));
    token.arguments.push_back(std::make_unique<Argument>(b.getInt8(1), "Byte"));
    token.arguments.push_back(std::make_unique<Argument>(ptr, "String"));
    require(token.codegen()->getType()->isIntegerTy(1), "wide ordinal");
    for (auto name : {"Int", "Char", "assert", "free", "transpose", "softmax", "outerProduct"}) {
        Diagnostics errors;
        FunctionCallNode call;
        call.functionName = name;
        require(call.getType() != nullptr, name);
        auto* value = call.codegen();
        if (call.functionName == "Int" || call.functionName == "Char") require(!value, name);
        else require(!errors.text.str().empty(), name);
    }
    FunctionCallNode check;
    check.functionName = "assert";
    check.arguments.push_back(std::make_unique<Argument>(ptr, "String"));
    {
        Diagnostics errors;
        require(!check.codegen() && !errors.text.str().empty(), "non-integral assertion");
    }
    check.arguments.clear();
    check.arguments.push_back(std::make_unique<ValueNode>("1", TokenType::INTEGER_LITERAL));
    check.arguments.push_back(std::make_unique<Argument>(number, "Int"));
    llvm::IRBuilderBase::InsertPointGuard guard(b);
    auto* fn = llvm::Function::Create(llvm::FunctionType::get(b.getVoidTy(), false), llvm::Function::ExternalLinkage,
                                      "check_assertions", cg.module.get());
    b.SetInsertPoint(llvm::BasicBlock::Create(cg.context, "entry", fn));
    check.codegen();
    b.CreateRetVoid();
}

struct TemplateResult final : FunctionDeclarationNode {
    llvm::Value* lowered;
    bool invalidClone = false;
    explicit TemplateResult(llvm::Value* value) : lowered(value) {}
    std::unique_ptr<ASTNode> clone() override {
        if (invalidClone) return std::make_unique<ValueNode>();
        return std::make_unique<TemplateResult>(lowered);
    }
    llvm::Value* codegen() override { return lowered; }
};

void incompleteCalls(CodeGenerator& cg) {
    struct Address final : IdentifierNode {
        using IdentifierNode::IdentifierNode;
        llvm::Value* codegen() override {
            return llvm::ConstantPointerNull::get(tessera::currentSession().codegen().builder.getPtrTy());
        }
        std::unique_ptr<Type> getType() override { return std::make_unique<BoxType>(); }
    };
    struct Aggregate final : ValueNode {
        llvm::Value* codegen() override {
            auto& cg = tessera::currentSession().codegen();
            return llvm::Constant::getNullValue(cg.getLLVMType(getType().get()));
        }
        std::unique_ptr<Type> getType() override { return std::make_unique<ClassType>("Complex"); }
    };
    auto& symbols = cg.symbolTable;
    symbols.enterScope();
    Diagnostics errors;
    for (std::string name : {"Int", "item"}) {
        require(symbols.addSymbol(name, std::make_unique<Symbol>(name, std::make_unique<BasicType>("Int"),
            nullptr, false, SymbolType::VARIABLE)), "shadowed identifier");
    }
    for (std::string name : {"item", "unknownItem"}) {
        FunctionCallNode call;
        call.functionName = "free";
        call.arguments.push_back(std::make_unique<Address>(name));
        call.codegen();
    }
    FunctionCallNode shadow;
    shadow.functionName = "Int";
    shadow.arguments.push_back(std::make_unique<Argument>(nullptr, "String"));
    require(shadow.getType()->getKind() == Type::Kind::UNKNOWN && !shadow.codegen(), "shadowed conversion");
    FunctionCallNode copy;
    copy.functionName = "clone";
    copy.arguments.push_back(std::make_unique<Address>("pending"));
    copy.codegen();
    require(errors.text.str().find("box T") != std::string::npos, "box without payload");
    FunctionCallNode shared;
    shared.functionName = "Shared";
    shared.arguments.push_back(std::make_unique<Aggregate>());
    require(shared.codegen()->getType()->isPointerTy(), "direct shared aggregate");
    FunctionCallNode missing;
    struct UntypedFunction final : Type {
        UntypedFunction() : Type(Kind::FUNCTION, "unresolved") {}
        std::unique_ptr<Type> clone() override { return std::make_unique<UntypedFunction>(); }
    };
    missing.functionName = "untaggedCallable";
    require(symbols.addSymbol(missing.functionName, std::make_unique<Symbol>(missing.functionName,
        std::make_unique<UntypedFunction>(), nullptr, false, SymbolType::VARIABLE)), "function tag");
    require(missing.getType()->getKind() == Type::Kind::UNKNOWN, "incomplete callable metadata");
    missing.functionName = "incompleteSignature";
    require(symbols.addSymbol(missing.functionName, std::make_unique<FunctionSymbol>(
        missing.functionName, nullptr, nullptr, false, SymbolType::FUNCTION)), "untyped function");
    require(missing.getType()->getKind() == Type::Kind::UNKNOWN && !missing.codegen(), "missing signature");
    symbols.exitScope();
}

void checkInstantiation(CodeGenerator& cg) {
    auto& b = cg.builder;
    auto& symbols = cg.symbolTable;
    symbols.enterScope();
    auto* n = b.getInt32(1);
    FunctionCallNode invalid;
    FunctionCallNode identity;
    identity.functionName = "deferredIdentity";
    auto* ir = llvm::Function::Create(llvm::FunctionType::get(b.getInt32Ty(), {b.getInt32Ty()}, false),
        llvm::Function::ExternalLinkage, "deferredIdentityImpl", cg.module.get());
    auto definition = std::make_unique<TemplateResult>(ir);
    definition->parameters.push_back(std::make_unique<ParameterNode>("value", std::make_unique<TypeVariableType>("T")));
    definition->returnType = std::make_unique<TypeVariableType>("T");
    auto model = std::make_unique<TemplateSymbol>();
    model->name = identity.functionName;
    model->typeParameters = {"T"};
    model->declaration = std::move(definition);
    require(symbols.addSymbol(identity.functionName, std::move(model)), "register deferred identity");
    identity.arguments.push_back(std::make_unique<Argument>(n, ""));
    require(identity.codegen() && identity.type && identity.type->getName() == "Int", "infer from IR");
    identity.type.reset();
    require(identity.codegen()->getType() == b.getInt32Ty(), "cached IR type");
    identity.resolution.emplace(identity.functionName);
    auto& inferred = identity.resolution->templateArguments.emplace_back(nullptr);
    for (int index = 0; index < 2; ++index) {
        if (index) inferred = std::make_unique<UnknownType>();
        identity.type.reset();
        auto* invocation = llvm::dyn_cast_or_null<llvm::CallInst>(identity.codegen());
        require(invocation && invocation->getCalledFunction() == ir && invocation->getArgOperand(0) == n,
                "incomplete specialization reuses the inferred identity");
    }
    invalid.functionName = "brokenTemplate";
    require(symbols.addSymbol(invalid.functionName, std::make_unique<Symbol>(
        invalid.functionName, nullptr, nullptr, false, SymbolType::TEMPLATE)), "invalid template registration");
    {
        Diagnostics errors;
        require(invalid.getType()->getKind() == Type::Kind::UNKNOWN && !invalid.codegen(), "invalid template metadata");
    }
    for (auto* type : std::vector<llvm::Type*>{b.getInt32Ty(), b.getDoubleTy(), b.getFloatTy(), b.getVoidTy(), b.getInt64Ty()}) {
        FunctionCallNode call;
        call.functionName = "templateResult" + std::to_string(type->getTypeID());
        if (type->isIntegerTy(64)) call.functionName += "wide";
        auto* fn = llvm::Function::Create(llvm::FunctionType::get(type, false), llvm::Function::ExternalLinkage,
                                          call.functionName + "Impl", cg.module.get());
        auto symbol = std::make_unique<TemplateSymbol>();
        symbol->name = call.functionName;
        symbol->typeParameters = {"T"};
        auto decl = std::make_unique<TemplateResult>(fn);
        decl->returnType = std::make_unique<UnknownType>();
        auto* raw = decl.get();
        symbol->declaration = std::move(decl);
        require(symbols.addSymbol(call.functionName, std::move(symbol)), "register result template");
        call.explicitTypeArgs.push_back(std::make_unique<BasicType>("Int"));
        call.explicitTypeArgs.push_back(std::make_unique<BasicType>("Float"));
        if (type->isIntegerTy(64)) call.arguments.push_back(std::make_unique<Argument>(n, "Int"));
        require(call.codegen() && call.type, "inferred return");
        if (!type->isIntegerTy(64)) require(cg.getLLVMType(call.type.get()) == type, "concrete return type");
        else require(call.type->getKind() == Type::Kind::UNKNOWN, "unrecognized return");
        call.type.reset();
        require(call.codegen() != nullptr, "cached result");
        raw->returnType = std::make_unique<BasicType>("Int");
        call.type.reset();
        call.arguments.push_back(std::make_unique<Argument>(n, "Int"));
        call.codegen();
        require(call.type && call.type->getName() == "Int", "cached declared result");
        auto signature = std::make_unique<FunctionType>();
        signature->returnType.reset();
        auto key = call.functionName + "$Int";
        require(symbols.addSymbol(key, std::make_unique<FunctionSymbol>(key, std::move(signature), fn,
            false, SymbolType::FUNCTION)), "incomplete cache signature");
        call.type.reset();
        call.arguments.clear();
        require(call.codegen() && call.type && call.type->getName() == "Int", "cached declaration fallback");
    }
    for (int stage = 0; stage < 3; ++stage) {
        FunctionCallNode call;
        call.functionName = "badClone" + std::to_string(stage);
        auto symbol = std::make_unique<TemplateSymbol>();
        symbol->name = call.functionName;
        symbol->typeParameters = {"T", "U"};
        auto decl = std::make_unique<TemplateResult>(stage == 2 ? n : nullptr);
        if (stage == 1) {
            symbol->templateParams.emplace_back("T");
            symbol->templateParams.emplace_back("U");
            symbol->templateParams.emplace_back("N", std::make_unique<BasicType>("Int"));
        }
        decl->invalidClone = stage == 0;
        decl->parameters.push_back(std::make_unique<ValueNode>());
        for (std::string name : {"", "Int", "T", "T", "U", "U"}) {
            auto p = std::make_unique<ParameterNode>();
            if (name == "Int") p->type = std::make_unique<BasicType>(name);
            else if (!name.empty()) p->type = std::make_unique<TypeVariableType>(name);
            decl->parameters.push_back(std::move(p));
            call.arguments.push_back(std::make_unique<Argument>(n, ""));
        }
        symbol->declaration = std::move(decl);
        require(symbols.addSymbol(call.functionName, std::move(symbol)), "register failed instantiation");
        Diagnostics errors;
        require(!call.codegen() && !errors.text.str().empty(), "failed instantiation");
    }
    symbols.exitScope();
}

void interruptedInstantiation(CodeGenerator& cg) {
    struct Interrupted {};
    struct FailingTemplate final : FunctionDeclarationNode {
        std::unique_ptr<ASTNode> clone() override { return std::make_unique<FailingTemplate>(); }
        llvm::Value* codegen() override {
            auto& cg = tessera::currentSession().codegen();
            cg.symbolTable.enterScope();
            require(cg.symbolTable.addSymbol("failedLocal", std::make_unique<NamespaceSymbol>("failedLocal")),
                    "insert template-local symbol");
            cg.builder.ClearInsertionPoint();
            throw Interrupted{};
        }
    };
    auto& symbols = cg.symbolTable;
    ClassSymbol owner("Enclosing", nullptr, "");
    FunctionSymbol method;
    auto* initial = symbols.getCurrentSymbol();
    {
        SymbolTable::SymbolContext registration(symbols, nullptr);
        symbols.enterScope();
        FunctionCallNode call;
        call.functionName = "failedInstantiation";
        auto symbol = std::make_unique<TemplateSymbol>();
        symbol->name = call.functionName;
        symbol->declaration = std::make_unique<FailingTemplate>();
        require(symbols.addSymbol(call.functionName, std::move(symbol)), "register throwing template");
        SymbolTable::SymbolContext enclosing(symbols, &owner);
        SymbolTable::SymbolContext current(symbols, &method);
        auto ip = cg.builder.saveIP();
        bool interrupted = false;
        try {
            call.codegen();
        } catch (const Interrupted&) {
            interrupted = true;
        }
        require(interrupted && symbols.getCurrentSymbol() == &method && symbols.getEnclosingClassSymbol() == &owner,
                "restore nested symbols after a failed instantiation");
        require(!symbols.lookup("failedLocal") && symbols.lookup(call.functionName), "restore lexical scope");
        require(cg.builder.GetInsertBlock() == ip.getBlock() && cg.builder.GetInsertPoint() == ip.getPoint(),
                "restore insertion point");
    }
    require(symbols.getCurrentSymbol() == initial && !symbols.lookup("failedInstantiation"), "leave enclosing scope");
}

void checkCallableFields(CodeGenerator& cg) {
    auto& b = cg.builder;
    auto& symbols = cg.symbolTable;
    symbols.enterScope();
    auto* fn = llvm::Function::Create(llvm::FunctionType::get(b.getVoidTy(), false), llvm::Function::ExternalLinkage,
                                      "check_module_lookup", cg.module.get());
    FunctionCallNode direct;
    direct.functionName = "check_module_lookup";
    require(direct.codegen()->getType()->isVoidTy(), "module lookup");
    auto* slot = b.CreateAlloca(b.getPtrTy());
    auto* field = b.CreateGEP(b.getPtrTy(), slot, b.getInt32(1));
    for (int i = 0; i < 7; ++i) {
        FunctionCallNode call;
        call.functionName = "field" + std::to_string(i);
        auto signature = std::make_unique<FunctionType>();
        if (i != 4) signature->returnType = std::make_unique<BasicType>("Unit");
        if (i == 5) signature->parameterTypes.push_back(std::make_unique<UnknownType>());
        llvm::Value* value = fn;
        if (i == 1) value = slot;
        if (i == 2) value = field;
        if (i == 3) value = nullptr;
        if (i == 6) signature.reset();
        require(symbols.addSymbol(call.functionName, std::make_unique<Symbol>(call.functionName,
            std::move(signature), value, false, SymbolType::VARIABLE)), "callable registration");
        Diagnostics errors;
        require(call.getType() != nullptr, "field type");
        auto* result = call.codegen();
        if (i < 3) require(result && result->getType()->isVoidTy(), "callable invocation");
        else require(!result, "incomplete callable");
        if (i == 1) {
            call.arguments.push_back(std::make_unique<Argument>(nullptr, ""));
            require(!call.codegen() && errors.text.str().find("argument count") != std::string::npos, "extra closure argument");
        }
    }
    symbols.exitScope();
}

void checkMetadata(CodeGenerator& cg) {
    auto& b = cg.builder;
    auto* i = b.getInt32(1);
    auto* ptr = llvm::ConstantPointerNull::get(b.getPtrTy());
    BasicType integer("Int");
    std::vector<std::unique_ptr<Type>> types;
    for (int k = 0; k < 3; ++k) types.push_back(makeDictType(&integer, &integer));
    require(!call_ir::codegenNativeIOCall("print", {i, b.CreateAlloca(b.getPtrTy()), b.CreateAlloca(b.getInt64Ty())}, types), "dictionary storage");
    types.clear();
    types.push_back(std::make_unique<UnknownType>());
    for (auto lower : {call_ir::codegenNativeScalarMathCall, call_ir::codegenNativeDynamicLibraryCall}) {
        Diagnostics errors;
        require(!lower("unknown", {ptr}, types) && !errors.text.str().empty(), "unknown pointee");
    }
    for (auto name : {"Int", "Char"}) {
        FunctionCallNode call;
        call.functionName = name;
        call.arguments.push_back(std::make_unique<Argument>(b.getInt64(1), "Long"));
        Diagnostics errors;
        require(!call.codegen(), "invalid conversion");
    }
    FunctionCallNode release;
    release.functionName = "free";
    release.arguments.push_back(std::make_unique<Argument>(ptr, "String"));
    require(release.codegen()->getType()->isIntegerTy(32), "release raw pointer");
    std::vector<std::unique_ptr<ASTNode>> arguments;
    auto lambda = std::make_unique<LambdaExpressionNode>();
    auto* target = lambda.get();
    arguments.push_back(std::move(lambda));
    auto spawn = [&] {
        require(call_ir::codegenNativeMicrothreadCall("spawn", arguments, {ptr})->getType()->isIntegerTy(32), "spawn task");
    };
    spawn();
    target->escapes = true;
    spawn();
    const bool strict = isStrictOwnership();
    setStrictOwnership(false);
    target->generatedFunction = llvm::Function::Create(llvm::FunctionType::get(b.getVoidTy(), {b.getPtrTy()}, false),
        llvm::Function::ExternalLinkage, "unit_task", cg.module.get());
    spawn();
    setStrictOwnership(true);
    llvm::IRBuilderBase::InsertPointGuard guard(b);
    auto* fn = llvm::Function::Create(llvm::FunctionType::get(b.getVoidTy(), false), llvm::Function::ExternalLinkage,
                                      "check_task", cg.module.get());
    b.SetInsertPoint(llvm::BasicBlock::Create(cg.context, "entry", fn));
    spawn();
    b.CreateRetVoid();
    setStrictOwnership(strict);
}

struct InvalidGeneric final : ValueNode {
    bool hasSlot;
    explicit InvalidGeneric(bool slot) : hasSlot(slot) {}
    std::unique_ptr<Type> getType() override {
        auto generic = std::make_unique<GenericType>();
        if (hasSlot) generic->typeArguments.emplace_back();
        return generic;
    }
};

void checkDeclarations(CodeGenerator& cg) {
    auto& b = cg.builder;
    for (bool slot : {false, true}) {
        FunctionCallNode weak;
        weak.functionName = "Weak";
        weak.arguments.push_back(std::make_unique<InvalidGeneric>(slot));
        auto result = weak.getType();
        auto* type = dynamic_cast<GenericType*>(result.get());
        require(type && type->typeArguments.at(0)->getKind() == Type::Kind::UNKNOWN, "incomplete weak payload");
    }
    auto& symbols = cg.symbolTable;
    symbols.enterScope();
    {
        FunctionCallNode call;
        call.functionName = "checkedOverload";
        auto checked = std::make_shared<FunctionType>();
        checked->parameterTypes.push_back(std::make_unique<BasicType>("Long"));
        call.resolution.emplace(call.functionName).signature = checked;
        call.arguments.push_back(std::make_unique<Argument>(b.getInt32(5), "Int"));
        require(call.getType()->getKind() == Type::Kind::UNKNOWN, "incomplete checked return type");
        auto other = std::make_unique<FunctionType>();
        other->parameterTypes.push_back(std::make_unique<BasicType>("Int"));
        other->returnType = std::make_unique<BasicType>("Int");
        auto* fn = llvm::Function::Create(llvm::FunctionType::get(b.getInt32Ty(), {b.getInt32Ty()}, false),
            llvm::Function::ExternalLinkage, call.functionName, cg.module.get());
        require(symbols.addSymbol(call.functionName, std::make_unique<FunctionSymbol>(call.functionName,
            std::move(other), fn, false, SymbolType::FUNCTION)), "register competing overload");
        Diagnostics errors;
        require(!call.codegen() && errors.text.str().find("Missing checked overload") != std::string::npos,
                "a checked overload cannot fall back to a different declaration");
    }
    for (int k = 0; k < 5; ++k) {
        FunctionCallNode call;
        call.functionName = "missingType" + std::to_string(k);
        auto signature = std::make_unique<FunctionType>();
        signature->returnType.reset();
        if (k == 4) {
            std::vector<std::unique_ptr<Type>> args;
            args.push_back(std::make_unique<BasicType>("Double"));
            args.push_back(std::make_unique<TensorAxisType>(TensorAxisType::Form::Symbol, ":_n"));
            signature->returnType = std::make_unique<GenericType>(std::make_unique<BasicType>("Tensor"), args);
        }
        llvm::Function* fn = nullptr;
        if (k < 3) {
            auto* out = k ? b.getVoidTy() : b.getInt32Ty();
            fn = llvm::Function::Create(llvm::FunctionType::get(out, false), llvm::Function::ExternalLinkage,
                                       call.functionName, cg.module.get());
            if (k != 2) fn->addFnAttr(llvm::Attribute::AlwaysInline);
        }
        require(symbols.addSymbol(call.functionName, std::make_unique<FunctionSymbol>(call.functionName,
            std::move(signature), fn, false, SymbolType::FUNCTION)), "register incomplete function");
        Diagnostics errors;
        if (k < 4) require(call.getType()->getKind() == Type::Kind::UNKNOWN, "missing function result");
        if (k < 3) require(call.codegen() && call.type->getKind() == Type::Kind::UNKNOWN, "unknown call result");
        else require(!call.codegen(), "missing function body");
        if (k == 4) {
            call.type = std::make_unique<BasicType>("Double");
            require(!call.codegen(), "unresolved tensor function");
        }
    }
    symbols.exitScope();
}

void runtimeCalls() {
    auto run = [](const std::string& type, const std::string& signature, std::initializer_list<const char*> names) {
        for (const char* name : names) checkCall(name, signature, type);
    };
    run("Int", "", {"commandLineArgCount", "readInt", "parallelThreads", "posixErrno", "posixFlagReadOnly",
        "posixFlagWriteOnly", "posixFlagReadWrite", "posixFlagCreate", "posixFlagTruncate", "posixFlagAppend",
        "posixSeekSet", "posixSeekCur", "posixSeekEnd", "posixAccessExists", "posixAccessRead", "posixAccessWrite", "posixAccessExecute"});
    run("Long", "", {"posixTime", "emptySet"});
    run("Char", "", {"readChar"});
    run("Double", "", {"readDouble"});
    run("String", "", {"readLine", "posixGetcwd"});
    run("String", "i", {"commandLineArg"});
    run("String", "s", {"posixGetenv", "systemFileReadAllText"});
    run("String", "ii", {"posixRead"});
    run("String", "li", {"tcpRecv"});
    run("Int", "s", {"posixChdir", "posixRmdir", "posixUnlink", "posixUnsetenv", "systemFileDelete",
        "parallelBackendAvailable", "parallelBackendImplemented"});
    run("Int", "ss", {"posixRename", "systemFileWriteAllText", "systemFileAppendAllText"});
    run("Int", "si", {"posixMkdir", "posixAccess"});
    run("Int", "sii", {"posixOpen"});
    run("Int", "ssi", {"posixSetenv"});
    run("Int", "is", {"posixWrite"});
    run("Int", "i", {"posixClose", "posixSleep", "setParallelThreads"});
    run("Long", "ili", {"posixLseek"});
    run("Long", "s", {"loadLibrary"});
    run("Long", "si", {"tcpConnect"});
    run("Long", "sii", {"tcpListen"});
    run("Long", "ls", {"getSymbol"});
    run("Int", "ls", {"tcpSend"});
    run("Long", "l", {"tcpAccept", "callNative0"});
    run("Long", "p", {"callNative0"});
    run("Real", "p", {"sin"});
    run("Long", "d", {"singleton"});
    run("Int", "l", {"tcpClose", "closeLibrary"});
    run("Long", "ll", {"callNative1"});
    run("Long", "lll", {"callNative2"});
    run("Long", "llll", {"callNative3"});
    run("Double", "l", {"callNativeDouble0"});
    run("Double", "ld", {"callNativeDouble1"});
    run("Double", "ldd", {"callNativeDouble2"});
    run("Boolean", "s", {"systemFileExists"});
    run("Double", "iiidd", {"mdSimulate"});
    run("Double", "iiiddd", {"cfdSimulate"});
    run("Double", "iid", {"proteinMcmc"});
    run("Double", "dddddi", {"blackHoleMerge"});
    run("Real", "d", {"sin", "cos", "tan", "cot", "sec", "csc", "arcsin", "arccos", "arctan",
        "sinh", "cosh", "tanh", "coth", "sqrt", "ln", "lg", "log", "exp", "abs", "sign", "floor", "ceil", "round"});
    run("Real", "dd", {"pow", "frac", "binom", "lcm", "log", "gcd", "min", "max"});
    run("Real", "ddd", {"clamp"});
    run("Boolean", "ddd", {"approxEq", "between"});
    run("Long", "w", {"singleton"});
    run("Long", "l", {"cardinality"});
    run("Long", "ll", {"complement"});
    run("Boolean", "ll", {"disjoint"});
    run("", "i", {"odeEuler", "integral", "numericDerivative", "__token_matches", "transpose", "sum", "relu", "mse", "innerProduct"});
    auto saved = declaredIntrinsics();
    declaredIntrinsics().insert({"self", "send", "receive", "receiveTimeout", "yield", "monitor", "isAlive",
        "mailboxSize", "processCount", "joinProcesses", "spawn", "threadStart"});
    run("Int", "", {"self", "receive", "yield", "mailboxSize", "processCount", "joinProcesses"});
    run("Boolean", "i", {"isAlive"});
    run("Int", "ii", {"receiveTimeout", "monitor", "send"});
    run("", "i", {"spawn", "threadStart"});
    declaredIntrinsics() = std::move(saved);
}
}

void testCalls() {
    tessera::currentSession().takeCodegen();
    auto& cg = tessera::currentSession().codegen();
    cg.builder.SetInsertPoint(cg.builder.GetInsertBlock()->getTerminator());
    adjustedCalls(cg);
    nativeEdges(cg);
    checkDispatch();
    checkDispatchBorrow();
    templateCalls(cg);
    malformedCalls(cg);
    incompleteCalls(cg);
    checkInstantiation(cg);
    interruptedInstantiation(cg);
    checkCallableFields(cg);
    checkMetadata(cg);
    checkDeclarations(cg);
    runtimeCalls();
    fallbackCalls();
    require(!llvm::verifyModule(*cg.module, &llvm::errs()), "invalid runtime call module");
    tessera::currentSession().takeCodegen();
}
