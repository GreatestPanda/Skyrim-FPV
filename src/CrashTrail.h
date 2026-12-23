#pragma once
// Writes down where a crash happened, next to the mod's log, so a crash in the field can be traced.
// Std-only header.

#include <string>

namespace sf::crash
{
	// a_file: where to write. a_build: which build this is. Safe to call once at startup.
	void Install(const std::string& a_file, const std::string& a_build);

	// Says what the mod is doing on the game's thread, for as long as it exists. String literals only. They nest.
	class Doing
	{
	public:
		explicit Doing(const char* a_what);
		~Doing();
		Doing(const Doing&) = delete;
		Doing& operator=(const Doing&) = delete;

	private:
		const char* _before;
	};
}
