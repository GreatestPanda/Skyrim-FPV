// Host-side sanity tests for the flight model (no Skyrim needed).
// Build: g++ -std=c++20 -O2 -I../src flight_test.cpp ../src/FlightModel.cpp -o flight_test
#include "FlightModel.h"
#include "WorldStream.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <utility>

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

	// World streaming: a 5x5 grid follows the carried player and new cells take time to load.
	// Fly long, hard lines across the map and count how long the drone is anywhere without collision.
	{
		using namespace sf::stream;
		CHECK(CellIndex(-1.0) == -1 && CellIndex(4095.0) == 0 && CellIndex(4096.0) == 1, "cell index floors negatives");
		CHECK(Overshoot(100, 100, 0, 0) == 0 && Overshoot(5096, 100, 0, 0) == 1000 && Overshoot(100, -500, 0, 0) == 500,
			"overshoot measures distance outside a cell");

		constexpr double kUnits = 70.0, kDt = 1.0 / 60;
		struct Result { double uncovered; double metres; bool onlyLoadedMoves; bool recovered; };
		// speed in m/s; weave = heading swing; stall = a one-off freeze of all loading, in seconds
		const auto fly = [&](double speed, double loadSeconds, double weave, double stall) {
			Vec3 pos{ 100, 100, 0 }, player = pos, lead{};
			std::map<std::pair<int, int>, double> readyAt;
			int gx = 0, gy = 0;
			double t = 0, sinceMove = 1e9, metres = 0;
			bool clean = true;
			const auto fill = [&](double delay) {
				std::map<std::pair<int, int>, double> next;
				for (int x = gx - 2; x <= gx + 2; ++x)
					for (int y = gy - 2; y <= gy + 2; ++y) {
						const auto it = readyAt.find({ x, y });
						next[{ x, y }] = it != readyAt.end() ? it->second : std::max(t, t > 30 && t < 30 + stall ? 30 + stall : 0.0) + delay;
					}
				readyAt = next;
			};
			const auto ready = [&](const Vec3& p) {
				const auto it = readyAt.find({ CellIndex(p.x), CellIndex(p.y) });
				return it != readyAt.end() && it->second <= t;
			};
			fill(0);
			int uncovered = 0;
			for (; t < 180; t += kDt) {
				const double h = weave * std::sin(t * 0.8);
				const Vec3 vel{ std::sin(h) * speed * kUnits, std::cos(h) * speed * kUnits, 0 };
				pos += vel * kDt;
				metres += speed * kDt;
				lead = UpdateLead(lead, vel, kDt);
				player = Anchor(player, pos + lead, ready);
				clean = clean && ready(player);
				uncovered += !ready(pos);
				if ((sinceMove += kDt) > 0.75 && Overshoot(player.x, player.y, gx, gy) > kRecenterOvershoot) {
					gx = CellIndex(player.x);
					gy = CellIndex(player.y);
					sinceMove = 0;
					fill(loadSeconds);
				}
			}
			return Result{ uncovered * kDt, metres, clean, ready(pos) };
		};
		for (const double speed : { 15.0, 28.0, 45.0 })
			for (const double weave : { 0.0, 1.2 })
				for (const double load : { 0.5, 1.5, 2.5 }) {
					const auto r = fly(speed, load, weave, 0);
					CHECK(r.uncovered == 0 && r.onlyLoadedMoves, "%2.0f m/s, %s, %.1f s loads: %.1f km, %.1f s without collision", speed,
						weave > 0 ? "weaving " : "straight", load, r.metres / 1000, r.uncovered);
				}
		// Coming home from 300 m: hop back through loaded cells, as the Kamikaze and Blaster do.
		for (const double load : { 0.5, 1.5 }) {
			const Vec3 home{ 100, 100, 0 };
			Vec3 player{ 100, 100 + 300 * kUnits, 0 };
			int cy = CellIndex(player.y);
			std::map<int, double> readyAt;
			double t = 0, sinceMove = 1e9;
			for (int y = cy - 2; y <= cy + 2; ++y) readyAt[y] = 0;
			const auto ready = [&](const Vec3& p) {
				const auto it = readyAt.find(CellIndex(p.y));
				return it != readyAt.end() && it->second <= t;
			};
			for (; t < 6 && !(cy == 0 && ready(home)); t += kDt) {
				player = Anchor(player, home, ready);
				if ((sinceMove += kDt) > 0.75 && Overshoot(player.x, player.y, 0, cy) > 0) {
					cy = CellIndex(player.y);
					sinceMove = 0;
					std::map<int, double> next;
					for (int y = cy - 2; y <= cy + 2; ++y) next[y] = readyAt.count(y) ? readyAt[y] : t + load;
					readyAt = next;
				}
			}
			CHECK(cy == 0, "back home from 300 m in %.1f s with %.1f s loads, no loading screen", t, load);
		}
		const auto r = fly(28, 1.0, 0, 8);
		CHECK(r.recovered && r.onlyLoadedMoves, "8 s loading freeze at 28 m/s: %.1f s without collision, then it catches up", r.uncovered);
	}

	std::printf("\n%s (%d failure%s)\n", failures ? "FAILED" : "ALL PASSED", failures, failures == 1 ? "" : "s");
	return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
