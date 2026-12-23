#pragma once
// The mod's log, kept in memory by the test.
#include <format>
#include <string>
#include <vector>

namespace SKSE::log
{
	inline std::vector<std::string> lines;
	inline void Add(const char* a_level, const std::string& a_text) { lines.push_back(std::string(a_level) + a_text); }
	template <class... Args>
	void info(std::format_string<Args...> a_text, Args&&... a_args) { Add("", std::format(a_text, std::forward<Args>(a_args)...)); }
	template <class... Args>
	void warn(std::format_string<Args...> a_text, Args&&... a_args) { Add("WARN ", std::format(a_text, std::forward<Args>(a_args)...)); }
	template <class... Args>
	void error(std::format_string<Args...> a_text, Args&&... a_args) { Add("ERROR ", std::format(a_text, std::forward<Args>(a_args)...)); }
}
