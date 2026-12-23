#pragma once
// From what the radio sends to what the pilot means.
// Pure C++ with no game or Windows dependencies so it can be unit-tested on any platform.

#include "Config.h"
#include "FlightModel.h"
#include "Input.h"

#include <algorithm>
#include <cmath>

namespace sf
{
	struct Controls
	{
		Sticks sticks{};
		bool trigger{ false };
		bool abort{ false };
	};

	inline double StickValue(const input::RawState& a_in, const AxisMap& a_map)
	{
		if (a_map.index < 0 || a_map.index >= input::kNumAxes)
			return 0.0;
		const double v = std::clamp((a_in.axes[a_map.index] - a_map.center) / a_map.range, -1.0, 1.0);
		const double past = std::fabs(v) - a_map.deadband;  // starts from zero at the edge of the deadband
		if (past <= 0.0)
			return 0.0;
		const double out = past / (1.0 - a_map.deadband);
		return (v < 0.0) != a_map.invert ? -out : out;
	}

	inline double ThrottleValue(const input::RawState& a_in, const AxisMap& a_map)
	{
		if (a_map.index < 0 || a_map.index >= input::kNumAxes)
			return 0.0;
		const double t = std::clamp((a_in.axes[a_map.index] - a_map.center) / a_map.range, 0.0, 1.0);
		return a_map.invert ? 1.0 - t : t;
	}

	inline bool SwitchOn(const input::RawState& a_in, const SwitchSource& a_switch)
	{
		switch (a_switch.kind) {
		case SwitchSource::Kind::kButton:
			return a_switch.index >= 0 && a_switch.index < 32 && ((a_in.buttons >> a_switch.index) & 1u);
		case SwitchSource::Kind::kAxis:
			if (a_switch.index < 0 || a_switch.index >= input::kNumAxes)
				return false;
			return std::fabs(a_in.axes[a_switch.index] - a_switch.on) < std::fabs(a_in.axes[a_switch.index] - a_switch.off);
		default:
			return false;
		}
	}

	inline Controls ReadControls(const input::RawState& a_in, const Config& a_cfg)
	{
		if (a_in.isGamepad) {  // its layout is fixed (see Input.cpp) and has nothing to do with the radio's
			constexpr std::uint32_t kRB = 0x0200, kLB = 0x0100;
			constexpr double kDrift = 0.08;  // thumbsticks rarely rest at exactly zero
			return { { StickValue(a_in, { 0, false, kDrift }), StickValue(a_in, { 1, true, kDrift }), StickValue(a_in, { 3, false, kDrift }),
						 ThrottleValue(a_in, { 2, false, 0.0, -1.0, 2.0 }) },
				(a_in.buttons & kRB) != 0, (a_in.buttons & kLB) != 0 };
		}
		return { { StickValue(a_in, a_cfg.roll), StickValue(a_in, a_cfg.pitch), StickValue(a_in, a_cfg.yaw), ThrottleValue(a_in, a_cfg.throttle) },
			SwitchOn(a_in, a_cfg.trigger), SwitchOn(a_in, a_cfg.abort) };
	}

	// For when the radio goes quiet: attitude held and the throttle where it was, or off.
	inline Controls HandsOff(const Controls& a_last, bool a_power) { return { { 0, 0, 0, a_power ? a_last.sticks.throttle : 0.0 }, false, false }; }
}
