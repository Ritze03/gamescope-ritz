// HudStyles.h -- measures and draws the HUD's styles (fps_display.style).
// Used by the HUD itself and by the settings page's previews, so they cannot disagree. See
// superdoc/features/hud-styles.md; the geometry is HudLayout.h's.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "../Config/ConfigSchema.h"
#include "HudPixelFont.h"
#include "HudSensors.h"

#include "imgui.h"

namespace gamescope::hudstyle
{
	enum class Style { Number, Strip, Panel };
	Style FromString( const std::string &s );
	const char *ToString( int n );

	// Everything on screen for one frame.
	struct Values
	{
		std::string sFps, sFpsPinned;       // as MeasureFpsModule() formats them
		ImU32 numberColor = 0;              // spike flip and opacity already applied
		ImU32 accentColor = 0;              // the same without the flip: marks a spike in the graph
		hudsensors::Snapshot sensors;
		bool bSample = false;               // made-up values and graph
		bool bEncodedBlend = false;         // drawn into the menu, not composited in linear light
	};

	// Plausible fixed values, for fps_display_force (screenshots, tests) and for the
	// preview while no game is running.
	Values SampleValues( std::string sFps, std::string sPinned, ImU32 color );

	// The sources the shown modules need (hudsensors::Read()).
	uint32_t WantedSources( const config::FpsDisplaySettings &cfg );

	// Bakes every glyph the current style can show (FpsDisplay_WarmUp()).
	void WarmGlyphs( const config::FpsDisplaySettings &cfg, ImDrawList *pDrawList );

	// The laid-out HUD: measure once, then place and draw.
	class Hud
	{
	public:
		Hud( const config::FpsDisplaySettings &cfg, const Values &v, int nHoriz );
		~Hud();
		ImVec2 Size() const;               // (0,0): no module is on
		void Draw( ImDrawList *pDrawList, ImVec2 origin ) const;
	private:
		struct Impl;
		Impl *m_p;
	};

	// ---- the Number style ----------------------------------------------------
	// The box around everything the line can draw: every digit in every place, the outline
	// included. Its size and `pen` (where the text starts in it) do not depend on the value.
	struct NumberBox { ImVec2 size{}, pen{}; };
	NumberBox LayOutNumber( const config::FpsDisplaySettings &cfg, const char *pszText, const char *pszPinned, int nHoriz );
	void DrawNumber( ImDrawList *pDrawList, ImVec2 origin, const config::FpsDisplaySettings &cfg, const NumberBox &box, const char *pszText, ImU32 color );
}
