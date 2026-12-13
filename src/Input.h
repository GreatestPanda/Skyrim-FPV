#pragma once
// Radio / gamepad input. Std-only header; implementation uses DirectInput 8 + XInput.
//
// An ELRS / EdgeTX radio in "USB Joystick (HID)" mode, or an ELRS TX module in
// "BLE Joystick" mode, shows up as a normal HID game controller. Under Proton the
// winmm API names every device "Wine joystick driver", so we use DirectInput, which
// reports the real product name (e.g. "ExpressLRS Joystick").

#include <cstdint>
#include <string>
#include <vector>

namespace sf::input
{
	inline constexpr int kNumAxes = 8;  // X Y Z Rx Ry Rz Slider1 Slider2

	struct RawState
	{
		bool connected{ false };
		bool isGamepad{ false };       // XInput fallback (Steam Deck sticks / Xbox pad)
		double axes[kNumAxes]{};       // normalised to [-1, 1]
		std::uint32_t buttons{ 0 };    // bit N = button N
		std::string deviceName;
	};

	struct Selector
	{
		std::string nameContains;      // comma separated, case-insensitive
		int index{ -1 };               // index into ListJoysticks(), -1 = by name
		bool allowGamepad{ false };    // fall back to the Deck's own sticks
	};

	// Lists all game controllers DirectInput can see, as "index: name (axes, buttons)".
	std::vector<std::string> ListJoysticks();

	// Polls the selected device. Rescans periodically if nothing is connected.
	bool Poll(const Selector& sel, RawState& out);

	// Forget the current device so the next Poll() rescans (call when a flight starts).
	void Reset();
}
