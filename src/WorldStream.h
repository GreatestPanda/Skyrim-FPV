#pragma once
// Decides where to carry the hidden player during a flight.
// Pure C++ with no game dependencies so it can be unit-tested on any platform.
//
// Skyrim only has collision in the cells it has loaded: 5x5, around the camera while the free camera is
// in use. The player goes along in the drone's own cell. In a different one, the game keeps redrawing the
// distant land around two places at once, and once the player's cell unloads the game can crash.
// Nothing in here may ever change the drone's own motion: flight is never slowed, held or nudged.

#include "FlightModel.h"

#include <algorithm>
#include <cmath>

namespace sf::stream
{
	constexpr double kCellSize = 4096.0;  // game units

	inline int CellIndex(double a_coord) { return static_cast<int>(std::floor(a_coord / kCellSize)); }

	// Where to carry the player: as close to a_target as possible without leaving loaded cells, searching
	// back towards where the player already is. Moving inside the loaded area needs no loading screen.
	// If not even that is loaded any more, along to a_target: that's where the game is loading now, and
	// what's left behind it throws away.
	template <class Ready>
	Vec3 Anchor(const Vec3& a_player, const Vec3& a_target, Ready&& a_ready)
	{
		const Vec3 back{ a_player.x - a_target.x, a_player.y - a_target.y, 0 };
		const int steps = std::clamp(static_cast<int>(back.Length() / 256.0) + 1, 1, 256);
		for (int i = 0; i <= steps; ++i) {
			const Vec3 p = a_target + back * (static_cast<double>(i) / steps);
			if (a_ready(p))
				return p;
		}
		return a_target;
	}
}
