#pragma once
// Writes down where a crash happened, next to the mod's log, so a crash in the field can be traced.
// Std-only header.

#include <string>

namespace sf::crash
{
	// a_file: where to write. a_build: which build this is. Safe to call once at startup.
	void Install(const std::string& a_file, const std::string& a_build);
	// Asks again to be told about the exception that ends the game: others may have asked since.
	void Rearm();
	// A line of our own in the same file.
	void Note(const char* a_text);
	// How much memory the game uses and what is left, in GB. For the log.
	struct Memory
	{
		double game{ 0 }, left{ 0 }, all{ 0 };
	};
	Memory MemoryNow();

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
