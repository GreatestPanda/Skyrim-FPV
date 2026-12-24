#include "Overlay.h"

#include "HudFont.h"

#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include <Windows.h>
#include <d3d11.h>
#include <dxgi.h>

#include <imgui.h>
#include <imgui_impl_dx11.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <string>
#include <utility>

namespace sf::overlay
{
	namespace
	{
		using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);

		PresentFn g_origPresent{ nullptr };
		ID3D11Device* g_device{ nullptr };
		ID3D11DeviceContext* g_context{ nullptr };
		bool g_imguiTried{ false };
		bool g_imguiReady{ false };
		std::chrono::steady_clock::time_point g_lastFrame{};
		float g_veil{ 0.0f };  // how black it is right now

		std::mutex g_lock;
		Gauge g_gauge{};
		std::chrono::steady_clock::time_point g_gaugeSet{};
		std::chrono::steady_clock::time_point g_titleSet{};
		float g_titleTime{ 0.0f };  // s since the title screen came up
		float g_titleShown{ 0.0f };  // how solid the logo is right now

		struct Style
		{
			const char* title;
			ImU32 fill;
			ImU32 fillHi;
		};
		constexpr Style kStyles[3] = {
			{ "FPV TELEPORT", IM_COL32(185, 160, 255, 235), IM_COL32(240, 235, 255, 255) },
			{ "FPV KAMIKAZE", IM_COL32(255, 140, 50, 235), IM_COL32(255, 220, 150, 255) },
			{ "FPV BLASTER", IM_COL32(140, 210, 255, 235), IM_COL32(215, 245, 255, 255) },
		};
		constexpr ImU32 kBack = IM_COL32(0, 0, 0, 150);
		constexpr ImU32 kFrame = IM_COL32(210, 210, 200, 190);
		constexpr ImU32 kText = IM_COL32(235, 235, 225, 235);
		constexpr ImU32 kShadow = IM_COL32(0, 0, 0, 200);

		ImU32 Faded(ImU32 a_colour, float a_by)
		{
			const auto alpha = static_cast<ImU32>(static_cast<float>(a_colour >> IM_COL32_A_SHIFT) * std::clamp(a_by, 0.0f, 1.0f));
			return (a_colour & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT);
		}

		// Skyrim lays its own display out for 1280x720 and scales it to fit, 70 units in from the sides.
		float GameScale(float W, float H) { return std::min(W / 1280.0f, H / 720.0f); }
		constexpr float kGameMargin = 70.0f;

		// Skyrim-style bar: a long hexagon with pointed ends.
		void BarShape(ImDrawList* dl, float cx, float cy, float halfW, float h, ImU32 col, bool filled, float thickness = 1.0f)
		{
			const float t = h * 0.5f;  // tip length
			ImVec2 pts[6] = {
				{ cx - halfW, cy }, { cx - halfW + t, cy - h * 0.5f }, { cx + halfW - t, cy - h * 0.5f },
				{ cx + halfW, cy }, { cx + halfW - t, cy + h * 0.5f }, { cx - halfW + t, cy + h * 0.5f }
			};
			if (filled)
				dl->AddConvexPolyFilled(pts, 6, col);
			else
				dl->AddPolyline(pts, 6, col, ImDrawFlags_Closed, thickness);
		}

		void ShadowedText(ImDrawList* dl, ImFont* font, float size, ImVec2 p, ImU32 col, const char* text, const char* end = nullptr)
		{
			dl->AddText(font, size, { p.x + 1.5f, p.y + 1.5f }, kShadow, text, end);
			dl->AddText(font, size, p, col, text, end);
		}

		void CenteredText(ImDrawList* dl, ImFont* font, float size, float cx, float y, ImU32 col, const char* text)
		{
			const ImVec2 sz = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
			ShadowedText(dl, font, size, { std::floor(cx - sz.x * 0.5f), std::floor(y) }, col, text);
		}

		// Up to a_right.
		void RightText(ImDrawList* dl, ImFont* font, float size, float right, float y, ImU32 col, const char* text)
		{
			ShadowedText(dl, font, size, { std::floor(right - font->CalcTextSizeA(size, FLT_MAX, 0.0f, text).x), std::floor(y) }, col, text);
		}

		// Up to a_right as well: capitals with some air between them, like Skyrim's own titles.
		void RightTitle(ImDrawList* dl, ImFont* font, float size, float right, float y, ImU32 col, const char* text)
		{
			const float gap = size * 0.12f;
			float x = right + gap;
			for (const char* c = text; *c; ++c)
				x -= font->CalcTextSizeA(size, FLT_MAX, 0.0f, c, c + 1).x + gap;
			for (const char* c = text; *c; ++c) {
				ShadowedText(dl, font, size, { x, std::floor(y) }, col, c, c + 1);
				x += font->CalcTextSizeA(size, FLT_MAX, 0.0f, c, c + 1).x + gap;
			}
		}

		// The font has Western European letters. A spell's name in another alphabet would come out as boxes.
		bool CanShow(const std::string& a_text)
		{
			return !a_text.empty() && std::ranges::none_of(a_text, [](char c) { return static_cast<unsigned char>(c) > 0xC3; });
		}

		// The spell's name, with the distance or the time left below it. At the right edge, under the corner where
		// Skyrim names the place you're in: the middle belongs to the compass and the enemy's health, the left to
		// its messages, the bottom to the player's own bars.
		void DrawGauge(const Gauge& g, float W, float H, float timeSec)
		{
			const Style& st = kStyles[std::clamp(g.kind, 0, 2)];
			auto* dl = ImGui::GetForegroundDrawList();
			auto* font = ImGui::GetFont();
			const float scale = H / 1080.0f;
			const float right = W - kGameMargin * GameScale(W, H);
			const float nameSize = std::max(14.0f, 24.0f * scale);
			float y = 118.0f * GameScale(W, H);
			RightTitle(dl, font, nameSize, right, y, kText, st.title);
			const bool ranged = g.range > 0.0f;
			if (!ranged && !g.showTimer)
				return;  // nothing to measure

			char value[32], limit[32] = "";
			float full = std::clamp(g.fraction, 0.0f, 1.0f);
			ImU32 fill = st.fill;
			if (ranged) {
				std::snprintf(value, sizeof(value), "%.0f", g.distance);
				std::snprintf(limit, sizeof(limit), " / %.0f m", g.range);
				full = std::clamp(g.distance / g.range, 0.0f, 1.0f);
				if (full > 0.85f)  // nearly out of range
					fill = IM_COL32(225, 50, 40, static_cast<int>(150.0f + 90.0f * std::sin(timeSec * 10.0f)));
			} else {
				const int s = static_cast<int>(std::ceil(std::max(0.0f, g.secondsLeft)));
				std::snprintf(value, sizeof(value), "%d:%02d", s / 60, s % 60);
				if (g.secondsLeft < 20.0f)
					fill = Faded(fill, 0.775f + 0.225f * std::sin(timeSec * 6.0f));
			}

			// A small label, a big value.
			const float bigSize = std::max(26.0f, 46.0f * scale), smallSize = std::max(13.0f, 19.0f * scale);
			y += nameSize;
			const float limitWidth = font->CalcTextSizeA(smallSize, FLT_MAX, 0.0f, limit).x;
			RightText(dl, font, bigSize, right - limitWidth, y, kText, value);
			RightText(dl, font, smallSize, right, y + (bigSize - smallSize) * (logo::kAscent / logo::kFontHeight), kText, limit);

			const float width = 190.0f * GameScale(W, H), left = right - width;
			const float barH = std::max(6.0f, 11.0f * scale);
			y += bigSize + barH * 0.5f;
			BarShape(dl, right - width * 0.5f, y, width * 0.5f, barH, kBack, true);
			if (full > 0.0f) {
				const float half = std::max(barH, width * 0.5f * full);
				BarShape(dl, left + half, y, half - 1.0f, barH - 3.0f * scale, fill, true);
			}
			BarShape(dl, right - width * 0.5f, y, width * 0.5f, barH, kFrame, false, std::max(1.0f, 1.2f * scale));
			if (CanShow(g.weapon))
				RightText(dl, font, smallSize, right, y + barH * 0.5f + 5.0f * scale, g.firing ? st.fillHi : kFrame, g.weapon.c_str());
		}

		// One stick gimbal: a square with centre cross-hairs and a dot where the stick is.
		void Gimbal(ImDrawList* dl, float cx, float cy, float half, float x, float y, ImU32 dot, float scale)
		{
			const ImVec2 a{ cx - half, cy - half }, b{ cx + half, cy + half };
			dl->AddRectFilled(a, b, kBack, 3.0f * scale);
			dl->AddRect(a, b, kFrame, 3.0f * scale, 0, std::max(1.0f, 1.2f * scale));
			const ImU32 faint = IM_COL32(210, 210, 200, 70);
			dl->AddLine({ cx, cy - half + 3 }, { cx, cy + half - 3 }, faint, 1.0f);
			dl->AddLine({ cx - half + 3, cy }, { cx + half - 3, cy }, faint, 1.0f);
			const float px = cx + std::clamp(x, -1.0f, 1.0f) * (half - 5.0f * scale);
			const float py = cy - std::clamp(y, -1.0f, 1.0f) * (half - 5.0f * scale);
			dl->AddLine({ cx, cy }, { px, py }, IM_COL32(230, 230, 220, 120), std::max(1.0f, 1.5f * scale));
			dl->AddCircleFilled({ px, py }, std::max(3.0f, 6.0f * scale), dot);
			dl->AddCircle({ px, py }, std::max(3.0f, 6.0f * scale), IM_COL32(0, 0, 0, 180), 0, 1.0f);
		}

		// Mode 2 radio sticks: left = yaw / throttle, right = roll / pitch.
		void DrawSticks(const Gauge& g, float W, float H)
		{
			auto* dl = ImGui::GetForegroundDrawList();
			const float scale = H / 1080.0f;
			const float half = 55.0f * scale;
			const float cy = H * 0.80f;
			const float gap = 70.0f * scale;
			const ImU32 dot = kStyles[std::clamp(g.kind, 0, 2)].fillHi;
			Gimbal(dl, W * 0.5f - gap - half, cy, half, g.yaw, g.throttle * 2.0f - 1.0f, dot, scale);
			Gimbal(dl, W * 0.5f + gap + half, cy, half, g.roll, g.pitch, dot, scale);
			if (g.trigger)
				CenteredText(dl, ImGui::GetFont(), std::max(13.0f, 19.0f * scale), W * 0.5f, cy - 10.0f * scale, dot, "TRIGGER");
		}

		// Small pilot tag in the lower-left corner while the flight HUD is up.
		void DrawWatermark(float H)
		{
			auto* dl = ImGui::GetForegroundDrawList();
			auto* font = ImGui::GetFont();
			const float scale = H / 1080.0f;
			const float size = std::max(13.0f, 19.0f * scale);
			ShadowedText(dl, font, size, { std::floor(24.0f * scale), std::floor(H - size - 20.0f * scale) }, IM_COL32(235, 235, 225, 200), "SlowBlinkFPV");
		}

		// Calibration prompt: large centred text with a thin hold-progress bar under it.
		void DrawPrompt(const Gauge& g, float W, float H)
		{
			auto* dl = ImGui::GetForegroundDrawList();
			auto* font = ImGui::GetFont();
			const float scale = H / 1080.0f;
			const float y = H * 0.40f;
			const float pad = 22.0f * scale;
			const bool bar = g.promptProgress >= 0.0f;
			float size = std::max(18.0f, 32.0f * scale);
			ImVec2 sz = font->CalcTextSizeA(size, FLT_MAX, 0.0f, g.prompt.c_str());
			if (const float room = W * 0.94f - 2.0f * pad; sz.x > room) {
				size *= room / sz.x;
				sz = font->CalcTextSizeA(size, FLT_MAX, 0.0f, g.prompt.c_str());
			}
			dl->AddRectFilled({ W * 0.5f - sz.x * 0.5f - pad, y - pad }, { W * 0.5f + sz.x * 0.5f + pad, y + sz.y + pad * (bar ? 1.8f : 1.0f) },
				IM_COL32(0, 0, 0, 170), 6.0f * scale);
			CenteredText(dl, font, size, W * 0.5f, y, kText, g.prompt.c_str());
			if (!bar)
				return;
			const float half = std::max(60.0f, sz.x * 0.35f);
			const float by = y + sz.y + pad * 0.9f;
			BarShape(dl, W * 0.5f, by, half, std::max(5.0f, 8.0f * scale), kBack, true);
			const float p = std::clamp(g.promptProgress, 0.0f, 1.0f);
			if (p > 0.0f)
				BarShape(dl, W * 0.5f, by, std::max(8.0f * scale, half * p), std::max(4.0f, 6.0f * scale),
					kStyles[std::clamp(g.kind, 0, 2)].fill, true);
		}

		// The veil follows the gauge, so it can't get stuck: without news it fades away by itself.
		void DrawVeil(float W, float H)
		{
			if (g_veil > 0.0f)
				ImGui::GetForegroundDrawList()->AddRectFilled({ 0, 0 }, { W, H }, IM_COL32(0, 0, 0, static_cast<int>(255.0f * g_veil)));
		}

		// ---------------- the title screen ----------------

		// How far down the eye's lid is: -1 at the top of the eye, 1 at the bottom, shut.
		constexpr float kLidAtRest = -0.263f, kLidShut = 1.0f;

		// Shut while the logo fades in, then it opens, and from then on it blinks now and again.
		float Lid(float a_time)
		{
			constexpr float kWake = 0.8f, kEvery = 7.0f, kDown = 0.4f, kDark = 0.1f, kUp = 0.4f;
			const auto ease = [](float t) { return t = std::clamp(t, 0.0f, 1.0f), t * t * (3.0f - 2.0f * t); };
			const float since = std::fmod(a_time - kWake, kEvery);
			const float shut = a_time < kWake ? 1.0f :
				since < kUp ? 1.0f - ease(since / kUp) : ease((since - (kEvery - kDown - kDark)) / kDown);
			return kLidAtRest + (kLidShut - kLidAtRest) * shut;
		}

		// The eye that is the "o" in the logo, as assets/with-slowblink.svg has it: an amber disc with a slit for a
		// pupil, and a lid that banks ten degrees.
		void DrawEye(ImDrawList* dl, ImVec2 at, float radius, float lid, float solid)
		{
			constexpr ImU32 kBone = IM_COL32(240, 236, 228, 255), kIris = IM_COL32(255, 179, 26, 255), kCarbon = IM_COL32(13, 14, 16, 255);
			constexpr int kSteps = 24;
			constexpr float kPi = 3.14159265f, kBank = kPi / 18.0f, kBulge = 0.06f;
			if (lid >= 0.995f) {
				dl->AddCircleFilled(at, radius, Faded(kBone, solid));
				return;
			}
			const auto part = [](int i) { return static_cast<float>(i) / kSteps; };
			// x along the lid's edge, y down across it, both in eye radiuses
			const auto point = [&](float x, float y) {
				return ImVec2{ at.x + radius * (std::cos(kBank) * x + std::sin(kBank) * y), at.y + radius * (std::cos(kBank) * y - std::sin(kBank) * x) };
			};
			const auto edge = [&](float a_lid, float t) { return point(t * std::sqrt(1.0f - a_lid * a_lid), a_lid - kBulge * (1.0f - t * t)); };
			const auto rim = [&](float a) { return point(std::cos(a), std::sin(a)); };

			// Below the lid, and a little further up than what will be seen of it
			ImVec2 shape[2 * (kSteps + 1)];
			int n = 0;
			const float hidden = std::max(-0.98f, lid - 1.5f / radius), low = std::asin(hidden), high = std::asin(lid);
			for (int i = 0; i <= kSteps; ++i)
				shape[n++] = edge(hidden, 2.0f * part(i) - 1.0f);
			for (int i = 1; i < kSteps; ++i)
				shape[n++] = rim(low + (kPi - 2.0f * low) * part(i));
			dl->AddConvexPolyFilled(shape, n, Faded(kIris, solid));

			// The pupil: two curves from under the lid down to a point
			const auto curve = [&](const ImVec2 (&c)[4], int a_first) {
				for (int i = a_first; i <= kSteps; ++i) {
					const float t = part(i), u = 1.0f - t;
					const float k[4] = { u * u * u, 3 * u * u * t, 3 * u * t * t, t * t * t };
					ImVec2 p = at;
					for (int j = 0; j < 4; ++j)
						p.x += radius * k[j] * c[j].x, p.y += radius * k[j] * c[j].y;
					shape[n++] = p;
				}
			};
			n = 0;
			curve({ { 0.1099f, -0.6847f }, { 0.3556f, -0.2022f }, { 0.2536f, 0.4170f }, { 0.0f, 0.86f } }, 0);
			curve({ { 0.0f, 0.86f }, { -0.3290f, 0.4269f }, { -0.3020f, -0.1746f }, { -0.1023f, -0.6521f } }, 1);
			dl->AddConvexPolyFilled(shape, n, Faded(kCarbon, solid));

			// The lid, over both
			n = 0;
			for (int i = 0; i <= kSteps; ++i)
				shape[n++] = rim(kPi - high + (kPi + 2.0f * high) * part(i));
			for (int i = 1; i < kSteps; ++i)
				shape[n++] = edge(lid, 1.0f - 2.0f * part(i));
			dl->AddConcavePolyFilled(shape, n, Faded(kBone, solid));
		}

		// "with slowblink", low in the middle: Skyrim's own menu is at the right, Bethesda's name at the left.
		void DrawTitle(float W, float H, float solid)
		{
			auto* dl = ImGui::GetForegroundDrawList();
			auto* font = ImGui::GetFont();
			constexpr ImU32 kBone = IM_COL32(240, 236, 228, 255);
			const float unit = 0.046f * std::min(H, W * 0.625f) / 729.0f;  // the height of the "l"
			const ImVec2 at{ std::floor((W - logo::kWidth * unit) * 0.5f), std::floor(H * 0.92f) };  // where the letters stand
			const float size = logo::kFontHeight * unit, top = std::floor(at.y - logo::kAscent * unit);
			dl->AddText(font, size, { at.x, top }, Faded(kBone, solid), logo::kWith);
			dl->AddText(font, size, { at.x + logo::kSlowBlinkAt * unit, top }, Faded(kBone, solid), logo::kSlowBlink);
			DrawEye(dl, { at.x + logo::kEyeX * unit, at.y - logo::kEyeY * unit }, logo::kEyeRadius * unit, Lid(g_titleTime), solid);
		}

		void Draw(IDXGISwapChain* a_chain, const Gauge& g, float a_dt)
		{
			if (!g_imguiTried) {
				g_imguiTried = true;  // once: if it can't start, fly without a gauge
				g_device->GetImmediateContext(&g_context);
				ImGui::CreateContext();
				ImGui::GetIO().IniFilename = nullptr;
				ImGui::GetIO().LogFilename = nullptr;
				ImFontConfig font{};
				font.FontDataOwnedByAtlas = false;
				ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(kHudFont), sizeof(kHudFont), 24.0f, &font);
				g_imguiReady = ImGui_ImplDX11_Init(g_device, g_context);
			}
			DXGI_SWAP_CHAIN_DESC desc{};
			ID3D11Texture2D* back = nullptr;
			if (!g_imguiReady || FAILED(a_chain->GetDesc(&desc)) ||
				FAILED(a_chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))))
				return;
			ID3D11RenderTargetView* rtv = nullptr;
			if (SUCCEEDED(g_device->CreateRenderTargetView(back, nullptr, &rtv))) {
				auto& io = ImGui::GetIO();
				io.DisplaySize = { static_cast<float>(desc.BufferDesc.Width), static_cast<float>(desc.BufferDesc.Height) };
				io.DeltaTime = a_dt;
				ImGui_ImplDX11_NewFrame();
				ImGui::NewFrame();
				DrawVeil(io.DisplaySize.x, io.DisplaySize.y);
				if (g.visible) {
					DrawGauge(g, io.DisplaySize.x, io.DisplaySize.y, static_cast<float>(ImGui::GetTime()));
					if (g.showSticks)
						DrawSticks(g, io.DisplaySize.x, io.DisplaySize.y);
					if (!g.prompt.empty())
						DrawPrompt(g, io.DisplaySize.x, io.DisplaySize.y);
					DrawWatermark(io.DisplaySize.y);
				}
				if (g_titleShown > 0.0f)
					DrawTitle(io.DisplaySize.x, io.DisplaySize.y, g_titleShown);
				ImGui::Render();

				ID3D11RenderTargetView* oldRtv = nullptr;
				ID3D11DepthStencilView* oldDsv = nullptr;
				g_context->OMGetRenderTargets(1, &oldRtv, &oldDsv);
				g_context->OMSetRenderTargets(1, &rtv, nullptr);
				ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
				g_context->OMSetRenderTargets(1, &oldRtv, oldDsv);
				if (oldRtv)
					oldRtv->Release();
				if (oldDsv)
					oldDsv->Release();
				rtv->Release();
			}
			back->Release();
		}

		HRESULT STDMETHODCALLTYPE HookedPresent(IDXGISwapChain* a_self, UINT a_sync, UINT a_flags)
		{
			constexpr float kFadeOut = 0.12f, kFadeIn = 0.3f, kTitleIn = 0.6f, kTitleOut = 0.2f;  // s
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - std::exchange(g_lastFrame, now)).count(), 0.001f, 0.1f);
			Gauge g;
			bool title = false;
			{
				std::lock_guard lk(g_lock);
				if (now - g_gaugeSet < std::chrono::milliseconds(500))
					g = g_gauge;
				title = now - g_titleSet < std::chrono::milliseconds(300);
			}
			g_veil = g.veil ? std::min(1.0f, g_veil + dt / kFadeOut) : std::max(0.0f, g_veil - dt / kFadeIn);
			g_titleShown = title ? std::min(1.0f, g_titleShown + dt / kTitleIn) : std::max(0.0f, g_titleShown - dt / kTitleOut);
			g_titleTime = g_titleShown > 0.0f ? g_titleTime + dt : 0.0f;
			if ((g.visible || g_veil > 0.0f || g_titleShown > 0.0f) && g_device && !(a_flags & DXGI_PRESENT_TEST))
				Draw(a_self, g, dt);
			return g_origPresent(a_self, a_sync, a_flags);
		}
	}

	void Install(void* a_swapChain, void* a_device)
	{
		if (g_origPresent || !a_swapChain || !a_device)
			return;
		g_device = static_cast<ID3D11Device*>(a_device);
		auto** vtbl = *reinterpret_cast<void***>(a_swapChain);
		constexpr int kPresent = 8;  // IDXGISwapChain::Present
		DWORD old = 0;
		if (VirtualProtect(&vtbl[kPresent], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) {
			g_origPresent = reinterpret_cast<PresentFn>(vtbl[kPresent]);
			vtbl[kPresent] = reinterpret_cast<void*>(&HookedPresent);
			VirtualProtect(&vtbl[kPresent], sizeof(void*), old, &old);
		}
	}

	void SetGauge(const Gauge& a_gauge)
	{
		std::lock_guard lk(g_lock);
		g_gauge = a_gauge;
		g_gaugeSet = std::chrono::steady_clock::now();
	}

	void ShowTitle()
	{
		std::lock_guard lk(g_lock);
		g_titleSet = std::chrono::steady_clock::now();
	}
}
