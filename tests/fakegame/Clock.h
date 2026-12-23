#pragma once
// Include before anything else (-include): gives the mod a clock the test controls.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <format>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <random>
#include <shared_mutex>
#include <string>
#include <thread>

namespace std::chrono
{
	struct test_clock
	{
		using duration = nanoseconds;
		using rep = duration::rep;
		using period = duration::period;
		using time_point = chrono::time_point<test_clock>;
		static constexpr bool is_steady = true;
		static inline duration elapsed{ seconds(1000) };
		static time_point now()
		{
			elapsed += nanoseconds(200);  // so that waiting for a deadline ends
			return time_point(elapsed);
		}
	};
}
#define steady_clock test_clock
