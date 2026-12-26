#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

using Word = std::uint32_t;
using Address = std::uint64_t;
constexpr Address base = 0x20000000;

extern "C" {
void csec_set_command_line_args(int, char**) {}
Word _constantRead(Address);
Word _dynamicRead(Address);
Word _pointerPair(Address);
Word _roundTrip(Address, Word);
Word _readOnce();
void _writeLoop(Address, int);
void _writeOnce(Address);
}

static void* mapPage() {
    void* hint = reinterpret_cast<void*>(base);
#ifdef _WIN32
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
    HANDLE file = CreateFileA("page.bin", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    HANDLE mapping = CreateFileMappingA(file, nullptr, PAGE_READWRITE, 0, 0, nullptr);
    void* p = MapViewOfFileEx(mapping, FILE_MAP_ALL_ACCESS, 0, 0, 4096, hint);
    CloseHandle(mapping);
    CloseHandle(file);
#else
    int file = open("page.bin", O_RDWR);
    void* p = mmap(hint, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
    close(file);
#endif
    return p == hint ? p : nullptr;
}

static volatile Word* page;

extern "C" Word nextWord() {
    page[1] = page[1] + 1;
    return 42;
}

extern "C" Address nextAddress() {
    page[2] = page[2] + 1;
    return base;
}

static volatile Word* checked(Address addr) {
    if (addr - base > 252 || addr % 4 != 0) __builtin_trap();
    return reinterpret_cast<volatile Word*>(addr);
}

[[gnu::noinline]] static Word constantRead(Address) {
    return *reinterpret_cast<volatile Word*>(base);
}

[[gnu::noinline]] static Word uncheckedRead(Address addr) {
    return *reinterpret_cast<volatile Word*>(addr);
}

[[gnu::noinline]] static Word dynamicRead(Address addr) {
    return *checked(addr);
}

[[gnu::noinline]] static Word pointerPair(Address addr) {
    auto* p = checked(addr);
    Word a = *p;
    return a + *p;
}

[[gnu::noinline]] static void measure(const char* name, Word (*read)(Address), int loads) {
    constexpr int samples = 1000000;
    volatile Address addr = base;
    Word sum = 0;
    auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < samples; ++i) sum += read(addr);
    auto elapsed = std::chrono::steady_clock::now() - start;
    if (sum != 42u * samples * loads) std::abort();
    double ns = std::chrono::duration<double, std::nano>(elapsed).count();
    std::printf("%s %.6f\n", name, ns / (samples * loads));
}

extern "C" int memoryProbe() {
    page = static_cast<volatile Word*>(mapPage());
    if (!page) return 91;
    const char* mode = std::getenv("TESS_MEMORY_TEST");
    if (std::strcmp(mode, "loop") == 0) _writeLoop(base + 248, 3);
    if (std::strcmp(mode, "below") == 0) _writeOnce(base - 4);
    if (std::strcmp(mode, "above") == 0) _writeOnce(base + 256);
    if (std::strcmp(mode, "align") == 0) _writeOnce(base + 1);
    if (std::strcmp(mode, "wide") == 0) _writeOnce(base + (1ull << 32));
    if (std::strcmp(mode, "valid") != 0 && std::strcmp(mode, "bench") != 0) return 92;
    _writeLoop(base - 4, 0);
    _writeLoop(base - 4, -1);
    _writeOnce(base);
    if (page[0] != 42 || page[1] != 1) return 93;
    if (_readOnce() != 42 || page[2] != 1) return 97;
    if (_roundTrip(base + 252, 123) != 123 || page[63] != 123) return 94;
    if (_dynamicRead(base + 252) != 123 || _pointerPair(base + 252) != 246) return 95;
    if (_constantRead(base) != 42) return 96;
    if (std::strcmp(mode, "bench") == 0) {
        for (int i = 0; i < 11; ++i) {
            measure("constant.tess", _constantRead, 1);
            measure("constant.cpp", constantRead, 1);
            measure("dynamic.tess", _dynamicRead, 1);
            measure("dynamic.cpp", dynamicRead, 1);
            measure("unchecked.cpp", uncheckedRead, 1);
            measure("pair.tess", _pointerPair, 2);
            measure("pair.cpp", pointerPair, 2);
        }
    }
    return 0;
}
