namespace csec_script {
struct Api {
    decltype(&tess_script_create) create = nullptr;
    decltype(&tess_script_create_with) createWith = nullptr;
    decltype(&tess_script_exec) exec = nullptr;
    decltype(&tess_script_bind_context) bind = nullptr;
    decltype(&tess_script_bind_typed) bindTyped = nullptr;
    decltype(&tess_script_bind_value) bindValue = nullptr;
    decltype(&tess_script_eval_value) evalValue = nullptr;
    decltype(&tess_script_eval) eval = nullptr;
    decltype(&tess_script_error) error = nullptr;
    decltype(&tess_script_close) close = nullptr;
    bool loaded = false;

    Api() {
        auto base = csecRuntimeModuleDirectory();
        if (base.empty()) return;
#ifdef _WIN32
        auto module = LoadLibraryW((base / L"Tessera.Engine.dll").c_str());
        auto symbol = [module](const char* name) { return GetProcAddress(module, name); };
#else
#ifdef __APPLE__
        auto path = base / "Tessera.Engine.dylib";
#else
        auto path = base / "Tessera.Engine.so";
#endif
        auto module = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        auto symbol = [module](const char* name) { return dlsym(module, name); };
#endif
        if (!module) return;
        create = reinterpret_cast<decltype(create)>(symbol("tess_script_create"));
        createWith = reinterpret_cast<decltype(createWith)>(symbol("tess_script_create_with"));
        exec = reinterpret_cast<decltype(exec)>(symbol("tess_script_exec"));
        bind = reinterpret_cast<decltype(bind)>(symbol("tess_script_bind_context"));
        bindTyped = reinterpret_cast<decltype(bindTyped)>(symbol("tess_script_bind_typed"));
        bindValue = reinterpret_cast<decltype(bindValue)>(symbol("tess_script_bind_value"));
        evalValue = reinterpret_cast<decltype(evalValue)>(symbol("tess_script_eval_value"));
        eval = reinterpret_cast<decltype(eval)>(symbol("tess_script_eval"));
        error = reinterpret_cast<decltype(error)>(symbol("tess_script_error"));
        close = reinterpret_cast<decltype(close)>(symbol("tess_script_close"));
        loaded = create && createWith && exec && bind && eval && error && close;
    }
};

struct BoundFunction {
    void* code = nullptr;
    void* env = nullptr;
    const void* owner = nullptr;

    ~BoundFunction() {
        if (owner) csec_rc_release(owner);
    }
};

struct Handle {
    std::vector<std::unique_ptr<BoundFunction>> callbacks;
    const Api& api;
    const bool full;
    TessScriptEngine* engine = nullptr;
    std::string failure;
    std::recursive_mutex mutex;

    Handle(const Api& api, const int* level) : api(api), full(level && *level == TESS_FULL) {
        if (!api.loaded) {
            failure = "Cannot load Tessera.Engine beside System.Native";
            return;
        }
        engine = level ? api.createWith(*level) : api.create();
        if (!engine) failure = api.error(nullptr);
    }

    ~Handle() {
        if (engine) api.close(engine);
    }
};

static std::mutex registryMutex;
static std::unordered_map<long long, std::shared_ptr<Handle>> handles;
static long long nextId = 1;

static long long open(const int* level) {
    static const Api api;
    auto instance = std::make_shared<Handle>(api, level);
    std::lock_guard<std::mutex> lock(registryMutex);
    const auto id = nextId++;
    handles.emplace(id, std::move(instance));
    return id;
}

static std::shared_ptr<Handle> lookup(long long id) {
    std::lock_guard<std::mutex> lock(registryMutex);
    auto item = handles.find(id);
    return item == handles.end() ? nullptr : item->second;
}

static int bindTyped(long long id, const char* name, const void* closure, int access,
                     const char* signature, TessCallback callback) {
    auto item = lookup(id);
    if (!item || !item->engine) return 0;
    std::lock_guard<std::recursive_mutex> lock(item->mutex);
    if (!item->full && std::strchr(signature, 'o')) {
        item->failure = "Object callbacks require Full mode";
        return 0;
    }
    if (!item->api.bindTyped) {
        item->failure = "Engine does not support typed callbacks";
        return 0;
    }
    struct Function { void* code; void* env; } fn{};
    if (closure) std::memcpy(&fn, closure, sizeof fn);
    if (!fn.code || (fn.env && !csecRcTracked(closure))) {
        item->failure = "Expected a named function or an owned closure";
        return 0;
    }
    item->failure.clear();
    auto target = std::make_unique<BoundFunction>();
    target->code = fn.code;
    target->env = fn.env;
    if (fn.env) {
        csec_rc_retain(closure);
        target->owner = closure;
    }
    item->callbacks.push_back(std::move(target));
    if (item->api.bindTyped(item->engine, name, signature, callback, item->callbacks.back().get(), access))
        return 1;
    item->callbacks.pop_back();
    return 0;
}

static int bindValue(long long id, const char* name, TessValue value, int access) {
    auto item = lookup(id);
    if (!item || !item->engine) return 0;
    std::lock_guard<std::recursive_mutex> lock(item->mutex);
    if (value.type == 'o' && (!item->full || value.o <= 0)) {
        item->failure = "Object bindings require Full mode and a positive ID";
        return 0;
    }
    if (!item->api.bindValue) {
        item->failure = "Engine does not support value bindings";
        return 0;
    }
    item->failure.clear();
    return item->api.bindValue(item->engine, name, value, access);
}

static const char* copyCallbackResult(const char* result) {
    static thread_local std::string text;
    text = result;
    return text.c_str();
}

template<class T, class Read>
static T evaluate(long long id, const char* expression, char expected, Read read) {
    auto item = lookup(id);
    if (!item || !item->engine) return T{};
    std::lock_guard<std::recursive_mutex> lock(item->mutex);
    if (!item->full && expected == 'o') {
        item->failure = "Object evaluation requires Full mode";
        return T{};
    }
    if (!item->api.evalValue) {
        item->failure = "Engine does not support typed evaluation";
        return T{};
    }
    item->failure.clear();
    TessValue result{};
    if (!item->api.evalValue(item->engine, expression, &result)) return T{};
    if (result.type != expected) {
        item->failure = "Unexpected script result type";
        return T{};
    }
    return read(result);
}
}

long long csec_script_create() {
    return csec_script::open(nullptr);
}

long long csec_script_create_with(int level) {
    return csec_script::open(&level);
}

int csec_script_ready(long long handle) {
    auto item = csec_script::lookup(handle);
    return item && item->engine ? 1 : 0;
}

int csec_script_is_full(long long handle) {
    auto item = csec_script::lookup(handle);
    return item && item->engine && item->full ? 1 : 0;
}

int csec_script_bind_object_value(long long handle, const char* name, long long id, int access) {
    TessValue input{};
    input.type = 'o';
    input.o = id;
    return csec_script::bindValue(handle, name, input, access);
}

int csec_script_bind_object(long long handle, const char* name, const void* closure, int access) {
    return csec_script::bindTyped(handle, name, closure, access, "oo",
        [](void* context, const TessValue* args, int32_t, TessValue* out) {
            auto& target = *static_cast<csec_script::BoundFunction*>(context);
            auto fn = reinterpret_cast<long long (*)(void*, long long)>(target.code);
            out->type = 'o';
            out->o = fn(target.env, args[0].o);
            return 1;
        });
}

int csec_script_bind_object_int(long long handle, const char* name, const void* closure, int access) {
    return csec_script::bindTyped(handle, name, closure, access, "io",
        [](void* context, const TessValue* args, int32_t, TessValue* out) {
            auto& target = *static_cast<csec_script::BoundFunction*>(context);
            auto fn = reinterpret_cast<int (*)(void*, long long)>(target.code);
            out->type = 'i';
            out->i = fn(target.env, args[0].o);
            return 1;
        });
}

long long csec_script_eval_object(long long handle, const char* expression) {
    return csec_script::evaluate<long long>(handle, expression, 'o', [](TessValue v) { return v.o; });
}

int csec_script_exec(long long handle, const char* source) {
    auto item = csec_script::lookup(handle);
    if (!item || !item->engine) return 0;
    std::lock_guard<std::recursive_mutex> lock(item->mutex);
    item->failure.clear();
    return item->api.exec(item->engine, source);
}

int csec_script_bind(long long handle, const char* name, const void* closure, int access) {
    auto item = csec_script::lookup(handle);
    if (!item || !item->engine) return 0;
    std::lock_guard<std::recursive_mutex> lock(item->mutex);
    item->failure.clear();
    struct NamedFunction { TessContextUnary code; void* env; } fn{};
    if (closure) std::memcpy(&fn, closure, sizeof fn);
    return item->api.bind(item->engine, name, fn.env ? nullptr : fn.code, nullptr, access);
}

int csec_script_bind_int2(long long handle, const char* name, const void* closure, int access) {
    return csec_script::bindTyped(handle, name, closure, access, "iii",
        [](void* context, const TessValue* args, int32_t, TessValue* out) {
            auto& target = *static_cast<csec_script::BoundFunction*>(context);
            auto fn = reinterpret_cast<int (*)(void*, int, int)>(target.code);
            out->type = 'i';
            out->i = fn(target.env, args[0].i, args[1].i);
            return 1;
        });
}

int csec_script_bind_float2(long long handle, const char* name, const void* closure, int access) {
    return csec_script::bindTyped(handle, name, closure, access, "fff",
        [](void* context, const TessValue* args, int32_t, TessValue* out) {
            auto& target = *static_cast<csec_script::BoundFunction*>(context);
            auto fn = reinterpret_cast<float (*)(void*, float, float)>(target.code);
            out->type = 'f';
            out->f = fn(target.env, args[0].f, args[1].f);
            return 1;
        });
}

int csec_script_bind_double2(long long handle, const char* name, const void* closure, int access) {
    return csec_script::bindTyped(handle, name, closure, access, "ddd",
        [](void* context, const TessValue* args, int32_t, TessValue* out) {
            auto& target = *static_cast<csec_script::BoundFunction*>(context);
            auto fn = reinterpret_cast<double (*)(void*, double, double)>(target.code);
            out->type = 'd';
            out->d = fn(target.env, args[0].d, args[1].d);
            return 1;
        });
}

int csec_script_bind_string(long long handle, const char* name, const void* closure, int access) {
    return csec_script::bindTyped(handle, name, closure, access, "ss",
        [](void* context, const TessValue* args, int32_t, TessValue* out) {
            auto& target = *static_cast<csec_script::BoundFunction*>(context);
            auto fn = reinterpret_cast<const char* (*)(void*, const char*)>(target.code);
            out->type = 's';
            using StringOwner = std::unique_ptr<const char, decltype(&csec_rc_release)>;
            StringOwner input(csecCopyText(args[0].s), csec_rc_release);
            if (!input) return 0;
            csec_rc_adopt(input.get());
            StringOwner result(fn(target.env, input.get()), csec_rc_release);
            if (!result) return 0;
            out->s = csec_script::copyCallbackResult(result.get());
            return 1;
        });
}

int csec_script_bind_boolean(long long handle, const char* name, const void* closure, int access) {
    return csec_script::bindTyped(handle, name, closure, access, "bb",
        [](void* context, const TessValue* args, int32_t, TessValue* out) {
            auto& target = *static_cast<csec_script::BoundFunction*>(context);
            auto fn = reinterpret_cast<bool (*)(void*, bool)>(target.code);
            out->type = 'b';
            out->b = fn(target.env, args[0].b != 0);
            return 1;
        });
}

int csec_script_bind_int_getter(long long handle, const char* name, const void* closure, int access) {
    return csec_script::bindTyped(handle, name, closure, access, "i",
        [](void* context, const TessValue*, int32_t, TessValue* out) {
            auto& target = *static_cast<csec_script::BoundFunction*>(context);
            auto fn = reinterpret_cast<int (*)(void*)>(target.code);
            out->type = 'i';
            out->i = fn(target.env);
            return 1;
        });
}

int csec_script_bind_int_action(long long handle, const char* name, const void* closure, int access) {
    return csec_script::bindTyped(handle, name, closure, access, "vi",
        [](void* context, const TessValue* args, int32_t, TessValue* out) {
            auto& target = *static_cast<csec_script::BoundFunction*>(context);
            auto fn = reinterpret_cast<void (*)(void*, int)>(target.code);
            out->type = 'v';
            fn(target.env, args[0].i);
            return 1;
        });
}

int csec_script_bind_int_value(long long handle, const char* name, int value, int access) {
    TessValue input{};
    input.type = 'i';
    input.i = value;
    return csec_script::bindValue(handle, name, input, access);
}

int csec_script_bind_float_value(long long handle, const char* name, float value, int access) {
    TessValue input{};
    input.type = 'f';
    input.f = value;
    return csec_script::bindValue(handle, name, input, access);
}

int csec_script_bind_double_value(long long handle, const char* name, double value, int access) {
    TessValue input{};
    input.type = 'd';
    input.d = value;
    return csec_script::bindValue(handle, name, input, access);
}

int csec_script_bind_string_value(long long handle, const char* name, const char* value, int access) {
    TessValue input{};
    input.type = 's';
    input.s = value;
    return csec_script::bindValue(handle, name, input, access);
}

int csec_script_bind_boolean_value(long long handle, const char* name, int value, int access) {
    TessValue input{};
    input.type = 'b';
    input.b = value;
    return csec_script::bindValue(handle, name, input, access);
}

float csec_script_eval_float(long long handle, const char* expression) {
    return csec_script::evaluate<float>(handle, expression, 'f', [](TessValue v) { return v.f; });
}

double csec_script_eval_double(long long handle, const char* expression) {
    return csec_script::evaluate<double>(handle, expression, 'd', [](TessValue v) { return v.d; });
}

char* csec_script_eval_string(long long handle, const char* expression) {
    auto text = csec_script::evaluate<char*>(handle, expression, 's', [](TessValue v) { return csecCopyText(v.s); });
    return text ? text : csecCopyText("");
}

int csec_script_eval_boolean(long long handle, const char* expression) {
    return csec_script::evaluate<int>(handle, expression, 'b', [](TessValue v) { return v.b; });
}

int csec_script_eval_int(long long handle, const char* expression) {
    auto item = csec_script::lookup(handle);
    if (!item || !item->engine) return 0;
    std::lock_guard<std::recursive_mutex> lock(item->mutex);
    item->failure.clear();
    int32_t value = 0;
    return item->api.eval(item->engine, expression, &value) ? value : 0;
}

char* csec_script_error(long long handle) {
    auto item = csec_script::lookup(handle);
    if (!item) return csecCopyText("Closed script engine");
    std::lock_guard<std::recursive_mutex> lock(item->mutex);
    return csecCopyText(item->engine && item->failure.empty() ? item->api.error(item->engine) : item->failure);
}

void csec_script_close(long long handle) {
    std::shared_ptr<csec_script::Handle> retired;
    std::lock_guard<std::mutex> lock(csec_script::registryMutex);
    auto item = csec_script::handles.find(handle);
    if (item == csec_script::handles.end()) return;
    retired = std::move(item->second);
    csec_script::handles.erase(item);
}
