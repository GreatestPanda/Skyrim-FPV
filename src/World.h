#pragma once
// The loaded world around the drone: cells, collision rays, the ground and creatures.
// Everything here belongs on the game's own thread.

#include "FlightModel.h"

#include <RE/Skyrim.h>

namespace sf::world
{
	constexpr double kUnitsPerMeter = 70.0;  // 1 game unit ~= 1.43 cm

	RE::NiPoint3 ToGame(const Vec3& a_meters);
	Vec3 ToMeters(const RE::NiPoint3& a_point);

	bool Outdoors();
	// The cell at a position, if it's in the loaded area, or on its way in (indoors: the cell you're in).
	RE::TESObjectCELL* CellAt(const RE::NiPoint3& a_pos);
	// Completely loaded, with its collision.
	bool Loaded(const RE::TESObjectCELL* a_cell);
	// How many cells lie between two places outdoors, the longer way round. 0: the same cell.
	int CellsApart(const RE::NiPoint3& a_one, const RE::NiPoint3& a_other);
	// Any other completely loaded cell outdoors.
	RE::TESObjectCELL* LoadedCellBeside(const RE::TESObjectCELL* a_cell);

	// Call where the player stands before a flight. That cell is certainly loaded, so if its state doesn't
	// say so, we're reading the state wrong for this version of the game and mustn't go by it.
	bool CheckCellStates(const RE::NiPoint3& a_standing);
	// Is there a loaded world, with collision, at this position?
	bool Ready(const RE::NiPoint3& a_pos);

	// The nearest point to a_target the player can be moved to without leaving loaded cells.
	RE::NiPoint3 LoadedPointTowards(const RE::NiPoint3& a_from, const RE::NiPoint3& a_target);

	enum class Ray
	{
		kClear,
		kHit,
		kBusy  // physics has the world right now: ask again next frame
	};
	// First solid thing between two points. Passes through the player, invisible walls and trigger zones,
	// and creatures too if asked.
	Ray Cast(const RE::NiPoint3& a_from, const RE::NiPoint3& a_to, RE::NiPoint3& a_hit, bool a_creatures = true, bool a_log = true);
	// Solid ground, a roof or water straight below a point.
	Ray FindGround(const RE::NiPoint3& a_from, RE::NiPoint3& a_ground);
	// Rays answered kBusy so far.
	int RaysSkipped();

	// Is this point inside a living creature's body?
	bool TouchingCreature(const RE::NiPoint3& a_point);
}
