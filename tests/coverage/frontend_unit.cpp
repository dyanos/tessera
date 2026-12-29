#include "compiler_session.h"
#include <exception>
#include <iostream>
#include <stdexcept>

void testParser();
void testBindings();
void testPatterns();
void testRules();
void testChecker();
void testBinary();
void testCalls();
void testResolution();
void testCodegen();
void testExpressions();
void testMathProc();
void testExpansion();

static void testSessionLifetime() {
    bool missingSession = false;
    try {
        tessera::currentSession();
    } catch (const std::logic_error&) {
        missingSession = true;
    }
    if (!missingSession) throw std::runtime_error("unexpected compiler session");
    tessera::CompilerSession outer;
    {
        tessera::CompilerSession inner;
        if (&tessera::currentSession() != &inner) throw std::runtime_error("inactive nested session");
    }
    if (&tessera::currentSession() != &outer) throw std::runtime_error("lost outer session");
}

int main() {
    try {
        testSessionLifetime();
        tessera::CompilerSession session;
        testParser();
        testMathProc();
        testExpansion();
        testExpressions();
        testBindings();
        testPatterns();
        testRules();
        testBinary();
        testCalls();
        testResolution();
        testCodegen();
        testChecker();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
