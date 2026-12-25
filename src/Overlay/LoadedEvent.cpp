// "Gamescope-Ritz has loaded". See LoadedEvent.h.
//
// One idea: the program's icon is a small window, and it opens onto the game. The icon fades in, moves
// aside, and the name comes out from behind it as one piece. The line below runs down over exactly the
// time the message stands. Then the name goes back and the frame of the icon grows past the edges of
// the screen. Only the icon, the name and at the end the frame ever move. Reduced: it fades, the line
// runs down all the same. Off: it stands still, with a full line.
#include "LoadedEvent.h"

#include "Config/ConfigManager.h"
#include "Fonts.h"
#include "Palette.h"
#include "UI/AutoScale.h"
#include "UI/Kit.h"
#include "convar.h"
#include "steamcompmgr.hpp"

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <string>

namespace gamescope
{
	namespace
	{
		using namespace ui;

		constexpr const char *kName = "Gamescope-Ritz";
		constexpr const char *kHint = "Loaded. Open the menu with";

		std::atomic<int>  s_nFrozenMs{ -1 };
		std::atomic<bool> s_bReplay{ false }, s_bCovers{ false };

		ConCommand cc_overlay_e2_loaded( "overlay_e2_loaded",
			"Tests: the loaded animation. overlay_e2_loaded \"<ms>\" holds it at that time, \"play\" runs it once, \"off\" ends the hold.",
			[]( std::span<std::string_view> args )
			{
				const std::string s( args.size() > 1 ? args[ 1 ] : "play" );
				s_nFrozenMs = s == "play" || s == "off" ? -1 : std::max( 0, atoi( s.c_str() ) );
				s_bReplay = s == "play";
				force_repaint();
			} );

		// The same for light: this layer is drawn in sRGB but laid over the game in linear light, where
		// the game's own share in a light see-through tone gets lost. So weak tones get more.
		float Light( float a ) { return a + ( 1.0f - a ) * std::min( a, 0.15f ); }

		float Lerp( float a, float b, float t ) { return a + ( b - a ) * t; }

		// Everything is written for a screen of 1080 lines; the size of notifications counts too.
		float ScaleOf( const LoadedEvent &ev )
		{
			const config::OverlaySettings &o = config::LiveSettings().overlay;
			const float k = ev.flScale * UserScale( o.toast_scale, o.notification_scale, ev.flScale );
			return std::min( k, ev.vScreen.x * 0.94f / 700.0f );   // a narrow window: it still has to fit
		}

		struct Face { TypeSpec t; float flPx; };
		Face NameFace( float k ) { return { { Family::Sans, 600, 76.0f, 76.0f, -0.022f }, fonts::RasterSize( 76.0f * k * kEmToFont ) }; }
		Face HintFace( float k ) { return { { Family::Sans, 400, 18.0f, 18.0f, 0.0f }, fonts::RasterSize( 18.0f * k * kEmToFont ) }; }
		Face KeyFace( float k )  { return { { Family::Mono, 400, 15.0f, 15.0f, 0.0f }, fonts::RasterSize( 15.0f * k * kEmToFont ) }; }
		float Width( const Face &f, const char *psz ) { return kit::TextWidth( f.t, f.flPx, psz ); }
		// y is the base line.
		void DrawFace( ImDrawList *pDl, const Face &f, float x, float y, ImU32 col, const char *psz )
		{
			kit::Text( pDl, ImVec2( x, y - f.flPx * 1005.0f / 1300.0f ), f.t, f.flPx, col, psz );
		}

		void Stroke( ImDrawList *pDl, ImVec2 a, ImVec2 b, float flRound, ImU32 col, float flWidth )
		{
			pDl->PathRect( a, b, flRound );
			pDl->PathStroke( col, ImDrawFlags_Closed, flWidth );
		}

		// The dark tone over the whole screen, with a rounded hole in it.
		void DimAround( ImDrawList *pDl, ImVec2 vScreen, ImVec2 a, ImVec2 b, float r, ImU32 col )
		{
			const float x0 = std::clamp( a.x, 0.0f, vScreen.x ), x1 = std::clamp( b.x, 0.0f, vScreen.x ), y0 = std::clamp( a.y, 0.0f, vScreen.y ), y1 = std::clamp( b.y, 0.0f, vScreen.y );
			const ImDrawListFlags nFlags = pDl->Flags;
			pDl->Flags &= ~ImDrawListFlags_AntiAliasedFill;   // no seams between the parts; the frame covers their edge
			pDl->AddRectFilled( ImVec2( 0.0f, 0.0f ), ImVec2( vScreen.x, y0 ), col );
			pDl->AddRectFilled( ImVec2( 0.0f, y1 ), vScreen, col );
			pDl->AddRectFilled( ImVec2( 0.0f, y0 ), ImVec2( x0, y1 ), col );
			pDl->AddRectFilled( ImVec2( x1, y0 ), ImVec2( vScreen.x, y1 ), col );
			for ( int i = 0; i < 4; i++ )
			{
				const float sx = i & 1 ? 1.0f : -1.0f, sy = i & 2 ? 1.0f : -1.0f;
				const ImVec2 vCorner( sx > 0.0f ? b.x : a.x, sy > 0.0f ? b.y : a.y ), c( vCorner.x - sx * r, vCorner.y - sy * r );
				if ( vCorner.x <= 0.0f || vCorner.x >= vScreen.x || vCorner.y <= 0.0f || vCorner.y >= vScreen.y )
					continue;
				ImVec2 vLast( c.x + sx * r, c.y );
				for ( int j = 1; j <= 12; j++ )
				{
					const float f = (float)j / 12.0f * IM_PI * 0.5f;
					const ImVec2 v( c.x + sx * r * std::cos( f ), c.y + sy * r * std::sin( f ) );
					pDl->AddTriangleFilled( vCorner, vLast, v, col );
					vLast = v;
				}
			}
			pDl->Flags = nFlags;
		}

		// Not an ImGui window: no focus, no input, nothing it could take from the game.
		void Paint( ImDrawList *pDl, const LoadedEvent &ev )
		{
			const Animations eAnim = GetAnimations();
			const bool bFull = eAnim == Animations::Full, bOff = eAnim == Animations::Off;
			const float m = ev.flSeconds * 1000.0f, k = ScaleOf( ev ), flScreenW = ev.vScreen.x, flScreenH = ev.vScreen.y;
			const Face name = NameFace( k ), hint = HintFace( k ), key = KeyFace( k );
			const float s = 76.0f * k, q = 100.0f * k, flGap = 26.0f * k, nw = Width( name, kName ), W = q + flGap + nw;
			const float cx = flScreenW * 0.5f, cy = flScreenH * 0.46f, x1 = cx - W * 0.5f;
			const float flFade = bFull ? LoadedStep( m, 0, 420 ) : bOff ? 1.0f : LoadedStep( m, 0, 260 ) * ( 1.0f - LoadedStep( m, 2520, 2800 ) );
			// a: how far the name is out. o: how far the window is open.
			const float a = bFull ? LoadedStep( m, 520, 1220 ) * ( 1.0f - LoadedStep( m, 2960, 3380 ) ) : 1.0f, o = bFull ? LoadedStep( m, 3260, 4100 ) : 0.0f;
			s_bCovers = !bFull || m <= 3300.0f;

			const float X = Lerp( cx - q * 0.5f, x1, a ), Y = cy - q * 0.5f, u = q / 304.0f, M = 24.0f * k;
			const float fx0 = X + 16.0f * u, fy0 = Y + 56.0f * u, fw0 = 272.0f * u, fh0 = 192.0f * u;   // the icon's frame
			const auto Grow = [ o ]( float v, float z ) { return std::exp( Lerp( std::log( v ), std::log( z ), o ) ); };   // even to the eye
			const float w = Grow( fw0, flScreenW + 2.0f * M ), h = Grow( fh0, flScreenH + 2.0f * M );
			const float v = std::clamp( ( w - fw0 ) / ( flScreenW + 2.0f * M - fw0 ), 0.0f, 1.0f ), vh = std::clamp( ( h - fh0 ) / ( flScreenH + 2.0f * M - fh0 ), 0.0f, 1.0f );
			const float fx = Lerp( fx0, -M, v ), fy = Lerp( fy0, -M, vh ), r = Lerp( 40.0f * u, 18.0f * k, v ), lw = Lerp( 32.0f * u, 3.0f * k, std::min( 1.0f, o * 1.6f ) );

			// The composite blends in linear light, where a dark tone of .66 takes far less away than
			// the design's; the exponent makes the game as dark as drawn (HudStyles.cpp does the same).
			const ImU32 cDim = palette::OklchToImU32( 0.13f, 0.012f, SurfaceHue( palette::g_LiveTheme.flAccentHue ), 1.0f - std::pow( 1.0f - 0.66f * flFade, 2.2f ) );
			if ( o > 0.0f )
				DimAround( pDl, ev.vScreen, ImVec2( fx, fy ), ImVec2( fx + w, fy + h ), r, cDim );
			else
				pDl->AddRectFilled( ImVec2( 0.0f, 0.0f ), ev.vScreen, cDim );

			if ( a > 0.0f )
			{
				pDl->PushClipRect( ImVec2( X + q, 0.0f ), ev.vScreen );
				DrawFace( pDl, name, X + q + flGap - ( 1.0f - a ) * ( nw + flGap ), cy + s * 0.35f, WithAlpha( Col( Role::OnPane ), 0.96f * flFade ), kName );
				pDl->PopClipRect();
			}
			const float flIcon = Light( flFade * ( bFull ? LoadedStep( m, 60, 480 ) : 1.0f ) );
			if ( o > 0.0f )
			{
				DrawProgramIcon( pDl, ImVec2( X, Y ), q, 0.0f, flIcon * ( 1.0f - std::min( 1.0f, o * 3.2f ) ) );
				Stroke( pDl, ImVec2( fx, fy ), ImVec2( fx + w, fy + h ), r, Accent( 1.0f ), lw );
			}
			else
				DrawProgramIcon( pDl, ImVec2( X, Y ), q, flIcon, flIcon );

			const float b = bFull ? LoadedStep( m, 1080, 1420 ) * ( 1.0f - LoadedStep( m, 2820, 3060 ) ) : flFade;
			if ( b <= 0.0f )
				return;
			const float flLeft = bOff ? 1.0f : 1.0f - std::clamp( bFull ? ( m - 1220.0f ) / 1740.0f : ( m - 180.0f ) / 2440.0f, 0.0f, 1.0f );
			const float ly = cy + q * 0.5f + 34.0f * k, ty = ly + 42.0f * k;
			pDl->AddRectFilled( ImVec2( x1, ly ), ImVec2( x1 + W, ly + 3.0f * k ), palette::White( Light( 0.16f * b ) ), 1.5f * k );
			if ( W * flLeft >= 1.0f )
				pDl->AddRectFilled( ImVec2( x1, ly ), ImVec2( x1 + W * flLeft, ly + 3.0f * k ), Accent( b ), 1.5f * k );
			// One chord only, and the live one: a list of every way in teaches none of them.
			const float wHint = Width( hint, kHint ), wKey = Width( key, ev.pszHotkey ), kx = x1 + wHint + 11.0f * k;
			DrawFace( pDl, hint, x1, ty, IM_COL32( 248, 250, 252, (int)( 0.84f * b * 255.0f + 0.5f ) ), kHint );
			pDl->AddRectFilled( ImVec2( kx, ty - 20.0f * k ), ImVec2( kx + wKey + 20.0f * k, ty + 8.0f * k ), palette::White( Light( 0.15f * b ) ), 6.0f * k );
			DrawFace( pDl, key, kx + 10.0f * k, ty - 0.8f * k, palette::White( b ), ev.pszHotkey );
		}

		void Warm( ImDrawList *pDl, const LoadedEvent &ev )
		{
			const float k = ScaleOf( ev );
			// Opaque: a colour without alpha is not drawn and bakes nothing.
			DrawFace( pDl, NameFace( k ), 0.0f, 100.0f * k, IM_COL32_WHITE, kName );
			DrawFace( pDl, HintFace( k ), 0.0f, 100.0f * k, IM_COL32_WHITE, kHint );
			DrawFace( pDl, KeyFace( k ), 0.0f, 100.0f * k, IM_COL32_WHITE, ev.pszHotkey );
		}
	}

	void DrawProgramIcon( ImDrawList *pDl, ImVec2 pos, float q, float flFrame, float flBlock )
	{
		const float k = q / 304.0f;   // icon.svg's own units; the screen in it starts at 104, 104
		const auto At = [ & ]( float x, float y ) { return ImVec2( pos.x + ( x - 104.0f ) * k, pos.y + ( y - 104.0f ) * k ); };
		if ( flFrame > 0.0f )
			Stroke( pDl, At( 120.0f, 160.0f ), At( 392.0f, 352.0f ), 40.0f * k, ui::Accent( flFrame ), 32.0f * k );
		if ( flBlock > 0.0f )
			pDl->AddRectFilled( At( 192.0f, 212.0f ), At( 320.0f, 300.0f ), ui::Dim( ui::Col( ui::Role::IconBlock ), flBlock ), 20.0f * k );
	}

	const LoadedPainter &GetLoadedPainter()
	{
		static constexpr LoadedPainter kFull{ 0.0f, 4.1f, 0.0f, &Paint, &Warm }, kStill{ 0.0f, 2.8f, 0.0f, &Paint, &Warm };
		return ui::GetAnimations() == ui::Animations::Full ? kFull : kStill;
	}

	int  LoadedEvent_FrozenMs()     { return s_nFrozenMs; }
	bool LoadedEvent_TakeReplay()   { return s_bReplay.exchange( false ); }
	bool LoadedEvent_CoversMiddle() { return s_bCovers; }
	void LoadedEvent_Over()         { s_bCovers = false; }
}
