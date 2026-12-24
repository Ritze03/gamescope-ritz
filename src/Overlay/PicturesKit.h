// PicturesKit.h -- the shared strokes of the menu's pictures (Pictures*.cpp only).
// Colour roles, tokens and type roles, nothing else: a theme restyles every picture through
// those, and the few choices that are the pictures' own are the constants below.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>

#include "Fonts.h"
#include "PictureMath.h"
#include "Pictures.h"
#include "UI/Colors.h"
#include "UI/Controls.h"
#include "UI/Tokens.h"

namespace gamescope::overlay::pic
{
	using namespace gamescope::ui;
	using namespace gamescope::pictures;

	// ---- a theme may change these ----------------------------------------------
	inline constexpr bool  kGround = true;        // fill and outline behind a picture; false = none
	inline constexpr float kRound = 0.0f;         // corner radius of that ground, base units
	inline constexpr float kNumberScale = 1.9f;   // the large number, against TypeRole::Value

	// The strengths of the accent a picture tells its parts apart with; always with a label too.
	inline ImU32 Part( int i ) { static constexpr float k[] = { 0.95f, 0.62f, 0.36f }; return Accent( k[ std::clamp( i, 0, 2 ) ] ); }

	inline ImDrawList *Dl() { return ImGui::GetWindowDrawList(); }
	inline float LineH( TypeRole e = TypeRole::Meta ) { return MeasureText( e, "Ag" ).y; }
	inline float TextW( const char *psz, TypeRole e = TypeRole::Meta ) { return MeasureText( e, psz ).x; }

	inline std::string Fmt( const char *pszFormat, ... ) __attribute__(( format( printf, 1, 2 ) ));
	inline std::string Fmt( const char *pszFormat, ... )
	{
		char sz[ 192 ];
		va_list a;
		va_start( a, pszFormat );
		vsnprintf( sz, sizeof( sz ), pszFormat, a );
		va_end( a );
		return sz;
	}
	inline std::string Ms( double fl ) { return Fmt( "%.*f ms", fl < 1.0 ? 2 : 1, fl ); }

	// The ground, and what is left inside its padding.
	inline ImRect Ground( const ImRect &rc )
	{
		if ( !kGround )
			return rc;
		Dl()->AddRectFilled( rc.Min, rc.Max, Col( Role::SurfaceRaised ), Px( kRound ) );
		Dl()->AddRect( rc.Min, rc.Max, Col( Role::Line ), Px( kRound ) );
		const float p = std::min( Px( tok::kM ), rc.GetHeight() * 0.07f );
		return ImRect( rc.Min.x + p, rc.Min.y + p, rc.Max.x - p, rc.Max.y - p );
	}

	// Takes a strip off the bottom / top of rc.
	inline ImRect TakeBottom( ImRect &rc, float h, float flGap = 0.0f )
	{
		const ImRect r( rc.Min.x, std::max( rc.Min.y, rc.Max.y - h ), rc.Max.x, rc.Max.y );
		rc.Max.y = std::max( rc.Min.y, r.Min.y - flGap );
		return r;
	}
	inline ImRect TakeTop( ImRect &rc, float h, float flGap = 0.0f )
	{
		const ImRect r( rc.Min.x, rc.Min.y, rc.Max.x, std::min( rc.Max.y, rc.Min.y + h ) );
		rc.Min.y = std::min( rc.Max.y, r.Max.y + flGap );
		return r;
	}

	// Text on wrapped lines from the top of rc, as many as fit; returns how wide the last
	// line of the rect is filled (0 = it is free).
	inline float Wrapped( const ImRect &rc, TypeRole eRole, ImU32 col, const std::string &s, bool bCenter = false )
	{
		const float h = LineH( eRole );
		float y = rc.Min.y, flLast = 0.0f;
		for ( size_t i = 0; i < s.size() && y + h <= rc.Max.y + 1.0f; y += h )
		{
			size_t nEnd = i, nTry = i;
			while ( nTry < s.size() )
			{
				size_t n = s.find( ' ', nTry );
				n = n == std::string::npos ? s.size() : n;
				if ( nEnd > i && MeasureText( eRole, s.c_str() + i, s.c_str() + n ).x > rc.GetWidth() )
					break;
				nEnd = n;
				nTry = n + 1;
			}
			// The last line that fits takes the rest, so what is missing is marked.
			if ( y + 2.0f * h > rc.Max.y + 1.0f )
				nEnd = s.size();
			DrawText( ImRect( rc.Min.x, y, rc.Max.x, y + h ), eRole, col, s.substr( i, nEnd - i ).c_str(),
			          bCenter ? TextAlign::Center : TextAlign::Left );
			flLast = y + 2.0f * h > rc.Max.y + 1.0f ? MeasureText( eRole, s.c_str() + i, s.c_str() + nEnd ).x : 0.0f;
			i = nEnd + 1;
		}
		return flLast;
	}

	// The line under a picture, taken off the bottom of rc: what it says on the left, a mark on
	// the right. Two lines where one is too short for both; then only a mark that fits stays.
	inline void Caption( ImRect &rc, const std::string &sLeft, const char *pszRight = "", Role eLeft = Role::TextLabel )
	{
		const float h = LineH(), flRight = *pszRight ? TextW( pszRight ) + Px( tok::kM ) : 0.0f, flLeft = TextW( sLeft.c_str() );
		const bool bOne = flLeft + flRight <= rc.GetWidth();
		const bool bTwo = !bOne && rc.GetHeight() >= 5.0f * h;
		const ImRect r = TakeBottom( rc, bTwo ? 2.0f * h : h, Px( tok::kXS ) );
		const float flRest = bTwo ? Wrapped( r, TypeRole::Meta, Col( eLeft ), sLeft ) : flLeft;
		if ( !bTwo )
			DrawText( r, TypeRole::Meta, Col( eLeft ), sLeft.c_str() );
		if ( flRight > 0.0f && flRest + flRight <= r.GetWidth() )
			DrawText( ImRect( r.Min.x, r.Max.y - h, r.Max.x, r.Max.y ), TypeRole::Meta, Col( Role::TextMeta ), pszRight, TextAlign::Right );
	}

	// The large number; returns its width. The box is as high as NumberH().
	inline float NumberH() { return fonts::RasterSize( TypeSizePx( TypeRole::Value ) * kNumberScale ); }
	inline float Number( const ImVec2 &at, ImU32 col, const char *psz )
	{
		ImFont *pFont = fonts::Get( fonts::Style::Value );
		const float flSize = NumberH();
		Dl()->AddText( pFont, flSize, at, col, psz );
		return pFont->CalcTextSizeA( flSize, FLT_MAX, 0.0f, psz ).x;
	}

	// An estimate's fill: hatching in an outline, never a solid block.
	inline void Hatched( const ImRect &rc, ImU32 col )
	{
		if ( rc.GetWidth() <= 0.0f )
			return;
		Dl()->PushClipRect( rc.Min, rc.Max, true );
		const float h = rc.GetHeight(), flStep = Px( 5.0f );
		for ( float x = rc.Min.x - h; x < rc.Max.x; x += flStep )
			Dl()->AddLine( ImVec2( x, rc.Max.y ), ImVec2( x + h, rc.Min.y ), col, Hairline() );
		Dl()->PopClipRect();
		Dl()->AddRect( rc.Min, rc.Max, col, 0.0f, 0, Hairline() );
	}

	inline void Dashed( const ImVec2 &a, const ImVec2 &b, ImU32 col, float flThick = 0.0f )
	{
		const float flLen = std::hypot( b.x - a.x, b.y - a.y ), flDash = Px( 4.0f );
		if ( flLen <= 0.0f )
			return;
		const ImVec2 d( ( b.x - a.x ) / flLen, ( b.y - a.y ) / flLen );
		for ( float f = 0.0f; f < flLen; f += 2.0f * flDash )
		{
			const float e = std::min( flLen, f + flDash );
			Dl()->AddLine( ImVec2( a.x + d.x * f, a.y + d.y * f ), ImVec2( a.x + d.x * e, a.y + d.y * e ), col, flThick > 0.0f ? flThick : Hairline() );
		}
	}

	inline void Arrow( const ImVec2 &a, const ImVec2 &b, ImU32 col )
	{
		const float flLen = std::hypot( b.x - a.x, b.y - a.y ), s = std::min( Px( 5.0f ), flLen * 0.5f );
		if ( flLen <= 0.5f )
			return;
		const ImVec2 d( ( b.x - a.x ) / flLen, ( b.y - a.y ) / flLen );
		Dl()->AddLine( a, ImVec2( b.x - d.x * s, b.y - d.y * s ), col, Hairline() );
		Dl()->AddTriangleFilled( b, ImVec2( b.x - d.x * s - d.y * s * 0.6f, b.y - d.y * s + d.x * s * 0.6f ),
		                         ImVec2( b.x - d.x * s + d.y * s * 0.6f, b.y - d.y * s - d.x * s * 0.6f ), col );
	}

	// "Schematic": the mark of every picture computed from the settings alone.
	inline constexpr const char *kSchematic = "Schematic";

	// The game on the screen: the size it draws at, output pixels per game pixel, and what of the
	// output it covers. With the scaler wished for, so a change shows at once.
	struct GameOnScreen
	{
		uint32_t uW = 1, uH = 1;
		float flScaleX = 1.0f, flScaleY = 1.0f, flOutW = 1.0f, flOutH = 1.0f;
		float Width() const { return (float)uW * flScaleX; }
		float Height() const { return (float)uH * flScaleY; }
	};
	GameOnScreen OnScreen();

	// ---- the families, one per file ----------------------------------------------
	void DrawDelay( const ImRect &rc );
	void DrawDelayLine( const ImRect &rc );

	void DrawLiveCompare( const ImRect &rc );
	void DrawSharpCompare( const ImRect &rc );
	void DrawCrosshair( const ImRect &rc );
	void DrawZoom( const ImRect &rc );
	void DrawCursor( const ImRect &rc );

	void DrawFrameGen( const ImRect &rc );
	void DrawFrameTiming( const ImRect &rc );
	void DrawMotionBlur( const ImRect &rc );
	void DrawNullBinds( const ImRect &rc );
	void DrawAutoclicker( const ImRect &rc );

	void DrawScaling( const ImRect &rc );
	void DrawAudioCurve( const ImRect &rc );
	void DrawHdrCurve( const ImRect &rc );
	void DrawTrueSens( const ImRect &rc );
	void DrawToastPlacement( const ImRect &rc );
}
