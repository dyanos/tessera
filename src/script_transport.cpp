#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "script_transport.h"

#include <windows.h>
#include <sddl.h>
#include <userenv.h>
#include <objbase.h>
#include <filesystem>
#include <stdexcept>
#include <vector>

namespace tess_script {
namespace {

constexpr DWORD messageLimit = 16 * 1024 * 1024;
constexpr DWORD exchangeTimeout = 10000;

void require(bool success, const char* operation) {
    if (!success) {
        DWORD code = GetLastError();
        throw std::runtime_error(std::string(operation) + " failed (Windows " + std::to_string(code) + ")");
    }
}

struct Handle {
    HANDLE value = nullptr;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() {
        if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value);
    }
    void set(HANDLE h, const char* name) {
        require(h && h != INVALID_HANDLE_VALUE, name);
        value = h;
    }
};

struct Attributes {
    std::vector<unsigned char> bytes;
    LPPROC_THREAD_ATTRIBUTE_LIST list;
    explicit Attributes(DWORD count) {
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, count, 0, &size);
        bytes.resize(size);
        list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(bytes.data());
        require(InitializeProcThreadAttributeList(list, count, 0, &size), "InitializeProcThreadAttributeList");
    }
    ~Attributes() { DeleteProcThreadAttributeList(list); }
    template<class T> void add(DWORD_PTR name, T& data) {
        require(UpdateProcThreadAttribute(list, 0, name, &data, sizeof(data), nullptr, nullptr),
                "UpdateProcThreadAttribute");
    }
};

std::wstring uniqueId() {
    GUID guid{};
    wchar_t text[40]{};
    if (CoCreateGuid(&guid) != S_OK || !StringFromGUID2(guid, text, 40))
        throw std::runtime_error("Cannot create worker ID");
    return std::wstring(text + 1, 36);
}

struct Stage {
    std::wstring profile;
    std::wstring directory;
    std::wstring file;
    ~Stage() {
        if (!file.empty()) DeleteFileW(file.c_str());
        if (!directory.empty()) RemoveDirectoryW(directory.c_str());
        if (!profile.empty()) DeleteAppContainerProfile(profile.c_str());
    }
    void create(const std::wstring& id, PSID sid, const std::wstring& source) {
        wchar_t temp[MAX_PATH + 1]{};
        DWORD length = GetTempPathW(MAX_PATH, temp);
        require(length > 0 && length < MAX_PATH, "GetTempPath");
        LPWSTR rawSid = nullptr;
        require(ConvertSidToStringSidW(sid, &rawSid), "ConvertSidToStringSid");
        std::unique_ptr<void, decltype(&LocalFree)> sidText(rawSid, LocalFree);
        std::wstring acl = std::wstring(L"D:P(A;OICI;FA;;;OW)(A;OICI;GRGX;;;") + rawSid + L")";
        PSECURITY_DESCRIPTOR rawDescriptor = nullptr;
        require(ConvertStringSecurityDescriptorToSecurityDescriptorW(acl.c_str(), SDDL_REVISION_1,
                &rawDescriptor, nullptr), "Worker security descriptor");
        std::unique_ptr<void, decltype(&LocalFree)> descriptor(rawDescriptor, LocalFree);
        SECURITY_ATTRIBUTES security{sizeof(security), rawDescriptor, FALSE};
        std::wstring path = std::wstring(temp) + id;
        require(CreateDirectoryW(path.c_str(), &security), "Create worker directory");
        directory = path;
        file = path + L"\\worker.exe";
        Handle input, output;
        input.set(CreateFileW(source.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                  FILE_ATTRIBUTE_NORMAL, nullptr), "Open worker");
        output.set(CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                  FILE_ATTRIBUTE_NORMAL, nullptr), "Create worker");
        std::vector<char> buffer(65536);
        for (;;) {
            DWORD count = 0, written = 0;
            require(ReadFile(input.value, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr),
                    "Read worker");
            if (!count) break;
            require(WriteFile(output.value, buffer.data(), count, &written, nullptr) && written == count,
                    "Copy worker");
        }
    }
};

void createChannel(Handle& parent, Handle& child, bool sending) {
    std::wstring name = L"\\\\.\\pipe\\tessera-" + uniqueId();
    DWORD access = sending ? PIPE_ACCESS_OUTBOUND : PIPE_ACCESS_INBOUND;
    parent.set(CreateNamedPipeW(name.c_str(), access | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
               PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 65536, 65536, 0, nullptr), "Create worker pipe");
    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    child.set(CreateFileW(name.c_str(), sending ? GENERIC_READ : GENERIC_WRITE, 0, &inherit, OPEN_EXISTING,
              FILE_ATTRIBUTE_NORMAL, nullptr), "Connect worker pipe");
}

void transfer(HANDLE pipe, void* data, DWORD bytes, bool sending, ULONGLONG deadline) {
    if (!bytes) return;
    Handle event;
    event.set(CreateEventW(nullptr, TRUE, FALSE, nullptr), "Create worker IO event");
    char* cursor = static_cast<char*>(data);
    while (bytes) {
        ULONGLONG now = GetTickCount64();
        if (now >= deadline) throw std::runtime_error("Script worker timeout");
        OVERLAPPED io{};
        io.hEvent = event.value;
        BOOL ready = sending ? WriteFile(pipe, cursor, bytes, nullptr, &io)
                             : ReadFile(pipe, cursor, bytes, nullptr, &io);
        if (!ready) {
            require(GetLastError() == ERROR_IO_PENDING, "Worker pipe");
            if (WaitForSingleObject(event.value, static_cast<DWORD>(deadline - now)) != WAIT_OBJECT_0) {
                CancelIoEx(pipe, &io);
                DWORD ignored = 0;
                GetOverlappedResult(pipe, &io, &ignored, TRUE);
                throw std::runtime_error("Script worker timeout");
            }
        }
        DWORD done = 0;
        require(GetOverlappedResult(pipe, &io, &done, TRUE) && done, "Worker pipe transfer");
        bytes -= done;
        cursor += done;
    }
}

}

struct Transport::Impl {
    Stage stage;
    Handle job, process, input, output;
    ~Impl() {
        if (process.value) {
            TerminateJobObject(job.value, 1);
            WaitForSingleObject(process.value, 2000);
        }
    }

    void launch(const std::string& workerPath, int level) {
        const auto path = std::filesystem::u8path(workerPath);
        if (!path.is_absolute() || workerPath.find('\0') != std::string::npos || level < 1 || level > 3)
            throw std::runtime_error("Invalid isolated worker configuration");
        std::wstring id = L"Tessera." + uniqueId();
        PSID sid = nullptr;
        HRESULT hr = CreateAppContainerProfile(id.c_str(), id.c_str(), id.c_str(), nullptr, 0, &sid);
        if (FAILED(hr)) throw std::runtime_error("Cannot create AppContainer profile " + std::to_string(hr));
        stage.profile = id;
        std::unique_ptr<void, decltype(&FreeSid)> package(sid, FreeSid);
        stage.create(id, sid, path.native());

        job.set(CreateJobObjectW(nullptr, nullptr), "Create worker job");
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
            JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_PROCESS_MEMORY;
        limits.BasicLimitInformation.ActiveProcessLimit = 1;
        limits.ProcessMemoryLimit = 256u * 1024 * 1024;
        require(SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits)),
                "Set worker limits");

        Handle childIn, childOut, childError;
        createChannel(input, childIn, true);
        createChannel(output, childOut, false);
        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        childError.set(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                       OPEN_EXISTING, 0, nullptr), "Open worker stderr");
        HANDLE handles[]{childIn.value, childOut.value, childError.value};
        SECURITY_CAPABILITIES capabilities{};
        capabilities.AppContainerSid = sid;
        DWORD policy = PROCESS_CREATION_ALL_APPLICATION_PACKAGES_OPT_OUT;
        Attributes attrs(4);
        attrs.add(PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles);
        attrs.add(PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, capabilities);
        attrs.add(PROC_THREAD_ATTRIBUTE_ALL_APPLICATION_PACKAGES_POLICY, policy);
        attrs.add(PROC_THREAD_ATTRIBUTE_JOB_LIST, job.value);
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof(startup);
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = childIn.value;
        startup.StartupInfo.hStdOutput = childOut.value;
        startup.StartupInfo.hStdError = childError.value;
        startup.lpAttributeList = attrs.list;
        std::wstring command = L"\"" + stage.file + L"\" " + std::to_wstring(level);
        std::wstring env;
        for (auto key : {L"APPDATA", L"LOCALAPPDATA", L"SystemDrive", L"SystemRoot", L"TEMP", L"TMP", L"USERPROFILE", L"windir"}) {
            wchar_t value[32768]{};
            DWORD n = GetEnvironmentVariableW(key, value, 32768);
            if (n && n < 32768) env += std::wstring(key) + L"=" + value + L'\0';
        }
        PROCESS_INFORMATION child{};
        require(CreateProcessW(stage.file.c_str(), command.data(), nullptr, nullptr, TRUE,
                CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                env.data(), stage.directory.c_str(), &startup.StartupInfo, &child), "Start AppContainer worker");
        process.value = child.hProcess;
        CloseHandle(child.hThread);
    }
};

Transport::Transport() = default;
Transport::~Transport() = default;

bool Transport::start(const std::string& workerPath, int level, std::string& error) {
    try {
        impl.reset();
        auto next = std::make_unique<Impl>();
        next->launch(workerPath, level);
        impl = std::move(next);
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

bool Transport::exchange(const std::string& request, std::string& response, std::string& error) {
    try {
        if (!impl) throw std::runtime_error("Script worker unavailable");
        if (request.size() > messageLimit) throw std::runtime_error("Script request too large");
        ULONGLONG deadline = GetTickCount64() + exchangeTimeout;
        DWORD length = static_cast<DWORD>(request.size());
        transfer(impl->input.value, &length, sizeof(length), true, deadline);
        transfer(impl->input.value, const_cast<char*>(request.data()), length, true, deadline);
        transfer(impl->output.value, &length, sizeof(length), false, deadline);
        if (length > messageLimit) throw std::runtime_error("Script response too large");
        response.resize(length);
        transfer(impl->output.value, response.data(), length, false, deadline);
        return true;
    } catch (const std::exception& e) {
        response.clear();
        error = e.what();
        impl.reset();
        return false;
    }
}

bool lockWorker(std::string& error) {
    Handle token;
    BOOL inJob = FALSE;
    DWORD sandbox = 0, size = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token.value) ||
        !GetTokenInformation(token.value, TokenIsAppContainer, &sandbox, sizeof(sandbox), &size) ||
        !sandbox || !IsProcessInJob(GetCurrentProcess(), nullptr, &inJob) || !inJob) {
        error = "Script worker requires AppContainer and job limits";
        return false;
    }
    return true;
}

}
#endif
