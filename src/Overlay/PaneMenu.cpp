// The pictures of this menu in small, of the screen behind it, and of the pointer.
#include "PaneViews.h"

#include "Config/ConfigManager.h"
#include "Config/ThemeDefaults.h"
#include "CursorArt.h"
#include "Notifications.h"
#include "Palette.h"
#include "PanelCursor.h"
#include "PicturesKit.h"
#include "PointerMapping.h"
#include "UI/ShellState.h"
#include "main.hpp"

#include <algorithm>
#include <cmath>

extern float g_flMaxWindowScale;

namespace gamescope::overlay
{
	using namespace gamescope::ui;
	using palette::Black;
	using palette::White;
	using pic::Fmt;
	using A = Pane::Align;

	namespace
	{
		constexpr const char *X = "\xc3\x97";     // the multiplication sign
		ImU32 T1() { return Col( Role::OnPane ); }
		bool Has( const Pane &p, const char *psz ) { return p.sSel.find( psz ) != std::string::npos; }
		std::string Percent( float fl ) { return std::to_string( (int)std::lround( fl * 100.0f ) ) + " %"; }
		ImVec2 Screen() { return ImVec2( (float)std::max( 1, (int)g_nOutputWidth ), (float)std::max( 1, (int)g_nOutputHeight ) ); }
	}

	// The game's picture inside the screen, to scale, as the scaler puts it there.
	void View_Screen( Pane &p )
	{
		const pic::GameOnScreen g = pic::OnScreen();
		const float w = p.w, h = p.h;
		const bool bLow = h < 220.0f, bSame = g.uW == (uint32_t)g.flOutW && g.uH == (uint32_t)g.flOutH;
		// On a page where the game already fills the screen a scaler has nothing to do: an example.
		const bool bExample = Has( p, "scaler" ) && bSame;
		const float gw = bExample ? 1024.0f : (float)g.uW, gh = bExample ? 768.0f : (float)g.uH;
		float rx = g.flScaleX, ry = g.flScaleY;
		if ( bExample )
		{
			const ScalerRatios r = ComputeScalerRatios( g_wantedUpscaleScaler, g.flOutW, g.flOutH, gw, gh, gw, gh, g_flMaxWindowScale );
			rx = r.x;
			ry = r.y;
		}
		const float a = g.flOutW / g.flOutH, bh = std::min( h - ( bLow ? 48.0f : 68.0f ), ( w - 48.0f ) / a ), bw = bh * a, x = ( w - bw ) * 0.5f, y = bLow ? 10.0f : 18.0f;
		const float iw = p.Glide( "w", bw * gw * rx / g.flOutW ), ih = p.Glide( "h", bh * gh * ry / g.flOutH );
		const bool bBars = iw < bw - 2.0f || ih < bh - 2.0f;

		p.Rect( x, y, bw, bh, Black( 1.0f ), 4.0f );
		p.Tip( x, y, bw, bh, Fmt( "Your screen, %d %s %d", (int)g.flOutW, X, (int)g.flOutH ), bBars ? "What the game does not fill stays black." : "The game fills all of it." );
		// The live picture has the game's shape; the example shows its middle in 4:3.
		const ImVec2 gs = p.GameSize();
		const float flShape = gw / gh, flLive = gs.x / gs.y, cw = flShape < flLive ? iw * flLive / flShape : iw, ch = flShape > flLive ? ih * flShape / flLive : ih;
		const float x0 = std::max( x, w * 0.5f - iw * 0.5f ), x1 = std::min( x + bw, w * 0.5f + iw * 0.5f ), cy = y + bh * 0.5f, y0 = std::max( y, cy - ih * 0.5f ), y1 = std::min( y + bh, cy + ih * 0.5f );
		p.flAlpha = p.Seg( 0.0f, 0.7f );
		if ( !p.GamePart( p.In( w * 0.5f - cw * 0.5f, cy - ch * 0.5f, cw, ch ), x0, y0, x1 - x0, y1 - y0, bBars ? 0.0f : 4.0f ) )
			p.Rect( x0, y0, x1 - x0, y1 - y0, White( 0.14f ), bBars ? 0.0f : 4.0f );
		p.flAlpha = 1.0f;
		p.Box( x - 0.75f, y - 0.75f, bw + 1.5f, bh + 1.5f, White( 0.55f ), 1.5f, 5.0f );
		if ( bBars )
			p.Tip( x0, y0, x1 - x0, y1 - y0, Fmt( "The game, %d %s %d", (int)gw, X, (int)gh ),
				g_wantedUpscaleScaler == GamescopeUpscaleScaler::INTEGER ? "Enlarged in whole steps only." : "As large as it fits with its own shape." );

		p.flAlpha = p.Seg( 0.4f, 1.0f );
		if ( gw != g.flOutW || gh != g.flOutH )
		{
			const float fx = p.Glide( "px", std::min( 1.0f, gw / g.flOutW ) ), fy = p.Glide( "py", std::min( 1.0f, gh / g.flOutH ) ), qx = x + bw * ( 1.0f - fx ) * 0.5f, qy = y + bh * ( 1.0f - fy ) * 0.5f;
			p.DashBox( qx + 1.0f, qy + 1.0f, bw * fx - 2.0f, bh * fy - 2.0f, Accent( 1.0f ), 1.75f, 6.0f, 4.0f );
			p.Tip( qx, qy, bw * fx, bh * fy, Fmt( "%d %s %d pixels", (int)gw, X, (int)gh ), "This is how much of your screen the game would fill without being enlarged." );
		}
		if ( Has( p, "aspect" ) )
		{
			const std::pair<float, const char *> shapes[] = { { 16.0f / 9.0f, "16:9" }, { 16.0f / 10.0f, "16:10" }, { 4.0f / 3.0f, "4:3" }, { 5.0f / 4.0f, "5:4" }, { 21.5f / 9.0f, "21:9" }, { 32.0f / 9.0f, "32:9" } };
			std::string s = Fmt( "%.2f : 1", gw / gh );
			for ( const auto &[ fl, psz ] : shapes )
				if ( std::fabs( gw / gh - fl ) < 0.06f )
					s = psz;
			p.Label( w * 0.5f, cy - 11.0f, ( std::fabs( gw / gh - a ) < 0.02f ? "Native, " : "" ) + s, { .a = A::Center, .bEven = true } );
		}
		const Pane::Style left{ .c = T1(), .bEven = true };
		const std::string s = Fmt( "Screen %d %s %d", (int)g.flOutW, X, (int)g.flOutH ), s2 = Fmt( "%s %d %s %d", bExample ? "Example" : "Game", (int)gw, X, (int)gh );
		const float wd = p.TextW( s, left ) + p.TextW( s2, left ) + ( bLow ? 16.0f : 28.0f ), yb = y + bh + ( bLow ? 24.0f : 32.0f ), cx = w * 0.5f - ( bLow ? 10.0f : 0.0f );
		p.Text( cx - wd * 0.5f, yb, s, left );
		p.Text( cx + wd * 0.5f, yb, s2, { .c = bSame && !bExample ? T1() : Accent( 1.0f ), .a = A::Right, .bEven = true } );
	}

	// Every shape in the chosen colours, large; a click takes one. Below, the pointer in the size it
	// has in the menu.
	void View_Pointer( Pane &p )
	{
		const auto shapes = PointerShapes();
		const config::OverlaySettings &o = config::LiveSettings().overlay;
		const CursorPaint paint = CursorArt_Paint();
		const PointerShape &now = CursorArt_CurrentShape();
		const int n = (int)shapes.size();
		const float w = p.w, h = p.h;
		const bool bLow = h < 220.0f;
		const float P = bLow ? 12.0f : 18.0f, gap = bLow ? 8.0f : 10.0f, cw = ( w - 2.0f * P - (float)( n - 1 ) * gap ) / (float)n, ch = bLow ? h - 24.0f : h - 92.0f;
		const float s = std::min( cw * 0.42f, ch * 0.46f ) / 20.0f;      // the shapes are about 20 high
		// What it covers with its outline, which grows outwards, and without.
		const auto Extent = []( PointerShape q, float flStroke )
		{
			const std::vector<CursorPoint> outline = CursorMiteredOutline( q, flStroke );
			q.outline = outline;
			ImRect r( FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX );
			PointerShape corner = q;
			for ( corner.nTipVertex = 0; corner.nTipVertex < (int)q.outline.size(); corner.nTipVertex++ )
			{
				const CursorPoint c = q.outline[ corner.nTipVertex ], o = CursorTipOffset( corner, flStroke, true );
				r.Add( ImVec2( c.x + o.x, c.y + o.y ) );
			}
			return r;
		};
		// x, y: the top left of the shape; flScale in base units.
		const auto Draw = [ & ]( const PointerShape &shape, float x, float y, float flScale, float flStroke )
		{
			PointerShape q = shape;
			const std::vector<CursorPoint> outline = CursorMiteredOutline( shape, flStroke );
			q.outline = outline;
			CursorPaint c = paint;
			c.flStroke = flStroke;
			c.flScale = flScale * Scale();
			const CursorPoint hot = q.nTipVertex >= 0 && q.nTipVertex < (int)q.outline.size() ? q.outline[ q.nTipVertex ] : q.hot;
			const CursorPoint off = CursorTipOffset( q, c.flStroke * c.flScale, true );
			const ImVec2 at = p.Px( x + hot.x * flScale, y + hot.y * flScale );
			CursorArt_DrawShape( kit::Dl(), shape, c, at.x + off.x, at.y + off.y );
		};
		for ( int i = 0; i < n; i++ )
		{
			const float x = P + (float)i * ( cw + gap );
			const bool bNow = &shapes[ i ] == &now;
			bool bHover = false;
			if ( p.Click( shapes[ i ].pszId, x, P, cw, ch, &bHover ) && !bNow )
				PanelCursor_SetShape( shapes[ i ].pszId );
			p.flAlpha = p.Seg( (float)i * 0.1f, (float)i * 0.1f + 0.6f );
			p.Rect( x, P, cw, ch, bNow ? Accent( 0.20f ) : White( bHover ? 0.10f : 0.06f ), 9.0f );
			if ( bNow )
				p.Box( x + 0.75f, P + 0.75f, cw - 1.5f, ch - 1.5f, Accent( 1.0f ), 1.5f, 8.5f );
			// As large with a thick outline as with a thin one.
			const ImRect all = Extent( shapes[ i ], paint.flStroke );
			const float k = s * Extent( shapes[ i ], 0.0f ).GetHeight() / all.GetHeight() * ( 0.8f + 0.2f * p.flAlpha );
			if ( p.flAlpha > 0.02f )
				Draw( shapes[ i ], x + cw * 0.5f - all.GetCenter().x * k, P + ( ch - 24.0f ) * 0.5f - all.GetCenter().y * k, k, paint.flStroke );
			p.Text( x + cw * 0.5f, P + ch - 12.0f, shapes[ i ].pszLabel, { .s = 13.5f, .c = T1(), .a = A::Center, .bBold = bNow } );
		}
		if ( bLow )
			return;
		p.flAlpha = p.Seg( 0.4f, 1.0f );
		p.Text( P, h - 26.0f, o.cursor_enabled ? Fmt( "Size in the menu, %.1f %s", paint.flScale, X ) : std::string( "Only where there is no other" ) );
		const float q = p.Glide( "size", std::min( paint.flScale, 2.2f ) );
		// The real one: exactly as the pointer over the menu is drawn.
		const ImRect e = Extent( now, paint.flStroke );
		const float nx = w - P - 60.0f - 8.0f * q, ny = h - 34.0f - 10.0f * q;
		p.Keep( nx + e.Min.x * q, ny + e.Min.y * q, e.GetWidth() * q, e.GetHeight() * q );
		Draw( now, nx, ny, q, paint.flStroke );
	}

	// ---- this menu -------------------------------------------------------------------
	namespace
	{
		// What a row says. The menu itself takes its size only when the slider is let go.
		float SetNow( const char *pszId ) { return shell::AsFloat( shell::Reg().FindEntry( pszId )->Binding().Get() ); }

		// The menu's own proportions in base units, as the Shell lays them out for this screen.
		struct Lay
		{
			float k, bw, bh, rail, top, gut, gap, head, area, group, cap, px, lab, br, roomy, tight, right, ph, CW, view, X2, wx, wy;
			bool c, two, on;
		};
		Lay LayNow( float W0, float H0, float flScale, float flMargin )
		{
			Lay l = {};
			l.k = palette::AutoScale() * flScale;
			const float flFull = W0 * ( 1.0f - 2.0f * flMargin ) / l.k;
			l.bh = H0 * ( 1.0f - 2.0f * flMargin ) / l.k;
			l.bw = std::min( flFull, std::max( 1960.0f / flScale, l.bh * 16.0f / 9.0f ) );
			l.c = l.bw < 1200.0f || l.bh < 720.0f;
			l.rail = l.bw < 616.0f ? 56.0f : l.c ? 208.0f : 272.0f;
			const auto P = [ & ]( float a, float b ) { return l.c ? b : a; };
			l.top = P( 60, 48 ); l.gut = P( 14, 10 ); l.gap = P( 14, 10 ); l.head = P( 80, 60 ); l.area = P( 38, 33 ); l.group = P( 42, 36 ); l.cap = P( 48, 40 );
			l.px = P( 18, 14 ); l.lab = P( 15.5f, 14 ); l.br = P( 13, 12.5f ); l.roomy = P( 62, 54 ); l.tight = P( 44, 40 );
			l.right = 2.0f * std::round( std::clamp( l.bw * 0.294f, 320.0f, 560.0f ) * 0.5f );
			l.ph = std::round( l.right * 9.0f / 16.0f );
			const float flRoom = l.bw - l.rail - l.right - 2.0f * l.gut;
			l.on = flRoom >= 420.0f;
			l.CW = l.on ? flRoom : l.bw - l.rail - l.gut;
			l.view = l.bh - l.top - l.head - l.gut;
			l.two = ( l.CW - l.gap ) * 0.5f >= 380.0f;
			l.X2 = l.bw - l.right - l.gut;
			l.wx = ( W0 - l.bw * l.k ) * 0.5f;
			l.wy = H0 * flMargin;
			return l;
		}
	}

	void View_Menu( Pane &p )
	{
		const config::OverlaySettings &o = config::LiveSettings().overlay;
		const ImVec2 screen = Screen();
		const float a = screen.x / screen.y, w = p.w, h = p.h, W = std::min( w, h * a ), H = W / a, x0 = ( w - W ) * 0.5f, y0 = ( h - H ) * 0.5f;
		const float flScale = p.Glide( "scale", SetNow( "overlay.display_scale" ) );
		const Lay l = LayNow( screen.x, screen.y, flScale, p.Glide( "margin", SetNow( "overlay.outside_margin" ) / 100.0f ) );
		const float u = W / screen.x * l.k, OX = x0 + l.wx * W / screen.x, OY = y0 + l.wy * W / screen.x;
		if ( !p.GamePart( p.In( x0, y0, W, H ), x0, y0, W, H ) )
			p.Rect( x0, y0, W, H, White( 0.05f ) );
		p.Rect( x0, y0, W, H, Black( 0.62f * p.p ) );

		p.flAlpha = p.p;
		const float hue = SurfaceHue( palette::g_LiveTheme.flAccentHue );
		const ImU32 ground = palette::OklchToImU32( 0.215f, 0.026f * SurfaceTint( hue ), hue );
		const auto R = [ & ]( float x, float y, float rw, float rh, ImU32 c, float r = 0.0f ) { p.Rect( OX + x * u, OY + y * u, rw * u, rh * u, c, r * u ); };
		const auto Bar = [ & ]( float x, float y, float rw, float fs, ImU32 c ) { R( x, y - fs * 0.26f, rw, fs * 0.52f, c, fs * 0.26f ); };
		p.Clip( OX, OY, l.bw * u, l.bh * u );
		R( 0.0f, 0.0f, l.bw, l.bh, ground, 16.0f );
		const float X1 = l.rail, vh = l.top + l.head + l.view;
		R( 20.0f, l.top * 0.5f - 9.0f, 26.0f, 18.0f, Accent( 1.0f ), 5.0f );
		R( 24.0f, l.top * 0.5f - 5.0f, 18.0f, 10.0f, ground, 2.0f );
		Bar( 58.0f, l.top * 0.5f, 130.0f, 19.0f, White( 0.8f ) );
		R( X1, 12.0f, l.CW, l.top - 24.0f, White( 0.07f ), 9.0f );

		// The left column: the real categories and pages.
		float y = l.top;
		for ( int e = 0; e < (int)RailGroup::Nothing; e++ )
		{
			const RailGroup g = (RailGroup)e;
			const bool bOpen = g == RailGroup::Settings || ( !o.rail_one_open && ( g == RailGroup::Display || g == RailGroup::Motion || g == RailGroup::Overlay ) );
			Bar( 24.0f, y + l.group * 0.5f, 18.0f, 22.0f, White( 0.42f ) );
			Bar( 58.0f, y + l.group * 0.5f, (float)strlen( RailGroupName( g ) ) * 9.0f, 16.0f, White( 0.7f ) );
			y += l.group;
			if ( !bOpen )
				continue;
			for ( size_t i = 0; i < RailOrderCount(); i++ )
			{
				const RailSlot &slot = RailOrder()[ i ];
				if ( slot.eGroup != g )
					continue;
				const char *pszDot = strchr( slot.pszAreaId, '.' );
				const bool bOn = !strcmp( slot.pszAreaId, "setup.appearance" );
				if ( bOn )
					R( 29.0f, y, X1 - 41.0f, l.area, Accent( 0.26f ), 9.0f );
				Bar( 44.0f, y + l.area * 0.5f, 16.0f, 18.0f, White( 0.32f ) );
				Bar( 72.0f, y + l.area * 0.5f, p.TextW( pszDot ? pszDot + 1 : slot.pszAreaId, { .s = l.lab } ), l.c ? 13.5f : 15.0f, White( bOn ? 0.85f : 0.46f ) );
				y += l.area;
			}
			y += 10.0f;
		}

		// The page: cards with rows, some of them switches.
		Bar( X1 + l.px, l.top + 25.0f, 150.0f, 28.0f, White( 0.85f ) );
		Bar( X1 + l.px, l.top + 54.0f, 210.0f, 15.0f, White( 0.4f ) );
		const int n = l.two ? 2 : 1;
		const float cw = ( l.CW - (float)( n - 1 ) * l.gap ) / (float)n;
		const bool bCompact = Has( p, "compact" ), bLines = Has( p, "separator" );
		struct Spot { float x, y, w, h; };
		std::vector<Spot> small;
		static constexpr int kCards[ 2 ][ 6 ] = { { 3, 2, 4, 3, 3, 4 }, { 2, 4, 3, 5, 3, 4 } };
		p.Clip( OX, OY, l.bw * u, vh * u );
		for ( int i = 0; i < n; i++ )
		{
			float yy = l.top + l.head;
			int k = 0;
			const bool bRoomy = o.compact_mode == "disabled" || ( o.compact_mode != "enabled" && n > 1 && i == 0 );
			const float rh = bRoomy ? l.roomy : l.tight;
			for ( const int c : kCards[ i ] )
			{
				if ( yy > vh )
					break;
				const float ch = l.cap + (float)c * rh + 8.0f, x = X1 + (float)i * ( cw + l.gap );
				R( x, yy, cw, ch, White( 0.075f ), 12.0f );
				Bar( x + l.px, yy + l.cap * 0.5f, 90.0f + (float)( ( k * 37 ) % 60 ), 17.0f, White( 0.8f ) );
				for ( int j = 0; j < c; j++, k++ )
				{
					const float m = yy + l.cap + ( (float)j + 0.5f ) * rh;
					Bar( x + l.px, bRoomy ? m - 9.0f : m, 110.0f + (float)( ( k * 53 ) % 90 ), l.lab, White( 0.62f ) );
					if ( bRoomy )
					{
						const float e = 130.0f + (float)( ( k * 71 ) % 110 );
						Bar( x + l.px, m + 12.0f, e, l.br, bCompact ? Accent( 1.0f ) : White( 0.28f ) );
						small.push_back( { x + l.px, m + 5.0f, e, 14.0f } );
					}
					// Thinner than a pixel here: one whole pixel, as much fainter as it is too thick.
					if ( j && o.separator_lines )
					{
						const float flThick = 1.5f * u * Scale(), flPx = std::max( 1.0f, std::round( flThick ) ), a = std::min( 1.0f, flThick / flPx );
						const ImVec2 q = p.Px( OX + ( x + l.px ) * u, OY + ( yy + l.cap + (float)j * rh ) * u );
						p.Rect( OX + ( x + l.px ) * u, OY + ( yy + l.cap + (float)j * rh ) * u + ( std::round( q.y ) - q.y ) / Scale(), ( cw - 2.0f * l.px ) * u, flPx / Scale(), bLines ? Accent( a ) : White( 0.16f * a ) );
					}
					const bool bOn = ( k * 5 ) % 3 != 0;
					R( x + cw - l.px - 42.0f, m - 12.0f, 42.0f, 24.0f, bOn ? Accent( 1.0f ) : White( 0.2f ), 12.0f );
					R( x + cw - l.px - ( bOn ? 21.0f : 39.0f ), m - 9.0f, 18.0f, 18.0f, bOn ? Black( 0.7f ) : White( 0.9f ), 9.0f );
				}
				yy += ch + l.gap;
			}
		}
		p.Unclip();
		const float flSide = l.bh - l.top - l.gut;
		// Without room beside the page it lies over it.
		{
			if ( !l.on )
				R( l.X2, l.top, l.right, flSide, ground, 12.0f );
			R( l.X2, l.top, l.right, flSide, White( 0.075f ), 12.0f );
			// The picture in it is 16:9 and filled, whatever the shape of the game.
			const ImVec2 gs = p.GameSize();
			const float gw = std::max( l.right, l.ph * gs.x / gs.y ), gh = gw * gs.y / gs.x;
			p.GamePart( p.In( OX + ( l.X2 + ( l.right - gw ) * 0.5f ) * u, OY + ( l.top + ( l.ph - gh ) * 0.5f ) * u, gw * u, gh * u ), OX + l.X2 * u, OY + l.top * u, l.right * u, l.ph * u );
			Bar( l.X2 + 20.0f, l.top + l.ph + 34.0f, 150.0f, 20.0f, White( 0.8f ) );
			Bar( l.X2 + 20.0f, l.top + l.ph + 62.0f, l.right * 0.8f, 15.0f, White( 0.36f ) );
			Bar( l.X2 + 20.0f, l.top + l.ph + 84.0f, l.right * 0.6f, 15.0f, White( 0.36f ) );
		}
		p.Unclip();

		const auto T = [ & ]( float x, float yy, float rw, float rh, const char *t, const char *s ) { p.Tip( OX + x * u, OY + yy * u, rw * u, rh * u, t, s ); };
		T( l.X2, l.top, l.right, flSide, "Right column", "The picture and the explanation of what you selected." );
		T( X1, l.top + l.head, l.CW, l.view, "Settings", "As they stand in this menu right now." );
		T( 0.0f, l.top, X1 - 10.0f, l.bh - l.top, "Left column", o.rail_one_open ? "Only one category is open at a time." : "Categories stay open until you close them." );
		for ( size_t i = 0; i < std::min<size_t>( 14, small.size() ); i++ )
			T( small[ i ].x, small[ i ].y, small[ i ].w, small[ i ].h, "Short explanation", "Compact mode decides whether it stays." );

		const int d = (int)std::lround( ( SetNow( "overlay.display_scale" ) - 1.0f ) * 100.0f );
		std::string s;
		if ( Has( p, "scale" ) )
			s = !d ? "Normal size" : Fmt( "%d %% %s", std::abs( d ), d > 0 ? "larger" : "smaller" );
		else if ( bCompact )
			s = o.compact_mode == "disabled" ? "Explanations always stay" : o.compact_mode == "enabled" ? "No explanations, more settings" : "Explanations go where room runs out";
		else if ( Has( p, "one_open" ) )
			s = o.rail_one_open ? "One category open" : "Several categories open";
		if ( !s.empty() )
			p.Label( w * 0.5f, h - 28.0f, s, { .a = A::Center, .bg = 0.8f } );
	}

	// The window over the game: how far it stays from the edge, what is seen through it, how much
	// darker and softer the game gets behind it, and where messages appear.
	void View_Window( Pane &p )
	{
		const config::OverlaySettings &o = config::LiveSettings().overlay;
		using O = config::OverlaySettings;
		const ImVec2 screen = Screen();
		const float a = screen.x / screen.y, w = p.w, h = p.h, W = std::min( w, h * a ), H = W / a, x0 = ( w - W ) * 0.5f, y0 = ( h - H ) * 0.5f, k = p.p;
		const float flMargin = SetNow( "overlay.outside_margin" ), m = p.Glide( "margin", flMargin / 100.0f );
		const float flBlur = config::ThemeValue( o, &O::background_blur ), flDark = config::ThemeValue( o, &O::background_darkening ), flOpacity = palette::g_LiveTheme.flWindowOpacity;

		// Blurred: the mean of the picture drawn at many places, each layer 1/n strong. The radius
		// is the real one, 22 output pixels at the most, on this small screen, but never too small to see.
		if ( p.GameReady() )
		{
			const float r = flBlur * 4.0f * k;
			const Pane::Cam cam = p.In( x0 - 4.0f, y0 - 4.0f, W + 8.0f, H + 8.0f );
			const int nLayers = r > 0.05f ? 24 : 1;
			for ( int i = 0; i < nLayers; i++ )
			{
				const float d = r * std::sqrt( ( (float)i + 0.5f ) / (float)nLayers ), t = (float)i * 2.39996f;
				Pane::Cam c = cam;
				if ( nLayers > 1 )
				{
					c.cx += std::cos( t ) * d / cam.z;
					c.cy += std::sin( t ) * d / ( H + 8.0f );
				}
				p.flAlpha = 1.0f / (float)( i + 1 );
				p.GamePart( c, x0, y0, W, H );
			}
			p.flAlpha = 1.0f;
			// The compositor darkens in linear light, this is what the eye sees of it.
			p.Rect( x0, y0, W, H, Black( ( 1.0f - std::pow( 1.0f - flDark, 1.0f / 2.2f ) ) * k ) );
		}
		else
			p.Rect( x0, y0, W, H, White( 0.05f ) );

		p.flAlpha = k;
		const float x = x0 + W * m, y = y0 + H * m, ww = W * ( 1.0f - 2.0f * m ), hh = H * ( 1.0f - 2.0f * m ), rx = x + ww * 0.70f;
		p.Rect( x, y, ww, hh, WithAlpha( Col( Role::Surface ), flOpacity ), 6.0f );
		const ImU32 card = White( 0.10f );
		p.Rect( x + ww * 0.15f, y + hh * 0.16f, ww * 0.53f, hh * 0.34f, card, 4.0f );
		p.Rect( x + ww * 0.15f, y + hh * 0.53f, ww * 0.53f, hh * 0.40f, card, 4.0f );
		p.Rect( rx, y + hh * 0.07f, ww * 0.28f, hh * 0.86f, card, 4.0f );
		const ImVec2 gs = p.GameSize();
		const float pw = ww * 0.28f, ph = pw * gs.y / gs.x;
		p.GamePart( p.In( rx, y + hh * 0.07f, pw, ph ), rx, y + hh * 0.07f, pw, ph );
		for ( int i = 0; i < 5; i++ )
			p.Rect( x + ww * 0.02f, y + hh * ( 0.10f + (float)i * 0.09f ), ww * 0.09f, 3.0f, White( 0.34f ), 1.5f );
		for ( int i = 0; i < 5; i++ )
		{
			const float yy = y + hh * ( i < 2 ? 0.25f + (float)i * 0.12f : 0.61f + (float)( i - 2 ) * 0.12f );
			p.Rect( x + ww * 0.18f, yy, ww * ( 0.14f + 0.03f * (float)( ( i * 2 ) % 3 ) ), 3.0f, White( 0.45f ), 1.5f );
			p.Rect( x + ww * 0.62f, yy - 2.0f, ww * 0.035f, 7.0f, i % 2 ? White( 0.3f ) : Accent( 1.0f ), 3.5f );
		}
		p.Tip( x0, y0, W, H, "The game", "Darkened by " + Percent( flDark ) + ", blurred by " + Percent( flBlur ) + "." );
		p.Tip( x, y, ww, hh, "This window", Fmt( "%d %% solid. ", (int)std::lround( flOpacity * 100.0f ) ) + ( m > 0.0f ? Fmt( "%g %% of space on every side.", flMargin ) : std::string( "It fills the screen." ) ) );

		const bool bPick = Has( p, "placement" );
		if ( bPick || Has( p, "notif" ) )
		{
			const float flSolid = config::ThemeValue( o, &O::opacity_notifications );
			const Notifications::Outline q = Notifications::MessageOutline( screen.x, screen.y, o.notification_scale * palette::AutoScale() );
			// Its real place and width; a little higher than it is, for the two lines in it.
			const float f = W / screen.x, flHigh = std::max( q.h * f, H * 0.09f * o.notification_scale );
			const float nw = p.Glide( "nw", q.w * f ), nh = p.Glide( "nh", flHigh ), nx = p.Glide( "nx", x0 + q.x * f ), ny = p.Glide( "ny", y0 + q.y * f - ( flHigh - q.h * f ) * 0.5f * (float)q.nVert );
			p.Rect( nx, ny, nw, nh, IM_COL32( 24, 28, 34, (int)( 255.0f * flSolid ) ), 4.0f );
			p.Rect( nx + 7.0f, ny + nh * 0.28f, nw * 0.5f, 3.0f, White( 0.85f ), 1.5f );
			p.Rect( nx + 7.0f, ny + nh * 0.56f, nw * 0.34f, 3.0f, White( 0.5f ), 1.5f );
			p.Tip( nx, ny, nw, nh, "A message", Percent( flSolid ) + " solid." );
			if ( bPick )
			{
				p.Box( nx - 0.75f, ny - 0.75f, nw + 1.5f, nh + 1.5f, Accent( 1.0f ), 1.5f, 4.5f );
				for ( int j = 0; j < 3; j++ )
					for ( int i = 0; i < 3; i++ )
					{
						const float zx = x0 + W * (float)i / 3.0f, zy = y0 + H * (float)j / 3.0f;
						bool bHover = false;
						ImGui::PushID( j * 3 + i );
						if ( p.Click( "place", zx, zy, W / 3.0f, H / 3.0f, &bHover ) )
							Notifications::SetPlacement( j, i );
						ImGui::PopID();
						if ( bHover )
							p.Rect( zx + 3.0f, zy + 3.0f, W / 3.0f - 6.0f, H / 3.0f - 6.0f, White( 0.16f ), 6.0f );
						if ( i != q.nHoriz || j != q.nVert )
							p.Box( zx + W / 6.0f - 9.0f, zy + H / 6.0f - 5.0f, 18.0f, 10.0f, White( bHover ? 1.0f : 0.6f ), 1.5f, 3.0f );
					}
			}
		}
		if ( Has( p, "margin" ) && flMargin > 2.0f )
			p.Label( w * 0.5f, h - 30.0f, Fmt( "%g %% on every side", flMargin ), { .a = A::Center, .bEven = true } );
	}
}
