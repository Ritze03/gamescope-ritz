// The frame generation stats overlay's text (pure: no ImGui, no gamescope globals, so the
// unit test needs no other sources). The drawing and the number gathering are
// Overlay/FgStats.cpp. NOT part of the HUD: superdoc/features/fps-display.md.
#pragma once

#include <cstdio>
#include <string>
#include <vector>

struct ImDrawList;

namespace fgstats
{
	// Every number and string the block shows. A number < 0 is "not known" and prints as "-",
	// never as a 0 pretending to be a measurement.
	struct Input
	{
		std::string sMotion;               // "V1", "V2", "Learned", "V3", V4Label() ("V4.0", "V4.0(off)")
		std::string sBlend;                // V3 Hybrid's BlendLabel() ("Fluidity", "Fluidity(off)"), "" = none
		std::string sV35;                  // V3.5's V35Label() ("V3.5", "V3.5(off)"), "" = not requested
		std::string sQuality;              // "Quality" / "Performance"
		std::string sFormat;               // the renderer's format tag ("10-bit"), "" = plain 8-bit
		std::string sModeText;             // "fixed 2x" / "target 280 fps" / "target display refresh"
		bool        bGenerating = false;
		float       flGameFps = -1.0f;
		float       flShownFps = -1.0f;
		float       flMultiplier = -1.0f;
		float       flDelayMs = -1.0f;
		float       flDiscardedPerSec = -1.0f;
		float       flEstimateMs = -1.0f;  // the library's GPU timestamps, last values
		float       flSynthMs = -1.0f;
		float       flPairMs = -1.0f;
		float       flUiMs = -1.0f;
		std::string sUiProtection;         // "Off" / "Crosshair" / "Crosshair V2" / "Whole screen" / "Whole screen V2"
		std::string sView;                 // the Debug view's name ("Motion map"), "" = none (Off)
		bool        bViewRefused = false;  // the wanted view could not be drawn (the library lacks it)
		std::string sReason;               // why it is not generating ("" = none)
		std::string sMouse, sMouseNumbers; // Mouse warp's state and numbers, "" = off
	};

	inline std::string Num( float fl, const char *pszFmt )
	{
		if ( fl < 0.0f )
			return "-";
		char sz[ 24 ];
		snprintf( sz, sizeof( sz ), pszFmt, (double)fl );
		return sz;
	}

	// 4 to 9 short plain-ASCII lines.
	inline std::vector<std::string> FormatLines( const Input &in )
	{
		std::vector<std::string> v;
		std::string s = in.sMotion;
		if ( !in.sBlend.empty() )
			s = ( in.sMotion.rfind( "V4", 0 ) == 0 ? in.sMotion : std::string( "V3" ) ) + " Hybrid " + in.sBlend;
		if ( !in.sV35.empty() )
			s += "   motion " + in.sV35;
		if ( !in.sQuality.empty() )
			s += "   " + in.sQuality;
		if ( !in.sFormat.empty() )
			s += "   " + in.sFormat;
		v.push_back( s );

		s = "game " + Num( in.flGameFps, "%.0f" ) + " -> shown " + Num( in.flShownFps, "%.0f" ) + " fps";
		s += in.bGenerating ? "   " + Num( in.flMultiplier, "%.1f" ) + "x" : std::string( "   passing through" );
		if ( !in.sModeText.empty() )
			s += "   " + in.sModeText;
		v.push_back( s );

		v.push_back( "delay " + Num( in.flDelayMs, "%.1f" ) + " ms   discarded " + Num( in.flDiscardedPerSec, "%.1f" ) + "/s" );
		v.push_back( "FG GPU: estimate " + Num( in.flEstimateMs, "%.2f" ) + "  synth " + Num( in.flSynthMs, "%.2f" ) +
			"  pair " + Num( in.flPairMs, "%.2f" ) + "  UI " + Num( in.flUiMs, "%.2f" ) + " ms" );
		if ( !in.sUiProtection.empty() )
			v.push_back( "UI protection: " + in.sUiProtection );
		if ( !in.sView.empty() )
			v.push_back( "view: " + in.sView + ( in.bViewRefused ? " (not available)" : "" ) );
		if ( !in.bGenerating && !in.sReason.empty() )
			v.push_back( "not generating: " + in.sReason );
		if ( !in.sMouse.empty() )
		{
			v.push_back( "mouse warp: " + in.sMouse );
			v.push_back( in.sMouseNumbers );
		}
		return v;
	}

	// Whether the block is drawn at all. With frame generation off nothing is (no layer either), whatever asked for it.
	inline bool WantedRule( bool bFrameGen, bool bSwitch, bool bConVar )
	{
		return bFrameGen && ( bSwitch || bConVar );
	}

	// ---- the live half (FgStats.cpp; steamcompmgr thread draws) ----
	void SetEnabled( bool bEnabled );   // the settings switch (the lead wires `framegen.debug_stats` here); any thread
	bool Enabled();
	bool Wanted();                      // frame generation on && ( Enabled() || ConVar ritz_fg_stats != 0 )
	// Draws the block into `pList` (top left, `flYOffset` px lower to clear a top-left HUD readout).
	// Returns the block's bottom edge in px, or 0 when nothing was drawn.
	float Draw( ImDrawList *pList, float flDisplayW, float flDisplayH, float flYOffset );
}
