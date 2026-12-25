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

}
