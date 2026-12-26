#include "compiler_driver.h"
#include <vector>

extern "C" int tess_compile(char* program, int count, char** args, bool emitIR) {
    std::vector<char*> argv{program};
    char emit[] = "--emit-ir";
    char output[] = "-o";
    if (emitIR) {
        if (count < 3) return 1;
        argv.insert(argv.end(), {emit, args[0], output, args[1]});
        args += 3;
        count -= 3;
    }
    if (count > 0) argv.insert(argv.end(), args, args + count);
    argv.push_back(nullptr);
    return tessCompilerMain(static_cast<int>(argv.size() - 1), argv.data());
}
