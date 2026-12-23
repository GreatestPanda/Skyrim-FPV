// Skyrim FPV - SKSE plugin entry point.
#include "Config.h"
#include "CrashTrail.h"
#include "Drone.h"
#include "Input.h"

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <spdlog/sinks/basic_file_sink.h>

#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

using namespace std::literals;

namespace
{
	constexpr auto kPluginFile = "SkyrimFPV.esp"sv;
	// SPEL records from tools/make_esp.py
	struct FpvSpell
	{
		RE::FormID localID;
		sf::drone::Kind kind;
		RE::SpellItem* spell{ nullptr };
	};
	FpvSpell g_spells[] = {
		{ 0x801, sf::drone::Kind::kTeleport },  // FPV Teleport
		{ 0x805, sf::drone::Kind::kKamikaze },  // FPV Kamikaze
		{ 0x807, sf::drone::Kind::kBlaster },   // FPV Blaster
	};
	RE::SpellItem* g_spell{ nullptr };

	void SetupLog()
	{
		auto dir = SKSE::log::log_directory();
		if (!dir)
			return;
		auto path = *dir / "SkyrimFPV.log";
		// Keep the last session's log: after a crash or freeze, that's the one that matters.
		std::error_code ec;
		std::filesystem::rename(path, *dir / "SkyrimFPV.previous.log", ec);
		sf::crash::Install((*dir / "SkyrimFPV.crash.log").string());
		auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(path.string(), true);
		auto log = std::make_shared<spdlog::logger>("global", std::move(sink));
		log->set_level(spdlog::level::info);
		log->flush_on(spdlog::level::info);
		spdlog::set_default_logger(std::move(log));
		spdlog::set_pattern("[%H:%M:%S.%e] [%l] %v");
	}

	// "Skyrim.esm|0x01C789" -> SpellItem*
	RE::SpellItem* ParseSpell(const std::string& a_spec)
	{
		const auto bar = a_spec.find('|');
		if (bar == std::string::npos)
			return nullptr;
		const auto mod = a_spec.substr(0, bar);
		const auto id = static_cast<RE::FormID>(std::stoul(a_spec.substr(bar + 1), nullptr, 16)) & 0x00FFFFFF;
		auto dh = RE::TESDataHandler::GetSingleton();
		return dh ? dh->LookupForm<RE::SpellItem>(id, mod) : nullptr;
	}

	class SpellCastSink : public RE::BSTEventSink<RE::TESSpellCastEvent>
	{
	public:
		static SpellCastSink* Get()
		{
			static SpellCastSink sink;
			return &sink;
		}

		RE::BSEventNotifyControl ProcessEvent(const RE::TESSpellCastEvent* a_event,
			RE::BSTEventSource<RE::TESSpellCastEvent>*) override
		{
			if (!a_event || !a_event->object || a_event->object.get() != RE::PlayerCharacter::GetSingleton())
				return RE::BSEventNotifyControl::kContinue;
			for (const auto& f : g_spells) {
				if (f.spell && a_event->spell == f.spell->GetFormID()) {
					SKSE::log::info("{} cast by player", f.spell->GetName());
					sf::drone::RequestLaunch(f.kind);
					break;
				}
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	void GiveSpell()
	{
		if (!sf::GetConfig().giveSpellOnLoad)
			return;
		auto player = RE::PlayerCharacter::GetSingleton();
		if (!player)
			return;
		for (const auto& f : g_spells) {
			if (f.spell && !player->HasSpell(f.spell)) {
				player->AddSpell(f.spell);
				SKSE::log::info("Added {} to player", f.spell->GetName());
			}
		}
	}

	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		switch (a_msg->type) {
		case SKSE::MessagingInterface::kDataLoaded:
			{
				auto dh = RE::TESDataHandler::GetSingleton();
				for (auto& f : g_spells)
					f.spell = dh ? dh->LookupForm<RE::SpellItem>(f.localID, kPluginFile) : nullptr;
				g_spell = g_spells[0].spell;
				if (!g_spell) {
					SKSE::log::error("{} not loaded or spell missing - is the plugin enabled?", kPluginFile);
					return;
				}

				const auto& payload = sf::GetConfig().payloadSpell;
				auto payloadSpell = ParseSpell(payload);
				if (!payloadSpell)
					SKSE::log::error("KamikazeSpell '{}' not found - the Kamikaze will not explode", payload);
				sf::drone::SetPayload(payloadSpell);
				auto iceSpell = ParseSpell(sf::GetConfig().iceSpell);
				if (!iceSpell)
					SKSE::log::error("IceSpell '{}' not found - the Blaster has no fallback", sf::GetConfig().iceSpell);
				sf::drone::SetIceSpell(iceSpell);
				std::vector<RE::SpellItem*> own;
				for (const auto& f : g_spells) {
					if (f.spell)
						own.push_back(f.spell);
					else
						SKSE::log::error("Spell {:X} missing from {}: is it the matching version?", f.localID, kPluginFile);
				}
				sf::drone::SetOwnSpells(std::move(own));

				sf::drone::InstallHooks();
				RE::ScriptEventSourceHolder::GetSingleton()->AddEventSink<RE::TESSpellCastEvent>(SpellCastSink::Get());
				SKSE::log::info("Skyrim FPV ready");
				break;
			}
		case SKSE::MessagingInterface::kSaveGame:
			if (sf::drone::IsActive())
				SKSE::log::warn("Saved during a flight: that save may load with no body or world");
			break;
		case SKSE::MessagingInterface::kPreLoadGame:
			SKSE::log::info("Save is loading...");
			sf::drone::OnLoadStart();
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			SKSE::log::info("Game loaded (type {}), giving spell if needed", a_msg->type);
			sf::drone::OnLoadEnd();
			GiveSpell();
			SKSE::log::info("Load handling done");
			break;
		default:
			break;
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	SetupLog();
	sf::LoadConfig("Data/SKSE/Plugins/SkyrimFPV.ini");
	SKSE::log::info("Skyrim FPV loading");
	SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
	return true;
}
