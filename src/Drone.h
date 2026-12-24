#pragma once
// The flights: launch, radio, physics, impacts, landing.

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

	// Spell the Kamikaze sets off (default: vanilla Fire Storm).
	void SetPayload(RE::SpellItem* a_spell);
	// Launches in the next frame. Safe to call from anywhere.
	void RequestLaunch(Kind a_kind);
	// Both once a frame, on the game's own thread. See Hooks.cpp.
	void Fly();    // the drone itself
	void Frame();  // everything around it: launching, shooting, landing
	bool IsActive();
	// A setting was changed in the pause menu. A flight that's waiting there gets it too.
	void SettingsChanged();

	// A save being loaded mid-flight ends the flight: nothing from the old game may be touched again.
	void OnLoadStart();
	void OnLoadEnd();
}
