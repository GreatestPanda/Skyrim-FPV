#include "Input.h"

#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#define DIRECTINPUT_VERSION 0x0800
#include <Windows.h>
#include <Xinput.h>
#include <dinput.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <sstream>

namespace sf::input
{
	namespace
	{
		struct Found
		{
			GUID guid{};
			std::string name;
			DWORD axes{ 0 };
			DWORD buttons{ 0 };
		};

		IDirectInput8A* g_di{ nullptr };
		IDirectInputDevice8A* g_dev{ nullptr };
		std::string g_devName;
		bool g_devWanted{ false };  // it's the one asked for, not just the best guess
		RawState g_last{};          // the last real data from it
		std::chrono::steady_clock::time_point g_lastScan{};

		std::string Lower(std::string s)
		{
			std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return s;
		}

		bool NameMatches(const std::string& name, const std::string& list)
		{
			if (list.empty())
				return false;
			const auto lname = Lower(name);
			std::stringstream ss(list);
			std::string token;
			while (std::getline(ss, token, ',')) {
				token.erase(0, token.find_first_not_of(' '));
				token.erase(token.find_last_not_of(' ') + 1);
				if (!token.empty() && lname.find(Lower(token)) != std::string::npos)
					return true;
			}
			return false;
		}

		// The Deck's built-in controller and Steam's virtual pads must never be taken for the radio.
		bool LooksLikeGamepad(const std::string& name)
		{
			const auto n = Lower(name);
			for (const char* kw : { "steam", "valve", "xbox", "x-box", "controller", "gamepad", "dualsense", "dualshock" })
				if (n.find(kw) != std::string::npos)
					return true;
			return false;
		}

		bool EnsureDI()
		{
			if (g_di)
				return true;
			return SUCCEEDED(DirectInput8Create(GetModuleHandleA(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8A,
				reinterpret_cast<void**>(&g_di), nullptr));
		}

		std::vector<Found> Enumerate()
		{
			std::vector<Found> list;
			if (!EnsureDI())
				return list;
			g_di->EnumDevices(
				DI8DEVCLASS_GAMECTRL,
				[](LPCDIDEVICEINSTANCEA a_inst, LPVOID a_ctx) -> BOOL {
					auto& out = *static_cast<std::vector<Found>*>(a_ctx);
					Found f{ a_inst->guidInstance, a_inst->tszProductName };
					IDirectInputDevice8A* dev = nullptr;
					if (SUCCEEDED(g_di->CreateDevice(a_inst->guidInstance, &dev, nullptr))) {
						DIDEVCAPS caps{};
						caps.dwSize = sizeof(caps);
						if (SUCCEEDED(dev->GetCapabilities(&caps))) {
							f.axes = caps.dwAxes;
							f.buttons = caps.dwButtons;
						}
						dev->Release();
					}
					out.push_back(std::move(f));
					return DIENUM_CONTINUE;
				},
				&list, DIEDFL_ATTACHEDONLY);
			return list;
		}

		HWND GameWindow()
		{
			struct Ctx
			{
				DWORD pid;
				HWND hwnd;
			} ctx{ GetCurrentProcessId(), nullptr };
			EnumWindows(
				[](HWND h, LPARAM p) -> BOOL {
					auto& c = *reinterpret_cast<Ctx*>(p);
					DWORD pid = 0;
					GetWindowThreadProcessId(h, &pid);
					if (pid == c.pid && IsWindowVisible(h) && !GetWindow(h, GW_OWNER)) {
						c.hwnd = h;
						return FALSE;
					}
					return TRUE;
				},
				reinterpret_cast<LPARAM>(&ctx));
			return ctx.hwnd;
		}

		void Close()
		{
			if (g_dev) {
				g_dev->Unacquire();
				g_dev->Release();
				g_dev = nullptr;
			}
			g_devName.clear();
			g_devWanted = false;
			g_last = {};
		}

		bool Open(const Found& a_found)
		{
			IDirectInputDevice8A* dev = nullptr;
			if (FAILED(g_di->CreateDevice(a_found.guid, &dev, nullptr)))
				return false;
			if (FAILED(dev->SetDataFormat(&c_dfDIJoystick2))) {
				dev->Release();
				return false;
			}
			if (HWND hwnd = GameWindow())
				dev->SetCooperativeLevel(hwnd, DISCL_BACKGROUND | DISCL_NONEXCLUSIVE);

			DIPROPRANGE range{};
			range.diph.dwSize = sizeof(DIPROPRANGE);
			range.diph.dwHeaderSize = sizeof(DIPROPHEADER);
			range.diph.dwHow = DIPH_DEVICE;
			range.diph.dwObj = 0;
			range.lMin = -1000;
			range.lMax = 1000;
			dev->SetProperty(DIPROP_RANGE, &range.diph);

			DIPROPDWORD dz{};
			dz.diph.dwSize = sizeof(DIPROPDWORD);
			dz.diph.dwHeaderSize = sizeof(DIPROPHEADER);
			dz.diph.dwHow = DIPH_DEVICE;
			dz.dwData = 0;  // we apply our own deadband
			dev->SetProperty(DIPROP_DEADZONE, &dz.diph);

			dev->Acquire();
			g_dev = dev;
			g_devName = a_found.name;
			return true;
		}

		void Select(const Selector& sel)
		{
			const auto list = Enumerate();
			const Found* pick = nullptr;
			bool wanted = true;
			if (sel.index >= 0 && sel.index < static_cast<int>(list.size())) {
				pick = &list[sel.index];
			} else {
				for (auto& f : list)
					if (NameMatches(f.name, sel.nameContains)) {
						pick = &f;
						break;
					}
				wanted = pick != nullptr;
				if (!pick)  // any non-gamepad controller (a radio with an unexpected name)
					for (auto& f : list)
						if (!LooksLikeGamepad(f.name) && f.axes >= 4) {
							pick = &f;
							break;
						}
			}
			if (pick && Open(*pick))
				g_devWanted = wanted;
		}

		double Norm(LONG v) { return std::clamp(v / 1000.0, -1.0, 1.0); }

		// False if the device has gone.
		bool ReadDevice(RawState& out)
		{
			if (!g_dev)
				return false;
			g_dev->Poll();
			DIJOYSTATE2 st{};
			HRESULT hr = g_dev->GetDeviceState(sizeof(st), &st);
			if (hr == DIERR_INPUTLOST || hr == DIERR_NOTACQUIRED) {
				g_dev->Acquire();
				hr = g_dev->GetDeviceState(sizeof(st), &st);
			}
			if (FAILED(hr))
				return false;
			const LONG raw[kNumAxes] = { st.lX, st.lY, st.lZ, st.lRx, st.lRy, st.lRz, st.rglSlider[0], st.rglSlider[1] };
			for (int i = 0; i < kNumAxes; ++i)
				out.axes[i] = Norm(raw[i]);
			for (int b = 0; b < 32; ++b)
				if (st.rgbButtons[b] & 0x80)
					out.buttons |= 1u << b;
			out.connected = true;
			out.deviceName = g_devName;
			KeepReal(out, g_last);
			return true;
		}

		bool PollGamepad(RawState& out)
		{
			for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i) {
				XINPUT_STATE st{};
				if (XInputGetState(i, &st) != ERROR_SUCCESS)
					continue;
				const auto& g = st.Gamepad;
				auto s = [](SHORT v) { return std::clamp(v / 32767.0, -1.0, 1.0); };
				// Mapped like a radio in "Mode 2": X=roll(RX) Y=pitch(RY) Z=throttle(LY) Rx=yaw(LX)
				out.axes[0] = s(g.sThumbRX);
				out.axes[1] = -s(g.sThumbRY);  // radio convention: stick forward = negative
				out.axes[2] = s(g.sThumbLY);
				out.axes[3] = s(g.sThumbLX);
				out.axes[4] = g.bRightTrigger / 127.5 - 1.0;
				out.axes[5] = g.bLeftTrigger / 127.5 - 1.0;
				out.buttons = g.wButtons;
				out.connected = true;
				out.live = true;
				out.isGamepad = true;
				out.deviceName = "Gamepad " + std::to_string(i);
				return true;
			}
			return false;
		}
	}

	std::vector<std::string> ListJoysticks()
	{
		std::vector<std::string> out;
		int i = 0;
		for (const auto& f : Enumerate()) {
			out.push_back(std::to_string(i++) + ": " + f.name + " (" + std::to_string(f.axes) + " axes, " +
						  std::to_string(f.buttons) + " buttons)" + (LooksLikeGamepad(f.name) ? " [gamepad, ignored]" : ""));
		}
		return out;
	}

	void Prepare(const Selector& sel)
	{
		RawState now;
		if (g_devWanted && ReadDevice(now))
			return;
		Close();
		g_lastScan = std::chrono::steady_clock::now();
		Select(sel);
	}

	bool Poll(const Selector& sel, RawState& out)
	{
		out = {};
		const auto now = std::chrono::steady_clock::now();
		if (!g_dev && now - g_lastScan > std::chrono::seconds(2)) {
			g_lastScan = now;
			Select(sel);
		}

		if (g_dev) {
			if (ReadDevice(out))
				return true;
			Close();  // unplugged / Bluetooth dropped; look again later
			out = {};
		}

		if (sel.allowGamepad)
			return PollGamepad(out);
		return false;
	}
}
