// ShellPicker.cpp -- the one colour picker, always in the right column.
//
// From top to bottom: which kind (kept in overlay.color_picker), the colour with its code and Copy,
// the body of that kind, and the opacity if the colour has one (Entry::AlphaRow()).
#include "ShellState.h"

#include "Controls.h"
#include "Peek.h"

#include "Overlay/Palette.h"

#include "Config/ConfigManager.h"

#include <algorithm>
#include <cmath>

namespace gamescope::ui::shell
{
	namespace
	{
		float W( TypeRole e, const char *psz ) { return std::ceil( MeasureText( e, psz ).x ); }

		ImU32 Rgb( int n ) { return IM_COL32( ( n >> 16 ) & 255, ( n >> 8 ) & 255, n & 255, 255 ); }
		int   Pack( float r, float g, float b )
		{
			const auto C = []( float f ) { return (int)std::lround( ImSaturate( f ) * 255.0f ); };
			return C( r ) << 16 | C( g ) << 8 | C( b );
		}
		int FromHsv( const float ( &v )[ 3 ] )   // hue 0..1
		{
			float r, g, b;
			ImGui::ColorConvertHSVtoRGB( std::fmod( v[ 0 ], 1.0f ), v[ 1 ], v[ 2 ], r, g, b );
			return Pack( r, g, b );
		}

		// Black, white and grey have no hue: the last one is remembered, so no slider jumps.
		struct { std::string sId; int nRgb = -1; float v[ 3 ] = {}; float x = -1.0f, y = 0.0f; } s_Hsv;
		void Read( const Entry &e )
		{
			const int n = AsInt( e.Binding().Get() ) & 0xFFFFFF;
			if ( s_Hsv.sId != e.Id() )
				s_Hsv = { e.Id() };
			if ( s_Hsv.nRgb == n )
				return;
			float h, s, v;
			ImGui::ColorConvertRGBtoHSV( ( ( n >> 16 ) & 255 ) / 255.0f, ( ( n >> 8 ) & 255 ) / 255.0f, ( n & 255 ) / 255.0f, h, s, v );
			if ( s_Hsv.nRgb >= 0 && ( s <= 0.0f || v <= 0.0f ) )
			{
				h = s_Hsv.v[ 0 ];
				if ( v <= 0.0f )
					s = s_Hsv.v[ 1 ];
			}
			s_Hsv.nRgb = n;
			s_Hsv.v[ 0 ] = h; s_Hsv.v[ 1 ] = s; s_Hsv.v[ 2 ] = v;
			s_Hsv.x = -1.0f;
		}
		void Put( const Entry &e, int nRgb )
		{
			s_Hsv.nRgb = nRgb;
			if ( nRgb != ( AsInt( e.Binding().Get() ) & 0xFFFFFF ) )
				Commit( &e, Value{ nRgb } );
		}

		// The knob stays inside the track: 4 px free at both ends, 8 px wide.
		void Knob( const ImRect &rc, float f )
		{
			const float x = rc.Min.x + u( 4.0f ) + f * ( rc.GetWidth() - u( 16.0f ) ), cy = rc.GetCenter().y;
			ImDrawList *pDl = kit::Dl();
			pDl->AddRectFilled( ImVec2( x - u( 2.0f ), cy - u( 13.0f ) ), ImVec2( x + u( 10.0f ), cy + u( 13.0f ) ), Col( Role::Ink ), u( 6.0f ) );
			pDl->AddRectFilled( ImVec2( x, cy - u( 11.0f ) ), ImVec2( x + u( 8.0f ), cy + u( 11.0f ) ), IM_COL32_WHITE, u( 4.0f ) );
		}

		// Fills rc from colour a to b, left to right or top to bottom, with round corners.
		void Ramp( const ImRect &rc, ImU32 a, ImU32 b, bool bDown, float flR, ImDrawFlags eCorners )
		{
			ImDrawList *pDl = kit::Dl();
			const int n = pDl->VtxBuffer.Size;
			pDl->AddRectFilled( rc.Min, rc.Max, IM_COL32_WHITE, flR, eCorners );
			for ( int i = n; i < pDl->VtxBuffer.Size; i++ )
			{
				ImDrawVert &v = pDl->VtxBuffer.Data[ i ];
				const float t = bDown ? ( v.pos.y - rc.Min.y ) / rc.GetHeight() : ( v.pos.x - rc.Min.x ) / rc.GetWidth();
				const float flEdge = (float)( v.col >> IM_COL32_A_SHIFT ) / 255.0f;   // the soft rim
				v.col = Dim( kit::Mix( a, b, ImSaturate( t ) ), flEdge );
			}
		}

		// Several colours in a row, only the outer corners round.
		void Ramps( const ImRect &rc, const std::vector<ImU32> &cols, float flR, ImDrawFlags eFirst = ImDrawFlags_RoundCornersLeft, ImDrawFlags eLast = ImDrawFlags_RoundCornersRight )
		{
			const size_t n = cols.size() - 1;
			for ( size_t i = 0; i < n; i++ )
			{
				const auto X = [ & ]( size_t k ) { return k == n ? rc.Max.x : std::round( ImLerp( rc.Min.x, rc.Max.x, (float)k / (float)n ) ); };
				const ImDrawFlags e = ( i == 0 ? eFirst : 0 ) | ( i + 1 == n ? eLast : 0 );
				Ramp( ImRect( X( i ), rc.Min.y, X( i + 1 ), rc.Max.y ), cols[ i ], cols[ i + 1 ], false, e ? flR : 0.0f, e ? e : ImDrawFlags_RoundCornersNone );
			}
		}
		void Checks( const ImRect &rc )
		{
			ImDrawList *pDl = kit::Dl();
			const float q = ImMax( 2.0f, ur( 5.0f ) ), r = rc.GetHeight() * 0.5f;
			pDl->AddRectFilled( rc.Min, rc.Max, IM_COL32( 73, 78, 86, 255 ), r );
			for ( int j = 0; rc.Min.y + (float)j * q < rc.Max.y; j++ )
				for ( int i = j & 1; rc.Min.x + r * 0.6f + (float)i * q < rc.Max.x - r * 0.6f - q; i += 2 )
					pDl->AddRectFilled( ImVec2( rc.Min.x + r * 0.6f + (float)i * q, rc.Min.y + (float)j * q ),
						ImVec2( rc.Min.x + r * 0.6f + (float)( i + 1 ) * q, ImMin( rc.Min.y + (float)( j + 1 ) * q, rc.Max.y ) ), IM_COL32( 125, 130, 138, 255 ) );
		}
		std::vector<ImU32> Rainbow() { return { 0xFF0000FFu, 0xFF00FFFFu, 0xFF00FF00u, 0xFFFFFF00u, 0xFFFF0000u, 0xFFFF00FFu, 0xFF0000FFu }; }

		// One line: name, number, bar. The number can be typed like every other one: r is the row it
		// belongs to, or null for a part of the colour, which goes from 0 to flMax.
		Slide Channel( const char *pszName, const Ref &r, const std::string &sVal, float flMax, const ImRect &rc, float fl, const std::vector<ImU32> &cols, bool bChecks, bool bDead )
		{
			const float w = std::round( ( rc.GetWidth() - 2.0f * ur( 8.0f ) ) * 0.52f ), cy = std::round( rc.GetCenter().y );
			const ImRect rcB( rc.Max.x - ur( 8.0f ) - w, cy - ur( 7.0f ), rc.Max.x - ur( 8.0f ), cy + ur( 7.0f ) );
			Slide s = SliderAt( pszName, ImRect( rcB.Min.x, cy - ur( 14.0f ), rcB.Max.x, cy + ur( 14.0f ) ), fl, bDead );
			if ( bChecks )
				Checks( rcB );
			Ramps( rcB, cols, rcB.GetHeight() * 0.5f );
			kit::Rim( rcB, rcB.GetHeight() * 0.5f, White( 0.14f ) );
			Knob( rcB, s.fl );
			DrawText( ImRect( rc.Min.x + ur( 8.0f ), rc.Min.y, rcB.Min.x - u( 60.0f ), rc.Max.y ), TypeRole::SideLabel, Col( Role::TextPrimary ), pszName );
			const float x1 = rcB.Min.x - u( 12.0f );
			if ( r )
			{
				NumberAt( r, x1, cy, TypeRole::SideValue, At{ .eWhere = Where::Side }, bDead );
				return s;
			}
			const std::string sWhere = std::string( "part" ) + pszName;
			const float wV = W( TypeRole::SideValue, sVal.c_str() );
			ImGui::PushID( pszName );
			if ( s_sEditing == sWhere )
			{
				std::string sNew = std::to_string( (int)std::lround( fl * flMax ) );
				bool bDone = false;
				if ( EditAt( "num", ImRect( x1 - ImMax( wV + u( 14.0f ), u( 54.0f ) ), cy - ur( 13.0f ), x1, cy + ur( 13.0f ) ), &sNew, &bDone, TypeRole::SideValue, true ) )
				{
					char *pEnd = nullptr;
					const float v = std::strtof( sNew.c_str(), &pEnd );
					if ( pEnd != sNew.c_str() && std::isdigit( (unsigned char)sNew[ 0 ] ) )
					{
						s.bChanged = true;
						s.fl = ImSaturate( v / flMax );
					}
				}
				if ( bDone )
					EndTyping();
			}
			else
			{
				const ImRect rcHit( x1 - wV - u( 4.0f ), cy - u( 12.0f ), x1 + u( 4.0f ), cy + u( 12.0f ) );
				const Hit h = Press( "val", rcHit, !bDead );
				Fill( rcHit, Dim( Col( Role::Field2 ), kit::Hover( h.id, h.bHover ) ), 5.0f );
				DrawText( ImRect( rc.Min.x, rc.Min.y, x1, rc.Max.y ), TypeRole::SideValue, Col( Role::TextPrimary ), sVal.c_str(), TextAlign::Right );
				if ( h.bPressed )
					StartTyping( sWhere );
			}
			ImGui::PopID();
			return s;
		}

		// ---- the field: hue from left to right; black, the colour, white from top to bottom; greys on the right
		constexpr float kGrey = 0.07f;
		void FieldAt( const Entry &e, const ImRect &rc, bool bDead )
		{
			const float xg = std::round( rc.Max.x - rc.GetWidth() * kGrey ), ym = std::round( rc.GetCenter().y );
			ImDrawList *pDl = kit::Dl();
			// The hues, darker to the top and paler to the bottom over them: straight bands, unlike four
			// colours in the corners of a piece, which fold along its diagonal.
			const float r = u( 8.0f );
			const ImRect rcH( rc.Min, ImVec2( xg, rc.Max.y ) );
			Ramps( rcH, Rainbow(), r, ImDrawFlags_RoundCornersLeft, ImDrawFlags_RoundCornersNone );
			Ramp( ImRect( rcH.Min, ImVec2( xg, ym ) ), IM_COL32_BLACK, IM_COL32_BLACK_TRANS, true, r, ImDrawFlags_RoundCornersTopLeft );
			Ramp( ImRect( ImVec2( rcH.Min.x, ym ), rcH.Max ), White( 0.0f ), IM_COL32_WHITE, true, r, ImDrawFlags_RoundCornersBottomLeft );
			Ramp( ImRect( ImVec2( xg, rc.Min.y ), rc.Max ), IM_COL32_BLACK, IM_COL32_WHITE, true, r, ImDrawFlags_RoundCornersRight );
			kit::Rim( rc, r, White( 0.12f ) );

			const Hit h = Press( "field", rc, !bDead );
			static ImVec2 s_vWas, s_vOff;
			static bool s_bShift = false;
			float x = s_Hsv.x, y = s_Hsv.y;
			if ( x < 0.0f )
			{
				const float s = s_Hsv.v[ 1 ], v = s_Hsv.v[ 2 ];
				x = s < 0.01f ? 1.0f - kGrey * 0.5f : s_Hsv.v[ 0 ] * ( 1.0f - kGrey );
				y = s < 0.01f ? v : v * ( 2.0f - s ) * 0.5f;
			}
			if ( h.bPressed )
			{
				s_vOff = ImVec2( 0, 0 );
				s_bShift = false;
			}
			if ( h.bHeld )
			{
				SetPointerDragActive( true );
				const ImGuiIO &io = ImGui::GetIO();
				const ImVec2 p( ( io.MousePos.x - rc.Min.x ) / rc.GetWidth(), ( io.MousePos.y - rc.Min.y ) / rc.GetHeight() );
				if ( io.KeyShift )
				{
					// Slowly from where it is.
					if ( s_bShift )
					{
						x = ImSaturate( x + ( p.x - s_vWas.x ) * 0.1f );
						y = ImSaturate( y + ( p.y - s_vWas.y ) * 0.1f );
					}
					s_vOff = ImVec2( x - p.x, y - p.y );
				}
				else
				{
					x = ImSaturate( p.x + s_vOff.x );
					y = ImSaturate( p.y + s_vOff.y );
				}
				s_bShift = io.KeyShift;
				s_vWas = p;
				const float yy = std::fabs( y - 0.5f ) < 0.015f ? 0.5f : y;   // the pure colour catches
				float v[ 3 ] = { s_Hsv.v[ 0 ], 0.0f, yy };
				if ( x < 1.0f - kGrey )
				{
					v[ 0 ] = x / ( 1.0f - kGrey );
					v[ 1 ] = yy < 0.5f ? 1.0f : 2.0f - 2.0f * yy;
					v[ 2 ] = ImMin( 1.0f, 2.0f * yy );
				}
				std::copy( v, v + 3, s_Hsv.v );
				s_Hsv.x = x;
				s_Hsv.y = y;
				Put( e, FromHsv( v ) );
			}
			const ImVec2 c( rc.Min.x + x * rc.GetWidth(), rc.Min.y + y * rc.GetHeight() );
			pDl->AddCircle( c, u( 10.5f ), IM_COL32( 0, 0, 0, 140 ), 0, u( 4.0f ) );
			pDl->AddCircleFilled( c, u( 9.5f ), Rgb( AsInt( e.Binding().Get() ) ) );
			pDl->AddCircle( c, u( 9.5f ), IM_COL32_WHITE, 0, u( 2.5f ) );
		}

		// "#f80", "ff8800", "#FF8800CC"
		bool ParseCode( const std::string &s, int *pnRgb, float *pflAlpha )
		{
			std::string h;
			for ( char c : s )
				if ( std::isxdigit( (unsigned char)c ) )
					h += c;
				else if ( c != '#' && c != ' ' )
					return false;
			if ( h.size() == 3 || h.size() == 4 )
			{
				std::string d;
				for ( char c : h )
					d += { c, c };
				h = d;
			}
			if ( h.size() != 6 && h.size() != 8 )
				return false;
			*pnRgb = (int)std::strtoul( h.substr( 0, 6 ).c_str(), nullptr, 16 );
			*pflAlpha = h.size() == 8 ? (float)std::strtoul( h.substr( 6 ).c_str(), nullptr, 16 ) / 255.0f : -1.0f;
			return true;
		}
	}

	void DrawPicker( const Entry &e, float x, float *py, float w, bool bWhy )
	{
		const bool c = s_View.f.bCompact;
		const Entry *pA = e.AlphaRow();
		const Parameter *pCustom = Reg().FindParam( e.Id() + ".custom" );
		const bool bOff = pCustom && !AsBool( pCustom->Binding().Get() ), bDead = bWhy || bOff;
		float y = *py;
		if ( const Entry *pKind = Reg().FindEntry( "overlay.color_picker" ) )
		{
			const float h = ur( c ? 28.0f : 36.0f );
			Segments( pKind, ImRect( x, y, x + w, y + h ), At{ .eWhere = Where::Side }, false, true );
			y += h + ur( c ? 6.0f : 10.0f );
		}
		ImGui::PushID( e.Id().c_str() );
		Read( e );
		const int nVtx = kit::Dl()->VtxBuffer.Size;
		const float y0 = y;
		const int nRgb = AsInt( e.Binding().Get() ) & 0xFFFFFF;

		// The colour, its code, Copy.
		{
			static double s_flCopied = -9.0;
			const bool bCopied = ImGui::GetTime() - s_flCopied < 1.2;
			if ( bCopied )
				kit::NoteMoving();
			const float h = ur( 30.0f ), wB = ur( ButtonWidth( bCopied ? "Copied" : "Copy" ) );
			const std::string sCode = ColorCode( e );
			const float wF = ImMax( ur( 104.0f ), W( TypeRole::Code, sCode.c_str() ) + ur( 24.0f ) );
			const ImRect rcB( x + w - wB, y, x + w, y + h ), rcF( rcB.Min.x - ur( 8.0f ) - wF, y, rcB.Min.x - ur( 8.0f ), y + h );
			SwatchAt( "swatch", ImRect( x, y, rcF.Min.x - ur( 8.0f ), y + h ), e, false );
			const std::string sWhere = "hex" + e.Id();
			if ( s_sEditing == sWhere )
			{
				std::string s = sCode;
				bool bDone = false;
				if ( EditAt( "code", rcF, &s, &bDone, TypeRole::Code, false ) )
				{
					int n;
					float a;
					if ( ParseCode( s, &n, &a ) )
					{
						Commit( &e, Value{ n } );
						Read( e );   // hue and the others follow
						if ( a >= 0.0f && pA )
							Commit( pA, Value{ ImClamp( a, pA->Lo(), pA->Hi() ) } );
					}
				}
				if ( bDone )
					EndTyping();
			}
			else
			{
				const Hit h2 = Press( "code", rcF, !bDead );
				Fill( rcF, Black( 0.26f + 0.10f * kit::Hover( h2.id, h2.bHover ) ), 8.0f );
				DrawText( rcF, TypeRole::Code, Col( Role::TextPrimary ), sCode.c_str(), TextAlign::Center );
				if ( h2.bPressed )
					StartTyping( sWhere );
			}
			if ( ButtonAt( "copy", rcB, bCopied ? "Copied" : "Copy" ) )
			{
				controls::ClipboardWrite( sCode );
				s_flCopied = ImGui::GetTime();
			}
			y += h + ur( 8.0f );
		}

		const std::string &sKind = config::LiveSettings().overlay.color_picker;
		const float hR = ur( c ? 36.0f : 42.0f ), xl = x - ur( 8.0f ), xr = x + w + ur( 8.0f );
		if ( sKind == "simple" )
		{
			const ImRect rc( x, y, x + w, y + ur( c ? 100.0f : 176.0f ) );
			FieldAt( e, rc, bDead );
			y = rc.Max.y + ur( 8.0f );
		}
		else
		{
			const bool bRgb = sKind == "rgba";
			float v[ 3 ] = { s_Hsv.v[ 0 ], s_Hsv.v[ 1 ], s_Hsv.v[ 2 ] }, rgb[ 3 ] = { (float)( nRgb >> 16 & 255 ), (float)( nRgb >> 8 & 255 ), (float)( nRgb & 255 ) };
			constexpr const char *kNames[ 2 ][ 3 ] = { { "Hue", "Saturation", "Brightness" }, { "Red", "Green", "Blue" } };
			for ( int i = 0; i < 3; i++ )
			{
				std::vector<ImU32> cols;
				if ( bRgb )
					for ( int k = 0; k < 2; k++ )
					{
						float q[ 3 ] = { rgb[ 0 ], rgb[ 1 ], rgb[ 2 ] };
						q[ i ] = k ? 255.0f : 0.0f;
						cols.push_back( IM_COL32( (int)q[ 0 ], (int)q[ 1 ], (int)q[ 2 ], 255 ) );
					}
				else if ( i == 0 )
					cols = Rainbow();
				else
					for ( int k = 0; k < 2; k++ )
					{
						float q[ 3 ] = { v[ 0 ], v[ 1 ], v[ 2 ] };
						q[ i ] = (float)k;
						cols.push_back( Rgb( FromHsv( q ) ) );
					}
				char sz[ 24 ];
				if ( bRgb )
					snprintf( sz, sizeof( sz ), "%d", (int)rgb[ i ] );
				else
					snprintf( sz, sizeof( sz ), i ? "%d %%" : "%d°", (int)std::lround( v[ i ] * ( i ? 100.0f : 360.0f ) ) );
				const Slide s = Channel( kNames[ bRgb ][ i ], {}, sz, bRgb ? 255.0f : i ? 100.0f : 360.0f, ImRect( xl, y, xr, y + hR ), bRgb ? rgb[ i ] / 255.0f : v[ i ], cols, false, bDead );
				if ( s.bChanged )
				{
					if ( bRgb )
					{
						rgb[ i ] = std::round( s.fl * 255.0f );
						Commit( &e, Value{ (int)rgb[ 0 ] << 16 | (int)rgb[ 1 ] << 8 | (int)rgb[ 2 ] } );
						Read( e );
					}
					else
					{
						v[ i ] = s.fl;
						std::copy( v, v + 3, s_Hsv.v );
						s_Hsv.x = -1.0f;
						Put( e, FromHsv( v ) );
					}
				}
				y += hR;
			}
		}
		if ( pA )
		{
			const float d = pA->Hi() - pA->Lo(), f = d > 0.0f ? ( AsFloat( pA->Binding().Get() ) - pA->Lo() ) / d : 1.0f;
			const ImRect rc( xl, y, xr, y + hR );
			const peek::Row keep( WhereId( pA->Id(), Where::Side ), rc.Min, rc.Max, ImVec2( u( 8.0f ), u( 5.0f ) ) );
			const Slide s = Channel( pA->Title().c_str(), pA, {}, 0.0f, rc, ImSaturate( f ), { Rgb( nRgb ) & ~IM_COL32_A_MASK, Rgb( nRgb ) }, true, bDead );
			if ( s.bChanged )
				Commit( pA, Value{ std::round( ( pA->Lo() + s.fl * d ) * 100.0f ) / 100.0f } );
			MarkAt( *pA, pA, x + W( TypeRole::SideLabel, pA->Title().c_str() ) + u( 5.0f ), rc.GetCenter().y, bDead );
			y += hR;
		}
		if ( bDead )
		{
			kit::FadeVertices( kit::Dl(), nVtx, 0.46f, 0.75f );   // paler and greyer as a whole
			const ImVec2 m = ImGui::GetIO().MousePos;
			if ( bOff && !bWhy && s_bInput && ImRect( x, y0, x + w, y ).Contains( m ) )
				kit::Tip( "Not in use", "Turn on Custom colour to pick your own.", 0.4f );
		}
		ImGui::PopID();
		*py = y + ( c ? 0.0f : ur( 12.0f ) );
	}
}
