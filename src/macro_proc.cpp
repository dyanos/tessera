#include "macro_proc.h"
#include "macro_proc_internal.h"

#include "all_ast.h"
#include "lexer.h"
#include "macro_expander.h"

#include <llvm/ExecutionEngine/ExecutionEngine.h>
#include <llvm/ExecutionEngine/MCJIT.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IRReader/IRReader.h>
#include <llvm/Support/DynamicLibrary.h>
#include <llvm/Support/SourceMgr.h>
#include <llvm/Support/TargetSelect.h>

#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <sstream>

namespace macros {

namespace {

enum Origin { PassThrough = 0, Generated = 1, CallSite = 2 };

struct Stream {
    std::vector<Token> tokens;
    std::vector<int> origin;
    const StructFields* fields = nullptr;
};

struct ProcState {
    std::map<int64_t, Stream> streams;
    int64_t nextHandle = 1;
    std::deque<std::string> strings;
    bool failed = false;
    std::string errorMessage;
    int errorLine = 0;
    int errorColumn = 0;
    std::vector<std::unique_ptr<llvm::LLVMContext>> contexts;
    std::vector<std::unique_ptr<llvm::ExecutionEngine>> engines;
    std::map<std::string, uint64_t> entries;
};

ProcState& state() {
    static ProcState s;
    return s;
}

Stream* stream(int64_t h) {
    auto it = state().streams.find(h);
    return it == state().streams.end() ? nullptr : &it->second;
}

const char* keep(std::string s) {
    state().strings.push_back(std::move(s));
    return state().strings.back().c_str();
}

int64_t newStream() {
    int64_t h = state().nextHandle++;
    state().streams[h] = Stream{};
    return h;
}

bool validIndex(Stream* s, int32_t i) {
    return s && i >= 0 && static_cast<size_t>(i) < s->tokens.size();
}

void pushToken(Stream* s, const Token& t, int origin) {
    s->tokens.push_back(t);
    s->origin.push_back(origin);
}

}

namespace detail {

std::map<std::string, uint64_t>& procEntries() {
    return state().entries;
}

int64_t tess_ts_new() { return newStream(); }

void tess_ts_free(int64_t h) { state().streams.erase(h); }

int32_t tess_ts_len(int64_t h) {
    Stream* s = stream(h);
    return s ? static_cast<int32_t>(s->tokens.size()) : 0;
}

int32_t tess_ts_kind(int64_t h, int32_t i) {
    Stream* s = stream(h);
    return validIndex(s, i) ? static_cast<int32_t>(s->tokens[static_cast<size_t>(i)].type) : -1;
}

const char* tess_ts_text(int64_t h, int32_t i) {
    Stream* s = stream(h);
    return validIndex(s, i) ? keep(baseName(s->tokens[static_cast<size_t>(i)].value)) : "";
}

int32_t tess_ts_line(int64_t h, int32_t i) {
    Stream* s = stream(h);
    return validIndex(s, i) ? s->tokens[static_cast<size_t>(i)].line : 0;
}

void tess_ts_push(int64_t h, int32_t kind, const char* text) {
    Stream* s = stream(h);
    if (!s) return;
    Token t{static_cast<TokenType>(kind), text ? text : "", 0, 0};
    pushToken(s, t, Generated);
}

void tess_ts_push_call_site(int64_t h, const char* text) {
    Stream* s = stream(h);
    if (!s) return;
    pushToken(s, Token{TokenType::IDENTIFIER, text ? text : "", 0, 0}, CallSite);
}

void tess_ts_push_from(int64_t h, int64_t from, int32_t i) {
    Stream* s = stream(h);
    Stream* f = stream(from);
    if (!s || !validIndex(f, i)) return;
    pushToken(s, f->tokens[static_cast<size_t>(i)], f->origin[static_cast<size_t>(i)]);
}

void tess_ts_append(int64_t h, int64_t other) {
    Stream* s = stream(h);
    Stream* o = stream(other);
    if (!s || !o || s == o) return;
    for (size_t i = 0; i < o->tokens.size(); ++i) pushToken(s, o->tokens[i], o->origin[i]);
}

int64_t tess_ts_slice(int64_t h, int32_t from, int32_t to) {
    int64_t out = newStream();
    Stream* s = stream(h);
    Stream* o = stream(out);
    if (!s) return out;
    size_t a = static_cast<size_t>(std::max(from, 0));
    size_t b = std::min(static_cast<size_t>(std::max(to, 0)), s->tokens.size());
    for (size_t i = a; i < b; ++i) pushToken(o, s->tokens[i], s->origin[i]);
    return out;
}

int64_t tess_ts_parse(const char* source) {
    int64_t out = newStream();
    Lexer lexer(source ? source : "");
    std::vector<Token> tokens = lexer.tokenize();
    Stream* o = stream(out);
    for (Token t : tokens) {
        if (t.type == TokenType::COMMENT || t.type == TokenType::END_OF_FILE) continue;
        t.line = 0;
        t.column = 0;
        pushToken(o, t, Generated);
    }
    return out;
}

int32_t tess_ts_split_count(int64_t h, const char* sep) {
    Stream* s = stream(h);
    if (!s || s->tokens.empty()) return 0;
    int32_t count = 1;
    int depth = 0;
    for (const Token& t : s->tokens) {
        if (isOpenDelimiter(t)) ++depth;
        else if (t.type == TokenType::OPERATOR && (t.value == ")" || t.value == "]" || t.value == "}" || t.value == "%]")) --depth;
        else if (depth == 0 && t.type == TokenType::OPERATOR && t.value == sep) ++count;
    }
    return count;
}

int64_t tess_ts_split_part(int64_t h, const char* sep, int32_t index) {
    int64_t out = newStream();
    Stream* s = stream(h);
    Stream* o = stream(out);
    if (!s) return out;
    int32_t part = 0;
    int depth = 0;
    for (size_t i = 0; i < s->tokens.size(); ++i) {
        const Token& t = s->tokens[i];
        bool close = t.type == TokenType::OPERATOR && (t.value == ")" || t.value == "]" || t.value == "}" || t.value == "%]");
        if (depth == 0 && t.type == TokenType::OPERATOR && t.value == sep) {
            ++part;
            continue;
        }
        if (isOpenDelimiter(t)) ++depth;
        else if (close) --depth;
        if (part == index) pushToken(o, t, s->origin[i]);
    }
    return out;
}

const char* tess_ts_to_string(int64_t h) {
    Stream* s = stream(h);
    return s ? keep(tokensToText(s->tokens)) : "";
}

void tess_ts_error(const char* message, int64_t h, int32_t i) {
    auto& st = state();
    if (st.failed) return;
    st.failed = true;
    st.errorMessage = message ? message : "procedural macro failed";
    st.errorLine = 0;
    st.errorColumn = 0;
    Stream* s = stream(h);
    if (validIndex(s, i)) {
        st.errorLine = s->tokens[static_cast<size_t>(i)].line;
        st.errorColumn = s->tokens[static_cast<size_t>(i)].column;
    }
}

const StructFields* structFields(int64_t h) {
    auto* s = stream(h);
    if (s && s->fields) return s->fields;
    tess_ts_error("field reflection requires a struct derive item", h, 0);
    return nullptr;
}

const char* tess_ts_struct_name(int64_t h, int32_t parent) {
    const auto* fields = structFields(h);
    if (!fields) return "";
    return keep(parent ? fields->parent : fields->name);
}

int32_t tess_ts_constructor_count(int64_t h) {
    const auto* fields = structFields(h);
    return fields ? fields->constructorCount : 0;
}

int32_t tess_ts_field_count(int64_t h) {
    const auto* fields = structFields(h);
    return fields ? static_cast<int32_t>(fields->entries.size()) : 0;
}

const StructField* structField(int64_t h, int32_t i) {
    const auto* fields = structFields(h);
    if (!fields) return nullptr;
    if (i < 0 || static_cast<size_t>(i) >= fields->entries.size()) {
        tess_ts_error("struct field index out of bounds", h, 0);
        return nullptr;
    }
    return &fields->entries[static_cast<size_t>(i)];
}

int32_t tess_ts_field_property(int64_t h, int32_t i, int32_t kind) {
    const auto* field = structField(h, i);
    if (!field) return 0;
    if (kind == 0) return field->isMutable;
    if (kind == 1) return field->hasDefault;
    if (kind == 3) return static_cast<int32_t>(field->typeArgs.size());
    return !field->type.empty();
}

const char* tess_ts_field_type_arg(int64_t h, int32_t i, int32_t index) {
    const auto* field = structField(h, i);
    if (!field) return "";
    if (index < 0 || static_cast<size_t>(index) >= field->typeArgs.size()) {
        tess_ts_error("field type argument index out of bounds", h, 0);
        return "";
    }
    return keep(field->typeArgs[index]);
}

const char* tess_ts_field(int64_t h, int32_t i, int32_t type) {
    const auto* field = structField(h, i);
    if (!field) return "";
    if (type && field->type.empty()) tess_ts_error("fieldType requires an explicit field type", h, 0);
    if (type == 2) return keep(field->typeName);
    return keep(type ? field->type : field->name);
}

const std::map<std::string, void*>& apiSymbols() {
    static const std::map<std::string, void*> symbols = {
        {"tess_ts_struct_name", reinterpret_cast<void*>(&tess_ts_struct_name)},
        {"tess_ts_constructor_count", reinterpret_cast<void*>(&tess_ts_constructor_count)},
        {"tess_ts_field_property", reinterpret_cast<void*>(&tess_ts_field_property)},
        {"tess_ts_field_type_arg", reinterpret_cast<void*>(&tess_ts_field_type_arg)},
        {"tess_ts_field_count", reinterpret_cast<void*>(&tess_ts_field_count)},
        {"tess_ts_field", reinterpret_cast<void*>(&tess_ts_field)},
        {"tess_ts_new", reinterpret_cast<void*>(&tess_ts_new)},
        {"tess_ts_free", reinterpret_cast<void*>(&tess_ts_free)},
        {"tess_ts_len", reinterpret_cast<void*>(&tess_ts_len)},
        {"tess_ts_kind", reinterpret_cast<void*>(&tess_ts_kind)},
        {"tess_ts_text", reinterpret_cast<void*>(&tess_ts_text)},
        {"tess_ts_line", reinterpret_cast<void*>(&tess_ts_line)},
        {"tess_ts_push", reinterpret_cast<void*>(&tess_ts_push)},
        {"tess_ts_push_call_site", reinterpret_cast<void*>(&tess_ts_push_call_site)},
        {"tess_ts_push_from", reinterpret_cast<void*>(&tess_ts_push_from)},
        {"tess_ts_append", reinterpret_cast<void*>(&tess_ts_append)},
        {"tess_ts_slice", reinterpret_cast<void*>(&tess_ts_slice)},
        {"tess_ts_parse", reinterpret_cast<void*>(&tess_ts_parse)},
        {"tess_ts_split_count", reinterpret_cast<void*>(&tess_ts_split_count)},
        {"tess_ts_split_part", reinterpret_cast<void*>(&tess_ts_split_part)},
        {"tess_ts_to_string", reinterpret_cast<void*>(&tess_ts_to_string)},
        {"tess_ts_error", reinterpret_cast<void*>(&tess_ts_error)},
    };
    return symbols;
}

int64_t streamOf(const std::vector<Token>& tokens) {
    int64_t h = newStream();
    Stream* s = stream(h);
    for (const Token& t : tokens) {
        if (t.type != TokenType::COMMENT) pushToken(s, t, PassThrough);
    }
    return h;
}

std::vector<Token> invokeProc(const MacroDef& def, const std::vector<Token>& args, const std::vector<Token>& item,
                              uint32_t mark, const StructFields* fields) {
    auto& st = state();
    auto entry = st.entries.find(def.procSymbol);
    if (entry == st.entries.end() || entry->second == 0) {
        throw MacroError("procedural macro '" + def.name + "' has no entry point", 0, 0);
    }
    const int64_t firstHandle = st.nextHandle;
    int64_t argsHandle = streamOf(args);
    int64_t itemHandle = streamOf(item);
    stream(itemHandle)->fields = fields;
    st.failed = false;
    using Entry = int64_t (*)(int64_t, int64_t);
    int64_t result = reinterpret_cast<Entry>(entry->second)(argsHandle, itemHandle);
    std::vector<Token> out;
    if (st.failed) {
        std::string message = st.errorMessage;
        int line = st.errorLine;
        int column = st.errorColumn;
        for (int64_t h = firstHandle; h < st.nextHandle; ++h) st.streams.erase(h);
        throw MacroError(message, line, column);
    }
    if (Stream* s = stream(result)) {
        const std::string callSiteMarks = registry().callSiteMarks;
        for (size_t i = 0; i < s->tokens.size(); ++i) {
            Token t = s->tokens[i];
            if (t.type == TokenType::IDENTIFIER) {
                if (s->origin[i] == Generated) t.value = withMark(baseName(t.value), mark);
                else if (s->origin[i] == CallSite) t.value = withMarks(baseName(t.value), callSiteMarks);
            }
            out.push_back(t);
        }
    }
    for (int64_t h = firstHandle; h < st.nextHandle; ++h) st.streams.erase(h);
    return out;
}

const char* readProcList(ProcList list, const std::string& irPath, std::string& error) {
    const char* manifest = list ? list() : nullptr;
    if (!manifest) error = "macro module " + irPath + " has no macro list";
    return manifest;
}

}

std::vector<std::string>& procModulePaths() {
    static std::vector<std::string> paths;
    return paths;
}

void releaseProcModules() {
    auto& st = state();
    registry().procInvoker = {};
    registry().resetUserMacros();
    procModulePaths().clear();
    st.engines.clear();
    st = ProcState{};
}

bool loadProcModule(const std::string& irPath, const RuntimeSymbol& runtimeSymbol, std::string& error) {
    using namespace detail;
    LLVMLinkInMCJIT();
    llvm::InitializeNativeTarget();
    llvm::InitializeNativeTargetAsmPrinter();
    llvm::InitializeNativeTargetAsmParser();

    auto& st = state();
    st.contexts.push_back(std::make_unique<llvm::LLVMContext>());
    llvm::SMDiagnostic diagnostic;
    auto module = llvm::parseIRFile(irPath, diagnostic, *st.contexts.back());
    if (!module) {
        error = "cannot read macro module IR " + irPath + ": " + diagnostic.getMessage().str();
        return false;
    }

    std::vector<std::pair<llvm::Function*, void*>> mappings;
    std::string listSymbol;
    std::map<std::string, std::string> wrapperSymbols;
    for (llvm::Function& function : *module) {
        const std::string name = function.getName().str();
        if (function.isDeclaration()) {
            if (function.isIntrinsic()) continue;
            void* address = nullptr;
            auto api = apiSymbols().find(name);
            if (api != apiSymbols().end()) address = api->second;
            else address = runtimeSymbol(name);
            if (address) {
                llvm::sys::DynamicLibrary::AddSymbol(name, address);
                mappings.emplace_back(&function, address);
            }
            continue;
        }
        auto pos = name.find("__tess_macro_");
        if (pos == std::string::npos) continue;
        function.setLinkage(llvm::GlobalValue::ExternalLinkage);
        std::string suffix = name.substr(pos + std::string("__tess_macro_").size());
        if (suffix == "list") listSymbol = name;
        else wrapperSymbols[suffix] = name;
    }
    if (listSymbol.empty()) {
        error = "macro module " + irPath + " defines no macros";
        return false;
    }

    std::string engineError;
    llvm::EngineBuilder builder(std::move(module));
    builder.setErrorStr(&engineError).setEngineKind(llvm::EngineKind::JIT);
    llvm::ExecutionEngine* engine = builder.create();
    if (!engine) {
        error = "cannot create the macro JIT: " + engineError;
        return false;
    }
    st.engines.emplace_back(engine);
    for (const auto& [symbol, address] : mappings) {
        engine->addGlobalMapping(symbol, address);
    }
    engine->finalizeObject();
    engine->runStaticConstructorsDestructors(false);

    auto list = reinterpret_cast<ProcList>(engine->getFunctionAddress(listSymbol));
    const char* manifest = readProcList(list, irPath, error);
    if (!manifest) return false;
    std::istringstream lines(manifest);
    std::string line;
    while (std::getline(lines, line)) {
        if (line.size() < 3 || line[1] != ':') continue;
        std::string rest = line.substr(2);
        std::string macroName = rest;
        std::string function = rest;
        auto eq = rest.find('=');
        if (eq != std::string::npos) {
            macroName = rest.substr(0, eq);
            function = rest.substr(eq + 1);
        }
        MacroDef def;
        def.name = macroName;
        def.proc = line[0] == 'f' ? ProcKind::FunctionLike : line[0] == 'a' ? ProcKind::Attribute : ProcKind::Derive;
        def.procSymbol = irPath + "#" + function;
        auto wrapper = wrapperSymbols.find(function);
        if (wrapper == wrapperSymbols.end()) {
            error = "macro module " + irPath + " has no entry for '" + function + "'";
            return false;
        }
        st.entries[def.procSymbol] = engine->getFunctionAddress(wrapper->second);
        try {
            registry().add(def);
        }
        catch (const MacroError& e) {
            error = e.what();
            return false;
        }
    }
    registry().procInvoker = invokeProc;
    return true;
}

std::string procWrapperSource(ASTNode* program, std::string& error) {
    auto* root = dynamic_cast<ProgramNode*>(program);
    if (!root) return "";
    std::string wrappers;
    std::string list;
    for (auto& statement : root->statements) {
        auto* attr = dynamic_cast<AttributeNode*>(statement.get());
        if (!attr) continue;
        auto* fn = dynamic_cast<FunctionDeclarationNode*>(attr->target.get());
        if (!fn) continue;
        std::string kind;
        std::string deriveName;
        if (auto* id = dynamic_cast<IdentifierNode*>(attr->expr.get())) {
            if (id->value == "Macro") kind = "f";
            else if (id->value == "AttributeMacro") kind = "a";
        }
        else if (auto* call = dynamic_cast<FunctionCallNode*>(attr->expr.get())) {
            if (call->functionName == "DeriveMacro") {
                kind = "d";
                auto* name = call->arguments.size() == 1 ? dynamic_cast<ValueNode*>(call->arguments[0].get()) : nullptr;
                if (!name || name->valueType != TokenType::STRING_LITERAL) {
                    error = "DeriveMacro on '" + fn->name + "' needs one string argument, the derive name";
                    return "";
                }
                deriveName = name->value;
            }
        }
        if (kind.empty()) continue;
        size_t expected = kind == "a" ? 2 : 1;
        if (fn->parameters.size() != expected) {
            error = "macro function '" + fn->name + "' must take " + std::to_string(expected) + " TokenStream parameter(s)";
            return "";
        }
        std::string call = kind == "a" ? fn->name + "(new TokenStream(args), new TokenStream(item))"
                         : kind == "d" ? fn->name + "(new TokenStream(item))"
                                       : fn->name + "(new TokenStream(args))";
        wrappers += "def __tess_macro_" + fn->name + "(args: Long, item: Long): Long = " + call + ".h\n";
        list += kind + ":" + (kind == "d" ? deriveName + "=" + fn->name : fn->name) + "\\n";
    }
    if (list.empty()) {
        error = "the macro module declares no [@Macro], [@AttributeMacro] or [@DeriveMacro(\"Name\")] function";
        return "";
    }
    wrappers += "def __tess_macro_list(): String = \"" + list + "\"\n";
    return wrappers;
}

}
