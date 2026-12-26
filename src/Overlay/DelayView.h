// DelayView.h -- the added delay as the menu shows it: the card on Display > General, the page Delay
// profiler, the small bar in the header, the line under the low-latency switches.
// Which number may be added to which is decided by delayprofile::Explain(), not here
// (superdoc/features/delay-profiler.md). Paint thread, inside the overlay's ImGui frame.
#pragma once

#include "UI/Registry.h"

#include "imgui.h"
#include "imgui_internal.h"   // ImRect

#include <string>

namespace gamescope::overlay
{
	// What a card shows below its caption: CardPicture::DelayShort, DelayProfiler and
	// the other parts of its page, FrameGenCost.
	// vPos: top left on the screen, flWidth: screen px. Returns the height; bDraw = false only
	// measures. *psGo becomes the row or area to go to when a link in it was clicked.
	float DelayCard( ui::CardPicture eWhat, ImVec2 vPos, float flWidth, bool bDraw, std::string *psGo = nullptr );

	// "Added delay 5.7 ms" and its parts as a small bar, for the header; drawn in the middle of
	// rc's height from its left. bWord: with "Added delay" before it. Returns the width used, screen px;
	// bDraw = false only measures.
	float DelayHeader( const ImRect &rc, bool bWord, bool bDraw );

	// "~1.4 ms less delay right now" for the three switches of Display > General > Low
	// latency, "" (0 high) for every other row. Goes under the row's explanation.
	float DelaySavingLine( const std::string &sRow, ImVec2 vPos, float flWidth, bool bDraw );
}
