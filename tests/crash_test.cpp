// The crash recorder, on real crashes: this program starts itself again to crash in different ways, and reads what
// was written down.
#include "CrashTrail.h"
#include "check.h"

#include <Windows.h>

#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

namespace
{
	constexpr const char* kFile = "crash_test.log";

	struct Thing
	{
		virtual ~Thing() = default;
		virtual int Value() { return number; }
		int number{ 7 };
	};
	Thing g_thing;
	Thing* volatile g_where = &g_thing;  // read every time, so it's in a register when it crashes
	volatile int g_sink = 0;

	__attribute__((noinline)) void Reads(const volatile int* a_where, Thing* a_thing) { g_sink = *a_where + a_thing->Value(); }
	__attribute__((noinline)) void Outer(const volatile int* a_where)
	{
		const sf::crash::Doing doing("landing");
		Reads(a_where, g_where);
		g_sink = g_sink + 1;
	}

	std::jmp_buf g_back;
	[[noreturn]] void Recover() { std::longjmp(g_back, 1); }
	// What the game and the driver do all the time: something goes wrong, and they carry on.
	LONG CALLBACK Catches(EXCEPTION_POINTERS* a_info)
	{
		if (a_info->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || a_info->ExceptionRecord->ExceptionInformation[1] != 0x10)
			return EXCEPTION_CONTINUE_SEARCH;
		a_info->ContextRecord->Rip = reinterpret_cast<DWORD64>(&Recover);
		a_info->ContextRecord->Rsp = (a_info->ContextRecord->Rsp & ~15ull) - 8;
		return EXCEPTION_CONTINUE_EXECUTION;
	}
	void CaughtFault()
	{
		if (!setjmp(g_back))
			Reads(reinterpret_cast<const volatile int*>(0x10), g_where);
	}

	[[noreturn]] int Crash(const std::string& a_how)
	{
		SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
		sf::crash::Install(kFile, "test123");
		AddVectoredExceptionHandler(0, Catches);
		for (int i = 0; i < 500; ++i)
			CaughtFault();
		if (a_how == "read")
			Outer(reinterpret_cast<const volatile int*>(0x40));
		if (a_how == "thread") {
			const auto other = CreateThread(nullptr, 0, [](LPVOID) -> DWORD {
				Outer(reinterpret_cast<const volatile int*>(0x40));
				return 0;
			}, nullptr, 0, nullptr);
			WaitForSingleObject(other, 10000);
		}
		if (a_how == "jump")
			reinterpret_cast<void (*)()>(0x1000)();
		if (a_how == "divide") {
			volatile int zero = 0;
			g_sink = 5 / zero;
		}
		if (a_how == "note")
			sf::crash::Note("the graphics device was lost");
		std::_Exit(0);
	}

	std::string WhatWasWritten(const char* a_self, const std::string& a_how)
	{
		std::remove(kFile);
		std::system(("\"\"" + std::string(a_self) + "\" " + a_how + "\"").c_str());
		std::ifstream in(kFile, std::ios::binary);
		std::stringstream text;
		text << in.rdbuf();
		return text.str();
	}

	int Count(const std::string& a_text, const std::string& a_what)
	{
		int n = 0;
		for (auto at = a_text.find(a_what); at != std::string::npos; at = a_text.find(a_what, at + 1))
			++n;
		return n;
	}
}

int main(int argc, char** argv)
{
	if (argc > 1)
		Crash(argv[1]);
	const auto has = [](const std::string& a_text, const char* a_what) { return a_text.find(a_what) != std::string::npos; };

	const auto quiet = WhatWasWritten(argv[0], "none");
	CHECK(Count(quiet, "access violation") == 1, "a fault someone catches 500 times is written down once");
	CHECK(!has(quiet, "ENDED"), "...and isn't called the end");

	for (const std::string how : { "read", "thread" }) {
		const auto text = WhatWasWritten(argv[0], how);
		CHECK(Count(text, "THE GAME ENDED HERE. access violation") == 1, "the crash that ends the game is marked (%s)", how.c_str());
		CHECK(has(text, "reading 40"), "...with what it did");
		CHECK(has(text, "crash_test.exe+"), "...where");
		CHECK(has(text, "the mod was doing: landing"), "...what the mod was doing");
		CHECK(has(text, "test123"), "...the build");
		CHECK(has(text, "after 0 min") && has(text, "GB left") && !has(text, "game 0.0 GB, 0.0 of 0.0"), "...how long the game had run and the memory");
		const auto calls = text.rfind("called from:");
		CHECK(calls != std::string::npos && Count(text.substr(calls, text.find('\n', calls) - calls), " < ") >= 2, "...who called it");
		const auto registers = text.rfind("registers: rax=");
		CHECK(registers != std::string::npos && Count(text.substr(registers), "(crash_test.exe+") >= 1, "...and the registers, with what kind of object they point to");
	}
	const auto jump = WhatWasWritten(argv[0], "jump");
	CHECK(has(jump, "running 1000") && has(jump, "called from: 1000 < crash_test.exe+"), "a jump to nowhere: still knows who jumped");
	CHECK(has(WhatWasWritten(argv[0], "divide"), "THE GAME ENDED HERE. division by zero"), "division by zero");
	CHECK(has(WhatWasWritten(argv[0], "note"), "test123: the graphics device was lost"), "a note of its own");
	std::remove(kFile);
	return Finish();
}
