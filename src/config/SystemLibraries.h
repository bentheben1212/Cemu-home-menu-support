#pragma once

// Wii U system libraries that can run as the real RPL from the firmware (system libraries title 00050010-1000400A)
// instead of Cemu's HLE implementation. To add one: add an entry to g_systemLibraries. The RPL loader and the
// "System libraries" section of the settings window both use this table

enum class SystemLibraryMode : sint32
{
	Auto = 0, // the real library when it and its resource files are present, otherwise Cemu's implementation
	Native = 1, // always the real library (when the RPL is found), even without its resource files
	HLE = 2, // always Cemu's implementation
};

struct SystemLibraryInfo
{
	const char* moduleName; // RPL name without extension, e.g. "swkbd"
	const char* displayName; // shown in the settings window
	const char* description; // tooltip
	const char* envVar; // overrides the setting: auto, native or hle
	const char* resourcePath; // file the real library needs (checked in Auto mode), as an fsc path
	const char* resourceDescription; // for the log
};

inline constexpr SystemLibraryInfo g_systemLibraries[] = {
	{
		"erreula", "Error viewer (erreula)",
		"Error and message dialogs shown by games and system software.",
		"CEMU_ERREULA",
		"vol/storage_mlc01/sys/title/0005001b/10051000/content/00/erreula/erreula.pack",
		"erreula.pack from title 0005001b-10051000",
	},
	{
		"swkbd", "Software keyboard (swkbd)",
		"The on-screen keyboard used for text input.",
		"CEMU_SWKBD",
		"vol/storage_mlc01/sys/title/0005001b/1004f000/content/00/swkbd/swkbd.pack",
		"swkbd.pack from title 0005001b-1004f000",
	},
};

inline const SystemLibraryInfo* SystemLibraries_Find(std::string_view moduleName)
{
	for (const auto& lib : g_systemLibraries)
	{
		if (moduleName == lib.moduleName)
			return &lib;
	}
	return nullptr;
}

inline const char* SystemLibraryMode_ToString(SystemLibraryMode mode)
{
	switch (mode)
	{
	case SystemLibraryMode::Native:
		return "native";
	case SystemLibraryMode::HLE:
		return "hle";
	default:
		return "auto";
	}
}

inline std::optional<SystemLibraryMode> SystemLibraryMode_FromString(std::string_view s)
{
	auto eq = [](std::string_view a, std::string_view b) {
		return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return std::tolower((unsigned char)x) == std::tolower((unsigned char)y); });
	};
	if (eq(s, "auto"))
		return SystemLibraryMode::Auto;
	if (eq(s, "native"))
		return SystemLibraryMode::Native;
	if (eq(s, "hle"))
		return SystemLibraryMode::HLE;
	return std::nullopt;
}

// the environment variable override, if set to a valid value
inline std::optional<SystemLibraryMode> SystemLibraries_GetEnvOverride(const SystemLibraryInfo& lib)
{
	const char* v = getenv(lib.envVar);
	if (!v || !*v)
		return std::nullopt;
	return SystemLibraryMode_FromString(v);
}
