#pragma once
#include "Cafe/TitleList/TitleId.h"

// "Launch Cafe OS": boots the system the way a console powers on, instead of the user picking the Wii U Menu from the
// game list. See CafeBoot.cpp for what a real console runs between power-on and the Wii U Menu and what Cemu does
namespace CafeBoot
{
	// the title a console starts at power-on: system.xml's default_title_id if it is installed, otherwise the Wii U Menu
	// of any region that is installed. nullopt if no Wii U Menu is installed
	std::optional<TitleId> FindDefaultTitle();

	struct BootResult
	{
		bool success{};
		TitleId titleId{}; // title to launch as the first foreground title
		std::string error; // shown to the user when success is false
	};

	// runs the startup steps (currently: config checks and a boot survey written to log.txt) and returns the title to
	// launch. Call from the UI thread before launching; nothing is running yet
	BootResult PrepareBoot();
}
