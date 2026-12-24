#include "World.h"

#include "CrashTrail.h"
#include "WorldStream.h"

#include <SKSE/SKSE.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

namespace sf::world
{
	namespace
	{
		using clock = std::chrono::steady_clock;

		bool g_statesMakeSense{ true };
		int g_skipped{ 0 };

		// Prefer the cell we're casting in: the player's own can lag behind and be unloaded, and an
		// unloaded cell may have no physics world to give us.
		RE::bhkWorld* PhysicsAt(const RE::NiPoint3& a_pos)
		{
			if (auto cell = CellAt(a_pos); Loaded(cell))
				if (auto world = cell->GetbhkWorld())
					return world;
			auto player = RE::PlayerCharacter::GetSingleton();
			auto cell = player ? player->GetParentCell() : nullptr;
			return cell ? cell->GetbhkWorld() : nullptr;
		}

		// Things the drone can actually crash into: solid, visible world geometry and bodies.
		// Trigger zones, invisible walls, critter/effect volumes and helper boxes are flown through.
		bool IsSolid(RE::COL_LAYER a_layer)
		{
			using L = RE::COL_LAYER;
			switch (a_layer) {
			case L::kStatic:
			case L::kAnimStatic:
			case L::kTransparent:
			case L::kClutter:
			case L::kTrees:
			case L::kProps:
			case L::kWater:
			case L::kTerrain:
			case L::kGround:
			case L::kDebrisLarge:
			case L::kBiped:
			case L::kBipedNoCC:
			case L::kCharController:
			case L::kDeadBip:
				return true;
			default:
				return false;
			}
		}

		// Invisible blockers placed on ordinary solid layers: collision primitives (boxes/planes that
		// level designers put in gaps and at area edges) and objects with no visible mesh.
		bool IsInvisibleBlocker(const RE::TESObjectREFR* a_ref)
		{
			if (!a_ref)
				return false;  // landscape has no reference: always real
			if (a_ref->extraList.HasType(RE::ExtraDataType::kPrimitive))
				return true;
			if (a_ref->Is(RE::FormType::ActorCharacter))
				return false;
			auto node = a_ref->Get3D();
			return !node || node->GetFlags().any(RE::NiAVObject::Flag::kHidden);
		}

		// Holds the physics world still for a ray cast. Never waits long: if the physics step has the
		// world, the caller skips this frame and sweeps the whole stretch on the next one.
		class WorldReadLock
		{
		public:
			explicit WorldReadLock(RE::bhkWorld* a_world) :
				_world(a_world)
			{
				constexpr std::uint32_t kWriting = RE::BSReadWriteLock::kLockWrite;
				const auto* words = reinterpret_cast<const volatile std::uint32_t*>(&_world->worldLock);  // writer thread, state
				const auto deadline = clock::now() + std::chrono::milliseconds(2);
				while (words[1] & kWriting) {
					if (words[0] == REX::W32::GetCurrentThreadId()) {
						ok = true;  // ours already
						return;
					}
					if (clock::now() > deadline)
						return;
					std::this_thread::yield();
				}
				_world->worldLock.LockForRead();
				_held = ok = true;
			}
			~WorldReadLock()
			{
				if (_held)
					_world->worldLock.UnlockForRead();
			}
			WorldReadLock(const WorldReadLock&) = delete;
			WorldReadLock& operator=(const WorldReadLock&) = delete;

			bool ok{ false };

		private:
			RE::bhkWorld* _world;
			bool _held{ false };
		};

		struct Contact
		{
			RE::NiPoint3 at{};
			RE::TESObjectREFR* ref{ nullptr };
			RE::COL_LAYER layer{ RE::COL_LAYER::kUnidentified };
		};

		// One Havok ray between two points in game units.
		bool CastOnce(RE::bhkWorld* a_world, const RE::NiPoint3& a_from, const RE::NiPoint3& a_to, Contact& a_contact)
		{
			const float s = RE::bhkWorld::GetWorldScale();
			RE::bhkPickData pick{};
			pick.rayInput.from = RE::hkVector4(a_from.x * s, a_from.y * s, a_from.z * s, 0.0f);
			pick.rayInput.to = RE::hkVector4(a_to.x * s, a_to.y * s, a_to.z * s, 0.0f);
			pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kProjectile);  // hits bodies, like an arrow
			a_world->PickObject(pick);
			if (!pick.rayOutput.HasHit())
				return false;
			a_contact = {};
			a_contact.at = a_from + (a_to - a_from) * std::clamp(pick.rayOutput.hitFraction, 0.0f, 1.0f);
			if (const auto* body = pick.rayOutput.rootCollidable) {
				a_contact.ref = RE::TESHavokUtilities::FindCollidableRef(*body);
				a_contact.layer = body->GetCollisionLayer();
			}
			return true;
		}
	}

	RE::NiPoint3 ToGame(const Vec3& m)
	{
		return { static_cast<float>(m.x * kUnitsPerMeter), static_cast<float>(m.y * kUnitsPerMeter),
			static_cast<float>(m.z * kUnitsPerMeter) };
	}

	Vec3 ToMeters(const RE::NiPoint3& p)
	{
		return { p.x / kUnitsPerMeter, p.y / kUnitsPerMeter, p.z / kUnitsPerMeter };
	}

	bool Outdoors()
	{
		auto tes = RE::TES::GetSingleton();
		return tes && !tes->interiorCell;
	}

	RE::TESObjectCELL* CellAt(const RE::NiPoint3& a_pos)
	{
		auto tes = RE::TES::GetSingleton();
		if (!tes)
			return nullptr;
		if (tes->interiorCell)
			return tes->interiorCell;
		auto grid = tes->gridCells;
		if (!grid)
			return nullptr;
		const int cx = stream::CellIndex(a_pos.x), cy = stream::CellIndex(a_pos.y);
		for (std::uint32_t x = 0; x < grid->length; ++x) {
			for (std::uint32_t y = 0; y < grid->length; ++y) {
				auto cell = grid->GetCell(x, y);
				auto c = cell ? cell->GetCoordinates() : nullptr;
				if (c && c->cellX == cx && c->cellY == cy)
					return cell;
			}
		}
		return nullptr;
	}

	bool Loaded(const RE::TESObjectCELL* a_cell)
	{
		return a_cell && (!g_statesMakeSense || a_cell->IsInteriorCell() || a_cell->IsAttached());
	}

	int CellsApart(const RE::NiPoint3& a_one, const RE::NiPoint3& a_other)
	{
		return std::max(std::abs(stream::CellIndex(a_one.x) - stream::CellIndex(a_other.x)), std::abs(stream::CellIndex(a_one.y) - stream::CellIndex(a_other.y)));
	}

	RE::TESObjectCELL* LoadedCellBeside(const RE::TESObjectCELL* a_cell)
	{
		auto tes = RE::TES::GetSingleton();
		auto grid = tes && !tes->interiorCell ? tes->gridCells : nullptr;
		for (std::uint32_t x = 0; grid && x < grid->length; ++x)
			for (std::uint32_t y = 0; y < grid->length; ++y)
				if (auto cell = grid->GetCell(x, y); cell != a_cell && Loaded(cell))
					return cell;
		return nullptr;
	}

	bool CheckCellStates(const RE::NiPoint3& a_standing)
	{
		g_statesMakeSense = true;
		g_statesMakeSense = Loaded(CellAt(a_standing));
		return g_statesMakeSense;
	}

	bool Ready(const RE::NiPoint3& a_pos) { return !g_statesMakeSense || Loaded(CellAt(a_pos)); }

	RE::NiPoint3 LoadedPointTowards(const RE::NiPoint3& a_from, const RE::NiPoint3& a_target)
	{
		const auto toVec = [](const RE::NiPoint3& p) { return Vec3{ p.x, p.y, p.z }; };
		const auto toPoint = [](const Vec3& v) {
			return RE::NiPoint3{ static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z) };
		};
		return toPoint(stream::Anchor(toVec(a_from), toVec(a_target), [&](const Vec3& p) { return Ready(toPoint(p)); }));
	}

	Ray Cast(const RE::NiPoint3& a_from, const RE::NiPoint3& a_to, RE::NiPoint3& a_hit, bool a_creatures, bool a_log)
	{
		const crash::Doing doing("casting a ray");
		auto world = PhysicsAt(a_from);
		if (!world)
			return Ray::kClear;
		const WorldReadLock lock(world);
		if (!lock.ok) {
			++g_skipped;
			return Ray::kBusy;
		}
		const auto player = RE::PlayerCharacter::GetSingleton();
		RE::NiPoint3 from = a_from;
		for (int i = 0; i < 12; ++i) {
			Contact c;
			if (!CastOnce(world, from, a_to, c))
				return Ray::kClear;
			const bool ownBody = c.ref && c.ref == player;
			const bool ignored = ownBody || (!a_creatures && c.ref && c.ref->Is(RE::FormType::ActorCharacter));
			if (!ignored && IsSolid(c.layer) && !IsInvisibleBlocker(c.ref)) {
				if (a_log)
					SKSE::log::info("Impact: layer {} ref {:08X} '{}'", static_cast<int>(c.layer), c.ref ? c.ref->GetFormID() : 0u,
						c.ref && c.ref->GetBaseObject() ? c.ref->GetBaseObject()->GetName() : "");
				a_hit = c.at;
				return Ray::kHit;
			}
			// Step past it and look again.
			RE::NiPoint3 dir = a_to - from;
			dir.Unitize();
			const float step = ignored ? 25.0f : 5.0f;
			if ((a_to - c.at).Length() <= step)
				return Ray::kClear;  // stepping on would pass the end and cast backwards
			from = c.at + dir * step;
		}
		return Ray::kClear;
	}

	Ray FindGround(const RE::NiPoint3& a_from, RE::NiPoint3& a_ground)
	{
		constexpr float kProbeDepth = 60000.0f;
		return Cast(a_from, a_from - RE::NiPoint3{ 0.0f, 0.0f, kProbeDepth }, a_ground, false, false);
	}

	int RaysSkipped() { return g_skipped; }

	bool TouchingCreature(const RE::NiPoint3& a_point)
	{
		const crash::Doing doing("looking for creatures");
		auto lists = RE::ProcessLists::GetSingleton();
		auto player = RE::PlayerCharacter::GetSingleton();
		if (!lists || !player)
			return false;
		constexpr float kDroneRadius = 6.0f;  // ~9 cm
		constexpr float kNear = 3000.0f;      // bigger than a dragon
		for (auto& handle : lists->highActorHandles) {
			auto actor = handle.get();
			if (!actor || actor.get() == player)
				continue;
			// Far away first: their size is read from their body, which may be loading or unloading right now.
			const auto pos = actor->GetPosition();
			if ((pos - a_point).Length() > kNear || !actor->Is3DLoaded() || actor->IsDead())
				continue;
			const float scale = actor->GetScale();
			const auto bmax = actor->GetBoundMax();
			const auto bmin = actor->GetBoundMin();
			const float halfWidth = 0.5f * std::max(bmax.x - bmin.x, bmax.y - bmin.y) * scale * 0.7f;  // trim the box to the body
			const float height = (bmax.z - bmin.z) * scale;
			const float dx = a_point.x - pos.x, dy = a_point.y - pos.y, dz = a_point.z - pos.z;
			if (dz >= -kDroneRadius && dz <= height + kDroneRadius && std::sqrt(dx * dx + dy * dy) <= halfWidth + kDroneRadius) {
				SKSE::log::info("Impact: touched {:08X} '{}'", actor->GetFormID(), actor->GetName());
				return true;
			}
		}
		return false;
	}
}
