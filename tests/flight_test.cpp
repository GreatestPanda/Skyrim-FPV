// The flight model, its timing, and how the world is loaded around it. No Skyrim needed.
#include "FlightModel.h"
#include "Timing.h"
#include "WorldStream.h"
#include "check.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <random>
#include <utility>

using namespace sf;

static Vec3 Forward(const FlightModel& fm) { return fm.state.q.Rotate({ 0, 1, 0 }); }
static Vec3 Right(const FlightModel& fm) { return fm.state.q.Rotate({ 1, 0, 0 }); }

int main()
{
	// Betaflight rate math: rc 1.0 / super 0.7 / expo 0 should give ~667 deg/s at full stick
	const double full = BetaflightRate(1.0, Rates{ 1.0, 0.7, 0.0 });
	CHECK(std::fabs(full - 666.67) < 1.0, "full-stick rate %.1f deg/s (expect ~667)", full);
	CHECK(BetaflightRate(0.0, Rates{}) == 0.0, "center stick gives zero rate");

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

	// Cruising at a steady speed, the distance covered per frame must follow the frame time exactly: any
	// rounding to fixed steps shows up as judder.
	{
		FlightModel fm;
		fm.Reset({ 0, 0, 100 }, 0);
		fm.params.dragQuad = {};
		fm.params.dragLinear = 0;
		fm.state.vel = { 0, 28, 0 };
		double worst = 0;
		for (int i = 0; i < 500; ++i) {
			const double dt = i % 3 ? 1.0 / 60 : 1.0 / 57, before = fm.state.pos.y;
			fm.Step({}, dt);
			worst = std::max(worst, std::fabs((fm.state.pos.y - before) / dt / 28.0 - 1.0));
		}
		CHECK(worst < 1e-9, "distance per frame follows the frame time (worst error %.1e)", worst);
		const double before = fm.state.pos.y;
		fm.Step({}, 0.0);
		CHECK(fm.state.pos.y == before, "no time, no movement");
		fm.Step({}, 0.24);
		CHECK(std::fabs((fm.state.pos.y - before) / 0.24 - 28.0) < 1e-9, "a quarter-second hitch doesn't slow the drone down");
	}

	// Looking along a direction with a level horizon
	{
		double worst = 0, tilt = 0;
		for (const Vec3 d : { Vec3{ 0, 1, 0 }, Vec3{ 1, 0, 0 }, Vec3{ -3, -2, 1 }, Vec3{ 5, -1, -4 }, Vec3{ 0, 0, 2 }, Vec3{ 0, 0, -2 } }) {
			const Quat q = LookAlong(d);
			const Vec3 f = q.Rotate({ 0, 1, 0 }), r = q.Rotate({ 1, 0, 0 });
			worst = std::max(worst, (f - d * (1.0 / d.Length())).Length());
			tilt = std::max(tilt, std::fabs(r.z));
		}
		CHECK(worst < 1e-9 && tilt < 1e-9, "looks along any direction with a level horizon (errors %.1e, %.1e)", worst, tilt);
	}

	// Frame times: the wobble goes, no time is lost or invented, and real changes come straight through.
	{
		std::mt19937 rng(7);
		std::normal_distribution<double> wobble(0.0, 0.0012);
		FrameClock clock;
		double in = 0, out = 0, before = 0, inVar = 0, outVar = 0, mostHeld = 0;
		constexpr int kFrames = 6000;
		for (int i = 0; i < kFrames; ++i) {
			const double late = wobble(rng), measured = 1.0 / 60 + late - before;  // each frame a bit early or late
			before = late;
			const double smooth = clock.Next(measured);
			in += measured;
			out += smooth;
			inVar += (measured - 1.0 / 60) * (measured - 1.0 / 60);
			outVar += (smooth - 1.0 / 60) * (smooth - 1.0 / 60);
			mostHeld = std::max(mostHeld, std::fabs(clock.Held()));
		}
		CHECK(std::sqrt(outVar) < 0.15 * std::sqrt(inVar), "frame wobble cut from %.2f to %.2f ms", 1000 * std::sqrt(inVar / kFrames),
			1000 * std::sqrt(outVar / kFrames));
		CHECK(std::fabs(in - out - clock.Held()) < 1e-9 && mostHeld < 0.02, "no time lost over %.0f s (never more than %.1f ms behind)", in,
			1000 * mostHeld);

		// From 60 to 50 frames a second, too close together to tell from wobble at first
		clock.Reset();
		for (int i = 0; i < 100; ++i)
			clock.Next(1.0 / 60);
		double most = 0;
		double step = 0, last = 1.0 / 60;
		for (int i = 0; i < 300; ++i) {
			const double dt = clock.Next(1.0 / 50);
			most = std::max(most, dt);
			step = std::max(step, std::fabs(dt - last));
			last = dt;
		}
		CHECK(most < 1.06 / 50 && step < 0.0005 && std::fabs(last - 0.02) < 1e-5 && std::fabs(clock.Held()) < 1e-4,
			"50 fps after 60: eases over (at most %.1f ms, %.2f ms per frame)", 1000 * most, 1000 * step);

		clock.Reset();
		for (int i = 0; i < 100; ++i)
			clock.Next(1.0 / 60);
		CHECK(clock.Next(0.05) == 0.05, "a slow frame counts in full");
		CHECK(std::fabs(clock.Next(1.0 / 60) - 1.0 / 60) < 1e-9, "and is over straight away");
		double worst = 0;
		for (int i = 0; i < 20; ++i)
			worst = std::max(worst, std::fabs(clock.Next(1.0 / 30) - 1.0 / 30));
		CHECK(worst < 1e-9, "half the frame rate is picked up at once");
	}

	// The world: 5x5 cells around the camera, and new ones take time to load. Fly long, hard lines across
	// the map. The player goes along and must never be in a cell that isn't loaded.
	{
		using namespace sf::stream;
		CHECK(CellIndex(-1.0) == -1 && CellIndex(4095.0) == 0 && CellIndex(4096.0) == 1, "cell index floors negatives");

		constexpr double kUnits = 70.0, kDt = 1.0 / 60;
		struct World
		{
			double load;  // seconds a cell takes
			double now{ 0 };
			double frozenFrom{ 1e9 }, frozenTo{ 0 };
			int gx{ 1000000 }, gy{ 0 };
			std::map<std::pair<int, int>, double> readyAt{};

			void Follow(const Vec3& a_camera)
			{
				const int x0 = CellIndex(a_camera.x), y0 = CellIndex(a_camera.y);
				if (x0 == gx && y0 == gy)
					return;
				std::map<std::pair<int, int>, double> next;
				const double start = now >= frozenFrom && now < frozenTo ? frozenTo : now;
				for (int x = x0 - 2; x <= x0 + 2; ++x)
					for (int y = y0 - 2; y <= y0 + 2; ++y) {
						const auto it = readyAt.find({ x, y });
						next[{ x, y }] = it != readyAt.end() ? it->second : gx == 1000000 ? 0.0 : start + load;
					}
				readyAt = std::move(next);
				gx = x0;
				gy = y0;
			}
			bool Ready(const Vec3& a_at) const
			{
				const auto it = readyAt.find({ CellIndex(a_at.x), CellIndex(a_at.y) });
				return it != readyAt.end() && it->second <= now;
			}
		};
		struct Result
		{
			double uncovered, km;
			int unloaded, elsewhere;
		};
		// speed in m/s; weave = heading swing; freeze = a one-off stop of all loading, in seconds
		const auto fly = [&](double speed, double load, double weave, double freeze) {
			World world{ load };
			world.frozenFrom = 30;
			world.frozenTo = 30 + freeze;
			Vec3 drone{ 100, 100, 0 }, player = drone;
			Result r{};
			world.Follow(drone);
			for (; world.now < 180; world.now += kDt) {
				const double heading = weave * std::sin(world.now * 0.8);
				drone += Vec3{ std::sin(heading), std::cos(heading), 0 } * (speed * kUnits * kDt);
				r.km += speed * kDt / 1000;
				player = Anchor(player, drone + Vec3{ 0, 0, 8000 }, [&](const Vec3& p) { return world.Ready(p); });
				r.unloaded += !world.Ready(player);
				r.elsewhere += world.Ready(drone) && (CellIndex(player.x) != CellIndex(drone.x) || CellIndex(player.y) != CellIndex(drone.y));
				r.uncovered += world.Ready(drone) ? 0 : kDt;
				world.Follow(drone);
			}
			return r;
		};
		for (const double speed : { 15.0, 28.0, 45.0 })
			for (const double weave : { 0.0, 1.2 })
				for (const double load : { 0.5, 1.5, 2.4 }) {
					const auto r = fly(speed, load, weave, 0);
					CHECK(r.uncovered == 0 && r.unloaded == 0 && r.elsewhere == 0,
						"%2.0f m/s, %s, %.1f s loads: %.1f km with collision all the way, player in the drone's own cell", speed,
						weave > 0 ? "weaving " : "straight", load, r.km);
				}
		const auto r = fly(28, 1.0, 0, 8);
		CHECK(r.uncovered > 0 && r.uncovered < 8 && r.elsewhere == 0, "8 s loading freeze at 28 m/s: %.1f s without collision, then it catches up", r.uncovered);

		// Coming home from 300 m: the camera and the player leap back through loaded cells together.
		for (const double meters : { 100.0, 200.0, 300.0 })
			for (const double load : { 0.1, 0.5, 1.0 }) {
				World world{ load };
				const Vec3 home{ 100, 100, 0 };
				Vec3 player{ 100, 100 + meters * kUnits, 0 };
				world.Follow(player);
				int unloaded = 0;
				bool there = false;
				for (; world.now < 10 && !there; world.now += kDt) {
					player = Anchor(player, home, [&](const Vec3& p) { return world.Ready(p); });
					unloaded += !world.Ready(player);
					there = (player - home).Length() < 1.0;
					world.Follow(player);
				}
				CHECK(there && unloaded == 0 && world.now < 0.1 + 2.5 * load, "back home from %.0f m in %.2f s with %.1f s loads", meters, world.now, load);
			}
	}

	return Finish();
}
