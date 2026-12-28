#include "script_engine.h"
#include "script_full.h"
#include "script_transport.h"
#include "script_binding.h"
#include <charconv>
#include <filesystem>
#include <map>
#include <stdexcept>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

using namespace tess_script;

namespace {
thread_local std::string creationError;

std::string workerPath() {
#ifdef _WIN32
    HMODULE module = nullptr;
    wchar_t path[32768];
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&workerPath), &module)) throw std::runtime_error("Cannot locate engine");
    DWORD n = GetModuleFileNameW(module, path, 32768);
    if (!n || n >= 32768) throw std::runtime_error("Cannot locate engine path");
    return (std::filesystem::path(path).parent_path() / "tess-script-worker.exe").u8string();
#else
    Dl_info info{};
    if (!dladdr(reinterpret_cast<void*>(&workerPath), &info) || !info.dli_fname || info.dli_fname[0] != '/')
        throw std::runtime_error("Cannot locate engine");
    auto base = std::filesystem::canonical(info.dli_fname).parent_path();
#ifdef __APPLE__
    return (base / "TesseraScript.app/Contents/MacOS/TesseraScript").string();
#else
    return (base / "tess-script-worker").string();
#endif
#endif
}

int32_t number(const std::string& text) {
    int32_t result;
    auto end = text.data() + text.size();
    auto parsed = std::from_chars(text.data(), end, result);
    if (parsed.ec != std::errc{} || parsed.ptr != end) throw std::runtime_error("Invalid worker integer");
    return result;
}
}

struct TessScriptEngine {
    const int level;
    std::string error;
    std::unique_ptr<tess_script::FullSession> full;
    std::unique_ptr<tess_script::Transport> worker;
    struct Binding { TessUnary fn; TessContextUnary contextual; void* context; int access; };
    std::map<std::string, Binding> bindings;
    std::map<std::string, TypedBinding> typed;
    std::map<int64_t, void*> objects;
    Value last;
    std::string callbackError;
    bool busy = false;

    explicit TessScriptEngine(int mode) : level(mode) {
        if (level == TESS_FULL) {
            full = std::make_unique<tess_script::FullSession>();
        } else {
            worker = std::make_unique<tess_script::Transport>();
            std::string reply;
            if (!worker->start(workerPath(), 3 - level, error) || !worker->exchange("H", reply, error))
                throw std::runtime_error(error);
            if (reply != "TESS1 " + std::to_string(3 - level)) throw std::runtime_error("Worker handshake failed");
        }
    }

    bool allows(int access) const {
        return (access == TESS_SAFE && level >= TESS_RESTRICTED) ||
               (access == TESS_SENSITIVE && level >= TESS_MEMORY_LIMITED);
    }

    bool request(std::string message, int32_t* out = nullptr, Value* value = nullptr) {
        if (!worker) throw std::runtime_error("Worker unavailable, recreate engine");
        try {
            for (unsigned calls = 0; calls <= 256; ++calls) {
                std::string reply;
                if (!worker->exchange(message, reply, error)) {
                    worker.reset();
                    return false;
                }
                if (reply.size() > 65536 || reply.find('\0') != std::string::npos)
                    throw std::runtime_error("Invalid worker reply");
                if (reply.rfind("E", 0) == 0) {
                    error = reply.substr(1);
                    return false;
                }
                if (!out && !value && reply == "O") return true;
                if (value && reply.rfind("W", 0) == 0) {
                    std::string_view data(reply);
                    data.remove_prefix(1);
                    *value = decode(data);
                    if (!data.empty()) throw Error("Trailing worker data");
                    return true;
                }
                if (out && reply.rfind("V", 0) == 0) {
                    *out = number(reply.substr(1));
                    return true;
                }
                auto space = reply.find(' ');
                if (calls < 256 && reply.rfind("D", 0) == 0 && space != reply.npos) {
                    auto found = typed.find(reply.substr(1, space-1));
                    if (found == typed.end() || !allows(found->second.access))
                        throw Error("Unauthorized typed callback");
                    try {
                        std::string_view data(reply);
                        data.remove_prefix(space+1);
                        std::vector<Value> args;
                        while (!data.empty() && args.size() < 32) args.push_back(decode(data));
                        if (!data.empty()) throw Error("Too many arguments");
                        message = "A" + encode(found->second.invoke(args));
                    } catch (...) { message = "EInvalid host call or result"; }
                    continue;
                }
                if (calls == 256 || reply.rfind("C", 0) != 0 || space == std::string::npos)
                    throw std::runtime_error("Unexpected worker request");
                auto binding = bindings.find(reply.substr(1, space - 1));
                if (binding == bindings.end() || !allows(binding->second.access))
                    throw std::runtime_error("Unauthorized host callback");
                const auto& target = binding->second;
                auto arg = number(reply.substr(space + 1));
                message = "R" + std::to_string(target.fn ? target.fn(arg) : target.contextual(target.context, arg));
            }
            throw std::runtime_error("Callback budget exhausted");
        } catch (...) {
            worker.reset();
            throw;
        }
    }

    template<class F> int run(F fn) {
        if (busy) return 0;
        busy = true;
        error.clear();
        callbackError.clear();
        bool ok = false;
        try { ok = fn(); }
        catch (const std::exception& e) { error = e.what(); }
        catch (...) { error = "Script operation failed"; }
        if (!callbackError.empty()) { error = callbackError; ok = false; }
        busy = false;
        return ok ? 1 : 0;
    }
};

void* tess_script_object_ptr(const TessScriptEngine* engine, int64_t id) {
    if (!engine || !engine->full) return nullptr;
    auto it = engine->objects.find(id);
    return it == engine->objects.end() ? nullptr : it->second;
}

TessScriptEngine* tess_script_create(void) { return tess_script_create_with(TESS_ISOLATED); }

TessScriptEngine* tess_script_create_with(int level) {
    creationError.clear();
    try {
        if (level < TESS_ISOLATED || level > TESS_FULL) throw std::runtime_error("Invalid isolation level");
        return new TessScriptEngine(level);
    } catch (const std::exception& e) { creationError = e.what(); }
    catch (...) { creationError = "Engine creation failed"; }
    return nullptr;
}

void tess_script_close(TessScriptEngine* engine) {
    if (engine && !engine->busy) delete engine;
}

const char* tess_script_error(const TessScriptEngine* engine) {
    return engine ? engine->error.c_str() : creationError.c_str();
}

int tess_script_exec(TessScriptEngine* engine, const char* source) {
    return engine && engine->run([&] {
        if (!source || std::char_traits<char>::length(source) > 65536) throw std::runtime_error("Invalid source");
        return engine->full ? engine->full->execute(source, engine->error) : engine->request(std::string("X") + source);
    });
}

int tess_script_eval(TessScriptEngine* engine, const char* expression, int32_t* result) {
    return engine && engine->run([&] {
        if (!result || !expression || std::char_traits<char>::length(expression) > 65536)
            throw std::runtime_error("Invalid expression or result");
        return engine->full ? engine->full->evaluate(expression, *result, engine->error)
                            : engine->request(std::string("V") + expression, result);
    });
}

static int registerFunction(TessScriptEngine* engine, const char* name, TessUnary fn, TessContextUnary contextual, void* context, int access) {
    return engine && engine->run([&] {
        if (!engine->allows(access)) throw std::runtime_error("Host function denied by isolation policy");
        std::string id = name ? name : "";
        if ((!fn && !contextual) || !identifier(id) || engine->typed.count(id) ||
            engine->typed.count(memberName(id, "", false)) ||
            engine->bindings.count(id)) throw std::runtime_error("Invalid or duplicate function");
        if (engine->full) {
            if (!engine->full->bind(id, fn, engine->error, contextual, context)) return false;
        } else if (!engine->request("B" + id)) return false;
        engine->bindings.emplace(id, TessScriptEngine::Binding{fn, contextual, context, access});
        return true;
    });
}

int tess_script_bind(TessScriptEngine* engine, const char* name, TessUnary fn, int access) {
    return registerFunction(engine, name, fn, nullptr, nullptr, access);
}

int tess_script_bind_context(TessScriptEngine* engine, const char* name, TessContextUnary fn, void* context, int access) {
    return registerFunction(engine, name, nullptr, fn, context, access);
}

int tess_script_eval_value(TessScriptEngine* engine, const char* expression, TessValue* result) {
    return engine && engine->run([&] {
        if (!result || !expression || std::strlen(expression) > 65536)
            throw Error("Invalid expression or result");
        bool ok = engine->full ? engine->full->evaluateTyped(expression, engine->last, engine->error)
                               : engine->request(std::string("Q") + expression, nullptr, &engine->last);
        if (!ok || !engine->callbackError.empty()) return false;
        if (kind(engine->last) == 'o' && !engine->objects.count(std::get<int64_t>(engine->last)))
            throw Error("Unknown host object result");
        *result = view(engine->last);
        return true;
    });
}

using Leaves = std::vector<std::pair<std::string, TessValue>>;

static void flatten(const TessField* fields, int32_t count, const std::string& prefix,
                    bool full, Leaves& leaves, size_t depth = 1) {
    if (!fields || count < 1 || count > 256 || depth > maxHostFields)
        throw Error("Invalid host record");
    for (int32_t i = 0; i < count; ++i) {
        if (!fields[i].name || !*fields[i].name || leaves.size() >= 256)
            throw Error("Invalid host record field");
        auto path = prefix + fields[i].name;
        const auto& value = fields[i].value;
        if (value.type == 'r') {
            if (!full || !value.record) throw Error("Nested records require Full mode");
            flatten(value.record->fields, value.record->count, path + ".", full, leaves, depth + 1);
        } else leaves.emplace_back(path, value);
    }
}

static int publish(TessScriptEngine* engine, const char* name, void* context, const TessMember* members,
                   const TessField* fields, int32_t count, int access, bool group) {
    return engine && engine->run([&] {
        if (!name || count < 1 || count > 256 || (!members && !fields) || (group && !identifier(name)))
            throw Error("Invalid host binding");
        std::map<std::string, TypedBinding> pending;
        Leaves leaves;
        if (fields) {
            if (!engine->allows(access)) throw Error("Host binding denied by isolation policy");
            if (!group && fields->value.type == 'r') throw Error("Use tess_script_bind_struct for records");
            flatten(fields, count, "", engine->full != nullptr, leaves);
            count = static_cast<int32_t>(leaves.size());
        }
        std::map<int64_t, void*> additions;
        if (engine->full && group && members && context) {
            int64_t key = -1 - static_cast<int64_t>(engine->objects.size());
            for (auto& entry : engine->objects)
                if (entry.second == context) { key = entry.first; break; }
            auto id = bindingName(name, "o", true, true);
            if (engine->typed.count(id) || engine->bindings.count(name) || engine->typed.count(name))
                throw Error("Duplicate host object");
            additions.emplace(key, context);
            pending.emplace(id, TypedBinding{"o", nullptr, nullptr, TESS_SENSITIVE, key,
                                            &engine->callbackError, &engine->objects});
        }
        for (int32_t i = 0; i < count; ++i) {
            auto member = members ? members[i].name : leaves[i].first.c_str();
            if (!member || (group && !*member)) throw Error("Invalid host member");
            auto permission = members ? members[i].access : access;
            if (!engine->allows(permission)) throw Error("Host binding denied by isolation policy");
            if (members && (!members[i].signature || !members[i].callback)) throw Error("Invalid callback");
            auto value = fields ? copyValue(leaves[i].second) : Value{};
            if (kind(value) == 'o') {
                auto key = std::get<int64_t>(value);
                if (!engine->full || key <= 0) throw Error("Object IDs require Full mode and positive IDs");
                additions.emplace(key, nullptr);
            }
            if (fields && kind(value) == 'v') throw Error("Invalid field value");
            std::string signature = fields ? std::string(1, kind(value)) : members[i].signature;
            auto path = group ? std::string(name) + "." + member : std::string(name);
            auto id = bindingName(path, signature, fields != nullptr, engine->full != nullptr);
            auto dot = path.find('.');
            if (dot == path.npos) {
                if (engine->bindings.count(path) || engine->typed.count(path) ||
                    engine->typed.count(memberName(path, "", false)))
                    throw Error("Duplicate host name");
            } else {
                bool setter = path.back() == '=';
                auto field = path.substr(dot+1, path.size()-dot-1-setter);
                auto other = memberName(path.substr(0, dot), field, !setter);
                const TypedBinding* match = pending.count(other) ? &pending.at(other) :
                    engine->typed.count(other) ? &engine->typed.at(other) : nullptr;
                if (match) {
                    const auto& getter = setter ? match->signature : signature;
                    const auto& writer = setter ? signature : match->signature;
                    if (fields || !match->fn || getter.size() != 1 || getter.front() != writer[1])
                        throw Error("Incompatible field bindings");
                }
            }
            if (engine->bindings.count(id) || engine->typed.count(id) ||
                !pending.emplace(id, TypedBinding{signature, members ? members[i].callback : nullptr,
                    context, permission, std::move(value), &engine->callbackError, &engine->objects}).second)
                throw Error("Duplicate host binding");
        }
        std::vector<TypedBinding*> installed;
        while (!pending.empty()) {
            auto it = engine->typed.insert(pending.extract(pending.begin())).position;
            auto& target = it->second;
            bool ok = engine->full ? engine->full->bindTyped(it->first, target.signature, &target,
                                        TypedBinding::dispatch, engine->error)
                                   : engine->request("T" + it->first + " " + target.signature);
            if (!ok) {
                engine->typed.erase(it);
                return false;
            }
            installed.push_back(&target);
        }
        engine->objects.merge(additions);
        for (auto* binding : installed) binding->active = true;
        return true;
    });
}

int tess_script_bind_typed(TessScriptEngine* engine, const char* name, const char* signature,
                           TessCallback fn, void* context, int access) {
    TessMember member{name, signature, fn, access};
    return publish(engine, name, context, &member, nullptr, 1, access, false);
}

int tess_script_bind_value(TessScriptEngine* engine, const char* name, TessValue value, int access) {
    TessField field{name, value};
    return publish(engine, name, nullptr, nullptr, &field, 1, access, false);
}

int tess_script_bind_struct(TessScriptEngine* engine, const char* name, const TessField* fields,
                            int32_t count, int access) {
    return publish(engine, name, nullptr, nullptr, fields, count, access, true);
}

int tess_script_bind_object(TessScriptEngine* engine, const char* name, void* object,
                            const TessMember* members, int32_t count) {
    return publish(engine, name, object, members, nullptr, count, 0, true);
}
