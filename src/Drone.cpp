#include "Drone.h"

#include "Config.h"
#include "CrashTrail.h"
#include "FlightModel.h"
#include "Input.h"
#include "Overlay.h"
#include "WorldStream.h"

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <format>
#include <thread>
#include <utility>
#include <vector>

namespace sf::drone
{
	namespace
	{
		using clock = std::chrono::steady_clock;

		constexpr double kUnitsPerMeter = 70.0;  // 1 Skyrim unit ~= 1.43 cm
		constexpr std::uint32_t kPadRB = 0x0200;  // XInput right shoulder
		constexpr std::uint32_t kPadLB = 0x0100;  // XInput left shoulder

		enum class Phase { kIdle, kFlying, kEnding };

		struct Context
		{
			Phase phase{ Phase::kIdle };
			FlightModel fm{};
			Vec3 originM{};
			double flightTime{ 0 };
			double debugTimer{ 0 };
			bool armedOnce{ false };
			bool armSwitchPrev{ false };
			RE::BSTSmartPointer<RE::TESCameraState> prevCamState{};
			int ticks{ 0 };
			double logTimer{ 0 };
			bool calibrating{ false };
			bool wasThirdPerson{ false };
			clock::time_point lastTick{};
			RE::NiQuaternion camQ{};
			RE::NiPoint3 camPos{};
			RE::NiMatrix3 camRot{};  // columns: right, forward, up (Skyrim camera node axes)
			Kind kind{ Kind::kTeleport };
			bool triggerWas{ false };
			bool triggerReady{ false };     // the trigger has been off for a moment since the cast
			double triggerOff{ 0 };

			// --- FPV Blaster ---
			RE::SpellItem* shot{ nullptr };
			bool shotStreams{ false };      // concentration spell: follows the drone while held
			RE::BSSoundHandle loop{};       // a held spell's sound
			bool loopOn{ false };
			RE::ProjectileHandle stream{};  // the flame or beam in the air right now

			// --- FPV Kamikaze ---
			bool burst{ false };            // Fire Storm still to be cast, or still burning
			bool burstCast{ false };
			RE::NiPoint3 burstAt{};
			double burstTime{ 0 };
			int burstFrames{ 0 };
			RE::NiPoint3 home{};            // where the caster stood
			double fireCooldown{ 0 };

			// --- world streaming (SlowBlinkFPV) ---
			RE::TESWorldSpace* world{ nullptr };  // remembered: an unloaded player has no cell to ask
			bool guard{ false };        // cell states read sensibly at launch, so trust them
			double sinceMove{ 1e9 };    // seconds since the last handover
			bool seekGround{ false };   // still to find the ground under the landing spot
			double checkIn{ 0 };        // after landing: time until we check they really are there
			int checksLeft{ 0 };
			bool landMoved{ false };    // the one real "move to" of a landing has been done
			Vec3 lead{};                // how far ahead of the drone the player is carried (game units)
			bool flown{ false };        // the flight already advanced this frame
			RE::NiPoint3 sweepFrom{};   // collision has been checked up to here
			bool rayBusy{ false };      // the last ray was skipped: physics held the world
			int raysSkipped{ 0 };
			RE::NiPoint3 ground{};      // last solid ground seen below; starts at the caster's feet
			double groundTimer{ 0 };

			// --- landing ---
			RE::NiPoint3 landing{};
			double landingTime{ 0 };
			int settled{ 0 };
			bool landingFellBack{ false };
			double landingLog{ 0 };
			double fallGuard{ 0 };      // keep fall damage off for this long after landing

			// --- camera recovery ---
			clock::time_point lastUpkeep{};
			bool droppedByLoad{ false };
			int viewFix{ 0 };           // frames until the view goes back to the one they had
			double recover{ 0 };        // seconds left to get the normal view back after a load

			// A shot asked for by the flight step, fired in the next player update.
			bool shotWanted{ false };
			RE::NiPoint3 shotFrom{}, shotDir{};
		} g;

		RE::SpellItem* g_payload{ nullptr };
		RE::SpellItem* g_ice{ nullptr };
		std::vector<RE::SpellItem*> g_ownSpells;

		// Autosave settings as they were before the flight. A save made mid-flight holds a player who is
		// hidden, in the air and in the drone camera, and loads broken.
		std::vector<std::pair<RE::Setting*, RE::Setting::Data>> g_autosave;

		template <class Collection>
		void HoldAutosavesIn(Collection* a_collection)
		{
			if (!a_collection)
				return;
			for (auto setting : a_collection->settings) {
				const std::string_view name = setting && setting->GetName() ? setting->GetName() : "";
				if (!name.starts_with("bSaveOn") && !name.starts_with("fAutosaveEveryXMins"))
					continue;
				g_autosave.emplace_back(setting, setting->data);
				if (name.front() == 'b')
					setting->data.b = false;
				else
					setting->data.f = 0.0f;
			}
		}

		void HoldAutosaves()
		{
			if (!g_autosave.empty())
				return;
			HoldAutosavesIn(RE::INIPrefSettingCollection::GetSingleton());
			HoldAutosavesIn(RE::INISettingCollection::GetSingleton());
			SKSE::log::info("Autosave off while flying ({} settings)", g_autosave.size());
		}

		void ReleaseAutosaves()
		{
			for (auto& [setting, value] : g_autosave)
				setting->data = value;
			g_autosave.clear();
		}

		// Set from the spell-cast event, on whatever thread that runs; -1 = nothing to launch.
		std::atomic<int> g_launch{ -1 };

		RE::NiPoint3 ToGame(const Vec3& m)
		{
			return { static_cast<float>(m.x * kUnitsPerMeter), static_cast<float>(m.y * kUnitsPerMeter),
				static_cast<float>(m.z * kUnitsPerMeter) };
		}

		Vec3 ToMeters(const RE::NiPoint3& p)
		{
			return { p.x / kUnitsPerMeter, p.y / kUnitsPerMeter, p.z / kUnitsPerMeter };
		}

		void Notify(const std::string& msg)
		{
			RE::SendHUDMessage::ShowHUDMessage(msg.c_str());
			SKSE::log::info("{}", msg);
		}

		double ReadAxis(const input::RawState& s, const AxisMap& m, bool deadband = true)
		{
			if (m.index < 0 || m.index >= input::kNumAxes)
				return 0.0;
			double v = std::clamp((s.axes[m.index] - m.center) / m.range, -1.0, 1.0);
			if (m.invert)
				v = -v;
			if (deadband && std::fabs(v) < m.deadband)
				v = 0.0;
			return v;
		}

		double ReadThrottle(const input::RawState& s, const AxisMap& m)
		{
			if (m.index < 0 || m.index >= input::kNumAxes)
				return 0.0;
			double t = std::clamp((s.axes[m.index] - m.center) / m.range, 0.0, 1.0);
			return m.invert ? 1.0 - t : t;
		}

		// ---------------- calibration wizard ----------------
		// Each step: wait for one input to move well away from rest, hold it there, record it,
		// then wait for it to come back.
		struct Calibration
		{
			enum Step { kRest, kThrottle, kYaw, kPitch, kRoll, kFire, kDetonate, kDone };
			Step step{ kRest };
			bool releasing{ false };
			double timer{ 0 };
			double hold{ 0 };
			int found{ -1 };        // axis index, or 100 + button index
			double sum[input::kNumAxes]{};
			int samples{ 0 };
			double rest[input::kNumAxes]{};
			std::uint32_t restButtons{ 0 };
			bool used[input::kNumAxes]{};
			AxisMap roll{}, pitch{}, yaw{}, throttle{};
			SwitchSource fire{}, detonate{};
		};
		Calibration g_cal;

		std::string CalPrompt(const Calibration& c)
		{
			if (c.releasing) {
				switch (c.step) {
				case Calibration::kThrottle:
					return "Got it. Now bring the THROTTLE back DOWN";
				case Calibration::kFire:
				case Calibration::kDetonate:
					return std::format("Trigger is {} {}. Flip it back OFF", c.found >= 100 ? "button" : "axis", c.found >= 100 ? c.found - 100 : c.found);
				default:
					return "Got it. Let the stick return to CENTRE";
				}
			}
			switch (c.step) {
			case Calibration::kRest:
				return "Radio calibration: throttle all the way DOWN, let go of the other stick";
			case Calibration::kThrottle:
				return "Push the THROTTLE (left stick) all the way UP and hold";
			case Calibration::kYaw:
				return "Push the LEFT stick fully RIGHT and hold";
			case Calibration::kPitch:
				return "Push the RIGHT stick fully FORWARD (up) and hold";
			case Calibration::kRoll:
				return "Push the RIGHT stick fully RIGHT and hold";
			case Calibration::kFire:
				return "";
			case Calibration::kDetonate:
				return "Flip your TRIGGER switch ON and leave it on - or wait to skip";
			default:
				return "Calibration saved!";
			}
		}

		// Returns true when calibration has finished.
		bool RunCalibration(const input::RawState& in, double dt)
		{
			auto& c = g_cal;
			c.timer += dt;
			if (c.step == Calibration::kFire)  // one trigger does it all: skip the old fire switch
				c.step = Calibration::kDetonate;

			if (c.step == Calibration::kRest) {
				if (c.timer < 1.0)
					return false;  // give them a moment to read the prompt
				for (int i = 0; i < input::kNumAxes; ++i)
					c.sum[i] += in.axes[i];
				if (++c.samples >= 90) {  // ~1.5 s of samples
					for (int i = 0; i < input::kNumAxes; ++i)
						c.rest[i] = c.sum[i] / c.samples;
					c.restButtons = in.buttons;
					c.step = Calibration::kThrottle;
					c.timer = 0;
				}
				return false;
			}

			const bool isSwitch = c.step == Calibration::kFire || c.step == Calibration::kDetonate;
			if (isSwitch && !c.releasing && c.timer < 0.4) {
				// Where the switches are right now is "off", even if they've moved since the wizard began.
				for (int i = 0; i < input::kNumAxes; ++i)
					if (!c.used[i])
						c.rest[i] = in.axes[i];
				c.restButtons = in.buttons;
				return false;
			}

			if (c.releasing) {
				bool back = true;
				if (c.found >= 100)
					back = !(in.buttons & (1u << (c.found - 100)));
				else if (c.found >= 0)
					back = std::fabs(in.axes[c.found] - c.rest[c.found]) < 0.25;
				if (back || c.timer > 8.0) {
					c.releasing = false;
					c.found = -1;
					c.hold = 0;
					c.timer = 0;
					c.step = static_cast<Calibration::Step>(c.step + 1);
				}
				return c.step == Calibration::kDone;
			}

			// Find the input that moved the most from rest (axes not yet used, or new buttons).
			int best = -1;
			double bestDelta = 0.5;
			for (int i = 0; i < input::kNumAxes; ++i) {
				if (c.used[i])
					continue;
				const double d = std::fabs(in.axes[i] - c.rest[i]);
				if (d > bestDelta) {
					bestDelta = d;
					best = i;
				}
			}
			const std::uint32_t newButtons = in.buttons & ~c.restButtons;
			if (best < 0 && isSwitch && newButtons) {
				for (int b = 0; b < 32; ++b)
					if (newButtons & (1u << b)) {
						best = 100 + b;
						break;
					}
			}

			if (best != c.found) {
				c.found = best;
				c.hold = 0;
			} else if (best >= 0) {
				c.hold += dt;
			}

			if (best >= 0 && c.hold >= 0.8) {
				const double v = best < 100 ? in.axes[best] : 1.0;
				switch (c.step) {
				case Calibration::kThrottle:
					c.throttle = { best, false, 0.01, c.rest[best], v - c.rest[best] };
					break;
				case Calibration::kYaw:
					c.yaw = { best, false, 0.01, c.rest[best], v - c.rest[best] };
					break;
				case Calibration::kPitch:
					c.pitch = { best, false, 0.01, c.rest[best], v - c.rest[best] };
					break;
				case Calibration::kRoll:
					c.roll = { best, false, 0.01, c.rest[best], v - c.rest[best] };
					break;
				case Calibration::kFire:
				case Calibration::kDetonate:
					{
						SwitchSource s{};
						if (best >= 100) {
							s.kind = SwitchSource::Kind::kButton;
							s.index = best - 100;
						} else {
							s.kind = SwitchSource::Kind::kAxis;
							s.index = best;
							s.on = v;
							s.off = c.rest[best];
						}
						(c.step == Calibration::kFire ? c.fire : c.detonate) = s;
						break;
					}
				default:
					break;
				}
				if (best < 100)
					c.used[best] = true;
				c.releasing = true;
				c.timer = 0;
				return false;
			}

			if (isSwitch && c.timer > 12.0 && c.found < 0) {  // skipped
				c.timer = 0;
				c.hold = 0;
				c.step = static_cast<Calibration::Step>(c.step + 1);
			}
			return c.step == Calibration::kDone;
		}

		bool ReadSwitch(const input::RawState& s, const SwitchSource& sw)
		{
			switch (sw.kind) {
			case SwitchSource::Kind::kButton:
				return sw.index >= 0 && sw.index < 32 && ((s.buttons >> sw.index) & 1u);
			case SwitchSource::Kind::kAxis:
				if (sw.index < 0 || sw.index >= input::kNumAxes)
					return false;
				return std::fabs(s.axes[sw.index] - sw.on) < std::fabs(s.axes[sw.index] - sw.off);
			default:
				return false;
			}
		}

		// Havok ray cast between two points in game units. Returns the hit point.
		bool RaycastOnce(RE::bhkWorld* a_world, const RE::NiPoint3& a_from, const RE::NiPoint3& a_to, RE::NiPoint3& a_hit,
			RE::TESObjectREFR** a_hitRef, RE::COL_LAYER* a_layer);

		// The cell at a position, if it is in the loaded grid.
		RE::TESObjectCELL* LoadedCellAt(const RE::NiPoint3& a_pos)
		{
			auto tes = RE::TES::GetSingleton();
			if (!tes)
				return nullptr;
			if (tes->interiorCell)
				return tes->interiorCell;
			auto grid = tes->gridCells;
			if (!grid)
				return nullptr;
			const int cx = stream::CellIndex(a_pos.x), cy = stream::CellIndex(a_pos.y);
			for (std::uint32_t x = 0; x < grid->length; ++x) {
				for (std::uint32_t y = 0; y < grid->length; ++y) {
					auto cell = grid->GetCell(x, y);
					auto c = cell ? cell->GetCoordinates() : nullptr;
					if (c && c->cellX == cx && c->cellY == cy)
						return cell;
				}
			}
			return nullptr;
		}

		bool CellReady(const RE::NiPoint3& a_pos)
		{
			auto cell = LoadedCellAt(a_pos);
			return cell && (cell->IsInteriorCell() || cell->IsAttached());
		}

		// Is there a loaded world, with collision, at this position?
		bool WorldReady(const RE::NiPoint3& a_pos) { return !g.guard || CellReady(a_pos); }

		// Prefer the cell we're casting in: the player's own cell can lag behind and be unloaded, and
		// an unloaded cell may have no physics world to give us.
		RE::bhkWorld* HavokWorldAt(const RE::NiPoint3& a_pos)
		{
			if (auto cell = LoadedCellAt(a_pos); cell && (cell->IsInteriorCell() || cell->IsAttached()))
				if (auto world = cell->GetbhkWorld())
					return world;
			auto player = RE::PlayerCharacter::GetSingleton();
			auto cell = player ? player->GetParentCell() : nullptr;
			return cell ? cell->GetbhkWorld() : nullptr;
		}

		// Things the drone can actually crash into: solid, visible world geometry and bodies.
		// Trigger zones, invisible walls, critter/effect volumes and helper boxes are flown through.
		bool IsSolid(RE::COL_LAYER a_layer)
		{
			using L = RE::COL_LAYER;
			switch (a_layer) {
			case L::kStatic:
			case L::kAnimStatic:
			case L::kTransparent:
			case L::kClutter:
			case L::kTrees:
			case L::kProps:
			case L::kWater:
			case L::kTerrain:
			case L::kGround:
			case L::kDebrisLarge:
			case L::kBiped:
			case L::kBipedNoCC:
			case L::kCharController:
			case L::kDeadBip:
				return true;
			default:
				return false;
			}
		}

		// Invisible blockers placed on ordinary solid layers: collision primitives (boxes/planes that
		// level designers put in gaps and at area edges) and objects with no visible mesh.
		bool IsInvisibleBlocker(RE::TESObjectREFR* a_ref)
		{
			if (!a_ref)
				return false;  // landscape has no reference: always real
			if (a_ref->extraList.HasType(RE::ExtraDataType::kPrimitive))
				return true;
			if (a_ref->Is(RE::FormType::ActorCharacter))
				return false;
			auto node = a_ref->Get3D();
			return !node || node->GetFlags().any(RE::NiAVObject::Flag::kHidden);
		}

		// Holds the physics world still for a ray cast. Never waits long: if the physics step has the
		// world, the caller skips this frame and sweeps the whole stretch on the next one.
		class WorldReadLock
		{
		public:
			explicit WorldReadLock(RE::bhkWorld* a_world) :
				_world(a_world)
			{
				constexpr std::uint32_t kWriting = RE::BSReadWriteLock::kLockWrite;
				const auto* words = reinterpret_cast<const volatile std::uint32_t*>(&_world->worldLock);  // writer thread, state
				const auto deadline = clock::now() + std::chrono::milliseconds(2);
				while (words[1] & kWriting) {
					if (words[0] == REX::W32::GetCurrentThreadId()) {
						ok = true;  // ours already
						return;
					}
					if (clock::now() > deadline)
						return;
					std::this_thread::yield();
				}
				_world->worldLock.LockForRead();
				_held = ok = true;
			}
			~WorldReadLock()
			{
				if (_held)
					_world->worldLock.UnlockForRead();
			}
			WorldReadLock(const WorldReadLock&) = delete;
			WorldReadLock& operator=(const WorldReadLock&) = delete;

			bool ok{ false };

		private:
			RE::bhkWorld* _world;
			bool _held{ false };
		};

		// Same, but passes through the carried player and anything that isn't solid.
		bool Raycast(const RE::NiPoint3& a_from, const RE::NiPoint3& a_to, RE::NiPoint3& a_hit, bool a_log = true)
		{
			auto world = HavokWorldAt(a_from);
			g.rayBusy = false;
			if (!world)
				return false;
			const WorldReadLock lock(world);
			if (!lock.ok) {
				g.rayBusy = true;
				++g.raysSkipped;
				return false;
			}
			RE::NiPoint3 from = a_from;
			for (int i = 0; i < 12; ++i) {
				RE::TESObjectREFR* ref = nullptr;
				RE::COL_LAYER layer = RE::COL_LAYER::kUnidentified;
				if (!RaycastOnce(world, from, a_to, a_hit, &ref, &layer))
					return false;
				const bool ownBody = ref && ref == RE::PlayerCharacter::GetSingleton();
				if (!ownBody && IsSolid(layer) && !IsInvisibleBlocker(ref)) {
					if (a_log)
						SKSE::log::info("Impact: layer {} ref {:08X} '{}'", static_cast<int>(layer), ref ? ref->GetFormID() : 0u,
							ref && ref->GetBaseObject() ? ref->GetBaseObject()->GetName() : "");
					return true;
				}
				RE::NiPoint3 dir = a_to - from;
				dir.Unitize();
				const float step = ownBody ? 25.0f : 5.0f;
				if ((a_to - a_hit).Length() <= step)
					return false;  // stepping on would pass the end and cast backwards
				from = a_hit + dir * step;  // step past it and look again
			}
			return false;
		}

		bool RaycastOnce(RE::bhkWorld* a_world, const RE::NiPoint3& a_from, const RE::NiPoint3& a_to, RE::NiPoint3& a_hit,
			RE::TESObjectREFR** a_hitRef, RE::COL_LAYER* a_layer)
		{
			const float s = RE::bhkWorld::GetWorldScale();
			RE::bhkPickData pick{};
			pick.rayInput.from = RE::hkVector4(a_from.x * s, a_from.y * s, a_from.z * s, 0.0f);
			pick.rayInput.to = RE::hkVector4(a_to.x * s, a_to.y * s, a_to.z * s, 0.0f);
			pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kProjectile);  // hits bodies, like an arrow

			if (!a_world->PickObject(pick) && !pick.rayOutput.HasHit())
				return false;
			if (!pick.rayOutput.HasHit())
				return false;

			const float f = std::clamp(pick.rayOutput.hitFraction, 0.0f, 1.0f);
			a_hit = a_from + (a_to - a_from) * f;
			if (pick.rayOutput.rootCollidable) {
				if (a_hitRef)
					*a_hitRef = RE::TESHavokUtilities::FindCollidableRef(*pick.rayOutput.rootCollidable);
				if (a_layer)
					*a_layer = pick.rayOutput.rootCollidable->GetCollisionLayer();
			}
			return true;
		}

		// Solid ground (or a roof, or water) straight below a point.
		bool FindGround(const RE::NiPoint3& a_from, RE::NiPoint3& a_ground)
		{
			constexpr float kProbeDepth = 60000.0f;
			return Raycast(a_from, a_from - RE::NiPoint3{ 0.0f, 0.0f, kProbeDepth }, a_ground, false);
		}

		// True only when the drone is actually touching a living actor's body (inside its outline).
		bool TouchingActor(const RE::NiPoint3& a_drone, RE::NiPoint3& a_contact)
		{
			auto lists = RE::ProcessLists::GetSingleton();
			auto player = RE::PlayerCharacter::GetSingleton();
			if (!lists || !player)
				return false;
			constexpr float kDroneRadius = 6.0f;  // ~9 cm
			for (auto& handle : lists->highActorHandles) {
				auto actor = handle.get();
				if (!actor || actor.get() == player || actor->IsDead())
					continue;
				const auto pos = actor->GetPosition();
				const float scale = actor->GetScale();
				const auto bmax = actor->GetBoundMax();
				const auto bmin = actor->GetBoundMin();
				const float halfW = 0.5f * std::max(bmax.x - bmin.x, bmax.y - bmin.y) * scale * 0.7f;  // trim the box to the body
				const float height = (bmax.z - bmin.z) * scale;
				const float dx = a_drone.x - pos.x, dy = a_drone.y - pos.y, dz = a_drone.z - pos.z;
				if (dz >= -kDroneRadius && dz <= height + kDroneRadius &&
					std::sqrt(dx * dx + dy * dy) <= halfW + kDroneRadius) {
					SKSE::log::info("Impact: touched {:08X} '{}'", actor->GetFormID(), actor->GetName());
					a_contact = a_drone;
					return true;
				}
			}
			return false;
		}

		// ---------------- FPV Blaster ----------------

		// Can this spell be shot from a drone? It has to be aimed and launch something. That rules out
		// self spells, bound weapons, summons, wards, cloaks and runes.
		bool WorksInFlight(RE::SpellItem* a_spell)
		{
			using A = RE::EffectSetting::Archetype;
			if (!a_spell || a_spell->GetDelivery() != RE::MagicSystem::Delivery::kAimed)
				return false;
			const auto casting = a_spell->GetCastingType();
			if (casting != RE::MagicSystem::CastingType::kFireAndForget && casting != RE::MagicSystem::CastingType::kConcentration)
				return false;
			bool launches = false;
			for (auto effect : a_spell->effects) {
				auto base = effect ? effect->baseEffect : nullptr;
				if (!base)
					continue;
				switch (base->GetArchetype()) {
				case A::kBoundWeapon:
				case A::kSummonCreature:
				case A::kTelekinesis:
				case A::kGrabActor:
					return false;
				default:
					break;
				}
				launches = launches || base->data.projectileBase;
			}
			return launches;
		}

		// The spell in the hand that isn't holding an FPV spell, or Ice Spike.
		RE::SpellItem* PickShot(RE::PlayerCharacter* a_player)
		{
			const auto isOwn = [](RE::TESForm* f) { return f && std::ranges::find(g_ownSpells, f) != g_ownSpells.end(); };
			auto left = a_player->GetEquippedObject(true);
			auto right = a_player->GetEquippedObject(false);
			auto other = isOwn(right) ? left : right;
			auto spell = other && !isOwn(other) ? other->As<RE::SpellItem>() : nullptr;
			const bool usable = WorksInFlight(spell);
			SKSE::log::info("Blaster: other hand '{}' -> {}", other ? other->GetName() : "empty", usable ? "used" : "Ice Spike instead");
			return usable ? spell : g_ice;
		}

		// Flames and beams have no caster keeping them alive or ending them, so the mod does both.
		void StopStream()
		{
			if (auto projectile = g.stream.get())
				projectile->Kill();
			g.stream = {};
		}

		// One of the spell's own sounds, at a position. The caster is far overhead, so theirs wouldn't be heard.
		bool StartSpellSound(RE::MagicSystem::SoundID a_id, const RE::NiPoint3& a_at, RE::BSSoundHandle& a_handle)
		{
			auto audio = RE::BSAudioManager::GetSingleton();
			if (!audio || !g.shot)
				return false;
			for (auto effect : g.shot->effects) {
				if (!effect || !effect->baseEffect)
					continue;
				for (const auto& pair : effect->baseEffect->effectSounds) {
					if (pair.id != a_id || !pair.sound)
						continue;
					if (!audio->GetSoundHandle(a_handle, pair.sound) || !a_handle.IsValid())
						return false;
					a_handle.SetPosition(a_at);
					return a_handle.Play();
				}
			}
			return false;
		}

		void StopFiring()
		{
			StopStream();
			if (g.loopOn)
				g.loop.FadeOutAndRelease(150);
			g.loopOn = false;
		}

		// Trigger held: shoot the chosen spell at the centre of the view.
		void UpdateBlaster(bool a_trigger)
		{
			if (!a_trigger) {
				StopFiring();
				return;
			}
			if (!g.shot)
				return;
			if (g.fireCooldown > 0.0)
				return;
			constexpr double kStreamRefresh = 0.1;  // re-aimed this often, so a stream follows the view
			g.fireCooldown = g.shotStreams ? kStreamRefresh : 1.0 / std::max(0.5, GetConfig().fireRate);

			const Vec3 fwd = g.fm.CameraOrientation().Rotate({ 0, 1, 0 });
			const RE::NiPoint3 dir{ static_cast<float>(fwd.x), static_cast<float>(fwd.y), static_cast<float>(fwd.z) };
			g.shotFrom = ToGame(g.fm.state.pos) + dir * 60.0f;
			g.shotDir = dir;
			g.shotWanted = true;
		}

		void FireShot()
		{
			if (!std::exchange(g.shotWanted, false))
				return;
			const RE::NiPoint3 from = g.shotFrom, dir = g.shotDir;
			auto player = RE::PlayerCharacter::GetSingleton();
			if (g.phase != Phase::kFlying || !player || !g.shot || !WorldReady(from))
				return;
			RE::BGSProjectile* projectile = nullptr;
			for (auto effect : g.shot->effects)
				if (effect && effect->baseEffect && !projectile)
					projectile = effect->baseEffect->data.projectileBase;
			if (!projectile)
				return;

			// Launched with its own start and angles. (Casting from a marker always fired the way the
			// marker faced when it was made: the caster's heading, not the drone's.)
			const RE::Projectile::ProjectileRot angles{ std::asin(std::clamp(-dir.z, -1.0f, 1.0f)), std::atan2(dir.x, dir.y) };
			RE::Projectile::LaunchData launch(projectile, player, from, angles);
			const auto strongest = g.shot->GetCostliestEffectItem();
			launch.spell = g.shot;
			launch.area = strongest ? strongest->GetArea() : 0;
			launch.castingSource = RE::MagicSystem::CastingSource::kInstant;
			launch.useOrigin = true;
			launch.autoAim = false;
			if (auto cell = LoadedCellAt(from))
				launch.parentCell = cell;  // where the drone is, not the player
			if (g.shotStreams)
				StopStream();
			RE::ProjectileHandle fired{};
			RE::Projectile::Launch(&fired, launch);
			if (!g.shotStreams) {
				RE::BSSoundHandle once;
				StartSpellSound(RE::MagicSystem::SoundID::kRelease, from, once);
				return;
			}
			g.stream = fired;
			if (g.loopOn)
				g.loop.SetPosition(from);
			else
				g.loopOn = StartSpellSound(RE::MagicSystem::SoundID::kCastLoop, from, g.loop);
		}

		bool InFreeCamera(RE::PlayerCamera* a_cam)
		{
			return a_cam && a_cam->IsCurrentState(RE::CameraStates::kFree, RE::CameraStates::kFree);
		}

		// Switch straight to the free-camera state (what tfc does), remembering where we came from.
		bool EnterFreeCamera(RE::PlayerCamera* a_cam, bool a_remember = true)
		{
			if (a_remember) {
				g.prevCamState = a_cam->currentState;
				g.wasThirdPerson = a_cam->IsCurrentState(RE::CameraStates::kThirdPerson, RE::CameraStates::kThirdPerson);
			}
			auto& freeState = a_cam->GetRuntimeData().cameraStates[RE::CameraStates::kFree];
			if (freeState)
				a_cam->SetState(freeState.get());
			if (!InFreeCamera(a_cam)) {
				SKSE::log::warn("SetState(free) didn't take; trying ToggleFreeCameraMode");
				a_cam->ToggleFreeCameraMode(false);
			}
			const bool ok = InFreeCamera(a_cam);
			SKSE::log::info("Free camera {}", ok ? "active" : "NOT active");
			return ok;
		}

		void ExitFreeCamera(RE::PlayerCamera* a_cam)
		{
			g.prevCamState.reset();
			if (!a_cam || !InFreeCamera(a_cam))
				return;
			// Go straight back to the view they had (a saved state pointer can be stale after a move).
			if (g.wasThirdPerson)
				a_cam->ForceThirdPerson();
			else
				a_cam->ForceFirstPerson();
		}

		// Show/hide the player's own models (first and third person).
		void SetPlayerHidden(bool a_hidden)
		{
			auto player = RE::PlayerCharacter::GetSingleton();
			if (!player)
				return;
			for (bool fp : { false, true }) {
				if (auto node = player->Get3D(fp)) {
					if (a_hidden)
						node->GetFlags().set(RE::NiAVObject::Flag::kHidden);
					else
						node->GetFlags().reset(RE::NiAVObject::Flag::kHidden);
				}
			}
		}

		// Effects attached to the player are separate objects: hiding the body leaves them trailing smoke.
		void SetPlayerEffectsHidden(bool a_hidden)
		{
			auto lists = RE::ProcessLists::GetSingleton();
			auto player = RE::PlayerCharacter::GetSingleton();
			if (!lists || !player)
				return;
			const auto handle = player->CreateRefHandle();
			lists->ForEachMagicTempEffect([&](RE::BSTempEffect* a_effect) {
				auto effect = a_effect->As<RE::ReferenceEffect>();
				if (effect && effect->target == handle) {
					if (auto node = effect->Get3D()) {
						if (a_hidden)
							node->GetFlags().set(RE::NiAVObject::Flag::kHidden);
						else
							node->GetFlags().reset(RE::NiAVObject::Flag::kHidden);
					}
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
		}

		// Being carried through the air must never count as a fall: push the fall start far below.
		void ClearFall()
		{
			auto player = RE::PlayerCharacter::GetSingleton();
			if (auto cc = player ? player->GetCharController() : nullptr) {
				cc->fallStartHeight = -100000.0f;
				cc->fallTime = 0.0f;
			}
		}

		// The engine's real "move to" (what the console's moveto uses): hands the reference over to the
		// right cell so the world, and its collision, load around it. TESObjectREFR::MoveTo_Impl.
		// With a worldspace and no cell the engine finds and loads the cell itself. Never pass the
		// player's old cell with a position outside it: the world then stays loaded around the old cell.
		void MoveToProper(RE::TESObjectREFR* a_ref, const RE::NiPoint3& a_pos)
		{
			using func_t = void (*)(RE::TESObjectREFR*, const RE::ObjectRefHandle&, RE::TESObjectCELL*, RE::TESWorldSpace*,
				const RE::NiPoint3&, const RE::NiPoint3&);
			static REL::Relocation<func_t> func{ RELOCATION_ID(56227, 56626) };
			RE::TESObjectCELL* cell = LoadedCellAt(a_pos);
			if (cell && cell->IsExteriorCell() && !cell->IsAttached())
				cell = nullptr;
			RE::TESWorldSpace* world = cell && cell->IsInteriorCell() ? nullptr : g.world;
			if (!cell && !world) {
				SKSE::log::warn("Move skipped: no cell or worldspace for ({:.0f}, {:.0f})", a_pos.x, a_pos.y);
				return;
			}
			SKSE::log::info("Moving player to ({:.0f}, {:.0f}, {:.0f}), cell {}", a_pos.x, a_pos.y, a_pos.z,
				cell ? "loaded" : "not loaded yet");
			func(a_ref, RE::ObjectRefHandle(), cell, world, a_pos, a_ref->data.angle);
		}

		bool IsLoadingScreen()
		{
			auto ui = RE::UI::GetSingleton();
			return ui && ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME);
		}

		// How far a position is outside the cell the game thinks the player is in.
		double PlayerCellLag(const RE::NiPoint3& a_pos)
		{
			auto tes = RE::TES::GetSingleton();
			auto player = RE::PlayerCharacter::GetSingleton();
			if (!tes || !player || tes->interiorCell)
				return 0.0;
			auto cell = player->GetParentCell();
			auto c = cell ? cell->GetCoordinates() : nullptr;
			return c ? stream::Overshoot(a_pos.x, a_pos.y, c->cellX, c->cellY) : 1e9;
		}

		// Keeps the player registered in a loaded cell while SetPosition carries them. The game follows the
		// position with its loading, but not with the player's cell: once that cell unloads it can be
		// cleared, and 1.7.104 crashes on a player with no cell (PlayerCharacter::UpdateDynamicDOF). This is
		// cheap. The real "move to" causes a visible hitch and resets the camera, so not in flight.
		void KeepPlayerInLoadedCell(RE::PlayerCharacter* a_player)
		{
			auto cell = a_player->GetParentCell();
			if (cell && (cell->IsInteriorCell() || cell->IsAttached()))
				return;
			auto loaded = LoadedCellAt(a_player->GetPosition());
			if (!loaded || loaded == cell || !(loaded->IsInteriorCell() || loaded->IsAttached()))
				return;
			auto c = loaded->GetCoordinates();
			SKSE::log::info("Player's cell {}; registering them in ({}, {})", cell ? "unloaded" : "was cleared", c ? c->cellX : 0,
				c ? c->cellY : 0);
			crash::Step("register cell");
			a_player->SetParentCell(loaded);
		}

		RE::NiPoint3 LoadedPointTowards(RE::PlayerCharacter* a_player, const RE::NiPoint3& a_target)
		{
			const auto toVec = [](const RE::NiPoint3& p) { return Vec3{ p.x, p.y, p.z }; };
			const auto toPoint = [](const Vec3& v) {
				return RE::NiPoint3{ static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z) };
			};
			return toPoint(stream::Anchor(toVec(a_player->GetPosition()), toVec(a_target),
				[&](const Vec3& p) { return WorldReady(toPoint(p)); }));
		}

		void KeepPlayerSafe(RE::PlayerCharacter* a_player)
		{
			SetPlayerHidden(true);
			SetPlayerEffectsHidden(!g.burst);  // the Fire Storm they cast must be seen
			ClearFall();
			auto* av = a_player->AsActorValueOwner();
			const float missing = av->GetPermanentActorValue(RE::ActorValue::kHealth) - av->GetActorValue(RE::ActorValue::kHealth);
			if (missing > 0.0f)
				av->RestoreActorValue(RE::ActorValue::kHealth, missing);
		}

		// Moves the hidden player along with the drone every frame so the world loads around it, keeps
		// them unhurt, and never lets it count as a fall.
		void CarryPlayer(const RE::NiPoint3& a_at, double a_dt)
		{
			auto player = RE::PlayerCharacter::GetSingleton();
			if (!player)
				return;
			if (auto world = player->GetWorldspace())
				g.world = world;
			auto tes = RE::TES::GetSingleton();
			RE::NiPoint3 pos = g.home;  // indoors everything is loaded already: stay put
			if (!tes || !tes->interiorCell) {
				// Outside, ahead of the drone but only ever through loaded cells, and far above it: effects on
				// the player (cloaks, armour smoke) stay out of view, and dragons and triggers out of reach.
				constexpr float kCarryHeight = 8000.0f;
				g.lead = stream::UpdateLead(g.lead, g.fm.state.vel * kUnitsPerMeter, a_dt);
				pos = LoadedPointTowards(player,
					{ a_at.x + static_cast<float>(g.lead.x), a_at.y + static_cast<float>(g.lead.y), a_at.z + kCarryHeight });
			}
			player->SetPosition(pos, true);
			KeepPlayerSafe(player);
			KeepPlayerInLoadedCell(player);
		}

		// Decides where the player will stand: the ground under the drone.
		void BeginLanding(RE::NiPoint3 a_at, RE::NiPoint3 a_dir)
		{
			RE::NiPoint3 dest = a_at;
			if (a_dir.Unitize() > 1e-3f) {
				dest = a_at - a_dir * 50.0f;  // step back out of the wall / ground
				dest.z += 20.0f;
			}
			// Where it struck is where they land. UpdateLanding drops this to the ground below.
			g.landing = dest;
			g.seekGround = true;
			g.landingTime = 0;
			g.settled = 0;
			g.landingFellBack = false;
			g.burst = false;
			g.sinceMove = 1e9;
			g.landMoved = false;
			SKSE::log::info("Landing: flight ended at ({:.0f}, {:.0f}, {:.0f})", a_at.x, a_at.y, a_at.z);
		}

		// Kamikaze and Blaster: the caster goes back to where they stood, after the Fire Storm if there is one.
		void BeginReturn(bool a_burst, RE::NiPoint3 a_at, RE::NiPoint3 a_dir)
		{
			g.landing = g.home;
			g.seekGround = false;
			g.landing.z += 2.0f;
			g.landingTime = 0;
			g.settled = 0;
			g.landingFellBack = true;
			g.sinceMove = 1e9;
			g.landMoved = false;
			g.burst = a_burst;
			g.burstCast = false;
			g.burstTime = 0;
			g.burstFrames = 0;
			if (a_burst) {
				a_dir.Unitize();
				g.burstAt = a_at - a_dir * 40.0f;
				g.camPos = a_at - a_dir * 450.0f;  // step back along the way it came, to see the blast
			}
		}

		// The caster is with the drone, so they cast the real Fire Storm there themselves: their perks,
		// their kill. True while it still needs them at the impact point.
		bool UpdateBurst(RE::PlayerCharacter* a_player, double a_dt)
		{
			constexpr double kWatchSeconds = 1.2;
			constexpr double kGiveUpSeconds = 3.0;
			if (!g.burst)
				return false;
			g.burstTime += a_dt;
			if (WorldReady(g.burstAt)) {
				a_player->SetPosition(g.burstAt, true);
				// One frame to arrive, then cast.
				if (!g.burstCast && ++g.burstFrames >= 2 && a_player->Get3D(false)) {
					auto caster = a_player->GetMagicCaster(RE::MagicSystem::CastingSource::kInstant);
					if (caster && g_payload) {
						caster->CastSpellImmediate(g_payload, false, a_player, 1.0f, false, 0.0f, a_player);
						SKSE::log::info("{} cast at ({:.0f}, {:.0f}, {:.0f})", g_payload->GetName(), g.burstAt.x, g.burstAt.y, g.burstAt.z);
					} else {
						SKSE::log::error("Kamikaze spell not cast (caster {}, spell {})", caster != nullptr, g_payload != nullptr);
					}
					g.burstCast = true;
					g.burstTime = 0;
				}
			}
			if (g.burstTime > (g.burstCast ? kWatchSeconds : kGiveUpSeconds)) {
				if (!g.burstCast)
					SKSE::log::error("Kamikaze spell not cast: the impact point never loaded");
				if (g.burstCast && g_payload) {  // nothing of it may follow the caster home
					auto handle = a_player->GetHandle();
					a_player->AsMagicTarget()->DispelEffect(g_payload, handle);
				}
				g.burst = false;
			}
			return g.burst;
		}

		void FinishLanding()
		{
			// The game shows one body per view, the arms or the whole figure, and only sorts that out when the
			// view changes. Coming straight back to the same view leaves both showing, so go through the
			// other one first; Frame() finishes the switch.
			auto cam = RE::PlayerCamera::GetSingleton();
			g.prevCamState.reset();
			SetPlayerHidden(false);
			SetPlayerEffectsHidden(false);
			if (cam) {
				if (g.wasThirdPerson)
					cam->ForceFirstPerson();
				else
					cam->ForceThirdPerson();
				g.viewFix = 3;
			}
			ClearFall();
			g.fallGuard = 3.0;
			g.checkIn = 1.2;
			g.checksLeft = 3;
			g.phase = Phase::kIdle;
			ReleaseAutosaves();
			SKSE::log::info("Landed");
		}

		// Runs once a frame after a flight. The camera is only handed back when the world around the
		// landing spot, and the player's own body, are loaded: doing it sooner can crash the game.
		void UpdateLanding(double a_dt)
		{
			if (g.phase != Phase::kEnding || IsLoadingScreen())
				return;
			auto player = RE::PlayerCharacter::GetSingleton();
			if (!player)
				return;
			constexpr double kLandingTimeout = 8.0;
			constexpr double kRegisterAfter = 1.5;
			constexpr double kDirectMoveAfter = 5.0;
			constexpr double kMoveRetry = 3.0;
			constexpr int kSettleFrames = 4;

			g.sinceMove += a_dt;
			KeepPlayerSafe(player);
			if (UpdateBurst(player, a_dt))
				return;
			g.landingTime += a_dt;

			if (g.seekGround) {
				constexpr double kSeekSeconds = 1.0;
				constexpr float kAbove = 20000.0f;
				RE::NiPoint3 ground{};
				bool found = FindGround(g.landing, ground);
				bool busy = g.rayBusy;
				if (!found && !busy) {  // under the terrain (it loaded after we passed): look from above
					found = FindGround(g.landing + RE::NiPoint3{ 0.0f, 0.0f, kAbove }, ground);
					busy = g.rayBusy;
				}
				if (!found && busy && g.landingTime < kSeekSeconds)
					return;  // physics had the world this frame; ask again
				g.seekGround = false;
				if (found) {
					g.landing = ground;
					g.landing.z += 10.0f;
				}
				SKSE::log::info("Landing at ({:.0f}, {:.0f}, {:.0f}){}", g.landing.x, g.landing.y, g.landing.z,
					found ? "" : " - found no ground, using the spot itself");
			}

			// Go there through loaded cells, letting the world load along the way: no loading screen.
			const RE::NiPoint3 step = LoadedPointTowards(player, g.landing);
			const bool atSpot = (step - g.landing).Length() < 1.0f;
			if (atSpot || g.landingTime < kDirectMoveAfter) {
				player->SetPosition(step, true);
				KeepPlayerInLoadedCell(player);
			} else if (g.sinceMove > kMoveRetry) {
				g.sinceMove = 0;
				MoveToProper(player, g.landing);
			}
			// Once there, one real "move to" so the game files the player under the right cell.
			if (atSpot && PlayerCellLag(g.landing) > 0.0) {
				if (!g.landMoved) {
					g.landMoved = true;
					g.sinceMove = 0;
					MoveToProper(player, g.landing);
				} else if (auto cell = LoadedCellAt(g.landing); cell && g.sinceMove > kRegisterAfter) {
					g.sinceMove = 0;
					SKSE::log::warn("Landing: move did not change the player's cell; registering it");
					player->SetParentCell(cell);
				}
			}
			const bool inPlace = atSpot && PlayerCellLag(g.landing) <= 0.0;

			const bool ready = inPlace && WorldReady(g.landing) && player->Get3D(false) && player->GetCharController();
			g.settled = ready ? g.settled + 1 : 0;
			g.landingLog += a_dt;
			if (!ready && g.landingLog > 1.0) {
				g.landingLog = 0;
				SKSE::log::info("Landing waits: in place {}, cell loaded {}, body {}, controller {}", inPlace, WorldReady(g.landing),
					player->Get3D(false) != nullptr, player->GetCharController() != nullptr);
			}
			if (g.settled >= kSettleFrames) {
				FinishLanding();
			} else if (g.landingTime > kLandingTimeout) {
				if (!g.landingFellBack) {
					SKSE::log::warn("Landing spot did not load; using the last ground seen");
					g.landing = g.ground;
					g.landing.z += 10.0f;
					g.landingFellBack = true;
					g.landingTime = 0;
					g.sinceMove = 1e9;
				} else {
					SKSE::log::error("Landing timed out; handing back control anyway");
					FinishLanding();
				}
			}
		}

		enum class EndAction { kFade, kBurst, kTeleport };

		// Ends the flight. UpdateLanding finishes it over the next frames.
		void EndFlight(EndAction a_action, RE::NiPoint3 a_at = {}, RE::NiPoint3 a_dir = {})
		{
			if (g.phase != Phase::kFlying)
				return;
			g.phase = Phase::kEnding;
			overlay::SetGauge({});
			StopFiring();
			if (g.kind == Kind::kTeleport)
				BeginLanding(a_action == EndAction::kTeleport ? a_at : ToGame(g.fm.state.pos), a_dir);
			else
				BeginReturn(a_action == EndAction::kBurst, a_at, a_dir);
		}

		// What the drone does when it hits something.
		void Strike(RE::NiPoint3 a_at, RE::NiPoint3 a_dir)
		{
			switch (g.kind) {
			case Kind::kTeleport:
				EndFlight(EndAction::kTeleport, a_at, a_dir);
				break;
			case Kind::kKamikaze:
				EndFlight(EndAction::kBurst, a_at, a_dir);
				break;
			case Kind::kBlaster:
				EndFlight(EndAction::kFade);
				break;
			}
		}

		void UpdateCameraPose()
		{
			Quat q = g.fm.CameraOrientation();
			if (GetConfig().invertCameraQuat)
				q = q.Conjugate();
			g.camQ.w = static_cast<float>(q.w);
			g.camQ.x = static_cast<float>(q.x);
			g.camQ.y = static_cast<float>(q.y);
			g.camQ.z = static_cast<float>(q.z);
			g.camPos = ToGame(g.fm.state.pos);

			// Rotation matrix for the camera node, built from the camera's axes (no quaternion
			// convention to get wrong): column 0 = right, 1 = forward, 2 = up.
			const Quat cq = g.fm.CameraOrientation();
			const Vec3 axes[3] = { cq.Rotate({ 1, 0, 0 }), cq.Rotate({ 0, 1, 0 }), cq.Rotate({ 0, 0, 1 }) };
			for (int c = 0; c < 3; ++c) {
				g.camRot.entry[0][c] = static_cast<float>(axes[c].x);
				g.camRot.entry[1][c] = static_cast<float>(axes[c].y);
				g.camRot.entry[2][c] = static_cast<float>(axes[c].z);
			}
		}

		// One line that shows whether the world is keeping up with the drone.
		void LogWorld(const RE::NiPoint3& a_pos)
		{
			auto tes = RE::TES::GetSingleton();
			auto player = RE::PlayerCharacter::GetSingleton();
			auto here = LoadedCellAt(a_pos);
			auto cell = player ? player->GetParentCell() : nullptr;
			auto c = cell ? cell->GetCoordinates() : nullptr;
			SKSE::log::info("World: drone cell ({}, {}) state {} | player cell ({}, {}) | grid ({}, {}) | physics {} | ground {:.0f} below | rays skipped {}",
				stream::CellIndex(a_pos.x), stream::CellIndex(a_pos.y), here ? static_cast<int>(here->cellState.get()) : -1,
				c ? c->cellX : 0, c ? c->cellY : 0, tes ? tes->currentGridX : 0, tes ? tes->currentGridY : 0,
				HavokWorldAt(a_pos) ? "yes" : "NO", a_pos.z - g.ground.z, g.raysSkipped);
		}

		void Tick(double a_dt)
		{
			const auto& cfg = GetConfig();

			input::RawState in{};
			input::Poll({ cfg.joystickName, cfg.joystickIndex, cfg.allowGamepadFallback }, in);

			Sticks sticks{};
			bool detonate = false, abort = false, armSwitch = false, fire = false;
			const bool usesArmSwitch = cfg.arm.kind != SwitchSource::Kind::kNone && !in.isGamepad;

			if (in.connected) {
				sticks.roll = ReadAxis(in, cfg.roll);
				sticks.pitch = ReadAxis(in, cfg.pitch);
				sticks.yaw = ReadAxis(in, cfg.yaw);
				sticks.throttle = ReadThrottle(in, cfg.throttle);
				if (in.isGamepad) {
					detonate = (in.buttons & kPadRB) != 0;
					abort = (in.buttons & kPadLB) != 0;
				} else {
					detonate = ReadSwitch(in, cfg.detonate);
					abort = ReadSwitch(in, cfg.abort);
					armSwitch = ReadSwitch(in, cfg.arm);
					fire = ReadSwitch(in, cfg.fire);
				}
			}

			if (cfg.debugInput) {
				g.debugTimer += a_dt;
				if (g.debugTimer > 1.0) {
					g.debugTimer = 0;
					Notify(std::format("{} | 0:{:+.2f} 1:{:+.2f} 2:{:+.2f} 3:{:+.2f} 4:{:+.2f} 5:{:+.2f} 6:{:+.2f} 7:{:+.2f} | btn {:08X}",
						in.connected ? in.deviceName : "NO INPUT", in.axes[0], in.axes[1], in.axes[2], in.axes[3],
						in.axes[4], in.axes[5], in.axes[6], in.axes[7], in.buttons));
				}
			}

			// Radio calibration wizard: the drone holds still until it's done.
			if (g.calibrating) {
				const bool done = in.connected && RunCalibration(in, a_dt);
				overlay::Gauge cg{};
				cg.visible = true;
				cg.kind = static_cast<int>(g.kind);
				cg.fraction = 1.0f;
				cg.secondsLeft = static_cast<float>(cfg.maxFlightSeconds);
				cg.showTimer = false;
				cg.showSticks = false;
				cg.prompt = in.connected ? CalPrompt(g_cal) : "Radio not responding - check the connection";
				cg.promptProgress = g_cal.step == Calibration::kRest ? std::clamp(g_cal.samples / 90.0f, 0.0f, 1.0f) :
				                                                       std::clamp(static_cast<float>(g_cal.hold / 0.8), 0.0f, 1.0f);
				overlay::SetGauge(cg);
				if (done) {
					SaveCalibration(g_cal.roll, g_cal.pitch, g_cal.yaw, g_cal.throttle, g_cal.fire, g_cal.detonate);
					const auto& tr = g_cal.detonate;
					SKSE::log::info("Trigger switch: {} {} (on {:+.2f}, off {:+.2f})", tr.kind == SwitchSource::Kind::kButton ? "button" :
						tr.kind == SwitchSource::Kind::kAxis ? "axis" : "none", tr.index, tr.on, tr.off);
					SKSE::log::info("Calibrated: thr axis {} ({:.2f}..{:+.2f}) yaw {} pitch {} roll {}", g_cal.throttle.index,
						g_cal.throttle.center, g_cal.throttle.range, g_cal.yaw.index, g_cal.pitch.index, g_cal.roll.index);
					g.calibrating = false;
					Notify("Radio calibrated. Fly!");
				}
				UpdateCameraPose();
				return;
			}

			// Armed from the moment it's summoned: it flies on whatever the sticks say.
			auto& fm = g.fm;
			fm.armed = true;
			g.armedOnce = true;
			(void)usesArmSwitch;
			(void)armSwitch;

			if (++g.ticks == 1)
				SKSE::log::info("Drone control running (input: {})", in.connected ? in.deviceName : "none");
			g.logTimer += a_dt;
			if (g.logTimer >= (g.flightTime < 6.0 ? 0.5 : 5.0)) {
				g.logTimer = 0;
				SKSE::log::info("Flying {:.0f}s thr {:.2f} roll {:+.2f} pitch {:+.2f} yaw {:+.2f}", g.flightTime,
					sticks.throttle, sticks.roll, sticks.pitch, sticks.yaw);
				LogWorld(ToGame(fm.state.pos));
			}

			if (abort) {
				Notify("Flight ended");
				EndFlight(EndAction::kFade);
				return;
			}

			// --- physics ---
			const RE::NiPoint3 before = ToGame(fm.state.pos);
			if (g.armedOnce) {
				fm.Step(sticks, a_dt);  // never gated on loading: the pilot's line is sacred
				g.flightTime += a_dt;
			}
			const RE::NiPoint3 after = ToGame(fm.state.pos);
			RE::NiPoint3 velDir = after - before;
			crash::Step("carry player");
			CarryPlayer(after, a_dt);

			g.groundTimer += a_dt;
			if (g.groundTimer > 0.25) {
				g.groundTimer = 0;
				RE::NiPoint3 ground{};
				crash::Step("ground ray");
				if (WorldReady(after) && FindGround(after, ground))
					g.ground = ground;
			}
			crash::Step("flight");
			// One trigger switch: land (Teleport), detonate (Kamikaze) or fire (Blaster). A switch left on
			// from the last flight must not set off a Kamikaze on top of the caster.
			// It must have been off for a while, not just once: a radio that has only just been read reports
			// centred switches for the first few frames, whatever they're really set to.
			constexpr double kArmSeconds = 0.6;
			g.triggerOff = in.connected && !detonate ? g.triggerOff + a_dt : 0.0;
			g.triggerReady = g.triggerReady || g.triggerOff > kArmSeconds;
			const bool trigger = detonate && g.triggerReady;
			if (detonate != g.triggerWas) {
				g.triggerWas = detonate;
				SKSE::log::info("Trigger {}", detonate ? "on" : "off");
			}
			g.fireCooldown -= a_dt;
			if (g.kind == Kind::kBlaster) {
				UpdateBlaster(trigger || fire);
			} else if (trigger) {
				const auto fwd = fm.state.q.Rotate({ 0, 1, 0 });
				SKSE::log::info("Ended by the trigger after {:.1f}s", g.flightTime);
				Strike(after, velDir.Length() > 0.5f ? velDir : ToGame(fwd));
				return;
			}

			if (g.flightTime > cfg.collisionGraceSeconds) {
				// Everything since the last checked point, and a little ahead, so thin things still register.
				RE::NiPoint3 ahead = after - g.sweepFrom;
				if (ahead.Unitize() > 0.0f) {
					RE::NiPoint3 hit{};
					crash::Step("collision ray");
					if (Raycast(g.sweepFrom, after + ahead * 10.0f, hit)) {
						Strike(hit, velDir);
						return;
					}
				}
				if (!g.rayBusy)
					g.sweepFrom = after;
				crash::Step("touching actors");
				RE::NiPoint3 contact{};
				constexpr float kClearOfCaster = 350.0f;  // 5 m: not whoever is standing next to them
				if ((after - g.home).Length() > kClearOfCaster && TouchingActor(after, contact)) {
					Strike(contact, velDir);
					return;
				}
			} else {
				g.sweepFrom = after;
			}

			if (cfg.maxFlightSeconds > 0 && g.flightTime > cfg.maxFlightSeconds) {
				Notify("Out of flight time");
				EndFlight(EndAction::kFade);
				return;
			}
			const double distance = (fm.state.pos - g.originM).Length();
			const double range = g.kind == Kind::kTeleport ? cfg.maxRangeMeters : cfg.weaponRangeMeters;
			if (range > 0 && distance > range) {
				SKSE::log::info("Out of range at {:.0f} m", distance);
				if (g.kind == Kind::kKamikaze) {
					Strike(after, velDir);
				} else {
					Notify("Out of range");
					EndFlight(EndAction::kFade);
				}
				return;
			}

			overlay::Gauge gauge{};
			gauge.visible = true;
			gauge.distance = static_cast<float>(distance);
			gauge.range = static_cast<float>(range);
			gauge.showTimer = cfg.maxFlightSeconds > 0;
			gauge.showSticks = cfg.showSticks;
			gauge.roll = static_cast<float>(sticks.roll);
			gauge.pitch = static_cast<float>(sticks.pitch);
			gauge.yaw = static_cast<float>(sticks.yaw);
			gauge.throttle = static_cast<float>(sticks.throttle);
			gauge.secondsLeft = static_cast<float>(cfg.maxFlightSeconds - g.flightTime);
			gauge.fraction = static_cast<float>(1.0 - g.flightTime / std::max(1.0, cfg.maxFlightSeconds));
			gauge.armed = true;
			gauge.trigger = detonate;
			if (detonate && !g.triggerReady && g.kind != Kind::kBlaster && g.flightTime > 1.0 && g.flightTime < 4.0)
				gauge.prompt = "Trigger is still on. Flip it off to arm it";
			gauge.firing = g.kind == Kind::kBlaster && (trigger || fire);
			if (g.kind == Kind::kBlaster && g.shot)
				gauge.weapon = g.shot->GetName();
			gauge.kind = static_cast<int>(g.kind);
			overlay::SetGauge(gauge);

			UpdateCameraPose();
		}

		const char* KindName(Kind a_kind)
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

		void Launch(Kind a_kind)
		{
			SKSE::log::info("Launching {}", KindName(a_kind));
			if (g.phase != Phase::kIdle) {
				SKSE::log::warn("Not launched: a flight is still {}", g.phase == Phase::kFlying ? "running" : "landing");
				return;
			}
			auto player = RE::PlayerCharacter::GetSingleton();
			auto cam = RE::PlayerCamera::GetSingleton();
			if (!player || !cam) {
				SKSE::log::warn("Not launched: no player or camera");
				return;
			}
			if (InFreeCamera(cam)) {
				Notify("Leave free camera (tfc) before casting");
				return;
			}

			const auto& cfg = GetConfig();
			g.kind = a_kind;

			// Find the radio first: no radio, no flight (never fly on the Deck's own sticks by accident).
			input::Reset();
			input::RawState probe{};
			const input::Selector sel{ cfg.joystickName, cfg.joystickIndex, cfg.allowGamepadFallback };
			for (int i = 0; i < 3 && !probe.connected; ++i)
				input::Poll(sel, probe);
			for (const auto& j : input::ListJoysticks())
				SKSE::log::info("Controller {}", j);
			if (!probe.connected) {
				Notify("Skyrim FPV: no radio found. Connect it, then cast again.");
				return;
			}

			const float yaw = player->GetAngleZ();  // Skyrim heading: clockwise from north (+Y)
			const RE::NiPoint3 fwd{ std::sin(yaw), std::cos(yaw), 0.0f };
			const RE::NiPoint3 start = player->GetPosition() + fwd * static_cast<float>(cfg.launchForwardMeters * kUnitsPerMeter) +
			                           RE::NiPoint3{ 0.0f, 0.0f, static_cast<float>(cfg.launchHeightMeters * kUnitsPerMeter) };

			g.fm.params = cfg.flight;
			g.fm.Reset(ToMeters(start), -static_cast<double>(yaw));  // right-handed yaw = -heading
			g.originM = g.fm.state.pos;
			g.flightTime = 0;
			g.debugTimer = 0;
			g.armedOnce = true;
			g.armSwitchPrev = false;
			g.ticks = 0;
			g.logTimer = 0;
			g.calibrating = cfg.calibrate || !cfg.calibrated;
			g_cal = {};
			g.lastTick = clock::now();
			UpdateCameraPose();

			g.fireCooldown = 0;
			g.triggerReady = false;
			g.triggerOff = 0;
			g.burst = false;
			g.home = player->GetPosition();
			g.shot = a_kind == Kind::kBlaster ? PickShot(player) : nullptr;
			g.shotStreams = g.shot && g.shot->GetCastingType() == RE::MagicSystem::CastingType::kConcentration;

			g.world = player->GetWorldspace();
			g.ground = player->GetPosition();
			g.groundTimer = 0;
			g.lead = {};
			g.sinceMove = 1e9;
			g.fallGuard = 0;
			g.checksLeft = 0;
			g.viewFix = 0;
			g.triggerWas = false;
			g.flown = false;
			g.shotWanted = false;
			g.stream = {};
			g.loopOn = false;
			g.recover = 0;
			g.lastUpkeep = clock::now();
			g.sweepFrom = start;
			g.rayBusy = false;
			g.raysSkipped = 0;
			// The caster is standing in a loaded cell. If the game's data doesn't say so, we're reading it
			// wrong for this version, so carry the player without checking.
			g.guard = CellReady(player->GetPosition());
			SKSE::log::info("World streaming: cell checks {}", g.guard ? "on" : "OFF");
			g.phase = Phase::kFlying;
			HoldAutosaves();
			SKSE::log::info("Entering drone camera");
			if (!EnterFreeCamera(cam)) {
				Notify("Skyrim FPV: could not take over the camera (see SkyrimFPV.log)");
				EndFlight(EndAction::kFade);
				return;
			}

			Notify(std::format("{} ({})", KindName(a_kind), probe.deviceName));
		}

		// Advances the flight by one frame. False while the game is paused.
		bool Fly()
		{
			const auto now = clock::now();
			double dt = std::chrono::duration<double>(now - g.lastTick).count();
			g.lastTick = now;
			if (dt > 0.1)
				dt = 1.0 / 60.0;  // coming back from a pause/menu: don't jump
			if (auto ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused())
				return false;
			g.flown = true;
			crash::Step("flight");
			Tick(dt);
			crash::Step("");
			return true;
		}

		void Upkeep(RE::PlayerCamera* a_cam, double a_dt)
		{
			if (g.phase == Phase::kEnding) {
				crash::Step("landing");
				UpdateLanding(a_dt);
				return;
			}
			if (IsLoadingScreen())
				return;
			crash::Step("shot");
			FireShot();
			if (!InFreeCamera(a_cam)) {
				crash::Step("camera");
				EnterFreeCamera(a_cam, false);
			}
		}

		// A save was loaded mid-flight. The normal view can only come back once the player has a body.
		void RecoverView(RE::PlayerCamera* a_cam, double a_dt)
		{
			if (g.phase != Phase::kIdle || IsLoadingScreen())
				return;
			auto player = RE::PlayerCharacter::GetSingleton();
			if (!player || !player->Get3D(false))
				return;
			SetPlayerHidden(false);
			if (InFreeCamera(a_cam)) {
				ExitFreeCamera(a_cam);
				g.recover -= a_dt;
			} else {
				SKSE::log::info("Normal view restored after loading");
				g.recover = 0;
			}
		}

		// The game can put the player back where their body last was. If they aren't where they landed,
		// send them there again.
		void CheckLanded(double a_dt)
		{
			if (g.checksLeft <= 0 || IsLoadingScreen())
				return;
			g.checkIn -= a_dt;
			if (g.checkIn > 0)
				return;
			auto player = RE::PlayerCharacter::GetSingleton();
			if (!player)
				return;
			constexpr float kStrayed = 1200.0f;  // more than anyone runs in the time between checks
			const auto at = player->GetPosition();
			const float dx = at.x - g.landing.x, dy = at.y - g.landing.y;
			const bool strayed = std::sqrt(dx * dx + dy * dy) > kStrayed;
			SKSE::log::info("After landing: player at ({:.0f}, {:.0f}, {:.0f}){}", at.x, at.y, at.z, strayed ? " - WRONG PLACE, moving" : "");
			if (!strayed) {
				g.checksLeft = 0;
				return;
			}
			--g.checksLeft;
			g.checkIn = 1.2;
			g.fallGuard = 3.0;
			MoveToProper(player, g.landing);
		}

		// Everything that changes the game, once a frame on the main thread. Not from SKSE tasks: those run
		// on job threads, where moving the player or switching cameras can hang the game.
		void Frame()
		{
			auto cam = RE::PlayerCamera::GetSingleton();
			if (!cam)
				return;
			const auto now = clock::now();
			const double dt = std::clamp(std::chrono::duration<double>(now - g.lastUpkeep).count(), 0.0, 0.1);
			g.lastUpkeep = now;

			if (const int kind = g_launch.exchange(-1); kind >= 0)
				Launch(static_cast<Kind>(kind));
			if (g.recover > 0)
				RecoverView(cam, dt);
			// The flight normally advances in the free camera's update. If something has knocked us out of
			// that camera, fly this frame from here so nothing freezes or skips.
			if (g.phase == Phase::kFlying && !g.flown && !InFreeCamera(cam) && !IsLoadingScreen())
				Fly();
			g.flown = false;
			if (g.phase != Phase::kIdle)
				Upkeep(cam, dt);
			else {
				if (g.viewFix > 0 && --g.viewFix == 0) {
					if (g.wasThirdPerson)
						cam->ForceThirdPerson();
					else
						cam->ForceFirstPerson();
				}
				if (g.fallGuard > 0) {
					g.fallGuard -= dt;
					ClearFall();
				}
				CheckLanded(dt);
			}
			crash::Step("");
		}

		// The player's own update: runs every frame in every camera. (PlayerCamera's update looks like the
		// natural place, but on 1.7.104 the game doesn't call it through the vtable.)
		struct PlayerHook
		{
			static void Update(RE::PlayerCharacter* a_this, float a_delta)
			{
				// Before the game's own update: that's where it crashes if the player has no cell.
				if (g.phase != Phase::kIdle)
					KeepPlayerInLoadedCell(a_this);
				_Update(a_this, a_delta);
				if (static bool seen = false; !std::exchange(seen, true))
					SKSE::log::info("Player update hook is running");
				Frame();
			}

			static inline REL::Relocation<decltype(Update)> _Update;

			static void Install()
			{
				REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_PlayerCharacter[0] };
				_Update = vtbl.write_vfunc(0xAD, Update);
			}
		};

		struct FreeCameraHooks
		{
			static void Update(RE::FreeCameraState* a_this, RE::BSTSmartPointer<RE::TESCameraState>& a_next)
			{
				if (g.phase == Phase::kIdle) {
					_Update(a_this, a_next);
					return;
				}
				// Backup: if the player's update has stopped, keep the flight or landing alive from here.
				if (clock::now() - g.lastUpkeep > std::chrono::milliseconds(250)) {
					if (static bool told = false; !std::exchange(told, true))
						SKSE::log::warn("Player update stalled; driving the flight from the camera");
					Frame();
				}
				if (g.phase == Phase::kEnding) {  // hold the view where the flight ended
					Apply(a_this);
					_Update(a_this, a_next);
					Apply(a_this);
					return;
				}
				if (g.phase != Phase::kFlying)
					return;

				if (!Fly())
					return;
				if (g.phase != Phase::kFlying)
					return;

				// The game builds the free-camera view from the state's own position and pitch/yaw
				// fields, so write the drone's pose into them, let the original update apply them,
				// and write them again in case it nudged them (e.g. from Deck stick drift).
				Apply(a_this);
				_Update(a_this, a_next);
				Apply(a_this);
			}

			static void Apply(RE::FreeCameraState* a_this)
			{
				const Vec3 f = g.fm.CameraOrientation().Rotate({ 0, 1, 0 });
				a_this->translation = g.camPos;
				a_this->rotation.x = static_cast<float>(std::asin(std::clamp(-f.z, -1.0, 1.0)));  // + = looking down
				a_this->rotation.y = static_cast<float>(std::atan2(f.x, f.y));                     // heading, clockwise from north
			}

			static void GetRotation(RE::FreeCameraState* a_this, RE::NiQuaternion& a_rot)
			{
				if (g.phase == Phase::kIdle) {
					_GetRotation(a_this, a_rot);
					return;
				}
				a_rot = g.camQ;
			}

			static void GetTranslation(RE::FreeCameraState* a_this, RE::NiPoint3& a_pos)
			{
				if (g.phase == Phase::kIdle) {
					_GetTranslation(a_this, a_pos);
					return;
				}
				a_pos = g.camPos;
			}

			static inline REL::Relocation<decltype(Update)> _Update;
			static inline REL::Relocation<decltype(GetRotation)> _GetRotation;
			static inline REL::Relocation<decltype(GetTranslation)> _GetTranslation;

			static void Install()
			{
				REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_FreeCameraState[0] };
				_Update = vtbl.write_vfunc(0x3, Update);
				_GetRotation = vtbl.write_vfunc(0x4, GetRotation);
				_GetTranslation = vtbl.write_vfunc(0x5, GetTranslation);
			}
		};
	}

	namespace
	{
		// The player update normally takes the launch within a frame. If it hasn't after a moment, launch
		// from here so a cast is never silently lost.
		void LaunchIfStillWaiting()
		{
			std::thread([]() {
				std::this_thread::sleep_for(std::chrono::milliseconds(300));
				if (g_launch.load() < 0)
					return;
				SKSE::GetTaskInterface()->AddTask([]() {
					if (const int kind = g_launch.exchange(-1); kind >= 0) {
						SKSE::log::warn("Player update did not take the launch; launching from a task");
						Launch(static_cast<Kind>(kind));
					}
				});
			}).detach();
		}
	}

	void InstallHooks()
	{
		FreeCameraHooks::Install();
		PlayerHook::Install();
		SKSE::log::info("Hooks installed");
		if (auto window = RE::BSGraphics::Renderer::GetCurrentRenderWindow(); window && window->swapChain) {
			overlay::Install(window->swapChain, RE::BSGraphics::Renderer::GetDevice());
			SKSE::log::info("Flight gauge overlay installed");
		} else {
			SKSE::log::warn("No swap chain yet; flight gauge disabled");
		}
		for (const auto& j : input::ListJoysticks())
			SKSE::log::info("Controller {}", j);
	}

	void SetPayload(RE::SpellItem* a_spell) { g_payload = a_spell; }
	void SetOwnSpells(std::vector<RE::SpellItem*> a_spells) { g_ownSpells = std::move(a_spells); }
	void SetIceSpell(RE::SpellItem* a_spell) { g_ice = a_spell; }

	void RequestLaunch(Kind a_kind)
	{
		g_launch = static_cast<int>(a_kind);  // picked up by the next player update
		LaunchIfStillWaiting();
	}

	void OnLoadStart()
	{
		g_launch = -1;
		ReleaseAutosaves();
		if (g.phase == Phase::kIdle)
			return;
		SKSE::log::info("Flight dropped: a save is loading");
		overlay::SetGauge({});
		SetPlayerHidden(false);
		g.stream = {};
		g.loopOn = false;
		g.burst = false;
		g.world = nullptr;
		g.fallGuard = 0;
		g.checksLeft = 0;
		g.viewFix = 0;
		g.phase = Phase::kIdle;
		g.droppedByLoad = true;
	}

	void OnLoadEnd()
	{
		if (std::exchange(g.droppedByLoad, false))
			g.recover = 10.0;
	}

	bool IsActive() { return g.phase != Phase::kIdle; }
}
