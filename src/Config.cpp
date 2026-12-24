#include "Config.h"

#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace sf
{
	Config& GetConfig()
	{
		static Config cfg;
		return cfg;
	}

	namespace
	{
		// Full paths, so they still work if another mod changes the current folder. Wide, because the game
		// can be in a folder whose name has no 8-bit form.
		std::wstring g_ini, g_calibration;

		std::wstring Widen(const std::string& s) { return { s.begin(), s.end() }; }  // ASCII only

		std::string ReadStr(const std::wstring& ini, const char* section, const std::string& key, const std::string& def)
		{
			wchar_t wide[512]{};
			GetPrivateProfileStringW(Widen(section).c_str(), Widen(key).c_str(), L"", wide, 512, ini.c_str());
			char text[1024]{};
			WideCharToMultiByte(CP_ACP, 0, wide, -1, text, sizeof(text) - 1, nullptr, nullptr);
			std::string s(text);
			if (const auto comment = s.find(';'); comment != std::string::npos)
				s.erase(comment);
			while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
				s.pop_back();
			return s.empty() ? def : s;
		}

		std::string Lower(std::string s)
		{
			std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return s;
		}

		// A number, or the default if there isn't one there.
		double ReadF(const std::wstring& ini, const char* section, const std::string& key, double def, double lo, double hi)
		{
			const auto s = ReadStr(ini, section, key, "");
			char* end = nullptr;
			const double v = std::strtod(s.c_str(), &end);
			return end == s.c_str() || !std::isfinite(v) ? def : std::clamp(v, lo, hi);
		}

		int ReadI(const std::wstring& ini, const char* section, const std::string& key, int def, int lo, int hi)
		{
			return static_cast<int>(std::lround(ReadF(ini, section, key, def, lo, hi)));
		}

		bool ReadB(const std::wstring& ini, const char* section, const std::string& key, bool def)
		{
			const auto s = Lower(ReadStr(ini, section, key, ""));
			return s.empty() ? def : s == "1" || s == "true" || s == "yes" || s == "on";
		}

		AxisMap ReadAxis(const std::wstring& ini, const std::string& name, AxisMap m)
		{
			m.index = ReadI(ini, "Input", name + "Axis", m.index, 0, 7);
			m.invert = ReadB(ini, "Input", name + "Invert", m.invert);
			m.deadband = ReadF(ini, "Input", name + "Deadband", m.deadband, 0.0, 0.5);
			m.center = ReadF(ini, "Input", name + "Center", m.center, -1.0, 1.0);
			m.range = ReadF(ini, "Input", name + "Range", m.range, -2.0, 2.0);
			if (std::fabs(m.range) < 0.05)
				m.range = 1.0;
			return m;
		}

		// Formats: none | button:3 | axis:4 | axis:4:low | axis:4:on=1.00:off=-1.00
		SwitchSource ReadSwitch(const std::wstring& ini, const char* key, SwitchSource s)
		{
			const auto v = Lower(ReadStr(ini, "Input", key, ""));
			if (v.empty())
				return s;
			s = {};
			if (v.starts_with("button:")) {
				s.kind = SwitchSource::Kind::kButton;
				s.index = std::atoi(v.c_str() + 7);
			} else if (v.starts_with("axis:")) {
				s.kind = SwitchSource::Kind::kAxis;
				s.index = std::atoi(v.c_str() + 5);
				if (v.find(":low") != std::string::npos)
					s.on = -1.0;
				if (const auto p = v.find(":on="); p != std::string::npos)
					s.on = std::strtod(v.c_str() + p + 4, nullptr);
				if (const auto p = v.find(":off="); p != std::string::npos)
					s.off = std::strtod(v.c_str() + p + 5, nullptr);
			}
			return s;
		}

		std::string SwitchText(const SwitchSource& s)
		{
			char text[64] = "none";
			if (s.kind == SwitchSource::Kind::kButton)
				std::snprintf(text, sizeof(text), "button:%d", s.index);
			else if (s.kind == SwitchSource::Kind::kAxis)
				std::snprintf(text, sizeof(text), "axis:%d:on=%.2f:off=%.2f", s.index, s.on, s.off);
			return text;
		}

		Rates ReadRates(const std::wstring& ini, const std::string& axis, Rates r)
		{
			r.rcRate = ReadF(ini, "Rates", axis + "RcRate", r.rcRate, 0.0, 3.0);
			r.superRate = ReadF(ini, "Rates", axis + "SuperRate", r.superRate, 0.0, 0.99);
			r.expo = ReadF(ini, "Rates", axis + "Expo", r.expo, 0.0, 1.0);
			return r;
		}

		void ReadControls(Config& c, const std::wstring& ini)
		{
			c.roll = ReadAxis(ini, "Roll", c.roll);
			c.pitch = ReadAxis(ini, "Pitch", c.pitch);
			c.throttle = ReadAxis(ini, "Throttle", c.throttle);
			c.yaw = ReadAxis(ini, "Yaw", c.yaw);
			c.trigger = ReadSwitch(ini, "DetonateSwitch", c.trigger);
		}
	}

	void SaveSetting(const std::string& a_section, const std::string& a_key, const std::string& a_value)
	{
		if (!g_ini.empty())
			WritePrivateProfileStringW(Widen(a_section).c_str(), Widen(a_key).c_str(), Widen(a_value).c_str(), g_ini.c_str());
	}

	void SaveCalibration(const AxisMap& a_roll, const AxisMap& a_pitch, const AxisMap& a_yaw, const AxisMap& a_throttle,
		const SwitchSource& a_trigger)
	{
		const auto put = [](const std::string& key, const std::string& value) {
			WritePrivateProfileStringW(L"Input", Widen(key).c_str(), Widen(value).c_str(), g_calibration.c_str());
		};
		const auto axis = [&](const std::string& name, const AxisMap& a_from, AxisMap& a_to) {
			char number[32];
			put(name + "Axis", std::to_string(a_from.index));
			put(name + "Invert", "0");
			std::snprintf(number, sizeof(number), "%.4f", a_from.center);
			put(name + "Center", number);
			std::snprintf(number, sizeof(number), "%.4f", a_from.range);
			put(name + "Range", number);
			const double deadband = a_to.deadband;
			a_to = a_from;
			a_to.deadband = deadband;
		};
		auto& c = GetConfig();
		axis("Roll", a_roll, c.roll);
		axis("Pitch", a_pitch, c.pitch);
		axis("Yaw", a_yaw, c.yaw);
		axis("Throttle", a_throttle, c.throttle);
		put("DetonateSwitch", SwitchText(a_trigger));
		WritePrivateProfileStringW(L"Calibration", L"Done", L"1", g_calibration.c_str());
		// Asked for in the INI: done now, or it would run again every time the game starts.
		if (c.calibrate)
			WritePrivateProfileStringW(L"Input", L"Calibrate", L"0", g_ini.c_str());
		c.trigger = a_trigger;
		c.calibrate = false;
		c.calibrated = true;
	}

	void LoadConfig(const std::string& a_ini)
	{
		wchar_t full[2048]{};
		const DWORD length = GetFullPathNameW(Widen(a_ini).c_str(), 2048, full, nullptr);
		g_ini = length > 0 && length < 2048 ? full : Widen(a_ini);
		g_calibration = g_ini;
		if (const auto dot = g_calibration.rfind(L".ini"); dot != std::wstring::npos)
			g_calibration.insert(dot, L"_Calibration");

		const auto& ini = g_ini;
		auto& c = GetConfig();
		c = {};
		c.joystickName = ReadStr(ini, "Input", "JoystickName", c.joystickName);
		c.joystickIndex = ReadI(ini, "Input", "JoystickIndex", c.joystickIndex, -1, 63);
		c.allowGamepadFallback = ReadB(ini, "Input", "AllowGamepadFallback", c.allowGamepadFallback);
		c.debugInput = ReadB(ini, "Input", "DebugInput", c.debugInput);
		c.calibrate = ReadB(ini, "Input", "Calibrate", c.calibrate);
		ReadControls(c, ini);
		c.abort = ReadSwitch(ini, "AbortSwitch", c.abort);

		auto& f = c.flight;
		f.roll = ReadRates(ini, "Roll", f.roll);
		f.pitch = ReadRates(ini, "Pitch", f.pitch);
		f.yaw = ReadRates(ini, "Yaw", f.yaw);
		f.massKg = ReadF(ini, "Quad", "MassKg", f.massKg, 0.05, 50.0);
		f.maxThrustN = ReadF(ini, "Quad", "MaxThrustN", f.maxThrustN, 0.0, 5000.0);
		f.motorTau = ReadF(ini, "Quad", "MotorResponse", f.motorTau, 0.001, 1.0);
		f.rateTau = ReadF(ini, "Quad", "RateResponse", f.rateTau, 0.001, 1.0);
		f.gravity = ReadF(ini, "Quad", "Gravity", f.gravity, 0.0, 50.0);
		f.dragQuad.x = ReadF(ini, "Quad", "DragSide", f.dragQuad.x, 0.0, 10.0);
		f.dragQuad.y = ReadF(ini, "Quad", "DragForward", f.dragQuad.y, 0.0, 10.0);
		f.dragQuad.z = ReadF(ini, "Quad", "DragVertical", f.dragQuad.z, 0.0, 10.0);
		f.dragLinear = ReadF(ini, "Quad", "DragLinear", f.dragLinear, 0.0, 10.0);
		f.throttleMid = ReadF(ini, "Quad", "ThrottleMid", f.throttleMid, 0.01, 0.99);
		f.throttleExpo = ReadF(ini, "Quad", "ThrottleExpo", f.throttleExpo, 0.0, 1.0);
		f.idleThrottle = ReadF(ini, "Quad", "IdleThrottle", f.idleThrottle, 0.0, 0.5);
		f.cameraUptiltDeg = ReadF(ini, "Quad", "CameraUptiltDeg", f.cameraUptiltDeg, -90.0, 90.0);

		constexpr double kNoLimit = 1e9;
		c.maxFlightSeconds = ReadF(ini, "Spell", "MaxFlightSeconds", c.maxFlightSeconds, 0.0, kNoLimit);
		c.maxRangeMeters = ReadF(ini, "Spell", "MaxRangeMeters", c.maxRangeMeters, 0.0, kNoLimit);
		c.weaponRangeMeters = ReadF(ini, "Spell", "WeaponRangeMeters", c.weaponRangeMeters, 0.0, kNoLimit);
		c.collisionGraceSeconds = ReadF(ini, "Spell", "CollisionGraceSeconds", c.collisionGraceSeconds, 0.0, 5.0);
		c.launchHeightMeters = ReadF(ini, "Spell", "LaunchHeightMeters", c.launchHeightMeters, 0.5, 20.0);
		c.launchForwardMeters = ReadF(ini, "Spell", "LaunchForwardMeters", c.launchForwardMeters, 0.0, 20.0);
		c.kamikazeSpell = ReadStr(ini, "Spell", "KamikazeSpell", c.kamikazeSpell);
		c.blasterFallbackSpell = ReadStr(ini, "Spell", "BlasterFallbackSpell", c.blasterFallbackSpell);
		c.landingEffect = ReadStr(ini, "Spell", "LandingEffect", c.landingEffect);
		c.blasterFireRate = ReadF(ini, "Spell", "BlasterFireRate", c.blasterFireRate, 0.5, 20.0);
		c.giveSpellOnLoad = ReadB(ini, "Spell", "GiveSpellOnLoad", c.giveSpellOnLoad);

		c.rollView = ReadB(ini, "Camera", "RollView", c.rollView);
		c.showSticks = ReadB(ini, "Camera", "ShowSticks", c.showSticks);
		c.fieldOfView = ReadF(ini, "Camera", "FieldOfView", c.fieldOfView, 0.0, 150.0);
		if (c.fieldOfView > 0.0)
			c.fieldOfView = std::max(c.fieldOfView, 30.0);

		// The wizard's result overrides the stick and switch mapping above.
		if (ReadB(g_calibration, "Calibration", "Done", false)) {
			ReadControls(c, g_calibration);
			// A throttle that rests at exactly zero was "calibrated" before the radio had sent anything (a
			// fault in older builds): its bottom half does nothing. Run the wizard again.
			c.calibrated = std::fabs(c.throttle.center) > 0.001;
		}
	}
}
