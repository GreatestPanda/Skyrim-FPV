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

		// Capitals with some air between them, like Skyrim's own titles.
		void CenteredTitle(ImDrawList* dl, ImFont* font, float size, float cx, float y, ImU32 col, const char* text)
		{
			const float gap = size * 0.12f;
			float width = -gap;
			for (const char* c = text; *c; ++c)
				width += font->CalcTextSizeA(size, FLT_MAX, 0.0f, c, c + 1).x + gap;
			float x = cx - width * 0.5f;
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

		// Distance meter: fills from the centre as the drone gets further away; pulses red near its limit.
		void DrawRange(const Gauge& g, const Style& st, ImDrawList* dl, ImFont* font, float cx, float cy, float halfW, float barH,
			float nameSize, float scale, float timeSec)
		{
			const float frac = std::clamp(g.distance / g.range, 0.0f, 1.0f);
			const bool nearLimit = frac > 0.85f;
			const int alpha = nearLimit ? static_cast<int>(150.0f + 90.0f * std::sin(timeSec * 10.0f)) : 235;
			const ImU32 fill = nearLimit ? IM_COL32(225, 50, 40, alpha) : st.fill;

			CenteredTitle(dl, font, nameSize, cx, cy - barH * 0.5f - nameSize - 6.0f * scale, kText, st.title);
			BarShape(dl, cx, cy, halfW, barH, kBack, true);
			BarShape(dl, cx, cy, std::max(barH, halfW * frac) - 1.0f, barH - 3.0f * scale, fill, true);
			BarShape(dl, cx, cy, halfW, barH, kFrame, false, std::max(1.0f, 1.2f * scale));

			char line[64];
			std::snprintf(line, sizeof(line), "%.0f / %.0f m", g.distance, g.range);
			const float subSize = std::max(13.0f, 19.0f * scale);
			const float y = cy + barH * 0.5f + 5.0f * scale;
			CenteredText(dl, font, subSize, cx, y, kText, line);
			if (CanShow(g.weapon))
				CenteredText(dl, font, subSize, cx, y + subSize + 3.0f * scale, g.firing ? st.fillHi : kFrame, g.weapon.c_str());
		}

		void DrawGauge(const Gauge& g, float W, float H, float timeSec)
		{
			const Style& st = kStyles[std::clamp(g.kind, 0, 2)];
			const ImU32 kFill = st.fill;
			const ImU32 kFillHi = st.fillHi;
			auto* dl = ImGui::GetForegroundDrawList();
			auto* font = ImGui::GetFont();
			const float scale = H / 1080.0f;

			// Same place Skyrim shows an enemy's health: centred, just under the compass.
			const float cx = W * 0.5f;
			const float cy = H * 0.115f;
			const float halfW = W * 0.16f;
			const float barH = std::max(6.0f, 11.0f * scale);

			const float nameSize = std::max(14.0f, 24.0f * scale);
			if (g.range > 0.0f) {
				DrawRange(g, st, dl, font, cx, cy, halfW, barH, nameSize, scale, timeSec);
				return;
			}
			if (!g.showTimer) {
				// Unlimited flight: just the spell's name under the compass.
				CenteredTitle(dl, font, nameSize, cx, cy - nameSize * 0.5f, kText, st.title);
				return;
			}

			float pulse = 1.0f;
			if (g.secondsLeft < 20.0f)
				pulse = 0.55f + 0.45f * (0.5f + 0.5f * std::sin(timeSec * 6.0f));

			BarShape(dl, cx, cy, halfW, barH, kBack, true);
			const float frac = std::clamp(g.fraction, 0.0f, 1.0f);
			if (frac > 0.0f) {
				const float fillHalf = std::max(barH, halfW * frac);  // drains toward the centre
				auto a = [&](ImU32 c) {
					const auto alpha = static_cast<int>(((c >> IM_COL32_A_SHIFT) & 0xFF) * pulse);
					return (c & ~IM_COL32_A_MASK) | (static_cast<ImU32>(alpha) << IM_COL32_A_SHIFT);
				};
				BarShape(dl, cx, cy, fillHalf - 1.0f, barH - 3.0f * scale, a(kFill), true);
				dl->AddLine({ cx - fillHalf + barH * 0.5f, cy - barH * 0.25f }, { cx + fillHalf - barH * 0.5f, cy - barH * 0.25f },
					a(kFillHi), std::max(1.0f, 1.5f * scale));
			}
			BarShape(dl, cx, cy, halfW, barH, kFrame, false, std::max(1.0f, 1.2f * scale));

			CenteredTitle(dl, font, nameSize, cx, cy - barH * 0.5f - nameSize - 6.0f * scale, kText, st.title);

			char line[64];
			const int s = static_cast<int>(std::ceil(std::max(0.0f, g.secondsLeft)));
			std::snprintf(line, sizeof(line), "%d:%02d", s / 60, s % 60);
			const float subSize = std::max(13.0f, 19.0f * scale);
			CenteredText(dl, font, subSize, cx, cy + barH * 0.5f + 5.0f * scale, kText, line);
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
			constexpr float kFadeOut = 0.12f, kFadeIn = 0.3f;  // s
			const auto now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - std::exchange(g_lastFrame, now)).count(), 0.001f, 0.1f);
			Gauge g;
			{
				std::lock_guard lk(g_lock);
				if (now - g_gaugeSet < std::chrono::milliseconds(500))
					g = g_gauge;
			}
			g_veil = g.veil ? std::min(1.0f, g_veil + dt / kFadeOut) : std::max(0.0f, g_veil - dt / kFadeIn);
			if ((g.visible || g_veil > 0.0f) && g_device && !(a_flags & DXGI_PRESENT_TEST))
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
}
