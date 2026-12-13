#include <signal.h>
#include <execinfo.h>
#include <string.h>
#include <string>
#include "config/CemuConfig.h"
#include "util/helpers/StringHelpers.h"
#include "ExceptionHandler.h"
#include "Cafe/HW/Espresso/PPCState.h"
#include "Cafe/HW/MMU/MMU.h"

#include "Cafe/HW/Espresso/Debugger/GDBStub.h"
#include "Cafe/HW/Espresso/Debugger/GDBBreakpoints.h"

#if BOOST_OS_LINUX
#include "ELFSymbolTable.h"

extern uint8* memory_base; // base of the emulated PowerPC address space
#endif

#if BOOST_OS_LINUX
void DemangleAndPrintBacktrace(char** backtrace, size_t size)
{
	ELFSymbolTable symTable;
	for (char** i = backtrace; i < backtrace + size; i++)
	{
		std::string_view traceLine{*i};

		// basic check to see if the backtrace line matches expected format
		size_t parenthesesOpen = traceLine.find_last_of('(');
		size_t parenthesesClose = traceLine.find_last_of(')');
		size_t offsetPlus = traceLine.find_last_of('+');
		if (!parenthesesOpen || !parenthesesClose || !offsetPlus ||
			 offsetPlus < parenthesesOpen || offsetPlus > parenthesesClose)
		{
			// fall back to default string
            CrashLog_WriteLine(traceLine);
			continue;
		}

		// attempt to resolve symbol from regular symbol table if missing from dynamic symbol table
		uint64 newOffset = -1;
		std::string_view symbolName = traceLine.substr(parenthesesOpen+1, offsetPlus-parenthesesOpen-1);
		if (symbolName.empty())
		{
			uint64 symbolOffset = StringHelpers::ToInt64(traceLine.substr(offsetPlus+1,offsetPlus+1-parenthesesClose-1));
			symbolName = symTable.OffsetToSymbol(symbolOffset, newOffset);
		}

        CrashLog_WriteLine(traceLine.substr(0, parenthesesOpen+1), false);

        CrashLog_WriteLine(boost::core::demangle(symbolName.empty() ? "" : symbolName.data()), false);

		// print relative or existing symbol offset.
        CrashLog_WriteLine("+", false);
		if (newOffset != -1)
		{
            CrashLog_WriteLine(fmt::format("0x{:x}", newOffset), false);
            CrashLog_WriteLine(traceLine.substr(parenthesesClose));
		}
		else
		{
            CrashLog_WriteLine(traceLine.substr(offsetPlus+1));
		}
	}
}
#endif

// handle signals that would dump core, print stacktrace and then dump depending on config
void handlerDumpingSignal(int sig, siginfo_t *info, void *context)
{
#if defined(ARCH_X86_64) && BOOST_OS_LINUX
	// Check for hardware breakpoints
	if (info->si_signo == SIGTRAP && info->si_code == TRAP_HWBKPT)
	{
		uint64 dr6 = _ReadDR6();
		g_gdbstub->HandleAccessException(dr6);
		return;
	}
#endif

    if(!CrashLog_Create())
        return; // give up if crashlog was already created

    char* sigName = strsignal(sig);
	if (sigName)
	{
		printf("%s!\n", sigName);
	}
	else
	{
		// should never be the case
		printf("Unknown core dumping signal!\n");
	}

	void* backtraceArray[128];
	size_t size;

	// get void*'s for all entries on the stack
	size = backtrace(backtraceArray, 128);
    // replace the deepest entry with the actual crash address
#if defined(ARCH_X86_64) && BOOST_OS_LINUX > 0
    ucontext_t *uc = (ucontext_t *)context;
    backtraceArray[0] = (void *)uc->uc_mcontext.gregs[REG_RIP];
#endif

    CrashLog_WriteLine(fmt::format("Error: signal {}:", sig));
	if ((sig == SIGSEGV || sig == SIGBUS) && info)
	{
		// translate the faulting host address to a guest address if it lies inside the emulated address space
		uintptr_t faultAddr = (uintptr_t)info->si_addr;
		uintptr_t guestBase = (uintptr_t)memory_base;
		if (memory_base && faultAddr >= guestBase && faultAddr - guestBase < 0x100000000ULL)
			CrashLog_WriteLine(fmt::format("Fault address: {} (guest address 0x{:08x})", info->si_addr, (uint32)(faultAddr - guestBase)));
		else
			CrashLog_WriteLine(fmt::format("Fault address: {} (outside guest memory)", info->si_addr));
	}
#if defined(ARCH_X86_64) && BOOST_OS_LINUX > 0
	{
		// crash in recompiled PPC code: name the PPC function and dump it, so the faulting load can be found
		extern bool PPCRecompiler_FindFunctionByHostAddress(uintptr_t hostAddr, uint32& ppcAddressOut, uint32& ppcSizeOut, uintptr_t& hostStartOut);
		ucontext_t* ucx = (ucontext_t*)context;
		uintptr_t rip = (uintptr_t)ucx->uc_mcontext.gregs[REG_RIP];
		uint32 ppcAddr = 0, ppcSize = 0;
		uintptr_t hostStart = 0;
		if (memory_base && PPCRecompiler_FindFunctionByHostAddress(rip, ppcAddr, ppcSize, hostStart))
		{
			CrashLog_WriteLine(fmt::format("Crash in recompiled PPC code: function 0x{:08x} (size 0x{:x}), host offset +0x{:x}", ppcAddr, ppcSize, rip - hostStart));
			const greg_t* g = ucx->uc_mcontext.gregs;
			CrashLog_WriteLine(fmt::format("Host registers: rax {:x} rbx {:x} rcx {:x} rdx {:x} rsi {:x} rdi {:x} rbp {:x} rsp {:x}", (uint64)g[REG_RAX], (uint64)g[REG_RBX], (uint64)g[REG_RCX], (uint64)g[REG_RDX], (uint64)g[REG_RSI], (uint64)g[REG_RDI], (uint64)g[REG_RBP], (uint64)g[REG_RSP]));
			CrashLog_WriteLine(fmt::format("Host registers: r8 {:x} r9 {:x} r10 {:x} r11 {:x} r12 {:x} r13 {:x} r14 {:x} r15 {:x}", (uint64)g[REG_R8], (uint64)g[REG_R9], (uint64)g[REG_R10], (uint64)g[REG_R11], (uint64)g[REG_R12], (uint64)g[REG_R13], (uint64)g[REG_R14], (uint64)g[REG_R15]));
			// host code bytes around the faulting instruction
			{
				std::string hostCode;
				for (sint32 i = -32; i < 16; i++)
					hostCode += fmt::format("{}{:02x}", i == 0 ? " [" : (i == 1 ? "] " : " "), ((uint8*)rip)[i]);
				CrashLog_WriteLine(fmt::format("Host code:{}", hostCode));
			}
			// callers: the recompiler keeps the PPC link register and stack pointer in host registers, so the stack is
			// walked from the guest stack pointer saved in the PPC state and from the return address candidates in r11/r12
			auto dumpPPCRange = [](const char* label, uint32 start, uint32 size) {
				for (uint32 offset = 0; offset < size; offset += 0x20)
				{
					uint32 addr = start + offset;
					if (!memory_isAddressRangeAccessible(addr, 0x20))
						break;
					std::string line = fmt::format("{} {:08x}:", label, addr);
					for (uint32 i = 0; i < 0x20; i += 4)
						line += fmt::format(" {:08x}", _swapEndianU32(*(uint32*)((uint8*)memory_base + addr + i)));
					CrashLog_WriteLine(line);
				}
			};
			uint32 lrCandidate = (uint32)g[REG_R12];
			if (lrCandidate >= 0x02000000 && lrCandidate < 0x10000000)
				dumpPPCRange("Caller", (lrCandidate & ~3u) - 0x100, 0x140);
			PPCInterpreter_t* hCPUc = PPCInterpreter_getCurrentInstance();
			if (hCPUc)
			{
				uint32 sp = hCPUc->gpr[1];
				for (sint32 frame = 0; frame < 12 && sp != 0 && memory_isAddressRangeAccessible(sp, 8); frame++)
				{
					uint32 backChain = _swapEndianU32(*(uint32*)((uint8*)memory_base + sp));
					if (backChain == 0 || !memory_isAddressRangeAccessible(backChain + 4, 4))
						break;
					uint32 ret = _swapEndianU32(*(uint32*)((uint8*)memory_base + backChain + 4));
					CrashLog_WriteLine(fmt::format("PPC frame {}: sp {:08x} return address {:08x}", frame, backChain, ret));
					if (ret >= 0x02000000 && ret < 0x10000000)
						dumpPPCRange(fmt::format("Frame{}", frame).c_str(), (ret & ~3u) - 0x60, 0x80);
					sp = backChain;
				}
			}
			uint32 dumpSize = std::min<uint32>(ppcSize, 0x1000);
			for (uint32 offset = 0; offset < dumpSize; offset += 0x20)
			{
				std::string line = fmt::format("PPC {:08x}:", ppcAddr + offset);
				for (uint32 i = 0; i < 0x20 && offset + i < dumpSize; i += 4)
					line += fmt::format(" {:08x}", _swapEndianU32(*(uint32*)((uint8*)memory_base + ppcAddr + offset + i)));
				CrashLog_WriteLine(line);
			}
		}
	}
#endif

#if BOOST_OS_LINUX
	char** symbol_trace = backtrace_symbols(backtraceArray, size);

	if (symbol_trace)
	{
        DemangleAndPrintBacktrace(symbol_trace, size);
		free(symbol_trace);
	}
	else
	{
        CrashLog_WriteLine("Failed to read backtrace");
	}
#else
	backtrace_symbols_fd(backtraceArray, size, STDERR_FILENO);
#endif

    std::cerr << fmt::format("\nStacktrace and additional info written to:") << std::endl;
    std::cerr << cemuLog_GetLogFilePath().generic_string() << std::endl;

    CrashLog_SetOutputChannels(false, true);
    ExceptionHandler_LogGeneralInfo();
    CrashLog_SetOutputChannels(true, true);

	if (GetConfig().crash_dump == CrashDump::Enabled)
	{
		// reset signal handler to default and re-raise signal to dump core
		signal(sig, SIG_DFL);
		raise(sig);
		return;
	}
	// exit process ignoring all issues
	_Exit(1);
}

void handler_SIGINT(int sig)
{
	/*
	 * Received when pressing CTRL + C in a console
	 * Ideally should be exiting cleanly after saving settings but currently
	 * there's no clean exit pathway (at least on linux) and exiting the app
	 * by any mean ends up with a SIGABRT from the standard library destroying
	 * threads.
	 */
	_Exit(0);
}

void ExceptionHandler_Init()
{
	struct sigaction action;
	action.sa_flags = 0;
	sigfillset(&action.sa_mask); // don't allow signals to be interrupted

	action.sa_handler = handler_SIGINT;
	sigaction(SIGINT, &action, nullptr);
	sigaction(SIGTERM, &action, nullptr);

    action.sa_flags = SA_SIGINFO;
    action.sa_handler = nullptr;
	action.sa_sigaction = handlerDumpingSignal;
	sigaction(SIGABRT, &action, nullptr);
	sigaction(SIGBUS, &action, nullptr);
	sigaction(SIGFPE, &action, nullptr);
	sigaction(SIGILL, &action, nullptr);
	sigaction(SIGIOT, &action, nullptr);
	sigaction(SIGQUIT, &action, nullptr);
	sigaction(SIGSEGV, &action, nullptr);
	sigaction(SIGSYS, &action, nullptr);
	sigaction(SIGTRAP, &action, nullptr);
}
