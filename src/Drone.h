#pragma once

#include <vector>

namespace RE
{
	class SpellItem;
}

namespace sf::drone
{
	enum class Kind
	{
		kTeleport,  // you travel with it and stand where it strikes
		kKamikaze,  // Fire Storm on impact, trigger or leaving its range; you return to where you cast
		kBlaster,   // the trigger fires your other hand's spell; you return to where you cast
	};

	// Hooks the free-camera state so the drone can drive the camera (with full roll).
	void InstallHooks();
	// Spell the Kamikaze sets off (default: vanilla Fire Storm).
	void SetPayload(RE::SpellItem* a_spell);
	// The FPV spells themselves, so the Blaster can tell which hand holds the other spell.
	void SetOwnSpells(std::vector<RE::SpellItem*> a_spells);
	// What the Blaster fires when the other hand holds nothing usable (default: vanilla Ice Spike).
	void SetIceSpell(RE::SpellItem* a_spell);
	// Launches after the next camera update (safe to call from event sinks).
	void RequestLaunch(Kind a_kind);
	// A save being loaded mid-flight ends the flight: nothing from the old game may be touched again.
	void OnLoadStart();
	void OnLoadEnd();
	bool IsActive();
}
