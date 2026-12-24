#pragma once
// What the mod draws on top of the game's picture, with Dear ImGui: the flight display, the settings screen, and
// "with SlowBlink" on the title screen. The display's meters are thin bars with pointed ends, like Skyrim's own.
// Std-only header.

#include "Settings.h"

#include <string>

namespace sf::overlay
{
	struct Gauge
	{
		bool visible{ false };
		bool veil{ false };          // fade the picture to black (while the way back home loads)
		float fraction{ 1.0f };      // 1 = full flight time left, 0 = empty
		float secondsLeft{ 0.0f };
		bool firing{ false };
		int kind{ 0 };               // 0 Teleport, 1 Kamikaze, 2 Blaster (title + color)
		float distance{ 0 };         // meters from where it was cast
		float range{ 0 };            // its limit, or 0 for none (hides the distance meter)
		bool trigger{ false };       // the trigger switch is on
		std::string weapon;          // Blaster: the spell the trigger fires
		bool showTimer{ true };      // false = unlimited flight: no time bar

		// Live stick positions for the on-screen gimbals (for people watching).
		bool showSticks{ true };
		float roll{ 0 }, pitch{ 0 }, yaw{ 0 };  // -1..1 (pitch +1 = stick forward)
		float throttle{ 0 };                    // 0..1

		// A message in the middle of the screen (empty = none), with a bar under it for progress 0..1.
		std::string prompt;
		float promptProgress{ -1.0f };  // below 0 = no bar
	};

	// a_swapChain: IDXGISwapChain*, a_device: ID3D11Device*. Safe to call once at startup.
	void Install(void* a_swapChain, void* a_device);
	// Call every frame while flying, from the game thread. Without news for half a second (a menu, a
	// loading screen) the gauge goes away by itself.
	void SetGauge(const Gauge& a_gauge);
	// Call every frame while Skyrim's title screen shows. It goes away by itself as well.
	void ShowTitle();
	// Call every frame while the pause menu is open. Goes away by itself, too.
	void ShowSettings(const settings::View& a_view);
	// In pixels, as of the last picture. Zero if nothing has been drawn yet.
	struct Size
	{
		float width, height;
	};
	Size ScreenSize();
}
