#pragma once
// Settings from Data/SKSE/Plugins/SkyrimFPV.ini, and the radio calibration next to it.
// Header is std-only so it can be shared between Windows-API and CommonLib translation units.

#include "FlightModel.h"

#include <string>

namespace sf
{
	// Where a switch comes from.
	struct SwitchSource
	{
		enum class Kind { kNone, kButton, kAxis } kind{ Kind::kNone };
		int index{ -1 };
		// Axis readings for on and off. It counts as on when it's nearer `on`, so any position of a 2- or
		// 3-way switch works, whichever way it rests.
		double on{ 1.0 };
		double off{ 0.0 };
	};

	struct AxisMap
	{
		int index{ 0 };  // 0=X 1=Y 2=Z 3=Rx 4=Ry 5=Rz 6=Slider1 7=Slider2 (DirectInput)
		bool invert{ false };
		double deadband{ 0.01 };
		// value = (raw - center) / range. Sticks: center = at rest, range = fully over (its sign is the
		// direction). Throttle: center = bottom, range = top - bottom, giving 0..1.
		double center{ 0.0 };
		double range{ 1.0 };
	};

	struct Config
	{
		// --- Input ---
		std::string joystickName{ "EdgeTX,OpenTX,ExpressLRS,ELRS,RadioMaster,Jumper,BetaFPV,TBS" };
		int joystickIndex{ -1 };             // -1 = pick by name
		bool allowGamepadFallback{ false };  // fly with the Deck's sticks if there's no radio
		bool debugInput{ false };
		bool calibrate{ false };             // run the calibration wizard on the next cast
		bool calibrated{ false };            // SkyrimFPV_Calibration.ini exists and makes sense

		AxisMap roll{ 0, false };
		AxisMap pitch{ 1, true };            // most radios report stick-forward as negative Y
		AxisMap throttle{ 2, false, 0.0, -1.0, 2.0 };
		AxisMap yaw{ 3, false };
		SwitchSource trigger{};
		SwitchSource abort{};

		// --- Flight ---
		FlightParams flight{};

		// --- Spells ---
		double maxFlightSeconds{ 0.0 };      // 0 = unlimited
		double maxRangeMeters{ 0.0 };        // Teleport; 0 = unlimited
		double weaponRangeMeters{ 300.0 };   // Kamikaze and Blaster; 0 = unlimited
		double collisionGraceSeconds{ 0.35 };
		double launchHeightMeters{ 2.2 };
		double launchForwardMeters{ 1.0 };
		std::string kamikazeSpell{ "Skyrim.esm|0x07A82B" };        // Fire Storm
		std::string blasterFallbackSpell{ "Skyrim.esm|0x02B96C" };  // Ice Spike
		std::string landingEffect{ "Skyrim.esm|0x07CD55" };        // what a summoned Daedra steps out of
		double blasterFireRate{ 4.0 };       // shots per second
		bool giveSpellOnLoad{ true };

		// --- Camera ---
		bool rollView{ true };               // lean the picture with the drone
		bool showSticks{ true };             // stick positions on screen while flying
		double fieldOfView{ 0.0 };           // while flying, in degrees; 0 = the game's own
	};

	Config& GetConfig();
	// Loads the INI at the given path, relative to the game's folder. Missing keys keep their defaults and
	// numbers that make no sense are pulled back into range.
	void LoadConfig(const std::string& a_ini);

	// Writes one line of the INI, for a setting changed in the game. The comments and everything else stay.
	void SaveSetting(const std::string& a_section, const std::string& a_key, const std::string& a_value);

	// Writes the wizard's result to SkyrimFPV_Calibration.ini, which updates never touch, and uses it.
	void SaveCalibration(const AxisMap& a_roll, const AxisMap& a_pitch, const AxisMap& a_yaw, const AxisMap& a_throttle,
		const SwitchSource& a_trigger);
}
