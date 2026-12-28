#include "script_transport.h"
#include "lexer.h"
#include "script_value.h"
#include "script_members.h"
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstdint>
#include <map>
#include <cstdlib>
#include <string_view>
#include <stdexcept>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace {
using tess_script::Value;
using tess_script::kind;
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
    if (data.size() > 65536) throw Error("Worker message too large");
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
    Value operand{};
};
using Code = std::vector<Op>;
struct Function {
    std::string signature;
    Code body;
};
struct Variable {
    Value value;
    bool writable;
};
struct Callback {
    std::string signature;
    bool legacy;
};

template<class T>
T arithmetic(const std::string& op, T a, T b) {
    if (op == "+") return a + b;
    if (op == "-") return a - b;
    if (op == "*") return a * b;
    if (!b) throw Error("Division by zero");
    return a / b;
}

Value binary(const std::string& op, const Value& a, const Value& b) {
    if (auto x = std::get_if<Int>(&a)) {
        int64_t y = std::get<Int>(b);
        if (op == "%") {
            if (!y) throw Error("Division by zero");
            return static_cast<Int>(*x % y);
        }
        return static_cast<Int>(arithmetic<int64_t>(op, *x, y));
    }
    if (auto x = std::get_if<float>(&a)) return arithmetic(op, *x, std::get<float>(b));
    if (auto x = std::get_if<double>(&a)) return arithmetic(op, *x, std::get<double>(b));
    const auto& left = std::get<std::string>(a);
    const auto& right = std::get<std::string>(b);
    if (left.size() + right.size() > 65520) throw Error("String too large");
    return left + right;
}

struct State {
    std::map<std::string, Variable> globals;
    std::map<std::string, Function> functions;
    std::map<std::string, Callback> callbacks;
    unsigned budget = 0;
    unsigned calls = 0;
    size_t stringBytes = 0;

    void checkNew(const std::string& name) const {
        if (globals.count(name) || functions.count(name) || callbacks.count(name))
            throw Error("Duplicate binding: " + name);
    }

    Value invoke(const std::string& name, const Callback& callback, const Value* args) {
        if (++calls > 256) throw Error("Callback limit exceeded");
        if (callback.legacy) {
            sendFrame("C" + name + " " + std::to_string(std::get<Int>(*args)));
            auto response = receive();
            if (response.front() != 'R') throw Error("Invalid callback response");
            return parseInt(response.substr(1));
        }
        std::string request = "D" + name + " ";
        for (size_t i = 1; i < callback.signature.size(); ++i) {
            request += tess_script::encode(args[i-1]);
            if (request.size() > 65536) throw Error("Callback arguments too large");
        }
        sendFrame(request);
        auto response = receive();
        if (response.front() == 'E') throw Error(response.substr(1));
        if (response.front() != 'A') throw Error("Invalid callback response");
        std::string_view data(response);
        data.remove_prefix(1);
        auto result = tess_script::decode(data);
        if (!data.empty() || kind(result) != callback.signature.front()) throw Error("Invalid callback result");
        return result;
    }

    Value run(const Code& code, const Value* args = nullptr, unsigned depth = 0) {
        if (depth > 64) throw Error("Call depth exceeded");
        std::vector<Value> stack;
        for (const auto& op : code) {
            if (++budget > 100000) throw Error("Instruction limit exceeded");
            const auto& key = op.code;
            if (key == "#") stack.push_back(op.operand);
            else if (key == "$") stack.push_back(args[std::get<Int>(op.operand)]);
            else if (key == "~") {
                auto& a = stack.back();
                if (auto x = std::get_if<Int>(&a)) a = static_cast<Int>(-int64_t(*x));
                else if (auto f = std::get_if<float>(&a)) a = -*f;
                else a = -std::get<double>(a);
            } else if (key == "+" || key == "-" || key == "*" || key == "/" || key == "%") {
                auto b = std::move(stack.back());
                stack.pop_back();
                stack.back() = binary(key, stack.back(), b);
            } else if (callbacks.count(key) || functions.count(key)) {
                size_t arity = std::get<Int>(op.operand);
                size_t base = stack.size() - arity;
                const Value* values = arity ? &stack[base] : nullptr;
                auto result = callbacks.count(key) ? invoke(key, callbacks.at(key), values)
                                                   : run(functions.at(key).body, values, depth + 1);
                stack.resize(base);
                stack.push_back(std::move(result));
            } else stack.push_back(globals.at(key).value);
            if (auto text = std::get_if<std::string>(&stack.back())) {
                stringBytes += text->size();
                if (stringBytes > 4 * 1024 * 1024) throw Error("String budget exceeded");
            }
        }
        return std::move(stack.back());
    }
};

class Parser {
    State& state;
    std::vector<Token> tokens;
    size_t pos = 0;
    std::map<std::string, Int> parameters;
    std::string parameterTypes;

    const Token& current() const { return tokens.at(pos); }
    bool take(const std::string& text) {
        if (current().type == TokenType::STRING_LITERAL || current().value != text) return false;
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
    char type(bool allowUnit = false) {
        if (take("Int")) return 'i';
        if (take("Float")) return 'f';
        if (take("Double")) return 'd';
        if (take("Boolean")) return 'b';
        if (take("String")) return 's';
        if (allowUnit && take("Unit")) return 'v';
        throw Error("Expected scalar type");
    }
    char atom(Code& code, unsigned depth) {
        if (depth > 64) throw Error("Expression too deep");
        if (take("-")) {
            char t = atom(code, depth + 1);
            if (t != 'i' && t != 'f' && t != 'd') throw Error("Expected number");
            code.push_back({"~"});
            return t;
        }
        if (take("(")) {
            char t = expression(code, depth + 1);
            expect(")");
            return t;
        }
        const auto& token = current();
        if (token.type == TokenType::INTEGER_LITERAL) code.push_back({"#", parseInt(token.value)});
        else if (token.type == TokenType::FLOAT_LITERAL) code.push_back({"#", std::strtof(token.value.c_str(), nullptr)});
        else if (token.type == TokenType::EXPONENTIAL_LITERAL) code.push_back({"#", std::strtod(token.value.c_str(), nullptr)});
        else if (token.type == TokenType::BOOLEAN_LITERAL) code.push_back({"#", token.value == "true"});
        else if (token.type == TokenType::STRING_LITERAL) {
            if (token.value.size() > 65520 || token.value.find(char(0)) != std::string::npos) throw Error("Invalid String");
            code.push_back({"#", token.value});
        } else {
            auto id = identifier();
            if (take("(")) {
                if (parameters.count(id) || (!state.callbacks.count(id) && !state.functions.count(id)))
                    throw Error("Unknown or forbidden function: " + id);
                const auto& signature = state.callbacks.count(id) ? state.callbacks.at(id).signature
                                                                 : state.functions.at(id).signature;
                size_t arity = 0;
                if (!take(")")) {
                    do {
                        if (++arity >= signature.size()) throw Error("Incorrect argument count");
                        if (expression(code, depth + 1) != signature[arity]) throw Error("Incorrect argument type");
                    } while (take(","));
                    expect(")");
                }
                if (arity + 1 != signature.size()) throw Error("Incorrect argument count");
                code.push_back({id, static_cast<Int>(arity)});
                return signature.front();
            }
            if (parameters.count(id)) {
                auto index = parameters.at(id);
                code.push_back({"$", index});
                return parameterTypes[index];
            }
            if (!state.globals.count(id)) throw Error("Unknown variable: " + id);
            code.push_back({id});
            return kind(state.globals.at(id).value);
        }
        ++pos;
        return kind(code.back().operand);
    }
    char expression(Code& code, unsigned depth = 0, int min = 1) {
        char t = atom(code, depth);
        while (current().type == TokenType::OPERATOR) {
            auto op = current().value;
            int priority = op == "+" || op == "-" ? 1 : op == "*" || op == "/" || op == "%" ? 2 : 0;
            if (priority < min) break;
            ++pos;
            if (expression(code, depth + 1, priority + 1) != t || t == 'v' || t == 'b' ||
                (t == 's' && op != "+") || (op == "%" && t != 'i')) throw Error("Invalid operands");
            code.push_back({op});
        }
        return t;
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
                    parameterTypes.push_back(type());
                } while (take(","));
                expect(")");
            }
            expect(":");
            char result = type(true);
            bool block = take("{");
            expect(block ? "return" : "=");
            Code code;
            if (expression(code) != result) throw Error("Incorrect return type");
            if (block) {
                take(";");
                expect("}");
            }
            state.functions.emplace(name, Function{result + parameterTypes, std::move(code)});
            parameters.clear();
            parameterTypes.clear();
            return;
        }
        bool writable = take("var");
        bool declaration = writable || take("val");
        if (!declaration && current().type == TokenType::IDENTIFIER &&
            tokens.at(pos+1).type == TokenType::OPERATOR && tokens.at(pos+1).value == "(") {
            Code code;
            expression(code);
            state.run(code);
            return;
        }
        auto id = identifier();
        char expected = 0;
        if (declaration) {
            state.checkNew(id);
            if (take(":")) expected = type();
        } else {
            if (!state.globals.count(id) || !state.globals.at(id).writable) throw Error("Expected writable variable");
            expected = kind(state.globals.at(id).value);
        }
        expect("=");
        Code code;
        char actual = expression(code);
        if (actual == 'v' || (expected && actual != expected)) throw Error("Incorrect variable type");
        state.globals[id] = {state.run(code), writable || !declaration};
    }

public:
    Parser(State& s, const std::string& source) : state(s), tokens(Lexer(source).tokenize()) {
        tokens.erase(std::remove_if(tokens.begin(), tokens.end(), [](const Token& t) {
            return t.type == TokenType::COMMENT;
        }), tokens.end());
        tess_script::lowerMembers(tokens, [&](const std::string& name) { return state.callbacks.count(name) != 0; });
        for (const auto& token : tokens) {
            if (token.type != TokenType::INTEGER_LITERAL && token.type != TokenType::IDENTIFIER &&
                token.type != TokenType::KEYWORD && token.type != TokenType::OPERATOR &&
                token.type != TokenType::BOOLEAN_LITERAL && token.type != TokenType::STRING_LITERAL &&
                token.type != TokenType::FLOAT_LITERAL && token.type != TokenType::EXPONENTIAL_LITERAL &&
                token.type != TokenType::END_OF_FILE) throw Error("Unsupported token in isolated script");
        }
        state.calls = state.budget = 0;
        state.stringBytes = 0;
    }

    std::string process(char command, const std::string& signature = "ii") {
        if (command == 'V' || command == 'Q') {
            Code code;
            char t = expression(code);
            if (current().type != TokenType::END_OF_FILE) throw Error("Expected a single expression");
            if (command == 'V' && t != 'i') throw Error("Expected an Int expression");
            auto value = state.run(code);
            if (command == 'V') return "V" + std::to_string(std::get<Int>(value));
            return "W" + tess_script::encode(value);
        }
        if (command == 'B' || command == 'T') {
            auto id = identifier();
            state.checkNew(id);
            if (current().type != TokenType::END_OF_FILE) throw Error("Invalid callback name");
            if (signature.empty() || signature.size() > 33 || signature.find_first_not_of("ifdbsv") != std::string::npos ||
                signature.find('v', 1) != std::string::npos) throw Error("Invalid callback signature");
            state.callbacks.emplace(id, Callback{signature, command == 'B'});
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
                if ((command == 'B' || command == 'T') && level == 3) throw Error("Host functions disabled");
                if (command == 'T') {
                    auto split = request.find(' ');
                    if (split == std::string::npos) throw Error("Missing callback signature");
                    sendFrame(Parser(state, request.substr(1, split-1)).process(command, request.substr(split+1)));
                } else if (command == 'X') {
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
