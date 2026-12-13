#include "Cafe/OS/common/OSCommon.h"
#include "Cafe/CafeProcessState.h"
#include "Cafe/OS/libs/coreinit/coreinit_FG.h"
#include <memory>

#define FG_BUCKET_AREA_FREE					0	// free area available game
#define FG_BUCKET_AREA_AUDIO_TRANSITION		1	// transition audio buffer
#define FG_BUCKET_AREA2						2	// frame storage?	TV?
#define FG_BUCKET_AREA3						3	// frame storage?	DRC?
#define FG_BUCKET_AREA4						4	// frame storage?	TV?
#define FG_BUCKET_AREA5						5	// frame storage?	DRC?
#define FG_BUCKET_AREA_SAVE					6
#define FG_BUCKET_AREA_COPY					7	// for OS copy data (clipboard and title switch parameters)

#define FG_BUCKET_AREA_FREE_SIZE			0x2800000
#define FG_BUCKET_AREA_SAVE_SIZE			0x1000
#define FG_BUCKET_AREA_COPY_SIZE			0x400000

#define FG_BUCKET_AREA_COUNT	8

void PPCInterpreter_startHLETraceLogged(std::string_view reason, uint32 durationMs, sint32 maxLines); // PPCInterpreterHLE.cpp

namespace coreinit
{
	MEMPTR<void> fgAddr = nullptr; // NULL if not in foreground
	MEMPTR<uint8> fgSaveAreaAddr = nullptr;

	struct
	{
		uint32 id;
		uint32 startOffset;
		uint32 size;
	}fgAreaEntries[FG_BUCKET_AREA_COUNT] =
	{
		{ 0, 0, 0x2800000 },
		{ 7, 0x2800000, 0x400000 },
		{ 1, 0x2C00000, 0x900000 },
		{ 2, 0x3500000, 0x3C0000 },
		{ 3, 0x38C0000, 0x1C0000 },
		{ 4, 0x3A80000, 0x3C0000 },
		{ 5, 0x3E40000, 0x1BF000 },
		{ 6, 0x3FFF000, 0x1000 }
	};

	MEMPTR<uint8> GetFGMemByArea(uint32 areaId)
	{
		if (fgAddr == nullptr)
			return nullptr;
		for (sint32 i = 0; i < FG_BUCKET_AREA_COUNT; i++)
		{
			if (fgAreaEntries[i].id == areaId)
				return MEMPTR<uint8>(fgAddr.GetPtr<uint8>() + fgAreaEntries[i].startOffset);
		}
		return nullptr;
	}


	bool OSGetForegroundBucket(MEMPTR<void>* offset, uint32be* size)
	{
		// return full size of foreground bucket area
		if (offset)
			*offset = { (MPTR)MEMORY_FGBUCKET_AREA_ADDR };
		if (size)
			*size = MEMORY_FGBUCKET_AREA_SIZE;
		// return true if in foreground
		return true;
	}

	bool OSGetForegroundBucketFreeArea(MEMPTR<void>* offset, uint32be* size)
	{
		uint8* freeAreaAddr = GetFGMemByArea(FG_BUCKET_AREA_FREE).GetPtr();
		*offset = freeAreaAddr;
		*size = FG_BUCKET_AREA_FREE_SIZE;
		// return true if in foreground
		return (fgAddr != nullptr);
	}

	void coreinitExport_OSGetForegroundBucket(PPCInterpreter_t* hCPU)
	{
		//debug_printf("OSGetForegroundBucket(0x%x,0x%x)\n", hCPU->gpr[3], hCPU->gpr[4]);
		// returns the whole FG bucket area (if the current process is in the foreground)
		ppcDefineParamMPTR(areaOutput, 0);
		ppcDefineParamMPTR(areaSize, 1);
		bool r = OSGetForegroundBucket((MEMPTR<void>*)memory_getPointerFromVirtualOffsetAllowNull(areaOutput), (uint32be*)memory_getPointerFromVirtualOffsetAllowNull(areaSize));
		osLib_returnFromFunction(hCPU, r ? 1 : 0);
	}

	// copy data (the arguments a title serializes for the next one: sys:anchor, sys:result, ...) is kept on the host
	// across a title switch and written to the copy area of the next title when it starts
	static std::vector<uint8> s_carriedCopyData;
	static bool s_hasCarriedCopyData = false;

	void __OSCarryCopyDataToNextTitle(bool carry)
	{
		s_carriedCopyData.clear();
		s_hasCarriedCopyData = false;
		if (!carry)
			return;
		uint32 size = __OSGetCopyDataSize();
		uint8* ptr = __OSGetCopyDataPtr();
		if (ptr == nullptr || size == 0 || size > FG_BUCKET_AREA_COPY_SIZE - 4)
			return;
		s_carriedCopyData.assign(ptr, ptr + size);
		s_hasCarriedCopyData = true;
		cemuLog_log(LogType::Force, "Copy data: carrying 0x{:x} bytes to the next title", size);
	}

	void InitForegroundBucket()
	{
		uint32be fgSize;
		OSGetForegroundBucket(&fgAddr, &fgSize);
		uint8* freeAreaPtr = GetFGMemByArea(FG_BUCKET_AREA_FREE).GetPtr();
		memset(freeAreaPtr, 0, FG_BUCKET_AREA_FREE_SIZE);
		uint8* saveAreaPtr = GetFGMemByArea(FG_BUCKET_AREA_SAVE).GetPtr();
		fgSaveAreaAddr = saveAreaPtr;
		if (*(uint32be*)saveAreaPtr != (uint32be)'Save')
		{
			// clear save area
			memset(saveAreaPtr, 0, FG_BUCKET_AREA_SAVE_SIZE);
			// clear copy area
			memset(GetFGMemByArea(FG_BUCKET_AREA_COPY).GetPtr(), 0, FG_BUCKET_AREA_COPY_SIZE);
			// init save area
			*(uint32be*)(saveAreaPtr + 0x00) = 'Save';
			*(uint32be*)(saveAreaPtr + 0x08) |= 0x300;
		}
		if (s_hasCarriedCopyData)
		{
			uint8* copyArea = GetFGMemByArea(FG_BUCKET_AREA_COPY).GetPtr();
			if (copyArea)
			{
				*(uint32be*)(copyArea + 0x00) = (uint32)s_carriedCopyData.size();
				memcpy(copyArea + 4, s_carriedCopyData.data(), s_carriedCopyData.size());
				cemuLog_log(LogType::Force, "Copy data: 0x{:x} bytes passed to this title", s_carriedCopyData.size());
			}
			s_carriedCopyData.clear();
			s_hasCarriedCopyData = false;
		}
	}

	void __OSClearCopyData()
	{
		uint8* fgCopyArea = GetFGMemByArea(FG_BUCKET_AREA_COPY).GetPtr();
		if (fgCopyArea)
		{
			*(uint32be*)(fgCopyArea + 0x00) = 0;
		}
	}

	uint32 __OSGetCopyDataSize()
	{
		uint8* fgCopyArea = GetFGMemByArea(FG_BUCKET_AREA_COPY).GetPtr();
		if (fgCopyArea)
		{
			return *(uint32be*)(fgCopyArea + 0x00);
		}
		return 0;
	}

	uint8* __OSGetCopyDataPtr()
	{
		uint8* fgCopyArea = GetFGMemByArea(FG_BUCKET_AREA_COPY).GetPtr();
		if (fgCopyArea)
			return fgCopyArea + 4;
		return nullptr;
	}

	bool __OSAppendCopyData(uint8* data, sint32 length)
	{
		uint8* fgCopyArea = GetFGMemByArea(FG_BUCKET_AREA_COPY).GetPtr();
		if (fgCopyArea == nullptr)
			return false;
		uint32 currentOffset = *(uint32be*)(fgCopyArea + 0x00);
		if ((currentOffset + length) > FG_BUCKET_AREA_COPY_SIZE - 4)
		{
			return false;
		}
		memcpy(fgCopyArea + currentOffset + 4, data, length);
		*(uint32be*)(fgCopyArea + 0x00) += length;
		return true;
	}

	bool __OSResizeCopyData(sint32 length)
	{
		uint8* fgCopyArea = GetFGMemByArea(FG_BUCKET_AREA_COPY).GetPtr();
		if (fgCopyArea == nullptr)
			return false;
		sint32 currentOffset = (sint32) * (uint32be*)(fgCopyArea + 0x00);
		if (length < currentOffset)
		{
			// can only make copy data smaller
			*(uint32be*)(fgCopyArea + 0x00) = length;
			return true;
		}
		return false;
	}

	// the clipboard passes data from one title to the next (e.g. the Wii U Menu to the title it switches to). It lives
	// outside the titles' memory, so it survives title switches
	static std::vector<uint8> s_clipboard;
	static std::mutex s_clipboardMutex;
	static constexpr uint32 OS_CLIPBOARD_MAX_SIZE = 0x10000;

	bool OSCopyToClipboard(const void* data, uint32 size)
	{
		cemuLog_log(LogType::Force, "OSCopyToClipboard(0x{:08x}, 0x{:x}) (LR 0x{:08x})", MEMPTR<const void>(data).GetMPTR(), size, PPCInterpreter_getCurrentInstance()->spr.LR);
		{
			// diagnostics: the Wii U Menu stops with an assertion right after this when switching users. Log the OS
			// calls that follow
			::PPCInterpreter_startHLETraceLogged("after OSCopyToClipboard", 3000, 400);
		}
		if (size > OS_CLIPBOARD_MAX_SIZE || (size != 0 && data == nullptr))
			return false;
		std::unique_lock _l(s_clipboardMutex);
		s_clipboard.assign((const uint8*)data, (const uint8*)data + size);
		return true;
	}

	bool OSCopyFromClipboard(void* data, uint32be* size)
	{
		uint32 cSize = *size;
		if (cSize == 0 && data == nullptr)
			return false;
		std::unique_lock _l(s_clipboardMutex);
		if (data == nullptr)
		{
			*size = (uint32)s_clipboard.size(); // size query
			return true;
		}
		uint32 copySize = std::min<uint32>(cSize, (uint32)s_clipboard.size());
		if (copySize)
			memcpy(data, s_clipboard.data(), copySize);
		*size = copySize;
		cemuLog_log(LogType::Force, "OSCopyFromClipboard: 0x{:x} bytes", copySize);
		return true;
	}

	void coreinitExport_OSCopyFromClipboard(PPCInterpreter_t* hCPU)
	{
		cemuLog_logDebug(LogType::Force, "OSCopyFromClipboard(0x{:x},0x{:x})", hCPU->gpr[3], hCPU->gpr[4]);
		ppcDefineParamMEMPTR(buffer, void, 0);
		ppcDefineParamMEMPTR(size, uint32be, 1);
		bool r = OSCopyFromClipboard(buffer.GetPtr(), size.GetPtr());
		osLib_returnFromFunction(hCPU, r ? 1 : 0);
	}

	void InitializeFG()
	{
		osLib_addFunction("coreinit", "OSGetForegroundBucket", coreinitExport_OSGetForegroundBucket);
		cafeExportRegister("coreinit", OSGetForegroundBucket, LogType::CoreinitMem);
		cafeExportRegister("coreinit", OSGetForegroundBucketFreeArea, LogType::CoreinitMem);
		osLib_addFunction("coreinit", "OSCopyFromClipboard", coreinitExport_OSCopyFromClipboard);
		cafeExportRegister("coreinit", OSCopyToClipboard, LogType::CoreinitMem);
	}
}

// per-process state, saved/restored when the title is suspended (see Cafe/CafeProcessState.h)
namespace coreinit
{
	CAFE_PROCESS_STATE(fgAddr);
	CAFE_PROCESS_STATE(fgSaveAreaAddr);
}
