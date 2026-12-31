#pragma once
#include <map>
#include <set>
#include <string>
#include <vector>

namespace cact::opt
{
using Inst = std::vector<std::string>;
using Code = std::vector<Inst>;
struct Plan
{
    std::map<std::string, int> regs;
    std::set<std::string> noZero;
    std::map<std::string, int> bases;
};
Plan analyze(Code &code, int level, const std::set<std::string> &globalArrays);
} // namespace cact::opt
