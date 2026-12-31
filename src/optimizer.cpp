#include "optimizer.h"
#include <algorithm>
#include <limits>
#include <tuple>

namespace cact::opt
{
namespace
{
using namespace std;
using Names = set<string>;

bool terminator(const string &op)
{
    return op == "jump" || op == "jz" || op == "jnz" || op == "ret";
}
bool declaration(const string &op)
{
    return op == "alloc" || op == "const" || op == "param";
}
struct Block
{
    size_t begin, end;
    vector<size_t> successors;
    Names use, def, in, out;
    bool reachable = false;
};
vector<Block> graph(const Code &code)
{
    vector<Block> blocks;
    map<string, size_t> targets;
    for (size_t i = 0; i < code.size(); ++i)
    {
        if (!i || code[i][0] == "label" || terminator(code[i - 1][0]))
        {
            blocks.emplace_back();
            blocks.back().begin = i;
        }
        if (code[i][0] == "label")
            targets[code[i][1]] = blocks.size() - 1;
        blocks.back().end = i + 1;
    }
    for (size_t j = 0; j < blocks.size(); ++j)
    {
        auto &b = blocks[j];
        const auto &last = code[b.end - 1];
        auto op = last[0];
        if (terminator(op) && op != "ret")
            b.successors.push_back(targets.at(last[1]));
        if (op != "ret" && op != "jump" && j + 1 < blocks.size())
            b.successors.push_back(j + 1);
    }
    if (blocks.empty())
        return blocks;
    vector<size_t> work{0};
    while (!work.empty())
    {
        auto &b = blocks[work.back()];
        work.pop_back();
        if (b.reachable)
            continue;
        b.reachable = true;
        work.insert(work.end(), b.successors.begin(), b.successors.end());
    }
    return blocks;
}

// Reuse a saved scalar expression only while its operands and the
// destination retain their versions. Never cache indirect memory reads.
void simplify(Code &code, const Names &locals)
{
    Code out;
    for (const auto &b : graph(code))
    {
        if (!b.reachable)
            continue;
        map<Code, pair<string, size_t>> available;
        map<string, size_t> version;
        const auto start = out.size();
        auto leaf = [&](Inst i) -> Inst {
            if (i[0] == "push")
                return i;
            if (i[0] != "read" || !locals.count(i[1]))
                return {};
            i.push_back(to_string(version[i[1]]));
            return i;
        };
        for (size_t j = b.begin; j < b.end; ++j)
        {
            auto &i = code[j];
            const auto &op = i[0];
            if (op == "call" || op == "store")
                available.clear();
            if (op == "write" && locals.count(i[1]) && out.size() >= start + 3 && out.back()[0] == "binary")
            {
                auto left = leaf(out[out.size() - 3]), right = leaf(out[out.size() - 2]);
                if (!left.empty() && !right.empty())
                {
                    Code key{left, right, out.back()};
                    auto found = available.find(key);
                    if (found != available.end())
                    {
                        const auto &[slot, v] = found->second;
                        if (version[slot] == v)
                        {
                            out.resize(out.size() - 3);
                            out.push_back({"read", slot});
                        }
                    }
                    available[key] = {i[1], version[i[1]] + 1};
                }
            }
            if (declaration(op) || op == "init" || op == "write")
                ++version[i[1]];
            out.push_back(i);
        }
    }
    code = move(out);
}
struct Interval
{
    size_t first = numeric_limits<size_t>::max(), last = 0, weight = 0;
    string id;
    void touch(const string &slot, size_t pos, size_t cost)
    {
        first = min(first, pos);
        last = max(last, pos);
        weight += cost;
        id = slot;
    }
};
} // namespace

Plan analyze(Code &code, int level, const set<string> &globalArrays)
{
    Plan plan;
    Names locals;
    for (const auto &i : code)
        if (declaration(i[0]) && i.size() == 3)
            locals.insert(i[1]);
    simplify(code, locals);
    auto blocks = graph(code);
    auto local = [&](const Inst &i) {
        return (i[0] == "read" || i[0] == "write" || i[0] == "init" || declaration(i[0])) && locals.count(i[1]);
    };
    for (auto &b : blocks)
    {
        for (size_t j = b.begin; j < b.end; ++j)
        {
            const auto &i = code[j];
            if (!local(i))
                continue;
            if (i[0] != "read")
                b.def.insert(i[1]);
            else if (!b.def.count(i[1]))
                b.use.insert(i[1]);
        }
    }
    // Back edges require a fixed point. OUT is the union over successors.
    bool changed;
    do
    {
        changed = false;
        for (size_t j = blocks.size(); j-- > 0;)
        {
            auto &b = blocks[j];
            Names in = b.use;
            for (auto next : b.successors)
            {
                const auto &live = blocks[next].in;
                b.out.insert(live.begin(), live.end());
            }
            for (auto &v : b.out)
                if (!b.def.count(v))
                    in.insert(v);
            if (in != b.in)
            {
                b.in = move(in);
                changed = true;
            }
        }
    } while (changed);

    // Eliminate dead stores, not the possibly effectful RHS. Keep declarations
    // for ABI position and layout even when their initial value is dead.
    for (const auto &b : blocks)
    {
        Names live = b.out;
        for (size_t j = b.end; j-- > b.begin;)
        {
            auto &i = code[j];
            if (!local(i))
                continue;
            if (i[0] == "read")
                live.insert(i[1]);
            else if (!live.erase(i[1]))
            {
                if (declaration(i[0]))
                    plan.noZero.insert(i[1]);
                else
                    i = {"drop"};
            }
        }
    }
    if (level < 2)
        return plan;
    vector<int> loops(blocks.size() + 1);
    for (size_t j = 0; j < blocks.size(); ++j)
        for (auto next : blocks[j].successors)
            if (next <= j)
            {
                ++loops[next];
                --loops[j + 1];
            }
    map<string, Interval> ranges;
    map<string, int> baseUses;
    int depth = 0;
    for (size_t k = 0; k < blocks.size(); ++k)
    {
        const auto &b = blocks[k];
        depth += loops[k];
        for (auto &v : b.in)
            ranges[v].touch(v, b.begin, 0);
        for (auto &v : b.out)
            ranges[v].touch(v, b.end - 1, 0);
        for (size_t j = b.begin; j < b.end; ++j)
        {
            const auto &i = code[j];
            if (depth && i[0] == "ref" && globalArrays.count(i[1]))
                ++baseUses[i[1]];
            if (!local(i) || (declaration(i[0]) && plan.noZero.count(i[1])))
                continue;
            ranges[i[1]].touch(i[1], j, depth ? 8 : 1);
        }
    }
    vector<Interval> sorted;
    for (auto &[id, r] : ranges)
        if (r.weight >= 2)
            sorted.push_back(r);
    sort(sorted.begin(), sorted.end(), [](auto &a, auto &b) { return tie(a.first, a.last) < tie(b.first, b.last); });
    // Linear scan over conservative whole-slot intervals. A displaced slot
    // stays in its frame home for the entire function, including loop edges.
    set<int> free{7, 8, 9, 10, 11};
    map<int, Interval> active;
    for (const auto &r : sorted)
    {
        for (auto it = active.begin(); it != active.end();)
        {
            if (it->second.last < r.first)
            {
                free.insert(it->first);
                it = active.erase(it);
            }
            else
                ++it;
        }
        int reg;
        if (!free.empty())
        {
            reg = *free.begin();
            free.erase(reg);
        }
        else
        {
            auto victim = min_element(active.begin(), active.end(),
                                      [](auto &a, auto &b) { return a.second.weight < b.second.weight; });
            if (victim->second.weight >= r.weight)
                continue;
            reg = victim->first;
            plan.regs.erase(victim->second.id);
        }
        active[reg] = r;
        plan.regs[r.id] = reg;
    }
    // A global object's address is invariant even across calls. Only dedicate
    // registers unused by any interval, and never hoist an element load.
    set<int> spare{7, 8, 9, 10, 11};
    for (const auto &entry : plan.regs)
        spare.erase(entry.second);
    while (!spare.empty() && !baseUses.empty())
    {
        auto it = max_element(baseUses.begin(), baseUses.end(), [](auto &a, auto &b) { return a.second < b.second; });
        plan.bases[it->first] = *spare.begin();
        spare.erase(spare.begin());
        baseUses.erase(it);
    }
    return plan;
}
} // namespace cact::opt
