#include "CrashTrail.h"

#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <Windows.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>

namespace sf::crash
{
	namespace
	{
		// Exceptions are common: the game, the driver and Wine catch plenty of their own. So each place is
		// written down once, and the one that nobody catches is marked as the end of the game.
		constexpr int kMaxPlaces = 24, kMaxFrames = 32;

		char g_file[MAX_PATH * 2]{};
		char g_build[64]{};
		ULONGLONG g_started{ 0 };
		std::atomic<const char*> g_doing{ "" };
		std::atomic<DWORD> g_thread{ 0 };
		std::atomic<void*> g_places[kMaxPlaces]{};
		std::atomic<int> g_known{ 0 };
		std::atomic<DWORD> g_busy{ 0 };  // the thread that is writing
		LPTOP_LEVEL_EXCEPTION_FILTER g_next{ nullptr };
		// The last one written down in full
		struct
		{
			void* place;
			ULONG_PTR detail;
			DWORD thread;
		} g_last{};

		// A report is put together here, not on the stack or the heap: those may be what broke.
		char g_text[16384]{};
		std::size_t g_length{ 0 };

		void Add(const char* a_format, ...)
		{
			va_list args;
			va_start(args, a_format);
			const int n = std::vsnprintf(g_text + g_length, sizeof(g_text) - g_length, a_format, args);
			va_end(args);
			if (n > 0)
				g_length = std::min(g_length + static_cast<std::size_t>(n), sizeof(g_text) - 1);
		}

		void Write()
		{
			const HANDLE file = CreateFileA(g_file, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (file != INVALID_HANDLE_VALUE) {
				DWORD written = 0;
				WriteFile(file, g_text, static_cast<DWORD>(g_length), &written, nullptr);
				CloseHandle(file);
			}
			g_length = 0;
		}

		const char* FileName(const char* a_path)
		{
			const char* name = a_path;
			for (const char* p = a_path; *p; ++p)
				if (*p == '\\' || *p == '/')
					name = p + 1;
			return name;
		}

		HMODULE ModuleAt(std::uintptr_t a_address)
		{
			HMODULE module = nullptr;
			constexpr DWORD kFlags = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT;
			return GetModuleHandleExA(kFlags, reinterpret_cast<LPCSTR>(a_address), &module) ? module : nullptr;
		}

		// "SkyrimSE.exe+757090", or the bare address if it isn't in any file.
		void AddAddress(std::uintptr_t a_address)
		{
			static char path[MAX_PATH]{};
			const auto module = ModuleAt(a_address);
			if (module && GetModuleFileNameA(module, path, MAX_PATH - 1))
				Add("%s+%llX", FileName(path), static_cast<unsigned long long>(a_address - reinterpret_cast<std::uintptr_t>(module)));
			else
				Add("%llX", static_cast<unsigned long long>(a_address));
		}

		bool Readable(std::uintptr_t a_address)
		{
			MEMORY_BASIC_INFORMATION info{};
			return a_address % 8 == 0 && VirtualQuery(reinterpret_cast<const void*>(a_address), &info, sizeof(info)) && info.State == MEM_COMMIT &&
			       !(info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) && a_address + 8 <= reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
		}

		// Who called whom, from the registers as they were at the time.
		void AddCallers(const CONTEXT& a_at)
		{
			static CONTEXT at;
			at = a_at;
			Add("  called from:");
			for (int i = 0; i < kMaxFrames && at.Rip; ++i) {
				Add(i ? " < " : " ");
				AddAddress(at.Rip);
				DWORD64 base = 0;
				if (const auto function = RtlLookupFunctionEntry(at.Rip, &base, nullptr)) {
					void* handler = nullptr;
					DWORD64 frame = 0;
					RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, at.Rip, function, &at, &handler, &frame, nullptr);
				} else {  // keeps nothing on the stack but the way back, or a jump to nowhere
					if (!Readable(at.Rsp))
						break;
					at.Rip = *reinterpret_cast<const DWORD64*>(at.Rsp);
					at.Rsp += 8;
				}
			}
			Add("\r\n");
		}

		// The registers. One that points to an object of the game says what kind it is: the first thing in it is
		// the address of its class table.
		void AddRegisters(const CONTEXT& c)
		{
			const struct
			{
				const char* name;
				DWORD64 value;
			} all[] = { { "rax", c.Rax }, { "rbx", c.Rbx }, { "rcx", c.Rcx }, { "rdx", c.Rdx }, { "rsi", c.Rsi }, { "rdi", c.Rdi }, { "rbp", c.Rbp },
				{ "r8", c.R8 }, { "r9", c.R9 }, { "r10", c.R10 }, { "r11", c.R11 }, { "r12", c.R12 }, { "r13", c.R13 }, { "r14", c.R14 }, { "r15", c.R15 } };
			Add("  registers:");
			for (const auto& r : all) {
				Add(" %s=%llX", r.name, static_cast<unsigned long long>(r.value));
				if (!Readable(r.value))
					continue;
				const auto first = *reinterpret_cast<const std::uintptr_t*>(r.value);
				if (first && ModuleAt(first)) {
					Add("(");
					AddAddress(first);
					Add(")");
				}
			}
			Add("\r\n");
		}

		const char* NameOf(DWORD a_code)
		{
			switch (a_code) {
			case EXCEPTION_ACCESS_VIOLATION:
				return "access violation";
			case EXCEPTION_IN_PAGE_ERROR:
				return "couldn't load a page";
			case EXCEPTION_STACK_OVERFLOW:
				return "stack overflow";
			case EXCEPTION_ILLEGAL_INSTRUCTION:
				return "illegal instruction";
			case EXCEPTION_PRIV_INSTRUCTION:
				return "forbidden instruction";
			case EXCEPTION_INT_DIVIDE_BY_ZERO:
				return "division by zero";
			case 0xC0000374:
				return "broken heap";
			case 0xC0000409:
				return "stopped itself";
			case 0xE06D7363:
				return "C++ exception";
			default:
				return nullptr;
			}
		}

		void Report(const EXCEPTION_POINTERS& a_info, bool a_theEnd)
		{
			const auto& record = *a_info.ExceptionRecord;
			SYSTEMTIME t{};
			GetLocalTime(&t);
			const auto up = (GetTickCount64() - g_started) / 1000;
			const DWORD thread = GetCurrentThreadId();
			const char* doing = g_doing.load();
			const char* name = NameOf(record.ExceptionCode);
			Add("[%04d-%02d-%02d %02d:%02d:%02d] %s: %s%s (%08lX) at ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, g_build,
				a_theEnd ? "THE GAME ENDED HERE. " : "", name ? name : "exception", static_cast<unsigned long>(record.ExceptionCode));
			AddAddress(reinterpret_cast<std::uintptr_t>(record.ExceptionAddress));
			if (record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record.NumberParameters > 1)
				Add(" %s %llX", record.ExceptionInformation[0] == 1 ? "writing" : record.ExceptionInformation[0] == 8 ? "running" : "reading",
					static_cast<unsigned long long>(record.ExceptionInformation[1]));
			const auto memory = MemoryNow();
			Add("\r\n  after %llu min %llu s | thread %lu%s | the mod was doing: %s | memory: game %.1f GB, %.1f of %.1f GB left\r\n", up / 60, up % 60,
				static_cast<unsigned long>(thread), thread == g_thread.load() ? " (the game's)" : "", *doing ? doing : "nothing", memory.game, memory.left, memory.all);
			Write();  // what comes next reads memory that may be broken too
			if (record.ExceptionCode == EXCEPTION_STACK_OVERFLOW || !a_info.ContextRecord)
				return;
			const auto detail = record.NumberParameters > 1 ? record.ExceptionInformation[1] : 0;
			if (g_last.place == record.ExceptionAddress && g_last.detail == detail && g_last.thread == thread)
				return;  // nobody caught the one just above
			g_last = { record.ExceptionAddress, detail, thread };
			AddCallers(*a_info.ContextRecord);
			Write();
			AddRegisters(*a_info.ContextRecord);
			Write();
		}

		// True for whoever may write now. Never twice on one thread: the report itself can fail.
		class Turn
		{
		public:
			Turn()
			{
				DWORD nobody = 0;
				mine = g_busy.compare_exchange_strong(nobody, GetCurrentThreadId());
			}
			~Turn()
			{
				if (mine)
					g_busy = 0;
			}
			Turn(const Turn&) = delete;
			Turn& operator=(const Turn&) = delete;
			bool mine{ false };
		};

		// True the first time something goes wrong at this place.
		bool IsNew(void* a_place)
		{
			const int known = std::min(g_known.load(), kMaxPlaces);
			for (int i = 0; i < known; ++i)
				if (g_places[i] == a_place)
					return false;
			const int mine = g_known.fetch_add(1);
			if (mine >= kMaxPlaces)
				return false;
			g_places[mine] = a_place;
			return true;
		}

		LONG CALLBACK OnException(EXCEPTION_POINTERS* a_info)
		{
			const auto* record = a_info ? a_info->ExceptionRecord : nullptr;
			if (!record || !NameOf(record->ExceptionCode) || record->ExceptionCode == 0xE06D7363)  // C++ code catches its own
				return EXCEPTION_CONTINUE_SEARCH;
			if (const Turn turn; turn.mine && IsNew(record->ExceptionAddress))
				Report(*a_info, false);
			return EXCEPTION_CONTINUE_SEARCH;
		}

		LONG WINAPI OnTheEnd(EXCEPTION_POINTERS* a_info)
		{
			if (const Turn turn; turn.mine && a_info && a_info->ExceptionRecord)
				Report(*a_info, true);
			return g_next && g_next != OnTheEnd ? g_next(a_info) : EXCEPTION_CONTINUE_SEARCH;
		}
	}

	void Install(const std::string& a_file, const std::string& a_build)
	{
		std::snprintf(g_file, sizeof(g_file), "%s", a_file.c_str());
		std::snprintf(g_build, sizeof(g_build), "%s", a_build.c_str());
		g_started = GetTickCount64();
		AddVectoredExceptionHandler(1, OnException);
		Rearm();
	}

	void Rearm()
	{
		if (const auto before = SetUnhandledExceptionFilter(OnTheEnd); before != OnTheEnd)
			g_next = before;
	}

	void Note(const char* a_text)
	{
		const Turn turn;
		if (!turn.mine || !*g_file)
			return;
		SYSTEMTIME t{};
		GetLocalTime(&t);
		Add("[%04d-%02d-%02d %02d:%02d:%02d] %s: %s\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, g_build, a_text);
		Write();
	}

	Memory MemoryNow()
	{
		constexpr double kGB = 1024.0 * 1024.0 * 1024.0;
		Memory now;
		MEMORYSTATUSEX all{};
		all.dwLength = sizeof(all);
		if (GlobalMemoryStatusEx(&all)) {
			now.left = static_cast<double>(all.ullAvailPhys) / kGB;
			now.all = static_cast<double>(all.ullTotalPhys) / kGB;
		}
		PROCESS_MEMORY_COUNTERS game{};
		if (K32GetProcessMemoryInfo(GetCurrentProcess(), &game, sizeof(game)))
			now.game = static_cast<double>(game.WorkingSetSize) / kGB;
		return now;
	}

	Doing::Doing(const char* a_what) :
		_before(g_doing.exchange(a_what))
	{
		g_thread = GetCurrentThreadId();
	}

	Doing::~Doing() { g_doing = _before; }
}
