#include "script_engine.h"
#include "script_full.h"
#include "script_transport.h"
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

    bool request(std::string message, int32_t* out = nullptr) {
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
                if (!out && reply == "O") return true;
                if (out && reply.rfind("V", 0) == 0) {
                    *out = number(reply.substr(1));
                    return true;
                }
                auto space = reply.find(' ');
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
        bool ok = false;
        try { ok = fn(); }
        catch (const std::exception& e) { error = e.what(); }
        catch (...) { error = "Script operation failed"; }
        busy = false;
        return ok ? 1 : 0;
    }
};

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
        if ((!fn && !contextual) || id.empty() || id.size() > 128 || (id[0] >= '0' && id[0] <= '9') ||
            id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != std::string::npos ||
            engine->bindings.count(id)) throw std::runtime_error("Invalid or duplicate function");
        if (engine->full) return engine->full->bind(id, fn, engine->error, contextual, context);
        if (!engine->request("B" + id)) return false;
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
