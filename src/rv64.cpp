#include "rv64.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <sstream>
#include <stdexcept>
using namespace std;
namespace cact
{
namespace
{
using Inst = vector<string>;
using Code = vector<Inst>;
using N = int64_t;
string num(N n)
{
    return to_string(n);
}
bool fp(string t)
{
    return t == "float" || t == "double";
}
N bits(string t, string v)
{
    if (!fp(t))
        return stoll(v);
    if (t == "float")
    {
        float f = strtof(v.c_str(), nullptr);
        int32_t n;
        memcpy(&n, &f, 4);
        return n;
    }
    double d = strtod(v.c_str(), nullptr);
    N n;
    memcpy(&n, &d, 8);
    return n;
}
struct Type
{
    string base;
    vector<N> dims{};
    bool floating() const
    {
        return dims.empty() && fp(base);
    }
    N width() const
    {
        return base == "double" ? 8 : 4;
    }
    N bytes() const
    {
        N n = width();
        for (auto d : dims)
        {
            if (d <= 0 || n > INT64_MAX / d)
                throw runtime_error("object too large");
            n *= d;
        }
        return n;
    }
};
Type typeOf(const Inst &i)
{
    Type t{i[2]};
    for (size_t j = 3; j < i.size(); j++)
        t.dims.push_back(stoll(i[j]));
    return t;
}
struct Slot
{
    Type type;
    N offset = 0;
    bool pointer = false;
    string label{};
};

// Rewrite only adjacent producers. Labels and calls stop all matching.
Code optimize(const Code &src)
{
    Code out;
    for (size_t k = 0; k < src.size(); k++)
    {
        auto i = src[k];
        auto op = i[0];
        if (op != "label" && !out.empty() && (out.back()[0] == "ret" || out.back()[0] == "jump"))
            continue;
        if (op == "jump")
        {
            size_t j = k + 1;
            while (j < src.size() && src[j][0] == "label" && src[j][1] != i[1])
                ++j;
            if (j < src.size() && src[j] == Inst{"label", i[1]})
                continue;
        }
        if (op == "unary" && i[1] == "+")
            continue;
        if (op == "load" && !out.empty() && out.back()[0] == "ref")
        {
            out.back()[0] = "read";
            continue;
        }
        if (op == "binary" && !out.empty() && out.back()[0] == "push" && out.back()[1] == "int")
        {
            N b = stoll(out.back()[2]);
            string x = i[1];
            if (((x == "+" || x == "-") && b == 0) || ((x == "*" || x == "/") && b == 1))
            {
                out.pop_back();
                continue;
            }
            if (out.size() > 1)
            {
                auto &l = out[out.size() - 2];
                if (l[0] == "push" && l[1] == "int")
                {
                    N a = stoll(l[2]), v = INT64_MAX;
                    if (x == "+")
                        v = a + b;
                    if (x == "-")
                        v = a - b;
                    if (x == "*")
                        v = a * b;
                    if (x == "/" && b)
                        v = a / b;
                    if (x == "%" && b)
                        v = a % b;
                    if (v >= INT32_MIN && v <= INT32_MAX)
                    {
                        l[2] = num(v);
                        out.pop_back();
                        continue;
                    }
                }
            }
            if (x == "*" && b > 0 && !(b & (b - 1)))
            {
                out.pop_back();
                i = {"shift", num(__builtin_ctzll(b))};
            }
        }
        out.push_back(move(i));
    }
    return out;
}
struct ABI
{
    int ints = 0, floats = 0;
    N bytes = 0;
    string next(const Type &t)
    {
        if (t.floating() && floats < 8)
            return "fa" + num(floats++);
        if (ints < 8)
            return "a" + num(ints++);
        bytes += 8;
        return "";
    }
};
struct Backend
{
    int level = 0;
    map<string, Slot> slots;
    map<string, string> results;
    ostringstream result, body;
    vector<Type> stack;
    map<string, vector<Type>> incoming;
    N locals = 0, peak = 0, outgoing = 0;
    string epilogue;
    // Delay a register write until the next instruction. An immediate
    // consumer can use the producer directly, even for a call result.
    string pendingReg, pendingSource;
    int used = 0;
    void flush()
    {
        if (!pendingReg.empty())
            body << "\tmv " << pendingReg << ", " << pendingSource << "\n";
        pendingReg.clear();
    }
    void emit(string s)
    {
        flush();
        body << "\t" << s << "\n";
    }
    void addr(string r, string base, N off)
    {
        if (off >= -2048 && off <= 2047)
            emit("addi " + r + ", " + base + ", " + num(off));
        else
        {
            emit("li t2, " + num(off));
            emit("add " + r + ", " + base + ", t2");
        }
    }
    void mem(string op, string r, N off, string base = "s0")
    {
        if (off < -2048 || off > 2047)
        {
            addr("t2", base, off);
            base = "t2";
            off = 0;
        }
        emit(op + " " + r + ", " + num(off) + "(" + base + ")");
    }
    void ref(const Slot &s)
    {
        if (!s.label.empty())
            emit("lla t0, " + s.label);
        else if (s.pointer)
            mem("ld", "t0", s.offset);
        else
            addr("t0", "s0", s.offset);
    }
    // Each live operand occupies one depth. At O2 the first six depths
    // have disjoint live intervals per register, including across calls.
    int regs() const
    {
        return level == 2 ? 6 : 0;
    }
    void temp(size_t depth, string r, bool store)
    {
        N d = depth;
        if (d < regs())
        {
            string reg = "s" + num(d + 1);
            used = max(used, int(d + 1));
            if (store)
            {
                flush();
                pendingReg = reg;
                pendingSource = r;
            }
            else if (pendingReg == reg)
            {
                pendingReg.clear();
                if (r != pendingSource)
                    emit("mv " + r + ", " + pendingSource);
            }
            else
                emit("mv " + r + ", " + reg);
        }
        else
        {
            N bytes = 8 * (d - regs() + 1);
            peak = max(peak, bytes);
            mem(store ? "sd" : "ld", r, -locals - bytes);
        }
    }
    void push(Type t, string r = "t0")
    {
        temp(stack.size(), r, true);
        stack.push_back(t);
    }
    Type pop(string r = "t0")
    {
        auto t = stack.at(stack.size() - 1);
        stack.pop_back();
        temp(stack.size(), r, false);
        return t;
    }
    void toFP(string t, string f, string r)
    {
        emit(string(t == "float" ? "fmv.w.x " : "fmv.d.x ") + f + ", " + r);
    }
    void fromFP(string t, string f)
    {
        emit(string(t == "float" ? "fmv.x.w " : "fmv.x.d ") + "t0, " + f);
    }
    void binary(string x)
    {
        pop("t1");
        auto t = pop();
        static const map<string, string> ar = {{"+", "add"}, {"-", "sub"}, {"*", "mul"}, {"/", "div"}, {"%", "rem"}};
        bool cmp = !ar.count(x), rev = x == ">" || x == "<=";
        if (t.floating())
        {
            string suffix = t.base == "float" ? ".s " : ".d ";
            toFP(t.base, "ft0", "t0");
            toFP(t.base, "ft1", "t1");
            if (!cmp)
            {
                emit("f" + ar.at(x) + suffix + "ft0, ft0, ft1");
                fromFP(t.base, "ft0");
            }
            else
            {
                string ins = (x == "==" || x == "!=") ? "feq" : x.size() == 2 ? "fle" : "flt";
                emit(ins + suffix + "t0, " + ((x == ">" || x == ">=") ? "ft1, ft0" : "ft0, ft1"));
                if (x == "!=")
                    emit("seqz t0, t0");
            }
        }
        else if (!cmp)
            emit(ar.at(x) + "w t0, t0, t1");
        else if (x == "==" || x == "!=")
        {
            emit("xor t0, t0, t1");
            emit(x == "==" ? "seqz t0, t0" : "snez t0, t0");
        }
        else
        {
            emit(rev ? "slt t0, t1, t0" : "slt t0, t0, t1");
            if (x.size() == 2)
                emit("xori t0, t0, 1");
        }
        push(cmp ? Type{"bool"} : t);
    }
    void call(string name, size_t n)
    {
        ABI abi;
        size_t first = stack.size() - n;
        for (size_t j = first; j < stack.size(); j++)
        {
            auto &t = stack[j];
            auto reg = abi.next(t);
            temp(j, "t0", false);
            if (reg.empty())
                mem("sd", "t0", abi.bytes - 8, "sp");
            else if (reg[0] == 'f')
                toFP(t.base, reg, "t0");
            else
                emit("mv " + reg + ", t0");
        }
        outgoing = max(outgoing, abi.bytes);
        stack.resize(first);
        emit("call " + name);
        auto t = results.at(name);
        if (fp(t))
        {
            fromFP(t, "fa0");
            push({t});
        }
        else if (t != "void")
            push({t}, "a0");
    }
    void lower(const Inst &i)
    {
        auto op = i[0];
        string a = i.size() > 1 ? i[1] : "";
        if (op == "param")
            return;
        if (op == "alloc" || op == "const")
        {
            auto &s = slots.at(a);
            if (s.type.dims.empty())
                mem(s.type.width() == 8 ? "sd" : "sw", "zero", s.offset);
            else
            {
                addr("a0", "s0", s.offset);
                emit("li a1, 0");
                emit("li a2, " + num(s.type.bytes()));
                emit("call memset");
            }
        }
        else if (op == "init")
        {
            auto &s = slots.at(a);
            pop();
            mem(s.type.width() == 8 ? "sd" : "sw", "t0", s.offset + stoll(i[2]) * s.type.width());
        }
        else if (op == "push")
        {
            emit("li t0, " + num(bits(a, i[2])));
            push({a});
        }
        else if (op == "ref" || op == "read")
        {
            auto &s = slots.at(a);
            if (op == "read" && s.label.empty())
                mem(s.type.width() == 8 ? "ld" : "lw", "t0", s.offset);
            else
            {
                ref(s);
                if (op == "read")
                    emit(s.type.width() == 8 ? "ld t0, 0(t0)" : "lw t0, 0(t0)");
            }
            push(s.type);
        }
        else if (op == "index")
        {
            pop("t1");
            auto t = pop();
            t.dims.erase(t.dims.begin());
            N step = t.bytes();
            if (!(step & (step - 1)))
                emit("slli t1, t1, " + num(__builtin_ctzll(step)));
            else
            {
                emit("li t2, " + num(step));
                emit("mul t1, t1, t2");
            }
            emit("add t0, t0, t1");
            push(t);
        }
        else if (op == "load")
        {
            auto t = pop();
            emit(t.width() == 8 ? "ld t0, 0(t0)" : "lw t0, 0(t0)");
            push(t);
        }
        else if (op == "store")
        {
            auto t = pop("t1");
            pop();
            emit(t.width() == 8 ? "sd t1, 0(t0)" : "sw t1, 0(t0)");
        }
        else if (op == "binary")
            binary(a);
        else if (op == "shift")
        {
            auto t = pop();
            emit("slliw t0, t0, " + a);
            push(t);
        }
        else if (op == "unary")
        {
            auto t = pop();
            if (a == "!")
                emit("seqz t0, t0");
            if (a == "-")
            {
                if (t.floating())
                {
                    toFP(t.base, "ft0", "t0");
                    emit(t.base == "float" ? "fneg.s ft0, ft0" : "fneg.d ft0, ft0");
                    fromFP(t.base, "ft0");
                }
                else
                    emit("negw t0, t0");
            }
            push(t);
        }
        else if (op == "call")
            call(a, stoul(i[2]));
        else if (op == "drop")
            stack.pop_back();
        else if (op == "ret")
        {
            if (a == "1")
            {
                auto t = pop();
                if (t.floating())
                    toFP(t.base, "fa0", "t0");
                else
                    emit("mv a0, t0");
            }
            emit("j " + epilogue);
        }
        else if (op == "label")
        {
            flush();
            if (incoming.count(a))
                stack = incoming.at(a);
            body << ".L" << a << ":\n";
        }
        else if (op == "jump" || op == "jz" || op == "jnz")
        {
            if (op != "jump")
                pop();
            incoming[a] = stack;
            emit((op == "jump" ? "j " : op == "jz" ? "beqz t0, " : "bnez t0, ") + string(".L") + a);
        }
        else
            throw runtime_error("unknown IR " + op);
    }
    void function(string name, Code code)
    {
        if (level)
            code = optimize(code);
        used = 0;
        stack.clear();
        incoming.clear();
        epilogue = ".Lexit_" + name;
        locals = 16 + 8 * regs();
        peak = outgoing = 0;
        ABI abi;
        for (auto &i : code)
        {
            if (i[0] != "param" && i[0] != "alloc" && i[0] != "const")
                continue;
            auto t = typeOf(i);
            bool param = i[0] == "param";
            N size = param ? 8 : t.bytes();
            if (size > INT64_MAX - locals - 16)
                throw runtime_error("frame too large");
            locals = (locals + size + 7) & ~N(7);
            slots[i[1]] = {t, -locals, param && !t.dims.empty()};
            if (param)
            {
                auto r = abi.next(t);
                if (r.empty())
                    mem("ld", "t0", abi.bytes - 8);
                else if (r[0] == 'f')
                    fromFP(t.base, r);
                else
                    emit("mv t0, " + r);
                mem("sd", "t0", -locals);
            }
        }
        for (auto &i : code)
            lower(i);
        N frame = (locals + peak + outgoing + 15) & ~N(15);
        flush();
        auto instructions = body.str();
        body.str("");
        result << ".text\n.align 2\n.globl " << name << "\n.type " << name << ", @function\n" << name << ":\n";
        emit("mv t0, sp");
        addr("sp", "sp", -frame);
        mem("sd", "ra", -8, "t0");
        mem("sd", "s0", -16, "t0");
        emit("mv s0, t0");
        for (int i = 1; i <= used; i++)
            mem("sd", "s" + num(i), -16 - 8 * i);
        body << instructions << epilogue << ":\n";
        for (int i = 1; i <= used; i++)
            mem("ld", "s" + num(i), -16 - 8 * i);
        mem("ld", "ra", -8);
        emit("mv sp, s0");
        mem("ld", "s0", -16);
        emit("ret");
        result << body.str() << ".size " << name << ", .-" << name << "\n";
        body.str("");
    }
    void globals(const Code &code)
    {
        for (size_t k = 0; k < code.size();)
        {
            auto &i = code[k++];
            auto t = typeOf(i);
            auto label = ".Lobj" + i[1];
            slots[i[1]] = {t, 0, false, label};
            N pos = 0;
            ostringstream data;
            while (k < code.size() && code[k][0] == "push")
            {
                auto &v = code[k++];
                auto &init = code.at(k++);
                N n = bits(v[1], v[2]);
                if (!n)
                    continue;
                N offset = stoll(init[2]) * t.width();
                if (offset > pos)
                    data << ".zero " << offset - pos << "\n";
                data << (t.width() == 8 ? ".quad " : ".word ") << n << "\n";
                pos = offset + t.width();
            }
            result << (i[0] == "const" ? ".section .rodata"
                       : pos           ? ".data"
                                       : ".bss")
                   << "\n.balign " << t.width() << "\n"
                   << label << ":\n"
                   << data.str();
            if (pos < t.bytes())
                result << ".zero " << t.bytes() - pos << "\n";
        }
    }
    string run(const vector<string> &ir)
    {
        for (string t : {"int", "float", "double", "bool", "char"})
        {
            results["get_" + t] = t;
            results["print_" + t] = "void";
        }
        result << ".option nopic\n.attribute stack_align, 16\n";
        Code code;
        string name;
        for (size_t k = 1; k < ir.size(); k++)
        {
            istringstream in(ir[k]);
            Inst i;
            for (string w; in >> w;)
                i.push_back(w);
            if (i[0] == "globals")
                continue;
            if (i[0] == "func")
            {
                name = i[1];
                results[name] = i[2];
            }
            else if (i[0] == "end")
            {
                if (name.empty())
                    globals(code);
                else
                    function(name, move(code));
                code.clear();
            }
            else
                code.push_back(move(i));
        }
        return result.str() + ".section .note.GNU-stack,\"\",@progbits\n";
    }
};
} // namespace
string rv64(const vector<string> &ir, int level)
{
    Backend b;
    b.level = level;
    return b.run(ir);
}
} // namespace cact
