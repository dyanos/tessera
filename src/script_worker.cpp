#include "script_transport.h"
#include "lexer.h"
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstdint>
#include <map>
#include <set>
#include <stdexcept>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace {
using Int = int32_t;
using Error = std::runtime_error;

std::string receive() {
    uint32_t size;
    if (std::fread(&size, sizeof size, 1, stdin) != 1 || !size || size > 65537) throw Error("Invalid frame");
    std::string data(size, '\0');
    if (std::fread(data.data(), 1, size, stdin) != size) throw Error("Incomplete frame");
    return data;
}

void sendFrame(const std::string& data) {
    uint32_t size = static_cast<uint32_t>(data.size());
    if (std::fwrite(&size, sizeof size, 1, stdout) != 1 ||
        std::fwrite(data.data(), 1, size, stdout) != size || std::fflush(stdout)) throw Error("Output closed");
}

Int parseInt(const std::string& text) {
    Int value;
    const auto end = text.data() + text.size();
    auto result = std::from_chars(text.data(), end, value);
    if (result.ec != std::errc{} || result.ptr != end) throw Error("Invalid Int");
    return value;
}

struct Op {
    std::string code;
    Int operand = 0;
};
using Code = std::vector<Op>;
struct Function {
    size_t arity;
    Code body;
};
struct Variable {
    Int value;
    bool writable;
};

struct State {
    std::map<std::string, Variable> globals;
    std::map<std::string, Function> functions;
    std::set<std::string> callbacks;
    unsigned budget = 0;
    unsigned calls = 0;

    void checkNew(const std::string& name) const {
        if (globals.count(name) || functions.count(name) || callbacks.count(name))
            throw Error("Duplicate binding: " + name);
    }

    Int run(const Code& code, const Int* args = nullptr, unsigned depth = 0) {
        if (depth > 64) throw Error("Call depth exceeded");
        std::vector<Int> stack;
        for (const auto& op : code) {
            if (++budget > 100000) throw Error("Instruction limit exceeded");
            const auto& key = op.code;
            if (key == "#") stack.push_back(op.operand);
            else if (key == "$") stack.push_back(args[op.operand]);
            else if (key == "~") stack.back() = static_cast<Int>(-int64_t(stack.back()));
            else if (key == "+" || key == "-" || key == "*" || key == "/" || key == "%") {
                int64_t b = stack.back();
                stack.pop_back();
                int64_t a = stack.back();
                if ((key == "/" || key == "%") && !b) throw Error("Division by zero");
                stack.back() = static_cast<Int>(key == "+" ? a+b : key == "-" ? a-b : key == "*" ? a*b :
                                                key == "/" ? a/b : a%b);
            } else if (callbacks.count(key)) {
                if (++calls > 256) throw Error("Callback limit exceeded");
                sendFrame("C" + key + " " + std::to_string(stack.back()));
                auto response = receive();
                if (response.front() != 'R') throw Error("Invalid callback response");
                stack.back() = parseInt(response.substr(1));
            } else if (functions.count(key)) {
                const auto& fn = functions.at(key);
                size_t base = stack.size() - fn.arity;
                auto result = run(fn.body, fn.arity ? &stack[base] : nullptr, depth + 1);
                stack.resize(base);
                stack.push_back(result);
            } else stack.push_back(globals.at(key).value);
        }
        return stack.back();
    }
};

class Parser {
    State& state;
    std::vector<Token> tokens;
    size_t pos = 0;
    std::map<std::string, Int> parameters;

    const Token& current() const { return tokens.at(pos); }
    bool take(const std::string& text) {
        if (current().value != text) return false;
        ++pos;
        return true;
    }
    void expect(const std::string& text) {
        if (!take(text)) throw Error("Expected " + text);
    }
    std::string identifier() {
        if (current().type != TokenType::IDENTIFIER || current().value.size() > 128) throw Error("Expected identifier");
        return tokens[pos++].value;
    }
    void atom(Code& code, unsigned depth) {
        if (depth > 64) throw Error("Expression too deep");
        if (take("-")) {
            atom(code, depth + 1);
            code.push_back({"~"});
        } else if (take("(")) {
            expression(code, depth + 1);
            expect(")");
        } else if (current().type == TokenType::INTEGER_LITERAL) {
            code.push_back({"#", parseInt(tokens[pos++].value)});
        } else {
            auto id = identifier();
            if (take("(")) {
                size_t arity = 0;
                if (!take(")")) {
                    do {
                        expression(code, depth + 1);
                        ++arity;
                    } while (take(","));
                    expect(")");
                }
                if (parameters.count(id) || (!state.callbacks.count(id) && !state.functions.count(id)))
                    throw Error("Unknown or forbidden function: " + id);
                if (arity != (state.callbacks.count(id) ? 1 : state.functions.at(id).arity))
                    throw Error("Incorrect argument count");
                code.push_back({id});
            } else if (parameters.count(id)) code.push_back({"$", parameters.at(id)});
            else if (state.globals.count(id)) code.push_back({id});
            else throw Error("Unknown variable: " + id);
        }
    }
    void expression(Code& code, unsigned depth = 0, int min = 1) {
        atom(code, depth);
        while (true) {
            auto op = current().value;
            int priority = op == "+" || op == "-" ? 1 : op == "*" || op == "/" || op == "%" ? 2 : 0;
            if (priority < min) return;
            ++pos;
            expression(code, depth + 1, priority + 1);
            code.push_back({op});
        }
    }
    void statement() {
        if (take("def")) {
            auto name = identifier();
            state.checkNew(name);
            expect("(");
            if (!take(")")) {
                do {
                    auto param = identifier();
                    if (!parameters.emplace(param, static_cast<Int>(parameters.size())).second)
                        throw Error("Duplicate parameter");
                    expect(":");
                    expect("Int");
                } while (take(","));
                expect(")");
            }
            expect(":");
            expect("Int");
            bool block = take("{");
            expect(block ? "return" : "=");
            Code code;
            expression(code);
            if (block) {
                take(";");
                expect("}");
            }
            state.functions.emplace(name, Function{parameters.size(), std::move(code)});
            parameters.clear();
            return;
        }
        bool writable = take("var");
        bool declaration = writable || take("val");
        auto id = identifier();
        if (declaration) {
            state.checkNew(id);
            if (take(":")) expect("Int");
        } else if (!state.globals.count(id) || !state.globals.at(id).writable)
            throw Error("Expected writable variable");
        expect("=");
        Code code;
        expression(code);
        auto result = state.run(code);
        state.globals[id] = {result, writable || !declaration};
    }

public:
    Parser(State& s, const std::string& source) : state(s), tokens(Lexer(source).tokenize()) {
        tokens.erase(std::remove_if(tokens.begin(), tokens.end(), [](const Token& t) {
            return t.type == TokenType::COMMENT;
        }), tokens.end());
        for (const auto& token : tokens) {
            if (token.type != TokenType::INTEGER_LITERAL && token.type != TokenType::IDENTIFIER &&
                token.type != TokenType::KEYWORD && token.type != TokenType::OPERATOR &&
                token.type != TokenType::END_OF_FILE) throw Error("Unsupported token in isolated script");
        }
        state.calls = state.budget = 0;
    }

    std::string process(char command) {
        if (command == 'V') {
            Code code;
            expression(code);
            if (current().type != TokenType::END_OF_FILE) throw Error("Expected a single expression");
            return "V" + std::to_string(state.run(code));
        }
        if (command == 'B') {
            auto id = identifier();
            state.checkNew(id);
            if (current().type != TokenType::END_OF_FILE) throw Error("Invalid callback name");
            state.callbacks.insert(id);
        } else if (command == 'X') {
            do {
                statement();
                if (!take(";") && current().type != TokenType::END_OF_FILE &&
                    current().line == tokens.at(pos-1).line) throw Error("Expected semicolon");
            } while (current().type != TokenType::END_OF_FILE);
        } else throw Error("Invalid command");
        return "O";
    }
};
}

int tess_script::runWorker(int level) {
    if (level < 1 || level > 3) return 1;
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    try {
        std::string error;
        if (!tess_script::lockWorker(error) || receive() != "H") return 2;
        sendFrame("TESS1 " + std::to_string(level));
        State state;
        for (;;) {
            auto request = receive();
            try {
                char command = request.front();
                if (command == 'B' && level == 3) throw Error("Host functions disabled");
                if (command == 'X') {
                    State next = state;
                    auto response = Parser(next, request.substr(1)).process(command);
                    state = std::move(next);
                    sendFrame(response);
                } else sendFrame(Parser(state, request.substr(1)).process(command));
            } catch (const std::exception& e) {
                sendFrame("E" + std::string(e.what()).substr(0, 4096));
            }
        }
    } catch (...) { return 3; }
}

#ifndef __APPLE__
int main(int argc, char** argv) {
    if (argc != 2 || !argv[1][0] || argv[1][1]) return 1;
    return tess_script::runWorker(argv[1][0] - '0');
}
#endif
