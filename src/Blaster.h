#pragma once
// FPV Blaster's gun: shoots the spell from the caster's other hand out of the drone's camera.
// Everything here belongs on the game's own thread.

#include <RE/Skyrim.h>

#include <vector>

namespace sf::blaster
{
	// The FPV spells themselves, to tell which hand holds the other spell.
	void SetOwnSpells(std::vector<RE::SpellItem*> a_spells);
	// What it shoots when the other hand holds nothing usable.
	void SetFallback(RE::SpellItem* a_spell);

	void Load();     // picks the spell, at the start of a flight
	void Unload();   // ends a stream that's still going, and its sound
	void Forget();   // the same while a save loads: the stream goes with its world, the sound wouldn't
	const char* SpellName();

	// Every frame. Fires while a_trigger is true.
	void Update(bool a_trigger, const RE::NiPoint3& a_muzzle, const RE::NiPoint3& a_direction, double a_dt);
}
