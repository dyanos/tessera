namespace csec_script {
struct Api {
    decltype(&tess_script_create) create = nullptr;
    decltype(&tess_script_create_with) createWith = nullptr;
    decltype(&tess_script_exec) exec = nullptr;
    decltype(&tess_script_bind_context) bind = nullptr;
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
        eval = reinterpret_cast<decltype(eval)>(symbol("tess_script_eval"));
        error = reinterpret_cast<decltype(error)>(symbol("tess_script_error"));
        close = reinterpret_cast<decltype(close)>(symbol("tess_script_close"));
        loaded = create && createWith && exec && bind && eval && error && close;
    }
};

struct Handle {
    const Api& api;
    TessScriptEngine* engine = nullptr;
    std::string failure;
    std::recursive_mutex mutex;

    Handle(const Api& api, const int* level) : api(api) {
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

int csec_script_exec(long long handle, const char* source) {
    auto item = csec_script::lookup(handle);
    if (!item || !item->engine) return 0;
    std::lock_guard<std::recursive_mutex> lock(item->mutex);
    return item->api.exec(item->engine, source);
}

int csec_script_bind(long long handle, const char* name, const void* closure, int access) {
    auto item = csec_script::lookup(handle);
    if (!item || !item->engine) return 0;
    std::lock_guard<std::recursive_mutex> lock(item->mutex);
    struct NamedFunction { TessContextUnary code; void* env; } fn{};
    if (closure) std::memcpy(&fn, closure, sizeof fn);
    return item->api.bind(item->engine, name, fn.env ? nullptr : fn.code, nullptr, access);
}

int csec_script_eval_int(long long handle, const char* expression) {
    auto item = csec_script::lookup(handle);
    if (!item || !item->engine) return 0;
    std::lock_guard<std::recursive_mutex> lock(item->mutex);
    int32_t value = 0;
    return item->api.eval(item->engine, expression, &value) ? value : 0;
}

char* csec_script_error(long long handle) {
    auto item = csec_script::lookup(handle);
    if (!item) return csecCopyText("Closed script engine");
    std::lock_guard<std::recursive_mutex> lock(item->mutex);
    return csecCopyText(item->engine ? item->api.error(item->engine) : item->failure);
}

void csec_script_close(long long handle) {
    std::shared_ptr<csec_script::Handle> retired;
    std::lock_guard<std::mutex> lock(csec_script::registryMutex);
    auto item = csec_script::handles.find(handle);
    if (item == csec_script::handles.end()) return;
    retired = std::move(item->second);
    csec_script::handles.erase(item);
}
