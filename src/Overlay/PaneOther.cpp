// The pictures about sound and colour, and the ones that belong to nothing else: the loudness curve, how the
// volume follows a loud moment, HDR brightness, the colour triangle, the ramp of Artifact safety, About and the
// kinds of colour picker. How a picture works: Pane.h and superdoc/ui/THEME-API.md, "Pictures".
#include "Pane.h"

#include "Audio/Capture.h"
#include "Changelog.h"   // generated: g_Changelog_Version
#include "Config/ConfigManager.h"
#include "LoadedEvent.h"
#include "Palette.h"
#include "PanelAudio.h"
#include "PictureMath.h"
#include "color_helpers.h"
#include "convar.h"
#include "rendervulkan.hpp"
#include "steamcompmgr.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>

extern gamescope::ConVar<bool> cv_hdr_enabled;

namespace gamescope::overlay
{
	using namespace gamescope::ui;
	using palette::White;

	namespace
	{
		std::string Fmt( const char *pszFmt, auto... a ) { char sz[ 160 ]; std::snprintf( sz, sizeof( sz ), pszFmt, a... ); return sz; }
		float Mix( float a, float b, float t ) { return a + ( b - a ) * t; }
		// "-24" with a real minus sign.
		std::string Signed( float v )
		{
			const std::string s = Fmt( std::fabs( v - std::round( v ) ) < 0.05f ? "%.0f" : "%.1f", std::fabs( v ) );
			return v < -0.04f ? "\xE2\x88\x92" + s : s;
		}
		void Caption( Pane &p, const std::string &s )
		{
			const bool lo = p.h < 220.0f;
			p.Text( lo ? 12.0f : 18.0f, p.h - ( lo ? 10.0f : 16.0f ), s, { .s = lo ? 12.5f : 13.5f, .c = Col( Role::OnPane ), .bBold = true } );
		}
		using Align = Pane::Align;
	}

	// What comes out for what goes in, with the sound that plays right now as a point on it.
	void View_AudioCurve( Pane &p )
	{
		const config::AudioSettings &au = config::LiveSettings().audio;
		const Audio::Dynamics::Params q = AudioDynamicsParams( au.dynamics );   // what plays, not what is stored
		const float w = p.w, h = p.h;
		const bool lo = h < 220.0f, off = !q.bEnabled, bActs = !off && au.capture;
		const float x0 = lo ? 40.0f : 50.0f, x1 = w - ( lo ? 14.0f : 22.0f ), y0 = h - ( lo ? 28.0f : 38.0f ), y1 = lo ? 34.0f : 44.0f;
		const auto X = [ & ]( float v ) { return Mix( x0, x1, ( v + 60.0f ) / 60.0f ); };
		const auto Y = [ & ]( float v ) { return Mix( y0, y1, ( std::clamp( v, -60.0f, 0.0f ) + 60.0f ) / 60.0f ); };
		// The curve glides from one setting to the next; a preset off is the straight line.
		const float th = p.Glide( "th", off ? 0.0f : q.flThresholdDb ), ra = p.Glide( "ra", off ? 1.0f : q.flRatio ),
		            mk = p.Glide( "mk", off ? 0.0f : q.flMakeupDb ), ce = p.Glide( "ce", off ? 0.0f : q.flCeilingDb );
		const auto Out = [ & ]( float v ) { return pictures::DynamicsOutDb( v, th, ra, mk, ce ); };

		for ( float v : { -60.0f, -40.0f, -20.0f, 0.0f } )
		{
			p.Line( x0, Y( v ), x1, Y( v ), White( 0.10f ) );
			p.Text( x0 - 8.0f, Y( v ) + 4.0f, Signed( v ), { .s = 12.5f, .c = Col( Role::OnPane3 ), .a = Align::Right, .bEven = true } );
		}
		p.Line( X( -60.0f ), Y( -60.0f ), X( 0.0f ), Y( 0.0f ), White( 0.34f ), 1.5f, 5.0f, 4.0f );
		std::vector<ImVec2> pts;
		for ( int i = 0; (float)i <= 80.0f * p.p; i++ )
			pts.push_back( ImVec2( X( -60.0f + (float)i * 0.75f ), Y( Out( -60.0f + (float)i * 0.75f ) ) ) );
		p.Poly( pts, bActs ? Accent( 1.0f ) : White( 0.75f ), 2.75f );
		if ( !off && q.flThresholdDb < 0.0f && q.flThresholdDb >= -60.0f && q.flRatio > 1.0f )
		{
			p.Disc( X( th ), Y( Out( th ) ), 4.5f, bActs ? Accent( 1.0f ) : White( 0.75f ) );
			p.Tip( X( th ) - 9.0f, Y( Out( th ) ) - 9.0f, 18.0f, 18.0f, "Threshold, " + Signed( q.flThresholdDb ) + " dB", "Louder sounds are turned down from here on." );
		}
		if ( !off )
		{
			p.Tip( X( -8.0f ), Y( Out( -8.0f ) ) - 10.0f, X( 0.0f ) - X( -8.0f ), 20.0f, "The loudest moments", "Never louder than " + Signed( q.flCeilingDb ) + " dB." );
			p.Tip( X( -55.0f ), Y( Out( -55.0f ) ) - 10.0f, X( -40.0f ) - X( -55.0f ), 24.0f, "Quiet sounds",
			       q.flMakeupDb > 0.0f ? "Come out " + Signed( q.flMakeupDb ) + " dB louder." : q.flMakeupDb < 0.0f ? "Come out " + Signed( -q.flMakeupDb ) + " dB quieter." : "Left as they are." );
		}
		p.Tip( X( -34.0f ), Y( -34.0f ) - 8.0f, 40.0f, 16.0f, "Dashed line", "The sound without any effect." );
		p.Text( x0, lo ? 20.0f : 26.0f, "What you hear, in dB" );
		if ( !off && !au.capture )
			p.Text( x1, lo ? 20.0f : 26.0f, "Needs Capture game audio", { .a = Align::Right } );
		p.Text( x0, h - ( lo ? 9.0f : 15.0f ), "quiet in the game", { .s = 12.5f, .c = Col( Role::OnPane3 ) } );
		p.Text( x1 - 26.0f, h - ( lo ? 9.0f : 15.0f ), "loud", { .s = 12.5f, .c = Col( Role::OnPane3 ), .a = Align::Right } );

		// The sound that plays now. The level is there anyway, reading it is two atomic loads.
		static uint32_t s_uBlocks = 0;
		static double s_flLast = -10.0;
		if ( bActs && GetAnimations() != Animations::Off )
		{
			const Audio::Capture::DynamicsStatus st = Audio::Capture::GetDynamicsStatus();
			if ( st.uBlocks != s_uBlocks )
				s_uBlocks = st.uBlocks, s_flLast = ImGui::GetTime();
			kit::NoteMoving();
			const float v = st.flInputPeak > 0.0f ? 20.0f * std::log10( st.flInputPeak ) : -100.0f;
			if ( ImGui::GetTime() - s_flLast < 0.25 && v > -59.0f && p.p >= 1.0f )
			{
				const float x = X( std::min( 0.0f, v ) ), y = Y( Out( v ) );
				p.Line( x, y0, x, y, White( 0.22f ), 1.0f );
				p.Disc( x, y, 6.5f, Col( Role::PaneGround ) );
				p.Disc( x, y, 5.0f, Col( Role::OnPane ) );
				p.Tip( x - 8.0f, y - 8.0f, 16.0f, 16.0f, "Right now", Signed( v ) + " dB from the game, " + Signed( Out( v ) ) + " dB to your ears." );
			}
		}
	}

	// How the volume follows a loud moment.
	void View_Envelope( Pane &p )
	{
		const config::AudioDynamicsSettings d = AudioDynamicsShown( config::LiveSettings().audio.dynamics );
		const float w = p.w, h = p.h;
		const bool lo = h < 220.0f, off = !d.Active();
		const float flAt = d.attack_ms, flRe = d.release_ms;
		const float at = p.Glide( "at", flAt ), re = p.Glide( "re", flRe ), atc = std::max( 0.1f, at * Audio::Dynamics::kAttackShare );
		const float P = lo ? 14.0f : 20.0f, x0 = P, x1 = w - P, y0 = h * 0.80f, y1 = h * 0.22f, flSpan = std::max( 500.0f, 260.0f + re * 2.2f ), a = 60.0f, b = 220.0f;
		const auto X = [ & ]( float t ) { return Mix( x0, x1, t / flSpan ); };
		const float flFull = 1.0f - std::exp( -( b - a ) / atc );
		const auto G = [ & ]( float t ) { return t < a ? 0.0f : t < b ? 1.0f - std::exp( -( t - a ) / atc ) : flFull * std::exp( -std::max( 0.0f, t - b - Audio::Dynamics::kHoldMs ) / std::max( 1.0f, re ) ); };
		// Bends where the loud sound begins and ends, so these two are points of the line whatever the release is.
		std::vector<float> aT{ a, b, b + Audio::Dynamics::kHoldMs };
		for ( int i = 0; i <= 160; i++ )
			aT.push_back( flSpan * (float)i / 160.0f );
		for ( int i = 1; i <= 24; i++ )
			aT.push_back( a + ( b - a ) * std::pow( (float)i / 25.0f, 2.0f ) );
		std::sort( aT.begin(), aT.end() );
		std::vector<ImVec2> pts;
		for ( float t : aT )
			if ( t <= flSpan * p.p )
				pts.push_back( ImVec2( X( t ), Mix( y1, y0, off ? 0.0f : G( t ) * 0.8f ) ) );

		p.Text( x0, lo ? 20.0f : 28.0f, "The volume, while a loud sound plays" );
		p.Rect( X( a ), y1 - 6.0f, X( b ) - X( a ), y0 - y1 + 6.0f, White( 0.10f ), 3.0f );
		p.Tip( X( a ), y1 - 6.0f, X( b ) - X( a ), y0 - y1 + 6.0f, "A loud sound", "A shot or an explosion." );
		if ( X( b ) - X( a ) > p.TextW( "loud", { .s = 12.5f } ) + 4.0f )
			p.Text( X( ( a + b ) * 0.5f ), y0 - 8.0f, "loud", { .s = 12.5f, .a = Align::Center } );
		p.Line( x0, y1, x1, y1, White( 0.25f ), 1.0f, 4.0f, 4.0f );
		p.Poly( pts, off ? White( 0.7f ) : Accent( 1.0f ), 2.75f );
		const std::string sAt = Fmt( flAt < 9.95f && std::fabs( flAt - std::round( flAt ) ) > 0.04f ? "%.1f" : "%.0f", flAt );
		if ( !off )
		{
			const float xa = X( a + at * 1.1f ), xb = X( std::min( flSpan, b + re * 1.6f ) );
			p.Tip( X( a ), y1, std::clamp( xa - X( a ), 8.0f, X( b ) - X( a ) ), y0 - y1, "Attack, " + sAt + " ms", "So long it takes to turn the sound down." );
			p.Tip( X( b ), y1, xb - X( b ), y0 - y1, Fmt( "Release, %.0f ms", flRe ), "So long it takes to come back up." );
			p.Text( x1, y0 - 8.0f, sAt + Fmt( " ms down, %.0f ms up", flRe ), { .c = Col( Role::OnPane ), .a = Align::Right, .bEven = true } );
		}
		Caption( p, off ? "No effect is on" : flRe < 80.0f ? "Quick, can pump" : flRe > 400.0f ? "Calm, stays quiet longer" : "In between" );
	}

	// How bright normal and HDR content comes out.
	void View_HdrCurve( Pane &p )
	{
		const auto &cm = g_ColorMgmt.pending;
		const float w = p.w, h = p.h;
		const bool lo = h < 220.0f, hdr = cv_hdr_enabled;
		const float x0 = lo ? 14.0f : 20.0f, x1 = w - ( lo ? 66.0f : 76.0f ), y0 = h - ( lo ? 28.0f : 38.0f ), y1 = lo ? 34.0f : 44.0f;
		const float n = p.Glide( "nits", cm.flSDROnHDRBrightness ), gi = p.Glide( "gain", cm.flSDRInputGain ), gh = p.Glide( "hgain", cm.flHDRInputGain );
		const float flTop = nits_to_pq( 4000.0f );
		const auto Y = [ & ]( float v ) { return y0 - std::clamp( nits_to_pq( std::max( 0.0f, v ) ) / flTop, 0.0f, 1.0f ) * ( y0 - y1 ); };
		std::vector<ImVec2> sdr, pq;
		const int nPts = 2 + (int)std::round( 59.0f * p.p );
		for ( int i = 0; i <= 60 && i < nPts; i++ )
		{
			const float v = (float)i / 60.0f, x = Mix( x0, x1, v );
			sdr.push_back( ImVec2( x, Y( std::pow( v, 2.2f ) * ( hdr ? n * gi : 100.0f ) ) ) );
			pq.push_back( ImVec2( x, Y( pq_to_nits( v ) * gh ) ) );
		}
		for ( float v : { 10.0f, 100.0f, 1000.0f, 4000.0f } )
		{
			p.Line( x0, Y( v ), x1, Y( v ), White( 0.10f ) );
			p.Text( w - ( lo ? 12.0f : 18.0f ), Y( v ) + 4.5f, Fmt( "%.0f nits", v ), { .s = 12.5f, .c = Col( Role::OnPane3 ), .a = Align::Right, .bEven = true } );
		}
		const ImU32 cSdr = hdr ? Accent( 1.0f ) : White( 0.7f ), cPq = White( hdr ? 0.60f : 0.26f );
		p.Poly( pq, cPq, 2.0f );
		p.Poly( sdr, cSdr, 2.5f );
		const float e = p.Seg( 0.7f, 1.0f );
		if ( e > 0.0f && sdr.size() == 61 )
			p.Disc( sdr[ 60 ].x, sdr[ 60 ].y, 4.5f * e, hdr ? Accent( 1.0f ) : Col( Role::OnPane ) );
		float x = x0;
		for ( int i = 0; i < 2; i++ )
		{
			const char *psz = i ? "HDR content" : "Normal content";
			p.Rect( x, lo ? 13.0f : 20.0f, 14.0f, 3.0f, i ? cPq : cSdr, 1.5f );
			p.Text( x + 21.0f, lo ? 19.0f : 26.0f, psz, { .c = Col( Role::OnPane ) } );
			x += p.TextW( psz ) + 40.0f;
		}
		p.Text( x0, h - ( lo ? 9.0f : 15.0f ), "black in the game", { .s = 12.5f, .c = Col( Role::OnPane3 ) } );
		p.Text( x1, h - ( lo ? 9.0f : 15.0f ), "white", { .s = 12.5f, .c = Col( Role::OnPane3 ), .a = Align::Right } );
		if ( sdr.size() < 61 )
			return;
		p.Tip( sdr[ 60 ].x - 9.0f, sdr[ 60 ].y - 9.0f, 18.0f, 18.0f, "White in normal content", Fmt( "Comes out at %.0f nits.", hdr ? cm.flSDROnHDRBrightness * cm.flSDRInputGain : 100.0f ) );
		p.Tip( pq[ 42 ].x - 26.0f, pq[ 42 ].y - 10.0f, 52.0f, 20.0f, "HDR content", hdr ? "Bright things in an HDR game. HDR input gain moves this line." : "Only with HDR output on." );
		p.Tip( sdr[ 34 ].x - 26.0f, sdr[ 34 ].y - 10.0f, 52.0f, 20.0f, "Normal content", hdr ? "SDR-on-HDR brightness and SDR input gain move this line." : "Without HDR it ends at about 100 nits." );
	}

	// The colours normal content reaches, inside what the screen can show.
	void View_Gamut( Pane &p )
	{
		const float w = p.w, h = p.h;
		const bool lo = h < 220.0f;
		const auto &cm = g_ColorMgmt.pending;
		// The screen's own colours, and what the compositor makes of normal content with this setting
		// (buildSDRColorimetry(), the function that does it).
		displaycolorimetry_t screen = cm.displayColorimetry, content = displaycolorimetry_709;
		if ( !( screen.primaries.r.x > 0.0f ) || !( screen.primaries.g.y > 0.0f ) )
			screen = displaycolorimetry_709;
		colormapping_t mapping;
		buildSDRColorimetry( &content, &mapping, cm.sdrGamutWideness, screen );
		using Tri = std::array<ImVec2, 3>;
		const auto Of = []( const primaries_t &q ) { return Tri{ ImVec2( q.r.x, q.r.y ), ImVec2( q.g.x, q.g.y ), ImVec2( q.b.x, q.b.y ) }; };
		const Tri s = Of( displaycolorimetry_709.primaries ), scr = Of( screen.primaries );
		Tri t = Of( content.primaries );
		static constexpr const char *kIds[] = { "rx", "ry", "gx", "gy", "bx", "by" };
		for ( int i = 0; i < 3; i++ )
		{
			t[ i ].x = Mix( s[ i ].x, p.Glide( kIds[ i * 2 ], t[ i ].x ), p.p );
			t[ i ].y = Mix( s[ i ].y, p.Glide( kIds[ i * 2 + 1 ], t[ i ].y ), p.p );
		}
		const float z = ( h - ( lo ? 30.0f : 44.0f ) ) / 0.80f, ox = lo ? 0.0f : 14.0f;
		const auto Q = [ & ]( ImVec2 v ) { return ImVec2( ox + v.x * z, h - ( lo ? 10.0f : 16.0f ) - v.y * z ); };
		const auto All = [ & ]( const Tri &a ) { return std::vector<ImVec2>{ Q( a[ 0 ] ), Q( a[ 1 ] ), Q( a[ 2 ] ) }; };

		p.Fill( All( scr ), White( 0.05f ) );
		p.Poly( All( scr ), White( 0.55f ), 1.75f, true );
		p.Fill( All( t ), Accent( 0.22f ) );
		p.Poly( All( t ), Accent( 1.0f ), 2.25f, true );
		for ( int i = 0; i < 3; i++ )
		{
			const ImVec2 a = Q( s[ i ] ), b = Q( s[ ( i + 1 ) % 3 ] );
			p.Line( a.x, a.y, b.x, b.y, White( 0.45f ), 1.25f, 4.0f, 4.0f );
		}
		const bool bWider = std::hypot( t[ 0 ].x - s[ 0 ].x, t[ 0 ].y - s[ 0 ].y ) + std::hypot( t[ 1 ].x - s[ 1 ].x, t[ 1 ].y - s[ 1 ].y ) > 0.004f;
		const auto Outside = [ & ]( ImVec2 v )
		{
			float flMin = 1.0f, flMax = -1.0f;   // which side of the screen's three edges it is on
			for ( int i = 0; i < 3; i++ )
			{
				const ImVec2 a = scr[ i ], b = scr[ ( i + 1 ) % 3 ];
				const float f = ( b.x - a.x ) * ( v.y - a.y ) - ( b.y - a.y ) * ( v.x - a.x );
				flMin = std::min( flMin, f ), flMax = std::max( flMax, f );
			}
			return flMin < -0.0015f && flMax > 0.0015f;
		};
		static constexpr ImU32 kCol[] = { IM_COL32( 0xff, 0x6a, 0x5e, 255 ), IM_COL32( 0x6f, 0xdc, 0x7c, 255 ), IM_COL32( 0x6f, 0x9b, 0xff, 255 ) };
		static constexpr const char *kName[] = { "Red", "Green", "Blue" };
		for ( int i = 0; i < 3; i++ )
		{
			const ImVec2 v = Q( t[ i ] ), a = Q( s[ i ] );
			if ( bWider )
				p.Line( a.x, a.y, v.x, v.y, White( 0.5f ), 1.0f );
			p.Disc( v.x, v.y, 5.5f, kCol[ i ] );
			p.Tip( v.x - 7.0f, v.y - 7.0f, 14.0f, 14.0f, kName[ i ], Outside( t[ i ] ) ? "Stronger than your screen can show, it takes the nearest one it has." : bWider ? "The strongest one normal content now reaches." : "As the game means it. Move the slider to reach further out." );
		}
		const float lx = std::max( ox + 0.74f * z, w * 0.50f ), y = h * ( lo ? 0.28f : 0.33f );
		const auto Legend = [ & ]( float ly, ImU32 c, const char *pszName, const std::string &sText )
		{
			p.Line( lx, ly - 4.0f, lx + 18.0f, ly - 4.0f, c, 2.5f );
			p.Text( lx + 27.0f, ly, pszName, { .s = 13.5f, .c = Col( Role::OnPane ), .bBold = true } );
			p.Text( lx + 27.0f, ly + 18.0f, sText, { .s = 12.5f } );
		};
		const float v = cm.sdrGamutWideness;
		Legend( y, Accent( 1.0f ), "Normal content", v < 0.0f ? std::string( bWider ? "as wide as your screen" : "as the game means it" ) : v > 0.004f ? Fmt( "%.0f %% wider", v * 100.0f ) : std::string( "as the game means it" ) );
		Legend( y + ( lo ? 46.0f : 58.0f ), White( 0.55f ), "Your screen", "the most it can show" );
	}

	// From which mismatch on a spot shows the real frame.
	void View_Ramp( Pane &p )
	{
		const config::FrameGenSettings &fg = config::LiveSettings().framegen;
		const float w = p.w, h = p.h;
		const bool lo = h < 220.0f, off = fg.safety == "off";
		static constexpr struct { const char *pszId; float a, b; const char *pszCaption; } kLevels[] = {   // the library's trust ramps
			{ "high", 8.0f, 28.0f, "Early: cleanest, a little less fluid" },
			{ "default", 12.0f, 40.0f, "In between" },
			{ "low", 16.0f, 56.0f, "Later" },
			{ "very_low", 40.0f, 68.0f, "Late: ghosts where the motion is wrong" } };
		const std::string &sLevel = off ? fg.safety_level : fg.safety, &v = fg.motion_version;
		size_t nLevel = 1;
		for ( size_t i = 0; i < std::size( kLevels ); i++ )
			if ( sLevel == kLevels[ i ].pszId )
				nLevel = i;
		const bool own = v != "v1" && v != "v2" && v != "learned";   // V3 and V4 have no levels
		const std::string sVersion = v.starts_with( "v3_5" ) ? "V3.5" : v.starts_with( "v4" ) ? "V4" : "V3";
		const float P = lo ? 14.0f : 20.0f, x0 = P, x1 = w - P, y1 = lo ? 46.0f : 66.0f, y0 = h - ( lo ? 44.0f : 62.0f ), a = kLevels[ nLevel ].a, b = kLevels[ nLevel ].b;
		const auto X = [ & ]( float q ) { return Mix( x0, x1, q / 80.0f ); };
		const float A = p.Glide( "ra", a ), B = p.Glide( "rb", b ), k = p.Glide( "rk", off ? 0.0f : 1.0f );
		const auto Al = [ & ]( float f ) { p.flAlpha = std::clamp( f, 0.0f, 1.0f ); };

		p.Text( x0, lo ? 18.0f : 26.0f, "Where the motion is wrong, you see" );
		if ( own )
		{
			Al( k );
			p.Rect( x0, y1, x1 - x0, y0 - y1, Accent( 0.30f ) );
			Al( 2.0f * k - 1.0f );
			p.Text( w * 0.5f, ( y0 + y1 ) * 0.5f + 5.0f, sVersion + " finds failed spots by itself", { .s = 14.0f, .c = Col( Role::OnPane ), .a = Align::Center, .bBold = true } );
			Al( 1.0f - k );
		}
		else
		{
			Al( k );
			for ( size_t i = 0; i < std::size( kLevels ); i++ )
				if ( i != nLevel )
					p.Poly( { { x0, y0 }, { X( kLevels[ i ].a ), y0 }, { X( kLevels[ i ].b ), y1 }, { x1, y1 } }, White( 0.16f ), 1.25f );
			Al( 1.0f );
		}
		// The line sinks to the bottom when the setting is off, and rises from it again.
		const float yT = own ? y0 : Mix( y0, y1, k );
		p.Fill( { { x0, y1 }, { x0, y0 }, { X( A ), y0 }, { X( B ), yT }, { x1, yT }, { x1, y1 } }, Accent( 0.14f ) );
		if ( yT < y0 - 0.5f )
			p.Fill( { { X( A ), y0 }, { X( B ), yT }, { x1, yT }, { x1, y0 } }, White( 0.10f ) );
		p.Poly( { { x0, y0 }, { X( A ), y0 }, { X( B ), yT }, { x1, yT } }, Accent( 1.0f ), 2.5f );
		Al( 1.0f - 2.0f * k );
		p.Text( w * 0.5f, ( y0 + y1 ) * 0.5f + 5.0f, "always the made frame", { .s = 14.0f, .c = Col( Role::OnPane ), .a = Align::Center } );
		if ( !own )
		{
			Al( 2.0f * k - 1.0f );
			p.Text( x0 + 6.0f, y1 + ( lo ? 16.0f : 22.0f ), "made frame", { .c = Col( Role::OnPane ) } );
			p.Text( x1 - 6.0f, y0 - 9.0f, "real frame", { .c = Col( Role::OnPane ), .a = Align::Right } );
		}
		if ( off )
			p.Tip( x0, y1, x1 - x0, y0 - y1, "Never a real frame", "Smoothest, but fast flicks and scene cuts smear." );
		else if ( !own )
		{
			p.Tip( x0, y1, X( a ) - x0, y0 - y1, "The made frame", Fmt( "Up to a difference of %.0f (of 255) the spot is trusted.", a ) );
			p.Tip( X( a ), y1, X( b ) - X( a ), y0 - y1, "A mix of both", Fmt( "Between %.0f and %.0f the real frame fades in.", a, b ) );
			p.Tip( X( b ), y1, x1 - X( b ), y0 - y1, "The real frame", Fmt( "From a difference of %.0f on the spot counts as wrong.", b ) );
		}
		Al( own ? 1.0f - k : 1.0f );
		p.Text( x0, y0 + ( lo ? 15.0f : 20.0f ), "fits well", { .s = 12.5f, .c = Col( Role::OnPane3 ) } );
		p.Text( x1, y0 + ( lo ? 15.0f : 20.0f ), "does not fit", { .s = 12.5f, .c = Col( Role::OnPane3 ), .a = Align::Right } );
		Al( 1.0f );
		Caption( p, off ? "Never the real frame" : own ? "Levels exist for V1, V2 and Learned" : kLevels[ nLevel ].pszCaption );
	}

	void View_About( Pane &p )
	{
		const float w = p.w, h = p.h, q = std::min( h * 0.40f, 116.0f ), y = h * 0.47f, s = w * 0.074f;
		const Pane::Style st{ .s = s, .c = Col( Role::OnPane ), .bName = true, .k = -s * 0.022f };
		const float W = q + s * 0.42f + p.TextW( "Gamescope-Ritz", st ), x = ( w - W ) * 0.5f;
		p.flAlpha = Ease( p.p );
		DrawProgramIcon( kit::Dl(), p.Px( x, y - q * 0.5f ), Px( q ), p.flAlpha, p.flAlpha );
		p.Text( x + q + s * 0.42f, y + s * 0.35f, "Gamescope-Ritz", st );
		p.Text( w * 0.5f, y + q * 0.5f + ( h < 220.0f ? 26.0f : 38.0f ), std::string( "Version " ) + g_Changelog_Version, { .s = 13.5f, .a = Align::Center } );
		p.flAlpha = 1.0f;
	}

	// ---- the kinds of colour picker ----------------------------------------------------------
	namespace
	{
		ImU32 FromHsv( float flHue, float s, float v )   // hue 0..1
		{
			float r, g, b;
			ImGui::ColorConvertHSVtoRGB( flHue, s, v, r, g, b );
			return ImGui::ColorConvertFloat4ToU32( ImVec4( r, g, b, 1.0f ) );
		}

		// A field with rounded corners whose colour is a function of the place in it (0..1 each way), straight
		// between the given columns and the lines 0, .5 and 1.
		void Field( const Pane &p, float x, float y, float rw, float rh, float r, std::vector<float> columns, int nRows, const std::function<ImU32( float, float )> &fn )
		{
			r = std::min( { r, rw * 0.5f, rh * 0.5f } );
			for ( int i = 0; i <= 6; i++ )
			{
				const float d = r * ( 1.0f - std::cos( (float)i / 6.0f * IM_PI * 0.5f ) ) / rw;
				columns.push_back( d );
				columns.push_back( 1.0f - d );
			}
			std::sort( columns.begin(), columns.end() );
			ImDrawList *pDl = kit::Dl();
			const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
			const int n = (int)columns.size();
			pDl->PrimReserve( ( n - 1 ) * nRows * 6, n * ( nRows + 1 ) );
			const ImDrawIdx nBase = (ImDrawIdx)pDl->_VtxCurrentIdx;
			for ( int i = 0; i < n; i++ )
			{
				const float f = columns[ i ], d = std::min( f, 1.0f - f ) * rw, flIn = d < r ? r - std::sqrt( std::max( 0.0f, r * r - ( r - d ) * ( r - d ) ) ) : 0.0f, c = flIn / rh;
				for ( int j = 0; j <= nRows; j++ )
				{
					const float t = c + ( 1.0f - 2.0f * c ) * (float)j / (float)nRows;
					pDl->PrimWriteVtx( p.Px( x + f * rw, y + t * rh ), uv, Dim( fn( f, t ), p.flAlpha ) );
				}
			}
			for ( int i = 0; i + 1 < n; i++ )
				for ( int j = 0; j < nRows; j++ )
				{
					const ImDrawIdx a = (ImDrawIdx)( nBase + i * ( nRows + 1 ) + j ), b = (ImDrawIdx)( a + nRows + 1 );
					for ( const ImDrawIdx k : { a, b, (ImDrawIdx)( b + 1 ), a, (ImDrawIdx)( b + 1 ), (ImDrawIdx)( a + 1 ) } )
						pDl->PrimWriteIdx( k );
				}

			// Around it one pixel that fades out, so that no edge has steps.
			const float flFade = 1.0f / Scale();
			const int m = 2 * n;
			pDl->PrimReserve( m * 6, m * 2 );
			const ImDrawIdx nRing = (ImDrawIdx)pDl->_VtxCurrentIdx;
			for ( int i = 0; i < m; i++ )
			{
				const bool bTop = i < n;
				const float f = columns[ bTop ? i : m - 1 - i ], d = std::min( f, 1.0f - f ) * rw, flIn = d < r ? r - std::sqrt( std::max( 0.0f, r * r - ( r - d ) * ( r - d ) ) ) : 0.0f;
				const float t = bTop ? flIn / rh : 1.0f - flIn / rh, nx = d < r ? ( d - r ) / r * ( f < 0.5f ? 1.0f : -1.0f ) : 0.0f, ny = ( d < r ? ( r - flIn ) / r : 1.0f ) * ( bTop ? -1.0f : 1.0f );
				const ImU32 col = Dim( fn( f, t ), p.flAlpha );
				pDl->PrimWriteVtx( p.Px( x + f * rw, y + t * rh ), uv, col );
				pDl->PrimWriteVtx( p.Px( x + f * rw + nx * flFade, y + t * rh + ny * flFade ), uv, col & ~IM_COL32_A_MASK );
			}
			for ( int i = 0; i < m; i++ )
			{
				const ImDrawIdx a = (ImDrawIdx)( nRing + 2 * i ), b = (ImDrawIdx)( nRing + 2 * ( ( i + 1 ) % m ) );
				for ( const ImDrawIdx k : { a, b, (ImDrawIdx)( b + 1 ), a, (ImDrawIdx)( b + 1 ), (ImDrawIdx)( a + 1 ) } )
					pDl->PrimWriteIdx( k );
			}
		}
	}

	void View_ColorPicker( Pane &p )
	{
		const std::string &sKind = config::LiveSettings().overlay.color_picker;
		const float w = p.w, h = p.h, x = w * 0.09f, W = w - 2.0f * x;
		const ImU32 hx = Accent( 1.0f );
		const ImVec4 c = ImGui::ColorConvertU32ToFloat4( hx );
		float H, s, v;
		ImGui::ColorConvertRGBtoHSV( c.x, c.y, c.z, H, s, v );
		static const std::vector<float> kRainbow{ 1 / 6.0f, 2 / 6.0f, 3 / 6.0f, 4 / 6.0f, 5 / 6.0f };
		p.flAlpha = p.p;
		if ( sKind == "simple" )
		{
			// One field with every colour: hue across, black to white down, a strip of greys at the end.
			const float y = h * 0.13f, hh = h * 0.74f, k = 1.0f - 0.07f;
			std::vector<float> col;   // fine enough that no cell shows its two triangles
			for ( int i = 1; i <= 24; i++ )
				col.push_back( (float)i / 24.0f * k );
			col.push_back( k + 1e-5f );
			Field( p, x, y, W, hh, 10.0f, col, 16, [ & ]( float fx, float fy )
			{
				if ( fx > k )
					return kit::Mix( IM_COL32_BLACK, IM_COL32_WHITE, fy );
				const ImU32 cHue = FromHsv( std::min( fx / k, 0.99999f ), 1.0f, 1.0f );
				return fy <= 0.5f ? kit::Mix( IM_COL32_BLACK, cHue, fy * 2.0f ) : kit::Mix( cHue, IM_COL32_WHITE, fy * 2.0f - 1.0f );
			} );
			const float mx = x + H * W * k, my = y + hh * v * ( 2.0f - s ) * 0.5f;
			p.Disc( mx, my, 9.0f, hx );
			p.Ring( mx, my, 9.0f, IM_COL32_WHITE, 2.5f );
		}
		else
		{
			const bool bRgb = sKind == "rgba";
			for ( int i = 0; i < 4; i++ )
			{
				const float y = h * ( 0.17f + (float)i * 0.195f ), hh = h * 0.085f;
				float f = 1.0f;
				std::vector<float> col;
				std::function<ImU32( float )> fn;
				if ( i == 3 )
					fn = [ & ]( float t ) { return kit::Mix( White( 0.10f ), hx, t ); };
				else if ( bRgb )
				{
					f = ( &c.x )[ i ];
					fn = [ &, i ]( float t ) { ImVec4 q = c; ( &q.x )[ i ] = t; return ImGui::ColorConvertFloat4ToU32( q ); };
				}
				else if ( i == 0 )
				{
					f = H;
					col = kRainbow;
					fn = [ & ]( float t ) { return FromHsv( std::min( t, 0.99999f ), 1.0f, 1.0f ); };
				}
				else
				{
					f = i == 1 ? s : v;
					fn = [ &, i ]( float t ) { return i == 1 ? FromHsv( H, t, v ) : FromHsv( H, s, t ); };
				}
				Field( p, x, y, W, hh, hh * 0.5f, col, 2, [ & ]( float fx, float ) { return fn( fx ); } );
				p.Rect( x + 2.0f + p.Glide( ( std::string( bRgb ? "r" : "h" ) + (char)( '0' + i ) ).c_str(), f ) * ( W - 12.0f ), y - 5.0f, 8.0f, hh + 10.0f, IM_COL32_WHITE, 4.0f );
			}
		}
		p.flAlpha = 1.0f;
	}
}
