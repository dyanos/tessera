#include "script_transport.h"

#if defined(__linux__)
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/sched.h>
#include <linux/seccomp.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#endif

namespace tess_script {

#if defined(SYS_close_range) && defined(SYS_pidfd_send_signal) && defined(CLONE_PIDFD) && (defined(__x86_64__) || defined(__aarch64__)) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__

namespace {
using Clock = std::chrono::steady_clock;
constexpr std::uint32_t maxFrame = 16u << 20;
constexpr rlimit memoryLimit{256u << 20, 256u << 20};
constexpr rlimit noCore{0, 0};

bool transfer(int fd, void* bytes, std::size_t count, bool sending, Clock::time_point deadline) {
    auto* cursor = static_cast<char*>(bytes);
    while (count) {
        auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now()).count();
        if (remaining <= 0) return false;
        pollfd watch{fd, static_cast<short>(sending ? POLLOUT : POLLIN), 0};
        int result = poll(&watch, 1, static_cast<int>(remaining));
        if (result < 0 && errno == EINTR) continue;
        if (result <= 0 || !(watch.revents & watch.events)) return false;
        auto n = sending ? send(fd, cursor, count, MSG_NOSIGNAL | MSG_DONTWAIT)
                         : recv(fd, cursor, count, MSG_DONTWAIT);
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (n <= 0) return false;
        cursor += n;
        count -= static_cast<std::size_t>(n);
    }
    return true;
}
}

struct Transport::Impl {
    int channel = -1;
    int pidfd = -1;
    pid_t pid = -1;

    ~Impl() {
        if (channel >= 0) close(channel);
        if (pidfd < 0) return;
        if (syscall(SYS_pidfd_send_signal, pidfd, SIGKILL, nullptr, 0) == 0 || errno == ESRCH) {
            while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
        }
        close(pidfd);
    }
};

bool Transport::start(const std::string& workerPath, int level, std::string& error) {
    if (impl || level < 1 || level > 3 || workerPath.empty() || workerPath.front() != '/' ||
        workerPath.find('\0') != std::string::npos) {
        error = "Invalid script worker configuration";
        return false;
    }
    auto child = std::make_unique<Impl>();
    int channels[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, channels) != 0) {
        error = "Cannot create script worker channel";
        return false;
    }
    char mode[] = {static_cast<char>('0' + level), 0};
    char* argv[] = {const_cast<char*>(workerPath.c_str()), mode, nullptr};
    char* env[] = {nullptr};
    child->channel = channels[0];
    child->pid = static_cast<pid_t>(syscall(SYS_clone, CLONE_PIDFD | SIGCHLD, nullptr, &child->pidfd, nullptr, 0));
    if (child->pid == 0) {
        if (dup2(channels[1], STDIN_FILENO) < 0 || dup2(STDIN_FILENO, STDOUT_FILENO) < 0 ||
            syscall(SYS_close_range, 2u, ~0u, 0) != 0 ||
            prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0 ||
            setrlimit(RLIMIT_CORE, &noCore) != 0 || setrlimit(RLIMIT_AS, &memoryLimit) != 0 ||
            chdir("/") != 0) _exit(126);
        execve(argv[0], argv, env);
        _exit(127);
    }
    close(channels[1]);
    if (child->pid < 0) {
        error = "Cannot start isolated script worker";
        return false;
    }
    impl = std::move(child);
    return true;
}

bool Transport::exchange(const std::string& request, std::string& response, std::string& error) {
    if (!impl || request.size() > maxFrame) {
        error = "Script worker unavailable or request too large";
        return false;
    }
    auto deadline = Clock::now() + std::chrono::seconds(10);
    std::uint32_t size = static_cast<std::uint32_t>(request.size());
    int fd = impl->channel;
    if (transfer(fd, &size, sizeof(size), true, deadline) &&
        transfer(fd, const_cast<char*>(request.data()), size, true, deadline) &&
        transfer(fd, &size, sizeof(size), false, deadline) && size <= maxFrame) {
        response.resize(size);
        if (transfer(fd, response.data(), size, false, deadline)) return true;
    }
    impl.reset();
    response.clear();
    error = Clock::now() >= deadline ? "Script worker timed out" : "Script worker failed or sent an invalid response";
    return false;
}

bool lockWorker(std::string& error) {
#if defined(__x86_64__)
    constexpr auto architecture = AUDIT_ARCH_X86_64;
#else
    constexpr auto architecture = AUDIT_ARCH_AARCH64;
#endif
    std::vector<sock_filter> rules = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, architecture, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_mmap, 1, 0),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_mprotect, 0, 4),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, args[2])),
        BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, PROT_EXEC, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)
    };
    for (unsigned nr : {SYS_read, SYS_write, SYS_brk, SYS_munmap, SYS_mremap, SYS_madvise,
                        SYS_futex, SYS_rt_sigreturn, SYS_exit, SYS_exit_group}) {
        rules.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, nr, 0, 1));
        rules.push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW));
    }
    rules.push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM));
    sock_fprog program{static_cast<unsigned short>(rules.size()), rules.data()};
    if (syscall(SYS_close_range, 2u, ~0u, 0) != 0 ||
        prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) != 0 ||
        prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0 ||
        syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_TSYNC, &program) != 0) {
        error = "Cannot enforce Linux worker isolation";
        return false;
    }
    return true;
}

#else
struct Transport::Impl {};

bool Transport::start(const std::string&, int, std::string& error) {
    error = "Script isolation is unavailable on this platform";
    return false;
}

bool Transport::exchange(const std::string&, std::string&, std::string& error) {
    error = "Script worker unavailable";
    return false;
}

bool lockWorker(std::string& error) {
    error = "Worker isolation is unavailable on this platform";
    return false;
}
#endif

Transport::Transport() = default;
Transport::~Transport() = default;
}
