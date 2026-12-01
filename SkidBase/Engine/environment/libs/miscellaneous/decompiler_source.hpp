#pragma once
#include "decompiler_bytecode.hpp"
#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

namespace Miscellaneous::DecompilerImpl::Source
{
    using Bytecode::Proto;
    using Bytecode::Constant;
    struct UnstructuredFlow : std::runtime_error { using std::runtime_error::runtime_error; };

    inline bool Identifier(const std::string& name)
    {
        static const std::set<std::string> reserved = {"and", "break", "continue", "do", "else", "elseif", "end", "false", "for", "function", "if", "in", "local", "nil", "not", "or", "repeat", "return", "then", "true", "until", "while"};
        if (name.empty() || reserved.count(name) || (!std::isalpha(static_cast<unsigned char>(name[0])) && name[0] != '_')) return false;
        for (unsigned char byte : name) if (!std::isalnum(byte) && byte != '_') return false;
        return true;
    }

    inline std::string Quote(const std::string& value)
    {
        std::string result = "\"";
        for (unsigned char byte : value)
        {
            if (byte == '\\' || byte == '"') { result += '\\'; result += char(byte); }
            else if (byte < 32 || byte >= 127) {
                char escaped[5]; std::snprintf(escaped, sizeof(escaped), "\\%03u", unsigned(byte)); result += escaped;
            }
            else result += char(byte);
        }
        return result + '"';
    }

    inline std::string Number(double value)
    {
        if (std::isnan(value)) return "(0/0)";
        if (std::isinf(value)) return value < 0 ? "(-math.huge)" : "math.huge";
        char buffer[64]; std::snprintf(buffer, sizeof(buffer), "%.17g", value); return buffer;
    }

    struct Instruction
    {
        size_t pc = 0, next = 0;
        uint8_t op = 0, a = 0, b = 0, c = 0;
        int32_t d = 0, e = 0;
        uint32_t aux = 0;
    };

    class Emitter
    {
        const std::vector<Proto>& protos;
        std::ostringstream output;
        std::string unit;
        size_t instructionBudget = 2000000;
        bool forceDispatcher = false;

        void line(int indent, const std::string& text)
        {
            if (output.tellp() > 32 * 1024 * 1024) throw std::runtime_error("source exceeds 32 MiB");
            for (int i = 0; i < indent; ++i) output << unit;
            output << text << '\n';
        }

        std::string constant(const Proto& p, uint32_t index)
        {
            if (index >= p.constants.size()) throw std::runtime_error("invalid source constant index");
            const auto& k = p.constants[index];
            switch (k.kind)
            {
            case Constant::Nil: return "nil";
            case Constant::Bool: return k.bval ? "true" : "false";
            case Constant::Number: return Number(k.nval);
            case Constant::String: return Quote(k.sval);
            case Constant::Import:
            {
                std::string expression = "getfenv()";
                for (unsigned part = 0; part < k.uval >> 30; ++part)
                {
                    const uint32_t index = (k.uval >> (20 - part * 10)) & 1023;
                    const std::string& name = p.constants.at(index).sval;
                    expression += Identifier(name) && part ? "." + name : "[" + Quote(name) + "]";
                }
                return expression;
            }
            case Constant::Vector:
                return "Vector3.new(" + Number(k.vec[0]) + ", " + Number(k.vec[1]) + ", " + Number(k.vec[2]) + ")";
            default: throw std::runtime_error("constant requires explicit construction");
            }
        }

        void function(uint32_t id, int indent, unsigned depth, const std::vector<std::string>& upvalues)
        {
            if (id >= protos.size() || depth >= 100) throw std::runtime_error("invalid or excessively nested source proto");
            const Proto& p = protos[id];
            std::map<size_t, Instruction> instructions;
            std::set<unsigned> cells;
            for (size_t pc = 0; pc < p.code.size();)
            {
                const uint32_t word = p.code[pc];
                Instruction i;
                i.pc = pc; i.op = LUAU_INSN_OP(word); i.a = LUAU_INSN_A(word);
                i.b = LUAU_INSN_B(word); i.c = LUAU_INSN_C(word); i.d = LUAU_INSN_D(word); i.e = LUAU_INSN_E(word);
                i.next = pc + Luau::getOpLength(static_cast<LuauOpcode>(i.op));
                if (i.next > p.code.size()) throw std::runtime_error("instruction exceeds proto");
                if (i.next > pc + 1) i.aux = p.code[pc + 1];
                instructions.emplace(pc, i);
                if (i.op == LOP_CAPTURE && i.a == LCT_REF) cells.insert(i.b);
                pc = i.next;
            }
            const bool tableRegisters = p.maxstacksize > 150;
            std::vector<std::string> names(p.maxstacksize);
            std::set<std::string> used{"results", "block", "registers", "returned", "getfenv", "type", "getmetatable", "next", "table", "math", "Vector3", "mt"};
            used.insert(upvalues.begin(), upvalues.end());
            for (unsigned r = 0; r < p.maxstacksize; ++r) { names[r] = "v" + std::to_string(r); used.insert(names[r]); used.insert("arg" + std::to_string(r + 1)); used.insert("up" + std::to_string(r)); }
            std::set<unsigned> named;
            for (const auto& local : p.locals)
                if (local.reg < names.size() && !named.count(local.reg) && Identifier(local.name) && !used.count(local.name))
                { names[local.reg] = local.name; used.insert(local.name); named.insert(local.reg); }
            auto storage = [&](unsigned reg) {
                if (reg >= p.maxstacksize) throw std::runtime_error("register exceeds declared stack size");
                return tableRegisters ? "registers[" + std::to_string(reg) + "]" : names[reg];
            };
            auto reg = [&](unsigned r) { return storage(r) + (cells.count(r) ? ".value" : ""); };
            auto up = [&](unsigned index) {
                if (index >= upvalues.size()) throw std::runtime_error("unbound upvalue in source");
                return upvalues[index] + ".value";
            };
            if (tableRegisters) line(indent, "local registers = {}");
            else if (p.maxstacksize)
            {
                std::string names = "local ";
                for (unsigned r = 0; r < p.maxstacksize; ++r) { if (r) names += ", "; names += storage(r); }
                line(indent, names);
            }
            for (unsigned r : cells) line(indent, storage(r) + " = {}");
            for (unsigned r = 0; r < p.numparams; ++r) line(indent, reg(r) + " = arg" + std::to_string(r + 1));

            line(indent, "local results");

            auto target = [&](const Instruction& i) -> size_t {
                const int64_t value = int64_t(i.pc) + 1 + (i.op == LOP_JUMPX ? i.e : i.d);
                if (value < 0 || value > int64_t(p.code.size()) ||
                    (value < int64_t(p.code.size()) && !instructions.count(size_t(value))))
                    throw std::runtime_error("invalid control-flow target");
                return size_t(value);
            };
            auto conditional = [](unsigned op) {
                return op == LOP_JUMPIF || op == LOP_JUMPIFNOT ||
                    (op >= LOP_JUMPIFEQ && op <= LOP_JUMPIFNOTLT) ||
                    (op >= LOP_JUMPXEQKNIL && op <= LOP_JUMPXEQKS);
            };

            auto jump = [](unsigned op) { return op == LOP_JUMP || op == LOP_JUMPBACK || op == LOP_JUMPX || op == LOP_CMPPROTO; };
            auto condition = [&](const Instruction& i) {
                if (i.op == LOP_JUMPIF) return reg(i.a);
                if (i.op == LOP_JUMPIFNOT) return "not " + reg(i.a);
                if (i.op >= LOP_JUMPIFEQ && i.op <= LOP_JUMPIFNOTLT)
                {
                    const char* comparison = (i.op == LOP_JUMPIFEQ || i.op == LOP_JUMPIFNOTEQ) ? " == " :
                        (i.op == LOP_JUMPIFLE || i.op == LOP_JUMPIFNOTLE) ? " <= " : " < ";
                    std::string result = "(" + reg(i.a) + comparison + reg(i.aux & 255) + ")";
                    return i.op >= LOP_JUMPIFNOTEQ ? "not " + result : result;
                }
                std::string right = i.op == LOP_JUMPXEQKNIL ? "nil" :
                    i.op == LOP_JUMPXEQKB ? ((i.aux & 1) ? "true" : "false") : constant(p, i.aux & 0xFFFFFF);
                std::string result = "(" + reg(i.a) + " == " + right + ")";
                return (i.aux >> 31) ? "not " + result : result;
            };

            std::set<size_t> leaders{0, p.code.size()};
            bool dispatcher = forceDispatcher;
            for (const auto& [pc, i] : instructions)
            {
                if (jump(i.op) || conditional(i.op) || i.op == LOP_FORNPREP || i.op == LOP_FORNLOOP ||
                    i.op == LOP_FORGPREP || i.op == LOP_FORGPREP_NEXT || i.op == LOP_FORGPREP_INEXT || i.op == LOP_FORGLOOP)
                {
                    const size_t destination = target(i);
                    leaders.insert(destination); leaders.insert(i.next);
                    if (destination <= pc || (i.op >= LOP_FORNPREP && i.op <= LOP_FORGPREP_NEXT) || i.op == LOP_FORGPREP)
                        dispatcher = true;
                }
                if (i.op == LOP_LOADB && i.c) { leaders.insert(pc + 1 + i.c); leaders.insert(i.next); dispatcher = true; }
                if (i.op == LOP_RETURN) leaders.insert(i.next);
            }
            auto write = [&](int level, unsigned index, const std::string& value) { line(level, reg(index) + " = " + value); };

            auto ordinary = [&](const Instruction& i, int level) -> size_t {
                if (!instructionBudget--) throw std::runtime_error("source instruction budget exceeded");
                const unsigned a = i.a, b = i.b, c = i.c;
                const uint32_t keyIndex = (i.op == LOP_GETUDATAKS || i.op == LOP_SETUDATAKS || i.op == LOP_NAMECALLUDATA)
                    ? LUAU_INSN_AUX_KV16(i.aux) : i.aux;
                auto key = [&]() {
                    const auto& value = p.constants.at(keyIndex);
                    return value.kind == Constant::String && Identifier(value.sval) ? "." + value.sval : "[" + constant(p, keyIndex) + "]";
                };
                auto list = [&](unsigned start, unsigned count) {
                    std::string text;
                    for (unsigned r = 0; r < count; ++r) { if (r) text += ", "; text += reg(start + r); }
                    return text;
                };
                switch (i.op)
                {
                case LOP_NOP: case LOP_BREAK: case LOP_PREPVARARGS: case LOP_COVERAGE: case LOP_CAPTURE:
                case LOP_FASTCALL: case LOP_FASTCALL1: case LOP_FASTCALL2: case LOP_FASTCALL2K: case LOP_FASTCALL3: case LOP_FASTPCALL:
                    break;
                case LOP_CLOSEUPVALS:
                    for (unsigned r : cells) if (r >= a) line(level, storage(r) + " = {value = " + reg(r) + "}");
                    break;
                case LOP_LOADNIL: write(level, a, "nil"); break;
                case LOP_LOADB: write(level, a, b ? "true" : "false"); break;
                case LOP_LOADN: write(level, a, std::to_string(i.d)); break;
                case LOP_LOADK: write(level, a, constant(p, uint16_t(i.d))); break;
                case LOP_LOADKX: write(level, a, constant(p, i.aux)); break;
                case LOP_MOVE: write(level, a, reg(b)); break;
                case LOP_GETGLOBAL: write(level, a, "getfenv()[" + constant(p, i.aux) + "]"); break;
                case LOP_SETGLOBAL: line(level, "getfenv()[" + constant(p, i.aux) + "] = " + reg(a)); break;
                case LOP_GETUPVAL: write(level, a, up(b)); break;
                case LOP_SETUPVAL: line(level, up(b) + " = " + reg(a)); break;
                case LOP_GETIMPORT: write(level, a, constant(p, uint16_t(i.d))); break;
                case LOP_GETTABLE: write(level, a, reg(b) + "[" + reg(c) + "]"); break;
                case LOP_SETTABLE: line(level, reg(b) + "[" + reg(c) + "] = " + reg(a)); break;
                case LOP_GETTABLEN: write(level, a, reg(b) + "[" + std::to_string(c + 1) + "]"); break;
                case LOP_SETTABLEN: line(level, reg(b) + "[" + std::to_string(c + 1) + "] = " + reg(a)); break;
                case LOP_GETTABLEKS: case LOP_GETUDATAKS: write(level, a, reg(b) + key()); break;
                case LOP_SETTABLEKS: case LOP_SETUDATAKS: line(level, reg(b) + key() + " = " + reg(a)); break;
                case LOP_NAMECALL: case LOP_NAMECALLUDATA:

                    write(level, a + 1, reg(b)); write(level, a, reg(a + 1) + key()); break;
                case LOP_CALL: case LOP_CALLFB:
                {
                    std::string arguments;
                    if (b) arguments = list(a + 1, b - 1);
                    else arguments = "table.unpack(results, " + std::to_string(a + 2) + ", results.n)";
                    const std::string call = reg(a) + "(" + arguments + ")";
                    if (c == 1) line(level, call);
                    else if (c == 0) {
                        line(level, "do");
                        line(level + 1, "local returned = table.pack(" + call + ")");
                        line(level + 1, "results = table.pack(" + list(0, a) + ")");
                        line(level + 1, "table.move(returned, 1, returned.n, " + std::to_string(a + 1) + ", results)");
                        line(level + 1, "results.n = " + std::to_string(a) + " + returned.n");
                        write(level + 1, a, "returned[1]");
                        line(level, "end");
                    }
                    else line(level, list(a, c - 1) + " = " + call);
                    break;
                }
                case LOP_RETURN:
                    line(level, "do return" + std::string(b == 1 ? "" : " ") +
                        (b == 1 ? "" : b == 0 ? "table.unpack(results, " + std::to_string(a + 1) + ", results.n)" : list(a, b - 1)) + " end");
                    break;
                case LOP_GETVARARGS:
                    if (b == 0) {
                        line(level, "results = table.pack(" + list(0, a) + (a ? ", ..." : "...") + ")");
                        write(level, a, "results[" + std::to_string(a + 1) + "]");
                    }
                    else if (b > 1) line(level, list(a, b - 1) + " = ...");
                    break;
                case LOP_NEWTABLE: write(level, a, "{}"); break;
                case LOP_DUPTABLE:
                {
                    const auto& shape = p.constants.at(uint16_t(i.d));
                    if (shape.kind != Constant::Table) throw std::runtime_error("invalid table constant");
                    std::string value = "{";
                    for (size_t k = 0; k < shape.keys.size(); ++k)
                        if (k < shape.values.size() && shape.values[k] >= 0)
                            value += "[" + constant(p, shape.keys[k]) + "] = " + constant(p, shape.values[k]) + ", ";
                    write(level, a, value + "}"); break;
                }
                case LOP_SETLIST:
                    if (c) for (unsigned k = 0; k < c - 1; ++k)
                        line(level, reg(a) + "[" + std::to_string(i.aux + k) + "] = " + reg(b + k));
                    else line(level, "table.move(results, " + std::to_string(b + 1) + ", results.n, " + std::to_string(i.aux) + ", " + reg(a) + ")");
                    break;
                case LOP_NEWCLOSURE: case LOP_DUPCLOSURE:
                {
                    const uint32_t child = i.op == LOP_NEWCLOSURE ? p.childProtos.at(uint16_t(i.d)) : p.constants.at(uint16_t(i.d)).uval;
                    const Proto& cp = protos.at(child);
                    std::vector<std::string> bindings;
                    std::string captures, arguments, parameters;
                    size_t following = i.next;
                    for (unsigned u = 0; u < cp.nups; ++u)
                    {
                        const auto& capture = instructions.at(following);
                        if (capture.op != LOP_CAPTURE) throw std::runtime_error("missing closure capture");
                        const std::string name = "up" + std::to_string(u);
                        bindings.push_back(name);
                        if (u) { captures += ", "; arguments += ", "; }
                        captures += name;
                        if (capture.a == LCT_REF) arguments += storage(capture.b);
                        else if (capture.a == LCT_VAL) arguments += "{value = " + reg(capture.b) + "}";
                        else if (capture.a == LCT_UPVAL && capture.b < upvalues.size()) arguments += upvalues[capture.b];
                        else throw std::runtime_error("invalid closure capture type");
                        following = capture.next;
                    }
                    for (unsigned argument = 0; argument < cp.numparams; ++argument)
                    { if (argument) parameters += ", "; parameters += "arg" + std::to_string(argument + 1); }
                    if (cp.isvararg) { if (!parameters.empty()) parameters += ", "; parameters += "..."; }
                    if (!cp.debugname.empty()) line(level, "-- Function " + Quote(cp.debugname));
                    if (cp.nups) line(level, reg(a) + " = (function(" + captures + ")");
                    line(level + (cp.nups ? 1 : 0), std::string(cp.nups ? "return function(" : reg(a) + " = function(") + parameters + ")");
                    function(child, level + (cp.nups ? 2 : 1), depth + 1, bindings);
                    line(level + (cp.nups ? 1 : 0), "end");
                    if (cp.nups) line(level, "end)(" + arguments + ")");
                    return following;
                }
                case LOP_ADD: case LOP_SUB: case LOP_MUL: case LOP_DIV: case LOP_MOD: case LOP_POW: case LOP_IDIV:
                case LOP_ADDK: case LOP_SUBK: case LOP_MULK: case LOP_DIVK: case LOP_MODK: case LOP_POWK: case LOP_IDIVK:
                {
                    const bool k = (i.op >= LOP_ADDK && i.op <= LOP_POWK) || i.op == LOP_IDIVK;
                    const char* op = (i.op == LOP_ADD || i.op == LOP_ADDK) ? "+" :
                        (i.op == LOP_SUB || i.op == LOP_SUBK) ? "-" : (i.op == LOP_MUL || i.op == LOP_MULK) ? "*" :
                        (i.op == LOP_DIV || i.op == LOP_DIVK) ? "/" : (i.op == LOP_MOD || i.op == LOP_MODK) ? "%" :
                        (i.op == LOP_POW || i.op == LOP_POWK) ? "^" : "//";
                    write(level, a, "(" + reg(b) + " " + op + " " + (k ? constant(p, c) : reg(c)) + ")"); break;
                }
                case LOP_SUBRK: case LOP_DIVRK:
                    write(level, a, "(" + constant(p, b) + (i.op == LOP_SUBRK ? " - " : " / ") + reg(c) + ")"); break;
                case LOP_AND: case LOP_OR: case LOP_ANDK: case LOP_ORK:
                    write(level, a, "(" + reg(b) + ((i.op == LOP_AND || i.op == LOP_ANDK) ? " and " : " or ") +
                        ((i.op == LOP_ANDK || i.op == LOP_ORK) ? constant(p, c) : reg(c)) + ")"); break;
                case LOP_NOT: case LOP_MINUS: case LOP_LENGTH:
                    write(level, a, std::string(i.op == LOP_NOT ? "not " : i.op == LOP_MINUS ? "-" : "#") + reg(b)); break;
                case LOP_CONCAT:
                {
                    std::string value = reg(b);
                    for (unsigned r = b + 1; r <= c; ++r) value += " .. " + reg(r);
                    write(level, a, value); break;
                }
                default: throw std::runtime_error("unsupported source opcode " + std::to_string(i.op) + " at pc " + std::to_string(i.pc));
                }
                return i.next;
            };

            if (dispatcher)
            {
                line(indent, "-- Explicit basic blocks preserve control flow where structured recovery is unavailable.");
                line(indent, "local block = 0"); line(indent, "while true do");
                bool first = true;
                for (auto leader = leaders.begin(); leader != leaders.end() && *leader < p.code.size(); ++leader)
                {
                    const size_t end = *std::next(leader);
                    line(indent + 1, std::string(first ? "if" : "elseif") + " block == " + std::to_string(*leader) + " then");
                    first = false;
                    bool terminal = false;
                    for (size_t pc = *leader; pc < end;)
                    {
                        const auto& i = instructions.at(pc);
                        if (jump(i.op)) { line(indent + 2, "block = " + std::to_string(target(i))); terminal = true; break; }
                        if (conditional(i.op)) {
                            line(indent + 2, "if " + condition(i) + " then block = " + std::to_string(target(i)) + " else block = " + std::to_string(i.next) + " end");
                            terminal = true; break;
                        }
                        if (i.op == LOP_FORNPREP || i.op == LOP_FORNLOOP)
                        {
                            if (i.op == LOP_FORNLOOP) write(indent + 2, i.a + 2, reg(i.a + 2) + " + " + reg(i.a + 1));
                            const std::string valid = "(" + reg(i.a + 1) + " > 0 and " + reg(i.a + 2) + " <= " + reg(i.a) + ") or (" + reg(i.a + 1) + " <= 0 and " + reg(i.a + 2) + " >= " + reg(i.a) + ")";
                            line(indent + 2, "if " + valid + " then block = " + std::to_string(i.op == LOP_FORNPREP ? i.next : target(i)) + " else block = " + std::to_string(i.op == LOP_FORNPREP ? target(i) : i.next) + " end");
                            terminal = true; break;
                        }
                        if (i.op == LOP_FORGPREP || i.op == LOP_FORGPREP_NEXT || i.op == LOP_FORGPREP_INEXT)
                        {
                            line(indent + 2, "if type(" + reg(i.a) + ") ~= \"function\" then");
                            line(indent + 3, "local mt = getmetatable(" + reg(i.a) + ")");
                            line(indent + 3, "if type(mt) == \"table\" and mt.__iter then");
                            line(indent + 4, reg(i.a) + ", " + reg(i.a + 1) + ", " + reg(i.a + 2) + " = mt.__iter(" + reg(i.a) + ")");
                            line(indent + 3, "elseif type(" + reg(i.a) + ") == \"table\" then");
                            line(indent + 4, reg(i.a + 1) + ", " + reg(i.a) + ", " + reg(i.a + 2) + " = " + reg(i.a) + ", next, nil");
                            line(indent + 3, "end"); line(indent + 2, "end");
                            line(indent + 2, "block = " + std::to_string(target(i))); terminal = true; break;
                        }
                        if (i.op == LOP_FORGLOOP)
                        {
                            const unsigned count = i.aux & 255;
                            std::string variables;
                            for (unsigned r = 0; r < count; ++r) { if (r) variables += ", "; variables += reg(i.a + 3 + r); }
                            line(indent + 2, variables + " = " + reg(i.a) + "(" + reg(i.a + 1) + ", " + reg(i.a + 2) + ")");
                            write(indent + 2, i.a + 2, reg(i.a + 3));
                            line(indent + 2, "if " + reg(i.a + 3) + " ~= nil then block = " + std::to_string(target(i)) + " else block = " + std::to_string(i.next) + " end");
                            terminal = true; break;
                        }
                        pc = ordinary(i, indent + 2);
                        if (i.op == LOP_RETURN) { terminal = true; break; }
                        if (i.op == LOP_LOADB && i.c) { line(indent + 2, "block = " + std::to_string(i.pc + 1 + i.c)); terminal = true; break; }
                    }
                    if (!terminal) line(indent + 2, "block = " + std::to_string(end));
                }
                line(indent + 1, "else break end"); line(indent, "end");
            }
            else
            {

                std::function<void(size_t, size_t, int)> region;
                region = [&](size_t begin, size_t end, int level) {
                    if (level > 200) throw std::runtime_error("control-flow nesting exceeds limit");
                    for (size_t pc = begin; pc < end;)
                    {
                        const auto& i = instructions.at(pc);
                        if (conditional(i.op))
                        {
                            const size_t destination = target(i);
                            if (destination <= pc || destination > end) throw UnstructuredFlow("unstructured forward branch");
                            size_t thenEnd = destination, merge = destination;
                            auto tail = instructions.lower_bound(destination);
                            if (tail != instructions.begin()) {
                                --tail;
                                if (jump(tail->second.op) && target(tail->second) > destination && target(tail->second) <= end)
                                { thenEnd = tail->first; merge = target(tail->second); }
                            }
                            line(level, "if not (" + condition(i) + ") then");
                            region(i.next, thenEnd, level + 1);
                            if (merge > destination) { line(level, "else"); region(destination, merge, level + 1); }
                            line(level, "end"); pc = merge;
                        }
                        else if (jump(i.op))
                        {
                            const size_t destination = target(i);
                            if (destination > end) throw UnstructuredFlow("unstructured region exit");
                            pc = destination;
                        }
                        else pc = ordinary(i, level);
                    }
                };
                region(0, p.code.size(), indent);
            }
        }

    public:
        Emitter(const std::vector<Proto>& input, int width, bool tabs) : protos(input), unit(tabs ? "\t" : std::string(std::clamp(width, 1, 16), ' ')) {}
        std::string emit(uint32_t main)
        {
            auto body = [&]() {
                line(0, "-- SkidBase V2 decompiler");
                line(0, "-- Register identities are retained; original names may be unavailable.");
                if (protos.at(main).nups) throw std::runtime_error("main proto has external upvalues");
                function(main, 0, 0, {});
            };
            try { body(); }
            catch (const UnstructuredFlow&) {
                output.str({}); output.clear(); instructionBudget = 2000000;
                forceDispatcher = true; body();
            }
            return output.str();
        }
    };
}
