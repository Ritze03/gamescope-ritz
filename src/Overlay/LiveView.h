// LiveView.h -- the running game as a picture inside the menu (superdoc/features/live-picture.md,
// examples in superdoc/ui/THEME-API.md section 9).
//
// The game's own frame: no menu, no HUD, no crosshair, no blur, no darkening, before the scaling
// to the screen, and both without and with the Shaders effects. HDR games and video formats are
// converted to SDR. One paint old, at the game's own rate (at most about 75 a second), copied on
// the graphics card at the size it is drawn in, and only while one of the calls below is made
// every frame. Nothing waits. Paint thread, inside the settings overlay's ImGui frame.
//
// Most pictures need one call:
//     LiveView_Draw( pDl, rc );                                     // the whole game, fills rc
//     LiveView_Draw( pDl, rc, { .flZoom = 8.0f } );                 // the middle, 8x, hard pixels
//     LiveView_Draw( pDl, rc, { .flSplit = 0.5f } );                // left without the effects
#pragma once

#include <cstdint>
#include <span>

#include "imgui.h"
#include "imgui_internal.h"   // ImRect

#include "LiveViewMath.h"

namespace gamescope::overlay
{
	enum class LiveSource { Whole, Crop };

	struct LivePicture
	{
		bool         bReady = false;        // == Live; else show pszReason, or the still
		const char  *pszReason = "";
		ImTextureRef texBefore, texAfter;   // for ImDrawList::AddImage; the same with no effect on
		ImVec2       uvMax;                 // the picture's bottom right in both; the top left is 0,0
		int          nWidth = 0, nHeight = 0;   // picture pixels; 0 = there is none, not even an old one
		int          nGameWidth = 0, nGameHeight = 0;
		bool         bEffects = false;      // an effect is on, before and after differ

		LiveStatus   eStatus = LiveStatus::Starting;
		ImRect       rcGame;                // the game pixels in the picture (all of them for Whole)
		float        flShown = 0.0f;        // seconds since the first picture after the menu asked, for a fade in
		uint64_t     ulFrame = 0;           // which game frame; changes with each new one
		uint64_t     ulFrameNs = 0;         // when the game had it ready

		bool   Has() const { return nWidth > 0; }
		// Where a point of the game (in game pixels) is in the textures.
		ImVec2 Uv( ImVec2 vGame ) const
		{
			return ImVec2( ( vGame.x - rcGame.Min.x ) / ImMax( rcGame.GetWidth(), 1.0f ) * uvMax.x,
			               ( vGame.y - rcGame.Min.y ) / ImMax( rcGame.GetHeight(), 1.0f ) * uvMax.y );
		}
	};

	// ---- one call draws it -------------------------------------------------------------
	struct LiveDraw
	{
		float       flZoom = 0.0f;                      // 0: the whole game. Else output pixels per game pixel around vCenter
		ImVec2      vCenter = ImVec2( 0.5f, 0.5f );     // 0..1 of the game
		bool        bCover = true;                      // whole game: fill rc and cut what is over; false: all of it, centred
		bool        bSmooth = false;                    // enlarged: soft instead of hard pixels
		float       flSplit = 0.0f;                     // 0..1, left of it without the Shaders effects
		float       flRounding = 0.0f;
		ImDrawFlags nRounding = 0;                      // ImDrawFlags_RoundCorners...
		ImU32       col = IM_COL32_WHITE;               // tint and opacity
		const char *pszId = "live";                     // several enlarged views in one window: one name each (4 at most)
	};
	struct LiveDrawn
	{
		bool        bDrawn = false;                     // false: nothing was drawn, paint a ground (see eStatus)
		LiveStatus  eStatus = LiveStatus::Starting;
		ImRect      rc;                                 // where the picture is
		ImRect      rcGame;                             // the game pixels seen there
		float       flZoom = 0.0f;                      // output pixels per game pixel
		const LivePicture *pPicture = nullptr;          // valid until the next frame

		ImVec2 ToScreen( ImVec2 vGame ) const
		{
			return ImVec2( rc.Min.x + ( vGame.x - rcGame.Min.x ) * flZoom, rc.Min.y + ( vGame.y - rcGame.Min.y ) * flZoom );
		}
	};
	// Fades in by itself when the picture first arrives.
	LiveDrawn LiveView_Draw( ImDrawList *pDl, const ImRect &rc, const LiveDraw &how = {} );

	// ---- for a painter of its own ------------------------------------------------------
	// Call it every frame the picture is shown.
	//
	// The whole game, sharp for a drawing up to vDrawn output pixels large (at most 1600 x 1000).
	// All callers share one picture, as large as the largest asks for.
	const LivePicture &LiveView_GetWhole( ImVec2 vDrawn );
	// vGame game pixels around vCenter (0..1), moved inside the frame at its edges: read rcGame or
	// use Uv(). One to one, or averaged down to vDrawn output pixels if given. One picture per id,
	// at most 4; past that the whole picture is returned, which Uv() works for just the same.
	const LivePicture &LiveView_GetRegion( const char *pszId, ImVec2 vCenter, ImVec2 vGame, ImVec2 vDrawn = ImVec2( 0, 0 ) );
	// The simple form. Whole: large enough for 960 x 600. Crop: up to 640 x 400 game pixels, one to one.
	const LivePicture &LiveView_Get( LiveSource eSource, float flCenterX = 0.5f, float flCenterY = 0.5f );

	// Ready-made: the whole frame fitted into rc (bars where the shapes differ), left of
	// flSplit (0..1) without the effects and right of it with them; 0 = all with, 1 = all without.
	// Crop is drawn in real pixels, centred, cut to rc. Returns where the picture is.
	ImRect LiveView_DrawCompare( const ImRect &rc, float flSplit, LiveSource eSource = LiveSource::Whole );

	// ---- successive frames -------------------------------------------------------------
	enum class LiveFrames
	{
		Game,    // what the game drew: its own frames, no effects, nothing made in between
		Shown,   // what the screen got: with effects, and with the frames made in between
	};
	struct LiveFrame
	{
		ImTextureRef tex;                      // draw with uv 0,0 to uvMax
		ImVec2       uvMax;
		int          nWidth = 0, nHeight = 0;
		uint64_t     ulNs = 0;                 // Game: when the game had it ready. Shown: when it was painted
		bool         bMade = false;            // made by Frame generation, not one of the game's
	};
	inline constexpr int kLiveFramesMax = 6;
	// The last nFrames (up to 6), oldest first, each fitting vDrawn output pixels (at most
	// 480 x 300); fewer while it fills. flEveryMs keeps only frames that far apart (0: every one).
	// bHold: keep what is there. Filled only while called every frame. Valid until the next call.
	std::span<const LiveFrame> LiveView_Frames( LiveFrames eWhat, int nFrames, ImVec2 vDrawn, float flEveryMs = 0.0f, bool bHold = false );
}
