#include "Drone.h"

#include "Config.h"
#include "FlightModel.h"
#include "Input.h"
#include "Overlay.h"

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <thread>

namespace sf::drone
{
	namespace
	{
		using clock = std::chrono::steady_clock;

		constexpr double kUnitsPerMeter = 70.0;  // 1 Skyrim unit ~= 1.43 cm
		constexpr std::uint32_t kPadRB = 0x0200;  // XInput right shoulder
		constexpr std::uint32_t kPadLB = 0x0100;  // XInput left shoulder
		constexpr RE::FormID kXMarker = 0x0000003B;
		constexpr RE::FormID kPlayerFaction = 0x00000DB1;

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
			RE::ObjectRefHandle shooter{};  // invisible marker the ice spikes are cast from (fallback)
			RE::ActorHandle body{};         // the physical fairy the world can see and attack
			float bodyMaxHealth{ 1.0f };
			Kind kind{ Kind::kFire };
			double fireCooldown{ 0 };
		} g;

		RE::SpellItem* g_payload{ nullptr };
		RE::SpellItem* g_ice{ nullptr };

		// "Skyrim.esm|0x023AA6" -> form
		RE::TESForm* ParseForm(const std::string& a_spec)
		{
			const auto bar = a_spec.find('|');
			if (bar == std::string::npos)
				return nullptr;
			try {
				const auto id = static_cast<RE::FormID>(std::stoul(a_spec.substr(bar + 1), nullptr, 16)) & 0x00FFFFFF;
				return RE::TESDataHandler::GetSingleton()->LookupForm(id, a_spec.substr(0, bar));
			} catch (...) {
				return nullptr;
			}
		}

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

		const char* CalPrompt(const Calibration& c)
		{
			if (c.releasing) {
				switch (c.step) {
				case Calibration::kThrottle:
					return "Got it. Now bring the THROTTLE back DOWN";
				case Calibration::kFire:
				case Calibration::kDetonate:
					return "Got it. Flip that switch back OFF";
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
				return "Flip your ICE SPIKE switch (SD) ON - or wait to skip";
			case Calibration::kDetonate:
				return "Flip the switch you want for LAND HERE NOW - or wait to skip";
			default:
				return "Calibration saved!";
			}
		}

		// Returns true when calibration has finished.
		bool RunCalibration(const input::RawState& in, double dt)
		{
			auto& c = g_cal;
			c.timer += dt;
			if (c.step == Calibration::kFire)  // SlowBlinkFPV has no ice spikes: skip that step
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
							s.invert = v < c.rest[best];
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

			if (isSwitch && c.timer > 7.0 && c.found < 0) {  // skipped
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
				return sw.invert ? s.axes[sw.index] < -0.5 : s.axes[sw.index] > 0.5;
			default:
				return false;
			}
		}

		// Havok ray cast between two points in game units. Returns the hit point.
		bool RaycastOnce(const RE::NiPoint3& a_from, const RE::NiPoint3& a_to, RE::NiPoint3& a_hit, RE::TESObjectREFR** a_hitRef,
			RE::COL_LAYER* a_layer);

		// Things the fairy can actually crash into: solid, visible world geometry and bodies.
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

		// Same, but passes through the fairy's own body and anything that isn't solid.
		bool Raycast(const RE::NiPoint3& a_from, const RE::NiPoint3& a_to, RE::NiPoint3& a_hit)
		{
			auto body = g.body.get();
			RE::NiPoint3 from = a_from;
			for (int i = 0; i < 6; ++i) {
				RE::TESObjectREFR* ref = nullptr;
				RE::COL_LAYER layer = RE::COL_LAYER::kUnidentified;
				if (!RaycastOnce(from, a_to, a_hit, &ref, &layer))
					return false;
				const bool ownBody = (body && ref == body.get()) || (ref && ref == RE::PlayerCharacter::GetSingleton());
				if (!ownBody && IsSolid(layer) && !IsInvisibleBlocker(ref)) {
					SKSE::log::info("Impact: layer {} ref {:08X} '{}'", static_cast<int>(layer), ref ? ref->GetFormID() : 0u,
						ref && ref->GetBaseObject() ? ref->GetBaseObject()->GetName() : "");
					return true;
				}
				RE::NiPoint3 dir = a_to - from;
				if (dir.Unitize() < 1.0f)
					return false;
				from = a_hit + dir * (ownBody ? 25.0f : 5.0f);  // step past it and look again
			}
			return false;
		}

		bool RaycastOnce(const RE::NiPoint3& a_from, const RE::NiPoint3& a_to, RE::NiPoint3& a_hit, RE::TESObjectREFR** a_hitRef,
			RE::COL_LAYER* a_layer)
		{
			auto player = RE::PlayerCharacter::GetSingleton();
			auto cell = player ? player->GetParentCell() : nullptr;
			auto world = cell ? cell->GetbhkWorld() : nullptr;
			if (!world)
				return false;

			const float s = RE::bhkWorld::GetWorldScale();
			RE::bhkPickData pick{};
			pick.rayInput.from = RE::hkVector4(a_from.x * s, a_from.y * s, a_from.z * s, 0.0f);
			pick.rayInput.to = RE::hkVector4(a_to.x * s, a_to.y * s, a_to.z * s, 0.0f);
			pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kProjectile);  // hits bodies, like an arrow

			if (!world->PickObject(pick) && !pick.rayOutput.HasHit())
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

		// True only when the fairy is actually touching a living actor's body (inside its outline).
		bool TouchingActor(const RE::NiPoint3& a_drone, RE::NiPoint3& a_contact)
		{
			auto lists = RE::ProcessLists::GetSingleton();
			auto player = RE::PlayerCharacter::GetSingleton();
			if (!lists || !player)
				return false;
			constexpr float kFairyRadius = 6.0f;  // ~9 cm
			for (auto& handle : lists->highActorHandles) {
				auto actor = handle.get();
				if (!actor || actor.get() == player || actor->IsDead() || actor->GetHandle() == g.body)
					continue;
				const auto pos = actor->GetPosition();
				const float scale = actor->GetScale();
				const auto bmax = actor->GetBoundMax();
				const auto bmin = actor->GetBoundMin();
				const float halfW = 0.5f * std::max(bmax.x - bmin.x, bmax.y - bmin.y) * scale * 0.7f;  // trim the box to the body
				const float height = (bmax.z - bmin.z) * scale;
				const float dx = a_drone.x - pos.x, dy = a_drone.y - pos.y, dz = a_drone.z - pos.z;
				if (dz >= -kFairyRadius && dz <= height + kFairyRadius &&
					std::sqrt(dx * dx + dy * dy) <= halfW + kFairyRadius) {
					SKSE::log::info("Impact: touched {:08X} '{}'", actor->GetFormID(), actor->GetName());
					a_contact = a_drone;
					return true;
				}
			}
			return false;
		}

		void Detonate(RE::NiPoint3 a_at, RE::NiPoint3 a_dir)
		{
			auto player = RE::PlayerCharacter::GetSingleton();
			auto markerBase = RE::TESForm::LookupByID<RE::TESBoundObject>(kXMarker);
			if (!player || !markerBase || !g_payload) {
				SKSE::log::warn("Detonate skipped (player={}, marker={}, payload={})", player != nullptr,
					markerBase != nullptr, g_payload != nullptr);
				return;
			}

			if (a_dir.Unitize() < 1e-3f)
				a_dir = { 0.0f, 0.0f, -1.0f };

			auto marker = player->PlaceObjectAtMe(markerBase, false);
			if (!marker)
				return;

			// Sit just short of the impact point, facing it, and cast the payload from there.
			marker->SetPosition(a_at - a_dir * 40.0f);
			marker->data.angle.x = std::asin(std::clamp(-a_dir.z, -1.0f, 1.0f));  // +x = pitch down
			marker->data.angle.y = 0.0f;
			marker->data.angle.z = std::atan2(a_dir.x, a_dir.y);  // clockwise from north

			if (auto caster = marker->GetMagicCaster(RE::MagicSystem::CastingSource::kInstant)) {
				caster->CastSpellImmediate(g_payload, false, nullptr, 1.0f, false,
					static_cast<float>(GetConfig().explosionDamage), player);
			} else {
				SKSE::log::warn("Marker has no magic caster; payload not cast");
			}

			// Clean the marker up once the projectile is long gone.
			const auto handle = marker->GetHandle();
			std::thread([handle]() {
				std::this_thread::sleep_for(std::chrono::seconds(10));
				SKSE::GetTaskInterface()->AddTask([handle]() {
					if (auto ref = handle.get()) {
						ref->Disable();
						ref->SetDelete(true);
					}
				});
			}).detach();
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
		void MoveToProper(RE::TESObjectREFR* a_ref, const RE::NiPoint3& a_pos)
		{
			using func_t = void (*)(RE::TESObjectREFR*, const RE::ObjectRefHandle&, RE::TESObjectCELL*, RE::TESWorldSpace*,
				const RE::NiPoint3&, const RE::NiPoint3&);
			static REL::Relocation<func_t> func{ RELOCATION_ID(56227, 56626) };
			auto tes = RE::TES::GetSingleton();
			RE::TESObjectCELL* cell = tes ? tes->GetCell(a_pos) : nullptr;
			if (!cell)
				cell = a_ref->GetParentCell();
			func(a_ref, RE::ObjectRefHandle(), cell, a_ref->GetWorldspace(), a_pos, a_ref->data.angle);
		}

		// True when an exterior position lies in a different cell than the one the reference is in.
		bool LeftCell(RE::TESObjectREFR* a_ref, const RE::NiPoint3& a_pos)
		{
			auto cell = a_ref->GetParentCell();
			if (!cell || !cell->IsExteriorCell())
				return false;
			auto c = cell->GetCoordinates();
			if (!c)
				return false;
			const int cx = static_cast<int>(std::floor(a_pos.x / 4096.0f));
			const int cy = static_cast<int>(std::floor(a_pos.y / 4096.0f));
			return c->cellX != cx || c->cellY != cy;
		}

		// Lightning Fairy: the player IS the fairy. Move the (hidden) character with it every frame so
		// the world loads around it, keep them unhurt, and never let it count as a fall.
		void CarryPlayer(const RE::NiPoint3& a_at)
		{
			auto player = RE::PlayerCharacter::GetSingleton();
			if (!player)
				return;
			const RE::NiPoint3 pos{ a_at.x, a_at.y, a_at.z - 64.0f };
			static auto lastHandover = clock::now();
			if (LeftCell(player, pos) && clock::now() - lastHandover > std::chrono::milliseconds(300)) {
				lastHandover = clock::now();
				MoveToProper(player, pos);  // crossing into a new cell: let the game load around us
				SKSE::log::info("Lightning: handed player over to cell at ({:.0f}, {:.0f})", pos.x, pos.y);
				// Moving the player resets the camera; put the fairy view straight back.
				SKSE::GetTaskInterface()->AddTask([]() {
					auto cam = RE::PlayerCamera::GetSingleton();
					if (g.phase == Phase::kFlying && cam && !InFreeCamera(cam)) {
						SKSE::log::info("Lightning: camera was reset by the move; re-entering");
						EnterFreeCamera(cam, false);
					}
				});
			} else {
				player->SetPosition(pos, true);
			}
			SetPlayerHidden(true);
			ClearFall();
			auto* av = player->AsActorValueOwner();
			const float missing = av->GetPermanentActorValue(RE::ActorValue::kHealth) - av->GetActorValue(RE::ActorValue::kHealth);
			if (missing > 0.0f)
				av->RestoreActorValue(RE::ActorValue::kHealth, missing);
		}

		// Lightning Fairy: carry the caster to where the fairy struck, a little short of the surface.
		void Teleport(RE::NiPoint3 a_at, RE::NiPoint3 a_dir)
		{
			auto player = RE::PlayerCharacter::GetSingleton();
			if (!player)
				return;
			if (a_dir.Unitize() < 1e-3f)
				a_dir = { 0.0f, 0.0f, -1.0f };
			RE::NiPoint3 dest = a_at - a_dir * 50.0f;  // step back out of the wall / ground
			dest.z += 20.0f;
			MoveToProper(player, dest);  // proper cell handover, so landing somewhere new is safe
			SKSE::log::info("Lightning Fairy teleport to ({:.0f}, {:.0f}, {:.0f})", dest.x, dest.y, dest.z);
		}

		enum class EndAction { kFade, kExplode, kTeleport };

		// Leaves drone mode on the next main-thread task (never toggle the camera from inside its update).
		void EndFlight(EndAction a_action, RE::NiPoint3 a_at = {}, RE::NiPoint3 a_dir = {})
		{
			if (g.phase != Phase::kFlying)
				return;
			g.phase = Phase::kEnding;
			overlay::SetGauge({});
			SKSE::GetTaskInterface()->AddTask([a_action, a_at, a_dir]() {
				if (auto s = g.shooter.get()) {
					s->Disable();
					s->SetDelete(true);
				}
				g.shooter = {};
				if (auto b = g.body.get()) {
					b->Disable();
					b->SetDelete(true);
				}
				g.body = {};
				auto cam = RE::PlayerCamera::GetSingleton();
				ExitFreeCamera(cam);
				if (g.kind == Kind::kLightning) {
					SetPlayerHidden(false);
					ClearFall();
					// Keep clearing for a couple of seconds while they settle on the ground.
					std::thread([]() {
						for (int i = 0; i < 20; ++i) {
							std::this_thread::sleep_for(std::chrono::milliseconds(100));
							SKSE::GetTaskInterface()->AddTask([]() { ClearFall(); });
						}
					}).detach();
				}
				g.phase = Phase::kIdle;
				if (a_action == EndAction::kExplode)
					Detonate(a_at, a_dir);
				else if (a_action == EndAction::kTeleport)
					Teleport(a_at, a_dir);
			});
		}

		// Casts one ice spike from just in front of the fairy, along the camera's line of sight.
		void FireIce()
		{
			if (!g_ice)
				return;
			const Vec3 fwd = g.fm.CameraOrientation().Rotate({ 0, 1, 0 });
			RE::NiPoint3 dir{ static_cast<float>(fwd.x), static_cast<float>(fwd.y), static_cast<float>(fwd.z) };
			const RE::NiPoint3 from = ToGame(g.fm.state.pos) + dir * 60.0f;
			SKSE::GetTaskInterface()->AddTask([from, dir]() {
				auto player = RE::PlayerCharacter::GetSingleton();
				if (!player || !g_ice)
					return;
				// Cast by the fairy itself, so whatever it hits turns on the fairy.
				if (auto body = g.body.get()) {
					body->data.angle = { std::asin(std::clamp(-dir.z, -1.0f, 1.0f)), 0.0f, std::atan2(dir.x, dir.y) };
					if (auto caster = body->GetMagicCaster(RE::MagicSystem::CastingSource::kInstant)) {
						caster->CastSpellImmediate(g_ice, false, nullptr, 1.0f, false, 0.0f, body.get());
						return;
					}
				}
				auto ref = g.shooter.get();
				if (!ref)
					return;
				ref->SetPosition(from);
				ref->data.angle = { std::asin(std::clamp(-dir.z, -1.0f, 1.0f)), 0.0f, std::atan2(dir.x, dir.y) };
				if (auto caster = ref->GetMagicCaster(RE::MagicSystem::CastingSource::kInstant))
					caster->CastSpellImmediate(g_ice, false, nullptr, 1.0f, false, 0.0f, player);
			});
		}

		// What the current fairy does when it strikes something (or its switch is flipped).
		void Strike(RE::NiPoint3 a_at, RE::NiPoint3 a_dir)
		{
			switch (g.kind) {
			case Kind::kFire:
				EndFlight(EndAction::kExplode, a_at, a_dir);
				break;
			case Kind::kLightning:
				EndFlight(EndAction::kTeleport, a_at, a_dir);
				break;
			case Kind::kIce:
				Notify("The ice fairy shatters");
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

			// Radio calibration wizard: the fairy holds still until it's done.
			if (g.calibrating) {
				if (auto body = g.body.get())
					if (auto root = body->Get3D())
						root->GetFlags().set(RE::NiAVObject::Flag::kHidden);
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
			if (g.logTimer >= 5.0) {
				g.logTimer = 0;
				SKSE::log::info("Flying {:.0f}s thr {:.2f} roll {:+.2f} pitch {:+.2f} yaw {:+.2f}", g.flightTime,
					sticks.throttle, sticks.roll, sticks.pitch, sticks.yaw);
			}

			if (abort) {
				Notify("The fairy fades away");
				EndFlight(EndAction::kFade);
				return;
			}

			// --- physics --- (the fairy hovers in place, spectrally, until first armed)
			const RE::NiPoint3 before = ToGame(fm.state.pos);
			if (g.armedOnce) {
				fm.Step(sticks, a_dt);
				g.flightTime += a_dt;
			}
			const RE::NiPoint3 after = ToGame(fm.state.pos);
			RE::NiPoint3 velDir = after - before;
			if (g.kind == Kind::kLightning)
				CarryPlayer(after);

			g.fireCooldown -= a_dt;
			if (g.kind == Kind::kIce && fire && g.armedOnce && g.fireCooldown <= 0.0) {
				FireIce();
				g.fireCooldown = 1.0 / std::max(0.5, cfg.fireRate);
			}

			if (detonate) {
				const auto fwd = fm.state.q.Rotate({ 0, 1, 0 });
				if (g.kind != Kind::kIce)  // ice fairy has no detonate action
					Strike(after, velDir.Length() > 0.5f ? velDir : ToGame(fwd));
				return;
			}

			// Backup ground check from the terrain heightmap: catches the ground even where its
			// collision hasn't streamed in yet.
			if (g.flightTime > cfg.collisionGraceSeconds) {
				float land = 0.0f;
				RE::NiPoint3 below{};
				if (auto tes = RE::TES::GetSingleton(); tes && tes->GetLandHeight(after, land) && after.z < land - 30.0f &&
					!Raycast(RE::NiPoint3{ after.x, after.y, land + 400.0f }, RE::NiPoint3{ after.x, after.y, land - 400.0f }, below)) {
					// Well under the terrain, and no real collision there yet: count it as hitting the ground.
					SKSE::log::info("Impact: terrain heightmap at ({:.0f}, {:.0f}, {:.0f})", after.x, after.y, land);
					Strike(RE::NiPoint3{ after.x, after.y, land }, velDir);
					return;
				}
			}

			if (g.flightTime > cfg.collisionGraceSeconds) {
				// Sweep a little ahead so fast passes through thin geometry still register.
				RE::NiPoint3 ahead = velDir;
				if (ahead.Unitize() > 0.0f) {
					RE::NiPoint3 hit{};
					if (Raycast(before, after + ahead * 10.0f, hit)) {
						Strike(hit, velDir);
						return;
					}
				}
				RE::NiPoint3 contact{};
				if (TouchingActor(after, contact)) {
					Strike(contact, velDir);
					return;
				}
			}

			if (cfg.maxFlightSeconds > 0 && g.flightTime > cfg.maxFlightSeconds) {
				Notify("Your magicka can no longer hold the fairy");
				EndFlight(EndAction::kFade);
				return;
			}
			if (cfg.maxRangeMeters > 0 && (fm.state.pos - g.originM).Length() > cfg.maxRangeMeters) {
				Notify("The fairy drifted beyond your reach");
				EndFlight(EndAction::kFade);
				return;
			}

			// Keep the physical fairy on the camera, facing where it flies; check if it was killed.
			float healthFrac = -1.0f;
			if (auto body = g.body.get()) {
				const Vec3 f = fm.CameraOrientation().Rotate({ 0, 1, 0 });
				RE::NiPoint3 at = ToGame(fm.state.pos);
				at.z -= static_cast<float>(60.0 * cfg.fairyScale);  // actor origin is at its feet
				body->SetPosition(at, true);  // keep its collision capsule with it so hits land
				body->data.angle = { static_cast<float>(std::asin(std::clamp(-f.z, -1.0, 1.0))), 0.0f,
					static_cast<float>(std::atan2(f.x, f.y)) };
				// You fly from inside it, so you never see it; everyone else still detects and targets it.
				if (auto root = body->Get3D())
					root->GetFlags().set(RE::NiAVObject::Flag::kHidden);

				auto* av = body->AsActorValueOwner();
				if (cfg.fairyInvincible || g.flightTime < cfg.fairyGraceSeconds) {
					// Protected while it gets clear of the caster: undo any damage taken so far.
					const float missing = g.bodyMaxHealth - av->GetActorValue(RE::ActorValue::kHealth);
					if (missing > 0.0f)
						av->RestoreActorValue(RE::ActorValue::kHealth, missing);
				}
				const float hp = av->GetActorValue(RE::ActorValue::kHealth);
				healthFrac = std::clamp(hp / g.bodyMaxHealth, 0.0f, 1.0f);
				if (!cfg.fairyInvincible && g.flightTime >= cfg.fairyGraceSeconds && (body->IsDead() || hp <= 0.0f)) {
					if (g.kind == Kind::kFire) {
						Notify("The fire fairy bursts as it dies!");
						Strike(after, velDir);
					} else {
						Notify("The fairy was destroyed");
						EndFlight(EndAction::kFade);
					}
					return;
				}
			}

			overlay::Gauge gauge{};
			gauge.visible = true;
			gauge.health = cfg.fairyInvincible ? -1.0f : healthFrac;
			gauge.showTimer = cfg.maxFlightSeconds > 0;
			gauge.showSticks = cfg.showSticks;
			gauge.roll = static_cast<float>(sticks.roll);
			gauge.pitch = static_cast<float>(sticks.pitch);
			gauge.yaw = static_cast<float>(sticks.yaw);
			gauge.throttle = static_cast<float>(sticks.throttle);
			gauge.secondsLeft = static_cast<float>(cfg.maxFlightSeconds - g.flightTime);
			gauge.fraction = static_cast<float>(1.0 - g.flightTime / std::max(1.0, cfg.maxFlightSeconds));
			gauge.armed = true;
			gauge.firing = g.kind == Kind::kIce && fire && g.armedOnce;
			gauge.kind = static_cast<int>(g.kind);
			overlay::SetGauge(gauge);

			UpdateCameraPose();
		}

		void Launch(Kind a_kind)
		{
			if (g.phase != Phase::kIdle)
				return;
			auto player = RE::PlayerCharacter::GetSingleton();
			auto cam = RE::PlayerCamera::GetSingleton();
			if (!player || !cam)
				return;
			if (InFreeCamera(cam)) {
				Notify("Leave free camera (tfc) before summoning the fairy");
				return;
			}

			const auto& cfg = GetConfig();
			g.kind = a_kind;

			// Find the radio first: no radio, no fairy (never fly on the Deck's own sticks by accident).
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
			g.body = {};
			if (cfg.physicalFairy && a_kind != Kind::kLightning) {  // Lightning: the player is the body
				auto bodyBase = ParseForm(cfg.fairyBody);
				auto npc = bodyBase ? bodyBase->As<RE::TESNPC>() : nullptr;
				RE::NiPointer<RE::TESObjectREFR> ref;
				if (npc)
					ref = player->PlaceObjectAtMe(npc, false);
				RE::Actor* actor = ref ? ref->As<RE::Actor>() : nullptr;
				if (actor) {
					ref->SetPosition(start);
					ref->SetScale(static_cast<float>(cfg.fairyScale));
					actor->EnableAI(false);  // we fly it; others still see, chase and attack it
					if (auto faction = RE::TESForm::LookupByID<RE::TESFaction>(kPlayerFaction))
						actor->AddToFaction(faction, 0);
					// Invincible: a huge health pool, topped up every frame, so nothing can bring it down.
					const double maxHp = cfg.fairyInvincible ? 100000.0 : cfg.fairyHealth;
					actor->AsActorValueOwner()->SetBaseActorValue(RE::ActorValue::kHealth, static_cast<float>(maxHp));
					g.bodyMaxHealth = static_cast<float>(std::max(1.0, maxHp));
					g.body = actor->GetHandle();
					SKSE::log::info("Physical fairy spawned ({:08X})", actor->GetFormID());
				} else {
					SKSE::log::warn("Could not spawn the fairy body '{}'", cfg.fairyBody);
				}
			}
			if (auto markerBase = RE::TESForm::LookupByID<RE::TESBoundObject>(kXMarker)) {
				if (auto shooter = player->PlaceObjectAtMe(markerBase, false))
					g.shooter = shooter->GetHandle();
			}

			g.phase = Phase::kFlying;
			SKSE::log::info("Entering drone camera");
			if (!EnterFreeCamera(cam)) {
				Notify("Skyrim FPV: could not take over the camera (see SkyrimFPV.log)");
				EndFlight(EndAction::kFade);
				return;
			}

			Notify(std::format("SlowBlinkFPV summoned ({})", probe.deviceName));
		}

		// After the game has positioned the camera for the frame, put it where the fairy is.
		// (On 1.7 the free-camera state's GetRotation/GetTranslation aren't consulted, so this is
		// what actually moves the view.)
		struct PlayerCameraHook
		{
			static void Update(RE::PlayerCamera* a_this)
			{
				_Update(a_this);
				if (g.phase != Phase::kFlying)
					return;
				auto root = a_this->cameraRoot;
				if (!root)
					return;
				root->local.translate = g.camPos;
				root->local.rotate = g.camRot;
				RE::NiUpdateData ud{};
				root->Update(ud);
			}

			static inline REL::Relocation<decltype(Update)> _Update;

			static void Install()
			{
				REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_PlayerCamera[0] };
				_Update = vtbl.write_vfunc(0x2, Update);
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
				if (g.phase == Phase::kEnding)
					return;

				const auto now = clock::now();
				double dt = std::chrono::duration<double>(now - g.lastTick).count();
				g.lastTick = now;
				if (dt > 0.1)
					dt = 1.0 / 60.0;  // coming back from a pause/menu: don't jump

				if (auto ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused())
					return;
				Tick(dt);
				if (g.phase != Phase::kFlying)
					return;

				// The game builds the free-camera view from the state's own position and pitch/yaw
				// fields, so write the fairy's pose into them, let the original update apply them,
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

	void InstallHooks()
	{
		FreeCameraHooks::Install();
		PlayerCameraHook::Install();
		SKSE::log::info("Camera hooks installed");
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
	void SetIceSpell(RE::SpellItem* a_spell) { g_ice = a_spell; }

	void RequestLaunch(Kind a_kind)
	{
		SKSE::GetTaskInterface()->AddTask([a_kind]() { Launch(a_kind); });
	}

	bool IsActive() { return g.phase != Phase::kIdle; }
}
