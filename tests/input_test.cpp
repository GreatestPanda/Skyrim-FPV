// Finding and reading the radio, against a stand-in for DirectInput that behaves like Proton's. Runs on Windows
// (or Wine). Needs neither a radio nor Skyrim.
#include "Input.h"
#include "check.h"

#ifndef NOMINMAX
#	define NOMINMAX
#endif
#define DIRECTINPUT_VERSION 0x0800
#include <Windows.h>
#include <Xinput.h>
#include <dinput.h>

#include <cstring>
#include <vector>

using namespace sf;

namespace
{
	struct Stick
	{
		const char* name;
		DWORD axes;
		bool plugged{ true };
		bool sent{ false };      // something since it was opened; until then, and while silent, everything reads centered
		bool overlay{ false };   // the Steam overlay is open
		LONG channel[8]{};
		BYTE button[32]{};
	};
	std::vector<Stick> g_sticks;
	int g_opened = 0, g_open = 0;

	struct Device : IDirectInputDevice8A
	{
		std::size_t which;
		bool acquired{ false };
		explicit Device(std::size_t a_which) :
			which(a_which) { ++g_open; }
		virtual ~Device() { --g_open; }
		Stick& stick() const { return g_sticks[which]; }

		HRESULT STDMETHODCALLTYPE GetDeviceState(DWORD a_size, void* a_state) override
		{
			if (!stick().plugged)
				return DIERR_INPUTLOST;
			if (!acquired)
				return DIERR_NOTACQUIRED;
			if (a_size != sizeof(DIJOYSTATE2))
				return DIERR_INVALIDPARAM;
			DIJOYSTATE2 s{};
			if (stick().sent && !stick().overlay) {
				const auto& c = stick().channel;
				s.lX = c[0], s.lY = c[1], s.lZ = c[2], s.lRx = c[3], s.lRy = c[4], s.lRz = c[5], s.rglSlider[0] = c[6], s.rglSlider[1] = c[7];
				std::memcpy(s.rgbButtons, stick().button, sizeof(stick().button));
			}
			std::memcpy(a_state, &s, sizeof(s));
			return DI_OK;
		}
		HRESULT STDMETHODCALLTYPE Acquire() override
		{
			if (!stick().plugged)
				return DIERR_INPUTLOST;
			acquired = true;
			return DI_OK;
		}
		HRESULT STDMETHODCALLTYPE GetCapabilities(DIDEVCAPS* a_caps) override
		{
			if (a_caps->dwSize != sizeof(DIDEVCAPS))
				return DIERR_INVALIDPARAM;
			a_caps->dwAxes = stick().axes;
			a_caps->dwButtons = 8;
			return DI_OK;
		}
		ULONG STDMETHODCALLTYPE Release() override
		{
			delete this;
			return 0;
		}
		HRESULT STDMETHODCALLTYPE Unacquire() override { return acquired = false, DI_OK; }
		HRESULT STDMETHODCALLTYPE Poll() override { return stick().plugged ? DI_OK : DIERR_INPUTLOST; }
		HRESULT STDMETHODCALLTYPE SetDataFormat(const DIDATAFORMAT*) override { return DI_OK; }
		HRESULT STDMETHODCALLTYPE SetProperty(REFGUID, const DIPROPHEADER*) override { return DI_OK; }
		HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND, DWORD) override { return DI_OK; }
		// Not used by the mod
		HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOTIMPL; }
		ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
		HRESULT STDMETHODCALLTYPE EnumObjects(LPDIENUMDEVICEOBJECTSCALLBACKA, void*, DWORD) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE GetProperty(REFGUID, DIPROPHEADER*) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE GetDeviceData(DWORD, DIDEVICEOBJECTDATA*, DWORD*, DWORD) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE SetEventNotification(HANDLE) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE GetObjectInfo(DIDEVICEOBJECTINSTANCEA*, DWORD, DWORD) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE GetDeviceInfo(DIDEVICEINSTANCEA*) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE RunControlPanel(HWND, DWORD) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE Initialize(HINSTANCE, DWORD, REFGUID) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE CreateEffect(REFGUID, const DIEFFECT*, IDirectInputEffect**, IUnknown*) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE EnumEffects(LPDIENUMEFFECTSCALLBACKA, void*, DWORD) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE GetEffectInfo(DIEFFECTINFOA*, REFGUID) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE GetForceFeedbackState(DWORD*) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE SendForceFeedbackCommand(DWORD) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE EnumCreatedEffectObjects(LPDIENUMCREATEDEFFECTOBJECTSCALLBACK, void*, DWORD) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE Escape(DIEFFESCAPE*) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE SendDeviceData(DWORD, const DIDEVICEOBJECTDATA*, DWORD*, DWORD) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE EnumEffectsInFile(const char*, LPDIENUMEFFECTSINFILECALLBACK, void*, DWORD) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE WriteEffectToFile(const char*, DWORD, DIFILEEFFECT*, DWORD) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE BuildActionMap(DIACTIONFORMATA*, const char*, DWORD) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE SetActionMap(DIACTIONFORMATA*, const char*, DWORD) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE GetImageInfo(DIDEVICEIMAGEINFOHEADERA*) override { return E_NOTIMPL; }
	};

	struct DirectInput : IDirectInput8A
	{
		HRESULT STDMETHODCALLTYPE CreateDevice(REFGUID a_which, IDirectInputDevice8A** a_out, IUnknown*) override
		{
			if (a_which.Data1 >= g_sticks.size() || !g_sticks[a_which.Data1].plugged)
				return DIERR_DEVICENOTREG;
			++g_opened;
			g_sticks[a_which.Data1].sent = false;
			*a_out = new Device(a_which.Data1);
			return DI_OK;
		}
		HRESULT STDMETHODCALLTYPE EnumDevices(DWORD, LPDIENUMDEVICESCALLBACKA a_each, void* a_context, DWORD) override
		{
			for (std::size_t i = 0; i < g_sticks.size(); ++i) {
				if (!g_sticks[i].plugged)
					continue;
				DIDEVICEINSTANCEA d{};
				d.guidInstance.Data1 = static_cast<unsigned long>(i);
				std::strcpy(d.tszProductName, g_sticks[i].name);
				if (a_each(&d, a_context) == DIENUM_STOP)
					break;
			}
			return DI_OK;
		}
		HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOTIMPL; }
		ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
		ULONG STDMETHODCALLTYPE Release() override { return 1; }
		HRESULT STDMETHODCALLTYPE GetDeviceStatus(REFGUID) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE RunControlPanel(HWND, DWORD) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE Initialize(HINSTANCE, DWORD) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE FindDevice(REFGUID, const char*, GUID*) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE EnumDevicesBySemantics(const char*, DIACTIONFORMATA*, LPDIENUMDEVICESBYSEMANTICSCBA, void*, DWORD) override { return E_NOTIMPL; }
		HRESULT STDMETHODCALLTYPE ConfigureDevices(LPDICONFIGUREDEVICESCALLBACK, DICONFIGUREDEVICESPARAMSA*, DWORD, void*) override { return E_NOTIMPL; }
	};
}

// Instead of the ones in dinput8.dll and xinput1_4.dll
extern "C" HRESULT WINAPI DirectInput8Create(HINSTANCE, DWORD, REFIID, void** a_out, IUnknown*)
{
	static DirectInput input;
	*a_out = &input;
	return DI_OK;
}
extern "C" DWORD WINAPI XInputGetState(DWORD a_which, XINPUT_STATE* a_out)
{
	if (a_which != 1)  // the second slot, to see that it looks at all of them
		return ERROR_DEVICE_NOT_CONNECTED;
	*a_out = {};
	a_out->Gamepad.sThumbLY = 32767;
	a_out->Gamepad.sThumbRX = -32768;
	a_out->Gamepad.sThumbRY = 32767;
	return ERROR_SUCCESS;
}

int main()
{
	const input::Selector sel{ "EdgeTX, expresslrs ,RadioMaster", -1, false };
	const auto packet = [](Stick& s, LONG throttle) {
		s.sent = true;
		s.channel[2] = throttle;
		s.channel[5] = -1000;
	};
	input::RawState in;

	g_sticks = { { "Steam Virtual Gamepad", 6 }, { "ExpressLRS Joystick", 8 } };
	CHECK(input::ListJoysticks().size() == 2 && g_open == 0, "lists the controllers and lets go of them");
	input::Prepare(sel);
	CHECK(input::Poll(sel, in) && in.deviceName == "ExpressLRS Joystick", "picks the radio by name, not the Deck's own controller");
	CHECK(in.connected && !in.live, "not live until it has sent something");
	packet(g_sticks[1], -1000);
	CHECK(input::Poll(sel, in) && in.live && !in.stale && in.axes[2] == -1.0 && in.axes[5] == -1.0, "live with the first packet");
	const int before = g_opened;
	for (int i = 0; i < 5; ++i)
		input::Prepare(sel);
	CHECK(g_opened == before && input::Poll(sel, in) && in.live, "casting again doesn't start it from scratch");

	packet(g_sticks[1], 400);
	input::Poll(sel, in);
	g_sticks[1].overlay = true;
	CHECK(input::Poll(sel, in) && in.live && in.stale && in.axes[2] == 0.4, "Steam overlay: the last real reading, marked as old");
	g_sticks[1].overlay = false;
	CHECK(input::Poll(sel, in) && !in.stale, "and back");

	g_sticks[1].plugged = false;
	CHECK(!input::Poll(sel, in) && !in.connected && !in.live && g_open == 0, "Bluetooth drops: not connected, and it lets go");
	g_sticks[1].plugged = true;
	CHECK(!input::Poll(sel, in), "doesn't look for it again every frame");
	Sleep(2100);
	CHECK(input::Poll(sel, in) && in.connected && !in.live, "but finds it by itself within a couple of seconds");
	packet(g_sticks[1], -1000);
	CHECK(input::Poll(sel, in) && in.live, "and flies on");
	g_sticks[1].plugged = false;
	input::Prepare(sel);
	CHECK(!input::Poll(sel, in), "gone when they cast: no radio");
	g_sticks[1].plugged = true;
	input::Prepare(sel);
	CHECK(input::Poll(sel, in) && in.connected, "back when they cast again: found at once");

	g_sticks[1].plugged = false;
	g_sticks.push_back({ "Some New Transmitter", 8 });
	input::Prepare(sel);
	CHECK(input::Poll(sel, in) && in.deviceName == "Some New Transmitter", "a radio with an unknown name is taken too");
	g_sticks[1].plugged = true;
	input::Prepare(sel);
	CHECK(input::Poll(sel, in) && in.deviceName == "ExpressLRS Joystick", "until one with a known name turns up");

	for (auto& stick : g_sticks)
		stick.plugged = false;
	input::Poll(sel, in);
	g_sticks = { { "Steam Virtual Gamepad", 6 }, { "Microsoft X-Box 360 pad", 6 }, { "Valve Software Steam Controller", 6 } };
	input::Prepare(sel);
	CHECK(!input::Poll(sel, in), "gamepads are never taken for a radio");
	CHECK(input::Poll({ sel.nameContains, -1, true }, in) && in.isGamepad && in.live, "unless they're allowed in the settings");
	CHECK(in.axes[2] == 1.0 && in.axes[0] == -1.0 && in.axes[1] == -1.0, "then left stick up is throttle, right stick left rolls, right stick up pitches");
	input::Prepare({ "", 1, false });
	CHECK(input::Poll({ "", 1, false }, in) && in.deviceName == "Microsoft X-Box 360 pad", "or picked by number");
	return Finish();
}
