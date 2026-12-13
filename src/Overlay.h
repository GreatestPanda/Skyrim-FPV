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
		int kind{ 0 };               // 0 fire, 1 ice, 2 lightning (title + colour)
		float health{ -1.0f };       // fairy health 0..1, or < 0 to hide the health bar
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
