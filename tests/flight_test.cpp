// Host-side sanity tests for the flight model (no Skyrim needed).
// Build: g++ -std=c++20 -O2 -I../src flight_test.cpp ../src/FlightModel.cpp -o flight_test
#include "FlightModel.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace sf;

static int failures = 0;
#define CHECK(cond, ...)                                   \
	do {                                                   \
		if (!(cond)) {                                     \
			std::printf("FAIL: " __VA_ARGS__);             \
			std::printf("\n");                             \
			++failures;                                    \
		} else {                                           \
			std::printf("ok:   " __VA_ARGS__);             \
			std::printf("\n");                             \
		}                                                  \
	} while (0)

static Vec3 Forward(const FlightModel& fm) { return fm.state.q.Rotate({ 0, 1, 0 }); }
static Vec3 Right(const FlightModel& fm) { return fm.state.q.Rotate({ 1, 0, 0 }); }

int main()
{
	// Betaflight rate math: rc 1.0 / super 0.7 / expo 0 should give ~667 deg/s at full stick
	const double full = BetaflightRate(1.0, Rates{ 1.0, 0.7, 0.0 });
	CHECK(std::fabs(full - 666.67) < 1.0, "full-stick rate %.1f deg/s (expect ~667)", full);
	CHECK(BetaflightRate(0.0, Rates{}) == 0.0, "centre stick gives zero rate");

	// Hover throttle: weight / maxThrust
	{
		FlightModel fm;
		fm.Reset({ 0, 0, 10 }, 0);
		fm.armed = true;
		const double hover = fm.params.massKg * fm.params.gravity / fm.params.maxThrustN;
		for (int i = 0; i < 2000; ++i) fm.Step({ 0, 0, 0, hover }, 1.0 / 60);
		CHECK(std::fabs(fm.state.vel.z) < 0.1, "hover throttle %.3f holds altitude (vz=%.3f)", hover, fm.state.vel.z);
	}

	// Free fall when disarmed
	{
		FlightModel fm;
		fm.Reset({ 0, 0, 100 }, 0);
		for (int i = 0; i < 60; ++i) fm.Step({}, 1.0 / 60);
		CHECK(fm.state.pos.z < 96 && fm.state.pos.z > 94, "disarmed free fall ~4.9 m in 1 s (z=%.2f)", fm.state.pos.z);
	}

	// Pitch forward -> nose goes down, drone accelerates forward (+Y with yaw 0)
	{
		FlightModel fm;
		fm.Reset({ 0, 0, 50 }, 0);
		fm.armed = true;
		fm.Step({ 0, 0.8, 0, 0.1 }, 0.1);  // nose-down flick (~35 deg)
		CHECK(Forward(fm).z < -0.1, "pitch stick forward tilts nose down (fwd.z=%.2f)", Forward(fm).z);
		for (int i = 0; i < 120; ++i) fm.Step({ 0, 0, 0, 0.5 }, 1.0 / 60);
		CHECK(fm.state.vel.y > 5, "then flies forward (vy=%.1f m/s)", fm.state.vel.y);
	}

	// Roll right -> right side goes down
	{
		FlightModel fm;
		fm.Reset({ 0, 0, 50 }, 0);
		fm.armed = true;
		fm.Step({ 0.3, 0, 0, 0.2 }, 0.1);
		CHECK(Right(fm).z < -0.1, "roll right drops right side (right.z=%.2f)", Right(fm).z);
	}

	// Yaw right -> clockwise from above: forward (+Y) swings towards +X (east)
	{
		FlightModel fm;
		fm.Reset({ 0, 0, 50 }, 0);
		fm.armed = true;
		fm.Step({ 0, 0, 0.3, 0.2 }, 0.1);
		CHECK(Forward(fm).x > 0.1, "yaw right turns nose east (fwd.x=%.2f)", Forward(fm).x);
	}

	// Full-throttle dive at 60 deg tilt: top speed should be in a believable 5" quad range
	{
		FlightModel fm;
		fm.Reset({ 0, 0, 1000 }, 0);
		fm.state.q = Quat::AxisAngle({ 1, 0, 0 }, -60.0 * 3.14159265 / 180.0);
		fm.armed = true;
		for (int i = 0; i < 600; ++i) fm.Step({ 0, 0, 0, 1.0 }, 1.0 / 60);
		const double spd = fm.state.vel.Length();
		CHECK(spd > 25 && spd < 60, "top speed %.1f m/s (%.0f km/h)", spd, spd * 3.6);
	}

	// Full flip should take well under a second at full stick
	{
		FlightModel fm;
		fm.Reset({ 0, 0, 50 }, 0);
		fm.armed = true;
		double t = 0;
		double prevUpZ = 1;
		bool passedInverted = false;
		while (t < 2.0) {
			fm.Step({ 1.0, 0, 0, 0.3 }, 1.0 / 240);
			t += 1.0 / 240;
			const double upZ = fm.state.q.Rotate({ 0, 0, 1 }).z;
			if (upZ < -0.9) passedInverted = true;
			if (passedInverted && upZ > 0.99 && prevUpZ <= upZ) break;
			prevUpZ = upZ;
		}
		CHECK(passedInverted && t < 0.9, "full-stick roll completes 360 in %.2f s", t);
	}

	// Camera uptilt points the view above the nose
	{
		FlightModel fm;
		fm.Reset({}, 0);
		const Vec3 camFwd = fm.CameraOrientation().Rotate({ 0, 1, 0 });
		CHECK(camFwd.z > 0.4 && camFwd.z < 0.45, "25 deg camera uptilt (cam fwd z=%.3f)", camFwd.z);
	}

	std::printf("\n%s (%d failure%s)\n", failures ? "FAILED" : "ALL PASSED", failures, failures == 1 ? "" : "s");
	return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
