#pragma once
// The settings screen in the pause menu: what is on it, what the buttons do to it, and where everything goes.
// Pure C++ with no game or Windows dependencies so it can be unit-tested on any platform.

#include "Config.h"
#include "Controls.h"

#include <string>
#include <vector>

namespace sf::settings
{
	enum class Key { kUp, kDown, kLeft, kRight, kAccept, kLastPage, kNextPage, kReset, kResetPage };

	// What is next to the list.
	enum class Panel { kNone, kRates, kCamera, kThrottle, kRadio };
	enum class Kind { kNumber, kSwitch, kChoice, kAction };

	struct Row
	{
		Kind kind{ Kind::kNumber };
		std::string heading, headingValue;  // starts a group, if not empty
		std::string name, value, hint;
		float fraction{ 0 };    // numbers: how far along the bar
		float usual{ 0 };       // ...and where the default is
		bool on{ false };       // switches and actions
		bool changed{ false };  // not the default
	};

	// Everything there is to draw.
	struct View
	{
		bool open{ false };  // or just the line in the pause menu that says how to open it
		bool pad{ true };    // which buttons to name: a gamepad's or the keyboard's
		std::vector<std::string> pages;
		int page{ 0 };
		std::vector<Row> rows;
		int selected{ 0 };
		std::string notice;  // instead of the hint
		Panel panel{ Panel::kNone };
		int axis{ 0 };       // rates: 0 roll, 1 pitch, 2 yaw
		FlightParams flight{};
		// Radio: what it's sending right now
		std::string radio;  // its name, or empty if there is none
		bool live{ false };
		Controls controls{};
		// The mouse, in pixels, once it has moved
		bool cursor{ false };
		float cursorX{ 0 }, cursorY{ 0 };
	};

	// A line of the INI.
	struct Change
	{
		std::string section, key, value;
	};

	class Screen
	{
	public:
		// a_config is changed directly, so every change counts at once.
		void Open(Config& a_config);
		bool Press(Key a_key, int a_times = 1);  // true if a setting changed
		bool GoTo(int a_page);
		void Select(int a_row);
		bool SetFraction(int a_row, float a_fraction);  // a click on its bar
		void Fill(View& a_view) const;
		// What has changed since this was last asked, or since Open().
		std::vector<Change> TakeChanges();

	private:
		Config* _config{ nullptr };
		Config _saved{};
		int _page{ 0 };
		std::vector<int> _selected;  // on each page
		bool _sure{ false };  // asked once to reset the page
	};

	// How many times a button that's kept down counts between two moments, in seconds since it went down.
	// a_fast: for values, which have further to go.
	int Repeats(float a_before, float a_now, bool a_fast);

	// ---------------- where everything goes ----------------
	struct Rect
	{
		float x{ 0 }, y{ 0 }, w{ 0 }, h{ 0 };
		bool Has(float a_x, float a_y) const { return a_x >= x && a_x < x + w && a_y >= y && a_y < y + h; }
		float Right() const { return x + w; }
		float Bottom() const { return y + h; }
	};
	struct Layout
	{
		float scale{ 1 };  // 1 on a Steam Deck
		Rect all, tabs, list, panel, hint, keys;
		std::vector<Rect> tab, row, bar;
		std::vector<float> heading;  // the top of the heading above a row, or below 0
		bool more{ false };          // the list doesn't fit: rows outside `list` are hidden
	};
	Layout Place(const View& a_view, float a_width, float a_height);
}
