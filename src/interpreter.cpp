#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <type_traits>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace {
using Scalar = std::variant<std::int32_t, float, double, char, bool>;
struct Object {
    std::vector<std::size_t> dimensions;
    std::vector<Scalar> values;
};
struct Address {
    std::shared_ptr<Object> object;
    std::size_t depth = 0;
    std::size_t offset = 0;
};
using Value = std::variant<Scalar, Address>;
using Slots = std::map<std::size_t, Value>;
struct Instruction { std::string op; std::vector<std::string> args; };
struct Code {
    std::vector<std::size_t> parameters;
    std::vector<Instruction> instructions;
    std::map<std::string, std::size_t> labels;
};

[[noreturn]] void error(const std::string &message) { throw std::runtime_error(message); }
std::size_t indexOf(const std::string &text) {
    if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos)
        error("expected unsigned integer");
    auto value = std::stoull(text);
    if (value > std::numeric_limits<std::size_t>::max()) error("size out of range");
    return static_cast<std::size_t>(value);
}

std::int32_t checkedInt(std::int64_t value) {
    if (value < INT32_MIN || value > INT32_MAX) error("integer overflow");
    return static_cast<std::int32_t>(value);
}

Scalar parseScalar(const std::string &type, const std::string &text) {
    std::size_t used = 0;
    Scalar result;
    if (type == "int") result = checkedInt(std::stoll(text, &used));
    else if (type == "float" || type == "double") {
        char *end = nullptr;
        if (type == "float") result = std::strtof(text.c_str(), &end);
        else result = std::strtod(text.c_str(), &end);
        used = static_cast<std::size_t>(end - text.c_str());
        if (used == 0 || !std::visit([](auto value) { return std::isfinite(value); }, result))
            error("invalid floating-point literal");
    }
    else if (type == "char") {
        const auto n = std::stoll(text, &used);
        if (n < 0 || n > 127) error("character outside ASCII");
        result = static_cast<char>(n);
    } else if (type == "bool") {
        if (text != "0" && text != "1") error("invalid bool");
        return text == "1";
    } else error("unknown scalar type " + type);
    if (used != text.size()) error("malformed literal");
    return result;
}

template<class T>
Scalar checkedFloat(T value) {
    if (!std::isfinite(value)) error("floating-point overflow");
    return value;
}

template<class T>
Scalar arithmetic(const std::string &op, T left, T right) {
    if (op == "==") return left == right;
    if (op == "!=") return left != right;
    if (op == "<") return left < right;
    if (op == ">") return left > right;
    if (op == "<=") return left <= right;
    if (op == ">=") return left >= right;
    if ((op == "/" || op == "%") && right == 0) error("division by zero");
    if constexpr (std::is_same_v<T, std::int32_t>) {
        const auto a = static_cast<std::int64_t>(left);
        const auto b = static_cast<std::int64_t>(right);
        if (op == "+") return checkedInt(a + b);
        if (op == "-") return checkedInt(a - b);
        if (op == "*") return checkedInt(a * b);
        if (op == "/") return checkedInt(a / b);
        if (op == "%") return checkedInt(a % b);
    } else {
        if (op == "+") return checkedFloat<T>(left + right);
        if (op == "-") return checkedFloat<T>(left - right);
        if (op == "*") return checkedFloat<T>(left * right);
        if (op == "/") return checkedFloat<T>(left / right);
    }
    error("invalid binary operator");
}

class Machine {
    Code globals;
    Slots globalSlots;
    std::map<std::string, Code> functions;
    std::size_t depth = 0;

    static void validate(const Instruction &instruction) {
        static const std::map<std::string, std::size_t> arities{
            {"alloc", 2}, {"push", 2}, {"ref", 1}, {"index", 0}, {"load", 0},
            {"store", 0}, {"init", 2}, {"drop", 0}, {"unary", 1}, {"binary", 1},
            {"jump", 1}, {"jz", 1}, {"jnz", 1}, {"call", 2}, {"ret", 1}};
        auto it = arities.find(instruction.op);
        if (it == arities.end() ||
            (instruction.op == "alloc" ? instruction.args.size() < 2
                                       : instruction.args.size() != it->second))
            error("invalid instruction " + instruction.op);
    }

    std::optional<Value> builtin(const std::string &name, const std::vector<Value> &args) {
        static const std::map<std::string, std::size_t> types{
            {"int", 0}, {"float", 1}, {"double", 2}, {"char", 3}, {"bool", 4}};
        auto split = name.find('_');
        auto prefix = name.substr(0, split);
        auto type = split == std::string::npos ? "" : name.substr(split + 1);
        if (!types.count(type)) error("unknown function " + name);
        if (prefix == "get" && args.empty()) {
            if (type == "char") {
                char input;
                if (!std::cin.get(input)) error("invalid input for " + name);
                if (static_cast<unsigned char>(input) > 127) error("character outside ASCII");
                return Scalar{input};
            }
            std::string input;
            if (!(std::cin >> input)) error("invalid input for " + name);
            if (type == "bool" && (input == "true" || input == "false"))
                return Scalar{input == "true"};
            return parseScalar(type, input);
        }
        if (prefix == "print" && args.size() == 1) {
            const auto &value = std::get<Scalar>(args.front());
            if (value.index() != types.at(type)) error("builtin argument type mismatch");
            std::visit([](auto x) {
                if constexpr (std::is_same_v<decltype(x), bool>) std::cout << (x ? "true" : "false");
                else std::cout << x;
            }, value);
            std::cout << '\n';
            return {};
        }
        error("invalid builtin call " + name);
    }

    std::optional<Value> call(const std::string &name, const std::vector<Value> &args) {
        auto found = functions.find(name);
        if (found == functions.end()) return builtin(name, args);
        const auto &fn = found->second;
        if (args.size() != fn.parameters.size()) error("incorrect function arity");
        if (depth >= 512) error("call depth limit exceeded");
        ++depth;
        Slots locals;
        for (std::size_t i = 0; i < args.size(); ++i) {
            if (const auto *value = std::get_if<Scalar>(&args[i])) {
                auto cell = std::make_shared<Object>();
                cell->values.push_back(*value);
                locals.emplace(fn.parameters[i], Address{cell});
            } else locals.emplace(fn.parameters[i], args[i]);
        }
        auto result = execute(fn, locals);
        --depth;
        return result;
    }

    std::optional<Value> execute(const Code &code, Slots &locals) {
        std::vector<Value> stack;
        auto pop = [&]() {
            if (stack.empty()) error("IR stack underflow");
            auto value = std::move(stack.back());
            stack.pop_back();
            return value;
        };
        auto slot = [&](std::size_t id) -> const Value & {
            auto found = locals.find(id);
            if (found != locals.end()) return found->second;
            return globalSlots.at(id);
        };
        for (std::size_t ip = 0; ip < code.instructions.size();) {
            const auto &ins = code.instructions[ip++];
            const auto &op = ins.op;
            const auto &a = ins.args;
            if (op == "push") stack.emplace_back(parseScalar(a[0], a[1]));
            else if (op == "alloc") {
                auto object = std::make_shared<Object>();
                std::size_t size = 1;
                for (std::size_t i = 2; i < a.size(); ++i) {
                    auto dimension = indexOf(a[i]);
                    if (!dimension || dimension > object->values.max_size() / size)
                        error("invalid array size");
                    size *= dimension;
                    object->dimensions.push_back(dimension);
                }
                object->values.assign(size, parseScalar(a[1], "0"));
                locals[indexOf(a[0])] = Address{object};
            } else if (op == "ref") {
                const auto &value = slot(indexOf(a[0]));
                if (auto address = std::get_if<Address>(&value)) stack.emplace_back(*address);
                else error("internal parameter storage error");
            } else if (op == "index") {
                auto i = std::get<std::int32_t>(std::get<Scalar>(pop()));
                auto address = std::get<Address>(pop());
                const auto &dims = address.object->dimensions;
                if (address.depth >= dims.size() || i < 0 ||
                    static_cast<std::size_t>(i) >= dims[address.depth])
                    error("array index out of bounds");
                ++address.depth;
                std::size_t stride = 1;
                for (auto j = address.depth; j < dims.size(); ++j) stride *= dims[j];
                address.offset += static_cast<std::size_t>(i) * stride;
                stack.emplace_back(address);
            } else if (op == "load") {
                auto address = std::get<Address>(pop());
                if (address.depth != address.object->dimensions.size()) error("load requires scalar");
                stack.emplace_back(address.object->values.at(address.offset));
            } else if (op == "store" || op == "init") {
                auto value = std::get<Scalar>(pop());
                auto address = op == "store" ? std::get<Address>(pop())
                                              : std::get<Address>(slot(indexOf(a[0])));
                if (op == "init") address.offset += indexOf(a[1]);
                else if (address.depth != address.object->dimensions.size()) error("store requires scalar");
                auto &cell = address.object->values.at(address.offset);
                if (cell.index() != value.index()) error("store type mismatch");
                cell = value;
            } else if (op == "drop") pop();
            else if (op == "unary") {
                auto value = std::get<Scalar>(pop());
                if (a[0] == "!") stack.emplace_back(Scalar{!std::get<bool>(value)});
                else if (a[0] == "+") stack.emplace_back(value);
                else if (a[0] == "-") {
                    stack.emplace_back(std::visit([](auto x) -> Scalar {
                        using T = decltype(x);
                        if constexpr (std::is_same_v<T, std::int32_t>)
                            return checkedInt(-static_cast<std::int64_t>(x));
                        else if constexpr (std::is_floating_point_v<T>)
                            return checkedFloat<T>(-x);
                        else error("unary minus requires numeric operand");
                    }, value));
                } else error("invalid unary operator");
            } else if (op == "binary") {
                auto right = std::get<Scalar>(pop());
                auto left = std::get<Scalar>(pop());
                stack.emplace_back(binary(a[0], left, right));
            } else if (op == "jump") ip = code.labels.at(a[0]);
            else if (op == "jz" || op == "jnz") {
                if (std::get<bool>(std::get<Scalar>(pop())) == (op == "jnz"))
                    ip = code.labels.at(a[0]);
            } else if (op == "call") {
                const auto count = indexOf(a[1]);
                if (count > stack.size()) error("IR stack underflow in call");
                std::vector<Value> args(stack.end() - count, stack.end());
                stack.resize(stack.size() - count);
                if (auto result = call(a[0], args)) stack.push_back(std::move(*result));
            } else if (op == "ret") {
                if (a[0] == "0") return {};
                if (a[0] == "1") return pop();
                error("invalid return operand");
            }
        }
        if (&code != &globals) error("function reached end without return");
        return {};
    }

    static Scalar binary(const std::string &op, const Scalar &left, const Scalar &right) {
        if (left.index() != right.index()) error("arithmetic type mismatch");
        return std::visit([&](auto value) -> Scalar {
            using T = decltype(value);
            if constexpr (std::is_same_v<T, bool> || std::is_same_v<T, char>)
                error("arithmetic requires numeric operands");
            else return arithmetic(op, value, std::get<T>(right));
        }, left);
    }

public:
    explicit Machine(std::istream &input) {
        std::string line;
        if (!std::getline(input, line)) error("invalid IR header");
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line != "cact-ir 1") error("invalid IR header");
        Code *section = nullptr;
        bool sawGlobals = false;
        while (std::getline(input, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::istringstream words(line);
            Instruction ins;
            if (!(words >> ins.op)) continue;
            for (std::string word; words >> word;) ins.args.push_back(word);
            if (ins.op == "globals" || ins.op == "func") {
                if (section) error("nested IR section");
                if (ins.op == "globals") {
                    if (sawGlobals || !ins.args.empty()) error("invalid globals section");
                    sawGlobals = true;
                    section = &globals;
                } else {
                    if (!sawGlobals || ins.args.empty()) error("invalid function header");
                    auto entry = functions.emplace(ins.args[0], Code{});
                    if (!entry.second) error("duplicate function");
                    section = &entry.first->second;
                    for (std::size_t i = 1; i < ins.args.size(); ++i)
                        section->parameters.push_back(indexOf(ins.args[i]));
                }
            } else if (!section) error("instruction outside a section");
            else if (ins.op == "end") {
                if (!ins.args.empty()) error("invalid end marker");
                for (const auto &instruction : section->instructions)
                    if ((instruction.op == "jump" || instruction.op == "jz" || instruction.op == "jnz") &&
                        !section->labels.count(instruction.args[0])) error("unknown jump label");
                section = nullptr;
            } else if (ins.op == "label") {
                if (ins.args.size() != 1 ||
                    !section->labels.emplace(ins.args[0], section->instructions.size()).second)
                    error("invalid or duplicate label");
            } else {
                validate(ins);
                section->instructions.push_back(std::move(ins));
            }
        }
        if (section || !sawGlobals || !functions.count("main")) error("incomplete IR module");
    }
    int run() {
        execute(globals, globalSlots);
        auto result = call("main", {});
        if (!result) error("missing main result");
        return std::get<std::int32_t>(std::get<Scalar>(*result));
    }
};
}

int main(int argc, char **argv) {
    if (argc != 2) {
        std::cerr << "Usage: interpreter <file.ir>\n";
        return 2;
    }
    try {
        std::ifstream input(argv[1], std::ios::binary);
        if (!input) error("cannot open IR file");
        return Machine(input).run();
    } catch (const std::exception &e) {
        std::cerr << "IR execution failed: " << e.what() << '\n';
        return 2;
    }
}
