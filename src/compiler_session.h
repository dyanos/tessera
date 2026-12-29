#pragma once

#include "source_map.h"
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <vector>

class CodeGenerator;
class Context;
struct VerifierOptions;
namespace macros { class Registry; struct ProcState; }
namespace dispatch { struct Options; struct Registry; }
namespace tessmem { struct Compilation; }
namespace debuginfo { struct DebugState; }

namespace tessera {
struct InterfaceState;
struct TemplateState;
struct SignatureIndex;
struct EnumState;
struct SugarState;

template<class T>
class SessionPart {
public:
    SessionPart() = default;
    SessionPart(const SessionPart&) = delete;
    SessionPart& operator=(const SessionPart&) = delete;

    T& get() {
        if (!value) value = std::make_shared<T>();
        return *value;
    }
    void reset() { value.reset(); }

private:
    std::shared_ptr<T> value;
};

class CompilerSession {
    CompilerSession* previous;
    std::unique_ptr<CodeGenerator> generator;

public:
    CompilerSession();
    ~CompilerSession();
    CompilerSession(const CompilerSession&) = delete;
    CompilerSession& operator=(const CompilerSession&) = delete;
    CodeGenerator& codegen();
    std::unique_ptr<CodeGenerator> takeCodegen();

    struct {
        int field = 0;
        int match = 0;
        int tryValue = 0;
        int lambda = 0;
        int closureRelease = 0;
        int taskWrapper = 0;
        int arrayRelease = 0;
        int task = 0;
        int parallelMap = 0;
        int coalesce = 0;
        int latexLimit = 0;
        int latexAccumulator = 0;
        int sugar = 0;
    } names;
    bool consumeDictPayload = false;
    bool strictOwnership = true;
    bool deferredLambda = false;
    std::vector<SourceLocation> sourceMap;
    std::vector<std::string> importErrors;
    std::vector<std::string> macroPaths;
    std::vector<std::filesystem::path> libraryRoots;
    std::set<std::string> intrinsics;
    SessionPart<Context> context;
    SessionPart<tessmem::Compilation> memory;
    SessionPart<macros::Registry> macroRegistry;
    SessionPart<macros::ProcState> procedures;
    SessionPart<SugarState> sugar;
    SessionPart<EnumState> enums;
    SessionPart<InterfaceState> interfaces;
    SessionPart<TemplateState> templates;
    SessionPart<SignatureIndex> signatures;
    SessionPart<dispatch::Options> dispatchOptions;
    SessionPart<dispatch::Registry> dispatches;
    SessionPart<VerifierOptions> verifier;
    SessionPart<debuginfo::DebugState> debug;
};

CompilerSession& currentSession();
}
