#pragma once
// The player during a flight: hidden, unhurt and carried along with the drone, then put down properly.
// Everything here belongs on the game's own thread, except KeepInACell.

#include <RE/Skyrim.h>

namespace sf::caster
{
	// Before a flight changes anything. Blocks saving until End().
	void Begin();
	void End();
	// Where they stood.
	const RE::NiPoint3& Home();

	// Along with the drone, high above it.
	void Carry(const RE::NiPoint3& a_drone);
	// No damage, no falling, and nothing trailing through the view. a_showEffects: let their magic show.
	void KeepSafe(bool a_showEffects = false);
	// Just the falling, for the first moments back on the ground.
	void NoFall();
	// Something else has moved them: fast travel, a door, a script.
	bool MovedByGame();

	// As close to a spot as the loaded cells allow, a leap every frame. True once they're there. Loading
	// follows the camera, so it has to come along for them to get any further.
	bool GoTo(const RE::NiPoint3& a_spot);
	RE::NiPoint3 At();
	// The game's own "move to". Reaches cells that aren't loaded, but can show a loading screen.
	void MoveTo(const RE::NiPoint3& a_spot);
	// Once there: files them under the cell they're standing in.
	void HandOver(const RE::NiPoint3& a_spot);
	// The game agrees they're there, and they have a body.
	bool InPlace(const RE::NiPoint3& a_spot);

	// Casts a spell on the spot where they are, as their own.
	bool CastHere(RE::SpellItem* a_spell);
	void Dispel(RE::SpellItem* a_spell);

	// Call before the game's own player update, whatever thread that's on.
	void KeepInACell(RE::PlayerCharacter* a_player);
	// A different game is loading: nothing remembered from this one is valid any more.
	void Forget();
}
