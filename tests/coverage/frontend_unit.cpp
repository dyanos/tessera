#include <exception>
#include <iostream>

void testParser();
void testExpressions();
void testMathProc();
void testExpansion();

int main() {
    try {
        testParser();
        testMathProc();
        testExpansion();
        testExpressions();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
