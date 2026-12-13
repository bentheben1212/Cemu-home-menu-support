#include "Cafe/OS/RPL/COSModule.h"

namespace sysapp
{
	COSModule* GetModule();
	// switches to the installed applet with the given PFID (e.g. 9 = Miiverse), like SYSSwitchTo. Returns 0 on success
	uint32 SwitchToPFID(sint32 pfid, const char* funcName);
	// installed Wii U Menu title for the platform region (or another region as fallback), 0 if none
	uint64 GetWiiUMenuTitleId();
	bool HasPendingMiiStudioRequest(); // Mii Maker was launched with a request (e.g. Edit Mii) that is not finished
	// installed User Settings title (00050010-10049x00) for the platform region (or another region), 0 if none
	uint64 GetUserSettingsTitleId();
	// User Settings started by Cemu (account settings "Delete") gets this account slot and mode from _SYSGetAccountArgs,
	// like when the Wii U Menu opens it with _SYSLaunchAccountDirect
	void RequestUserSettingsAtStart(uint32 slot, uint32 mode);
	uint64 ResolvePFIDToTitleId(sint32 pfid); // installed applet for a PFID, 0 if none
}

uint64 _SYSGetSystemApplicationTitleId(sint32 index);