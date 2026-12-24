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
		// The device has sent something since it was opened. Until then every axis reads exactly centered:
		// half throttle, and every switch in the middle.
		bool live{ false };
		// Connected, but it isn't sending: these are its last real readings (the Steam overlay is open).
		bool stale{ false };
		bool isGamepad{ false };       // XInput fallback (Steam Deck sticks / Xbox pad)
		double axes[kNumAxes]{};       // normalized to [-1, 1]
		std::uint32_t buttons{ 0 };    // bit N = button N
		std::string deviceName;
	};

	// Every axis exactly centered isn't a radio, it's DirectInput without data: right after opening the
	// device, and under Proton whenever the Steam overlay is open. Marks a_now as live, or replaces it with
	// the last real reading, if there has been one.
	inline void KeepReal(RawState& a_now, RawState& a_last)
	{
		bool silent = a_now.buttons == 0;
		for (const double axis : a_now.axes)
			silent = silent && axis == 0.0;
		if (!silent) {
			a_now.live = true;
			a_last = a_now;
		} else if (a_last.live) {
			a_now = a_last;
			a_now.stale = true;
		}
	}

	struct Selector
	{
		std::string nameContains;      // comma separated, case-insensitive
		int index{ -1 };               // index into ListJoysticks(), -1 = by name
		bool allowGamepad{ false };    // fall back to the Deck's own sticks
	};

	// Lists all game controllers DirectInput can see, as "index: name (axes, buttons)".
	std::vector<std::string> ListJoysticks();

	// Opens the right radio, unless it's already open and answering. Looking for controllers takes a
	// moment, so call this when a save has loaded and when a flight starts, not every frame.
	void Prepare(const Selector& sel);

	// Reads the device. Looks for it again every two seconds if nothing is connected.
	bool Poll(const Selector& sel, RawState& out);
}
