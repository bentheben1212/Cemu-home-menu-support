#pragma once
#include "Cafe/TitleList/TitleId.h"

// "Launch Cafe OS": boots the system the way a console powers on, instead of the user picking the Wii U Menu from the
// game list. See CafeBoot.cpp for what a real console runs between power-on and the Wii U Menu and what Cemu does
namespace CafeBoot
{
	// the OS title: system libraries and root.rpx, the first process the kernel starts
	constexpr TitleId OS_TITLE_ID = 0x000500101000400Aull;

	// the title a console starts at power-on: system.xml's default_title_id if it is installed, otherwise the Wii U Menu
	// of any region that is installed. nullopt if no Wii U Menu is installed
	std::optional<TitleId> FindDefaultTitle();

	struct BootResult
	{
		bool success{};
		TitleId titleId{}; // title to launch as the first foreground title (the default title)
		fs::path rootRpxPath; // if set, launch this root.rpx (as title OS_TITLE_ID) instead; it starts titleId
		std::string error; // shown to the user when success is false
	};

	// runs the startup steps (currently: config checks and a boot survey written to log.txt) and returns the title to
	// launch. Call from the UI thread before launching; nothing is running yet
	BootResult PrepareBoot();

	// the default title of the current boot (set by PrepareBoot), for root's OSLaunchTitlel and the fallback
	TitleId GetBootDefaultTitle();

	// logs what the titles of first-time setup (Wii U Menu, System Settings, Mii Maker, Parental Controls) import that
	// Cemu doesn't implement, and the config items they name. Once per session; called when the menu first asks for
	// System Settings
	void SurveySetupTitles();

	// power off / restart requested by the software (IM_SetDeviceStateEx): Cemu boots Cafe OS again from root, like
	// the console's next power-on, without quitting. The UI registers the handler; RequestReboot may be called from
	// any thread and runs it at most once per boot
	void SetRebootHandler(std::function<void()> handler);
	void RequestReboot(std::string_view reason);
}
