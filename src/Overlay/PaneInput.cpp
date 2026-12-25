// The pictures about input: the keyboard with the bound keys, the click train, null binds, True Sens.
// How a picture works: Pane.h and superdoc/ui/THEME-API.md, "Pictures".
#include "Pane.h"

#include "Autoclicker.h"
#include "Config/ConfigManager.h"
#include "Fonts.h"
#include "Keybinds.h"
#include "Palette.h"
#include "TrueSens.h"
#include "UI/Shell.h"
#include "wlserver.hpp"

#include <linux/input-event-codes.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace gamescope::overlay
{
	using namespace gamescope::ui;
	using palette::Black;
	using palette::White;
	using keybinds::Action;

	namespace
	{
		std::string Fmt( const char *pszFmt, auto... a ) { char sz[ 160 ]; std::snprintf( sz, sizeof( sz ), pszFmt, a... ); return sz; }
		float Mix( float a, float b, float t ) { return a + ( b - a ) * t; }

		// The one bold line at the bottom.
		void Caption( Pane &p, const std::string &s )
		{
			const bool lo = p.h < 220.0f;
			p.Text( lo ? 12.0f : 18.0f, p.h - ( lo ? 10.0f : 16.0f ), s, { .s = lo ? 12.5f : 13.5f, .c = Col( Role::OnPane ), .bBold = true } );
		}

		// ---- the keyboard -----------------------------------------------------------------------
		// A key by its xkb position name. What stands on it and which chord it belongs to come from the
		// session's keymap, the one the keybinds are matched with. bFixed: the text is ours.
		struct Key { const char *pszPos; float flW = 1.0f; const char *pszText = nullptr; xkb_keysym_t uSym = XKB_KEY_NoSymbol; bool bTall = false; };
		struct Cap { std::string sText, sName; xkb_keysym_t uSym = XKB_KEY_NoSymbol; float flW = 1.0f; bool bTall = false; };
		struct Board
		{
			std::vector<Cap> aRows[ 6 ];
			std::string sLayout;
			bool bIso = false;
		};

		// The accent a dead key makes, as a character of its own.
		const char *DeadText( xkb_keysym_t u )
		{
			switch ( u )
			{
				case XKB_KEY_dead_grave:       return "`";
				case XKB_KEY_dead_acute:       return "\xC2\xB4";
				case XKB_KEY_dead_circumflex:  return "^";
				case XKB_KEY_dead_tilde:       return "~";
				case XKB_KEY_dead_diaeresis:   return "\xC2\xA8";
				case XKB_KEY_dead_cedilla:     return "\xC2\xB8";
				case XKB_KEY_dead_macron:      return "\xC2\xAF";
				case XKB_KEY_dead_caron:       return "\xCB\x87";
				case XKB_KEY_dead_breve:       return "\xCB\x98";
				case XKB_KEY_dead_abovedot:    return "\xCB\x99";
				case XKB_KEY_dead_abovering:   return "\xCB\x9A";
				case XKB_KEY_dead_ogonek:      return "\xCB\x9B";
				case XKB_KEY_dead_doubleacute: return "\xCB\x9D";
				default:                       return nullptr;
			}
		}

		std::string KeyText( xkb_keysym_t uSym )
		{
			if ( const char *psz = DeadText( uSym ) )
				return psz;
			const xkb_keysym_t uUp = uSym == XKB_KEY_ssharp ? uSym : xkb_keysym_to_upper( uSym );
			// A script the bundled face does not have: the key stays blank rather than showing a box.
			const uint32_t cp = xkb_keysym_to_utf32( uUp );
			ImFont *pFont = fonts::Get( fonts::Style::Label );
			if ( cp <= 0x20 || !pFont || !pFont->IsGlyphInFont( (ImWchar)cp ) )
				return "";
			char sz[ 8 ] = {};
			return xkb_keysym_to_utf8( uUp, sz, sizeof( sz ) ) > 0 ? sz : "";
		}

		// Whether this layout is normally sold with a flat Enter key (ANSI). Nobody can ask the keyboard.
		bool UsuallyIso()
		{
			const char *psz = getenv( "XKB_DEFAULT_LAYOUT" );
			const std::string_view sv = psz && *psz ? psz : "us", s = sv.substr( 0, sv.find( ',' ) );
			for ( const char *pszAnsi : { "us", "pl", "kr", "cn", "th", "il" } )
				if ( s == pszAnsi )
					return false;
			return true;
		}

		const Board &KeyBoard()
		{
			static Board s_b;
			static xkb_keymap *s_pFor = nullptr;
			static std::string s_sShape;
			xkb_keymap *pMap = wlserver.keymap_normal;
			const std::string &sShape = config::LiveSettings().overlay.keyboard_shape;
			if ( pMap == s_pFor && sShape == s_sShape && !s_b.aRows[ 0 ].empty() )
				return s_b;
			s_pFor = pMap;
			s_sShape = sShape;
			Board b;
			b.bIso = sShape == "iso" || ( sShape != "ansi" && UsuallyIso() );
			if ( const char *psz = pMap ? xkb_keymap_layout_get_name( pMap, 0 ) : nullptr )
				b.sLayout = psz;
			b.sLayout = b.sLayout.substr( 0, b.sLayout.find( " (" ) );
			if ( b.sLayout.empty() )
				b.sLayout = "English";

			static const char *const kF[] = { "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12" };
			static const char *const kTop[] = { "AE01", "AE02", "AE03", "AE04", "AE05", "AE06", "AE07", "AE08", "AE09", "AE10", "AE11", "AE12" };
			static const char *const kQ[] = { "AD01", "AD02", "AD03", "AD04", "AD05", "AD06", "AD07", "AD08", "AD09", "AD10", "AD11", "AD12" };
			static const char *const kA[] = { "AC01", "AC02", "AC03", "AC04", "AC05", "AC06", "AC07", "AC08", "AC09", "AC10", "AC11" };
			static const char *const kZ[] = { "AB01", "AB02", "AB03", "AB04", "AB05", "AB06", "AB07", "AB08", "AB09", "AB10" };
			const auto Add = [ & ]( int nRow, const Key &k )
			{
				Cap c{ .flW = k.flW, .bTall = k.bTall };
				if ( k.pszText )
					c.sText = k.pszText, c.uSym = k.uSym;
				else if ( k.pszPos && pMap )
				{
					const xkb_keysym_t *pSyms = nullptr;
					const xkb_keycode_t uCode = xkb_keymap_key_by_name( pMap, k.pszPos );
					if ( uCode != XKB_KEYCODE_INVALID && xkb_keymap_key_get_syms_by_level( pMap, uCode, 0, 0, &pSyms ) > 0 )
					{
						c.sText = KeyText( pSyms[ 0 ] );
						c.uSym = xkb_keysym_to_upper( pSyms[ 0 ] );   // as the hotkeys compare them
					}
				}
				else
					c.flW = -k.flW;                                   // a gap
				c.sName = c.sText;
				if ( k.pszPos && k.pszText && ( k.pszPos[ 0 ] == 'L' || k.pszPos[ 0 ] == 'R' ) )
					c.sName = ( k.pszPos[ 0 ] == 'L' ? "Left " : "Right " ) + c.sText;
				b.aRows[ nRow ].push_back( std::move( c ) );
			};
			const auto AddAll = [ & ]( int nRow, auto &names ) { for ( const char *psz : names ) Add( nRow, { psz } ); };

			Add( 0, { "", 1.0f, "Esc", XKB_KEY_Escape } );
			for ( int i = 0; i < 12; i++ )
			{
				if ( i % 4 == 0 )
					Add( 0, { nullptr, i ? 0.5f : 1.0f } );
				Add( 0, { "", 1.0f, kF[ i ], XKB_KEY_F1 + (xkb_keysym_t)i } );
			}
			Add( 1, { "TLDE" } );
			AddAll( 1, kTop );
			Add( 1, { "", 2.0f, "Back", XKB_KEY_BackSpace } );
			Add( 2, { "", 1.5f, "Tab", XKB_KEY_Tab } );
			AddAll( 2, kQ );
			if ( b.bIso )
				Add( 2, { "", 1.5f, "Enter", XKB_KEY_Return, true } );
			else
				Add( 2, { "BKSL", 1.5f } );
			Add( 3, { "", 1.75f, "Caps", XKB_KEY_Caps_Lock } );
			AddAll( 3, kA );
			if ( b.bIso )
				Add( 3, { "BKSL" } );
			else
				Add( 3, { "", 2.25f, "Enter", XKB_KEY_Return } );
			Add( 4, { "LFSH", b.bIso ? 1.25f : 2.25f, "Shift", XKB_KEY_Shift_L } );
			if ( b.bIso )
				Add( 4, { "LSGT" } );
			AddAll( 4, kZ );
			Add( 4, { "RTSH", 2.75f, "Shift", XKB_KEY_Shift_R } );
			Add( 5, { "LCTL", 1.25f, "Ctrl", XKB_KEY_Control_L } );
			Add( 5, { "LWIN", 1.25f, "Super", XKB_KEY_Super_L } );
			Add( 5, { "LALT", 1.25f, "Alt", XKB_KEY_Alt_L } );
			Add( 5, { "", 6.25f, "Space", XKB_KEY_space } );
			Add( 5, { "RALT", 1.25f, "Alt", XKB_KEY_Alt_R } );
			Add( 5, { "RWIN", 1.25f, "Super", XKB_KEY_Super_R } );
			Add( 5, { "", 1.25f, "Menu", XKB_KEY_Menu } );
			Add( 5, { "RCTL", 1.25f, "Ctrl", XKB_KEY_Control_R } );
			s_b = std::move( b );
			return s_b;
		}

		// A polygon with rounded corners.
		std::vector<ImVec2> Rounded( const std::vector<ImVec2> &q, const std::vector<float> &r )
		{
			std::vector<ImVec2> o;
			const size_t n = q.size();
			for ( size_t i = 0; i < n; i++ )
			{
				const ImVec2 a = q[ ( i + n - 1 ) % n ], c = q[ i ], b = q[ ( i + 1 ) % n ];
				const auto To = [ & ]( ImVec2 v ) { const float l = std::hypot( v.x - c.x, v.y - c.y ), k = l > 0.0f ? std::min( r[ i ] / l, 0.5f ) : 0.0f; return ImVec2( Mix( c.x, v.x, k ), Mix( c.y, v.y, k ) ); };
				const ImVec2 s = To( a ), e = To( b );
				for ( int j = 0; j <= 5; j++ )
				{
					const float t = (float)j / 5.0f, u = 1.0f - t;
					o.push_back( ImVec2( u * u * s.x + 2.0f * u * t * c.x + t * t * e.x, u * u * s.y + 2.0f * u * t * c.y + t * t * e.y ) );
				}
			}
			return o;
		}
		void Arc( std::vector<ImVec2> &o, float cx, float cy, float r, float flFrom, float flTo )   // degrees
		{
			for ( int i = 0; i <= 12; i++ )
			{
				const float a = Mix( flFrom, flTo, (float)i / 12.0f ) * IM_PI / 180.0f;
				o.push_back( ImVec2( cx + std::cos( a ) * r, cy + std::sin( a ) * r ) );
			}
		}
		std::string Spaced( const std::string &s )
		{
			std::string o;
			for ( char c : s )
				o += c == '+' ? std::string( " + " ) : std::string( 1, c );
			return o;
		}
	}

	void View_Keyboard( Pane &p )
	{
		const Board &board = KeyBoard();
		const float w = p.w, h = p.h;
		const bool lo = h < 220.0f;
		const float P = lo ? 10.0f : 16.0f, u = std::min( ( w - 2.0f * P ) / 17.6f, ( h - 2.0f * P - ( lo ? 34.0f : 52.0f ) ) / 6.3f ),
		            gp = lo ? 1.5f : 2.5f, X0 = ( w - 17.6f * u ) * 0.5f;

		// The chords, the selected one and the keys held while a new one is recorded.
		struct Bound { const char *pszTitle; std::string sText; keybinds::Chord chord; };
		std::array<Bound, (size_t)Action::Count> all;
		for ( size_t i = 0; i < all.size(); i++ )
			all[ i ] = { keybinds::Info( (Action)i ).pszTitle, keybinds::ChordTextFor( (Action)i ), keybinds::ChordFor( (Action)i ) };
		const bool bRecording = keybinds::CaptureActive();
		std::vector<xkb_keysym_t> aHeld;
		keybinds::Chord sel;
		std::string sSel;
		if ( bRecording )
		{
			aHeld = keybinds::CaptureHeld();
			keybinds::Chord c;
			for ( xkb_keysym_t uSym : aHeld )
				c.terms.push_back( { uSym } );
			sSel = keybinds::FormatChord( c );
		}
		else if ( p.sSel == "keybinds.reserved" )
			sel = keybinds::ReservedChord(), sSel = keybinds::ReservedChordText();
		else if ( p.sSel.starts_with( "keybinds." ) )
			if ( const auto o = keybinds::ActionFromId( std::string_view( p.sSel ).substr( 9 ) ) )
				sel = all[ (size_t)*o ].chord, sSel = all[ (size_t)*o ].sText;
		const bool bRow = !bRecording && !sSel.empty();

		const auto In = []( const keybinds::Chord &c, xkb_keysym_t uSym ) { return uSym != XKB_KEY_NoSymbol && std::any_of( c.terms.begin(), c.terms.end(), [ & ]( const auto &t ) { return t.Accepts( uSym ); } ); };
		const auto Used = [ & ]( xkb_keysym_t uSym ) { return std::any_of( all.begin(), all.end(), [ & ]( const Bound &b ) { return In( b.chord, uSym ); } ); };
		const auto State = [ & ]( xkb_keysym_t uSym )
		{
			if ( bRecording )
				return std::find( aHeld.begin(), aHeld.end(), uSym ) != aHeld.end() ? 2 : 0;
			return In( sel, uSym ) ? 2 : Used( uSym ) ? 1 : 0;
		};
		const auto Ground = [ & ]( int s ) { return s == 2 ? Accent( 1.0f ) : s ? Accent( bRow ? 0.26f : 0.42f ) : White( 0.09f ); };
		const auto Text = []( int s ) { return s == 2 ? Col( Role::Ink ) : s ? Col( Role::OnPane ) : IM_COL32( 248, 250, 252, 140 ); };
		const auto Why = [ & ]( xkb_keysym_t uSym, bool bKeys )
		{
			std::string s;
			for ( const Bound &b : all )
				if ( In( b.chord, uSym ) )
					s += ( s.empty() ? "" : bKeys ? ". " : ", " ) + ( bKeys ? std::string( b.pszTitle ) + ": " + Spaced( b.sText ) : std::string( b.pszTitle ) );
			return bKeys ? s + "." : s;
		};

		float y = lo ? 40.0f : 62.0f;
		const float y0 = y;
		for ( int j = 0; j < 6; j++ )
		{
			float x = X0;
			for ( const Cap &c : board.aRows[ j ] )
			{
				if ( c.flW < 0.0f )
				{
					x -= c.flW * u;
					continue;
				}
				const int s = State( c.uSym );
				const float W = c.flW * u - gp, z = std::clamp( u * 0.40f, 8.0f, 13.0f ), t0 = x / w * 0.4f + (float)j * 0.03f;
				p.flAlpha = p.Seg( t0, t0 + 0.4f );
				if ( c.bTall )
				{
					// Enter of an ISO keyboard: 1.5 wide above, 1.25 below, in one piece.
					const float r = u * 0.16f, x1 = x + 1.5f * u - gp, x2 = x + 0.25f * u, ym = y + u - gp, yb = y + 2.0f * u - gp;
					p.Fill( Rounded( { { x, y }, { x1, y }, { x1, yb }, { x2, yb }, { x2, ym }, { x, ym } }, { r, r, r, r, r * 0.6f, r } ), Ground( s ) );
				}
				else
					p.Rect( x, y, W, u - gp, Ground( s ), u * 0.16f );
				if ( Used( c.uSym ) )
					p.Tip( x, y, W, u - gp, c.sName, Why( c.uSym, true ) );
				const Pane::Style st{ .s = z, .c = Text( s ), .a = Pane::Align::Center, .bBold = s == 2 };
				const bool bOne = ImTextCountCharsFromUtf8( c.sText.c_str(), nullptr ) == 1;
				if ( ( bOne ? u > 15.0f : !lo ) && !c.sText.empty() && p.TextW( c.sText, st ) < W - 3.0f )
					p.Text( x + W * 0.5f + ( c.bTall ? u * 0.1f : 0.0f ), y + ( u - gp ) * 0.5f + z * 0.35f + ( c.bTall ? u * 0.5f : 0.0f ), c.sText, st );
				x += c.flW * u;
			}
			y += u * ( j ? 1.0f : 1.2f );
		}

		// The mouse: two buttons, the wheel between them, two buttons at the side.
		const float mw = 2.1f * u, mh = 3.4f * u, mx = X0 + 15.5f * u, my = y0 + 1.6f * u, mid = mx + mw * 0.5f, r = mw * 0.5f;
		const float ww = u * 0.44f, wh = u * 0.92f, wx = mid - ww * 0.5f, wy = my + u * 0.3f, yb = my + mh * 0.42f;
		p.flAlpha = p.Seg( 0.4f, 0.9f );
		{
			std::vector<ImVec2> q{ { mx, yb + gp }, { mx + mw, yb + gp } };
			Arc( q, mid, my + mh - r, r, 0.0f, 180.0f );
			p.Fill( q, Ground( 0 ) );
		}
		for ( int i = 0; i < 2; i++ )
		{
			// A quarter of the outline, minus the room of the wheel; the right one is the left one mirrored.
			const float ro = ww * 0.5f + gp, xe = mid - gp * 0.5f;
			const float a = std::acos( std::clamp( ( gp * 0.5f ) / r, 0.0f, 1.0f ) ) * 180.0f / IM_PI, b = std::acos( std::clamp( ( gp * 0.5f ) / ro, 0.0f, 1.0f ) ) * 180.0f / IM_PI;
			std::vector<ImVec2> q{ { mx, yb } };
			Arc( q, mid, my + r, r, 180.0f, 180.0f + a );
			Arc( q, mid, wy + ww * 0.5f, ro, 180.0f + b, 180.0f );
			Arc( q, mid, wy + wh - ww * 0.5f, ro, 180.0f, 180.0f - b );
			q.push_back( { xe, yb } );
			if ( i )
				for ( ImVec2 &v : q )
					v.x = 2.0f * mid - v.x;
			const xkb_keysym_t uSym = keybinds::ButtonKeysym( i ? BTN_RIGHT : BTN_LEFT );
			p.Fill( q, Ground( State( uSym ) ) );
			if ( Used( uSym ) )
				p.Tip( mx + (float)i * mw * 0.5f, my, mw * 0.5f, mh * 0.42f, i ? "Right mouse button" : "Left mouse button", Why( uSym, false ) );
		}
		const xkb_keysym_t uWheel = keybinds::ButtonKeysym( BTN_MIDDLE );
		p.Rect( wx, wy, ww, wh, State( uWheel ) ? Ground( State( uWheel ) ) : White( 0.17f ), ww * 0.5f );
		if ( Used( uWheel ) )
			p.Tip( wx - gp, wy - gp, ww + 2.0f * gp, wh + 2.0f * gp, "Middle mouse button", Why( uWheel, false ) );
		for ( int i = 0; i < 2; i++ )
		{
			const xkb_keysym_t uSym = keybinds::ButtonKeysym( i ? BTN_SIDE : BTN_EXTRA );
			const float ys = my + mh * ( i ? 0.68f : 0.50f );
			p.Rect( mx - u * 0.34f, ys, u * 0.24f, mh * 0.15f, Ground( State( uSym ) ), 1.5f );
			if ( Used( uSym ) )
				p.Tip( mx - u * 0.34f, ys, u * 0.24f, mh * 0.15f, i ? "Mouse4" : "Mouse5", Why( uSym, false ) );
		}
		p.flAlpha = 1.0f;

		// The line above: what is lit, and which keyboard this is.
		const float ty = lo ? 25.0f : 38.0f;
		if ( bRecording )
			p.Text( w - X0, ty, "Let go to save, Esc cancels", { .s = 12.5f, .a = Pane::Align::Right } );
		else
		{
			const std::string s = board.sLayout + ( board.bIso ? ", ISO" : ", ANSI" );
			const float W = p.TextW( s, { .s = 12.5f } );
			bool bHover = false;
			if ( p.Click( "layout", w - X0 - W - 6.0f, ty - 15.0f, W + 12.0f, 22.0f, &bHover ) )
				ui::shell::RequestArea( "system.general" );
			p.Text( w - X0, ty, s, { .s = 12.5f, .c = Col( bHover ? Role::OnPane : Role::OnPane2 ), .a = Pane::Align::Right } );
			p.Tip( w - X0 - W - 6.0f, ty - 15.0f, W + 12.0f, 22.0f, "Keyboard", "The keys come from the layout of your system. A click leads to the shape." );
		}
		if ( bRecording || bRow )
			p.Text( X0, ty, sSel.empty() ? "Press the new keys" : Spaced( sSel ), { .s = lo ? 16.0f : 20.0f, .c = sSel.empty() ? Accent( 1.0f ) : Col( Role::OnPane ), .bBold = true, .k = -0.3f } );
		else
		{
			p.Rect( X0, ty - 10.0f, 12.0f, 12.0f, Accent( 0.42f ), 3.0f );
			p.Text( X0 + 20.0f, ty, "Used by Gamescope-Ritz", { .s = 13.5f, .c = Col( Role::OnPane ) } );
		}
	}

	// One second of clicks, every line is one.
	void View_Autoclicker( Pane &p )
	{
		const config::AutoclickerSettings &ac = config::LiveSettings().autoclicker;
		const bool lo = p.h < 220.0f, run = ac.enabled;
		const int c = std::clamp( ac.cps, 1, 1000 ), n = std::min( c, 240 );
		const float P = lo ? 14.0f : 20.0f, x0 = P, x1 = p.w - P, y0 = p.h * 0.27f, y1 = p.h * 0.72f, q = p.Seg( 0.0f, 0.9f ), W = n > 90 ? 1.0f : 3.0f;
		const float ph = run && GetAnimations() == Animations::Full ? (float)std::fmod( p.Now() / 1000.0, 1.0 ) : 1.0f;
		for ( int i = 0; i < n; i++ )
		{
			const float f = ( (float)i + 0.5f ) / (float)n, d = ph - f;
			if ( f > q )
				break;
			const float flHit = run && ph < 1.0f && d >= 0.0f && d < 0.12f ? 1.0f - d / 0.12f : 0.0f;
			p.Rect( Mix( x0, x1, f ) - W * 0.5f, y0, W, y1 - y0, run ? Accent( 0.5f + 0.5f * flHit ) : White( 0.34f ), W > 1.0f ? 1.5f : 0.0f );
		}
		p.Tip( x0, y0, x1 - x0, y1 - y0, Fmt( "%d clicks in one second", c ), Fmt( "One every %.*f ms. The button is held down for half of that.", c > 99 ? 1 : 0, 1000.0 / c ) );
		p.Text( x0, y0 - ( lo ? 10.0f : 16.0f ), "One second" );
		p.Text( x1, y0 - ( lo ? 10.0f : 16.0f ), Fmt( "%d clicks", c ), { .c = Col( Role::OnPane ), .a = Pane::Align::Right, .bEven = true } );
		const std::string sKey = keybinds::ChordTextFor( Action::Autoclicker );
		Caption( p, !run ? std::string( "The autoclicker is off" ) : sKey.empty() ? std::string( "It has no key yet" ) : ( ac.mode == "toggle" ? "Toggle " : "Hold " ) + sKey + ", " + ac.button + " button" );
	}

	// Two opposite keys at once: what is pressed, and what the game gets.
	void View_NullBinds( Pane &p )
	{
		const config::NullBindsSettings &nb = config::LiveSettings().null_binds;
		const float w = p.w, h = p.h;
		const bool ws = p.sSel.find( "pair_ws" ) != std::string::npos, lo = h < 220.0f, run = nb.enabled && ( ws ? nb.pair_ws : nb.pair_ad );
		const std::string sA = ws ? "W" : "A", sD = ws ? "S" : "D";
		const int d = std::max( 0, nb.delay_ms ), j = std::max( 0, nb.jitter_ms );
		const float P = lo ? 14.0f : 20.0f, x0 = P + 26.0f, x1 = w - P, rh = h * 0.078f, e = p.Seg( 0.0f, 0.8f );
		const float sw = 0.46f + p.Glide( "d", (float)d ) * 0.0048f, jj = p.Glide( "j", (float)j ) * 0.0048f;
		const auto U = [ & ]( float v ) { return Mix( x0, x1, v ); };
		const auto Y = [ & ]( int i ) { static constexpr float k[] = { 0.21f, 0.31f, 0.59f, 0.69f }; return h * k[ i ]; };
		p.Text( P, Y( 0 ) - rh * 0.5f - ( lo ? 7.0f : 11.0f ), "What you press" );
		p.Text( P, Y( 2 ) - rh * 0.5f - ( lo ? 7.0f : 11.0f ), "What the game gets" );
		const auto Bar = [ & ]( int i, float a, float b, ImU32 c, const std::string &sLabel, const std::string &t, const std::string &s )
		{
			p.Rect( U( a ), Y( i ) - rh * 0.5f, ( U( b ) - U( a ) ) * e, rh, c, 4.0f );
			p.Tip( U( a ), Y( i ) - rh * 0.5f, U( b ) - U( a ), rh, t, s );
			p.Text( P, Y( i ) + 5.0f, sLabel, { .s = 14.0f, .c = Col( Role::OnPane ), .bEven = true } );
		};
		Bar( 0, 0.02f, 0.62f, White( 0.36f ), sA, sA + " is held", "You let go a little too late." );
		Bar( 1, 0.46f, 1.0f, White( 0.36f ), sD, sD + " is held", "You press it while " + sA + " is still down." );
		if ( run )
		{
			Bar( 2, 0.02f, 0.46f, Accent( 1.0f ), sA, sA + " ends early", "The game no longer gets it once you press " + sD + "." );
			const float a = U( std::max( 0.46f, sw - jj ) );
			if ( j )
				p.Rect( a, Y( 3 ) - rh * 0.5f, U( sw + jj ) - a + 6.0f, rh, Accent( 0.35f ), 4.0f );
			Bar( 3, sw, 1.0f, Accent( 1.0f ), sD, sD + " counts", Fmt( "After %d ms, plus or minus %d.", d, j ) );
			if ( d + j )
				p.Tip( U( 0.46f ), Y( 3 ) - rh * 0.5f, U( sw + jj ) - U( 0.46f ), rh, "The change-over", Fmt( "Delay %d ms, changed by up to %d ms every time.", d, j ) );
		}
		else
		{
			p.Rect( U( 0.46f ), Y( 2 ) - rh * 0.5f - 4.0f, U( 0.62f ) - U( 0.46f ), Y( 3 ) - Y( 2 ) + rh + 8.0f, WithAlpha( Col( Role::Danger ), 0.26f ), 4.0f );
			Bar( 2, 0.02f, 0.62f, White( 0.36f ), sA, sA + " goes through", "Just as you press it." );
			Bar( 3, 0.46f, 1.0f, White( 0.36f ), sD, sD + " goes through", "Just as you press it." );
			p.Tip( U( 0.46f ), Y( 2 ) + rh * 0.5f, U( 0.62f ) - U( 0.46f ), Y( 3 ) - Y( 2 ) - rh, "Both at once", "Most games now move you nowhere." );
		}
		p.flAlpha = p.Seg( 0.7f, 1.0f );
		Caption( p, run ? sD + Fmt( " counts after %d ms, plus or minus %d", d, j ) : std::string( "Both down at once: you stand still" ) );
		p.flAlpha = 1.0f;
	}

	// The three steps of a recording, one after the other.
	void View_RecordSteps( Pane &p )
	{
		static double s_flStart = 0.0;
		static int s_nSeen = -9;
		const bool bRun = GetAnimations() == Animations::Full;
		const double t = p.Now();
		if ( ImGui::GetFrameCount() - s_nSeen > 1 )
			s_flStart = t;
		s_nSeen = ImGui::GetFrameCount();

		const float w = p.w, h = p.h;
		const bool lo = h < 220.0f;
		const float P = lo ? 10.0f : 16.0f, G = lo ? 6.0f : 10.0f, W = ( w - 2.0f * P - 2.0f * G ) / 3.0f, y = lo ? 10.0f : 16.0f, H = h - y - ( lo ? 32.0f : 40.0f );
		static constexpr float kFrom[] = { 0.0f, 1300.0f, 3500.0f }, kLong[] = { 1300.0f, 2200.0f, 1300.0f };
		const float c = bRun ? (float)std::fmod( t - s_flStart, 5200.0 ) : -1.0f;
		const int nNow = c < 0.0f || c >= 4800.0f ? -1 : c < kFrom[ 1 ] ? 0 : c < kFrom[ 2 ] ? 1 : 2;
		const float f = nNow < 0 ? 1.0f : std::clamp( ( c - kFrom[ nNow ] ) / kLong[ nNow ], 0.0f, 1.0f );
		const struct { const char *pszName, *pszText; } kSteps[] = {
			{ "Aim, left click", "Pick a spot you can find again." },
			{ "Turn around once", "All the way, until you are back at the spot." },
			{ lo ? "Click again" : "Left click again", "On the same spot. The menu comes back." } };
		for ( int i = 0; i < 3; i++ )
		{
			const float x = P + (float)i * ( W + G ), cx = x + W * 0.5f, cy = y + H * 0.47f, r = std::min( W, H ) * 0.24f;
			const bool act = i == nNow;
			const ImU32 col = act || nNow < 0 ? Accent( 1.0f ) : White( 0.55f );
			p.Rect( x, y, W, H, act ? Accent( 0.16f ) : White( 0.05f ), 8.0f );
			p.Text( x + ( lo ? 8.0f : 12.0f ), y + ( lo ? 18.0f : 24.0f ), std::to_string( i + 1 ), { .c = act ? Accent( 1.0f ) : Col( Role::OnPane2 ), .bBold = true, .bEven = true } );
			p.Text( cx, y + H - ( lo ? 10.0f : 16.0f ), kSteps[ i ].pszName, { .s = lo ? 11.0f : 13.0f, .c = Col( Role::OnPane ), .a = Pane::Align::Center, .bBold = act } );
			if ( i == 1 )
			{
				const float q = act ? Ease( f ) : 1.0f, flWay = 340.0f * q;
				p.Ring( cx, cy, r, White( 0.12f ), 3.0f );
				const auto At = [ & ]( float a ) { const float v = ( a - 90.0f ) * IM_PI / 180.0f; return ImVec2( cx + std::cos( v ) * r, cy + std::sin( v ) * r ); };
				if ( q > 0.01f )
				{
					std::vector<ImVec2> l;
					for ( int k = 0; k <= 60; k++ )
						l.push_back( At( flWay * (float)k / 60.0f ) );
					p.Poly( l, col, 3.0f );
				}
				const ImVec2 e = At( flWay );
				const float a = flWay * IM_PI / 180.0f, s1 = lo ? 6.0f : 8.0f, ca = std::cos( a ), sa = std::sin( a );
				const auto Turn = [ & ]( float dx, float dy ) { return ImVec2( e.x + dx * ca - dy * sa, e.y + dx * sa + dy * ca ); };
				p.Fill( { Turn( s1, 0.0f ), Turn( -s1 * 0.5f, s1 * 0.75f ), Turn( -s1 * 0.5f, -s1 * 0.75f ) }, col );
				p.Text( cx, cy + 5.0f, Fmt( "%.0f\xC2\xB0", 360.0f * q ), { .s = lo ? 12.0f : 14.0f, .c = Col( Role::OnPane ), .a = Pane::Align::Center, .bBold = true, .bEven = true } );
			}
			else
			{
				const float b = r * 0.55f;
				p.Line( cx - r, cy, cx - b, cy, col, 2.5f );
				p.Line( cx + b, cy, cx + r, cy, col, 2.5f );
				p.Line( cx, cy - r, cx, cy - b, col, 2.5f );
				p.Line( cx, cy + b, cx, cy + r, col, 2.5f );
				p.Disc( cx, cy, lo ? 3.0f : 4.0f, Col( Role::OnPane ) );
				if ( act && f > 0.55f && f < 0.9f )
					p.Ring( cx, cy, r * ( 0.3f + 1.1f * ( f - 0.55f ) / 0.35f ), Accent( 1.0f - ( f - 0.55f ) / 0.35f ), 2.5f );
			}
			p.Tip( x, y, W, H, kSteps[ i ].pszName, kSteps[ i ].pszText );
		}
	}

	// What one full turn takes: the recording, this game alone, this game with True Sens.
	void View_TrueSens( Pane &p )
	{
		const float w = p.w, h = p.h;
		const bool lo = h < 220.0f, act = TrueSens_GetEnabled(), bHigh = TrueSens_GetUseHigh();
		const std::string sWant = bHigh ? "High" : "Low";
		const int nDpi = std::max( 1, TrueSens_GetDpi() );
		const double flInches = bHigh ? TrueSens_HighInches() : TrueSens_LowInches(), flRaw = TrueSens_GameCounts360();
		const double flNow = truesens::EffectiveCounts( flRaw, TrueSens_GetRecordedSens(), TrueSens_GetIngameSens() ), flCounts = flNow > 0.0 ? flNow : flRaw;
		const double flMult = flInches > 0.0 && flCounts > 0.0 ? truesens::Multiplier( flCounts, flInches, nDpi ) : 0.0;
		const float t = (float)truesens::CmFromInches( flInches ), g = (float)truesens::CmFromInches( flCounts / nDpi );
		const float P = lo ? 14.0f : 20.0f, W = w - 2.0f * P, k = p.Seg( 0.0f, 0.9f ), flMax = std::max( { t, g, 20.0f } ) * 1.12f;
		const auto Bar = [ & ]( float y, const char *pszKey, float v, const std::string &sName, ImU32 c, bool bOff )
		{
			const float l = std::min( W, p.Glide( pszKey, v ) / flMax * W ) * k, dy = lo ? 6.0f : 10.0f;
			p.Text( P, y - dy, sName, { .s = lo ? 12.5f : 13.0f, .c = Col( bOff ? Role::OnPane2 : Role::OnPane ) } );
			p.Text( w - P, y - dy, v > 0.0f ? Fmt( "%.1f cm", v ) : std::string( "not recorded" ), { .c = Col( v > 0.0f && !bOff ? Role::OnPane : Role::OnPane2 ), .a = Pane::Align::Right, .bBold = v > 0.0f, .bEven = v > 0.0f } );
			p.Rect( P, y, W, 7.0f, White( 0.10f ), 3.5f );
			if ( l > 1.0f )
				p.Rect( P, y, std::max( 7.0f, l ), 7.0f, c, 3.5f );
			p.Tip( P, y - 24.0f, W, 34.0f, sName, v > 0.0f ? Fmt( "One full turn takes %.1f cm of hand movement.", v ) : std::string( "Nothing recorded yet." ) );
		};
		Bar( h * 0.20f, "tsa", t, "Your " + sWant, Accent( 1.0f ), false );
		Bar( h * 0.45f, "tsb", g, "This game without True Sens", White( 0.5f ), false );
		Bar( h * 0.70f, "tsc", flMult > 0.0 ? g / (float)flMult : 0.0f, "This game with True Sens", act ? Col( Role::OnPane ) : White( 0.25f ), !act );
		Caption( p, t <= 0.0f ? "Record your " + sWant + " first" : g <= 0.0f ? std::string( "Record this game next" ) : !act ? std::string( "True Sens is off in this game" ) : "The same hand movement as your " + sWant );
	}
}
