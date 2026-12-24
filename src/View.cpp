#include "View.h"

#include "Config.h"
#include "CrashTrail.h"

#include <SKSE/SKSE.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace sf::view
{
	namespace
	{
		using clock = std::chrono::steady_clock;

		// The player has two bodies: arms for first person and the whole figure for everything else. The
		// game hides the one that doesn't belong in the current view.
		struct Hidden
		{
			bool figure{ false };
			bool arms{ true };
		};

		struct State
		{
			bool active{ false };
			bool fromFirstPerson{ false };
			Hidden hidden{};      // as the game had it before the flight
			Pose home{};
			Pose pose{};
			double settling{ 0 };   // seconds left to watch that the right body stays visible
			double recovering{ 0 };  // seconds left to get the normal view back after Drop()
			float ownWidth{ 0 };     // the game's field of view, in degrees
			bool unseen{ false };    // both bodies hidden after a landing, until they step out of the portal
			clock::time_point grabbed{};
		} g;

		// Who puts the drone's lean (roll) into the picture. Found out on the first flight.
		enum class LeanBy { kUnknown, kGame, kUs, kNobody };
		LeanBy g_leanBy{ LeanBy::kUnknown };

		bool InState(const RE::PlayerCamera* a_cam, RE::CameraState a_state) { return a_cam && a_cam->IsCurrentState(a_state, a_state); }

		bool IsHidden(const RE::NiAVObject* a_body) { return a_body && a_body->GetFlags().any(RE::NiAVObject::Flag::kHidden); }

		void SetHidden(RE::NiAVObject* a_body, bool a_hidden)
		{
			if (!a_body)
				return;
			if (a_hidden)
				a_body->GetFlags().set(RE::NiAVObject::Flag::kHidden);
			else
				a_body->GetFlags().reset(RE::NiAVObject::Flag::kHidden);
		}

		Hidden Bodies(const RE::PlayerCharacter* a_player)
		{
			return { IsHidden(a_player->Get3D(false)), IsHidden(a_player->Get3D(true)) };
		}

		void SetBodies(const RE::PlayerCharacter* a_player, const Hidden& a_hidden)
		{
			SetHidden(a_player->Get3D(false), a_hidden.figure);
			SetHidden(a_player->Get3D(true), a_hidden.arms);
		}

		// Makes the right body visible: as the game had it before the flight, or its usual choice if they're in
		// the other view now. Other views (menus, furniture) are the game's business. True if it changed anything.
		bool ShowRightBody(const RE::PlayerCamera* a_cam, const RE::PlayerCharacter* a_player)
		{
			const bool first = InState(a_cam, RE::CameraState::kFirstPerson);
			if (!first && !InState(a_cam, RE::CameraState::kThirdPerson))
				return false;
			const Hidden now = Bodies(a_player);
			const Hidden right = first == g.fromFirstPerson ? g.hidden : Hidden{ first, !first };
			if (now.figure == right.figure && now.arms == right.arms)
				return false;
			SetBodies(a_player, right);
			SKSE::log::info("View: figure {}, arms {} (the game had {}, {})", right.figure ? "hidden" : "shown", right.arms ? "hidden" : "shown",
				now.figure ? "hidden" : "shown", now.arms ? "hidden" : "shown");
			return true;
		}

		// The field of view, in degrees. 0: the game's own.
		void Widen(RE::PlayerCamera* a_cam, double a_degrees)
		{
			auto& width = a_cam->GetRuntimeData2().worldFOV;
			const float wanted = a_degrees > 0.0 ? static_cast<float>(a_degrees) : g.ownWidth;
			if (g.ownWidth > 0.0f && width != wanted)
				width = wanted;
		}

		// What the console's tfc does.
		bool EnterFreeCamera(RE::PlayerCamera* a_cam)
		{
			const crash::Doing doing("taking the camera");
			if (auto& state = a_cam->GetRuntimeData().cameraStates[RE::CameraState::kFree])
				a_cam->SetState(state.get());
			if (!InState(a_cam, RE::CameraState::kFree))
				a_cam->ToggleFreeCameraMode(false);
			return InState(a_cam, RE::CameraState::kFree);
		}

		void ReturnToNormalView(RE::PlayerCamera* a_cam, const RE::PlayerCharacter* a_player)
		{
			const crash::Doing doing("giving the view back");
			SetBodies(a_player, g.hidden);
			// The game only sorts out which body shows when the view changes between first and third person.
			// Coming from the free camera straight into first person, it thinks nothing has changed.
			a_cam->ForceThirdPerson();
			if (g.fromFirstPerson)
				a_cam->ForceFirstPerson();
			ShowRightBody(a_cam, a_player);
			a_cam->GetRuntimeData2().idleTimer = 0.0f;
			g.settling = 0.5;
			SKSE::log::info("View: back in {} person", InState(a_cam, RE::CameraState::kFirstPerson) ? "first" : "third");
		}

		// The camera's axes as the game stores them: columns are right, forward, up.
		RE::NiMatrix3 ToMatrix(const Quat& a_look)
		{
			const Vec3 axes[3] = { a_look.Rotate({ 1, 0, 0 }), a_look.Rotate({ 0, 1, 0 }), a_look.Rotate({ 0, 0, 1 }) };
			RE::NiMatrix3 m;
			for (int c = 0; c < 3; ++c) {
				m.entry[0][c] = static_cast<float>(axes[c].x);
				m.entry[1][c] = static_cast<float>(axes[c].y);
				m.entry[2][c] = static_cast<float>(axes[c].z);
			}
			return m;
		}

		float Difference(const RE::NiMatrix3& a, const RE::NiMatrix3& b)
		{
			float most = 0.0f;
			for (int r = 0; r < 3; ++r)
				for (int c = 0; c < 3; ++c)
					most = std::max(most, std::fabs(a.entry[r][c] - b.entry[r][c]));
			return most;
		}

		// Out of the portal: the right body appears.
		void Appear(const RE::PlayerCamera* a_cam, const RE::PlayerCharacter* a_player)
		{
			g.unseen = false;
			SetBodies(a_player, g.fromFirstPerson ? Hidden{ true, false } : Hidden{ false, true });
			ShowRightBody(a_cam, a_player);
			g.settling = 0.5;
		}

		Vec3 Forward() { return g.pose.look.Rotate({ 0, 1, 0 }); }
		// The drone's view, or the same with a level horizon if the lean is switched off.
		Quat Look() { return GetConfig().rollView ? g.pose.look : LookAlong(Forward()); }
	}

	bool InFreeCamera() { return InState(RE::PlayerCamera::GetSingleton(), RE::CameraState::kFree); }

	bool Riding()
	{
		auto cam = RE::PlayerCamera::GetSingleton();
		return InState(cam, RE::CameraState::kMount) || InState(cam, RE::CameraState::kDragon);
	}

	bool Active() { return g.active; }

	bool Take()
	{
		auto cam = RE::PlayerCamera::GetSingleton();
		auto player = RE::PlayerCharacter::GetSingleton();
		if (!cam || !player)
			return false;
		if (g.unseen)
			Appear(cam, player);  // cast again before they were even out: what's hidden now is our doing
		g = {};
		g.fromFirstPerson = InState(cam, RE::CameraState::kFirstPerson);
		if (g.fromFirstPerson || InState(cam, RE::CameraState::kThirdPerson))
			g.hidden = Bodies(player);

		constexpr float kEyes = 120.0f;
		constexpr float kFarthest = 2000.0f;
		const float heading = player->GetAngleZ();
		g.home = { player->GetPosition() + RE::NiPoint3{ 0.0f, 0.0f, kEyes }, LookAlong({ std::sin(heading), std::cos(heading), 0 }) };
		if (auto root = cam->cameraRoot.get(); root && (root->world.translate - player->GetPosition()).Length() < kFarthest) {
			const auto& m = root->world.rotate;
			g.home = { root->world.translate, LookAlong({ m.entry[0][1], m.entry[1][1], m.entry[2][1] }) };
		}
		g.pose = g.home;

		g.active = EnterFreeCamera(cam);
		if (const float width = cam->GetRuntimeData2().worldFOV; g.active && width > 10.0f && width < 170.0f)
			g.ownWidth = width;
		SKSE::log::info("View: {} person (figure {}, arms {}) -> drone{}", g.fromFirstPerson ? "first" : "third",
			g.hidden.figure ? "hidden" : "shown", g.hidden.arms ? "hidden" : "shown", g.active ? "" : ": REFUSED");
		return g.active;
	}

	void SetPose(const Pose& a_pose) { g.pose = a_pose; }

	const Pose& Home() { return g.home; }

	bool FirstPerson() { return g.fromFirstPerson; }

	void Forget() { g.unseen = false; }

	void Hold()
	{
		auto cam = RE::PlayerCamera::GetSingleton();
		auto player = RE::PlayerCharacter::GetSingleton();
		if (!g.active || !cam || !player)
			return;
		if (!InState(cam, RE::CameraState::kFree)) {
			const auto now = clock::now();
			if (now - g.grabbed > std::chrono::seconds(2))
				SKSE::log::info("View: another camera cut in (state {}); taking it back",
					cam->currentState ? static_cast<int>(cam->currentState->id) : -1);
			g.grabbed = now;
			EnterFreeCamera(cam);
		}
		Widen(cam, GetConfig().fieldOfView);
		SetBodies(player, { true, true });
		// The Deck gets no input while they fly on the radio. Without this the idle camera would start
		// circling the player the moment a long flight ends.
		cam->GetRuntimeData2().idleTimer = 0.0f;
	}

	void GiveBack()
	{
		if (!g.active)
			return;
		g.active = false;
		auto cam = RE::PlayerCamera::GetSingleton();
		auto player = RE::PlayerCharacter::GetSingleton();
		if (cam)
			Widen(cam, 0);
		if (cam && player)
			ReturnToNormalView(cam, player);
	}

	void Drop()
	{
		if (!g.active)
			return;
		g.active = false;
		g.recovering = 10.0;
		if (auto cam = RE::PlayerCamera::GetSingleton())
			Widen(cam, 0);
		if (auto player = RE::PlayerCharacter::GetSingleton())
			SetBodies(player, g.hidden);
	}

	void Idle(double a_dt, bool a_unseen)
	{
		if (g.recovering <= 0.0 && g.settling <= 0.0 && !g.unseen && !a_unseen)
			return;
		auto cam = RE::PlayerCamera::GetSingleton();
		auto player = RE::PlayerCharacter::GetSingleton();
		if (!cam || !player || !player->Get3D(false))
			return;
		if (g.recovering > 0.0) {
			g.recovering -= a_dt;
			if (InState(cam, RE::CameraState::kFree)) {
				ReturnToNormalView(cam, player);
			} else {
				g.recovering = 0.0;
				g.settling = 0.5;
			}
			return;
		}
		if (a_unseen) {
			g.unseen = true;
			SetBodies(player, { true, true });
			return;
		}
		if (g.unseen)
			Appear(cam, player);
		g.settling -= a_dt;
		ShowRightBody(cam, player);
	}

	void WriteTo(RE::FreeCameraState* a_state)
	{
		if (auto player = RE::PlayerCharacter::GetSingleton())
			SetBodies(player, { true, true });
		const Vec3 f = Forward();
		a_state->translation = g.pose.at;
		a_state->rotation.x = static_cast<float>(std::asin(std::clamp(-f.z, -1.0, 1.0)));  // + = looking down
		a_state->rotation.y = static_cast<float>(std::atan2(f.x, f.y));                     // heading, clockwise from north
	}

	RE::NiPoint3 Position() { return g.pose.at; }

	RE::NiQuaternion Rotation()
	{
		const Quat q = Look();
		return { static_cast<float>(q.w), static_cast<float>(q.x), static_cast<float>(q.y), static_cast<float>(q.z) };
	}

	// The game asks the camera state for its rotation (Rotation() above) and puts the answer on the camera,
	// so the lean should come through by itself. In case it uses only the state's own pitch and heading, add
	// the lean afterwards.
	void Lean(RE::TESCamera* a_camera)
	{
		constexpr float kSame = 0.02f, kClearlyLeaning = 0.15f;
		auto root = a_camera ? a_camera->cameraRoot.get() : nullptr;
		if (!root || !GetConfig().rollView)
			return;
		const auto wanted = ToMatrix(g.pose.look);
		if (g_leanBy == LeanBy::kUnknown) {
			const auto level = ToMatrix(LookAlong(Forward()));
			if (Difference(wanted, level) < kClearlyLeaning)
				return;
			g_leanBy = Difference(root->local.rotate, wanted) < kSame ? LeanBy::kGame :
			           Difference(root->local.rotate, level) < kSame  ? LeanBy::kUs :
			                                                            LeanBy::kNobody;
			SKSE::log::info("View: roll is applied by {}", g_leanBy == LeanBy::kGame ? "the game" :
														   g_leanBy == LeanBy::kUs   ? "the mod" :
																					   "nobody: another mod steers the camera");
		}
		if (g_leanBy != LeanBy::kUs)
			return;
		root->local.rotate = wanted;
		RE::NiUpdateData data{};
		root->Update(data);
	}
}
