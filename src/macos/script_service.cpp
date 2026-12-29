#include "script_transport.h"
#include <Security/SecTask.h>
#include <atomic>
#include <dispatch/dispatch.h>
#include <mach/mach.h>
#include <sys/resource.h>
#include <unistd.h>
#include <xpc/xpc.h>

namespace {
std::atomic_flag claimed = ATOMIC_FLAG_INIT;

void enforceMemoryLimit() {
    task_vm_info_data_t info{};
    mach_msg_type_number_t size = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &size) != KERN_SUCCESS ||
        size < TASK_VM_INFO_REV1_COUNT || info.phys_footprint > (256ULL << 20)) _exit(5);
}
}

bool tess_script::lockWorker(std::string& error) {
    auto task = SecTaskCreateFromSelf(kCFAllocatorDefault);
    if (!task) return false;
    auto flag = SecTaskCopyValueForEntitlement(task, CFSTR("com.apple.security.app-sandbox"), nullptr);
    CFRelease(task);
    bool sandboxed = flag && CFEqual(flag, kCFBooleanTrue);
    if (flag) CFRelease(flag);
    rlimit limit{0, 0};
    if (!sandboxed || setrlimit(RLIMIT_CORE, &limit)) {
        error = "Sandboxed XPC service required";
        return false;
    }
    enforceMemoryLimit();
    auto queue = dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0);
    static auto timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, queue);
    if (!timer) return false;
    dispatch_source_set_timer(timer, DISPATCH_TIME_NOW, 50 * NSEC_PER_MSEC, 5 * NSEC_PER_MSEC);
    dispatch_source_set_event_handler(timer, ^{ enforceMemoryLimit(); });
    dispatch_resume(timer);
    return true;
}

int main() {
    xpc_main([](xpc_connection_t peer) {
        xpc_connection_set_event_handler(peer, ^(xpc_object_t message) {
            if (xpc_get_type(message) != XPC_TYPE_DICTIONARY || claimed.test_and_set()) _exit(1);
            auto level = xpc_dictionary_get_int64(message, "level");
            int fd = xpc_dictionary_dup_fd(message, "channel");
            if (level < 1 || level > 3 || fd < 0 || dup2(fd, STDIN_FILENO) < 0 ||
                dup2(fd, STDOUT_FILENO) < 0) _exit(2);
            if (fd > STDOUT_FILENO) close(fd);
            xpc_retain(message);
            dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
                int status = tess_script::runWorker(static_cast<int>(level));
                xpc_release(message);
                _exit(status);
            });
        });
        xpc_connection_resume(peer);
    });
}
