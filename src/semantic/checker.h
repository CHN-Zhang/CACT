#pragma once

#include "CACTParser.h"
#include <stdexcept>
#include <string>
#include <vector>

namespace cact {
class SemanticError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

std::vector<std::string> compileUnit(CACTParser::CompUnitContext *unit, bool typed = false);
}
