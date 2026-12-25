// Frame.h -- where everything of the menu stands. One rule for every screen, no ImGui, tested in
// tests/test_overlay_ui.cpp. All numbers are base units (1 = 1 px at 1080p and UI scale 1).
//
// The right column depends on the window's size alone, never on the page or on what is selected, and
// the picture on top of it always is 16:9. The UI scale changes what is inside of the window, never the
// window's own size.
#pragma once

namespace gamescope::ui
{
	// Ctrl+I: the right column always, only while something is selected, never.
	enum class SideHost : unsigned char { Always, Selection, Never };

	inline constexpr float kMarginDefaultPct = 5.0f;    // OverlaySettings::outside_margin's default
	inline constexpr float kMarginMaxPct     = 25.0f;

	struct Frame
	{
		// The window, screen px.
		float x = 0.0f, y = 0.0f;
		// ... and base units from here on.
		float w = 0.0f, h = 0.0f;
		bool  bCompact = false;         // smaller type and steps
		bool  bIconRail = false;        // the rail without words

		// Fixed steps of the regular / compact menu.
		float rail, top, gut, gap, head, area, group, cap, px, small;
		float roomy[ 5 ], tight[ 3 ];   // row heights with and without the short explanation
		int   nRoomy, nTight;

		float side = 0.0f;              // the right column's width
		float pane = 0.0f;              // the picture's height
		bool  bSide = false;            // the right column is there
		bool  bDrawer = false;          // ... over the list, because there is no room beside it
		bool  bInline = false;          // no right column: parameters stand under their row
		float list = 0.0f;              // the list's width
		float view = 0.0f;              // the list's height
		bool  bTwo = false;             // room for two columns of cards

		float SideX() const { return w - side - gut; }
		float SideTop() const { return bDrawer ? gut : top; }
		float SideH() const { return bDrawer ? h - 2.0f * gut : h - top - gut; }
		float ColumnW() const { return ( list - gap ) * 0.5f; }

		// flScale: screen px per base unit; flUserScale: the UI scale setting's share of it.
		static Frame For( float flScreenW, float flScreenH, float flScale, float flUserScale,
		                  float flMarginPct, SideHost eHost, bool bSelected );
	};
}
