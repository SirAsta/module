#pragma once

#include <lstate.h>
#include <lualib.h>
#include <Windows.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <string>
#include <type_traits>
#include <cstring>

namespace Reflection
{
    enum class ReflectionTypes : int
    {
        Void = 0x00, Bool = 0x01, Int = 0x02, Int64 = 0x03, Float = 0x04, Double = 0x05,
        String = 0x06, ProtectedString = 0x07, Instance = 0x08, Instances = 0x09, Ray = 0x0a,
        Vector2 = 0x0b, Vector3 = 0x0c, Vector2Int16 = 0x0d, Vector3Int16 = 0x0e, Rect2d = 0x0f,
        CoordinateFrame = 0x10, Color3 = 0x11, Color3uint8 = 0x12, UDim = 0x13, UDim2 = 0x14,
        Faces = 0x15, Axes = 0x16, Region3 = 0x17, Region3Int16 = 0x18, CellId = 0x19, GuidData = 0x1a,
        PhysicalProperties = 0x1b, BrickColor = 0x1c, SystemAddress = 0x1d, BinaryString = 0x1e,
        Surface = 0x1f, CollectionHandle = 0x20, Enum = 0x21, Property = 0x22, Tuple = 0x23,
        ValueArray = 0x24, ValueTable = 0x25, ValueMap = 0x26, Variant = 0x27, GenericFunction = 0x28,
        WeakFunctionRef = 0x29, ColorSequence = 0x2a, ColorSequenceKeypoint = 0x2b, NumberRange = 0x2c,
        NumberSequence = 0x2d, NumberSequenceKeypoint = 0x2e, InputObject = 0x2f, Connection = 0x30,
        ContentId = 0x31, DescribedBase = 0x32, RefType = 0x33, QFont = 0x34, QDir = 0x35,
        EventInstance = 0x36, TweenInfo = 0x37, DockWidgetPluginGuiInfo = 0x38, PluginDrag = 0x39,
        Random = 0x3a, PathWaypoint = 0x3b, FloatCurveKey = 0x3c, RotationCurveKey = 0x3d,
        ValueCurveKey = 0x3e, SharedString = 0x3f, DateTime = 0x40, RaycastParams = 0x41,
        RaycastResult = 0x42, OverlapParams = 0x43, LazyTable = 0x44, DebugTable = 0x45,
        CatalogSearchParams = 0x46, OptionalCoordinateFrame = 0x47, CSGPropertyData = 0x48,
        UniqueId = 0x49, Font = 0x4a, SharedTable = 0x4b, SharedTableIterator = 0x4c,
        AnimationMask = 0x4d, AnimationPose = 0x4e, ClipEvaluator = 0x4f, OpenCloudModel = 0x50,
        InstanceRef = 0x51, SecurityCapabilities = 0x52, ArticulatedJoint = 0x53, AnimationContext = 0x54,
        Secret = 0x55, Buffer = 0x56, Path2DControlPoint = 0x57, ReplicationPV = 0x58,
        FacsReplicationData = 0x59, AnimationMaskModifier = 0x5a, Content = 0x5b, NetAssetHandle = 0x5c,
        NetAssetRef = 0x5d, Object = 0x5e, AdReward = 0x5f, AssetContentMap = 0x60,
        SlimReplicationData = 0x61, User = 0x62, WebViewParams = 0x63, AnimTrackPlayState = 0x64,
        AnimTrackMetadata = 0x65, AnimTrackWeight = 0x66, ScopedInstanceIdentity = 0x67,
        ReplicatingVectorView = 0x68, Max = 0x69,
    };
    static_assert(sizeof(ReflectionTypes) == sizeof(int));

    static int funcnameinc = 0;

    struct CallbackRecord
    {
        int FunctionRef = LUA_NOREF;
        uint64_t Generation = 0;
    };

    extern std::unordered_map<uintptr_t, std::unordered_map<uintptr_t, bool>> scriptable_overrides;
    extern std::unordered_map<uintptr_t, std::unordered_map<std::string, CallbackRecord>> callback_values;

    bool can_read(uintptr_t address, size_t size = sizeof(uintptr_t)) noexcept;

    uintptr_t seh_read_ptr(uintptr_t addr) noexcept;
    bool seh_write_u32(uintptr_t addr, uint32_t val) noexcept;
    uint32_t seh_read_u32(uintptr_t addr) noexcept;

    template<typename T>
    static bool read_value(std::uintptr_t address, T& result);

    namespace Checker {
        static bool CheckPointer(uintptr_t Address);
    }

    const char* get_property_name(uintptr_t prop);
    uintptr_t get_instance_prop_by_name(lua_State* L, uintptr_t instance, const char* propName);
    std::vector<uintptr_t> get_all_properties_for_instance(uintptr_t instance);
    void ResetLibraryState();
    void TrackCallbackValue(lua_State* L, int instanceIndex, int propertyIndex, int valueIndex);
    void ClearTrackedCallback(lua_State* L, int instanceIndex, int propertyIndex);
    bool resolve_property(lua_State* L, std::uintptr_t& out_instance, std::uintptr_t& out_prop);
    bool read_scriptable_flag(uintptr_t prop) noexcept;
    void write_scriptable_flag(uintptr_t prop, bool state) noexcept;

    struct ScopedScriptable
    {
        uintptr_t Descriptor = 0;
        uint32_t OriginalFlags = 0;
        bool Applied = false;

        ScopedScriptable(lua_State* L, int udIndex, const char* propName) noexcept;
        ~ScopedScriptable() noexcept;

        ScopedScriptable(const ScopedScriptable&) = delete;
        ScopedScriptable& operator=(const ScopedScriptable&) = delete;
    };
    int get_property_type(uintptr_t prop);
    uintptr_t get_property_getter(uintptr_t prop);
    uintptr_t get_property_setter(uintptr_t prop);

    int protected_getfield(lua_State* L);
    int protected_setfield(lua_State* L);
    bool set_property_value(lua_State* L, int instanceIndex, int propertyIndex, int valueIndex);

    int isscriptable(lua_State* L);
    int setscriptable(lua_State* L);
    int gethiddenproperty(lua_State* L);
    int sethiddenproperty(lua_State* L);
    int gethiddenproperties(lua_State* L);
    int getproperties(lua_State* L);
    int getcallbackvalue(lua_State* L);
    int setcallbackvalue(lua_State* L);
    int getpcd(lua_State* L);

    void register_lib(lua_State* L);
}
