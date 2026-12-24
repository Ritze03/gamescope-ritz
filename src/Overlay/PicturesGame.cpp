// Pictures with the running game in them: the Shaders comparisons, the crosshair, the zoom;
// and the pointer. Where the live picture (LiveView.h) is not available each says why, or shows
// a test picture instead.
#include "PicturesKit.h"

#include "Config/ConfigManager.h"
#include "Crosshair.h"
#include "CursorArt.h"
#include "LiveView.h"
#include "PointerMapping.h"
#include "main.hpp"
#include "steamcompmgr.hpp"

extern float g_flMaxWindowScale;

namespace gamescope::overlay::pic
{
	GameOnScreen OnScreen()
	{
		GameOnScreen g;
		g.flOutW = (float)std::max( 1, (int)g_nOutputWidth );
		g.flOutH = (float)std::max( 1, (int)g_nOutputHeight );
		g.uW = g_uBaseLayerSourceWidth ? g_uBaseLayerSourceWidth : (uint32_t)std::max( 1, (int)g_nNestedWidth );
		g.uH = g_uBaseLayerSourceHeight ? g_uBaseLayerSourceHeight : (uint32_t)std::max( 1, (int)g_nNestedHeight );
		const ScalerRatios r = ComputeScalerRatios( g_wantedUpscaleScaler, g.flOutW, g.flOutH, (float)std::max( 1, (int)g_nNestedWidth ),
			(float)std::max( 1, (int)g_nNestedHeight ), (float)g.uW, (float)g.uH, g_flMaxWindowScale );
		g.flScaleX = std::max( 0.01f, r.x );
		g.flScaleY = std::max( 0.01f, r.y );
		return g;
	}

	namespace
	{
		void Nearest( bool bOn )
		{
			const ImGuiPlatformIO &io = ImGui::GetPlatformIO();
			if ( ImDrawCallback fn = bOn ? io.DrawCallback_SetSamplerNearest : io.DrawCallback_SetSamplerLinear )
				Dl()->AddCallback( fn, nullptr );
		}

		// Half dark, half bright: what a thing drawn over a game has to be seen on.
		void TestGround( const ImRect &rc )
		{
			const float x = std::floor( rc.GetCenter().x );
			Dl()->AddRectFilled( rc.Min, ImVec2( x, rc.Max.y ), WithAlpha( Col( Role::Surface ), 1.0f ) );
			Dl()->AddRectFilled( ImVec2( x, rc.Min.y ), rc.Max, WithAlpha( Col( Role::TextPrimary ), 0.88f ) );
		}

		// flGameW x flGameH game pixels around the game's centre, filling rc; false if there is no
		// live picture (yet) or it does not reach that far.
		bool GameCenter( const ImRect &rc, float flGameW, float flGameH, bool bNearest )
		{
			const LivePicture *p = &LiveView_Get( LiveSource::Crop );
			float flPerX = 1.0f, flPerY = 1.0f;   // game pixels per picture pixel
			if ( !p->bReady || flGameW > (float)p->nWidth || flGameH > (float)p->nHeight )
			{
				p = &LiveView_Get( LiveSource::Whole );
				if ( !p->bReady || p->nWidth <= 0 || p->nHeight <= 0 || flGameW > (float)p->nGameWidth + 1.0f || flGameH > (float)p->nGameHeight + 1.0f )
					return false;
				flPerX = (float)p->nGameWidth / (float)p->nWidth;
				flPerY = (float)p->nGameHeight / (float)p->nHeight;
			}
			const float u = p->uvMax.x * 0.5f, v = p->uvMax.y * 0.5f;
			const float du = u * flGameW / flPerX / (float)p->nWidth, dv = v * flGameH / flPerY / (float)p->nHeight;
			Nearest( bNearest );
			Dl()->AddImage( p->texAfter, rc.Min, rc.Max, ImVec2( u - du, v - dv ), ImVec2( u + du, v + dv ) );
			Nearest( false );
			return true;
		}

		// The divider: press or drag anywhere on the picture, double click for the middle.
		void Divide( const ImRect &rc, const char *pszId, float &flSplit )
		{
			const ImGuiID id = ImGui::GetCurrentWindow()->GetID( pszId );
			if ( !ImGui::ItemAdd( rc, id, nullptr, ImGuiItemFlags_NoNav ) )
				return;
			bool bHovered = false, bHeld = false;
			ImGui::ButtonBehavior( rc, id, &bHovered, &bHeld );
			if ( bHovered && ImGui::IsMouseDoubleClicked( ImGuiMouseButton_Left ) )
				flSplit = 0.5f;
			else if ( bHeld && rc.GetWidth() > 1.0f && ImGui::IsMouseDragging( ImGuiMouseButton_Left, 1.0f ) )
				flSplit = std::clamp( ( ImGui::GetIO().MousePos.x - rc.Min.x ) / rc.GetWidth(), 0.0f, 1.0f );
			if ( bHovered || bHeld )
				ImGui::SetMouseCursor( ImGuiMouseCursor_ResizeEW );

			const ImVec2 c( std::floor( rc.Min.x + rc.GetWidth() * flSplit ), std::floor( rc.GetCenter().y ) );
			const float r = Px( 9.0f );
			Dl()->PushClipRect( rc.Min, rc.Max, true );
			Dl()->AddLine( ImVec2( c.x, rc.Min.y ), ImVec2( c.x, rc.Max.y ), Accent( 1.0f ), Hairline() );
			Dl()->AddCircleFilled( c, r, WithAlpha( Col( Role::Surface ), 0.85f ) );
			Dl()->AddCircle( c, r, Accent( bHovered || bHeld ? 1.0f : 0.8f ), 0, Hairline() );
			glyph::Chevron( ImVec2( c.x - r * 0.45f, c.y ), r * 0.8f, glyph::Dir::Left, Col( Role::TextPrimary ) );
			glyph::Chevron( ImVec2( c.x + r * 0.45f, c.y ), r * 0.8f, glyph::Dir::Right, Col( Role::TextPrimary ) );
			Dl()->PopClipRect();
		}

		void Compare( ImRect rc, LiveSource eSource, float &flSplit, const char *pszId )
		{
			const LivePicture &p = LiveView_Get( eSource );
			const bool bCompare = p.bReady && p.bEffects;
			ImRect rcCaption;
			if ( bCompare )
				rcCaption = TakeBottom( rc, LineH(), Px( tok::kXS ) );
			else
				Caption( rc, p.bReady ? "No effect is on, nothing to compare" : " ", "" );
			if ( !p.bReady )
			{
				Ground( rc );
				const float h = 2.0f * LineH(), y = std::max( rc.Min.y, rc.GetCenter().y - h * 0.5f );
				Wrapped( ImRect( rc.Min.x + Px( tok::kS ), y, rc.Max.x - Px( tok::kS ), rc.Max.y ), TypeRole::Meta, Col( Role::TextMeta ), p.pszReason, true );
				return;
			}
			const ImRect rcImage = LiveView_DrawCompare( rc, bCompare ? flSplit : 1.0f, eSource );
			if ( !bCompare )
				return;
			Divide( rcImage, pszId, flSplit );
			DrawText( rcCaption, TypeRole::Meta, Col( Role::TextLabel ), "Without effects" );
			DrawText( rcCaption, TypeRole::Meta, Col( Role::TextLabel ), "With effects", TextAlign::Right );
			if ( eSource == LiveSource::Crop && rcCaption.GetWidth() > TextW( "Without effects" "With effects" "real pixels" ) + Px( tok::kXL ) )
				DrawText( rcCaption, TypeRole::Meta, Col( Role::TextMeta ), "real pixels", TextAlign::Center );
		}
		float s_flSplitWhole = 0.5f, s_flSplitCrop = 0.5f;
	}

	void DrawLiveCompare( const ImRect &rc )  { Compare( rc, LiveSource::Whole, s_flSplitWhole, "##split" ); }
	void DrawSharpCompare( const ImRect &rc ) { Compare( rc, LiveSource::Crop, s_flSplitCrop, "##splitcrop" ); }

	// The real crosshair, its own pixels, enlarged by a whole number over the middle of the game.
	void DrawCrosshair( const ImRect &rcAll )
	{
		ImRect rc = rcAll;
		const ImRect rcCaption = TakeBottom( rc, LineH(), Px( tok::kXS ) );
		const GameOnScreen g = OnScreen();
		CrosshairFrame frame;
		frame.flCenterX = g.flOutW * 0.5f;
		frame.flCenterY = g.flOutH * 0.5f;
		const crosshair::ScaleRef ref = Crosshair_ScaleReference( g.uW, g.uH );
		if ( ref.uWidth > 0 && ref.uHeight > 0 )
		{
			frame.flGamePixelScaleX = crosshair::RefPixelScale( g.Width(), ref.uWidth );
			frame.flGamePixelScaleY = crosshair::RefPixelScale( g.Height(), ref.uHeight );
			frame.uGameWidth = ref.uWidth;
			frame.uGameHeight = ref.uHeight;
		}
		const CrosshairPixels &px = Crosshair_Pixels( frame );
		const int nW = px.bounds.x1 - px.bounds.x0, nH = px.bounds.y1 - px.bounds.y0;
		const int n = WholeZoom( rc.GetWidth() * 0.72f, rc.GetHeight() * 0.72f, std::max( nW, 8 ), std::max( nH, 8 ), 24 );

		// The crosshair's own output pixels sit on whole blocks of n; the game's centre with them.
		const ImVec2 c( std::floor( rc.GetCenter().x ), std::floor( rc.GetCenter().y ) );
		const float ox = std::floor( frame.flCenterX ), oy = std::floor( frame.flCenterY );
		const float flBackW = rc.GetWidth() / ( (float)n * g.flScaleX ), flBackH = rc.GetHeight() / ( (float)n * g.flScaleY );
		const bool bLive = GameCenter( rc, flBackW, flBackH, true );
		if ( !bLive )
			TestGround( rc );

		const bool bOn = Crosshair_IsEnabled();
		Dl()->PushClipRect( rc.Min, rc.Max, true );
		const ImDrawListFlags nFlags = Dl()->Flags;
		Dl()->Flags &= ~ImDrawListFlags_AntiAliasedFill;
		for ( const CrosshairPixels::Rect &r : px.rects )
			Dl()->AddRectFilled( ImVec2( c.x + ( (float)r.rc.x0 - ox ) * (float)n, c.y + ( (float)r.rc.y0 - oy ) * (float)n ),
			                     ImVec2( c.x + ( (float)r.rc.x1 - ox ) * (float)n, c.y + ( (float)r.rc.y1 - oy ) * (float)n ), Dim( r.col, bOn ? 1.0f : 0.45f ) );
		Dl()->Flags = nFlags;
		Dl()->PopClipRect();
		Dl()->AddRect( rc.Min, rc.Max, Col( Role::Line ) );

		std::string s = px.rects.empty() ? std::string( "Line and dot are off" ) : Fmt( "%d x %d px, shown %dx", nW, nH, n );
		if ( !bOn )
			s = "Off. " + s;
		DrawText( rcCaption, TypeRole::Meta, Col( Role::TextLabel ), s.c_str() );
		if ( const char *psz = bLive ? "over the game" : "over a test picture"; TextW( ( s + psz ).c_str() ) + Px( tok::kM ) <= rcCaption.GetWidth() )
			DrawText( rcCaption, TypeRole::Meta, Col( Role::TextMeta ), psz, TextAlign::Right );
	}

	// The zoom's shape and size on the screen, to scale, with the real magnification inside.
	void DrawZoom( const ImRect &rcAll )
	{
		ImRect rc = rcAll;
		const config::ZoomSettings &z = config::LiveSettings().zoom;
		const GameOnScreen g = OnScreen();
		const float flScreenW = std::min( g.flOutW, g.Width() ), flScreenH = std::min( g.flOutH, g.Height() );
		const LivePicture &p = LiveView_Get( LiveSource::Whole );
		const float flFactor = std::clamp( z.factor, 1.5f, 5.0f );
		const float flAcross = std::min( flScreenW, z.shape == "rectangle" ? flScreenW * z.width : flScreenH * z.size ) / flFactor / g.flScaleX;
		const std::string sCap = Fmt( "%.1fx, ", flFactor ) + ( z.shape == "rectangle"
			? Fmt( "%.0f %% wide, %.0f %% high", z.width * 100.0f, z.height * 100.0f )
			: Fmt( "%.0f %% of the height", z.size * 100.0f ) ) + Fmt( ", %.0f game px across", flAcross );
		Caption( rc, z.enabled ? sCap : "Off. " + sCap, p.bReady ? "" : "test picture" );
		const Box b = Fit( { rc.Min.x, rc.Min.y, rc.GetWidth(), rc.GetHeight() }, flScreenW, flScreenH );
		const ImRect rcScreen( b.x, b.y, b.x + b.w, b.y + b.h );

		if ( p.bReady )
			Dl()->AddImage( p.texAfter, rcScreen.Min, rcScreen.Max, ImVec2( 0, 0 ), p.uvMax );
		else
			TestGround( rcScreen );

		const bool bCircle = z.shape != "rectangle" && z.shape != "square";
		ImVec2 half( b.h * z.size * 0.5f, b.h * z.size * 0.5f );
		if ( z.shape == "rectangle" )
			half = ImVec2( b.w * z.width * 0.5f, b.h * z.height * 0.5f );
		half = ImVec2( std::min( half.x, b.w * 0.5f ), std::min( half.y, b.h * 0.5f ) );
		const ImVec2 c = rcScreen.GetCenter(), a( c.x - half.x, c.y - half.y ), e( c.x + half.x, c.y + half.y );
		const float flRound = bCircle ? half.x : 0.0f;
		if ( p.bReady )
		{
			const ImVec2 d( half.x / b.w / flFactor * p.uvMax.x, half.y / b.h / flFactor * p.uvMax.y ), m( p.uvMax.x * 0.5f, p.uvMax.y * 0.5f );
			Dl()->AddImageRounded( p.texAfter, a, e, ImVec2( m.x - d.x, m.y - d.y ), ImVec2( m.x + d.x, m.y + d.y ), IM_COL32_WHITE, flRound );
		}
		else
			Dl()->AddRectFilled( a, e, Accent( 0.30f ), flRound );
		Dl()->AddRect( a, e, IM_COL32_BLACK, flRound, 0, Hairline() );   // the zoom's own ring is black
		// What is enlarged, in its real size.
		const ImVec2 s( half.x / flFactor, half.y / flFactor );
		Dl()->AddRect( ImVec2( c.x - s.x, c.y - s.y ), ImVec2( c.x + s.x, c.y + s.y ), Accent( 0.9f ), bCircle ? s.x : 0.0f, 0, Hairline() );
		Dl()->AddRect( rcScreen.Min, rcScreen.Max, Col( Role::Line ) );

	}

	// The chosen pointer in its real size and enlarged, over dark and bright; every shape below.
	void DrawCursor( const ImRect &rcAll )
	{
		ImRect rc = Ground( rcAll );
		const CursorPaint paint = CursorArt_Paint();
		const std::span<const PointerShape> shapes = PointerShapes();
		const PointerShape &cur = CursorArt_CurrentShape();
		const auto Extent = []( const PointerShape &s )
		{
			CursorPoint a = s.outline[ 0 ], b = a;
			for ( const CursorPoint &q : s.outline )
				a = { std::min( a.x, q.x ), std::min( a.y, q.y ) }, b = { std::max( b.x, q.x ), std::max( b.y, q.y ) };
			return ImVec4( a.x, a.y, b.x, b.y );
		};
		// Centred in a box; the hotspot follows from the shape's extent.
		const auto Centred = [ & ]( const PointerShape &s, const ImRect &r, float flScale )
		{
			CursorPaint q = paint;
			q.flScale = flScale;
			const ImVec4 x = Extent( s );
			const CursorPoint tip = s.nTipVertex >= 0 ? s.outline[ (size_t)s.nTipVertex ] : s.hot;
			CursorArt_DrawShape( Dl(), s, q, r.GetCenter().x + ( tip.x - ( x.x + x.z ) * 0.5f ) * flScale, r.GetCenter().y + ( tip.y - ( x.y + x.w ) * 0.5f ) * flScale );
		};
		const auto FitScale = [ & ]( const PointerShape &s, const ImRect &r )
		{
			const ImVec4 x = Extent( s );
			return 0.72f * std::min( r.GetWidth() / ( x.z - x.x + paint.flStroke ), r.GetHeight() / ( x.w - x.y + paint.flStroke ) );
		};

		if ( rc.GetHeight() >= Px( 130.0f ) && shapes.size() > 1 )
		{
			const float h = std::clamp( rc.GetHeight() * 0.24f, Px( 30.0f ), Px( 90.0f ) );
			const ImRect rcRow = TakeBottom( rc, h, Px( tok::kS ) );
			const float w = std::min( h * 1.4f, ( rcRow.GetWidth() + Px( tok::kXS ) ) / (float)shapes.size() - Px( tok::kXS ) );
			for ( size_t i = 0; i < shapes.size(); i++ )
			{
				const float x = rcRow.Min.x + (float)i * ( w + Px( tok::kXS ) );
				const ImRect r( x, rcRow.Min.y, x + w, rcRow.Max.y );
				Dl()->AddRectFilled( r.Min, r.Max, Col( Role::SurfaceRaised ) );
				Dl()->AddRect( r.Min, r.Max, &shapes[ i ] == &cur ? Col( Role::AccentBase ) : Col( Role::Line ) );
				Centred( shapes[ i ], r, FitScale( shapes[ i ], r ) );
			}
		}
		const ImRect rcCaption = TakeBottom( rc, LineH(), Px( tok::kXS ) );
		TestGround( rc );
		Dl()->PushClipRect( rc.Min, rc.Max, true );
		const float xMid = std::floor( rc.Min.x + rc.GetWidth() * 0.5f );
		const ImRect rcReal( rc.Min.x, rc.Min.y, xMid, rc.Max.y ), rcBig( xMid, rc.Min.y, rc.Max.x, rc.Max.y );
		const float flReal = paint.flScale;
		Centred( cur, rcReal, flReal );
		const float flBig = std::max( flReal, FitScale( cur, rcBig ) );
		Centred( cur, rcBig, flBig );
		Dl()->PopClipRect();
		Dl()->AddRect( rc.Min, rc.Max, Col( Role::Line ) );
		DrawText( rcCaption, TypeRole::Meta, Col( Role::TextLabel ), "Real size" );
		DrawText( rcCaption, TypeRole::Meta, Col( Role::TextMeta ), Fmt( "%.1fx", flBig / std::max( 0.01f, flReal ) ).c_str(), TextAlign::Right );
	}
}
