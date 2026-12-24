#include "Caster.h"

#include "CrashTrail.h"
#include "World.h"

#include <SKSE/SKSE.h>

#include <atomic>
#include <cmath>
#include <utility>

namespace sf::caster
{
	namespace
	{
		// Far above the drone: effects on the player (cloaks, armour smoke) stay out of view, and dragons and
		// triggers out of reach.
		constexpr float kCarryHeight = 8000.0f;

		struct State
		{
			bool away{ false };              // between Begin() and End()
			RE::NiPoint3 home{};
			RE::NiPoint3 put{};              // where we last put them
			float health{ 0 };
			RE::TESObjectCELL* cell{ nullptr };     // the one they were in; only valid until it unloads
			bool cellUnloaded{ false };
			bool triedList{ false };         // to take them off its list
			bool offList{ false };           // ...and it worked
			RE::TESObjectCELL* interior{ nullptr };
			RE::TESWorldSpace* world{ nullptr };
			bool savingBlocked{ false };
		} g;

		// They've been carried out of the cell they were in, without telling that cell.
		std::atomic<bool> g_onOldList{ false };
		std::atomic<bool> g_away{ false };

		// A save made mid-flight holds a player who is hidden, in the air and in the drone camera, and loads
		// broken. This is the game's own switch for "you cannot save now", used during the opening.
		void BlockSaving(RE::PlayerCharacter* a_player, bool a_block)
		{
			using Flag = RE::PlayerCharacter::ByCharGenFlag;
			auto& stats = a_player->GetGameStatsData();
			if (stats.difficulty < 0 || stats.difficulty > 5) {
				SKSE::log::warn("Saving can't be blocked: unexpected player data (difficulty {})", stats.difficulty);
				return;
			}
			if (a_block) {
				g.savingBlocked = !stats.byCharGenFlag.any(Flag::kDisableSaving);  // leave it alone if the game did it
				stats.byCharGenFlag.set(Flag::kDisableSaving);
			} else if (std::exchange(g.savingBlocked, false)) {
				stats.byCharGenFlag.reset(Flag::kDisableSaving);
			}
		}

		// Effects attached to the player are separate objects: hiding the body leaves them trailing smoke.
		void HideEffects(RE::PlayerCharacter* a_player, bool a_hidden)
		{
			auto lists = RE::ProcessLists::GetSingleton();
			if (!lists)
				return;
			const auto handle = a_player->CreateRefHandle();
			lists->ForEachMagicTempEffect([&](RE::BSTempEffect* a_effect) {
				auto effect = a_effect->As<RE::ReferenceEffect>();
				if (auto node = effect && effect->target == handle ? effect->Get3D() : nullptr) {
					if (a_hidden)
						node->GetFlags().set(RE::NiAVObject::Flag::kHidden);
					else
						node->GetFlags().reset(RE::NiAVObject::Flag::kHidden);
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
		}

		// The game moves the player without moving them to another cell, and draws the distant land for the
		// cell it thinks they're in. Keep that the one they're over.
		void Register(RE::PlayerCharacter* a_player, RE::TESObjectCELL* a_cell)
		{
			if (!a_cell || a_cell == a_player->GetParentCell())
				return;
			const crash::Doing doing("changing the player's cell");
			a_player->SetParentCell(a_cell);
			g_onOldList = true;
		}

		// Every cell has a list of who is in it. When it unloads, the game takes the cell away from everyone on
		// the list, even from a player who left long ago, and their body goes with it. So they come off the list
		// while the cell is still there. In the air they're on nobody's; the landing puts them on the right one.
		void TakeOffList(RE::PlayerCharacter* a_player)
		{
			const crash::Doing doing("taking the player off a cell's list");
			auto& data = g.cell->GetRuntimeData();
			const RE::BSSpinLockGuard lock(data.spinLock);
			g.offList = data.references.erase(RE::NiPointer<RE::TESObjectREFR>(a_player)) > 0;
			if (g.offList)
				g_onOldList = false;
			else
				SKSE::log::warn("The player wasn't on the list of the cell they stood in");
		}

		void Put(RE::PlayerCharacter* a_player, const RE::NiPoint3& a_at)
		{
			constexpr int kStillLoaded = 2;  // cells away, with 5x5 of them loaded
			const crash::Doing doing("carrying the player");
			a_player->SetPosition(a_at, true);
			g.put = a_at;
			// Better a cell that's still loading than one the game has dropped.
			if (auto cell = world::CellAt(a_at); world::Loaded(cell) || !world::Loaded(a_player->GetParentCell()))
				Register(a_player, cell);
			if (auto space = a_player->GetWorldspace())
				g.world = space;
			if (!g.cellUnloaded && !g.interior) {
				auto home = world::CellAt(g.home);
				g.cellUnloaded = home != g.cell || !world::Loaded(home);
				if (!g.cellUnloaded && !g.triedList && world::CellsApart(a_at, g.home) >= kStillLoaded) {
					g.triedList = true;
					TakeOffList(a_player);
				}
			}
		}
	}

	const RE::NiPoint3& Home() { return g.home; }

	void Begin()
	{
		auto player = RE::PlayerCharacter::GetSingleton();
		auto tes = RE::TES::GetSingleton();
		g = {};
		g.away = true;
		g.home = g.put = player->GetPosition();
		g.health = player->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth);
		g.cell = world::CellAt(g.home);
		g.interior = tes ? tes->interiorCell : nullptr;
		g.world = player->GetWorldspace();
		g_away = true;
		BlockSaving(player, true);
	}

	void End()
	{
		if (!std::exchange(g.away, false))
			return;
		g_away = false;
		if (auto player = RE::PlayerCharacter::GetSingleton()) {
			HideEffects(player, false);
			BlockSaving(player, false);
		}
	}

	void Forget() { g_onOldList = false; }

	RE::NiPoint3 At() { return RE::PlayerCharacter::GetSingleton()->GetPosition(); }

	void Carry(const RE::NiPoint3& a_drone)
	{
		auto player = RE::PlayerCharacter::GetSingleton();
		if (g.interior)
			Put(player, g.home);  // everything is loaded in here already: they can stay
		else
			Put(player, world::LoadedPointTowards(player->GetPosition(), a_drone + RE::NiPoint3{ 0.0f, 0.0f, kCarryHeight }));
	}

	void NoFall()
	{
		auto player = RE::PlayerCharacter::GetSingleton();
		if (auto controller = player->GetCharController()) {
			// Being carried through the air must never count as a fall: it starts far below, just now.
			controller->fallStartHeight = -100000.0f;
			controller->fallTime = 0.0f;
		}
		// The game sets this when it thinks the player has fallen out of the world, and puts them back where
		// they last stood.
		if (auto& flags = player->GetPlayerFlags(); flags.returnToLastKnownGoodPosition) {
			flags.returnToLastKnownGoodPosition = false;
			SKSE::log::info("The game wanted to put the player back where they last stood; stopped it");
		}
	}

	void KeepSafe(bool a_showEffects)
	{
		auto player = RE::PlayerCharacter::GetSingleton();
		NoFall();
		HideEffects(player, !a_showEffects);
		auto values = player->AsActorValueOwner();
		if (const float lost = g.health - values->GetActorValue(RE::ActorValue::kHealth); lost > 0.0f)
			values->RestoreActorValue(RE::ActorValue::kHealth, lost);
	}

	bool MovedByGame()
	{
		constexpr float kFar = 6000.0f;  // they fall a little between frames, but not that far
		auto player = RE::PlayerCharacter::GetSingleton();
		auto tes = RE::TES::GetSingleton();
		const auto at = player->GetPosition();
		const auto space = player->GetWorldspace();
		return std::hypot(at.x - g.put.x, at.y - g.put.y) > kFar || (tes && tes->interiorCell != g.interior) ||
		       (space && g.world && space != g.world);
	}

	bool GoTo(const RE::NiPoint3& a_spot)
	{
		auto player = RE::PlayerCharacter::GetSingleton();
		auto step = world::LoadedPointTowards(player->GetPosition(), a_spot);
		const bool there = (step - a_spot).Length() < 1.0f && world::Ready(a_spot);
		if (!there)
			step.z = a_spot.z + kCarryHeight;  // not through the hills in between
		Put(player, step);
		return there;
	}

	// TESObjectREFR::MoveTo_Impl, what the console's moveto uses. With a worldspace and no cell the engine
	// finds and loads the cell itself. Never pass the player's old cell with a position outside it: the
	// world then stays loaded around the old cell. It hitches visibly, so never during a flight.
	void MoveTo(const RE::NiPoint3& a_spot)
	{
		using func_t = void (*)(RE::TESObjectREFR*, const RE::ObjectRefHandle&, RE::TESObjectCELL*, RE::TESWorldSpace*, const RE::NiPoint3&,
			const RE::NiPoint3&);
		static REL::Relocation<func_t> func{ RELOCATION_ID(56227, 56626) };
		auto player = RE::PlayerCharacter::GetSingleton();
		auto cell = world::CellAt(a_spot);
		if (!world::Loaded(cell))
			cell = nullptr;
		auto space = cell && cell->IsInteriorCell() ? nullptr : g.world;
		if (!cell && !space) {
			SKSE::log::warn("Move skipped: no cell or worldspace for ({:.0f}, {:.0f})", a_spot.x, a_spot.y);
			return;
		}
		SKSE::log::info("Moving the player to ({:.0f}, {:.0f}, {:.0f}), cell {}", a_spot.x, a_spot.y, a_spot.z, cell ? "loaded" : "not loaded yet");
		const crash::Doing doing("moving the player to a new cell");
		func(player, RE::ObjectRefHandle(), cell, space, a_spot, player->data.angle);
		g.put = a_spot;
	}

	// Carrying them only changes which cell they point to, not whose list they're on. One real "move to"
	// puts that right. It starts from the cell whose list they are still on, or any other one: moving within a
	// cell changes no lists.
	void HandOver(const RE::NiPoint3& a_spot)
	{
		auto player = RE::PlayerCharacter::GetSingleton();
		auto cell = world::CellAt(a_spot);
		if (!cell || cell->IsInteriorCell())
			return;
		const bool clean = !g.cellUnloaded && !g.offList;
		if (clean && cell == g.cell) {  // back where they started, and never off its list
			Register(player, cell);
			g_onOldList = false;
			return;
		}
		if (auto from = clean ? g.cell : world::LoadedCellBeside(cell))
			Register(player, from);
		MoveTo(a_spot);
		if (clean)
			g_onOldList = false;
	}

	bool InPlace(const RE::NiPoint3& a_spot)
	{
		auto player = RE::PlayerCharacter::GetSingleton();
		auto cell = world::CellAt(a_spot);
		return cell && cell == player->GetParentCell() && world::Loaded(cell) && player->Get3D(false) && player->GetCharController();
	}

	bool CastHere(RE::SpellItem* a_spell)
	{
		auto player = RE::PlayerCharacter::GetSingleton();
		auto caster = a_spell ? player->GetMagicCaster(RE::MagicSystem::CastingSource::kInstant) : nullptr;
		if (!caster)
			return false;
		caster->CastSpellImmediate(a_spell, false, player, 1.0f, false, 0.0f, player);
		return true;
	}

	void Dispel(RE::SpellItem* a_spell)
	{
		auto player = RE::PlayerCharacter::GetSingleton();
		auto handle = player->GetHandle();
		if (a_spell)
			player->AsMagicTarget()->DispelEffect(a_spell, handle);
	}

	// When a cell unloads, the game clears the cell of everyone on its list, even of a player who has long
	// moved on. The next player update then crashes (1.7.104, PlayerCharacter::UpdateDynamicDOF). It can
	// happen minutes after a flight, so this keeps watching.
	void KeepInACell(RE::PlayerCharacter* a_player)
	{
		const bool away = g_away;
		if (!a_player || (!away && !g_onOldList))
			return;
		auto cell = a_player->GetParentCell();
		if (cell && (!away || world::Loaded(cell)))
			return;
		auto ui = RE::UI::GetSingleton();
		if (!ui || ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME))
			return;  // between two places: the game is still sorting out where they'll be
		auto here = world::CellAt(a_player->GetPosition());
		if (!here || here == cell)
			return;
		SKSE::log::info("The player's cell {}; registered them where they are", cell ? "unloaded" : "was cleared");
		a_player->SetParentCell(here);
	}
}
