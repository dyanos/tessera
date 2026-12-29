#include "compiler_session.h"
#include "absolute_memory.h"
#include "ast_walk.h"
#include "codegen.h"
#include "source_map.h"
#include "intrinsics.h"
#include "lexer.h"
#include "parser.h"
#include <llvm/IR/Intrinsics.h>
#include <llvm/Support/SaveAndRestore.h>

namespace tessmem {
Compilation& compilation() { return tessera::currentSession().memory.get(); }

namespace {

using Slot = std::unique_ptr<ASTNode>;
using Regions = std::map<std::pair<std::string, std::string>, Declaration*>;

struct Scope {
    std::string function;
    std::string file;
    Declaration* active = nullptr;
    std::map<std::string, std::shared_ptr<Binding>> pointers;
    int line = 0;
    bool restricted = false;
};

std::string location(int line) {
    auto source = sourceLocationOf(line);
    return source.file + ":" + std::to_string(source.line);
}

[[noreturn]] void fail(const Scope& scope, const std::string& message) {
    std::string context;
    if (scope.active) context = " (region " + scope.active->region.name + " declared at " + location(scope.active->line) + ")";
    throw std::runtime_error(location(scope.line) + ": " + message + context);
}

bool isClause(ASTNode* parent, ASTNode* child) {
    if (!parent->contracts) return false;
    const auto& clauses = *parent->contracts;
    for (const auto* group : {&clauses.requiresClauses, &clauses.ensuresClauses, &clauses.invariants, &clauses.decreases})
        for (const auto& clause : *group) if (clause.expression.get() == child) return true;
    return false;
}

class Lowering {
    Regions regions;
    std::map<std::string, std::set<std::string>> calls;
    std::set<std::string> effects;
    std::vector<std::pair<int, std::string>> restrictedCalls;

    Declaration* lookup(const Scope& scope, const std::string& name) const {
        auto found = regions.find({scope.file, name});
        return found == regions.end() ? nullptr : found->second;
    }

    void lower(Slot& slot, MethodCallNode& call, const Scope& scope, std::shared_ptr<Binding> binding, bool pointer) {
        if (!scope.active || scope.restricted) fail(scope, "memory operation requires unsafe access in a runtime context");
        if (sourceLocationOf(scope.line).file != scope.file) fail(scope, "memory operation crosses a file boundary");
        const auto& region = scope.active->region;
        const auto& method = call.methodName;
        const bool write = method == "write" || method == "writeVolatile";
        const bool read = method == "read" || method == "readVolatile";
        if (!pointer && !read && !write) fail(scope, "expected a memory read, write or val binding for ptr");
        if (write && region.mode == "ro") fail(scope, region.name + " is read-only");
        if (read && region.mode == "wo") fail(scope, region.name + " is write-only");
        const bool takesAddress = pointer || !binding;
        if (call.arguments.size() != unsigned(takesAddress) + unsigned(write))
            fail(scope, "incorrect argument count for " + method);
        auto op = std::make_unique<Operation>();
        op->region = region;
        op->binding = std::move(binding);
        op->pointer = pointer;
        op->vol = region.kind == "mmio" || method == "readVolatile" || method == "writeVolatile";
        op->write = write;
        op->line = scope.line;
        op->column = call.column;
        op->methodName = method;
        op->type = std::make_unique<BasicType>(read ? region.type : "Unit");
        op->arguments = std::move(call.arguments);
        for (auto& arg : op->arguments) visit(arg.get(), &arg, scope);
        if (takesAddress) {
            if (auto* literal = dynamic_cast<ValueNode*>(op->arguments.front().get())) {
                switch (literal->valueType) {
                case TokenType::INTEGER_LITERAL: case TokenType::HEX_LITERAL:
                case TokenType::OCTAL_LITERAL: case TokenType::BINARY_LITERAL: break;
                default: fail(scope, "expected an unsigned address literal");
                }
                uint64_t address;
                try { address = parseUnsigned(literal->value); }
                catch (const std::exception& e) { fail(scope, e.what()); }
                const auto width = widthOf(region.type);
                if (address < region.base || address - region.base > region.bytes - width)
                    fail(scope, std::to_string(width) + "-byte access exceeds " + region.name);
                if (address % width) fail(scope, "misaligned memory address");
                op->address = address;
            }
        }
        slot = std::move(op);
    }

    void block(BlockNode& block, Scope scope) {
        if (block.isSpecification) scope.restricted = true;
        if (auto* access = dynamic_cast<Access*>(&block)) {
            if (scope.active) fail(scope, "nested unsafe access is forbidden");
            if (scope.function.empty() || scope.restricted) fail(scope, "unsafe access requires a runtime function");
            if (sourceLocationOf(scope.line).file != scope.file) fail(scope, "memory access crosses a file boundary");
            scope.active = lookup(scope, access->name);
            if (!scope.active) fail(scope, "unknown or non-local memory region " + access->name);
            effects.insert(scope.function);
        }
        for (auto& stmt : block.statements) {
            if (stmt->line) scope.line = stmt->line;
            if (auto* var = dynamic_cast<VariableDeclarationNode*>(stmt.get())) {
                if (lookup(scope, var->name) || scope.pointers.count(var->name))
                    fail(scope, "cannot shadow a region or region pointer");
                auto* call = dynamic_cast<MethodCallNode*>(var->initializer.get());
                auto* id = call ? dynamic_cast<IdentifierNode*>(call->object.get()) : nullptr;
                if (id && call->methodName == "ptr" && lookup(scope, id->value)) {
                    if (scope.restricted || var->isMutable || var->hasExplicitType || var->isConstexpr ||
                        !scope.active || scope.active != lookup(scope, id->value))
                        fail(scope, "region pointer requires an inferred val inside its unsafe access block");
                    auto binding = std::make_shared<Binding>();
                    auto name = var->name;
                    lower(stmt, *call, scope, binding, true);
                    scope.pointers.emplace(name, binding);
                    continue;
                }
            }
            visit(stmt.get(), &stmt, scope);
        }
    }

    void visit(ASTNode* node, Slot* slot, Scope scope) {
        if (!node) return;
        if (node->line) scope.line = node->line;
        if (scope.function.empty()) scope.file = sourceLocationOf(scope.line).file;
        if (auto* fn = dynamic_cast<FunctionDeclarationNode*>(node)) {
            if (scope.active) fail(scope, "nested function inside unsafe access");
            if (lookup(scope, fn->name)) fail(scope, "function shadows a memory region");
            scope.function = fn->name;
            scope.restricted |= fn->isConstexpr || fn->isSpecification || fn->isLemma || fn->isAsync ||
                (fn->metadata && fn->metadata->parallelizable.has_value());
        }
        if (auto* param = dynamic_cast<ParameterNode*>(node); param && lookup(scope, param->name))
            fail(scope, "parameter shadows a memory region");
        if (auto* var = dynamic_cast<VariableDeclarationNode*>(node)) {
            if (lookup(scope, var->name)) fail(scope, "variable shadows a memory region");
            scope.restricted |= var->isConstexpr;
        }
        if (auto* branch = dynamic_cast<IfStatementNode*>(node)) scope.restricted |= branch->isConstexpr;
        auto checkBinding = [&](const std::string& name) {
            if (lookup(scope, name) || scope.pointers.count(name)) fail(scope, "loop shadows a region or memory pointer");
        };
        if (auto* loop = dynamic_cast<ForStatementNode*>(node)) checkBinding(loop->variable);
        if (auto* loop = dynamic_cast<MapStatementNode*>(node)) checkBinding(loop->variable);
        if (auto* loop = dynamic_cast<FilterStatementNode*>(node)) checkBinding(loop->variable);
        if (auto* loop = dynamic_cast<ReduceStatementNode*>(node)) {
            checkBinding(loop->variable);
            checkBinding(loop->accumulatorVariable);
            scope.restricted |= loop->isParallel;
        }
        if (dynamic_cast<LambdaExpressionNode*>(node) || dynamic_cast<PMapStatementNode*>(node) ||
            dynamic_cast<TemplateDeclarationNode*>(node)) scope.restricted = true;
        if (auto* prefix = dynamic_cast<PrefixExpressionNode*>(node)) {
            if (scope.active && prefix->op == "await") fail(scope, "await inside unsafe access");
            if (prefix->op == "go" || prefix->op == "async") scope.restricted = true;
        }
        if (auto* body = dynamic_cast<BlockNode*>(node)) {
            block(*body, std::move(scope));
            return;
        }
        std::string callee;
        if (auto* call = dynamic_cast<MethodCallNode*>(node)) {
            auto* id = dynamic_cast<IdentifierNode*>(call->object.get());
            if (id) {
                auto* region = lookup(scope, id->value);
                auto ptr = scope.pointers.find(id->value);
                if (region || ptr != scope.pointers.end()) {
                    if (!slot || (region && region != scope.active)) fail(scope, "inactive memory region " + id->value);
                    lower(*slot, *call, scope, region ? nullptr : ptr->second, false);
                    return;
                }
            }
            callee = call->methodName;
        }
        if (auto* id = dynamic_cast<IdentifierNode*>(node)) {
            if (scope.pointers.count(id->value) || lookup(scope, id->value))
                fail(scope, "a memory region or pointer may only receive a memory operation");
            if (!id->value.empty()) {
                calls[scope.function].insert(id->value);
                if (scope.restricted) restrictedCalls.emplace_back(scope.line, id->value);
            }
        }
        if (auto* call = dynamic_cast<FunctionCallNode*>(node)) {
            callee = call->functionName;
            if (scope.pointers.count(callee)) fail(scope, "cannot call a memory pointer");
        }
        if (!callee.empty()) {
            calls[scope.function].insert(callee);
            if (scope.restricted) restrictedCalls.emplace_back(scope.line, callee);
        }
        if (scope.restricted && dynamic_cast<CallExpressionNode*>(node))
            fail(scope, "unresolved indirect call in a restricted memory context");
        ast_walk::forEachChild(node, [&](ASTNode* child, Slot* owner) {
            Scope childScope = scope;
            childScope.restricted |= isClause(node, child);
            visit(child, owner, std::move(childScope));
        });
    }

public:
    void run(ProgramNode& program, const Policy& policy, const Compilation& compilation) {
        for (auto& stmt : program.statements) {
            if (auto* decl = dynamic_cast<Declaration*>(stmt.get())) {
                const auto file = sourceLocationOf(decl->line).file;
                if (!compilation.imports.count(file) || !compilation.constructors.count(decl->region.kind))
                    throw std::runtime_error(location(decl->line) + ": missing direct import std.memory");
                try { policy.require(std::filesystem::path(file).u8string(), decl->region); }
                catch (const std::exception& e) { throw std::runtime_error(location(decl->line) + ": " + e.what()); }
                if (!regions.emplace(std::make_pair(file, decl->region.name), decl).second)
                    throw std::runtime_error(location(decl->line) + ": duplicate memory region " + decl->region.name);
            }
        }
        visit(&program, nullptr, {});
        bool changed;
        do {
            changed = false;
            for (const auto& [caller, callees] : calls)
                for (const auto& callee : callees)
                    if (effects.count(callee)) changed |= effects.insert(caller).second;
        } while (changed);
        for (const auto& [line, callee] : restrictedCalls)
            if (effects.count(callee)) throw std::runtime_error(location(line) + ": restricted call to memory function " + callee);
        auto& items = program.statements;
        items.erase(std::remove_if(items.begin(), items.end(), [](const auto& stmt) {
            return dynamic_cast<Declaration*>(stmt.get()) != nullptr;
        }), items.end());
    }
};

}

void Compilation::loadModule(const std::filesystem::path& module, const std::string& text) {
    auto root = binaryDirectory;
    bool trusted = false;
    for (int depth = 0; depth < 3; ++depth, root = root.parent_path()) {
        auto path = root / "lib" / "std" / "memory.csec";
        if (!std::filesystem::is_regular_file(path)) continue;
        trusted = std::filesystem::equivalent(path, module);
        break;
    }
    if (!trusted) throw std::runtime_error("std.memory must resolve to the compiler library");
    if (!constructors.empty()) return;
    llvm::SaveAndRestore<std::set<std::string>> restore(declaredIntrinsics());
    auto tokens = Lexer(text).tokenize();
    auto ast = Parser(tokens).parse();
    for (const auto& stmt : dynamic_cast<ProgramNode&>(*ast).statements) {
        auto* attr = dynamic_cast<AttributeNode*>(stmt.get());
        auto* fn = attr ? dynamic_cast<FunctionDeclarationNode*>(attr->target.get()) : nullptr;
        if (!fn || !fn->isIntrinsic || !fn->isExternal || fn->parameters.size() != 4 ||
            !fn->returnType || fn->returnType->getName() != "Region" ||
            (fn->name != "mmio" && fn->name != "ram") || !constructors.insert(fn->name).second)
            throw std::runtime_error("invalid std.memory intrinsic declaration");
        const char* expected[] = {"ui64", "ui64", "Type", "AccessMode"};
        for (size_t i = 0; i < 4; ++i) {
            auto* parameter = dynamic_cast<ParameterNode*>(fn->parameters[i].get());
            if (!parameter || !parameter->type || parameter->type->getName() != expected[i])
                throw std::runtime_error("invalid std.memory intrinsic parameter");
        }
    }
}

void Compilation::check(ASTNode* root, const std::string& path, const std::string& triple) {
    Policy policy;
    policy.load(path, triple);
    if (!used) return;
    const auto& layout = tessera::currentSession().codegen().module->getDataLayout();
    const auto bits = layout.getPointerSizeInBits(0);
    if (layout.isNonIntegralAddressSpace(0) || (bits != 32 && bits != 64))
        throw std::runtime_error("memory map requires integral 32- or 64-bit pointers");
    Lowering().run(dynamic_cast<ProgramNode&>(*root), policy, *this);
}

llvm::Value* Operation::codegen() {
    auto& cg = tessera::currentSession().codegen();
    auto& builder = cg.builder;
    const auto width = widthOf(region.type);
    auto* integer = builder.getIntNTy(width * 8);
    auto* addressType = builder.getIntPtrTy(cg.module->getDataLayout());
    llvm::Value* ptr = binding ? binding->value : nullptr;
    if (!binding || pointer) {
        llvm::Value* raw;
        if (address) {
            raw = llvm::ConstantInt::get(addressType, *address);
        } else {
            raw = arguments.front()->codegen();
            if (!raw || (!raw->getType()->isIntegerTy(32) && !raw->getType()->isIntegerTy(64)))
                throw std::runtime_error("invalid memory address type");
            raw = builder.CreateZExtOrTrunc(raw, builder.getInt64Ty());
            auto* offset = builder.CreateSub(raw, builder.getInt64(region.base));
            auto* valid = builder.CreateICmpULE(offset, builder.getInt64(region.bytes - width));
            if (width > 1) {
                auto* low = builder.CreateAnd(raw, builder.getInt64(width - 1));
                valid = builder.CreateAnd(valid, builder.CreateICmpEQ(low, builder.getInt64(0)));
            }
            auto* fn = builder.GetInsertBlock()->getParent();
            auto* success = llvm::BasicBlock::Create(cg.context, "memory.valid", fn);
            auto* failure = llvm::BasicBlock::Create(cg.context, "memory.invalid", fn);
            builder.CreateCondBr(valid, success, failure);
            builder.SetInsertPoint(failure);
            builder.CreateIntrinsic(llvm::Intrinsic::trap, llvm::ArrayRef<llvm::Type*>(), llvm::ArrayRef<llvm::Value*>());
            builder.CreateUnreachable();
            builder.SetInsertPoint(success);
            raw = builder.CreateZExtOrTrunc(raw, addressType);
        }
        ptr = builder.CreateIntToPtr(raw, builder.getPtrTy());
    }
    if (pointer) {
        binding->value = ptr;
        return nullptr;
    }
    if (!ptr) throw std::runtime_error("missing checked memory pointer");
    if (write) {
        auto* value = arguments.back()->codegen();
        if (!value || value->getType() != integer) throw std::runtime_error("invalid memory store type");
        return builder.CreateAlignedStore(value, ptr, llvm::Align(width), vol);
    }
    return builder.CreateAlignedLoad(integer, ptr, llvm::Align(width), vol);
}

}
