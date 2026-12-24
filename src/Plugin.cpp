// Skyrim FPV - SKSE plugin entry point.
#include "Blaster.h"
#include "Config.h"
#include "CrashTrail.h"
#include "Drone.h"
#include "Hooks.h"
#include "Input.h"
#include "Overlay.h"
#include "Portal.h"

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <spdlog/sinks/basic_file_sink.h>

#include <cstdlib>
#include <exception>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#ifndef SKYRIMFPV_BUILD
#	define SKYRIMFPV_BUILD "local"
#endif

using namespace std::literals;

namespace
{
	constexpr auto kPluginFile = "SkyrimFPV.esp"sv;

	// The SPEL records made by tools/make_esp.py
	struct FpvSpell
	{
		RE::FormID localID;
		sf::drone::Kind kind;
		RE::SpellItem* spell{ nullptr };
	};
	FpvSpell g_spells[] = {
		{ 0x801, sf::drone::Kind::kTeleport },
		{ 0x805, sf::drone::Kind::kKamikaze },
		{ 0x807, sf::drone::Kind::kBlaster },
	};

	void SetupLog()
	{
		namespace fs = std::filesystem;
		const auto open = [](const fs::path& a_folder) {
			const auto log = a_folder / "SkyrimFPV.log";
			// Keep the last session's: after a crash or freeze, that's the one that matters.
			std::error_code ec;
			fs::rename(log, a_folder / "SkyrimFPV.previous.log", ec);
			auto logger = std::make_shared<spdlog::logger>("global", std::make_shared<spdlog::sinks::basic_file_sink_mt>(log.string(), true));
			logger->set_level(spdlog::level::info);
			logger->flush_on(spdlog::level::info);
			spdlog::set_default_logger(std::move(logger));
			spdlog::set_pattern("[%H:%M:%S.%e] [%l] %v");
			sf::crash::Install((a_folder / "SkyrimFPV.crash.log").string(), SKYRIMFPV_BUILD);
		};
		try {
			if (const auto folder = SKSE::log::log_directory()) {
				open(*folder);
				return;
			}
		} catch (const std::exception&) {
			// A Windows user name can have characters that don't fit an 8-bit path. No reason not to start.
		}
		try {
			open("Data/SKSE/Plugins");
		} catch (const std::exception&) {
		}
	}

	// "Skyrim.esm|0x07A82B" from the INI
	template <class T>
	T* Find(const std::string& a_setting, const char* a_consequence)
	{
		const auto bar = a_setting.find('|');
		const auto id = bar == std::string::npos ? 0ul : std::strtoul(a_setting.c_str() + bar + 1, nullptr, 16);
		auto data = RE::TESDataHandler::GetSingleton();
		auto form = data && id ? data->LookupForm<T>(static_cast<RE::FormID>(id & 0x00FFFFFF), a_setting.substr(0, bar)) : nullptr;
		if (!form)
			SKSE::log::error("'{}' from SkyrimFPV.ini not found: {}", a_setting, a_consequence);
		return form;
	}

	class SpellCastSink : public RE::BSTEventSink<RE::TESSpellCastEvent>
	{
	public:
		static SpellCastSink* Get()
		{
			static SpellCastSink sink;
			return &sink;
		}

		RE::BSEventNotifyControl ProcessEvent(const RE::TESSpellCastEvent* a_event, RE::BSTEventSource<RE::TESSpellCastEvent>*) override
		{
			if (!a_event || !a_event->object || a_event->object.get() != RE::PlayerCharacter::GetSingleton())
				return RE::BSEventNotifyControl::kContinue;
			for (const auto& f : g_spells) {
				if (f.spell && a_event->spell == f.spell->GetFormID()) {
					sf::drone::RequestLaunch(f.kind);
					break;
				}
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	void GiveSpells()
	{
		auto player = RE::PlayerCharacter::GetSingleton();
		if (!player || !sf::GetConfig().giveSpellOnLoad)
			return;
		for (const auto& f : g_spells) {
			if (f.spell && !player->HasSpell(f.spell)) {
				player->AddSpell(f.spell);
				SKSE::log::info("Added {} to the player", f.spell->GetName());
			}
		}
	}

	void OnDataLoaded()
	{
		sf::crash::Rearm();
		auto data = RE::TESDataHandler::GetSingleton();
		std::vector<RE::SpellItem*> own;
		for (auto& f : g_spells) {
			f.spell = data ? data->LookupForm<RE::SpellItem>(f.localID, kPluginFile) : nullptr;
			if (f.spell)
				own.push_back(f.spell);
			else
				SKSE::log::error("Spell {:X} is missing: is {} enabled, and from the same version?", f.localID, kPluginFile);
		}
		if (own.empty())
			return;

		const auto& cfg = sf::GetConfig();
		sf::blaster::SetOwnSpells(std::move(own));
		sf::blaster::SetFallback(Find<RE::SpellItem>(cfg.blasterFallbackSpell, "the Blaster has nothing to fall back to"));
		sf::drone::SetPayload(Find<RE::SpellItem>(cfg.kamikazeSpell, "the Kamikaze won't explode"));
		sf::portal::SetEffect(Find<RE::TESObjectACTI>(cfg.landingEffect == "none" ? sf::Config{}.landingEffect : cfg.landingEffect, "Teleport lands without its portal"));

		sf::hooks::Install();
		if (auto window = RE::BSGraphics::Renderer::GetCurrentRenderWindow(); window && window->swapChain)
			sf::overlay::Install(window->swapChain, RE::BSGraphics::Renderer::GetDevice());
		else
			SKSE::log::warn("No picture to draw on yet: flying without the on-screen display");
		for (const auto& controller : sf::input::ListJoysticks())
			SKSE::log::info("Controller {}", controller);
		RE::ScriptEventSourceHolder::GetSingleton()->AddEventSink<RE::TESSpellCastEvent>(SpellCastSink::Get());
		SKSE::log::info("Ready");
	}

	void OnMessage(SKSE::MessagingInterface::Message* a_message)
	{
		switch (a_message->type) {
		case SKSE::MessagingInterface::kDataLoaded:
			OnDataLoaded();
			break;
		case SKSE::MessagingInterface::kSaveGame:
			if (sf::drone::IsActive())
				SKSE::log::warn("Saved during a flight: that save may load with no body or world");
			break;
		case SKSE::MessagingInterface::kPreLoadGame:
			SKSE::log::info("A save is loading");
			sf::drone::OnLoadStart();
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			SKSE::log::info("{}", a_message->type == SKSE::MessagingInterface::kNewGame ? "New game" : "Save loaded");
			sf::drone::OnLoadEnd();
			GiveSpells();
			break;
		default:
			break;
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	// Without its own logging: that would wipe the last session's log before SetupLog() can keep it.
	SKSE::Init(a_skse, { .log = false });
	SetupLog();
	SKSE::log::info("Skyrim FPV {} (build {}) on Skyrim {}", SKSE::GetPluginVersion().string("."), SKYRIMFPV_BUILD,
		REL::Module::get().version().string("."));
	sf::LoadConfig("Data/SKSE/Plugins/SkyrimFPV.ini");
	SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
	return true;
}
