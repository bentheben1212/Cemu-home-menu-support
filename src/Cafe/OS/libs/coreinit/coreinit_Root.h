#pragma once

// The root process (root.rpx, OS title 00050010-1000400A) started by "Launch Cafe OS". See CafeBoot.cpp
namespace coreinit
{
	void InitializeRoot(); // per title start: registers root's exports; for root, starts the HLE trace and the watchdog
	bool __OSIsRootProcess();
	bool __OSRootFallback(const char* reason); // from a PPC thread of root: start the default title instead. false if not root
	bool __OSRootStartMasterTitle(const char* source); // from a PPC thread of root: start the master title. false if not root
}
