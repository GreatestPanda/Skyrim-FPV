#pragma once
// The shapes and lettering everything the mod draws is made of. Needs Dear ImGui.

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace sf::overlay
{
	inline constexpr ImU32 kBack = IM_COL32(0, 0, 0, 150);
	inline constexpr ImU32 kFrame = IM_COL32(210, 210, 200, 190);
	inline constexpr ImU32 kText = IM_COL32(235, 235, 225, 235);
	inline constexpr ImU32 kShadow = IM_COL32(0, 0, 0, 200);

	inline ImU32 Faded(ImU32 a_color, float a_by)
	{
		const auto alpha = static_cast<ImU32>(static_cast<float>(a_color >> IM_COL32_A_SHIFT) * std::clamp(a_by, 0.0f, 1.0f));
		return (a_color & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT);
	}

	// Skyrim-style bar: a long hexagon with pointed ends.
	inline void BarShape(ImDrawList* dl, float cx, float cy, float halfW, float h, ImU32 col, bool filled, float thickness = 1.0f)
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

	inline void ShadowedText(ImDrawList* dl, ImFont* font, float size, ImVec2 p, ImU32 col, const char* text, const char* end = nullptr)
	{
		dl->AddText(font, size, { p.x + 1.5f, p.y + 1.5f }, kShadow, text, end);
		dl->AddText(font, size, p, col, text, end);
	}

	inline void CenteredText(ImDrawList* dl, ImFont* font, float size, float cx, float y, ImU32 col, const char* text)
	{
		const ImVec2 sz = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
		ShadowedText(dl, font, size, { std::floor(cx - sz.x * 0.5f), std::floor(y) }, col, text);
	}

	// Up to a_right.
	inline void RightText(ImDrawList* dl, ImFont* font, float size, float right, float y, ImU32 col, const char* text)
	{
		ShadowedText(dl, font, size, { std::floor(right - font->CalcTextSizeA(size, FLT_MAX, 0.0f, text).x), std::floor(y) }, col, text);
	}

	// Up to a_right as well: capitals with some air between them, like Skyrim's own titles.
	inline void RightTitle(ImDrawList* dl, ImFont* font, float size, float right, float y, ImU32 col, const char* text)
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

	// One stick gimbal: a square with center cross-hairs and a dot where the stick is.
	inline void Gimbal(ImDrawList* dl, float cx, float cy, float half, float x, float y, ImU32 dot, float scale)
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
}
