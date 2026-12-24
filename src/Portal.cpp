#include "Portal.h"

#include "Config.h"
#include "CrashTrail.h"

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

#include <cmath>

namespace sf::portal
{
	namespace
	{
		RE::TESBoundObject* g_effect{ nullptr };

		struct State
		{
			RE::ObjectRefHandle object{};
			bool open{ false };
			bool seen{ false };  // its model has loaded
			double time{ 0 };    // s since that changed
		} g;
	}

	void SetEffect(RE::TESBoundObject* a_effect) { g_effect = a_effect; }

	void Forget() { g = {}; }

	void Open(bool a_infront)
	{
		constexpr float kStep = 60.0f;
		auto player = RE::PlayerCharacter::GetSingleton();
		auto data = RE::TESDataHandler::GetSingleton();
		auto cell = player ? player->GetParentCell() : nullptr;
		if (!g_effect || !data || !cell || GetConfig().landingEffect == "none")
			return;
		const crash::Doing doing("opening the portal");
		const float heading = player->GetAngleZ();
		auto at = player->GetPosition();
		if (a_infront)
			at += RE::NiPoint3{ std::sin(heading), std::cos(heading), 0.0f } * kStep;
		g = {};
		g.object = data->CreateReferenceAtLocation(g_effect, at, { 0.0f, 0.0f, heading }, cell, player->GetWorldspace(), nullptr, nullptr,
			RE::ObjectRefHandle(), false, true);
		g.open = g.object.get() != nullptr;
		SKSE::log::info("Portal {}", g.open ? "open" : "didn't open");
	}

	bool Update(double a_dt)
	{
		constexpr double kLoads = 0.5, kAppear = 0.7, kPlayed = 8.0;
		if (!g.open)
			return false;
		auto object = g.object.get();
		if (!object || object->IsDeleted()) {  // it clears itself away
			g = {};
			return false;
		}
		g.time += a_dt;
		if (!g.seen && (object->Get3D() || g.time > kLoads)) {
			g.seen = true;
			g.time = 0;
		}
		if (g.seen && g.time > kPlayed) {
			object->Disable();
			object->SetDelete(true);
			g = {};
			return false;
		}
		return !g.seen || g.time < kAppear;
	}
}
