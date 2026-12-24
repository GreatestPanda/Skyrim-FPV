#include "Drone.h"

#include "Blaster.h"
#include "Calibration.h"
#include "Caster.h"
#include "Config.h"
#include "Controls.h"
#include "CrashTrail.h"
#include "FlightModel.h"
#include "Input.h"
#include "Overlay.h"
#include "Portal.h"
#include "Timing.h"
#include "Trigger.h"
#include "View.h"
#include "World.h"
#include "WorldStream.h"

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <format>
#include <string>
#include <utility>

namespace sf::drone
{
	namespace
	{
		using clock = std::chrono::steady_clock;

		enum class Phase
		{
			kIdle,
			kFlying,
			kBlast,    // Kamikaze: the caster is at the impact and sets off the Fire Storm
			kLanding,  // the caster is being put down, or back where they stood
		};

		// Everything about one flight. A new one for every launch, so nothing carries over.
		struct Flight
		{
			Phase phase{ Phase::kIdle };
			Kind kind{ Kind::kTeleport };
			FlightModel model{};
			FrameClock pace{};
			clock::time_point lastStep{};
			Vec3 origin{};           // m; the range counts from here
			double time{ 0 };        // s in the air

			// --- radio ---
			Controls controls{};
			bool heard{ false };     // it has sent something
			double waiting{ 0 };     // s without a word from it
			bool calibrating{ false };
			Calibration wizard{};
			TriggerGate gate{};
			bool triggerWas{ false };
			bool firing{ false };

			// --- impacts ---
			RE::NiPoint3 checked{};  // everything up to here has been checked for collisions
			RE::NiPoint3 ground{};   // the last solid ground seen below
			double sinceGround{ 0 };

			// --- the end ---
			double phaseTime{ 0 };
			RE::NiPoint3 spot{};     // where the caster will stand
			bool findGround{ false };  // ...on the ground below that
			bool bringCamera{ false };  // the camera goes there too
			bool veil{ false };
			bool handedOver{ false };
			bool fellBack{ false };
			int settled{ 0 };
			double sinceMove{ 1e9 };
			double sinceLog{ 0 };
			RE::NiPoint3 blast{};
			int blastFrames{ 0 };
			bool blastCast{ false };
		} g;

		// The first moments after a landing.
		struct Aftermath
		{
			RE::NiPoint3 spot{};
			int checks{ 0 };
			double nextCheck{ 0 };
			bool corrected{ false };
			double noFall{ 0 };
		} g_after;

		clock::time_point g_lastFrame{};
		double g_sinceReport{ 0 };
		double g_played{ 0 };  // s, without menus and loading screens
		int g_flights{ 0 };
		std::string g_radioName;  // the one they were last told about
		RE::SpellItem* g_payload{ nullptr };
		// Set from the spell-cast event, on whatever thread that runs; -1 = nothing to launch.
		std::atomic<int> g_launch{ -1 };

		double Seconds(clock::duration a_time) { return std::chrono::duration<double>(a_time).count(); }

		void Notify(const std::string& a_text)
		{
			RE::SendHUDMessage::ShowHUDMessage(a_text.c_str());
			SKSE::log::info("{}", a_text);
		}

		const char* Name(Kind a_kind)
		{
			switch (a_kind) {
			case Kind::kKamikaze:
				return "FPV Kamikaze";
			case Kind::kBlaster:
				return "FPV Blaster";
			default:
				return "FPV Teleport";
			}
		}

		input::Selector Radio()
		{
			const auto& cfg = GetConfig();
			return { cfg.joystickName, cfg.joystickIndex, cfg.allowGamepadFallback };
		}

		RE::NiPoint3 ToPoint(const Vec3& a_direction)
		{
			return { static_cast<float>(a_direction.x), static_cast<float>(a_direction.y), static_cast<float>(a_direction.z) };
		}

		Vec3 ToVec(const RE::NiPoint3& a_point) { return { a_point.x, a_point.y, a_point.z }; }

		RE::NiPoint3 DroneAt() { return world::ToGame(g.model.state.pos); }

		void ShowDroneView() { view::SetPose({ DroneAt(), g.model.CameraOrientation() }); }

		overlay::Gauge BaseGauge()
		{
			overlay::Gauge gauge{};
			gauge.visible = true;
			gauge.kind = static_cast<int>(g.kind);
			gauge.showTimer = false;
			gauge.showSticks = false;
			return gauge;
		}

		// ---------------- the end of a flight ----------------

		void StartPhase(Phase a_phase)
		{
			g.phase = a_phase;
			g.phaseTime = 0;
			g.settled = 0;
			g.sinceMove = 1e9;
			g.sinceLog = 0;
			g.firing = false;
			blaster::Unload();
			overlay::SetGauge({});
		}

		// Teleport: they'll stand on the ground below where it struck.
		void Land(const RE::NiPoint3& a_at, RE::NiPoint3 a_direction)
		{
			StartPhase(Phase::kLanding);
			g.spot = a_at;
			if (a_direction.Unitize() > 1e-3f) {  // step back out of what it hit
				g.spot -= a_direction * 50.0f;
				g.spot.z += 20.0f;
			}
			g.findGround = true;
			SKSE::log::info("Landing: flight ended at ({:.0f}, {:.0f}, {:.0f}) after {:.1f} s", a_at.x, a_at.y, a_at.z, g.time);
		}

		// Kamikaze and Blaster: back where they stood.
		void ReturnHome()
		{
			StartPhase(Phase::kLanding);
			g.spot = caster::Home() + RE::NiPoint3{ 0.0f, 0.0f, 2.0f };
			g.bringCamera = true;
			g.fellBack = true;  // there's nowhere better to fall back to
			g.veil = !world::Ready(g.spot);  // unloaded behind them: getting back takes a moment
			SKSE::log::info("Returning home{}", g.veil ? " through unloaded cells" : "");
		}

		void Detonate(const RE::NiPoint3& a_at, RE::NiPoint3 a_direction)
		{
			StartPhase(Phase::kBlast);
			a_direction.Unitize();
			g.blast = a_at - a_direction * 40.0f;
			// Watch from a little way back along the line it came in on, or as far back as there's room.
			constexpr float kStandOff = 450.0f, kClearance = 30.0f;
			view::Pose from{ g.blast - a_direction * kStandOff, g.model.CameraOrientation() };
			if (RE::NiPoint3 wall{}; world::Cast(g.blast, from.at, wall, false, false) == world::Ray::kHit)
				from.at = wall + a_direction * kClearance;
			// Keep the drone's own view if the blast is in it; the camera's tilt can point it well above.
			constexpr double kInView = 0.82;  // cosine of 35 degrees
			const Vec3 toBlast = ToVec(g.blast - from.at);
			if (toBlast.Length() > 1.0 && from.look.Rotate({ 0, 1, 0 }).Dot(toBlast) < kInView * toBlast.Length())
				from.look = LookAlong(toBlast);
			view::SetPose(from);
		}

		// What happens when it hits something, or the trigger says so.
		void Strike(const RE::NiPoint3& a_at, const RE::NiPoint3& a_direction)
		{
			switch (g.kind) {
			case Kind::kTeleport:
				Land(a_at, a_direction);
				break;
			case Kind::kKamikaze:
				Detonate(a_at, a_direction);
				break;
			case Kind::kBlaster:
				ReturnHome();
				break;
			}
		}

		// Ends without an impact.
		void EndQuietly(const char* a_message)
		{
			Notify(a_message);
			if (g.kind == Kind::kTeleport)
				Land(DroneAt(), {});
			else
				ReturnHome();
		}

		// Lets go of everything at once: the game itself has moved on.
		void Drop(const char* a_why, bool a_loading = false)
		{
			if (g.phase == Phase::kIdle)
				return;
			SKSE::log::info("Flight dropped: {}", a_why);
			a_loading ? blaster::Forget() : blaster::Unload();
			overlay::SetGauge({});
			view::Drop();
			caster::End();
			g = {};
			g_after = {};
		}

		// The caster is at the impact, so they cast the real Fire Storm there themselves: their perks, their kill.
		void UpdateBlast(double a_dt)
		{
			constexpr double kWatch = 1.2, kGiveUp = 3.0;
			const crash::Doing doing("the blast");
			caster::KeepSafe(true);
			g.phaseTime += a_dt;
			if (world::Ready(g.blast)) {
				caster::GoTo(g.blast);
				if (!g.blastCast && ++g.blastFrames >= 2 && RE::PlayerCharacter::GetSingleton()->Get3D(false)) {  // one frame to arrive
					if (caster::CastHere(g_payload))
						SKSE::log::info("{} at ({:.0f}, {:.0f}, {:.0f})", g_payload->GetName(), g.blast.x, g.blast.y, g.blast.z);
					else
						SKSE::log::error("Kamikaze spell not cast ({})", g_payload ? "no caster" : "not found");
					g.blastCast = true;
					g.phaseTime = 0;
				}
			}
			if (g.phaseTime < (g.blastCast ? kWatch : kGiveUp))
				return;
			if (g.blastCast)
				caster::Dispel(g_payload);  // nothing of it may follow them home
			else
				SKSE::log::error("Kamikaze spell not cast: the impact never loaded");
			ReturnHome();
		}

		// Drops the landing spot to the ground below it. False while that can't be told yet.
		bool FindLandingGround()
		{
			constexpr double kLoads = 5.0;
			constexpr float kAbove = 20000.0f;
			if (!world::Ready(g.spot) && g.phaseTime < kLoads)
				return false;  // the camera is there, so it's on its way
			RE::NiPoint3 ground{};
			auto ray = world::FindGround(g.spot, ground);
			if (ray == world::Ray::kClear && world::Outdoors())  // through the terrain before it had loaded: look from above
				ray = world::FindGround(g.spot + RE::NiPoint3{ 0.0f, 0.0f, kAbove }, ground);
			if (ray == world::Ray::kBusy && g.phaseTime < kLoads)
				return false;
			const bool found = ray == world::Ray::kHit;
			g.spot = (found ? ground : g.ground) + RE::NiPoint3{ 0.0f, 0.0f, 10.0f };
			g.bringCamera = !found;
			g.findGround = false;
			SKSE::log::info("Landing at ({:.0f}, {:.0f}, {:.0f}){}", g.spot.x, g.spot.y, g.spot.z,
				found ? "" : ": no ground below, so the last ground it flew over");
			return true;
		}

		void FinishLanding()
		{
			caster::NoFall();
			caster::End();
			if (g.kind == Kind::kTeleport)
				portal::Open(view::FirstPerson());
			view::GiveBack();
			overlay::SetGauge({});
			g_after = { g.spot, 3, 1.2, false, 3.0 };
			SKSE::log::info("Landed after {:.2f} s", g.phaseTime);
			g = {};
		}

		// Once a frame after a flight. The view is only handed back when the world around the spot, and the
		// player's own body, are loaded: doing it sooner can crash the game.
		void UpdateLanding(double a_dt)
		{
			constexpr double kFade = 0.15, kVeilAfter = 0.5, kMoveAfter = 4.0, kMoveRetry = 3.0, kGiveUp = 12.0;
			constexpr int kSettleFrames = 4;
			const crash::Doing doing("landing");
			caster::KeepSafe();
			g.phaseTime += a_dt;
			g.sinceMove += a_dt;
			if (g.phaseTime > kVeilAfter)
				g.veil = true;
			if (g.veil) {
				overlay::Gauge veil{};
				veil.veil = true;
				overlay::SetGauge(veil);
				if (g.bringCamera && g.phaseTime < kFade)
					return;  // out of sight first
			}
			if (g.findGround && !FindLandingGround())
				return;

			const bool there = caster::GoTo(g.spot);
			if (g.bringCamera) {
				// Home at once if it's still loaded. Otherwise in leaps as far as the loaded cells reach: the
				// game loads around the camera, and must never be left with a player outside what it has loaded.
				constexpr RE::NiPoint3 kEyes{ 0.0f, 0.0f, 120.0f };
				const bool home = (g.spot - caster::Home()).Length() < 10.0f;
				view::SetPose(there && home ? view::Home() : view::Pose{ caster::At() + kEyes, view::Home().look });
			}
			if (!there && g.phaseTime > kMoveAfter && g.sinceMove > kMoveRetry) {
				g.sinceMove = 0;
				caster::MoveTo(g.spot);
			}
			if (there && !g.handedOver) {
				g.handedOver = true;
				caster::HandOver(g.spot);
			}

			const bool ready = there && caster::InPlace(g.spot);
			g.settled = ready ? g.settled + 1 : 0;
			g.sinceLog += a_dt;
			if (!ready && g.sinceLog > 1.0) {
				g.sinceLog = 0;
				SKSE::log::info("Landing waits: there {}, loaded {}, in place {}", there, world::Ready(g.spot), caster::InPlace(g.spot));
			}
			if (g.settled >= kSettleFrames) {
				FinishLanding();
			} else if (g.phaseTime > kGiveUp && !g.fellBack) {
				SKSE::log::warn("The landing spot didn't load; back to where they were cast from");
				g.fellBack = true;
				g.phaseTime = 0;
				g.handedOver = false;
				g.bringCamera = true;
				g.spot = caster::Home() + RE::NiPoint3{ 0.0f, 0.0f, 2.0f };
			} else if (g.phaseTime > kGiveUp) {
				SKSE::log::error("Landing timed out; handing back control anyway");
				FinishLanding();
			}
		}

		// The game can put the player back where their body last was. If they aren't where they landed, send
		// them there again.
		void CheckLanded(double a_dt)
		{
			if (g_after.checks <= 0)
				return;
			g_after.nextCheck -= a_dt;
			if (g_after.nextCheck > 0.0)
				return;
			constexpr float kStrayed = 1200.0f;  // more than anyone runs in the time between checks
			const auto at = caster::At();
			const bool strayed = std::hypot(at.x - g_after.spot.x, at.y - g_after.spot.y) > kStrayed;
			SKSE::log::info("After landing: player at ({:.0f}, {:.0f}, {:.0f}){}", at.x, at.y, at.z, strayed ? " - WRONG PLACE, moving" : "");
			if (!strayed) {
				g_after.checks = 0;
				return;
			}
			--g_after.checks;
			g_after.nextCheck = 1.2;
			g_after.noFall = 3.0;
			g_after.corrected = true;
			caster::MoveTo(g_after.spot);
		}

		// ---------------- in the air ----------------

		// Reads the radio. False while the drone has to wait: no data yet, or the calibration wizard is running.
		bool ReadPilot(double a_dt)
		{
			constexpr double kPromptAfter = 0.7, kGiveUp = 20.0, kHoldPower = 0.5;
			const crash::Doing doing("reading the radio");
			const auto& cfg = GetConfig();
			input::RawState in;
			input::Poll(Radio(), in);

			if (static double since = 0; cfg.debugInput && (since += a_dt) > 1.0) {
				since = 0;
				Notify(std::format("{} | 0:{:+.2f} 1:{:+.2f} 2:{:+.2f} 3:{:+.2f} 4:{:+.2f} 5:{:+.2f} 6:{:+.2f} 7:{:+.2f} | btn {:08X}{}",
					in.connected ? in.deviceName : "NO INPUT", in.axes[0], in.axes[1], in.axes[2], in.axes[3], in.axes[4], in.axes[5], in.axes[6],
					in.axes[7], in.buttons, in.stale ? " (old)" : in.live ? "" : " (nothing yet)"));
			}

			const bool fresh = in.connected && in.live && !in.stale;
			g.waiting = fresh ? 0.0 : g.waiting + a_dt;
			g.heard = g.heard || fresh;

			if (!g.heard || g.calibrating) {
				auto gauge = BaseGauge();
				if (!fresh) {
					if (g.waiting > kGiveUp) {
						EndQuietly("Skyrim FPV: the radio isn't sending anything");
						return false;
					}
					if (g.waiting > kPromptAfter)
						gauge.prompt = in.connected ? "Waiting for your radio. Move a stick" : "Radio not responding. Check the connection";
				} else {
					const auto state = g.wizard.Update(in, a_dt);
					gauge.prompt = g.wizard.Prompt();
					gauge.promptProgress = g.wizard.Progress();
					if (state == Calibration::State::kGivenUp) {
						EndQuietly("Radio calibration cancelled. Cast again to start over");
						return false;
					}
					if (state == Calibration::State::kDone) {
						const auto& r = g.wizard.GetResult();
						SaveCalibration(r.roll, r.pitch, r.yaw, r.throttle, r.trigger);
						g.calibrating = false;
						Notify("Radio calibrated. Fly!");
					}
				}
				overlay::SetGauge(gauge);
				if (!g.heard || g.calibrating)
					return false;
			}

			if (fresh)
				g.controls = ReadControls(in, cfg);
			else  // hold on for a moment; if the link is really gone, motors off like any failsafe
				g.controls = HandsOff(g.controls, in.connected || g.waiting < kHoldPower);

			const bool on = g.controls.trigger;
			const bool counts = g.gate.Update(fresh, on, a_dt);
			if (fresh && std::exchange(g.triggerWas, on) != on)
				SKSE::log::info("Trigger {}{}", on ? "on" : "off", on && !counts ? " (doesn't count until it has been off)" : "");
			g.firing = g.kind == Kind::kBlaster && counts;
			g.controls.trigger = counts;
			return true;
		}

		// Where it might hit something. True if it did.
		bool Collide(const RE::NiPoint3& a_at, const RE::NiPoint3& a_moved)
		{
			constexpr float kClearOfCaster = 350.0f;  // 5 m: not whoever is standing next to them
			if (g.time <= GetConfig().collisionGraceSeconds)
				return false;
			const bool creatures = (a_at - caster::Home()).Length() > kClearOfCaster;
			// Everything since the last checked point, and a little ahead, so thin things still register.
			RE::NiPoint3 ahead = a_at - g.checked;
			if (ahead.Unitize() > 0.0f) {
				RE::NiPoint3 hit{};
				const auto ray = world::Cast(g.checked, a_at + ahead * 10.0f, hit, creatures);
				if (ray == world::Ray::kHit) {
					Strike(hit, a_moved);
					return true;
				}
				if (ray == world::Ray::kClear)
					g.checked = a_at;
			}
			if (creatures && world::TouchingCreature(a_at)) {
				Strike(a_at, a_moved);
				return true;
			}
			return false;
		}

		bool OutOfBounds(const RE::NiPoint3& a_at, const RE::NiPoint3& a_moved, double a_distance, double a_range)
		{
			const auto& cfg = GetConfig();
			if (cfg.maxFlightSeconds > 0.0 && g.time > cfg.maxFlightSeconds) {
				EndQuietly("Out of flight time");
				return true;
			}
			if (a_range > 0.0 && a_distance > a_range) {
				SKSE::log::info("Out of range at {:.0f} m", a_distance);
				if (g.kind == Kind::kKamikaze)
					Strike(a_at, a_moved);
				else
					EndQuietly("Out of range");
				return true;
			}
			return false;
		}

		void ShowGauge(double a_distance, double a_range)
		{
			const auto& cfg = GetConfig();
			const auto& sticks = g.controls.sticks;
			auto gauge = BaseGauge();
			gauge.distance = static_cast<float>(a_distance);
			gauge.range = static_cast<float>(a_range);
			gauge.showTimer = cfg.maxFlightSeconds > 0.0;
			gauge.secondsLeft = static_cast<float>(cfg.maxFlightSeconds - g.time);
			gauge.fraction = static_cast<float>(1.0 - g.time / std::max(1.0, cfg.maxFlightSeconds));
			gauge.showSticks = cfg.showSticks;
			gauge.roll = static_cast<float>(sticks.roll);
			gauge.pitch = static_cast<float>(sticks.pitch);
			gauge.yaw = static_cast<float>(sticks.yaw);
			gauge.throttle = static_cast<float>(sticks.throttle);
			gauge.trigger = g.triggerWas;
			gauge.firing = g.firing;
			if (g.kind == Kind::kBlaster)
				gauge.weapon = blaster::SpellName();
			if (g.waiting > 0.5)
				gauge.prompt = "Radio signal lost";
			else if (g.triggerWas && !g.gate.Ready() && g.time > 1.0 && g.time < 5.0)
				gauge.prompt = "Trigger is still on. Flip it off to arm it";
			overlay::SetGauge(gauge);
		}

		// Shows whether the world is keeping up with the drone.
		void Report(const RE::NiPoint3& a_at, double a_dt)
		{
			g_sinceReport += a_dt;
			if (g_sinceReport < (g.time < 6.0 ? 0.5 : 5.0))
				return;
			g_sinceReport = 0;
			const auto& sticks = g.controls.sticks;
			SKSE::log::info("Flying {:.0f} s, {:.0f} km/h | throttle {:.2f} roll {:+.2f} pitch {:+.2f} yaw {:+.2f}", g.time,
				g.model.state.vel.Length() * 3.6, sticks.throttle, sticks.roll, sticks.pitch, sticks.yaw);
			auto tes = RE::TES::GetSingleton();
			auto here = world::CellAt(a_at);
			auto cell = RE::PlayerCharacter::GetSingleton()->GetParentCell();
			auto where = cell && cell->IsExteriorCell() ? cell->GetCoordinates() : nullptr;
			SKSE::log::info("World: drone cell ({}, {}) state {} | player cell ({}, {}) | grid ({}, {}) | ground {:.0f} below | rays skipped {}",
				stream::CellIndex(a_at.x), stream::CellIndex(a_at.y), here ? static_cast<int>(here->cellState.get()) : -1,
				where ? where->cellX : 0, where ? where->cellY : 0, tes ? tes->currentGridX : 0, tes ? tes->currentGridY : 0,
				a_at.z - g.ground.z, world::RaysSkipped());
		}

		void Step(double a_dt)
		{
			const auto& cfg = GetConfig();
			if (!ReadPilot(a_dt)) {
				if (g.phase == Phase::kFlying)
					ShowDroneView();
				return;
			}
			if (g.controls.abort) {
				EndQuietly("Flight ended");
				return;
			}

			const RE::NiPoint3 before = DroneAt();
			g.model.armed = true;  // from the moment it's summoned
			g.model.Step(g.controls.sticks, a_dt);  // never held back by loading: the pilot's line is sacred
			g.time += a_dt;
			const RE::NiPoint3 at = DroneAt();
			const RE::NiPoint3 moved = at - before;
			caster::Carry(at);

			g.sinceGround += a_dt;
			if (g.sinceGround > 0.25 && world::Ready(at)) {
				g.sinceGround = 0;
				if (RE::NiPoint3 ground{}; world::FindGround(at, ground) == world::Ray::kHit)
					g.ground = ground;
			}

			if (g.controls.trigger && g.kind != Kind::kBlaster) {
				SKSE::log::info("Ended by the trigger after {:.1f} s", g.time);
				Strike(at, moved.Length() > 0.5f ? moved : ToPoint(g.model.state.q.Rotate({ 0, 1, 0 })));
				return;
			}
			const double distance = (g.model.state.pos - g.origin).Length();
			const double range = g.kind == Kind::kTeleport ? cfg.maxRangeMeters : cfg.weaponRangeMeters;
			if (Collide(at, moved) || OutOfBounds(at, moved, distance, range))
				return;
			ShowDroneView();
			ShowGauge(distance, range);
			Report(at, a_dt);
		}

		// ---------------- launch ----------------

		// In front of the caster at head height, or short of whatever is in the way.
		RE::NiPoint3 LaunchPoint(const RE::PlayerCharacter* a_player)
		{
			constexpr float kEyes = 120.0f, kClearance = 25.0f;
			const auto& cfg = GetConfig();
			const float heading = a_player->GetAngleZ();  // clockwise from north (+Y)
			const RE::NiPoint3 forward{ std::sin(heading), std::cos(heading), 0.0f };
			const RE::NiPoint3 eyes = a_player->GetPosition() + RE::NiPoint3{ 0.0f, 0.0f, kEyes };
			const RE::NiPoint3 point = a_player->GetPosition() + forward * static_cast<float>(cfg.launchForwardMeters * world::kUnitsPerMeter) +
			                           RE::NiPoint3{ 0.0f, 0.0f, static_cast<float>(cfg.launchHeightMeters * world::kUnitsPerMeter) };
			RE::NiPoint3 wall{};
			if (world::Cast(eyes, point, wall, false, false) != world::Ray::kHit)
				return point;
			RE::NiPoint3 back = eyes - wall;
			const float room = back.Unitize();
			return wall + back * std::min(kClearance, room);
		}

		void Launch(Kind a_kind)
		{
			const crash::Doing doing("launching");
			if (g.phase != Phase::kIdle) {
				SKSE::log::info("Not launched: another flight is still {}", g.phase == Phase::kFlying ? "in the air" : "landing");
				return;
			}
			auto player = RE::PlayerCharacter::GetSingleton();
			if (view::InFreeCamera()) {
				Notify("Skyrim FPV: leave the free camera (tfc) before casting");
				return;
			}
			if (view::Riding()) {
				Notify("Skyrim FPV: dismount before casting");
				return;
			}

			// No radio, no flight: never fly on the Deck's own sticks by accident.
			input::Prepare(Radio());
			input::RawState in;
			if (!input::Poll(Radio(), in)) {
				for (const auto& controller : input::ListJoysticks())
					SKSE::log::info("Controller {}", controller);
				Notify("Skyrim FPV: no radio found. Connect it, then cast again.");
				return;
			}

			const auto& cfg = GetConfig();
			const auto stands = player->GetPosition();
			SKSE::log::info("Cell checks {}", world::CheckCellStates(stands) ? "on" : "OFF: unexpected cell data");
			const auto start = LaunchPoint(player);
			g = {};
			g.kind = a_kind;
			g.model.params = cfg.flight;
			g.model.Reset(world::ToMeters(start), -static_cast<double>(player->GetAngleZ()));  // right-handed yaw = -heading
			g.origin = g.model.state.pos;
			g.checked = start;
			g.ground = stands;
			g.calibrating = !in.isGamepad && (cfg.calibrate || !cfg.calibrated);
			caster::Begin();
			if (!view::Take()) {
				caster::End();
				g = {};
				Notify("Skyrim FPV: could not take over the camera (see SkyrimFPV.log)");
				return;
			}
			if (a_kind == Kind::kBlaster)
				blaster::Load();
			ShowDroneView();
			g_after = {};
			g_sinceReport = 0;
			g.lastStep = clock::now();
			g.phase = Phase::kFlying;
			++g_flights;
			SKSE::log::info("{} launched, flying with {}", Name(a_kind), in.deviceName);
			if (std::exchange(g_radioName, in.deviceName) != in.deviceName)
				Notify(std::format("{} ({})", Name(a_kind), in.deviceName));
		}

		// Tells from the log alone how far a session got, and whether memory was running out.
		void Heartbeat(double a_dt)
		{
			constexpr double kEvery = 60.0;
			const auto before = std::floor(g_played / kEvery);
			g_played += a_dt;
			if (std::floor(g_played / kEvery) == before)
				return;
			const auto memory = crash::MemoryNow();
			SKSE::log::info("Played {:.0f} min, {} flights | memory: game {:.1f} GB, {:.1f} GB left", g_played / 60.0, g_flights, memory.game, memory.left);
		}

		bool Paused(RE::UI* a_ui) { return a_ui->GameIsPaused(); }
		bool Loading(RE::UI* a_ui) { return a_ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME); }
	}

	void SetPayload(RE::SpellItem* a_spell) { g_payload = a_spell; }
	void RequestLaunch(Kind a_kind)
	{
		SKSE::log::info("{} cast", Name(a_kind));
		g_launch = static_cast<int>(a_kind);
	}
	bool IsActive() { return g.phase != Phase::kIdle; }
	void SettingsChanged() { g.model.params = GetConfig().flight; }

	void Fly()
	{
		if (g.phase != Phase::kFlying)
			return;
		auto ui = RE::UI::GetSingleton();
		if (!ui || Paused(ui) || Loading(ui))
			return;
		const auto now = clock::now();
		double dt = Seconds(now - std::exchange(g.lastStep, now));
		if (dt > FlightModel::kLongestFrame) {  // back from a menu, not a slow frame: carry on from there
			g.pace.Reset();
			dt = 1.0 / 60.0;
		} else {
			dt = g.pace.Next(dt);
		}
		const crash::Doing doing("flying");
		Step(dt);
	}

	void Frame()
	{
		auto ui = RE::UI::GetSingleton();
		if (!ui || !RE::PlayerCharacter::GetSingleton() || !RE::PlayerCamera::GetSingleton() || Paused(ui))
			return;
		const auto now = clock::now();
		const double dt = std::clamp(Seconds(now - std::exchange(g_lastFrame, now)), 0.0, 0.1);
		if (Loading(ui)) {
			if (!g_after.corrected)
				g_after = {};  // they've walked through a door: where they landed no longer matters
			return;
		}

		Heartbeat(dt);
		if (const int kind = g_launch.exchange(-1); kind >= 0)
			Launch(static_cast<Kind>(kind));
		if (g.phase != Phase::kIdle) {
			if (RE::PlayerCharacter::GetSingleton()->IsDead())
				Drop("the player died");
			else if (g.phase == Phase::kFlying && caster::MovedByGame())
				Drop("the game moved the player");
			view::Hold();
		}
		switch (g.phase) {
		case Phase::kFlying:
			caster::KeepSafe();
			if (g.kind == Kind::kBlaster) {
				const auto forward = ToPoint(g.model.CameraOrientation().Rotate({ 0, 1, 0 }));
				blaster::Update(g.firing, DroneAt() + forward * 60.0f, forward, dt);
			}
			break;
		case Phase::kBlast:
			UpdateBlast(dt);
			break;
		case Phase::kLanding:
			UpdateLanding(dt);
			break;
		case Phase::kIdle:
			view::Idle(dt, portal::Update(dt));
			if (g_after.noFall > 0.0) {
				g_after.noFall -= dt;
				caster::NoFall();
			}
			CheckLanded(dt);
			break;
		}
	}

	void OnLoadStart()
	{
		g_launch = -1;
		g_after = {};
		Drop("a save is loading", true);
		caster::Forget();
		portal::Forget();
		view::Forget();
	}

	void OnLoadEnd()
	{
		Drop("a new game started", true);
		input::Prepare(Radio());  // so the first cast doesn't have to look for it
	}
}
