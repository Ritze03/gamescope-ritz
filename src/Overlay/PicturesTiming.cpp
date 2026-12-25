// The pictures with a time axis: null binds, the autoclicker. Drawn from the settings: a plan, not
// a recording, so both are marked "Schematic".
#include "PicturesKit.h"

#include <array>
#include <optional>

#include "Autoclicker.h"
#include "Config/ConfigManager.h"

namespace gamescope::overlay::pic
{
	namespace
	{
		// Lanes under each other with their names in front; time runs to the right.
		struct Lanes
		{
			ImRect rc;          // the time area
			float flLane = 0;   // a lane's height
			float flGap = 0;
			float flMs = 1;     // the time shown
			float X( float ms ) const { return rc.Min.x + ms / flMs * rc.GetWidth(); }
			ImRect Lane( int i ) const
			{
				const float y = std::floor( rc.Min.y + (float)i * ( flLane + flGap ) );
				return ImRect( rc.Min.x, y, rc.Max.x, y + std::floor( flLane ) );
			}
			// A block in a lane, cut at the edges; false = outside.
			bool Block( int i, float a, float b, ImRect *pOut ) const
			{
				const ImRect l = Lane( i );
				*pOut = ImRect( std::max( l.Min.x, std::floor( X( a ) ) ), l.Min.y, std::min( l.Max.x, std::floor( X( b ) ) ), l.Max.y );
				return pOut->Max.x > pOut->Min.x;
			}
		};
		Lanes MakeLanes( const ImRect &rc, float flMs, std::initializer_list<const char *> names, float flGapShare = 0.6f )
		{
			Lanes l;
			float w = 0.0f;
			for ( const char *psz : names )
				w = std::max( w, TextW( psz ) );
			const float n = (float)names.size();
			l.flMs = std::max( 0.001f, flMs );
			l.rc = ImRect( rc.Min.x + w + Px( tok::kM ), rc.Min.y, rc.Max.x, rc.Max.y );
			l.flLane = std::min( rc.GetHeight() / ( n + flGapShare * ( n - 1.0f ) ), std::max( Px( 90.0f ), rc.GetHeight() * 0.24f ) );
			l.flGap = l.flLane * flGapShare;
			const float flUsed = l.flLane * n + l.flGap * ( n - 1.0f );
			l.rc.Min.y += std::floor( ( rc.GetHeight() - flUsed ) * 0.5f );
			int i = 0;
			for ( const char *psz : names )
			{
				const ImRect r = l.Lane( i++ );
				DrawText( ImRect( rc.Min.x, r.Min.y, l.rc.Min.x, r.Max.y ), TypeRole::Meta, Col( Role::TextLabel ), psz );
			}
			return l;
		}
	}

	// ---- null binds ----------------------------------------------------------------------
	// Holding A, then pressing D: what the hand does, and what the game gets.
	void DrawNullBinds( const ImRect &rcAll )
	{
		ImRect rc = Ground( rcAll );
		const config::NullBindsSettings &nb = config::LiveSettings().null_binds;
		const bool bPair = nb.pair_ad || nb.pair_ws, bOn = nb.enabled && bPair;
		const char *pszA = nb.pair_ad || !nb.pair_ws ? "A" : "W", *pszD = nb.pair_ad || !nb.pair_ws ? "D" : "S";
		const float flDelay = (float)std::max( 0, nb.delay_ms ), flJitter = (float)std::max( 0, nb.jitter_ms );
		const float flLow = std::max( 0.0f, flDelay - flJitter ), flHigh = flDelay + flJitter;
		const float flPress = std::max( 12.0f, flHigh ), T = flPress * 3.0f, flRelease = flPress * 1.6f;
		const float a = bOn ? 1.0f : 0.45f;

		std::string s = flHigh <= 0.0f ? std::string( "Switches at once" ) : flHigh > flLow ? Fmt( "%.0f to %.0f ms between the two", flLow, flHigh ) : Fmt( "%.0f ms between the two", flDelay );
		Caption( rc, !bPair ? std::string( "Both pairs are off" ) : bOn ? s : "Off. When on: " + s, kSchematic );
		const std::string s1 = std::string( "Hand " ) + pszA, s2 = std::string( "Hand " ) + pszD, s3 = std::string( "Game " ) + pszA, s4 = std::string( "Game " ) + pszD;
		const Lanes l = MakeLanes( rc, T, { s1.c_str(), s2.c_str(), s3.c_str(), s4.c_str() }, 0.45f );
		const auto Fill = [ & ]( int nLane, float t0, float t1, ImU32 col ) { if ( ImRect r; l.Block( nLane, t0, t1, &r ) ) Dl()->AddRectFilled( r.Min, r.Max, col ); };
		Fill( 0, 0.0f, flRelease, WithAlpha( Col( Role::TextLabel ), 0.55f ) );
		Fill( 1, flPress, T, WithAlpha( Col( Role::TextLabel ), 0.55f ) );
		Fill( 2, 0.0f, flPress, Accent( 0.9f * a ) );
		Fill( 3, flPress + flHigh, T, Accent( 0.9f * a ) );
		if ( ImRect r; flHigh > flLow && l.Block( 3, flPress + flLow, flPress + flHigh, &r ) )
			Hatched( r, Accent( 0.8f * a ) );   // somewhere in here
		const float x = std::floor( l.X( flPress ) );
		Dashed( ImVec2( x, l.rc.Min.y ), ImVec2( x, l.Lane( 3 ).Max.y ), Col( Role::TextLabel ) );

	}

	// ---- autoclicker ------------------------------------------------------------------------
	void DrawAutoclicker( const ImRect &rcAll )
	{
		ImRect rc = Ground( rcAll );
		const config::AutoclickerSettings &ac = config::LiveSettings().autoclicker;
		const int nCps = std::clamp( ac.cps, 1, 1000 );
		const float flPeriod = 1000.0f / (float)nCps, a = ac.enabled ? 1.0f : 0.45f;
		// One second, or as much of it as still shows single clicks.
		const float flWindow = std::min( 1000.0f, std::max( 2.0f, std::floor( rc.GetWidth() / Px( 9.0f ) ) ) * flPeriod );
		const std::string s = flWindow >= 999.0f ? Fmt( "%d clicks in 1 s, each %.0f ms down", nCps, flPeriod * 0.5f )
			: Fmt( "%d clicks a second, %.0f ms of it shown, each ", nCps, flWindow ) + Ms( flPeriod * 0.5f ) + " down";
		Caption( rc, ac.enabled ? s : "Off. " + s, kSchematic );
		const Lanes l = MakeLanes( rc, flWindow, { "Button" } );
		const ImRect r = l.Lane( 0 );
		ImVec2 p( r.Min.x, r.Max.y );
		const auto To = [ & ]( float x, float y ) { const ImVec2 q( std::min( x, r.Max.x ), y ); Dl()->AddLine( p, q, Accent( 0.9f * a ), std::max( 1.0f, Px( 1.5f ) ) ); p = q; };
		for ( int i = 0; (float)i * flPeriod < flWindow && i < 1001; i++ )
		{
			const float x0 = std::floor( l.X( (float)i * flPeriod ) ), x1 = std::floor( l.X( ( (float)i + 0.5f ) * flPeriod ) );
			Dl()->AddRectFilled( ImVec2( x0, r.Min.y ), ImVec2( std::min( x1, r.Max.x ), r.Max.y ), Accent( 0.22f * a ) );
			To( x0, r.Max.y ); To( x0, r.Min.y ); To( x1, r.Min.y ); To( x1, r.Max.y );
		}
		To( r.Max.x, p.y );
	}
}
