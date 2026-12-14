#include "Cafe/CafeSystem.h"
#include "Cafe/CafeProcessState.h"
#include "Cafe/OS/common/OSCommon.h"
#include "Cafe/CafeBoot.h"

// APD = Automatic Power Down

namespace coreinit
{
	#define IM_ERROR_NONE 0

	void coreinitExport_IMIsAPDEnabledBySysSettings(PPCInterpreter_t* hCPU)
	{
		debug_printf("IMIsAPDEnabledBySysSettings(0x%08x)\n", hCPU->gpr[3]);
		ppcDefineParamTypePtr(isAPDEnabled, uint32be, 0);
		*isAPDEnabled = 0;
		osLib_returnFromFunction(hCPU, IM_ERROR_NONE);
	}

	void coreinitExport_IMGetTimeBeforeAPD(PPCInterpreter_t* hCPU)
	{
		// parameters:
		// r3	uint32*		returns the remaining number of seconds until auto-shutdown
		memory_writeU32(hCPU->gpr[3], 60 * 30); // 30 minutes
		osLib_returnFromFunction(hCPU, IM_ERROR_NONE);
	}

	void coreinitExport_IMGetTimeBeforeDimming(PPCInterpreter_t* hCPU)
	{
		// parameters:
		// r3	uint32*		returns the remaining number of seconds until dimming
		memory_writeU32(hCPU->gpr[3], 60 * 30); // 30 minutes
		osLib_returnFromFunction(hCPU, IM_ERROR_NONE);
	}

	bool imDimIsEnabled = true;

	void coreinitExport_IMEnableDim(PPCInterpreter_t* hCPU)
	{
		imDimIsEnabled = true;
		osLib_returnFromFunction(hCPU, IM_ERROR_NONE);
	}

	void coreinitExport_IMIsDimEnabled(PPCInterpreter_t* hCPU)
	{
		// parameters:
		// r3	uint32*		returns the remaining number of seconds until auto-shutdown
		memory_writeU32(hCPU->gpr[3], imDimIsEnabled ? 1 : 0); // enabled
		osLib_returnFromFunction(hCPU, IM_ERROR_NONE);
	}

	void coreinitExport_IMGetAPDPeriod(PPCInterpreter_t* hCPU)
	{
		cemuLog_logDebug(LogType::Force, "IMGetAPDPeriod(0x{:08x})", hCPU->gpr[3]);
		// parameters:
		// r3	uint32*		returns the number of seconds until auto-shutdown occurs
		memory_writeU32(hCPU->gpr[3], 600);
		osLib_returnFromFunction(hCPU, IM_ERROR_NONE);
	}

	void coreinitExport_IM_GetParameter(PPCInterpreter_t* hCPU)
	{
		cemuLog_logDebug(LogType::Force, "IM_GetParameter()");

		ppcDefineParamS32(imHandle, 0); // handle from IM_Open()
		ppcDefineParamS32(uknR4, 1);
		ppcDefineParamS32(parameterId, 2);
		ppcDefineParamStructPtr(output, void, 3);
		ppcDefineParamS32(uknR7, 4);
		ppcDefineParamS32(uknR8, 5);

		if (parameterId == 0)
		{
			// inactive seconds
			*(uint32be*)output = 600;
		}
		else
		{
			cemu_assert_unimplemented();
		}

		osLib_returnFromFunction(hCPU, IM_ERROR_NONE);
	}

	void coreinitExport_IM_GetRuntimeParameter(PPCInterpreter_t* hCPU)
	{
		cemuLog_logDebug(LogType::Force, "IM_GetRuntimeParameter()");

		ppcDefineParamS32(parameterId, 0);
		ppcDefineParamStructPtr(output, void, 1);

		if (parameterId == 8)
		{
			// indicates if last session was ended due to auto-power-down
			*(uint32be*)output = 0;
		}
		else
		{
			cemu_assert_unimplemented();
		}

		osLib_returnFromFunction(hCPU, IM_ERROR_NONE);
	}

	void coreinitExport_IM_GetHomeButtonParams(PPCInterpreter_t* hCPU)
	{
		debug_printf("IM_GetHomeButtonParams(...)\n");
		ppcDefineParamS32(imObj, 0);
		ppcDefineParamMPTR(ipcBuf, 1);
		ppcDefineParamMPTR(paramOut, 2);
		ppcDefineParamS32(uknR6, 3);
		ppcDefineParamS32(uknR7, 4);

		// +0 IMHomeButtonType (0 none, 1 Wii Remote, 2 Wii Remote URC, 3 Wii Remote extension, 4 GamePad), +4 controller
		// index (see decaf-emu). The Browser (surf.rpx) needs "none" when the HOME Menu wasn't opened, so report the
		// GamePad only to the HOME Menu, which is started by a HOME button press
		uint64 currentTitleId = CafeSystem::GetForegroundTitleId();
		bool isHomeMenu = (currentTitleId & 0xFFFFFFFFFFFFF0FFULL) == 0x000500301001000AULL;
		memory_writeU32(paramOut + 0x0, isHomeMenu ? 4 : 0);
		memory_writeU32(paramOut + 0x4, 0);

		// for scope.rpx (Download Manager)
		//memory_writeU32(paramOut + 0x0, 1);
		//memory_writeU32(paramOut + 0x4, 2); // some sort of index (starting at 1?)


		osLib_returnFromFunction(hCPU, IM_ERROR_NONE);
	}

	/* IM (/dev/im, IOSU's power and idle manager). IM_Open/IM_Close: a handle for the IM_ calls. IM_SetDeviceStateEx:
	   System Settings calls it after "the console will shut down" (format, Delete All Content) and keeps calling it
	   until the power goes off. Cemu treats any call as power off / restart and boots Cafe OS again from root, like
	   the next power-on (the user would press power again). The arguments are logged to tell the states apart */

	static std::atomic<uint32> s_imLogBudget = 32;

	static void _IMLogCall(PPCInterpreter_t* hCPU, const char* name)
	{
		if (s_imLogBudget == 0)
			return;
		s_imLogBudget--;
		cemuLog_log(LogType::Force, "IM: {}(r3 0x{:08x}, r4 0x{:08x}, r5 0x{:08x}, r6 0x{:08x}, r7 0x{:08x}) LR 0x{:08x} title {:016x}",
			name, hCPU->gpr[3], hCPU->gpr[4], hCPU->gpr[5], hCPU->gpr[6], hCPU->gpr[7], hCPU->spr.LR, CafeSystem::GetForegroundTitleId());
		for (int r = 3; r <= 6; r++)
		{
			MPTR addr = hCPU->gpr[r];
			if (addr < 0x01000000 || !memory_isAddressRangeAccessible(addr, 0x20))
				continue;
			const uint8* p = memory_getPointerFromVirtualOffset(addr);
			std::string hex;
			for (uint32 i = 0; i < 0x20; i++)
				hex += fmt::format("{:02x}{}", p[i], (i & 3) == 3 ? " " : "");
			cemuLog_log(LogType::Force, "IM:   r{} -> {}", r, hex);
		}
	}

	void coreinitExport_IM_Open(PPCInterpreter_t* hCPU)
	{
		_IMLogCall(hCPU, "IM_Open");
		osLib_returnFromFunction(hCPU, 0x494D); // a handle (IOS handles are >= 0)
	}

	void coreinitExport_IM_Close(PPCInterpreter_t* hCPU)
	{
		_IMLogCall(hCPU, "IM_Close");
		osLib_returnFromFunction(hCPU, IM_ERROR_NONE);
	}

	void coreinitExport_IM_SetDeviceStateEx(PPCInterpreter_t* hCPU)
	{
		_IMLogCall(hCPU, "IM_SetDeviceStateEx");
		CafeBoot::RequestReboot(fmt::format("IM_SetDeviceStateEx(r4 0x{:x}, r5 0x{:x}) from {:016x} (power off)", hCPU->gpr[4], hCPU->gpr[5], CafeSystem::GetForegroundTitleId()));
		osLib_returnFromFunction(hCPU, IM_ERROR_NONE);
	}

	void InitializeIM()
	{
		osLib_addFunction("coreinit", "IMIsAPDEnabledBySysSettings", coreinitExport_IMIsAPDEnabledBySysSettings);
		osLib_addFunction("coreinit", "IMGetTimeBeforeAPD", coreinitExport_IMGetTimeBeforeAPD);
		osLib_addFunction("coreinit", "IMGetTimeBeforeDimming", coreinitExport_IMGetTimeBeforeDimming);
		osLib_addFunction("coreinit", "IMEnableDim", coreinitExport_IMEnableDim);
		osLib_addFunction("coreinit", "IMIsDimEnabled", coreinitExport_IMIsDimEnabled);
		osLib_addFunction("coreinit", "IMGetAPDPeriod", coreinitExport_IMGetAPDPeriod);
		osLib_addFunction("coreinit", "IM_GetHomeButtonParams", coreinitExport_IM_GetHomeButtonParams);
		osLib_addFunction("coreinit", "IM_GetParameter", coreinitExport_IM_GetParameter);
		osLib_addFunction("coreinit", "IM_GetRuntimeParameter", coreinitExport_IM_GetRuntimeParameter);
		osLib_addFunction("coreinit", "IM_Open", coreinitExport_IM_Open);
		osLib_addFunction("coreinit", "IM_Close", coreinitExport_IM_Close);
		osLib_addFunction("coreinit", "IM_SetDeviceStateEx", coreinitExport_IM_SetDeviceStateEx);
	}

};

// per-process state, saved/restored when the title is suspended (see Cafe/CafeProcessState.h)
namespace coreinit
{
	CAFE_PROCESS_STATE(imDimIsEnabled);
}
