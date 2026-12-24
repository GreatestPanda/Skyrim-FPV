#pragma once
// Draws the settings screen (Settings.h). Needs Dear ImGui.

#include "Settings.h"

struct ImDrawList;

namespace sf::overlay
{
	// a_solid: 0..1, while it fades in and out.
	void DrawSettings(ImDrawList* dl, const settings::View& a_view, float W, float H, float a_solid);
}
