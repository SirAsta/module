#include <Engine/environment/libs/reflection/reflection.hpp>
#include <Engine/environment/env.hpp>
#include <lgc.h>
#include <lmem.h>

#include <Support/Utils.hpp>
#include <Support/Globals.hpp>
#include <Engine/update.hpp>
#include <Support/Log.hpp>
#include <array>
#include <mutex>

namespace Reflection
{

    inline std::unordered_map<uintptr_t, std::unordered_map<uintptr_t, bool>> scriptable_overrides;
    inline std::unordered_map<uintptr_t, std::unordered_map<std::string, CallbackRecord>> callback_values;

    template<typename T>
    static bool read_value(std::uintptr_t address, T& result)
    {
        static_assert(std::is_trivially_copyable_v<T>);

        if (!address || !can_read(address, sizeof(T)))
            return false;

        __try
        {
            std::memcpy(&result, reinterpret_cast<const void*>(address), sizeof(T));
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    static inline bool client_address(uintptr_t address, size_t size) noexcept
    {
        __try
        {
            const uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
            const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
            if (!base || dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) return false;
            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
            if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return false;
            const size_t imageSize = nt->OptionalHeader.SizeOfImage;
            return address >= base && address - base < imageSize && size <= imageSize - (address - base);
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    static inline bool client_function(uintptr_t address) noexcept
    {
        MEMORY_BASIC_INFORMATION info{};
        return client_address(address, 1) && VirtualQuery(reinterpret_cast<void*>(address), &info, sizeof(info)) &&
            info.State == MEM_COMMIT && !(info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) &&
            (info.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
    }

    namespace Checker {
        static bool CheckPointer(uintptr_t Address) {
            __try {
                if (Address < 0x10000) {
                    return false;
                }

                MEMORY_BASIC_INFORMATION MemoryInfo = {};
                if (VirtualQuery(reinterpret_cast<LPCVOID>(Address), &MemoryInfo, sizeof(MemoryInfo)) == 0) {
                    return false;
                }

                if (MemoryInfo.State != MEM_COMMIT) {
                    return false;
                }

                if (MemoryInfo.Protect & (PAGE_GUARD | PAGE_NOACCESS)) {
                    return false;
                }

                return (MemoryInfo.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                    PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
            }
            __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }
    }

    static inline uintptr_t lookup_property_exact(lua_State* L, uintptr_t instance, const char* propName)
    {
        if (!instance || !propName || !propName[0] ||
            !client_address(reinterpret_cast<uintptr_t>(Roblox::KTable), sizeof(uintptr_t)) ||
            !can_read(reinterpret_cast<uintptr_t>(Roblox::KTable)) ||
            !client_function(ClientOffsets::RobloxProperty::InternPropertyName) ||
            !client_function(ClientOffsets::RobloxProperty::GetProperty))
            return 0;
        uintptr_t classDescriptor = 0, bucketIndices = 0, propertyTable = 0;
        uint32_t mask = 0;
        constexpr uintptr_t map = ClientOffsets::RobloxProperty::PropertyMapOffset;
        if (!read_value(instance + ClientOffsets::Instance::ClassDescriptor, classDescriptor) || !classDescriptor ||
            !read_value(classDescriptor + map + 8, bucketIndices) || !bucketIndices ||
            !read_value(classDescriptor + map + 16, propertyTable) || !propertyTable ||
            !read_value(classDescriptor + ClientOffsets::MemberMap::Mask, mask) || mask >= 8192 ||
            !can_read(bucketIndices, (size_t(mask) + 1) * sizeof(uint32_t)) ||
            !can_read(propertyTable, (size_t(mask) + 1) * 0x10))
            return 0;
        LookupResult lookup{};
        lookup.missing = 1;
        __try
        {
            const uintptr_t key = Roblox::InternName(propName);
            if (!key) return 0;
            Roblox::GetProperty(classDescriptor + map, &lookup, &key, 0);
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
        if (lookup.missing || lookup.index > mask) return 0;
        uint32_t mapped = 0;
        uintptr_t descriptor = 0;
        if (!read_value(bucketIndices + size_t(lookup.index) * sizeof(uint32_t), mapped) ||
            !read_value(propertyTable + size_t(mapped & mask) * 0x10, descriptor) ||
            !can_read(descriptor + ClientOffsets::Property::Flags, sizeof(uint32_t))) return 0;
        const char* name = get_property_name(descriptor);
        if (name && strcmp(name, propName) == 0) return descriptor;
        return 0;
    }

    static inline void collect_class_properties(std::uintptr_t classDescriptor, std::vector<uintptr_t>& props)
    {
        constexpr std::uintptr_t PropertyTableOffset = ClientOffsets::RobloxProperty::PropertyMapOffset + 0x10;
        constexpr std::uintptr_t BucketMaskOffset = ClientOffsets::MemberMap::Mask;
        constexpr std::uintptr_t PropertyEntrySize = 0x10;

        std::uintptr_t propertyTable = 0;
        std::uint32_t bucketMask = 0;
        if (!read_value(classDescriptor + PropertyTableOffset, propertyTable) || !propertyTable)
            return;
        if (!read_value(classDescriptor + BucketMaskOffset, bucketMask) || bucketMask == 0xFFFFFFFFu)
            return;

        const std::uint32_t slots = bucketMask + 1;
        if (slots > 8192)
            return;

        for (std::uint32_t i = 0; i < slots; ++i)
        {
            std::uintptr_t descriptor = 0;
            if (!read_value(propertyTable + static_cast<std::uintptr_t>(i) * PropertyEntrySize, descriptor) || !descriptor)
                continue;
            if (can_read(descriptor + Offsets::Instance::PropertyDescriptorBitFlags, sizeof(uint32_t)) &&
                get_property_name(descriptor))
            {
                props.push_back(descriptor);
            }
        }
    }

    static inline bool ktable_ready() noexcept
    {
        const uintptr_t table = reinterpret_cast<uintptr_t>(Roblox::KTable);
        return client_address(table, sizeof(uintptr_t)) && can_read(table);
    }

    struct GetSetInfo
    {
        uintptr_t TypeInfo = 0;
        uintptr_t GetSet = 0;
        uintptr_t GetSetRef = 0;
        uintptr_t Getter = 0;
        uintptr_t Setter = 0;
        uintptr_t ReferenceGetter = 0;
        ReflectionTypes Type = ReflectionTypes::Void;
    };

    static inline bool read_getset_info(uintptr_t descriptor, GetSetInfo& info, bool writing) noexcept
    {
        GetSetInfo candidate;
        int type = -1;
        if (!read_value(descriptor + ClientOffsets::Property::TypeInfo, candidate.TypeInfo) || !candidate.TypeInfo ||
            !read_value(candidate.TypeInfo + ClientOffsets::TypeInfo::TypeNum, type) ||
            type <= static_cast<int>(ReflectionTypes::Void) || type >= static_cast<int>(ReflectionTypes::Max) ||
            !read_value(descriptor + ClientOffsets::Property::GetSet, candidate.GetSet) ||
            !read_value(descriptor + ClientOffsets::Property::GetSetRef, candidate.GetSetRef)) return false;
        candidate.Type = static_cast<ReflectionTypes>(type);
        uintptr_t vtable = 0;
        if (candidate.GetSet)
        {
            if (!read_value(candidate.GetSet, vtable) || !vtable) return false;
            if (writing)
            {
                if (!read_value(vtable + ClientOffsets::Property::GetSetVftSetter, candidate.Setter)) return false;
            }
            else if (!read_value(vtable + ClientOffsets::Property::GetSetVftGetter, candidate.Getter)) return false;
        }
        else if (!writing)
        {
            if (!read_value(descriptor, vtable) || !vtable ||
                !read_value(vtable + ClientOffsets::Property::RefDescriptorVftGetValue, candidate.ReferenceGetter) ||
                !candidate.ReferenceGetter) return false;
        }

        info = candidate;
        return true;
    }

    static inline bool query_is_scriptable(lua_State* L, int instIdx, int propIdx)
    {
        const int top = lua_gettop(L);
        lua_pushcfunction(L, isscriptable, "isscriptable");
        lua_pushvalue(L, lua_absindex(L, instIdx));
        lua_pushvalue(L, lua_absindex(L, propIdx));
        if (lua_pcall(L, 2, 1, 0) != LUA_OK)
        {
            lua_settop(L, top);
            return false;
        }
        const bool result = lua_toboolean(L, -1) != 0;
        lua_settop(L, top);
        return result;
    }

    static inline bool apply_set_scriptable(lua_State* L, int instIdx, int propIdx, bool state)
    {
        const int top = lua_gettop(L);
        lua_pushcfunction(L, setscriptable, "setscriptable");
        lua_pushvalue(L, lua_absindex(L, instIdx));
        lua_pushvalue(L, lua_absindex(L, propIdx));
        lua_pushboolean(L, state ? 1 : 0);
        if (lua_pcall(L, 3, 1, 0) != LUA_OK)
        {
            lua_settop(L, top);
            return false;
        }
        const bool previous = lua_toboolean(L, -1) != 0;
        lua_settop(L, top);
        return previous;
    }

    struct ScriptableRestoreGuard
    {
        lua_State* L = nullptr;
        int InstIdx = 0;
        int PropIdx = 0;
        bool Previous = false;
        bool Active = false;
        uintptr_t Instance = 0;
        uintptr_t Descriptor = 0;
        bool HadOverride = false;

        ScriptableRestoreGuard(lua_State* state, int instIdx, int propIdx, bool previous, uintptr_t instance, uintptr_t descriptor)
            : L(state), InstIdx(lua_absindex(state, instIdx)), PropIdx(lua_absindex(state, propIdx)), Previous(previous),
              Active(true), Instance(instance), Descriptor(descriptor)
        {
            const auto entry = scriptable_overrides.find(instance);
            HadOverride = entry != scriptable_overrides.end() && entry->second.contains(descriptor);
            apply_set_scriptable(L, InstIdx, PropIdx, true);
        }

        ~ScriptableRestoreGuard()
        {
            if (Active)
            {
                apply_set_scriptable(L, InstIdx, PropIdx, Previous);
                if (!HadOverride)
                {
                    auto entry = scriptable_overrides.find(Instance);
                    if (entry != scriptable_overrides.end())
                    {
                        entry->second.erase(Descriptor);
                        if (entry->second.empty()) scriptable_overrides.erase(entry);
                    }
                }
            }
        }

        ScriptableRestoreGuard(const ScriptableRestoreGuard&) = delete;
        ScriptableRestoreGuard& operator=(const ScriptableRestoreGuard&) = delete;
    };

    struct HiddenFlagGuard
    {
        uintptr_t Descriptor = 0;
        uint32_t Original = 0;
        bool Applied = false;
        bool Ready = false;

        explicit HiddenFlagGuard(uintptr_t prop) noexcept
        {
            const uintptr_t address = prop + Offsets::Instance::PropertyDescriptorBitFlags;
            if (!can_read(address, sizeof(uint32_t)))
                return;
            if (!read_value(address, Original)) return;
            if (Original & Offsets::Instance::ScriptableMask)
            {
                Ready = true;
                return;
            }
            if (!seh_write_u32(address, Original | static_cast<uint32_t>(Offsets::Instance::ScriptableMask)))
                return;
            Descriptor = prop;
            Applied = true;
            Ready = true;
        }

        ~HiddenFlagGuard() noexcept
        {
            if (Applied)
            {
                const uintptr_t address = Descriptor + Offsets::Instance::PropertyDescriptorBitFlags;
                uint32_t current = 0;
                if (read_value(address, current))
                    seh_write_u32(address, (current & ~static_cast<uint32_t>(Offsets::Instance::ScriptableMask)) |
                        (Original & static_cast<uint32_t>(Offsets::Instance::ScriptableMask)));
            }
        }

        HiddenFlagGuard(const HiddenFlagGuard&) = delete;
        HiddenFlagGuard& operator=(const HiddenFlagGuard&) = delete;
    };

    static inline std::recursive_mutex hidden_property_mutex;

    static lua_CFunction property_bridge(ReflectionTypes type, bool writing)
    {

        switch (type)
        {
        case ReflectionTypes::Bool: case ReflectionTypes::Int: case ReflectionTypes::Int64:
        case ReflectionTypes::Float: case ReflectionTypes::Double: case ReflectionTypes::String:
        case ReflectionTypes::ProtectedString: case ReflectionTypes::Instance: case ReflectionTypes::Instances:
        case ReflectionTypes::Ray: case ReflectionTypes::Vector2: case ReflectionTypes::Vector3:
        case ReflectionTypes::Vector2Int16: case ReflectionTypes::Vector3Int16: case ReflectionTypes::Rect2d:
        case ReflectionTypes::CoordinateFrame: case ReflectionTypes::Color3: case ReflectionTypes::Color3uint8:
        case ReflectionTypes::UDim: case ReflectionTypes::UDim2: case ReflectionTypes::Faces:
        case ReflectionTypes::Axes: case ReflectionTypes::Region3: case ReflectionTypes::Region3Int16:
        case ReflectionTypes::CellId: case ReflectionTypes::GuidData: case ReflectionTypes::PhysicalProperties:
        case ReflectionTypes::BrickColor: case ReflectionTypes::SystemAddress: case ReflectionTypes::BinaryString:
        case ReflectionTypes::Surface: case ReflectionTypes::CollectionHandle: case ReflectionTypes::Enum:
        case ReflectionTypes::Property: case ReflectionTypes::Tuple: case ReflectionTypes::ValueArray:
        case ReflectionTypes::ValueTable: case ReflectionTypes::ValueMap: case ReflectionTypes::Variant:
        case ReflectionTypes::GenericFunction: case ReflectionTypes::WeakFunctionRef: case ReflectionTypes::ColorSequence:
        case ReflectionTypes::ColorSequenceKeypoint: case ReflectionTypes::NumberRange: case ReflectionTypes::NumberSequence:
        case ReflectionTypes::NumberSequenceKeypoint: case ReflectionTypes::InputObject: case ReflectionTypes::Connection:
        case ReflectionTypes::ContentId: case ReflectionTypes::DescribedBase: case ReflectionTypes::RefType:
        case ReflectionTypes::QFont: case ReflectionTypes::QDir: case ReflectionTypes::EventInstance:
        case ReflectionTypes::TweenInfo: case ReflectionTypes::DockWidgetPluginGuiInfo: case ReflectionTypes::PluginDrag:
        case ReflectionTypes::Random: case ReflectionTypes::PathWaypoint: case ReflectionTypes::FloatCurveKey:
        case ReflectionTypes::RotationCurveKey: case ReflectionTypes::ValueCurveKey: case ReflectionTypes::SharedString:
        case ReflectionTypes::DateTime: case ReflectionTypes::RaycastParams: case ReflectionTypes::RaycastResult:
        case ReflectionTypes::OverlapParams: case ReflectionTypes::LazyTable: case ReflectionTypes::DebugTable:
        case ReflectionTypes::CatalogSearchParams: case ReflectionTypes::OptionalCoordinateFrame: case ReflectionTypes::CSGPropertyData:
        case ReflectionTypes::UniqueId: case ReflectionTypes::Font: case ReflectionTypes::SharedTable:
        case ReflectionTypes::SharedTableIterator: case ReflectionTypes::AnimationMask: case ReflectionTypes::AnimationPose:
        case ReflectionTypes::ClipEvaluator: case ReflectionTypes::OpenCloudModel: case ReflectionTypes::InstanceRef:
        case ReflectionTypes::SecurityCapabilities: case ReflectionTypes::ArticulatedJoint: case ReflectionTypes::AnimationContext:
        case ReflectionTypes::Secret: case ReflectionTypes::Buffer: case ReflectionTypes::Path2DControlPoint:
        case ReflectionTypes::ReplicationPV: case ReflectionTypes::FacsReplicationData: case ReflectionTypes::AnimationMaskModifier:
        case ReflectionTypes::Content: case ReflectionTypes::NetAssetHandle: case ReflectionTypes::NetAssetRef:
        case ReflectionTypes::Object: case ReflectionTypes::AdReward: case ReflectionTypes::AssetContentMap:
        case ReflectionTypes::SlimReplicationData: case ReflectionTypes::User: case ReflectionTypes::WebViewParams:
        case ReflectionTypes::AnimTrackPlayState: case ReflectionTypes::AnimTrackMetadata: case ReflectionTypes::AnimTrackWeight:
        case ReflectionTypes::ScopedInstanceIdentity: case ReflectionTypes::ReplicatingVectorView:
            return writing ? protected_setfield : protected_getfield;
        case ReflectionTypes::Void: case ReflectionTypes::Max:
            return nullptr;
        }
        return nullptr;
    }
}
