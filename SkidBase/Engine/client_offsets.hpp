#pragma once
#include <cstdint>
#include <cstddef>
#include <Windows.h>
#include <memory>
#include <string>

struct lua_State;

#define REBASE(Address) ((Address) == 0 ? uintptr_t{0} : ((Address) + reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr))))

typedef enum { SUCCESS, YIELD, ERR } CoroutineResult;

namespace Roblox
{
    struct LiveThreadRef {
        int _Refs;
        char Pad0[0x24];
        lua_State* thread;
        int32_t    thread_ref;
        int32_t    objectId;
    };

    struct debugger_result_t {
        std::int32_t result;
        std::int32_t unk[0x4];
    };
}

namespace ClientOffsets
{
    const uintptr_t Print                                = REBASE(0x1D4F3E0);
    const uintptr_t RawScheduler                         = REBASE(0x9AAE938);
    const uintptr_t OpcodeLookupTable                    = REBASE(0x76A9B20);
    const uintptr_t AppdataInfoState                     = 0x380;
    const uintptr_t AppdataInfo                          = REBASE(0x14E5F20);
    const uintptr_t SingleSurfaceApp                     = REBASE(0x86018F8);
    const uintptr_t SingleSurfaceAppVft                  = REBASE(0x7007380);
    const uintptr_t LuaVMLoad                            = REBASE(0x1FA1560);
    const uintptr_t FireMouseClick                       = REBASE(0x4355DC0);
    const uintptr_t FireRightMouseClick                  = REBASE(0x4355F60);

    const uintptr_t FireMouseHoverEnter                  = REBASE(0x4357330);
    const uintptr_t FireMouseHoverLeave                  = REBASE(0x43574D0);
    const uintptr_t IsLegalSendEvent                     = REBASE(0x468CBB0);

    const uintptr_t FireTouchInterest                    = REBASE(0x1527330);
    const uintptr_t FireProximityPrompt                  = REBASE(0x36E6440);

    const uintptr_t TaskTable                            = REBASE(0x8CDD140);
    const uintptr_t TaskSynchronize                      = REBASE(0x20730D0);
    const uintptr_t TaskDesynchronize                    = REBASE(0x2073630);
    const uintptr_t TaskDefer                            = REBASE(0x213C800);
    const uintptr_t TaskSpawn                            = REBASE(0x2074860);
    const uintptr_t TaskDelay                            = REBASE(0x2074D60);
    const uintptr_t TaskWait                             = REBASE(0x2075060);
    const uintptr_t TaskCancel                           = REBASE(0x2075330);

    const uintptr_t ScriptContextResume                  = REBASE(0x207BFB0);
    const uintptr_t GetScriptVMState                     = REBASE(0x1FACE60);
    const uintptr_t CastArgs                             = REBASE(0x1EFBC30);
    const uintptr_t ConnectionDisconnect                 = REBASE(0x1F6C6E0);

    namespace InstanceBridge {
        const uintptr_t Push                             = REBASE(0x1F91900);
    }

    namespace RobloxProperty {
        const uintptr_t GetProperty                      = REBASE(0x1D8CEB0);
        const uintptr_t KTable                           = REBASE(0x88EFD30);
        const uintptr_t NameManagerPtr                   = REBASE(0x8975CF8);
        const uintptr_t InternPropertyName               = REBASE(0x30808E0);
        const uintptr_t LookupPropertyName               = REBASE(0x3080CF0);
        constexpr uintptr_t PropertyMapOffset            = 0x1E8;
        constexpr uintptr_t NameId                       = 0x20;
        constexpr uint32_t MaxNameId                     = 0x4000;
    }

    namespace MemberKind {
        constexpr uint32_t Property                      = 0;
        constexpr uint32_t Event                         = 1;
        constexpr uint32_t Function                      = 2;
        constexpr uint32_t Callback                      = 4;
    }

    namespace MemberMap {
        constexpr uintptr_t Capacity                     = 0x1EC;
        constexpr uintptr_t Mask                         = 0x1F0;
    }

    namespace CallbackDesc {
        constexpr uintptr_t IsAsync                      = 0x80;
        constexpr uintptr_t InstanceOffset               = 0x88;
    }

    namespace CallbackChain {
        constexpr uintptr_t HolderObject                 = 0x0;

        constexpr uintptr_t CaptureObject                = 0x10;
        constexpr uintptr_t CaptureContext               = 0x0;
        constexpr uintptr_t ContextLiveRef               = 0x10;
        constexpr uintptr_t FunctionImpl                 = 0x18;
        constexpr uintptr_t LambdaLiveRef                = 0x10;
        constexpr uintptr_t LiveRefAlive                 = 0x10;
        constexpr uintptr_t LiveRefThread                = 0x28;
        constexpr uintptr_t LiveRefValueRef              = 0x34;
        const uintptr_t BinderVftable                    = REBASE(0x0);
        const uintptr_t AsyncTrampoline                  = REBASE(0xB12C90);
        const uintptr_t LambdaVftable                    = REBASE(0x0);
    }

    namespace RobloxThread {
        const uintptr_t IdentityPtr                          = REBASE(0x8920778);
        const uintptr_t Impersonator                         = REBASE(0x42D1D50);
        const uintptr_t GetTlsPointer                        = REBASE(0x8840);
        constexpr uintptr_t IdentityStructIdentity           = 0x0;
        constexpr uintptr_t IdentityStructCapabilities       = 0x28;
        constexpr uintptr_t IdentityStructCapabilityResolver = 0x30;
    }

    namespace Flags {

        const uintptr_t LockViolationInstanceCrash       = REBASE(0x859EC70);
        const uintptr_t LockViolationScriptCrash         = REBASE(0x8551E58);
        const uintptr_t LuaStepIntervalMsOverrideEnabled = REBASE(0x8129250);
        const uintptr_t TaskSchedulerTargetFps           = REBASE(0x8568BD0);
    }

    namespace Bytecode {
        constexpr unsigned OpcodeWireMultiplier          = 227;
    }

    namespace Luau {
        const uintptr_t Luau_Execute                     = REBASE(0x247A490);
        const uintptr_t LuaO_NilObject                   = REBASE(0x6AE6FB8);
        const uintptr_t LuaH_DummyNode                   = REBASE(0x6AE6E70);
        const uintptr_t LuaC_Step                        = REBASE(0x2464BB0);
        const uintptr_t GcStep                           = REBASE(0x2464940);
        const uintptr_t Freeobj                          = REBASE(0x2463260);
        const uintptr_t Luau_Load                        = REBASE(0x24681C0);
        const uintptr_t LuaT_Eventnames                  = REBASE(0x6858FC0);
        const uintptr_t LuaT_Typenames                   = REBASE(0x6858F50);
    }

    const uintptr_t LuaD_throw                           = REBASE(0x244A3F0);
    const uintptr_t luaF_freeproto                       = REBASE(0x24D6600);
    const uintptr_t luaF_newproto                        = REBASE(0x24D5780);
    const uintptr_t luaL_argerrorL                       = REBASE(0x2452B40);
    const uintptr_t currfuncname                         = REBASE(0x2452AC0);
    const uintptr_t luaG_runerrorL                       = REBASE(0x2466370);
    const uintptr_t luaO_pushvfstring                    = REBASE(0x24EC910);
    const uintptr_t luaD_rawrunprotected                 = REBASE(0x244A3C0);
    const uintptr_t luaA_toobject                        = REBASE(0x2444450);
    const uintptr_t lua_pushvfstring                     = REBASE(0x2445870);
    const uintptr_t pseudo2addr                          = REBASE(0x2444390);
    const uintptr_t get_capabilites                      = REBASE(0x1CD6E90);
    const uintptr_t lua_clock                            = REBASE(0x24D0AA0);

    namespace LuaError {
        const uintptr_t readonlyerror                    = REBASE(0x24658A0);
        const uintptr_t methoderror                      = REBASE(0x2465860);
        const uintptr_t indexerror                       = REBASE(0x2465760);
        const uintptr_t ordererror                       = REBASE(0x24656E0);
        const uintptr_t forerrorL                        = REBASE(0x24655B0);
    }

    const uintptr_t newpage                              = REBASE(0x24D1340);
    const uintptr_t newclasspage                         = REBASE(0x24D1CB0);
    const uintptr_t freeclasspage                        = REBASE(0x24D1160);
    const uintptr_t freeblock                            = REBASE(0x24D0B70);
    const uintptr_t luaM_free                            = REBASE(0x24D0C30);
    const uintptr_t luaM_freegco                         = REBASE(0x24D0CE0);
    const uintptr_t luaM_visitgco                        = REBASE(0x24D0ED0);
    const uintptr_t luaM_toobig                          = REBASE(0x24D0B40);

    namespace Signal {
        constexpr uintptr_t next              = 0x10;
        constexpr uintptr_t enabled           = 0x20;
        constexpr uintptr_t ListHead          = 0x8;

        const uintptr_t ConnectionDisconnectRaw = REBASE(0x4968FD0);
        const uintptr_t ConnectionUnlink        = REBASE(0x4969420);
        const uintptr_t ConnectionPushFront     = REBASE(0x49698D0);
        const uintptr_t ConnectionConnected     = REBASE(0x4969160);

        namespace SignalSlotWrapper {
            constexpr uintptr_t Ptr       = 0x10;
        }

        namespace SignalSlot {
            constexpr uintptr_t disconnected     = 0x20;
            constexpr uintptr_t engineDisconnect = 0x20;
            constexpr uintptr_t isSubmitTask     = 0xB4;
            constexpr uintptr_t isOnce           = 0xB5;
            constexpr uintptr_t onceFired        = 0xB6;
            constexpr uintptr_t connection       = 0x8;
            namespace Refs {
                constexpr uintptr_t luaThreadRefId = 0x30;
                constexpr uintptr_t functionRefId  = 0x34;
            }
        }

    }

    namespace Slot_wrapper {
        constexpr uintptr_t weak_object_ref   = 0x68;
        constexpr uintptr_t thread            = 0x28;
    }

    namespace Connection {
        constexpr uintptr_t next                   = 0x10;
        constexpr uintptr_t enabled                = 0x20;
        constexpr uintptr_t slot_wrapper           = 0x30;
    }

    namespace jobs_offsets {
        const uintptr_t start         = 0xC8;
        const uintptr_t end           = 0xD0;
        const uintptr_t scriptContext = 0x1C0;
        const uintptr_t job_name      = 0x18;
    }

    namespace RunService {
        constexpr uintptr_t RenderStepBindings = 0x110;

        namespace BindingTree {
            constexpr uintptr_t left     = 0x0;
            constexpr uintptr_t parent   = 0x8;
            constexpr uintptr_t right    = 0x10;
            constexpr uintptr_t isNil    = 0x19;
            constexpr uintptr_t priority = 0x20;
            constexpr uintptr_t vecFirst = 0x28;
            constexpr uintptr_t vecLast  = 0x30;
        }

        namespace Binding {
            constexpr uintptr_t stride         = 0x50;
            constexpr uintptr_t name           = 0x0;
            constexpr uintptr_t nameSize       = 0x10;
            constexpr uintptr_t nameCaps       = 0x18;
            constexpr uintptr_t callback       = 0x20;
            constexpr uintptr_t callbackObject = 0x30;
        }

        namespace CallbackRef {
            constexpr uintptr_t owner         = 0x10;
            constexpr uintptr_t thread        = 0x28;
            constexpr uintptr_t threadRefId   = 0x30;
            constexpr uintptr_t functionRefId = 0x34;
        }

        constexpr uintptr_t MaxNameLength      = 0x400;
        constexpr int       MaxPriorityBuckets = 4096;
        constexpr int       MaxBindingsPerNode = 4096;
        constexpr uint32_t  MaxRefId           = 0x00FFFFFF;
    }

    namespace DataModel {

        constexpr uintptr_t InstanceSubobject           = 0x1F0;
        const uintptr_t Children                         = 0x70;
        const uintptr_t PlaceId                          = 0x1A8;
        const uintptr_t FakeDataModelToDataModel         = 0x1F8;
        const uintptr_t FakeDataModelPointer             = REBASE(0x9B1EF88);
        const uintptr_t InParallelPhase                  = 0x58D;
    }

    namespace ScriptContext {
        const uintptr_t Face                             = 0xA60;
        const uintptr_t RequireBypass                    = 0xBE0;
        const uintptr_t DataModel                        = 0x100;
    }

    namespace BasePart {
        const uintptr_t Primitive                        = 0x178;
        namespace PrimitiveStructure {
            const uintptr_t Overlap                      = 0x200;
        }
    }

    namespace Instance {
        const uintptr_t ClassDescriptor                  = 0x18;
        const uintptr_t SharedRefControl                 = 0x10;
        const uintptr_t SharedRefUseCount                = 0x8;
    }

    namespace ClassDescriptor {
        const uintptr_t Name                             = 0x8;
    }

    namespace Property {
        const uintptr_t Name                             = 0x8;
        const uintptr_t LockSlot                         = 0x44;
        const uintptr_t TypeInfo                         = 0x70;
        const uintptr_t InstanceOffset                   = 0x88;
        const uintptr_t Flags                            = 0xB4;
        const uintptr_t GetSet                           = 0xB8;
        const uintptr_t GetSetRef                        = 0xC0;
        const uintptr_t GetSetVftGetter                  = 0x18;
        const uintptr_t GetSetVftSetter                  = 0x20;
        const uintptr_t RefDescriptorVftGetValue         = 0x100;
        const uintptr_t ValueGetUnavailable              = REBASE(0xAC0B50);
        const uintptr_t ValueSetUnavailable              = REBASE(0x7FAFD0);
        const uintptr_t OptionalCoordinateFrameDtor      = REBASE(0x1D722D0);
        const uintptr_t IdentityCoordinateFrame          = REBASE(0x6A845A8);
        const uintptr_t OptionalCoordinateFrameEngaged   = 0x2;
        const uintptr_t OptionalCoordinateFrameTagMask   = 0x3;
        const uintptr_t NetAssetRefRelease               = REBASE(0x1D81160);
        const uintptr_t NetAssetRefOwnerRep              = 0x8;
        const uintptr_t NetAssetRefHandleGuid            = 0x10;
        const uintptr_t NetAssetRefHandleVersion         = 0x18;
        const uintptr_t NetAssetRefHandleType            = 0x20;
        const uintptr_t NetAssetManagerGet               = REBASE(0x1D816C0);
        const uintptr_t NetAssetProxyHolder              = 0x8;
        const uintptr_t NetAssetProxyVftSolidMesh        = REBASE(0x736FD60);
        const uintptr_t SolidMeshSize                    = REBASE(0x320F340);
        const uintptr_t SolidMeshWrite                   = REBASE(0x320F420);
        const uintptr_t SharedRepWeakCount               = 0xC;
        const uintptr_t SharedRepDeleteThisVftSlot       = 0x8;
        const uintptr_t PushContent                      = REBASE(0x1F5B8C0);
        constexpr uint32_t ContentSourceTypeMax          = 4;
        const uintptr_t ReadCapabilities                 = 0x38;
        constexpr uint64_t SecurityLevelCapabilities     = 0x3FULL;
        constexpr uint32_t FlagScriptable                = 0x10;
    }

    namespace TypeInfo {
        const uintptr_t Name                             = 0x8;
        const uintptr_t TypeNum                          = 0x30;
    }

    namespace EnumItem {
        const uintptr_t Name                             = 0x8;
        const uintptr_t Value                            = 0x30;
    }

    namespace AssetContentMap {
        const uintptr_t Size                             = 0x0;
        const uintptr_t Capacity                         = 0x4;
        const uintptr_t Control                          = 0x8;
        const uintptr_t Slots                            = 0x10;
        const uintptr_t BucketShift                      = 0x1C;
        const uintptr_t HeaderHighWater                  = 0x4;
        const uintptr_t HeaderLeafWordBase               = 0x10;
        const uintptr_t HeaderBitmap                     = 0x18;
        const uintptr_t SlotStride                       = 0x50;
        const uintptr_t SlotKey                          = 0x0;
        const uintptr_t SlotValue                        = 0x20;
        const uintptr_t Destroy                          = REBASE(0xAD2E60);
    }

    namespace RemoteEvent {
        const uintptr_t OwningInstance                   = 0x18;
        const uintptr_t SignatureFromDescriptor          = 0x60;
        const uintptr_t SignatureTypesStart              = 0x8;
        const uintptr_t SignatureTypeStride              = 0x70;
        const uintptr_t RaiseEventVftSlot                = 0x18;
    }

    namespace LocalScript {
        const uintptr_t Actor                            = 0x60;
        const uintptr_t ProtectedString                  = 0x178;
    }

    namespace ModuleScript {
        const uintptr_t ProtectedString                  = 0x120;
    }

    namespace ProtectedString {
        const uintptr_t Data                             = 0x18;
        const uintptr_t Size                             = 0x28;
    }

    namespace RenderView {
        const uintptr_t RenderJobToView                  = 0x1E0;
        const uintptr_t ViewToDevice                     = 0x10;
        const uintptr_t DeviceToSwapChain                = 0x80;
    }

    namespace RakNet {
        const uintptr_t       PeerVTable        = REBASE(0x744FDF0);
        const int             VTableSlotCount   = 128;
        const int             SendSlot          = 25;
        const uint32_t        JobToPeerOff      = 0x1E0;
        constexpr const char* JobNameSend       = "Net Peer Send";
        constexpr const char* JobNameRecv       = "Net PacketReceive";
    }

    namespace RbxTransport {
        const uintptr_t       ConnVTable          = REBASE(0x74B6E80);
        const int             VTableSlotCount     = 28;

        const int             SendSlot            = 7;
        const int             SendRawSlot         = 6;

        const uintptr_t       Send                = REBASE(0x418A150);
        const uintptr_t       SendRaw             = REBASE(0x4189E70);

        const int             ConnShadowSlots     = 29;

        namespace RakNetConn {
            const uintptr_t   VTable              = REBASE(0);
            const int         VTableSlotCount     = 28;
            const uintptr_t   Send                = REBASE(0x4A27830);
            const uintptr_t   SendRaw             = REBASE(0x3B52190);
        }
        const uintptr_t       Disconnect          = REBASE(0x39CF7C0);
        const uintptr_t       Flush               = REBASE(0x39CFC50);

        const int             PayloadDataSlot     = 1;
        const uint32_t        PayloadLenOff       = 0x030;
        const uint32_t        RawPayloadDataOff   = 0x010;
        const uint32_t        RawPayloadLenOff    = 0x030;

        namespace Client {
            const uintptr_t   MainVTable           = REBASE(0x7535908);
            const uintptr_t   InterfaceVTable      = REBASE(0x7535B98);
            const uint32_t    InterfaceVPtrOff     = 0x98;
            const int         InterfaceSlotCount   = 11;
            const int         OnReceiveSlot        = 2;
            const uintptr_t   OnReceive            = REBASE(0x4C584C0);
            const uint32_t    OwnerConnOff         = 0xF78;
            const uint32_t    OwnerConnScanLimit   = 0x1200;
        }

        namespace Channel {
            const uintptr_t   InterfaceVTable      = REBASE(0x7041A88); //?
        }

        namespace AppConnection {
            const int         VTableSlotCount      = 48;
        }
    }

    namespace RobloxThread {
        const uintptr_t GetDataModelLockOwner = REBASE(0xC8A0);
        const uintptr_t GetCapabilities       = REBASE(0x1D8EB40);
    }

    namespace Scheduler {
        const uintptr_t StepWaitingHybridScripts = REBASE(0x4207740);
    }

    namespace FakeDataModel {
        const uintptr_t     DataModelDeleterPointer = REBASE(0x8F87680); //?
        const uintptr_t     Pointer                 = REBASE(0x8F87688);
    }

    namespace Signal {
        const uintptr_t WeakThreadRefVftable         = REBASE(0x6EF1AC8);
        const uintptr_t FunctionSlotVftable          = REBASE(0x742B288);
        const uintptr_t FunctionSlotAlternateVftable = REBASE(0x742B130);
        const uintptr_t WaitSlotVftable              = REBASE(0x742B010);
        const uintptr_t WeakObjectRefVftable         = REBASE(0x6EE9288);
        const uintptr_t SignalType                   = REBASE(0x8DEBA50);
        const uintptr_t ConnectionType               = REBASE(0x8CED504);
        const uintptr_t GetArguments                 = REBASE(0x419C7D0);
        const uintptr_t RaiseEventInvocation         = REBASE(0x1C44010);
        const uintptr_t Once                         = REBASE(0x40F4F40);
        const uintptr_t Wait                         = REBASE(0x40F50E0);
        const uintptr_t AsyncCallbackVftable         = REBASE(0x0);
        const uintptr_t SyncCallbackVftable          = REBASE(0x0);
        const uintptr_t CallbackBinderVftable        = REBASE(0x0);
    }

    namespace SharedString {
        const uintptr_t Create  = REBASE(0x49745C0);
        const uintptr_t Release = REBASE(0x82FDF0);
        const uintptr_t NodeString = 0x18;
        const uintptr_t NodeRefCount = 0x40;
    }

    namespace Flags {
        const uintptr_t Registry                           = REBASE(0x897EB28);
        const uintptr_t ValueGetSetIntVftable              = REBASE(0x753ECD0);
        const uintptr_t ValueGetSetDynamicIntVftable       = REBASE(0x753EBB8);
        const uintptr_t ValueGetSetStringVftable           = REBASE(0x753EF00);
        const uintptr_t ValueGetSetBoolVftable             = REBASE(0x753F018);
        const uintptr_t ValueGetSetDynamicBoolVftable      = REBASE(0x753EAA0);
        const uintptr_t ValueGetSetChannelVftable          = REBASE(0x753EDE8);
        const uintptr_t LuauCIProto                        = REBASE(0x0);
        const uintptr_t LuauCallFeedback                   = REBASE(0x0);
        const uintptr_t LuauBackedgeHeapCheck              = REBASE(0x0);
        const uintptr_t LuauPromoteProto                   = REBASE(0x81674E0);
        const uintptr_t DebugLuauUserDefinedClassesRuntime = REBASE(0x81674C0);
        const uintptr_t LuauFastpcall                      = REBASE(0x81E60C0);
        const uintptr_t UseRbxTransportClient              = REBASE(0x8581128);
        const uintptr_t RakNetFallbackToRbxTransport       = REBASE(0x8595498);
        const uintptr_t SendsGoThroughConnection           = REBASE(0x80F44C0);
        const uintptr_t RefactorIngressFlow                = REBASE(0x8189A90);
        namespace Reg {
            constexpr uintptr_t ListHead      = 0x8;
            constexpr uintptr_t Buckets       = 0x18;
            constexpr uintptr_t Mask          = 0x30;
            constexpr uintptr_t NodePrevLink  = 0x8;
            constexpr uintptr_t NodeNext      = 0x0;
            constexpr uintptr_t NodeKey       = 0x10;
            constexpr uintptr_t NodeEntry     = 0x30;
            constexpr uintptr_t EntryStorage  = 0x20;
            constexpr uintptr_t EntrySnapshot = 0x28;
            constexpr size_t    MaxFlags      = 65536;
        }
    }

    namespace InstanceBridge {
        const uintptr_t UserdataIndex    = REBASE(0x4111C30);
        const uintptr_t UserdataNewIndex = REBASE(0x4112D80);
        const uintptr_t Index            = REBASE(0x410FD80);
        const uintptr_t NewIndex         = REBASE(0x410F5E0);
        const uintptr_t UserdataNamecall = REBASE(0x4113430);
        const uintptr_t RegisterUserdata = REBASE(0x2550850);
        const uintptr_t UserdataTag      = REBASE(0x8DEC450);
    }

    namespace Luau {
        const uintptr_t NewUserdataTagged       = REBASE(0x2448610);
        const uintptr_t Throw                   = REBASE(0x244A3F0);
        const uintptr_t CallInternal            = REBASE(0x2446870);
        const uintptr_t CallYieldable           = REBASE(0x244A4D0);
        const uintptr_t Execute                 = REBASE(0x2487990);
        const uintptr_t ExecuteSingleStep       = REBASE(0x247ACD0);
        const uintptr_t GetTypeName             = REBASE(0x2445080);
        const uintptr_t GetObjectTypeName       = REBASE(0x24E0570);
        const uintptr_t GetObjectTypeNameString = REBASE(0x24E03E0);
        const uintptr_t GetLine                 = REBASE(0x2465260);
    }
}

namespace ClientBuild {
    inline constexpr const char* Version = "version-70bb79661b974de9";
}

namespace ClientOffsets::Derived {
    inline const uintptr_t StringTableHashSaltFlag = REBASE(0x82B93E0);
    inline const uintptr_t ResizeSaltedStringTable = REBASE(0x268FFA0);
}
