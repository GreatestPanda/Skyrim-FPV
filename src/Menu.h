#pragma once
// FPV Settings in the pause menu: opens it, works it with a gamepad, the keyboard or the mouse, and saves what
// changed. The pause menu stays open underneath, so the game is paused and nobody can move meanwhile.
// Everything here belongs on the game's own thread.

#include <RE/Skyrim.h>

namespace sf::menu
{
	// Before the game's own menus get their input. True: this was meant for the settings, so they shouldn't.
	bool TakeInput(RE::InputEvent* const* a_events);
	// Every frame while the pause menu is open.
	void Frame();
}
