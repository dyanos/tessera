#pragma once

#include <memory>

class CodeGenerator;

namespace tessera {
class CodegenSession {
public:
    CodegenSession();
    ~CodegenSession();
    CodegenSession(const CodegenSession&) = delete;
    CodegenSession& operator=(const CodegenSession&) = delete;
    static std::unique_ptr<CodeGenerator>& active();

private:
    std::unique_ptr<CodeGenerator> generator;
    CodegenSession* previous;
};
}
