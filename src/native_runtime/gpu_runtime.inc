#include <atomic>
#include <cstdint>
#include <limits>

namespace csec_gpu {

#ifdef _WIN32
#define TESS_CL_CALL __stdcall
#else
#define TESS_CL_CALL
#endif

using Handle = void*;
using Flags = std::uint64_t;
using UInt = std::uint32_t;
using ContextCallback = void (TESS_CL_CALL *)(const char*, const void*, size_t, void*);
using BuildCallback = void (TESS_CL_CALL *)(Handle, void*);

constexpr Flags gpuDevice = 1 << 2;
constexpr Flags profilingEnabled = 1 << 1;
constexpr Flags readOnly = 1 << 2;
constexpr Flags writeOnly = 1 << 1;
constexpr UInt deviceName = 0x102b;
constexpr UInt deviceVendor = 0x102c;
constexpr UInt doubleFpConfig = 0x1032;
constexpr UInt buildLog = 0x1183;
constexpr UInt commandStart = 0x1282;
constexpr UInt commandEnd = 0x1283;

struct OpenCL {
#ifdef _WIN32
    HMODULE library = LoadLibraryExW(L"OpenCL.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    FARPROC symbol(const char* name) { return GetProcAddress(library, name); }
#else
#ifdef __APPLE__
    void* library = dlopen("/System/Library/Frameworks/OpenCL.framework/OpenCL", RTLD_NOW | RTLD_LOCAL);
#else
    void* library = dlopen("libOpenCL.so.1", RTLD_NOW | RTLD_LOCAL);
#endif
    void* symbol(const char* name) { return dlsym(library, name); }
#endif

    bool loaded = library != nullptr;
    template<typename F> F bind(const char* name) {
        auto result = loaded ? reinterpret_cast<F>(symbol(name)) : nullptr;
        if (!result) loaded = false;
        return result;
    }

#define TESS_CL_FN(ret, name, ...) ret (TESS_CL_CALL *name)(__VA_ARGS__) = bind<decltype(name)>("cl" #name)
    TESS_CL_FN(int, GetPlatformIDs, UInt, Handle*, UInt*);
    TESS_CL_FN(int, GetDeviceIDs, Handle, Flags, UInt, Handle*, UInt*);
    TESS_CL_FN(int, GetDeviceInfo, Handle, UInt, size_t, void*, size_t*);
    TESS_CL_FN(Handle, CreateContext, const intptr_t*, UInt, const Handle*, ContextCallback, void*, int*);
    TESS_CL_FN(Handle, CreateCommandQueue, Handle, Handle, Flags, int*);
    TESS_CL_FN(Handle, CreateProgramWithSource, Handle, UInt, const char**, const size_t*, int*);
    TESS_CL_FN(int, BuildProgram, Handle, UInt, const Handle*, const char*, BuildCallback, void*);
    TESS_CL_FN(int, GetProgramBuildInfo, Handle, Handle, UInt, size_t, void*, size_t*);
    TESS_CL_FN(Handle, CreateKernel, Handle, const char*, int*);
    TESS_CL_FN(Handle, CreateBuffer, Handle, Flags, size_t, void*, int*);
    TESS_CL_FN(int, SetKernelArg, Handle, UInt, size_t, const void*);
    TESS_CL_FN(int, EnqueueWriteBuffer, Handle, Handle, UInt, size_t, size_t, const void*, UInt, const Handle*, Handle*);
    TESS_CL_FN(int, EnqueueReadBuffer, Handle, Handle, UInt, size_t, size_t, void*, UInt, const Handle*, Handle*);
    TESS_CL_FN(int, EnqueueNDRangeKernel, Handle, Handle, UInt, const size_t*, const size_t*, const size_t*, UInt, const Handle*, Handle*);
    TESS_CL_FN(int, GetEventProfilingInfo, Handle, UInt, size_t, void*, size_t*);
    TESS_CL_FN(int, Finish, Handle);
    TESS_CL_FN(int, ReleaseEvent, Handle);
    TESS_CL_FN(int, ReleaseMemObject, Handle);
    TESS_CL_FN(int, ReleaseKernel, Handle);
    TESS_CL_FN(int, ReleaseProgram, Handle);
    TESS_CL_FN(int, ReleaseCommandQueue, Handle);
    TESS_CL_FN(int, ReleaseContext, Handle);
#undef TESS_CL_FN
#undef TESS_CL_CALL

    ~OpenCL() {
#ifdef _WIN32
        if (library) FreeLibrary(library);
#else
        if (library) dlclose(library);
#endif
    }
};

int setting(const char* name, int fallback, std::initializer_list<int> valid) {
    const char* text = std::getenv(name);
    if (text) {
        for (int value : valid) if (text == std::to_string(value)) return value;
    }
    return fallback;
}

struct Buffer {
    Handle memory = nullptr;
    size_t capacity = 0;
};

struct Runtime {
    OpenCL cl;
    Handle device = nullptr;
    Handle context = nullptr;
    Handle queue = nullptr;
    std::mutex lock;
    std::unordered_map<std::string, Handle> kernels;
    std::vector<Buffer> buffers;
    std::atomic<long long> launches{0};
    std::atomic<long long> lastNs{0};
    const bool profile = setting("TESS_GPU_PROFILE", 0, {0, 1}) != 0;
    const bool trace = setting("TESS_GPU_TRACE", 0, {0, 1}) != 0;
    const size_t local = setting("TESS_GPU_LOCAL", 0, {0, 32, 64, 128, 256});
    const size_t unroll = setting("TESS_GPU_UNROLL", 1, {1, 2, 4, 8});

    Runtime() {
        UInt count = 0;
        if (!cl.loaded || cl.GetPlatformIDs(0, nullptr, &count) || !count) return;
        std::vector<Handle> platforms(count);
        if (cl.GetPlatformIDs(count, platforms.data(), nullptr)) return;
        const char* vendor = std::getenv("TESS_GPU_VENDOR");
        for (auto platform : platforms) {
            if (cl.GetDeviceIDs(platform, gpuDevice, 0, nullptr, &count) || !count) continue;
            std::vector<Handle> devices(count);
            if (cl.GetDeviceIDs(platform, gpuDevice, count, devices.data(), nullptr)) continue;
            for (auto candidate : devices) {
                Flags fp64 = 0;
                if (cl.GetDeviceInfo(candidate, doubleFpConfig, sizeof(fp64), &fp64, nullptr) || !fp64) continue;
                if (vendor && *vendor) {
                    char name[256] = {};
                    if (cl.GetDeviceInfo(candidate, deviceVendor, sizeof(name), name, nullptr)) continue;
                    const char* filter = std::strcmp(vendor, "amd") == 0 ? "Advanced Micro Devices" :
                        std::strcmp(vendor, "nvidia") == 0 ? "NVIDIA" : vendor;
                    if (!std::strstr(name, filter)) continue;
                }
                context = cl.CreateContext(nullptr, 1, &candidate, nullptr, nullptr, nullptr);
                if (!context) continue;
                queue = cl.CreateCommandQueue(context, candidate, profile ? profilingEnabled : 0, nullptr);
                if (queue) {
                    device = candidate;
                    if (trace) {
                        char name[256] = {};
                        cl.GetDeviceInfo(candidate, deviceName, sizeof(name), name, nullptr);
                        std::fprintf(stderr, "Tessera GPU: OpenCL device=%s local=%zu unroll=%zu\n", name, local, unroll);
                    }
                    return;
                }
                cl.ReleaseContext(context);
                context = nullptr;
            }
        }
    }

    ~Runtime() {
        for (auto& buffer : buffers) if (buffer.memory) cl.ReleaseMemObject(buffer.memory);
        for (auto& entry : kernels) cl.ReleaseKernel(entry.second);
        if (queue) cl.ReleaseCommandQueue(queue);
        if (context) cl.ReleaseContext(context);
    }

    Handle compile(const char* expr, int n) {
        std::string key = std::to_string(n) + ":" + expr;
        auto found = kernels.find(key);
        if (found != kernels.end()) return found->second;
        std::string code =
            "#pragma OPENCL EXTENSION cl_khr_fp64 : enable\n"
            "#pragma OPENCL FP_CONTRACT OFF\n"
            "__kernel void tess(";
        for (int j = 0; j < n; ++j)
            code += "__global const double* restrict x" + std::to_string(j) + ",";
        code += "__global double* restrict y,ulong count){\n"
                "size_t i=get_global_id(0);\n"
                "#pragma unroll\n"
                "for(int j=0;j<" + std::to_string(unroll) +
                ";++j,i+=get_global_size(0)){if(i<count)y[i]=" + expr + ";}}";
        return compileSource(key, code);
    }

    Handle compileSource(const std::string& key, const std::string& code) {
        auto found = kernels.find(key);
        if (found != kernels.end()) return found->second;
        const char* source = code.c_str();
        auto program = cl.CreateProgramWithSource(context, 1, &source, nullptr, nullptr);
        if (!program) return nullptr;
        Handle kernel = nullptr;
        if (cl.BuildProgram(program, 1, &device, nullptr, nullptr, nullptr) == 0) {
            kernel = cl.CreateKernel(program, "tess", nullptr);
        } else if (trace) {
            size_t length = 0;
            if (!cl.GetProgramBuildInfo(program, device, buildLog, 0, nullptr, &length) && length) {
                std::vector<char> log(length);
                if (!cl.GetProgramBuildInfo(program, device, buildLog, length, log.data(), nullptr))
                    std::fprintf(stderr, "Tessera GPU: %s\n", log.data());
            }
        }
        cl.ReleaseProgram(program);
        if (!kernel) return nullptr;
        if (kernels.size() >= 64) {
            cl.ReleaseKernel(kernels.begin()->second);
            kernels.erase(kernels.begin());
        }
        kernels.emplace(key, kernel);
        return kernel;
    }

    Handle buffer(int j, size_t bytes) {
        if (j < 0 || !bytes) return nullptr;
        if (buffers.size() <= static_cast<size_t>(j)) buffers.resize(static_cast<size_t>(j) + 1);
        auto& b = buffers[j];
        if (b.capacity < bytes) {
            if (b.memory) cl.ReleaseMemObject(b.memory);
            b = {};
            b.memory = cl.CreateBuffer(context, j == 0 ? writeOnly : readOnly, bytes, nullptr, nullptr);
            if (b.memory) b.capacity = bytes;
        }
        return b.memory;
    }

    bool run(const char* expr, long long count, int n, double** inputs, double* out) {
        std::lock_guard<std::mutex> guard(lock);
        lastNs = 0;
        auto kernel = compile(expr, n);
        if (!kernel) return false;
        const auto bytes = static_cast<size_t>(count) * sizeof(double);
        for (int j = 0; j <= n; ++j) {
            auto memory = buffer(j, bytes);
            if (!memory || cl.SetKernelArg(kernel, j == 0 ? n : j - 1, sizeof(Handle), &memory)) return false;
        }
        const Flags elements = static_cast<Flags>(count);
        if (cl.SetKernelArg(kernel, n + 1, sizeof(elements), &elements)) return false;
        size_t global = (static_cast<size_t>(count) + unroll - 1) / unroll;
        if (local) global = (global + local - 1) / local * local;
        size_t sizes[65];
        for (int j = 0; j <= n; ++j) sizes[j] = bytes;
        return launch(kernel, 1, &global, local ? &local : nullptr, n, inputs, sizes, out);
    }

    bool launch(Handle kernel, UInt dims, const size_t* global, const size_t* workgroup,
                int n, double** inputs, const size_t* sizes, double* out) {
        lastNs = 0;
        Handle event = nullptr;
        int error = 0;
        for (int j = 0; j < n && !error; ++j)
            error = cl.EnqueueWriteBuffer(queue, buffers[j + 1].memory, 0, 0, sizes[j + 1], inputs[j], 0, nullptr, nullptr);
        if (!error)
            error = cl.EnqueueNDRangeKernel(queue, kernel, dims, nullptr, global, workgroup, 0, nullptr, profile ? &event : nullptr);
        if (!error)
            error = cl.EnqueueReadBuffer(queue, buffers[0].memory, 1, 0, sizes[0], out, 0, nullptr, nullptr);
        if (error) cl.Finish(queue);
        if (event) {
            Flags start = 0, end = 0;
            if (!error && !cl.GetEventProfilingInfo(event, commandStart, sizeof(start), &start, nullptr) &&
                !cl.GetEventProfilingInfo(event, commandEnd, sizeof(end), &end, nullptr) && end >= start)
                lastNs = static_cast<long long>(end - start);
            cl.ReleaseEvent(event);
        }
        if (!error) ++launches;
        if (trace)
            std::fprintf(stderr, "Tessera GPU: dims=%u count=%zu inputs=%d status=%d kernel_ns=%lld\n",
                         dims, sizes[0] / sizeof(double), n, error, lastNs.load());
        return !error;
    }
};

Runtime& runtime() {
    static Runtime instance;
    return instance;
}

}

extern "C" CSEC_NATIVE_API int csec_gpu_available() {
    try { return csec_gpu::runtime().queue != nullptr; } catch (...) { return 0; }
}

extern "C" CSEC_NATIVE_API long long csec_gpu_launches() {
    return csec_gpu_available() ? csec_gpu::runtime().launches.load() : 0;
}

extern "C" CSEC_NATIVE_API long long csec_gpu_last_ns() {
    return csec_gpu_available() ? csec_gpu::runtime().lastNs.load() : 0;
}

extern "C" CSEC_NATIVE_API int csec_gpu_eval(const char* expr, long long count, int n, double** inputs, double* out) {
    if (!expr || !*expr || n < 0 || n > 64 || count < 0 ||
        static_cast<unsigned long long>(count) > (std::numeric_limits<size_t>::max)() / sizeof(double)) return 0;
    if (!count) return 1;
    if (!out || (n && !inputs)) return 0;
    for (int j = 0; j < n; ++j) if (!inputs[j]) return 0;
    try {
        auto& gpu = csec_gpu::runtime();
        return gpu.queue && gpu.run(expr, count, n, inputs, out);
    } catch (...) {
        return 0;
    }
}
