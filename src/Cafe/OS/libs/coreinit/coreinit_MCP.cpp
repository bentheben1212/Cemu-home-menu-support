#include "Cafe/OS/common/OSCommon.h"
#include "Cafe/IOSU/legacy/iosu_ioctl.h"
#include "Cafe/IOSU/legacy/iosu_mcp.h"
#include "Cafe/OS/libs/coreinit/coreinit_IOS.h"
#include "Cafe/OS/libs/coreinit/coreinit_MCP.h"


#include "Cafe/OS/libs/nn_common.h"
#include "Cafe/OS/libs/nn_act/nn_act.h"
#include "config/CemuConfig.h"

#include "Cafe/CafeSystem.h"
#include "config/ActiveSettings.h"
#include "Cafe/SetupSandbox.h"
#include "Common/FileStream.h"
#include <pugixml.hpp>
#include <boost/algorithm/string.hpp>

#define mcpPrepareRequest() \
StackAllocator<iosuMcpCemuRequest_t> _buf_mcpRequest; \
StackAllocator<ioBufferVector_t> _buf_bufferVector; \
iosuMcpCemuRequest_t* mcpRequest = _buf_mcpRequest.GetPointer(); \
ioBufferVector_t* mcpBufferVector = _buf_bufferVector.GetPointer(); \
memset(mcpRequest, 0, sizeof(iosuMcpCemuRequest_t)); \
memset(mcpBufferVector, 0, sizeof(ioBufferVector_t)); \
mcpBufferVector->buffer = (uint8*)mcpRequest;

#define MCP_FAKE_HANDLE		(0x00000010)

typedef struct
{
	uint32be n0;
	uint32be n1;
	uint32be n2;
}mcpSystemVersion_t;

static_assert(sizeof(MCPTitleInfo) == 0x61, "title entry size is invalid");
static_assert(offsetof(MCPTitleInfo, appPath) == 0xC, "title entry appPath has invalid offset");
static_assert(offsetof(MCPTitleInfo, titleVersion) == 0x48, "title entry titleVersion has invalid offset");
static_assert(offsetof(MCPTitleInfo, osVersion) == 0x4A, "title entry osVersion has invalid offset");

MCPHANDLE MCP_Open()
{
	// placeholder
	return MCP_FAKE_HANDLE;
}

void MCP_Close(MCPHANDLE mcpHandle)
{
	// placeholder
}

void coreinitExport_MCP_Open(PPCInterpreter_t* hCPU)
{
	// placeholder
	osLib_returnFromFunction(hCPU, MCP_Open());
}

void coreinitExport_MCP_Close(PPCInterpreter_t* hCPU)
{
	// placeholder
	osLib_returnFromFunction(hCPU, 0);
}

sint32 MCP_GetSysProdSettings(MCPHANDLE mcpHandle, SysProdSettings* sysProdSettings)
{
	memset(sysProdSettings, 0x00, sizeof(SysProdSettings));
	// todo: Other fields are currently unknown

	sysProdSettings->gameRegion = (uint8)CafeSystem::GetForegroundTitleRegion();
	sysProdSettings->platformRegion = (uint8)CafeSystem::GetPlatformRegion();

	// contains Wii U serial parts at +0x1A and +0x22?
	return 0;
}

void coreinitExport_MCP_GetSysProdSettings(PPCInterpreter_t* hCPU)
{
	sint32 result = MCP_GetSysProdSettings(hCPU->gpr[3], (SysProdSettings*)memory_getPointerFromVirtualOffset(hCPU->gpr[4]));
	osLib_returnFromFunction(hCPU, result);
}

void coreinitExport_MCP_TitleListByAppType(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "MCP_TitleListByAppType(0x{:08x},0x{:08x},0x{:08x},0x{:08x},0x{:08x})", hCPU->gpr[3], hCPU->gpr[4], hCPU->gpr[5], hCPU->gpr[6], hCPU->gpr[7]);

	ppcDefineParamU32(mcpHandle, 0);
	ppcDefineParamU32(appType, 1);
	ppcDefineParamU32BEPtr(countOutput, 2);
	ppcDefineParamStructPtr(titleList, MCPTitleInfo, 3);
	ppcDefineParamU32(titleListSize, 4);

	sint32 maxCount = titleListSize / sizeof(MCPTitleInfo);

	mcpPrepareRequest();
	mcpRequest->requestCode = IOSU_MCP_GET_TITLE_LIST_BY_APP_TYPE;
	mcpRequest->titleListRequest.titleCount = maxCount;
	mcpRequest->titleListRequest.titleList = titleList;
	mcpRequest->titleListRequest.titleListBufferSize = sizeof(MCPTitleInfo) * 1;
	mcpRequest->titleListRequest.appType = appType;
	__depr__IOS_Ioctlv(IOS_DEVICE_MCP, IOSU_MCP_REQUEST_CEMU, 1, 1, mcpBufferVector);

	*countOutput = mcpRequest->titleListRequest.titleCount;
			
	osLib_returnFromFunction(hCPU, 0);
}

void coreinitExport_MCP_TitleList(PPCInterpreter_t* hCPU)
{
	ppcDefineParamU32(mcpHandle, 0);
	ppcDefineParamU32BEPtr(countOutput, 1);
	ppcDefineParamStructPtr(titleList, MCPTitleInfo, 2);
	ppcDefineParamU32(titleListBufferSize, 3);

	// todo -> Other parameters?

	mcpPrepareRequest();
	mcpRequest->requestCode = IOSU_MCP_GET_TITLE_LIST;
	mcpRequest->titleListRequest.titleCount = *countOutput;
	mcpRequest->titleListRequest.titleList = titleList;
	mcpRequest->titleListRequest.titleListBufferSize = titleListBufferSize;
	__depr__IOS_Ioctlv(IOS_DEVICE_MCP, IOSU_MCP_REQUEST_CEMU, 1, 1, mcpBufferVector);

	*countOutput = mcpRequest->titleListRequest.titleCount;

	cemuLog_logDebug(LogType::Force, "MCP_TitleList(...) returned {} titles", (uint32)mcpRequest->titleListRequest.titleCount);

	osLib_returnFromFunction(hCPU, mcpRequest->returnCode);
}

void coreinitExport_MCP_TitleCount(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "MCP_TitleCount(): Untested");
	ppcDefineParamU32(mcpHandle, 0);

	mcpPrepareRequest();
	mcpRequest->requestCode = IOSU_MCP_GET_TITLE_COUNT;
	mcpRequest->titleListRequest.titleCount = 0;
	__depr__IOS_Ioctlv(IOS_DEVICE_MCP, IOSU_MCP_REQUEST_CEMU, 1, 1, mcpBufferVector);

	osLib_returnFromFunction(hCPU, mcpRequest->titleListRequest.titleCount);
}

void coreinitExport_MCP_GetTitleInfo(PPCInterpreter_t* hCPU)
{
	ppcDefineParamU32(mcpHandle, 0);
	ppcDefineParamU64(titleId, 2);
	ppcDefineParamStructPtr(titleList, MCPTitleInfo, 4);

	cemuLog_logDebug(LogType::Force, "MCP_GetTitleInfo() called");

	mcpPrepareRequest();
	mcpRequest->requestCode = IOSU_MCP_GET_TITLE_INFO;
	mcpRequest->titleListRequest.titleCount = 1;
	mcpRequest->titleListRequest.titleList = titleList;
	mcpRequest->titleListRequest.titleListBufferSize = sizeof(MCPTitleInfo);
	mcpRequest->titleListRequest.titleId = titleId;
	__depr__IOS_Ioctlv(IOS_DEVICE_MCP, IOSU_MCP_REQUEST_CEMU, 1, 1, mcpBufferVector);

	if (mcpRequest->titleListRequest.titleCount == 0)
	{
		cemuLog_log(LogType::Force, "MCP_GetTitleInfo() failed to get title info");
	}

	osLib_returnFromFunction(hCPU, mcpRequest->returnCode);

}

void coreinitExport_MCP_GetTitleInfoByTitleAndDevice(PPCInterpreter_t* hCPU)
{
	ppcDefineParamU32(mcpHandle, 0);
	ppcDefineParamU64(titleId, 2);
	ppcDefineParamStr(device, 4); // e.g. "odd"
	ppcDefineParamStructPtr(titleList, MCPTitleInfo, 5);

	cemuLog_logDebug(LogType::Force, "MCP_GetTitleInfoByTitleAndDevice() called (todo - device type support)");

	mcpPrepareRequest();
	mcpRequest->requestCode = IOSU_MCP_GET_TITLE_INFO;
	mcpRequest->titleListRequest.titleCount = 1;
	mcpRequest->titleListRequest.titleList = titleList;
	mcpRequest->titleListRequest.titleListBufferSize = sizeof(MCPTitleInfo);
	mcpRequest->titleListRequest.titleId = titleId;
	__depr__IOS_Ioctlv(IOS_DEVICE_MCP, IOSU_MCP_REQUEST_CEMU, 1, 1, mcpBufferVector);

	if (mcpRequest->titleListRequest.titleCount == 0)
	{
		cemuLog_logDebug(LogType::Force, "MCP_GetTitleInfoByTitleAndDevice() no title found");
		osLib_returnFromFunction(hCPU, BUILD_NN_RESULT(NN_RESULT_LEVEL_STATUS, NN_RESULT_MODULE_MCP, 0)); // E-Shop/nn_vctl.rpl expects error to be returned when no title is found
		return;
	}

	osLib_returnFromFunction(hCPU, mcpRequest->returnCode);
}

namespace coreinit
{

	void export_MCP_GetSystemVersion(PPCInterpreter_t* hCPU)
	{
		cemuLog_logDebug(LogType::Force, "MCP_GetSystemVersion({},0x{:08x})", hCPU->gpr[3], hCPU->gpr[4]);
		ppcDefineParamU32(mcpHandle, 0);
		ppcDefineParamStructPtr(systemVersion, mcpSystemVersion_t, 1);

		systemVersion->n0 = 0x5;
		systemVersion->n1 = 0x5;
		systemVersion->n2 = 0x5;
		// todo: Load this from \sys\title\00050010\10041200\content\version.bin

		osLib_returnFromFunction(hCPU, 0);
	}

	void export_MCP_Get4SecondOffStatus(PPCInterpreter_t* hCPU)
	{
		// r3 = mcpHandle
		cemuLog_logDebug(LogType::Force, "MCP_Get4SecondOffStatus(...) placeholder");
		// if this returns 1 then Barista will display the warning about cold-shutdown ('Holding the POWER button for at least four seconds...')
		osLib_returnFromFunction(hCPU, 0);
	}

	void export_MCP_TitleListByDevice(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamU32(mcpHandle, 0);
		ppcDefineParamStr(deviceName, 1);
		ppcDefineParamU32BEPtr(titleCount, 2);
		ppcDefineParamStructPtr(titleList, MCPTitleInfo, 3); // type guessed
		// purpose of r7 parameter is unknown

		cemu_assert_unimplemented();

		titleList[0].titleIdHigh = 0x00050000;
		titleList[0].titleIdLow = 0x11223344;
		strcpy(titleList[0].appPath, "titlePathTest");

		*titleCount = 1;

		cemuLog_logDebug(LogType::Force, "MCP_TitleListByDevice() - placeholder");

		osLib_returnFromFunction(hCPU, 0);
	}

#pragma pack(1)
	struct MCPDevice_t
	{
		/* +0x000 */ char storageName[0x8]; // the name in the storage path (mlc, slc, usb?) // volumeId at +8
		/* +0x008 */ char volumeId[16]; //
		/* +0x018 */ char ukn[0x90 - 0x18];
		/* +0x090 */ char storagePath[0x280 - 1]; // /vol/storage_%s%02x
		/* +0x30F */ uint32be flags; // men.rpx checks for 0x2 and 0x8
		uint8 ukn313[4];
		uint8 ukn317[4];
	};
#pragma pack()

	static_assert(sizeof(MCPDevice_t) == 0x31B);

	static_assert(sizeof(MCPDevice_t) == 0x31B);
	static_assert(offsetof(MCPDevice_t, storagePath) == 0x90);
	static_assert(offsetof(MCPDevice_t, flags) == 0x30F);
	static_assert(offsetof(MCPDevice_t, ukn313) == 0x313);
	static_assert(offsetof(MCPDevice_t, ukn317) == 0x317);

	void MCP_DeviceListEx(uint32 mcpHandle, uint32be* deviceCount, MCPDevice_t* deviceList, uint32 deviceListSize, bool returnFullList)
	{
		sint32 maxDeviceCount = deviceListSize / sizeof(MCPDevice_t);

		cemu_assert(maxDeviceCount >= 2);

		memset(deviceList, 0, deviceListSize);
		sint32 index = 0;

		uint32 flags = 2 | 8;
		// flag 2 is necessary for Wii U menu and Friend List to load
		// if we dont set flag 0x8 then Wii U menu will show a disk loading icon and screen
		// slc
		strcpy(deviceList[index].storageName, "slc");
		strcpy(deviceList[index].volumeId, "VOLID_SLC");
		deviceList[index].flags = flags;
		strcpy(deviceList[index].storagePath, "/vol/system_slc"); // unsure
		index++;
		// mlc
		strcpy(deviceList[index].storageName, "mlc");
		strcpy(deviceList[index].volumeId, "VOLID_MLC");
		deviceList[index].flags = flags;
		sprintf(deviceList[index].storagePath, "/vol/storage_mlc01");
		index++;

		// we currently dont emulate USB storage

		*deviceCount = index;
	}

	void export_MCP_DeviceList(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamU32(mcpHandle, 0);
		ppcDefineParamU32BEPtr(deviceCount, 1);
		ppcDefineParamStructPtr(deviceList, MCPDevice_t, 2);
		ppcDefineParamU32(deviceListSize, 3);

		cemuLog_logDebug(LogType::Force, "MCP_DeviceList()");

		sint32 maxDeviceCount = deviceListSize / sizeof(MCPDevice_t);

		if (maxDeviceCount < 2)
			assert_dbg();

		// if this doesnt return both MLC and SLC friendlist (frd.rpx) will softlock during boot

		memset(deviceList, 0, sizeof(MCPDevice_t) * 1);
		// 0
		strcpy(deviceList[0].storageName, "mlc");
		deviceList[0].flags = (0x01); // bitmask?
		sprintf(deviceList[0].storagePath, "/vol/storage_%s%02x", deviceList[0].storageName, (sint32)deviceList[0].flags);
		// 1
		strcpy(deviceList[1].storageName, "slc");
		deviceList[1].flags = (0x01); // bitmask?
		sprintf(deviceList[1].storagePath, "/vol/storage_%s%02x", deviceList[1].storageName, (sint32)deviceList[1].flags);

		// 2
		//strcpy(deviceList[2].storageName, "usb");
		//deviceList[2].storageSubindex = 1;
		//sprintf(deviceList[2].storagePath, "/vol/storage_%s%02x", deviceList[2].storageName, (sint32)deviceList[2].storageSubindex);


		*deviceCount = 2;

		osLib_returnFromFunction(hCPU, 0);
	}

	void export_MCP_FullDeviceList(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamU32(mcpHandle, 0);
		ppcDefineParamU32BEPtr(deviceCount, 1);
		ppcDefineParamStructPtr(deviceList, MCPDevice_t, 2);
		ppcDefineParamU32(deviceListSize, 3);

		cemuLog_logDebug(LogType::Force, "MCP_FullDeviceList()");

		MCP_DeviceListEx(mcpHandle, deviceCount, deviceList, deviceListSize, true);

		osLib_returnFromFunction(hCPU, 0);
	}

	void export_MCP_UpdateCheckContext(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamU32(mcpHandle, 0);
		ppcDefineParamU32BEPtr(unknownParam, 1);

		cemuLog_logDebug(LogType::Force, "MCP_UpdateCheckContext() - placeholder (might be wrong)");

		*unknownParam = 1;


		osLib_returnFromFunction(hCPU, 0);
	}

	void export_MCP_TitleListUpdateGetNext(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamU32(mcpHandle, 0);
		ppcDefineParamMPTR(callbackMPTR, 1);

		cemuLog_logDebug(LogType::Force, "MCP_TitleListUpdateGetNext() - placeholder/unimplemented");

		// this callback is to let the app know when the title list changed?

		//PPCCoreCallback(callbackMPTR); // -> If we trigger the callback then the menu will repeat with a call to MCP_GetTitleList(), MCP_DeviceList() and MCP_TitleListUpdateGetNext

		osLib_returnFromFunction(hCPU, 0);
	}

	void export_MCP_GetOverlayAppInfo(PPCInterpreter_t* hCPU)
	{
		cemuLog_logDebug(LogType::Force, "MCP_GetOverlayAppInfo(...) placeholder");
		ppcDefineParamU32(mcpHandle, 0);
		ppcDefineParamU32(appType, 1);
		ppcDefineParamU32(uknR5, 2);
		ppcDefineParamStructPtr(titleList, MCPTitleInfo, 3);

		// hacky

		mcpPrepareRequest();
		mcpRequest->requestCode = IOSU_MCP_GET_TITLE_LIST_BY_APP_TYPE;
		mcpRequest->titleListRequest.titleCount = 1;
		mcpRequest->titleListRequest.titleList = titleList;
		mcpRequest->titleListRequest.titleListBufferSize = sizeof(MCPTitleInfo)*1;
		mcpRequest->titleListRequest.appType = appType;
		__depr__IOS_Ioctlv(IOS_DEVICE_MCP, IOSU_MCP_REQUEST_CEMU, 1, 1, mcpBufferVector);

		if (mcpRequest->titleListRequest.titleCount != 1)
			assert_dbg();

		osLib_returnFromFunction(hCPU, 0);
	}

	uint32 MCP_UpdateClearContextAsync(uint32 mcpHandle, betype<MPTR>* callbackPtr)
	{
		cemuLog_logDebug(LogType::Force, "MCP_UpdateClearContextAsync() - stubbed");
		uint32 clearContextResult = 0;
		PPCCoreCallback(*callbackPtr, clearContextResult);
		return 0;
	}

	uint32 MCP_InstallUtilGetTitleEnability(uint32 mcpHandle, uint32be* enabilityOutput, MCPTitleInfo* title)
	{
		*enabilityOutput = 1;
		return 0;
	}

	uint32 MCP_GetEcoSettings(uint32 mcpHandle, uint32be* flagCaffeineEnable, uint32be* uknFlag2, uint32be* uknFlag3)
	{
		*flagCaffeineEnable = 1; // returning 1 here will stop the Wii U Menu from showing the Quick Start setup dialogue
		*uknFlag2 = 0;
		*uknFlag3 = 0;
		return 0;
	}

	uint32 MCP_RightCheckLaunchable(uint32 mcpHandle, uint64 titleId, uint32be* launchableOut)
	{
		*launchableOut = 1;
		return 0;
	}

	uint32 MCP_GetTitleId(uint32 mcpHandle, uint64be* outTitleId)
	{
		*outTitleId = CafeSystem::GetForegroundTitleId();
		return 0;
	}

	uint32 MCP_DemoLaunchGetRemainder(uint32 mcpHandle, uint64 titleId, uint32be* outRemainder)
	{
		// stub to always return 99 uses remaining for game demos.
		// used by drmapp.rpl to determine remaining uses for game demos
		if (outRemainder)
			*outRemainder = 99;
		return 0;
	}

	/* Delete All Content (System Settings, jump_to 0x66): the calls of the format step. On the setup sandbox they do
	   what they ask for (user data and config groups deleted, every removal logged); elsewhere they only log their
	   arguments and report success. wiiubrew /dev/mcp: 0x7F MCP_InitializeIvs (IVS = the security seed in
	   /vol/system_slc/security/ivs.bin, not a config item), 0xC0 MCP_DeleteUserData(WithException) "deletes user
	   data, excludes data specified by exceptions.txt if WithException is called" */

	static void _FormatLogPointer(std::string_view label, MPTR addr)
	{
		if (addr == MPTR_NULL || !memory_isAddressRangeAccessible(addr, 0x40))
			return;
		const uint8* p = memory_getPointerFromVirtualOffset(addr);
		std::string hex, ascii;
		for (uint32 i = 0; i < 0x40; i++)
		{
			hex += fmt::format("{:02x}{}", p[i], (i & 3) == 3 ? " " : "");
			ascii.push_back(p[i] >= 0x20 && p[i] < 0x7F ? (char)p[i] : '.');
		}
		cemuLog_log(LogType::Force, "format: {} -> {} |{}|", label, hex, ascii);
	}

	static void _FormatLogCall(PPCInterpreter_t* hCPU, const char* name, std::string_view what)
	{
		cemuLog_log(LogType::Force, "format: {}(r3 0x{:08x}, r4 0x{:08x}, r5 0x{:08x}, r6 0x{:08x}, r7 0x{:08x}) LR 0x{:08x}: {}",
			name, hCPU->gpr[3], hCPU->gpr[4], hCPU->gpr[5], hCPU->gpr[6], hCPU->gpr[7], hCPU->spr.LR, what);
		for (int r = 3; r <= 6; r++)
			_FormatLogPointer(fmt::format("{} r{}", name, r), hCPU->gpr[r]);
	}

	// a guest string argument (a path), empty if addr isn't one
	static std::string _FormatReadString(MPTR addr)
	{
		if (addr == MPTR_NULL || !memory_isAddressRangeAccessible(addr, 4))
			return {};
		std::string str;
		for (uint32 i = 0; i < 0x280 && memory_isAddressRangeAccessible(addr + i, 1); i++)
		{
			char c = (char)memory_readU8(addr + i);
			if (c == 0)
				break;
			if ((uint8)c < 0x20 || (uint8)c >= 0x7F)
				return {};
			str.push_back(c);
		}
		return str.size() >= 4 ? str : std::string();
	}

	// one exceptions.txt line: a title ID (its save and title folders are kept), a /vol/storage_mlc01/ path or a path
	// relative to mlc01. Empty if not understood
	static std::vector<fs::path> _FormatParseException(std::string line)
	{
		boost::trim(line);
		std::vector<fs::path> result;
		if (line.empty() || line[0] == '#')
			return result;
		std::string hex = line;
		boost::erase_all(hex, "-");
		if (boost::istarts_with(hex, "0x"))
			hex = hex.substr(2);
		if (hex.size() == 16 && std::all_of(hex.begin(), hex.end(), [](char c) { return isxdigit((uint8)c); }))
		{
			std::string hi = boost::to_lower_copy(hex.substr(0, 8)), lo = boost::to_lower_copy(hex.substr(8));
			result.emplace_back(fs::path("usr/save") / hi / lo);
			result.emplace_back(fs::path("usr/title") / hi / lo);
			return result;
		}
		std::string path = line;
		std::replace(path.begin(), path.end(), '\\', '/');
		if (boost::istarts_with(path, "/vol/storage_mlc01/"))
			path = path.substr(19);
		while (!path.empty() && path[0] == '/')
			path.erase(path.begin());
		if (boost::istarts_with(path, "usr/") && path.find("..") == std::string::npos)
			result.emplace_back(fs::path(path));
		return result;
	}

	static std::vector<fs::path> _FormatCollectExceptions(PPCInterpreter_t* hCPU)
	{
		std::vector<fs::path> files;
		for (int r = 3; r <= 6; r++)
		{
			std::string arg = _FormatReadString(hCPU->gpr[r]);
			if (arg.empty())
				continue;
			cemuLog_log(LogType::Force, "format: argument r{} is the string \"{}\"", r, arg);
			if (boost::istarts_with(arg, "/vol/storage_mlc01/"))
				files.emplace_back(SetupSandbox::GetMlcPath() / _utf8ToPath(arg.substr(19)));
		}
		for (const auto& f : SetupSandbox::FindFilesNamed("exceptions.txt"))
		{
			if (std::find(files.begin(), files.end(), f) == files.end())
				files.emplace_back(f);
		}
		std::vector<fs::path> exceptions;
		if (files.empty())
			cemuLog_log(LogType::Force, "format: no exceptions.txt found in the sandbox's sys/ or usr/, deleting all user data");
		for (const auto& f : files)
		{
			auto data = FileStream::LoadIntoMemory(f);
			if (!data)
			{
				cemuLog_log(LogType::Force, "format: exception list {} can't be read", _pathToUtf8(f));
				continue;
			}
			cemuLog_log(LogType::Force, "format: exception list {} ({} bytes)", _pathToUtf8(f.lexically_relative(SetupSandbox::GetMlcPath())), data->size());
			std::string text(data->begin(), data->end());
			std::vector<std::string> lines;
			boost::split(lines, text, boost::is_any_of("\r\n"));
			uint32 lineCount = 0;
			for (const auto& line : lines)
			{
				if (boost::trim_copy(line).empty())
					continue;
				auto parsed = _FormatParseException(line);
				if (lineCount++ < 64)
					cemuLog_log(LogType::Force, "format:   \"{}\" -> {}", boost::trim_copy(line), parsed.empty() ? std::string("not understood, ignored") : fmt::format("keep {}", _pathToUtf8(parsed.front())));
				exceptions.insert(exceptions.end(), parsed.begin(), parsed.end());
			}
		}
		return exceptions;
	}

	void export_MCP_InitializeIvs(PPCInterpreter_t* hCPU)
	{
		_FormatLogCall(hCPU, "MCP_InitializeIvs", "the console's security seed (ivs.bin), nothing to do in Cemu, returning success");
		osLib_returnFromFunction(hCPU, 0);
	}

	static void _FormatDeleteUserData(PPCInterpreter_t* hCPU, const char* name, bool withException)
	{
		if (!SetupSandbox::IsActive())
		{
			_FormatLogCall(hCPU, name, "not on the setup sandbox, nothing deleted, returning success");
			osLib_returnFromFunction(hCPU, 0);
			return;
		}
		_FormatLogCall(hCPU, name, "setup sandbox: deleting user data (mlc01/usr)");
		std::vector<fs::path> exceptions;
		if (withException)
			exceptions = _FormatCollectExceptions(hCPU);
		SetupSandbox::FormatUserData(exceptions);
		osLib_returnFromFunction(hCPU, 0);
	}

	void export_MCP_DeleteUserDataWithException(PPCInterpreter_t* hCPU) { _FormatDeleteUserData(hCPU, "MCP_DeleteUserDataWithException", true); }
	void export_MCP_DeleteUserData(PPCInterpreter_t* hCPU) { _FormatDeleteUserData(hCPU, "MCP_DeleteUserData", false); }

	// UCDeleteSysConfig(handle, count, items): items like UCReadSysConfig's (0x54 bytes, name first). A group name
	// ("cafe") deletes its file sys/config/<group>.xml; single items aren't deleted (logged)
	void export_UCDeleteSysConfig(PPCInterpreter_t* hCPU)
	{
		MPTR items = hCPU->gpr[5];
		uint32 count = hCPU->gpr[4];
		std::vector<std::string> names;
		for (uint32 i = 0; i < count && i < 64; i++)
		{
			MPTR item = items + i * 0x54;
			if (!memory_isAddressRangeAccessible(item, 0x40))
				break;
			const char* n = (const char*)memory_getPointerFromVirtualOffset(item);
			names.emplace_back(n, strnlen(n, 0x40));
		}
		const bool sandbox = SetupSandbox::IsActive();
		cemuLog_log(LogType::Force, "format: UCDeleteSysConfig(handle {}, {} items: {}) LR 0x{:08x}{}",
			hCPU->gpr[3], count, fmt::join(names, ", "), hCPU->spr.LR, sandbox ? "" : ": not on the setup sandbox, nothing deleted, returning success");
		if (sandbox)
		{
			for (const auto& n : names)
			{
				if (n.find('.') != std::string::npos)
					cemuLog_log(LogType::Force, "format: UC item {} not deleted (only whole groups are supported)", n);
				else
					SetupSandbox::DeleteConfigGroup(n);
			}
		}
		osLib_returnFromFunction(hCPU, 0);
	}

	void InitializeMCP()
	{
		osLib_addFunction("coreinit", "MCP_InitializeIvs", export_MCP_InitializeIvs);
		osLib_addFunction("coreinit", "MCP_DeleteUserDataWithException", export_MCP_DeleteUserDataWithException);
		osLib_addFunction("coreinit", "MCP_DeleteUserData", export_MCP_DeleteUserData);
		osLib_addFunction("coreinit", "UCDeleteSysConfig", export_UCDeleteSysConfig);
		osLib_addFunction("coreinit", "MCP_Open", coreinitExport_MCP_Open);
		osLib_addFunction("coreinit", "MCP_Close", coreinitExport_MCP_Close);
		osLib_addFunction("coreinit", "MCP_GetSysProdSettings", coreinitExport_MCP_GetSysProdSettings);
		osLib_addFunction("coreinit", "MCP_TitleListByAppType", coreinitExport_MCP_TitleListByAppType);
		osLib_addFunction("coreinit", "MCP_TitleList", coreinitExport_MCP_TitleList);
		osLib_addFunction("coreinit", "MCP_TitleCount", coreinitExport_MCP_TitleCount);
		osLib_addFunction("coreinit", "MCP_GetTitleInfo", coreinitExport_MCP_GetTitleInfo);
		osLib_addFunction("coreinit", "MCP_GetTitleInfoByTitleAndDevice", coreinitExport_MCP_GetTitleInfoByTitleAndDevice);

		osLib_addFunction("coreinit", "MCP_TitleListByDevice", export_MCP_TitleListByDevice);
		osLib_addFunction("coreinit", "MCP_GetSystemVersion", export_MCP_GetSystemVersion);
		osLib_addFunction("coreinit", "MCP_Get4SecondOffStatus", export_MCP_Get4SecondOffStatus);

		osLib_addFunction("coreinit", "MCP_DeviceList", export_MCP_DeviceList);
		osLib_addFunction("coreinit", "MCP_FullDeviceList", export_MCP_FullDeviceList);

		osLib_addFunction("coreinit", "MCP_UpdateCheckContext", export_MCP_UpdateCheckContext);
		osLib_addFunction("coreinit", "MCP_TitleListUpdateGetNext", export_MCP_TitleListUpdateGetNext);
		osLib_addFunction("coreinit", "MCP_GetOverlayAppInfo", export_MCP_GetOverlayAppInfo);
		cafeExportRegister("coreinit", MCP_UpdateClearContextAsync, LogType::Placeholder);

		cafeExportRegister("coreinit", MCP_InstallUtilGetTitleEnability, LogType::Placeholder);
		cafeExportRegister("coreinit", MCP_RightCheckLaunchable, LogType::Placeholder);

		cafeExportRegister("coreinit", MCP_GetEcoSettings, LogType::Placeholder);

		cafeExportRegister("coreinit", MCP_GetTitleId, LogType::Placeholder);
		cafeExportRegister("coreinit", MCP_DemoLaunchGetRemainder, LogType::Placeholder);
	}

}

typedef struct  
{
	char settingName[0x40];
	uint32 ukn1;
	uint32 ukn2;
	uint32 ukn3;
	uint32 ukn4_size; // size guessed
	MPTR resultPtr; // pointer to output value
}UCParamStruct_t;

static_assert(sizeof(UCParamStruct_t) == 0x54); // unsure

#if BOOST_OS_LINUX || BOOST_OS_MACOS || BOOST_OS_BSD
#define _strcmpi strcasecmp
#endif

// Values Cemu provides when an item is not in the console's sys/config files (previous hardcoded behaviour).
// Returns false if the item is unknown
static bool _UCReadSysConfigDefault(UCParamStruct_t* ucParam)
{
	if(_strcmpi(ucParam->settingName, "cafe.cntry_reg") == 0)
	{
		// country code
		// get country from simple address
		uint32be simpleAddress = 0;
		nn::act::GetSimpleAddressIdEx(&simpleAddress, nn::act::ACT_SLOT_CURRENT);

		uint32 countryCode = nn::act::getCountryCodeFromSimpleAddress(simpleAddress);
		if (countryCode == 0)
		{
			// account has no simple address (country) set. Apps like Friend List expect a valid country code,
			// so use a default for the platform region (Wii U country codes: 1 = Japan, 49 = USA, 110 = United Kingdom)
			CafeConsoleRegion region = CafeSystem::GetPlatformRegion();
			if (region == CafeConsoleRegion::JPN)
				countryCode = 1;
			else if (region == CafeConsoleRegion::EUR)
				countryCode = 110;
			else
				countryCode = 49;
		}

		if( ucParam->resultPtr != _swapEndianU32(MPTR_NULL) )
			memory_writeU32(_swapEndianU32(ucParam->resultPtr), countryCode);
	}
	else if (_strcmpi(ucParam->settingName, "cafe.language") == 0)
	{
		// language
		// 0 -> Japanese
		// 1 -> English
		// ...
		uint32 languageId = (uint32)GetConfig().console_language.GetValue();
		if (ucParam->resultPtr != _swapEndianU32(MPTR_NULL))
			memory_writeU32(_swapEndianU32(ucParam->resultPtr), languageId);
	}
	else if (_strcmpi(ucParam->settingName, "cafe.initial_launch") == 0)
	{
		// initial launch
		// possible ids:
		// 0xFF		Set by SCIFormatSystem (default?)
		// 0x01		Inited but no user created yet (setting this will make the home menu go into user creation dialog)
		// 0x02		Inited, with user
		// other values are unknown
		// Cemu's default is 2 (normal boot) so an mlc01 without cafe.xml boots normally. On the setup sandbox a missing
		// value means the format deleted the cafe group (UCDeleteSysConfig): the console then starts first-time setup,
		// so 0 there (assumed: a fresh cafe.xml's default)
		const uint8 value = SetupSandbox::IsActive() ? 0 : 2;
		static bool s_logged = false;
		if (!s_logged)
		{
			s_logged = true;
			cemuLog_log(LogType::Force, "UC: cafe.initial_launch not in sys/config/cafe.xml, using {}{}", value, SetupSandbox::IsActive() ? " (setup sandbox: after the format, first-time setup)" : "");
		}
		memory_writeU8(_swapEndianU32(ucParam->resultPtr), value);
	}
	else if (_strcmpi(ucParam->settingName, "cafe.eula_version") == 0)
	{
		// todo - investigate values
		memory_writeU32(_swapEndianU32(ucParam->resultPtr), 0);
	}
	else if (_strcmpi(ucParam->settingName, "cafe.eula_agree") == 0)
	{
		// todo - investigate values
		memory_writeU8(_swapEndianU32(ucParam->resultPtr), 0);
	}
	else if (_strcmpi(ucParam->settingName, "cafe.version") == 0)
	{
		// todo - investigate values
		memory_writeU16(_swapEndianU32(ucParam->resultPtr), 0);
	}
	else if (_strcmpi(ucParam->settingName, "cafe.eco") == 0)
	{
		// todo - investigate values
		memory_writeU8(_swapEndianU32(ucParam->resultPtr), 0);
	}
	else if (_strcmpi(ucParam->settingName, "cafe.fast_boot") == 0)
	{
		// todo - investigate values
		memory_writeU8(_swapEndianU32(ucParam->resultPtr), 0);
	}
	else if (_strcmpi(ucParam->settingName, "parent.enable") == 0)
	{
		// parental feature enabled
		if (ucParam->resultPtr != _swapEndianU32(MPTR_NULL))
			memory_writeU32(_swapEndianU32(ucParam->resultPtr), 0);
	}
	else if (_strcmpi(ucParam->settingName, "nn.act.account_repaired") == 0)
	{
		if (ucParam->resultPtr != _swapEndianU32(MPTR_NULL))
			memory_writeU8(_swapEndianU32(ucParam->resultPtr), 0);
	}
	else if (_strcmpi(ucParam->settingName, "p_acct1.net_communication_on_game") == 0)
	{
		// get parental online control for online features
		// note: This option is account-bound, the p_acct1 prefix indicates that the account in slot 1 is used
		// a non-zero value means network access is restricted through parental access. 0 means allowed
		// account in slot 1
		if (ucParam->resultPtr != _swapEndianU32(MPTR_NULL))
			memory_writeU8(_swapEndianU32(ucParam->resultPtr), 0); // data type is guessed
	}
	else if (_strcmpi(ucParam->settingName, "p_acct1.int_movie") == 0)
	{
		// get parental online control for movies?
		// used by Pikmin HD movies
		if (ucParam->resultPtr != _swapEndianU32(MPTR_NULL))
			memory_writeU8(_swapEndianU32(ucParam->resultPtr), 0); // 0 -> allowed
	}
	else if (_strcmpi(ucParam->settingName, "p_acct1.network_launcher") == 0)
	{
		// miiverse restrictions
		if (ucParam->resultPtr != _swapEndianU32(MPTR_NULL))
			memory_writeU8(_swapEndianU32(ucParam->resultPtr), 0); // data type is guessed (0 -> no restrictions, 1 -> read only, 2 -> no access)
	}
	else if (_strcmpi(ucParam->settingName, "s_acct01.uuid") == 0)
	{
		if (ucParam->resultPtr != _swapEndianU32(MPTR_NULL) && ucParam->ukn4_size >= 37)
		{
			StackAllocator<uint8, 16> _uuid;
			uint8* uuid = _uuid.GetPointer();
			nn::act::GetUuidEx(uuid, 1, 0);
			char tempStr[64];
			sprintf(tempStr, "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X", uuid[0], uuid[1], uuid[2], uuid[3], uuid[4], uuid[5], uuid[6], uuid[7],
				uuid[8], uuid[9], uuid[10], uuid[11], uuid[12], uuid[13], uuid[14], uuid[15]);
			strcpy((char*)memory_getPointerFromVirtualOffset(_swapEndianU32(ucParam->resultPtr)), tempStr);
		}
	}
	else if (_strcmpi(ucParam->settingName, "s_acct01.nn.ec.eshop_initialized") == 0)
	{
		// E-Shop welcome screen
		if (ucParam->resultPtr != _swapEndianU32(MPTR_NULL))
			memory_writeU8(_swapEndianU32(ucParam->resultPtr), 1); // data type is guessed
	}
	else if (_strcmpi(ucParam->settingName, "p_acct1.int_browser") == 0)
	{
		if (ucParam->resultPtr != _swapEndianU32(MPTR_NULL))
			memory_writeU8(_swapEndianU32(ucParam->resultPtr), 0);
	}
	/* caffeine settings (Quick Start) */
	else if (_strcmpi(ucParam->settingName, "caffeine.enable") == 0)
	{
		if (ucParam->resultPtr != _swapEndianU32(MPTR_NULL))
			memory_writeU8(_swapEndianU32(ucParam->resultPtr), 1);
	}
	else if (_strcmpi(ucParam->settingName, "caffeine.ad_enable") == 0)
	{
		if (ucParam->resultPtr != _swapEndianU32(MPTR_NULL))
			memory_writeU8(_swapEndianU32(ucParam->resultPtr), 0);
	}
	else if (_strcmpi(ucParam->settingName, "caffeine.push_enable") == 0)
	{
		if (ucParam->resultPtr != _swapEndianU32(MPTR_NULL))
			memory_writeU8(_swapEndianU32(ucParam->resultPtr), 0);
	}
	else if (_strcmpi(ucParam->settingName, "caffeine.drcled_enable") == 0)
	{
		if (ucParam->resultPtr != _swapEndianU32(MPTR_NULL))
			memory_writeU8(_swapEndianU32(ucParam->resultPtr), 0);
	}
	else
		return false;
	return true;
}

// UC (user/system config) items are stored like on a real console: /sys/config/<group>.xml
// Item "cafe.eula_agree" -> mlc01/sys/config/cafe.xml -> <cafe><eula_agree type="unsignedByte" length="1">1</eula_agree></cafe>
// Longer names map to nested elements: "s_acct01.nn.ec.eshop_initialized" -> s_acct01.xml <s_acct01><nn><ec><eshop_initialized>
namespace uc
{
	enum class UCDataType : uint32
	{
		Undefined = 0x00,
		UnsignedByte = 0x01,
		UnsignedShort = 0x02,
		UnsignedInt = 0x03,
		SignedInt = 0x04,
		Float = 0x05,
		String = 0x06,
		HexBinary = 0x07,
		ComplexType = 0x08, // "Complex" collides with an X11 macro
	};

	static std::recursive_mutex s_ucMutex;

	static const char* DataTypeToXmlName(UCDataType t)
	{
		switch (t)
		{
		case UCDataType::UnsignedByte: return "unsignedByte";
		case UCDataType::UnsignedShort: return "unsignedShort";
		case UCDataType::UnsignedInt: return "unsignedInt";
		case UCDataType::SignedInt: return "int";
		case UCDataType::Float: return "float";
		case UCDataType::String: return "string";
		case UCDataType::HexBinary: return "hexBinary";
		case UCDataType::ComplexType: return "complex";
		default: return nullptr;
		}
	}

	static UCDataType DataTypeFromXmlName(std::string_view name)
	{
		for (uint32 i = 1; i <= 8; i++)
		{
			const char* n = DataTypeToXmlName((UCDataType)i);
			if (n && boost::iequals(name, n))
				return (UCDataType)i;
		}
		return UCDataType::Undefined;
	}

	static UCDataType DataTypeFromSize(uint32 size)
	{
		if (size == 1) return UCDataType::UnsignedByte;
		if (size == 2) return UCDataType::UnsignedShort;
		if (size == 4) return UCDataType::UnsignedInt;
		return UCDataType::Undefined;
	}

	static std::string GetItemName(UCParamStruct_t* ucParam)
	{
		return std::string(ucParam->settingName, strnlen(ucParam->settingName, sizeof(ucParam->settingName)));
	}

	// "cafe.eula_agree" -> group "cafe", path {"eula_agree"}. Components are restricted to safe characters (no path traversal)
	static bool SplitItemName(const std::string& name, std::string& groupOut, std::vector<std::string>& pathOut)
	{
		pathOut.clear();
		std::vector<std::string> parts;
		boost::split(parts, name, boost::is_any_of("."));
		if (parts.size() < 2)
			return false;
		for (auto& p : parts)
		{
			if (p.empty())
				return false;
			for (char c : p)
				if (!(isalnum((unsigned char)c) || c == '_' || c == '-'))
					return false;
		}
		groupOut = parts[0];
		pathOut.assign(parts.begin() + 1, parts.end());
		return true;
	}

	static fs::path GetGroupFilePath(const std::string& group)
	{
		return ActiveSettings::GetMlcPath("sys/config/{}.xml", group);
	}

	static bool LoadGroupFile(const fs::path& path, pugi::xml_document& doc)
	{
		std::error_code ec;
		if (!fs::exists(path, ec))
			return false;
		pugi::xml_parse_result r = doc.load_file(path.c_str(), pugi::parse_default | pugi::parse_declaration);
		if (!r)
		{
			cemuLog_log(LogType::Force, "UC: Failed to parse {}: {}", _pathToUtf8(path), r.description());
			return false;
		}
		return true;
	}

	static bool SaveGroupFile(const fs::path& path, pugi::xml_document& doc)
	{
		if (!SetupSandbox::GuardWrite(path, "UC config"))
			return false;
		std::error_code ec;
		fs::create_directories(path.parent_path(), ec);
		fs::path tmpPath = path;
		tmpPath += ".tmp";
		if (!doc.save_file(tmpPath.c_str(), "  ", pugi::format_default, pugi::encoding_utf8))
		{
			cemuLog_log(LogType::Force, "UC: Failed to write {}", _pathToUtf8(tmpPath));
			return false;
		}
		fs::rename(tmpPath, path, ec);
		if (ec)
		{
			cemuLog_log(LogType::Force, "UC: Failed to replace {}: {}", _pathToUtf8(path), ec.message());
			fs::remove(tmpPath, ec);
			return false;
		}
		return true;
	}

	static bool ParseInteger(const char* text, sint64& valueOut)
	{
		std::string_view sv(text);
		while (!sv.empty() && isspace((unsigned char)sv.front())) sv.remove_prefix(1);
		while (!sv.empty() && isspace((unsigned char)sv.back())) sv.remove_suffix(1);
		if (sv.empty())
			return false;
		std::string s(sv);
		char* end = nullptr;
		if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
			valueOut = (sint64)strtoull(s.c_str() + 2, &end, 16);
		else
			valueOut = strtoll(s.c_str(), &end, 10);
		return end && *end == '\0';
	}

	// converts the guest value of an item to its XML text representation
	static bool GuestValueToText(UCDataType type, MPTR dataPtr, uint32 dataSize, std::string& textOut)
	{
		if (dataPtr == MPTR_NULL)
			return false;
		switch (type)
		{
		case UCDataType::UnsignedByte: textOut = fmt::format("{}", memory_readU8(dataPtr)); return true;
		case UCDataType::UnsignedShort: textOut = fmt::format("{}", memory_readU16(dataPtr)); return true;
		case UCDataType::UnsignedInt: textOut = fmt::format("{}", memory_readU32(dataPtr)); return true;
		case UCDataType::SignedInt: textOut = fmt::format("{}", (sint32)memory_readU32(dataPtr)); return true;
		case UCDataType::Float: textOut = fmt::format("{}", memory_readFloat(dataPtr)); return true;
		case UCDataType::String:
		{
			const char* str = (const char*)memory_getPointerFromVirtualOffset(dataPtr);
			textOut.assign(str, strnlen(str, dataSize));
			return true;
		}
		case UCDataType::HexBinary:
		{
			const uint8* bin = memory_getPointerFromVirtualOffset(dataPtr);
			textOut.clear();
			for (uint32 i = 0; i < dataSize; i++)
				textOut.append(fmt::format("{:02x}", bin[i]));
			return true;
		}
		default:
			return false;
		}
	}

	// writes an XML text value into guest memory using the requested type/size
	static bool TextToGuestValue(UCDataType type, const char* text, MPTR dataPtr, uint32 dataSize)
	{
		if (dataPtr == MPTR_NULL)
			return false;
		sint64 v = 0;
		switch (type)
		{
		case UCDataType::UnsignedByte:
			if (!ParseInteger(text, v)) return false;
			memory_writeU8(dataPtr, (uint8)v);
			return true;
		case UCDataType::UnsignedShort:
			if (!ParseInteger(text, v)) return false;
			memory_writeU16(dataPtr, (uint16)v);
			return true;
		case UCDataType::UnsignedInt:
		case UCDataType::SignedInt:
			if (!ParseInteger(text, v)) return false;
			memory_writeU32(dataPtr, (uint32)v);
			return true;
		case UCDataType::Float:
			memory_writeFloat(dataPtr, (float)atof(text));
			return true;
		case UCDataType::String:
		{
			if (dataSize == 0) return false;
			char* out = (char*)memory_getPointerFromVirtualOffset(dataPtr);
			size_t len = std::min<size_t>(strlen(text), dataSize - 1);
			memcpy(out, text, len);
			out[len] = '\0';
			return true;
		}
		case UCDataType::HexBinary:
		{
			uint8* out = memory_getPointerFromVirtualOffset(dataPtr);
			memset(out, 0, dataSize);
			size_t textLen = strlen(text);
			for (uint32 i = 0; i < dataSize && (i * 2 + 1) < textLen; i++)
			{
				char byteStr[3] = { text[i * 2], text[i * 2 + 1], 0 };
				out[i] = (uint8)strtoul(byteStr, nullptr, 16);
			}
			return true;
		}
		default:
			return false;
		}
	}

	static pugi::xml_node FindItemNode(pugi::xml_document& doc, const std::string& group, const std::vector<std::string>& path)
	{
		pugi::xml_node node = doc.child(group.c_str());
		for (auto& p : path)
		{
			if (!node)
				break;
			node = node.child(p.c_str());
		}
		return node;
	}

	// these items are controlled by Cemu settings / Cemu's account system instead of the config files
	static bool IsCemuManagedItem(const std::string& name)
	{
		// cafe.cntry_reg is read from the config files first (if the menu saved one) and otherwise derived from the account/region
		return boost::iequals(name, "cafe.language") || boost::iequals(name, "s_acct01.uuid");
	}

	static void SetItemError(UCParamStruct_t* ucParam, uint32 error)
	{
		ucParam->ukn3 = _swapEndianU32(error);
	}

	void ReadItem(UCParamStruct_t* ucParam)
	{
		std::unique_lock _l(s_ucMutex);
		std::string name = GetItemName(ucParam);
		UCDataType reqType = (UCDataType)_swapEndianU32(ucParam->ukn2);
		uint32 dataSize = _swapEndianU32(ucParam->ukn4_size);
		MPTR dataPtr = _swapEndianU32(ucParam->resultPtr);
		if (!IsCemuManagedItem(name))
		{
			std::string group;
			std::vector<std::string> path;
			if (SplitItemName(name, group, path))
			{
				fs::path filePath = GetGroupFilePath(group);
				pugi::xml_document doc;
				if (LoadGroupFile(filePath, doc))
				{
					pugi::xml_node node = FindItemNode(doc, group, path);
					if (node)
					{
						UCDataType type = reqType;
						if (type == UCDataType::Undefined)
							type = DataTypeFromXmlName(node.attribute("type").as_string());
						if (type == UCDataType::Undefined)
							type = DataTypeFromSize(dataSize);
						const char* text = node.text().as_string();
						if (TextToGuestValue(type, text, dataPtr, dataSize))
						{
							SetItemError(ucParam, 0);
							cemuLog_log(LogType::Force, "UC read {} = \"{}\" (type {}, size {}) from {}", name, text, (uint32)type, dataSize, _pathToUtf8(filePath));
							return;
						}
						cemuLog_log(LogType::Force, "UC read {}: cannot convert \"{}\" to type {} size {} ({}), using default", name, text, (uint32)type, dataSize, _pathToUtf8(filePath));
					}
				}
			}
		}
		// Cemu-managed item, or not present in the console config files
		bool handled = _UCReadSysConfigDefault(ucParam);
		std::string valueText = "?";
		UCDataType logType = reqType != UCDataType::Undefined ? reqType : DataTypeFromSize(dataSize);
		if (handled)
		{
			GuestValueToText(logType, dataPtr, dataSize, valueText);
			SetItemError(ucParam, 0);
		}
		cemuLog_log(LogType::Force, "UC read {} = \"{}\" (type {}, size {}) {}", name, valueText, (uint32)reqType, dataSize,
					!handled ? "NOT FOUND (not in config files, no default)" : (IsCemuManagedItem(name) ? "from Cemu settings" : "Cemu default (not in config files)"));
	}

	void WriteItem(UCParamStruct_t* ucParam)
	{
		std::unique_lock _l(s_ucMutex);
		std::string name = GetItemName(ucParam);
		UCDataType type = (UCDataType)_swapEndianU32(ucParam->ukn2);
		uint32 dataSize = _swapEndianU32(ucParam->ukn4_size);
		MPTR dataPtr = _swapEndianU32(ucParam->resultPtr);
		std::string group;
		std::vector<std::string> path;
		if (!SplitItemName(name, group, path))
		{
			cemuLog_log(LogType::Force, "UC write {}: invalid item name, ignored", name);
			return;
		}
		fs::path filePath = GetGroupFilePath(group);
		pugi::xml_document doc;
		LoadGroupFile(filePath, doc);
		// find or create the item element
		pugi::xml_node node = doc.child(group.c_str());
		if (!node)
			node = doc.append_child(group.c_str());
		for (auto& p : path)
		{
			pugi::xml_node child = node.child(p.c_str());
			if (!child)
			{
				child = node.append_child(p.c_str());
				if (&p != &path.back())
					child.append_attribute("type") = "complex";
			}
			node = child;
		}
		if (type == UCDataType::Undefined)
			type = DataTypeFromXmlName(node.attribute("type").as_string());
		if (type == UCDataType::Undefined)
			type = DataTypeFromSize(dataSize);
		std::string valueText;
		if (!GuestValueToText(type, dataPtr, dataSize, valueText))
		{
			cemuLog_log(LogType::Force, "UC write {}: unsupported type {} size {}, ignored", name, (uint32)type, dataSize);
			return;
		}
		node.text().set(valueText.c_str());
		if (const char* typeName = DataTypeToXmlName(type))
		{
			if (!node.attribute("type"))
				node.append_attribute("type");
			node.attribute("type") = typeName;
		}
		if (!node.attribute("length"))
			node.append_attribute("length");
		node.attribute("length") = dataSize;
		bool saved = SaveGroupFile(filePath, doc);
		if (saved)
			SetItemError(ucParam, 0);
		cemuLog_log(LogType::Force, "UC write {} = \"{}\" (type {}, size {}) -> {}{}", name, valueText, (uint32)type, dataSize, _pathToUtf8(filePath), saved ? "" : " FAILED");
	}
}

void coreinitExport_UCReadSysConfig(PPCInterpreter_t* hCPU)
{
	// r3 = UC handle, r4 = number of items, r5 = UCParamStruct_t*
	UCParamStruct_t* ucParamBase = (UCParamStruct_t*)memory_getPointerFromVirtualOffset(hCPU->gpr[5]);
	uint32 ucParamCount = hCPU->gpr[4];
	for (uint32 i = 0; i < ucParamCount; i++)
		uc::ReadItem(ucParamBase + i);
	osLib_returnFromFunction(hCPU, 0); // 0 -> success
}

void coreinitExport_UCWriteSysConfig(PPCInterpreter_t* hCPU)
{
	// r3 = UC handle, r4 = number of items, r5 = UCParamStruct_t*
	UCParamStruct_t* ucParamBase = (UCParamStruct_t*)memory_getPointerFromVirtualOffset(hCPU->gpr[5]);
	uint32 ucParamCount = hCPU->gpr[4];
	for (uint32 i = 0; i < ucParamCount; i++)
		uc::WriteItem(ucParamBase + i);
	osLib_returnFromFunction(hCPU, 0); // 0 -> success
}

void coreinitExport_UCOpen(PPCInterpreter_t* hCPU)
{
	static std::atomic<sint32> s_ucHandle = 0;
	sint32 handle = ++s_ucHandle;
	cemuLog_logDebug(LogType::Force, "UCOpen() -> {}", handle);
	osLib_returnFromFunction(hCPU, handle);
}

void coreinitExport_UCClose(PPCInterpreter_t* hCPU)
{
	osLib_returnFromFunction(hCPU, 0);
}
