#include <cerrno>
#include <cstdlib>
#include <dispatch/dispatch.h>
#include <unistd.h>
#include <xpc/xpc.h>

int main(int argc, char** argv) {
    if (argc != 2 || argv[1][0] < '1' || argv[1][0] > '3' || argv[1][1]) return 1;
    auto queue = dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0);
    auto worker = xpc_connection_create("org.tessera.ScriptLauncher.Worker", queue);
    if (!worker) return 2;
    xpc_connection_set_event_handler(worker, ^(xpc_object_t event) {
        if (xpc_get_type(event) == XPC_TYPE_ERROR) _exit(3);
    });
    xpc_connection_resume(worker);
    auto message = xpc_dictionary_create(nullptr, nullptr, 0);
    xpc_dictionary_set_fd(message, "channel", 3);
    xpc_dictionary_set_int64(message, "level", argv[1][0] - '0');
    close(3);
    xpc_connection_send_message_with_reply(worker, message, queue, ^(xpc_object_t reply) {
        _exit(xpc_get_type(reply) == XPC_TYPE_ERROR ? 4 : 0);
    });
    xpc_release(message);
    char stop;
    while (read(STDIN_FILENO, &stop, 1) < 0 && errno == EINTR) {}
    _exit(0);
}
