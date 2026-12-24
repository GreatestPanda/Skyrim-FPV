#include "Hooks.h"

#include "Caster.h"
#include "Drone.h"
#include "Menu.h"
#include "Overlay.h"
#include "View.h"

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

#include <atomic>
#include <chrono>
#include <string_view>
#include <utility>

namespace sf::hooks
{
	namespace
	{
		using clock = std::chrono::steady_clock;
		using NextState = RE::BSTSmartPointer<RE::TESCameraState>;

		// The mod moves the player and the camera, so it may only run on the game's own thread: the one that
		// updates the camera. (Not from SKSE's tasks: those can run on job threads, where moving the player
		// hangs the game.) Both updates below normally come once a frame. The drone flies from the camera's,
		// right before the picture is taken. Launches, landings and shots belong in the player's. Each fills
		// in when the game doesn't call the other: no flight may ever hang on one of them.
		// (PlayerCamera's own update is no use: 1.7.104 doesn't call that through its vtable.)
		std::atomic<std::uint32_t> g_cameraThread{ 0 };
		std::atomic<clock::rep> g_cameraUpdate{ 0 };  // when that was, to tell whether it still counts
		clock::time_point g_playerUpdate{};
		bool g_flown{ false };  // by the camera's update, since the last player update

		// Without a camera update to go by, the thread that updates the player is the game's own as well.
		bool OnGameThread()
		{
			const auto quiet = clock::now().time_since_epoch() - clock::duration(g_cameraUpdate.load());
			return quiet > std::chrono::seconds(1) || g_cameraThread == REX::W32::GetCurrentThreadId();
		}

		struct Player
		{
			static void Update(RE::PlayerCharacter* a_this, float a_delta)
			{
				caster::KeepInACell(a_this);
				_Update(a_this, a_delta);
				if (!OnGameThread())
					return;
				g_playerUpdate = clock::now();
				drone::Frame();
				if (!std::exchange(g_flown, false))
					drone::Fly();  // another camera has cut in
			}

			static inline REL::Relocation<decltype(Update)> _Update;
		};

		// Call at the start of a camera state's update. False if the camera has gone to another state, so this
		// one shouldn't move it any more.
		bool StandInForPlayer(const RE::TESCameraState* a_state)
		{
			g_cameraThread = REX::W32::GetCurrentThreadId();
			g_cameraUpdate = clock::now().time_since_epoch().count();
			if (clock::now() - g_playerUpdate < std::chrono::milliseconds(100))
				return true;
			auto cam = RE::PlayerCamera::GetSingleton();
			if (!cam || cam->currentState.get() != a_state)
				return true;  // called by a transition between two views
			if (static bool told = false; drone::IsActive() && !std::exchange(told, true))
				SKSE::log::info("The player isn't being updated; running from the camera");
			drone::Frame();
			return cam->currentState.get() == a_state;
		}

		template <class State>
		struct NormalView
		{
			static void Update(State* a_this, NextState& a_next)
			{
				if (StandInForPlayer(a_this))
					_Update(a_this, a_next);
			}

			static inline REL::Relocation<decltype(Update)> _Update;
		};

		struct FreeCamera
		{
			static void Update(RE::FreeCameraState* a_this, NextState& a_next)
			{
				if (!StandInForPlayer(a_this))
					return;
				drone::Fly();
				g_flown = true;
				if (!view::Active()) {
					_Update(a_this, a_next);
					return;
				}
				// The game builds the view from the state's own position, pitch and heading, and lets the Deck's
				// sticks nudge them. Set them before, and put them right afterwards.
				view::WriteTo(a_this);
				_Update(a_this, a_next);
				view::WriteTo(a_this);
				view::Lean(a_this->camera);
			}

			static void GetRotation(RE::FreeCameraState* a_this, RE::NiQuaternion& a_rotation)
			{
				if (view::Active())
					a_rotation = view::Rotation();
				else
					_GetRotation(a_this, a_rotation);
			}

			static void GetTranslation(RE::FreeCameraState* a_this, RE::NiPoint3& a_translation)
			{
				if (view::Active())
					a_translation = view::Position();
				else
					_GetTranslation(a_this, a_translation);
			}

			static inline REL::Relocation<decltype(Update)> _Update;
			static inline REL::Relocation<decltype(GetRotation)> _GetRotation;
			static inline REL::Relocation<decltype(GetTranslation)> _GetTranslation;
		};

		// The title screen, for the logo on it.
		struct Title
		{
			static void AdvanceMovie(RE::MainMenu* a_this, float a_interval, std::uint32_t a_time)
			{
				_AdvanceMovie(a_this, a_interval, a_time);
				if (HasRoom(a_this))
					overlay::ShowTitle();
			}

			// Only while it shows just its list: not under the saves, a question or another menu.
			static bool HasRoom(const RE::IMenu* a_menu)
			{
				auto ui = RE::UI::GetSingleton();
				if (!ui)
					return false;
				for (const auto other : { RE::LoadingMenu::MENU_NAME, RE::MessageBoxMenu::MENU_NAME, RE::Console::MENU_NAME, RE::CreditsMenu::MENU_NAME,
						 RE::CreationClubMenu::MENU_NAME, RE::ModManagerMenu::MENU_NAME, RE::MarketplaceMenu::MENU_NAME, RE::JournalMenu::MENU_NAME }) {
					if (ui->IsMenuOpen(other))
						return false;
				}
				RE::GFxValue state;
				if (!a_menu->uiMovie || !a_menu->uiMovie->GetVariable(&state, "_root.MenuHolder.Menu_mc.strCurrentState") || !state.IsString())
					return true;  // another mod's title screen
				const std::string_view now = state.GetString();
				return now == "Main" || now == "PressStart";
			}

			static inline REL::Relocation<decltype(AdvanceMovie)> _AdvanceMovie;
		};

		// The pause menu, for the settings in it.
		struct PauseMenu
		{
			static void AdvanceMovie(RE::JournalMenu* a_this, float a_interval, std::uint32_t a_time)
			{
				_AdvanceMovie(a_this, a_interval, a_time);
				menu::Frame();
			}

			static inline REL::Relocation<decltype(AdvanceMovie)> _AdvanceMovie;
		};
		struct MenuInput
		{
			static RE::BSEventNotifyControl ProcessEvent(RE::BSTEventSink<RE::InputEvent*>* a_this, RE::InputEvent* const* a_event, RE::BSTEventSource<RE::InputEvent*>* a_source)
			{
				return menu::TakeInput(a_event) ? RE::BSEventNotifyControl::kContinue : _ProcessEvent(a_this, a_event, a_source);
			}

			static inline REL::Relocation<decltype(ProcessEvent)> _ProcessEvent;
		};
	}

	void Install()
	{
		constexpr std::size_t kStateUpdate = 0x3, kStateRotation = 0x4, kStateTranslation = 0x5, kPlayerUpdate = 0xAD,
							  kMenuAdvance = 0x5, kProcessEvent = 0x1;
		REL::Relocation<std::uintptr_t> freeView{ RE::VTABLE_FreeCameraState[0] };
		FreeCamera::_Update = freeView.write_vfunc(kStateUpdate, FreeCamera::Update);
		FreeCamera::_GetRotation = freeView.write_vfunc(kStateRotation, FreeCamera::GetRotation);
		FreeCamera::_GetTranslation = freeView.write_vfunc(kStateTranslation, FreeCamera::GetTranslation);

		REL::Relocation<std::uintptr_t> firstView{ RE::VTABLE_FirstPersonState[0] };
		NormalView<RE::FirstPersonState>::_Update = firstView.write_vfunc(kStateUpdate, NormalView<RE::FirstPersonState>::Update);
		REL::Relocation<std::uintptr_t> thirdView{ RE::VTABLE_ThirdPersonState[0] };
		NormalView<RE::ThirdPersonState>::_Update = thirdView.write_vfunc(kStateUpdate, NormalView<RE::ThirdPersonState>::Update);

		REL::Relocation<std::uintptr_t> playerTable{ RE::VTABLE_PlayerCharacter[0] };
		Player::_Update = playerTable.write_vfunc(kPlayerUpdate, Player::Update);
		REL::Relocation<std::uintptr_t> titleScreen{ RE::VTABLE_MainMenu[0] };
		Title::_AdvanceMovie = titleScreen.write_vfunc(kMenuAdvance, Title::AdvanceMovie);
		REL::Relocation<std::uintptr_t> pauseMenu{ RE::VTABLE_JournalMenu[0] };
		PauseMenu::_AdvanceMovie = pauseMenu.write_vfunc(kMenuAdvance, PauseMenu::AdvanceMovie);
		REL::Relocation<std::uintptr_t> menuInput{ RE::VTABLE_MenuControls[0] };
		MenuInput::_ProcessEvent = menuInput.write_vfunc(kProcessEvent, MenuInput::ProcessEvent);
		SKSE::log::info("Hooks installed");
	}
}
