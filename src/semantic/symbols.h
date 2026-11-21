#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace cact {
enum class BaseType { Invalid, Void, Int, Float, Double, Char, Bool };

// nullopt is reserved for the omitted outer dimension of an array parameter.
struct Type {
    BaseType base = BaseType::Invalid;
    std::vector<std::optional<std::size_t>> dimensions;
    bool isConst = false;

    bool isScalar() const { return dimensions.empty(); }
    bool valid(bool parameter = false) const {
        if (base == BaseType::Invalid || (base == BaseType::Void && !isScalar())) return false;
        for (std::size_t i = 0; i < dimensions.size(); ++i) {
            if (!dimensions[i]) { if (!parameter || i != 0) return false; }
            else if (*dimensions[i] == 0) return false;
        }
        return true;
    }
    // const is a property of the declaration, not a distinct value type.
    bool sameValueType(const Type &other) const {
        return base == other.base && dimensions == other.dimensions;
    }
    bool acceptsArgument(const Type &actual) const {
        if (base != actual.base || dimensions.size() != actual.dimensions.size()) return false;
        for (std::size_t i = 0; i < dimensions.size(); ++i)
            if (dimensions[i] && dimensions[i] != actual.dimensions[i]) return false;
        return true;
    }
};

struct Symbol { std::string name; Type type; std::size_t slot = 0; };
struct Function { std::string name; Type result; std::vector<Type> parameters; };

// Lexically nested variable scopes; function names occupy a separate namespace.
class SymbolTable {
    std::vector<std::map<std::string, Symbol>> scopes_{1};
public:
    void enterScope() { scopes_.emplace_back(); }
    bool leaveScope() {
        if (scopes_.size() == 1) return false;
        scopes_.pop_back();
        return true;
    }
    std::size_t depth() const { return scopes_.size(); }
    bool declare(Symbol symbol) {
        if (symbol.name.empty() || !symbol.type.valid(true) || symbol.type.base == BaseType::Void)
            return false;
        auto name = symbol.name;
        return scopes_.back().emplace(std::move(name), std::move(symbol)).second;
    }
    const Symbol *lookup(const std::string &name) const {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
            auto found = it->find(name);
            if (found != it->end()) return &found->second;
        }
        return nullptr;
    }
};

class FunctionTable {
    std::map<std::string, Function> functions_;
public:
    bool declare(Function function) {
        if (function.name.empty() || !function.result.valid() || !function.result.isScalar()) return false;
        for (const auto &p : function.parameters)
            if (!p.valid(true) || p.base == BaseType::Void) return false;
        auto name = function.name;
        return functions_.emplace(std::move(name), std::move(function)).second;
    }
    const Function *lookup(const std::string &name) const {
        auto it = functions_.find(name);
        return it == functions_.end() ? nullptr : &it->second;
    }
};
} // namespace cact
