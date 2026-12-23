#pragma once
// Decides where to carry the hidden player so the world loads ahead of the drone.
// Pure C++ with no game dependencies so it can be unit-tested on any platform.
//
// Skyrim only has collision in the cells around the player (5x5 by default). The player is carried
// ahead of the drone, in the direction it's flying, so new cells start loading earlier.
// Nothing in here may ever change the drone's own motion: flight is never slowed, held or nudged.

#include "FlightModel.h"

#include <algorithm>
#include <cmath>

namespace sf::stream
{
	constexpr double kCellSize = 4096.0;         // game units
	constexpr double kRecenterOvershoot = 1024;  // units past the centre cell before we recentre
	constexpr double kLeadSeconds = 2.0;
	constexpr double kMaxLead = kCellSize;       // further ahead would unload the cells around the drone
	constexpr double kLeadSmoothing = 0.6;       // s; flips and rolls must not swing the loaded area about

	inline int CellIndex(double a_coord) { return static_cast<int>(std::floor(a_coord / kCellSize)); }

	// How far (game units) a point lies outside a cell; 0 when inside it.
	inline double Overshoot(double a_x, double a_y, int a_cellX, int a_cellY)
	{
		const auto axis = [](double p, int c) {
			const double lo = c * kCellSize;
			return std::max({ lo - p, p - (lo + kCellSize), 0.0 });
		};
		return std::max(axis(a_x, a_cellX), axis(a_y, a_cellY));
	}

	// Horizontal lead, smoothed. All in game units.
	inline Vec3 UpdateLead(const Vec3& a_lead, const Vec3& a_velocity, double a_dt)
	{
		Vec3 want{ a_velocity.x * kLeadSeconds, a_velocity.y * kLeadSeconds, 0 };
		if (const double len = want.Length(); len > kMaxLead)
			want = want * (kMaxLead / len);
		return a_lead + (want - a_lead) * (1.0 - std::exp(-a_dt / kLeadSmoothing));
	}

	// Where to carry the player: as close to a_target as possible without leaving loaded cells,
	// searching back towards where the player already is. Moving inside the loaded area needs no
	// loading screen, and each move shifts that area towards the drone.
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
		return { a_player.x, a_player.y, a_target.z };
	}
}
