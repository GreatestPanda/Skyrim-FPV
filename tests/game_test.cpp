// Flies the mod's real code through whole flights in a stand-in for Skyrim (see fakegame/RE/Skyrim.h).
// It can't show how anything looks or feels, but it finds what goes wrong over the course of a flight:
// crashes, a player left in the wrong place or view, flights that never end.
#include "Blaster.h"
#include "Calibration.h"
#include "Caster.h"
#include "Config.h"
#include "Controls.h"
#include "CrashTrail.h"
#include "Drone.h"
#include "FlightModel.h"
#include "Hooks.h"
#include "Input.h"
#include "Overlay.h"
#include "Portal.h"
#include "View.h"
#include "check.h"

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>

using namespace sf;
using sf::drone::Kind;
using RE::NiPoint3;

// ---------------- the parts of the mod that talk to Windows ----------------
namespace
{
	struct Radio
	{
		bool connected{ true }, sending{ true };
		double axes[input::kNumAxes]{ 0, 0, -1, 0, -1, -1, -1, -1 };
	} g_radio;
	input::RawState g_lastReal;
	int g_prepared = 0;
	overlay::Gauge g_gauge;
	int g_titles = 0;  // times the logo was asked for
	settings::View g_settings;
	int g_settingsShown = 0;
	std::map<std::string, std::string> g_ini;  // what was saved
}
namespace sf
{
	Config& GetConfig()
	{
		static Config config;
		return config;
	}
	void SaveSetting(const std::string&, const std::string& a_key, const std::string& a_value) { g_ini[a_key] = a_value; }
	void SaveCalibration(const AxisMap& a_roll, const AxisMap& a_pitch, const AxisMap& a_yaw, const AxisMap& a_throttle, const SwitchSource& a_trigger)
	{
		auto& c = GetConfig();
		c.roll = a_roll;
		c.pitch = a_pitch;
		c.yaw = a_yaw;
		c.throttle = a_throttle;
		c.trigger = a_trigger;
		c.calibrated = true;
		c.calibrate = false;
	}
	namespace input
	{
		std::vector<std::string> ListJoysticks() { return {}; }
		void Prepare(const Selector&)
		{
			++g_prepared;
			if (!g_radio.connected)
				g_lastReal = {};
		}
		bool Poll(const Selector&, RawState& a_out)
		{
			a_out = {};
			a_out.connected = g_radio.connected;
			a_out.deviceName = "ExpressLRS Joystick";
			if (!g_radio.connected) {
				g_lastReal = {};
				return false;
			}
			if (g_radio.sending)
				std::copy(std::begin(g_radio.axes), std::end(g_radio.axes), a_out.axes);
			KeepReal(a_out, g_lastReal);
			return true;
		}
	}
	namespace overlay
	{
		void SetGauge(const Gauge& a_gauge) { g_gauge = a_gauge; }
		void ShowTitle() { ++g_titles; }
		void ShowSettings(const settings::View& a_view)
		{
			g_settings = a_view;
			++g_settingsShown;
		}
		Size ScreenSize() { return { 1280, 800 }; }
	}
	namespace crash
	{
		Doing::Doing(const char*) :
			_before(nullptr) {}
		Doing::~Doing() {}
		Memory MemoryNow() { return { 5, 3, 15 }; }
	}
}

// ---------------- the game ----------------
namespace
{
	constexpr float kCell = 4096.0f;
	int Index(float a) { return static_cast<int>(std::floor(a / kCell)); }

	struct Box
	{
		NiPoint3 low, high;
		RE::COL_LAYER layer{ RE::COL_LAYER::kStatic };
		bool invisible{ false };
	};

	// How this version of the game behaves where I can't be sure, or that differs between players.
	struct Quirks
	{
		double load{ 0.4 };            // seconds until a new cell is there...
		double perCell{ 0.02 };        // ...and more for each one in the same go
		bool clearWhenLeaving{ true };  // a cell lets go of its player when it leaves the 5x5, or only when it's thrown out of memory
		bool moveResetsCamera{ true };
		int framesWithoutBody{ 0 };    // after a "move to"
		bool playerUpdates{ true };
		bool cameraFirst{ false };     // the camera updates before the player
		bool hiddenViews{ false };     // the mod isn't told about updates in the normal views
		std::uint32_t gameThread{ 1 };
		std::uint32_t playerThread{ 1 };  // another one: the player is updated on a thread of their own
		bool ownPitchAndHeading{ false };  // the free camera ignores what it's told about roll
		double fps{ 60 };
		double jitter{ 0 };            // ms
	};

	struct Game
	{
		Quirks quirks;
		std::map<std::pair<int, int>, std::unique_ptr<RE::TESObjectCELL>> cells;
		std::map<RE::TESObjectCELL*, double> readyAt;
		std::list<std::pair<int, int>> buffer;  // out of the grid, still in memory
		RE::GridCellArray grid;
		RE::TESWorldSpace space, elsewhere;
		RE::bhkWorld physics;
		std::unique_ptr<RE::TESObjectCELL> inside;
		std::vector<Box> boxes;
		std::vector<std::unique_ptr<RE::Actor>> creatures;
		RE::PlayerCharacter player;
		RE::PlayerCamera camera;
		RE::NiNode root;
		RE::FirstPersonState first;
		RE::ThirdPersonState third;
		RE::FreeCameraState free;
		RE::TESCameraState vats, vanity, horse;
		double now{ 0 };
		double loadingFor{ 0 };
		std::optional<NiPoint3> arriving;
		int noBody{ 0 };
		float fallSpeed{ 0 };
		bool falling{ false };
		int moves{ 0 }, loadingScreens{ 0 }, crossings{ 0 };
		int outsideLoaded{ 0 };  // player updates in a cell that isn't loaded
		int bothBodies{ 0 };     // frames in a normal view with the wrong body showing
		double nobody{ 0 };      // s with neither showing
		int robbed{ 0 };         // times an unloading cell took their cell away: it had them on its list
		int leftBehind{ 0 };     // frames of flight with the player in another cell than the drone: distant land flickers
		bool idleCamera{ false };
		std::mt19937 rng{ 5 };

		float Ground(float x, float y) const
		{
			return tes().interiorCell ? 0.0f : 900.0f + 500.0f * std::sin(x / 9000.0f) * std::cos(y / 7000.0f) + 120.0f * std::sin(x / 1300.0f + y / 1700.0f);
		}
		static RE::TES& tes() { return *RE::TES::GetSingleton(); }
		bool Loaded(const NiPoint3& a) const
		{
			if (tes().interiorCell)
				return true;
			auto it = cells.find({ Index(a.x), Index(a.y) });
			return it != cells.end() && it->second->IsAttached();
		}
		void OnlyOnTheGamesThread(const char* a_what) const
		{
			if (fake::thread != quirks.gameThread)
				throw fake::Crash(std::string(a_what) + " on the wrong thread");
		}
		bool InFree() const { return camera.currentState.get() == &free; }
		bool InNormalView() const { return camera.currentState.get() == &first || camera.currentState.get() == &third; }

		void LetGo(RE::TESObjectCELL& a_cell)
		{
			if (a_cell.runtime.references.erase(&player)) {
				player.parentCell = nullptr;
				robbed += drone::IsActive();
			}
		}
		void Recenter(const NiPoint3& a_on, bool a_atOnce = false)
		{
			auto& t = tes();
			const int cx = Index(a_on.x), cy = Index(a_on.y);
			if (t.interiorCell || (grid.cells[2][2] && cx == t.currentGridX && cy == t.currentGridY && !a_atOnce))
				return;
			t.currentGridX = cx;
			t.currentGridY = cy;
			std::set<std::pair<int, int>> wanted;
			for (int x = -2; x <= 2; ++x)
				for (int y = -2; y <= 2; ++y)
					wanted.insert({ cx + x, cy + y });
			for (auto& row : grid.cells)
				for (auto& cell : row)
					if (cell && !wanted.contains({ cell->at.cellX, cell->at.cellY })) {
						cell->cellState.v = RE::TESObjectCELL::CellState::kUnloaded;
						if (quirks.clearWhenLeaving)
							LetGo(*cell);
						buffer.push_back({ cell->at.cellX, cell->at.cellY });
						cell = nullptr;
					}
			int k = 0;
			for (int x = 0; x < 5; ++x)
				for (int y = 0; y < 5; ++y) {
					const std::pair at{ cx + x - 2, cy + y - 2 };
					auto& cell = cells[at];
					const bool remembered = cell != nullptr;
					if (!cell) {
						cell = std::make_unique<RE::TESObjectCELL>();
						cell->at = { at.first, at.second };
						cell->physics = &physics;
						cell->space = &space;
					}
					buffer.remove(at);
					if (!cell->IsAttached() && (cell->cellState.v == RE::TESObjectCELL::CellState::kUnloaded || a_atOnce)) {
						cell->cellState.v = RE::TESObjectCELL::CellState::kAttaching;
						readyAt[cell.get()] = a_atOnce ? now : now + (remembered ? 0.3 : 1.0) * quirks.load + quirks.perCell * k++;
					}
					grid.cells[x][y] = cell.get();
				}
			while (buffer.size() > 36) {
				auto& cell = cells[buffer.front()];
				LetGo(*cell);
				readyAt.erase(cell.get());
				cell->alive = 0;  // whoever still points to it now points to freed memory
				graves.push_back(std::move(cell));
				cells.erase(buffer.front());
				buffer.pop_front();
			}
			FinishLoading();
		}
		std::vector<std::unique_ptr<RE::TESObjectCELL>> graves;
		void FinishLoading()
		{
			for (auto it = readyAt.begin(); it != readyAt.end();) {
				if (it->second <= now) {
					it->first->cellState.v = RE::TESObjectCELL::CellState::kAttached;
					it = readyAt.erase(it);
				} else
					++it;
			}
		}
		RE::TESObjectCELL* CellOf(const NiPoint3& a) { return tes().interiorCell ? tes().interiorCell : cells.at({ Index(a.x), Index(a.y) }).get(); }
		void Register(RE::TESObjectCELL* a_cell)
		{
			if (player.parentCell && player.parentCell->alive == RE::TESObjectCELL::kAlive)
				player.parentCell->runtime.references.erase(&player);
			a_cell->runtime.references.insert(&player);
			player.parentCell = a_cell;
		}

		void SwitchBody(bool a_first)
		{
			if (player.flags.isInThirdPersonMode == !a_first)
				return;  // thinks nothing has changed
			player.flags.isInThirdPersonMode = !a_first;
			Hide(player.figure, a_first);
			Hide(player.arms, !a_first);
		}
		static void Hide(RE::NiAVObject& a_body, bool a_hidden)
		{
			if (a_hidden)
				a_body.GetFlags().set(RE::NiAVObject::Flag::kHidden);
			else
				a_body.GetFlags().reset(RE::NiAVObject::Flag::kHidden);
		}
		static bool Hidden(const RE::NiAVObject& a_body) { return a_body.GetFlags().any(RE::NiAVObject::Flag::kHidden); }

		void Start(const NiPoint3& a_at, bool a_firstPerson, const Quirks& a_quirks, bool a_inside = false)
		{
			quirks = a_quirks;
			RE::PlayerCharacter::player = &player;
			RE::PlayerCamera::camera = &camera;
			auto& t = tes();
			t.gridCells = &grid;
			t.interiorCell = nullptr;
			RE::UI::GetSingleton()->paused = RE::UI::GetSingleton()->loading = false;
			auto& lists = *RE::ProcessLists::GetSingleton();
			lists.highActorHandles.clear();
			lists.effects.clear();
			camera.cameraRoot = &root;
			RE::TESCameraState* states[] = { &first, &third, &free, &vats, &vanity, &horse };
			const RE::CameraState ids[] = { RE::CameraState::kFirstPerson, RE::CameraState::kThirdPerson, RE::CameraState::kFree, RE::CameraState::kVATS,
				RE::CameraState::kAutoVanity, RE::CameraState::kMount };
			for (int i = 0; i < 6; ++i) {
				states[i]->camera = &camera;
				states[i]->id = ids[i];
				camera.data.cameraStates[ids[i]] = states[i];
			}
			if (a_inside) {
				inside = std::make_unique<RE::TESObjectCELL>();
				inside->interior = true;
				inside->physics = &physics;
				inside->cellState.v = RE::TESObjectCELL::CellState::kAttached;
				t.interiorCell = inside.get();
			}
			player.data.location = { a_at.x, a_at.y, Ground(a_at.x, a_at.y) };
			player.data.angle = {};
			player.flags.isInThirdPersonMode = a_firstPerson;  // so that the next line counts as a change
			SwitchBody(a_firstPerson);
			camera.currentState = a_firstPerson ? static_cast<RE::TESCameraState*>(&first) : &third;
			Recenter(player.data.location, true);
			Register(CellOf(player.data.location));
			lists.highActorHandles.push_back({ &player });
		}

		RE::Actor* AddCreature(const NiPoint3& a_at, const char* a_name)
		{
			auto& c = creatures.emplace_back(std::make_unique<RE::Actor>());
			c->name = a_name;
			c->data.location = a_at;
			RE::ProcessLists::GetSingleton()->highActorHandles.push_back({ c.get() });
			return c.get();
		}

		// ---- the game's own updates; the mod's hooks replace these in the tables and call them ----
		void UpdatePlayer(float a_dt)
		{
			if (!player.parentCell)
				throw fake::Crash("the player is updated without a cell");
			if (player.parentCell->alive != RE::TESObjectCELL::kAlive)
				throw fake::Crash("the player's cell has been freed");
			if (!player.parentCell->IsInteriorCell() && !player.parentCell->IsAttached())
				++outsideLoaded;
			auto& at = player.data.location;
			const float ground = Loaded(at) ? Ground(at.x, at.y) : -1e9f;
			if (at.z > ground + 1.0f) {
				if (!std::exchange(falling, true)) {
					player.controller.fallStartHeight = at.z;
					fallSpeed = 0;
				}
				fallSpeed += 700.0f * a_dt;
				at.z = std::max(ground, at.z - fallSpeed * a_dt);
				player.controller.fallTime += a_dt;
			}
			if (at.z <= ground + 1.0f) {
				if (std::exchange(falling, false) && player.controller.fallStartHeight - at.z > 600.0f)
					player.values.health -= 0.1f * (player.controller.fallStartHeight - at.z - 600.0f);
				at.z = std::max(at.z, ground);
				fallSpeed = 0;
			}
			if (player.values.health <= 0)
				player.dead = true;
		}
		void UpdateNormalView(bool a_first)
		{
			const float h = player.data.angle.z;
			const NiPoint3 back = a_first ? NiPoint3{} : NiPoint3{ -std::sin(h) * 200.0f, -std::cos(h) * 200.0f, 20.0f };
			root.local.translate = player.data.location + NiPoint3{ 0, 0, 120 } + back;
			root.local.rotate = RE::NiQuaternion(std::cos(h / 2), 0, 0, -std::sin(h / 2)).Matrix();
			root.world = root.local;
		}
		void UpdateFreeView()
		{
			free.translation += { 0.7f, 0, 0 };  // stick drift
			free.rotation.y += 0.01f;
			using Rotation = void (*)(RE::FreeCameraState*, RE::NiQuaternion&);
			using Translation = void (*)(RE::FreeCameraState*, NiPoint3&);
			RE::NiQuaternion q;
			NiPoint3 p;
			reinterpret_cast<Rotation>(RE::VTABLE_FreeCameraState[0].slots[4])(&free, q);
			reinterpret_cast<Translation>(RE::VTABLE_FreeCameraState[0].slots[5])(&free, p);
			if (quirks.ownPitchAndHeading)
				OwnRotation(q);
			root.local.rotate = q.Matrix();
			root.local.translate = p;
			root.world = root.local;
		}
		void OwnRotation(RE::NiQuaternion& a_q) const
		{
			const float h = free.rotation.y / 2, p = -free.rotation.x / 2;
			a_q = { std::cos(h) * std::cos(p), std::cos(h) * std::sin(p), -std::sin(h) * std::sin(p), -std::sin(h) * std::cos(p) };
		}

		void Frame()
		{
			std::normal_distribution<double> wobble(0.0, quirks.jitter / 1000.0);
			const double dt = std::max(0.001, 1.0 / quirks.fps + (quirks.jitter > 0 ? wobble(rng) : 0.0));
			now += dt;
			std::chrono::test_clock::elapsed += std::chrono::nanoseconds(static_cast<long long>(dt * 1e9));
			auto& ui = *RE::UI::GetSingleton();
			if (loadingFor > 0 && (loadingFor -= dt) <= 0) {
				ui.loading = ui.paused = false;
				if (arriving) {
					Recenter(*arriving, true);
					player.data.location = *arriving;
					Register(CellOf(*arriving));
					arriving.reset();
				}
				if (quirks.moveResetsCamera && InFree())
					camera.SetState(player.flags.isInThirdPersonMode ? static_cast<RE::TESCameraState*>(&third) : &first);
			}
			player.loaded3D = noBody <= 0 || --noBody <= 0;
			const auto updatePlayer = [&]() {
				using Update = void (*)(RE::PlayerCharacter*, float);
				fake::thread = quirks.playerThread;
				if (!ui.paused && quirks.playerUpdates)
					reinterpret_cast<Update>(RE::VTABLE_PlayerCharacter[0].slots[0xAD])(&player, static_cast<float>(dt));
				fake::thread = quirks.gameThread;
			};
			const auto updateCamera = [&]() {
				RE::BSTSmartPointer<RE::TESCameraState> next;
				auto state = camera.currentState.get();
				fake::Table* table = state == &free ? RE::VTABLE_FreeCameraState : state == &first ? RE::VTABLE_FirstPersonState : state == &third ? RE::VTABLE_ThirdPersonState : nullptr;
				if (quirks.hiddenViews && InNormalView())
					UpdateNormalView(state == &first);
				else if (table)
					reinterpret_cast<void (*)(RE::TESCameraState*, RE::BSTSmartPointer<RE::TESCameraState>&)>(table->slots[3])(state, next);
				if (next)
					camera.SetState(next.get());
				camera.data2.idleTimer += static_cast<float>(dt);
				idleCamera = idleCamera || (InNormalView() && camera.data2.idleTimer > 120.0f);
			};
			if (quirks.cameraFirst) {
				updateCamera();
				updatePlayer();
			} else {
				updatePlayer();
				updateCamera();
			}
			if (!ui.loading) {
				Recenter(InFree() ? root.world.translate : player.data.location);
				FinishLoading();
			}
			if (InFree() && g_gauge.visible && !tes().interiorCell && Loaded(root.world.translate))
				leftBehind += player.parentCell != CellOf(root.world.translate);
			if (InNormalView() && !drone::IsActive() && player.loaded3D) {
				const bool inFirst = camera.currentState.get() == &first;
				const bool none = Hidden(player.figure) && Hidden(player.arms);
				nobody = none ? nobody + 1.0 / quirks.fps : 0.0;
				// Nobody to see is right for a moment after a Teleport: they're still in the portal.
				if (!none || nobody > 1.3 || RE::TESDataHandler::placed.empty())
					bothBodies += Hidden(player.figure) != inFirst || Hidden(player.arms) == inFirst;
			}
		}
	};
	std::unique_ptr<Game> G;
	bool g_ownView = false;  // a game whose free camera ignores what it's told about roll. All or nothing: the mod finds out once

	void MoveToImpl(RE::TESObjectREFR* a_ref, const RE::ObjectRefHandle&, RE::TESObjectCELL* a_cell, RE::TESWorldSpace* a_space, const NiPoint3& a_at, const NiPoint3&)
	{
		if (a_ref != &G->player || (!a_cell && !a_space))
			throw fake::Crash("bad move");
		G->OnlyOnTheGamesThread("a move");
		++G->moves;
		if (!a_cell) {
			++G->loadingScreens;
			G->loadingFor = 2.0;
			G->arriving = a_at;
			RE::UI::GetSingleton()->loading = RE::UI::GetSingleton()->paused = true;
			return;
		}
		if (a_cell->alive != RE::TESObjectCELL::kAlive || !a_cell->IsAttached())
			throw fake::Crash("moved into a cell that isn't loaded");
		if (a_cell != a_ref->parentCell)
			G->Register(a_cell);
		a_ref->data.location = a_at;
		G->noBody = G->quirks.framesWithoutBody;
		if (G->quirks.moveResetsCamera && G->InFree())
			G->camera.SetState(G->player.flags.isInThirdPersonMode ? static_cast<RE::TESCameraState*>(&G->third) : &G->first);
	}
}

void RE::TESObjectREFR::SetParentCell(TESObjectCELL* a_cell)
{
	if (!a_cell || a_cell->alive != TESObjectCELL::kAlive)
		throw fake::Crash("SetParentCell with a freed cell");
	++G->crossings;
	parentCell = a_cell;
}
void RE::TESObjectREFR::SetPosition(const NiPoint3& a_at, bool)
{
	if (!std::isfinite(a_at.x + a_at.y + a_at.z))
		throw fake::Crash("SetPosition with a broken position");
	G->OnlyOnTheGamesThread("SetPosition");
	data.location = a_at;
}
void RE::PlayerCamera::SetState(TESCameraState* a_state)
{
	G->OnlyOnTheGamesThread("SetState");
	if (a_state == data.cameraStates[CameraState::kFree].get() && refuseFree)
		return;
	currentState = a_state;
	if (a_state->id == CameraState::kFirstPerson || a_state->id == CameraState::kThirdPerson)
		G->SwitchBody(a_state->id == CameraState::kFirstPerson);
}
bool RE::PlayerCamera::ForceFirstPerson()
{
	if (!IsCurrentState(CameraState::kFirstPerson, CameraState::kFirstPerson))
		SetState(data.cameraStates[CameraState::kFirstPerson].get());
	return true;
}
bool RE::PlayerCamera::ForceThirdPerson()
{
	if (currentState->id < CameraState::kThirdPerson)
		SetState(data.cameraStates[CameraState::kThirdPerson].get());
	return true;
}
bool RE::bhkWorld::PickObject(bhkPickData& a_pick)
{
	const float s = GetWorldScale();
	const NiPoint3 a = a_pick.rayInput.from.p * (1 / s), b = a_pick.rayInput.to.p * (1 / s), d = b - a;
	static hkpCollidable terrain{ COL_LAYER::kGround, nullptr };
	static std::vector<std::unique_ptr<hkpCollidable>> bodies;
	static TESObjectREFR visible, invisible;
	invisible.extraList.primitive = true;
	bodies.clear();
	float best = 2.0f;
	const hkpCollidable* what = nullptr;
	const auto above = [&](float f) {
		const NiPoint3 p = a + d * f;
		return p.z - G->Ground(p.x, p.y);
	};
	const auto hit = [&](float f, const hkpCollidable* w) {
		const NiPoint3 p = a + d * f;
		if (f >= 0 && f < best && G->Loaded(p)) {
			best = f;
			what = w;
		}
	};
	if (std::hypot(d.x, d.y) < 0.01f) {
		if (d.z < 0 && above(0) > 0 && above(1) <= 0)
			hit(above(0) / -d.z, &terrain);
	} else {
		const int steps = std::clamp(static_cast<int>(d.Length() / 15.0f) + 1, 1, 4000);
		for (int i = 0; i < steps && above(0) > 0; ++i) {
			float lo = static_cast<float>(i) / steps, hi = static_cast<float>(i + 1) / steps;
			if (above(hi) > 0)
				continue;
			for (int k = 0; k < 20; ++k)
				(above((lo + hi) / 2) > 0 ? lo : hi) = (lo + hi) / 2;
			hit(hi, &terrain);
			break;
		}
	}
	const auto box = [&](const NiPoint3& low, const NiPoint3& high, COL_LAYER layer, TESObjectREFR* ref) {
		float t0 = 0, t1 = 1;
		for (int i = 0; i < 3; ++i) {
			const float from = i == 0 ? a.x : i == 1 ? a.y : a.z, dir = i == 0 ? d.x : i == 1 ? d.y : d.z;
			const float l = i == 0 ? low.x : i == 1 ? low.y : low.z, h = i == 0 ? high.x : i == 1 ? high.y : high.z;
			if (std::fabs(dir) < 1e-6f) {
				if (from < l || from > h)
					return;
				continue;
			}
			float u = (l - from) / dir, v = (h - from) / dir;
			if (u > v)
				std::swap(u, v);
			t0 = std::max(t0, u);
			t1 = std::min(t1, v);
		}
		if (t0 > t1 || t0 <= 0)
			return;  // missed, or started inside: rays only see faces from outside
		bodies.push_back(std::make_unique<hkpCollidable>(hkpCollidable{ layer, ref }));
		hit(t0, bodies.back().get());
	};
	for (auto& x : G->boxes)
		box(x.low, x.high, x.layer, x.invisible ? &invisible : &visible);
	for (auto& c : G->creatures)
		if (!c->dead)
			box(c->GetPosition() + c->GetBoundMin(), c->GetPosition() + c->GetBoundMax(), COL_LAYER::kCharController, c.get());
	auto& p = G->player;
	box(p.GetPosition() + p.GetBoundMin(), p.GetPosition() + p.GetBoundMax(), COL_LAYER::kCharController, &p);
	a_pick.rayOutput.hitFraction = std::min(best, 1.0f);
	a_pick.rayOutput.rootCollidable = what;
	return what != nullptr;
}

// ---------------- the pilot ----------------
namespace
{
	double StickFor(double a_degreesPerSecond)
	{
		const double r = std::min(std::fabs(a_degreesPerSecond), 600.0);
		return std::copysign(r / (200.0 + 0.7 * r), a_degreesPerSecond);
	}

	// Flies by looking at the picture, through the radio, like anyone else.
	struct Pilot
	{
		Vec3 last{};
		double lastTime{ -1 };
		Vec3 velocity{};
		double fastest{ 0 };
		int frozen{ 0 };      // frames in which the picture didn't move although it was moving
		double roughest{ 0 };  // biggest change of speed from one frame to the next, m/s per frame at 60 fps

		Vec3 At() const
		{
			const auto p = view::Position();
			return { p.x / 70.0, p.y / 70.0, p.z / 70.0 };
		}

		void Fly(const Vec3& a_velocity, double a_heading)
		{
			const Vec3 at = At();
			if (lastTime >= 0 && G->now > lastTime) {
				const Vec3 v = (at - last) * (1.0 / (G->now - lastTime));
				if (velocity.Length() > 5.0 && v.Length() < 0.2 * velocity.Length())
					++frozen;
				roughest = std::max(roughest, (v - velocity).Length());
				velocity = v;
				fastest = std::max(fastest, v.Length());
			}
			last = at;
			lastTime = G->now;

			const auto c = view::Rotation();
			const Quat body = Quat{ c.w, c.x, c.y, c.z } * Quat::AxisAngle({ 1, 0, 0 }, -25.0 * 3.14159265 / 180.0);
			Vec3 push = (a_velocity - velocity) * 1.5 + velocity * (velocity.Length() * 0.05);  // and against the wind
			if (push.Length() > 45.0)
				push = push * (45.0 / push.Length());
			push += { 0, 0, 9.81 };
			push.z = std::max(push.z, 1.0);
			const Vec3 up = push * (1.0 / push.Length());
			Vec3 forward{ std::sin(a_heading), std::cos(a_heading), 0 };
			forward = forward - up * forward.Dot(up);
			forward = forward * (1.0 / forward.Length());
			const Vec3 right{ forward.y * up.z - forward.z * up.y, forward.z * up.x - forward.x * up.z, forward.x * up.y - forward.y * up.x };
			// The rotation still to go, in the drone's own frame
			const Vec3 bodyAxes[3] = { body.Rotate({ 1, 0, 0 }), body.Rotate({ 0, 1, 0 }), body.Rotate({ 0, 0, 1 }) };
			const Vec3 want[3] = { right, forward, up };
			Vec3 turn{};
			for (int i = 0; i < 3; ++i)
				turn += Vec3{ bodyAxes[i].y * want[i].z - bodyAxes[i].z * want[i].y, bodyAxes[i].z * want[i].x - bodyAxes[i].x * want[i].z,
							bodyAxes[i].x * want[i].y - bodyAxes[i].y * want[i].x } * 0.5;
			const Vec3 local = body.InverseRotate(turn);
			constexpr double kGain = 8.0 * 57.3;
			auto& r = g_radio.axes;
			r[0] = StickFor(kGain * local.y);          // roll right
			r[1] = StickFor(kGain * local.x);          // radio: stick forward (nose down) is negative
			r[3] = StickFor(-kGain * local.z);         // yaw right
			r[2] = std::clamp(push.Length() * 0.65 / 45.0, 0.0, 1.0) * 2 - 1;
		}
		static void Trigger(bool a_on) { g_radio.axes[5] = a_on ? 1.0 : -1.0; }
		static void HandsOff()
		{
			g_radio.axes[0] = g_radio.axes[1] = g_radio.axes[3] = 0;
			g_radio.axes[2] = -1;
		}
	};

	RE::SpellItem g_spells[3], g_fireStorm, g_iceSpike, g_flames, g_healing;
	RE::EffectSetting g_effects[3];
	RE::BGSProjectile g_projectile;
	RE::Effect g_effect[3];
	RE::BGSSoundDescriptorForm g_sound;
	RE::TESBoundObject g_portal;

	void NewGame(const NiPoint3& a_at, bool a_firstPerson, const Quirks& a_quirks = {}, bool a_inside = false)
	{
		drone::OnLoadStart();
		blaster::Forget();
		G = std::make_unique<Game>();
		G->Start(a_at, a_firstPerson, a_quirks, a_inside);
		G->quirks.ownPitchAndHeading = g_ownView;
		G->player.right = &g_spells[0];
		g_radio = {};
		g_lastReal = {};
		g_gauge = {};
		auto& c = GetConfig();
		c = {};
		c.calibrated = true;
		c.trigger = { SwitchSource::Kind::kAxis, 5, 1.0, -1.0 };
		RE::Projectile::launched.clear();
		RE::Projectile::alive = 0;
		RE::BSSoundHandle::playing = 0;
		RE::MagicCaster::casts.clear();
		RE::SendHUDMessage::shown.clear();
		RE::TESDataHandler::placed.clear();
		RE::TESDataHandler::slowModels = false;
		SKSE::log::lines.clear();
		for (int i = 0; i < 30; ++i)
			G->Frame();
	}

	bool Logged(const char* a_part)
	{
		return std::ranges::any_of(SKSE::log::lines, [&](const std::string& l) { return l.find(a_part) != std::string::npos; });
	}
	void ShowLog(int a_lines = 25)
	{
		const auto& l = SKSE::log::lines;
		for (std::size_t i = l.size() > static_cast<std::size_t>(a_lines) ? l.size() - a_lines : 0; i < l.size(); ++i)
			std::printf("        | %s\n", l[i].c_str());
	}

	// Runs frames until something is true. The time it took, or -1.
	double Until(double a_seconds, const std::function<bool()>& a_done, const std::function<void()>& a_each = {})
	{
		const double start = G->now;
		while (G->now - start < a_seconds) {
			if (a_done())
				return G->now - start;
			if (a_each)
				a_each();
			G->Frame();
		}
		return a_done() ? G->now - start : -1;
	}
	bool Over() { return !drone::IsActive(); }

	void Cast(Kind a_kind)
	{
		G->player.right = &g_spells[static_cast<int>(a_kind)];
		drone::RequestLaunch(a_kind);
		G->Frame();
	}

	float Apart(const NiPoint3& a, const NiPoint3& b) { return std::hypot(a.x - b.x, a.y - b.y); }

	// Everything that must be true once a flight is over.
	std::string Wrong(const NiPoint3& a_expected, bool a_firstPerson, float a_tolerance = 120.0f, float a_health = 100.0f, bool a_outranLoading = false)
	{
		auto& p = G->player;
		std::string wrong;
		const auto say = [&](bool a_bad, const std::string& a_what) {
			if (a_bad)
				wrong += (wrong.empty() ? "" : ", ") + a_what;
		};
		const int outside = G->outsideLoaded;
		G->quirks.playerUpdates = true;  // there's no gravity without it
		const double before = G->now;
		while (G->now - before < 5.0 && !p.dead)  // and stays true
			G->Frame();
		say(drone::IsActive(), "still active");
		say(p.dead, "the player died");
		say(p.values.health < a_health - 0.5f || p.values.health > a_health + 0.5f, "health " + std::to_string(p.values.health));
		say(Apart(p.data.location, a_expected) > a_tolerance, std::to_string(static_cast<int>(Apart(p.data.location, a_expected))) + " units from where they should be");
		say(std::fabs(p.data.location.z - G->Ground(p.data.location.x, p.data.location.y)) > 5.0f, "not on the ground");
		say(G->camera.currentState.get() != (a_firstPerson ? static_cast<RE::TESCameraState*>(&G->first) : &G->third), "wrong view");
		say(Game::Hidden(p.figure) != a_firstPerson || Game::Hidden(p.arms) == a_firstPerson, "wrong body showing");
		say(G->bothBodies > 0, "wrong body showing for " + std::to_string(G->bothBodies) + " frames");
		say(p.stats.byCharGenFlag.any(RE::PlayerCharacter::ByCharGenFlag::kDisableSaving), "saving still blocked");
		say(!p.parentCell || p.parentCell != G->CellOf(p.data.location), "in the wrong cell");
		say(p.parentCell && !p.parentCell->runtime.references.contains(&p), "not on their cell's list");
		for (const auto& [at, cell] : G->cells)
			say(cell && cell.get() != p.parentCell && cell->runtime.references.contains(&p), "still on another cell's list");
		say(G->robbed > 0 && !a_outranLoading, "an unloading cell took their cell away " + std::to_string(G->robbed) + " times");
		say(G->idleCamera, "the idle camera started");
		say(outside > 0 && !a_outranLoading, "updated " + std::to_string(outside) + " times in a cell that wasn't loaded");
		// One frame each time a cell lets go of them, until their next update
		say(G->leftBehind > 3, "in another cell than the drone for " + std::to_string(G->leftBehind) + " frames");
		G->leftBehind = G->outsideLoaded = G->robbed = 0;
		say(RE::Projectile::alive > 0 && G->player.right != &g_spells[2], "something is still being shot");
		say(RE::BSSoundHandle::playing > 0, "a sound is still playing");
		say(g_gauge.visible || g_gauge.veil, "the display is still on");
		return wrong;
	}

	// Up to a height above the ground, then along a heading.
	std::function<void()> Cruise(Pilot& a_pilot, double a_speed, double a_heading, double a_height)
	{
		return [&a_pilot, a_speed, a_heading, a_height]() {
			const auto at = view::Position();
			const double off = a_height - (at.z - G->Ground(at.x, at.y)) / 70.0;
			const double climb = std::clamp(off * 0.8, -8.0, 12.0);
			const double v = std::fabs(off) < a_height * 0.6 ? a_speed : 0.0;
			a_pilot.Fly({ std::sin(a_heading) * v, std::cos(a_heading) * v, climb }, a_heading);
		};
	}
	std::function<void()> Dive(Pilot& a_pilot, double a_heading)
	{
		return [&a_pilot, a_heading]() { a_pilot.Fly({ std::sin(a_heading) * 12, std::cos(a_heading) * 12, -14 }, a_heading); };
	}
	double Flown(const NiPoint3& a_from) { return Apart(view::Position(), a_from) / 70.0; }
}

// ---------------- the flights ----------------
int main(int argc, char** argv)
{
	bool verbose = false;
	for (int i = 1; i < argc; ++i) {
		verbose = verbose || !std::strcmp(argv[i], "-v");
		g_ownView = g_ownView || !std::strcmp(argv[i], "--own-view");
	}
	REL::functions[56227] = reinterpret_cast<std::uintptr_t>(&MoveToImpl);
	RE::VTABLE_PlayerCharacter[0].slots[0xAD] = reinterpret_cast<std::uintptr_t>(+[](RE::PlayerCharacter*, float dt) { G->UpdatePlayer(dt); });
	using Next = RE::BSTSmartPointer<RE::TESCameraState>;
	RE::VTABLE_FirstPersonState[0].slots[3] = reinterpret_cast<std::uintptr_t>(+[](RE::FirstPersonState*, Next&) { G->UpdateNormalView(true); });
	RE::VTABLE_ThirdPersonState[0].slots[3] = reinterpret_cast<std::uintptr_t>(+[](RE::ThirdPersonState*, Next&) { G->UpdateNormalView(false); });
	RE::VTABLE_FreeCameraState[0].slots[3] = reinterpret_cast<std::uintptr_t>(+[](RE::FreeCameraState*, Next&) { G->UpdateFreeView(); });
	RE::VTABLE_FreeCameraState[0].slots[4] = reinterpret_cast<std::uintptr_t>(+[](RE::FreeCameraState*, RE::NiQuaternion& q) { G->OwnRotation(q); });
	RE::VTABLE_FreeCameraState[0].slots[5] = reinterpret_cast<std::uintptr_t>(+[](RE::FreeCameraState* s, NiPoint3& p) { p = s->translation; });
	RE::VTABLE_MainMenu[0].slots[5] = reinterpret_cast<std::uintptr_t>(+[](RE::MainMenu*, float, std::uint32_t) {});
	RE::VTABLE_JournalMenu[0].slots[5] = reinterpret_cast<std::uintptr_t>(+[](RE::JournalMenu*, float, std::uint32_t) {});
	static int menusGot = 0;  // batches of input the game's own menus got
	RE::VTABLE_MenuControls[0].slots[1] = reinterpret_cast<std::uintptr_t>(+[](RE::BSTEventSink<RE::InputEvent*>*, RE::InputEvent* const*, RE::BSTEventSource<RE::InputEvent*>*) {
		++menusGot;
		return RE::BSEventNotifyControl::kContinue;
	});
	hooks::Install();

	const char* names[3] = { "FPV Teleport", "FPV Kamikaze", "FPV Blaster" };
	std::vector<RE::SpellItem*> own;
	for (int i = 0; i < 3; ++i) {
		g_spells[i].name = names[i];
		own.push_back(&g_spells[i]);
		g_effects[i].data.projectileBase = i < 2 ? &g_projectile : nullptr;
		g_effects[i].effectSounds = { { RE::MagicSystem::SoundID::kRelease, &g_sound }, { RE::MagicSystem::SoundID::kCastLoop, &g_sound } };
		g_effect[i].baseEffect = &g_effects[i];
	}
	g_fireStorm.name = "Fire Storm";
	g_iceSpike.name = "Ice Spike";
	g_iceSpike.effects = { &g_effect[0] };
	g_flames.name = "Flames";
	g_flames.effects = { &g_effect[1] };
	g_flames.casting = RE::MagicSystem::CastingType::kConcentration;
	g_healing.name = "Healing";
	g_healing.effects = { &g_effect[2] };
	g_healing.delivery = RE::MagicSystem::Delivery::kSelf;
	blaster::SetOwnSpells(own);
	blaster::SetFallback(&g_iceSpike);
	drone::SetPayload(&g_fireStorm);
	portal::SetEffect(&g_portal);

	const auto test = [&](const char* a_name, const std::function<std::string()>& a_run) {
		std::string wrong;
		try {
			wrong = a_run();
		} catch (const fake::Crash& e) {
			wrong = std::string("CRASH: ") + e.what();
		}
		const bool note = !wrong.empty() && wrong[0] == '(';
		CHECK(wrong.empty() || note, "%s%s%s", a_name, wrong.empty() ? "" : note ? " " : ": ", wrong.c_str());
		if ((!wrong.empty() && !note) || verbose)
			ShowLog(verbose ? 60 : 25);
	};
	const NiPoint3 home{ 700, 900, 0 };

	for (const bool firstPerson : { true, false }) {
		const std::string who = firstPerson ? " [first person]" : " [third person]";
		test(("Teleport across 5 km and into a hillside" + who).c_str(), [&]() -> std::string {
			NewGame(home, firstPerson);
			Pilot pilot;
			Cast(Kind::kTeleport);
			if (Until(400, [&] { return Over() || Flown(home) > 5000; }, Cruise(pilot, 28, 0.7, 40)) < 0 || Over())
				return "didn't get there";
			NiPoint3 last;
			const double cruise = pilot.fastest;
			Until(60, [&] { return Over() || !g_gauge.visible; }, [&] {
				last = view::Position();
				Dive(pilot, 0.7)();
			});
			const double t = Until(20, Over);
			if (t < 0)
				return "never landed";
			if (pilot.frozen || G->loadingScreens)
				return std::to_string(pilot.frozen) + " frozen frames, " + std::to_string(G->loadingScreens) + " loading screens";
			const auto wrong = Wrong(last, firstPerson);
			return !wrong.empty() ? wrong : std::format("(cruised at {:.0f} m/s, standing where it hit {:.2f} s later)", cruise, t);
		});
		for (const double meters : { 40.0, 150.0, 290.0 })
			test(std::format("Kamikaze into the ground at {:.0f} m{}", meters, who).c_str(), [&]() -> std::string {
				NewGame(home, firstPerson);
				Pilot pilot;
				Cast(Kind::kKamikaze);
				if (Until(100, [&] { return Flown(home) > meters - 15; }, Cruise(pilot, 20, 2.0, 15)) < 0)
					return "didn't get there";
				NiPoint3 last;
				Until(30, [&] { return !g_gauge.visible; }, [&] {
					last = view::Position();
					Dive(pilot, 2.0)();
				});
				const double t = Until(20, Over);
				if (RE::MagicCaster::casts.size() != 1 || RE::MagicCaster::casts[0].spell != &g_fireStorm)
					return "no Fire Storm";
				if (Apart(RE::MagicCaster::casts[0].at, last) > 150)
					return "Fire Storm in the wrong place";
				if (G->loadingScreens)
					return "a loading screen";
				const auto wrong = Wrong(home, firstPerson);
				return !wrong.empty() ? wrong : std::format("(back in control {:.2f} s after it struck)", t);
			});
		test(("Blaster: out of range at 300 m brings them home" + who).c_str(), [&]() -> std::string {
			NewGame(home, firstPerson);
			Pilot pilot;
			Cast(Kind::kBlaster);
			if (Until(100, [&] { return !g_gauge.visible; }, Cruise(pilot, 25, -1.0, 20)) < 0)
				return "never ended";
			const double t = Until(20, Over);
			const auto wrong = Wrong(home, firstPerson);
			return !wrong.empty() ? wrong : std::format("(back in {:.2f} s)", t);
		});
	}

	// ---------------- the summoning portal ----------------
	using Data = RE::TESDataHandler;
	const auto unseen = [] { return Game::Hidden(G->player.figure) && Game::Hidden(G->player.arms); };
	// A short hop, and down. Where it struck.
	const auto hop = [&](Pilot& a_pilot, Kind a_kind, double a_meters) {
		Cast(a_kind);
		const auto from = view::Position();
		Until(60, [&] { return Flown(from) > a_meters; }, Cruise(a_pilot, 15, 0.4, 15));
		NiPoint3 last;
		Until(30, [&] { return !g_gauge.visible; }, [&] {
			last = view::Position();
			Dive(a_pilot, 0.4)();
		});
		Until(20, Over);
		return last;
	};
	for (const bool firstPerson : { true, false })
		for (const bool slow : { false, true })
			test(std::format("Portal: opens where Teleport lands, and they step out of it [{} person{}]", firstPerson ? "first" : "third", slow ? ", slow to load" : "").c_str(), [&]() -> std::string {
				NewGame(home, firstPerson);
				Data::slowModels = slow;
				Pilot pilot;
				const auto last = hop(pilot, Kind::kTeleport, 60);
				if (Data::placed.size() != 1)
					return std::format("{} portals", Data::placed.size());
				const auto& door = *Data::placed[0];
				const auto stands = G->player.data.location;
				const float ahead = firstPerson ? 60.0f : 0.0f, heading = G->player.data.angle.z;
				const NiPoint3 there = stands + NiPoint3{ std::sin(heading), std::cos(heading), 0 } * ahead;
				if (Apart(door.data.location, there) > 5 || door.parentCell != G->player.parentCell)
					return "in the wrong place";
				if (g_gauge.veil || g_gauge.visible || drone::IsActive())
					return "they don't have control yet";
				G->Frame();
				if (!unseen())
					return "the body is there before the portal";
				const double t = Until(5, [&] { return !unseen(); });
				if (t < 0.5 || t > 1.3)
					return std::format("they appear after {:.2f} s", t);
				if (door.deleted)
					return "gone too soon";
				if (Until(12, [&] { return door.deleted && door.disabled; }) < 0)
					return "never cleared away";
				const auto wrong = Wrong(last, firstPerson);
				return !wrong.empty() ? wrong : std::format("(visible after {:.2f} s)", t);
			});
	test("Portal: one that clears itself away is left alone", [&]() -> std::string {
		NewGame(home, false);
		Pilot pilot;
		const auto last = hop(pilot, Kind::kTeleport, 60);
		Until(5, [] { return false; });
		Data::placed[0]->deleted = true;
		Until(6, [] { return false; });
		return Data::placed[0]->disabled ? "touched after it was gone" : Wrong(last, false);
	});
	test("Portal: casting again before they're out of it", [&]() -> std::string {
		for (const bool firstPerson : { true, false }) {
			NewGame(home, firstPerson);
			Pilot pilot, next;
			hop(pilot, Kind::kTeleport, 60);
			G->Frame();
			if (!unseen())
				return "not in it";
			const auto stands = G->player.data.location;
			Pilot::HandsOff();
			hop(next, Kind::kKamikaze, 60);
			if (const auto wrong = Wrong(stands, firstPerson); !wrong.empty())
				return wrong;
		}
		return "";
	});
	test("Portal: loading a save before they're out of it", [&]() -> std::string {
		for (const bool firstPerson : { true, false }) {
			NewGame(home, firstPerson);
			Pilot pilot;
			hop(pilot, Kind::kTeleport, 60);
			G->Frame();
			drone::OnLoadStart();
			Data::placed.clear();
			auto& p = G->player;
			Game::Hide(p.figure, firstPerson);  // the save brings new bodies
			Game::Hide(p.arms, !firstPerson);
			drone::OnLoadEnd();
			for (int i = 0; i < 700; ++i) {
				G->Frame();
				if (unseen())
					return "no body after loading";
			}
		}
		return "";
	});
	test("Portal: not for the Kamikaze or the Blaster, nor when it's switched off", [&]() -> std::string {
		for (const auto kind : { Kind::kKamikaze, Kind::kBlaster }) {
			NewGame(home, true);
			Pilot pilot;
			hop(pilot, kind, 60);
			if (!Data::placed.empty())
				return "a portal at home";
			if (const auto wrong = Wrong(home, true); !wrong.empty())
				return wrong;
		}
		NewGame(home, false);
		portal::SetEffect(nullptr);
		Pilot pilot;
		const auto last = hop(pilot, Kind::kTeleport, 60);
		G->Frame();
		const bool hidden = unseen();
		portal::SetEffect(&g_portal);
		return hidden || !Data::placed.empty() ? "a portal all the same" : Wrong(last, false);
	});

	// ---------------- the title screen ----------------
	test("Title screen: the logo shows over its list, and only there", [&]() -> std::string {
		RE::GFxMovieView movie;
		RE::MainMenu menu;
		menu.uiMovie = &movie;
		auto& ui = *RE::UI::GetSingleton();
		const auto shows = [&](const char* a_state) {
			movie.variables.clear();
			if (a_state)
				movie.variables["_root.MenuHolder.Menu_mc.strCurrentState"] = a_state;
			const int before = g_titles;
			reinterpret_cast<void (*)(RE::MainMenu*, float, std::uint32_t)>(RE::VTABLE_MainMenu[0].slots[5])(&menu, 0.016f, 0);
			return g_titles > before;
		};
		for (const auto on : { "Main", "PressStart" })
			if (!shows(on))
				return std::string("not on ") + on;
		for (const auto off : { "SaveLoad", "SaveLoadConfirm", "MainConfirm", "DLC", "DeleteSaveConfirm" })
			if (shows(off))
				return std::string("over ") + off;
		if (!shows(nullptr))
			return "not on a title screen without that variable";
		for (const auto other : { RE::MessageBoxMenu::MENU_NAME, RE::Console::MENU_NAME, RE::CreditsMenu::MENU_NAME, RE::MarketplaceMenu::MENU_NAME }) {
			ui.open = { other };
			if (shows("Main"))
				return "over another menu";
		}
		ui.open.clear();
		ui.loading = true;
		const bool loading = shows("Main");
		ui.loading = false;
		menu.uiMovie = nullptr;
		return loading ? "while loading" : !shows("Main") ? "not without a movie" : "";
	});

	// ---------------- the settings in the pause menu ----------------
	struct Buttons
	{
		using Device = RE::INPUT_DEVICE;
		RE::JournalMenu journal;
		// One frame of the pause menu with some input. True if the game's own menus got it.
		bool Send(RE::InputEvent* a_events)
		{
			const int before = menusGot;
			reinterpret_cast<RE::BSEventNotifyControl (*)(RE::BSTEventSink<RE::InputEvent*>*, RE::InputEvent* const*, RE::BSTEventSource<RE::InputEvent*>*)>(
				RE::VTABLE_MenuControls[0].slots[1])(nullptr, &a_events, nullptr);
			if (RE::UI::GetSingleton()->IsMenuOpen(RE::JournalMenu::MENU_NAME))
				reinterpret_cast<void (*)(RE::JournalMenu*, float, std::uint32_t)>(RE::VTABLE_JournalMenu[0].slots[5])(&journal, 0.016f, 0);
			return menusGot > before;
		}
		bool Button(Device a_device, std::uint32_t a_id, float a_value, float a_held)
		{
			RE::ButtonEvent e;
			e.device = a_device;
			e.idCode = a_id;
			e.value = a_value;
			e.heldDownSecs = a_held;
			return Send(&e);
		}
		// Down, held and up again. How many frames of it the game's menus got.
		int Press(std::uint32_t a_id, Device a_device = Device::kGamepad, float a_seconds = 0.1f)
		{
			int got = Button(a_device, a_id, 1, 0);
			for (float t = 1 / 60.0f; t < a_seconds; t += 1 / 60.0f)
				got += Button(a_device, a_id, 1, t);
			return got + Button(a_device, a_id, 0, a_seconds);
		}
		void Mouse(int a_x, int a_y)
		{
			RE::MouseMoveEvent e;
			e.device = Device::kMouse;
			e.type = RE::INPUT_EVENT_TYPE::kMouseMove;
			e.mouseInputX = a_x;
			e.mouseInputY = a_y;
			Send(&e);
		}
		void MouseTo(float a_x, float a_y) { Mouse(static_cast<int>(std::lround(a_x - g_settings.cursorX)), static_cast<int>(std::lround(a_y - g_settings.cursorY))); }
		void Pause(bool a_on)
		{
			auto& ui = *RE::UI::GetSingleton();
			ui.paused = a_on;
			a_on ? void(ui.open.insert(RE::JournalMenu::MENU_NAME)) : void(ui.open.erase(RE::JournalMenu::MENU_NAME));
			Send(nullptr);
		}
		// It opens where they left it the last time.
		void Page(int a_page)
		{
			while (g_settings.page != a_page)
				Press(0x200);
			while (g_settings.selected != 0)
				Press(1);
		}
		~Buttons()
		{
			Pause(false);
			g_ini.clear();
		}
	};
	constexpr std::uint32_t kUp = 1, kDown = 2, kRight = 8, kView = 0x20, kRB = 0x200, kA = 0x1000, kB = 0x2000, kX = 0x4000;
	test("Pause menu: View opens the settings, B closes them, and the game's menus notice nothing", [&]() -> std::string {
		NewGame(home, true);
		Buttons b;
		g_settingsShown = 0;
		b.Press(0x1E, RE::INPUT_DEVICE::kKeyboard);
		if (!b.Press(kView))
			return "kept the button outside the pause menu";
		if (g_settingsShown)
			return "drawn outside the pause menu";
		b.Pause(true);
		if (!g_settingsShown || g_settings.open || !g_settings.pad)
			return "doesn't say how to open it";
		if (!b.Press(kDown))
			return "the pause menu doesn't work any more";
		if (b.Press(kView))
			return "the pause menu got View";
		if (!g_settings.open || !g_settings.pad)
			return "didn't open";
		int got = b.Press(kDown) + b.Press(kRight) + b.Press(kRB) + b.Press(kA) + b.Press(kX) + b.Press(kUp);
		if (got)
			return "the pause menu got buttons meant for the settings";
		if (b.Press(kB))
			return "the pause menu got B: it would have closed";
		if (g_settings.open)
			return "didn't close";
		if (!b.Press(kB))
			return "keeps B for itself afterwards";
		return "";
	});
	test("Settings: a change counts at once, is saved when they leave, and reaches a flight that waits", [&]() -> std::string {
		NewGame(home, true);
		Pilot pilot;
		Cast(Kind::kTeleport);
		Until(100, [&] { return Flown(home) > 60; }, Cruise(pilot, 15, 0.3, 30));
		{
			Buttons b;
			b.Pause(true);
			b.Press(kView);
			b.Page(1);  // camera angle
			b.Press(kRight);
			if (GetConfig().flight.cameraUptiltDeg != 26)
				return "the camera angle is " + std::to_string(GetConfig().flight.cameraUptiltDeg);
			RE::sounds.clear();
			b.Press(kRight, RE::INPUT_DEVICE::kGamepad, 1.0f);
			if (RE::sounds.size() != 1)
				return "a click for every degree";
			const double angle = GetConfig().flight.cameraUptiltDeg;
			if (angle < 34 || angle > 45)
				return "a second to the right went to " + std::to_string(angle);
			b.Press(kDown);  // field of view
			b.Press(kRight, RE::INPUT_DEVICE::kGamepad, 1.2f);
			if (!g_ini.empty())
				return "saved with every step";
			b.Press(kB);
			if (g_ini.size() != 2 || g_ini["CameraUptiltDeg"] != std::to_string(static_cast<int>(angle)) || g_ini["FieldOfView"] != std::to_string(static_cast<int>(GetConfig().fieldOfView)))
				return "saved " + std::to_string(g_ini.size()) + " lines";
			b.Pause(false);
		}
		const auto before = view::Position();
		Pilot::HandsOff();
		Until(0.2, [] { return false; });
		if (G->camera.data2.worldFOV != static_cast<float>(GetConfig().fieldOfView))
			return "the picture is " + std::to_string(G->camera.data2.worldFOV) + " wide";
		if (Apart(before, view::Position()) > 1000 || pilot.frozen)
			return "the flight jumped";
		Pilot::Trigger(true);
		const auto at = view::Position();
		Until(30, Over);
		GetConfig() = Config{};
		if (G->camera.data2.worldFOV != 70)
			return "the game's own field of view didn't come back";
		return Wrong(at, true, 200);
	});
	test("Settings: keyboard, stick and mouse", [&]() -> std::string {
		NewGame(home, true);
		Buttons b;
		using D = RE::INPUT_DEVICE;
		b.Pause(true);
		b.Press(0x42, D::kKeyboard);
		if (!g_settings.open || g_settings.pad)
			return "F8 didn't open it with the keyboard's buttons";
		b.Page(0);
		b.Press(0xD0, D::kKeyboard);
		b.Press(0xCD, D::kKeyboard);
		if (std::fabs(GetConfig().flight.roll.rcRate - 1.01) > 1e-6)
			return "the arrow keys don't change it";
		b.Press(0x13, D::kKeyboard);
		if (GetConfig().flight.roll.rcRate != 1.0)
			return "R doesn't reset it";
		// The stick: once at first, then again and again, until it's let go
		RE::ThumbstickEvent stick;
		stick.device = D::kGamepad;
		stick.type = RE::INPUT_EVENT_TYPE::kThumbstick;
		stick.idCode = 0x0B;
		stick.yValue = -1;
		b.Send(&stick);
		if (g_settings.selected != 2)
			return "the stick moved to row " + std::to_string(g_settings.selected);
		const double from = G->now;
		while (G->now - from < 0.8) {
			G->Frame();
			RE::UI::GetSingleton()->paused = true;
			b.Send(&stick);
		}
		if (g_settings.selected < 5)
			return "holding it doesn't go on";
		stick.yValue = 0.1f;
		b.Send(&stick);
		// The mouse
		b.Mouse(1, 1);
		if (!g_settings.cursor)
			return "no mouse";
		auto place = settings::Place(g_settings, 1280, 800);
		b.MouseTo(place.bar[3].x + place.bar[3].w * 0.5f, place.bar[3].y + 5);
		if (g_settings.selected != 3)
			return "pointing doesn't choose";
		b.Button(D::kMouse, 0, 1, 0);
		if (std::fabs(GetConfig().flight.roll.expo - 0.5) > 0.02)
			return "a click on the bar gives " + std::to_string(GetConfig().flight.roll.expo);
		b.Mouse(30, 60);
		b.Button(D::kMouse, 0, 1, 0.1f);
		if (GetConfig().flight.roll.expo < 0.55 || g_settings.selected != 3)
			return "it can't be dragged";
		b.Button(D::kMouse, 0, 0, 0.2f);
		b.MouseTo(place.tab[4].x + 20, place.tab[4].y + 10);
		b.Button(D::kMouse, 0, 1, 0);
		b.Button(D::kMouse, 0, 0, 0.1f);
		if (g_settings.page != 4)
			return "a click on Spells goes to page " + std::to_string(g_settings.page);
		b.Press(0x01, D::kKeyboard);
		if (g_settings.open)
			return "Escape doesn't close it";
		GetConfig() = Config{};
		return g_ini.contains("RollExpo") ? "" : "not saved";
	});
	test("Settings: the pause menu closes underneath, or the console opens on top", [&]() -> std::string {
		NewGame(home, true);
		Buttons b;
		b.Pause(true);
		b.Press(kView);
		b.Page(0);
		b.Press(kDown);
		b.Press(kRight);
		auto& ui = *RE::UI::GetSingleton();
		ui.open.insert(RE::Console::MENU_NAME);
		g_settingsShown = 0;
		if (!b.Press(kB))
			return "the console doesn't get its buttons";
		if (g_settingsShown)
			return "drawn over the console";
		ui.open.erase(RE::Console::MENU_NAME);
		b.Pause(false);
		if (!g_ini.contains("RollRcRate"))
			return "the change wasn't saved";
		b.Pause(true);
		GetConfig() = Config{};
		return g_settings.open ? "still open the next time" : "";
	});
	test("Settings: calibrate again, and the portal switched off", [&]() -> std::string {
		NewGame(home, true);
		{
			Buttons b;
			b.Pause(true);
			b.Press(kView);
			b.Page(3);
			if (g_settings.radio.empty() || g_settings.panel != settings::Panel::kRadio)
				return "the radio doesn't show";
			b.Press(kA);
			if (!GetConfig().calibrate)
				return "not set to calibrate";
			b.Press(kA);
			b.Page(4);
			while (g_settings.rows[static_cast<std::size_t>(g_settings.selected)].name != "Portal when you land")
				b.Press(kDown);
			b.Press(kA);
		}
		if (GetConfig().calibrate || GetConfig().landingEffect != "none")
			return "the switches don't switch";
		using Data = RE::TESDataHandler;
		Data::placed.clear();
		Pilot pilot;
		Cast(Kind::kTeleport);
		Until(100, [&] { return Flown(home) > 60; }, Cruise(pilot, 15, 0.3, 30));
		Pilot::Trigger(true);
		const auto at = view::Position();
		Until(30, Over);
		GetConfig() = Config{};
		return !Data::placed.empty() ? "a portal all the same" : Wrong(at, true, 200);
	});

	test("Kamikaze: the trigger sets it off in the air", [&]() -> std::string {
		NewGame(home, true);
		Pilot pilot;
		Cast(Kind::kKamikaze);
		Until(100, [&] { return Flown(home) > 80; }, Cruise(pilot, 20, 0.3, 25));
		const auto at = view::Position();
		Pilot::Trigger(true);
		const double t = Until(20, Over);
		if (RE::MagicCaster::casts.size() != 1 || Apart(RE::MagicCaster::casts[0].at, at) > 150)
			return "no Fire Storm where it was";
		return t > 1.6 ? std::format("took {:.2f} s", t) : Wrong(home, true);
	});
	test("Kamikaze: goes off by itself past 300 m", [&]() -> std::string {
		NewGame(home, true);
		Pilot pilot;
		Cast(Kind::kKamikaze);
		Until(100, [&] { return !g_gauge.visible; }, Cruise(pilot, 25, 0.3, 25));
		const double range = Flown(home);
		Until(20, Over);
		return RE::MagicCaster::casts.size() != 1 ? "no Fire Storm" : range < 280 || range > 310 ? std::format("at {:.0f} m", range) : Wrong(home, true);
	});
	test("Kamikaze: a trigger left on doesn't blow up the caster", [&]() -> std::string {
		NewGame(home, true);
		Pilot pilot;
		Pilot::Trigger(true);
		Cast(Kind::kKamikaze);
		bool told = false;
		Until(3, [] { return false; }, [&] {
			Cruise(pilot, 10, 0.3, 25)();
			told = told || g_gauge.prompt.find("Flip it off") != std::string::npos;
		});
		if (!drone::IsActive() || !RE::MagicCaster::casts.empty())
			return "it went off";
		if (!told)
			return "didn't say why";
		Pilot::Trigger(false);
		Until(0.2, [] { return false; }, Cruise(pilot, 10, 0.3, 25));
		Pilot::Trigger(true);
		Until(20, Over);
		return RE::MagicCaster::casts.size() == 1 ? Wrong(home, true) : "didn't go off once armed";
	});
	test("The radio takes 3 s to say anything: nothing happens until it does", [&]() -> std::string {
		NewGame(home, true);
		g_radio.sending = false;
		Pilot::Trigger(true);
		Pilot pilot;
		Cast(Kind::kKamikaze);
		const auto at = view::Position();
		bool told = false;
		Until(3, [] { return false; }, [&] { told = told || g_gauge.prompt.find("Waiting for your radio") != std::string::npos; });
		if (Apart(view::Position(), at) > 1 || std::fabs(view::Position().z - at.z) > 1 || !told || !drone::IsActive())
			return "it moved, ended, or didn't say what it's waiting for";
		g_radio.sending = true;
		Until(2, [] { return false; }, Cruise(pilot, 10, 0.3, 25));
		if (!RE::MagicCaster::casts.empty())
			return "it went off";
		Pilot::HandsOff();
		Until(30, Over);
		return Wrong(home, true);
	});
	test("A radio that never says anything gives up by itself", [&]() -> std::string {
		NewGame(home, true);
		g_radio.sending = false;
		Cast(Kind::kBlaster);
		return Until(30, Over) < 0 ? "still waiting" : Wrong(home, true);
	});
	test("No radio: no flight", [&]() -> std::string {
		NewGame(home, true);
		g_radio.connected = false;
		Cast(Kind::kTeleport);
		return drone::IsActive() ? "it flew" : RE::SendHUDMessage::shown.empty() ? "didn't say so" : Wrong(home, true);
	});
	test("The radio drops out mid-flight: it falls, and they land there", [&]() -> std::string {
		NewGame(home, true);
		Pilot pilot;
		Cast(Kind::kTeleport);
		Until(100, [&] { return Flown(home) > 200; }, Cruise(pilot, 20, 0.3, 25));
		g_radio.connected = false;
		bool told = false;
		NiPoint3 last;
		const double t = Until(30, Over, [&] {
			told = told || g_gauge.prompt == "Radio signal lost";
			last = g_gauge.visible ? view::Position() : last;
		});
		return t < 0 ? "never ended" : !told ? "didn't say so" : Wrong(last, true);
	});
	test("The Steam overlay opens for 5 s mid-flight: it keeps flying", [&]() -> std::string {
		NewGame(home, true);
		Pilot pilot;
		Cast(Kind::kTeleport);
		Until(100, [&] { return Flown(home) > 100; }, Cruise(pilot, 10, 0.3, 80));
		g_radio.sending = false;
		Until(3, [] { return false; });
		g_radio.sending = true;
		if (Over())
			return "it ended";
		Until(5, [] { return false; }, Cruise(pilot, 10, 0.3, 60));
		if (Over())
			return "couldn't carry on";
		Pilot::Trigger(true);
		const auto at = view::Position();
		Until(30, Over);
		return Wrong(at, true, 150);
	});

	for (const auto spell : { &g_iceSpike, &g_flames, &g_healing })
		test(std::format("Blaster with {} in the other hand", spell->name).c_str(), [&]() -> std::string {
			NewGame(home, true);
			G->player.left = spell;
			Pilot pilot;
			Cast(Kind::kBlaster);
			Until(100, [&] { return Flown(home) > 60; }, Cruise(pilot, 15, 1.2, 20));
			Pilot::Trigger(true);
			Until(2, [] { return false; }, Cruise(pilot, 15, 1.2, 20));
			const auto shots = RE::Projectile::launched;
			const auto expected = spell == &g_healing ? static_cast<RE::MagicItem*>(&g_iceSpike) : spell;
			if (shots.size() < (spell == &g_flames ? 15u : 7u) || shots.size() > (spell == &g_flames ? 21u : 9u) || shots.back().spell != expected)
				return std::format("{} shots of {}", shots.size(), shots.empty() ? "nothing" : shots.back().spell->GetName());
			const auto f = Quat{ view::Rotation().w, view::Rotation().x, view::Rotation().y, view::Rotation().z }.Rotate({ 0, 1, 0 });
			if (std::fabs(shots.back().angleZ - std::atan2(f.x, f.y)) > 0.1 || std::fabs(shots.back().angleX + std::asin(f.z)) > 0.1)
				return "not where the drone looks";
			if (shots.back().parentCell != G->CellOf(shots.back().origin))
				return "in the wrong cell";
			if (spell == &g_flames && (RE::Projectile::alive != 1 || RE::BSSoundHandle::playing < 1))
				return "the stream isn't one stream with a sound";
			Pilot::Trigger(false);
			RE::BSSoundHandle::playing = spell == &g_flames ? RE::BSSoundHandle::playing : 0;
			Until(0.5, [] { return false; }, Cruise(pilot, 15, 1.2, 20));
			if (spell == &g_flames && (RE::Projectile::alive != 0 || RE::BSSoundHandle::playing != 0))
				return "the stream doesn't stop";
			Pilot::HandsOff();
			Until(30, Over);
			RE::Projectile::alive = 0;
			return Wrong(home, true);
		});

	test("Creatures: past a follower next to the caster, but not through a bandit", [&]() -> std::string {
		NewGame(home, true);
		G->AddCreature({ home.x, home.y + 90, G->Ground(home.x, home.y + 90) }, "Follower");
		auto bandit = G->AddCreature({ home.x, home.y + 3500, 0 }, "Bandit");
		bandit->data.location.z = G->Ground(home.x, home.y + 3500);
		Pilot pilot;
		Cast(Kind::kKamikaze);
		Until(30, [&] { return !g_gauge.visible; }, [&] {
			const auto at = view::Position();
			const double height = (at.z - G->Ground(at.x, at.y)) / 70.0;
			pilot.Fly({ -(at.x - home.x) / 70.0, 8, (1.0 - height) * 2 }, 0);
		});
		Until(20, Over);
		if (RE::MagicCaster::casts.size() != 1)
			return "no Fire Storm";
		const auto off = Apart(RE::MagicCaster::casts[0].at, bandit->data.location);
		return off > 120 ? std::format("{:.0f} units from the bandit", off) : Wrong(home, true);
	});
	test("Walls stop it; invisible walls and trigger boxes don't", [&]() -> std::string {
		NewGame(home, true);
		const float z = G->Ground(home.x, home.y + 2000);
		G->boxes.push_back({ { home.x - 900, home.y + 1500, z - 500 }, { home.x + 900, home.y + 1510, z + 3000 }, RE::COL_LAYER::kStatic, true });
		G->boxes.push_back({ { home.x - 900, home.y + 1800, z - 500 }, { home.x + 900, home.y + 1900, z + 3000 }, RE::COL_LAYER::kTrigger });
		G->boxes.push_back({ { home.x - 900, home.y + 3000, z - 500 }, { home.x + 900, home.y + 3010, z + 3000 } });
		Pilot pilot;
		Cast(Kind::kTeleport);
		Until(30, Over, Cruise(pilot, 40, 0, 8));
		return Wrong({ home.x, home.y + 2950, 0 }, true);
	});
	test("Cast with their nose against a wall: it starts on their side of it", [&]() -> std::string {
		NewGame(home, true);
		const float z = G->Ground(home.x, home.y);
		G->boxes.push_back({ { home.x - 900, home.y + 40, z - 500 }, { home.x + 900, home.y + 60, z + 3000 } });
		Cast(Kind::kBlaster);
		const float y = view::Position().y;
		Until(20, Over);
		return y > home.y + 40 ? "it started inside or behind the wall" : Wrong(home, true);
	});
	test("Trigger in the air over ground that hasn't loaded yet", [&]() -> std::string {
		Quirks q;
		q.load = 10.0;
		NewGame(home, true, q);
		Pilot pilot;
		Cast(Kind::kTeleport);
		const double t = Until(100, [&] { return Over() || (Flown(home) > 100 && !G->Loaded(view::Position())); }, Cruise(pilot, 45, 0.7, 60));
		if (t < 0 || Over())
			return "didn't outrun it";
		const auto at = view::Position();
		Pilot::Trigger(true);
		const double landed = Until(30, Over);
		return landed < 0 ? "never landed" : Wrong(at, true, 200, 100, true);
	});
	test("Loading freezes for 15 s: the drone doesn't", [&]() -> std::string {
		NewGame(home, true);
		Pilot pilot;
		Cast(Kind::kTeleport);
		Until(100, [&] { return Flown(home) > 300; }, Cruise(pilot, 28, 0.7, 60));
		G->quirks.load = 15;
		int uncovered = 0;
		Until(15, [] { return false; }, [&] {
			uncovered += !G->Loaded(view::Position());
			Cruise(pilot, 28, 0.7, 60)();
		});
		G->quirks.load = 0.4;
		if (pilot.frozen)
			return "it did";
		if (uncovered < 60)
			return "the test no longer covers this";
		Until(20, [&] { return Over() || G->Loaded(view::Position()); }, Cruise(pilot, 28, 0.7, 60));
		NiPoint3 last = view::Position();
		Until(60, Over, [&] {
			last = g_gauge.visible ? view::Position() : last;
			Dive(pilot, 0.7)();
		});
		return Wrong(last, true, 200, 100, true);
	});
	test("A kill camera cuts in: the flight goes on", [&]() -> std::string {
		NewGame(home, true);
		Pilot pilot;
		Cast(Kind::kBlaster);
		Until(100, [&] { return Flown(home) > 50; }, Cruise(pilot, 15, 1.2, 20));
		int away = 0;
		for (int i = 0; i < 90; ++i) {
			if (i % 30 == 0)
				G->camera.currentState = &G->vats;
			Cruise(pilot, 15, 1.2, 20)();
			G->Frame();
			away += !G->InFree();
		}
		if (away > 3 || pilot.frozen)
			return std::format("{} frames elsewhere, {} frozen", away, pilot.frozen);
		Pilot::HandsOff();
		Until(30, Over);
		return Wrong(home, true);
	});
	test("Menu open for 10 s mid-flight: it carries on from the same place", [&]() -> std::string {
		NewGame(home, true);
		Pilot pilot;
		Cast(Kind::kTeleport);
		Until(100, [&] { return Flown(home) > 100; }, Cruise(pilot, 20, 0.3, 30));
		const auto at = view::Position();
		RE::UI::GetSingleton()->paused = true;
		Until(10, [] { return false; });
		RE::UI::GetSingleton()->paused = false;
		pilot = {};
		G->Frame();
		G->Frame();
		if (Apart(view::Position(), at) > 120)
			return "it jumped";
		Until(2, [] { return false; }, Cruise(pilot, 20, 0.3, 30));
		Pilot::Trigger(true);
		const auto end = view::Position();
		Until(30, Over);
		return Wrong(end, true, 150);
	});
	for (const bool hidden : { true, false })
		test(hidden ? "A game that doesn't tell the mod about the normal views: casting still works" :
					  "A game that updates the player on another thread: nothing is moved from there",
			[&]() -> std::string {
				Quirks q;
				q.hiddenViews = hidden;
				q.gameThread = hidden ? 7 : 1;  // not the one the mod has seen the camera on before
				q.playerThread = 7;
				NewGame(home, true, q);
				for (int n = 0; n < 3; ++n) {
					Until(n == 0 ? 1.5 : n * 0.6, [] { return false; });
					Pilot::Trigger(false);
					Pilot pilot;
					Cast(Kind::kKamikaze);
					G->Frame();
					if (!drone::IsActive())
						return std::format("cast {} did nothing", n + 1);
					Until(100, [&] { return Flown(home) > 60; }, Cruise(pilot, 20, 0.3, 30));
					Pilot::Trigger(true);
					Until(20, Over);
				}
				return RE::MagicCaster::casts.size() == 3 ? Wrong(home, true) : "not every flight went off";
			});
	test("Fast travel mid-flight: the flight is dropped and they stay where they went", [&]() -> std::string {
		NewGame(home, true);
		Pilot pilot;
		Cast(Kind::kTeleport);
		Until(100, [&] { return Flown(home) > 400; }, Cruise(pilot, 28, 0.3, 30));
		const NiPoint3 there{ 300000, -120000, 0 };
		MoveToImpl(&G->player, {}, nullptr, &G->space, { there.x, there.y, G->Ground(there.x, there.y) }, {});
		return Until(10, Over) < 0 ? "still flying" : Wrong(there, true);
	});
	test("Through a door right after landing: nothing pulls them back", [&]() -> std::string {
		NewGame(home, true);
		Pilot pilot;
		Cast(Kind::kTeleport);
		Until(100, [&] { return Flown(home) > 100; }, Cruise(pilot, 28, 0.3, 30));
		Pilot::Trigger(true);
		Until(30, Over);
		const NiPoint3 there{ -90000, 40000, 0 };
		MoveToImpl(&G->player, {}, nullptr, &G->space, { there.x, there.y, G->Ground(there.x, there.y) }, {});
		return Wrong(there, true);
	});
	test("The game puts them back at the start after landing: they're sent on again", [&]() -> std::string {
		NewGame(home, true);
		Pilot pilot;
		Cast(Kind::kTeleport);
		Until(100, [&] { return Flown(home) > 100; }, Cruise(pilot, 28, 0.3, 30));
		Pilot::Trigger(true);
		const auto at = view::Position();
		Until(30, Over);
		Until(0.5, [] { return false; });
		G->player.data.location = { home.x, home.y, G->Ground(home.x, home.y) };
		Until(2, [] { return false; });
		return Wrong(at, true, 150);
	});
	test("A save loads mid-flight: a normal player in a normal view", [&]() -> std::string {
		NewGame(home, true);
		Pilot pilot;
		Cast(Kind::kKamikaze);
		Until(100, [&] { return Flown(home) > 100; }, Cruise(pilot, 20, 0.3, 30));
		drone::OnLoadStart();
		if (G->player.stats.byCharGenFlag.any(RE::PlayerCharacter::ByCharGenFlag::kDisableSaving))
			return "saving still blocked";
		const NiPoint3 there{ -50000, 9000, 0 };
		RE::UI::GetSingleton()->paused = RE::UI::GetSingleton()->loading = true;
		G->loadingFor = 3;
		G->arriving = NiPoint3{ there.x, there.y, G->Ground(there.x, there.y) };
		G->quirks.moveResetsCamera = false;
		Until(4, [] { return !RE::UI::GetSingleton()->loading; });
		drone::OnLoadEnd();
		Until(1, [] { return false; });
		return Wrong(there, true);
	});
	test("A save loads while the Blaster's flames are on: their sound doesn't stay", [&]() -> std::string {
		NewGame(home, true);
		G->player.left = &g_flames;
		Pilot pilot;
		Cast(Kind::kBlaster);
		Until(5, [] { return false; }, Cruise(pilot, 10, 0.3, 30));
		Pilot::Trigger(true);
		Until(1, [] { return false; }, Cruise(pilot, 10, 0.3, 30));
		if (RE::BSSoundHandle::playing < 1)
			return "no sound to begin with";
		RE::BSSoundHandle::playing = 1;
		drone::OnLoadStart();
		return RE::BSSoundHandle::playing > 0 ? "it does" : "";
	});
	test("They die mid-flight: the game gets its camera back", [&]() -> std::string {
		NewGame(home, true);
		Pilot pilot;
		Cast(Kind::kKamikaze);
		Until(100, [&] { return Flown(home) > 100; }, Cruise(pilot, 20, 0.3, 30));
		G->player.dead = true;
		Until(2, [] { return false; });
		return drone::IsActive() || G->InFree() ? "still flying" : "";
	});
	test("On a horse: no flight", [&]() -> std::string {
		NewGame(home, true);
		G->camera.currentState = &G->horse;
		Cast(Kind::kTeleport);
		return drone::IsActive() ? "it flew" : "";
	});
	test("The camera refuses: no flight, nothing left behind", [&]() -> std::string {
		NewGame(home, true);
		G->camera.refuseFree = true;
		Cast(Kind::kTeleport);
		return Wrong(home, true);
	});
	test("Cast again during a flight and during a landing: ignored", [&]() -> std::string {
		NewGame(home, true);
		Pilot pilot;
		Cast(Kind::kKamikaze);
		Until(100, [&] { return Flown(home) > 60; }, Cruise(pilot, 20, 0.3, 30));
		Cast(Kind::kTeleport);
		Pilot::Trigger(true);
		G->Frame();
		Cast(Kind::kBlaster);
		Until(20, Over);
		return RE::MagicCaster::casts.size() == 1 ? Wrong(home, true) : "it changed the flight";
	});
	test("Indoors: Teleport lands in the same room, Kamikaze goes home", [&]() -> std::string {
		NewGame({ 100, 200, 0 }, true, {}, true);
		G->boxes.push_back({ { -2000, 1500, 0 }, { 2000, 1520, 1000 } });
		G->boxes.push_back({ { -2000, -1520, 0 }, { 2000, -1500, 1000 } });
		Pilot pilot;
		Cast(Kind::kTeleport);
		Until(30, Over, Cruise(pilot, 8, 0, 4));
		auto wrong = Wrong({ 100, 1450, 0 }, true);
		if (!wrong.empty() || G->moves)
			return wrong + (G->moves ? " moved between cells indoors" : "");
		Cast(Kind::kKamikaze);
		pilot = {};
		Until(30, Over, Cruise(pilot, 8, 3.1, 4));
		return Wrong({ 100, 1450, 0 }, true, 200);
	});
	test("Hit while flying: they come back as healthy as they left, not healthier", [&]() -> std::string {
		NewGame(home, true);
		G->player.values.health = 60;
		Pilot pilot;
		Cast(Kind::kBlaster);
		Until(100, [&] { return Flown(home) > 100; }, [&] {
			G->player.values.health -= 0.5f;
			Cruise(pilot, 20, 0.3, 30)();
		});
		Pilot::HandsOff();
		Until(30, Over);
		return Wrong(home, true, 120, 60);
	});
	test("Coming off the first cell's list fails, and that cell is thrown out minutes later: no crash", [&]() -> std::string {
		Quirks q;
		q.clearWhenLeaving = false;
		const struct Unstick
		{
			~Unstick() { RE::TESObjectCELL::RUNTIME_DATA::List::stuck = false; }
		} unstick;
		NewGame(home, true, q);
		RE::TESObjectCELL::RUNTIME_DATA::List::stuck = true;
		Pilot pilot;
		Cast(Kind::kTeleport);
		Until(400, [&] { return Flown(home) > 260; }, Cruise(pilot, 28, 0.7, 40));
		Pilot::Trigger(true);
		Until(30, Over);
		auto at = G->player.data.location;
		// Then they walk on for 10 minutes
		for (int i = 0; i < 36000; ++i) {
			at.x += 9.0f;
			at.z = G->Ground(at.x, at.y);
			G->player.data.location = at;
			if (auto cell = G->cells.find({ Index(at.x), Index(at.y) }); cell != G->cells.end() && cell->second->IsAttached() && G->player.parentCell != cell->second.get() && G->player.parentCell)
				G->Register(cell->second.get());
			G->camera.data2.idleTimer = 0;
			G->Frame();
		}
		return Logged("was cleared") ? Wrong(at, true) : "the test no longer covers this";
	});
	test("A long flight without touching the Deck: the idle camera stays away", [&]() -> std::string {
		NewGame(home, true);
		Pilot pilot;
		Cast(Kind::kTeleport);
		Until(180, [] { return false; }, Cruise(pilot, 12, 0.7, 40));
		Pilot::Trigger(true);
		const auto at = view::Position();
		Until(30, Over);
		return Wrong(at, true, 150);
	});
	test("First cast ever: the wizard runs, then they fly", [&]() -> std::string {
		NewGame(home, true);
		auto& c = GetConfig();
		c = {};
		Cast(Kind::kTeleport);
		const auto at = view::Position();
		std::string seen;
		double since = 0;
		Until(60, [] { return GetConfig().calibrated; }, [&] {
			since = g_gauge.prompt == seen ? since + 1.0 / 60 : 0;
			seen = g_gauge.prompt;
			if (since < 0.4)
				return;
			const auto has = [&](const char* p) { return seen.find(p) != std::string::npos; };
			auto& a = g_radio.axes;
			if (has("THROTTLE: push"))
				a[2] = 1;
			else if (has("THROTTLE back DOWN"))
				a[2] = -1;
			else if (has("YAW"))
				a[3] = 1;
			else if (has("PITCH"))
				a[1] = -1;
			else if (has("ROLL"))
				a[0] = 1;
			else if (has("CENTER"))
				a[0] = a[1] = a[3] = 0;
			else if (has("TRIGGER switch ON"))
				a[5] = 1;
			else if (has("back OFF"))
				a[5] = -1;
		});
		if (!c.calibrated || Apart(view::Position(), at) > 1)
			return "it didn't finish, or the drone moved meanwhile";
		Pilot pilot;
		if (Until(60, [&] { return Over() || Flown(home) > 100; }, Cruise(pilot, 20, 0.3, 30)) < 0 || Over())
			return "couldn't fly on the result";
		Pilot::Trigger(true);
		const auto end = view::Position();
		Until(30, Over);
		return Wrong(end, true, 150);
	});
	test("The picture leans with the drone", [&]() -> std::string {
		NewGame(home, true);
		Pilot pilot;
		Cast(Kind::kTeleport);
		Until(20, [&] { return Flown(home) > 60; }, Cruise(pilot, 15, 0.3, 40));
		double worst = 0, lean = 0;
		for (int i = 0; i < 120; ++i) {
			pilot.Fly({ 14, 4, 0 }, 0.3);  // sideways: has to lean
			G->Frame();
			const auto want = view::Rotation().Matrix();
			lean = std::max(lean, static_cast<double>(std::fabs(want.entry[2][0])));
			for (int r = 0; r < 3; ++r)
				for (int c = 0; c < 3; ++c)
					worst = std::max(worst, static_cast<double>(std::fabs(G->root.world.rotate.entry[r][c] - want.entry[r][c])));
		}
		Pilot::HandsOff();
		Until(30, Over);
		return lean < 0.2 || worst > 0.02 ? std::format("off by {:.2f} at a lean of {:.2f}", worst, lean) : "";
	});
	test("Frame times that wobble by 1.5 ms: the picture moves evenly", [&]() -> std::string {
		Quirks q;
		q.jitter = 1.5;
		NewGame(home, true, q);
		Pilot pilot;
		Cast(Kind::kTeleport);
		Until(100, [&] { return Flown(home) > 150; }, Cruise(pilot, 28, 0.7, 60));
		// Per picture shown, however long the game thought it took
		double most = 0, least = 1e9;
		NiPoint3 last = view::Position();
		for (int i = 0; i < 240; ++i) {
			pilot.velocity = { std::sin(0.7) * 28, std::cos(0.7) * 28, 0 };
			g_radio.axes[0] = g_radio.axes[1] = g_radio.axes[3] = 0;
			G->Frame();
			const double step = (view::Position() - last).Length() / 70.0;
			last = view::Position();
			if (i > 5 && !Over()) {
				most = std::max(most, step);
				least = std::min(least, step);
			}
		}
		const double unevenness = (most - least) / (most + least);
		Pilot::HandsOff();
		Until(60, Over);
		return std::format("({:.0f}% at most over 4 s of coasting)", unevenness * 100);
	});

	// The same flights on versions of the game that behave differently where I can't be sure.
	{
		std::mt19937 rng(20261223);
		const auto roll = [&](double lo, double hi) { return std::uniform_real_distribution<double>(lo, hi)(rng); };
		int bad = 0, flights = 0;
		double slowest = 0;
		std::string worst;
		for (int i = 0; i < 400 && bad < 4; ++i) {
			Quirks q;
			q.load = roll(0.05, 1.5);
			q.perCell = roll(0.0, 0.04);
			q.clearWhenLeaving = rng() % 2;
			q.moveResetsCamera = rng() % 2;
			q.framesWithoutBody = rng() % 3 ? 0 : static_cast<int>(rng() % 20);
			q.playerUpdates = rng() % 8 != 0;
			q.cameraFirst = rng() % 2;
			q.hiddenViews = q.playerUpdates && rng() % 8 == 0;
			q.playerThread = !q.hiddenViews && rng() % 8 == 0 ? 2 : 1;
			q.fps = roll(24, 95);
			q.jitter = rng() % 2 ? roll(0, 2.5) : 0;
			const bool firstPerson = rng() % 2;
			const NiPoint3 start{ static_cast<float>(roll(-60000, 60000)), static_cast<float>(roll(-60000, 60000)), 0 };
			std::string wrong;
			std::string story;
			try {
				NewGame(start, firstPerson, q);
				NiPoint3 stands = G->player.data.location;
				for (int n = 0; n < 3 && wrong.empty(); ++n) {
					++flights;
					const auto kind = static_cast<Kind>(rng() % 3);
					const double far = kind == Kind::kTeleport ? roll(5, 900) : roll(5, 330), speed = roll(6, 40), heading = roll(-3, 3), height = roll(4, 60);
					const int end = static_cast<int>(rng() % 3);
					story = std::format("flight {} of game {}: {} to {:.0f} m at {:.0f} m/s and {:.0f} m up, end {}, load {:.2f}, {:.0f} fps", n + 1, i, g_spells[static_cast<int>(kind)].name,
						far, speed, height, end, q.load, q.fps);
					Pilot pilot;
					Pilot::Trigger(false);
					Pilot::HandsOff();
					Until(0.3, [] { return false; });
					Cast(kind);
					NiPoint3 last = view::Position();
					const auto steer = Cruise(pilot, speed, heading, height);
					Until(150, [&] { return !g_gauge.visible || Flown(stands) > far; }, [&] {
						last = view::Position();
						steer();
						if (rng() % 500 == 0)
							G->camera.currentState = &G->vats;
					});
					if (end == 0 && g_gauge.visible && kind != Kind::kBlaster) {
						Pilot::Trigger(true);
						last = view::Position();
					} else {
						const auto dive = Dive(pilot, heading);
						Until(100, [&] { return !g_gauge.visible; }, [&] {
							last = view::Position();
							end == 1 ? Pilot::HandsOff() : dive();
						});
					}
					const double t = Until(40, Over);
					slowest = std::max(slowest, t - (kind == Kind::kKamikaze ? 1.2 : 0.0));
					if (t < 0)
						wrong = "never ended";
					else if (pilot.frozen)
						wrong = std::format("{} frozen frames", pilot.frozen);
					else if (kind == Kind::kKamikaze && RE::MagicCaster::casts.size() != 1)
						wrong = "no Fire Storm";
					else
						wrong = Wrong(kind == Kind::kTeleport ? last : stands, firstPerson, 200);
					if (wrong.empty() && G->loadingScreens)
						wrong = "a loading screen";
					RE::MagicCaster::casts.clear();
					stands = G->player.data.location;
				}
			} catch (const fake::Crash& e) {
				wrong = std::string("CRASH: ") + e.what();
			}
			if (!wrong.empty()) {
				++bad;
				std::printf("      %s: %s\n", story.c_str(), wrong.c_str());
				ShowLog(12);
			}
		}
		CHECK(bad == 0, "%d random flights in 400 different games all end well (slowest return %.1f s)", flights, slowest);
	}

	return Finish();
}
