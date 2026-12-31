#include "semantic/checker.h"
#include "semantic/symbols.h"
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <stdexcept>

namespace cact {
namespace {
using P = CACTParser;
using Node = antlr4::tree::ParseTree;
using Context = antlr4::ParserRuleContext;
using Terminal = antlr4::tree::TerminalNode;

Type scalar(BaseType base) { return {base, {}, false}; }
bool numeric(BaseType base) {
    return base == BaseType::Int || base == BaseType::Float || base == BaseType::Double;
}
std::string name(BaseType base) {
    switch (base) {
        case BaseType::Int: return "int";
        case BaseType::Float: return "float";
        case BaseType::Double: return "double";
        case BaseType::Char: return "char";
        case BaseType::Bool: return "bool";
        case BaseType::Void: return "void";
        default: throw std::logic_error("invalid type");
    }
}
BaseType baseOf(const std::string &text) {
    for (auto base : {BaseType::Int, BaseType::Float, BaseType::Double, BaseType::Bool,
                      BaseType::Char, BaseType::Void})
        if (name(base) == text) return base;
    throw std::logic_error("unrecognized type");
}
[[noreturn]] void fail(Context *ctx, const std::string &message) {
    auto *token = ctx->getStart();
    throw SemanticError(std::to_string(token->getLine()) + ':' +
        std::to_string(token->getCharPositionInLine() + 1) + ": " + message);
}

struct Literal { BaseType base; std::string value; };
Literal literal(Context *ctx, bool negate = false) {
    auto text = ctx->getText();
    if (!text.empty() && (text.front() == '+' || text.front() == '-')) {
        negate = text.front() == '-';
        text.erase(0, 1);
    }
    if (text == "true" || text == "false")
        return {BaseType::Bool, text == "true" ? "1" : "0"};
    if (text.front() == '\'') {
        int value = static_cast<unsigned char>(text.at(1));
        if (value == '\\') {
            switch (text.at(2)) {
                case 'n': value = '\n'; break;
                case 't': value = '\t'; break;
                case '0': value = 0; break;
                default: value = text.at(2); break;
            }
        }
        return {BaseType::Char, std::to_string(value)};
    }
    const bool hex = text.rfind("0x", 0) == 0 || text.rfind("0X", 0) == 0;
    try {
        if (!hex && text.find_first_of(".eE") != std::string::npos) {
            const bool single = text.back() == 'f' || text.back() == 'F';
            if (single) text.pop_back();
            if (negate) text.insert(0, "-");
            char *end = nullptr;
            const double value = single ? static_cast<double>(std::strtof(text.c_str(), &end))
                                        : std::strtod(text.c_str(), &end);
            if (end != text.c_str() + text.size() || !std::isfinite(value))
                fail(ctx, "floating-point literal out of range");
            return {single ? BaseType::Float : BaseType::Double, text};
        }
        auto value = std::stoull(text, nullptr, 0);
        if (value <= (negate ? 2147483648ULL : 2147483647ULL))
            return {BaseType::Int, (negate ? "-" : "") + std::to_string(value)};
    } catch (const std::out_of_range &) {}
    fail(ctx, "numeric literal out of range");
}

class Checker {
    bool typed = false;
    SymbolTable variables;
    FunctionTable functions;
    std::vector<std::string> module{"cact-ir 1"};
    std::vector<std::string> *code = &module;
    std::vector<std::pair<std::size_t, std::size_t>> loops;
    BaseType resultType = BaseType::Void;
    std::size_t nextSlot = 0;
    std::size_t nextLabel = 0;

    void emit(std::string line) { code->push_back(std::move(line)); }
    std::size_t label() { return nextLabel++; }
    void branch(const std::string &op, std::size_t target) {
        emit(op + ' ' + std::to_string(target));
    }
    void push(const Literal &value) { emit("push " + name(value.base) + ' ' + value.value); }

    void requireBool(Context *ctx, const Type &type) {
        if (!type.sameValueType(scalar(BaseType::Bool))) fail(ctx, "expected a bool expression");
    }

    Type address(P::LValContext *ctx) {
        const auto ident = ctx->IDENT()->getText();
        const auto *symbol = variables.lookup(ident);
        if (!symbol) fail(ctx, "undeclared variable " + ident);
        Type type = symbol->type;
        emit("ref " + std::to_string(symbol->slot));
        for (auto *index : ctx->exp()) {
            if (type.isScalar()) fail(ctx, "too many array indices");
            if (!expression(index).sameValueType(scalar(BaseType::Int)))
                fail(index, "array index must be int");
            type.dimensions.erase(type.dimensions.begin());
            emit("index");
        }
        return type;
    }

    Type call(Context *ctx, const std::string &ident, P::FuncRParamsContext *args) {
        const auto *function = functions.lookup(ident);
        if (!function) fail(ctx, "undeclared function " + ident);
        auto actuals = args ? args->exp() : std::vector<P::ExpContext *>{};
        if (actuals.size() != function->parameters.size())
            fail(ctx, "incorrect argument count for " + ident);
        for (std::size_t i = 0; i < actuals.size(); ++i) {
            const auto actual = expression(actuals[i]);
            if (!function->parameters[i].acceptsArgument(actual) ||
                (!actual.isScalar() && actual.isConst && !function->parameters[i].isConst))
                fail(actuals[i], "argument type mismatch for " + ident);
        }
        emit("call " + ident + ' ' + std::to_string(actuals.size()));
        return function->result;
    }

    Type unary(Context *ctx, const std::string &op, Type operand) {
        if (op == "!") requireBool(ctx, operand);
        else if (!operand.isScalar() || !numeric(operand.base))
            fail(ctx, "unary arithmetic requires a numeric scalar");
        emit("unary " + op);
        return scalar(operand.base);
    }

    Type binary(Context *ctx, const std::string &op, Type left, Type right) {
        if (!left.isScalar() || !left.sameValueType(right) || !numeric(left.base))
            fail(ctx, "operator " + op + " requires matching numeric scalar types");
        if (op == "%" && left.base != BaseType::Int) fail(ctx, "remainder requires int operands");
        emit("binary " + op);
        const bool comparison = op == "<" || op == ">" || op == "<=" ||
                                op == ">=" || op == "==" || op == "!=";
        return scalar(comparison ? BaseType::Bool : left.base);
    }

    Type expression(Context *ctx) {
        if (auto *lv = dynamic_cast<P::LValContext *>(ctx)) {
            auto type = address(lv);
            if (type.isScalar()) emit("load");
            return type;
        }
        if (dynamic_cast<P::NumberContext *>(ctx)) {
            auto value = literal(ctx);
            push(value);
            return scalar(value.base);
        }
        if (auto *u = dynamic_cast<P::UnaryExpContext *>(ctx))
            if (u->IDENT()) return call(ctx, u->IDENT()->getText(), u->funcRParams());
        if (auto *u = dynamic_cast<P::CondUnaryExpContext *>(ctx))
            if (u->IDENT()) return call(ctx, u->IDENT()->getText(), u->funcRParams());
        const auto &nodes = ctx->children;
        auto rule = [](Node *node) { return dynamic_cast<Context *>(node); };
        if (nodes.size() == 3 && nodes.front()->getText() == "(")
            return expression(rule(nodes[1]));
        if (nodes.size() == 2) {
            if (nodes[0]->getText() == "-") {
                Node *operand = nodes[1];
                while (!dynamic_cast<P::NumberContext *>(operand) && operand->children.size() == 1)
                    operand = operand->children.front();
                if (auto *number = dynamic_cast<P::NumberContext *>(operand)) {
                    auto value = literal(number, true);
                    if (numeric(value.base)) {
                        push(value);
                        return scalar(value.base);
                    }
                }
            }
            return unary(ctx, nodes[0]->getText(), expression(rule(nodes[1])));
        }
        Type type = expression(rule(nodes.front()));
        for (std::size_t i = 1; i < nodes.size(); i += 2) {
            const auto op = nodes[i]->getText();
            auto *rhs = rule(nodes[i + 1]);
            if (op == "&&" || op == "||") {
                requireBool(ctx, type);
                const auto shortcut = label(), end = label();
                branch(op == "&&" ? "jz" : "jnz", shortcut);
                requireBool(rhs, expression(rhs));
                branch("jump", end);
                branch("label", shortcut);
                push({BaseType::Bool, op == "&&" ? "0" : "1"});
                branch("label", end);
                type = scalar(BaseType::Bool);
            } else {
                auto right = expression(rhs);
                type = binary(ctx, op, type, right);
            }
        }
        return type;
    }

    std::size_t length(Context *ctx, Terminal *token) {
        try {
            auto n = std::stoull(token->getText(), nullptr, 0);
            if (n > 0 && n <= std::numeric_limits<std::int32_t>::max())
                return static_cast<std::size_t>(n);
        } catch (const std::out_of_range &) {}
        fail(ctx, "invalid array dimension");
    }

    std::size_t size(Context *ctx, const Type &type, std::size_t depth) {
        std::size_t count = 1;
        for (std::size_t i = depth; i < type.dimensions.size(); ++i) {
            if (*type.dimensions[i] > std::numeric_limits<std::size_t>::max() / count)
                fail(ctx, "array size overflow");
            count *= *type.dimensions[i];
        }
        return count;
    }

    void initializeScalar(P::ConstInitValContext *ctx, const Symbol &symbol, std::size_t offset) {
        if (!ctx->constant()) fail(ctx, "scalar initializer must be a literal");
        auto value = literal(ctx->constant());
        if (value.base != symbol.type.base) fail(ctx, "initializer type mismatch");
        push(value);
        emit("init " + std::to_string(symbol.slot) + ' ' + std::to_string(offset));
    }

    void initialize(P::ConstInitValContext *ctx, const Symbol &symbol,
                    std::size_t depth, std::size_t offset) {
        if (depth == symbol.type.dimensions.size()) {
            initializeScalar(ctx, symbol, offset);
            return;
        }
        if (ctx->constant()) fail(ctx, "array initializer must be a list");
        auto values = ctx->constInitVal();
        if (values.empty()) return;
        const auto stride = size(ctx, symbol.type, depth + 1);
        const bool flat = depth == 0 && values.front()->constant();
        const auto limit = flat ? size(ctx, symbol.type, 0) : *symbol.type.dimensions[depth];
        if (values.size() > limit) fail(ctx, "too many array initializers");
        for (std::size_t i = 0; i < values.size(); ++i) {
            if (flat) initializeScalar(values[i], symbol, offset + i);
            else initialize(values[i], symbol, depth + 1, offset + i * stride);
        }
    }

    template<class Definition>
    void declaration(Definition *ctx, BaseType base, bool isConst) {
        Symbol symbol{ctx->IDENT()->getText(), {base, {}, isConst}, nextSlot++};
        for (auto *dim : ctx->INT_CONST()) symbol.type.dimensions.push_back(length(ctx, dim));
        size(ctx, symbol.type, 0);
        if (!variables.declare(symbol)) fail(ctx, "duplicate declaration of " + symbol.name);
        std::string line = "alloc " + std::to_string(symbol.slot) + ' ' + name(base);
        for (auto dim : symbol.type.dimensions) line += ' ' + std::to_string(*dim);
        if (typed && isConst) line.replace(0, 5, "const");
        emit(std::move(line));
        if (auto *init = ctx->constInitVal()) initialize(init, symbol, 0, 0);
    }

    void declare(P::DeclContext *ctx) {
        if (auto *c = ctx->constDecl()) {
            const auto base = baseOf(c->bType()->getText());
            for (auto *def : c->constDef()) declaration(def, base, true);
        } else {
            auto *v = ctx->varDecl();
            const auto base = baseOf(v->bType()->getText());
            for (auto *def : v->varDef()) declaration(def, base, false);
        }
    }

    bool block(P::BlockContext *ctx, bool nested) {
        if (nested) variables.enterScope();
        bool returns = false;
        for (auto *item : ctx->blockItem()) {
            if (item->decl()) declare(item->decl());
            else if (statement(item->stmt())) returns = true;
        }
        if (nested) variables.leaveScope();
        return returns;
    }

    bool statement(P::StmtContext *ctx) {
        if (ctx->block()) return block(ctx->block(), true);
        if (ctx->IF()) {
            const auto otherwise = label(), end = label();
            requireBool(ctx->cond(), expression(ctx->cond()));
            branch("jz", otherwise);
            const bool thenReturns = statement(ctx->stmt(0));
            branch("jump", end);
            branch("label", otherwise);
            const bool elseReturns = ctx->ELSE() && statement(ctx->stmt(1));
            branch("label", end);
            return thenReturns && elseReturns;
        }
        if (ctx->WHILE()) {
            const auto start = label(), end = label();
            branch("label", start);
            requireBool(ctx->cond(), expression(ctx->cond()));
            branch("jz", end);
            loops.emplace_back(start, end);
            statement(ctx->stmt(0));
            loops.pop_back();
            branch("jump", start);
            branch("label", end);
        } else if (ctx->BREAK() || ctx->CONTINUE()) {
            if (loops.empty()) fail(ctx, "loop control used outside a loop");
            branch("jump", ctx->BREAK() ? loops.back().second : loops.back().first);
        } else if (ctx->RETURN()) {
            if (ctx->exp()) {
                auto type = expression(ctx->exp());
                if (resultType == BaseType::Void || !type.sameValueType(scalar(resultType)))
                    fail(ctx, "return type mismatch");
                emit("ret 1");
            } else {
                if (resultType != BaseType::Void) fail(ctx, "return value required");
                emit("ret 0");
            }
            return true;
        } else if (ctx->ASSIGN()) {
            auto left = address(ctx->lVal());
            // Only direct scalar assignments can bypass address materialization.
            std::string target;
            if (typed && ctx->lVal()->exp().empty()) {
                target = code->back().substr(4);
                code->pop_back();
            }
            auto right = expression(ctx->exp());
            if (left.isConst || !left.isScalar() || !left.sameValueType(right))
                fail(ctx, "assignment requires a mutable scalar of the same type");
            emit(target.empty() ? "store" : "write " + target);
        } else if (ctx->exp()) {
            if (expression(ctx->exp()).base != BaseType::Void) emit("drop");
        }
        return false;
    }

    Type parameter(P::FuncFParamContext *ctx) {
        Type type = scalar(baseOf(ctx->bType()->getText()));
        const auto dims = ctx->INT_CONST();
        if (ctx->LBRACKET().size() > dims.size()) type.dimensions.emplace_back();
        for (auto *dim : dims) type.dimensions.push_back(length(ctx, dim));
        return type;
    }

    void function(P::FuncDefContext *ctx, std::vector<std::string> &body) {
        Function signature{ctx->IDENT()->getText(), scalar(baseOf(ctx->funcType()->getText())), {}};
        auto params = ctx->funcFParams() ? ctx->funcFParams()->funcFParam() :
                                           std::vector<P::FuncFParamContext *>{};
        for (auto *param : params) signature.parameters.push_back(parameter(param));
        if (!functions.declare(signature)) fail(ctx, "duplicate function " + signature.name);
        if (signature.name == "main" && (signature.result.base != BaseType::Int || !params.empty()))
            fail(ctx, "main must return int and take no parameters");
        code = &body;
        variables.enterScope();
        resultType = signature.result.base;
        std::string header = "func " + signature.name;
        for (std::size_t i = 0; i < params.size(); ++i) {
            const auto id = nextSlot++;
            if (!variables.declare({params[i]->IDENT()->getText(), signature.parameters[i], id}))
                fail(params[i], "duplicate parameter");
            if (!typed) header += ' ' + std::to_string(id);
        }
        if (typed) header += " " + name(resultType);
        emit(std::move(header));
        if (typed) {
            auto id = nextSlot - params.size();
            for (const auto &type : signature.parameters) {
                auto line = "param " + std::to_string(id++) + " " + name(type.base);
                for (auto dim : type.dimensions) line += " " + std::to_string(dim.value_or(0));
                emit(std::move(line));
            }
        }
        const bool returns = block(ctx->block(), false);
        if (!returns && resultType != BaseType::Void) fail(ctx, "function may end without return");
        if (resultType == BaseType::Void) emit("ret 0");
        emit("end");
        variables.leaveScope();
        code = &module;
    }

public:
    std::vector<std::string> run(P::CompUnitContext *unit, bool backend) {
        typed = backend;
        for (auto base : {BaseType::Int, BaseType::Float, BaseType::Double, BaseType::Bool, BaseType::Char}) {
            functions.declare({"get_" + name(base), scalar(base), {}});
            functions.declare({"print_" + name(base), scalar(BaseType::Void), {scalar(base)}});
        }
        emit("globals");
        std::vector<std::string> bodies;
        for (auto *child : unit->children) {
            if (auto *decl = dynamic_cast<P::DeclContext *>(child)) declare(decl);
            else if (auto *fn = dynamic_cast<P::FuncDefContext *>(child)) function(fn, bodies);
        }
        if (!functions.lookup("main")) fail(unit, "missing main function");
        emit("end");
        module.insert(module.end(), bodies.begin(), bodies.end());
        return module;
    }
};
} // namespace

std::vector<std::string> compileUnit(CACTParser::CompUnitContext *unit, bool typed) {
    return Checker{}.run(unit, typed);
}
} // namespace cact
