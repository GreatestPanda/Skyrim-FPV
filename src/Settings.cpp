#include "Settings.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <iterator>
#include <utility>

namespace sf::settings
{
	namespace
	{
		using Get = std::function<double(const Config&)>;
		using Set = std::function<void(Config&, double)>;
		using Text = std::function<std::string(double)>;

		// One setting. Whatever it is, its value is a number: a switch is 0 or 1, a choice counts from 0.
		struct Item
		{
			const char* heading{ "" };
			const char* name{ "" };
			const char* hint{ "" };
			Kind kind{ Kind::kNumber };
			Get get;
			Set set;
			double low{ 0 }, high{ 1 }, step{ 1 };
			Text text;                  // for the screen
			const char* section{ "" };  // in the INI, or empty if it only changes others
			const char* key{ "" };
			std::function<std::string(const Config&)> saved;
		};
		struct Page
		{
			const char* name;
			Panel panel;
			std::vector<Item> items;
		};

		template <class... A>
		std::string Format(const char* a_format, A... a_args)
		{
			char text[96];
			std::snprintf(text, sizeof(text), a_format, a_args...);
			return text;
		}

		Item Number(const char* a_heading, const char* a_name, const char* a_hint, Get a_get, Set a_set, double a_low, double a_high, double a_step, Text a_text,
			const char* a_section, const char* a_key, const char* a_format = "%.2f")
		{
			return { a_heading, a_name, a_hint, Kind::kNumber, a_get, std::move(a_set), a_low, a_high, a_step, std::move(a_text), a_section, a_key,
				[a_get, a_format](const Config& c) { return Format(a_format, a_get(c)); } };
		}
		Item Switch(const char* a_name, const char* a_hint, bool Config::*a_which, const char* a_section, const char* a_key, const char* a_heading = "")
		{
			return { a_heading, a_name, a_hint, Kind::kSwitch, [a_which](const Config& c) { return c.*a_which ? 1.0 : 0.0; },
				[a_which](Config& c, double v) { c.*a_which = v > 0.5; }, 0, 1, 1, [](double v) { return std::string(v > 0.5 ? "On" : "Off"); }, a_section, a_key,
				[a_which](const Config& c) { return std::string(c.*a_which ? "1" : "0"); } };
		}
		std::string Percent(double v) { return Format("%.0f%%", v * 100.0); }
		std::string Two(double v) { return Format("%.2f", v); }

		// ---------------- rates ----------------
		struct Preset
		{
			const char* name;
			Rates rates;
		};
		constexpr Preset kPresets[] = {
			{ "Betaflight", { 1.0, 0.70, 0.0 } },
			{ "Smooth", { 0.9, 0.55, 0.20 } },
			{ "Freestyle", { 1.1, 0.75, 0.10 } },
			{ "Racing", { 1.4, 0.65, 0.0 } },
		};
		constexpr int kPresetCount = static_cast<int>(std::size(kPresets));

		bool Same(double a, double b) { return std::fabs(a - b) < 0.0005; }
		bool Same(const Rates& a, const Rates& b) { return Same(a.rcRate, b.rcRate) && Same(a.superRate, b.superRate) && Same(a.expo, b.expo); }
		int PresetOf(const FlightParams& f)
		{
			for (int i = 0; i < kPresetCount; ++i)
				if (Same(f.roll, kPresets[i].rates) && Same(f.pitch, kPresets[i].rates) && Same(f.yaw, kPresets[i].rates))
					return i;
			return kPresetCount;  // their own
		}

		void AddAxis(std::vector<Item>& a_items, const char* a_name, Rates FlightParams::*a_axis, const char* const (&a_keys)[3])
		{
			const auto add = [&](const char* a_heading, const char* a_what, const char* a_hint, double Rates::*a_part, double a_high, const char* a_key) {
				a_items.push_back(Number(a_heading, a_what, a_hint, [=](const Config& c) { return c.flight.*a_axis.*a_part; },
					[=](Config& c, double v) { c.flight.*a_axis.*a_part = v; }, 0.0, a_high, 0.01, Two, "Rates", a_key));
			};
			add(a_name, "RC rate", "Turns the whole stick up or down. The same number as in Betaflight or Uncrashed.", &Rates::rcRate, 3.0, a_keys[0]);
			add("", "Super rate", "Makes the end of the stick much faster and leaves the center alone, for flips and rolls.", &Rates::superRate, 0.95, a_keys[1]);
			add("", "Expo", "Softens the center of the stick, for small corrections. Full stick stays as fast.", &Rates::expo, 1.0, a_keys[2]);
		}

		// ---------------- everything ----------------
		const Config& Usual()
		{
			static const Config usual{};
			return usual;
		}

		std::vector<Page> MakePages()
		{
			std::vector<Page> pages;

			Page rates{ "Rates", Panel::kRates, {} };
			rates.items.push_back({ "", "Start from", "A set of rates to begin with. Copy your own from Betaflight or Uncrashed below.", Kind::kChoice,
				[](const Config& c) { return static_cast<double>(PresetOf(c.flight)); },
				[](Config& c, double v) {
					if (const int i = static_cast<int>(std::lround(v)); i >= 0 && i < kPresetCount)
						c.flight.roll = c.flight.pitch = c.flight.yaw = kPresets[i].rates;
				},
				0, kPresetCount - 1.0, 1,
				[](double v) {
					const int i = static_cast<int>(std::lround(v));
					return std::string(i >= 0 && i < kPresetCount ? kPresets[i].name : "Your own");
				},
				"", "", {} });
			AddAxis(rates.items, "Roll", &FlightParams::roll, { "RollRcRate", "RollSuperRate", "RollExpo" });
			AddAxis(rates.items, "Pitch", &FlightParams::pitch, { "PitchRcRate", "PitchSuperRate", "PitchExpo" });
			AddAxis(rates.items, "Yaw", &FlightParams::yaw, { "YawRcRate", "YawSuperRate", "YawExpo" });
			pages.push_back(std::move(rates));

			constexpr double kOwnView = 59.0;  // one below the narrowest: Skyrim's own
			Page camera{ "Camera", Panel::kCamera, {} };
			camera.items.push_back(Number("", "Camera angle", "How far the camera looks up from the drone. More for speed, less for slow and close flying.",
				[](const Config& c) { return c.flight.cameraUptiltDeg; }, [](Config& c, double v) { c.flight.cameraUptiltDeg = v; }, 0, 70, 1,
				[](double v) { return Format("%.0f\xC2\xB0", v); }, "Quad", "CameraUptiltDeg", "%.0f"));
			camera.items.push_back(Number("", "Field of view", "Only while you fly. Wider feels faster and shows more. The far left is Skyrim's own.",
				[=](const Config& c) { return c.fieldOfView > 0.0 ? c.fieldOfView : kOwnView; }, [=](Config& c, double v) { c.fieldOfView = v > kOwnView ? v : 0.0; },
				kOwnView, 130, 1, [=](double v) { return v > kOwnView ? Format("%.0f\xC2\xB0", v) : std::string("Skyrim's"); }, "Camera", "FieldOfView", "%.0f"));
			camera.items.back().saved = [](const Config& c) { return Format("%.0f", c.fieldOfView); };
			camera.items.push_back(Switch("Lean with the drone", "Off keeps the horizon level whatever the drone does. Easier on the stomach, harder to fly.", &Config::rollView,
				"Camera", "RollView"));
			camera.items.push_back(Switch("Show the sticks", "Both sticks on screen while you fly, for the people watching.", &Config::showSticks, "Camera", "ShowSticks"));
			pages.push_back(std::move(camera));

			Page drone{ "Drone", Panel::kThrottle, {} };
			const auto quad = [&](const char* a_heading, const char* a_name, const char* a_hint, double FlightParams::*a_which, double a_low, double a_high, double a_step, Text a_text,
								  const char* a_key, const char* a_format) {
				drone.items.push_back(Number(a_heading, a_name, a_hint, [=](const Config& c) { return c.flight.*a_which; }, [=](Config& c, double v) { c.flight.*a_which = v; }, a_low,
					a_high, a_step, std::move(a_text), "Quad", a_key, a_format));
			};
			quad("Throttle", "Throttle mid", "Where the flat part of the curve is. Set it to where your drone hovers.", &FlightParams::throttleMid, 0.05, 0.95, 0.01, Percent, "ThrottleMid", "%.2f");
			quad("", "Throttle expo", "Flattens the curve around that point, so holding a height is easier.", &FlightParams::throttleExpo, 0.0, 1.0, 0.01, Two, "ThrottleExpo", "%.2f");
			quad("", "Idle", "How hard the motors keep spinning with the stick at the bottom.", &FlightParams::idleThrottle, 0.0, 0.20, 0.01, Percent, "IdleThrottle", "%.2f");
			drone.items.push_back(Number("Feel", "Power", "Thrust against weight. A freestyle quad has about 7 to 1, a heavy one 3 to 1.",
				[](const Config& c) { return c.flight.maxThrustN / (c.flight.massKg * 9.81); }, [](Config& c, double v) { c.flight.maxThrustN = v * c.flight.massKg * 9.81; }, 1.5, 15.0, 0.1,
				[](double v) { return Format("%.1f to 1", v); }, "Quad", "MaxThrustN"));
			drone.items.back().saved = [](const Config& c) { return Format("%.2f", c.flight.maxThrustN); };
			// The four numbers behind it keep their proportions
			const auto drag = [](const Config& c) { return c.flight.dragQuad.x / Usual().flight.dragQuad.x; };
			const auto setDrag = [](Config& c, double v) {
				const auto& usual = Usual().flight;
				c.flight.dragQuad = usual.dragQuad * v;
				c.flight.dragLinear = usual.dragLinear * v;
			};
			const auto times = [](double v) { return Format("%.0f%%", v * 100.0); };
			drone.items.push_back(Number("", "Air drag", "More slows it down sooner when you let go. Less keeps it sliding.", drag, setDrag, 0.2, 3.0, 0.05, times, "Quad", "DragSide", "%.4f"));
			drone.items.back().saved = [](const Config& c) { return Format("%.4f", c.flight.dragQuad.x); };
			quad("", "Motor response", "How long the motors take to follow the throttle. Lower is snappier.", &FlightParams::motorTau, 0.005, 0.15, 0.005,
				[](double v) { return Format("%.0f ms", v * 1000.0); }, "MotorResponse", "%.3f");
			quad("", "Gravity", "Skyrim's is up to you.", &FlightParams::gravity, 2.0, 20.0, 0.1, [](double v) { return Format("%.0f%%", v / 9.81 * 100.0); }, "Gravity", "%.2f");
			pages.push_back(std::move(drone));

			Page radio{ "Radio", Panel::kRadio, {} };
			radio.items.push_back({ "", "Calibrate", "Shows you which stick to move, step by step, the next time you cast an FPV spell.", Kind::kAction,
				[](const Config& c) { return c.calibrate ? 1.0 : 0.0; }, [](Config& c, double v) { c.calibrate = v > 0.5; }, 0, 1, 1,
				[](double v) { return std::string(v > 0.5 ? "On your next cast" : "Start"); }, "Input", "Calibrate", [](const Config& c) { return std::string(c.calibrate ? "1" : "0"); } });
			const auto deadband = [&](const char* a_heading, const char* a_name, AxisMap Config::*a_axis, const char* a_key) {
				radio.items.push_back(Number(a_heading, a_name, "How far the stick may move from its center before the drone reacts. For sticks that don't rest quite still.",
					[=](const Config& c) { return (c.*a_axis).deadband; }, [=](Config& c, double v) { (c.*a_axis).deadband = v; }, 0.0, 0.15, 0.005,
					[](double v) { return Format("%.1f%%", v * 100.0); }, "Input", a_key, "%.3f"));
			};
			deadband("Deadband", "Roll", &Config::roll, "RollDeadband");
			deadband("", "Pitch", &Config::pitch, "PitchDeadband");
			deadband("", "Yaw", &Config::yaw, "YawDeadband");
			radio.items.push_back(Switch("Fly without a radio", "With the gamepad's sticks if no radio is found. RB is the trigger, LB ends the flight.", &Config::allowGamepadFallback, "Input",
				"AllowGamepadFallback", "Other"));
			radio.items.push_back(Switch("Show what it sends", "Prints the radio's raw numbers on screen while you fly, to find out what is wrong.", &Config::debugInput, "Input", "DebugInput"));
			pages.push_back(std::move(radio));

			Page spells{ "Spells", Panel::kNone, {} };
			const auto meters = [](double v) { return v > 0.0 ? Format("%.0f m", v) : std::string("No limit"); };
			const auto spell = [&](const char* a_heading, const char* a_name, const char* a_hint, double Config::*a_which, double a_low, double a_high, double a_step, Text a_text,
								   const char* a_key, const char* a_format) {
				spells.items.push_back(Number(a_heading, a_name, a_hint, [=](const Config& c) { return c.*a_which; }, [=](Config& c, double v) { c.*a_which = v; }, a_low, a_high, a_step,
					std::move(a_text), "Spell", a_key, a_format));
			};
			spell("Reach", "Teleport", "How far FPV Teleport flies before it lands you.", &Config::maxRangeMeters, 0, 5000, 50, meters, "MaxRangeMeters", "%.0f");
			spell("", "Kamikaze and Blaster", "How far they fly from where you stand. The Kamikaze goes off there.", &Config::weaponRangeMeters, 0, 2000, 25, meters, "WeaponRangeMeters", "%.0f");
			spell("", "Time in the air", "For all three spells. The battery, if you like.", &Config::maxFlightSeconds, 0, 600, 15,
				[](double v) { return v > 0.0 ? Format("%d:%02d", static_cast<int>(v) / 60, static_cast<int>(v) % 60) : std::string("No limit"); }, "MaxFlightSeconds", "%.0f");
			spell("Blaster", "Rate of fire", "Shots each second while the trigger is on.", &Config::blasterFireRate, 0.5, 20.0, 0.5, [](double v) { return Format("%.1f a second", v); }, "BlasterFireRate",
				"%.1f");
			spells.items.push_back({ "Launch and landing", "Portal when you land", "FPV Teleport puts you down in the portal a summoned Daedra steps out of.", Kind::kSwitch,
				[](const Config& c) { return c.landingEffect == "none" ? 0.0 : 1.0; }, [](Config& c, double v) { c.landingEffect = v > 0.5 ? Usual().landingEffect : "none"; }, 0, 1, 1,
				[](double v) { return std::string(v > 0.5 ? "On" : "Off"); }, "Spell", "LandingEffect", [](const Config& c) { return c.landingEffect; } });
			spell("", "Launch height", "How high above the ground the drone appears.", &Config::launchHeightMeters, 0.5, 10.0, 0.1, [](double v) { return Format("%.1f m", v); }, "LaunchHeightMeters",
				"%.1f");
			spell("", "Safe after launch", "It can't hit anything for this long, so you get clear of what is around you.", &Config::collisionGraceSeconds, 0.0, 3.0, 0.05,
				[](double v) { return Format("%.2f s", v); }, "CollisionGraceSeconds", "%.2f");
			pages.push_back(std::move(spells));
			return pages;
		}

		const std::vector<Page>& Pages()
		{
			static const auto pages = MakePages();
			return pages;
		}

		double Tidy(const Item& a_item, double a_value)
		{
			const double steps = std::round((a_value - a_item.low) / a_item.step);
			return std::clamp(a_item.low + steps * a_item.step, a_item.low, a_item.high);
		}
		float Fraction(const Item& a_item, double a_value) { return static_cast<float>(std::clamp((a_value - a_item.low) / (a_item.high - a_item.low), 0.0, 1.0)); }
	}

	void Screen::Open(Config& a_config)
	{
		_config = &a_config;
		_saved = a_config;
		_sure = false;
		_selected.resize(Pages().size(), 0);
	}

	bool Screen::GoTo(int a_page)
	{
		const int count = static_cast<int>(Pages().size());
		_page = ((a_page % count) + count) % count;
		_sure = false;
		return false;
	}

	void Screen::Select(int a_row)
	{
		auto& selected = _selected[static_cast<std::size_t>(_page)];
		const int before = selected;
		selected = std::clamp(a_row, 0, static_cast<int>(Pages()[static_cast<std::size_t>(_page)].items.size()) - 1);
		_sure = _sure && selected == before;
	}

	bool Screen::Press(Key a_key, int a_times)
	{
		if (!_config)
			return false;
		const auto& page = Pages()[static_cast<std::size_t>(_page)];
		const int row = _selected[static_cast<std::size_t>(_page)], count = static_cast<int>(page.items.size());
		const auto& item = page.items[static_cast<std::size_t>(row)];
		const double now = item.get(*_config);
		const bool wasSure = std::exchange(_sure, false);
		const auto change = [&](double a_to) {
			item.set(*_config, a_to);
			return std::fabs(item.get(*_config) - now) > 1e-9;
		};
		switch (a_key) {
		case Key::kUp:
		case Key::kDown:
			Select(((row + (a_key == Key::kUp ? -a_times : a_times)) % count + count) % count);
			return false;
		case Key::kLastPage:
			return GoTo(_page - 1);
		case Key::kNextPage:
			return GoTo(_page + 1);
		case Key::kReset:
			return change(item.get(Usual()));
		case Key::kResetPage: {
			if (!wasSure) {
				_sure = true;
				return false;
			}
			bool any = false;
			for (const auto& each : page.items) {
				const double before = each.get(*_config);
				each.set(*_config, each.get(Usual()));
				any = any || std::fabs(each.get(*_config) - before) > 1e-9;
			}
			return any;
		}
		case Key::kAccept:
			if (item.kind == Kind::kNumber)
				return false;
			[[fallthrough]];
		case Key::kLeft:
		case Key::kRight: {
			const int way = a_key == Key::kLeft ? -1 : 1;
			if (item.kind == Kind::kSwitch || item.kind == Kind::kAction)
				return change(now > 0.5 ? 0.0 : 1.0);
			if (item.kind == Kind::kChoice) {
				const int options = static_cast<int>(item.high) + 1, at = static_cast<int>(std::lround(now));
				return change(at >= options ? (way < 0 ? options - 1 : 0) : (at + way + options) % options);
			}
			// From wherever it is to the next mark on the scale: a number from the INI can lie between two.
			const double steps = (now - item.low) / item.step;
			const double from = way > 0 ? std::floor(steps + 1e-6) : std::ceil(steps - 1e-6);
			return change(Tidy(item, item.low + (from + way * a_times) * item.step));
		}
		}
		return false;
	}

	bool Screen::SetFraction(int a_row, float a_fraction)
	{
		const auto& items = Pages()[static_cast<std::size_t>(_page)].items;
		if (!_config || a_row < 0 || a_row >= static_cast<int>(items.size()) || items[static_cast<std::size_t>(a_row)].kind != Kind::kNumber)
			return false;
		const auto& item = items[static_cast<std::size_t>(a_row)];
		const double now = item.get(*_config);
		item.set(*_config, Tidy(item, item.low + std::clamp(static_cast<double>(a_fraction), 0.0, 1.0) * (item.high - item.low)));
		return std::fabs(item.get(*_config) - now) > 1e-9;
	}

	void Screen::Fill(View& a_view) const
	{
		if (!_config)
			return;
		const auto& pages = Pages();
		const auto& page = pages[static_cast<std::size_t>(_page)];
		a_view.pages.clear();
		for (const auto& each : pages)
			a_view.pages.emplace_back(each.name);
		a_view.page = _page;
		a_view.selected = _selected[static_cast<std::size_t>(_page)];
		a_view.panel = page.panel;
		a_view.flight = _config->flight;
		a_view.axis = std::clamp((a_view.selected - 1) / 3, 0, 2);
		a_view.rows.clear();
		int axis = 0;
		for (const auto& item : page.items) {
			const double now = item.get(*_config), usual = item.get(Usual());
			Row row;
			row.kind = item.kind;
			row.heading = item.heading;
			if (page.panel == Panel::kRates && !row.heading.empty()) {
				const Rates* const all[] = { &_config->flight.roll, &_config->flight.pitch, &_config->flight.yaw };
				row.headingValue = Format("%.0f\xC2\xB0/s", BetaflightRate(1.0, *all[axis++]));
			}
			row.name = item.name;
			row.hint = item.hint;
			row.value = item.text(now);
			row.fraction = Fraction(item, now);
			row.usual = Fraction(item, usual);
			row.on = now > 0.5;
			row.changed = item.kind != Kind::kAction && std::fabs(now - usual) > item.step * 0.01;
			a_view.rows.push_back(std::move(row));
		}
		a_view.notice = _sure ? "Press it again to put everything on this page back to how it came." : "";
	}

	std::vector<Change> Screen::TakeChanges()
	{
		std::vector<Change> changes;
		if (!_config)
			return changes;
		const auto put = [&](const char* a_section, const char* a_key, const std::string& a_before, const std::string& a_now) {
			if (a_before != a_now)
				changes.push_back({ a_section, a_key, a_now });
		};
		for (const auto& page : Pages())
			for (const auto& item : page.items)
				if (*item.key)
					put(item.section, item.key, item.saved(_saved), item.saved(*_config));
		// Air drag is four numbers
		const auto& was = _saved.flight;
		const auto& is = _config->flight;
		put("Quad", "DragForward", Format("%.4f", was.dragQuad.y), Format("%.4f", is.dragQuad.y));
		put("Quad", "DragVertical", Format("%.4f", was.dragQuad.z), Format("%.4f", is.dragQuad.z));
		put("Quad", "DragLinear", Format("%.4f", was.dragLinear), Format("%.4f", is.dragLinear));
		_saved = *_config;
		return changes;
	}

	int Repeats(float a_before, float a_now, bool a_fast)
	{
		// Nothing for a moment, then steadily, then a value starts to run.
		const auto by = [a_fast](float t) {
			constexpr float kWait = 0.35f, kEach = 0.11f, kEachValue = 0.06f, kRun = 1.1f, kSprint = 2.4f;
			if (t < kWait)
				return 0;
			if (!a_fast)
				return 1 + static_cast<int>((t - kWait) / kEach);
			float n = 1.0f + (std::min(t, kRun) - kWait) / kEachValue;
			n += std::max(0.0f, std::min(t, kSprint) - kRun) / (kEachValue * 0.4f);
			n += std::max(0.0f, t - kSprint) / (kEachValue * 0.12f);
			return static_cast<int>(n);
		};
		return std::max(0, by(a_now) - by(a_before));
	}

	Layout Place(const View& a_view, float a_width, float a_height)
	{
		Layout l;
		const float s = l.scale = std::min(a_width / 1280.0f, a_height / 800.0f);
		const float inner = std::min(a_width - 2.0f * 64.0f * s, 1240.0f * s), left = (a_width - inner) * 0.5f;
		l.all = { 0, 0, a_width, a_height };
		l.tabs = { left, 96.0f * s, inner, 44.0f * s };
		constexpr float kTab = 128.0f, kShoulder = 54.0f;
		for (std::size_t i = 0; i < a_view.pages.size(); ++i)
			l.tab.push_back({ left + (kShoulder + static_cast<float>(i) * kTab) * s, l.tabs.y, kTab * s, l.tabs.h });
		const float top = 160.0f * s, bottom = a_height - 128.0f * s;
		const bool wide = a_view.panel == Panel::kNone;
		l.list = { left, top, wide ? std::min(inner, 860.0f * s) : inner * 0.565f, bottom - top };
		l.panel = { l.list.Right() + 64.0f * s, top, left + inner - l.list.Right() - 64.0f * s, l.list.h };
		if (wide)
			l.panel = {};
		l.hint = { left, bottom + 14.0f * s, inner, 48.0f * s };
		l.keys = { left, a_height - 54.0f * s, inner, 32.0f * s };

		constexpr float kRow = 38.0f, kHeading = 36.0f;
		float y = 0;
		for (const auto& row : a_view.rows) {
			l.heading.push_back(row.heading.empty() ? -1.0f : y);
			y += row.heading.empty() ? 0.0f : kHeading * s;
			l.row.push_back({ l.list.x, y, l.list.w, kRow * s });
			y += kRow * s;
		}
		float shift = 0;
		if (y > l.list.h && !l.row.empty()) {  // keep the chosen one in the middle
			l.more = true;
			const auto& chosen = l.row[static_cast<std::size_t>(std::clamp(a_view.selected, 0, static_cast<int>(l.row.size()) - 1))];
			shift = std::clamp(chosen.y + chosen.h * 0.5f - l.list.h * 0.5f, 0.0f, y - l.list.h);
		}
		for (std::size_t i = 0; i < l.row.size(); ++i) {
			auto& row = l.row[i];
			row.y += top - shift;
			if (l.heading[i] >= 0.0f)
				l.heading[i] += top - shift;
			l.bar.push_back({ row.x + row.w * 0.44f, row.y, row.w * 0.34f, row.h });
		}
		return l;
	}
}
