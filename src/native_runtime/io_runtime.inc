// Chunked binary file input (std.io).
//
// Files are opened in binary mode and read in caller-sized chunks returned as NUL-terminated byte
// strings. The number of bytes actually read is reported separately (csec_io_last_count), so data
// containing NUL bytes is handled exactly; index the chunk with `chunk[i]` for 0 <= i < count. Each
// chunk is a fresh allocation: release it with csec_string_release once it is no longer needed.

#include <cstdio>
#include <cstdint>
#include <limits>
#include <type_traits>
#include <memory>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace csec_io {

struct InputFile {
    FILE* file = nullptr;
    long long lastCount = 0;
    bool readable = true;

    bool nextLine(std::string& line) {
        line.clear();
        int ch;
        while ((ch = std::fgetc(file)) != EOF) {
            ++lastCount;
            if (ch == '\n') {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                return true;
            }
            line.push_back(static_cast<char>(ch));
        }
        return !line.empty();
    }

    ~InputFile() {
        if (file) std::fclose(file);
    }
};

csec_threads::HandleTable<InputFile>& inputFiles() {
    static csec_threads::HandleTable<InputFile> table;
    return table;
}

// A read-only memory mapping of a whole file. Indexing the view (`view[i]`, 0 <= i < size) reads the
// file through the OS page cache with no copy, so several threads can scan one mapping in parallel.
struct MappedFile {
    const char* data = nullptr;
    long long size = 0;
    bool copied = false;
#ifdef _WIN32
    HANDLE file = INVALID_HANDLE_VALUE;
    HANDLE mapping = nullptr;
#endif
    void unmap() {
#ifdef _WIN32
        if (data && size > 0) UnmapViewOfFile(data);
#else
        if (data && size > 0) munmap(const_cast<char*>(data), static_cast<size_t>(size));
#endif
        data = nullptr;
    }
    ~MappedFile() {
        if (copied) csecFree(const_cast<char*>(data));
        else unmap();
#ifdef _WIN32
        if (mapping) CloseHandle(mapping);
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
#endif
    }
    bool terminate() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        const long long page = static_cast<long long>(info.dwPageSize);
#else
        const long long page = static_cast<long long>(sysconf(_SC_PAGESIZE));
#endif
        if (size == 0 || page <= 0 || size % page != 0) return true;
        char* copy = static_cast<char*>(csecAlloc(static_cast<size_t>(size) + 1));
        if (!copy) return false;
        std::memcpy(copy, data, static_cast<size_t>(size));
        copy[size] = 0;
        unmap();
        data = copy;
        copied = true;
        return true;
    }
};

csec_threads::HandleTable<MappedFile>& mappedFiles() {
    static csec_threads::HandleTable<MappedFile> table;
    return table;
}

std::shared_ptr<InputFile> openFile(const char* path, const char* flags) {
    if (!path || !*path) return {};
    auto input = std::make_shared<InputFile>();
#ifdef _WIN32
    try {
        auto wide = std::filesystem::u8path(path).wstring();
        if (_wfopen_s(&input->file, wide.c_str(), std::wstring(flags, flags + 2).c_str()) != 0) return {};
    } catch (const std::exception&) {
        return {};
    }
#else
    input->file = std::fopen(path, flags);
#endif
    if (!input->file) return {};
    input->readable = flags[0] == 'r';
    return input;
}

bool validText(const char* data, size_t length) {
    const auto* bytes = reinterpret_cast<const unsigned char*>(data);
    for (size_t i = 0; i < length;) {
        const unsigned lead = bytes[i++];
        if (lead == 0) return false;
        if (lead < 0x80) continue;
        if (lead < 0xc2 || lead > 0xf4) return false;
        const unsigned n = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
        if (length - i < n) return false;
        if ((lead == 0xe0 && bytes[i] < 0xa0) || (lead == 0xed && bytes[i] > 0x9f) ||
            (lead == 0xf0 && bytes[i] < 0x90) || (lead == 0xf4 && bytes[i] > 0x8f)) return false;
        for (unsigned j = 0; j < n; ++j) {
            if ((bytes[i++] & 0xc0) != 0x80) return false;
        }
    }
    return true;
}

struct BinaryStream {
    static_assert(sizeof(int) == 4 && sizeof(long long) == 8);
    static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
    static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);
    std::shared_ptr<InputFile> input;
    bool raw = false;
    std::mutex mutex;
    bool good = true;
    size_t remaining = 64 * 1024 * 1024;
    int elements = 1024 * 1024;
    static constexpr size_t maxText = 16 * 1024 * 1024;

    bool transfer(void* bytes, size_t size) {
        if (!good || size > remaining) return good = false;
        remaining -= size;
        const size_t actual = input->readable ? std::fread(bytes, 1, size, input->file)
                                              : std::fwrite(bytes, 1, size, input->file);
        return good = actual == size;
    }

    template<class T>
    bool scalar(T& value) {
        static_assert(sizeof(T) == 1 || sizeof(T) == 4 || sizeof(T) == 8);
        using Bits = std::conditional_t<sizeof(T) == 8, uint64_t, std::conditional_t<sizeof(T) == 4, uint32_t, uint8_t>>;
        Bits bits = 0;
        unsigned char bytes[sizeof(T)]{};
        if (!input->readable) {
            std::memcpy(&bits, &value, sizeof(T));
            for (size_t i = 0; i < sizeof(T); ++i) bytes[i] = static_cast<unsigned char>(bits >> (i * 8));
        }
        if (!transfer(bytes, sizeof(bytes))) return false;
        if (input->readable) {
            for (size_t i = 0; i < sizeof(T); ++i) bits |= static_cast<Bits>(bytes[i]) << (i * 8);
            std::memcpy(&value, &bits, sizeof(T));
        }
        return true;
    }

    bool count(int& value) {
        if (raw) return false;
        if (input->readable && !scalar(value)) return false;
        if (value < 0 || value > elements) return false;
        elements -= value;
        return input->readable || scalar(value);
    }
};

csec_threads::HandleTable<BinaryStream>& binaryFiles() {
    static csec_threads::HandleTable<BinaryStream> table;
    return table;
}

template<class Operation>
bool binaryOperation(long long handle, bool reading, Operation operation) {
    auto stream = binaryFiles().get(handle);
    if (!stream) return false;
    std::lock_guard<std::mutex> lock(stream->mutex);
    if (!stream->good || stream->input->readable != reading) return stream->good = false;
    return stream->good = operation(*stream);
}

template<class T>
int writeScalar(long long handle, T value) {
    return binaryOperation(handle, false, [&](BinaryStream& stream) { return stream.scalar(value); });
}

template<class T>
T readScalar(long long handle) {
    T value{};
    binaryOperation(handle, true, [&](BinaryStream& stream) { return stream.scalar(value); });
    return value;
}

} // namespace csec_io

extern "C" {

// Size of the file in bytes, or -1 if it cannot be read.
long long csec_io_file_size(const char* path) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(std::filesystem::u8path(path ? path : ""), ec);
    return ec ? -1 : static_cast<long long>(size);
}

// Open a file for binary reading; 0 on failure.
long long csec_io_open_read(const char* path) {
    return csec_io_open(path, "rb");
}

long long csec_io_open(const char* path, const char* mode) {
    if (!path || !mode) return 0;
    const std::string m(mode);
    const char* flags = m == "r" || m == "rb" ? "rb" :
                        m == "w" || m == "wb" ? "wb" :
                        m == "a" || m == "ab" ? "ab" : nullptr;
    if (!flags) return 0;
    auto input = csec_io::openFile(path, flags);
    return input ? csec_io::inputFiles().add(input) : 0;
}

// Move to byte `offset` from the start; 1 on success.
int csec_io_seek(long long handle, long long offset) {
    auto input = csec_io::inputFiles().get(handle);
    if (!input || offset < 0) return 0;
#ifdef _WIN32
    return _fseeki64(input->file, offset, SEEK_SET) == 0 ? 1 : 0;
#else
    return fseeko(input->file, static_cast<off_t>(offset), SEEK_SET) == 0 ? 1 : 0;
#endif
}

// Read up to maxBytes; the chunk is NUL-terminated and its byte count is csec_io_last_count.
char* csec_io_read(long long handle, int maxBytes) {
    auto input = csec_io::inputFiles().get(handle);
    const size_t want = maxBytes > 0 ? static_cast<size_t>(maxBytes) : 0;
    char* buffer = static_cast<char*>(csecAlloc(want + 1));
    if (!buffer) return nullptr;
    size_t read = 0;
    if (input && input->readable && want > 0) read = std::fread(buffer, 1, want, input->file);
    buffer[read] = '\0';
    if (input) input->lastCount = static_cast<long long>(read);
    return buffer;
}

int csec_io_is_open(long long handle) {
    return csec_io::inputFiles().get(handle) != nullptr;
}

int csec_io_at_end(long long handle) {
    auto input = csec_io::inputFiles().get(handle);
    if (!input || !input->readable) return 1;
    int ch = std::fgetc(input->file);
    if (ch == EOF) return 1;
    std::ungetc(ch, input->file);
    return 0;
}

char* csec_io_read_line(long long handle) {
    auto input = csec_io::inputFiles().get(handle);
    std::string line;
    if (input && input->readable) {
        input->lastCount = 0;
        input->nextLine(line);
    }
    return csec_microthread::ownedText(line);
}

char** csec_io_read_lines(long long handle) {
    auto input = csec_io::inputFiles().get(handle);
    std::vector<std::string> lines;
    if (input && input->readable) {
        input->lastCount = 0;
        std::string line;
        while (input->nextLine(line)) lines.push_back(std::move(line));
    }
    return csecStringArray(lines);
}

char* csec_io_read_all(long long handle) {
    auto input = csec_io::inputFiles().get(handle);
    std::string data;
    if (input && input->readable) {
        char buffer[16384];
        while (size_t n = std::fread(buffer, 1, sizeof(buffer), input->file)) data.append(buffer, n);
        input->lastCount = static_cast<long long>(data.size());
    }
    return csec_microthread::ownedText(data);
}

long long csec_io_write(long long handle, const char* text) {
    auto input = csec_io::inputFiles().get(handle);
    if (!input || input->readable || !text) return -1;
    return static_cast<long long>(std::fwrite(text, 1, std::strlen(text), input->file));
}

long long csec_io_write_bytes(long long handle, const int* bytes) {
    auto output = csec_io::inputFiles().get(handle);
    if (!output || output->readable || !bytes) return -1;
    long long length;
    std::memcpy(&length, reinterpret_cast<const char*>(bytes) - sizeof(length), sizeof(length));
    if (length < 0 || length > 2147483647) return -1;
    for (long long i = 0; i < length; ++i) {
        if (bytes[i] < 0 || bytes[i] > 255) return -1;
    }
    unsigned char buffer[8192];
    long long written = 0;
    while (written < length) {
        const size_t left = static_cast<size_t>(length - written);
        const size_t count = left < sizeof(buffer) ? left : sizeof(buffer);
        for (size_t i = 0; i < count; ++i) buffer[i] = static_cast<unsigned char>(bytes[written + i]);
        const size_t n = std::fwrite(buffer, 1, count, output->file);
        written += n;
        if (n != count) break;
    }
    return written;
}

long long csec_binary_open(const char* path, int mode) {
    if (mode < 0 || mode > 3) return 0;
    auto stream = std::make_shared<csec_io::BinaryStream>();
    stream->input = csec_io::openFile(path, (mode & 1) ? "rb" : "wb");
    if (!stream->input) return 0;
    stream->raw = mode >= 2;
    if (stream->raw) return csec_io::binaryFiles().add(stream);
    constexpr unsigned char header[] = {'T', 'E', 'S', 'S', 1};
    unsigned char bytes[sizeof(header)];
    std::memcpy(bytes, header, sizeof(header));
    if (!stream->transfer(bytes, sizeof(bytes)) || std::memcmp(bytes, header, sizeof(bytes)) != 0) return 0;
    return csec_io::binaryFiles().add(stream);
}

int csec_binary_ok(long long handle) {
    auto stream = csec_io::binaryFiles().get(handle);
    if (!stream) return 0;
    std::lock_guard<std::mutex> lock(stream->mutex);
    return stream->good;
}

int csec_binary_fail(long long handle) {
    auto stream = csec_io::binaryFiles().get(handle);
    if (stream) {
        std::lock_guard<std::mutex> lock(stream->mutex);
        stream->good = false;
    }
    return 0;
}

int csec_binary_close(long long handle) {
    auto stream = csec_io::binaryFiles().take(handle);
    if (!stream) return 0;
    std::lock_guard<std::mutex> lock(stream->mutex);
    FILE* file = stream->input->file;
    if (stream->input->readable && std::fgetc(file) != EOF) stream->good = false;
    const bool good = stream->good && !std::ferror(file);
    stream->good = false;
    stream->input->file = nullptr;
    return std::fclose(file) == 0 && good;
}

int csec_binary_write_byte(long long handle, int value) {
    if (value < 0 || value > 255) return csec_binary_fail(handle);
    return csec_io::writeScalar(handle, static_cast<unsigned char>(value));
}

int csec_binary_write_count(long long handle, int value) {
    return csec_io::binaryOperation(handle, false, [&](auto& stream) { return stream.count(value); });
}

int csec_binary_write_int(long long handle, int value) { return csec_io::writeScalar(handle, value); }
int csec_binary_write_long(long long handle, long long value) { return csec_io::writeScalar(handle, value); }
int csec_binary_write_float(long long handle, float value) { return csec_io::writeScalar(handle, value); }
int csec_binary_write_double(long long handle, double value) { return csec_io::writeScalar(handle, value); }

int csec_binary_write_string(long long handle, const char* value) {
    return csec_io::binaryOperation(handle, false, [&](auto& stream) {
        if (stream.raw || !value) return false;
        const size_t length = std::strlen(value);
        if (length > stream.maxText || !csec_io::validText(value, length)) return false;
        auto size = static_cast<uint32_t>(length);
        return stream.scalar(size) && stream.transfer(const_cast<char*>(value), size);
    });
}

int csec_binary_read_byte(long long handle) { return csec_io::readScalar<unsigned char>(handle); }

int csec_binary_read_bool(long long handle) {
    const int value = csec_binary_read_byte(handle);
    return value <= 1 ? value : csec_binary_fail(handle);
}

int csec_binary_read_count(long long handle) {
    int count = 0;
    return csec_io::binaryOperation(handle, true, [&](auto& stream) { return stream.count(count); }) ? count : 0;
}

int csec_binary_read_int(long long handle) { return csec_io::readScalar<int>(handle); }
long long csec_binary_read_long(long long handle) { return csec_io::readScalar<long long>(handle); }
float csec_binary_read_float(long long handle) { return csec_io::readScalar<float>(handle); }
double csec_binary_read_double(long long handle) { return csec_io::readScalar<double>(handle); }

char* csec_binary_read_string(long long handle) {
    char* text = nullptr;
    csec_io::binaryOperation(handle, true, [&](auto& stream) {
        uint32_t size = 0;
        if (stream.raw || !stream.scalar(size) || size > stream.maxText || size > stream.remaining) return false;
        text = static_cast<char*>(csecAlloc(size + 1));
        if (!text) return false;
        if (!stream.transfer(text, size) || !csec_io::validText(text, size)) {
            csecFree(text);
            text = nullptr;
            return false;
        }
        text[size] = 0;
        return true;
    });
    return text ? text : csec_microthread::ownedText("");
}

int csec_io_flush(long long handle) {
    auto input = csec_io::inputFiles().get(handle);
    return input && !input->readable && std::fflush(input->file) == 0;
}

// Bytes delivered by the most recent csec_io_read on this handle (0 at end of file).
long long csec_io_last_count(long long handle) {
    auto input = csec_io::inputFiles().get(handle);
    return input ? input->lastCount : 0;
}

void csec_io_close(long long handle) {
    csec_io::inputFiles().take(handle);
}

// Decimal text to a number (leading/trailing spaces allowed); `fallback` if it is not a number.
long long csec_io_parse_long(const char* text, long long fallback) {
    if (!text) return fallback;
    char* end = nullptr;
    errno = 0;
    const long long value = std::strtoll(text, &end, 10);
    if (end == text || errno == ERANGE) return fallback;
    while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n') ++end;
    return *end == '\0' ? value : fallback;
}

// Map a whole file read-only; 0 on failure. An empty file maps to an empty view.
long long csec_io_map_open(const char* path) {
    if (!path) return 0;
    auto mapped = std::make_shared<csec_io::MappedFile>();
    static const char emptyView[1] = { 0 };
#ifdef _WIN32
    std::wstring wide = std::filesystem::u8path(path).wstring();
    mapped->file = CreateFileW(wide.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (mapped->file == INVALID_HANDLE_VALUE) return 0;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(mapped->file, &size)) return 0;
    mapped->size = size.QuadPart;
    if (mapped->size == 0) {
        mapped->data = emptyView;
    } else {
        mapped->mapping = CreateFileMappingW(mapped->file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (!mapped->mapping) return 0;
        mapped->data = static_cast<const char*>(MapViewOfFile(mapped->mapping, FILE_MAP_READ, 0, 0, 0));
        if (!mapped->data) return 0;
    }
#else
    const int fd = ::open(path, O_RDONLY);
    if (fd < 0) return 0;
    struct stat st{};
    if (fstat(fd, &st) != 0) { ::close(fd); return 0; }
    mapped->size = static_cast<long long>(st.st_size);
    if (mapped->size == 0) {
        mapped->data = emptyView;
    } else {
        void* view = mmap(nullptr, static_cast<size_t>(mapped->size), PROT_READ, MAP_PRIVATE, fd, 0);
        if (view == MAP_FAILED) { ::close(fd); return 0; }
        madvise(view, static_cast<size_t>(mapped->size), MADV_SEQUENTIAL);
        mapped->data = static_cast<const char*>(view);
    }
    ::close(fd);
#endif
    if (!mapped->terminate()) return 0;
    return csec_io::mappedFiles().add(mapped);
}

// The mapped bytes (valid until csec_io_map_close), followed by a NUL; index below csec_io_map_size.
char* csec_io_map_data(long long handle) {
    auto mapped = csec_io::mappedFiles().get(handle);
    return mapped ? const_cast<char*>(mapped->data) : nullptr;
}

long long csec_io_map_size(long long handle) {
    auto mapped = csec_io::mappedFiles().get(handle);
    return mapped ? mapped->size : 0;
}

void csec_io_map_close(long long handle) {
    csec_io::mappedFiles().take(handle);
}

// Free a string the runtime allocated (e.g. a chunk from csec_io_read). Never pass a string literal.
void csec_string_release(char* text) {
    if (csecRcTracked(text)) return;
    csecFree(text);
}

} // extern "C"
