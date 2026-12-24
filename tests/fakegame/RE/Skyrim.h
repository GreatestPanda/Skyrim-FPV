#pragma once
// A stand-in for the parts of Skyrim the mod touches, just enough to fly the mod's real code through whole
// flights in a test. It follows what's known about the real game (1.7.104) where it matters:
//  - 5x5 cells are loaded around the camera while the free camera is in use, else around the player.
//  - SetPosition moves the player without changing their cell; SetParentCell changes the cell they point to
//    but not whose list they're on; the real "move to" does both.
//  - A cell that unloads clears the cell of everyone on its list. A player update without a cell crashes.
//  - Switching from the free camera straight back to first person doesn't sort out which body shows.
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace fake
{
	struct Crash : std::runtime_error
	{
		using runtime_error::runtime_error;
	};
	inline std::uint32_t thread{ 1 };
	struct Table
	{
		std::uintptr_t slots[0x200]{};
	};
}

namespace REX::W32
{
	inline std::uint32_t GetCurrentThreadId() { return fake::thread; }
}

namespace REL
{
	struct ID
	{
		int se, ae;
	};
	inline std::map<int, std::uintptr_t> functions;

	template <class T>
	class Relocation
	{
	public:
		Relocation() = default;
		explicit Relocation(ID a_id) : _address(functions.at(a_id.se)) {}
		Relocation& operator=(std::uintptr_t a_address)
		{
			_address = a_address;
			return *this;
		}
		template <class... Args>
		auto operator()(Args&&... a_args) const { return reinterpret_cast<std::decay_t<T>>(_address)(std::forward<Args>(a_args)...); }

	private:
		std::uintptr_t _address{ 0 };
	};
	template <>
	class Relocation<std::uintptr_t>
	{
	public:
		explicit Relocation(fake::Table& a_table) : _table(&a_table) {}
		template <class F>
		std::uintptr_t write_vfunc(std::size_t a_index, F a_function) { return std::exchange(_table->slots[a_index], reinterpret_cast<std::uintptr_t>(a_function)); }

	private:
		fake::Table* _table;
	};
}
#define RELOCATION_ID(a_se, a_ae) REL::ID{ a_se, a_ae }

namespace RE
{
	template <class E, class U = std::uint32_t>
	struct TEnumSet
	{
		U bits{ 0 };
		template <class... A> void set(A... a) { ((bits |= static_cast<U>(a)), ...); }
		template <class... A> void reset(A... a) { ((bits &= static_cast<U>(~static_cast<U>(a))), ...); }
		template <class... A> bool any(A... a) const { return ((bits & static_cast<U>(a)) || ...); }
		E get() const { return static_cast<E>(bits); }
	};

	template <class T>
	class NiPointer
	{
	public:
		NiPointer(T* a = nullptr) : _p(a) {}
		T* get() const { return _p; }
		T* operator->() const { return _p; }
		T& operator*() const { return *_p; }
		explicit operator bool() const { return _p != nullptr; }
		void reset() { _p = nullptr; }
		bool operator==(const NiPointer&) const = default;

	private:
		T* _p;
	};
	template <class T> using BSTSmartPointer = NiPointer<T>;

	struct NiPoint3
	{
		float x{ 0 }, y{ 0 }, z{ 0 };
		constexpr NiPoint3() = default;
		constexpr NiPoint3(float a, float b, float c) : x(a), y(b), z(c) {}
		constexpr NiPoint3 operator+(const NiPoint3& o) const { return { x + o.x, y + o.y, z + o.z }; }
		constexpr NiPoint3 operator-(const NiPoint3& o) const { return { x - o.x, y - o.y, z - o.z }; }
		constexpr NiPoint3 operator*(float s) const { return { x * s, y * s, z * s }; }
		NiPoint3& operator+=(const NiPoint3& o) { return *this = *this + o; }
		NiPoint3& operator-=(const NiPoint3& o) { return *this = *this - o; }
		float Length() const { return std::sqrt(x * x + y * y + z * z); }
		float Unitize()
		{
			const float l = Length();
			*this = l > FLT_EPSILON ? *this * (1.0f / l) : NiPoint3{};
			return l > FLT_EPSILON ? l : 0.0f;
		}
	};
	struct NiMatrix3
	{
		float entry[3][3]{ { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
	};
	struct NiQuaternion
	{
		float w{ 1 }, x{ 0 }, y{ 0 }, z{ 0 };
		NiQuaternion() = default;
		NiQuaternion(float a, float b, float c, float d) : w(a), x(b), y(c), z(d) {}
		NiMatrix3 Matrix() const
		{
			return { { { 1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y) },
				{ 2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x) }, { 2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y) } } };
		}
	};
	struct NiUpdateData {};
	class NiAVObject
	{
	public:
		enum class Flag : std::uint32_t { kHidden = 1 };
		struct Transform
		{
			NiMatrix3 rotate;
			NiPoint3 translate;
		} local, world;
		TEnumSet<Flag>& GetFlags() { return _flags; }
		const TEnumSet<Flag>& GetFlags() const { return _flags; }
		void Update(NiUpdateData&) { world = local; }

	private:
		TEnumSet<Flag> _flags;
	};
	using NiNode = NiAVObject;

	enum class FormType { None, ActorCharacter, Reference };
	class TESForm
	{
	public:
		virtual ~TESForm() = default;
		std::uint32_t formID{ 0 };
		std::string name;
		FormType type{ FormType::None };
		std::uint32_t GetFormID() const { return formID; }
		const char* GetName() const { return name.c_str(); }
		bool Is(FormType a_type) const { return type == a_type; }
		template <class T> T* As() { return dynamic_cast<T*>(this); }
	};
	class TESWorldSpace : public TESForm {};
	class TESBoundObject : public TESForm {};

	// ---------------- physics ----------------
	enum class COL_LAYER { kUnidentified, kStatic, kAnimStatic, kTransparent, kClutter, kTrees, kProps, kWater, kTerrain, kGround, kDebrisLarge, kBiped,
		kBipedNoCC, kCharController, kDeadBip, kTrigger, kProjectile };
	class TESObjectREFR;
	struct hkpCollidable
	{
		COL_LAYER layer;
		TESObjectREFR* ref;
		COL_LAYER GetCollisionLayer() const { return layer; }
	};
	struct TESHavokUtilities
	{
		static TESObjectREFR* FindCollidableRef(const hkpCollidable& a_body) { return a_body.ref; }
	};
	struct hkVector4
	{
		hkVector4() = default;
		hkVector4(float a, float b, float c, float) : p(a, b, c) {}
		NiPoint3 p;
	};
	struct bhkPickData
	{
		struct
		{
			hkVector4 from, to;
			struct
			{
				void SetCollisionLayer(COL_LAYER) {}
			} filterInfo;
		} rayInput;
		struct
		{
			float hitFraction{ 1 };
			const hkpCollidable* rootCollidable{ nullptr };
			bool HasHit() const { return rootCollidable != nullptr; }
		} rayOutput;
	};
	class BSReadWriteLock
	{
	public:
		enum { kLockWrite = 0x80000000 };
		void LockForRead() {}
		void UnlockForRead() {}
		std::uint32_t words[2]{};
	};
	class bhkWorld
	{
	public:
		static float GetWorldScale() { return 0.0142875f; }
		bool PickObject(bhkPickData& a_pick);  // game_test.cpp
		BSReadWriteLock worldLock;
	};
	struct bhkCharacterController
	{
		float fallStartHeight{ 0 };
		float fallTime{ 0 };
	};

	// ---------------- cells ----------------
	struct BSSpinLock
	{
		int held{ 0 };
	};
	struct BSSpinLockGuard
	{
		explicit BSSpinLockGuard(BSSpinLock& a_lock) : lock(a_lock)
		{
			if (lock.held++)
				throw fake::Crash("a lock taken twice");
		}
		~BSSpinLockGuard() { --lock.held; }
		BSSpinLock& lock;
	};
	struct EXTERIOR_DATA
	{
		std::int32_t cellX, cellY;
	};
	class TESObjectCELL : public TESForm
	{
	public:
		enum class CellState { kUnloaded = 0, kAttaching = 6, kAttached = 7 };
		static constexpr std::uint32_t kAlive = 0xCE11;
		~TESObjectCELL() override { alive = 0; }
		struct
		{
			CellState v{ CellState::kUnloaded };
			CellState get() const { return v; }
		} cellState;
		EXTERIOR_DATA at{};
		bool interior{ false };
		std::uint32_t alive{ kAlive };
		struct RUNTIME_DATA
		{
			struct List : std::set<TESObjectREFR*>
			{
				using std::set<TESObjectREFR*>::erase;
				static inline bool stuck{ false };  // finds nobody
				std::size_t erase(const NiPointer<TESObjectREFR>& a_ref) { return stuck ? 0 : erase(a_ref.get()); }
			};
			List references;
			BSSpinLock spinLock;
		} runtime;
		RUNTIME_DATA& GetRuntimeData() { return runtime; }
		bhkWorld* physics{ nullptr };
		TESWorldSpace* space{ nullptr };
		bool IsInteriorCell() const { return interior; }
		bool IsExteriorCell() const { return !interior; }
		bool IsAttached() const { return cellState.v == CellState::kAttached; }
		EXTERIOR_DATA* GetCoordinates() { return &at; }
		bhkWorld* GetbhkWorld() const { return IsAttached() || interior ? physics : nullptr; }
	};
	struct GridCellArray
	{
		std::uint32_t length{ 5 };
		TESObjectCELL* cells[5][5]{};
		TESObjectCELL* GetCell(std::uint32_t x, std::uint32_t y) const { return cells[x][y]; }
	};
	class TES
	{
	public:
		static TES* GetSingleton()
		{
			static TES tes;
			return &tes;
		}
		GridCellArray* gridCells{ nullptr };
		TESObjectCELL* interiorCell{ nullptr };
		std::int32_t currentGridX{ 0 }, currentGridY{ 0 };
	};

	// ---------------- references and actors ----------------
	enum class ExtraDataType { kPrimitive };
	template <class T>
	struct Handle
	{
		T* ref{ nullptr };
		NiPointer<T> get() const { return ref; }
		bool operator==(const Handle&) const = default;
	};
	using ObjectRefHandle = Handle<TESObjectREFR>;
	class TESObjectREFR : public TESForm
	{
	public:
		struct
		{
			NiPoint3 angle, location;
		} data;
		TESObjectCELL* parentCell{ nullptr };
		struct
		{
			bool primitive{ false };
			bool HasType(ExtraDataType) const { return primitive; }
		} extraList;
		NiAVObject model;
		bool has3D{ true }, disabled{ false }, deleted{ false };
		TESForm* GetBaseObject() const { return nullptr; }
		NiPoint3 GetPosition() const { return data.location; }
		float GetAngleZ() const { return data.angle.z; }
		TESObjectCELL* GetParentCell() const { return parentCell; }
		TESWorldSpace* GetWorldspace() const { return parentCell ? parentCell->space : nullptr; }
		void SetParentCell(TESObjectCELL* a_cell);
		void SetPosition(const NiPoint3& a_at, bool);
		NiAVObject* Get3D() const { return has3D ? const_cast<NiAVObject*>(&model) : nullptr; }
		bool Is3DLoaded() const { return has3D; }
		ObjectRefHandle CreateRefHandle() { return { this }; }
		void Disable() { disabled = true; }
		void SetDelete(bool a_set) { deleted = a_set; }
		bool IsDeleted() const { return deleted; }
	};
	class BGSPrimitive;
	class TESDataHandler
	{
	public:
		static TESDataHandler* GetSingleton()
		{
			static TESDataHandler data;
			return &data;
		}
		static inline std::vector<std::unique_ptr<TESObjectREFR>> placed;
		static inline bool slowModels{ false };
		ObjectRefHandle CreateReferenceAtLocation(TESBoundObject*, const NiPoint3& a_at, const NiPoint3& a_angle, TESObjectCELL* a_cell, TESWorldSpace*, TESObjectREFR*,
			BGSPrimitive*, const ObjectRefHandle&, bool, bool)
		{
			if (!a_cell || a_cell->alive != TESObjectCELL::kAlive || (!a_cell->interior && a_cell->cellState.get() == TESObjectCELL::CellState::kUnloaded))
				throw fake::Crash("something was placed in a cell that isn't there");
			placed.push_back(std::make_unique<TESObjectREFR>());
			auto& ref = *placed.back();
			ref.data = { a_angle, a_at };
			ref.parentCell = a_cell;
			ref.has3D = !slowModels;
			return { &ref };
		}
	};
	enum class ActorValue { kHealth };
	class ActorValueOwner
	{
	public:
		float health{ 100 };
		float GetActorValue(ActorValue) const { return health; }
		void RestoreActorValue(ActorValue, float a_amount) { health += a_amount; }
	};
	class Actor : public TESObjectREFR
	{
	public:
		Actor() { type = FormType::ActorCharacter; }
		bool dead{ false };
		NiPoint3 size{ 44, 44, 128 };
		bool IsDead(bool = true) const { return dead; }
		float GetScale() const { return 1.0f; }
		NiPoint3 GetBoundMax() const { return { size.x / 2, size.y / 2, size.z }; }
		NiPoint3 GetBoundMin() const { return { -size.x / 2, -size.y / 2, 0 }; }
	};
	using ActorHandle = Handle<Actor>;

	// ---------------- magic and sound ----------------
	struct BGSSoundDescriptorForm {};
	struct BSSoundHandle
	{
		static inline int playing{ 0 };
		bool on{ false };
		bool IsValid() const { return true; }
		void SetPosition(const NiPoint3&) {}
		bool Play()
		{
			on = true;
			++playing;
			return true;
		}
		void FadeOutAndRelease(int)
		{
			if (std::exchange(on, false))
				--playing;
		}
	};
	struct BSAudioManager
	{
		static BSAudioManager* GetSingleton()
		{
			static BSAudioManager audio;
			return &audio;
		}
		bool GetSoundHandle(BSSoundHandle&, BGSSoundDescriptorForm*) { return true; }
	};
	struct MagicSystem
	{
		enum class SoundID { kCastLoop, kRelease };
		enum class CastingSource { kInstant };
		enum class Delivery { kSelf, kTouch, kAimed };
		enum class CastingType { kConstantEffect, kFireAndForget, kConcentration };
	};
	class BGSProjectile : public TESForm {};
	class EffectSetting : public TESForm
	{
	public:
		enum class Archetype { kValueModifier, kBoundWeapon, kSummonCreature, kTelekinesis, kGrabActor };
		struct
		{
			BGSProjectile* projectileBase{ nullptr };
		} data;
		struct SoundPair
		{
			MagicSystem::SoundID id;
			BGSSoundDescriptorForm* sound;
		};
		std::vector<SoundPair> effectSounds;
		Archetype archetype{ Archetype::kValueModifier };
		Archetype GetArchetype() const { return archetype; }
	};
	struct Effect
	{
		EffectSetting* baseEffect{ nullptr };
		int GetArea() const { return 0; }
	};
	class MagicItem : public TESForm {};
	class SpellItem : public MagicItem
	{
	public:
		std::vector<Effect*> effects;
		MagicSystem::Delivery delivery{ MagicSystem::Delivery::kAimed };
		MagicSystem::CastingType casting{ MagicSystem::CastingType::kFireAndForget };
		MagicSystem::Delivery GetDelivery() const { return delivery; }
		MagicSystem::CastingType GetCastingType() const { return casting; }
		Effect* GetCostliestEffectItem() const { return effects.empty() ? nullptr : effects.front(); }
	};
	class Projectile
	{
	public:
		struct ProjectileRot
		{
			float x, z;
		};
		struct LaunchData
		{
			LaunchData(BGSProjectile*, Actor*, const NiPoint3& a_from, const ProjectileRot& a_angles) : origin(a_from), angleZ(a_angles.z), angleX(a_angles.x) {}
			NiPoint3 origin;
			float angleZ, angleX;
			MagicItem* spell{ nullptr };
			std::int32_t area{ 0 };
			MagicSystem::CastingSource castingSource{};
			bool useOrigin{ false }, autoAim{ true };
			TESObjectCELL* parentCell{ nullptr };
		};
		static inline std::vector<LaunchData> launched;
		static inline int alive{ 0 };
		static void Launch(Handle<Projectile>* a_out, const LaunchData& a_data)
		{
			launched.push_back(a_data);
			static Projectile stream;
			++alive;
			a_out->ref = &stream;
		}
		void Kill() { --alive; }
	};
	using ProjectileHandle = Handle<Projectile>;
	class MagicCaster
	{
	public:
		struct Cast
		{
			MagicItem* spell;
			NiPoint3 at;
		};
		static inline std::vector<Cast> casts;
		void CastSpellImmediate(SpellItem* a_spell, bool, TESObjectREFR* a_target, float, bool, float, Actor*) { casts.push_back({ a_spell, a_target->GetPosition() }); }
	};
	class MagicTarget
	{
	public:
		void DispelEffect(MagicItem*, ObjectRefHandle&) {}
		void DispelEffect(MagicItem*, ActorHandle&) {}
	};

	class PlayerCharacter : public Actor
	{
	public:
		enum class ByCharGenFlag : std::uint8_t { kNone = 0, kDisableSaving = 1 };
		static PlayerCharacter* GetSingleton() { return player; }
		static inline PlayerCharacter* player{ nullptr };

		struct PlayerFlags
		{
			bool returnToLastKnownGoodPosition{ false };
			bool isInThirdPersonMode{ false };
		} flags;
		struct GameStateData
		{
			std::int32_t difficulty{ 2 };
			TEnumSet<ByCharGenFlag, std::uint8_t> byCharGenFlag;
		} stats;
		ActorValueOwner values;
		bhkCharacterController controller;
		MagicCaster caster;
		MagicTarget target;
		NiAVObject figure, arms;
		bool loaded3D{ true };
		TESForm* left{ nullptr };
		TESForm* right{ nullptr };

		PlayerFlags& GetPlayerFlags() { return flags; }
		GameStateData& GetGameStatsData() { return stats; }
		ActorValueOwner* AsActorValueOwner() { return &values; }
		bhkCharacterController* GetCharController() { return loaded3D ? &controller : nullptr; }
		MagicCaster* GetMagicCaster(MagicSystem::CastingSource) { return &caster; }
		MagicTarget* AsMagicTarget() { return &target; }
		ActorHandle GetHandle() { return { this }; }
		TESForm* GetEquippedObject(bool a_left) const { return a_left ? left : right; }
		NiAVObject* Get3D(bool a_firstPerson) const { return loaded3D ? const_cast<NiAVObject*>(a_firstPerson ? &arms : &figure) : nullptr; }
	};

	struct BSContainer
	{
		enum class ForEachResult { kStop, kContinue };
	};
	class ReferenceEffect;
	class BSTempEffect
	{
	public:
		virtual ~BSTempEffect() = default;
		template <class T> T* As() { return dynamic_cast<T*>(this); }
	};
	class ReferenceEffect : public BSTempEffect
	{
	public:
		ObjectRefHandle target;
		NiAVObject model;
		NiAVObject* Get3D() { return &model; }
	};
	class ProcessLists
	{
	public:
		static ProcessLists* GetSingleton()
		{
			static ProcessLists lists;
			return &lists;
		}
		std::vector<ActorHandle> highActorHandles;
		std::vector<BSTempEffect*> effects;
		void ForEachMagicTempEffect(std::function<BSContainer::ForEachResult(BSTempEffect*)> a_do)
		{
			for (auto effect : effects)
				a_do(effect);
		}
	};

	// ---------------- camera ----------------
	struct CameraStates
	{
		enum CameraState : std::uint32_t { kFirstPerson = 0, kAutoVanity, kVATS, kFree, kIronSights, kFurniture, kPCTransition, kTween, kAnimated, kThirdPerson, kMount, kBleedout, kDragon, kTotal };
	};
	using CameraState = CameraStates::CameraState;
	class TESCamera;
	class TESCameraState
	{
	public:
		virtual ~TESCameraState() = default;
		TESCamera* camera{ nullptr };
		CameraState id{};
	};
	class FirstPersonState : public TESCameraState {};
	class ThirdPersonState : public TESCameraState {};
	template <class T>
	struct BSTPoint2
	{
		T x{}, y{};
	};
	class FreeCameraState : public TESCameraState
	{
	public:
		NiPoint3 translation;
		BSTPoint2<float> rotation;
	};
	class TESCamera
	{
	public:
		NiPointer<NiNode> cameraRoot;
		BSTSmartPointer<TESCameraState> currentState;
	};
	class PlayerCamera : public TESCamera
	{
	public:
		static PlayerCamera* GetSingleton() { return camera; }
		static inline PlayerCamera* camera{ nullptr };
		struct RUNTIME_DATA
		{
			BSTSmartPointer<TESCameraState> cameraStates[CameraStates::kTotal];
		} data;
		struct RUNTIME_DATA2
		{
			float idleTimer{ 0 };
			float worldFOV{ 70 };
		} data2;
		bool refuseFree{ false };
		RUNTIME_DATA& GetRuntimeData() { return data; }
		RUNTIME_DATA2& GetRuntimeData2() { return data2; }
		bool IsCurrentState(CameraState a_state, CameraState) const { return currentState && currentState == data.cameraStates[a_state]; }
		void SetState(TESCameraState* a_state);
		void ToggleFreeCameraMode(bool) {}
		bool ForceFirstPerson();
		bool ForceThirdPerson();
	};
	inline fake::Table VTABLE_FreeCameraState[1], VTABLE_FirstPersonState[1], VTABLE_ThirdPersonState[1], VTABLE_PlayerCharacter[1], VTABLE_MainMenu[1],
		VTABLE_JournalMenu[1], VTABLE_MenuControls[1];

	// ---------------- buttons ----------------
	enum class INPUT_DEVICE { kNone = -1, kKeyboard, kMouse, kGamepad };
	enum class INPUT_EVENT_TYPE { kButton, kMouseMove, kThumbstick };
	class ButtonEvent;
	class InputEvent
	{
	public:
		INPUT_DEVICE device{ INPUT_DEVICE::kNone };
		INPUT_EVENT_TYPE type{ INPUT_EVENT_TYPE::kButton };
		InputEvent* next{ nullptr };
		INPUT_DEVICE GetDevice() const { return device; }
		INPUT_EVENT_TYPE GetEventType() const { return type; }
		ButtonEvent* AsButtonEvent();
	};
	class IDEvent : public InputEvent
	{
	public:
		std::uint32_t idCode{ 0 };
	};
	class ButtonEvent : public IDEvent
	{
	public:
		float value{ 0 }, heldDownSecs{ 0 };
		std::uint32_t GetIDCode() const { return idCode; }
		float HeldDuration() const { return heldDownSecs; }
		bool IsDown() const { return value > 0 && heldDownSecs == 0; }
		bool IsHeld() const { return value > 0 && heldDownSecs > 0; }
		bool IsUp() const { return value == 0 && heldDownSecs > 0; }
	};
	inline ButtonEvent* InputEvent::AsButtonEvent() { return type == INPUT_EVENT_TYPE::kButton ? static_cast<ButtonEvent*>(this) : nullptr; }
	class ThumbstickEvent : public IDEvent
	{
	public:
		float xValue{ 0 }, yValue{ 0 };
	};
	class MouseMoveEvent : public IDEvent
	{
	public:
		std::int32_t mouseInputX{ 0 }, mouseInputY{ 0 };
	};
	enum class BSEventNotifyControl { kContinue, kStop };
	template <class E> class BSTEventSink {};
	template <class E> class BSTEventSource {};
	inline std::vector<std::string> sounds;
	inline void PlaySound(const char* a_name) { sounds.push_back(a_name); }

	// ---------------- interface ----------------
	template <char... Name>
	struct Named
	{
		static constexpr char text[]{ Name..., 0 };
		static constexpr std::string_view MENU_NAME{ text, sizeof...(Name) };
	};
	using LoadingMenu = Named<'L', 'o', 'a', 'd'>;
	using MessageBoxMenu = Named<'B', 'o', 'x'>;
	using Console = Named<'C', 'o', 'n'>;
	using CreditsMenu = Named<'C', 'r', 'e'>;
	using CreationClubMenu = Named<'C', 'C'>;
	using ModManagerMenu = Named<'M', 'o', 'd'>;
	using MarketplaceMenu = Named<'M', 'a', 'r'>;
	struct GFxValue
	{
		const char* text{ nullptr };
		bool IsString() const { return text != nullptr; }
		const char* GetString() const { return text; }
	};
	struct GFxMovieView
	{
		std::map<std::string, const char*> variables;
		bool GetVariable(GFxValue* a_out, const char* a_path) const
		{
			const auto found = variables.find(a_path);
			if (found != variables.end())
				a_out->text = found->second;
			return found != variables.end();
		}
	};
	struct IMenu
	{
		NiPointer<GFxMovieView> uiMovie;
	};
	struct MainMenu : IMenu {};
	struct JournalMenu : IMenu, Named<'J', 'o', 'u'> {};
	class UI
	{
	public:
		static UI* GetSingleton()
		{
			static UI ui;
			return &ui;
		}
		bool paused{ false }, loading{ false };
		std::set<std::string_view> open;
		bool GameIsPaused() { return paused; }
		bool IsMenuOpen(std::string_view a_name) { return a_name == LoadingMenu::MENU_NAME ? loading : open.contains(a_name); }
	};
	struct SendHUDMessage
	{
		static inline std::vector<std::string> shown;
		static void ShowHUDMessage(const char* a_text) { shown.push_back(a_text); }
	};
}
