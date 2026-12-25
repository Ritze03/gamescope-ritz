// Pictures of a size, a curve or a place: scaling, the loudness curve, HDR brightness,
// True Sens, the notifications' corner. From the settings and the sizes in use; nothing measured.
#include "PicturesKit.h"

#include <array>

#include "Config/ConfigManager.h"
#include "LiveView.h"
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
