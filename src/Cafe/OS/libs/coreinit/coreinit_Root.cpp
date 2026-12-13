#include "Cafe/OS/common/OSCommon.h"
#include "Cafe/OS/libs/coreinit/coreinit_Root.h"
#include "Cafe/OS/libs/coreinit/coreinit_Misc.h"
#include "Cafe/OS/libs/coreinit/coreinit_TransitionAudio.h"
#include "Cafe/CafeSystem.h"
#include "Cafe/CafeBoot.h"
#include "Cafe/TitleList/TitleList.h"
#include "Cafe/HW/Espresso/PPCState.h"
#include "util/helpers/helpers.h"

#include <thread>

void PPCInterpreter_startHLETraceLogged(std::string_view reason, uint32 durationMs, sint32 maxLines); // PPCInterpreterHLE.cpp

/* The root process

   root.rpx is the first process a console starts (CafeBoot.cpp). It calls kernel-level functions no game uses. Cemu
   implements them here, mostly as logged stubs: what root passes is not documented, so every call logs its first
   arguments and the caller (LR) for the next step. OSLaunchTitlel (start the master title) becomes a normal title
   switch. If root panics, sends a fatal error or hasn't started a title after ROOT_WATCHDOG_SECONDS, the default title
   is started directly */

namespace coreinit
{
	static constexpr uint32 ROOT_WATCHDOG_SECONDS = 10;
	static constexpr uint32 ROOT_STUB_LOG_LIMIT = 16; // log lines per stub

	bool __OSIsRootProcess()
	{
		return CafeSystem::GetForegroundTitleId() == CafeBoot::OS_TITLE_ID;
	}

	static void _LogRootCall(const char* lib, const char* name, PPCInterpreter_t* hCPU, std::atomic<uint32>& counter)
	{
		uint32 n = counter.fetch_add(1);
		if (n >= ROOT_STUB_LOG_LIMIT)
			return;
		cemuLog_log(LogType::Force, "root: {}.{}(0x{:08x}, 0x{:08x}, 0x{:08x}, 0x{:08x}, 0x{:08x}) (LR 0x{:08x}){}", lib, name,
			hCPU->gpr[3], hCPU->gpr[4], hCPU->gpr[5], hCPU->gpr[6], hCPU->gpr[7], hCPU->spr.LR,
			n + 1 == ROOT_STUB_LOG_LIMIT ? " (further calls not logged)" : "");
	}

	/* starting the master title */

	static bool _IsInstalled(uint64 titleId)
	{
		TitleInfo titleInfo;
		return titleId != 0 && CafeTitleList::GetFirstByTitleId(titleId, titleInfo) && titleInfo.IsValid();
	}

	bool __OSRootFallback(const char* reason)
	{
		if (!__OSIsRootProcess())
			return false;
		uint64 titleId = CafeBoot::GetBootDefaultTitle();
		cemuLog_log(LogType::Force, "root: {}, starting the default title {:016x} directly", reason, titleId);
		__LaunchByTitleId(titleId, 0, nullptr); // suspends this thread and switches title
		return true;
	}

	bool __OSRootStartMasterTitle(const char* source)
	{
		if (!__OSIsRootProcess())
			return false;
		uint64 titleId = CafeBoot::GetBootDefaultTitle();
		cemuLog_log(LogType::Force, "root: {}: root hands over the foreground, starting the master title {:016x}", source, titleId);
		__LaunchByTitleId(titleId, 0, nullptr); // suspends this thread and switches title
		return true;
	}

	// OSLaunchTitlel(uint64 titleId, uint32 argc, ...): varargs are argc strings
	static void export_OSLaunchTitlel(PPCInterpreter_t* hCPU)
	{
		uint64 titleId = ((uint64)hCPU->gpr[3] << 32) | hCPU->gpr[4];
		uint32 argc = hCPU->gpr[5];
		std::vector<MEMPTR<char>> argv;
		std::string argText;
		for (uint32 i = 0; i < argc && i < 5; i++)
		{
			MEMPTR<char> arg{ hCPU->gpr[6 + i] };
			argv.emplace_back(arg);
			argText += fmt::format(" \"{}\"", arg ? std::string(arg.GetPtr(), strnlen(arg.GetPtr(), 256)) : "");
		}
		cemuLog_log(LogType::Force, "OSLaunchTitlel({:016x}, argc {}){} (LR 0x{:08x})", titleId, argc, argText, hCPU->spr.LR);
		uint64 target = titleId;
		if (!_IsInstalled(target))
		{
			target = CafeBoot::GetBootDefaultTitle();
			cemuLog_log(LogType::Force, "OSLaunchTitlel: {:016x} is not installed, starting the default title {:016x}", titleId, target);
		}
		if (__OSIsRootProcess())
			cemuLog_log(LogType::Force, "root: starting the master title {:016x}", target);
		__LaunchByTitleId(target, (uint32)argv.size(), argv.data());
		osLib_returnFromFunction(hCPU, 0);
	}

	static void export_OSGetOSID(PPCInterpreter_t* hCPU)
	{
		osLib_returnFromFunction64(hCPU, CafeBoot::OS_TITLE_ID);
	}

	static void export_OSSendFatalError(PPCInterpreter_t* hCPU)
	{
		static std::atomic<uint32> s_count;
		_LogRootCall("coreinit", "OSSendFatalError", hCPU, s_count);
		if (__OSRootFallback("OSSendFatalError"))
			return;
		osLib_returnFromFunction(hCPU, 0);
	}

	// unknown signature: if the first two arguments point to guest memory, report no arguments there
	static void export_OSGetCallArgs(PPCInterpreter_t* hCPU)
	{
		static std::atomic<uint32> s_count;
		_LogRootCall("coreinit", "OSGetCallArgs", hCPU, s_count);
		for (uint32 r : { 3u, 4u })
		{
			MPTR addr = hCPU->gpr[r];
			if (addr >= 0x01000000 && memory_isAddressRangeAccessible(addr, 4))
				memory_writeU32(addr, 0);
		}
		osLib_returnFromFunction(hCPU, 0);
	}

	static void export_AXStartTransitionAudio(PPCInterpreter_t* hCPU)
	{
		static std::atomic<uint32> s_count;
		_LogRootCall("snd_core", "AXStartTransitionAudio", hCPU, s_count);
		// root fills the buffer with its boot sound: plain 48 kHz 16-bit stereo PCM without the btsnd header, played once
		TransitionAudio_PlayBufferAsRawPCM(CafeSystem::GetForegroundTitleId());
		osLib_returnFromFunction(hCPU, 0);
	}

	/* settings root reads and writes (crash recovery, test settings, ...): kept host-side, 0 by default */

	static std::mutex s_settingsMutex;
	static std::map<std::string, uint32> s_settings;

	/* logged stubs */

	enum class StubKind
	{
		Return, // returns value
		Quiet, // returns value, no log (called often by other titles too)
		Get, // returns the stored setting
		Set, // stores r3 as the setting
	};

	struct RootStub
	{
		const char* lib;
		const char* name;
		StubKind kind;
		uint32 value; // Return/Quiet: result
		const char* setting; // Get/Set: setting name
	};

	static const RootStub s_rootStubs[] = {
		// coreinit
		{ "coreinit", "IM_SetRuntimeParameter", StubKind::Return, 0 },
		{ "coreinit", "OSEnforceInorderIO", StubKind::Quiet, 0 },
		{ "coreinit", "OSGetCrashInfo", StubKind::Return, 0 },
		{ "coreinit", "OSIsECOMode", StubKind::Return, 0 },
		{ "coreinit", "__KernelGetInfo", StubKind::Return, 0 },
		{ "coreinit", "__OSRecycle", StubKind::Return, 0 },
		{ "coreinit", "__OSZeroProcessMemory", StubKind::Return, 0 }, // a new Cemu process starts with clean memory
		{ "coreinit", "__OSRootLoadShared", StubKind::Return, 0 },
		{ "coreinit", "__OSClearAppCrash", StubKind::Return, 0 },
		{ "coreinit", "__OSGetAppCrashControl", StubKind::Get, 0, "AppCrashControl" },
		{ "coreinit", "__OSSetAppCrashControl", StubKind::Set, 0, "AppCrashControl" },
		{ "coreinit", "__OSGetCrashDetailLevel", StubKind::Get, 0, "CrashDetailLevel" },
		{ "coreinit", "__OSSetCrashDetailLevel", StubKind::Set, 0, "CrashDetailLevel" },
		{ "coreinit", "__OSGetCrashRecovery", StubKind::Get, 0, "CrashRecovery" },
		{ "coreinit", "__OSSetCrashRecovery", StubKind::Set, 0, "CrashRecovery" },
		{ "coreinit", "__OSGetSavedAudioFlags", StubKind::Get, 0, "SavedAudioFlags" },
		{ "coreinit", "__OSSetSavedAudioFlags", StubKind::Set, 0, "SavedAudioFlags" },
		{ "coreinit", "__OSGetTestSetting", StubKind::Get, 0, "TestSetting" },
		{ "coreinit", "__OSSetTestSetting", StubKind::Set, 0, "TestSetting" },
		{ "coreinit", "__OSGetTimestampLevel", StubKind::Get, 0, "TimestampLevel" },
		{ "coreinit", "__OSSetTimestampLevel", StubKind::Set, 0, "TimestampLevel" },
		{ "coreinit", "__OSSetCosReportMasks", StubKind::Set, 0, "CosReportMasks" },
		// avm (TV settings)
		{ "avm", "AVMGetTVUnderScan", StubKind::Return, 0 },
		{ "avm", "AVMReadSystemTVUnderScanConfig", StubKind::Return, 0 },
		{ "avm", "AVMSetTVUnderScan", StubKind::Return, 0 },
		{ "avm", "AVMIsDRHVideoCaptureOn", StubKind::Return, 0 },
		{ "avm", "AVMSetDRHVideoCapture", StubKind::Return, 0 },
		{ "avm", "AVMSetHDCPEnable", StubKind::Return, 0 },
		// dmae: root clears the memory of the process areas. Not done: Cemu's processes start with clean memory, and
		// filling physical memory could hit the memory of the running process
		{ "dmae", "DMAEFillMemPhys", StubKind::Return, 0 },
		// gx2
		{ "gx2", "GX2SetTVEnable", StubKind::Quiet, 0 },
		{ "gx2", "GX2SetDRCEnable", StubKind::Quiet, 0 },
		{ "gx2", "GX2ProtectLastFrame", StubKind::Return, 0 },
		// network config, video decoder, input
		{ "nsysnet", "netconf_init", StubKind::Return, 0 },
		{ "nsysnet", "netconf_close", StubKind::Return, 0 },
		{ "nsysuvd", "UVD_RootRun", StubKind::Return, 0 },
		{ "padscore", "WPADShutdown", StubKind::Return, 0 },
		{ "vpad", "VPADShutdown", StubKind::Return, 0 },
		// transition audio (boot sound)
		{ "snd_core", "AXSetUpTransitionAudio", StubKind::Return, 0 },
		{ "sndcore2", "AXSetUpTransitionAudio", StubKind::Return, 0 },
	};

	static std::atomic<uint32> s_rootStubCounters[std::size(s_rootStubs)];

	template<size_t N>
	static void _RootStubHandler(PPCInterpreter_t* hCPU)
	{
		const RootStub& stub = s_rootStubs[N];
		uint32 result = stub.value;
		if (stub.kind == StubKind::Get || stub.kind == StubKind::Set)
		{
			std::unique_lock _l(s_settingsMutex);
			if (stub.kind == StubKind::Set)
				s_settings[stub.setting] = hCPU->gpr[3];
			else
				result = s_settings[stub.setting];
		}
		if (stub.kind != StubKind::Quiet)
			_LogRootCall(stub.lib, stub.name, hCPU, s_rootStubCounters[N]);
		osLib_returnFromFunction(hCPU, result);
	}

	template<size_t... I>
	static void _RegisterRootStubs(std::index_sequence<I...>)
	{
		(osLib_addFunction(s_rootStubs[I].lib, s_rootStubs[I].name, _RootStubHandler<I>), ...);
	}

	/* watchdog */

	static void _StartRootWatchdog()
	{
		uint32 generation = __OSGetProcessGeneration();
		std::thread([generation]() {
			::SetThreadName("RootWatchdog");
			for (uint32 i = 0; i < ROOT_WATCHDOG_SECONDS * 10; i++)
			{
				std::this_thread::sleep_for(std::chrono::milliseconds(100));
				if (generation != __OSGetProcessGeneration())
					return; // root started a title (or the emulation ended)
			}
			if (__OSForceTitleSwitchFromHost(CafeBoot::GetBootDefaultTitle(), generation, fmt::format("root.rpx has not started a title after {} s", ROOT_WATCHDOG_SECONDS).c_str()))
				return;
		}).detach();
	}

	void InitializeRoot()
	{
		_RegisterRootStubs(std::make_index_sequence<std::size(s_rootStubs)>{});
		osLib_addFunction("coreinit", "OSLaunchTitlel", export_OSLaunchTitlel);
		osLib_addFunction("coreinit", "OSGetOSID", export_OSGetOSID);
		osLib_addFunction("coreinit", "OSSendFatalError", export_OSSendFatalError);
		osLib_addFunction("coreinit", "OSGetCallArgs", export_OSGetCallArgs);
		osLib_addFunction("snd_core", "AXStartTransitionAudio", export_AXStartTransitionAudio);
		osLib_addFunction("sndcore2", "AXStartTransitionAudio", export_AXStartTransitionAudio);

		for (auto& counter : s_rootStubCounters)
			counter = 0;
		if (!__OSIsRootProcess())
			return;
		{
			std::unique_lock _l(s_settingsMutex);
			s_settings.clear();
		}
		cemuLog_log(LogType::Force, "root: the root process is starting (watchdog {} s)", ROOT_WATCHDOG_SECONDS);
		PPCInterpreter_startHLETraceLogged("root.rpx", ROOT_WATCHDOG_SECONDS * 1000, 3000);
		_StartRootWatchdog();
	}
}
