#pragma once

#include <Luau/Bytecode.h>
#include <Luau/BytecodeUtils.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace Miscellaneous::DecompilerImpl::Bytecode
{
    inline constexpr size_t MaximumBytecodeSize = 64u * 1024u * 1024u;
    inline constexpr uint32_t MaximumConstants = 1000000;

    struct Reader
    {
        const uint8_t* data;
        size_t size;
        size_t pos = 0;

        size_t remaining() const noexcept { return size - pos; }
        uint8_t readU8(bool& ok)
        {
            if (!ok || remaining() < 1) { ok = false; return 0; }
            return data[pos++];
        }
        template<typename T> T read(bool& ok)
        {
            T value{};
            if (!ok || remaining() < sizeof(T)) { ok = false; return value; }
            memcpy(&value, data + pos, sizeof(T));
            pos += sizeof(T);
            return value;
        }
        uint32_t readU32(bool& ok) { return read<uint32_t>(ok); }
        double readF64(bool& ok) { return read<double>(ok); }
        float readF32(bool& ok) { return read<float>(ok); }
        uint32_t readVarInt(bool& ok)
        {
            uint32_t value = 0;
            for (unsigned i = 0; i < 5; ++i)
            {
                const uint8_t byte = readU8(ok);
                if (!ok || (i == 4 && byte > 15)) { ok = false; return 0; }
                value |= uint32_t(byte & 127) << (i * 7);
                if (!(byte & 128)) return value;
            }
            ok = false;
            return 0;
        }
        uint64_t readVarInt64(bool& ok)
        {
            uint64_t value = 0;
            for (unsigned i = 0; i < 10; ++i)
            {
                const uint8_t byte = readU8(ok);
                if (!ok || (i == 9 && byte > 1)) { ok = false; return 0; }
                value |= uint64_t(byte & 127) << (i * 7);
                if (!(byte & 128)) return value;
            }
            ok = false;
            return 0;
        }
        void skip(size_t length, bool& ok)
        {
            if (!ok || length > remaining()) { ok = false; return; }
            pos += length;
        }
        std::string readString(size_t length, bool& ok)
        {
            if (!ok || length > remaining()) { ok = false; return {}; }
            std::string value(reinterpret_cast<const char*>(data + pos), length);
            pos += length;
            return value;
        }
    };

    struct Constant
    {
        enum Kind { Nil, Bool, Number, String, Import, Table, Closure, Vector, ClassShape } kind = Nil;
        bool bval = false;
        double nval = 0;
        std::string sval;
        uint32_t uval = 0;
        double vec[4]{};
        std::vector<uint32_t> keys;
        std::vector<int32_t> values;
    };

    struct Proto
    {
        struct Local { std::string name; uint32_t begin = 0, end = 0; uint8_t reg = 0; };
        uint8_t maxstacksize = 0, numparams = 0, nups = 0, isvararg = 0, flags = 0;
        std::vector<uint32_t> code;
        std::vector<Constant> constants;
        std::vector<uint32_t> childProtos;
        uint32_t linedefined = 0;
        std::string debugname;
        std::vector<Local> locals;
    };

    inline uint8_t OpcodeInverse(unsigned multiplier) noexcept
    {
        for (unsigned i = 1; i < 256; i += 2)
            if (((multiplier * i) & 255) == 1) return static_cast<uint8_t>(i);
        return 0;
    }

    inline bool Parse(std::string_view input, bool wireEncoded, unsigned wireMultiplier,
        std::vector<Proto>& output, uint32_t& mainId, std::string& error, size_t allowedTrailerSize = 0)
    {
        output.clear();
        mainId = 0;
        error.clear();
        Reader r{reinterpret_cast<const uint8_t*>(input.data()), input.size()};
        bool ok = true;
        uint32_t currentProto = 0;
        unsigned parsedVersion = 0;
        const auto fail = [&](const char* message) {
            error = std::string(message) + " at byte offset " + std::to_string(r.pos) +
                " (version=" + std::to_string(parsedVersion) + ", proto=" + std::to_string(currentProto) +
                ", remaining=" + std::to_string(r.remaining()) + ")";
            return false;
        };
        if (input.empty() || input.size() > MaximumBytecodeSize) return fail("empty or oversized bytecode");
        const uint8_t version = r.readU8(ok);
        parsedVersion = version;
        if (version == 0) return fail("compiler error bytecode");
        if ((version < LBC_VERSION_MIN || version > LBC_VERSION_MAX) && version != LBC_VERSION_CLASSES)
            return fail("unsupported bytecode version");
        const uint8_t typeVersion = version >= 4 ? r.readU8(ok) : 0;
        if (!ok || (version >= 4 && (typeVersion < LBC_TYPE_VERSION_MIN || typeVersion > LBC_TYPE_VERSION_MAX)))
            return fail("invalid bytecode type version");

        const uint32_t stringCount = r.readVarInt(ok);
        if (!ok || stringCount > r.remaining() || stringCount > MaximumConstants) return fail("invalid string count");
        std::vector<std::string> strings;
        strings.reserve(stringCount);
        for (uint32_t i = 0; i < stringCount; ++i)
        {
            const uint32_t length = r.readVarInt(ok);
            strings.push_back(r.readString(length, ok));
            if (!ok) return fail("truncated string table");
        }

        if (typeVersion == 3)
        {
            bool seen[256]{};
            for (;;)
            {
                const uint8_t index = r.readU8(ok);
                if (!ok) return fail("truncated userdata type map");
                if (index == 0) break;
                const uint32_t name = r.readVarInt(ok);
                if (!ok || seen[index] || name == 0 || name > strings.size()) return fail("invalid userdata type map");
                seen[index] = true;
            }
        }

        const uint32_t count = r.readVarInt(ok);
        if (!ok || count == 0 || count > 131072 || count > r.remaining()) return fail("invalid proto count");
        const uint8_t inverse = wireEncoded ? OpcodeInverse(wireMultiplier) : 1;
        if (!inverse) return fail("invalid opcode wire multiplier");
        std::vector<Proto> protos(count);
        uint32_t totalConstants = 0;
        for (uint32_t pi = 0; pi < count; ++pi)
        {
            currentProto = pi;
            size_t end = input.size();
            if (version >= 12)
            {
                const uint32_t length = r.readVarInt(ok);
                if (!ok || length == 0 || length > r.remaining()) return fail("invalid proto byte size");
                end = r.pos + length;
                r.size = end;
            }
            Proto& p = protos[pi];
            p.maxstacksize = r.readU8(ok);
            p.numparams = r.readU8(ok);
            p.nups = r.readU8(ok);
            p.isvararg = r.readU8(ok);
            if (!ok)
                return fail("invalid proto header");
            if (version >= 4)
            {
                p.flags = r.readU8(ok);
                const uint32_t length = r.readVarInt(ok);
                r.skip(length, ok);
            }
            const uint32_t codeSize = r.readVarInt(ok);
            if (!ok || codeSize == 0 || codeSize > 1000000 || codeSize > r.remaining() / 4)
                return fail("invalid instruction count");
            p.code.resize(codeSize);
            for (uint32_t& word : p.code) word = r.readU32(ok);
            for (size_t pc = 0; pc < p.code.size();)
            {
                const uint8_t op = static_cast<uint8_t>((p.code[pc] & 255) * inverse);
                if (op >= LOP__COUNT) return fail("unsupported opcode");
                p.code[pc] = (p.code[pc] & ~255u) | op;
                const size_t length = static_cast<size_t>(Luau::getOpLength(static_cast<LuauOpcode>(op)));
                if (length > p.code.size() - pc) return fail("truncated instruction AUX word");
                pc += length;
            }

            const uint32_t constants = r.readVarInt(ok);
            if (!ok || constants > r.remaining() || constants > MaximumConstants - totalConstants)
                return fail("invalid constant count");
            totalConstants += constants;
            p.constants.resize(constants);
            for (Constant& k : p.constants)
            {
                const uint8_t tag = r.readU8(ok);
                switch (tag)
                {
                case LBC_CONSTANT_NIL: break;
                case LBC_CONSTANT_BOOLEAN:
                    k.kind = Constant::Bool;
                    k.bval = r.readU8(ok) != 0;
                    break;
                case LBC_CONSTANT_NUMBER:
                    k.kind = Constant::Number;
                    k.nval = r.readF64(ok);
                    break;
                case LBC_CONSTANT_STRING:
                {
                    k.kind = Constant::String;
                    const uint32_t name = r.readVarInt(ok);
                    if (!ok || name == 0 || name > strings.size()) return fail("invalid constant string index");
                    k.sval = strings[name - 1];
                    break;
                }
                case LBC_CONSTANT_IMPORT:
                    k.kind = Constant::Import;
                    k.uval = r.readU32(ok);
                    break;
                case LBC_CONSTANT_TABLE:
                case LBC_CONSTANT_TABLE_WITH_CONSTANTS:
                {
                    k.kind = Constant::Table;
                    const uint32_t keys = r.readVarInt(ok);
                    if (!ok || keys > r.remaining()) return fail("invalid table shape size");
                    for (uint32_t j = 0; j < keys; ++j)
                    {
                        const uint32_t key = r.readVarInt(ok);
                        if (!ok || key >= constants) return fail("invalid table shape key");
                        k.keys.push_back(key);
                        if (tag == LBC_CONSTANT_TABLE_WITH_CONSTANTS)
                        {
                            const int32_t value = static_cast<int32_t>(r.readU32(ok));
                            if (!ok || value >= static_cast<int32_t>(constants)) return fail("invalid table shape value");
                            k.values.push_back(value);
                        }
                    }
                    break;
                }
                case LBC_CONSTANT_CLOSURE:
                    k.kind = Constant::Closure;
                    k.uval = r.readVarInt(ok);
                    if (!ok || k.uval >= pi) return fail("invalid closure proto index");
                    break;
                case LBC_CONSTANT_VECTOR:
                case LBC_CONSTANT_VECTORD:
                    k.kind = Constant::Vector;
                    for (double& component : k.vec)
                        component = tag == LBC_CONSTANT_VECTOR ? r.readF32(ok) : r.readF64(ok);
                    break;
                case LBC_CONSTANT_CLASS_SHAPE:
                {
                    k.kind = Constant::ClassShape;
                    k.uval = r.readVarInt(ok);
                    const uint8_t privateProps = r.readU8(ok), privateMethods = r.readU8(ok);
                    const uint32_t props = r.readVarInt(ok), methods = r.readVarInt(ok);
                    if (!ok || k.uval >= constants || props < privateProps || methods < privateMethods ||
                        props > r.remaining() || methods > r.remaining() - props)
                        return fail("invalid class shape");
                    const uint32_t members = (props - privateProps) + (methods - privateMethods);
                    for (uint32_t j = 0; j < members; ++j)
                        if (r.readVarInt(ok) >= constants || !ok) return fail("invalid class member index");
                    break;
                }
                default: return fail("unsupported constant tag");
                }
                if (!ok) return fail("truncated constant data");
            }
            for (Constant& k : p.constants)
            {
                if (k.kind != Constant::Import) continue;
                const uint32_t parts = k.uval >> 30;
                if (parts == 0) return fail("invalid import path");
                for (uint32_t part = 0; part < parts; ++part)
                {
                    const uint32_t index = (k.uval >> (20 - part * 10)) & 1023;
                    if (index >= constants || p.constants[index].kind != Constant::String) return fail("invalid import constant");
                    if (part) k.sval += '.';
                    k.sval += p.constants[index].sval;
                }
            }
            const uint32_t children = r.readVarInt(ok);
            if (!ok || children > 65536 || children > r.remaining()) return fail("invalid child proto count");
            p.childProtos.resize(children);
            for (uint32_t& child : p.childProtos)
            {
                child = r.readVarInt(ok);
                if (!ok || child >= pi) return fail("invalid or cyclic child proto index");
            }
            p.linedefined = r.readVarInt(ok);
            const uint32_t name = r.readVarInt(ok);
            if (!ok || name > strings.size()) return fail("invalid debug name");
            if (name) p.debugname = strings[name - 1];
            const uint8_t lines = r.readU8(ok);
            if (lines > 1) return fail("invalid line info flag");
            if (lines)
            {
                const uint8_t gap = r.readU8(ok);
                if (!ok || gap > 31) return fail("invalid line info gap");
                r.skip(codeSize, ok);
                const uint32_t intervals = ((codeSize - 1) >> gap) + 1;
                r.skip(size_t(intervals) * 4, ok);
            }
            const uint8_t debug = r.readU8(ok);
            if (debug > 1) return fail("invalid debug info flag");
            if (debug)
            {
                const uint32_t locals = r.readVarInt(ok);
                if (!ok || locals > r.remaining() / 4) return fail("invalid local variable count");
                for (uint32_t j = 0; j < locals; ++j)
                {
                    const uint32_t localName = r.readVarInt(ok), begin = r.readVarInt(ok), finish = r.readVarInt(ok);
                    const uint8_t reg = r.readU8(ok);
                    if (!ok || localName > strings.size() || begin > finish || finish > codeSize)
                        return fail("invalid local variable info");
                    if (localName) p.locals.push_back({strings[localName - 1], begin, finish, reg});
                }
                const uint32_t upvalues = r.readVarInt(ok);
                if (!ok || upvalues > r.remaining()) return fail("invalid debug upvalue count");
                for (uint32_t j = 0; j < upvalues; ++j)
                    if (r.readVarInt(ok) > strings.size() || !ok) return fail("invalid upvalue name");
            }
            if (version >= 11)
            {
                const uint32_t feedback = r.readVarInt(ok);
                if (!ok || feedback > r.remaining() / 2) return fail("invalid feedback count");
                for (uint32_t j = 0; j < feedback; ++j)
                {
                    const uint8_t kind = r.readU8(ok);
                    const uint32_t value = r.readVarInt(ok);
                    if (!ok || (kind != LFT_CALLTARGET && kind != LFT_CONSTRUCT) ||
                        (kind == LFT_CALLTARGET && value >= codeSize) || (kind == LFT_CONSTRUCT && value >= constants))
                        return fail("invalid feedback slot");
                }
            }
            if (version >= 12 && (p.flags & LPF_INLINABLE)) (void)r.readVarInt64(ok);
            if (!ok) return fail("truncated proto");
            if (version >= 12)
            {
                r.pos = end;
                r.size = input.size();
            }
        }
        mainId = r.readVarInt(ok);
        if (!ok || mainId >= count) return fail("invalid main proto");

        if (r.remaining() != 0 && (allowedTrailerSize == 0 || r.remaining() != allowedTrailerSize))
            return fail("unexpected trailing bytecode data");
        output.swap(protos);
        return true;
    }
}
