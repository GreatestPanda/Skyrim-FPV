#pragma once
// The summoning portal that FPV Teleport puts the caster down in, the one a Daedra steps out of.
// Everything here belongs on the game's own thread.

namespace RE
{
	class TESBoundObject;
}

namespace sf::portal
{
	// The game's own object for it. None: land without one.
	void SetEffect(RE::TESBoundObject* a_effect);
	// Opens where the player stands. a_infront: a step ahead of them, to be seen through their own eyes.
	void Open(bool a_infront);
	// Every frame outside a flight. True while the caster hasn't come out yet.
	bool Update(double a_dt);
	// A different game is loading: it took the portal with it.
	void Forget();
}
