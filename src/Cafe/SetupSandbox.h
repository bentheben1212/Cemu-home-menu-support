#pragma once

// Setup sandbox: a copy of mlc01 for testing the console's first-time setup without touching the real mlc01.
//
// The sandbox lives in the fork's own data folder (Linux: ~/.local/share/Cemu-CafeOS/setup-sandbox/):
//   mlc01/                    the copy: sys/ of the real mlc01 (system titles, sys/config) and the system saves with the
//                             accounts (usr/save/system, usr/save/00050010, usr/save/00050030). No games
//   snapshot/                 sys/config and usr/ as copied, for "reset to first-time setup"
//   sandbox.txt               where the copy came from
// Cemu runs on the sandbox when it is started with --mlc <sandbox>/mlc01 ("Start setup" restarts Cemu that way). In
// that mode every host write Cemu makes for the guest (FSA, UC config, accounts, Mii images, connection profiles)
// must stay inside the sandbox: GuardWrite refuses and logs anything else
namespace SetupSandbox
{
	// fork-specific data folder (Linux: $XDG_DATA_HOME or ~/.local/share, + /Cemu-CafeOS)
	fs::path GetForkDataPath();
	fs::path GetRoot();
	fs::path GetMlcPath();

	bool Exists();
	// the mlc01 the sandbox was copied from (sandbox.txt), empty if unknown
	fs::path GetSourcePath();

	// true if Cemu runs on the sandbox's mlc01 (decided once, after the paths are set)
	bool IsActive();
	// logs the sandbox state; call once at startup
	void LogStartup();

	// false (and a log line) if Cemu runs on the sandbox and hostPath is outside it. Always true otherwise
	bool GuardWrite(const fs::path& hostPath, std::string_view what);

	// bytes and files Create() will copy from realMlc
	struct CopyEstimate
	{
		uint64 bytes{};
		uint64 files{};
	};
	CopyEstimate EstimateCopy(const fs::path& realMlc);

	// copies sys/ and the system saves of realMlc into a new sandbox (an existing one is deleted first). progress returns false to cancel
	bool Create(const fs::path& realMlc, const std::function<bool(uint64 bytesDone, uint64 bytesTotal)>& progress, std::string& errorOut);

	// cafe.initial_launch value in the sandbox's cafe.xml, nullopt if not set
	std::optional<uint32> GetInitialLaunch();
	// restoreSnapshot: sys/config and usr/ back to the copied state. initialLaunch 0 or 1 (after the format) also
	// empties usr/ (no accounts, no saves). Then cafe.initial_launch = initialLaunch
	bool Reset(uint32 initialLaunch, bool restoreSnapshot, std::string& errorOut);
	bool Delete(std::string& errorOut);

	// while System Settings runs a setup step that deletes data (jump_to 0x66, Delete All Content), FSA removes and
	// renames are skipped and logged instead of done. Only in the sandbox; the real format comes later
	void SetFormatDryRun(bool enabled);
	bool IsFormatDryRun();

	// the format of Delete All Content, only on the sandbox (false and nothing deleted otherwise). FormatUserData
	// empties mlc01/usr except exceptions (paths relative to mlc01, e.g. usr/save/00050010/10047100) and logs every
	// file and folder it removes. DeleteConfigGroup removes sys/config/<group>.xml
	bool FormatUserData(const std::vector<fs::path>& exceptions);
	bool DeleteConfigGroup(std::string_view group);
	// files with this name in the sandbox's sys/ and usr/ (e.g. MCP's exceptions.txt)
	std::vector<fs::path> FindFilesNamed(std::string_view fileName);

	// one-shot marker: the next start on the sandbox launches Cafe OS by itself ("Start setup")
	void SetAutostart();
	bool ConsumeAutostart();
}
