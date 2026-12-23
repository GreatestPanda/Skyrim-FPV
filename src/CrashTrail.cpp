#include "CrashTrail.h"

#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <cstdio>

namespace sf::crash
{
	namespace
	{
		char g_file[MAX_PATH * 2]{};
		char g_build[64]{};
		std::atomic<const char*> g_doing{ "" };
		std::atomic<DWORD> g_thread{ 0 };
		std::atomic<int> g_written{ 0 };

		void WriteAddress(std::FILE* a_out, const void* a_address)
		{
			HMODULE module = nullptr;
			char name[MAX_PATH]{};
			if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
					static_cast<LPCSTR>(a_address), &module) && module) {
				GetModuleFileNameA(module, name, MAX_PATH - 1);
				const char* base = name;
				for (const char* p = name; *p; ++p)
					if (*p == '\\' || *p == '/')
						base = p + 1;
				std::fprintf(a_out, "%s+%llX", base,
					static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(a_address) - reinterpret_cast<std::uintptr_t>(module)));
			} else {
				std::fprintf(a_out, "%p", a_address);
			}
		}

		LONG CALLBACK OnException(EXCEPTION_POINTERS* a_info)
		{
			const auto* record = a_info ? a_info->ExceptionRecord : nullptr;
			// Some access violations are caught and handled by the game or the driver; keep only the first few.
			constexpr int kMaxReports = 4;
			if (!record || record->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || g_written.fetch_add(1) >= kMaxReports)
				return EXCEPTION_CONTINUE_SEARCH;
			std::FILE* out = std::fopen(g_file, "a");
			if (!out)
				return EXCEPTION_CONTINUE_SEARCH;
			SYSTEMTIME t{};
			GetLocalTime(&t);
			const DWORD thread = GetCurrentThreadId();
			const char* doing = g_doing.load();
			std::fprintf(out, "[%04d-%02d-%02d %02d:%02d:%02d] %s: access violation at ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
				t.wSecond, g_build);
			WriteAddress(out, record->ExceptionAddress);
			std::fprintf(out, " %s %p | thread %lu%s | the mod was doing: %s\n",
				record->NumberParameters > 1 && record->ExceptionInformation[0] ? "writing" : "reading",
				record->NumberParameters > 1 ? reinterpret_cast<void*>(record->ExceptionInformation[1]) : nullptr, thread,
				thread == g_thread.load() ? " (the game's)" : "", *doing ? doing : "nothing");
			void* frames[24]{};
			const auto count = CaptureStackBackTrace(0, 24, frames, nullptr);
			for (unsigned short i = 0; i < count; ++i) {
				std::fputs(i ? " < " : "  ", out);
				WriteAddress(out, frames[i]);
			}
			std::fputs("\n", out);
			std::fclose(out);
			return EXCEPTION_CONTINUE_SEARCH;
		}
	}

	void Install(const std::string& a_file, const std::string& a_build)
	{
		std::snprintf(g_file, sizeof(g_file), "%s", a_file.c_str());
		std::snprintf(g_build, sizeof(g_build), "%s", a_build.c_str());
		AddVectoredExceptionHandler(1, OnException);
	}

	Doing::Doing(const char* a_what) :
		_before(g_doing.exchange(a_what))
	{
		g_thread = GetCurrentThreadId();
	}

	Doing::~Doing() { g_doing = _before; }
}
