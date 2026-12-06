#include "Cafe/OS/common/OSCommon.h"
#include "Cafe/OS/libs/nn_common.h"

namespace nsyskbd
{
	bool IsValidChannel(uint32 channel)
	{
		return channel >= 0 && channel < 4;
	}

	uint32 KBDGetChannelStatus(uint32 channel, uint32be* status)
	{
		static bool loggedError = false;
		if (loggedError == false)
		{
			cemuLog_logDebug(LogType::Force, "KBDGetChannelStatus() placeholder");
			loggedError = true;
		}
		*status = 1; // disconnected

		return 0;
	}

#pragma pack(push, 1)
	struct KeyState
	{
		uint8be channel;
		uint8be ukn1;
		uint8be _padding[2];
		uint32be ukn4;
		uint32be ukn8;
		uint16be uknC;
	};
#pragma pack(pop)
	static_assert(sizeof(KeyState) == 0xE); // actual size might be padded to 0x10?

	uint32 KBDGetKey(uint32 channel, KeyState* keyState)
	{
		// used by MSX VC
		if(!IsValidChannel(channel) || !keyState)
		{
			cemuLog_log(LogType::APIErrors, "KBDGetKey(): Invalid parameter");
			return 0;
		}
		keyState->channel = channel;
		keyState->ukn1 = 0;
		keyState->ukn4 = 0;
		keyState->ukn8 = 0;
		keyState->uknC = 0;
		return 0;
	}

	/* KPR: key processing queue. swkbd passes every typed character through it (KPRPutChar), asks how many are ready
	   (KPRLookAhead) and takes them out (KPRGetChar). On the console it also combines dead keys and Alt codes
	   (KPRSetMode). Here characters pass through unchanged. The queue's contents are kept on the host, keyed by the
	   guest KPRQueue address, so the guest structure is never written (its layout is not documented) */

	struct KPRHostQueue
	{
		std::deque<uint16> ready;
		uint32 mode{0};
	};
	static std::mutex s_kprMutex;
	static std::unordered_map<MPTR, KPRHostQueue> s_kprQueues;
	static uint32 s_kprLogCount = 0;

	static KPRHostQueue& _KPRGetQueue(void* queue)
	{
		return s_kprQueues[MEMPTR<void>(queue).GetMPTR()];
	}

	static void _KPRLog(std::string_view msg)
	{
		// the first calls are logged so the (undocumented) signatures can be checked in a log
		if (s_kprLogCount < 32)
		{
			s_kprLogCount++;
			cemuLog_log(LogType::Force, "{}", msg);
		}
	}

	void KPRInitQueue(void* queue)
	{
		std::unique_lock _l(s_kprMutex);
		_KPRLog(fmt::format("KPRInitQueue(0x{:08x})", MEMPTR<void>(queue).GetMPTR()));
		s_kprQueues[MEMPTR<void>(queue).GetMPTR()] = {};
	}

	void KPRSetMode(void* queue, uint32 mode)
	{
		std::unique_lock _l(s_kprMutex);
		_KPRLog(fmt::format("KPRSetMode(0x{:08x}, {})", MEMPTR<void>(queue).GetMPTR(), mode));
		_KPRGetQueue(queue).mode = mode;
	}

	uint32 KPRGetMode(void* queue)
	{
		std::unique_lock _l(s_kprMutex);
		return _KPRGetQueue(queue).mode;
	}

	void KPRClearQueue(void* queue)
	{
		std::unique_lock _l(s_kprMutex);
		_KPRGetQueue(queue).ready.clear();
	}

	// returns the number of characters ready to be taken out
	uint8 KPRPutChar(void* queue, uint16 ch)
	{
		std::unique_lock _l(s_kprMutex);
		_KPRLog(fmt::format("KPRPutChar(0x{:08x}, U+{:04x})", MEMPTR<void>(queue).GetMPTR(), ch));
		auto& q = _KPRGetQueue(queue);
		if (q.ready.size() < 64)
			q.ready.push_back(ch);
		return (uint8)q.ready.size();
	}

	// takes out the next ready character, 0 if none
	uint16 KPRGetChar(void* queue)
	{
		std::unique_lock _l(s_kprMutex);
		auto& q = _KPRGetQueue(queue);
		if (q.ready.empty())
			return 0;
		uint16 ch = q.ready.front();
		q.ready.pop_front();
		return ch;
	}

	// removes the most recently added character (still being composed on the console), 0 if none
	uint16 KPRRemoveChar(void* queue)
	{
		std::unique_lock _l(s_kprMutex);
		auto& q = _KPRGetQueue(queue);
		if (q.ready.empty())
			return 0;
		uint16 ch = q.ready.back();
		q.ready.pop_back();
		return ch;
	}

	uint8 KPRLookAhead(void* queue)
	{
		std::unique_lock _l(s_kprMutex);
		return (uint8)_KPRGetQueue(queue).ready.size();
	}

	class : public COSModule
	{
		public:
		std::string_view GetName() override
		{
			return "nsyskbd";
		}

		void RPLMapped() override
		{
			cafeExportRegister("nsyskbd", KBDGetChannelStatus, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KBDGetKey, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KPRInitQueue, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KPRSetMode, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KPRGetMode, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KPRClearQueue, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KPRPutChar, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KPRGetChar, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KPRRemoveChar, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KPRLookAhead, LogType::Placeholder);
			std::unique_lock _l(s_kprMutex);
			s_kprQueues.clear(); // queues live in the title's memory
			s_kprLogCount = 0;
		};

		void RPLUnmapped() override
		{

		}
	}s_COSnsyskbdModule;

	COSModule* GetModule()
	{
		return &s_COSnsyskbdModule;
	}
}
