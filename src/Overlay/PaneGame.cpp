// The pictures with the running game in them: the Shaders effects before and after, the HUD, the
// crosshair, the zoom, the filters and the protection of frame generation. What is drawn over the
// game comes from the code that draws it for real (HudPreview.h, Crosshair.h, Zoom.h).
#include "PaneViews.h"

#include "Config/ConfigManager.h"
#include "Crosshair.h"
#include "FrameGen/FrameGenHost.h"
#include "HudLayout.h"
#include "HudPreview.h"
#include "LiveView.h"
#include "Keybinds.h"
#include "PaneFx.h"
#include "Palette.h"
#include "UI/Peek.h"
#include "PicturesKit.h"
#include "Zoom.h"
#include "main.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

namespace gamescope::overlay
{
	using namespace gamescope::ui;
	using palette::Black;
	using palette::White;
	using pic::Fmt;
	using A = Pane::Align;
	using At = Pane::At;

	namespace
	{
		constexpr const char *X = "\xc3\x97";     // the multiplication sign
		ImU32 T1() { return Col( Role::OnPane ); }
		float Mix( float a, float b, float t ) { return a + ( b - a ) * t; }
		bool Has( const Pane &p, const char *psz ) { return p.sSel.find( psz ) != std::string::npos; }
		std::string Percent( float fl ) { return std::to_string( (int)std::lround( fl * 100.0f ) ) + " %"; }
		// A number that glides by a factor: every step of a zoom then looks equally large.
		float GlideTimes( const Pane &p, const char *pszName, float fl ) { return std::exp( p.Glide( pszName, std::log( std::max( fl, 1e-3f ) ) ) ); }
		// One line at the bottom left; smaller if it would reach the "?".
		void Caption( const Pane &p, const std::string &s )
		{
			const bool bLow = p.h < 220.0f;
			const float x = bLow ? 12.0f : 18.0f, fs = bLow ? 12.5f : 13.5f, room = p.w - x - 34.0f;
			const float wd = p.TextW( s, { .s = fs, .bBold = true } );
			p.Text( x, p.h - ( bLow ? 10.0f : 16.0f ), s, { .s = wd > room ? fs * room / wd : fs, .c = T1(), .bBold = true } );
		}

		// ---- the Shaders effects ----------------------------------------------------
		const char *NoEffect() { return config::LiveSettings().reshade.enabled ? "No effect is on" : "Shaders are off"; }
		struct Effect { const char *pszRow, *pszName; LiveEffect e; bool bOn; };
		std::vector<Effect> Effects()
		{
			const auto &r = config::LiveSettings().reshade;
			return {
				{ "saturation", "Saturation", LiveEffect::Saturation, r.saturation.enabled }, { "vibrancy", "Vibrancy", LiveEffect::Vibrancy, r.vibrancy.enabled },
				{ "color_boost", "Color Boost", LiveEffect::ColorBoost, r.color_boost.enabled }, { "presharpen", "Pre-Sharpen", LiveEffect::PreSharpen, r.pre_sharpen.enabled },
				{ "sharpener", "Sharpener", LiveEffect::Sharpener, r.sharpener.enabled }, { "bloom", "Bloom", LiveEffect::Bloom, r.bloom.enabled },
				{ "shadow_lift", "Shadow Control", LiveEffect::ShadowControl, r.shadow_lift.enabled },
				{ "adaptive_brightness", "Adaptive Brightness", LiveEffect::AdaptiveBrightness, r.adaptive_brightness.enabled },
				{ "adaptive_gamma", "Adaptive Gamma", LiveEffect::AdaptiveGamma, r.adaptive_gamma.enabled },
				{ "adaptive_brightness_v2", "Adaptive Brightness V2", LiveEffect::AdaptiveBrightnessV2, r.adaptive_brightness_v2.enabled },
			};
		}
		std::vector<std::string> EffectsOn()
		{
			std::vector<std::string> v;
			if ( config::LiveSettings().reshade.enabled )
				for ( const Effect &e : Effects() )
					if ( e.bOn )
						v.push_back( e.pszName );
			return v;
		}
		// The effect the selected row belongs to: its switch or one of its values.
		std::optional<Effect> EffectOf( const std::string &sRow )
		{
			constexpr std::string_view kPage = "image.shaders.";
			if ( !sRow.starts_with( kPage ) )
				return {};
			const std::string s = sRow.substr( kPage.size(), sRow.find( '.', kPage.size() ) - kPage.size() );
			for ( const Effect &e : Effects() )
				if ( s == e.pszRow )
					return e;
			return {};
		}
		float s_flSplit = 0.5f;
	}
	void PaneGame_MenuOpened() { s_flSplit = 0.5f; }

	// Two pictures of the same moment. With an effect selected: everything that is on without it, and
	// with it, so that only this one is judged. Else: no effect, and all of them. Sharpening is judged at
	// whole pixels.
	void View_Split( Pane &p )
	{
		const std::vector<std::string> on = EffectsOn();
		const bool bSharp = Has( p, "sharp" );
		int nTimes = 1;
		const Pane::Cam cam = bSharp ? p.Pixels( &nTimes ) : p.Cover();
		const float w = p.w, h = p.h;
		if ( on.empty() )
		{
			if ( p.Game( cam ) )
				p.Label( w * 0.5f, 10.0f, NoEffect(), { .a = A::Center } );
			return;
		}
		const std::optional<Effect> one = EffectOf( p.sSel );
		LiveView_Compare( one && one->bOn ? one->e : LiveEffect::Nothing );
		if ( one && !one->bOn && !p.GameHdr() )
		{
			// Nothing to compare: the game as it is now, until the switch is turned.
			if ( p.Game( cam ) )
			{
				p.Label( w * 0.5f, 10.0f, std::string( one->pszName ) + " is off", { .a = A::Center } );
				if ( bSharp )
					p.Label( 10.0f, h - 32.0f, Fmt( "%d : 1", nTimes ), { .bEven = true } );
			}
			return;
		}
		const float flAt = w * p.Seg( 0.0f, 1.0f );
		const Pane::Drag d = p.Grab( "divider", s_flSplit * flAt - 12.0f, 0.0f, 24.0f, h, s_flSplit );
		if ( d )
			s_flSplit = std::clamp( d.v + d.dx / w, 0.04f, 0.96f );
		if ( p.Over( 0.0f, 0.0f, w, h ) && ImGui::IsMouseClicked( ImGuiMouseButton_Right ) )
			s_flSplit = 0.5f;
		if ( d )
			kit::SetGlide( ImGui::GetID( "line" ), kit::Whole( Px( w * s_flSplit - 1.0f ) ) / Scale() + 1.0f );
		// The line stands on whole pixels and glides between them.
		const float flEnd = kit::Whole( Px( w * s_flSplit - 1.0f ) ) / Scale() + 1.0f, x = flAt / w * p.Glide( "line", flEnd );
		if ( p.GameReady() && p.GameHdr() )
		{
			p.Game( cam );
			p.Label( w * 0.5f, 10.0f, "Effects do not run on an HDR game", { .a = A::Center } );
			return;
		}
		if ( !p.GameLive() )
		{
			p.Game( cam );      // the last picture there was, in one piece
			return;
		}
		if ( !p.Game( cam, false, 0.0f, x ) )
			return;
		p.Game( cam, true, x );
		if ( d.bHover || d )
			ImGui::SetMouseCursor( ImGuiMouseCursor_ResizeEW );

		p.Rect( x - 1.0f, 0.0f, 2.0f, h, White( 1.0f ) );
		p.Disc( x, h * 0.5f, d.bHover || d ? 15.0f : 13.0f, White( 1.0f ) );
		for ( const float s : { -1.0f, 1.0f } )
			p.Poly( { { x + s * 4.0f, h * 0.5f - 4.0f }, { x + s * 8.0f, h * 0.5f }, { x + s * 4.0f, h * 0.5f + 4.0f } }, IM_COL32( 0x1a, 0x1f, 0x26, 255 ), 1.75f );
		p.Tip( x - 9.0f, h * 0.5f - 15.0f, 18.0f, 30.0f, "Drag the line", "A right click puts it back in the middle. So does opening the menu again.", 0.7f );

		const auto List = [ & ]( const char *pszNot )
		{
			std::string sAll;
			for ( const std::string &s : on )
				if ( !pszNot || s != pszNot )
					sAll += ( sAll.empty() ? "" : ", " ) + s;
			return sAll;
		};
		const std::string sWith = one ? std::string( "With " ) + one->pszName : on.size() > 1 ? Fmt( "With %d effects", (int)on.size() ) : "With " + on[ 0 ];
		// In a narrow picture the name stands on the right only.
		const std::string sLong = one ? std::string( "Without " ) + one->pszName : "Without", sOthers = one ? List( one->pszName ) : "";
		const auto Wide = [ & ]( const std::string &t ) { return p.TextW( t, { .s = 12.5f } ) + 14.0f; };
		const std::string sWithout = Wide( sLong ) + 20.0f < x ? sLong : "Without";
		const std::string sLeft = !one ? "The game as it is." : sOthers.empty() ? "No other effect is on." : "Everything else stays on: " + sOthers + ".";
		const std::string sRight = !one ? List( nullptr ) + "." : sOthers.empty() ? std::string( "Only " ) + one->pszName + "." : "As the game is shown now: " + List( nullptr ) + ".";
		const float flWith = Wide( sWith ), flWithout = Wide( sWithout );
		p.flAlpha = p.Seg( 0.4f, 1.0f );
		if ( x > 80.0f )
		{
			p.Label( 10.0f, 10.0f, sWithout );
			p.Tip( 10.0f, 10.0f, flWithout, 22.0f, sWithout, sLeft, 0.7f );
		}
		if ( w - x > flWith + 20.0f )
		{
			p.Label( w - 10.0f, 10.0f, sWith, { .a = A::Right } );
			p.Tip( w - 10.0f - flWith, 10.0f, flWith, 22.0f, sWith, sRight, 0.7f );
		}
		if ( bSharp )
			p.Label( 10.0f, h - 32.0f, Fmt( "%d : 1", nTimes ), { .bEven = true } );
	}

	// The game as it stands on the screen with the split preview on or off.
	void View_ScreenSplit( Pane &p )
	{
		LiveView_Compare( LiveEffect::Nothing );
		const Pane::Cam cam = p.Cover();
		const bool bSplit = config::LiveSettings().reshade.preview_split && !p.GameHdr();
		const float x = p.Glide( "split", bSplit ? kit::Whole( Px( p.w * 0.5f - 1.0f ) ) / Scale() + 1.0f : 0.0f );
		if ( !p.Game( cam, true, x ) )
			return;
		p.Game( cam, false, 0.0f, x );
		if ( bSplit )
		{
			p.Rect( x - 1.0f, 0.0f, 2.0f, p.h, White( 1.0f ) );
			p.Label( 10.0f, 10.0f, "Without" );
			p.Label( p.w - 10.0f, 10.0f, "With effects", { .a = A::Right } );
		}
		else
			p.Label( 10.0f, 10.0f, p.GameHdr() ? "Effects do not run on an HDR game" : EffectsOn().empty() ? NoEffect() : "The whole game with effects" );
	}

	// ---- the HUD ---------------------------------------------------------------------
	// The camera stands in the HUD's corner, the HUD in its real size and the number enlarged. While
	// it is dragged the whole screen is shown, so that every place can be reached.
	void View_Hud( Pane &p )
	{
		const config::FpsDisplaySettings &c = config::LiveSettings().fps_display;
		const float w = p.w, h = p.h, u = 1.0f / Scale();
		const ImVec2 screen( (float)std::max( 1, (int)g_nOutputWidth ), (float)std::max( 1, (int)g_nOutputHeight ) );
		const pic::GameOnScreen game = pic::OnScreen();
		HudPlace place = HudPreview_Place();
		const ImVec2 size = HudPreview_Size();
		if ( size.x <= 0.0f || size.y <= 0.0f )
		{
			if ( p.Game( p.Cover() ) )
				p.Label( w * 0.5f, h - 34.0f, "Every value is off", { .a = A::Center } );
			return;
		}

		// z: base units a whole screen would be wide.
		const auto Fit = [ & ]( Pane::Cam q )
		{
			q.z = std::max( q.z, std::max( w, h * screen.x / screen.y ) );
			const float hx = std::min( 0.5f, w / q.z * 0.5f ), hy = std::min( 0.5f, h * screen.x / screen.y / q.z * 0.5f );
			q.cx = std::clamp( q.cx, hx, 1.0f - hx );
			q.cy = std::clamp( q.cy, hy, 1.0f - hy );
			return q;
		};
		const bool bNumber = c.style == "number";
		// Screen pixels per HUD pixel: enlarged until it is easy to read and still fits with its
		// surroundings. The letters are drawn that large; a pixel font only grows in whole steps.
		const float flFine = std::max( 1.0f, Scale() );
		float flTimes = bNumber ? std::min( 2.75f * flFine, w * 0.4f / ( size.x * u ) ) : std::min( { 1.65f * flFine, w * 0.78f / ( size.x * u ), h * 0.74f / ( size.y * u ) } );
		if ( c.font != "current" && flTimes > 1.0f )
			flTimes = std::floor( flTimes );
		static bool s_bDragging = false;
		const float flNear = screen.x * u * std::min( flTimes, std::max( 0.2f, w * 0.9f / ( size.x * u ) ) );
		Pane::Cam cam = Fit( { place.nHoriz * 0.5f, place.nVert * 0.5f, GlideTimes( p, "zoom", s_bDragging ? w : flNear ) } );
		cam.cx = std::clamp( p.Glide( "cx", place.nHoriz * 0.5f ), std::min( 0.5f, w / cam.z * 0.5f ), 1.0f - std::min( 0.5f, w / cam.z * 0.5f ) );
		cam.cy = std::clamp( p.Glide( "cy", place.nVert * 0.5f ), std::min( 0.5f, h * screen.x / screen.y / cam.z * 0.5f ), 1.0f - std::min( 0.5f, h * screen.x / screen.y / cam.z * 0.5f ) );
		const float k = cam.z / screen.x;      // base units per screen pixel
		const auto OnPane = [ & ]( ImVec2 v ) { return ImVec2( w * 0.5f + v.x * k - cam.cx * cam.z, h * 0.5f + v.y * k - cam.cy * screen.y * k ); };

		// The game where the scaler puts it on the screen, or a plain ground without a picture of it.
		const ImVec2 g0 = OnPane( ImVec2( ( screen.x - game.Width() ) * 0.5f, ( screen.y - game.Height() ) * 0.5f ) );
		const ImVec2 s0 = OnPane( ImVec2( 0, 0 ) );
		if ( p.GameReady() )
		{
			p.Rect( s0.x, s0.y, screen.x * k, screen.y * k, Black( 1.0f ) );
			p.GamePart( p.In( g0.x, g0.y, game.Width() * k, game.Height() * k ), 0.0f, 0.0f, w, h );
		}
		else
			p.Rect( s0.x, s0.y, screen.x * k, screen.y * k, White( 0.06f ) );

		// Drag it anywhere, but only while the Placement row is the selected one: the third of the
		// screen it is in decides the place, the rest the margin.
		ImVec2 at = OnPane( HudPreview_At( place, screen ) );
		const float hw = size.x * k, hh = size.y * k;
		const bool bPlace = hudlayout::Draggable( c.enabled, p.sSel );
		static HudPlace s_Before;
		const Pane::Drag d = bPlace ? p.Grab( "hud", at.x - 6.0f, at.y - 6.0f, hw + 12.0f, hh + 12.0f, 1.0f ) : Pane::Drag{};
		if ( d && !s_bDragging )
			s_Before = place;
		const bool bMoved = d && ( s_bDragging || std::hypot( d.dx, d.dy ) > 3.0f );
		if ( bMoved )
		{
			s_bDragging = true;
			const ImVec2 want( ( p.mx - w * 0.5f + cam.cx * cam.z ) / k - size.x * 0.5f, ( p.my - h * 0.5f + cam.cy * screen.y * k ) / k - size.y * 0.5f );
			if ( p.mx > -1e3f )
			{
				HudPlace q = place;
				// One margin for both edges: the nearer one counts, centred on both it stays.
				int nX = s_Before.nMarginX, nY = s_Before.nMarginY;
				hudlayout::DragAxis( std::clamp( want.x, 0.0f, std::max( 0.0f, screen.x - size.x ) ), size.x, screen.x, q.nHoriz, nX );
				hudlayout::DragAxis( std::clamp( want.y, 0.0f, std::max( 0.0f, screen.y - size.y ) ), size.y, screen.y, q.nVert, nY );
				q.nMarginX = q.nMarginY = q.nHoriz == 1 ? nY : q.nVert == 1 ? nX : std::min( nX, nY );
				if ( q.nHoriz != place.nHoriz || q.nVert != place.nVert || q.nMarginX != place.nMarginX || q.nMarginY != place.nMarginY )
					HudPreview_SetPlace( q );
				place = q;
				at = OnPane( HudPreview_At( place, screen ) );
			}
		}
		else if ( !d )
			s_bDragging = false;
		if ( s_bDragging )
			for ( int v = 0; v < 3; v++ )
				for ( int n = 0; n < 3; n++ )
				{
					HudPlace q = s_Before;
					q.nHoriz = n;
					q.nVert = v;
					const ImVec2 t = OnPane( HudPreview_At( q, screen ) );
					const bool bIn = n == place.nHoriz && v == place.nVert;
					p.Box( t.x, t.y, std::max( hw, 8.0f ), std::max( hh, 5.0f ), bIn ? Accent( 1.0f ) : White( 0.5f ), 1.5f, 3.0f );
				}
		else if ( d.bHover )
		{
			p.Box( at.x - 5.0f, at.y - 5.0f, hw + 10.0f, hh + 10.0f, White( 0.6f ), 1.5f, 5.0f );
			ImGui::SetMouseCursor( ImGuiMouseCursor_Hand );
		}

		const int nFps = HudPreview_Fps(), nLimit = (int)std::lround( c.hide_above_fps );
		const bool bAbove = Has( p, "hide_above" ), bLag = Has( p, "lag_det" );
		const bool bGone = bAbove && c.hide_above_enabled && nFps > nLimit, bFixed = c.color_mode != "inverted";
		const float flShown = !c.enabled ? 0.28f : p.Glide( "shown", bGone ? 0.0f : 1.0f );
		const bool bInvert = !bFixed && p.GameReady() && panefx::Begin( kit::Dl(), panefx::Fx::Invert );
		HudPreview_Draw( kit::Dl(), p.Px( at.x, at.y ), k * Scale(), flShown, bLag && c.lag_detection_enabled && bFixed );
		if ( bInvert )
			panefx::End( kit::Dl() );

		// Game and HUD are enlarged alike; by how much, on the screen's pixels.
		if ( const float f = k * Scale(); !s_bDragging && std::fabs( f - 1.0f ) >= 0.05f )
			p.Label( 10.0f, place.nVert == 2 ? 12.0f : h - 34.0f, Fmt( f < 1.0f ? "%.2f %s the size" : "%.1f %s enlarged", f, X ), { .bEven = true } );

		// The margins, while they are what is being set.
		if ( c.enabled && !s_bDragging && Has( p, "margin" ) )
		{
			const bool bX = place.nHoriz != 1, bY = place.nVert != 1;
			const float mx = (float)place.nMarginX * k, my = (float)place.nMarginY * k, cx = at.x + hw * 0.5f, cy = at.y + hh * 0.5f;
			if ( bX && place.nMarginX > 0 )
				p.Measure( place.nHoriz == 0 ? at.x - mx : at.x + hw, cy, place.nHoriz == 0 ? at.x : at.x + hw + mx, cy, "" );
			if ( bY && place.nMarginY > 0 )
				p.Measure( cx, place.nVert == 0 ? at.y - my : at.y + hh, cx, place.nVert == 0 ? at.y : at.y + hh + my, "" );
			const std::string s = !bX && !bY ? "Centred, no margin here" : bX && bY && place.nMarginX != place.nMarginY
				? Fmt( "%d px to the side, %d px %s", place.nMarginX, place.nMarginY, place.nVert ? "to the lower edge" : "to the upper edge" )
				: Fmt( "%d px to the edge", bX ? place.nMarginX : place.nMarginY );
			p.Label( w * 0.5f, place.nVert == 2 ? 12.0f : h - 34.0f, s, { .a = A::Center, .bEven = true } );
		}
		p.Tip( at.x, at.y, hw, hh, bNumber ? "Frame rate" : "The HUD",
			( c.fps_shown == "both" ? "First what the game draws, then what reaches your screen." : c.fps_shown == "output" ? "How many frames reach your screen per second."
			  : "How many frames the game draws per second." ) + std::string( bPlace ? " Drag it to another place." : "" ), 0.7f );

		const auto Note = [ & ]( const std::string &s ) { p.Label( w * 0.5f, place.nVert == 2 ? 12.0f : h - 34.0f, s, { .a = A::Center, .bEven = true } ); };
		if ( !c.enabled )
			Note( "The HUD is off" );
		else if ( s_bDragging )
			Note( Fmt( "%s %s", ( const char *[] ){ "Top", "Middle", "Bottom" }[ place.nVert ], ( const char *[] ){ "left", "centre", "right" }[ place.nHoriz ] ) );
		else if ( bAbove )
			Note( !c.hide_above_enabled ? "It is always there" : bGone ? Fmt( "Gone: %d fps is more than %d", nFps, nLimit ) : Fmt( nFps < nLimit ? "Shown: %d fps is less than %d" : "Shown: %d fps is not more than %d", nFps, nLimit ) );
		else if ( bLag )
			Note( !bFixed ? "Only with Text colour Fixed" : c.lag_detection_enabled ? "This is how a stutter looks" : "A stutter changes nothing" );
	}

	// ---- the crosshair ---------------------------------------------------------------
	namespace
	{
		// Its real pixels around x0, y0 (device pixels), each n large.
		void CrosshairPixelsAt( ImVec2 c, float n, float flAlpha, const CrosshairFrame &fr, const crosshair::HideState &hs = {} )
		{
			ImDrawList *pDl = kit::Dl();
			const ImDrawListFlags nOld = pDl->Flags;
			pDl->Flags &= ~ImDrawListFlags_AntiAliasedFill;
			for ( const CrosshairPixels::Rect &r : Crosshair_Pixels( fr, hs ).rects )
				pDl->AddRectFilled( ImVec2( c.x + std::round( r.rc.x0 * n ), c.y + std::round( r.rc.y0 * n ) ), ImVec2( c.x + std::round( r.rc.x1 * n ), c.y + std::round( r.rc.y1 * n ) ), ui::Dim( r.col, flAlpha ) );
			pDl->Flags = nOld;
		}
		// The same over the game's picture under this camera. The composite mixes a see-through
		// crosshair with the game differently from the menu's own mixing (pane_fx_frag.frag).
		void CrosshairOnGame( Pane &p, const Pane::Cam &cam, ImVec2 c, float n, float flAlpha, const CrosshairFrame &fr )
		{
			const auto &rects = Crosshair_Pixels( fr, {} ).rects;
			const bool bClear = std::any_of( rects.begin(), rects.end(), [ & ]( const auto &r ) { return (float)( r.col >> IM_COL32_A_SHIFT ) * flAlpha < 254.5f; } );
			// While the menu clears for a look at the game its colours fade, and that mixing cannot.
			if ( !bClear || peek::Active() || !panefx::Begin( kit::Dl(), panefx::Fx::Blend ) )
				return CrosshairPixelsAt( c, n, flAlpha, fr );
			const ImVec2 o = p.Px( 0.0f, 0.0f );
			for ( const CrosshairPixels::Rect &r : rects )
				p.GamePart( cam, ( c.x + r.rc.x0 * n - o.x ) / Scale(), ( c.y + r.rc.y0 * n - o.y ) / Scale(), ( r.rc.x1 - r.rc.x0 ) * n / Scale(), ( r.rc.y1 - r.rc.y0 ) * n / Scale(), 0.0f, true, ui::Dim( r.col, flAlpha ) );
			panefx::End( kit::Dl() );
		}
		CrosshairFrame FrameNow( const pic::GameOnScreen &g )
		{
			CrosshairFrame fr;
			fr.flCenterX = g.flOutW * 0.5f - std::floor( g.flOutW * 0.5f );    // the middle of the screen is 0 or a half pixel
			fr.flCenterY = g.flOutH * 0.5f - std::floor( g.flOutH * 0.5f );
			const crosshair::ScaleRef ref = Crosshair_ScaleReference( g.uW, g.uH );
			fr.uGameWidth = ref.uWidth;
			fr.uGameHeight = ref.uHeight;
			fr.flGamePixelScaleX = crosshair::RefPixelScale( g.Width(), ref.uWidth );
			fr.flGamePixelScaleY = crosshair::RefPixelScale( g.Height(), ref.uHeight );
			return fr;
		}
	}

	// The pixels of the screen around its middle, enlarged by a whole number: the game, and on it
	// the crosshair exactly as it is drawn into the game.
	void View_Crosshair( Pane &p )
	{
		const config::CrosshairSettings &c = config::LiveSettings().crosshair;
		const pic::GameOnScreen g = pic::OnScreen();
		const CrosshairFrame fr = FrameNow( g );
		const float w = p.w, h = p.h, sx = c.apply_scaling ? fr.flGamePixelScaleX : 1.0f, sy = c.apply_scaling ? fr.flGamePixelScaleY : 1.0f;
		const float flReach = (float)( c.line_gap + c.line_length + 5 );
		// n: device pixels per pixel of the screen; z, zx, zy: base units. The same part of the
		// picture on every screen: whole base units first, then whole device pixels.
		const float n = std::max( 1.0f, std::round( Scale() * std::clamp( std::floor( std::min( w * 0.42f / sx, h * 0.40f / sy ) / flReach ), 3.0f, 26.0f ) ) );
		const float z = n / Scale(), zx = z * sx, zy = z * sy;
		const ImVec2 mid( std::floor( p.Px( w * 0.5f, 0.0f ).x ), std::floor( p.Px( 0.0f, h * 0.5f ).y ) );
		const float cx = ( mid.x - p.Px( 0.0f, 0.0f ).x ) / Scale() + fr.flCenterX * z, cy = ( mid.y - p.Px( 0.0f, 0.0f ).y ) / Scale() + fr.flCenterY * z;
		if ( !p.GameReady() )
		{
			p.Game( p.Cover() );
			return;
		}
		p.Rect( 0.0f, 0.0f, w, h, Black( 1.0f ) );
		const Pane::Cam cam = p.In( cx - g.Width() * z * 0.5f, cy - g.Height() * z * 0.5f, g.Width() * z, g.Height() * z );
		p.GamePart( cam, 0.0f, 0.0f, w, h );

		const float q = p.Seg( 0.3f, 1.0f );
		if ( z > 5.0f )
		{
			const float ox = std::fmod( cx - fr.flCenterX * z, z ), oy = std::fmod( cy - fr.flCenterY * z, z );
			p.flAlpha = q * 0.09f;
			for ( float x = ox; x < w; x += z ) p.Rect( x, 0.0f, 1.0f / Scale(), h, Black( 1.0f ) );
			for ( float y = oy; y < h; y += z ) p.Rect( 0.0f, y, w, 1.0f / Scale(), Black( 1.0f ) );
		}
		p.flAlpha = 1.0f;
		CrosshairOnGame( p, cam, mid, n, c.enabled ? 1.0f : 0.35f, fr );

		const float L = (float)c.line_length, G = (float)c.line_gap, W = (float)c.line_width, D = (float)c.dot_size, O = c.outline_enabled ? (float)c.outline_width : 0.0f;
		const auto Tip = [ & ]( float x, float y, float a, float b, const char *t, const std::string &s ) { p.Tip( cx + x * zx, cy + y * zy, a * zx, b * zy, t, s ); };
		if ( c.line_enabled )
		{
			const std::string s = Fmt( "%d long and %d wide, %d away from the middle.", c.line_length, c.line_width, c.line_gap );
			Tip( G, -W * 0.5f, L, W, "A line", s );
			Tip( -G - L, -W * 0.5f, L, W, "A line", s );
			if ( G > 1.0f )
				Tip( 0.0f, W * 0.5f + O, G, std::max( 2.0f, G * 0.5f ), "The gap", Fmt( "%d from the middle to every line.", c.line_gap ) );
		}
		if ( c.dot_enabled )
			Tip( -D * 0.5f, -D * 0.5f, D, D, "The dot", Fmt( "%d by %d, exactly in the middle of the screen.", c.dot_size, c.dot_size ) );

		p.flAlpha = q;
		const float y = cy - ( W * 0.5f + O ) * zy - 9.0f;
		if ( c.line_enabled )
		{
			if ( Has( p, "line_length" ) )
				p.Measure( cx + G * zx, y, cx + ( G + L ) * zx, y, Fmt( "%d px", c.line_length ) );
			if ( Has( p, "line_gap" ) && c.line_gap )
				p.Measure( cx, y, cx + G * zx, y, Fmt( "%d px", c.line_gap ) );
			if ( Has( p, "line_width" ) )
			{
				const float x = cx + ( G + L + O ) * zx + 9.0f;
				p.Measure( x, cy - W * 0.5f * zy, x, cy + W * 0.5f * zy, Fmt( "%d px", c.line_width ) );
			}
		}
		p.Label( 10.0f, 10.0f, !c.enabled ? "The crosshair is off"
			: Fmt( "%d %s enlarged", (int)n, X ) + ( c.apply_scaling ? Fmt( ", scaled from %u %s %u", fr.uGameWidth, X, fr.uGameHeight ) : "" ) );
	}

	// Five moments of hiding, and of coming back.
	void View_CrosshairHide( Pane &p )
	{
		const config::CrosshairSettings &c = config::LiveSettings().crosshair;
		const float w = p.w, h = p.h, P = h < 220 ? 14.0f : 20.0f, cw = ( w - 2.0f * P ) / 5.0f, ch = h * 0.27f, ty = h < 220 ? 7.0f : 11.0f;
		const float flReach = (float)( c.line_gap + c.line_length + 4 );
		CrosshairFrame fr;
		const float n = std::max( 1.0f, std::min( { 4.0f * Scale(), Px( cw * 0.36f ) / flReach, Px( ch * 0.42f ) / flReach } ) );
		const crosshair::HideMode eMode = crosshair::ParseHideMode( c.hide_mode );
		const float flShrink = crosshair::ShrinkSplit( (float)c.line_gap, (float)c.line_length );
		const bool bRun = c.hide_on_right_click;
		for ( int j = 0; j < 2; j++ )
		{
			const float y = j ? h * 0.565f : h * 0.16f;
			p.Text( P, y - ty, j ? "Let go" : "Right button down" );
			for ( int i = 0; i < 5; i++ )
			{
				const float q = (float)i / 4.0f, x = P + (float)i * cw;
				const float v = !bRun ? 0.0f : c.hide_time_ms <= 0 ? ( j ? 0.0f : i > 0 ? 1.0f : 0.0f ) : j ? ( c.hide_animate_back ? 1.0f - q : 0.0f ) : q;
				p.Rect( x, y, cw - 4.0f, ch, White( 0.06f ), 4.0f );
				p.Clip( x, y, cw - 4.0f, ch );
				const ImVec2 m = p.Px( x + ( cw - 4.0f ) * 0.5f, y + ch * 0.5f );
				CrosshairPixelsAt( ImVec2( std::floor( m.x ), std::floor( m.y ) ), n, 1.0f, fr, crosshair::EvaluateHide( eMode, v, flShrink ) );
				p.Unclip();
				p.Tip( x, y, cw - 4.0f, ch, Fmt( "After %d ms", (int)std::lround( q * (float)c.hide_time_ms ) ),
					!bRun ? "It stays: hiding is off." : v >= 0.999f ? "The crosshair is gone." : v <= 0.001f ? "The crosshair is there." : j ? "On its way back." : "On its way out." );
			}
		}
		p.Text( w - P, h * 0.16f - ty, Fmt( "%d ms", c.hide_time_ms ), { .c = T1(), .a = A::Right, .bEven = true } );
		const char *pszMode = eMode == crosshair::HideMode::Fade ? "Fade out" : eMode == crosshair::HideMode::Focus ? "Focus" : "Shrink";
		Caption( p, !c.line_enabled && !c.dot_enabled ? "The crosshair has no lines and no dot" : !bRun ? "It stays while you aim"
			: c.hide_animate_back ? std::string( pszMode ) + ", and back again" : std::string( pszMode ) + ", then back at once" );
	}

	// ---- the zoom --------------------------------------------------------------------
	// As in Zoom.cpp: first the shape appears in its final size (a tenth of the time), then the
	// picture in it grows; a black edge, the game around it untouched. For the key, the activation
	// and the fade it plays: the key goes down, the zoom comes, the key is let go.
	void View_Zoom( Pane &p )
	{
		const config::ZoomSettings &c = config::LiveSettings().zoom;
		const float w = p.w, h = p.h;
		const Pane::Cam cam = p.Cover();
		if ( !p.Game( cam ) )
			return;
		static double s_flStart = 0.0;
		static float s_flLast = 1.0f;
		if ( p.p < s_flLast )
			s_flStart = p.Now();
		s_flLast = p.p;

		const bool bKey = Has( p, "keybinds.zoom" ) || Has( p, "zoom.bind" ), bFade = Has( p, "zoom.fade" ), bConsume = Has( p, "consume_button" );
		const bool bPlay = bKey || bFade || bConsume || Has( p, "zoom.mode" ), bHold = c.mode != "toggle", bRun = bPlay && GetAnimations() == Animations::Full;
		const double D = c.fade_ms, I = 700.0, H1 = I + D + 900.0, t = bRun ? std::fmod( std::max( 0.0, p.Now() - s_flStart ), H1 + D + 400.0 ) : 0.0;
		const float q = !bRun ? std::clamp( p.p / 0.8f, 0.0f, 1.0f )
			: (float)std::clamp( t < H1 ? ( D > 0.0 ? ( t - I ) / D : t >= I ? 1.0 : 0.0 ) : D > 0.0 ? 1.0 - ( t - H1 ) / D : 0.0, 0.0, 1.0 );
		const bool bDown = !bRun ? bHold : bHold ? t >= I && t < H1 : ( t >= I && t < I + 160.0 ) || ( t >= H1 && t < H1 + 160.0 );

		const ImVec2 gs = p.GameSize();
		const bool bCircle = c.shape == "circle", bRect = c.shape == "rectangle";
		const float W = cam.z, H = cam.z * gs.y / gs.x, bh = p.Glide( "h", bRect ? c.height : c.size ) * H, bw = bRect ? p.Glide( "w", c.width ) * W : bh;
		const float flTimes = Mix( 1.0f, p.Glide( "f", c.factor ), std::clamp( ( q - 0.1f ) / 0.9f, 0.0f, 1.0f ) ), x = ( w - bw ) * 0.5f, y = ( h - bh ) * 0.5f;
		if ( q > 0.0f )
		{
			p.flAlpha = std::clamp( q / 0.1f, 0.0f, 1.0f );
			const float flRound = bCircle ? bh * 0.5f : 0.0f, flSharp = Zoom_SharpenAmount( c.sharpen );
			const bool bFx = flSharp > 0.0f && panefx::Begin( kit::Dl(), panefx::Fx::Unsharp );
			p.GamePart( { 0.5f, 0.5f, cam.z * flTimes }, x, y, bw, bh, flRound, true, bFx ? ImGui::ColorConvertFloat4ToU32( ImVec4( flSharp / kZoomSharpenMaxAmount, 0, 0, 1 ) ) : IM_COL32_WHITE );
			if ( bFx )
				panefx::End( kit::Dl() );
			p.Box( x, y, bw, bh, Black( 1.0f ), 1.5f, flRound );
		}
		p.Tip( x, y, bw, bh, "The enlarged part", bRect ? Percent( c.width ) + " of the width, " + Percent( c.height ) + " of the height." : Percent( c.size ) + " of the height of the game." );

		p.flAlpha = p.Seg( 0.5f, 1.0f );
		p.Label( 10.0f, 10.0f, !c.enabled ? "Zoom is off, this is a preview"
			: Fmt( std::fabs( c.factor * 10.0f - std::round( c.factor * 10.0f ) ) < 0.01f ? "%.1f %s larger" : "%.2f %s larger", c.factor, X ) + ( Has( p, "scroll_adjust" ) && c.scroll_adjust ? Fmt( ", the wheel changes it by %.2f", 0.25f ) : "" ), { .bEven = true } );
		if ( !bPlay )
			return;
		const std::string sKey = keybinds::ChordTextFor( keybinds::Action::Zoom );
		const bool bMouse = sKey.find( "MB" ) != std::string::npos || sKey.find( "Mouse" ) != std::string::npos;
		const Pane::Style key{ .s = 12.5f, .c = bDown ? Col( Role::Ink ) : T1(), .bEven = true };
		const float kw = p.TextW( sKey, key ) + 18.0f, ky = h - 34.0f;
		p.Rect( 10.0f, ky, kw, 24.0f, bDown ? Accent( 1.0f ) : Black( 0.66f ), 5.0f );
		p.Text( 19.0f, ky + 16.5f, sKey, key );
		p.Label( 16.0f + kw, ky + 1.0f, bFade ? ( c.fade_ms > 0 ? Fmt( "%d ms to appear, and to go", c.fade_ms ) : std::string( "At once" ) )
			: bConsume ? ( bMouse && !c.consume_button ? "The game gets it too" : "The game does not get it" ) : bHold ? "Hold" : "Press once, press again" );
	}

	// How far the aim travels on the screen for one and the same movement of the hand.
	void View_Aim( Pane &p )
	{
		const config::ZoomSettings &c = config::LiveSettings().zoom;
		const float w = p.w, h = p.h, P = h < 220 ? 14.0f : 20.0f, u = ( w - 2.0f * P - 8.0f ) / std::max( c.factor, 2.0f ), k = p.Seg( 0.0f, 0.9f );
		const float b = p.Glide( "aim", c.mouse_scale ? 1.0f : c.factor );
		const auto Bar = [ & ]( float y, float l, const char *pszName, float v, ImU32 col )
		{
			const std::string s = Fmt( "%.1f %s", v, X );
			p.Text( P, y - ( h < 220 ? 8.0f : 12.0f ), pszName );
			p.Text( w - P, y - ( h < 220 ? 8.0f : 12.0f ), s, { .c = T1(), .a = A::Right, .bEven = true } );
			p.Rect( P, y, w - 2.0f * P, 8.0f, White( 0.08f ), 4.0f );
			p.Rect( P, y, std::max( 8.0f, l * k ), 8.0f, col, 4.0f );
			p.Disc( P + std::max( 8.0f, l * k ), y + 4.0f, 7.0f, White( 1.0f ) );
			p.Tip( P, y - 8.0f, w - 2.0f * P, 24.0f, pszName, "The aim moves " + s + " as far." );
		};
		Bar( h * 0.30f, u, "Without zoom", 1.0f, White( 0.5f ) );
		Bar( h * 0.62f, u * b, "While zoomed", b, Accent( 1.0f ) );
		Caption( p, !c.mouse_scale ? p.w < 400.0f ? "The same hand movement goes further" : "The same hand movement goes further on the screen" : c.mouse_scale_hidden_only ? "Matched while the game hides its cursor" : "The same hand movement, the same distance" );
	}

	// ---- frame generation: what is protected --------------------------------------------
	namespace
	{
		struct HudPart { const char *pszName; float x, y, w, h; };
		// A stand-in for a game's own HUD: a map, a bar, a number.
		std::array<HudPart, 3> StandIn( const Pane &p )
		{
			const float u = p.h / 100.0f;
			return { HudPart{ "A map in the game", 5 * u, 5 * u, 22 * u, 22 * u }, HudPart{ "A health bar in the game", 5 * u, 86 * u, 40 * u, 7 * u },
			         HudPart{ "A number in the game", p.w - 36 * u, 75 * u, 30 * u, 11 * u } };
		}
		// The crosshair of a game, for which the one of this menu stands in, n device pixels a pixel.
		void StandInCrosshair( Pane &p, const Pane::Cam &cam, ImVec2 mid, float n )
		{
			CrosshairFrame fr;
			const ImVec2 gs = p.GameSize();
			fr.flCenterX = gs.x * 0.5f - std::floor( gs.x * 0.5f );
			fr.flCenterY = gs.y * 0.5f - std::floor( gs.y * 0.5f );
			CrosshairOnGame( p, cam, mid, n, 1.0f, fr );
		}
		void DrawStandIn( Pane &p, float a, float dx = 0.0f )
		{
			const float u = p.h / 100.0f, flOld = p.flAlpha;
			const auto [ m, l, b ] = StandIn( p );
			p.flAlpha *= a;
			p.Rect( dx + m.x, m.y, m.w, m.h, Black( 0.55f ), 3.0f );
			p.Box( dx + m.x, m.y, m.w, m.h, White( 0.8f ), 1.2f, 3.0f );
			p.Poly( { { dx + m.x + 4 * u, m.y + 17 * u }, { dx + m.x + 9 * u, m.y + 9 * u }, { dx + m.x + 16 * u, m.y + 13 * u } }, White( 0.7f ), 1.2f );
			p.Disc( dx + m.x + 11 * u, m.y + 11 * u, 1.5f * u, White( 1.0f ) );
			p.Rect( dx + l.x, l.y, l.w, l.h, Black( 0.55f ), 2.0f );
			p.Rect( dx + l.x + 1.5f * u, l.y + 1.5f * u, l.w * 0.68f, l.h - 3 * u, White( 0.9f ), 1.0f );
			p.Text( dx + b.x + b.w + 1.0f, b.y + b.h - u + 1.0f, "24 / 90", { .s = 9 * u, .c = Black( 0.6f ), .a = A::Right, .bBold = true, .bEven = true } );     // readable on a bright game
			p.Text( dx + b.x + b.w, b.y + b.h - u, "24 / 90", { .s = 9 * u, .c = White( 1.0f ), .a = A::Right, .bBold = true, .bEven = true } );
			p.flAlpha = flOld;
		}
	}

	void View_UiBox( Pane &p )
	{
		const config::FrameGenSettings &c = config::LiveSettings().framegen;
		const float w = p.w, h = p.h, cx = w * 0.5f, cy = h * 0.5f, k = p.p;
		if ( Has( p, "hud_prot" ) )
		{
			if ( !p.Game( p.Cover() ) )
				return;
			const int nLevel = c.hud_protection == "off" ? 0 : c.hud_protection == "normal" ? 1 : 2;
			const float q = p.Glide( "level", (float)nLevel );
			const auto Of = [ & ]( float a, float b, float d ) { return q < 1.0f ? Mix( a, b, q ) : Mix( b, d, q - 1.0f ); };
			const float flGhost = Of( 1.0f, 0.4f, 0.0f ), flWay = Of( 1.0f, 0.5f, 0.0f ), flBox = Of( 0.0f, 0.6f, 1.0f );
			p.Rect( 0.0f, 0.0f, w, h, Black( 0.30f * k ) );
			if ( flGhost > 0.01f )
			{
				DrawStandIn( p, 0.30f * flGhost, 6.0f * flWay );
				DrawStandIn( p, 0.22f * flGhost, -5.0f * flWay );
			}
			DrawStandIn( p, 1.0f );
			for ( const HudPart &m : StandIn( p ) )
			{
				if ( flBox > 0.01f && nLevel == 2 )
					p.Box( m.x - 5.0f, m.y - 5.0f, m.w + 10.0f, m.h + 10.0f, Accent( flBox ), 2.25f, 5.0f );
				else if ( flBox > 0.01f )
					p.DashBox( m.x - 5.0f, m.y - 5.0f, m.w + 10.0f, m.h + 10.0f, Accent( flBox ), 1.5f, 5.0f, 4.0f );
				p.Tip( m.x - 5.0f, m.y - 5.0f, m.w + 10.0f, m.h + 10.0f, m.pszName, nLevel ? "It stands still, so it is held steady while the scene moves." : "The motion of the scene drags it along a little." );
			}
			p.Label( cx, h - 34.0f, ( const char *[] ){ "It wobbles with the scene", "Held steady", "Held firmly" }[ nLevel ], { .a = A::Center } );
			return;
		}

		const bool bV2 = c.ui_protection == "crosshair_v2" || c.ui_protection == "whole_screen_v2", bOff = c.ui_protection == "off";
		if ( c.ui_protection == "whole_screen" || c.ui_protection == "whole_screen_v2" )
		{
			if ( !p.Game( p.Cover() ) )
				return;
			p.flAlpha = k;
			DrawStandIn( p, 1.0f );
			p.flAlpha = 1.0f;
			StandInCrosshair( p, p.Cover(), p.Px( cx, cy ), Px( std::max( 0.8f, p.Cover().z / p.GameSize().x ) ) );
			int i = 0;
			for ( const HudPart &m : StandIn( p ) )
			{
				const bool bIn = !( bV2 && i++ == 0 );
				if ( bIn )
					p.Box( m.x - 4.0f, m.y - 4.0f, m.w + 8.0f, m.h + 8.0f, Accent( 1.0f ), 1.5f, 4.0f );
				else
					p.DashBox( m.x - 4.0f, m.y - 4.0f, m.w + 8.0f, m.h + 8.0f, White( 0.5f ), 1.5f, 4.0f, 4.0f );
				p.Tip( m.x - 4.0f, m.y - 4.0f, m.w + 8.0f, m.h + 8.0f, m.pszName, bIn ? "It stands still, so it stays exact." : "Too wide and solid: the V2 kind protects thin things only." );
			}
			const float e = 1.0f + ( 1.0f - p.Seg( 0.0f, 1.0f ) ) * 0.5f, bw = ( w - 20.0f ) * e, bh = ( h - 20.0f ) * e;
			p.Box( cx - bw * 0.5f, cy - bh * 0.5f, bw, bh, Black( 0.4f * k ), 3.5f, 3.0f );
			if ( bV2 )
				p.DashBox( cx - bw * 0.5f, cy - bh * 0.5f, bw, bh, Accent( k ), 1.75f, 7.0f, 4.0f );
			else
				p.Box( cx - bw * 0.5f, cy - bh * 0.5f, bw, bh, Accent( k ), 1.75f, 3.0f );
			p.flAlpha = k;
			p.Label( cx, h - 34.0f, bV2 ? "Thin things that stand still" : "Everything that stands still", { .a = A::Center } );
			return;
		}

		// The crosshair box: the cut follows it, so it always fills about half the height and one
		// pixel of the game is a square you can count.
		if ( !p.GameReady() )
		{
			p.Game( p.Cover() );
			return;
		}
		const ImVec2 gs = p.GameSize();
		uint32_t uW = 0, uH = 0;
		fghost::UiBoxPixels( (uint32_t)gs.x, (uint32_t)gs.y, (int)std::lround( c.ui_box_height * 1000.0f ), &uW, &uH );
		const float flSide = (float)uW, flEdge = bOff ? 0.0f : bV2 ? 1.0f : 2.0f;     // what the library protects beyond the box
		const float n = h / GlideTimes( p, "cut", std::max( 48.0f, 2.0f * ( flSide + 2.0f * flEdge ) ) );
		const auto GX = [ & ]( float x ) { return cx + ( x - gs.x * 0.5f ) * n; };
		const auto GY = [ & ]( float y ) { return cy + ( y - gs.y * 0.5f ) * n; };
		const Pane::Cam cam{ 0.5f, 0.5f, gs.x * n };
		p.GamePart( cam, 0.0f, 0.0f, w, h );
		StandInCrosshair( p, cam, p.Px( GX( std::floor( gs.x * 0.5f ) ), GY( std::floor( gs.y * 0.5f ) ) ), Px( n ) );
		if ( const float flGrid = std::clamp( ( n - 3.0f ) / 3.0f, 0.0f, 1.0f ) * k; flGrid > 0.0f )
		{
			for ( float x = std::ceil( gs.x * 0.5f - cx / n ); GX( x ) < w; x++ ) p.Rect( GX( x ), 0.0f, 1.0f / Scale(), h, Black( 0.16f * flGrid ) );
			for ( float y = std::ceil( gs.y * 0.5f - cy / n ); GY( y ) < h; y++ ) p.Rect( 0.0f, GY( y ), w, 1.0f / Scale(), Black( 0.16f * flGrid ) );
		}
		if ( bOff )
		{
			p.Rect( 0.0f, 0.0f, w, h, Black( 0.45f * k ) );
			p.flAlpha = k;
			p.Label( cx, h - 34.0f, "Nothing is protected", { .a = A::Center } );
			return;
		}
		const float s = GlideTimes( p, "side", flSide ), e = p.Glide( "edge", flEdge );
		const bool bStill = std::fabs( s - flSide ) < 0.01f;
		const float l = bStill ? std::floor( ( gs.x - s ) * 0.5f ) : ( gs.x - s ) * 0.5f, u = bStill ? std::floor( ( gs.y - s ) * 0.5f ) : ( gs.y - s ) * 0.5f;
		const float bx = GX( l ), by = GY( u ), bw = s * n, ex = bx - e * n, ey = by - e * n, ew = bw + 2.0f * e * n;
		const ImU32 dark = Black( 0.45f * k );
		p.Rect( 0.0f, 0.0f, w, ey, dark );
		p.Rect( 0.0f, ey + ew, w, h - ey - ew, dark );
		p.Rect( 0.0f, ey, ex, ew, dark );
		p.Rect( ex + ew, ey, w - ex - ew, ew, dark );
		if ( e * n > 0.5f )
			p.Box( ex, ey, ew, ew, Accent( 0.55f * k ), 1.0f );
		p.Box( bx, by, bw, bw, Black( 0.7f * k ), 3.5f );
		if ( bV2 )
			p.DashBox( bx, by, bw, bw, Accent( k ), 1.75f, 7.0f, 4.0f );
		else
			p.Box( bx, by, bw, bw, Accent( k ), 1.75f );
		p.Tip( bx, by, bw, bw, "The box", Fmt( "%u by %u pixels of the game. Only in here the crosshair is looked for, so it must cover all of it.", uW, uW ) );
		p.flAlpha = k;
		p.Label( cx, h - 34.0f, Fmt( "%u %s %u pixels", uW, X, uW ), { .a = A::Center, .bEven = true } );
	}

	// ---- the filters ------------------------------------------------------------------
	// A small part of the game enlarged with the chosen filter, close enough to see its pixels. A
	// game that already fills the screen is halved first: then the filter has something to do.
	void View_Pixels( Pane &p )
	{
		const pic::GameOnScreen g = pic::OnScreen();
		const float w = p.w, h = p.h;
		if ( !p.GameReady() )
		{
			p.Game( p.Cover() );
			return;
		}
		const bool bSmall = g.flScaleX > 1.01f;
		const ImVec2 gs = p.GameSize();
		const float flPixels = std::min( 320.0f, gs.x / 14.0f );        // how many game pixels are seen across
		const Pane::Cam cam{ 0.5f, 0.55f, w / flPixels * gs.x };
		panefx::Fx eFx = panefx::Fx::Linear;
		const char *pszName = "linear: soft";
		switch ( UpscaleFilterInForce( g_wantedUpscaleFilter, config::UltraLowLatency() ) )
		{
			case GamescopeUpscaleFilter::NEAREST: eFx = panefx::Fx::Nearest; pszName = "nearest: hard pixels"; break;
			case GamescopeUpscaleFilter::PIXEL:   eFx = panefx::Fx::Pixel; pszName = "pixel: even pixels"; break;
			case GamescopeUpscaleFilter::FSR:     eFx = panefx::Fx::Fsr; pszName = "fsr: sharpened"; break;
			case GamescopeUpscaleFilter::NIS:     eFx = panefx::Fx::Nis; pszName = "nis: sharpened harder"; break;
			default: break;
		}
		const bool bSharp = eFx == panefx::Fx::Fsr || eFx == panefx::Fx::Nis;
		const float flTimes = bSmall ? g.flScaleX : 2.0f;
		p.flAlpha = p.Seg( 0.0f, 0.6f );
		const bool bFx = panefx::Begin( kit::Dl(), eFx );
		p.GamePart( cam, 0.0f, 0.0f, w, h, 0.0f, true, bFx ? panefx::FilterParams( (float)g_upscaleFilterSharpness / 20.0f, !bSmall, flTimes ) : IM_COL32_WHITE );
		if ( bFx )
			panefx::End( kit::Dl() );
		p.Label( 10.0f, 10.0f, pszName + ( bSharp ? Fmt( ", %d %%", ( 20 - g_upscaleFilterSharpness ) * 5 ) : std::string() ), { .bEven = true } );
		p.Label( 10.0f, h - 32.0f, bSmall ? Fmt( "The game, %u %s %u, close up", g.uW, X, g.uH ) : "Example, a small game, close up", { .bEven = true } );
	}
}
