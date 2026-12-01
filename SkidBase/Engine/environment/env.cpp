#include <Engine/environment/env.hpp>
#include <Engine/environment/hooks/hooks.hpp>

#include <Support/Utils.hpp>
#include <Support/TPHandler.hpp>
#include <Support/Globals.hpp>
#include <Support/Log.hpp>
#include <Engine/update.hpp>

#include <Engine/environment/libs/drawingimmediate/drawingimmediate.hpp>

#include <cstring>

ShellAPI _g_Shell;
ShellAPI* Runtime = &_g_Shell;

void ShellAPI::TrackClosure(Closure* c)
{
	if (!c) return;
	Shared::ExecutorClosures.insert(c);

	for (Closure* existing : function_array)
	{
		if (existing == c)
			return;
	}
	function_array.push_back(c);
}

static void PushNativeFunction(lua_State* L, lua_CFunction func, const char* debugname)
{
    lua_pushcclosure(L, func, debugname, 0);

    lua_newtable(L);
    lua_setfenv(L, -2);
}

void ShellAPI::make_global(lua_State* L, const char* name, lua_CFunction func, int id)
{

	PushNativeFunction(L, func, name);
	TrackClosure(clvalue(index2addr(L, -1)));
	lua_setglobal(L, name);
}

void ShellAPI::make_table_function(lua_State* L, const char* name, lua_CFunction func, int id)
{
	PushNativeFunction(L, func, name);
	TrackClosure(clvalue(index2addr(L, -1)));
	lua_setfield(L, -2, name);
}

void ShellAPI::make_aliases(lua_State* L, lua_CFunction func, int id, std::initializer_list<const char*> aliases)
{
	for (const char* alias : aliases)
	{
		PushNativeFunction(L, func, alias);
		TrackClosure(clvalue(index2addr(L, -1)));
		lua_setglobal(L, alias);
	}
}

void ShellAPI::ResetState()
{
	Shared::ExecutorClosures.clear();
	function_array.clear();
	{
		std::lock_guard<std::mutex> lock(Shared::YieldQueueMutex);
		std::queue<std::function<void()>> empty;
		Shared::YieldQueue.swap(empty);
	}
	{
		std::lock_guard<std::mutex> lock(Shared::ExecutionRequestsMutex);
		Shared::ExecutionRequests.clear();
	}
	DrawingImmediate::ClearAll();
}

#include <Engine/environment/libs/http/http.hpp>
#include <Engine/environment/libs/cache/cache.hpp>
#include <Engine/environment/libs/crypt/crypt.hpp>
#include <Engine/environment/libs/input/input.hpp>
#include <Engine/environment/libs/debug/debug.hpp>
#include <Engine/environment/libs/script/script.hpp>
#include <Engine/environment/libs/closures/closures.hpp>
#include <Engine/environment/libs/instance/instance.hpp>
#include <Engine/environment/libs/metatable/metatable.hpp>
#include <Engine/environment/libs/filesystem/filesystem.hpp>
#include <Engine/environment/libs/miscellaneous/miscellaneous.hpp>
#include <Engine/environment/libs/signals/signals.hpp>
#include <Engine/environment/libs/regex/regex.hpp>
#include <Engine/environment/libs/filedialog/filedialog.hpp>
#include <Engine/environment/libs/bit/bit.hpp>
#include <Engine/environment/libs/drawing/drawing.hpp>
#include <Engine/environment/libs/reflection/reflection.hpp>
#include <Engine/environment/libs/oth/oth.hpp>
#include <Engine/environment/libs/raknet/raknet.hpp>
#include <Engine/environment/libs/drawingimmediate/drawingimmediate.hpp>
#include <Engine/environment/libs/luastateproxy/luastateproxy.hpp>
#include <Engine/environment/libs/actor/actor.hpp>
#include <Engine/environment/libs/websocket/websocket.hpp>
#include <Engine/environment/libs/rconsole/rconsole.hpp>

#define LuaState L

namespace module::core::runtime
{

    namespace Bit              = ::Bit;
    namespace Cache            = ::Cache;
    namespace Closures         = ::Closures;
    namespace Crypt            = ::Crypt;
    namespace Debug            = ::Debug;
    namespace Drawing          = ::Drawing;
    namespace DrawingImmediate = ::DrawingImmediate;
    namespace FileDialog       = ::FileDialog;
    namespace Filesystem       = ::Filesystem;
    namespace Input            = ::Input;
    namespace Instance         = ::Instance;
    namespace LuaStateProxy    = ::LuaStateProxy;
    namespace Metatable        = ::Metatable;
    namespace Miscellaneous    = ::Miscellaneous;
    namespace Oth              = ::Oth;
    namespace Raknet           = ::Raknet;
    namespace RConsole         = ::RConsole;
    namespace Reflection       = ::Reflection;
    namespace Regex            = ::Regex;
    namespace Script           = ::Script;
    namespace Signals          = ::Signals;
    namespace Websocket        = ::Websocket;
    namespace Actor            = ::Actor;
}

LUAU_FASTFLAG(LuauCIProto)
void ApplyLuauFlags()
{

#if defined(LUAU_FFLAG_WRITABLE)
    FFlag::LuauCIProto.value = true;
#endif
}

LUAU_FASTFLAG(LuauBufferCage)
LUAU_FASTFLAG(LuauBufferSweep)
LUAU_FASTFLAG(LuauCageSplitData)
LUAU_FASTFLAG(LuauCoroutineFinally)
LUAU_FASTFLAG(LuauGcTraceUdata)
LUAU_FASTFLAG(LuauIsYieldableSimplify)
LUAU_FASTFLAG(LuauLoadExplicitGcDisable)
LUAU_FASTFLAG(LuauPcallErrorContinuationReentry)
LUAU_FASTFLAG(LuauPromoteProto)
LUAU_FASTFLAG(LuauRuntimeFeedback)
LUAU_FASTFLAG(LuauSaltedInterningTable)
LUAU_FASTFLAG(LuauSandboxFreezesVectorMetatable)
LUAU_FASTFLAG(LuauSkipDebugLocked)
LUAU_FASTFLAG(DebugLuauBufferVectorLibrary)
LUAU_FASTFLAG(DebugLuauUserDefinedClassesRuntime)
LUAU_FASTFLAG(FixMathNoisePrecision)
LUAU_DYNAMIC_FASTFLAG(LuauGcHeapShrinkFix)
LUAU_DYNAMIC_FASTFLAG(LuauOptimizeStringGsub)
LUAU_DYNAMIC_FASTFLAG(LuauOptimizeStringSplit)
LUAU_FASTINT(LuauInlineHitsThreshold)

namespace
{
	enum class ClientFlagKind
	{
		Unknown,
		Boolean,
		Integer,
	};

	bool SafeReadFlag(uintptr_t Address, void* Out, size_t Size)
	{
		if (!Address || !Out || !Size)
			return false;

		MEMORY_BASIC_INFORMATION Info{};
		if (VirtualQuery(reinterpret_cast<void*>(Address), &Info, sizeof(Info)) == 0)
			return false;
		if (Info.State != MEM_COMMIT || (Info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
			return false;

		__try
		{
			memcpy(Out, reinterpret_cast<void*>(Address), Size);
			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	bool ReadFlagKey(uintptr_t Node, char* Out, size_t OutSize)
	{
		if (!Out || OutSize < 2)
			return false;

		const uintptr_t Key = Node + ClientOffsets::Flags::Reg::NodeKey;
		size_t Size = 0;
		size_t Capacity = 0;
		if (!SafeReadFlag(Key + 16, &Size, sizeof(Size)) ||
			!SafeReadFlag(Key + 24, &Capacity, sizeof(Capacity)))
			return false;
		if (Size == 0 || Size >= OutSize || Size > 0x10000 || Capacity > 0x10000 || Size > Capacity)
			return false;

		uintptr_t Data = Key;
		if (Capacity >= 16 && (!SafeReadFlag(Key, &Data, sizeof(Data)) || !Data))
			return false;

		if (!SafeReadFlag(Data, Out, Size))
			return false;
		Out[Size] = '\0';
		return true;
	}

	uintptr_t FindClientFlagStorage(const char* Name, ClientFlagKind& Kind)
	{
		Kind = ClientFlagKind::Unknown;
		const size_t NameLength = strlen(Name);

		uintptr_t IndirectRegistry = 0;
		SafeReadFlag(ClientOffsets::Flags::Registry, &IndirectRegistry, sizeof(IndirectRegistry));

		const uintptr_t Registries[2] = { ClientOffsets::Flags::Registry, IndirectRegistry };
		for (uintptr_t Registry : Registries)
		{
			uintptr_t Head = 0;
			if (!Registry || !SafeReadFlag(Registry + ClientOffsets::Flags::Reg::ListHead, &Head, sizeof(Head)) || !Head)
				continue;

			uintptr_t Node = 0;
			if (!SafeReadFlag(Head + ClientOffsets::Flags::Reg::NodeNext, &Node, sizeof(Node)))
				continue;

			for (size_t Step = 0; Node && Node != Head && Step < ClientOffsets::Flags::Reg::MaxFlags; ++Step)
			{
				char Key[128]{};
				if (ReadFlagKey(Node, Key, sizeof(Key)) && strncmp(Key, Name, NameLength + 1) == 0)
				{
					uintptr_t Entry = 0;
					uintptr_t Storage = 0;
					uintptr_t Vtable = 0;
					if (!SafeReadFlag(Node + ClientOffsets::Flags::Reg::NodeEntry, &Entry, sizeof(Entry)) || !Entry)
						return 0;
					if (!SafeReadFlag(Entry, &Vtable, sizeof(Vtable)))
						return 0;
					if (!SafeReadFlag(Entry + ClientOffsets::Flags::Reg::EntryStorage, &Storage, sizeof(Storage)) || !Storage)
						return 0;

					if (Vtable == ClientOffsets::Flags::ValueGetSetBoolVftable ||
						Vtable == ClientOffsets::Flags::ValueGetSetDynamicBoolVftable)
						Kind = ClientFlagKind::Boolean;
					else if (Vtable == ClientOffsets::Flags::ValueGetSetIntVftable ||
						Vtable == ClientOffsets::Flags::ValueGetSetDynamicIntVftable)
						Kind = ClientFlagKind::Integer;

					return Storage;
				}

				uintptr_t Next = 0;
				if (!SafeReadFlag(Node + ClientOffsets::Flags::Reg::NodeNext, &Next, sizeof(Next)) || Next == Node)
					break;
				Node = Next;
			}
		}
		return 0;
	}
}

void SyncClientLuauFlags()
{
	static bool AlreadySynced = false;
	if (AlreadySynced)
		return;
	AlreadySynced = true;

	struct BoolFlagBinding
	{
		const char* Name;
		Luau::FValue<bool>* Local;
	};

	struct IntFlagBinding
	{
		const char* Name;
		Luau::FValue<int>* Local;
	};

	static const BoolFlagBinding kBoolFlags[] = {
		{ "LuauBufferCage", &FFlag::LuauBufferCage },
		{ "LuauBufferSweep", &FFlag::LuauBufferSweep },
		{ "LuauCageSplitData", &FFlag::LuauCageSplitData },
		{ "LuauCoroutineFinally", &FFlag::LuauCoroutineFinally },
		{ "LuauGcTraceUdata", &FFlag::LuauGcTraceUdata },
		{ "LuauIsYieldableSimplify", &FFlag::LuauIsYieldableSimplify },
		{ "LuauLoadExplicitGcDisable", &FFlag::LuauLoadExplicitGcDisable },
		{ "LuauPcallErrorContinuationReentry", &FFlag::LuauPcallErrorContinuationReentry },
		{ "LuauPromoteProto", &FFlag::LuauPromoteProto },
		{ "LuauRuntimeFeedback", &FFlag::LuauRuntimeFeedback },
		{ "LuauSaltedInterningTable", &FFlag::LuauSaltedInterningTable },
		{ "LuauSandboxFreezesVectorMetatable", &FFlag::LuauSandboxFreezesVectorMetatable },
		{ "LuauSkipDebugLocked", &FFlag::LuauSkipDebugLocked },
		{ "DebugLuauBufferVectorLibrary", &FFlag::DebugLuauBufferVectorLibrary },
		{ "DebugLuauUserDefinedClassesRuntime", &FFlag::DebugLuauUserDefinedClassesRuntime },
		{ "FixMathNoisePrecision", &FFlag::FixMathNoisePrecision },
		{ "LuauGcHeapShrinkFix", &DFFlag::LuauGcHeapShrinkFix },
		{ "LuauOptimizeStringGsub", &DFFlag::LuauOptimizeStringGsub },
		{ "LuauOptimizeStringSplit", &DFFlag::LuauOptimizeStringSplit },
	};

	static const IntFlagBinding kIntFlags[] = {
		{ "LuauInlineHitsThreshold", &FInt::LuauInlineHitsThreshold },
	};

	int Matched = 0;
	int Changed = 0;
	int Missing = 0;

	for (const BoolFlagBinding& Binding : kBoolFlags)
	{
		ClientFlagKind Kind = ClientFlagKind::Unknown;
		const uintptr_t Storage = FindClientFlagStorage(Binding.Name, Kind);
		unsigned char ClientValue = 0;
		if (Kind != ClientFlagKind::Boolean || !SafeReadFlag(Storage, &ClientValue, sizeof(ClientValue)))
		{
			++Missing;
			LOGF("Environment", "Luau flag %s: client value unavailable, keeping local=%d",
				Binding.Name, Binding.Local->value ? 1 : 0);
			continue;
		}

		++Matched;
		const bool ClientBool = ClientValue != 0;
		if (Binding.Local->value != ClientBool)
		{
			++Changed;
			LOGF("Environment", "Luau flag %s: local=%d -> client=%d",
				Binding.Name, Binding.Local->value ? 1 : 0, ClientBool ? 1 : 0);
			Binding.Local->value = ClientBool;
		}
	}

	for (const IntFlagBinding& Binding : kIntFlags)
	{
		ClientFlagKind Kind = ClientFlagKind::Unknown;
		const uintptr_t Storage = FindClientFlagStorage(Binding.Name, Kind);
		int ClientValue = 0;
		if (Kind != ClientFlagKind::Integer || !SafeReadFlag(Storage, &ClientValue, sizeof(ClientValue)))
		{
			++Missing;
			LOGF("Environment", "Luau flag %s: client value unavailable, keeping local=%d",
				Binding.Name, Binding.Local->value);
			continue;
		}

		++Matched;
		if (Binding.Local->value != ClientValue)
		{
			++Changed;
			LOGF("Environment", "Luau flag %s: local=%d -> client=%d",
				Binding.Name, Binding.Local->value, ClientValue);
			Binding.Local->value = ClientValue;
		}
	}

	LOGF("Environment", "Luau flags: %d matched, %d changed, %d unavailable",
		Matched, Changed, Missing);
}

struct InstanceFastPathInfo
{
    int Tag = -1;
    void* Index = nullptr;
    void* NewIndex = nullptr;
    void* Namecall = nullptr;
    bool Cleared = false;
    unsigned long FaultCode = 0;
};

static void ClearInstanceFastPathsImpl(lua_State* L, InstanceFastPathInfo* Info)
{
    lua_getglobal(L, "game");
    Info->Tag = lua_userdatatag(L, -1);
    lua_pop(L, 1);
    if (Info->Tag < 0 || Info->Tag >= UTAG_INTERNAL_LIMIT)
        return;
    __try
    {

        auto& direct = L->global->udatadirect[Info->Tag];
        Info->Index = reinterpret_cast<void*>(direct.index);
        Info->NewIndex = reinterpret_cast<void*>(direct.newindex);
        Info->Namecall = reinterpret_cast<void*>(direct.namecall);
        direct.index = nullptr;
        direct.newindex = nullptr;
        direct.namecall = nullptr;
        Info->Cleared = true;
    }
    __except (
        (Info->FaultCode = GetExceptionCode()),
        EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

static void ClearInstanceFastPaths(lua_State* L)
{
    InstanceFastPathInfo Info{};
    ClearInstanceFastPathsImpl(L, &Info);
    LOGF("Environment", "ClearInstanceFastPaths: game tag=%d (limit=%d)",
        Info.Tag, UTAG_INTERNAL_LIMIT);
    if (Info.FaultCode)
        LOGF("Environment", "ClearInstanceFastPaths: faulted 0x%08lX", Info.FaultCode);
    else if (Info.Cleared)
        LOGF("Environment",
            "ClearInstanceFastPaths: cleared tag %d index=%p newindex=%p namecall=%p",
            Info.Tag, Info.Index, Info.NewIndex, Info.Namecall);
}

static void RegisterSnakeCaseAliases(lua_State* L)
{
    static const char* kAliases[][2] = {
        { "append_file", "appendfile" },
        { "append_file_async", "appendfileasync" },
        { "can_signal_replicate", "cansignalreplicate" },
        { "check_caller", "checkcaller" },
        { "check_closure", "checkclosure" },
        { "check_parallel", "checkparallel" },
        { "clone_ref", "cloneref" },
        { "clone_reference", "clonereference" },
        { "clone_function", "clonefunction" },
        { "compare_function", "comparefunction" },
        { "compare_functions", "comparefunctions" },
        { "compare_instances", "compareinstances" },
        { "del_file", "delfile" },
        { "del_folder", "delfolder" },
        { "do_file", "dofile" },
        { "filter_gc", "filtergc" },
        { "fire_click_detector", "fireclickdetector" },
        { "fire_proximity_prompt", "fireproximityprompt" },
        { "fire_signal", "firesignal" },
        { "fire_touch_interest", "firetouchinterest" },
        { "get_actor_states", "getactorstates" },
        { "get_deleted_actors", "getdeletedactors" },
        { "get_all_threads", "getallthreads" },
        { "get_calling_script", "getcallingscript" },
        { "get_callback_value", "getcallbackvalue" },
        { "get_callback_member", "getcallbackmember" },
        { "get_coroutine_function", "getcoroutinefunction" },
        { "get_connections", "getconnections" },
        { "get_custom_asset", "getcustomasset" },
        { "get_executor_name", "getexecutorname" },
        { "get_executor_version", "getexecutorversion" },
        { "get_fps_cap", "getfpscap" },
        { "get_function_hash", "getfunctionhash" },
        { "get_function_bytecode", "getfunctionbytecode" },
        { "get_gc", "getgc" },
        { "get_hui", "gethui" },
        { "get_hwid", "gethwid" },
        { "get_hidden_property", "gethiddenproperty" },
        { "get_hidden_prop", "gethiddenprop" },
        { "get_hidden_properties", "gethiddenproperties" },
        { "get_instances", "getinstances" },
        { "get_loaded_modules", "getloadedmodules" },
        { "get_menv", "getmenv" },
        { "get_metafield", "getmetafield" },
        { "get_namecall_method", "getnamecallmethod" },
        { "get_nil_instances", "getnilinstances" },
        { "get_objects", "getobjects" },
        { "get_original_env", "getoriginalenv" },
        { "get_object_references", "getobjectreferences" },
        { "get_properties", "getproperties" },
        { "get_raw_metatable", "getrawmetatable" },
        { "get_reg", "getreg" },
        { "get_render_stepped_list", "getrendersteppedlist" },
        { "get_resume_thread", "getresumethread" },
        { "get_referenced_by", "getreferencedby" },
        { "get_running_scripts", "getrunningscripts" },
        { "get_script_bytecode", "getscriptbytecode" },
        { "get_script_closure", "getscriptclosure" },
        { "get_script_from_thread", "getscriptfromthread" },
        { "get_script_function", "getscriptfunction" },
        { "get_script_globals", "getscriptglobals" },
        { "get_script_hash", "getscripthash" },
        { "get_script_thread", "getscriptthread" },
        { "get_scripts", "getscripts" },
        { "get_senv", "getsenv" },
        { "get_signal_arguments", "getsignalarguments" },
        { "get_signal_arguments_info", "getsignalargumentsinfo" },
        { "get_signal_whitelist", "getsignalwhitelist" },
        { "get_simulation_radius", "getsimulationradius" },
        { "get_tenv", "gettenv" },
        { "get_thread_context", "getthreadcontext" },
        { "get_thread_identity", "getthreadidentity" },
        { "get_fflag", "getfflag" },
        { "get_fflag_type", "getfflagtype" },
        { "has_metafield", "hasmetafield" },
        { "has_metatable", "hasmetatable" },
        { "hook_func", "hookfunc" },
        { "hook_function", "hookfunction" },
        { "hook_meta_method", "hookmetamethod" },
        { "hook_metamethod", "hookmetamethod" },
        { "hook_signal", "hooksignal" },
        { "identify_executor", "identifyexecutor" },
        { "is_c_closure", "iscclosure" },
        { "is_cclosure", "iscclosure" },
        { "is_executor_closure", "isexecutorclosure" },
        { "is_executor_function", "isexecutorfunction" },
        { "is_executor_thread", "isexecutorthread" },
        { "is_our_thread", "isourthread" },
        { "is_core_script", "iscorescript" },
        { "is_file", "isfile" },
        { "is_folder", "isfolder" },
        { "is_function_hooked", "isfunctionhooked" },
        { "is_game_active", "isgameactive" },
        { "is_hidden_stack", "ishiddenstack" },
        { "is_l_closure", "islclosure" },
        { "is_lclosure", "islclosure" },
        { "is_network_owner", "isnetworkowner" },
        { "is_new_c_closure", "isnewcclosure" },
        { "is_newc_closure", "isnewcclosure" },
        { "is_newcclosure", "isnewcclosure" },
        { "is_our_closure", "isourclosure" },
        { "is_parallel", "isparallel" },
        { "is_rbx_active", "isrbxactive" },
        { "is_readonly", "isreadonly" },
        { "is_writable", "iswritable" },
        { "is_writeable", "iswriteable" },
        { "is_scriptable", "isscriptable" },
        { "is_untouched", "isuntouched" },
        { "is_valid_level", "isvalidlevel" },
        { "key_click", "keyclick" },
        { "key_press", "keypress" },
        { "key_release", "keyrelease" },
        { "list_files", "listfiles" },
        { "load_file", "loadfile" },
        { "load_file_async", "loadfileasync" },
        { "lz4_compress", "lz4compress" },
        { "lz4_decompress", "lz4decompress" },
        { "make_folder", "makefolder" },
        { "make_readonly", "makereadonly" },
        { "make_writeable", "makewriteable" },
        { "make_writable", "makewritable" },
        { "message_box", "messagebox" },
        { "mouse1_click", "mouse1click" },
        { "mouse1_press", "mouse1press" },
        { "mouse1_release", "mouse1release" },
        { "mouse2_click", "mouse2click" },
        { "mouse2_press", "mouse2press" },
        { "mouse2_release", "mouse2release" },
        { "mouse_move_abs", "mousemoveabs" },
        { "mouse_move_rel", "mousemoverel" },
        { "mouse_scroll", "mousescroll" },
        { "new_c_closure", "newcclosure" },
        { "new_cclosure", "newcclosure" },
        { "read_file", "readfile" },
        { "read_file_async", "readfileasync" },
        { "replace_closure", "replaceclosure" },
        { "run_on_thread", "runonthread" },
        { "replicate_signal", "replicatesignal" },
        { "restore_func", "restorefunc" },
        { "restore_function", "restorefunction" },
        { "save_instance", "saveinstance" },
        { "set_clipboard", "setclipboard" },
        { "set_fps_cap", "setfpscap" },
        { "set_hidden_stack", "sethiddenstack" },
        { "set_hidden_property", "sethiddenproperty" },
        { "set_hidden_prop", "sethiddenprop" },
        { "set_callback_value", "setcallbackvalue" },
        { "set_callback_member", "setcallbackmember" },
        { "set_scriptable", "setscriptable" },
        { "set_namecall_method", "setnamecallmethod" },
        { "set_raw_metatable", "setrawmetatable" },
        { "set_rbx_clipboard", "setrbxclipboard" },
        { "set_readonly", "setreadonly" },
        { "set_simulation_radius", "setsimulationradius" },
        { "set_thread_context", "setthreadcontext" },
        { "set_thread_identity", "setthreadidentity" },
        { "set_fflag", "setfflag" },
        { "set_untouched", "setuntouched" },
        { "write_file", "writefile" },
        { "write_file_async", "writefileasync" },
        { "zstd_compress", "zstdcompress" },
        { "zstd_decompress", "zstddecompress" },
    };

    for (const auto& alias : kAliases)
    {
        lua_getglobal(L, alias[0]);
        const bool missing = lua_isnil(L, -1);
        lua_pop(L, 1);
        if (!missing)
            continue;

        lua_getglobal(L, alias[1]);
        if (!lua_isfunction(L, -1))
        {
            lua_pop(L, 1);
            continue;
        }
        lua_setglobal(L, alias[0]);
    }
}

int ShellAPI::ImportClientGlobals(lua_State* L, LuaTable* Source)
{
    if (!L || !Source || L->gt == Source)
        return 0;

    luaC_threadbarrier(L);
    lua_checkstack(L, 4);

    sethvalue(L, L->top, Source);
    L->top++;

    int Imported = 0;
    int Skipped = 0;

    lua_pushnil(L);
    while (lua_next(L, -2) != 0)
    {

        const char* KeyName = (lua_type(L, -2) == LUA_TSTRING) ? lua_tostring(L, -2) : nullptr;
        const bool Excluded =
            KeyName && (strcmp(KeyName, "_G") == 0 || strcmp(KeyName, "_ENV") == 0 || strcmp(KeyName, "script") == 0);
        const bool ValueIsSource =
            (lua_type(L, -1) == LUA_TTABLE) && (lua_topointer(L, -1) == reinterpret_cast<const void*>(Source));

        lua_pushvalue(L, -2);
        const int ExistingType = lua_rawget(L, LUA_GLOBALSINDEX);

        if (ExistingType == LUA_TNIL && !Excluded && !ValueIsSource)
        {
            lua_pop(L, 1);
            lua_pushvalue(L, -2);
            lua_insert(L, -2);
            lua_rawset(L, LUA_GLOBALSINDEX);
            Imported++;
        }
        else
        {
            lua_pop(L, 2);
            Skipped++;
        }
    }
    lua_pop(L, 1);

    LOGF("Environment", "Imported %d client global(s) into executor proxy (skipped %d)", Imported, Skipped);
    return Imported;
}

void ShellAPI::initalizeEnvironment(lua_State* L)
{
    LOGF("Environment", "initalizeEnvironment stage=%d (fastpaths=%d hooks=%d)",
        Shared::InitStage, Shared::InitStage >= 5 ? 1 : 0, Shared::InitStage >= 6 ? 1 : 0);

    if (Shared::InitStage >= 5)
        ClearInstanceFastPaths(L);

    Closures::ResetLibraryState();
    Signals::ResetLibraryState();
    Reflection::ResetLibraryState();

    Oth::ResetLibrary();
    Websocket::teardown();
    Shared::RobloxPcallRef = LUA_NOREF;

    lua_getglobal(L, "pcall");
    if (lua_isfunction(L, -1))
        Shared::RobloxPcallRef = lua_ref(L, -1);
    lua_pop(L, 1);
    ResetState();

    module::core::runtime::c_http::register_lib(LuaState);
    module::core::runtime::Crypt::register_lib(LuaState);
    module::core::runtime::Input::register_lib(LuaState);
    module::core::runtime::Debug::register_lib(LuaState);
    module::core::runtime::Cache::register_lib(LuaState);
    module::core::runtime::Signals::register_lib(LuaState);
    module::core::runtime::Script::register_lib(LuaState);
    LOGF("Environment", "Registering Drawing...");
    module::core::runtime::Drawing::register_lib(LuaState);
    module::core::runtime::Closures::register_lib(LuaState);
    module::core::runtime::Instance::register_lib(LuaState);
    module::core::runtime::Metatable::register_lib(LuaState);
    LOGF("Environment", "Registering Filesystem...");
    module::core::runtime::Filesystem::register_lib(LuaState);
    LOGF("Environment", "Registering Miscellaneous...");
    module::core::runtime::Miscellaneous::register_lib(LuaState);
    module::core::runtime::Regex::register_lib(LuaState);
    module::core::runtime::FileDialog::register_lib(LuaState);
    module::core::runtime::Bit::register_lib(LuaState);
    LOGF("Environment", "Registering Reflection...");
    module::core::runtime::Reflection::register_lib(LuaState);
    module::core::runtime::Oth::register_lib(LuaState);
    module::core::runtime::Raknet::register_lib(LuaState);
    module::core::runtime::DrawingImmediate::register_lib(LuaState);
    module::core::runtime::LuaStateProxy::register_lib(LuaState);
    module::core::runtime::Actor::register_lib(LuaState);

    module::core::runtime::RConsole::register_lib(LuaState);
    module::core::runtime::Websocket::register_lib(LuaState);
    if (Shared::InitStage >= 6)
    {
        LOGF("Environment", "Calling initialize_hooks...");
        initialize_hooks(LuaState);
    }
    else
        LOGF("Environment", "initialize_hooks skipped (stage %d)", Shared::InitStage);

    lua_pushvalue(L, LUA_GLOBALSINDEX);
    lua_setglobal(L, "_G");

    lua_newtable(L);
    lua_setglobal(L, "shared");

    std::string signal = R"LUA(local Signal = {}
Signal.__index = Signal

function Signal.new()
    local self = setmetatable({}, Signal)
    self._connections = {}
    return self
end

function Signal:Connect(callback)
    local conn = {
        _callback = callback,
        _signal = self,
        _connected = true,
    }
    conn.Disconnect = function(c)
        c._connected = false
        for i, v in ipairs(self._connections) do
            if v == c then
                table.remove(self._connections, i)
                break
            end
        end
    end
    table.insert(self._connections, conn)
    return conn
end

function Signal:Once(callback)
    local conn
    conn = self:Connect(function(...)
        local current = conn
        if current then
            current:Disconnect()
        end
        callback(...)
    end)
    return conn
end

function Signal:Fire(...)
    local snapshot = table.clone(self._connections)
    for _, conn in ipairs(snapshot) do
        if conn._connected then
            task.spawn(conn._callback, ...)
        end
    end
end

function Signal:Wait()
    local pack = nil
    local conn = self:Connect(function(...)
        pack = table.pack(...)
    end)

    repeat task.wait() until pack ~= nil

    conn:Disconnect()
    return table.unpack(pack, 1, pack.n)
end

getgenv().Signal = Signal)LUA";

                    std::string websocketScript = R"LUA(
do
    local WebSocket = {}

    function WebSocket.connect(url)
        local id, openErr = __ws_open(url)
        if type(id) ~= "number" then
            error(tostring(openErr or "WebSocket.connect failed"), 2)
        end

        local function makeEvent()
            local ok, inst = pcall(function()
                return Instance.new("BindableEvent")
            end)
            if ok and inst and inst.Event then
                return {
                    Event = inst.Event,
                    Fire = function(self, ...)
                        inst:Fire(...)
                    end
                }
            end
            local sig = Signal.new()
            return {
                Event = sig,
                Fire = function(self, ...)
                    sig:Fire(...)
                end
            }
        end

        local messages = makeEvent()
        local closed = makeEvent()

        local socket = {}
        socket.OnMessage = messages.Event
        socket.OnClose = closed.Event

        function socket.Send(self, message)
            if self ~= socket then
                message = self
            end
            if type(message) == "string" then
                __ws_send(id, message)
            else
                __ws_send(id, tostring(message))
            end
        end

        function socket.Close(self)
            __ws_close(id)
        end

        socket.send = socket.Send
        socket.close = socket.Close

        task.spawn(function()
            while true do
                local inbox, done = __ws_poll(id)

                if inbox then
                    for index = 1, #inbox do
                        messages:Fire(inbox[index])
                    end
                end

                if done then
                    closed:Fire()
                    break
                end

                task.wait(0.03)
            end
        end)

        return socket
    end

    WebSocket.Connect = WebSocket.connect
    WebSocket.New = WebSocket.connect
    WebSocket.new = WebSocket.connect

    local genv = getgenv and getgenv() or _G
    genv.WebSocket = WebSocket
    genv.websocket = WebSocket

    if type(genv.syn) == "table" then
        genv.syn.websocket = WebSocket
    else
        genv.syn = { websocket = WebSocket }
    end

    _G.WebSocket = WebSocket
    _G.websocket = WebSocket
    shared.WebSocket = WebSocket
    shared.websocket = WebSocket
end
)LUA";

    std::string bannerScript = R"LUA(
pcall(function()
    local out = (typeof(print) == "function") and print or warn
    pcall(out, "Module are working")
end)
)LUA";

    std::string hiddenFramesScript = R"LUA(
pcall(function()
    local raw_info, raw_tb = debug.info, debug.traceback
    local ishidden = isstackhidden

    local function hid(fn)
        if fn == nil then return false end
        local ok, v = pcall(ishidden, fn)
        return ok and v == true
    end

    local info = raw_info

    local function traceback(msg, level)
        local any = false
        for a = 1, 250 do
            local fn = raw_info(a, "f")
            if fn == nil then break end
            if hid(fn) then any = true break end
        end
        if not any then return raw_tb(msg, level) end
        local out = typeof(msg) == "string" and (msg .. "\n") or ""
        for a = 1, 250 do
            local fn = raw_info(a, "f")
            if fn == nil then break end
            if not hid(fn) then
                local pos = raw_info(a, "sl")
                if pos and pos ~= "" then out = out .. pos .. "\n" end
            end
        end
        return out
    end

    pcall(function() setreadonly(debug, false) end)
    debug.info = info
    debug.traceback = traceback
    pcall(function() setreadonly(debug, true) end)

end)
)LUA";

    std::string inputScript = R"LUA(
pcall(task.defer, function()
    local genv = getgenv()
    if genv.__rxs_input_vim then
        return
    end

    local vim
    pcall(function()
        vim = game:GetService("VirtualInputManager")
    end)
    if typeof(vim) ~= "Instance" then
        return
    end
    genv.__rxs_input_vim = true

    local uis = game:GetService("UserInputService")

    local buttonTypes = {
        Enum.UserInputType.MouseButton1,
        Enum.UserInputType.MouseButton2,
        Enum.UserInputType.MouseButton3,
    }

    local orig = {}
    for _, name in ipairs({
        "mousemoveabs", "mousemoverel", "mousescroll",
        "mouse1click", "mouse1press", "mouse1release",
        "mouse2click", "mouse2press", "mouse2release",
        "keypress", "keyrelease", "keyclick",
    }) do
        orig[name] = genv[name]
    end

    local function cursor()
        local p = uis:GetMouseLocation()
        local x, y = math.floor(p.X + 0.5), math.floor(p.Y + 0.5)
        if x < 0 or y < 0 then
            local vp = workspace.CurrentCamera.ViewportSize
            x, y = math.floor(vp.X / 2), math.floor(vp.Y / 2)
        end
        return x, y
    end

    local function unlock()
        if uis.MouseBehavior ~= Enum.MouseBehavior.Default then
            pcall(function()
                uis.MouseBehavior = Enum.MouseBehavior.Default
            end)
        end
    end

    local function move(x, y)
        if not pcall(vim.SendMouseMoveEvent, vim, x, y, game) then
            pcall(vim.SendMouseMove, vim, x, y)
        end
        unlock()
    end

    local function button(index, down)
        local x, y = cursor()
        pcall(vim.SendMouseButtonEvent, vim, x, y, index, down, game, 1)
        unlock()
    end

    local vkNames = {
        [0x08] = "Backspace", [0x09] = "Tab", [0x0D] = "Return", [0x10] = "LeftShift",
        [0x11] = "LeftControl", [0x12] = "LeftAlt", [0x13] = "Pause", [0x14] = "CapsLock",
        [0x1B] = "Escape", [0x20] = "Space", [0x21] = "PageUp", [0x22] = "PageDown",
        [0x23] = "End", [0x24] = "Home", [0x25] = "Left", [0x26] = "Up",
        [0x27] = "Right", [0x28] = "Down", [0x2C] = "Print", [0x2D] = "Insert",
        [0x2E] = "Delete", [0x5B] = "LeftSuper", [0x5C] = "RightSuper", [0x5D] = "Menu",
        [0x90] = "NumLock", [0x91] = "ScrollLock", [0xA0] = "LeftShift", [0xA1] = "RightShift",
        [0xA2] = "LeftControl", [0xA3] = "RightControl", [0xA4] = "LeftAlt", [0xA5] = "RightAlt",
    }
    for i = 0, 9 do
        vkNames[0x30 + i] = ({ "Zero", "One", "Two", "Three", "Four", "Five", "Six", "Seven", "Eight", "Nine" })[i + 1]
    end
    for i = 0, 25 do
        vkNames[0x41 + i] = string.char(65 + i)
    end
    for i = 0, 23 do
        vkNames[0x70 + i] = "F" .. (i + 1)   -- F1..F24 (F13 = 0x7C, used by tests)
    end

    local function keyEnum(code)
        if typeof(code) == "EnumItem" then
            return code
        end
        if typeof(code) == "string" then
            local ok, item = pcall(function()
                return Enum.KeyCode[code]
            end)
            if ok and typeof(item) == "EnumItem" then
                return item
            end
            return nil
        end

        local name = vkNames[code]
        if name then
            local ok, item = pcall(function()
                return Enum.KeyCode[name]
            end)
            if ok and typeof(item) == "EnumItem" then
                return item
            end
        end

        for _, item in ipairs(Enum.KeyCode:GetEnumItems()) do
            if item.Value == code then
                return item
            end
        end
    end

    local function keyEvent(code, down)
        local enum = keyEnum(code)
        if not enum then
            return false
        end
        local ok = pcall(vim.SendKeyEvent, vim, down, enum, false, game)
        unlock()
        return ok
    end

    local releaseStale = function() end

    genv.mousemoveabs = function(x, y)
        releaseStale()
        move(math.floor(x + 0.5), math.floor(y + 0.5))
    end

    genv.__mousescroll_os = orig.mousescroll

    local function pressButton(index, down)
        local x, y = cursor()
        local ok = pcall(vim.SendMouseButtonEvent, vim, x, y, index - 1, down, game, 0)
        if not ok then
            ok = pcall(vim.SendMouseButtonEvent, vim, x, y, index - 1, down, game, 1)
        end
        unlock()
        return ok
    end

    genv.mouse1press = function() pressButton(1, true) end
    genv.mouse1release = function() pressButton(1, false) end
    genv.mouse1click = function()
        pressButton(1, true)
        pressButton(1, false)
    end
    genv.mouse2press = function() pressButton(2, true) end
    genv.mouse2release = function() pressButton(2, false) end
    genv.mouse2click = function()
        pressButton(2, true)
        pressButton(2, false)
    end
    genv.mouse3press = function() pressButton(3, true) end
    genv.mouse3release = function() pressButton(3, false) end
    genv.mouse3click = function()
        pressButton(3, true)
        pressButton(3, false)
    end

    for _, serviceName in ipairs({
        "Players", "UserInputService", "RunService", "TweenService", "HttpService",
        "Lighting", "ReplicatedStorage", "ReplicatedFirst", "StarterGui", "StarterPack",
        "SoundService", "ContentProvider", "ContextActionService", "GuiService",
        "TextService", "TeleportService", "CollectionService", "PathfindingService",
        "Teams", "Chat", "MarketplaceService", "LocalizationService", "VirtualUser",
        "HapticService", "VRService", "Stats", "GroupService", "BadgeService",
    }) do
        if genv[serviceName] == nil then
            local ok, service = pcall(function()
                return game:GetService(serviceName)
            end)
            if ok and service ~= nil then
                genv[serviceName] = service
            end
        end
    end

    genv.mousemoverel = function(dx, dy)
        local x, y = cursor()
        move(x + math.floor(dx + 0.5), y + math.floor(dy + 0.5))
    end

    genv.mousescroll = function(delta)
        if __client_focused and __client_focused() then
            return orig.mousescroll(delta)
        end
        if __wheel_os_cycle and __wheel_os_cycle(delta) then
            return
        end
        local x, y = cursor()
        if not pcall(vim.SendMouseWheelEvent, vim, x, y, delta, game) then
            return orig.mousescroll(delta)
        end
        unlock()
    end

    genv.keypress = function(code)
        if not keyEvent(code, true) then
            return orig.keypress(code)
        end
    end

    genv.keyrelease = function(code)
        if not keyEvent(code, false) then
            return orig.keyrelease(code)
        end
    end

    genv.keyclick = function(code)
        if not keyEvent(code, true) then
            return orig.keyclick(code)
        end
        task.wait()
        keyEvent(code, false)
    end
end)
)LUA";

    RegisterSnakeCaseAliases(L);
    task_scheduler::RequestExecution(inputScript);
    task_scheduler::RequestExecution(signal);
    task_scheduler::RequestExecution(websocketScript);
    task_scheduler::RequestExecution(bannerScript);
    task_scheduler::RequestExecution(hiddenFramesScript);
    ApplyLuauFlags();
}
