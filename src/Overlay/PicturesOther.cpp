// Pictures of a size, a curve or a place: scaling, the loudness curve, HDR brightness,
// True Sens, the notifications' corner. From the settings and the sizes in use; nothing measured.
#include "PicturesKit.h"

#include <array>

#include "Config/ConfigManager.h"
#include "LiveView.h"
#include "TrueSens.h"
#include "color_helpers.h"
#include "convar.h"
#include "main.hpp"
#include "steamcompmgr.hpp"

extern gamescope::ConVar<bool> cv_hdr_enabled;

namespace gamescope::overlay::pic
{
	namespace
	{
		// A curve's axes: the frame, gridlines and their labels; where a value lands.
		struct Plot
		{
			ImRect rc;
			float flX0, flX1, flY0, flY1;
			mutable float flLabelY = 1e9f;   // the last label's line, going up
			ImVec2 At( float x, float y ) const
			{
				return ImVec2( rc.Min.x + std::clamp( ( x - flX0 ) / ( flX1 - flX0 ), 0.0f, 1.0f ) * rc.GetWidth(),
				               rc.Max.y - std::clamp( ( y - flY0 ) / ( flY1 - flY0 ), 0.0f, 1.0f ) * rc.GetHeight() );
			}
			void GridX( float x, const char *pszLabel ) const
			{
				const float px = std::floor( At( x, flY0 ).x );
				Dl()->AddLine( ImVec2( px, rc.Min.y ), ImVec2( px, rc.Max.y ), Col( Role::Line ), Hairline() );
				const float w = TextW( pszLabel ), xT = std::clamp( px - w * 0.5f, rc.Min.x, rc.Max.x - w );
				DrawText( ImRect( xT, rc.Max.y + Px( 2.0f ), xT + w + 1.0f, rc.Max.y + Px( 2.0f ) + LineH() ), TypeRole::Meta, Col( Role::TextMeta ), pszLabel );
			}
			void GridY( float y, const char *pszLabel ) const
			{
				const float py = std::floor( At( flX0, y ).y ), h = LineH();
				Dl()->AddLine( ImVec2( rc.Min.x, py ), ImVec2( rc.Max.x, py ), Col( Role::Line ), Hairline() );
				if ( flLabelY - py < h )
					return;   // no room for its text
				flLabelY = py;
				DrawText( ImRect( rc.Min.x - TextW( pszLabel ) - Px( tok::kXS ) - 1.0f, py - h * 0.5f, rc.Min.x - Px( tok::kXS ), py + h * 0.5f ), TypeRole::Meta, Col( Role::TextMeta ), pszLabel );
			}
			void Curve( auto &&fn, ImU32 col, float flThick ) const
			{
				std::array<ImVec2, 97> p;
				for ( size_t i = 0; i < p.size(); i++ )
				{
					const float x = flX0 + ( flX1 - flX0 ) * (float)i / (float)( p.size() - 1 );
					p[ i ] = At( x, fn( x ) );
				}
				Dl()->AddPolyline( p.data(), (int)p.size(), col, 0, flThick );
			}
		};
	}

	// ---- the game's picture inside the output ----------------------------------------
	void DrawScaling( const ImRect &rcAll )
	{
		ImRect rc = rcAll;
		const GameOnScreen g = OnScreen();
		const float flOutW = g.flOutW, flOutH = g.flOutH, flGameW = (float)g.uW, flGameH = (float)g.uH, flShownW = g.Width(), flShownH = g.Height();
		const char *pszMode = "Auto";
		switch ( g_wantedUpscaleScaler )
		{
			case GamescopeUpscaleScaler::INTEGER: pszMode = "Integer"; break;
			case GamescopeUpscaleScaler::FIT:     pszMode = "Fit"; break;
			case GamescopeUpscaleScaler::FILL:    pszMode = "Fill"; break;
			case GamescopeUpscaleScaler::STRETCH: pszMode = "Stretch"; break;
			default: break;
		}
		const std::string sScale = std::fabs( g.flScaleX - g.flScaleY ) < 0.005f ? Fmt( "%.2fx", g.flScaleX ) : Fmt( "%.2fx wide, %.2fx high", g.flScaleX, g.flScaleY );
		Caption( rc, Fmt( "%.0f x %.0f on %.0f x %.0f, ", flGameW, flGameH, flOutW, flOutH ) + sScale, pszMode );

		// Fill reaches past the screen: leave room so what is cut off can be drawn.
		const float flW = std::max( flOutW, std::min( flShownW, flOutW * 1.5f ) ), flH = std::max( flOutH, std::min( flShownH, flOutH * 1.5f ) );
		const Box b = Fit( { rc.Min.x, rc.Min.y, rc.GetWidth(), rc.GetHeight() }, flW, flH );
		const float k = b.w / flW;
		const ImVec2 c( std::floor( rc.GetCenter().x ), std::floor( rc.GetCenter().y ) );
		const auto Around = [ & ]( float w, float h ) { return ImRect( std::floor( c.x - w * k * 0.5f ), std::floor( c.y - h * k * 0.5f ), std::floor( c.x + w * k * 0.5f ), std::floor( c.y + h * k * 0.5f ) ); };
		const ImRect rcOut = Around( flOutW, flOutH ), rcGame = Around( flShownW, flShownH );

		Dl()->AddRectFilled( rcOut.Min, rcOut.Max, WithAlpha( Col( Role::Surface ), 1.0f ) );
		Dl()->PushClipRect( rcOut.Min, rcOut.Max, true );
		const LivePicture &p = LiveView_Get( LiveSource::Whole );
		if ( p.bReady )
			Dl()->AddImage( p.texAfter, rcGame.Min, rcGame.Max, ImVec2( 0, 0 ), p.uvMax );
		else
			Dl()->AddRectFilled( rcGame.Min, rcGame.Max, Accent( 0.20f ) );
		Dl()->PopClipRect();
		if ( rcGame.Min.x < rcOut.Min.x - 1.0f || rcGame.Min.y < rcOut.Min.y - 1.0f )
		{
			const ImRect r( std::max( rcGame.Min.x, rc.Min.x ), std::max( rcGame.Min.y, rc.Min.y ), std::min( rcGame.Max.x, rc.Max.x ), std::min( rcGame.Max.y, rc.Max.y ) );
			Dl()->AddRectFilled( r.Min, r.Max, Accent( 0.10f ) );
			Dashed( r.Min, ImVec2( r.Max.x, r.Min.y ), Accent( 0.7f ) );
			Dashed( ImVec2( r.Max.x, r.Min.y ), r.Max, Accent( 0.7f ) );
			Dashed( r.Max, ImVec2( r.Min.x, r.Max.y ), Accent( 0.7f ) );
			Dashed( ImVec2( r.Min.x, r.Max.y ), r.Min, Accent( 0.7f ) );
		}
		else if ( flGameW * k < rcGame.GetWidth() - 2.0f )
		{
			// The game's own size, as if every pixel were one of the screen's.
			const ImRect r = Around( flGameW, flGameH );
			const ImU32 col = Accent( 0.9f );
			Dashed( r.Min, ImVec2( r.Max.x, r.Min.y ), col );
			Dashed( ImVec2( r.Max.x, r.Min.y ), r.Max, col );
			Dashed( r.Max, ImVec2( r.Min.x, r.Max.y ), col );
			Dashed( ImVec2( r.Min.x, r.Max.y ), r.Min, col );
		}
		Dl()->AddRect( rcOut.Min, rcOut.Max, Col( Role::LineControl ) );
	}

	// ---- the loudness curve ------------------------------------------------------------
	void DrawAudioCurve( const ImRect &rcAll )
	{
		ImRect rc = Ground( rcAll );
		const config::AudioSettings &au = config::LiveSettings().audio;
		const config::AudioDynamicsSettings &q = au.dynamics;
		const bool bPreset = q.preset != "off", bOn = bPreset && au.capture;
		const auto Out = [ & ]( float x ) { return DynamicsOutDb( x, q.threshold_db, q.ratio, q.makeup_db, q.ceiling_db ); };

		const float h = LineH();
		std::string s = "Off: as loud as the game makes it";
		if ( bPreset )
		{
			s = Fmt( "-40 dB leaves at %.0f, -6 dB at %.0f", Out( -40.0f ), Out( -6.0f ) );
			if ( !au.capture )
				s = "Not applied. " + s;
		}
		Caption( rc, s, "in across, out up, dB" );
		TakeBottom( rc, h + Px( 2.0f ) );
		rc.Min.x += TextW( "-60" ) + Px( tok::kS );
		rc.Min.y += h * 0.5f;
		const float flSide = std::min( rc.GetWidth(), rc.GetHeight() * 2.4f );   // wide is fine, a sliver is not
		const Plot p { ImRect( rc.Min.x, rc.Min.y, rc.Min.x + flSide, rc.Max.y ), -60.0f, 0.0f, -60.0f, 0.0f };
		for ( float v : { -60.0f, -40.0f, -20.0f, 0.0f } )
		{
			p.GridX( v, Fmt( "%.0f", v ).c_str() );
			p.GridY( v, Fmt( "%.0f", v ).c_str() );
		}
		Dashed( p.At( -60.0f, -60.0f ), p.At( 0.0f, 0.0f ), Col( Role::TextMeta ) );   // unchanged
		p.Curve( [ & ]( float x ) { return bPreset ? Out( x ) : x; },
		         Accent( bOn ? 1.0f : 0.45f ), std::max( 1.0f, Px( 2.0f ) ) );
		if ( bPreset && q.ratio > 1.0f && q.threshold_db >= -60.0f )
			Dashed( p.At( q.threshold_db, -60.0f ), p.At( q.threshold_db, 0.0f ), Accent( 0.6f ) );
	}

	// ---- HDR brightness ------------------------------------------------------------------
	void DrawHdrCurve( const ImRect &rcAll )
	{
		ImRect rc = Ground( rcAll );
		const auto &cm = g_ColorMgmt.pending;
		const bool bOn = cv_hdr_enabled;
		const float h = LineH(), a = bOn ? 1.0f : 0.45f;
		const float flSdr = cm.flSDROnHDRBrightness * cm.flSDRInputGain;
		const std::string s = Fmt( "White of regular content: %.0f nits", flSdr );
		Caption( rc, bOn ? s : "HDR is off. " + s, "nits" );
		const bool bKey = rc.GetHeight() >= 6.0f * h;   // small: the curves alone
		const ImRect rcKey = bKey ? TakeBottom( rc, h, Px( tok::kXS ) ) : ImRect();
		if ( bKey )
			TakeBottom( rc, h + Px( 2.0f ) );
		rc.Min.x += TextW( "1000" ) + Px( tok::kS );
		rc.Min.y += h * 0.5f;
		// Up: nits on the PQ scale, which spaces them about as the eye does.
		const Plot p { rc, 0.0f, 1.0f, 0.0f, nits_to_pq( 4000.0f ) };
		for ( float flNits : { 0.0f, 10.0f, 100.0f, 1000.0f, 4000.0f } )
			p.GridY( nits_to_pq( flNits ), Fmt( "%.0f", flNits ).c_str() );
		if ( bKey )
		{
			p.GridX( 0.0f, "black" );
			p.GridX( 1.0f, "brightest" );
		}
		p.Curve( [ & ]( float x ) { return nits_to_pq( std::min( 10000.0f, pq_to_nits( x ) * cm.flHDRInputGain ) ); }, Accent( 0.45f * a ), std::max( 1.0f, Px( 2.0f ) ) );
		p.Curve( [ & ]( float x ) { return nits_to_pq( std::min( 10000.0f, flSdr * std::pow( x, 2.2f ) ) ); }, Accent( a ), std::max( 1.0f, Px( 2.0f ) ) );
		const auto Line = [ & ]( float x, float flAlpha, const char *psz )
		{
			Dl()->AddLine( ImVec2( x, rcKey.GetCenter().y ), ImVec2( x + Px( 14.0f ), rcKey.GetCenter().y ), Accent( flAlpha ), std::max( 1.0f, Px( 2.0f ) ) );
			DrawText( ImRect( x + Px( 18.0f ), rcKey.Min.y, rcKey.Max.x, rcKey.Max.y ), TypeRole::Meta, Col( Role::TextLabel ), psz );
			return x + Px( 18.0f ) + TextW( psz ) + Px( tok::kM );
		};
		if ( bKey )
			Line( Line( rcKey.Min.x, a, "Regular" ), 0.45f * a, "HDR" );
	}

	// ---- True Sens --------------------------------------------------------------------------
	// The hand's way for one full turn: Low, High, and this game without and with the multiplier.
	void DrawTrueSens( const ImRect &rcAll )
	{
		ImRect rc = Ground( rcAll );
		const int nDpi = std::max( 1, TrueSens_GetDpi() );
		const double flLow = TrueSens_LowInches(), flHigh = TrueSens_HighInches(), flGame = TrueSens_GameCounts360() / (double)nDpi;
		const double flMult = TrueSens_Multiplier();
		const bool bHigh = TrueSens_GetUseHigh();
		struct { const char *psz; double fl; ImU32 col; } a[] = {
			{ "Low", flLow, Accent( bHigh ? 0.36f : 0.9f ) },
			{ "High", flHigh, Accent( bHigh ? 0.9f : 0.36f ) },
			{ "Game alone", flGame, WithAlpha( Col( Role::TextLabel ), 0.5f ) },
			{ "Game, matched", flMult > 0.0 ? flGame / flMult : 0.0, Accent( 0.62f ) },
		};
		double flMax = 0.0;
		float flName = 0.0f;
		for ( const auto &x : a )
			flMax = std::max( flMax, x.fl ), flName = std::max( flName, TextW( x.psz ) );
		Caption( rc, TrueSens_GetEnabled() ? "Mouse way for one full turn" : "Off. Mouse way for one full turn", Fmt( "%d DPI", nDpi ).c_str() );
		const float flNum = TextW( "not recorded" ) + Px( tok::kS ), flStep = rc.GetHeight() / (float)std::size( a );
		const float x0 = rc.Min.x + flName + Px( tok::kM ), flRoom = std::max( 1.0f, rc.Max.x - x0 - flNum );
		for ( size_t i = 0; i < std::size( a ); i++ )
		{
			const float y = rc.Min.y + flStep * (float)i, hB = std::min( flStep * 0.6f, Px( 26.0f ) ), yB = std::floor( y + ( flStep - hB ) * 0.5f );
			DrawText( ImRect( rc.Min.x, y, x0, y + flStep ), TypeRole::Meta, Col( Role::TextLabel ), a[ i ].psz );
			const float w = a[ i ].fl > 0.0 && flMax > 0.0 ? std::max( 2.0f, (float)( a[ i ].fl / flMax ) * flRoom ) : 0.0f;
			if ( w > 0.0f )
				Dl()->AddRectFilled( ImVec2( x0, yB ), ImVec2( x0 + w, yB + hB ), a[ i ].col );
			DrawText( ImRect( x0 + w + ( w > 0.0f ? Px( tok::kS ) : 0.0f ), y, rc.Max.x, y + flStep ), TypeRole::Meta, Col( a[ i ].fl > 0.0 ? Role::TextPrimary : Role::TextMeta ),
			          a[ i ].fl > 0.0 ? Fmt( "%.1f cm", a[ i ].fl * 2.54 ).c_str() : "not recorded" );
		}
	}

	// ---- where notifications appear ------------------------------------------------------------
	void DrawToastPlacement( const ImRect &rcAll )
	{
		ImRect rc = rcAll;
		const config::OverlaySettings &o = config::LiveSettings().overlay;
		const GameOnScreen g = OnScreen();
		const float flOutW = g.flOutW, flOutH = g.flOutH;
		std::string sName = o.notification_placement;
		std::replace( sName.begin(), sName.end(), '-', ' ' );
		if ( !sName.empty() )
			sName[ 0 ] = (char)toupper( sName[ 0 ] );
		Caption( rc, sName + ", to scale", "newest first" );
		const Box b = Fit( { rc.Min.x, rc.Min.y, rc.GetWidth(), rc.GetHeight() }, flOutW, flOutH );
		const ImRect rcOut( b.x, b.y, b.x + b.w, b.y + b.h );
		Dl()->AddRectFilled( rcOut.Min, rcOut.Max, WithAlpha( Col( Role::Surface ), 1.0f ) );
		const LivePicture &p = LiveView_Get( LiveSource::Whole );
		if ( p.bReady )
		{
			const ImVec2 c = rcOut.GetCenter(), v( g.Width() / flOutW * b.w * 0.5f, g.Height() / flOutH * b.h * 0.5f );
			Dl()->PushClipRect( rcOut.Min, rcOut.Max, true );
			Dl()->AddImage( p.texAfter, ImVec2( c.x - v.x, c.y - v.y ), ImVec2( c.x + v.x, c.y + v.y ), ImVec2( 0, 0 ), p.uvMax, IM_COL32( 255, 255, 255, 140 ) );
			Dl()->PopClipRect();
		}
		// To scale: Notifications.cpp's card is 360 wide, 24 from the edge, a line of text high.
		const float k = b.w / flOutW * o.notification_scale;
		const ImVec2 size( 360.0f * k, 42.0f * k );
		const float m = 24.0f * k;
		const std::string &s = o.notification_placement;
		const auto Has = [ & ]( const char *psz ) { return s.find( psz ) != std::string::npos; };
		const float x = Has( "left" ) ? rcOut.Min.x + m : Has( "right" ) ? rcOut.Max.x - m - size.x : rcOut.GetCenter().x - size.x * 0.5f;
		float y = Has( "top" ) ? rcOut.Min.y + m : Has( "bottom" ) ? rcOut.Max.y - m - size.y : rcOut.GetCenter().y - size.y * 0.5f;
		const float dy = ( size.y + 13.0f * k ) * ( Has( "bottom" ) ? -1.0f : 1.0f );
		for ( int i = 0; i < 2; i++, y += dy )
		{
			const float a = o.opacity_notifications * ( i ? 0.5f : 1.0f );
			Dl()->AddRectFilled( ImVec2( x, y ), ImVec2( x + size.x, y + size.y ), WithAlpha( Col( Role::Surface ), a ), 8.0f * k );
			Dl()->AddRectFilled( ImVec2( x, y ), ImVec2( x + std::max( 1.0f, 3.0f * k ), y + size.y ), Accent( a ) );
			Dl()->AddRect( ImVec2( x, y ), ImVec2( x + size.x, y + size.y ), Accent( 0.6f * a ), 8.0f * k );
		}
		Dl()->AddRect( rcOut.Min, rcOut.Max, Col( Role::LineControl ) );
	}
}
