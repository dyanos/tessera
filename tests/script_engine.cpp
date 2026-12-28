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

struct Player { int hp; };

static void testBindings(TessScriptEngine* e, int level, Player& player) {
    TessMember members[] = {
        {"hp", "i", [](void* p, const TessValue*, int32_t, TessValue* out) {
            out->type = 'i';
            out->i = static_cast<Player*>(p)->hp;
            return 1;
        }, TESS_SAFE},
        {"hp=", "vi", [](void* p, const TessValue* args, int32_t, TessValue*) {
            static_cast<Player*>(p)->hp = args[0].i;
            return 1;
        }, TESS_SAFE},
        {"damage", "visfb", [](void* p, const TessValue* args, int32_t count, TessValue*) {
            if (count != 4 || std::strcmp(args[1].s, "ice: bolt") || args[2].f != 1.5f || !args[3].b) return 0;
            static_cast<Player*>(p)->hp -= args[0].i;
            return 1;
        }, TESS_SAFE}
    };
    TessField fields[] = {{"x", {}}, {"name", {}}};
    fields[0].value.type = 'f';
    fields[0].value.f = 1.5f;
    fields[1].value.type = 's';
    char label[] = "ice: bolt";
    fields[1].value.s = label;
    bool enabled = level != TESS_ISOLATED;
    TessMember mixed[] = {members[0], members[1]};
    mixed[1].access = TESS_SENSITIVE;
    check(tess_script_bind_object(e, "admin", &player, mixed, 2) == (level >= TESS_MEMORY_LIMITED),
          "member permissions", e);
    TessValue result{};
    check(tess_script_eval_value(e, "admin.hp", &result) == (level >= TESS_MEMORY_LIMITED),
          "no partial grants", e);
    check(tess_script_bind_struct(e, "hit", fields, 2, TESS_SAFE) == enabled, "snapshot", e);
    check(tess_script_bind_object(e, "player", &player, members, 3) == enabled, "object", e);
    bool full = level == TESS_FULL;
    TessRecord record{fields, 2};
    TessField nested[] = {{"base", fields[0].value}, {"position", {}}};
    nested[1].value.type = 'r';
    nested[1].value.record = &record;
    check(tess_script_bind_struct(e, "spawn", nested, 2, TESS_SAFE) == full, "nested access", e);
    check(tess_script_eval_value(e, "spawn.base", &result) == full, "nested group permission", e);
    check(tess_script_bind_value(e, "map.origin.x", fields[0].value, TESS_SAFE) == full,
          "nested path permission", e);
    auto identity = [](void*, const TessValue* args, int32_t, TessValue* out) {
        *out = args[0];
        return 1;
    };
    check(tess_script_bind_typed(e, "identityOf", "oo", identity, nullptr, TESS_SAFE) == full,
          "object signature permission", e);
    check(tess_script_eval_value(e, "player", &result) == full, "object exposure", e);
    check(tess_script_eval_value(e, "identityOf(player)", &result) == full, "object call", e);
    if (full) {
        check(result.type == 'o' && tess_script_object_ptr(e, result.o) == &player, "object identity", e);
        check(tess_script_exec(e, "val savedActor = identityOf(player);"), "retain object", e);
        check(tess_script_eval_value(e, "identityOf(savedActor)", &result) &&
              tess_script_object_ptr(e, result.o) == &player, "retained identity", e);
        check(!tess_script_eval_value(e, "identityOf(savedActor - savedActor)", &result),
              "unknown object denied", e);
    }
    check(tess_script_eval_value(e, "spawn.position.x", &result) == full, "nested field", e);
    if (!enabled) return;
    check(!tess_script_bind_typed(e, "hit.x=", "vf", members[1].callback, &player, TESS_SAFE),
          "snapshot setter rejected", e);
    check(!tess_script_bind_typed(e, "player.hp", "i", members[0].callback, &player, TESS_SAFE),
          "duplicate getter", e);
    fields[0].value.f = 0;
    label[0] = 'X';
    if (full) check(tess_script_eval_value(e, "spawn.position.name", &result) && result.type == 's' &&
                    !std::strcmp(result.s, "ice: bolt"), "nested copy", e);
    check(!tess_script_bind_typed(e, "badSig", "iv", members[0].callback, &player, TESS_SAFE), "signature", e);
    check(!tess_script_exec(e, "player.damage(4);") && player.hp == 100, "bad arity", e);
    check(tess_script_exec(e, "player.hp = player.hp - 10; player.damage(48, hit.name, hit.x, true);")
          && player.hp == 42, "live object and snapshot", e);
    check(!tess_script_eval_value(e, "player.damage(1, \"bad\", hit.x, true)", &result) &&
          *tess_script_error(e) && player.hp == 42, "callback failure", e);
    check(tess_script_eval_value(e, "player.damage(1, hit.name, hit.x, true)", &result) &&
          result.type == 'v' && player.hp == 41, "Unit and recovery", e);
    player.hp = 7;
    check(tess_script_eval_value(e, "player.hp", &result) && result.type == 'i' && result.i == 7, "live field", e);
    check(tess_script_eval_value(e, "hit.name", &result) && result.type == 's' &&
          !std::strcmp(result.s, "ice: bolt"), "owned text", e);
    check(!tess_script_exec(e, "hit.x = 0.0f;"), "immutable snapshot", e);
    check(!tess_script_eval_value(e, "player.secret", &result), "unregistered field", e);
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
        Player player{100};
        testBindings(e, level, player);
        tess_script_close(e);
    }
    tess_script_close(other);
    return 0;
}
