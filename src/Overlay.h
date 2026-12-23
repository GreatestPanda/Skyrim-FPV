#pragma once
// On-screen flight gauge, drawn with Dear ImGui on top of the game's D3D11 frame.
// Styled after Skyrim's enemy health bar under the compass: a thin bar with pointed
// ends that drains toward the centre, with the name above it. Std-only header.

#include <string>

namespace sf::overlay
{
	struct Gauge
	{
		bool visible{ false };
		float fraction{ 1.0f };      // 1 = full flight time left, 0 = empty
		float secondsLeft{ 0.0f };
		bool armed{ false };
		bool firing{ false };
		int kind{ 0 };               // 0 Teleport, 1 Kamikaze, 2 Blaster (title + colour)
		float distance{ 0 };         // metres from where it was cast
		float range{ 0 };            // its limit, or 0 for none (hides the distance meter)
		bool trigger{ false };       // the trigger switch is on
		std::string weapon;          // Blaster: the spell the trigger fires
		bool showTimer{ true };      // false = unlimited flight: no time bar

		// Live stick positions for the on-screen gimbals (for people watching).
		bool showSticks{ true };
		float roll{ 0 }, pitch{ 0 }, yaw{ 0 };  // -1..1 (pitch +1 = stick forward)
		float throttle{ 0 };                    // 0..1

		// Calibration wizard prompt (empty = none) and its hold progress 0..1.
		std::string prompt;
		float promptProgress{ 0 };
	};

	// a_swapChain: IDXGISwapChain*, a_device: ID3D11Device*. Safe to call once at startup.
	void Install(void* a_swapChain, void* a_device);
	// Called from the game thread whenever the flight state changes (every frame while flying).
	void SetGauge(const Gauge& a_gauge);
}
