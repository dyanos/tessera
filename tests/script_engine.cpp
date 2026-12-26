#include "script_engine.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

static int calls;
static int32_t twice(int32_t value) {
    ++calls;
    return value * 2;
}

static void check(bool success, const char* operation, TessScriptEngine* engine) {
    if (!success) {
        std::fprintf(stderr, "%s failed: %s\n", operation, tess_script_error(engine));
        std::exit(1);
    }
}

int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "--missing-worker") == 0) {
        check(!tess_script_create() && *tess_script_error(nullptr), "fail closed without worker", nullptr);
        return 0;
    }
    check(!tess_script_create_with(-1) && *tess_script_error(nullptr), "invalid level", nullptr);
    check(!tess_script_create_with(4), "invalid level", nullptr);
    auto other = tess_script_create();
    check(other != nullptr, "default creation", nullptr);
    check(!tess_script_bind(other, "safeFn", twice, TESS_SAFE), "default deny", other);
    check(tess_script_exec(other, "val base = 100;"), "default exec", other);
    for (int level = TESS_ISOLATED; level <= TESS_FULL; ++level) {
        std::printf("level %d\n", level);
        std::fflush(stdout);
        auto e = tess_script_create_with(level);
        check(e != nullptr, "create", nullptr);
        int32_t value = 0;
        check(tess_script_exec(e, "var base = 6;"), "var", e);
        check(tess_script_exec(e, "def scale(n: Int): Int = base * n;"), "def", e);
        check(tess_script_eval(e, "scale(7)", &value) && value == 42, "function call", e);
        check(tess_script_exec(e, "base = 5;"), "assignment", e);
        check(tess_script_eval(e, "scale(8) + 2", &value) && value == 42, "updated state", e);
        check(!tess_script_eval(e, "1 +", &value) && *tess_script_error(e), "bad input", e);
        check(!tess_script_eval(e, "true", &value) && *tess_script_error(e), "wrong type", e);
        check(tess_script_eval(e, "base", &value) && value == 5 && !*tess_script_error(e), "recovery", e);
        check(!tess_script_bind(e, "bad", twice, 99), "invalid permission", e);
        check(tess_script_bind(e, "safeFn", twice, TESS_SAFE) == (level >= TESS_RESTRICTED), "safe registration", e);
        check(tess_script_bind(e, "privileged", twice, TESS_SENSITIVE) == (level >= TESS_MEMORY_LIMITED), "sensitive registration", e);
        calls = 0;
        check(tess_script_eval(e, "safeFn(21)", &value) == (level >= TESS_RESTRICTED), "safe call", e);
        check(calls == (level >= TESS_RESTRICTED) && (!calls || value == 42), "safe effects", e);
        calls = 0;
        check(tess_script_eval(e, "privileged(11)", &value) == (level >= TESS_MEMORY_LIMITED), "sensitive call", e);
        check(calls == (level >= TESS_MEMORY_LIMITED) && (!calls || value == 22), "sensitive effects", e);
        if (level != TESS_FULL) {
            check(!tess_script_exec(e, "external def native(n: Int): Int;"), "native denial", e);
            check(!tess_script_exec(e, "import std.process;"), "import denial", e);
            check(!tess_script_eval(e, "1 / 0", &value), "arithmetic error", e);
            check(!tess_script_exec(e, "base = 2; val v = 1 / 0;"), "failed transaction", e);
            check(tess_script_eval(e, "base", &value) && value == 5, "rollback", e);
        }
        check(tess_script_eval(other, "base", &value) && value == 100, "state isolation", other);
        tess_script_close(e);
    }
    tess_script_close(other);
    return 0;
}
