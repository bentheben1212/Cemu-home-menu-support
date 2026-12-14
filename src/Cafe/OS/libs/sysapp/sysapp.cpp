#include "Cafe/OS/common/OSCommon.h"
#include "sysapp.h"
#include "Cafe/Filesystem/fsc.h"
#include "Cafe/CafeSystem.h"
#include "Cafe/CafeProcess.h"
#include "Cafe/OS/libs/coreinit/coreinit_FG.h"
#include "Cafe/OS/libs/coreinit/coreinit_Misc.h"
#include "Cafe/TitleList/TitleList.h"
#include "Cafe/OS/libs/nn_acp/nn_acp.h"
#include "Cafe/OS/libs/coreinit/coreinit_SysHeap.h"
#include "Cafe/IOSU/legacy/iosu_act.h"
#include "Cafe/CafeBoot.h"
#include "Cafe/SetupSandbox.h"

typedef struct  
{
	MEMPTR<char> argStr;
	uint32be size;
}sysStandardArguments_t;

typedef struct
{
	// guessed
	/* +0x00 */ MEMPTR<uint8>	sysAnchor;
	/* +0x04 */ uint32be		sysAnchorSize;
	/* +0x08 */ MEMPTR<uint8>	sysResult;
	/* +0x0C */ uint32be		sysResultSize;
}sysDeserializeStandardArguments_t;

typedef struct
{
	// used for setting arguments, maybe wrong?
	/* +0x00 */ sysStandardArguments_t standardArguments;
	/* +0x08 */ uint32be mode;
	/* +0x0C */ uint32be slot_id;
	/* +0x10 */ MEMPTR<uint8> mii;
}sysMiiStudioArguments_t;

typedef struct  
{
	// used for getting arguments
	/* +0x00 */ sysStandardArguments_t standardArguments; // ?
	/* +0x08 */ uint32 ukn08;
	/* +0x0C */ uint32 ukn0C;
	/* +0x10 */ uint32be mode;
	/* +0x14 */ uint32be slot_id;
	/* +0x18 */ MEMPTR<uint8> mii;
	/* +0x1C */ uint32be miiSize;
}sysMiiStudioArguments2_t;

typedef struct  
{
	/* +0x00 */ sysDeserializeStandardArguments_t standardArguments;
	/* +0x10 */ uint32be jumpTo; // see below for list of available values
	/* +0x14 */ uint32be needsReturn;
	/* +0x18 */ uint32be firstBootMode;
}sysSettingsArguments_t;

static_assert(sizeof(sysSettingsArguments_t) == 0x1C);
static_assert(offsetof(sysSettingsArguments_t, jumpTo) == 0x10);
static_assert(offsetof(sysSettingsArguments_t, needsReturn) == 0x14);
static_assert(offsetof(sysSettingsArguments_t, firstBootMode) == 0x18);

/*
Sys settings jumpTo values:
0x00 -> Normal launch
0x01 -> Internet settings
0x02 -> Data management
0x03 -> TV remote
0x04 -> Date settings
0x05 -> Country settings
0x06 -> System update

0x64 -> Initial system configuration (after Wii U GamePad was configured)
0x65 -> Crashes
0x66 -> Delete All Content and Settings (throws erreula after a second)
0x67 -> Quick Start Settings
0x68 -> TV connection type
0x69 -> Data management
0xFF -> Data transfer
*/

typedef struct
{
	/* +0x00 */ sysDeserializeStandardArguments_t standardArguments; // guessed
	/* +0x10 */ uint32be ukn10;
	/* +0x14 */ uint32be ukn14;
}eshopArguments_t;

static_assert(sizeof(eshopArguments_t) == 0x18);

#define SYS_STANDARD_ARGS_MAX_LEN		0x1000

#define OS_COPY_MAX_DATA_SIZE			(0x400000-4)

void appendDataToBuffer(uint32 currentCopyDataSize, char* str, sint32 size)
{
	coreinit::__OSAppendCopyData((uint8*)str, size);
}

sint32 _serializeArgsToBuffer(uint32 currentCopyDataSize, const char* argName, char* str, sint32 size, void (*appendFunc)(uint32 currentCopyDataSize, char* str, sint32 size))
{
	if (strnlen(argName, 0x41) == 0x40)
		return -0x2710;
	if (size > 0x200000)
		return -0x7530;
	char tempStr[0x80];
	if (size != 0 && str != nullptr)
	{
		sint32 textSize = sprintf(tempStr, "<%s %s=%u>", argName, "size", size);
		if ((currentCopyDataSize + textSize + size) >= OS_COPY_MAX_DATA_SIZE)
			return 0xFFFF63C0;
		appendFunc(currentCopyDataSize, str, size);
		appendFunc(currentCopyDataSize, tempStr, textSize);
	}
	else
	{
		sint32 textSize = sprintf(tempStr, "<%s>", argName);
		appendFunc(currentCopyDataSize, tempStr, textSize);
	}
	return 0;
}

sint32 SYSPackArgs()
{
	uint32 currentCopyDataSize = coreinit::__OSGetCopyDataSize();
	char sysPackStr[128];
	sint32 textSize = sprintf(sysPackStr, "<%s %s=%u>", "sys:pack", "size", currentCopyDataSize);
	if ((currentCopyDataSize + textSize) > OS_COPY_MAX_DATA_SIZE)
		return 0xFFFF4480;
	coreinit::__OSAppendCopyData((uint8*)sysPackStr, textSize);
	return 0;
}

sint32 SYSSerializeSysArgs(const char* argName, char* str, sint32 size)
{
	uint32 currentCopyDataSize = coreinit::__OSGetCopyDataSize();
	sint32 r = _serializeArgsToBuffer(currentCopyDataSize, argName, str, size, appendDataToBuffer);
	if (r < 0)
		return r;
	return 0;
}

sint32 _SYSSerializeStandardArgsIn(sysStandardArguments_t* standardArgs)
{
	if (strnlen(standardArgs->argStr.GetPtr(), SYS_STANDARD_ARGS_MAX_LEN + 4) > SYS_STANDARD_ARGS_MAX_LEN)
	{
		return 0xFFFF63C0;
	}
	SYSSerializeSysArgs("sys:anchor", standardArgs->argStr.GetPtr(), standardArgs->size);
	SYSPackArgs();
	return 0;
}

sint32 _SYSAppendCallerInfo()
{
	// todo
	return 0;
}

typedef struct  
{
	uint32be id;
	uint32be type;
	// union data here - todo
}sysArgSlot_t;

#define SYS_ARG_ID_END				0	// indicates end of sysArgSlot_t array
#define SYS_ARG_ID_ANCHOR			100

typedef struct
{
	char* argument;
	uint32 size;
	uint8* data;
}deserializedArg_t;

uint32 _sysArg_packSize = 0;

void clearSysArgs()
{
	_sysArg_packSize = 0;
}

void deserializeSysArg(deserializedArg_t* deserializedArg)
{
	if (strcmp(deserializedArg->argument, "sys:pack") == 0)
		_sysArg_packSize = deserializedArg->size;
	// todo
}

sint32 _deserializeSysArgsEx2(uint8* copyDataPtr, sint32 copyDataSize, void(*cbDeserializeArg)(deserializedArg_t* deserializedArg, void* customParam), void* customParam)
{
	sint32 idx = copyDataSize - 1;
	sint32 argSlotIndex = 0;
	while (idx >= 0)
	{
		if (copyDataPtr[idx] == '>')
		{
			// find matching '<'
			sint32 idxStart = idx;
			while (true)
			{
				idxStart--;
				if (idxStart < 0)
					return 1;
				if (copyDataPtr[idxStart] == '<')
					break;
			}
			sint32 idxDataEnd = idxStart;
			idxStart++;
			// parse argument name
			char argumentName[64];
			sint32 idxCurrent = idxStart;
			while( idxCurrent <= idx )
			{
				argumentName[idxCurrent - idxStart] = copyDataPtr[idxCurrent];
				if ((idxCurrent - idxStart) >= 60)
					return 1;
				if (copyDataPtr[idxCurrent] == ' ' || copyDataPtr[idxCurrent] == '>')
				{
					argumentName[idxCurrent - idxStart] = '\0';
					break;
				}
				idxCurrent++;
			}
			// parse size (if any)
			while (copyDataPtr[idxCurrent] == ' ')
				idxCurrent++;
			sint32 argumentDataSize;
			if (copyDataPtr[idxCurrent] == '>')
			{
				argumentDataSize = 0;
			}
			else if ((copyDataSize - idxCurrent) >= 5 && memcmp(copyDataPtr+idxCurrent, "size", 4) == 0)
			{
				idxCurrent += 4;
				// skip whitespaces and '='
				while (copyDataPtr[idxCurrent] == ' ' || copyDataPtr[idxCurrent] == '=')
					idxCurrent++;
				// parse size value
				char tempSizeStr[32];
				sint32 sizeParamLen = idx - idxCurrent;
				if (sizeParamLen < 0 || sizeParamLen >= 30)
					return 1;
				memcpy(tempSizeStr, copyDataPtr+idxCurrent, sizeParamLen);
				tempSizeStr[sizeParamLen] = '\0';
				argumentDataSize = atol(tempSizeStr);
			}
			else
			{
				assert_dbg();
				return 1;
			}
			cemu_assert(argumentDataSize >= 0 && argumentDataSize < 1024*1024*8); // sanity check. Figure out what the limits are on real HW
			cemu_assert(idxStart >= (argumentDataSize + 1));
			idx = idxStart - argumentDataSize - 1; // beginning of data
			deserializedArg_t deserializedArg = { 0 };
			deserializedArg.argument = argumentName;
			cemu_assert((idx + argumentDataSize) <= copyDataSize);
			deserializedArg.size = argumentDataSize;
			deserializedArg.data = copyDataPtr + idx;
			deserializeSysArg(&deserializedArg);
			if (cbDeserializeArg)
				cbDeserializeArg(&deserializedArg, customParam);

			idx--;
		}
		else if (copyDataPtr[idx] == ']')
		{
			assert_dbg();
		}
		else
			return 1;
	}
	return 0;
}

void _deserializeSysArgsEx(void(*cbDeserializeArg)(deserializedArg_t* deserializedArg, void* customParam), void* customParam)
{
	sint32 copyDataSize = coreinit::__OSGetCopyDataSize();
	uint8* copyDataPtr = coreinit::__OSGetCopyDataPtr();
	_deserializeSysArgsEx2(copyDataPtr, copyDataSize, cbDeserializeArg, customParam);
}

void SYSDeserializeSysArgs(void(*cbDeserializeArg)(deserializedArg_t* deserializedArg, void* customParam), sysArgSlot_t* argSlots)
{
	_deserializeSysArgsEx(cbDeserializeArg, argSlots);
}

sint32 _deserializeArgs(void* customParam, sint32 customParamSize, void(*cbDeserializeArg)(deserializedArg_t* deserializedArg, void* customParam))
{
	memset(customParam, 0, customParamSize);
	clearSysArgs();
	_deserializeSysArgsEx(cbDeserializeArg, customParam);
	return 0;
}

void _unpackSysWorkaround()
{
	// unpack sys
	clearSysArgs();
	_deserializeSysArgsEx(NULL, NULL);
	if (_sysArg_packSize != 0)
	{
		coreinit::__OSResizeCopyData(_sysArg_packSize);
	}
}

void cbDeserializeArg_MiiMaker(deserializedArg_t* deserializedArg, void* customParam)
{
	sysMiiStudioArguments2_t* miiStudioArgs = (sysMiiStudioArguments2_t*)customParam;

	if (strcmp(deserializedArg->argument, "mode") == 0)
	{
		miiStudioArgs->mode = *(uint32be*)deserializedArg->data;
	}
	else if (strcmp(deserializedArg->argument, "mii") == 0)
	{
		assert_dbg();
	}
	else if (strcmp(deserializedArg->argument, "slot_id") == 0)
	{
#ifdef CEMU_DEBUG_ASSERT
		assert_dbg();
#endif
	}
	else
	{
#ifdef CEMU_DEBUG_ASSERT
		assert_dbg();
#endif
	}
}

// Mii Maker launch request (mode, account slot, Mii). Copy data (sys args) are not passed between titles yet, so the
// request is kept here and handed to Mii Maker through _SYSGetMiiStudioArgs when it starts
static struct
{
	bool pending = false;
	uint32 mode = 0;
	uint32 slotId = 0;
	bool hasMii = false;
	std::array<uint8, 0x60> mii{};
}s_miiStudioRequest;

// result passed by _SYSReturnToCallerWithStandardResult, read by the caller through SYSGetStandardResult
static bool s_hasStandardResult = false;
static uint32 s_standardResult = 0;

// The caller's anchor: data a title passes along when it launches another one (e.g. the Wii U Menu's progress in
// "add a user" when it opens Mii Maker). When the launched title returns, the caller gets it back through
// SYSGetStandardArgs and continues where it left off. Copy data is not passed between titles yet, so it is kept here
static struct
{
	uint64 callerTitleId = 0;
	std::vector<uint8> anchor;
	bool returned = false; // the launched title returned to the caller, deliver the anchor to it
	std::chrono::steady_clock::time_point firstDelivery{};
	bool delivered = false;
	MEMPTR<uint8> anchorBuffer;
	MEMPTR<uint8> resultBuffer;
}s_callerAnchor;

// keeps the caller's anchor (the standard args of a launch call), the caller gets it back when the launched title returns
static void _KeepCallerAnchor(const char* funcName, sysStandardArguments_t* stdArgs)
{
	s_callerAnchor = {};
	s_callerAnchor.callerTitleId = CafeSystem::GetForegroundTitleId();
	MPTR stdArgsAddr = MEMPTR<void>(stdArgs).GetMPTR();
	if (!stdArgs || !memory_isAddressRangeAccessible(stdArgsAddr, sizeof(sysStandardArguments_t)))
		return;
	MPTR anchorAddr = stdArgs->argStr.GetMPTR();
	uint32 anchorSize = stdArgs->size;
	if (anchorAddr != 0 && anchorSize != 0 && anchorSize <= 0x10000 && memory_isAddressRangeAccessible(anchorAddr, anchorSize))
	{
		s_callerAnchor.anchor.assign((uint8*)memory_getPointerFromVirtualOffset(anchorAddr), (uint8*)memory_getPointerFromVirtualOffset(anchorAddr) + anchorSize);
		std::string head;
		for (uint32 i = 0; i < std::min<uint32>(anchorSize, 0x40); i++)
			head += fmt::format("{:02x}{}", s_callerAnchor.anchor[i], (i % 4) == 3 ? " " : "");
		cemuLog_log(LogType::Force, "{}: caller anchor 0x{:x} bytes: {}", funcName, anchorSize, head);
	}
}

void PPCInterpreter_startHLETraceLogged(std::string_view reason, uint32 durationMs, sint32 maxLines);

// fills the anchor and result a launched title returned to the current one (see s_callerAnchor). Returns false if none
static bool _FillReturnedStandardArgs(sysDeserializeStandardArguments_t* argsOut, const char* funcName)
{
	if (!s_callerAnchor.returned || CafeSystem::GetForegroundTitleId() != s_callerAnchor.callerTitleId)
		return false;
	auto now = std::chrono::steady_clock::now();
	if (s_callerAnchor.delivered && now - s_callerAnchor.firstDelivery > std::chrono::seconds(30))
	{
		s_callerAnchor = {}; // consumed by this run of the caller
		return false;
	}
	if (!s_callerAnchor.delivered)
	{
		// in the caller's system heap, which lives as long as the title
		s_callerAnchor.anchorBuffer = nullptr;
		if (!s_callerAnchor.anchor.empty())
		{
			uint8* buf = (uint8*)coreinit::OSAllocFromSystem((uint32)s_callerAnchor.anchor.size(), 0x40);
			if (buf)
				memcpy(buf, s_callerAnchor.anchor.data(), s_callerAnchor.anchor.size());
			s_callerAnchor.anchorBuffer = buf;
		}
		uint8* res = (uint8*)coreinit::OSAllocFromSystem(4, 0x40);
		if (res)
			*(uint32be*)res = s_hasStandardResult ? s_standardResult : 0;
		s_callerAnchor.resultBuffer = res;
		s_callerAnchor.delivered = true;
		s_callerAnchor.firstDelivery = now;
		cemuLog_log(LogType::Force, "{}: returning the anchor (0x{:x} bytes) and result 0x{:08x} to {:016x} (LR 0x{:08x})", funcName, s_callerAnchor.anchor.size(), s_hasStandardResult ? s_standardResult : 0, s_callerAnchor.callerTitleId, PPCInterpreter_getCurrentInstance()->spr.LR);
		::PPCInterpreter_startHLETraceLogged("caller got its anchor back", 60000, 3000);
	}
	if (s_callerAnchor.anchorBuffer)
	{
		argsOut->sysAnchor = s_callerAnchor.anchorBuffer;
		argsOut->sysAnchorSize = (uint32)s_callerAnchor.anchor.size();
	}
	if (s_callerAnchor.resultBuffer)
	{
		argsOut->sysResult = s_callerAnchor.resultBuffer;
		argsOut->sysResultSize = 4;
	}
	return true;
}

sint32 _SYSGetMiiStudioArgs(sysMiiStudioArguments2_t* miiStudioArgs)
{
	if (s_miiStudioRequest.pending)
	{
		// only the fields below are written: the size of the title's struct is not known, so nothing past them is touched
		MPTR argsAddr = MEMPTR<void>(miiStudioArgs).GetMPTR();
		std::string before;
		for (sint32 i = 0; i < 0x30 && memory_isAddressRangeAccessible(argsAddr + i, 1); i++)
			before += fmt::format("{:02x}{}", ((uint8*)miiStudioArgs)[i], (i % 4) == 3 ? " " : "");
		cemuLog_log(LogType::Force, "_SYSGetMiiStudioArgs(0x{:08x}) (LR 0x{:08x}) buffer before: {}", argsAddr, PPCInterpreter_getCurrentInstance()->spr.LR, before);
		miiStudioArgs->mode = s_miiStudioRequest.mode;
		miiStudioArgs->slot_id = s_miiStudioRequest.slotId;
		if (s_miiStudioRequest.hasMii)
		{
			// in the title's own system heap, which lives as long as the title
			uint8* miiBuffer = (uint8*)coreinit::OSAllocFromSystem(0x60, 0x40);
			if (miiBuffer)
			{
				memcpy(miiBuffer, s_miiStudioRequest.mii.data(), 0x60);
				miiStudioArgs->mii = miiBuffer;
				miiStudioArgs->miiSize = 0x60;
			}
		}
		cemuLog_log(LogType::Force, "_SYSGetMiiStudioArgs: mode {}, slot {}, mii {}", s_miiStudioRequest.mode, s_miiStudioRequest.slotId, s_miiStudioRequest.hasMii ? "passed" : "none");
		return 0;
	}
	_unpackSysWorkaround();
	_deserializeArgs(miiStudioArgs, sizeof(sysMiiStudioArguments2_t), cbDeserializeArg_MiiMaker);
	cemuLog_log(LogType::Force, "_SYSGetMiiStudioArgs: no launch request, mode {}", (uint32)miiStudioArgs->mode);
	return 0;
}

void sysappExport__SYSGetMiiStudioArgs(PPCInterpreter_t* hCPU)
{
	ppcDefineParamStructPtr(miiStudioArgs, sysMiiStudioArguments2_t, 0);
	sint32 r = _SYSGetMiiStudioArgs(miiStudioArgs);
	osLib_returnFromFunction(hCPU, r);
}

// System Settings launch request (_SYSLaunchSettings / _SYSLaunchSettingsDirect), kept host-side across the title
// switch and returned by _SYSGetSettingsArgs in System Settings
static struct
{
	bool pending = false;
	uint32 jumpTo = 0;
	uint32 firstBootKind = 0;
	uint64 titleId = 0;
	bool delivered = false;
	std::chrono::steady_clock::time_point firstDelivery;
}s_settingsRequest;

static void _ClearSettingsRequest(const char* reason)
{
	if (s_settingsRequest.pending)
		cemuLog_log(LogType::Force, "System Settings request (jump_to 0x{:x}) cleared: {}", s_settingsRequest.jumpTo, reason);
	s_settingsRequest = {};
	SetupSandbox::SetFormatDryRun(false);
}

static uint32 _ReadArgU32(deserializedArg_t* arg)
{
	if (!arg->data || arg->size < 4)
		return arg->size >= 1 && arg->data ? arg->data[0] : 0;
	return *(uint32be*)arg->data;
}

void cbDeserializeArg_SysSettings(deserializedArg_t* deserializedArg, void* customParam)
{
	sysSettingsArguments_t* settingsArgs = (sysSettingsArguments_t*)customParam;
	if (boost::iequals(deserializedArg->argument, "jump_to"))
		settingsArgs->jumpTo = _ReadArgU32(deserializedArg);
	else if (boost::iequals(deserializedArg->argument, "first_boot_kind"))
		settingsArgs->firstBootMode = _ReadArgU32(deserializedArg);
	else if (boost::iequals(deserializedArg->argument, "needs_return"))
		settingsArgs->needsReturn = 1;
	else
		cemuLog_log(LogType::Force, "_SYSGetSettingsArgs: unknown argument \"{}\" ({} bytes)", deserializedArg->argument, deserializedArg->size);
}

sint32 _SYSGetSettingsArgs(sysSettingsArguments_t* settingsArgs)
{
	auto now = std::chrono::steady_clock::now();
	if (s_settingsRequest.pending && s_settingsRequest.delivered && now - s_settingsRequest.firstDelivery > std::chrono::seconds(60))
		_ClearSettingsRequest("delivered over a minute ago");
	if (s_settingsRequest.pending && CafeSystem::GetForegroundTitleId() == s_settingsRequest.titleId)
	{
		memset(settingsArgs, 0, sizeof(sysSettingsArguments_t));
		settingsArgs->jumpTo = s_settingsRequest.jumpTo;
		settingsArgs->firstBootMode = s_settingsRequest.firstBootKind;
		if (!s_settingsRequest.delivered)
		{
			s_settingsRequest.delivered = true;
			s_settingsRequest.firstDelivery = now;
		}
		cemuLog_log(LogType::Force, "_SYSGetSettingsArgs: jump_to 0x{:x}, first_boot_kind {} (launch request) (LR 0x{:08x})", s_settingsRequest.jumpTo, s_settingsRequest.firstBootKind, PPCInterpreter_getCurrentInstance()->spr.LR);
		return 0;
	}
	_unpackSysWorkaround();
	sint32 r = _deserializeArgs(settingsArgs, sizeof(sysSettingsArguments_t), cbDeserializeArg_SysSettings);
	cemuLog_log(LogType::Force, "_SYSGetSettingsArgs: jump_to 0x{:x}, first_boot_kind {}, needs_return {}", (uint32)settingsArgs->jumpTo, (uint32)settingsArgs->firstBootMode, (uint32)settingsArgs->needsReturn);
	return r;
}

void sysappExport__SYSGetSettingsArgs(PPCInterpreter_t* hCPU)
{
	ppcDefineParamStructPtr(settingsArgs, sysSettingsArguments_t, 0);
	sint32 r = _SYSGetSettingsArgs(settingsArgs);
	osLib_returnFromFunction(hCPU, r);
}

// logs size bytes at addr as hex + ASCII, 16 per line
static void _sysappLogMemory(std::string_view label, MPTR addr, uint32 size)
{
	if (addr == MPTR_NULL || !memory_isAddressRangeAccessible(addr, size))
	{
		cemuLog_log(LogType::Force, "{}: 0x{:08x} not readable", label, addr);
		return;
	}
	const uint8* p = memory_getPointerFromVirtualOffset(addr);
	for (uint32 off = 0; off < size; off += 16)
	{
		std::string hex, ascii;
		for (uint32 i = off; i < off + 16 && i < size; i++)
		{
			hex += fmt::format("{:02x}{}", p[i], (i & 3) == 3 ? " " : "");
			ascii.push_back(p[i] >= 0x20 && p[i] < 0x7F ? (char)p[i] : '.');
		}
		cemuLog_log(LogType::Force, "{} +{:02x} (0x{:08x}): {} |{}|", label, off, addr + off, hex, ascii);
	}
}

namespace sysapp
{
	uint32 _SYSSwitchToTitleForSettings(uint64 titleId);
}

// launch argument block of _SYSLaunchSettings(Direct), seen from the Wii U Menu at initial_launch 255:
// { standard args {anchor 0, size 0}, jump_to 0x66, first_boot_kind 0 }
struct sysSettingsLaunchArguments_t
{
	/* +0x00 */ sysStandardArguments_t standardArguments;
	/* +0x08 */ uint32be jumpTo;
	/* +0x0C */ uint32be firstBootKind;
};
static_assert(sizeof(sysSettingsLaunchArguments_t) == 0x10);

// System Settings (system application index 1, 00050010-10047x00). The Wii U Menu uses _SYSLaunchSettingsDirect
// when cafe.initial_launch asks for a setup step (255: jump_to 0x66, finish Delete All Content). Setup steps only run in
// the setup sandbox; on the real mlc01 the request is logged and refused
static uint32 __LaunchSettings(const char* funcName, PPCInterpreter_t* hCPU)
{
	MPTR argsAddr = hCPU->gpr[3];
	cemuLog_log(LogType::Force, "{}(r3 0x{:08x}, r4 0x{:08x}) LR 0x{:08x}, caller {:016x}", funcName, argsAddr, hCPU->gpr[4], hCPU->spr.LR, CafeSystem::GetForegroundTitleId());
	_sysappLogMemory(fmt::format("{} args", funcName), argsAddr, 0x20);
	uint32 jumpTo = 0, firstBootKind = 0;
	sysSettingsLaunchArguments_t* args = nullptr;
	if (argsAddr != MPTR_NULL && memory_isAddressRangeAccessible(argsAddr, sizeof(sysSettingsLaunchArguments_t)))
	{
		args = (sysSettingsLaunchArguments_t*)memory_getPointerFromVirtualOffset(argsAddr);
		jumpTo = args->jumpTo;
		firstBootKind = args->firstBootKind;
	}
	cemuLog_log(LogType::Force, "{}: jump_to 0x{:x}, first_boot_kind {}", funcName, jumpTo, firstBootKind);
	CafeBoot::SurveySetupTitles();
	const bool isSetupStep = jumpTo >= 0x64; // 0x64 initial configuration, 0x66 Delete All Content, 0x67+ other setup screens
	if (isSetupStep && !SetupSandbox::IsActive())
	{
		cemuLog_log(LogType::Force, "{}: setup step jump_to 0x{:x} is only run in the setup sandbox (File > Test first-time setup); not launched", funcName, jumpTo);
		return 0;
	}
	uint64 titleId = _SYSGetSystemApplicationTitleId(1);
	s_settingsRequest = {};
	s_settingsRequest.pending = true;
	s_settingsRequest.jumpTo = jumpTo;
	s_settingsRequest.firstBootKind = firstBootKind;
	s_settingsRequest.titleId = titleId;
	// the format (jump_to 0x66) runs for real on the sandbox (MCP_DeleteUserDataWithException, UCDeleteSysConfig); FSA
	// removes are no longer skipped
	_KeepCallerAnchor(funcName, args ? &args->standardArguments : nullptr);
	s_hasStandardResult = false;
	coreinit::__OSClearCopyData();
	PPCInterpreter_startHLETraceLogged(fmt::format("System Settings, jump_to 0x{:x}", jumpTo), 20000, 3000);
	uint32 r = sysapp::_SYSSwitchToTitleForSettings(titleId);
	if (r != 0)
		_ClearSettingsRequest("title switch failed");
	return r;
}

void sysappExport__SYSLaunchSettingsDirect(PPCInterpreter_t* hCPU)
{
	osLib_returnFromFunction(hCPU, __LaunchSettings("_SYSLaunchSettingsDirect", hCPU));
}

void sysappExport__SYSLaunchSettings(PPCInterpreter_t* hCPU)
{
	osLib_returnFromFunction(hCPU, __LaunchSettings("_SYSLaunchSettings", hCPU));
}

struct  
{
	uint64 t0;
	uint64 t1;
	uint64 t2;
}systemApplicationTitleId[] = {
	{ 0x5001010040000, 0x5001010040100, 0x5001010040200 }, // Wii U Menu 
	{ 0x5001010047000, 0x5001010047100, 0x5001010047200 }, // System Settings 
	{ 0x5001010048000, 0x5001010048100, 0x5001010048200 }, // Parental Controls
	{ 0x5001010049000, 0x5001010049100, 0x5001010049200 }, // User Settings 
	{ 0x500101004A000, 0x500101004A100, 0x500101004A200 }, // Mii Maker 
	{ 0x500101004B000, 0x500101004B100, 0x500101004B200 }, // Account Settings
	{ 0x500101004C000, 0x500101004C100, 0x500101004C200 }, // Daily Log 
	{ 0x500101004D000, 0x500101004D100, 0x500101004D200 }, // Notifications
	{ 0x500101004E000, 0x500101004E100, 0x500101004E200 }, // Health and Safety Information 
	{ 0x5001B10059000, 0x5001B10059100, 0x5001B10059200 }, // Wii U Electronic Manual 
	{ 0x500101005A000, 0x500101005A100, 0x500101005A200 }, // Wii U Chat 
	{ 0x5001010062000, 0x5001010062100, 0x5001010062200 }  // Software/Data Transfer 
};

uint64 _SYSGetSystemApplicationTitleIdByProdArea(uint32 systemApplicationId, uint32 platformRegion)
{
	if (systemApplicationId >= (sizeof(systemApplicationTitleId) / sizeof(systemApplicationTitleId[0])) )
		assert_dbg();

	if (platformRegion == 1)
	{
		return systemApplicationTitleId[systemApplicationId].t0;
	}
	else if (platformRegion == 4 || platformRegion == 8)
	{
		return systemApplicationTitleId[systemApplicationId].t2;
	}
	return systemApplicationTitleId[systemApplicationId].t1;
}

uint64 _SYSGetSystemApplicationTitleId(sint32 index)
{
	uint32 region = (uint32)CafeSystem::GetPlatformRegion();
	return _SYSGetSystemApplicationTitleIdByProdArea(index, region);
}

void sysappExport__SYSGetSystemApplicationTitleId(PPCInterpreter_t* hCPU)
{
	ppcDefineParamU32(systemApplicationId, 0);
	cemuLog_logDebug(LogType::Force, "_SYSGetSystemApplicationTitleId(0x{:x})", hCPU->gpr[3]);

	uint64 titleId = _SYSGetSystemApplicationTitleId(systemApplicationId);
	osLib_returnFromFunction64(hCPU, titleId);
}

namespace sysapp
{
	uint32 SYSReturnToCaller(void* result);
	uint32 _SYSSwitchToTitleForMiiStudio(uint64 titleId);
	uint32 _SYSSwitchToTitleForAccount(uint64 titleId);
}

// launches Mii Maker. The Wii U Menu's "Edit Mii" in the user settings uses _SYSLaunchMiiStudioDirect with the
// account slot of the user whose Mii is edited
static uint32 __LaunchMiiMaker(const char* funcName, sysMiiStudioArguments_t* args, uint32 platformRegion)
{
	MPTR argsAddr = MEMPTR<void>(args).GetMPTR();
	std::string dump;
	if (args && memory_isAddressRangeAccessible(argsAddr, 0x20))
	{
		for (sint32 i = 0; i < 0x20; i++)
			dump += fmt::format("{:02x}{}", ((uint8*)args)[i], (i % 4) == 3 ? " " : "");
	}
	cemuLog_log(LogType::Force, "{}(0x{:08x}) (LR 0x{:08x}) args: {}", funcName, argsAddr, PPCInterpreter_getCurrentInstance()->spr.LR, dump);

	s_miiStudioRequest = {};
	s_miiStudioRequest.pending = true;
	if (args && memory_isAddressRangeAccessible(argsAddr, sizeof(sysMiiStudioArguments_t)))
	{
		s_miiStudioRequest.mode = args->mode;
		s_miiStudioRequest.slotId = args->slot_id;
		MPTR miiAddr = args->mii.GetMPTR();
		if (miiAddr != 0 && memory_isAddressRangeAccessible(miiAddr, 0x60))
		{
			memcpy(s_miiStudioRequest.mii.data(), args->mii.GetPtr(), 0x60);
			s_miiStudioRequest.hasMii = true;
		}
	}
	// keep the caller's anchor, it gets it back when Mii Maker returns
	_KeepCallerAnchor(funcName, args ? &args->standardArguments : nullptr);
	// "Edit Mii" from the Wii U Menu (_SYSLaunchMiiStudioDirect) passes only the account slot. Hand Mii Maker that
	// account's Mii as well. Not for _SYSLaunchMiiStudio: "add a user" expects a new Mii, not the one of an existing account
	if (strcmp(funcName, "_SYSLaunchMiiStudioDirect") == 0 && !s_miiStudioRequest.hasMii && s_miiStudioRequest.slotId >= 1 && s_miiStudioRequest.slotId <= 12)
	{
		FFLData_t accountMii;
		static_assert(sizeof(FFLData_t) == 0x60);
		if (iosu::act::getMii((uint8)s_miiStudioRequest.slotId, &accountMii))
		{
			memcpy(s_miiStudioRequest.mii.data(), &accountMii, 0x60);
			s_miiStudioRequest.hasMii = true;
			cemuLog_log(LogType::Force, "{}: passing the Mii of account slot {}", funcName, s_miiStudioRequest.slotId);
		}
	}
	cemuLog_log(LogType::Force, "{}: mode {}, slot {}, mii {}", funcName, s_miiStudioRequest.mode, s_miiStudioRequest.slotId, s_miiStudioRequest.hasMii ? "passed" : "none");
	s_hasStandardResult = false;
	coreinit::__OSClearCopyData();
	return sysapp::_SYSSwitchToTitleForMiiStudio(_SYSGetSystemApplicationTitleIdByProdArea(4, platformRegion));
}

void sysappExport__SYSLaunchMiiStudio(PPCInterpreter_t* hCPU)
{
	ppcDefineParamStructPtr(args, sysMiiStudioArguments_t, 0);
	uint32 r = __LaunchMiiMaker("_SYSLaunchMiiStudio", args, (uint32)CafeSystem::GetPlatformRegion());
	osLib_returnFromFunction(hCPU, r);
}

void sysappExport__SYSLaunchMiiStudioDirect(PPCInterpreter_t* hCPU)
{
	ppcDefineParamStructPtr(args, sysMiiStudioArguments_t, 0);
	uint32 r = __LaunchMiiMaker("_SYSLaunchMiiStudioDirect", args, (uint32)CafeSystem::GetPlatformRegion());
	osLib_returnFromFunction(hCPU, r);
}

// User Settings (system application index 3, title 00050010-10049x00): the Wii U Menu opens it with
// _SYSLaunchAccountDirect for a user (e.g. to delete that user). The argument layout is guessed from _SYSGetAccountArgs
// (slot_id, mode) and the other launch structs (standard args first); the raw words are logged
struct sysAccountLaunchArguments_t
{
	/* +0x00 */ sysStandardArguments_t standardArguments;
	/* +0x08 */ uint32be slotId;
	/* +0x0C */ uint32be mode;
};
static_assert(sizeof(sysAccountLaunchArguments_t) == 0x10);

static struct
{
	bool pending = false;
	uint32 slotId = 0;
	uint32 mode = 0;
}s_accountRequest;

void sysappExport__SYSLaunchAccountDirect(PPCInterpreter_t* hCPU)
{
	MPTR argsAddr = hCPU->gpr[3];
	std::string dump;
	if (argsAddr != 0 && memory_isAddressRangeAccessible(argsAddr, 0x20))
	{
		for (sint32 i = 0; i < 0x20; i++)
			dump += fmt::format("{:02x}{}", memory_readU8(argsAddr + i), (i % 4) == 3 ? " " : "");
	}
	cemuLog_log(LogType::Force, "_SYSLaunchAccountDirect(r3=0x{:08x}, r4=0x{:08x}, r5=0x{:08x}) (LR 0x{:08x}) args: {}", hCPU->gpr[3], hCPU->gpr[4], hCPU->gpr[5], hCPU->spr.LR, dump);
	s_accountRequest = {};
	s_accountRequest.pending = true;
	sysAccountLaunchArguments_t* args = nullptr;
	if (argsAddr != 0 && memory_isAddressRangeAccessible(argsAddr, sizeof(sysAccountLaunchArguments_t)))
	{
		args = (sysAccountLaunchArguments_t*)memory_getPointerFromVirtualOffset(argsAddr);
		s_accountRequest.slotId = args->slotId;
		s_accountRequest.mode = args->mode;
	}
	if (s_accountRequest.slotId < 1 || s_accountRequest.slotId > 12)
	{
		cemuLog_log(LogType::Force, "_SYSLaunchAccountDirect: slot {} is not valid, using the current account's slot", s_accountRequest.slotId);
		s_accountRequest.slotId = iosu::act::getCurrentAccountSlot();
	}
	_KeepCallerAnchor("_SYSLaunchAccountDirect", args ? &args->standardArguments : nullptr);
	cemuLog_log(LogType::Force, "_SYSLaunchAccountDirect: slot {}, mode {}", s_accountRequest.slotId, s_accountRequest.mode);
	s_hasStandardResult = false;
	coreinit::__OSClearCopyData();
	uint32 r = sysapp::_SYSSwitchToTitleForAccount(_SYSGetSystemApplicationTitleId(3));
	if (r != 0)
		s_accountRequest.pending = false;
	osLib_returnFromFunction(hCPU, r);
}

// called by system applications launched with a request (e.g. Mii Maker from "Edit Mii") when they are done
void sysappExport__SYSReturnToCallerWithStandardResult(PPCInterpreter_t* hCPU)
{
	MPTR resultAddr = hCPU->gpr[3];
	uint32 result = 0;
	if (resultAddr != 0 && memory_isAddressRangeAccessible(resultAddr, 4))
		result = *(uint32be*)memory_getPointerFromVirtualOffset(resultAddr);
	cemuLog_log(LogType::Force, "_SYSReturnToCallerWithStandardResult(0x{:08x}) result: 0x{:08x} (LR 0x{:08x})", resultAddr, result, hCPU->spr.LR);
	s_standardResult = result;
	s_hasStandardResult = true;
	s_miiStudioRequest.pending = false;
	if (resultAddr != 0 && memory_isAddressRangeAccessible(resultAddr, 0x20))
	{
		std::string dump;
		for (uint32 i = 0; i < 0x20; i++)
			dump += fmt::format("{:02x}{}", ((uint8*)memory_getPointerFromVirtualOffset(resultAddr))[i], (i % 4) == 3 ? " " : "");
		cemuLog_log(LogType::Force, "_SYSReturnToCallerWithStandardResult: result data {}", dump);
	}
	if (s_callerAnchor.callerTitleId != 0)
		s_callerAnchor.returned = true;
	uint32 r = sysapp::SYSReturnToCaller(nullptr);
	osLib_returnFromFunction(hCPU, r);
}

void sysappExport__SYSGetEShopArgs(PPCInterpreter_t* hCPU)
{
	ppcDefineParamStructPtr(args, eshopArguments_t, 0);
	cemuLog_logDebug(LogType::Force, "_SYSGetEShopArgs() - placeholder");
	memset(args, 0, sizeof(eshopArguments_t));

	osLib_returnFromFunction(hCPU, 0);
}

// maps a title id to its PFID/UPID (SysAppPFID). Returns -1 if unknown
sint32 _SYSGetUPIDFromTitleId(uint64 titleId)
{
	uint32 titleIdHigh = (titleId >> 32);
	uint32 titleIdLow = (uint32)(titleId & 0xFFFFFFFF);
	if ((titleIdHigh & 0xFFFF0000) != 0x50000)
		return -1;
	if ((titleIdLow & 0xF0000000) != 0x10000000)
		return -1;
	uint32 titleId_type = (titleIdHigh & 0xFF);
	if (titleId_type == 0x30)
	{
		// applet
		static const uint8 appletTable[10] = { 5,6,8,3,0xA,0xB,9,4,0xC,7 };
		uint32 ukn = ((titleIdLow >> 12) & 0xFFFF);
		if (ukn >= 0x10 && ukn <= 0x19)
			return appletTable[ukn - 0x10];
		if (ukn >= 0x20 && ukn <= 0x29)
			return appletTable[ukn - 0x20];
		return -1;
	}
	else if (titleId_type == 0x10)
	{
		// system application
		if (((titleIdLow >> 12) & 0xFFFF) == 0x40)
			return 2; // Wii U menu
		return 0xF;
	}
	else if (titleId_type == 0x00 || titleId_type == 0x02)
		return 0xF;
	return -1;
}

void sysappExport_SYSGetUPIDFromTitleID(PPCInterpreter_t* hCPU)
{
	ppcDefineParamU64(titleId, 0);
	osLib_returnFromFunction(hCPU, (uint32)_SYSGetUPIDFromTitleId(titleId));
}

void sysappExport_SYSGetVodArgs(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "SYSGetVodArgs() - todo");
	osLib_returnFromFunction(hCPU, 1);
}

struct SysLauncherArgs18
{
	uint64be caller_id; // titleId
	uint64be launch_title; // titleId
	uint32be mode;
	uint32be slot_id;
};

static_assert(sizeof(SysLauncherArgs18) == 0x18);

struct SysLauncherArgs28
{
	uint32 ukn00;
	uint32 ukn04;
	uint32 ukn08;
	uint32 ukn0C;
	// standard args above
	uint64be caller_id; // titleId
	uint64be launch_title; // titleId
	uint32be mode;
	uint32be slot_id;
};

static_assert(sizeof(SysLauncherArgs28) == 0x28);

// Notifications (system application index 7) reads its launch arguments with this.
// The full struct layout is unknown. Like the other _SYSGet*Args structs it starts with the standard
// deserialize arguments (anchor/result buffers), so only that header is cleared
uint32 _SYSGetNotificationsArgs(sysDeserializeStandardArguments_t* argsOut)
{
	cemuLog_log(LogType::Force, "_SYSGetNotificationsArgs(0x{:08x}) -> 0 (LR 0x{:08x})", MEMPTR<void>(argsOut).GetMPTR(), PPCInterpreter_getCurrentInstance()->spr.LR);
	if (argsOut)
		memset(argsOut, 0, sizeof(sysDeserializeStandardArguments_t));
	return 0;
}

uint32 _SYSGetLauncherArgs(void* argsOut)
{
	uint32 sdkVersion = coreinit::__OSGetProcessSDKVersion();
	if(sdkVersion < 21103)
	{
		// old format
		SysLauncherArgs18* launcherArgs18 = (SysLauncherArgs18*)argsOut;
		memset(launcherArgs18, 0, sizeof(SysLauncherArgs18));
	}
	else
	{
		// new format
		SysLauncherArgs28* launcherArgs28 = (SysLauncherArgs28*)argsOut;
		memset(launcherArgs28, 0, sizeof(SysLauncherArgs28));
		// the Wii U Menu reads the anchor and result a title returned to it from here
		_FillReturnedStandardArgs((sysDeserializeStandardArguments_t*)launcherArgs28, "_SYSGetLauncherArgs");
		// and the account to load: when it restarts after another title, the user that was active stays active
		uint64 callerTitleId = coreinit::__OSGetCallerTitleId();
		if (callerTitleId != 0 && callerTitleId != CafeSystem::GetForegroundTitleId())
		{
			launcherArgs28->caller_id = callerTitleId;
			launcherArgs28->slot_id = iosu::act::getCurrentAccountSlot();
		}
		cemuLog_log(LogType::Force, "_SYSGetLauncherArgs: caller {:016x}, slot {} (LR 0x{:08x})", (uint64)launcherArgs28->caller_id, (uint32)launcherArgs28->slot_id, PPCInterpreter_getCurrentInstance()->spr.LR);
	}
	return 0;
}

struct SysAccountArgs18
{
	uint32be ukn00;
	uint32be ukn04;
	uint32be ukn08;
	uint32be ukn0C;
	// shares part above with Standard arg
	uint32be slotId; // "slot_id"
	uint32be mode; // "mode"
};

uint32 _SYSGetAccountArgs(SysAccountArgs18* argsOut)
{
	memset(argsOut, 0, sizeof(SysAccountArgs18));
	if (s_accountRequest.pending)
	{
		argsOut->slotId = s_accountRequest.slotId;
		argsOut->mode = s_accountRequest.mode;
	}
	cemuLog_log(LogType::Force, "_SYSGetAccountArgs(0x{:08x}) -> slot {}, mode {}{} (LR 0x{:08x})", MEMPTR<void>(argsOut).GetMPTR(),
		(uint32)argsOut->slotId, (uint32)argsOut->mode, s_accountRequest.pending ? "" : " (no launch request)", PPCInterpreter_getCurrentInstance()->spr.LR);
	return 0;
}

void sysappExport_SYSGetStandardResult(PPCInterpreter_t* hCPU)
{
	// r3 = uint32be* output, r4/r5 = the result data and size from SYSGetStandardArgs
	uint32 result = s_hasStandardResult ? s_standardResult : 0;
	if (hCPU->gpr[4] != 0 && hCPU->gpr[5] >= 4 && memory_isAddressRangeAccessible(hCPU->gpr[4], 4))
		result = *(uint32be*)memory_getPointerFromVirtualOffset(hCPU->gpr[4]);
	static uint32 s_logCount = 0;
	if (s_logCount++ < 16)
		cemuLog_log(LogType::Force, "SYSGetStandardResult(0x{:08x}, 0x{:08x}, 0x{:08x}) -> 0x{:08x}{} (LR 0x{:08x})", hCPU->gpr[3], hCPU->gpr[4], hCPU->gpr[5], result, s_hasStandardResult ? "" : " (none stored)", hCPU->spr.LR);
	if (hCPU->gpr[3] != 0)
		*(uint32be*)memory_getPointerFromVirtualOffset(hCPU->gpr[3]) = result;

	osLib_returnFromFunction(hCPU, 0);
}

namespace sysapp
{
	void SYSClearSysArgs()
	{
		cemuLog_logDebug(LogType::Force, "SYSClearSysArgs()");
		coreinit::__OSClearCopyData();
	}

	uint32 _SYSLaunchTitleByPathFromLauncher(const char* path, uint32 pathLength)
	{
		coreinit::__OSClearCopyData();
		_SYSAppendCallerInfo();
		return coreinit::OSLaunchTitleByPathl(path, pathLength, 0);
	}

	// returns the Wii U Menu title for the platform region, or an installed menu of another region as fallback
	static uint64 _SYSFindWiiUMenuTitleId()
	{
		uint64 preferredTitleId = _SYSGetSystemApplicationTitleId(0);
		uint16 version;
		if (CafeTitleList::HasTitle(preferredTitleId, version))
			return preferredTitleId;
		for (uint64 titleId : { systemApplicationTitleId[0].t1, systemApplicationTitleId[0].t2, systemApplicationTitleId[0].t0 })
		{
			if (CafeTitleList::HasTitle(titleId, version))
			{
				cemuLog_log(LogType::Force, "SYSLaunchMenu: Wii U Menu {:016x} for platform region is not installed, using {:016x}", preferredTitleId, titleId);
				return titleId;
			}
		}
		return 0;
	}

	bool HasPendingMiiStudioRequest()
	{
		return s_miiStudioRequest.pending;
	}

	uint64 GetWiiUMenuTitleId()
	{
		return _SYSFindWiiUMenuTitleId();
	}

	void SYSLaunchMenu()
	{
		uint64 menuTitleId = _SYSFindWiiUMenuTitleId();
		if (menuTitleId == 0)
		{
			cemuLog_log(LogType::Force, "SYSLaunchMenu: No Wii U Menu title found (expected {:016x}). Title switch aborted", _SYSGetSystemApplicationTitleId(0));
			return;
		}
		cemuLog_log(LogType::Force, "SYSLaunchMenu: Switching from {:016x} to Wii U Menu {:016x}", CafeSystem::GetForegroundTitleId(), menuTitleId);
		s_miiStudioRequest.pending = false;
		s_accountRequest.pending = false;
		_ClearSettingsRequest("SYSLaunchMenu");
		coreinit::__OSClearCopyData();
		_SYSAppendCallerInfo();
		coreinit::__LaunchByTitleId(menuTitleId, 0, nullptr);
	}

	// finds an installed, launchable applet for the given PFID. If several match, prefer the title the menu just checked
	// via ACPCheckTitleLaunchByTitleListType. Falls back to that checked title if no applet matches the PFID
	static uint64 _SYSResolvePFIDToTitleId(sint32 pfid)
	{
		uint64 checkedTitleId = nn::acp::ACPGetLastLaunchCheckedTitleId();
		if (pfid == 2) // Wii U Menu
			return _SYSFindWiiUMenuTitleId();
		if (checkedTitleId != 0 && _SYSGetUPIDFromTitleId(checkedTitleId) == pfid && nn::acp::ACPIsTitleLaunchable(checkedTitleId))
			return checkedTitleId;
		// applet titles end in 0x0A (e.g. 00050030-1001010A); other titles in the same range (e.g. ...09) map to the
		// same PFID but are not the applet, so prefer ...0A
		TitleId fallbackTitleId = 0;
		for (TitleId titleId : CafeTitleList::GetAllTitleIds())
		{
			if (TitleIdParser(titleId).GetType() != TitleIdParser::TITLE_TYPE::SYSTEM_OVERLAY_TITLE)
				continue;
			if (_SYSGetUPIDFromTitleId(titleId) != pfid || !nn::acp::ACPIsTitleLaunchable(titleId))
				continue;
			if ((titleId & 0xFF) == 0x0A)
				return titleId;
			if (fallbackTitleId == 0)
				fallbackTitleId = titleId;
		}
		if (fallbackTitleId != 0)
			return fallbackTitleId;
		if (checkedTitleId != 0 && nn::acp::ACPIsTitleLaunchable(checkedTitleId))
		{
			cemuLog_log(LogType::Force, "No installed applet matches PFID {}, using last launch-checked title {:016x} (PFID {})", pfid, checkedTitleId, _SYSGetUPIDFromTitleId(checkedTitleId));
			return checkedTitleId;
		}
		return 0;
	}

	static uint32 _SYSSwitchToTitle(const char* funcName, uint64 titleId)
	{
		if (titleId == 0 || !nn::acp::ACPIsTitleLaunchable(titleId))
		{
			cemuLog_log(LogType::Force, "{}: Title {:016x} is not installed or not launchable. Switch aborted", funcName, titleId);
			return 0xFFFFFFFF;
		}
		cemuLog_log(LogType::Force, "{}: Switching from {:016x} to {:016x}", funcName, CafeSystem::GetForegroundTitleId(), titleId);
		if (strcmp(funcName, "_SYSLaunchSettings") != 0)
			_ClearSettingsRequest(funcName);
		_SYSAppendCallerInfo();
		coreinit::__LaunchByTitleId(titleId, 0, nullptr); // records the current title as the caller (main app) of applets
		return 0;
	}

	uint32 _SYSSwitchToTitleForMiiStudio(uint64 titleId)
	{
		return _SYSSwitchToTitle("_SYSLaunchMiiStudio", titleId);
	}

	uint32 _SYSSwitchToTitleForAccount(uint64 titleId)
	{
		return _SYSSwitchToTitle("_SYSLaunchAccountDirect", titleId);
	}

	uint32 _SYSSwitchToTitleForSettings(uint64 titleId)
	{
		return _SYSSwitchToTitle("_SYSLaunchSettings", titleId);
	}

	uint32 _SYSSwitchTo(sint32 pfid)
	{
		cemuLog_log(LogType::Force, "_SYSSwitchTo(pfid {}) (LR 0x{:08x})", pfid, PPCInterpreter_getCurrentInstance()->spr.LR);
		return _SYSSwitchToTitle("_SYSSwitchTo", _SYSResolvePFIDToTitleId(pfid));
	}

	uint32 SYSSwitchTo(sint32 pfid)
	{
		cemuLog_log(LogType::Force, "SYSSwitchTo(pfid {}) (LR 0x{:08x})", pfid, PPCInterpreter_getCurrentInstance()->spr.LR);
		coreinit::__OSClearCopyData();
		return _SYSSwitchToTitle("SYSSwitchTo", _SYSResolvePFIDToTitleId(pfid));
	}

	uint32 _SYSDirectlySwitchTo(sint32 pfid)
	{
		cemuLog_log(LogType::Force, "_SYSDirectlySwitchTo(pfid {}) (LR 0x{:08x})", pfid, PPCInterpreter_getCurrentInstance()->spr.LR);
		return _SYSSwitchToTitle("_SYSDirectlySwitchTo", _SYSResolvePFIDToTitleId(pfid));
	}

	// eShop is the applet with PFID 10. The menu calls this instead of SYSSwitchTo(10). args (SysEShopArgs) may be null
	static constexpr sint32 SYS_PFID_ESHOP = 10;

	// used by other libraries that start an applet themselves (e.g. nn_olv StartPortalApp for Miiverse)
	uint64 ResolvePFIDToTitleId(sint32 pfid)
	{
		return _SYSResolvePFIDToTitleId(pfid);
	}

	uint32 SwitchToPFID(sint32 pfid, const char* funcName)
	{
		coreinit::__OSClearCopyData();
		return _SYSSwitchToTitle(funcName, _SYSResolvePFIDToTitleId(pfid));
	}

	uint32 SYSSwitchToEShop(void* args)
	{
		cemuLog_log(LogType::Force, "SYSSwitchToEShop(args 0x{:08x}) (LR 0x{:08x})", MEMPTR<void>(args).GetMPTR(), PPCInterpreter_getCurrentInstance()->spr.LR);
		coreinit::__OSClearCopyData();
		return _SYSSwitchToTitle("SYSSwitchToEShop", _SYSResolvePFIDToTitleId(SYS_PFID_ESHOP));
	}

	uint32 _SYSSwitchToEShop(void* args)
	{
		cemuLog_log(LogType::Force, "_SYSSwitchToEShop(args 0x{:08x}) (LR 0x{:08x})", MEMPTR<void>(args).GetMPTR(), PPCInterpreter_getCurrentInstance()->spr.LR);
		return _SYSSwitchToTitle("_SYSSwitchToEShop", _SYSResolvePFIDToTitleId(SYS_PFID_ESHOP));
	}

	uint32 SYSLaunchTitle(uint64 titleId)
	{
		cemuLog_log(LogType::Force, "SYSLaunchTitle({:016x}) (LR 0x{:08x})", titleId, PPCInterpreter_getCurrentInstance()->spr.LR);
		coreinit::__OSClearCopyData();
		return _SYSSwitchToTitle("SYSLaunchTitle", titleId);
	}

	uint32 _SYSLaunchTitleWithStdArgsInNoSplash(uint64 titleId, sysStandardArguments_t* stdArgs)
	{
		cemuLog_log(LogType::Force, "_SYSLaunchTitleWithStdArgsInNoSplash({:016x}) (LR 0x{:08x})", titleId, PPCInterpreter_getCurrentInstance()->spr.LR);
		coreinit::__OSClearCopyData();
		if (stdArgs)
			_SYSSerializeStandardArgsIn(stdArgs);
		return _SYSSwitchToTitle("_SYSLaunchTitleWithStdArgsInNoSplash", titleId);
	}

	// called by applets when closing. The applet then finalizes its libraries and calls _Exit(),
	// at which point the queued switch back to the caller happens (see coreinit::__ExitProcessOrSwitch)
	uint32 _SYSSwitchToMainApp()
	{
		uint64 mainAppTitleId = coreinit::__OSGetMainAppTitleId();
		if (mainAppTitleId == 0)
		{
			mainAppTitleId = _SYSFindWiiUMenuTitleId();
			cemuLog_log(LogType::Force, "_SYSSwitchToMainApp: Caller unknown, falling back to Wii U Menu {:016x}", mainAppTitleId);
		}
		if (mainAppTitleId == 0)
		{
			cemuLog_log(LogType::Force, "_SYSSwitchToMainApp: No main app or Wii U Menu found. Process exit will end emulation");
			return 0;
		}
		cemuLog_log(LogType::Force, "_SYSSwitchToMainApp: Queued switch from {:016x} back to {:016x}", CafeSystem::GetForegroundTitleId(), mainAppTitleId);
		coreinit::__OSClearCopyData();
		_SYSAppendCallerInfo();
		coreinit::__OSQueueTitleSwitch(mainAppTitleId);
		// apps like Download Management call _Exit() themselves right after this. Others (e.g. the Internet Browser)
		// wait for the system to send ReleaseForeground + Exit through ProcUI and then return from main
		coreinit::__OSRequestProcessExit();
		return 0;
	}

	// fills the standard (anchor/result) arguments of the current title. Only the anchor and result of a title that
	// returned to this one (see s_callerAnchor) are passed, other arguments are not passed between titles yet
	uint32 SYSGetStandardArgs(sysDeserializeStandardArguments_t* argsOut)
	{
		if (!argsOut)
			return 0;
		memset(argsOut, 0, sizeof(sysDeserializeStandardArguments_t));
		_FillReturnedStandardArgs(argsOut, "SYSGetStandardArgs");
		return 0;
	}

	// called by the HOME Menu when an applet in its bottom row is tapped. Arguments not documented: the first one is assumed to be the PFID
	uint32 _SYSSwitchToOverlayFromHBM(uint32 arg0, uint32 arg1, uint32 arg2)
	{
		cemuLog_log(LogType::Force, "_SYSSwitchToOverlayFromHBM(0x{:08x}, 0x{:08x}, 0x{:08x}) (LR 0x{:08x})", arg0, arg1, arg2, PPCInterpreter_getCurrentInstance()->spr.LR);
		if (arg0 == 0xFFFFFFFF)
		{
			// HOME Menu closed (Close / B / HOME): no applet, go back to the main app
			cemuLog_log(LogType::Force, "_SYSSwitchToOverlayFromHBM: closing the HOME Menu, returning to the main app");
			coreinit::__OSClearCopyData();
			return _SYSSwitchToMainApp();
		}
		if (arg0 == 0 || arg0 >= 32)
		{
			cemuLog_log(LogType::Force, "_SYSSwitchToOverlayFromHBM: first argument is not a PFID, ignored");
			return 0;
		}
		uint64 titleId = _SYSResolvePFIDToTitleId((sint32)arg0);
		if (titleId == 0)
		{
			cemuLog_log(LogType::Force, "_SYSSwitchToOverlayFromHBM: no title installed for PFID {}", arg0);
			return 0;
		}
		coreinit::__OSClearCopyData();
		return _SYSSwitchToTitle("_SYSSwitchToOverlayFromHBM", titleId);
	}

	// called by the HOME Menu for "Close Software": the running software is ended (without returning to it) and the
	// Wii U Menu starts. A suspended title is discarded by the launcher (coreinit::OSLauncherThread), since the
	// Wii U Menu replaces it as the main app. If the suspended title is the Wii U Menu itself it is resumed
	uint32 _SYSLaunchMenuFromHBM(uint32 arg0, uint32 arg1, uint32 arg2)
	{
		cemuLog_log(LogType::Force, "_SYSLaunchMenuFromHBM(0x{:08x}, 0x{:08x}, 0x{:08x}) (LR 0x{:08x})", arg0, arg1, arg2, PPCInterpreter_getCurrentInstance()->spr.LR);
		uint64 menuTitleId = _SYSFindWiiUMenuTitleId();
		if (menuTitleId == 0)
		{
			cemuLog_log(LogType::Force, "_SYSLaunchMenuFromHBM: No Wii U Menu title found (expected {:016x}). Close Software aborted", _SYSGetSystemApplicationTitleId(0));
			return 0xFFFFFFFF;
		}
		if (CafeProcess::HasSuspendedTitle())
		{
			if (CafeProcess::GetSuspendedTitleId() == menuTitleId)
				cemuLog_log(LogType::Force, "_SYSLaunchMenuFromHBM: the suspended title is the Wii U Menu, resuming it");
			else
				cemuLog_log(LogType::Force, "_SYSLaunchMenuFromHBM: closing suspended software {:016x}", CafeProcess::GetSuspendedTitleId());
		}
		coreinit::__OSClearCopyData();
		return _SYSSwitchToTitle("_SYSLaunchMenuFromHBM", menuTitleId);
	}

	// Switches to the HOME Menu overlay. Cemu has no HOME Menu overlay: applets (e.g. Friend List after an error)
	// use this to give control back, so return to the main app like _SYSSwitchToMainApp does
	uint32 _SYSSwitchToHBMWithMode(uint32 mode)
	{
		uint64 currentTitleId = CafeSystem::GetForegroundTitleId();
		cemuLog_log(LogType::Force, "_SYSSwitchToHBMWithMode({}) from {:016x} (LR 0x{:08x})", mode, currentTitleId, PPCInterpreter_getCurrentInstance()->spr.LR);
		if (TitleIdParser(currentTitleId).GetType() != TitleIdParser::TITLE_TYPE::SYSTEM_OVERLAY_TITLE)
		{
			cemuLog_log(LogType::Force, "_SYSSwitchToHBMWithMode: HOME Menu overlay not supported, ignored");
			return 0;
		}
		return _SYSSwitchToMainApp();
	}

	// launches the Notifications system application (system application index 7). Arguments are unknown and ignored
	void export__SYSLaunchNotificationsDirect(PPCInterpreter_t* hCPU)
	{
		cemuLog_log(LogType::Force, "_SYSLaunchNotificationsDirect(r3=0x{:08x}, r4=0x{:08x}) (LR 0x{:08x})", hCPU->gpr[3], hCPU->gpr[4], hCPU->spr.LR);
		coreinit::__OSClearCopyData();
		uint32 r = _SYSSwitchToTitle("_SYSLaunchNotificationsDirect", _SYSGetSystemApplicationTitleId(7));
		osLib_returnFromFunction(hCPU, r);
	}

	// title that launched the current one, recorded on each title switch
	uint64 SYSGetCallerTitleId()
	{
		uint64 callerTitleId = coreinit::__OSGetCallerTitleId();
		cemuLog_log(LogType::Force, "SYSGetCallerTitleId() -> {:016x}", callerTitleId);
		return callerTitleId;
	}

	sint32 SYSGetCallerUPID()
	{
		uint64 callerTitleId = coreinit::__OSGetCallerTitleId();
		sint32 upid = callerTitleId ? _SYSGetUPIDFromTitleId(callerTitleId) : -1;
		cemuLog_log(LogType::Force, "SYSGetCallerUPID() -> {} (caller {:016x})", upid, callerTitleId);
		return upid;
	}

	// PFID and UPID are the same numbers
	sint32 SYSGetCallerPFID()
	{
		uint64 callerTitleId = coreinit::__OSGetCallerTitleId();
		sint32 pfid = callerTitleId ? _SYSGetUPIDFromTitleId(callerTitleId) : -1;
		cemuLog_log(LogType::Force, "SYSGetCallerPFID() -> {} (caller {:016x})", pfid, callerTitleId);
		return pfid;
	}

	// returns to the title that launched this one (e.g. the Electronic Manual returns to the HOME Menu). The argument
	// is probably a standard result for the caller, not passed on yet. Falls back to the main app if the caller is unknown
	uint32 SYSReturnToCaller(void* result)
	{
		uint64 currentTitleId = CafeSystem::GetForegroundTitleId();
		uint64 callerTitleId = coreinit::__OSGetCallerTitleId();
		cemuLog_log(LogType::Force, "SYSReturnToCaller(0x{:08x}) from {:016x}, caller {:016x} (LR 0x{:08x})", MEMPTR<void>(result).GetMPTR(), currentTitleId, callerTitleId, PPCInterpreter_getCurrentInstance()->spr.LR);
		if (callerTitleId == 0 || callerTitleId == currentTitleId || !nn::acp::ACPIsTitleLaunchable(callerTitleId))
			return _SYSSwitchToMainApp();
		coreinit::__OSClearCopyData();
		_SYSAppendCallerInfo();
		// give the caller back its anchor and the result, it reads them from the copy data when it starts
		if (s_callerAnchor.callerTitleId == callerTitleId)
		{
			if (!s_callerAnchor.anchor.empty())
				SYSSerializeSysArgs("sys:anchor", (char*)s_callerAnchor.anchor.data(), (sint32)s_callerAnchor.anchor.size());
			uint32be resultBE = s_hasStandardResult ? s_standardResult : 0;
			SYSSerializeSysArgs("sys:result", (char*)&resultBE, 4);
			SYSPackArgs();
			cemuLog_log(LogType::Force, "SYSReturnToCaller: passing the anchor (0x{:x} bytes) and result 0x{:08x} back to {:016x}", s_callerAnchor.anchor.size(), (uint32)resultBE, callerTitleId);
		}
		coreinit::__OSQueueTitleSwitch(callerTitleId);
		coreinit::__OSRequestProcessExit(); // like _SYSSwitchToMainApp: the title exits through ProcUI, then the switch happens
		return 0;
	}

	uint32 SYSRelaunchTitle(uint32 argc, MEMPTR<char>* argv)
	{
		// calls ACPCheckSelfTitleNotReferAccountLaunch?
		coreinit::__OSClearCopyData();
		_SYSAppendCallerInfo();
		return coreinit::OSRestartGame(argc, argv);
	}

	struct EManualArgs
	{
		sysStandardArguments_t stdArgs;
		uint64be titleId;
	};
	static_assert(sizeof(EManualArgs) == 0x10);

	// Electronic Manual applet (PFID 4). Copy data (sys args) serialization isn't implemented, so the title whose manual
	// was requested is kept here and handed to the manual through _SYSGetEManualArgs when it starts
	static constexpr sint32 SYS_PFID_EMANUAL = 4; // PFID 3 is TVii
	static uint64 s_eManualRequestedTitleId = 0;

	void _SYSSwitchToEManual(EManualArgs* args)
	{
		// the struct has the titleId at offset 8 and standard args at 0 (total size is most likely 0x10)
		uint64 requestedTitleId = args ? (uint64)args->titleId : 0;
		uint64 currentTitleId = CafeSystem::GetForegroundTitleId();
		cemuLog_log(LogType::Force, "_SYSSwitchToEManual(args 0x{:08x}, title {:016x}) from {:016x} (LR 0x{:08x})", MEMPTR<void>(args).GetMPTR(), requestedTitleId, currentTitleId, PPCInterpreter_getCurrentInstance()->spr.LR);
		if (requestedTitleId == 0)
		{
			// opened from an applet (e.g. the HOME Menu): show the manual of the main app
			requestedTitleId = coreinit::__OSGetMainAppTitleId();
			if (requestedTitleId == 0)
				requestedTitleId = currentTitleId;
		}
		uint64 eManualTitleId = _SYSResolvePFIDToTitleId(SYS_PFID_EMANUAL);
		if (eManualTitleId == 0 || _SYSGetUPIDFromTitleId(eManualTitleId) != SYS_PFID_EMANUAL || !nn::acp::ACPIsTitleLaunchable(eManualTitleId))
		{
			cemuLog_log(LogType::Force, "_SYSSwitchToEManual: Electronic Manual (PFID 4) not installed (lookup gave {:016x}), manual not opened", eManualTitleId);
			coreinit::StartBackgroundForegroundTransition();
			return;
		}
		s_eManualRequestedTitleId = requestedTitleId;
		cemuLog_log(LogType::Force, "_SYSSwitchToEManual: opening the manual of {:016x} in {:016x}", requestedTitleId, eManualTitleId);
		coreinit::__OSClearCopyData();
		_SYSSwitchToTitle("_SYSSwitchToEManual", eManualTitleId);
	}

	// called by the HOME Menu at startup. The layout is unknown (probably where the HOME Menu learns whether there is
	// suspended software). Not filled yet: logs the buffer the HOME Menu passes in so its defaults can be studied
	uint32 _SYSGetHBMArgs(uint8be* args)
	{
		std::string dump;
		if (args)
		{
			for (sint32 i = 0; i < 0x40; i++)
				dump += fmt::format("{:02x}{}", (uint8)args[i], (i % 16) == 15 ? " | " : " ");
		}
		cemuLog_log(LogType::Force, "_SYSGetHBMArgs(0x{:08x}) (LR 0x{:08x}) buffer: {}", MEMPTR<void>(args).GetMPTR(), PPCInterpreter_getCurrentInstance()->spr.LR, dump);
		return 0;
	}

	// called by the HOME Menu's Manual button. Arguments not documented (logged): opens the manual of the main app
	uint32 _SYSSwitchToEManualFromHBM(uint32 arg0, uint32 arg1, uint32 arg2)
	{
		cemuLog_log(LogType::Force, "_SYSSwitchToEManualFromHBM(0x{:08x}, 0x{:08x}, 0x{:08x}) (LR 0x{:08x})", arg0, arg1, arg2, PPCInterpreter_getCurrentInstance()->spr.LR);
		_SYSSwitchToEManual(nullptr);
		return 0;
	}

	// filled by _SYSGetEManualArgs. The manual reads the title id at +0x10 (a first test with it at +8 made it read
	// uninitialized stack at +0x10). What +8 holds is unknown, left 0
	struct EManualArgsOut
	{
		sysStandardArguments_t stdArgs;
		uint64be ukn08;
		uint64be titleId;
	};
	static_assert(sizeof(EManualArgsOut) == 0x18);

	// called by the Electronic Manual when it starts
	uint32 _SYSGetEManualArgs(EManualArgsOut* argsOut)
	{
		uint64 titleId = s_eManualRequestedTitleId;
		if (titleId == 0)
			titleId = coreinit::__OSGetMainAppTitleId();
		cemuLog_log(LogType::Force, "_SYSGetEManualArgs(0x{:08x}) -> title {:016x} (LR 0x{:08x})", MEMPTR<void>(argsOut).GetMPTR(), titleId, PPCInterpreter_getCurrentInstance()->spr.LR);
		if (argsOut)
		{
			memset(argsOut, 0, sizeof(EManualArgsOut));
			argsOut->titleId = titleId;
		}
		return 0;
	}

	void SYSSwitchToEManual()
	{
		EManualArgs args{};
		args.titleId = coreinit::OSGetTitleID();
		_SYSSwitchToEManual(&args);
	}

	void load()
	{
		cafeExportRegisterFunc(SYSClearSysArgs, "sysapp", "SYSClearSysArgs", LogType::Placeholder);
		cafeExportRegisterFunc(_SYSLaunchTitleByPathFromLauncher, "sysapp", "_SYSLaunchTitleByPathFromLauncher", LogType::Placeholder);
		cafeExportRegisterFunc(SYSRelaunchTitle, "sysapp", "SYSRelaunchTitle", LogType::Placeholder);
		cafeExportRegister("sysapp", SYSLaunchMenu, LogType::Placeholder);
		cafeExportRegister("sysapp", _SYSSwitchToMainApp, LogType::Placeholder);
		cafeExportRegister("sysapp", SYSGetStandardArgs, LogType::Placeholder);
		cafeExportRegister("sysapp", _SYSSwitchToHBMWithMode, LogType::Placeholder);
		cafeExportRegister("sysapp", _SYSSwitchToOverlayFromHBM, LogType::Placeholder);
		cafeExportRegister("sysapp", _SYSLaunchMenuFromHBM, LogType::Placeholder);
		cafeExportRegister("sysapp", _SYSSwitchTo, LogType::Placeholder);
		osLib_addFunction("sysapp", "_SYSLaunchNotificationsDirect", export__SYSLaunchNotificationsDirect);
		cafeExportRegister("sysapp", SYSGetCallerTitleId, LogType::Placeholder);
		cafeExportRegister("sysapp", SYSGetCallerUPID, LogType::Placeholder);
		cafeExportRegister("sysapp", SYSGetCallerPFID, LogType::Placeholder);
		cafeExportRegister("sysapp", SYSReturnToCaller, LogType::Placeholder);
		cafeExportRegister("sysapp", SYSSwitchTo, LogType::Placeholder);
		cafeExportRegister("sysapp", _SYSDirectlySwitchTo, LogType::Placeholder);
		cafeExportRegister("sysapp", SYSLaunchTitle, LogType::Placeholder);
		cafeExportRegister("sysapp", _SYSLaunchTitleWithStdArgsInNoSplash, LogType::Placeholder);
		cafeExportRegister("sysapp", _SYSSwitchToEManual, LogType::Placeholder);
		cafeExportRegister("sysapp", SYSSwitchToEManual, LogType::Placeholder);
		cafeExportRegister("sysapp", _SYSGetEManualArgs, LogType::Placeholder);
		cafeExportRegister("sysapp", _SYSSwitchToEManualFromHBM, LogType::Placeholder);
		cafeExportRegister("sysapp", _SYSGetHBMArgs, LogType::Placeholder);
		cafeExportRegister("sysapp", SYSSwitchToEShop, LogType::Placeholder);
		cafeExportRegister("sysapp", _SYSSwitchToEShop, LogType::Placeholder);
	}
}

namespace sysapp
{
	class : public COSModule
	{
		public:
		std::string_view GetName() override
		{
			return "sysapp";
		}

		void RPLMapped() override
		{
			osLib_addFunction("sysapp", "_SYSLaunchMiiStudio", sysappExport__SYSLaunchMiiStudio);
			osLib_addFunction("sysapp", "_SYSLaunchMiiStudioDirect", sysappExport__SYSLaunchMiiStudioDirect);
			osLib_addFunction("sysapp", "_SYSLaunchAccountDirect", sysappExport__SYSLaunchAccountDirect);
			osLib_addFunction("sysapp", "_SYSGetMiiStudioArgs", sysappExport__SYSGetMiiStudioArgs);
			osLib_addFunction("sysapp", "_SYSGetSettingsArgs", sysappExport__SYSGetSettingsArgs);
			osLib_addFunction("sysapp", "_SYSLaunchSettingsDirect", sysappExport__SYSLaunchSettingsDirect);
			osLib_addFunction("sysapp", "_SYSLaunchSettings", sysappExport__SYSLaunchSettings);
			osLib_addFunction("sysapp", "_SYSReturnToCallerWithStandardResult", sysappExport__SYSReturnToCallerWithStandardResult);

			osLib_addFunction("sysapp", "_SYSGetSystemApplicationTitleId", sysappExport__SYSGetSystemApplicationTitleId);
			osLib_addFunction("sysapp", "SYSGetUPIDFromTitleID", sysappExport_SYSGetUPIDFromTitleID);

			osLib_addFunction("sysapp", "_SYSGetEShopArgs", sysappExport__SYSGetEShopArgs);

			osLib_addFunction("sysapp", "SYSGetVodArgs", sysappExport_SYSGetVodArgs);

			osLib_addFunction("sysapp", "SYSGetStandardResult", sysappExport_SYSGetStandardResult);

			cafeExportRegisterFunc(_SYSGetLauncherArgs, "sysapp", "_SYSGetLauncherArgs", LogType::Placeholder);
			cafeExportRegisterFunc(_SYSGetNotificationsArgs, "sysapp", "_SYSGetNotificationsArgs", LogType::Placeholder);
			cafeExportRegisterFunc(_SYSGetAccountArgs, "sysapp", "_SYSGetAccountArgs", LogType::Placeholder);

			sysapp::load();
		};

	}s_COSsysappModule;

	COSModule* GetModule()
	{
		return &s_COSsysappModule;
	}
}
