#include "compiler_session.h"
#include "codegen.h"
#include "class_layout.h"

#include "ClassInstanceCreationNode.h"
#include "ClassDeclarationNode.h"
#include "BinaryExpressionNode.h"
#include "BlockNode.h"
#include "ClassBodyNode.h"
#include "FunctionCallNode.h"
#include "FunctionDeclarationNode.h"
#include "IdentifierNode.h"
#include "IfStatementNode.h"
#include "ParameterNode.h"
#include "ReturnStatementNode.h"
#include "ASTVisitor.h"
#include "ValueNode.h"
#include "VariableDeclarationNode.h"
#include "TensorRuntime.h"
#include "type_utils.h"
#include "builtin_structs.h"
#include "all_ast.h"
#include "type_checker.h"

#include <charconv>
#include <iostream>
#include <llvm/IR/DataLayout.h>
#include <llvm/IR/Function.h>

#include "utils.h"
#include "ast_walk.h"
#include "interfaces.h"

struct tessera::TemplateState {
    std::unordered_map<std::string, std::pair<std::string, std::vector<std::unique_ptr<Type>>>> instances;
    std::unordered_map<std::string, std::unique_ptr<ASTNode>> pending;
    std::unordered_set<std::string> generating;
};

namespace {
std::string mangleTemplateClassName(const std::string& className,
                                    const std::vector<std::unique_ptr<Type>>& templateArgs) {
    std::string mangledName = className;
    for (const auto& arg : templateArgs) {
        mangledName += "$" + templateArgumentName(arg.get());
    }
    return mangledName;
}

llvm::Value* coerceForStore(llvm::Value* value, llvm::Type* targetType) {
    return coerceValueToLLVMType(value, targetType);
}

void substituteTypeVariables(std::unique_ptr<Type>& type,
                             const std::vector<std::string>& typeParams,
                             const std::vector<std::unique_ptr<Type>>& concreteArgs) {
    if (!type) {
        return;
    }

    if (type->getKind() == Type::Kind::VARIABLE) {
        for (size_t i = 0; i < typeParams.size(); ++i) {
            if (type->getName() == typeParams[i] && i < concreteArgs.size() && concreteArgs[i]) {
                type = concreteArgs[i]->clone();
                return;
            }
        }
    }

    if (type->getKind() == Type::Kind::GENERIC) {
        auto* generic = dynamic_cast<GenericType*>(type.get());
        if (generic) {
            substituteTypeVariables(generic->baseType, typeParams, concreteArgs);
            for (auto& arg : generic->typeArguments) {
                substituteTypeVariables(arg, typeParams, concreteArgs);
            }
        }
    }
}

ClassSymbol* ensureTemplateClassInstantiation(const std::string& className,
                                              const std::vector<std::unique_ptr<Type>>& templateArgs);

// Instance class name -> (template name, template arguments), for every instance created.
std::unordered_map<std::string, std::pair<std::string, std::vector<std::unique_ptr<Type>>>>& templateInstanceTable() {
    return tessera::currentSession().templates.get().instances;
}

std::unordered_set<std::string>& templateInstantiationsInProgress();

// Instances registered while type checking, generated once code generation starts (by mangled name).
std::unordered_map<std::string, std::unique_ptr<ASTNode>>& pendingTemplateClasses() {
    return tessera::currentSession().templates.get().pending;
}

void generateTemplateClass(CodeGenerator& cg, ASTNode* declaration, const std::string& mangledName) {
    templateInstantiationsInProgress().insert(mangledName);
    auto* savedInsertBlock = cg.builder.GetInsertBlock();
    auto savedInsertPoint = cg.builder.GetInsertPoint();
    auto* savedCurrentSymbol = cg.symbolTable.getCurrentSymbol();
    cg.symbolTable.saveCurrentSymbol();
    cg.symbolTable.setCurrentSymbol(nullptr);
    declaration->codegen();
    cg.symbolTable.popCurrentSymbol();
    cg.symbolTable.setCurrentSymbol(savedCurrentSymbol);
    if (savedInsertBlock) {
        cg.builder.SetInsertPoint(savedInsertBlock, savedInsertPoint);
    }
    templateInstantiationsInProgress().erase(mangledName);
}

// Template instantiations being generated right now (by mangled name). A class that mentions its
// own instance type (`def operator +(o: GF<P>): GF<P>`) refers to the instance by name instead of
// instantiating it again.
std::unordered_set<std::string>& templateInstantiationsInProgress() {
    return tessera::currentSession().templates.get().generating;
}

struct TemplateBinding {
    std::vector<std::string> names;              // all template parameters, type and non-type
    std::vector<std::unique_ptr<Type>> arguments;
    std::unordered_map<std::string, std::string> constants;  // non-type parameter -> its value text
};

// Substitutes the template parameters in `type`, and turns an applied template type such as
// GF<7> (also GF<P> after substitution) into the instance class type GF$7.
void resolveTemplateType(std::unique_ptr<Type>& type, const TemplateBinding& binding) {
    if (!type) return;
    switch (type->getKind()) {
        case Type::Kind::VARIABLE:
        case Type::Kind::CLASS:
            // A non-type parameter can also be parsed as a class name in some positions.
            for (size_t i = 0; i < binding.names.size(); ++i) {
                if (type->getName() == binding.names[i] && i < binding.arguments.size() && binding.arguments[i]) {
                    type = binding.arguments[i]->clone();
                    return;
                }
            }
            return;
        case Type::Kind::GENERIC: {
            auto* generic = dynamic_cast<GenericType*>(type.get());
            if (!generic) return;
            resolveTemplateType(generic->baseType, binding);
            for (auto& argument : generic->typeArguments) resolveTemplateType(argument, binding);
            const std::string baseName = generic->baseType ? generic->baseType->getName() : "";
            auto* symbol = tessera::currentSession().codegen().symbolTable.lookup(baseName);
            if (!symbol || symbol->symbolType != SymbolType::TEMPLATE) return;
            const std::string mangled = mangleTemplateClassName(baseName, generic->typeArguments);
            if (!templateInstantiationsInProgress().count(mangled)) {
                ensureTemplateClassInstantiation(baseName, generic->typeArguments);
            }
            type = std::make_unique<ClassType>(mangled);
            return;
        }
        case Type::Kind::ARRAY: {
            auto* array = dynamic_cast<ArrayType*>(type.get());
            if (array) resolveTemplateType(array->elementType, binding);
            return;
        }
        case Type::Kind::BORROW:
        case Type::Kind::MUTABLE_BORROW: {
            auto* borrow = dynamic_cast<BorrowType*>(type.get());
            if (borrow) resolveTemplateType(borrow->baseType, binding);
            return;
        }
        case Type::Kind::BOX: {
            auto* box = dynamic_cast<BoxType*>(type.get());
            if (box) resolveTemplateType(box->baseType, binding);
            return;
        }
        case Type::Kind::FUNCTION: {
            auto* function = dynamic_cast<FunctionType*>(type.get());
            if (!function) return;
            for (auto& parameter : function->parameterTypes) resolveTemplateType(parameter, binding);
            resolveTemplateType(function->returnType, binding);
            return;
        }
        case Type::Kind::TUPLE: {
            auto* tuple = dynamic_cast<TupleType*>(type.get());
            if (tuple) for (auto& element : tuple->elementTypes) resolveTemplateType(element, binding);
            return;
        }
        default:
            return;
    }
}

// Substitutes the template parameters throughout a cloned method body or initializer: non-type
// parameters used as values, and every type written in it (declarations, `new C<...>`, explicit
// call type arguments, lambda parameters).
void substituteTemplateBinding(ASTNode* node, const TemplateBinding& binding) {
    if (!node) return;
    auto visit = [&](const std::unique_ptr<ASTNode>& child) { substituteTemplateBinding(child.get(), binding); };
    if (node->type) resolveTemplateType(node->type, binding);

    if (auto* identifier = dynamic_cast<IdentifierNode*>(node)) {
        auto it = binding.constants.find(identifier->value);
        if (it != binding.constants.end()) identifier->value = it->second;
        return;
    }
    if (auto* block = dynamic_cast<BlockNode*>(node)) { for (auto& st : block->statements) visit(st); return; }
    if (auto* ret = dynamic_cast<ReturnStatementNode*>(node)) { visit(ret->expression); return; }
    if (auto* binary = dynamic_cast<BinaryExpressionNode*>(node)) { visit(binary->left); visit(binary->right); return; }
    if (auto* unary = dynamic_cast<UnaryExpressionNode*>(node)) { visit(unary->expression); return; }
    if (auto* prefix = dynamic_cast<PrefixExpressionNode*>(node)) { visit(prefix->expression); return; }
    if (auto* postfix = dynamic_cast<PostfixExpressionNode*>(node)) { visit(postfix->expression); return; }
    if (auto* ifNode = dynamic_cast<IfStatementNode*>(node)) {
        visit(ifNode->condition);
        substituteTemplateBinding(ifNode->thenBlock.get(), binding);
        substituteTemplateBinding(ifNode->elseBlock.get(), binding);
        return;
    }
    if (auto* loop = dynamic_cast<WhileStatementNode*>(node)) {
        visit(loop->condition);
        substituteTemplateBinding(loop->body.get(), binding);
        return;
    }
    if (auto* loop = dynamic_cast<ForStatementNode*>(node)) {
        visit(loop->iterableExpr);
        substituteTemplateBinding(loop->body.get(), binding);
        return;
    }
    if (auto* range = dynamic_cast<RangeExpressionNode*>(node)) { visit(range->startExpr); visit(range->endExpr); return; }
    if (auto* decl = dynamic_cast<VariableDeclarationNode*>(node)) {
        resolveTemplateType(decl->type, binding);  // VariableDeclarationNode has its own `type`
        visit(decl->initializer);
        return;
    }
    if (auto* assignment = dynamic_cast<AssignmentExpressionNode*>(node)) { visit(assignment->left); visit(assignment->right); return; }
    if (auto* call = dynamic_cast<FunctionCallNode*>(node)) {
        for (auto& t : call->explicitTypeArgs) resolveTemplateType(t, binding);
        for (auto& argument : call->arguments) visit(argument);
        return;
    }
    if (auto* method = dynamic_cast<MethodCallNode*>(node)) {
        visit(method->object);
        for (auto& argument : method->arguments) visit(argument);
        return;
    }
    if (auto* access = dynamic_cast<AccessFieldNode*>(node)) { visit(access->base); return; }
    if (auto* access = dynamic_cast<ArrayAccessNode*>(node)) {
        visit(access->array);
        visit(access->index);
        for (auto& spec : access->indices) {
            if (!spec) continue;
            visit(spec->index); visit(spec->start); visit(spec->end); visit(spec->step);
        }
        return;
    }
    if (auto* creation = dynamic_cast<ClassInstanceCreationNode*>(node)) {
        for (size_t i = 0; i < binding.names.size() && i < binding.arguments.size(); ++i) {
            if (creation->className != binding.names[i] || !creation->templateArgs.empty() || !binding.arguments[i]) continue;
            creation->className = binding.arguments[i]->getName();
            creation->defaultValue = creation->arguments.empty() && isPrimitiveType(creation->className);
            break;
        }
        for (auto& t : creation->templateArgs) resolveTemplateType(t, binding);
        for (auto& argument : creation->arguments) visit(argument);
        return;
    }
    if (auto* literal = dynamic_cast<ArrayLiteralNode*>(node)) { for (auto& e : literal->elements) visit(e); return; }
    if (auto* tuple = dynamic_cast<TupleExpressionNode*>(node)) { for (auto& e : tuple->elements) visit(e); return; }
    if (auto* dict = dynamic_cast<DictLiteralNode*>(node)) {
        for (auto& k : dict->keys) visit(k);
        for (auto& v : dict->values) visit(v);
        return;
    }
    if (auto* match = dynamic_cast<MatchExpressionNode*>(node)) {
        visit(match->expression);
        for (auto& c : match->cases) { visit(c.first); visit(c.second); }
        return;
    }
    if (auto* cast = dynamic_cast<CastingExpressionNode*>(node)) { visit(cast->expression); return; }
    if (auto* lambda = dynamic_cast<LambdaExpressionNode*>(node)) {
        for (auto& argument : lambda->arguments) {
            if (auto* parameter = dynamic_cast<ParameterNode*>(argument.get())) resolveTemplateType(parameter->type, binding);
        }
        visit(lambda->body);
        return;
    }
    if (auto* destructuring = dynamic_cast<DestructuringAssignmentNode*>(node)) { visit(destructuring->value); return; }
}

TemplateBinding makeTemplateBinding(const TemplateSymbol& tmplSymbol, const std::vector<std::unique_ptr<Type>>& templateArgs) {
    TemplateBinding binding;
    if (!tmplSymbol.templateParams.empty()) {
        for (const auto& param : tmplSymbol.templateParams) binding.names.push_back(param.name);
    }
    else {
        binding.names = tmplSymbol.typeParameters;
    }
    for (const auto& argument : templateArgs) binding.arguments.push_back(argument ? argument->clone() : std::make_unique<UnknownType>());
    for (size_t i = 0; i < tmplSymbol.templateParams.size() && i < templateArgs.size(); ++i) {
        if (!tmplSymbol.templateParams[i].isType && templateArgs[i]) {
            binding.constants[tmplSymbol.templateParams[i].name] = templateArgs[i]->getName();
        }
    }
    return binding;
}

void substituteTemplateConstants(ASTNode* node,
                                 const std::unordered_map<std::string, std::string>& constantValues) {
    if (!node) {
        return;
    }

    if (auto* identifier = dynamic_cast<IdentifierNode*>(node)) {
        auto it = constantValues.find(identifier->value);
        if (it != constantValues.end()) {
            identifier->value = it->second;
        }
        return;
    }

    if (auto* block = dynamic_cast<BlockNode*>(node)) {
        for (auto& stmt : block->statements) {
            substituteTemplateConstants(stmt.get(), constantValues);
        }
        return;
    }

    if (auto* returnStmt = dynamic_cast<ReturnStatementNode*>(node)) {
        substituteTemplateConstants(returnStmt->expression.get(), constantValues);
        return;
    }

    if (auto* binary = dynamic_cast<BinaryExpressionNode*>(node)) {
        substituteTemplateConstants(binary->left.get(), constantValues);
        substituteTemplateConstants(binary->right.get(), constantValues);
        return;
    }

    if (auto* ifStmt = dynamic_cast<IfStatementNode*>(node)) {
        substituteTemplateConstants(ifStmt->condition.get(), constantValues);
        substituteTemplateConstants(ifStmt->thenBlock.get(), constantValues);
        substituteTemplateConstants(ifStmt->elseBlock.get(), constantValues);
        return;
    }

    if (auto* varDecl = dynamic_cast<VariableDeclarationNode*>(node)) {
        substituteTemplateConstants(varDecl->initializer.get(), constantValues);
        return;
    }

    if (auto* call = dynamic_cast<FunctionCallNode*>(node)) {
        for (auto& arg : call->arguments) {
            substituteTemplateConstants(arg.get(), constantValues);
        }
        return;
    }
}

void substituteFunctionBinding(FunctionDeclarationNode& function, const TemplateBinding& binding) {
    for (auto& param : function.parameters) {
        if (auto* parameter = dynamic_cast<ParameterNode*>(param.get())) resolveTemplateType(parameter->type, binding);
    }
    resolveTemplateType(function.returnType, binding);
    substituteTemplateBinding(function.body.get(), binding);
}

void substituteClassTemplateArguments(ClassDeclarationNode* classDecl, const TemplateBinding& binding) {
    if (!classDecl) {
        return;
    }

    for (auto& param : classDecl->constructorParams) {
        auto* paramNode = dynamic_cast<ParameterNode*>(param.get());
        if (paramNode) {
            resolveTemplateType(paramNode->type, binding);
        }
    }

    auto* classBody = dynamic_cast<ClassBodyNode*>(classDecl->body.get());
    if (!classBody) {
        return;
    }

    for (auto& field : classBody->fields) {
        auto* fieldNode = dynamic_cast<VariableDeclarationNode*>(field.get());
        if (!fieldNode) {
            continue;
        }
        resolveTemplateType(fieldNode->type, binding);
        substituteTemplateBinding(fieldNode->initializer.get(), binding);
    }

    for (auto& method : classBody->methods) {
        auto* methodNode = dynamic_cast<FunctionDeclarationNode*>(method.get());
        if (!methodNode) {
            continue;
        }
        substituteFunctionBinding(*methodNode, binding);
    }
}

ClassSymbol* ensureTemplateClassInstantiation(const std::string& className,
                                              const std::vector<std::unique_ptr<Type>>& templateArgs) {
    auto& cg = tessera::currentSession().codegen();
    auto* symbol = cg.symbolTable.lookup(className);
    if (!symbol || symbol->symbolType != SymbolType::TEMPLATE) {
        return nullptr;
    }

    auto* tmplSymbol = dynamic_cast<TemplateSymbol*>(symbol);
    auto* classDecl = tmplSymbol ? dynamic_cast<ClassDeclarationNode*>(tmplSymbol->declaration.get()) : nullptr;
    if (!tmplSymbol || !classDecl) {
        return nullptr;
    }

    std::string mangledName = mangleTemplateClassName(className, templateArgs);
    {
        auto& info = templateInstanceTable()[mangledName];
        if (info.first.empty()) {
            info.first = className;
            for (const auto& argument : templateArgs) {
                info.second.push_back(argument ? argument->clone() : std::make_unique<UnknownType>());
            }
        }
    }
    auto& pending = pendingTemplateClasses();
    if (auto* existingClass = cg.symbolTable.lookupClass(mangledName)) {
        // Registered while type checking: generate it now that code generation has started.
        auto it = pending.find(mangledName);
        if (it != pending.end() && cg.generatingCode && !templateInstantiationsInProgress().count(mangledName)) {
            std::unique_ptr<ASTNode> declaration = std::move(it->second);
            pending.erase(it);
            generateTemplateClass(cg, declaration.get(), mangledName);
            existingClass = cg.symbolTable.lookupClass(mangledName);
        }
        tmplSymbol->classInstantiations[mangledName] = existingClass;
        return existingClass;
    }

    auto clonedDecl = classDecl->clone();
    auto* clonedClass = dynamic_cast<ClassDeclarationNode*>(clonedDecl.get());
    if (!clonedClass) {
        return nullptr;
    }
    clonedClass->name = mangledName;

    // Mark the instance as in progress before substituting: its own methods may name GF<P>.
    templateInstantiationsInProgress().insert(mangledName);
    struct InProgress {
        std::string name;
        ~InProgress() { templateInstantiationsInProgress().erase(name); }
    } inProgress{mangledName};
    const TemplateBinding binding = makeTemplateBinding(*tmplSymbol, templateArgs);
    substituteClassTemplateArguments(clonedClass, binding);

    if (!cg.generatingCode) {
        // Type checking: register the instance's class symbol and methods (so operators and method
        // calls on it type-check) and generate its code later -- the program's external functions and
        // other declarations its methods call are not generated yet.
        auto* savedCurrentSymbol = cg.symbolTable.getCurrentSymbol();
        cg.symbolTable.saveCurrentSymbol();
        cg.symbolTable.setCurrentSymbol(nullptr);
        TypeChecker checker;
        clonedClass->accept(checker);
        cg.symbolTable.popCurrentSymbol();
        cg.symbolTable.setCurrentSymbol(savedCurrentSymbol);
        pendingTemplateClasses()[mangledName] = std::move(clonedDecl);
    }
    else {
        generateTemplateClass(cg, clonedClass, mangledName);
    }

    auto* instantiatedSymbol = cg.symbolTable.lookupClass(mangledName);
    if (instantiatedSymbol) {
        tmplSymbol->classInstantiations[mangledName] = instantiatedSymbol;
    }
    return instantiatedSymbol;
}
}

void ClassInstanceCreationNode::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

llvm::Value* ClassInstanceCreationNode::codegen() {
    auto& cg = tessera::currentSession().codegen();

    if (defaultValue) {
        BasicType basicType(className);
        if (basicType.isStringTy()) return cg.builder.CreateGlobalString("", "default.string");
        if (llvm::Type* type = cg.getLLVMType(&basicType)) return llvm::Constant::getNullValue(type);
    }
    // Primitive allocation: return typed pointer from malloc. A class the program declares under a
    // primitive's name (`class Word`) is a class.
    if (isPrimitiveType(className) && !cg.symbolTable.lookupClass(className)) {
        BasicType basicType(className);
        llvm::Type* type = cg.getLLVMType(&basicType);
        if (!type) {
            std::cerr << "Error: Unsupported primitive type '" << className << "'" << std::endl;
            return nullptr;
        }

        const llvm::DataLayout& dl = cg.module->getDataLayout();
        uint64_t typeSize = dl.getTypeAllocSize(type);
        llvm::Value* allocSize = llvm::ConstantInt::get(llvm::Type::getInt64Ty(cg.context), typeSize);
        llvm::Value* rawPtr = cg.builder.CreateCall(cg.mallocFunction, allocSize, "malloc");
        return cg.builder.CreateBitCast(rawPtr, llvm::PointerType::getUnqual(type->getContext()), "newptr");
    }

    if (className == "Tensor") {
        const auto* resolved = dynamic_cast<const GenericType*>(type.get());
        const auto& typeArguments = stackTensor && resolved ? resolved->typeArguments : templateArgs;
        if (typeArguments.size() < 2) {
            cg.reportError("Tensor requires at least one dimension");
            return nullptr;
        }

        std::vector<llvm::Value*> dims;
        auto* i64Ty = llvm::Type::getInt64Ty(cg.context);
        for (size_t i = 1; i < typeArguments.size(); ++i) {
            const std::string name = typeArguments[i] ? typeArguments[i]->getName() : "";
            const auto* axis = dynamic_cast<const TensorAxisType*>(typeArguments[i].get());
            if (axis && axis->form == TensorAxisType::Form::RuntimeReference) {
                if (stackTensor) {
                    cg.error("Stack Tensor axis ", i, " requires a compile-time size; use 'new Tensor' for '", name, "'");
                    return nullptr;
                }
                IdentifierNode reference(name);
                const auto referenceType = reference.getType();
                if (!referenceType || !referenceType->isIntegerTy()) {
                    cg.error("Tensor axis ", i, " requires an integer variable, got '", name, "'");
                    return nullptr;
                }
                llvm::Value* value = reference.codegen();
                if (!value || !value->getType()->isIntegerTy()) {
                    cg.error("Cannot read integer Tensor axis ", i, " from '", name, "'");
                    return nullptr;
                }
                dims.push_back(cg.builder.CreateSExtOrTrunc(value, i64Ty, "tensor.dim.value"));
                continue;
            }
            if (typeArguments.size() == 2 && name == "0") break;

            int64_t dim = 0;
            const auto end = name.data() + name.size();
            const auto [ptr, ec] = std::from_chars(name.data(), end, dim);
            if (ec != std::errc{} || ptr != end || dim <= 0) {
                cg.error("Tensor axis ", i, " must be a positive integer literal, got '", name, "'");
                return nullptr;
            }
            dims.push_back(llvm::ConstantInt::get(i64Ty, dim));
        }

        llvm::Value* fillValue = nullptr;
        if (!arguments.empty()) {
            fillValue = arguments.front()->codegen();
        }
        return stackTensor ? TensorRuntime::createStackTensor(cg, dims, fillValue)
                           : TensorRuntime::createTensor(cg, dims, fillValue);
    }

    // Built-in value aggregates: `new Complex(re, im)` etc. produce a struct value.
    if (const auto* builtinFields = builtinValueStructFields(className)) {
        auto* structSymbol = dynamic_cast<StructSymbol*>(cg.symbolTable.lookup(className));
        auto* structType = structSymbol ? llvm::dyn_cast_or_null<llvm::StructType>(structSymbol->structType) : nullptr;
        if (!structType) {
            std::cerr << "Error: built-in type '" << className << "' is unavailable" << std::endl;
            return nullptr;
        }
        if (arguments.size() != builtinFields->size()) {
            std::cerr << "Error: new " << className << "(...) takes " << builtinFields->size() << " arguments" << std::endl;
            return nullptr;
        }
        llvm::Value* aggregate = llvm::UndefValue::get(structType);
        for (size_t i = 0; i < arguments.size(); ++i) {
            llvm::Value* value = arguments[i] ? arguments[i]->codegen() : nullptr;
            if (!value) return nullptr;
            llvm::Type* fieldType = structType->getElementType(static_cast<unsigned>(i));
            if (fieldType->isDoubleTy()) {
                if (value->getType()->isIntegerTy()) value = cg.builder.CreateSIToFP(value, fieldType);
                else if (value->getType()->isFloatTy()) value = cg.builder.CreateFPExt(value, fieldType);
            } else if (fieldType->isIntegerTy() && value->getType()->isIntegerTy() && value->getType() != fieldType) {
                value = cg.builder.CreateSExtOrTrunc(value, fieldType);
            } else if (fieldType->isIntegerTy() && value->getType()->isFloatingPointTy()) {
                value = cg.builder.CreateFPToSI(value, fieldType);
            }
            aggregate = cg.builder.CreateInsertValue(aggregate, value, { static_cast<unsigned>(i) });
        }
        return aggregate;
    }

    std::string resolvedClassName = className;

    // Template Class instantiation: new ClassName<Type>(args)
    if (!templateArgs.empty()) {
        if (auto* instantiatedClass = ensureTemplateClassInstantiation(className, templateArgs)) {
            resolvedClassName = instantiatedClass->name;
        }
    }

    auto classSymbolOpt = cg.symbolTable.lookupClass(resolvedClassName);
    if (!classSymbolOpt) {
        std::cerr << "Error: Class '" << resolvedClassName << "' not found" << std::endl;
        return nullptr;
    }

    auto* classSymbol = classSymbolOpt;
    llvm::StructType* classType = llvm::dyn_cast<llvm::StructType>(classSymbol->classType);
    if (!classType) {
        std::cerr << "Error: Unknown type about class '" << resolvedClassName << "'" << std::endl;
        return nullptr;
    }

    llvm::Value* instance = nullptr;
    if (classSymbol->isStruct) {
        instance = cg.createEntryAlloca(classType, "newstruct");
    }
    else {
        const llvm::DataLayout& dl = cg.module->getDataLayout();
        uint64_t typeSize = dl.getTypeAllocSize(classType);
        llvm::Value* allocSize = llvm::ConstantInt::get(llvm::Type::getInt64Ty(cg.context), typeSize);
        llvm::Value* rawPtr = cg.builder.CreateCall(cg.mallocFunction, allocSize, "newobj.malloc");
        instance = cg.builder.CreateBitCast(rawPtr, llvm::PointerType::getUnqual(classType->getContext()), "newobj");
    }

    ClassLayout layout(*classSymbol);
    if (!layout.valid) return nullptr;
    if (layout.storage.size() > layout.indices.size()) {
        cg.builder.CreateStore(llvm::Constant::getNullValue(classType), instance);
    }
    unsigned fieldIndex = 0;
    auto initializeField = [&](const std::string& fieldName, const std::unique_ptr<Type>& fieldType, llvm::Value* value) -> bool {
        llvm::Type* targetType = getABIStorageType(fieldType.get());
        if (!targetType) {
            std::cerr << "Error: Unsupported field type in class '" << resolvedClassName << "'" << std::endl;
            return false;
        }
        if (!value) {
            value = llvm::Constant::getNullValue(targetType);
        }
        if (targetType->isPointerTy()) {
            const bool stackArray = cg.stackArrayBase(value) != nullptr;
            value = cg.copyStackBufferToHeap(value);
            if (stackArray && cg.arrayDropFunction(fieldType.get())) cg.trackArrayElements(value, cg.arrayLength(value));
        }
        value = cg.takeOwned(value, fieldType.get());
        value = coerceForStore(value, targetType);
        if (!value || value->getType() != targetType) {
            std::cerr << "Error: Constructor value for field '" << fieldName << "' has incompatible type" << std::endl;
            return false;
        }
        if (fieldIndex >= layout.indices.size() || layout.indices[fieldIndex] >= classType->getNumElements() ||
            classType->getElementType(layout.indices[fieldIndex]) != targetType) {
            std::cerr << "Error: Field layout for '" << resolvedClassName << "' does not match initializer '" << fieldName << "'" << std::endl;
            return false;
        }
        llvm::Value* fieldPtr = cg.builder.CreateStructGEP(classType, instance, layout.indices[fieldIndex], fieldName + ".init");
        cg.builder.CreateStore(value, fieldPtr);
        fieldIndex += 1;
        return true;
    };

    // Prefer the declaration order preserved in the instantiated ClassSymbol's
    // struct body by re-reading the original class declaration when possible.
    if (!templateArgs.empty() && !classSymbol->superClassSymbol) {
        auto* symbol = cg.symbolTable.lookup(className);
        auto* tmplSymbol = symbol && symbol->symbolType == SymbolType::TEMPLATE ? dynamic_cast<TemplateSymbol*>(symbol) : nullptr;
        auto* originalClass = tmplSymbol ? dynamic_cast<ClassDeclarationNode*>(tmplSymbol->declaration.get()) : nullptr;
        if (originalClass) {
            if (arguments.size() > originalClass->constructorParams.size()) {
                std::cerr << "Error: Too many constructor arguments for class '" << resolvedClassName << "'" << std::endl;
                return nullptr;
            }

            std::unordered_map<std::string, std::string> constantValues;
            for (size_t i = 0; i < tmplSymbol->templateParams.size() && i < templateArgs.size(); ++i) {
                if (!tmplSymbol->templateParams[i].isType && templateArgs[i]) {
                    constantValues[tmplSymbol->templateParams[i].name] = templateArgs[i]->getName();
                }
            }

            std::vector<std::unique_ptr<Type>> concreteTypes;
            concreteTypes.reserve(templateArgs.size());
            for (const auto& arg : templateArgs) {
                concreteTypes.push_back(arg ? arg->clone() : std::make_unique<UnknownType>());
            }
            const TemplateBinding constructionBinding = makeTemplateBinding(*tmplSymbol, templateArgs);

            cg.symbolTable.enterScope();
            auto failTemplateInitialization = [&]() -> llvm::Value* {
                cg.symbolTable.exitScope();
                return nullptr;
            };

            std::vector<std::unique_ptr<ASTNode>> clonedCtorParams;
            clonedCtorParams.reserve(originalClass->constructorParams.size());
            for (const auto& param : originalClass->constructorParams) {
                clonedCtorParams.push_back(param ? param->clone() : nullptr);
            }

            // Evaluate every argument before binding any constructor parameter: a later argument must
            // not see an earlier parameter in place of the caller's variable of the same name.
            std::vector<llvm::Value*> evaluatedArgs;
            for (size_t i = 0; i < clonedCtorParams.size(); ++i) {
                evaluatedArgs.push_back(i < arguments.size() ? arguments[i]->codegen() : nullptr);
            }
            for (size_t i = 0; i < clonedCtorParams.size(); ++i) {
                auto* param = dynamic_cast<ParameterNode*>(clonedCtorParams[i].get());
                if (!param) {
                    continue;
                }
                resolveTemplateType(param->type, constructionBinding);
                llvm::Value* argValue = evaluatedArgs[i];
                if (!initializeField(param->name, param->type, argValue)) {
                    return failTemplateInitialization();
                }
                llvm::Type* targetType = getABIStorageType(param->type.get());
                if (!argValue && targetType) {
                    argValue = llvm::Constant::getNullValue(targetType);
                }
                argValue = coerceForStore(argValue, targetType);
                cg.symbolTable.addSymbol(
                    param->name,
                    std::make_unique<Symbol>(param->name, param->type ? param->type->clone() : std::make_unique<UnknownType>(), argValue, false, SymbolType::VARIABLE));
            }

            if (auto* originalBody = dynamic_cast<ClassBodyNode*>(originalClass->body.get())) {
                for (const auto& fieldAst : originalBody->fields) {
                    auto clonedField = fieldAst ? fieldAst->clone() : nullptr;
                    auto* fieldNode = dynamic_cast<VariableDeclarationNode*>(clonedField.get());
                    if (!fieldNode) {
                        continue;
                    }
                    resolveTemplateType(fieldNode->type, constructionBinding);
                    substituteTemplateBinding(fieldNode->initializer.get(), constructionBinding);
                    llvm::Value* initValue = fieldNode->initializer ? fieldNode->initializer->codegen() : nullptr;
                    if (!initializeField(fieldNode->name, fieldNode->type, initValue)) {
                        return failTemplateInitialization();
                    }
                }
            }

            cg.symbolTable.exitScope();
            {
                ClassType instanceType(resolvedClassName);
                llvm::Function* drop = cg.classDropFunction(&instanceType);
                if (!drop) drop = cg.structCountFunction(&instanceType, false);
                cg.registerOwnedTemporary(instance, drop);
            }
            return instance;
        }
    }

    if (arguments.size() != classSymbol->constructorParamOrder.size()) {
        std::cerr << "Error: Constructor for class '" << resolvedClassName << "' expects "
                  << classSymbol->constructorParamOrder.size() << " argument(s), got "
                  << arguments.size() << std::endl;
        return nullptr;
    }

    cg.symbolTable.enterScope();
    auto failInitialization = [&]() -> llvm::Value* {
        cg.symbolTable.exitScope();
        return nullptr;
    };

    // Evaluate every argument before binding any constructor parameter (see above).
    std::vector<llvm::Value*> evaluatedArgs;
    for (auto& argument : arguments) evaluatedArgs.push_back(argument->codegen());
    for (size_t i = 0; i < classSymbol->constructorParamOrder.size(); ++i) {
        const std::string& paramName = classSymbol->constructorParamOrder[i];
        auto paramIt = classSymbol->constructorParams.find(paramName);
        if (paramIt == classSymbol->constructorParams.end() || !paramIt->second || !paramIt->second->type) {
            std::cerr << "Error: Missing constructor parameter metadata for '" << paramName << "'" << std::endl;
            return failInitialization();
        }

        llvm::Value* argValue = evaluatedArgs[i];
        if (!initializeField(paramName, paramIt->second->type, argValue)) {
            return failInitialization();
        }

        llvm::Type* targetType = getABIStorageType(paramIt->second->type.get());
        argValue = coerceForStore(argValue, targetType);
        cg.symbolTable.addSymbol(
            paramName,
            std::make_unique<Symbol>(paramName, paramIt->second->type->clone(), argValue, false, SymbolType::VARIABLE));
    }

    // Constructor field initializers are emitted inline, so a class that eagerly constructs its own
    // type in a field default (`var next: Node = new Node(0)`) recurses forever at codegen. Detect
    // re-entry into the same class's field initialization and fail with a diagnostic rather than
    // overflowing the stack. The guard sits after the constructor-argument loop above so a
    // legitimate same-class argument (`new A(new A(5))`) is not caught.
    if (cg.classesUnderConstruction.count(resolvedClassName)) {
        std::cerr << "Error: class '" << resolvedClassName
                  << "' eagerly constructs its own type in a field initializer (infinite "
                     "construction); reference or nullable fields are not yet supported" << std::endl;
        if (instance && llvm::isa<llvm::CallInst>(instance)) cg.builder.CreateCall(cg.freeFunction, { instance });
        return failInitialization();
    }
    cg.classesUnderConstruction.insert(resolvedClassName);
    struct ConstructionGuard {
        std::unordered_set<std::string>& set;
        std::string name;
        ~ConstructionGuard() { set.erase(name); }
    } constructionGuard{cg.classesUnderConstruction, resolvedClassName};

    for (const auto& fieldName : classSymbol->fieldOrder) {
        auto fieldIt = classSymbol->fields.find(fieldName);
        if (fieldIt == classSymbol->fields.end() || !fieldIt->second || !fieldIt->second->type) {
            std::cerr << "Error: Missing field metadata for '" << fieldName << "'" << std::endl;
            return failInitialization();
        }

        auto initIt = classSymbol->fieldInitializers.find(fieldName);
        ASTNode* initializer = initIt != classSymbol->fieldInitializers.end() ? initIt->second.get() : nullptr;
        if (!initializer) {
            std::cerr << "Error: Field '" << fieldName << "' in class '" << resolvedClassName
                      << "' is not initialized" << std::endl;
            return failInitialization();
        }

        llvm::Value* initValue = initializer->codegen();
        if (!initializeField(fieldName, fieldIt->second->type, initValue)) {
            return failInitialization();
        }
        llvm::Type* targetType = getABIStorageType(fieldIt->second->type.get());
        initValue = coerceForStore(initValue, targetType);
        cg.symbolTable.addSymbol(
            fieldName,
            std::make_unique<Symbol>(fieldName, fieldIt->second->type->clone(), initValue, fieldIt->second->isMutable, SymbolType::VARIABLE));
    }

    cg.symbolTable.exitScope();
    {
        ClassType instanceType(resolvedClassName);
        llvm::Function* drop = cg.classDropFunction(&instanceType);
        if (!drop) drop = cg.structCountFunction(&instanceType, false);
        cg.registerOwnedTemporary(instance, drop);
    }

    return instance;
}

// The LLVM type of a template instance first needed by a signature: generate a pending instance.
// True when `type` names no template parameter, so an applied template type in it can be instantiated.
static bool isConcreteType(const Type* type) {
    if (!type) return false;
    switch (type->getKind()) {
        case Type::Kind::VARIABLE:
        case Type::Kind::UNKNOWN:
            return false;
        case Type::Kind::GENERIC: {
            auto* generic = dynamic_cast<const GenericType*>(type);
            if (!generic) return false;
            for (const auto& argument : generic->typeArguments) {
                if (!isConcreteType(argument.get())) return false;
            }
            return true;
        }
        case Type::Kind::ARRAY: {
            auto* array = dynamic_cast<const ArrayType*>(type);
            return array && isConcreteType(array->elementType.get());
        }
        case Type::Kind::FUNCTION: {
            auto* function = dynamic_cast<const FunctionType*>(type);
            if (!function) return false;
            for (const auto& p : function->parameterTypes) if (!isConcreteType(p.get())) return false;
            return !function->returnType || isConcreteType(function->returnType.get()) ||
                   function->returnType->getKind() == Type::Kind::UNKNOWN;
        }
        case Type::Kind::TUPLE: {
            auto* tuple = dynamic_cast<const TupleType*>(type);
            if (!tuple) return false;
            for (const auto& e : tuple->elementTypes) if (!isConcreteType(e.get())) return false;
            return true;
        }
        default:
            return true;
    }
}

static void normalizeType(std::unique_ptr<Type>& type) {
    static const TemplateBinding none;
    if (type && isConcreteType(type.get())) resolveTemplateType(type, none);
}

std::unique_ptr<FunctionDeclarationNode> specializeOperator(TemplateDeclarationNode& declaration,
                                                           Type& lhs, Type* rhs) {
    auto* function = dynamic_cast<FunctionDeclarationNode*>(declaration.declaration.get());
    if (!function || function->parameters.size() != (rhs ? 2 : 1)) return nullptr;
    TemplateBinding binding;
    for (const auto& param : declaration.templateParams) binding.names.push_back(param.name);
    binding.arguments.resize(binding.names.size());
    auto match = [&](auto&& self, Type& pattern, Type& actual) -> bool {
        for (size_t i = 0; i < binding.names.size(); ++i) {
            if (pattern.getName() != binding.names[i]) continue;
            auto& argument = binding.arguments[i];
            if (argument) return argument->getName() == actual.getName();
            argument = actual.clone();
            return true;
        }
        auto* generic = dynamic_cast<GenericType*>(&pattern);
        if (!generic) return pattern.getName() == actual.getName();
        std::string base;
        std::vector<std::unique_ptr<Type>> arguments;
        if (!templateInstanceArguments(actual.getName(), &base, &arguments) ||
            base != generic->getName() || arguments.size() != generic->typeArguments.size()) return false;
        for (size_t i = 0; i < arguments.size(); ++i) {
            if (!self(self, *generic->typeArguments[i], *arguments[i])) return false;
        }
        return true;
    };
    for (size_t i = 0; i < function->parameters.size(); ++i) {
        auto pattern = function->parameters[i]->getType();
        if (!pattern || !match(match, *pattern, i ? *rhs : lhs)) return nullptr;
    }
    for (size_t i = 0; i < binding.arguments.size(); ++i) {
        if (!binding.arguments[i]) return nullptr;
        if (!declaration.templateParams[i].isType)
            binding.constants[binding.names[i]] = binding.arguments[i]->getName();
        for (const auto& bound : declaration.templateParams[i].bounds)
            if (!implementsInterface(binding.arguments[i].get(), bound)) return nullptr;
    }
    auto instance = std::make_unique<FunctionDeclarationNode>(*function);
    substituteFunctionBinding(*instance, binding);
    return instance;
}

void normalizeAppliedTemplateTypes(ASTNode* root) {
    ast_walk::walk(root, nullptr, [](ASTNode* node, std::unique_ptr<ASTNode>*) {
        // A template's own body is resolved when it is instantiated.
        if (dynamic_cast<TemplateDeclarationNode*>(node)) return false;
        if (auto* param = dynamic_cast<ParameterNode*>(node)) normalizeType(param->type);
        else if (auto* decl = dynamic_cast<VariableDeclarationNode*>(node)) normalizeType(decl->type);
        else if (auto* fn = dynamic_cast<FunctionDeclarationNode*>(node)) normalizeType(fn->returnType);
        return true;
    });
}

bool templateInstanceArguments(const std::string& instanceName, std::string* templateName,
                               std::vector<std::unique_ptr<Type>>* arguments) {
    auto& table = templateInstanceTable();
    auto it = table.find(instanceName);
    if (it == table.end()) return false;
    if (templateName) *templateName = it->second.first;
    if (arguments) {
        arguments->clear();
        for (const auto& argument : it->second.second) arguments->push_back(argument->clone());
    }
    return true;
}

ClassSymbol* instantiateTemplateClass(const std::string& templateName, const std::vector<std::unique_ptr<Type>>& arguments) {
    return ensureTemplateClassInstantiation(templateName, arguments);
}

std::string templateInstanceName(const std::string& templateName, const std::vector<std::unique_ptr<Type>>& arguments) {
    return mangleTemplateClassName(templateName, arguments);
}

bool materializeTemplateClass(const std::string& mangledName) {
    auto& cg = tessera::currentSession().codegen();
    auto& pending = pendingTemplateClasses();
    auto it = pending.find(mangledName);
    if (it == pending.end() || !cg.generatingCode || templateInstantiationsInProgress().count(mangledName)) return false;
    std::unique_ptr<ASTNode> declaration = std::move(it->second);
    pending.erase(it);
    generateTemplateClass(cg, declaration.get(), mangledName);
    return true;
}

std::unique_ptr<Type> ClassInstanceCreationNode::getType() {
    if (!templateArgs.empty()) {
        if (className == "Tensor") {
            if (type) return type->clone();
            std::vector<std::unique_ptr<Type>> clonedArgs;
            clonedArgs.reserve(templateArgs.size());
            for (const auto& arg : templateArgs) {
                clonedArgs.push_back(arg ? arg->clone() : std::make_unique<UnknownType>());
            }
            return std::make_unique<GenericType>(std::make_unique<BasicType>("Tensor"), clonedArgs);
        }
        if (className != "Tensor") {
            ensureTemplateClassInstantiation(className, templateArgs);
        }
        std::string mangledName = mangleTemplateClassName(className, templateArgs);
        return std::make_unique<ClassType>(mangledName);
    }

    if (defaultValue) return std::make_unique<BasicType>(className);
    return std::make_unique<ClassType>(className);
}
