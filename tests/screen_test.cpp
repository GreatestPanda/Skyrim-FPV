// The settings screen: every setting on it can be changed, read back, saved and put back, and everything has its place.
#include "Settings.h"
#include "check.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <string>

using namespace sf;
using namespace sf::settings;

namespace
{
	View See(const Screen& a_screen)
	{
		View v;
		v.open = true;
		a_screen.Fill(v);
		return v;
	}
	int Find(const View& v, const std::string& a_name, int a_from = 0)
	{
		for (int i = a_from; i < static_cast<int>(v.rows.size()); ++i)
			if (v.rows[static_cast<std::size_t>(i)].name == a_name)
				return i;
		return -1;
	}
}

int main(int argc, char** argv)
{
	Config c;
	Screen screen;
	screen.Open(c);
	auto v = See(screen);
	const int pages = static_cast<int>(v.pages.size());
	CHECK(pages == 5 && v.page == 0 && v.selected == 0, "it opens on the first of %d pages", pages);

	// Betaflight's numbers
	CHECK(v.rows[1].heading == "Roll" && v.rows[1].headingValue == "667\xC2\xB0/s", "the default rates turn 667 degrees a second (%s)", v.rows[1].headingValue.c_str());
	CHECK(v.rows[0].value == "Betaflight", "...and are recognized as Betaflight's (%s)", v.rows[0].value.c_str());
	screen.Press(Key::kDown);
	CHECK(screen.Press(Key::kRight), "to the right is more");
	CHECK(std::fabs(c.flight.roll.rcRate - 1.01) < 1e-9 && c.flight.pitch.rcRate == 1.0, "...by one step, at once, and only for this axis (%.3f)", c.flight.roll.rcRate);
	v = See(screen);
	CHECK(v.rows[0].value == "Your own" && v.rows[1].changed && !v.rows[2].changed, "...and then they're your own");
	auto changes = screen.TakeChanges();
	CHECK(changes.size() == 1 && changes[0].section == "Rates" && changes[0].key == "RollRcRate" && changes[0].value == "1.01", "only what changed is saved");
	CHECK(screen.TakeChanges().empty(), "...once");
	CHECK(screen.Press(Key::kReset) && c.flight.roll.rcRate == 1.0, "X puts it back");
	CHECK(!screen.Press(Key::kReset), "...and says so if there was nothing to put back");
	screen.Press(Key::kUp);
	screen.Press(Key::kRight);
	v = See(screen);
	CHECK(v.rows[0].value == "Smooth" && c.flight.yaw.superRate == 0.55 && c.flight.roll.expo == 0.20, "a set of rates changes all nine numbers");
	CHECK(screen.TakeChanges().size() == 9, "...and saves them");
	screen.Press(Key::kLeft);
	screen.Press(Key::kLeft);
	CHECK(See(screen).rows[0].value == "Racing", "the choices go round");
	c.flight.yaw.expo = 0.33;
	screen.Press(Key::kLeft);
	CHECK(See(screen).rows[0].value == "Racing", "left of your own is the last one");
	screen.Press(Key::kUp);
	CHECK(See(screen).selected == static_cast<int>(See(screen).rows.size()) - 1, "up from the first is the last");
	screen.Press(Key::kDown);
	CHECK(See(screen).selected == 0, "...and down from there the first");

	// A number from the INI that isn't on the scale
	c.flight.roll.rcRate = 1.234;
	screen.Press(Key::kDown);
	screen.Press(Key::kRight);
	CHECK(std::fabs(c.flight.roll.rcRate - 1.24) < 1e-9, "from 1.234 one step up is 1.24 (%.4f)", c.flight.roll.rcRate);
	c.flight.roll.rcRate = 1.234;
	screen.Press(Key::kLeft);
	CHECK(std::fabs(c.flight.roll.rcRate - 1.23) < 1e-9, "...and one down 1.23 (%.4f)", c.flight.roll.rcRate);
	screen.Press(Key::kRight, 10000);
	CHECK(c.flight.roll.rcRate == 3.0 && !screen.Press(Key::kRight), "it stops at the end");
	screen.Press(Key::kLeft, 10000);
	CHECK(c.flight.roll.rcRate == 0.0 && !screen.Press(Key::kLeft), "...and at the start");

	// The whole page
	CHECK(!screen.Press(Key::kResetPage) && !See(screen).notice.empty() && c.flight.roll.rcRate == 0.0, "Y asks first");
	screen.Press(Key::kDown);
	CHECK(See(screen).notice.empty() && !screen.Press(Key::kResetPage), "anything else in between, and it asks again");
	CHECK(screen.Press(Key::kResetPage) && See(screen).rows[0].value == "Betaflight" && See(screen).notice.empty(), "the second time it does it");

	// Every setting there is: to both ends, saved, and back again
	int settings = 0, broken = 0;
	std::map<std::string, std::string> usual_text;  // what is written for a setting that's put back
	c = {};
	screen.Open(c);
	for (int page = 0; page < pages; ++page) {
		screen.GoTo(page);
		const auto count = static_cast<int>(See(screen).rows.size());
		for (int row = 0; row < count; ++row) {
			screen.Select(row);
			++settings;
			const auto usual = See(screen).rows[static_cast<std::size_t>(row)];
			bool fine = !usual.changed && !usual.name.empty() && !usual.hint.empty() && !usual.value.empty() && usual.fraction >= 0 && usual.fraction <= 1;
			if (usual.kind == Kind::kNumber) {
				screen.Press(Key::kLeft, 100000);
				const auto low = See(screen).rows[static_cast<std::size_t>(row)];
				fine = fine && low.fraction == 0;
				screen.Press(Key::kRight, 100000);
				const auto high = See(screen).rows[static_cast<std::size_t>(row)];
				fine = fine && high.fraction == 1 && high.value != low.value;
				screen.SetFraction(row, 0.5f);
				fine = fine && std::fabs(See(screen).rows[static_cast<std::size_t>(row)].fraction - 0.5f) < 0.06f;
				screen.Press(Key::kRight, 3);
			} else {
				fine = screen.Press(Key::kAccept) && See(screen).rows[static_cast<std::size_t>(row)].value != usual.value && fine;
				fine = fine && !screen.SetFraction(row, 0.5f);
			}
			fine = fine && !screen.TakeChanges().empty();
			fine = screen.Press(Key::kReset) && fine;
			const auto back = See(screen).rows[static_cast<std::size_t>(row)];
			const auto saved = screen.TakeChanges();
			fine = fine && !back.changed && back.value == usual.value && !saved.empty();
			for (const auto& change : saved)
				usual_text["[" + change.section + "]" + change.key] = change.value;
			if (!fine) {
				++broken;
				std::printf("      %s / %s: %s\n", See(screen).pages[static_cast<std::size_t>(page)].c_str(), usual.name.c_str(), back.value.c_str());
			}
		}
	}
	CHECK(broken == 0, "all %d settings can be changed, saved and put back", settings);

	// They're all in the INI that comes with the mod, and a default is written the way it is there: the installers
	// would keep anything else as the player's own from then on.
	if (argc > 1) {
		std::ifstream in(argv[1]);
		std::string line, section;
		std::map<std::string, std::string> there;
		while (std::getline(in, line)) {
			line.erase(line.find_last_not_of(" \r") + 1);
			if (line.starts_with("["))
				section = line;
			else if (const auto is = line.find(" = "); is != std::string::npos && !line.starts_with(";")) {
				const auto value = line.substr(is + 3, line.find(';', is) - is - 3);
				there[section + line.substr(0, is)] = value.substr(0, value.find_last_not_of(" \t") + 1);
			}
		}
		int wrong = 0;
		for (const auto& [key, value] : usual_text)
			if (!there.contains(key) || there[key] != value) {
				++wrong;
				std::printf("      %s: \"%s\" on the screen, \"%s\" in the INI\n", key.c_str(), value.c_str(), there[key].c_str());
			}
		CHECK(wrong == 0 && usual_text.size() > 30, "...and are written like in the INI (%zu of its %zu)", usual_text.size(), there.size());
	}

	// Keeping a button down
	int slow = 0, fast = 0;
	for (float t = 0; t < 2.0f; t += 1.0f / 60.0f) {
		slow += Repeats(t, t + 1.0f / 60.0f, false);
		fast += Repeats(t, t + 1.0f / 60.0f, true);
	}
	CHECK(Repeats(0, 0.3f, true) == 0, "a short press counts once");
	CHECK(slow >= 13 && slow <= 17, "down for 2 s goes down %d rows", slow);
	CHECK(fast >= 40 && fast <= 80, "...and moves a value %d steps", fast);
	fast = 0;
	for (float t = 0; t < 4.0f; t += 1.0f / 60.0f)
		fast += Repeats(t, t + 1.0f / 60.0f, true);
	CHECK(fast >= 280, "4 s take it from one end to the other (%d steps)", fast);

	// Where everything goes, on any screen
	const float screens[][2] = { { 1280, 800 }, { 1280, 720 }, { 1920, 1080 }, { 2560, 1080 }, { 3840, 2160 }, { 1024, 768 }, { 640, 400 } };
	int wrong = 0;
	for (const auto& size : screens) {
		for (int page = 0; page < pages; ++page) {
			screen.GoTo(page);
			const int count = static_cast<int>(See(screen).rows.size());
			for (int row = 0; row < count; ++row) {
				screen.Select(row);
				v = See(screen);
				const auto l = Place(v, size[0], size[1]);
				const auto inside = [&](const Rect& r) { return r.x >= 0 && r.y >= 0 && r.Right() <= size[0] + 0.5f && r.Bottom() <= size[1] + 0.5f; };
				const auto& chosen = l.row[static_cast<std::size_t>(row)];
				bool fine = inside(l.list) && inside(l.tabs) && inside(l.hint) && inside(l.keys) && inside(l.tab.back()) && l.hint.Bottom() <= l.keys.y + 0.5f &&
				            l.list.Bottom() <= l.hint.y && chosen.y >= l.list.y - 0.5f && chosen.Bottom() <= l.list.Bottom() + 0.5f;
				if (v.panel != Panel::kNone)
					fine = fine && inside(l.panel) && l.panel.x > l.list.Right() && l.panel.w > 200.0f * l.scale;
				for (std::size_t i = 1; i < l.row.size(); ++i)
					fine = fine && l.row[i].y >= l.row[i - 1].Bottom() - 0.01f;
				wrong += !fine;
			}
		}
	}
	CHECK(wrong == 0, "nothing falls off the screen or over anything else, from 640x400 to 4K and ultrawide");
	screen.GoTo(0);
	CHECK(!Place(See(screen), 1280, 800).more, "all the rates fit on a Steam Deck");
	CHECK(Find(See(screen), "Expo") > 0, "(and are there)");
	return Finish();
}
