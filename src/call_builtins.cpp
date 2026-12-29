#include "call_builtins.h"
#include "intrinsics.h"
#include <initializer_list>
#include <unordered_map>

namespace call_resolution {
namespace {
using Result = RuntimeCall::Result;
constexpr RuntimeArgument textArg{RuntimeArgument::Kind::String};
constexpr RuntimeArgument wideInt{RuntimeArgument::Kind::Long};

constexpr RuntimeArgument narrowInt(const char* name) {
    return {RuntimeArgument::Kind::Int, name};
}

Builtin runtime(Result result, const char* symbol, const char* label,
                std::initializer_list<RuntimeArgument> parameters = {}, const char* display = nullptr) {
    const char* type = "Int";
    switch (result) {
    case Result::String: type = "String"; break;
    case Result::Boolean: type = "Boolean"; break;
    case Result::Long: type = "Long"; break;
    case Result::Int:
    case Result::VoidToInt: break;
    }
    return {Family::Runtime, type, {result, symbol, label, parameters, display}};
}
}

const Builtin& builtin(const std::string& name) {
    static const Builtin none;
    static const std::unordered_map<std::string, Builtin> builtins = {
        {"print", {Family::IO, "Unit"}},
        {"println", {Family::IO, "Unit"}},
        {"readLine", {Family::IO, "String"}},
        {"readChar", {Family::IO, "Char"}},
        {"readInt", {Family::IO, "Int"}},
        {"readDouble", {Family::IO, "Double"}},
        {"commandLineArgCount", runtime(Result::Int, "csec_command_line_arg_count", "argv.count", {}, "")},
        {"commandLineArg", runtime(Result::String, "csec_command_line_arg", "argv.value", {narrowInt("argv.index")}, "index")},
        {"tcpConnect", runtime(Result::Long, "csec_tcp_connect", "net.connect", {textArg, narrowInt("net.port")}, "host, port")},
        {"tcpListen", runtime(Result::Long, "csec_tcp_listen", "net.listen", {textArg, narrowInt("net.port"), narrowInt("net.backlog")}, "host, port, backlog")},
        {"tcpAccept", runtime(Result::Long, "csec_tcp_accept", "net.accept", {wideInt}, "socket")},
        {"tcpSend", runtime(Result::Int, "csec_tcp_send", "net.send", {wideInt, textArg}, "socket, data")},
        {"tcpRecv", runtime(Result::String, "csec_tcp_recv", "net.recv", {wideInt, narrowInt("net.maxbytes")}, "socket, maxBytes")},
        {"tcpClose", runtime(Result::Int, "csec_tcp_close", "net.close", {wideInt}, "socket")},
        {"posixOpen", runtime(Result::Int, "csec_posix_open", "posix.open", {textArg, narrowInt("posix.open.flags"), narrowInt("posix.open.mode")})},
        {"posixRead", runtime(Result::String, "csec_posix_read", "posix.read", {narrowInt("posix.read.fd"), narrowInt("posix.read.max")})},
        {"posixWrite", runtime(Result::Int, "csec_posix_write", "posix.write", {narrowInt("posix.write.fd"), textArg})},
        {"posixClose", runtime(Result::Int, "csec_posix_close", "posix.close", {narrowInt("posix.close.fd")})},
        {"posixLseek", runtime(Result::Long, "csec_posix_lseek", "posix.lseek", {narrowInt("posix.lseek.fd"), wideInt, narrowInt("posix.lseek.whence")})},
        {"posixUnlink", runtime(Result::Int, "csec_posix_unlink", "posix.unlink", {textArg})},
        {"posixRename", runtime(Result::Int, "csec_posix_rename", "posix.rename", {textArg, textArg})},
        {"posixMkdir", runtime(Result::Int, "csec_posix_mkdir", "posix.mkdir", {textArg, narrowInt("posix.mkdir.mode")})},
        {"posixRmdir", runtime(Result::Int, "csec_posix_rmdir", "posix.rmdir", {textArg})},
        {"posixChdir", runtime(Result::Int, "csec_posix_chdir", "posix.chdir", {textArg})},
        {"posixGetcwd", runtime(Result::String, "csec_posix_getcwd", "posix.getcwd")},
        {"posixAccess", runtime(Result::Int, "csec_posix_access", "posix.access", {textArg, narrowInt("posix.access.mode")})},
        {"posixGetenv", runtime(Result::String, "csec_posix_getenv", "posix.getenv", {textArg})},
        {"posixSetenv", runtime(Result::Int, "csec_posix_setenv", "posix.setenv", {textArg, textArg, narrowInt("posix.setenv.overwrite")})},
        {"posixUnsetenv", runtime(Result::Int, "csec_posix_unsetenv", "posix.unsetenv", {textArg})},
        {"posixSleep", runtime(Result::Int, "csec_posix_sleep", "posix.sleep", {narrowInt("posix.sleep.seconds")})},
        {"posixTime", runtime(Result::Long, "csec_posix_time", "posix.time")},
        {"posixErrno", runtime(Result::Int, "csec_posix_errno", "posix.errno")},
        {"posixFlagReadOnly", runtime(Result::Int, "csec_posix_flag_read_only", "posix.const")},
        {"posixFlagWriteOnly", runtime(Result::Int, "csec_posix_flag_write_only", "posix.const")},
        {"posixFlagReadWrite", runtime(Result::Int, "csec_posix_flag_read_write", "posix.const")},
        {"posixFlagCreate", runtime(Result::Int, "csec_posix_flag_create", "posix.const")},
        {"posixFlagTruncate", runtime(Result::Int, "csec_posix_flag_truncate", "posix.const")},
        {"posixFlagAppend", runtime(Result::Int, "csec_posix_flag_append", "posix.const")},
        {"posixSeekSet", runtime(Result::Int, "csec_posix_seek_set", "posix.const")},
        {"posixSeekCur", runtime(Result::Int, "csec_posix_seek_cur", "posix.const")},
        {"posixSeekEnd", runtime(Result::Int, "csec_posix_seek_end", "posix.const")},
        {"posixAccessExists", runtime(Result::Int, "csec_posix_access_exists", "posix.const")},
        {"posixAccessRead", runtime(Result::Int, "csec_posix_access_read", "posix.const")},
        {"posixAccessWrite", runtime(Result::Int, "csec_posix_access_write", "posix.const")},
        {"posixAccessExecute", runtime(Result::Int, "csec_posix_access_execute", "posix.const")},
        {"systemFileReadAllText", runtime(Result::String, "csec_file_read_all_text", "file.read_all_text", {textArg})},
        {"systemFileWriteAllText", runtime(Result::Int, "csec_file_write_all_text", "file.write_all_text", {textArg, textArg})},
        {"systemFileAppendAllText", runtime(Result::Int, "csec_file_append_all_text", "file.append_all_text", {textArg, textArg})},
        {"systemFileExists", runtime(Result::Boolean, "csec_file_exists", "file.exists", {textArg})},
        {"systemFileDelete", runtime(Result::Int, "csec_file_delete", "file.delete", {textArg})},
        {"spawn", {Family::Microthread, "Int"}},
        {"self", {Family::Microthread, "Int"}},
        {"send", {Family::Microthread, "Int"}},
        {"receive", {Family::Microthread, "Int"}},
        {"receiveTimeout", {Family::Microthread, "Int"}},
        {"yield", {Family::Microthread, "Int"}},
        {"isAlive", {Family::Microthread, "Boolean"}},
        {"monitor", {Family::Microthread, "Int"}},
        {"mailboxSize", {Family::Microthread, "Int"}},
        {"processCount", {Family::Microthread, "Int"}},
        {"joinProcesses", {Family::Microthread, "Int"}},
        {"threadStart", {Family::Microthread, "Long"}},
        {"parallelThreads", runtime(Result::Int, "csec_parallel_get_num_threads", "parallel.threads", {}, "")},
        {"setParallelThreads", runtime(Result::VoidToInt, "csec_parallel_set_num_threads", "parallel.set", {narrowInt("parallel.thread.count")}, "count")},
        {"parallelBackendAvailable", runtime(Result::Int, "csec_parallel_backend_available", "parallel.backend.available", {textArg}, "name")},
        {"parallelBackendImplemented", runtime(Result::Int, "csec_parallel_backend_implemented", "parallel.backend.implemented", {textArg}, "name")},
        {"loadLibrary", {Family::DynamicLibrary, "Long"}},
        {"getSymbol", {Family::DynamicLibrary, "Long"}},
        {"closeLibrary", {Family::DynamicLibrary, "Int"}},
        {"callNative0", {Family::DynamicLibrary, "Long"}},
        {"callNative1", {Family::DynamicLibrary, "Long"}},
        {"callNative2", {Family::DynamicLibrary, "Long"}},
        {"callNative3", {Family::DynamicLibrary, "Long"}},
        {"callNativeDouble0", {Family::DynamicLibrary, "Double"}},
        {"callNativeDouble1", {Family::DynamicLibrary, "Double"}},
        {"callNativeDouble2", {Family::DynamicLibrary, "Double"}},
        {"mdSimulate", {Family::Simulation, "Double"}},
        {"cfdSimulate", {Family::Simulation, "Double"}},
        {"proteinMcmc", {Family::Simulation, "Double"}},
        {"blackHoleMerge", {Family::Simulation, "Double"}},
        {"odeEuler", {Family::Ode, "Double"}},
        {"numericDerivative", {Family::Ode, "Double"}},
        {"integral", {Family::Ode, "Double"}},
        {"sin", {Family::ScalarMath, "Real"}},
        {"cos", {Family::ScalarMath, "Real"}},
        {"tan", {Family::ScalarMath, "Real"}},
        {"cot", {Family::ScalarMath, "Real"}},
        {"sec", {Family::ScalarMath, "Real"}},
        {"csc", {Family::ScalarMath, "Real"}},
        {"arcsin", {Family::ScalarMath, "Real"}},
        {"arccos", {Family::ScalarMath, "Real"}},
        {"arctan", {Family::ScalarMath, "Real"}},
        {"sinh", {Family::ScalarMath, "Real"}},
        {"cosh", {Family::ScalarMath, "Real"}},
        {"tanh", {Family::ScalarMath, "Real"}},
        {"coth", {Family::ScalarMath, "Real"}},
        {"sqrt", {Family::ScalarMath, "Real"}},
        {"ln", {Family::ScalarMath, "Real"}},
        {"log", {Family::ScalarMath, "Real"}},
        {"lg", {Family::ScalarMath, "Real"}},
        {"exp", {Family::ScalarMath, "Real"}},
        {"frac", {Family::ScalarMath, "Real"}},
        {"binom", {Family::ScalarMath, "Real"}},
        {"min", {Family::ScalarMath, "Real"}},
        {"max", {Family::ScalarMath, "Real"}},
        {"gcd", {Family::ScalarMath, "Real"}},
        {"pow", {Family::ScalarMath, "Real"}},
        {"abs", {Family::ScalarMath, "Real"}},
        {"sign", {Family::ScalarMath, "Real"}},
        {"floor", {Family::ScalarMath, "Real"}},
        {"ceil", {Family::ScalarMath, "Real"}},
        {"round", {Family::ScalarMath, "Real"}},
        {"lcm", {Family::ScalarMath, "Real"}},
        {"approxEq", {Family::ScalarMath, "Boolean"}},
        {"clamp", {Family::ScalarMath, "Real"}},
        {"between", {Family::ScalarMath, "Boolean"}},
        {"emptySet", {Family::ScalarMath, "Long"}},
        {"singleton", {Family::ScalarMath, "Long"}},
        {"cardinality", {Family::ScalarMath, "Long"}},
        {"disjoint", {Family::ScalarMath, "Boolean"}},
        {"complement", {Family::ScalarMath, "Long"}},
        {"det", {Family::MathFallback, "Real"}},
        {"dim", {Family::MathFallback, "Real"}},
        {"transpose", {Family::MathFallback, "Real"}},
        {"conjugate", {Family::MathFallback, "Real"}},
        {"adjoint", {Family::MathFallback, "Real"}},
        {"tensorProduct", {Family::MathFallback, "Real"}},
        {"innerProduct", {Family::MathFallback, "Real"}},
        {"outerProduct", {Family::MathFallback, "Real"}},
        {"sum", {Family::MathFallback, "Real"}},
        {"mean", {Family::MathFallback, "Real"}},
        {"norm", {Family::MathFallback, "Real"}},
        {"relu", {Family::MathFallback, "Real"}},
        {"softmax", {Family::MathFallback, "Real"}},
        {"mse", {Family::MathFallback, "Real"}},
        {"prod", {Family::MathFallback, "Real"}},
        {"int", {Family::MathFallback, "Real"}},
        {"lim", {Family::MathFallback, "Real"}},
        {"liminf", {Family::MathFallback, "Real"}},
        {"limsup", {Family::MathFallback, "Real"}},
        {"oint", {Family::MathFallback, "Real"}},
        {"iint", {Family::MathFallback, "Real"}},
        {"bigcup", {Family::MathFallback, "Real"}},
        {"bigcap", {Family::MathFallback, "Real"}},
        {"biguplus", {Family::MathFallback, "Real"}},
        {"bigoplus", {Family::MathFallback, "Real"}},
        {"bigvee", {Family::MathFallback, "Real"}},
        {"bigotimes", {Family::MathFallback, "Real"}},
        {"bigwedge", {Family::MathFallback, "Real"}},
        {"coprod", {Family::MathFallback, "Real"}},
        {"bigodot", {Family::MathFallback, "Real"}},
        {"bigsqcup", {Family::MathFallback, "Real"}},
    };
    const auto found = builtins.find(name);
    if (found == builtins.end()) return none;
    if (found->second.family == Family::Microthread && !isDeclaredIntrinsic(name)) return none;
    return found->second;
}
}
