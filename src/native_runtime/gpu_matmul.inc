namespace csec_gpu {

constexpr const char* matrixSource = R"cl(
#pragma OPENCL EXTENSION cl_khr_fp64 : enable
#pragma OPENCL FP_CONTRACT OFF
__attribute__((reqd_work_group_size(16,16,1)))
__kernel void tess(__global const double* restrict a,
                   __global const double* restrict b,
                   __global double* restrict c, ulong m, ulong k, ulong n) {
    const uint x = get_local_id(0), y = get_local_id(1);
    const size_t row = get_group_id(1) * 16 * R + y;
    const size_t col = get_group_id(0) * 16 * R + x;
    __local double left[16 * R][17];
    __local double right[16][16 * R + 1];
    double acc[R][R] = {0};
    for (size_t base = 0; base < k; base += 16) {
        #pragma unroll
        for (uint r = 0; r < R; ++r) {
            size_t i = row + 16 * r, j = col + 16 * r;
            left[y + 16 * r][x] = i < m && base + x < k ? a[i * k + base + x] : 0.0;
            right[y][x + 16 * r] = j < n && base + y < k ? b[(base + y) * n + j] : 0.0;
        }
        barrier(CLK_LOCAL_MEM_FENCE);
        #pragma unroll
        for (uint p = 0; p < 16; ++p) {
            #pragma unroll
            for (uint u = 0; u < R; ++u) {
                #pragma unroll
                for (uint v = 0; v < R; ++v)
                    acc[u][v] += left[y + 16 * u][p] * right[p][x + 16 * v];
            }
        }
        barrier(CLK_LOCAL_MEM_FENCE);
    }
    #pragma unroll
    for (uint u = 0; u < R; ++u) {
        #pragma unroll
        for (uint v = 0; v < R; ++v) {
            size_t i = row + 16 * u, j = col + 16 * v;
            if (i < m && j < n) c[i * n + j] = acc[u][v];
        }
    }
}
)cl";

bool matrix(Runtime& gpu, Flags m, Flags k, Flags n, double* a, double* b, double* out) {
    if (!gpu.queue) return false;
    std::lock_guard<std::mutex> guard(gpu.lock);
    static const size_t tile = setting("TESS_GPU_TILE", 32, {16, 32, 64});
    static const std::string source = "#define R " + std::to_string(tile / 16) + "\n" + matrixSource;
    auto kernel = gpu.compileSource("matmul", source);
    if (!kernel) return false;
    const size_t sizes[] = {size_t(m * n * 8), size_t(m * k * 8), size_t(k * n * 8)};
    const Flags shape[] = {m, k, n};
    for (int j = 0; j < 3; ++j) {
        auto memory = gpu.buffer(j, sizes[j]);
        if (!memory || gpu.cl.SetKernelArg(kernel, (j + 2) % 3, sizeof(memory), &memory) ||
            gpu.cl.SetKernelArg(kernel, j + 3, sizeof(Flags), &shape[j])) return false;
    }
    const size_t global[] = {size_t((n + tile - 1) / tile * 16), size_t((m + tile - 1) / tile * 16)};
    const size_t local[] = {16, 16};
    double* inputs[] = {a, b};
    return gpu.launch(kernel, 2, global, local, 2, inputs, sizes, out);
}

}

extern "C" CSEC_NATIVE_API int csec_gpu_matmul(long long rows, long long shared, long long cols,
                                              double* a, double* b, double* out) {
    const int policy = csec_gpu_policy(-1, 0);
    if (!policy) return 0;
    if (rows < 0 || cols < 0 || shared < 0) return -1;
    if (!rows || !cols) return 1;
    const auto limit = (std::numeric_limits<size_t>::max)() / sizeof(double);
    if (!out || limit / rows < static_cast<size_t>(cols)) return -1;
    if (!shared) {
        std::memset(out, 0, size_t(rows) * cols * sizeof(double));
        return 1;
    }
    if (!a || !b || limit / shared < static_cast<size_t>((std::max)(rows, cols))) return -1;
    if (policy == 1 && (rows < 32 || cols < 32 || shared < 16 ||
                        double(rows) * shared * cols < 16777216.0)) return 0;
    try {
        if (csec_gpu::matrix(csec_gpu::runtime(), rows, shared, cols, a, b, out)) return 1;
    } catch (...) {
    }
    return policy == 2 ? -1 : 0;
}
