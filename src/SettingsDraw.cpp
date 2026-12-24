#include "SettingsDraw.h"

#include "Draw.h"

#include <cstdio>
#include <iterator>
#include <string>
#include <vector>

namespace sf::overlay
{
	using settings::Kind;
	using settings::Layout;
	using settings::Panel;
	using settings::Rect;
	using settings::Row;
	using settings::View;

	namespace
	{
		constexpr ImU32 kInk = IM_COL32(10, 11, 13, 242);
		constexpr ImU32 kBone = IM_COL32(240, 236, 228, 255);
		constexpr ImU32 kAmber = IM_COL32(255, 179, 26, 255);
		constexpr float kPi = 3.14159265f;

		// Draws in the size of a Steam Deck's screen, wherever it is.
		struct Pen
		{
			ImDrawList* dl;
			ImFont* font;
			float s;      // scale
			float solid;

			ImU32 Ink(ImU32 a_color, float a_by = 1.0f) const { return Faded(a_color, a_by * solid); }
			float Width(float a_size, const std::string& a_text) const { return font->CalcTextSizeA(a_size * s, FLT_MAX, 0.0f, a_text.c_str()).x; }
			void Text(float x, float y, float a_size, ImU32 a_color, const std::string& a_text, float a_wrap = 0.0f) const
			{
				dl->AddText(font, a_size * s, { std::floor(x), std::floor(y) }, a_color, a_text.c_str(), nullptr, a_wrap);
			}
			void Right(float x, float y, float a_size, ImU32 a_color, const std::string& a_text) const { Text(x - Width(a_size, a_text), y, a_size, a_color, a_text); }
			void Middle(float x, float y, float a_size, ImU32 a_color, const std::string& a_text) const { Text(x - Width(a_size, a_text) * 0.5f, y, a_size, a_color, a_text); }
			// Letters as tall as the line they stand on is high, centered on it
			float Centered(const Rect& r, float a_size) const { return r.y + (r.h - a_size * s) * 0.5f; }
			void Capitals(float x, float y, float a_size, ImU32 a_color, const char* a_text) const
			{
				for (const char* c = a_text; *c; ++c) {
					dl->AddText(font, a_size * s, { x, std::floor(y) }, a_color, c, c + 1);
					x += font->CalcTextSizeA(a_size * s, FLT_MAX, 0.0f, c, c + 1).x + a_size * s * 0.12f;
				}
			}
			void Diamond(float x, float y, float a_radius, ImU32 a_color, bool a_filled) const
			{
				const float r = a_radius * s;
				const ImVec2 p[4] = { { x, y - r }, { x + r, y }, { x, y + r }, { x - r, y } };
				if (a_filled)
					dl->AddConvexPolyFilled(p, 4, a_color);
				else
					dl->AddPolyline(p, 4, a_color, ImDrawFlags_Closed, 1.5f * s);
			}
			void Arrow(float x, float y, float a_size, bool a_right, ImU32 a_color) const
			{
				const float h = a_size * s * 0.5f, w = (a_right ? 1.0f : -1.0f) * a_size * s * 0.45f;
				dl->AddTriangleFilled({ x - w, y - h }, { x + w, y }, { x - w, y + h }, a_color);
			}
		};

		// ---------------- which button does what ----------------
		enum class Button { kA, kB, kX, kY, kLB, kRB, kSides, kView };

		// Returns how wide it was.
		float DrawButton(const Pen& p, float x, float cy, Button a_button, bool a_pad)
		{
			const float r = 12.0f * p.s, line = 1.5f * p.s;
			const ImU32 edge = p.Ink(kBone, 0.75f), ink = p.Ink(kBone, 0.95f);
			const auto label = [&](const char* a_text, float a_least) {
				const float w = std::max(a_least * p.s, p.Width(15, a_text) + 14.0f * p.s);
				p.dl->AddRect({ x, cy - r }, { x + w, cy + r }, edge, 5.0f * p.s, 0, line);
				p.Middle(x + w * 0.5f, cy - 8.0f * p.s, 15, ink, a_text);
				return w;
			};
			const auto round = [&](const char* a_letter) {
				p.dl->AddCircle({ x + r, cy }, r, edge, 0, line);
				p.Middle(x + r, cy - 8.0f * p.s, 15, ink, a_letter);
				return 2.0f * r;
			};
			switch (a_button) {
			case Button::kA:
				return a_pad ? round("A") : label("Enter", 24);
			case Button::kB:
				return a_pad ? round("B") : label("Esc", 24);
			case Button::kX:
				return a_pad ? round("X") : label("R", 24);
			case Button::kY:
				return a_pad ? round("Y") : label("P", 24);
			case Button::kLB:
				return label(a_pad ? "LB" : "Q", 24);
			case Button::kRB:
				return label(a_pad ? "RB" : "E", 24);
			case Button::kView:
				if (!a_pad)
					return label("F8", 24);
				p.dl->AddCircle({ x + r, cy }, r, edge, 0, line);  // two windows, as on a Deck and an Xbox pad
				p.dl->AddRect({ x + r - 6.0f * p.s, cy - 5.0f * p.s }, { x + r + 2.0f * p.s, cy + 1.5f * p.s }, ink, 1.0f * p.s, 0, line);
				p.dl->AddRectFilled({ x + r - 2.0f * p.s, cy - 1.5f * p.s }, { x + r + 6.0f * p.s, cy + 5.0f * p.s }, ink, 1.0f * p.s);
				return 2.0f * r;
			case Button::kSides:
				p.dl->AddRect({ x, cy - r }, { x + 38.0f * p.s, cy + r }, edge, 5.0f * p.s, 0, line);
				p.Arrow(x + 12.0f * p.s, cy, 10, false, ink);
				p.Arrow(x + 26.0f * p.s, cy, 10, true, ink);
				return 38.0f * p.s;
			}
			return 0;
		}

		void DrawKeys(const Pen& p, const View& v, const Layout& l)
		{
			const auto& row = v.rows[static_cast<std::size_t>(v.selected)];
			const float cy = l.keys.y + l.keys.h * 0.5f;
			float x = l.keys.x;
			const auto say = [&](Button a_button, const char* a_what) {
				x += DrawButton(p, x, cy, a_button, v.pad) + 9.0f * p.s;
				p.Text(x, cy - 10.0f * p.s, 18, p.Ink(kBone, 0.7f), a_what);
				x += p.Width(18, a_what) + 30.0f * p.s;
			};
			if (row.kind == Kind::kAction)
				say(Button::kA, "Start");
			else
				say(Button::kSides, "Change");
			say(Button::kX, "Default");
			say(Button::kY, "Page to defaults");
			say(Button::kB, "Back");
		}

		// ---------------- the list ----------------
		void DrawRow(const Pen& p, const Row& a_row, const Rect& r, const Rect& a_bar, bool a_chosen)
		{
			const float cy = r.y + r.h * 0.5f;
			if (a_chosen) {
				const ImU32 near = p.Ink(kBone, 0.13f), far = p.Ink(kBone, 0.03f);
				p.dl->AddRectFilledMultiColor({ r.x, r.y }, { r.Right(), r.Bottom() }, near, far, far, near);
				p.dl->AddRectFilled({ r.x, r.y }, { r.x + 3.0f * p.s, r.Bottom() }, p.Ink(kAmber));
			}
			const ImU32 name = p.Ink(kBone, a_chosen ? 1.0f : 0.78f), value = a_chosen ? p.Ink(kAmber) : name;
			p.Text(r.x + 18.0f * p.s, p.Centered(r, 21), 21, name, a_row.name);
			const float right = r.Right() - 16.0f * p.s;
			switch (a_row.kind) {
			case Kind::kNumber: {
				p.Right(right, p.Centered(r, 21), 21, value, a_row.value);
				const float half = a_bar.w * 0.5f, height = 11.0f * p.s, cx = a_bar.x + half;
				BarShape(p.dl, cx, cy, half, height, p.Ink(IM_COL32(0, 0, 0, 170)), true);
				const float filled = (a_bar.w - height) * a_row.fraction + height;
				if (a_row.fraction > 0.0f)
					BarShape(p.dl, a_bar.x + filled * 0.5f, cy, filled * 0.5f - 1.0f, height - 3.0f * p.s, a_chosen ? p.Ink(kAmber, 0.95f) : p.Ink(kBone, 0.55f), true);
				BarShape(p.dl, cx, cy, half, height, p.Ink(kBone, a_chosen ? 0.8f : 0.4f), false, std::max(1.0f, 1.2f * p.s));
				// Where it came from the factory, once it has been moved
				if (a_row.changed) {
					const float x = a_bar.x + height * 0.5f + (a_bar.w - height) * a_row.usual;
					p.dl->AddLine({ x, cy + 8.0f * p.s }, { x, cy + 13.0f * p.s }, p.Ink(kBone, 0.6f), 1.5f * p.s);
				}
				break;
			}
			case Kind::kSwitch: {
				p.Right(right, p.Centered(r, 21), 21, value, a_row.value);
				p.Diamond(right - p.Width(21, "Off") - 18.0f * p.s, cy, 6.5f, a_row.on ? value : p.Ink(kBone, 0.55f), a_row.on);
				break;
			}
			case Kind::kChoice: {
				const float middle = a_bar.x + (r.Right() - a_bar.x) * 0.5f;
				p.Middle(middle, p.Centered(r, 21), 21, value, a_row.value);
				p.Arrow(a_bar.x + 10.0f * p.s, cy, 12, false, p.Ink(kBone, a_chosen ? 0.9f : 0.35f));
				p.Arrow(right - 6.0f * p.s, cy, 12, true, p.Ink(kBone, a_chosen ? 0.9f : 0.35f));
				break;
			}
			case Kind::kAction:
				p.Right(right, p.Centered(r, 21), 21, a_row.on ? p.Ink(kAmber) : value, a_row.value);
				break;
			}
		}

		void DrawList(const Pen& p, const View& v, const Layout& l)
		{
			p.dl->PushClipRect({ l.list.x, l.list.y - 1.0f }, { l.list.Right() + 1.0f, l.list.Bottom() }, true);
			for (std::size_t i = 0; i < v.rows.size(); ++i) {
				const auto& row = v.rows[i];
				if (const float y = l.heading[i]; y >= 0.0f) {
					p.Text(l.list.x + 18.0f * p.s, y + 13.0f * p.s, 16, p.Ink(kBone, 0.5f), row.heading);
					if (!row.headingValue.empty())
						p.Right(l.list.Right() - 16.0f * p.s, y + 13.0f * p.s, 16, p.Ink(kBone, 0.5f), row.headingValue);
					p.dl->AddLine({ l.list.x, y + 34.0f * p.s }, { l.list.Right(), y + 34.0f * p.s }, p.Ink(kBone, 0.14f), 1.0f);
				}
				DrawRow(p, row, l.row[i], l.bar[i], static_cast<int>(i) == v.selected);
			}
			p.dl->PopClipRect();
		}

		// ---------------- next to it ----------------
		std::string Number(const char* a_format, double a_value)
		{
			char text[96];
			std::snprintf(text, sizeof(text), a_format, a_value);
			return text;
		}

		struct Graph
		{
			const Pen& p;
			Rect box;
			ImVec2 At(double x, double y) const { return { box.x + static_cast<float>(x) * box.w, box.Bottom() - static_cast<float>(y) * box.h }; }
			void Frame() const
			{
				p.dl->AddLine(At(0, 0), At(1, 0), p.Ink(kBone, 0.5f), 1.0f);
				p.dl->AddLine(At(0, 0), At(0, 1), p.Ink(kBone, 0.5f), 1.0f);
			}
			void Level(double y, const std::string& a_text) const
			{
				p.dl->AddLine(At(0, y), At(1, y), p.Ink(kBone, 0.12f), 1.0f);
				p.Right(box.x - 10.0f * p.s, At(0, y).y - 8.0f * p.s, 15, p.Ink(kBone, 0.5f), a_text);
			}
			template <class F>
			void Curve(F&& a_y, ImU32 a_color, float a_thick) const
			{
				ImVec2 points[65];
				for (int i = 0; i < 65; ++i)
					points[i] = At(i / 64.0, std::clamp(a_y(i / 64.0), 0.0, 1.0));
				p.dl->AddPolyline(points, 65, a_color, 0, a_thick * p.s);
			}
			void Dot(double x, double y) const { p.dl->AddCircleFilled(At(x, y), 5.0f * p.s, p.Ink(kAmber)); }
		};
		Graph MakeGraph(const Pen& p, const Rect& a_panel)
		{
			return { p, { a_panel.x + 52.0f * p.s, a_panel.y + 40.0f * p.s, a_panel.w - 60.0f * p.s, std::min(a_panel.h - 116.0f * p.s, a_panel.w * 0.80f) } };
		}
		// Two numbers under a graph
		void Facts(const Graph& g, const std::string& a_left, const std::string& a_leftValue, const std::string& a_right, const std::string& a_rightValue)
		{
			const auto& p = g.p;
			const float y = g.box.Bottom() + 34.0f * p.s;
			p.Text(g.box.x, y, 16, p.Ink(kBone, 0.55f), a_left);
			p.Text(g.box.x, y + 19.0f * p.s, 23, p.Ink(kBone), a_leftValue);
			p.Right(g.box.Right(), y, 16, p.Ink(kBone, 0.55f), a_right);
			p.Right(g.box.Right(), y + 19.0f * p.s, 23, p.Ink(kAmber), a_rightValue);
		}
		void Below(const Graph& g, const char* a_left, const char* a_right)
		{
			g.p.Text(g.box.x, g.box.Bottom() + 7.0f * g.p.s, 15, g.p.Ink(kBone, 0.5f), a_left);
			g.p.Right(g.box.Right(), g.box.Bottom() + 7.0f * g.p.s, 15, g.p.Ink(kBone, 0.5f), a_right);
		}

		void DrawRates(const Pen& p, const View& v, const Rect& a_panel)
		{
			const Rates* const axes[] = { &v.flight.roll, &v.flight.pitch, &v.flight.yaw };
			const char* const names[] = { "Roll", "Pitch", "Yaw" };
			double most = 0;
			for (const auto* axis : axes)
				most = std::max(most, BetaflightRate(1.0, *axis));
			const double step = most > 1200 ? 500 : most > 600 ? 250 : 100;
			const double top = std::max(step * 2, std::ceil(most / step - 1e-6) * step);
			const auto g = MakeGraph(p, a_panel);
			p.Text(g.box.x, a_panel.y + 6.0f * p.s, 18, p.Ink(kBone, 0.85f), std::string(names[v.axis]) + ": how fast it turns");
			for (double y = step; y <= top + 1; y += step)
				g.Level(y / top, Number("%.0f\xC2\xB0", y));
			g.Frame();
			for (int i = 0; i < 3; ++i)
				if (i != v.axis)
					g.Curve([&](double x) { return BetaflightRate(x, *axes[i]) / top; }, p.Ink(kBone, 0.35f), 1.5f);
			const auto& chosen = *axes[v.axis];
			g.Curve([&](double x) { return BetaflightRate(x, chosen) / top; }, p.Ink(kAmber), 3.0f);
			Below(g, "Stick in the center", "Full stick");
			Facts(g, "Half stick", Number("%.0f\xC2\xB0/s", BetaflightRate(0.5, chosen)), "Full stick", Number("%.0f\xC2\xB0/s", BetaflightRate(1.0, chosen)));
		}

		void DrawThrottle(const Pen& p, const View& v, const Rect& a_panel)
		{
			const auto& f = v.flight;
			const auto curve = [&](double x) { return std::max(f.idleThrottle, ApplyThrottleCurve(x, f.throttleMid, f.throttleExpo)); };
			const double hover = f.maxThrustN > 0.0 ? f.massKg * f.gravity / f.maxThrustN : 1.0;
			const auto g = MakeGraph(p, a_panel);
			p.Text(g.box.x, a_panel.y + 6.0f * p.s, 18, p.Ink(kBone, 0.85f), "How the motors follow the stick");
			g.Level(0.5, "50%");
			g.Level(1.0, "100%");
			g.Frame();
			g.Curve(curve, p.Ink(kAmber), 3.0f);
			Below(g, "Stick down", "Stick up");
			if (hover >= curve(1.0)) {
				Facts(g, "Hovers at", "It can't", "Full stick", Number("%.0f%%", curve(1.0) * 100));
				return;
			}
			double low = 0, high = 1;  // the curve only goes up
			for (int i = 0; i < 40; ++i)
				(curve((low + high) * 0.5) < hover ? low : high) = (low + high) * 0.5;
			const auto at = g.At(high, hover);
			p.dl->AddLine({ at.x, g.box.Bottom() }, at, p.Ink(kBone, 0.35f), 1.0f);
			g.Dot(high, hover);
			Facts(g, "Hovers at", Number("%.0f%% stick", high * 100), "Climbs with", Number("%.1f g", f.maxThrustN / f.massKg / f.gravity - 1.0));
		}

		void DrawCamera(const Pen& p, const View& v, const Rect& a_panel)
		{
			const float s = p.s, angle = static_cast<float>(v.flight.cameraUptiltDeg) * kPi / 180.0f;
			const ImVec2 at{ a_panel.x + a_panel.w * 0.36f, a_panel.y + a_panel.h * 0.56f };
			const auto from = [](ImVec2 o, float a_angle, float a_length) { return ImVec2{ o.x + std::cos(a_angle) * a_length, o.y - std::sin(a_angle) * a_length }; };
			p.Text(a_panel.x, a_panel.y + 6.0f * s, 18, p.Ink(kBone, 0.85f), "From the side");
			// What it sees
			const ImVec2 eye{ at.x + 60.0f * s, at.y - 17.0f * s };
			const float reach = std::min(a_panel.Right() - eye.x - 4.0f * s, 260.0f * s), half = 0.40f;
			const float room = std::min(reach, 0.92f * (eye.y - a_panel.y - 40.0f * s) / std::max(0.35f, std::sin(std::min(angle + half, kPi * 0.5f))));
			ImVec2 cone[18];
			int n = 0;
			cone[n++] = eye;
			for (int i = 0; i <= 16; ++i)
				cone[n++] = from(eye, angle - half + 2.0f * half * static_cast<float>(i) / 16.0f, room);
			p.dl->AddConvexPolyFilled(cone, n, p.Ink(kAmber, 0.16f));
			p.dl->AddLine(eye, from(eye, angle, room), p.Ink(kAmber), 2.0f * s);
			for (float x = eye.x; x < eye.x + room; x += 14.0f * s)  // straight ahead
				p.dl->AddLine({ x, eye.y }, { std::min(x + 7.0f * s, eye.x + room), eye.y }, p.Ink(kBone, 0.45f), 1.5f * s);
			if (angle > 0.03f) {
				p.dl->PathArcTo(eye, room * 0.42f, -angle, 0.0f);
				p.dl->PathStroke(p.Ink(kBone, 0.7f), 0, 1.5f * s);
			}
			// The drone
			const ImU32 body = p.Ink(kBone, 0.92f), dim = p.Ink(kBone, 0.5f);
			p.dl->AddRectFilled({ at.x - 90.0f * s, at.y - 4.0f * s }, { at.x + 90.0f * s, at.y + 3.0f * s }, body, 3.0f * s);
			p.dl->AddRectFilled({ at.x - 44.0f * s, at.y - 25.0f * s }, { at.x + 32.0f * s, at.y - 7.0f * s }, dim, 4.0f * s);
			for (const float side : { -96.0f, 96.0f }) {
				const float x = at.x + side * s;
				p.dl->AddRectFilled({ x - 9.0f * s, at.y - 14.0f * s }, { x + 9.0f * s, at.y + 3.0f * s }, body, 2.0f * s);
				p.dl->AddRectFilled({ x - 46.0f * s, at.y - 19.0f * s }, { x + 46.0f * s, at.y - 16.0f * s }, dim, 1.5f * s);
			}
			p.dl->AddCircleFilled(eye, 11.0f * s, IM_COL32(20, 21, 24, static_cast<int>(255.0f * p.solid)));
			p.dl->AddCircle(eye, 11.0f * s, body, 0, 2.0f * s);
			p.dl->AddCircleFilled(from(eye, angle, 5.0f * s), 4.0f * s, p.Ink(kAmber));

			const float y = at.y + 76.0f * s;
			p.Text(a_panel.x, y, 23, p.Ink(kAmber), Number("%.0f\xC2\xB0 up", v.flight.cameraUptiltDeg));
			p.Text(a_panel.x, y + 30.0f * s, 17, p.Ink(kBone, 0.7f),
				angle > 0.03f ? Number("The horizon is in the middle when the drone leans %.0f\xC2\xB0 forward.", v.flight.cameraUptiltDeg) : "The horizon is in the middle while it hovers.", a_panel.w);
		}

		void DrawRadio(const Pen& p, const View& v, const Rect& a_panel)
		{
			const float s = p.s;
			p.Text(a_panel.x, a_panel.y + 6.0f * s, 18, p.Ink(kBone, 0.85f), v.radio.empty() ? "No radio found" : v.radio);
			if (v.radio.empty()) {
				p.Text(a_panel.x, a_panel.y + 38.0f * s, 17, p.Ink(kBone, 0.7f), "Turn it on and connect it over Bluetooth or USB. It shows up here by itself.", a_panel.w);
				return;
			}
			p.Text(a_panel.x, a_panel.y + 38.0f * s, 17, p.Ink(kBone, 0.7f), v.live ? "This is what the mod sees right now." : "Move a stick to wake it up.", a_panel.w);
			const float half = std::min(72.0f * s, a_panel.w * 0.2f), cy = a_panel.y + 100.0f * s + half;
			const auto& c = v.controls;
			const ImU32 dot = p.Ink(v.live ? kAmber : kFrame);
			Gimbal(p.dl, a_panel.x + half, cy, half, static_cast<float>(c.sticks.yaw), static_cast<float>(c.sticks.throttle) * 2.0f - 1.0f, dot, s);
			Gimbal(p.dl, a_panel.x + half * 3.0f + 40.0f * s, cy, half, static_cast<float>(c.sticks.roll), static_cast<float>(c.sticks.pitch), dot, s);
			const float y = cy + half + 14.0f * s;
			p.Text(a_panel.x, y, 16, p.Ink(kBone, 0.55f), "Throttle and yaw");
			p.Text(a_panel.x + half * 2.0f + 40.0f * s, y, 16, p.Ink(kBone, 0.55f), "Pitch and roll");
			const float line = y + 52.0f * s;
			p.Diamond(a_panel.x + 9.0f * s, line, 8, c.trigger ? p.Ink(kAmber) : p.Ink(kBone, 0.55f), c.trigger);
			p.Text(a_panel.x + 28.0f * s, line - 11.0f * s, 20, p.Ink(kBone, c.trigger ? 1.0f : 0.7f), c.trigger ? "Trigger on" : "Trigger off");
		}

		void DrawTabs(const Pen& p, const View& v, const Layout& l)
		{
			const float cy = l.tabs.y + l.tabs.h * 0.5f;
			DrawButton(p, l.tabs.x, cy, Button::kLB, v.pad);
			for (std::size_t i = 0; i < v.pages.size(); ++i) {
				const auto& tab = l.tab[i];
				const bool here = static_cast<int>(i) == v.page;
				p.Middle(tab.x + tab.w * 0.5f, p.Centered(tab, 22), 22, here ? p.Ink(kAmber) : p.Ink(kBone, 0.6f), v.pages[i]);
				if (here) {
					const float half = p.Width(22, v.pages[i]) * 0.5f, cx = tab.x + tab.w * 0.5f;
					p.dl->AddRectFilled({ cx - half, tab.Bottom() - 4.0f * p.s }, { cx + half, tab.Bottom() - 2.0f * p.s }, p.Ink(kAmber));
				}
			}
			if (!l.tab.empty())
				DrawButton(p, l.tab.back().Right() + 18.0f * p.s, cy, Button::kRB, v.pad);
		}

		// In the corner of the pause menu
		void DrawInvitation(const Pen& p, const View& v, float W)
		{
			const char* const text = "FPV Settings";
			const float h = 44.0f * p.s, button = (v.pad ? 24.0f : std::max(24.0f, p.Width(15, "F8") / p.s + 14.0f)) * p.s;
			const float w = button + 9.0f * p.s + p.Width(20, text) + 32.0f * p.s;
			const Rect r{ W - w - 28.0f * p.s, 24.0f * p.s, w, h };
			p.dl->AddRectFilled({ r.x, r.y }, { r.Right(), r.Bottom() }, p.Ink(IM_COL32(10, 11, 13, 215)), 4.0f * p.s);
			p.dl->AddRect({ r.x, r.y }, { r.Right(), r.Bottom() }, p.Ink(kBone, 0.35f), 4.0f * p.s, 0, 1.0f * p.s);
			DrawButton(p, r.x + 14.0f * p.s, r.y + h * 0.5f, Button::kView, v.pad);
			p.Text(r.x + 14.0f * p.s + button + 9.0f * p.s, p.Centered(r, 20), 20, p.Ink(kBone), text);
		}
	}

	void DrawSettings(ImDrawList* dl, const View& v, float W, float H, float a_solid)
	{
		const auto l = settings::Place(v, W, H);
		const Pen p{ dl, ImGui::GetFont(), l.scale, a_solid };
		if (!v.open) {
			DrawInvitation(p, v, W);
			return;
		}
		dl->AddRectFilled({ 0, 0 }, { W, H }, p.Ink(kInk));
		if (v.rows.empty())
			return;
		p.Capitals(l.tabs.x, 44.0f * l.scale, 30, p.Ink(kBone), "FPV SETTINGS");
		p.Right(l.tabs.Right(), 50.0f * l.scale, 18, p.Ink(kBone, 0.5f), "SlowBlinkFPV");
		DrawTabs(p, v, l);
		dl->AddLine({ l.tabs.x, l.tabs.Bottom() }, { l.tabs.Right(), l.tabs.Bottom() }, p.Ink(kBone, 0.2f), 1.0f);
		DrawList(p, v, l);
		switch (v.panel) {
		case Panel::kRates:
			DrawRates(p, v, l.panel);
			break;
		case Panel::kCamera:
			DrawCamera(p, v, l.panel);
			break;
		case Panel::kThrottle:
			DrawThrottle(p, v, l.panel);
			break;
		case Panel::kRadio:
			DrawRadio(p, v, l.panel);
			break;
		case Panel::kNone:
			break;
		}
		const auto& hint = v.notice.empty() ? v.rows[static_cast<std::size_t>(v.selected)].hint : v.notice;
		p.Text(l.hint.x, l.hint.y, 19, v.notice.empty() ? p.Ink(kBone, 0.85f) : p.Ink(kAmber), hint, l.hint.w);
		DrawKeys(p, v, l);
		if (v.cursor) {
			const ImVec2 at{ v.cursorX, v.cursorY };
			const float s = l.scale;
			const ImVec2 arrow[4] = { at, { at.x + 17.0f * s, at.y + 11.0f * s }, { at.x + 7.5f * s, at.y + 12.5f * s }, { at.x + 3.0f * s, at.y + 21.0f * s } };
			dl->AddConcavePolyFilled(arrow, 4, p.Ink(kBone));
			dl->AddPolyline(arrow, 4, p.Ink(IM_COL32(0, 0, 0, 255)), ImDrawFlags_Closed, 1.5f * s);
		}
	}
}
