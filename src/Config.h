#pragma once
// Settings loaded from Data/SKSE/Plugins/SkyrimFPV.ini
// Header is std-only so it can be shared between Windows-API and CommonLib translation units.

#include "FlightModel.h"

#include <string>

namespace sf
{
	// Where a switch (arm / detonate / abort) comes from.
	struct SwitchSource
	{
		enum class Kind { kNone, kButton, kAxis } kind{ Kind::kNone };
		int index{ -1 };
		bool invert{ false };  // axis: active when LOW instead of high
	};

	struct AxisMap
	{
		int index{ 0 };       // 0=X 1=Y 2=Z 3=Rx 4=Ry 5=Rz 6=Slider1 7=Slider2 (DirectInput)
		bool invert{ false };
		double deadband{ 0.01 };
		// Calibration: value = (raw - center) / range.  Sticks: center = rest, range = full-deflection
		// offset (sign = direction).  Throttle: center = raw at bottom, range = top - bottom (0..1 out).
		double center{ 0.0 };
		double range{ 1.0 };
	};

	struct Config
	{
		// --- Input ---
		std::string joystickName{ "EdgeTX,OpenTX,ExpressLRS,ELRS,RadioMaster,Jumper,BetaFPV,TBS" };
		int joystickIndex{ -1 };        // -1 = pick by name, else winmm id 0..15
		bool allowGamepadFallback{ false };  // true = fly with the Deck's sticks if no radio
		bool debugInput{ false };
		bool calibrate{ false };        // run the calibration wizard on the next cast
		bool calibrated{ false };       // set once SkyrimFPV_Calibration.ini exists

		AxisMap roll{ 0, false };
		AxisMap pitch{ 1, true };       // most radios report stick-forward as negative Y
		AxisMap throttle{ 2, false, 0.0, -1.0, 2.0 };
		AxisMap yaw{ 3, false };

		SwitchSource arm{};             // none = auto-arm once throttle is low
		SwitchSource detonate{};
		SwitchSource abort{};
		SwitchSource fire{};            // ice spikes while held (radio SD switch)

		// --- Flight ---
		FlightParams flight{};

		// --- Spell behaviour ---
		double maxFlightSeconds{ 0.0 };  // 0 = unlimited
		double maxRangeMeters{ 0.0 };   // 0 = unlimited
		double collisionGraceSeconds{ 0.35 };
		double launchHeightMeters{ 2.2 };
		double launchForwardMeters{ 1.0 };
		std::string payloadSpell{ "Skyrim.esm|0x01C789" };  // vanilla Fireball
		double explosionDamage{ 500.0 };                     // 10x Fire Rune (50)
		std::string iceSpell{ "Skyrim.esm|0x02B96C" };       // vanilla Ice Spike
		double fireRate{ 4.0 };                              // ice spikes per second

		// Physical fairy: a tiny spectral atronach that rides with the camera so the world can see,
		// chase and attack it.
		bool physicalFairy{ true };
		double fairyHealth{ 30.0 };                          // fragile
		double fairyScale{ 0.25 };
		double fairyGraceSeconds{ 5.0 };                     // can't be hurt right after summoning
		bool fairyInvincible{ true };                        // only contact ends a flight
		std::string fairyBody{ "Skyrim.esm|0x023AA6" };      // summoned Flame Atronach
		bool giveSpellOnLoad{ true };   // testing: spell given directly (SlowBlink disabled)

		// --- SlowBlink encounter ---
		bool slowBlinkEnabled{ false };  // off until the encounter is reworked
		std::string slowBlinkLocation{ "Riverwood" };      // camp appears on first arrival here
		double slowBlinkDistanceFeet{ 60.0 };
		double slowBlinkSideFeet{ 35.0 };                  // + = right of the road, - = left
		std::string slowBlinkPlaceAt{ "19603.36, -47322.13" };  // "x,y" or "x,y,z"; empty = near player
		std::string slowBlinkRobe{ "Apprentice Robes" };  // vanilla item name, empty = template clothes
		std::string campfireForm;                         // optional "Plugin|FormID" overrides
		std::string cookingSpitForm;
		bool invertCameraQuat{ false };  // flip if yaw/pitch appear mirrored in game
		bool showSticks{ true };         // on-screen stick gimbals while flying
	};

	Config& GetConfig();
	// Loads the INI at the given path. Missing keys keep their defaults.
	void LoadConfig(const std::string& iniPath);

	// Writes the wizard's result to SkyrimFPV_Calibration.ini (never touched by the installer)
	// and applies it to the live config.
	void SaveCalibration(const AxisMap& a_roll, const AxisMap& a_pitch, const AxisMap& a_yaw, const AxisMap& a_throttle,
		const SwitchSource& a_fire, const SwitchSource& a_detonate);
}
