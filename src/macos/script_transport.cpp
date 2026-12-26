#include "script_transport.h"
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

namespace tess_script {
namespace {
using Clock = std::chrono::steady_clock;

struct Descriptor {
    int fd = -1;
    ~Descriptor() { if (fd >= 0) close(fd); }
    bool adopt(int value) {
        fd = value;
        if (fd < 4) {
            fd = fcntl(value, F_DUPFD_CLOEXEC, 4);
            close(value);
            return fd >= 0;
        }
        return fcntl(fd, F_SETFD, FD_CLOEXEC) == 0;
    }
};

bool transfer(int fd, void* data, size_t count, bool writing, Clock::time_point deadline) {
    auto* bytes = static_cast<char*>(data);
    while (count) {
        auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now()).count();
        if (left <= 0) return false;
        pollfd watch{fd, static_cast<short>(writing ? POLLOUT : POLLIN), 0};
        int ready = poll(&watch, 1, static_cast<int>(left));
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0 || !(watch.revents & watch.events)) return false;
        auto n = writing ? send(fd, bytes, count, MSG_DONTWAIT) : recv(fd, bytes, count, MSG_DONTWAIT);
        if (n < 0 && (errno == EAGAIN || errno == EINTR || errno == EWOULDBLOCK)) continue;
        if (n <= 0) return false;
        bytes += n;
        count -= static_cast<size_t>(n);
    }
    return true;
}
}

struct Transport::Impl {
    Descriptor channel;
    Descriptor lifetime;
    pid_t pid = -1;
    ~Impl() {
        if (pid <= 0) return;
        shutdown(channel.fd, SHUT_RDWR);
        close(lifetime.fd);
        lifetime.fd = -1;
        pid_t child = pid;
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
            while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {}
        });
    }
};

Transport::Transport() = default;
Transport::~Transport() = default;

bool Transport::start(const std::string& path, int level, std::string& error) {
    if (impl || level < 1 || level > 3 || path.empty() || path[0] != '/' || path.find('\0') != std::string::npos) {
        error = "Invalid XPC worker configuration";
        return false;
    }
    auto child = std::make_unique<Impl>();
    Descriptor remote, control;
    int pair[2];
    error = "Cannot create XPC worker channel";
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair)) return false;
    bool localOk = child->channel.adopt(pair[0]);
    if (!remote.adopt(pair[1]) || !localOk) return false;
    int one = 1;
    if (setsockopt(child->channel.fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one) || pipe(pair)) return false;
    bool lifetimeOk = child->lifetime.adopt(pair[1]);
    if (!control.adopt(pair[0]) || !lifetimeOk) return false;

    posix_spawnattr_t attr;
    posix_spawn_file_actions_t actions;
    error = "Cannot configure XPC launcher";
    if (posix_spawnattr_init(&attr)) return false;
    if (posix_spawn_file_actions_init(&actions)) {
        posix_spawnattr_destroy(&attr);
        return false;
    }
    char mode[] = {static_cast<char>('0' + level), 0};
    char* args[] = {const_cast<char*>(path.c_str()), mode, nullptr};
    char* env[] = {nullptr};
    pid_t pid = -1;
    int result = posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT);
    if (!result) result = posix_spawn_file_actions_adddup2(&actions, control.fd, STDIN_FILENO);
    if (!result) result = posix_spawn_file_actions_adddup2(&actions, remote.fd, 3);
    if (!result) result = posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    if (!result) result = posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    if (!result) result = posix_spawn(&pid, path.c_str(), &actions, &attr, args, env);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);
    if (result) {
        error = "Cannot start XPC launcher (" + std::to_string(result) + ")";
        return false;
    }
    child->pid = pid;
    impl = std::move(child);
    error.clear();
    return true;
}

bool Transport::exchange(const std::string& request, std::string& response, std::string& error) {
    if (!impl || request.empty() || request.size() > 65537) {
        error = "Invalid XPC worker request";
        return false;
    }
    auto deadline = Clock::now() + std::chrono::seconds(10);
    auto size = static_cast<uint32_t>(request.size());
    int fd = impl->channel.fd;
    if (transfer(fd, &size, sizeof size, true, deadline) &&
        transfer(fd, const_cast<char*>(request.data()), size, true, deadline) &&
        transfer(fd, &size, sizeof size, false, deadline) && size && size <= 65536) {
        response.resize(size);
        if (transfer(fd, response.data(), size, false, deadline)) return true;
    }
    response.clear();
    impl.reset();
    error = Clock::now() >= deadline ? "XPC worker timeout" : "XPC worker disconnected or sandbox unavailable";
    return false;
}
}
