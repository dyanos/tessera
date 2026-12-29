#include "compiler_session.h"
#include <exception>
#include <iostream>

void testParser();
void testBindings();
void testPatterns();
void testRules();
void testChecker();
void testBinary();
void testCalls();
void testCodegen();
void testExpressions();
void testMathProc();
void testExpansion();

int main() {
    try {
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
        testCodegen();
        testChecker();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
