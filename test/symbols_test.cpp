#include "semantic/symbols.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
using namespace cact;
int main() {
    Type integer{BaseType::Int, {}, false};
    Type constant{BaseType::Int, {}, true};
    Type array{BaseType::Int, {2, 3}, false};
    Type parameter{BaseType::Int, {std::nullopt, 3}, false};
    assert(integer.valid() && integer.sameValueType(constant));
    assert(parameter.valid(true) && !parameter.valid());
    assert(parameter.acceptsArgument(array));
    assert(!parameter.acceptsArgument(Type{BaseType::Int, {2, 4}, false}));
    assert(!(Type{BaseType::Int, {2, std::nullopt}, false}.valid(true)));
    SymbolTable symbols;
    assert(symbols.declare({"x", integer}));
    assert(!symbols.declare({"x", constant}));
    symbols.enterScope();
    assert(symbols.declare({"x", constant}));
    assert(symbols.lookup("x")->type.isConst);
    assert(symbols.leaveScope() && !symbols.lookup("x")->type.isConst);
    assert(!symbols.leaveScope() && symbols.depth() == 1);
    FunctionTable functions;
    assert(functions.declare({"x", integer, {parameter}}));
    assert(functions.lookup("x") && symbols.lookup("x"));
    assert(!functions.declare({"x", integer, {}}));
    assert(!functions.lookup("unknown"));
}
