#include "Blaster.h"

#include "Config.h"
#include "CrashTrail.h"
#include "World.h"

#include <SKSE/SKSE.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace sf::blaster
{
	namespace
	{
		using SoundID = RE::MagicSystem::SoundID;

		std::vector<RE::SpellItem*> g_ownSpells;
		RE::SpellItem* g_fallback{ nullptr };

		struct State
		{
			RE::SpellItem* spell{ nullptr };
			RE::BGSProjectile* projectile{ nullptr };
			bool streams{ false };  // a flame or beam: one projectile that follows the drone while held
			double wait{ 0 };       // seconds until the next shot
			RE::ProjectileHandle stream{};
			RE::BSSoundHandle loop{};
			bool looping{ false };
		} g;

		RE::BGSProjectile* ProjectileOf(const RE::SpellItem* a_spell)
		{
			for (auto effect : a_spell->effects)
				if (auto base = effect ? effect->baseEffect : nullptr; base && base->data.projectileBase)
					return base->data.projectileBase;
			return nullptr;
		}

		// Can this spell be shot from a drone? It has to be aimed and launch something. That rules out self
		// spells, bound weapons, summons, wards, cloaks and runes.
		bool WorksInFlight(const RE::SpellItem* a_spell)
		{
			using Archetype = RE::EffectSetting::Archetype;
			using Casting = RE::MagicSystem::CastingType;
			if (!a_spell || a_spell->GetDelivery() != RE::MagicSystem::Delivery::kAimed)
				return false;
			if (a_spell->GetCastingType() != Casting::kFireAndForget && a_spell->GetCastingType() != Casting::kConcentration)
				return false;
			for (auto effect : a_spell->effects) {
				if (!effect || !effect->baseEffect)
					continue;
				switch (effect->baseEffect->GetArchetype()) {
				case Archetype::kBoundWeapon:
				case Archetype::kSummonCreature:
				case Archetype::kTelekinesis:
				case Archetype::kGrabActor:
					return false;
				default:
					break;
				}
			}
			return ProjectileOf(a_spell) != nullptr;
		}

		// Flames and beams have no caster keeping them alive or ending them, so the mod does both.
		void EndStream()
		{
			if (auto projectile = g.stream.get())
				projectile->Kill();
			g.stream = {};
		}

		void EndSound()
		{
			if (std::exchange(g.looping, false))
				g.loop.FadeOutAndRelease(150);
		}

		void CeaseFire()
		{
			EndStream();
			EndSound();
		}

		// One of the spell's own sounds, at the drone. The caster is far overhead: theirs wouldn't be heard.
		bool Play(SoundID a_id, const RE::NiPoint3& a_at, RE::BSSoundHandle& a_handle)
		{
			auto audio = RE::BSAudioManager::GetSingleton();
			if (!audio)
				return false;
			for (auto effect : g.spell->effects) {
				if (!effect || !effect->baseEffect)
					continue;
				for (const auto& sound : effect->baseEffect->effectSounds) {
					if (sound.id != a_id || !sound.sound)
						continue;
					if (!audio->GetSoundHandle(a_handle, sound.sound) || !a_handle.IsValid())
						return false;
					a_handle.SetPosition(a_at);
					return a_handle.Play();
				}
			}
			return false;
		}

		// Launched with its own start and angles. (Casting from a marker always fired the way the marker faced
		// when it was made: the caster's heading, not the drone's.)
		void Fire(const RE::NiPoint3& a_from, const RE::NiPoint3& a_direction)
		{
			const crash::Doing doing("firing a spell");
			const RE::Projectile::ProjectileRot angles{ std::asin(std::clamp(-a_direction.z, -1.0f, 1.0f)), std::atan2(a_direction.x, a_direction.y) };
			RE::Projectile::LaunchData launch(g.projectile, RE::PlayerCharacter::GetSingleton(), a_from, angles);
			const auto strongest = g.spell->GetCostliestEffectItem();
			launch.spell = g.spell;
			launch.area = strongest ? strongest->GetArea() : 0;
			launch.castingSource = RE::MagicSystem::CastingSource::kInstant;
			launch.useOrigin = true;
			launch.autoAim = false;
			if (auto cell = world::CellAt(a_from))
				launch.parentCell = cell;  // where the drone is, not the player
			if (g.streams)
				EndStream();
			RE::ProjectileHandle fired{};
			RE::Projectile::Launch(&fired, launch);
			if (!g.streams) {
				RE::BSSoundHandle once;
				Play(SoundID::kRelease, a_from, once);
				return;
			}
			g.stream = fired;
			if (g.looping)
				g.loop.SetPosition(a_from);
			else
				g.looping = Play(SoundID::kCastLoop, a_from, g.loop);
		}
	}

	void SetOwnSpells(std::vector<RE::SpellItem*> a_spells) { g_ownSpells = std::move(a_spells); }
	void SetFallback(RE::SpellItem* a_spell) { g_fallback = a_spell; }

	void Load()
	{
		g = {};
		auto player = RE::PlayerCharacter::GetSingleton();
		const auto isOwn = [](const RE::TESForm* a_form) { return a_form && std::ranges::find(g_ownSpells, a_form) != g_ownSpells.end(); };
		auto left = player->GetEquippedObject(true);
		auto right = player->GetEquippedObject(false);
		auto other = isOwn(right) ? left : right;
		auto spell = other && !isOwn(other) ? other->As<RE::SpellItem>() : nullptr;
		const bool usable = WorksInFlight(spell);
		g.spell = usable ? spell : g_fallback;
		SKSE::log::info("Blaster: other hand '{}' -> {}", other ? other->GetName() : "empty", usable ? "used" : g.spell ? g.spell->GetName() : "nothing");
		if (!g.spell)
			return;
		g.projectile = ProjectileOf(g.spell);
		g.streams = g.spell->GetCastingType() == RE::MagicSystem::CastingType::kConcentration;
	}

	void Unload()
	{
		CeaseFire();
		g = {};
	}

	void Forget()
	{
		EndSound();
		g = {};
	}

	const char* SpellName() { return g.spell ? g.spell->GetName() : ""; }

	void Update(bool a_trigger, const RE::NiPoint3& a_muzzle, const RE::NiPoint3& a_direction, double a_dt)
	{
		constexpr double kStreamRefresh = 0.1;  // re-aimed this often, so a stream follows the view
		g.wait = std::max(0.0, g.wait - a_dt);
		if (!a_trigger || !g.projectile || !world::Ready(a_muzzle)) {
			CeaseFire();
			return;
		}
		if (g.wait > 0.0)
			return;
		g.wait = g.streams ? kStreamRefresh : 1.0 / GetConfig().blasterFireRate;
		Fire(a_muzzle, a_direction);
	}
}
