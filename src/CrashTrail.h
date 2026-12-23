#pragma once
// Writes down where a crash happened, next to the mod's log, so a crash in the field can be traced.
// Std-only header.

#include <string>

namespace sf::crash
{
	// a_file: where to write. Safe to call once at startup.
	void Install(const std::string& a_file);
	// What the mod is doing on the game thread right now (string literals only), "" when it's done.
	void Step(const char* a_step);
}
