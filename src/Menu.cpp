#include "Menu.h"

#include "Config.h"
#include "CrashTrail.h"
#include "Drone.h"
#include "Input.h"
#include "Overlay.h"
#include "Settings.h"

#include <SKSE/SKSE.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <utility>

namespace sf::menu
{
	namespace
	{
		using clock = std::chrono::steady_clock;
		using settings::Key;

		// What the game calls the buttons it knows
		namespace pad
		{
			enum : std::uint32_t
			{
				kUp = 0x0001,
				kDown = 0x0002,
				kLeft = 0x0004,
				kRight = 0x0008,
				kStart = 0x0010,
				kView = 0x0020,
				kLB = 0x0100,
				kRB = 0x0200,
				kA = 0x1000,
				kB = 0x2000,
				kX = 0x4000,
				kY = 0x8000,
				kLeftStick = 0x000B
			};
		}
		namespace keyboard
		{
			enum : std::uint32_t  // DirectInput
			{
				kEscape = 0x01,
				kTab = 0x0F,
				kQ = 0x10,
				kW = 0x11,
				kE = 0x12,
				kR = 0x13,
				kP = 0x19,
				kEnter = 0x1C,
				kA = 0x1E,
				kS = 0x1F,
				kD = 0x20,
				kSpace = 0x39,
				kF8 = 0x42,
				kPadEnter = 0x9C,
				kUp = 0xC8,
				kPageUp = 0xC9,
				kLeft = 0xCB,
				kRight = 0xCD,
				kDown = 0xD0,
				kPageDown = 0xD1
			};
		}
		namespace mouse
		{
			enum : std::uint32_t
			{
				kButton = 0,
				kWheelUp = 8,
				kWheelDown = 9
			};
		}

		struct Held
		{
			RE::INPUT_DEVICE device{ RE::INPUT_DEVICE::kNone };
			std::uint32_t id{ 0 };
			bool operator==(const Held&) const = default;
		};

		struct State
		{
			bool open{ false };
			settings::Screen screen;
			settings::View view;
			Held letGo{};  // what opened or closed it: not the menus' business until it's released
			float before{ 0 };  // how long the button was down the last time
			std::optional<Key> stick;  // the way the left stick points
			clock::time_point stickSince{};
			float stickBefore{ 0 };
			int dragging{ -1 };  // the row whose bar the mouse holds
		} g;

		void Sound(const char* a_name) { RE::PlaySound(a_name); }

		void Save()
		{
			for (const auto& change : g.screen.TakeChanges()) {
				SaveSetting(change.section, change.key, change.value);
				SKSE::log::info("Setting: {} = {}", change.key, change.value);
			}
		}

		void Open()
		{
			g.open = true;
			g.stick.reset();
			g.dragging = -1;
			g.screen.Open(GetConfig());
			Sound("UIMenuOK");
		}

		void Close()
		{
			if (!std::exchange(g.open, false))
				return;
			Save();
			Sound("UIMenuCancel");
		}

		void Press(Key a_key, int a_times = 1, bool a_quiet = false)
		{
			if (a_times <= 0)
				return;
			if (g.screen.Press(a_key, a_times))
				drone::SettingsChanged();
			if (!a_quiet)
				Sound(a_key == Key::kLastPage || a_key == Key::kNextPage ? "UIMenuPrevNext" : "UIMenuFocus");
		}

		std::optional<Key> Meaning(RE::INPUT_DEVICE a_device, std::uint32_t a_id)
		{
			if (a_device == RE::INPUT_DEVICE::kGamepad) {
				switch (a_id) {
				case pad::kUp:
					return Key::kUp;
				case pad::kDown:
					return Key::kDown;
				case pad::kLeft:
					return Key::kLeft;
				case pad::kRight:
					return Key::kRight;
				case pad::kA:
					return Key::kAccept;
				case pad::kLB:
					return Key::kLastPage;
				case pad::kRB:
					return Key::kNextPage;
				case pad::kX:
					return Key::kReset;
				case pad::kY:
					return Key::kResetPage;
				default:
					return {};
				}
			}
			switch (a_id) {
			case keyboard::kUp:
			case keyboard::kW:
				return Key::kUp;
			case keyboard::kDown:
			case keyboard::kS:
				return Key::kDown;
			case keyboard::kLeft:
			case keyboard::kA:
				return Key::kLeft;
			case keyboard::kRight:
			case keyboard::kD:
				return Key::kRight;
			case keyboard::kEnter:
			case keyboard::kPadEnter:
			case keyboard::kSpace:
				return Key::kAccept;
			case keyboard::kQ:
			case keyboard::kPageUp:
				return Key::kLastPage;
			case keyboard::kE:
			case keyboard::kPageDown:
				return Key::kNextPage;
			case keyboard::kR:
				return Key::kReset;
			case keyboard::kP:
				return Key::kResetPage;
			default:
				return {};
			}
		}
		bool Opens(RE::INPUT_DEVICE a_device, std::uint32_t a_id)
		{
			return a_device == RE::INPUT_DEVICE::kGamepad ? a_id == pad::kView : a_device == RE::INPUT_DEVICE::kKeyboard && a_id == keyboard::kF8;
		}
		bool Closes(RE::INPUT_DEVICE a_device, std::uint32_t a_id)
		{
			return Opens(a_device, a_id) || (a_device == RE::INPUT_DEVICE::kGamepad ? a_id == pad::kB || a_id == pad::kStart : a_id == keyboard::kEscape || a_id == keyboard::kTab);
		}
		bool Repeats(Key a_key) { return a_key == Key::kUp || a_key == Key::kDown || a_key == Key::kLeft || a_key == Key::kRight; }
		bool Runs(Key a_key) { return a_key == Key::kLeft || a_key == Key::kRight; }  // fast, and so without a sound each time

		void OnMouse(const RE::ButtonEvent& a_button)
		{
			const auto id = a_button.GetIDCode();
			if (id == mouse::kWheelUp || id == mouse::kWheelDown) {
				if (a_button.IsDown())
					Press(id == mouse::kWheelUp ? Key::kUp : Key::kDown);
				return;
			}
			if (id != mouse::kButton)
				return;
			const auto size = overlay::ScreenSize();
			const auto place = settings::Place(g.view, size.width, size.height);
			const float x = g.view.cursorX, y = g.view.cursorY;
			const auto along = [&](int a_row) {
				const auto& bar = place.bar[static_cast<std::size_t>(a_row)];
				if (g.screen.SetFraction(a_row, (x - bar.x) / bar.w))
					drone::SettingsChanged();
			};
			if (a_button.IsUp())
				g.dragging = -1;
			else if (g.dragging >= 0 && g.dragging < static_cast<int>(place.bar.size()))
				along(g.dragging);
			if (!a_button.IsDown())
				return;
			for (std::size_t i = 0; i < place.tab.size(); ++i) {
				if (place.tab[i].Has(x, y)) {
					g.screen.GoTo(static_cast<int>(i));
					Sound("UIMenuPrevNext");
					return;
				}
			}
			for (std::size_t i = 0; i < place.row.size() && place.list.Has(x, y); ++i) {
				if (!place.row[i].Has(x, y))
					continue;
				const int row = static_cast<int>(i);
				g.screen.Select(row);
				if (g.view.rows[i].kind != settings::Kind::kNumber) {
					const bool back = g.view.rows[i].kind == settings::Kind::kChoice && x < place.bar[i].x + place.bar[i].w * 0.3f;
					Press(back ? Key::kLeft : Key::kAccept);
				} else if (place.bar[i].Has(x, y)) {
					g.dragging = row;
					along(row);
				}
				return;
			}
		}

		void OnMouseMove(const RE::MouseMoveEvent& a_move)
		{
			const auto size = overlay::ScreenSize();
			auto& v = g.view;
			if (!std::exchange(v.cursor, true)) {
				v.cursorX = size.width * 0.5f;
				v.cursorY = size.height * 0.5f;
			}
			v.cursorX = std::clamp(v.cursorX + static_cast<float>(a_move.mouseInputX), 0.0f, size.width - 1.0f);
			v.cursorY = std::clamp(v.cursorY + static_cast<float>(a_move.mouseInputY), 0.0f, size.height - 1.0f);
			if (g.dragging >= 0)
				return;
			const auto place = settings::Place(v, size.width, size.height);
			for (std::size_t i = 0; i < place.row.size(); ++i)
				if (!place.more && place.row[i].Has(v.cursorX, v.cursorY))  // a list that scrolls would run away from it
					g.screen.Select(static_cast<int>(i));
		}

		void OnStick(float a_x, float a_y)
		{
			constexpr float kFar = 0.55f, kBack = 0.35f;
			const float pushed = std::max(std::fabs(a_x), std::fabs(a_y));
			if (pushed < (g.stick ? kBack : kFar)) {
				g.stick.reset();
				return;
			}
			g.view.cursor = false;
			const Key way = std::fabs(a_x) > std::fabs(a_y) ? (a_x > 0 ? Key::kRight : Key::kLeft) : (a_y > 0 ? Key::kUp : Key::kDown);
			const auto now = clock::now();
			if (g.stick != way) {
				g.stick = way;
				g.stickSince = now;
				g.stickBefore = 0;
				Press(way);
				return;
			}
			const float held = std::chrono::duration<float>(now - g.stickSince).count();
			Press(way, settings::Repeats(g.stickBefore, held, Runs(way)), Runs(way));
			g.stickBefore = held;
		}

		// Something of the game's own on top of the pause menu has the buttons.
		bool Covered(RE::UI* a_ui)
		{
			return a_ui->IsMenuOpen(RE::Console::MENU_NAME) || a_ui->IsMenuOpen(RE::MessageBoxMenu::MENU_NAME) || a_ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME);
		}

		void OnButton(const RE::ButtonEvent& a_button)
		{
			const auto device = a_button.GetDevice();
			const auto id = a_button.GetIDCode();
			if (device == RE::INPUT_DEVICE::kMouse) {
				OnMouse(a_button);
				return;
			}
			if (device != RE::INPUT_DEVICE::kGamepad && device != RE::INPUT_DEVICE::kKeyboard)
				return;
			g.view.cursor = false;
			const Held button{ device, id };
			if (a_button.IsDown() && Closes(device, id)) {
				g.letGo = button;
				Close();
				return;
			}
			const auto key = Meaning(device, id);
			if (!key)
				return;
			if (a_button.IsDown()) {
				g.before = 0;
				Press(*key);
			} else if (a_button.IsHeld() && menu::Repeats(*key)) {
				Press(*key, settings::Repeats(g.before, a_button.HeldDuration(), Runs(*key)), Runs(*key));
				g.before = a_button.HeldDuration();
			}
		}
	}

	bool TakeInput(RE::InputEvent* const* a_events)
	{
		// Which buttons to show, also for what opened the pause menu
		for (auto event = a_events ? *a_events : nullptr; event; event = event->next)
			if (const auto device = event->GetDevice(); device == RE::INPUT_DEVICE::kGamepad || device == RE::INPUT_DEVICE::kKeyboard)
				g.view.pad = device == RE::INPUT_DEVICE::kGamepad;
		auto ui = RE::UI::GetSingleton();
		if (!ui || !ui->IsMenuOpen(RE::JournalMenu::MENU_NAME)) {
			Close();
			g.letGo = {};
			return false;
		}
		const crash::Doing doing("the settings screen");
		if (Covered(ui))
			return false;
		bool ours = g.open;  // everything in one go belongs to whoever had the buttons when it came in
		bool kept = false;
		for (auto event = a_events ? *a_events : nullptr; event; event = event->next) {
			if (const auto button = event->AsButtonEvent()) {
				const auto device = button->GetDevice();
				const Held which{ device, button->GetIDCode() };
				if (which == g.letGo) {
					ours = true;
					kept = !button->IsUp();
					continue;
				}
				if (g.open) {
					OnButton(*button);
				} else if (button->IsDown() && Opens(device, which.id) && overlay::ScreenSize().width > 0) {
					ours = true;
					g.letGo = which;
					Open();
				}
				kept = kept || which == g.letGo;
			} else if (g.open && event->GetEventType() == RE::INPUT_EVENT_TYPE::kThumbstick) {
				const auto stick = static_cast<const RE::ThumbstickEvent*>(event);
				if (stick->idCode == pad::kLeftStick)
					OnStick(stick->xValue, stick->yValue);
			} else if (g.open && event->GetEventType() == RE::INPUT_EVENT_TYPE::kMouseMove) {
				OnMouseMove(*static_cast<const RE::MouseMoveEvent*>(event));
			}
		}
		if (!kept)
			g.letGo = {};
		return ours;
	}

	void Frame()
	{
		auto ui = RE::UI::GetSingleton();
		if (!ui || Covered(ui))
			return;
		auto& v = g.view;
		v.open = g.open;
		if (g.open) {
			g.screen.Fill(v);
			if (v.panel == settings::Panel::kRadio) {
				const auto& cfg = GetConfig();
				input::RawState in;
				const bool there = input::Poll({ cfg.joystickName, cfg.joystickIndex, cfg.allowGamepadFallback }, in);
				v.radio = there ? in.deviceName : "";
				v.live = there && in.live && !in.stale;
				v.controls = v.live ? ReadControls(in, cfg) : Controls{};
			}
		}
		overlay::ShowSettings(v);
	}
}
