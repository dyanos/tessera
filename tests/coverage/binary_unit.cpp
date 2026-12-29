#include "codegen.h"
#include "all_ast.h"
#include "type_checker.h"
#include "dict_support.h"
#include <llvm/IR/Verifier.h>
#include <sstream>
#include <iostream>

llvm::Value* csecCoerceNumericValue(llvm::Value*, llvm::Type*);

namespace {
using Node = std::unique_ptr<ASTNode>;
using Ty = std::unique_ptr<Type>;
auto& generator() { return tessera::currentSession().codegen(); }

void require(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error("binary lowering: " + why);
}

llvm::Function* beginFunction() {
    auto& cg = generator();
    auto* fn = llvm::Function::Create(llvm::FunctionType::get(cg.builder.getVoidTy(), false),
        llvm::Function::ExternalLinkage, "unit", cg.module.get());
    cg.builder.SetInsertPoint(llvm::BasicBlock::Create(cg.context, "entry", fn));
    return fn;
}

struct Operand : ASTNode {
    llvm::Value* value;
    Operand(Ty t, llvm::Value* v) : value(v) { type = std::move(t); }
    llvm::Value* codegen() override { return value; }
    Ty getType() override { return type ? type->clone() : nullptr; }
    Node clone() override { return std::make_unique<Operand>(getType(), value); }
    void accept(ASTVisitor&) override {}
};

Ty basic(const std::string& name) {
    BasicType i("Int");
    if (name == "") return {};
    if (name == "Dict") return makeDictType(&i, &i);
    if (name == "Set") return makeSetType(&i);
    if (name == "Nat") return std::make_unique<ClassType>(name);
    return std::make_unique<BasicType>(name);
}

Node arg(const std::string& name, llvm::Value* value = nullptr) {
    return std::make_unique<Operand>(basic(name), value);
}

Node id(const std::string& name) { return std::make_unique<IdentifierNode>(name); }

struct Local final : VariableDeclarationNode {
    bool untyped = false;
    llvm::Value* codegen() override { return generator().builder.CreateRetVoid(); }
    Ty getType() override { return untyped ? nullptr : VariableDeclarationNode::getType(); }
};

void checkDrop(bool tensor, Node use, bool drops, Node second = {}, Node init = {}, bool untyped = false) {
    static int test = 0;
    ++test;
    auto* fn = beginFunction();
    auto local = std::make_unique<Local>();
    auto* probe = local.get();
    local->name = "x";
    local->type = std::make_unique<ClassType>(tensor ? "Tensor" : "Owner");
    local->untyped = untyped;
    local->initializer = init ? std::move(init) : std::make_unique<ClassInstanceCreationNode>();
    BlockNode block;
    block.statements.push_back(std::move(local));
    block.statements.push_back(std::move(use));
    if (second) block.statements.push_back(std::move(second));
    block.codegen();
    require(!llvm::verifyFunction(*fn), "invalid local");
    require(probe->autoDrop == drops, std::string(tensor ? "tensor drop " : "class drop ") + std::to_string(test));
}

Node call(const std::string& name) {
    auto n = std::make_unique<FunctionCallNode>();
    n->functionName = name;
    n->arguments.push_back(id("x"));
    return n;
}

template<class T>
void yields() {
    struct Result : T {
        llvm::Value* codegen() override { return generator().builder.getInt32(7); }
    };
    auto* fn = beginFunction();
    BlockNode block;
    block.statements.push_back(std::make_unique<Result>());
    auto& b = generator().builder;
    require(block.codegen() == b.getInt32(7), "block result");
    b.CreateRetVoid();
    require(!llvm::verifyFunction(*fn), "invalid result");
}

void ownership() {
    yields<PrefixExpressionNode>();
    yields<TupleExpressionNode>();
    yields<CastingExpressionNode>();
    auto& cg = generator();
    cg.builder.ClearInsertionPoint();
    BlockNode empty;
    require(!empty.codegen(), "empty block");
    bool strict = isStrictOwnership();
    for (bool tensor : {false, true}) {
        setStrictOwnership(!tensor);
        checkDrop(tensor, nullptr, true);
        checkDrop(tensor, id("x"), false, id("y"));
        checkDrop(tensor, id("y"), true);
        for (auto name : {"print", "println"}) checkDrop(tensor, call(name), !tensor);
        for (auto name : {"x", "x.y", "z"}) {
            auto lambda = std::make_unique<LambdaExpressionNode>();
            lambda->body = id(name);
            checkDrop(tensor, std::move(lambda), std::string(name) == "z");
        }
    }
    setStrictOwnership(true);
    for (auto op : {"&", "&mut", "-"}) {
        auto unary = std::make_unique<UnaryExpressionNode>();
        unary->op = op;
        unary->expression = id("x");
        checkDrop(false, std::move(unary), std::string(op) != "-");
    }
    checkDrop(false, std::make_unique<PrefixExpressionNode>("-", id("x")), false);
    checkDrop(false, id("y"), false, {}, std::make_unique<MethodCallNode>());
    checkDrop(false, id("y"), false, {}, {}, true);
    auto method = std::make_unique<MethodCallNode>();
    method->object = id("y");
    method->arguments.push_back(id("x"));
    checkDrop(false, std::move(method), false);
    auto access = std::make_unique<AccessFieldNode>();
    access->base = id("y");
    access->field = id("x");
    checkDrop(false, std::move(access), false);
    setStrictOwnership(false);
    checkDrop(false, id("y"), false);
    auto declared = [](std::string name, std::string type) {
        return std::make_unique<VariableDeclarationNode>(name, basic(type), nullptr);
    };
    for (auto name : {"x.x", "x.y", "x.z", "x.w", "x.field"}) checkDrop(true, id(name), std::string(name) != "x.field");
    checkDrop(true, call("consume"), false);
    checkDrop(true, call("sum"), true, declared("other", "Int"));
    checkDrop(true, call("sum"), false, declared("sum", "Int"));
    llvm::Function::Create(llvm::FunctionType::get(cg.builder.getVoidTy(), false),
        llvm::Function::ExternalLinkage, "mean", cg.module.get());
    checkDrop(true, call("mean"), false);
    for (bool base : {false, true}) {
        auto a = std::make_unique<ArrayAccessNode>();
        a->array = id(base ? "x" : "y");
        a->index = id(base ? "y" : "x");
        checkDrop(true, std::move(a), base);
    }
    auto ret = std::make_unique<ReturnStatementNode>();
    ret->expression = id("x");
    checkDrop(true, std::move(ret), true);
    auto contract = [] {
        auto c = std::make_shared<ContractClauses>();
        c->requiresClauses.emplace_back();
        c->requiresClauses.back().expression = id("x");
        return c;
    };
    auto r = std::make_unique<ReturnStatementNode>();
    r->contracts = contract();
    checkDrop(true, std::move(r), false);
    auto bin = [](Node lhs) { return std::make_unique<BinaryExpressionNode>(std::move(lhs), "+", id("x")); };
    auto b = bin(id("x"));
    b->contracts = contract();
    checkDrop(true, std::move(b), false);
    checkDrop(true, bin(nullptr), false);
    checkDrop(true, std::make_unique<BinaryExpressionNode>(id("x"), "+", id("other")), true);
    for (auto n : {"", "-", "!", "missing", "unknown.field", "1", "-1"})
        checkDrop(true, bin(id(n)), std::string(n) == "1" || std::string(n) == "-1");
    checkDrop(true, bin(arg("Int")), true);
    for (auto t : {"Tensor", "Int", "String"})
        checkDrop(true, bin(id("later")), std::string(t) != "String", declared("later", t));
    cg.symbolTable.enterScope();
    for (std::string t : {"", "Int", "String"}) {
        std::string name = "local" + t;
        cg.symbolTable.addSymbol(name, std::make_unique<Symbol>(name, basic(t), nullptr, false, SymbolType::VARIABLE));
        checkDrop(true, bin(id(name)), t == "Int");
    }
    for (auto name : {"true", "false", "0", "localInt", "unknown"}) {
        auto expression = std::make_unique<BinaryExpressionNode>(id(name), "+", id("1"));
        expression->type = basic("Int");
        checkDrop(true, bin(std::move(expression)), std::string(name) != "unknown");
    }
    cg.symbolTable.exitScope();
    setStrictOwnership(strict);
}

struct Silence {
    std::ostringstream messages;
    std::streambuf* old = std::cerr.rdbuf(messages.rdbuf());
    ~Silence() { std::cerr.rdbuf(old); }
};

void operators() {
    auto& cg = generator();
    auto& b = cg.builder;
    auto f = llvm::ConstantFP::get(b.getFloatTy(), 2.);
    auto d = llvm::ConstantFP::get(b.getDoubleTy(), 3.);
    auto i = b.getInt32(3);
    auto l = b.getInt64(4);
    auto c = b.getInt8(1);
    auto ptr = llvm::ConstantPointerNull::get(llvm::PointerType::getUnqual(cg.context));
    auto* half = llvm::ConstantFP::get(b.getHalfTy(), 1.);
    require(!csecCoerceNumericValue(nullptr, b.getDoubleTy()), "absent source");
    require(csecCoerceNumericValue(i, nullptr) == i, "absent target");
    require(csecCoerceNumericValue(l, b.getInt8Ty()) == b.getInt8(4), "truncate");
    require(csecCoerceNumericValue(f, b.getInt8Ty()) == f, "no implicit FP truncation");
    require(csecCoerceNumericValue(ptr, b.getInt8Ty()) == ptr, "no implicit pointer conversion");

    auto emit = [&](std::string op, std::string lhs, llvm::Value* a, std::string rhs, llvm::Value* z, bool expect = true) {
        auto* fn = beginFunction();
        BinaryExpressionNode expr(arg(lhs, a), op, arg(rhs, z));
        const auto label = lhs + " " + op + " " + rhs;
        require(bool(expr.getType()), "missing type " + label);
        Silence quiet;
        auto* v = expr.codegen();
        require(bool(v) == expect, "unexpected result for " + label + " " + quiet.messages.str());
        if (v) {
            b.CreateRetVoid();
            require(!llvm::verifyFunction(*fn, &llvm::errs()), "invalid IR for " + label);
        } else {
            b.ClearInsertionPoint();
            fn->eraseFromParent();
        }
    };
    for (auto op : {"and", "or", "implies", "iff"}) {
        emit(op, "Int", i, "Double", d);
        emit(op, "Float", f, "Int", i);
        emit(op, "String", ptr, "Int", i, false);
        emit(op, "Int", i, "String", ptr, false);
        emit(op, "Int", i, "Int", nullptr, false);
    }
    for (auto op : {"union", "subset"}) {
        emit(op, "Double", d, "Long", l);
        emit(op, "String", ptr, "Long", l, false);
        emit(op, "Long", l, "String", ptr, false);
    }
    for (auto op : {"&", "|", "xor", "<<", ">>"}) {
        emit(op, "Byte", c, "Int", i);
        emit(op, "Int", i, "Short", b.getInt16(1));
        emit(op, "Int", i, "i32", i);
        emit(op, "Double", d, "Double", d, false);
        emit(op, "Int", i, "Double", d, false);
        emit(op, "Double", d, "Int", i, false);
        emit(op, "Int", d, "Long", l, false);
        emit(op, "Long", l, "Int", d, false);
    }
    emit("xor", "Boolean", b.getTrue(), "Bool", b.getFalse());
    emit("xor", "Bool", b.getTrue(), "Boolean", b.getFalse());
    emit("xor", "Bool", b.getTrue(), "Int", i, false);
    emit(">>", "ui32", i, "ui32", i);
    for (auto op : {"+", "-", "*", "/", "%", "mod", "div", "**"}) {
        emit(op, "Opaque", i, "Opaque", i, false);
        emit(op, "Int", i, "Opaque", i, false);
        emit(op, "Int", i, "Float", f);
        emit(op, "Float", f, "Float", f);
        emit(op, "Double", d, "Double", d);
    }
    for (auto op : {"mod", "div", "**", ">", ">="}) {
        emit(op, "ui32", i, "ui32", i);
        emit(op, "i32", i, "i32", i);
    }
    for (auto name : {"Float", "Double", "Real"}) {
        emit("<", name, l, "Int", i);
        emit(">", "Int", i, name, l);
        emit("+", "Int", i, name, l);
    }
    emit("<", "Float", f, "Int", i);
    emit("<", "Int", i, "Float", f);
    emit("<", "Int", i, "Double", d);
    emit("<", "Opaque", d, "Other", f);
    emit("<", "Opaque", f, "Other", d);
    emit("<", "Opaque", half, "Other", f);
    emit("<", "Int", i, "Opaque", f, false);
    emit("<", "Opaque", f, "Other", i, false);
    emit("and", "Int", i, "", ptr, false);
    emit("notin", "Int", i, "Dict", ptr);
    for (auto container : {"Set", "Dict"}) emit("in", "Int", i, container, nullptr, false);
    emit("?", "Set", nullptr, "Int", i, false);
    emit("?", "Set", nullptr, "Set", nullptr, false);
    emit("?", "Int", i, "Opaque", d, false);
    emit("?", "Opaque", i, "Opaque", d, false);
    emit("?", "Int", i, "Int", i);
    emit("+", "Dict", ptr, "Dict", ptr);
    emit("==", "Dict", ptr, "Dict", ptr);
    emit("+", "Dict", ptr, "Tensor", ptr, false);
    emit("-", "Dict", ptr, "Nat", ptr, false);
    emit("+", "Float", f, "Int", i);
    emit("^", "Byte", c, "Int", i);
    emit("%", "Tensor", ptr, "Tensor", ptr, false);
    emit("?", "Opaque", i, "Other", l, false);
    emit("+", "Int", nullptr, "Int", i, false);
    emit("+", "Int", i, "Int", nullptr, false);
    emit("-", "", ptr, "Int", i, false);
    emit("-", "Int", i, "", ptr, false);
    emit("==", "", i, "Int", i);
    emit("==", "Int", i, "", i);
    for (auto op : {"<=", ">=", ">"}) emit(op, "Nat", ptr, "Long", l);
    emit("mod", "Nat", ptr, "Nat", ptr, false);
    emit("+", "Nat", ptr, "String", ptr);
    emit("+", "Nat", ptr, "Float", f, false);
    emit("+", "Nat", ptr, "", i);
    emit("+", "Nat", i, "Int", i, false);
    for (auto op : {"+", "-", "*", "/"}) {
        emit(op, "Tensor", ptr, "Int", i);
        emit(op, "Long", l, "Tensor", ptr);
        emit(op, "Tensor", ptr, "Opaque", i, false);
        emit(op, "Opaque", i, "Tensor", ptr, false);
    }
    emit("inner", "Int", i, "Tensor", ptr, false);
    emit("@", "Tensor", ptr, "Int", i, false);
    for (std::string name : {"Complex", "Quaternion", "Rational"}) {
        auto* part = name == "Rational" ? static_cast<llvm::Constant*>(l) : static_cast<llvm::Constant*>(d);
        auto* value = llvm::ConstantStruct::getAnon(std::vector<llvm::Constant*>(name == "Quaternion" ? 4 : 2, part));
        for (std::string op : {"+", "-", "*", "/"})
            emit(op, name, value, name, value, name != "Quaternion" || op != "/");
        emit("%", name, value, name, value, false);
    }
    for (auto name : {"Natural", "Integer"}) emit("+", name, l, name, l);
    emit("+", "Char", i, "String", ptr);
    emit("+", "Bool", i, "String", ptr);
    emit("+", "Float", f, "String", ptr);
    emit("+", "Float", i, "String", ptr);
    emit("+", "i32", i, "String", ptr);
    emit("+", "Long", llvm::ConstantInt::get(b.getInt128Ty(), 1), "String", ptr);
    emit("+", "String", i, "Int", i);
    emit("+", "String", ptr, "Nat", i);
    emit("==", "Int", i, "String", ptr);
    require(csecCoerceNumericValue(i, ptr->getType()) == i, "integer to pointer");
    auto* fn = beginFunction();
    auto* str = b.CreateAlloca(ptr->getType());
    auto* other = b.CreateAlloca(i->getType());
    BinaryExpressionNode eq(arg("String", str), "==", arg("String", str));
    require(eq.codegen()->getType()->isIntegerTy(1), "string slot equality");
    for (auto name : {"Set", "Dict", "String", ""}) {
        for (llvm::Value* v : std::vector<llvm::Value*>{str, other, ptr, i, nullptr}) {
            auto concat = std::make_unique<BinaryExpressionNode>(arg("String", ptr), "+", arg(name, v));
            concat->type = basic("String");
            BinaryExpressionNode chain(std::move(concat), "+", arg("Int", i));
            require(chain.codegen()->getType()->isPointerTy(), "string chain");
        }
    }
    auto partial = std::make_unique<BinaryExpressionNode>(arg("String", ptr), "+", nullptr);
    partial->type = basic("String");
    BinaryExpressionNode missing(std::move(partial), "+", arg("Int", i));
    require(missing.codegen()->getType()->isPointerTy(), "missing string operand");
    b.CreateRetVoid();
    require(!llvm::verifyFunction(*fn, &llvm::errs()), "string IR");
}

void shortCircuit() {
    struct Terminating final : Operand {
        explicit Terminating(llvm::Value* v) : Operand(basic("Boolean"), v) {}
        llvm::Value* codegen() override {
            generator().builder.CreateRetVoid();
            return value;
        }
    };
    auto& b = generator().builder;
    for (std::string op : {"and", "or"}) {
        for (int mode = 0; mode < 3; ++mode) {
            auto* fn = beginFunction();
            Node rhs;
            if (mode == 0) rhs = arg("Int", b.CreateAlloca(b.getInt32Ty()));
            else rhs = std::make_unique<Terminating>(mode == 1 ? b.getTrue() : nullptr);
            BinaryExpressionNode expr(arg("Boolean", b.getInt1(op == "and")), op, std::move(rhs));
            auto* result = expr.codegen();
            require(result && result->getType()->isIntegerTy(1), op + " result");
            b.CreateRetVoid();
            require(!llvm::verifyFunction(*fn, &llvm::errs()), op + " control flow");
        }
    }
}

void specializedTypes() {
    auto& cg = generator();
    auto& b = cg.builder;
    auto ptr = llvm::ConstantPointerNull::get(llvm::PointerType::getUnqual(cg.context));
    auto i = b.getInt32(9);
    auto matrix = [](int count) -> Ty {
        std::vector<Ty> args;
        for (int n = 0; n < count; ++n) args.push_back(basic("Int"));
        return std::make_unique<GenericType>(basic("Tensor"), args);
    };
    auto left = std::make_unique<Operand>(std::make_unique<BorrowType>(matrix(3), false), ptr);
    for (auto type : {"Set", "Tensor"}) {
        auto right = std::make_unique<Operand>(std::string(type) == "Set" ? basic("Set") : matrix(2), ptr);
        BinaryExpressionNode op(left->clone(), "@", std::move(right));
        require(bool(op.getType()), "incomplete matrix shape");
    }
    cg.symbolTable.enterScope();
    auto symbol = std::make_unique<ClassSymbol>("Probe", ptr->getType(), "");
    auto& method = symbol->methods["operator+"];
    require(cg.symbolTable.addSymbol("Probe", std::move(symbol)), "class registration");
    auto plus = [&](Ty t, llvm::Value* rhs) {
        return BinaryExpressionNode(std::make_unique<Operand>(std::make_unique<ClassType>("Probe"), ptr),
                                    "+", std::make_unique<Operand>(std::move(t), rhs));
    };
    auto install = [&](Ty t, llvm::Value* impl) {
        method = std::make_unique<Symbol>("operator+", std::move(t), impl, false, SymbolType::METHOD);
    };
    Silence quiet;
    install(basic("Int"), nullptr);
    require(plus(basic("Int"), i).getType()->getKind() == Type::Kind::UNKNOWN, "invalid method");
    auto ft = std::make_unique<FunctionType>();
    ft->parameterTypes.push_back(std::make_unique<ClassType>("Probe"));
    ft->parameterTypes.push_back(basic("Double"));
    install(ft->clone(), nullptr);
    require(plus(basic("Int"), i).getType()->getKind() == Type::Kind::UNKNOWN, "missing return type");
    auto* fn = beginFunction();
    require(!plus(basic("Int"), nullptr).codegen(), "unavailable right operand");
    require(!plus(basic("Int"), i).codegen(), "missing method body");
    ft->returnType = basic("Void");
    auto* target = llvm::Function::Create(llvm::FunctionType::get(b.getVoidTy(), {ptr->getType(), b.getDoubleTy()}, false),
                                         llvm::Function::ExternalLinkage, "addProbe", cg.module.get());
    install(std::move(ft), target);
    auto* result = llvm::dyn_cast_or_null<llvm::CallInst>(plus(basic("Int"), i).codegen());
    require(result && result->getArgOperand(1)->getType()->isDoubleTy(), "widened operator argument");
    require(!plus(nullptr, i).codegen(), "missing operand type");
    auto* record = llvm::StructType::get(cg.context, {i->getType()}, false);
    auto* byValue = llvm::Function::Create(llvm::FunctionType::get(b.getVoidTy(), {ptr->getType(), record}, false),
                                         llvm::Function::ExternalLinkage, "addRecord", cg.module.get());
    auto* invalid = llvm::Function::Create(llvm::FunctionType::get(b.getVoidTy(), false),
                                          llvm::Function::ExternalLinkage, "missingArgs", cg.module.get());
    auto signature = std::make_unique<FunctionType>();
    signature->parameterTypes.push_back(std::make_unique<ClassType>("Probe"));
    signature->parameterTypes.push_back(basic("Int"));
    signature->returnType = basic("Void");
    install(signature->clone(), invalid);
    require(!plus(basic("Int"), i).codegen(), "wrong arity");
    install(std::move(signature), byValue);
    require(!plus(basic("Int"), i).codegen(), "integer instead of record");
    auto malformed = plus(basic("Int"), ptr);
    malformed.left = std::make_unique<Operand>(std::make_unique<ClassType>("Probe"), i);
    require(!malformed.codegen(), "invalid receiver");
    b.CreateRetVoid();
    require(!llvm::verifyFunction(*fn, &llvm::errs()), "overload IR");
    cg.symbolTable.exitScope();
}

}

void testBinary() {
    BinaryExpressionNode missingLeft(nullptr, "+", id("x"));
    BinaryExpressionNode missingRight(id("x"), "+", nullptr);
    require(missingLeft.getType()->getKind() == Type::Kind::UNKNOWN, "missing left operand");
    require(missingRight.getType()->getKind() == Type::Kind::UNKNOWN, "missing right operand");
    tessera::currentSession().takeCodegen();
    ownership();
    operators();
    specializedTypes();
    shortCircuit();
    tessera::currentSession().takeCodegen();
}
