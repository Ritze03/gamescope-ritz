#include "Kit.h"

#include "../Fonts.h"
#include "../Palette.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <string_view>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gamescope::ui
{
	static ImFont *FontFor( const TypeSpec &t )
	{
		using fonts::Style;
		if ( t.nWeight >= 600 )
			return fonts::Get( Style::Name );
		if ( t.eFamily == Family::Mono )
			return fonts::Get( t.nWeight >= 500 ? Style::SegmentLabel : Style::Meta );
		return fonts::Get( t.nWeight >= 500 ? Style::Section : Style::Label );
	}

	ImFont *FontOf( TypeRole eRole ) { return FontFor( Type( eRole ) ); }
	float FontSizeOf( TypeRole eRole ) { return fonts::RasterSize( TypeSizePx( eRole ) ); }

	namespace
	{
		// Walks the glyphs of the set text; fn( codepoint, x, where it starts ) says whether to go on.
		// Returns the width up to there.
		template <typename Fn>
		float WalkGlyphs( ImFont *pFont, float flSize, const TypeSpec &t, const char *p, const char *pszEnd, Fn &&fn )
		{
			fonts::Prepare( pFont, flSize );
			ImFontBaked *pBaked = pFont->GetFontBaked( flSize );
			const float flK = flSize / pBaked->Size, flEm = flSize / kEmToFont, flTrack = t.flTracking * flEm;
			// Numbers that change have the face's digits of one width, so they do not tremble.
			const bool bTab = t.bEvenDigits && t.eFamily == Family::Sans && t.nWeight < 600;
			const void *pFace = pFont->Sources.empty() ? nullptr : pFont->Sources[ 0 ]->FontData;
			const auto Digit = []( unsigned int c ) { return c >= '0' && c <= '9'; };
			float x = 0.0f;
			unsigned int cWas = 0;
			while ( p < pszEnd && *p )
			{
				const char *pszAt = p;
				unsigned int c = (unsigned char)*p;
				p += c < 0x80 ? 1 : ImTextCharFromUtf8( &c, p, pszEnd );
				if ( c == 0 )
					break;
				if ( cWas )
					x += flTrack + ( bTab && Digit( cWas ) && Digit( c ) ? 0.0f : fonts::Kern( pFace, cWas, c ) * flEm );
				cWas = c;
				const ImWchar g = (ImWchar)( bTab && Digit( c ) ? fonts::kTabDigit + ( c - '0' ) : c );
				if ( !fn( g, x, pszAt ) )
					break;
				x += pBaked->GetCharAdvance( g ) * flK;
			}
			return x;
		}
	}

	namespace kit
	{
		void HideImGuiMessages( ImGuiIO &io )
		{
			io.ConfigDebugHighlightIdConflicts = false;
			io.ConfigErrorRecoveryEnableTooltip = false;
		}

		namespace
		{
			std::mutex s_ItemsLock;
			std::vector<Item> s_Items, s_ItemsShown;
			int s_nItemsFrame = -1;
			std::string s_sOf;
		}
		std::vector<Item> Items()
		{
			std::lock_guard lock( s_ItemsLock );
			return s_ItemsShown;
		}
		Of::Of( std::string s ) { if ( s_bCheckIds ) sBefore = std::exchange( s_sOf, std::move( s ) ); }
		Of::~Of() { if ( s_bCheckIds ) s_sOf = std::move( sBefore ); }

		void NoteItem( const ImRect &rc, const char *pszName, bool bLive, bool bSeen )
		{
			if ( !s_bCheckIds )
				return;
			if ( const int n = ImGui::GetFrameCount(); std::exchange( s_nItemsFrame, n ) != n )
			{
				std::lock_guard lock( s_ItemsLock );
				s_ItemsShown = std::exchange( s_Items, {} );
			}
			s_Items.push_back( { s_sOf, pszName, rc, bLive, bSeen } );
		}

		bool AddItem( const ImRect &rc, ImGuiID id, const char *pszName, bool bLive )
		{
			const bool bSeen = ImGui::ItemAdd( rc, id, nullptr, ImGuiItemFlags_AllowOverlap );
			NoteItem( rc, pszName, bLive, bSeen && ImGui::GetCurrentWindow()->ClipRect.Contains( rc.GetCenter() ) );
			if ( s_bCheckIds && bSeen )
			{
				static std::unordered_map<ImGuiID, int> s_Frames;   // when an id was last used
				static const ImGuiContext *s_pOf = nullptr;
				if ( std::exchange( s_pOf, ImGui::GetCurrentContext() ) != ImGui::GetCurrentContext() )
					s_Frames.clear();
				const int nNow = ImGui::GetFrameCount();
				const auto [ it, bNew ] = s_Frames.try_emplace( id, nNow );
				if ( !bNew && std::exchange( it->second, nNow ) == nNow )
				{
					const std::string s = std::string( pszName ) + " at " + std::to_string( (int)rc.Min.x ) + "," + std::to_string( (int)rc.Min.y );
					if ( std::find( s_IdConflicts.begin(), s_IdConflicts.end(), s ) == s_IdConflicts.end() )
						s_IdConflicts.push_back( s );
				}
			}
			return bSeen;
		}

		ImDrawList *Dl() { return ImGui::GetWindowDrawList(); }

		float TextWidth( TypeRole eRole, float flSize, const char *pszText, const char *pszEnd ) { return TextWidth( Type( eRole ), flSize, pszText, pszEnd ); }
		void  Text( ImDrawList *pDl, ImVec2 pos, TypeRole eRole, float flSize, ImU32 col, const char *pszText, const char *pszEnd ) { Text( pDl, pos, Type( eRole ), flSize, col, pszText, pszEnd ); }

		float TextWidth( const TypeSpec &t, float flSize, const char *pszText, const char *pszEnd )
		{
			if ( !pszText || !*pszText )
				return 0.0f;
			return WalkGlyphs( FontFor( t ), flSize, t, pszText, pszEnd ? pszEnd : pszText + strlen( pszText ), []( ImWchar, float, const char * ) { return true; } );
		}

		float Baseline( float cy, float flSize )
		{
			// As a browser sets a line: whole ascent and descent, the odd pixel below.
			const float flEm = flSize / kEmToFont;
			return std::round( cy + std::floor( ( std::round( flEm * 1.005f ) - std::round( flEm * 0.295f ) ) * 0.5f ) );
		}

		namespace { int s_nSlides = 0; }   // what is being drawn is on its way (Slide)

		void Text( ImDrawList *pDl, ImVec2 pos, const TypeSpec &t, float flSize, ImU32 col, const char *pszText, const char *pszEnd )
		{
			if ( !pszText || !*pszText || ( col & IM_COL32_A_MASK ) == 0 )
				return;
			// Not through AddText(): that cuts every line's position to whole pixels before it adds the
			// ascent, which has a fraction at most sizes.
			ImFont *pFont = FontFor( t );
			pos = ImVec2( std::round( pos.x ), std::round( pos.y ) );
			pDl->PushTexture( pFont->OwnerAtlas->TexRef );
			WalkGlyphs( pFont, flSize, t, pszText, pszEnd ? pszEnd : pszText + strlen( pszText ), [ & ]( ImWchar c, float x, const char * )
			{
				ImFontBaked *pBaked = pFont->GetFontBaked( flSize );
				const ImFontGlyph *g = pBaked->FindGlyph( c );
				if ( !g || !g->Visible )
					return true;
				const float k = flSize / pBaked->Size, flAscent = std::round( pBaked->Ascent );
				// In a Slide the letter reaches half a pixel over its cell, or its last row would be cut off. But
				// only half a TEXEL: there is one empty one between two letters, and sideways a pixel has up to
				// four of them (OversampleH), so a whole half pixel would show a piece of the next letter.
				const ImTextureData *pTex = pFont->OwnerAtlas->TexData;
				const float eu = s_nSlides ? 0.5f / (float)pTex->Width : 0.0f, ev = s_nSlides ? 0.5f / (float)pTex->Height : 0.0f;
				const float ex = eu * ( g->X1 - g->X0 ) / ( g->U1 - g->U0 ), ey = ev * ( g->Y1 - g->Y0 ) / ( g->V1 - g->V0 );
				pDl->PrimReserve( 6, 4 );
				pDl->PrimRectUV( ImVec2( pos.x + x + ( g->X0 - ex ) * k, pos.y + ( g->Y0 - ey - flAscent ) * k ), ImVec2( pos.x + x + ( g->X1 + ex ) * k, pos.y + ( g->Y1 + ey - flAscent ) * k ),
				                 ImVec2( g->U0 - eu, g->V0 - ev ), ImVec2( g->U1 + eu, g->V1 + ev ), col );
				return true;
			} );
			pDl->PopTexture();
		}

		static constexpr std::string_view kUnits[] = { "%", "ms", "fps", "Hz", "px" };
		const char *WrapAt( TypeRole eRole, const char *p, const char *pszEnd, float flWidth )
		{
			// At the last space that fits, but not between a number and its unit; a word that is too long
			// for a line of its own is cut.
			const char *pszSpace = nullptr, *pszCut = pszEnd;
			WalkGlyphs( FontOf( eRole ), FontSizeOf( eRole ), Type( eRole ), p, pszEnd, [ & ]( ImWchar c, float x, const char *q )
			{
				if ( c == ' ' )
				{
					if ( x > flWidth && pszSpace )
						return false;
					const bool bUnit = q > p && std::isdigit( (unsigned char)q[ -1 ] ) && std::any_of( std::begin( kUnits ), std::end( kUnits ),
						[ & ]( std::string_view s ) { return std::string_view( q + 1, (size_t)( pszEnd - q - 1 ) ).starts_with( s ); } );
					if ( !bUnit && x <= flWidth )
						pszSpace = q;
				}
				else if ( x > flWidth )
				{
					pszCut = q;
					return false;
				}
				return true;
			} );
			// The end of the last glyph counts too.
			if ( pszCut == pszEnd && TextWidth( eRole, FontSizeOf( eRole ), p, pszEnd ) <= flWidth )
				return pszEnd;
			const char *q = pszSpace ? pszSpace : pszCut;
			return q == p && p < pszEnd ? p + 1 : q;
		}

		float Prose( const ImVec2 &pos, float flWidth, TypeRole eRole, float flLineH, ImU32 col,
		             const char *pszText, int nMaxLines, bool *pbCut, ImVec2 *pvEnd )
		{
			if ( pbCut )
				*pbCut = false;
			if ( !pszText || !*pszText || flWidth <= 0.0f )
				return 0.0f;
			const float flSize = FontSizeOf( eRole ), flStep = std::round( Px( flLineH ) );
			const char *p = pszText, *pszEnd = pszText + strlen( pszText );
			int nLine = 0;
			ImVec2 vEnd = pos;
			while ( p < pszEnd )
			{
				if ( nMaxLines > 0 && nLine == nMaxLines )
				{
					if ( pbCut )
						*pbCut = true;
					break;
				}
				const char *pszNl = (const char *)memchr( p, '\n', (size_t)( pszEnd - p ) );
				const char *pszStop = pszNl ? pszNl : pszEnd;
				const char *pszWrap = p == pszStop ? p : WrapAt( eRole, p, pszStop, flWidth );
				if ( pszWrap > p )
					Text( Dl(), ImVec2( pos.x, Baseline( pos.y + flStep * ( (float)nLine + 0.5f ), flSize ) ), eRole, flSize, col, p, pszWrap );
				vEnd = ImVec2( pos.x + ( pszWrap > p ? TextWidth( eRole, flSize, p, pszWrap ) : 0.0f ), pos.y + flStep * (float)nLine );
				p = pszWrap;
				while ( p < pszStop && *p == ' ' )
					p++;
				if ( p == pszNl )
					p++;
				nLine++;
			}
			if ( pvEnd )
				*pvEnd = vEnd;
			return flStep * (float)nLine;
		}

		// ---- Shapes ---------------------------------------------------------
		ImU32 Mix( ImU32 a, ImU32 b, float t )
		{
			if ( t <= 0.0f ) return a;
			if ( t >= 1.0f ) return b;
			// Alpha-weighted, so a mix with a transparent colour does not darken on the way.
			const ImVec4 x = ImGui::ColorConvertU32ToFloat4( a ), y = ImGui::ColorConvertU32ToFloat4( b );
			const float w = x.w + ( y.w - x.w ) * t;
			if ( w <= 0.0f )
				return 0;
			const auto C = [ & ]( float p, float q ) { return ( p * x.w * ( 1.0f - t ) + q * y.w * t ) / w; };
			return ImGui::ColorConvertFloat4ToU32( ImVec4( C( x.x, y.x ), C( x.y, y.y ), C( x.z, y.z ), w ) );
		}

		void Ring( const ImRect &rc, float flRound, ImU32 col, float flWidth )
		{
			const float h = flWidth * 0.5f;
			Dl()->PathRect( ImVec2( rc.Min.x + h, rc.Min.y + h ), ImVec2( rc.Max.x - h, rc.Max.y - h ), ImMax( 0.0f, flRound - h ) );
			Dl()->PathStroke( col, ImDrawFlags_Closed, flWidth );
		}
		void Rim( const ImRect &rc, float flRound, ImU32 col ) { Ring( rc, flRound, col, Hairline() ); }
		void Line( ImVec2 a, ImVec2 b, ImU32 col, float flWidth )
		{
			Dl()->PathLineTo( a );
			Dl()->PathLineTo( b );
			Dl()->PathStroke( col, 0, flWidth );
		}

		void Shadow( ImDrawList *pDl, const ImRect &rc, float flRound, float flDown, float flBlur, float flAlpha )
		{
			// A Gaussian over a box is the product of two error functions. It is evaluated on rings around
			// the box, so there is nothing below the box itself.
			const float flSigma = ImMax( 1.0f, flBlur * 0.5f );
			const auto Phi = [ flSigma ]( float x ) { return 0.5f + 0.5f * std::tanh( x / flSigma * 0.85f ); };
			const auto At = [ & ]( ImVec2 p )
			{
				const float y = p.y - flDown;
				return ( Phi( p.x - rc.Min.x ) - Phi( p.x - rc.Max.x ) ) * ( Phi( y - rc.Min.y ) - Phi( y - rc.Max.y ) );
			};
			constexpr int kRings = 10, kArc = 6, kEdge = 10, kPer = 4 * ( kArc + kEdge );
			const float flReach = flBlur * 1.15f + flDown;
			const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
			pDl->PushClipRectFullScreen();
			pDl->PrimReserve( ( kRings - 1 ) * kPer * 6, kRings * kPer );
			const unsigned int nBase = pDl->_VtxCurrentIdx;
			for ( int r = 0; r < kRings; r++ )
			{
				const float t = (float)r / (float)( kRings - 1 ), d = flReach * t * t, flR = flRound + d;
				const ImRect b( rc.Min.x - d, rc.Min.y - d, rc.Max.x + d, rc.Max.y + d );
				const auto Put = [ & ]( ImVec2 p )
				{
					const float a = r == kRings - 1 ? 0.0f : At( p ) * flAlpha;
					pDl->PrimWriteVtx( p, uv, IM_COL32( 0, 0, 0, (int)( ImClamp( a, 0.0f, 1.0f ) * 255.0f + 0.5f ) ) );
				};
				const ImVec2 cs[ 4 ] = { { b.Min.x + flR, b.Min.y + flR }, { b.Max.x - flR, b.Min.y + flR }, { b.Max.x - flR, b.Max.y - flR }, { b.Min.x + flR, b.Max.y - flR } };
				for ( int c = 0; c < 4; c++ )
				{
					const float a0 = IM_PI * ( 1.0f + 0.5f * (float)c );
					for ( int i = 0; i < kArc; i++ )
					{
						const float a = a0 + IM_PI * 0.5f * (float)i / (float)( kArc - 1 );
						Put( ImVec2( cs[ c ].x + std::cos( a ) * flR, cs[ c ].y + std::sin( a ) * flR ) );
					}
					const float a1 = a0 + IM_PI * 0.5f;
					const ImVec2 u( std::cos( a1 ) * flR, std::sin( a1 ) * flR ), &n = cs[ ( c + 1 ) & 3 ];
					for ( int i = 1; i <= kEdge; i++ )
					{
						const float s = (float)i / (float)( kEdge + 1 );
						Put( ImVec2( ImLerp( cs[ c ].x, n.x, s ) + u.x, ImLerp( cs[ c ].y, n.y, s ) + u.y ) );
					}
				}
			}
			for ( int r = 0; r + 1 < kRings; r++ )
				for ( int i = 0; i < kPer; i++ )
				{
					const int j = ( i + 1 ) % kPer;
					const unsigned int a = nBase + (unsigned)( r * kPer + i ), b = nBase + (unsigned)( r * kPer + j );
					pDl->PrimWriteIdx( (ImDrawIdx)a ); pDl->PrimWriteIdx( (ImDrawIdx)b ); pDl->PrimWriteIdx( (ImDrawIdx)( b + kPer ) );
					pDl->PrimWriteIdx( (ImDrawIdx)a ); pDl->PrimWriteIdx( (ImDrawIdx)( b + kPer ) ); pDl->PrimWriteIdx( (ImDrawIdx)( a + kPer ) );
				}
			pDl->PopClipRect();
		}

		void Floating( ImDrawList *pDl, const ImRect &rc, float flRound, ImU32 colGround, float flDown, float flBlur, float flAlpha )
		{
			Shadow( pDl, rc, flRound, Px( flDown ), Px( flBlur ), flAlpha );
			pDl->AddRectFilled( rc.Min, rc.Max, colGround, flRound );
			const float h = Hairline() * 0.5f;
			pDl->PathRect( ImVec2( rc.Min.x + h, rc.Min.y + h ), ImVec2( rc.Max.x - h, rc.Max.y - h ), ImMax( 0.0f, flRound - h ) );
			pDl->PathStroke( Col( Role::Rim ), ImDrawFlags_Closed, Hairline() );
		}

		namespace
		{
			float Stroke() { return Px( 1.5f ); }
			void Poly( ImVec2 c, std::initializer_list<ImVec2> pts, ImU32 col, float flTurn = 0.0f, float flWidth = 0.0f )
			{
				const float a = flTurn * IM_PI / 180.0f, co = std::cos( a ), si = std::sin( a );
				for ( const ImVec2 &p : pts )
					Dl()->PathLineTo( ImVec2( c.x + Px( p.x * co - p.y * si ), c.y + Px( p.x * si + p.y * co ) ) );
				Dl()->PathStroke( col, 0, flWidth > 0.0f ? flWidth : Stroke() );
			}
		}

		void ChevronRight( ImVec2 c, ImU32 col, float flW, float flH )
		{
			Poly( c, { { -flW * 0.5f, -flH * 0.5f }, { flW * 0.5f, 0.0f }, { -flW * 0.5f, flH * 0.5f } }, col );
		}
		void ChevronDown( ImVec2 c, ImU32 col, float flTurn ) { Poly( c, { { -4.0f, -2.0f }, { 0.0f, 2.0f }, { 4.0f, -2.0f } }, col, flTurn ); }
		void Cross( ImVec2 c, ImU32 col, float flSize )
		{
			const float h = flSize * 0.5f;
			Poly( c, { { -h, -h }, { h, h } }, col, 0.0f, Px( 1.6f ) );
			Poly( c, { { h, -h }, { -h, h } }, col, 0.0f, Px( 1.6f ) );
		}
		void Minus( ImVec2 c, ImU32 col ) { Poly( c, { { -5.0f, 0.0f }, { 5.0f, 0.0f } }, col ); }
		void Plus( ImVec2 c, ImU32 col ) { Minus( c, col ); Poly( c, { { 0.0f, -5.0f }, { 0.0f, 5.0f } }, col ); }
		void Loupe( ImVec2 c, ImU32 col )
		{
			Dl()->AddCircle( ImVec2( c.x - Px( 1.25f ), c.y - Px( 1.25f ) ), Px( 4.75f ), col, 0, Stroke() );
			Poly( c, { { 2.3f, 2.3f }, { 6.5f, 6.5f } }, col );
		}
		void ArrowBack( ImVec2 c, ImU32 col )
		{
			// 13 x 13: a head to the left, a shaft that turns back below it.
			const auto P = [ & ]( float x, float y ) { return ImVec2( c.x + Px( x - 6.5f ), c.y + Px( y - 6.5f ) ); };
			Poly( c, { { -2.3f, -5.1f }, { -4.9f, -2.5f }, { -2.3f, 0.1f } }, col );
			Dl()->PathLineTo( P( 1.8f, 4.0f ) );
			Dl()->PathArcTo( P( 7.4f, 7.6f ), Px( 3.6f ), -IM_PI * 0.5f, IM_PI * 0.5f );
			Dl()->PathLineTo( P( 4.4f, 11.2f ) );
			Dl()->PathStroke( col, 0, Stroke() );
		}
		void ArrowUp( ImVec2 c, ImU32 col )
		{
			Poly( c, { { 0.0f, 4.9f }, { 0.0f, -4.5f } }, col );
			Poly( c, { { -3.7f, -0.9f }, { 0.0f, -4.5f }, { 3.7f, -0.9f } }, col );
		}
		void Mouse( ImVec2 c, ImU32 col )
		{
			// 14 x 18 with its line.
			const ImRect rc( c.x - Px( 7.0f ), c.y - Px( 9.0f ), c.x + Px( 7.0f ), c.y + Px( 9.0f ) );
			Dl()->AddRect( rc.Min, rc.Max, col, Px( 6.25f ), 0, Stroke() );
			Dl()->PathLineTo( ImVec2( c.x + Px( 0.75f ), c.y - Px( 6.0f ) ) );
			Dl()->PathArcTo( ImVec2( c.x + Px( 0.75f ), c.y - Px( 2.0f ) ), Px( 4.0f ), -IM_PI * 0.5f, 0.0f );
			Dl()->PathLineTo( ImVec2( c.x + Px( 4.75f ), c.y - Px( 1.0f ) ) );
			Dl()->PathLineTo( ImVec2( c.x + Px( 0.75f ), c.y - Px( 1.0f ) ) );
			Dl()->PathFillConvex( col );
		}
		void Radio( ImVec2 c, float flDiameter, bool bOn )
		{
			const float w = Px( bOn ? flDiameter / 3.0f : 1.5f );
			Dl()->AddCircle( c, Px( flDiameter * 0.5f ) - w * 0.5f, Col( bOn ? Role::AccentBase : Role::LineControl ), 0, w );
		}
		float KeycapWidth( const char *pszText ) { return ImMax( Px( 26.0f ), MeasureText( TypeRole::Key, pszText ).x + Px( 18.0f ) ); }
		void Keycap( const ImRect &rc, const char *pszText, bool bHover )
		{
			Dl()->AddRectFilled( rc.Min, rc.Max, palette::White( bHover ? 0.20f : 0.12f ), Px( 6.0f ) );
			DrawText( rc, TypeRole::Key, Col( Role::TextPrimary ), pszText, TextAlign::Center );
		}

		// ---- Motion ---------------------------------------------------------
		namespace
		{
			struct Tween { float flFrom, flTo; double flStart; float flDur; int nSeen; };
			std::unordered_map<ImGuiID, Tween> s_Tweens;
			bool s_bMoving = false;

			float At( const Tween &t, double flNow )
			{
				if ( t.flDur <= 0.0f || flNow - t.flStart >= (double)t.flDur )
					return t.flTo;   // exactly: a Slide by next to nothing is still one
				return t.flFrom + ( t.flTo - t.flFrom ) * Ease( (float)( ( flNow - t.flStart ) / (double)t.flDur ) );
			}

			struct EdgeFade { ImDrawList *pDl; ImRect rc; float flTop, flBottom, flRound = 0.0f; };
			std::vector<EdgeFade> s_Edges;
		}

		float GlideFrom( ImGuiID id, float flFirst, float flTarget, float flSeconds, Motion eMotion )
		{
			const double flNow = ImGui::GetTime();
			const int nFrame = ImGui::GetFrameCount();
			const auto [ it, bNew ] = s_Tweens.try_emplace( id, Tween{ flFirst, flFirst, flNow, 0.0f, nFrame } );
			Tween &t = it->second;
			if ( !bNew && nFrame - t.nSeen > 2 )      // it was not on screen: it does not move now
				t = Tween{ flFirst, flFirst, flNow, 0.0f, nFrame };
			t.nSeen = nFrame;
			if ( t.flTo != flTarget )
			{
				t.flFrom  = At( t, flNow );
				t.flTo    = flTarget;
				t.flStart = flNow;
				t.flDur   = MotionDuration( flSeconds, eMotion );
			}
			const float fl = At( t, flNow );
			if ( t.flDur > 0.0f && flNow - t.flStart < (double)t.flDur )
				s_bMoving = true;
			return fl;
		}
		float Glide( ImGuiID id, float flTarget, float flSeconds, Motion eMotion ) { return GlideFrom( id, flTarget, flTarget, flSeconds, eMotion ); }
		void  SetGlide( ImGuiID id, float fl ) { s_Tweens[ id ] = Tween{ fl, fl, ImGui::GetTime(), 0.0f, ImGui::GetFrameCount() }; }
		float GlideFree( ImGuiID id )
		{
			const auto it = s_Tweens.find( id );
			if ( it == s_Tweens.end() || it->second.flDur <= 0.0f )
				return 0.0f;
			const float t = (float)( ( ImGui::GetTime() - it->second.flStart ) / (double)it->second.flDur );
			return t < 1.0f ? ImMin( 1.0f, 4.0f * ( 1.0f - Ease( t ) ) ) : 0.0f;
		}
		bool  Moving() { return s_bMoving; }
		void  NoteMoving() { s_bMoving = true; }
		void  Forget() { s_Tweens.clear(); s_Edges.clear(); s_bMoving = false; }
		void  BeginFrame()
		{
			s_bMoving = false;
			s_Edges.clear();
			if ( s_Tweens.size() > 4096 )
				s_Tweens.clear();
		}

		// ---- Scrolling --------------------------------------------------------
		namespace
		{
			std::string s_sTip, s_sTipText, s_sTipShown;
			float  s_flTipDelay = 0.0f;
			int    s_nTipFrame = -1, s_nTipShownFrame = -1;
			double s_flTipSince = 0.0, s_flTipShownAt = 0.0;
		}

		void Tip( const char *pszTitle, const char *pszText, float flDelay )
		{
			const int nFrame = ImGui::GetFrameCount();
			if ( s_sTip != pszTitle || s_sTipText != pszText || nFrame - s_nTipFrame > 1 )
				s_flTipSince = ImGui::GetTime();
			s_sTip = pszTitle;
			s_sTipText = pszText;
			s_flTipDelay = flDelay;
			s_nTipFrame = nFrame;
		}

		void DrawTip( ImDrawList *pDl )
		{
			const int nFrame = ImGui::GetFrameCount();
			if ( s_nTipFrame != nFrame || s_sTip.empty() )
				return;
			const double flNow = ImGui::GetTime();
			if ( flNow - s_flTipSince < (double)s_flTipDelay )
			{
				NoteMoving();
				return;
			}
			if ( nFrame - s_nTipShownFrame > 1 )
				s_flTipShownAt = flNow;
			s_nTipShownFrame = nFrame;
			const float flFade = MotionDuration( 0.11f, Motion::Fade );
			const float a = flFade > 0.0f ? Ease( (float)( flNow - s_flTipShownAt ) / flFade ) : 1.0f;
			if ( a < 1.0f )
				NoteMoving();

			const float flPadX = Px( 13.0f ), flMax = Px( 300.0f ) - 2.0f * flPadX;
			const float flSize = FontSizeOf( TypeRole::Control ), flLine = std::round( Px( 19.0f ) );
			// Broken by hand: this goes into a list that belongs to no window.
			struct Line { const char *p, *q; TypeRole e; float y; };
			std::vector<Line> lines;
			float y = Px( 9.0f ), w = 0.0f;
			const auto Break = [ & ]( const std::string &str, TypeRole eRole )
			{
				for ( const char *p = str.c_str(), *e = p + str.size(); p < e; )
				{
					const char *q = WrapAt( eRole, p, e, flMax );
					lines.push_back( { p, q, eRole, y } );
					w = q < e ? flMax : ImMax( w, TextWidth( eRole, flSize, p, q ) );   // broken text takes the full width
					y += flLine;
					for ( p = q; p < e && ( *p == ' ' || *p == '\n' ); )
						p++;
				}
			};
			Break( s_sTip, TypeRole::ControlStrong );
			const size_t nTitle = lines.size();
			if ( !s_sTipText.empty() )
			{
				y += Px( 2.0f );
				Break( s_sTipText, TypeRole::Control );
			}
			const ImVec2 vSize( std::ceil( w + 2.0f * flPadX ), std::ceil( y + Px( 10.0f ) ) ), vAll = ImGui::GetIO().DisplaySize, m = ImGui::GetIO().MousePos;
			const float g = Px( 16.0f ), e = 6.0f;
			ImVec2 v( m.x + g + vSize.x > vAll.x - e ? m.x - g * 0.6f - vSize.x : m.x + g,
			          m.y + g * 1.3f + vSize.y > vAll.y - e ? m.y - g * 0.7f - vSize.y : m.y + g * 1.3f );
			v = ImVec2( std::round( ImClamp( v.x, e, ImMax( e, vAll.x - vSize.x - e ) ) ), std::round( ImMax( e, v.y ) ) );
			const ImRect rc( v, ImVec2( v.x + vSize.x, v.y + vSize.y ) );
			Shadow( pDl, rc, Px( 9.0f ), Px( 10.0f ), Px( 30.0f ), 0.45f * a );
			pDl->AddRectFilled( rc.Min, rc.Max, Dim( Col( Role::Tip ), a ), Px( 9.0f ) );
			pDl->AddRect( rc.Min, rc.Max, palette::White( 0.12f * a ), Px( 9.0f ), 0, Hairline() );
			for ( size_t i = 0; i < lines.size(); i++ )
				Text( pDl, ImVec2( rc.Min.x + flPadX, Baseline( rc.Min.y + lines[ i ].y + flLine * 0.5f, flSize ) ), lines[ i ].e, flSize,
				              Dim( Col( i < nTitle ? Role::TextPrimary : Role::TextBody ), a ), lines[ i ].p, lines[ i ].q );
		}

		float ScrollTowards( float flPos, float flGoal, float flDeltaTime )
		{
			if ( GetAnimations() == Animations::Off )
				return flGoal;
			return flGoal + ( flPos - flGoal ) * std::pow( 0.5f, std::min( flDeltaTime, 0.05f ) / 0.045f );
		}

		Thumb ThumbAt( const Scroll &s, float flAt, float flTrack, float flMin )
		{
			Thumb t;
			t.h = s.flContent > 0.0f ? ImMin( flTrack, ImMax( flMin, flTrack * s.flView / s.flContent ) ) : flTrack;
			t.y = s.Max() > 0.0f ? ImSaturate( flAt / s.Max() ) * ( flTrack - t.h ) : 0.0f;
			return t;
		}
		float ThumbTo( const Scroll &s, const Thumb &t, float flTrack )
		{
			return flTrack > t.h ? ImSaturate( t.y / ( flTrack - t.h ) ) * s.Max() : 0.0f;
		}

		void Scroll::Reveal( float y0, float y1, float flMargin )
		{
			float to = flGoal;
			if ( y1 + flMargin > to + flView )
				to = y1 + flMargin - flView;
			if ( y0 - flMargin < to )
				to = y0 - flMargin;
			To( to );
		}

		void Scroll::Step( float flViewPx, float flContentPx, bool bWheel )
		{
			flView    = flViewPx;
			flContent = flContentPx;
			const ImGuiIO &io = ImGui::GetIO();
			if ( bWheel && io.MouseWheel != 0.0f )
				flGoal -= io.MouseWheel * Px( 90.0f );
			flGoal = ImClamp( flGoal, 0.0f, Max() );
			flPos  = ImClamp( flPos, 0.0f, Max() );
			if ( flPos != flGoal )
			{
				flPos = ScrollTowards( flPos, std::round( flGoal ), io.DeltaTime );   // it is drawn on whole pixels there
				if ( std::fabs( flPos - std::round( flGoal ) ) < 0.08f )
					flPos = flGoal;
				else
					s_bMoving = true;
			}
		}

		// ---- Less than a pixel ------------------------------------------------------
		// A command whose clip rectangle may have a fraction; ImGui leaves this field alone without a callback.
		static void *const kSoftClip = (void *)&s_nSlides;

		Slide::Slide( ImVec2 v, bool bClip, ImDrawList *pDl ) : m_v( v )
		{
			if ( v.x == 0.0f && v.y == 0.0f && !bClip )
				return;
			m_pDl = pDl ? pDl : Dl();
			m_rcOuter = m_pDl->_CmdHeader.ClipRect;
			m_nVtx  = m_pDl->VtxBuffer.Size;
			m_nCmd  = m_pDl->CmdBuffer.Size - 1;
			m_nEdge = s_Edges.size();
			s_nSlides++;
		}
		void Slide::End()
		{
			if ( !m_pDl )
				return;
			s_nSlides--;
			for ( int i = m_nVtx; i < m_pDl->VtxBuffer.Size; i++ )
			{
				ImVec2 &p = m_pDl->VtxBuffer.Data[ i ].pos;
				p = ImVec2( p.x + m_v.x, p.y + m_v.y );
			}
			for ( size_t i = m_nEdge; i < s_Edges.size(); i++ )
				if ( s_Edges[ i ].pDl == m_pDl )
					s_Edges[ i ].rc.Translate( m_v );
			for ( int i = ImMax( 0, m_nCmd ); i < m_pDl->CmdBuffer.Size; i++ )
			{
				ImDrawCmd &cmd = m_pDl->CmdBuffer[ i ];
				ImVec4 &c = cmd.ClipRect;
				const ImVec4 &o = m_rcOuter;
				if ( cmd.UserCallback || !cmd.ElemCount || ( c.x <= o.x && c.y <= o.y && c.z >= o.z && c.w >= o.w ) )
					continue;   // nothing is cut off inside the Slide
				if ( c.x != o.x ) c.x = ImMax( o.x, c.x + m_v.x );
				if ( c.y != o.y ) c.y = ImMax( o.y, c.y + m_v.y );
				if ( c.z != o.z ) c.z = ImMin( o.z, c.z + m_v.x );
				if ( c.w != o.w ) c.w = ImMin( o.w, c.w + m_v.y );
				cmd.UserCallbackData = kSoftClip;
			}
			m_pDl = nullptr;
		}

		void Box( ImDrawList *pDl, ImVec2 a, ImVec2 b, ImU32 col, float flRound, ImDrawFlags nFlags, float flFree )
		{
			// ImGui's own rule: a rounding it cannot draw is none, and without one it cuts the edges hard.
			const bool bRound = ImMin( flRound, ImMin( b.x - a.x, b.y - a.y ) * 0.5f - 1.0f ) >= 0.5f;
			if ( bRound || ( !s_nSlides && flFree <= 0.0f ) )
				return pDl->AddRectFilled( a, b, col, flRound, nFlags );
			a = ImLerp( Whole( a ), a, flFree );
			b = ImLerp( Whole( b ), b, flFree );
			if ( b.x <= a.x || b.y <= a.y || ( col & IM_COL32_A_MASK ) == 0 )
				return;
			pDl->PathRect( a, b );
			pDl->PathFillConvex( col );
		}
		void Grad( ImDrawList *pDl, ImVec2 a, ImVec2 b, ImU32 tl, ImU32 tr, ImU32 br, ImU32 bl )
		{
			if ( !s_nSlides )
				return pDl->AddRectFilledMultiColor( a, b, tl, tr, br, bl );
			// Things slide up and down: those two edges are soft. The sides may join the next one.
			a = Whole( a );
			b = Whole( b );
			const float h = 0.5f;
			pDl->AddRectFilledMultiColor( ImVec2( a.x, a.y - h ), ImVec2( b.x, a.y + h ), Dim( tl, 0.0f ), Dim( tr, 0.0f ), tr, tl );
			pDl->AddRectFilledMultiColor( ImVec2( a.x, a.y + h ), ImVec2( b.x, b.y - h ), tl, tr, br, bl );
			pDl->AddRectFilledMultiColor( ImVec2( a.x, b.y - h ), ImVec2( b.x, b.y + h ), bl, br, Dim( br, 0.0f ), Dim( bl, 0.0f ) );
		}

		// ---- Fades --------------------------------------------------------------
		void FadeEdges( const ImRect &rc, float flTop, float flBottom )
		{
			if ( flTop > 0.5f || flBottom > 0.5f )
				s_Edges.push_back( { Dl(), rc, flTop, flBottom } );
		}

		void FadeVertices( ImDrawList *pDl, int nFirstVtx, float flAlpha, float flGrey )
		{
			if ( flAlpha >= 1.0f && flGrey <= 0.0f )
				return;
			for ( int i = nFirstVtx; i < pDl->VtxBuffer.Size; i++ )
			{
				ImU32 &c = pDl->VtxBuffer.Data[ i ].col;
				if ( flGrey > 0.0f )
				{
					const int g = (int)( (float)( c & 255 ) * 0.213f + (float)( c >> 8 & 255 ) * 0.715f + (float)( c >> 16 & 255 ) * 0.072f + 0.5f );
					c = Mix( c, IM_COL32( g, g, g, c >> 24 ), flGrey );
				}
				c = Dim( c, ImMax( 0.0f, flAlpha ) );
			}
		}

		void RoundTop( const ImRect &rc, float flRound ) { s_Edges.push_back( { Dl(), rc, 0.0f, 0.0f, flRound } ); }

		namespace
		{
			using Piece = ImVector<ImDrawVert>;

			// The part of a convex polygon with x * a + y * b <= c.
			void Cut( Piece &p, float a, float b, float c )
			{
				Piece o;
				const auto D = [ & ]( const ImDrawVert &v ) { return v.pos.x * a + v.pos.y * b - c; };
				for ( int k = 0; k < p.Size; k++ )
				{
					const ImDrawVert &v = p[ k ], &w = p[ ( k + 1 ) % p.Size ];
					const float d = D( v ), e = D( w );
					if ( d <= 0.0f )
						o.push_back( v );
					if ( ( d <= 0.0f ) != ( e <= 0.0f ) )
					{
						const float t = d / ( d - e );
						ImDrawVert n;
						n.pos = ImLerp( v.pos, w.pos, t );
						n.uv  = ImLerp( v.uv, w.uv, t );
						n.col = Mix( v.col, w.col, t );
						o.push_back( n );
					}
				}
				p.swap( o );
			}

			// Every triangle that was clipped to rc goes through fn( triangle, emit ): false keeps it as
			// it is, else what it emitted takes its place.
			template <typename Fn>
			void Rebuild( ImDrawList *pDl, const ImRect &rc, Fn fn )
			{
				ImVector<ImDrawIdx> out;
				out.reserve( pDl->IdxBuffer.Size + 256 );
				for ( ImDrawCmd &cmd : pDl->CmdBuffer )
				{
					const unsigned int nNew = (unsigned)out.Size;
					if ( cmd.UserCallback )
					{
						cmd.IdxOffset = nNew;
						continue;
					}
					// Its neighbours share the draw list.
					const bool bInside = cmd.ClipRect.x >= rc.Min.x - 1.0f && cmd.ClipRect.z <= rc.Max.x + 1.0f
					                  && cmd.ClipRect.y >= rc.Min.y - 1.0f && cmd.ClipRect.w <= rc.Max.y + 1.0f;
					const auto Emit = [ & ]( const Piece &p )
					{
						const unsigned int n0 = (unsigned)pDl->VtxBuffer.Size - cmd.VtxOffset;
						for ( const ImDrawVert &v : p )
							pDl->VtxBuffer.push_back( v );
						for ( int k = 1; k + 1 < p.Size; k++ )
						{
							out.push_back( (ImDrawIdx)n0 );
							out.push_back( (ImDrawIdx)( n0 + (unsigned)k ) );
							out.push_back( (ImDrawIdx)( n0 + (unsigned)k + 1u ) );
						}
					};
					for ( unsigned int i = 0; i + 2 < cmd.ElemCount; i += 3 )
					{
						const ImDrawIdx idx[ 3 ] = { pDl->IdxBuffer[ (int)( cmd.IdxOffset + i ) ], pDl->IdxBuffer[ (int)( cmd.IdxOffset + i + 1 ) ], pDl->IdxBuffer[ (int)( cmd.IdxOffset + i + 2 ) ] };
						const bool bRoom = sizeof( ImDrawIdx ) > 2 || (unsigned)pDl->VtxBuffer.Size - cmd.VtxOffset < 65000u;
						bool bDone = false;
						if ( bInside && bRoom )
						{
							const ImDrawVert v[ 3 ] = { pDl->VtxBuffer[ (int)( cmd.VtxOffset + idx[ 0 ] ) ], pDl->VtxBuffer[ (int)( cmd.VtxOffset + idx[ 1 ] ) ], pDl->VtxBuffer[ (int)( cmd.VtxOffset + idx[ 2 ] ) ] };
							bDone = fn( v, Emit );
						}
						if ( !bDone )
							for ( ImDrawIdx n : idx )
								out.push_back( n );
					}
					cmd.IdxOffset = nNew;
					cmd.ElemCount = (unsigned)out.Size - nNew;
				}
				pDl->IdxBuffer.swap( out );
			}

			Piece Tri( const ImDrawVert ( &v )[ 3 ] )
			{
				Piece p;
				for ( const ImDrawVert &q : v )
					p.push_back( q );
				return p;
			}

			// Every triangle that reaches into the fading strip is cut at the strip's border, and the
			// strip's part gets the alpha of its height. So a large card fades as well as a letter.
			void ApplyEdge( const EdgeFade &e )
			{
				const float y0 = e.rc.Min.y, yA = y0 + e.flTop, y1 = e.rc.Max.y, yB = y1 - e.flBottom;
				Rebuild( e.pDl, e.rc, [ & ]( const ImDrawVert ( &v )[ 3 ], const auto &Emit )
				{
					const float lo = ImMin( v[ 0 ].pos.y, ImMin( v[ 1 ].pos.y, v[ 2 ].pos.y ) ), hi = ImMax( v[ 0 ].pos.y, ImMax( v[ 1 ].pos.y, v[ 2 ].pos.y ) );
					if ( ( e.flTop <= 0.5f || lo >= yA ) && ( e.flBottom <= 0.5f || hi <= yB ) )
						return false;
					// y0..yA, yA..yB, yB..y1; what is above and below is not seen.
					const float cuts[ 4 ] = { y0, e.flTop > 0.5f ? yA : y0, e.flBottom > 0.5f ? yB : y1, y1 };
					for ( int b = 0; b < 3; b++ )
					{
						if ( cuts[ b + 1 ] <= cuts[ b ] || hi <= cuts[ b ] || lo >= cuts[ b + 1 ] )
							continue;
						Piece p = Tri( v );
						Cut( p, 0.0f, -1.0f, -cuts[ b ] );
						if ( p.Size >= 3 )
							Cut( p, 0.0f, 1.0f, cuts[ b + 1 ] );
						if ( p.Size < 3 )
							continue;
						for ( ImDrawVert &q : p )
						{
							const float a = ImMin( e.flTop > 0.5f ? ( q.pos.y - y0 ) / e.flTop : 1.0f, e.flBottom > 0.5f ? ( y1 - q.pos.y ) / e.flBottom : 1.0f );
							q.col = Dim( q.col, ImSaturate( a ) );
						}
						Emit( p );
					}
					return true;
				} );
			}

			// The two upper corners, cut along six lines each; the last pixel fades, so the edge is smooth.
			void ApplyRound( const EdgeFade &e )
			{
				const float r = e.flRound;
				Rebuild( e.pDl, e.rc, [ & ]( const ImDrawVert ( &v )[ 3 ], const auto &Emit )
				{
					float x0 = FLT_MAX, x1 = -FLT_MAX, y0 = FLT_MAX;
					for ( const ImDrawVert &q : v )
					{
						x0 = ImMin( x0, q.pos.x );
						x1 = ImMax( x1, q.pos.x );
						y0 = ImMin( y0, q.pos.y );
					}
					const bool bL = x0 < e.rc.Min.x + r, bR = x1 > e.rc.Max.x - r;
					if ( y0 >= e.rc.Min.y + r || ( !bL && !bR ) )
						return false;
					std::vector<Piece> parts{ Tri( v ) };
					for ( int n = 0; n < 12; n++ )
					{
						if ( n < 6 ? !bL : !bR )
							continue;
						const float w = ( (float)( n % 6 ) + 0.5f ) * IM_PI / 12.0f, a = n < 6 ? -std::cos( w ) : std::cos( w ), b = -std::sin( w );
						const float cx = n < 6 ? e.rc.Min.x + r : e.rc.Max.x - r, cy = e.rc.Min.y + r, c = cx * a + cy * b + r;
						std::vector<Piece> next;
						for ( Piece &p : parts )
						{
							float hi = -FLT_MAX;
							for ( const ImDrawVert &q : p )
								hi = ImMax( hi, q.pos.x * a + q.pos.y * b );
							if ( hi > c - 1.0f )
							{
								Piece q = p;
								Cut( q, -a, -b, -( c - 1.0f ) );
								if ( q.Size >= 3 )
									Cut( q, a, b, c );
								if ( q.Size >= 3 )
								{
									for ( ImDrawVert &z : q )
										z.col = Dim( z.col, ImSaturate( c - z.pos.x * a - z.pos.y * b ) );
									next.push_back( q );
								}
								Cut( p, a, b, c - 1.0f );
							}
							if ( p.Size >= 3 )
								next.push_back( p );
						}
						parts.swap( next );
					}
					for ( const Piece &p : parts )
						Emit( p );
					return true;
				} );
			}
		}

		void ApplyFades( ImDrawData *pData )
		{
			if ( !pData )
				return;
			// The renderer cuts at whole pixels only. What a Slide moved is cut here, with one soft pixel.
			std::vector<EdgeFade> soft;
			for ( ImDrawList *pDl : pData->CmdLists )
				for ( ImDrawCmd &cmd : pDl->CmdBuffer )
				{
					if ( cmd.UserCallback || cmd.UserCallbackData != kSoftClip )
						continue;
					ImVec4 &c = cmd.ClipRect;
					cmd.UserCallbackData = nullptr;
					const float a = c.y != std::floor( c.y ) ? 0.5f : 0.0f, b = c.w != std::floor( c.w ) ? 0.5f : 0.0f;
					const ImRect rc( c.x, c.y - a, c.z, c.w + b );
					c = ImVec4( std::floor( c.x ), std::floor( c.y ), std::ceil( c.z ), std::ceil( c.w ) );
					if ( a + b > 0.0f && std::none_of( soft.begin(), soft.end(), [ & ]( const EdgeFade &e ) { return e.pDl == pDl && e.rc.Min.y == rc.Min.y && e.rc.Max.y == rc.Max.y && e.rc.Min.x == rc.Min.x && e.rc.Max.x == rc.Max.x; } ) )
						soft.push_back( { pDl, rc, 2.0f * a, 2.0f * b } );
				}
			s_Edges.insert( s_Edges.begin(), soft.begin(), soft.end() );
			for ( const EdgeFade &e : s_Edges )
				for ( ImDrawList *pDl : pData->CmdLists )
					if ( pDl == e.pDl )
					{
						e.flRound > 0.0f ? ApplyRound( e ) : ApplyEdge( e );
						break;
					}
			int nVtx = 0, nIdx = 0;
			for ( ImDrawList *pDl : pData->CmdLists )
			{
				nVtx += pDl->VtxBuffer.Size;
				nIdx += pDl->IdxBuffer.Size;
			}
			pData->TotalVtxCount = nVtx;
			pData->TotalIdxCount = nIdx;
			s_Edges.clear();
		}
	}

	// ---- Text by role -------------------------------------------------------
	ImVec2 MeasureText( TypeRole eRole, const char *pszText, const char *pszEnd )
	{
		if ( !pszText || !*pszText )
			return ImVec2( 0.0f, 0.0f );
		const float flSize = FontSizeOf( eRole );
		return ImVec2( kit::TextWidth( eRole, flSize, pszText, pszEnd ), flSize );
	}

	void DrawText( const ImRect &rcClip, TypeRole eRole, ImU32 col, const char *pszText, TextAlign eAlign )
	{
		if ( !pszText || !*pszText || rcClip.GetWidth() <= 0.0f )
			return;
		const float flSize = FontSizeOf( eRole ), flRoom = rcClip.GetWidth();
		const float flW = kit::TextWidth( eRole, flSize, pszText );
		const float y = kit::Baseline( rcClip.GetCenter().y, flSize );
		ImDrawList *pDl = kit::Dl();
		if ( flW - flRoom <= 1.0f )
		{
			const float x = eAlign == TextAlign::Right ? rcClip.Max.x - flW
			              : eAlign == TextAlign::Center ? rcClip.Min.x + ( flRoom - flW ) * 0.5f : rcClip.Min.x;
			kit::Text( pDl, ImVec2( x, y ), eRole, flSize, col, pszText );
			return;
		}
		// Too wide: cut at a character and say so.
		const float flDots = kit::TextWidth( eRole, flSize, "..." );
		const char *p = pszText, *pszCut = pszText;
		float flHead = 0.0f;
		while ( *p )
		{
			const char *q = p + 1;
			while ( ( *q & 0xC0 ) == 0x80 )
				q++;
			const float w = kit::TextWidth( eRole, flSize, pszText, q );
			if ( w > flRoom - flDots )
				break;
			flHead = w;
			pszCut = p = q;
		}
		if ( pszCut > pszText )
			kit::Text( pDl, ImVec2( rcClip.Min.x, y ), eRole, flSize, col, pszText, pszCut );
		if ( flDots <= flRoom )
			kit::Text( pDl, ImVec2( rcClip.Min.x + flHead, y ), eRole, flSize, col, "..." );
	}
}
