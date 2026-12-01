#include "Miscellaneous.hpp"
#include "decompiler_bytecode.hpp"
#include "decompiler_source.hpp"
#include "saveinstance_driver.hpp"

#include <lgc.h>
#include <lstate.h>
#include <lualib.h>
#include <lmem.h>
#include <lobject.h>
#include <luacode.h>
#include <Luau/Bytecode.h>
#include <Luau/Compiler.h>
#include <Engine/execution/execution.hpp>

#include <Windows.h>
#include <shlobj.h>
#include <cstdio>
#include <string>
#include <vector>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <Engine/execution/execution.hpp>
#include <Engine/environment/libs/script/script.hpp>
#include <Engine/environment/libs/http/http.hpp>
#include <Engine/fflags.hpp>
#include <map>
#include <string>
#include <sstream>
#include <lualib.h>
#include <optional>
#include <algorithm>
#include <Windows.h>

#include <chrono>
#include <cstdlib>
#include <cerrno>
#include <cmath>
#include <cctype>
#include <mutex>
#include <stdexcept>

#include <cpr/cpr.h>
#include <Dependencies/nlohmann/json.hpp>
#include <Engine/environment/env.hpp>
#include <Engine/environment/yielding/yielding.hpp>

#include <Support/Utils.hpp>
#include <Support/Globals.hpp>
#include <Engine/execution/execution.hpp>
#include <Engine/environment/yielding/yielding.hpp>
#include <Engine/environment/env.hpp>
#include <Engine/task_scheduler/task_scheduler.hpp>
#include <Engine/fflags.hpp>

namespace Miscellaneous {

    namespace DecompilerImpl
    {
        struct Options
        {
            bool ConditionalStructurer = true;
            int DoBlockInsertionThreshold = 0;
            bool SmartVariableRenamer = true;
            bool FunctionDeclarations = true;
            bool GuardClauses = true;
            int IndentWidth = 4;
            bool UseTabs = false;
        };

        using Bytecode::Constant;
        using Bytecode::Proto;

        static std::string EscapeLuaString(const std::string& s)
        {
            std::string out = "\"";
            out.reserve(s.size() + 2);
            for (unsigned char c : s)
            {
                switch (c)
                {
                case '\\': out += "\\\\"; break;
                case '\"': out += "\\\""; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                case '\0': out += "\\0"; break;
                default:
                    if (c < 0x20 || c == 0x7F)
                    {
                        char buf[8];
                        snprintf(buf, sizeof(buf), "\\%03u", static_cast<unsigned>(c));
                        out += buf;
                    }
                    else
                    {
                        out += static_cast<char>(c);
                    }
                    break;
                }
            }
            out += "\"";
            return out;
        }

        static std::string FormatNumber(double d)
        {
            if (std::isnan(d)) return "0/0";
            if (std::isinf(d)) return d > 0 ? "math.huge" : "-math.huge";
            if (std::abs(d) < 1e15 && d == static_cast<double>(static_cast<int64_t>(d)))
                return std::to_string(static_cast<int64_t>(d));
            char buf[64];
            snprintf(buf, sizeof(buf), "%.14g", d);
            return std::string(buf);
        }

        static bool IsValidIdentifier(const std::string& s)
        {
            if (s.empty()) return false;
            if (!std::isalpha(static_cast<unsigned char>(s[0])) && s[0] != '_') return false;
            for (unsigned char c : s)
            {
                if (!std::isalnum(c) && c != '_') return false;
            }
            return true;
        }

        static std::string FormatConstant(const Constant& k)
        {
            switch (k.kind)
            {
            case Constant::Nil: return "nil";
            case Constant::Bool: return k.bval ? "true" : "false";
            case Constant::Number: return FormatNumber(k.nval);
            case Constant::String: return EscapeLuaString(k.sval);
            case Constant::Import: return k.sval.empty() ? "nil" : k.sval;
            case Constant::Table: return "{}";
            case Constant::Closure: return "function() end";
            case Constant::Vector:
            {
                char buf[128];
                snprintf(buf, sizeof(buf), "Vector3.new(%s, %s, %s)",
                    FormatNumber(k.vec[0]).c_str(),
                    FormatNumber(k.vec[1]).c_str(),
                    FormatNumber(k.vec[2]).c_str());
                return std::string(buf);
            }
            default: return "nil";
            }
        }

        static std::string RegName(int r, uint8_t numparams, const Options& opts)
        {
            if (r < numparams)
                return "arg" + std::to_string(r + 1);
            return opts.SmartVariableRenamer ? ("v" + std::to_string(r)) : ("r" + std::to_string(r));
        }

        static const char* BuiltinName(uint8_t id)
        {
            switch (id)
            {
            case LBF_ASSERT: return "assert";
            case LBF_MATH_ABS: return "math.abs";
            case LBF_MATH_ACOS: return "math.acos";
            case LBF_MATH_ASIN: return "math.asin";
            case LBF_MATH_ATAN2: return "math.atan2";
            case LBF_MATH_ATAN: return "math.atan";
            case LBF_MATH_CEIL: return "math.ceil";
            case LBF_MATH_COSH: return "math.cosh";
            case LBF_MATH_COS: return "math.cos";
            case LBF_MATH_DEG: return "math.deg";
            case LBF_MATH_EXP: return "math.exp";
            case LBF_MATH_FLOOR: return "math.floor";
            case LBF_MATH_FMOD: return "math.fmod";
            case LBF_MATH_FREXP: return "math.frexp";
            case LBF_MATH_LDEXP: return "math.ldexp";
            case LBF_MATH_LOG10: return "math.log10";
            case LBF_MATH_LOG: return "math.log";
            case LBF_MATH_MAX: return "math.max";
            case LBF_MATH_MIN: return "math.min";
            case LBF_MATH_MODF: return "math.modf";
            case LBF_MATH_POW: return "math.pow";
            case LBF_MATH_RAD: return "math.rad";
            case LBF_MATH_SINH: return "math.sinh";
            case LBF_MATH_SIN: return "math.sin";
            case LBF_MATH_SQRT: return "math.sqrt";
            case LBF_MATH_TANH: return "math.tanh";
            case LBF_MATH_TAN: return "math.tan";
            case LBF_TYPE: return "type";
            case LBF_TYPEOF: return "typeof";
            case LBF_STRING_BYTE: return "string.byte";
            case LBF_STRING_CHAR: return "string.char";
            case LBF_STRING_LEN: return "string.len";
            case LBF_STRING_SUB: return "string.sub";
            case LBF_MATH_CLAMP: return "math.clamp";
            case LBF_MATH_SIGN: return "math.sign";
            case LBF_MATH_ROUND: return "math.round";
            case LBF_RAWSET: return "rawset";
            case LBF_RAWGET: return "rawget";
            case LBF_RAWEQUAL: return "rawequal";
            case LBF_TABLE_INSERT: return "table.insert";
            case LBF_TABLE_UNPACK: return "table.unpack";
            case LBF_VECTOR: return "Vector3.new";
            case LBF_SELECT_VARARG: return "select";
            case LBF_RAWLEN: return "rawlen";
            case LBF_GETMETATABLE: return "getmetatable";
            case LBF_SETMETATABLE: return "setmetatable";
            case LBF_TONUMBER: return "tonumber";
            case LBF_TOSTRING: return "tostring";
            default: return "builtin";
            }
        }

        static bool HasAuxWord(uint8_t op)
        {
            return op < LOP__COUNT && Luau::getOpLength(static_cast<LuauOpcode>(op)) > 1;
        }

        static void DecompileProto(
            const std::vector<Proto>& protos,
            uint32_t protoIdx,
            int indentLevel,
            bool isMain,
            const Options& opts,
            std::ostringstream& out)
        {
            if (protoIdx >= protos.size())
                return;
            if (indentLevel >= 128)
                throw std::runtime_error("decompiler nesting exceeds 128 functions");

            const Proto& p = protos[protoIdx];
            const std::string unit = opts.UseTabs ? "\t" : std::string(std::clamp(opts.IndentWidth, 1, 16), ' ');
            auto indent = [&](int lvl) {
                std::string s;
                for (int i = 0; i < lvl; ++i) s += unit;
                return s;
            };

            std::vector<std::string> expr(256);
            for (int r = 0; r < p.numparams; ++r)
                expr[r] = RegName(r, p.numparams, opts);

            auto reg = [&](int r) -> std::string {
                if (r >= 0 && r < 256 && !expr[r].empty())
                    return expr[r];
                return RegName(r, p.numparams, opts);
            };

            auto emit = [&](const std::string& line) {
                out << indent(indentLevel) << line << "\n";
            };

            const size_t n = p.code.size();
            for (size_t pc = 0; pc < n; ++pc)
            {
                const uint32_t insn = p.code[pc];
                const uint8_t op = static_cast<uint8_t>(LUAU_INSN_OP(insn));
                const uint8_t a = static_cast<uint8_t>(LUAU_INSN_A(insn));
                const uint8_t b = static_cast<uint8_t>(LUAU_INSN_B(insn));
                const uint8_t c = static_cast<uint8_t>(LUAU_INSN_C(insn));
                const int32_t d = LUAU_INSN_D(insn);
                const uint32_t aux = (HasAuxWord(op) && pc + 1 < n) ? p.code[pc + 1] : 0;

                auto getConst = [&](uint32_t idx) -> std::string {
                    if (idx < p.constants.size())
                        return FormatConstant(p.constants[idx]);
                    return "nil";
                };
                auto getConstStr = [&](uint32_t idx) -> std::string {
                    if (idx < p.constants.size() && p.constants[idx].kind == Constant::String)
                        return p.constants[idx].sval;
                    return "";
                };

                switch (op)
                {
                case LOP_NOP:
                case LOP_BREAK:
                case LOP_PREPVARARGS:
                case LOP_COVERAGE:
                case LOP_CLOSEUPVALS:
                    break;
                case LOP_LOADNIL:
                    expr[a] = "nil";
                    emit("local " + RegName(a, p.numparams, opts) + " = nil");
                    break;
                case LOP_LOADB:
                    expr[a] = b ? "true" : "false";
                    emit("local " + RegName(a, p.numparams, opts) + " = " + expr[a]);
                    break;
                case LOP_LOADN:
                    expr[a] = std::to_string(d);
                    emit("local " + RegName(a, p.numparams, opts) + " = " + expr[a]);
                    break;
                case LOP_LOADK:
                    expr[a] = getConst(static_cast<uint32_t>(d));
                    emit("local " + RegName(a, p.numparams, opts) + " = " + expr[a]);
                    break;
                case LOP_LOADKX:
                    expr[a] = getConst(aux);
                    emit("local " + RegName(a, p.numparams, opts) + " = " + expr[a]);
                    break;
                case LOP_MOVE:
                    expr[a] = reg(b);
                    emit("local " + RegName(a, p.numparams, opts) + " = " + expr[a]);
                    break;
                case LOP_GETGLOBAL:
                {
                    std::string gname = getConstStr(aux);
                    if (gname.empty()) gname = "_G[" + getConst(aux) + "]";
                    expr[a] = gname;
                    emit("local " + RegName(a, p.numparams, opts) + " = " + gname);
                    break;
                }
                case LOP_SETGLOBAL:
                {
                    std::string gname = getConstStr(aux);
                    if (gname.empty()) gname = "_G[" + getConst(aux) + "]";
                    emit(gname + " = " + reg(a));
                    break;
                }
                case LOP_GETUPVAL:
                    expr[a] = "upval" + std::to_string(b);
                    emit("local " + RegName(a, p.numparams, opts) + " = " + expr[a]);
                    break;
                case LOP_SETUPVAL:
                    emit("upval" + std::to_string(b) + " = " + reg(a));
                    break;
                case LOP_GETIMPORT:
                {
                    std::string imp = getConst(static_cast<uint32_t>(d));
                    expr[a] = imp;
                    emit("local " + RegName(a, p.numparams, opts) + " = " + imp);
                    break;
                }
                case LOP_GETTABLE:
                    expr[a] = reg(b) + "[" + reg(c) + "]";
                    emit("local " + RegName(a, p.numparams, opts) + " = " + expr[a]);
                    break;
                case LOP_SETTABLE:
                    emit(reg(b) + "[" + reg(c) + "] = " + reg(a));
                    break;
                case LOP_GETTABLEKS:
                case LOP_GETUDATAKS:
                {
                    uint32_t kidx = (op == LOP_GETUDATAKS) ? LUAU_INSN_AUX_KV16(aux) : aux;
                    std::string key = getConstStr(kidx);
                    std::string rhs = IsValidIdentifier(key) ? (reg(b) + "." + key) : (reg(b) + "[" + getConst(kidx) + "]");
                    expr[a] = rhs;
                    emit("local " + RegName(a, p.numparams, opts) + " = " + rhs);
                    break;
                }
                case LOP_SETTABLEKS:
                case LOP_SETUDATAKS:
                {
                    uint32_t kidx = (op == LOP_SETUDATAKS) ? LUAU_INSN_AUX_KV16(aux) : aux;
                    std::string key = getConstStr(kidx);
                    std::string lhs = IsValidIdentifier(key) ? (reg(b) + "." + key) : (reg(b) + "[" + getConst(kidx) + "]");
                    emit(lhs + " = " + reg(a));
                    break;
                }
                case LOP_GETTABLEN:
                    expr[a] = reg(b) + "[" + std::to_string(c + 1) + "]";
                    emit("local " + RegName(a, p.numparams, opts) + " = " + expr[a]);
                    break;
                case LOP_SETTABLEN:
                    emit(reg(b) + "[" + std::to_string(c + 1) + "] = " + reg(a));
                    break;
                case LOP_NAMECALL:
                case LOP_NAMECALLUDATA:
                {
                    uint32_t kidx = (op == LOP_NAMECALLUDATA) ? LUAU_INSN_AUX_KV16(aux) : aux;
                    std::string method = getConstStr(kidx);
                    if (method.empty()) method = "method";
                    expr[a] = reg(b) + ":" + method;
                    expr[a + 1] = "__self__";
                    break;
                }
                case LOP_CALL:
                case LOP_CALLFB:
                {
                    bool isNamecall = (expr[a + 1] == "__self__");
                    int argStart = isNamecall ? (a + 2) : (a + 1);
                    int argEnd = (b == 0) ? (a + 1) : (a + b - 1);
                    std::string callStr = reg(a) + "(";
                    for (int r = argStart; r <= argEnd; ++r)
                    {
                        if (r > argStart) callStr += ", ";
                        callStr += reg(r);
                    }
                    callStr += ")";
                    if (c == 1)
                    {
                        emit(callStr);
                    }
                    else if (c == 2)
                    {
                        expr[a] = callStr;
                        emit("local " + RegName(a, p.numparams, opts) + " = " + callStr);
                    }
                    else
                    {
                        std::string lhs = "local ";
                        int resCount = (c == 0) ? 1 : (c - 1);
                        for (int r = 0; r < resCount; ++r)
                        {
                            if (r > 0) lhs += ", ";
                            lhs += RegName(a + r, p.numparams, opts);
                            expr[a + r] = RegName(a + r, p.numparams, opts);
                        }
                        emit(lhs + " = " + callStr);
                    }
                    break;
                }
                case LOP_RETURN:
                {
                    if (isMain && b == 1)
                        break;
                    if (b == 1)
                    {
                        emit("return");
                    }
                    else
                    {
                        std::string ret = "return ";
                        int count = (b == 0) ? 1 : (b - 1);
                        for (int r = 0; r < count; ++r)
                        {
                            if (r > 0) ret += ", ";
                            ret += reg(a + r);
                        }
                        emit(ret);
                    }
                    break;
                }
                case LOP_NEWCLOSURE:
                case LOP_DUPCLOSURE:
                {
                    uint32_t childIdx = (op == LOP_NEWCLOSURE && static_cast<uint32_t>(d) < p.childProtos.size())
                        ? p.childProtos[static_cast<uint32_t>(d)]
                        : UINT32_MAX;
                    if (op == LOP_DUPCLOSURE && d >= 0 && static_cast<size_t>(d) < p.constants.size() &&
                        p.constants[d].kind == Constant::Closure)
                        childIdx = p.constants[d].uval;
                    if (childIdx < protos.size())
                    {
                        const Proto& cp = protos[childIdx];
                        std::string params;
                        for (uint8_t i = 0; i < cp.numparams; ++i)
                        {
                            if (i > 0) params += ", ";
                            params += "arg" + std::to_string(i + 1);
                        }
                        if (cp.isvararg)
                        {
                            if (!params.empty()) params += ", ";
                            params += "...";
                        }
                        std::string fnName = RegName(a, p.numparams, opts);
                        if (opts.FunctionDeclarations && !cp.debugname.empty() && IsValidIdentifier(cp.debugname))
                        {
                            emit("local function " + cp.debugname + "(" + params + ")");
                            expr[a] = cp.debugname;
                        }
                        else
                        {
                            emit("local " + fnName + " = function(" + params + ")");
                            expr[a] = fnName;
                        }
                        DecompileProto(protos, childIdx, indentLevel + 1, false, opts, out);
                        emit("end");
                    }
                    else
                    {
                        expr[a] = "function() end";
                        emit("local " + RegName(a, p.numparams, opts) + " = function() end");
                    }
                    break;
                }
                case LOP_CAPTURE:
                    break;
                case LOP_ADD: case LOP_SUB: case LOP_MUL: case LOP_DIV: case LOP_MOD: case LOP_POW: case LOP_IDIV:
                {
                    const char* sym = "+";
                    if (op == LOP_SUB) sym = "-";
                    else if (op == LOP_MUL) sym = "*";
                    else if (op == LOP_DIV) sym = "/";
                    else if (op == LOP_MOD) sym = "%";
                    else if (op == LOP_POW) sym = "^";
                    else if (op == LOP_IDIV) sym = "//";
                    expr[a] = "(" + reg(b) + " " + sym + " " + reg(c) + ")";
                    emit("local " + RegName(a, p.numparams, opts) + " = " + expr[a]);
                    break;
                }
                case LOP_ADDK: case LOP_SUBK: case LOP_MULK: case LOP_DIVK: case LOP_MODK: case LOP_POWK: case LOP_IDIVK:
                {
                    const char* sym = "+";
                    if (op == LOP_SUBK) sym = "-";
                    else if (op == LOP_MULK) sym = "*";
                    else if (op == LOP_DIVK) sym = "/";
                    else if (op == LOP_MODK) sym = "%";
                    else if (op == LOP_POWK) sym = "^";
                    else if (op == LOP_IDIVK) sym = "//";
                    expr[a] = "(" + reg(b) + " " + sym + " " + getConst(c) + ")";
                    emit("local " + RegName(a, p.numparams, opts) + " = " + expr[a]);
                    break;
                }
                case LOP_SUBRK:
                case LOP_DIVRK:
                {
                    const char* sym = (op == LOP_SUBRK) ? "-" : "/";
                    expr[a] = "(" + getConst(b) + " " + sym + " " + reg(c) + ")";
                    emit("local " + RegName(a, p.numparams, opts) + " = " + expr[a]);
                    break;
                }
                case LOP_AND:
                    expr[a] = "(" + reg(b) + " and " + reg(c) + ")";
                    emit("local " + RegName(a, p.numparams, opts) + " = " + expr[a]);
                    break;
                case LOP_OR:
                    expr[a] = "(" + reg(b) + " or " + reg(c) + ")";
                    emit("local " + RegName(a, p.numparams, opts) + " = " + expr[a]);
                    break;
                case LOP_ANDK:
                    expr[a] = "(" + reg(b) + " and " + getConst(c) + ")";
                    emit("local " + RegName(a, p.numparams, opts) + " = " + expr[a]);
                    break;
                case LOP_ORK:
                    expr[a] = "(" + reg(b) + " or " + getConst(c) + ")";
                    emit("local " + RegName(a, p.numparams, opts) + " = " + expr[a]);
                    break;
                case LOP_CONCAT:
                {
                    std::string s = reg(b);
                    for (int r = b + 1; r <= c; ++r)
                        s += " .. " + reg(r);
                    expr[a] = s;
                    emit("local " + RegName(a, p.numparams, opts) + " = " + s);
                    break;
                }
                case LOP_NOT:
                    expr[a] = "not " + reg(b);
                    emit("local " + RegName(a, p.numparams, opts) + " = " + expr[a]);
                    break;
                case LOP_MINUS:
                    expr[a] = "-" + reg(b);
                    emit("local " + RegName(a, p.numparams, opts) + " = " + expr[a]);
                    break;
                case LOP_LENGTH:
                    expr[a] = "#" + reg(b);
                    emit("local " + RegName(a, p.numparams, opts) + " = " + expr[a]);
                    break;
                case LOP_NEWTABLE:
                case LOP_DUPTABLE:
                    expr[a] = "{}";
                    emit("local " + RegName(a, p.numparams, opts) + " = {}");
                    break;
                case LOP_GETVARARGS:
                    expr[a] = "...";
                    emit("local " + RegName(a, p.numparams, opts) + " = ...");
                    break;
                case LOP_FASTCALL:
                case LOP_FASTCALL1:
                case LOP_FASTCALL2:
                case LOP_FASTCALL2K:
                case LOP_FASTCALL3:
                    expr[a] = BuiltinName(a);
                    break;
                case LOP_JUMPIFNOT:
                    emit("if " + reg(a) + " then -- offset " + std::to_string(d));
                    break;
                case LOP_JUMPIF:
                    emit("if not " + reg(a) + " then -- offset " + std::to_string(d));
                    break;
                case LOP_FORNPREP:
                    emit("for " + RegName(a + 2, p.numparams, opts) + " = " + reg(a + 2) + ", " + reg(a) + ", " + reg(a + 1) + " do");
                    indentLevel++;
                    break;
                case LOP_FORNLOOP:
                    if (indentLevel > 0) indentLevel--;
                    emit("end");
                    break;
                case LOP_FORGPREP:
                case LOP_FORGPREP_INEXT:
                case LOP_FORGPREP_NEXT:
                    emit("for _, _ in " + reg(a) + " do");
                    indentLevel++;
                    break;
                case LOP_FORGLOOP:
                    if (indentLevel > 0) indentLevel--;
                    emit("end");
                    break;
                default:
                    break;
                }

                if (HasAuxWord(op))
                    ++pc;
            }
        }

        static std::string DecompileBytecode(const std::string& bytecode, bool wireEncoded, const Options& opts)
        try
        {
            std::vector<Proto> protos;
            uint32_t mainId = 0;
            std::string error;
            if (!Bytecode::Parse(bytecode, wireEncoded, ClientOffsets::Bytecode::OpcodeWireMultiplier, protos, mainId, error,
                wireEncoded ? 24 : 0))
            {
                LOGF("Decompiler", "Parse failed: bytes=%zu %s", bytecode.size(), error.c_str());
                return "-- Failed to decompile: " + error;
            }

            return Source::Emitter(protos, opts.IndentWidth, opts.UseTabs).emit(mainId);
        }
        catch (const std::exception& error)
        {
            LOGF("Decompiler", "Decompile failed: %s", error.what());
            return std::string("-- Failed to decompile: ") + error.what();
        }
        catch (...)
        {
            LOGF("Decompiler", "Decompile failed with a native exception");
            return "-- Failed to decompile: native exception";
        }

        static Options ReadOptionsFromLua(lua_State* L, int idx)
        {
            Options opts;
            if (lua_isnoneornil(L, idx) || !lua_istable(L, idx))
                return opts;

            idx = lua_absindex(L, idx);
            auto readBool = [&](const char* key, bool& target) {
                lua_getfield(L, idx, key);
                if (lua_isboolean(L, -1))
                    target = lua_toboolean(L, -1) != 0;
                lua_pop(L, 1);
            };
            auto readInt = [&](const char* key, int& target) {
                lua_getfield(L, idx, key);
                if (lua_isnumber(L, -1))
                    target = static_cast<int>(lua_tointeger(L, -1));
                lua_pop(L, 1);
            };

            readBool("ConditionalStructurer", opts.ConditionalStructurer);
            readInt("DoBlockInsertionThreshold", opts.DoBlockInsertionThreshold);
            readBool("SmartVariableRenamer", opts.SmartVariableRenamer);
            readBool("FunctionDeclarations", opts.FunctionDeclarations);
            readBool("GuardClauses", opts.GuardClauses);
            readInt("IndentWidth", opts.IndentWidth);
            readBool("UseTabs", opts.UseTabs);
            return opts;
        }
    }

    int decompile(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TUSERDATA);
        const char* typeName = luaL_typename(L, 1);
        if (!typeName || std::strcmp(typeName, "Instance") != 0)
            luaL_typeerrorL(L, 1, "Instance");

        void** userdata = static_cast<void**>(lua_touserdata(L, 1));
        if (!userdata || !*userdata)
            luaL_argerrorL(L, 1, "invalid instance");

        const uintptr_t scriptPtr = reinterpret_cast<uintptr_t>(*userdata);

        std::string className;
        const int top = lua_gettop(L);
        lua_getfield(L, 1, "ClassName");
        if (lua_isstring(L, -1))
            className = lua_tostring(L, -1);
        lua_settop(L, top);

        if (!Script::IsScriptClass(className))
            luaL_typeerrorL(L, 1, "LocalScript, ModuleScript or Script");

        DecompilerImpl::Options opts = DecompilerImpl::ReadOptionsFromLua(L, 2);

        std::string bytecode;
        bool wireEncoded = true;
        bool fetched = Script::FetchBytecode(scriptPtr, className == "ModuleScript", bytecode);
        LOGF("Decompiler", "decompile(%s@0x%llX) fetched=%d bytecode_bytes=%zu",
            className.c_str(), static_cast<unsigned long long>(scriptPtr), fetched ? 1 : 0, bytecode.size());

        std::string directSource;
        if (!fetched || bytecode.empty())
        {
            bytecode.clear();
            const int srcTop = lua_gettop(L);
            lua_getfield(L, 1, "Source");
            if (lua_isstring(L, -1))
            {
                size_t len = 0;
                const char* src = lua_tolstring(L, -1, &len);
                if (src && len > 0)
                    directSource.assign(src, len);
            }
            lua_settop(L, srcTop);
            wireEncoded = false;
        }

        return Yielding::YieldExecution(L, [bytecode = std::move(bytecode), directSource = std::move(directSource), wireEncoded, opts]() -> Yielded {
            std::string result;
            if (!bytecode.empty())
            {
                result = DecompilerImpl::DecompileBytecode(bytecode, wireEncoded, opts);
            }
            else if (!directSource.empty())
            {
                result = "-- SkidBase V2: available script source\n" + directSource;
            }
            else
            {
                result = "-- SkidBase V2: script bytecode unavailable";
            }

            return [result = std::move(result)](lua_State* thread) -> int {
                lua_pushlstring(thread, result.data(), result.size());
                return 1;
            };
        });
    }

    namespace SaveInstanceImpl
    {
        static const char* kOptionsMetaName = "SaveInstanceOptions";

        struct OptionsData
        {
            std::string FilePath;
            bool IgnoreArchivable = false;
            bool SavePlayerCharacters = false;
            bool SavePlayers = false;
            bool DisableCompression = false;
            bool DecompileScripts = true;
            bool SaveNonCreatable = false;
            bool SaveNilInstances = false;
            bool CopyToClipboard = false;
            int IgnoreListRef = LUA_NOREF;
            int DecompilerOptionsRef = LUA_NOREF;
        };

        struct InstanceNode
        {
            int32_t referent = 0;
            int32_t parentReferent = -1;
            std::string className;
            std::string name;
            bool isService = false;
            bool isScript = false;
            bool wireEncoded = true;
            std::string bytecode;
            std::string source;
        };

        static bool IsCreatableClass(const std::string& cls)
        {
            static const std::unordered_set<std::string> kNonCreatable = {
                "Workspace", "Players", "Lighting", "ReplicatedFirst", "ReplicatedStorage",
                "ServerScriptService", "ServerStorage", "StarterGui", "StarterPack",
                "StarterPlayer", "SoundService", "Chat", "LocalizationService",
                "TestService", "Terrain", "Player", "DataModel", "CoreGui", "CorePackages",
                "RunService", "UserInputService", "TweenService", "HttpService",
                "ContentProvider", "Stats", "Debris", "GuiService", "TextService"
            };
            return kNonCreatable.find(cls) == kNonCreatable.end();
        }

        static OptionsData* CheckOptions(lua_State* L, int idx)
        {
            if (!lua_isuserdata(L, idx))
                return nullptr;
            if (!lua_getmetatable(L, idx))
                return nullptr;
            luaL_getmetatable(L, kOptionsMetaName);
            bool eq = lua_rawequal(L, -1, -2) != 0;
            lua_pop(L, 2);
            return eq ? static_cast<OptionsData*>(lua_touserdata(L, idx)) : nullptr;
        }

        static int L_OptionsGC(lua_State* L)
        {
            if (auto* opts = static_cast<OptionsData*>(lua_touserdata(L, 1)))
            {
                if (opts->IgnoreListRef != LUA_NOREF)
                    lua_unref(L, opts->IgnoreListRef);
                if (opts->DecompilerOptionsRef != LUA_NOREF)
                    lua_unref(L, opts->DecompilerOptionsRef);
                opts->~OptionsData();
            }
            return 0;
        }

        static int L_OptionsIndex(lua_State* L)
        {
            OptionsData* opts = CheckOptions(L, 1);
            if (!opts)
                luaL_error(L, "invalid SaveInstanceOptions");

            const char* key = luaL_checkstring(L, 2);
            if (strcmp(key, "FilePath") == 0) { lua_pushlstring(L, opts->FilePath.data(), opts->FilePath.size()); return 1; }
            if (strcmp(key, "IgnoreArchivable") == 0) { lua_pushboolean(L, opts->IgnoreArchivable); return 1; }
            if (strcmp(key, "SavePlayerCharacters") == 0) { lua_pushboolean(L, opts->SavePlayerCharacters); return 1; }
            if (strcmp(key, "SavePlayers") == 0) { lua_pushboolean(L, opts->SavePlayers); return 1; }
            if (strcmp(key, "DisableCompression") == 0) { lua_pushboolean(L, opts->DisableCompression); return 1; }
            if (strcmp(key, "DecompileScripts") == 0) { lua_pushboolean(L, opts->DecompileScripts); return 1; }
            if (strcmp(key, "SaveNonCreatable") == 0) { lua_pushboolean(L, opts->SaveNonCreatable); return 1; }
            if (strcmp(key, "SaveNilInstances") == 0) { lua_pushboolean(L, opts->SaveNilInstances); return 1; }
            if (strcmp(key, "CopyToClipboard") == 0) { lua_pushboolean(L, opts->CopyToClipboard); return 1; }
            if (strcmp(key, "DecompilerOptions") == 0)
            {
                if (opts->DecompilerOptionsRef != LUA_NOREF)
                    lua_rawgeti(L, LUA_REGISTRYINDEX, opts->DecompilerOptionsRef);
                else
                    lua_newtable(L);
                return 1;
            }
            if (strcmp(key, "IgnoreList") == 0)
            {

                lua_newtable(L);
                if (opts->IgnoreListRef != LUA_NOREF)
                {
                    lua_rawgeti(L, LUA_REGISTRYINDEX, opts->IgnoreListRef);
                    int n = lua_objlen(L, -1);
                    for (int i = 1; i <= n; ++i)
                    {
                        lua_rawgeti(L, -1, i);
                        lua_rawseti(L, -3, i);
                    }
                    lua_pop(L, 1);
                }
                lua_newtable(L);
                lua_pushcfunction(L, [](lua_State* LS) -> int {
                    luaL_error(LS, "IgnoreList copy is read-only; assign a new table to SaveInstanceOptions.IgnoreList");
                    return 0;
                }, "readonly_newindex");
                lua_setfield(L, -2, "__newindex");
                lua_setmetatable(L, -2);
                return 1;
            }

            luaL_error(L, "'%s' is not a valid member of SaveInstanceOptions", key);
            return 0;
        }

        static int L_OptionsNewIndex(lua_State* L)
        {
            OptionsData* opts = CheckOptions(L, 1);
            if (!opts)
                luaL_error(L, "invalid SaveInstanceOptions");

            const char* key = luaL_checkstring(L, 2);
            if (strcmp(key, "FilePath") == 0)
            {
                size_t len = 0;
                const char* s = luaL_checklstring(L, 3, &len);
                opts->FilePath.assign(s, len);
                return 0;
            }
            if (strcmp(key, "IgnoreArchivable") == 0) { luaL_checktype(L, 3, LUA_TBOOLEAN); opts->IgnoreArchivable = lua_toboolean(L, 3) != 0; return 0; }
            if (strcmp(key, "SavePlayerCharacters") == 0) { luaL_checktype(L, 3, LUA_TBOOLEAN); opts->SavePlayerCharacters = lua_toboolean(L, 3) != 0; return 0; }
            if (strcmp(key, "SavePlayers") == 0) { luaL_checktype(L, 3, LUA_TBOOLEAN); opts->SavePlayers = lua_toboolean(L, 3) != 0; return 0; }
            if (strcmp(key, "DisableCompression") == 0) { luaL_checktype(L, 3, LUA_TBOOLEAN); opts->DisableCompression = lua_toboolean(L, 3) != 0; return 0; }
            if (strcmp(key, "DecompileScripts") == 0) { luaL_checktype(L, 3, LUA_TBOOLEAN); opts->DecompileScripts = lua_toboolean(L, 3) != 0; return 0; }
            if (strcmp(key, "SaveNonCreatable") == 0) { luaL_checktype(L, 3, LUA_TBOOLEAN); opts->SaveNonCreatable = lua_toboolean(L, 3) != 0; return 0; }
            if (strcmp(key, "SaveNilInstances") == 0) { luaL_checktype(L, 3, LUA_TBOOLEAN); opts->SaveNilInstances = lua_toboolean(L, 3) != 0; return 0; }
            if (strcmp(key, "CopyToClipboard") == 0) { luaL_checktype(L, 3, LUA_TBOOLEAN); opts->CopyToClipboard = lua_toboolean(L, 3) != 0; return 0; }
            if (strcmp(key, "DecompilerOptions") == 0)
            {
                luaL_checktype(L, 3, LUA_TTABLE);
                if (opts->DecompilerOptionsRef != LUA_NOREF)
                    lua_unref(L, opts->DecompilerOptionsRef);
                lua_pushvalue(L, 3);
                opts->DecompilerOptionsRef = lua_ref(L, -1);
                lua_pop(L, 1);
                return 0;
            }
            if (strcmp(key, "IgnoreList") == 0)
            {
                luaL_checktype(L, 3, LUA_TTABLE);
                if (opts->IgnoreListRef != LUA_NOREF)
                    lua_unref(L, opts->IgnoreListRef);
                lua_newtable(L);
                int n = lua_objlen(L, 3);
                int outIdx = 1;
                for (int i = 1; i <= n; ++i)
                {
                    lua_rawgeti(L, 3, i);
                    if (lua_isuserdata(L, -1))
                        lua_rawseti(L, -2, outIdx++);
                    else
                        lua_pop(L, 1);
                }
                opts->IgnoreListRef = lua_ref(L, -1);
                lua_pop(L, 1);
                return 0;
            }

            luaL_error(L, "'%s' is not a valid member of SaveInstanceOptions", key);
            return 0;
        }

        int L_OptionsNew(lua_State* L)
        {
            luaL_getmetatable(L, kOptionsMetaName);
            if (lua_isnil(L, -1))
            {
                lua_pop(L, 1);
                luaL_newmetatable(L, kOptionsMetaName);
                lua_pushcfunction(L, L_OptionsIndex, "__index");
                lua_setfield(L, -2, "__index");
                lua_pushcfunction(L, L_OptionsNewIndex, "__newindex");
                lua_setfield(L, -2, "__newindex");
                lua_pushcfunction(L, L_OptionsGC, "__gc");
                lua_setfield(L, -2, "__gc");
                lua_pushstring(L, "SaveInstanceOptions");
                lua_setfield(L, -2, "__type");
                lua_pushstring(L, "The metatable is locked");
                lua_setfield(L, -2, "__metatable");
            }

            void* mem = lua_newuserdata(L, sizeof(OptionsData));
            OptionsData* opts = new (mem) OptionsData();

            lua_newtable(L);
            opts->IgnoreListRef = lua_ref(L, -1);
            lua_pop(L, 1);

            lua_getglobal(L, "DecompilerOptions");
            if (lua_istable(L, -1))
            {
                lua_getfield(L, -1, "new");
                if (lua_isfunction(L, -1) && lua_pcall(L, 0, 1, 0) == LUA_OK)
                {
                    opts->DecompilerOptionsRef = lua_ref(L, -1);
                    lua_pop(L, 1);
                }
                else
                {
                    lua_pop(L, 1);
                }
            }
            lua_pop(L, 1);

            lua_pushvalue(L, -2);
            lua_setmetatable(L, -2);
            lua_remove(L, -2);
            return 1;
        }

        static void WriteU32(std::vector<uint8_t>& buf, uint32_t v)
        {
            const uint8_t* p = reinterpret_cast<const uint8_t*>(&v);
            buf.insert(buf.end(), p, p + 4);
        }

        static void WriteChunk(std::vector<uint8_t>& out, const char tag[4], const std::vector<uint8_t>& payload, bool compress)
        {
            out.insert(out.end(), tag, tag + 4);
            if (!compress || payload.empty())
            {
                WriteU32(out, 0);
                WriteU32(out, static_cast<uint32_t>(payload.size()));
                WriteU32(out, 0);
                out.insert(out.end(), payload.begin(), payload.end());
                return;
            }

            WriteU32(out, 0);
            WriteU32(out, static_cast<uint32_t>(payload.size()));
            WriteU32(out, 0);
            out.insert(out.end(), payload.begin(), payload.end());
        }

        static void WriteRbxString(std::vector<uint8_t>& buf, const std::string& s)
        {
            WriteU32(buf, static_cast<uint32_t>(s.size()));
            buf.insert(buf.end(), s.begin(), s.end());
        }

        static void WriteInterleavedI32(std::vector<uint8_t>& buf, const std::vector<int32_t>& vals)
        {
            std::vector<uint32_t> enc(vals.size());
            for (size_t i = 0; i < vals.size(); ++i)
            {
                int32_t v = vals[i];
                enc[i] = (static_cast<uint32_t>(v) << 1) ^ static_cast<uint32_t>(v >> 31);
            }
            for (int byte = 3; byte >= 0; --byte)
            {
                for (uint32_t v : enc)
                    buf.push_back(static_cast<uint8_t>((v >> (byte * 8)) & 0xFFu));
            }
        }

        static std::string SerializeRbxBinary(const std::vector<InstanceNode>& nodes, bool disableCompression)
        {
            std::vector<uint8_t> out;
            static const uint8_t kHeader[32] = {
                '<','r','o','b','l','o','x','!', 0x89, 0xFF, 0x0D, 0x0A, 0x1A, 0x0A,
                0x00, 0x00,
                0x00, 0x00, 0x00, 0x00,
                0x00, 0x00, 0x00, 0x00,
                0,0,0,0,0,0,0,0
            };
            out.insert(out.end(), kHeader, kHeader + 32);

            std::unordered_map<std::string, int32_t> classIds;
            std::vector<std::string> classNames;
            std::vector<std::vector<int32_t>> classRefs;

            for (const auto& node : nodes)
            {
                auto it = classIds.find(node.className);
                int32_t cid = 0;
                if (it == classIds.end())
                {
                    cid = static_cast<int32_t>(classNames.size());
                    classIds[node.className] = cid;
                    classNames.push_back(node.className);
                    classRefs.emplace_back();
                }
                else
                {
                    cid = it->second;
                }
                classRefs[cid].push_back(node.referent);
            }

            const uint32_t classCount = static_cast<uint32_t>(classNames.size());
            const uint32_t instCount = static_cast<uint32_t>(nodes.size());
            memcpy(out.data() + 16, &classCount, 4);
            memcpy(out.data() + 20, &instCount, 4);

            for (size_t cid = 0; cid < classNames.size(); ++cid)
            {
                std::vector<uint8_t> instPayload;
                WriteU32(instPayload, static_cast<uint32_t>(cid));
                WriteRbxString(instPayload, classNames[cid]);
                instPayload.push_back(0);
                WriteU32(instPayload, static_cast<uint32_t>(classRefs[cid].size()));

                std::vector<int32_t> deltas;
                deltas.reserve(classRefs[cid].size());
                int32_t prev = 0;
                for (int32_t r : classRefs[cid])
                {
                    deltas.push_back(r - prev);
                    prev = r;
                }
                WriteInterleavedI32(instPayload, deltas);
                WriteChunk(out, "INST", instPayload, !disableCompression);
            }

            for (size_t cid = 0; cid < classNames.size(); ++cid)
            {
                std::vector<uint8_t> propPayload;
                WriteU32(propPayload, static_cast<uint32_t>(cid));
                WriteRbxString(propPayload, "Name");
                propPayload.push_back(0x01);
                for (int32_t r : classRefs[cid])
                {
                    WriteRbxString(propPayload, nodes[r].name);
                }
                WriteChunk(out, "PROP", propPayload, !disableCompression);

                if (classNames[cid] == "LocalScript" || classNames[cid] == "ModuleScript" || classNames[cid] == "Script")
                {
                    std::vector<uint8_t> srcPayload;
                    WriteU32(srcPayload, static_cast<uint32_t>(cid));
                    WriteRbxString(srcPayload, "Source");
                    srcPayload.push_back(0x01);
                    for (int32_t r : classRefs[cid])
                    {
                        WriteRbxString(srcPayload, nodes[r].source);
                    }
                    WriteChunk(out, "PROP", srcPayload, !disableCompression);
                }
            }

            {
                std::vector<uint8_t> prntPayload;
                prntPayload.push_back(0);
                WriteU32(prntPayload, instCount);
                std::vector<int32_t> childDeltas(instCount);
                std::vector<int32_t> parentDeltas(instCount);
                int32_t prevChild = 0;
                int32_t prevParent = 0;
                for (size_t i = 0; i < nodes.size(); ++i)
                {
                    childDeltas[i] = nodes[i].referent - prevChild;
                    prevChild = nodes[i].referent;
                    parentDeltas[i] = nodes[i].parentReferent - prevParent;
                    prevParent = nodes[i].parentReferent;
                }
                WriteInterleavedI32(prntPayload, childDeltas);
                WriteInterleavedI32(prntPayload, parentDeltas);
                WriteChunk(out, "PRNT", prntPayload, !disableCompression);
            }

            static const char kEndTag[4] = { 'E', 'N', 'D', '\0' };
            static const char kEndBody[] = "</roblox>";
            std::vector<uint8_t> endPayload(kEndBody, kEndBody + sizeof(kEndBody) - 1);
            WriteChunk(out, kEndTag, endPayload, false);

            return std::string(reinterpret_cast<const char*>(out.data()), out.size());
        }

        struct SnapshotJob
        {
            OptionsData Options;
            DecompilerImpl::Options DecompilerOptions;
            std::vector<InstanceNode> Nodes;
            std::unordered_set<uintptr_t> Ignored, Visited;
            std::vector<int32_t> Parents;
            size_t Head = 0;
            int ChildIndex = 1, ChildCount = 0;
            int32_t ChildParent = -1;
            std::filesystem::path Output;
            uint64_t Generation = Shared::StateGeneration.load();
            bool Complete = false, Finished = false;
        };

        static bool ReadField(lua_State* L, int instance, const char* name)
        {
            instance = lua_absindex(L, instance);
            lua_pushcfunction(L, [](lua_State* state) -> int {
                lua_getfield(state, 1, lua_tostring(state, 2));
                return 1;
            }, "saveinstance_read");
            lua_pushvalue(L, instance);
            lua_pushstring(L, name);
            if (lua_pcall(L, 2, 1, 0) == LUA_OK)
                return true;
            lua_pop(L, 1);
            lua_pushnil(L);
            return false;
        }

        static int SnapshotStep(lua_State* L)
        try
        {
            auto& job = *static_cast<SnapshotJob*>(lua_touserdata(L, lua_upvalueindex(1)));
            if (job.Generation != Shared::StateGeneration.load())
                luaL_error(L, "saveinstance: game state changed during snapshot");
            const auto& opts = job.Options;
            const auto& ignoredPtrs = job.Ignored;
            auto& visitedPtrs = job.Visited;
            auto& outNodes = job.Nodes;
            auto& parents = job.Parents;
            const int top = lua_gettop(L);
            luaL_checkstack(L, 16, "saveinstance traversal");
            lua_pushvalue(L, lua_upvalueindex(2));
            const int queue = lua_absindex(L, -1);
            static constexpr size_t MaximumNodes = 1000000;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2);
            for (int work = 0; work < 32 && std::chrono::steady_clock::now() < deadline; ++work)
            {
                lua_settop(L, queue);

                if (job.ChildIndex <= job.ChildCount)
                {
                    if (parents.size() >= MaximumNodes)
                        luaL_error(L, "saveinstance: too many instances");
                    lua_rawgetfield(L, queue, "pendingChildren");
                    lua_rawgeti(L, -1, job.ChildIndex++);
                    parents.push_back(job.ChildParent);
                    lua_rawseti(L, queue, static_cast<int>(parents.size()));
                    if (job.ChildIndex > job.ChildCount)
                    {
                        lua_pushnil(L);
                        lua_rawsetfield(L, queue, "pendingChildren");
                    }
                    continue;
                }
                if (job.Head >= parents.size()) break;
                const size_t head = job.Head++;
                lua_rawgeti(L, queue, static_cast<int>(head + 1));
                const int current = lua_absindex(L, -1);
                lua_pushnil(L);
                lua_rawseti(L, queue, static_cast<int>(head + 1));
                if (!lua_isuserdata(L, current) || strcmp(luaL_typename(L, current), "Instance") != 0)
                    continue;
                void** ud = static_cast<void**>(lua_touserdata(L, current));
                if (!ud || !*ud)
                    continue;
                const uintptr_t ptr = reinterpret_cast<uintptr_t>(*ud);
                if (ignoredPtrs.count(ptr) || !visitedPtrs.insert(ptr).second)
                    continue;

                if (!opts.IgnoreArchivable)
                {
                    ReadField(L, current, "Archivable");
                    const bool skip = lua_isboolean(L, -1) && !lua_toboolean(L, -1);
                    lua_pop(L, 1);
                    if (skip)
                    {
                        ReadField(L, current, "ClassName");
                        const bool dataModel = lua_isstring(L, -1) && strcmp(lua_tostring(L, -1), "DataModel") == 0;
                        lua_pop(L, 1);
                        if (!dataModel) continue;
                    }
                }
                ReadField(L, current, "ClassName");
                std::string className = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
                lua_pop(L, 1);
                if (className.empty() || (!opts.SavePlayers && className == "Player"))
                    continue;
                ReadField(L, current, "Name");
                std::string name = lua_isstring(L, -1) ? lua_tostring(L, -1) : className;
                lua_pop(L, 1);

                const bool container = className == "DataModel";
                int32_t parent = parents[head];
                if (!container)
                {
                    if (outNodes.size() >= MaximumNodes)
                        luaL_error(L, "saveinstance: too many instances");
                    InstanceNode node;
                    node.referent = static_cast<int32_t>(outNodes.size());
                    node.parentReferent = parent;
                    node.className = (!IsCreatableClass(className) && opts.SaveNonCreatable) ? "Folder" : className;
                    node.name = std::move(name);
                    node.isScript = Script::IsScriptClass(className);
                    if (node.isScript && opts.DecompileScripts)
                    {
                        if (!Script::FetchBytecode(ptr, className == "ModuleScript", node.bytecode, false) || node.bytecode.empty())
                        {
                            node.bytecode.clear();
                            ReadField(L, current, "Source");
                            if (lua_isstring(L, -1)) node.source = lua_tostring(L, -1);
                            lua_pop(L, 1);
                            node.wireEncoded = false;
                        }
                    }
                    parent = node.referent;
                    outNodes.push_back(std::move(node));
                }

                ReadField(L, current, "GetChildren");
                if (!lua_isfunction(L, -1)) continue;
                lua_pushvalue(L, current);
                if (lua_pcall(L, 1, 1, 0) == LUA_OK && lua_istable(L, -1))
                {
                    job.ChildCount = lua_objlen(L, -1);
                    job.ChildIndex = 1;
                    job.ChildParent = parent;
                    lua_rawsetfield(L, queue, "pendingChildren");
                }
            }
            lua_settop(L, top);
            job.Complete = job.Head >= parents.size() && job.ChildIndex > job.ChildCount;
            lua_pushboolean(L, job.Complete);
            return 1;
        }
        catch (const std::exception& error)
        {
            luaL_error(L, "saveinstance snapshot: %s", error.what());
        }
        catch (...)
        {
            luaL_error(L, "saveinstance snapshot: native exception");
        }
    }

    int saveinstance(lua_State* L)
    {
        if (lua_isnoneornil(L, 1))
        {
            lua_getglobal(L, "game");
            if (lua_isnil(L, -1))
                luaL_error(L, "saveinstance: 'game' is unavailable");
            if (lua_gettop(L) == 1)
            {

            }
            else
            {
                lua_replace(L, 1);
            }
        }

        try
        {
            luaL_checkstack(L, 20, "saveinstance");
            LOGF("SaveInstance", "Starting bounded iterative snapshot");
            SaveInstanceImpl::OptionsData opts;
            DecompilerImpl::Options decompOpts;
            const bool tableOptions = lua_istable(L, 2);
            if (tableOptions)
            {
                auto booleanOption = [&](const char* name, bool& value) {
                    lua_rawgetfield(L, 2, name);
                    if (!lua_isnil(L, -1))
                    {
                        luaL_checktype(L, -1, LUA_TBOOLEAN);
                        value = lua_toboolean(L, -1) != 0;
                    }
                    lua_pop(L, 1);
                };
                booleanOption("IgnoreArchivable", opts.IgnoreArchivable);
                booleanOption("SavePlayerCharacters", opts.SavePlayerCharacters);
                booleanOption("SavePlayers", opts.SavePlayers);
                booleanOption("DisableCompression", opts.DisableCompression);
                booleanOption("DecompileScripts", opts.DecompileScripts);
                booleanOption("SaveNonCreatable", opts.SaveNonCreatable);
                booleanOption("SaveNilInstances", opts.SaveNilInstances);
                booleanOption("CopyToClipboard", opts.CopyToClipboard);
                lua_rawgetfield(L, 2, "FilePath");
                if (!lua_isnil(L, -1))
                {
                    size_t length = 0;
                    const char* path = luaL_checklstring(L, -1, &length);
                    opts.FilePath.assign(path, length);
                }
                lua_pop(L, 1);
                lua_rawgetfield(L, 2, "DecompilerOptions");
                decompOpts = DecompilerImpl::ReadOptionsFromLua(L, -1);
                lua_pop(L, 1);
            }
            else if (!lua_isnoneornil(L, 2))
            {
                SaveInstanceImpl::OptionsData* userOpts = SaveInstanceImpl::CheckOptions(L, 2);
                if (!userOpts)
                    luaL_argerror(L, 2, "expected an options table or SaveInstanceOptions");
                opts = *userOpts;
                if (userOpts->DecompilerOptionsRef != LUA_NOREF)
                {
                    lua_rawgeti(L, LUA_REGISTRYINDEX, userOpts->DecompilerOptionsRef);
                    decompOpts = DecompilerImpl::ReadOptionsFromLua(L, -1);
                    lua_pop(L, 1);
                }
            }

            std::unordered_set<uintptr_t> ignoredPtrs;
            if (tableOptions || opts.IgnoreListRef != LUA_NOREF)
            {
                if (tableOptions)
                    lua_rawgetfield(L, 2, "IgnoreList");
                else
                    lua_getref(L, opts.IgnoreListRef);
                if (lua_istable(L, -1))
                {
                    int n = lua_objlen(L, -1);
                    for (int i = 1; i <= n; ++i)
                    {
                        lua_rawgeti(L, -1, i);
                        if (lua_isuserdata(L, -1) && strcmp(luaL_typename(L, -1), "Instance") == 0)
                        {
                            void** ud = static_cast<void**>(lua_touserdata(L, -1));
                            if (ud && *ud)
                                ignoredPtrs.insert(reinterpret_cast<uintptr_t>(*ud));
                        }
                        lua_pop(L, 1);
                    }
                }
                lua_pop(L, 1);
            }

            auto* job = new (lua_newuserdatadtor(L, sizeof(SaveInstanceImpl::SnapshotJob), [](lua_State*, void* value) {
                static_cast<SaveInstanceImpl::SnapshotJob*>(value)->~SnapshotJob();
            })) SaveInstanceImpl::SnapshotJob();
            const int jobIndex = lua_absindex(L, -1);
            job->Options = opts;
            job->DecompilerOptions = decompOpts;
            job->Ignored = std::move(ignoredPtrs);
            lua_newtable(L);
            const int queue = lua_absindex(L, -1);
            auto enqueue = [&](int index) {
                index = lua_absindex(L, index);
                lua_pushvalue(L, index);
                job->Parents.push_back(-1);
                lua_rawseti(L, queue, static_cast<int>(job->Parents.size()));
            };
            bool isPlace = false;

            if (lua_isuserdata(L, 1))
            {
                if (strcmp(luaL_typename(L, 1), "Instance") != 0)
                    luaL_typeerror(L, 1, "Instance or {Instance}");
                SaveInstanceImpl::ReadField(L, 1, "ClassName");
                if (lua_isstring(L, -1) && strcmp(lua_tostring(L, -1), "DataModel") == 0)
                    isPlace = true;
                lua_pop(L, 1);

                enqueue(1);
            }
            else if (lua_istable(L, 1))
            {
                int n = lua_objlen(L, 1);
                for (int i = 1; i <= n; ++i)
                {
                    lua_rawgeti(L, 1, i);
                    if (lua_isuserdata(L, -1))
                        enqueue(-1);
                    lua_pop(L, 1);
                }
            }
            else
            {
                luaL_typeerrorL(L, 1, "Instance or {Instance}");
            }

            std::filesystem::path outputPath;
            if (!opts.FilePath.empty() || !opts.CopyToClipboard)
            {
                std::string rel = opts.FilePath;
                if (rel.empty())
                {
                    uint64_t placeId = 0;
                    const int pidTop = lua_gettop(L);
                    lua_getglobal(L, "game");
                    if (lua_isuserdata(L, -1))
                    {
                        SaveInstanceImpl::ReadField(L, -1, "PlaceId");
                        if (lua_isnumber(L, -1))
                            placeId = static_cast<uint64_t>(lua_tonumber(L, -1));
                    }
                    lua_settop(L, pidTop);

                    rel = (isPlace ? "place_" : "model_") + std::to_string(placeId);
                }
                std::filesystem::path relPath(rel);
                if (relPath.is_absolute() || relPath.has_root_name() || rel.find('\0') != std::string::npos)
                    luaL_error(L, "saveinstance: FilePath must stay inside the workspace");
                for (const auto& component : relPath)
                    if (component == "..")
                        luaL_error(L, "saveinstance: FilePath must stay inside the workspace");
                if (!relPath.has_extension())
                    relPath.replace_extension(isPlace ? ".rbxl" : ".rbxm");

                outputPath = Shared::workspace_folder / relPath;
            }

            job->Output = std::move(outputPath);
            lua_pushvalue(L, jobIndex);
            lua_pushvalue(L, queue);
            lua_pushcclosure(L, SaveInstanceImpl::SnapshotStep, "saveinstance_step", 2);
            lua_pushvalue(L, jobIndex);
            lua_pushcclosure(L, [](lua_State* L) -> int {
                auto* job = static_cast<SaveInstanceImpl::SnapshotJob*>(lua_touserdata(L, lua_upvalueindex(1)));
                if (!job->Complete || job->Finished || job->Generation != Shared::StateGeneration.load())
                    luaL_error(L, "saveinstance: snapshot is incomplete, stale, or already written");
                job->Finished = true;
                const auto outputPath = job->Output;
                const bool disableCompression = job->Options.DisableCompression;
                const bool copyToClipboard = job->Options.CopyToClipboard;
                const bool decompileScripts = job->Options.DecompileScripts;
                const auto decompOpts = job->DecompilerOptions;
                LOGF("SaveInstance", "Cooperative snapshot complete: nodes=%zu", job->Nodes.size());
                return Yielding::YieldExecution(L, [nodes = std::move(job->Nodes), outputPath, disableCompression, copyToClipboard, decompileScripts, decompOpts]() mutable -> Yielded {
                try
                {
                    if (decompileScripts)
                    {
                        for (auto& node : nodes)
                        {
                            if (node.isScript && !node.bytecode.empty())
                                node.source = DecompilerImpl::DecompileBytecode(node.bytecode, node.wireEncoded, decompOpts);
                        }
                    }

                    std::string binary = SaveInstanceImpl::SerializeRbxBinary(nodes, disableCompression);

                    if (!outputPath.empty())
                    {
                        std::error_code ec;
                        std::filesystem::create_directories(outputPath.parent_path(), ec);
                        std::ofstream ofs(outputPath, std::ios::binary | std::ios::trunc);
                        if (ofs.is_open())
                        {
                            ofs.write(binary.data(), static_cast<std::streamsize>(binary.size()));
                            ofs.flush();
                            if (!ofs) throw std::runtime_error("output write failed");
                            LOGF("SaveInstance", "Wrote %zu bytes to '%s'", binary.size(), outputPath.string().c_str());
                        }
                        else
                        {
                            throw std::runtime_error("could not open output file");
                        }
                    }

                    if (copyToClipboard && OpenClipboard(nullptr))
                    {
                        EmptyClipboard();
                        HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, binary.size() + 1);
                        if (hMem)
                        {
                            void* dst = GlobalLock(hMem);
                            if (dst)
                            {
                                memcpy(dst, binary.data(), binary.size());
                                static_cast<char*>(dst)[binary.size()] = '\0';
                                GlobalUnlock(hMem);
                                SetClipboardData(CF_TEXT, hMem);
                            }
                            else
                            {
                                GlobalFree(hMem);
                            }
                        }
                        CloseClipboard();
                    }

                    return [](lua_State*) -> int {
                        return 0;
                    };
                }
                catch (const std::exception& e)
                {
                    LOGF("SaveInstance", "saveinstance worker failed: %s", e.what());
                    std::string workerError = e.what();
                    return [workerError](lua_State* errState) -> int {
                        luaL_error(errState, "saveinstance: %s", workerError.c_str());
                        return 0;
                    };
                }
                catch (...)
                {
                    LOGF("SaveInstance", "saveinstance worker failed: unknown exception");
                    return [](lua_State* errState) -> int {
                        luaL_error(errState, "saveinstance: unknown error");
                        return 0;
                    };
                }
                });
            }, "saveinstance_finish", 1);
            return 2;
        }
        catch (const std::exception& e)
        {
            LOGF("SaveInstance", "saveinstance failed: %s", e.what());
            luaL_error(L, "saveinstance: %s", e.what());
            return 0;
        }
        catch (...)
        {
            LOGF("SaveInstance", "saveinstance failed: unknown exception");
            luaL_error(L, "saveinstance: unknown error");
            return 0;
        }
    }
}
