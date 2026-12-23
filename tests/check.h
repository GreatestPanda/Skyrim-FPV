#pragma once
// The smallest possible test framework.

#include <cstdio>
#include <cstdlib>

inline int g_failures = 0;

#define CHECK(cond, ...)                                 \
	do {                                                 \
		const bool passed_ = static_cast<bool>(cond);    \
		std::printf(passed_ ? "ok:   " : "FAIL: ");      \
		std::printf(__VA_ARGS__);                        \
		std::printf("\n");                               \
		g_failures += !passed_;                          \
	} while (0)

inline int Finish()
{
	std::printf("\n%s (%d failure%s)\n", g_failures ? "FAILED" : "ALL PASSED", g_failures, g_failures == 1 ? "" : "s");
	return g_failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
