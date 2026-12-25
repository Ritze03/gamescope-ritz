// Controls.cpp -- the small parts several places use: marks and icons, the clipboard, what waits for a
// drag to end, and the rules of the lists in the dialogs. What the menu itself draws with is in
// ShellControl.cpp, the dialogs' controls in Dialog.cpp.
#include "Controls.h"
#include "Colors.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cmath>

namespace gamescope::ui
{
	namespace glyph
	{
		namespace
		{
			ImDrawList *Dl() { return ImGui::GetCurrentWindow()->DrawList; }
			float StrokePx( float flSizePx ) { return std::max( 1.0f, flSizePx * 0.11f ); }
		}

		void Chevron( ImVec2 vCenterPx, float flSizePx, Dir eDir, ImU32 col )
		{
			// Authored once, on a unit square, pointing RIGHT -- then rotated
			// into the other three. One shape and one rotation beats four
			// hand-placed point triples that drift apart the first time the
			// proportions are tuned.
			//
			// 0.26 half-width against 0.5 half-height is a ~62 degree
			// included angle: the same wedge the mockup's `›` cuts, and open
			// enough that the two strokes stay distinguishable at 0.5x.
			const float w = flSizePx * 0.26f;
			const float h = flSizePx * 0.50f;

			ImVec2 pts[ 3 ] = { { -w, -h }, { +w, 0.0f }, { -w, +h } };

			for ( ImVec2 &p : pts )
			{
				const ImVec2 v = p;
				switch ( eDir )
				{
					case Dir::Right: p = v;                            break;
					case Dir::Left:  p = ImVec2( -v.x, v.y );          break;
					case Dir::Down:  p = ImVec2( -v.y, v.x );          break;
					case Dir::Up:    p = ImVec2(  v.y, -v.x );         break;
				}
				p = ImVec2( vCenterPx.x + p.x, vCenterPx.y + p.y );
			}

			// Open polyline, not a closed triangle: a chevron is two strokes
			// meeting at a point, and closing it would draw a third edge the
			// mark has never had.
			Dl()->AddPolyline( pts, 3, col, ImDrawFlags_None, StrokePx( flSizePx ) );
		}

		void WarnDot( ImVec2 vCenterPx, float flDiameterPx )
		{
			Dl()->AddCircleFilled( vCenterPx, flDiameterPx * 0.5f, kWarnDotColor, 24 );
		}

		// ---- SPEC §8.0's rail icon set ------------------------------------
		// The eleven glyphs' GEOMETRY lives in Icons.h, which links no ImGui
		// on purpose (see that file). This is the only place it becomes
		// pixels, and it holds no coordinates of its own -- so a glyph can be
		// re-drawn, re-proportioned or replaced without touching a draw call,
		// and the draw calls can change without touching a glyph.
		void RailIcon( const Icon &icon, ImVec2 vCenterPx, float flBoxPx, ImU32 colBody, ImU32 colHeart )
		{
			// SPEC §8.0: "stroke 1.7" on the 24-unit grid, so the pen scales
			// with the box and the set reads as one family at every step of
			// the ladder. Floored at one physical pixel for the same reason
			// StrokePx() above is: below that a stroke stops being
			// antialiased and starts disappearing, which is precisely what
			// 0.5x would do to it.
			const float k = flBoxPx / kIconGrid;
			const float flStroke = std::max( 1.0f, kIconStroke * k );

			// Grid -> screen. The 24-unit box is centred on vCenterPx, so
			// unit (12,12) lands exactly on the centre the caller asked for.
			const auto P = [ & ]( IconPt p ) {
				return ImVec2( vCenterPx.x + ( p.x - kIconGrid * 0.5f ) * k,
				               vCenterPx.y + ( p.y - kIconGrid * 0.5f ) * k );
			};

			for ( size_t i = 0; i < icon.nShapes; ++i )
			{
				const IconShape &s = icon.shapes[ i ];
				const ImU32 col = s.bHeart && colHeart ? colHeart : colBody;

				ImVec2 pts[ kIconMaxPts ];
				for ( size_t j = 0; j < s.nPoints && j < kIconMaxPts; ++j )
					pts[ j ] = P( s.pts[ j ] );

				switch ( s.eOp )
				{
					case IconOp::Polyline:
						Dl()->AddPolyline( pts, (int)s.nPoints, col, ImDrawFlags_None, flStroke );
						break;

					case IconOp::Loop:
						Dl()->AddPolyline( pts, (int)s.nPoints, col, ImDrawFlags_Closed, flStroke );
						break;

					case IconOp::Circle:
						// Segment count 0 = ImGui's own auto-tessellation
						// from the radius, which is what keeps the circle
						// round at 48 px without being wasteful at 12.
						Dl()->AddCircle( pts[ 0 ], s.flRadius * k, col, 0, flStroke );
						break;

					case IconOp::FillRect:
						Dl()->AddRectFilled( pts[ 0 ], pts[ 1 ], col, 0.75f * k );
						break;

					case IconOp::Disc:
						Dl()->AddCircleFilled( pts[ 0 ], s.flRadius * k, col );
						break;

					case IconOp::FillPoly:
						Dl()->AddConvexPolyFilled( pts, (int)s.nPoints, col );
						break;

					case IconOp::HalfDisc:
					{
						// HDR's half-filled disc. Drawn as a filled arc from
						// -90 to +90 degrees -- the RIGHT half -- so it sits
						// inside the stroked circle the glyph also carries
						// rather than replacing it.
						const float r = s.flRadius * k;
						Dl()->PathArcTo( pts[ 0 ], r, -IM_PI * 0.5f, IM_PI * 0.5f );
						Dl()->PathFillConvex( col );
						break;
					}

					case IconOp::Teardrop:
					{
						// A droplet: the two tangent lines from the apex to
						// the circle, plus the arc between their feet.
						//
						// Constructed rather than transcribed because the
						// tangent points are where the straight and the
						// curved parts must meet EXACTLY -- a hand-placed
						// pair leaves a visible kink at 48 px and a visible
						// gap at 12. With `a = acos(r/d)` the joint is exact
						// at every size, which is the whole reason this op
						// exists instead of a polyline approximation.
						const ImVec2 vApex = pts[ 0 ];
						const ImVec2 vC    = pts[ 1 ];
						const float  r     = s.flRadius * k;

						const float dx = vApex.x - vC.x, dy = vApex.y - vC.y;
						const float d  = std::sqrt( dx * dx + dy * dy );
						if ( d <= r )
						{
							// Degenerate: the apex is inside the circle, so
							// there is no tangent and the honest drawing is
							// the circle itself.
							Dl()->AddCircle( vC, r, col, 0, flStroke );
							break;
						}

						const float th = std::atan2( dy, dx );
						const float a  = std::acos( r / d );

						Dl()->PathLineTo( vApex );
						// From one tangent foot, the long way round the
						// circle, to the other -- then closed back to the
						// apex by PathStroke's Closed flag.
						Dl()->PathArcTo( vC, r, th + a, th - a + IM_PI * 2.0f );
						Dl()->PathStroke( col, ImDrawFlags_Closed, flStroke );
						break;
					}

					case IconOp::RoundRect:
						// The autoclicker's mouse body (2026-09-22). ImGui
						// clamps the rounding to half the shorter side, so a
						// radius of half the width is a pill -- which is
						// what the glyph asks for.
						Dl()->AddRect( pts[ 0 ], pts[ 1 ], col, s.flRadius * k,
							ImDrawFlags_RoundCornersAll, flStroke );
						break;
				}
			}
		}
	}

	namespace controls
	{
		namespace
		{
			std::function<void()> s_DeferredApply;
			ClipboardReadFn  s_fnClipRead  = nullptr;
			ClipboardWriteFn s_fnClipWrite = nullptr;
		}

		void DeferToRelease( std::function<void()> fn ) { s_DeferredApply = std::move( fn ); }

		void PublishDragStateAndFlush()
		{
			const bool bHeld = ImGui::IsAnyItemActive() && ( ImGui::IsMouseDown( ImGuiMouseButton_Left ) || ImGui::IsMouseDown( ImGuiMouseButton_Right ) );
			SetPointerDragActive( bHeld );
			if ( bHeld || !s_DeferredApply )
				return;
			// Moved out first: it may put off the next one.
			const std::function<void()> fn = std::move( s_DeferredApply );
			s_DeferredApply = nullptr;
			fn();
		}

		// ---- clipboard ----
		void SetClipboardHooks( ClipboardReadFn fnRead, ClipboardWriteFn fnWrite )
		{
			s_fnClipRead  = fnRead;
			s_fnClipWrite = fnWrite;
		}

		std::string ClipboardRead()
		{
			return s_fnClipRead ? s_fnClipRead() : std::string();
		}

		void ClipboardWrite( std::string sText )
		{
			if ( s_fnClipWrite )
				s_fnClipWrite( std::move( sText ) );
		}

		void InstallImGuiClipboard()
		{
			ImGuiPlatformIO &pio = ImGui::GetPlatformIO();
			pio.Platform_GetClipboardTextFn = []( ImGuiContext * ) -> const char *
			{
				static std::string s_sText;   // ImGui keeps the pointer until its next call
				s_sText = ClipboardRead();
				return s_sText.c_str();
			};
			pio.Platform_SetClipboardTextFn = []( ImGuiContext *, const char *psz ) { ClipboardWrite( psz ? psz : "" ); };
		}

		// ---- lists and checkboxes in dialogs: the rules, without the drawing ----
		// =================================================================
		//  TextMultiline -- Export / Import dialogs (2026-11)
		// =================================================================
		char *TextBufferResize( std::string &s, int nLen )
		{
			s.resize( (size_t)std::max( nLen, 0 ) );
			return s.data();
		}

		// =================================================================
		//  Checkbox -- three states, dialogs only (see Controls.h)
		// =================================================================
		CheckState CheckNext( CheckState e )
		{
			return e == CheckState::On ? CheckState::Off : CheckState::On;   // Off -> On, Mixed -> On
		}

		CheckState CheckAggregate( size_t nOn, size_t nTotal )
		{
			if ( nTotal == 0 || nOn == 0 )
				return CheckState::Off;
			return nOn >= nTotal ? CheckState::On : CheckState::Mixed;
		}

		// =================================================================
		//  ListBox -- see Controls.h
		// =================================================================
		int ListBoxStep( int nSelected, int nCount, ListBoxNav eNav )
		{
			if ( nCount <= 0 )
				return -1;
			switch ( eNav )
			{
				case ListBoxNav::Home: return 0;
				case ListBoxNav::End:  return nCount - 1;
				case ListBoxNav::Up:   return nSelected <= 0 ? 0 : nSelected - 1;
				case ListBoxNav::Down: return nSelected < 0 ? 0 : std::min( nSelected + 1, nCount - 1 );
			}
			return std::clamp( nSelected, 0, nCount - 1 );
		}

		void ListBoxMultiClick( std::vector<bool> &sel, int nClicked, bool bCtrl, int nExclusive,
		                        bool bShift, int *pnAnchor )
		{
			if ( nClicked < 0 || nClicked >= (int)sel.size() )
				return;
			const int  nSize = (int)sel.size();
			const bool bHasExclusive = nExclusive >= 0 && nExclusive < nSize;

			// Shift: a range from the anchor. The anchor itself never moves.
			if ( bShift && pnAnchor && *pnAnchor >= 0 && *pnAnchor < nSize )
			{
				const int nLo = std::min( *pnAnchor, nClicked );
				const int nHi = std::max( *pnAnchor, nClicked );
				std::vector<bool> range( sel.size(), false );
				for ( int n = nLo; n <= nHi; ++n )
					range[ (size_t)n ] = true;
				// The exclusive row never shares a multi-row range.
				if ( bHasExclusive && nLo != nHi )
					range[ (size_t)nExclusive ] = false;
				if ( bCtrl )
				{
					if ( bHasExclusive && sel[ (size_t)nExclusive ] )
						sel[ (size_t)nExclusive ] = false;
					for ( size_t n = 0; n < sel.size(); ++n )
						if ( range[ n ] )
							sel[ n ] = true;
				}
				else
					sel = range;
				return;
			}

			if ( pnAnchor )
				*pnAnchor = nClicked;
			const bool bOnlyThis = !bCtrl || ( bHasExclusive && nClicked == nExclusive );
			if ( bOnlyThis )
			{
				std::fill( sel.begin(), sel.end(), false );
				sel[ (size_t)nClicked ] = true;
				return;
			}
			// Ctrl on an ordinary row: it replaces the exclusive row, else toggles.
			if ( bHasExclusive && sel[ (size_t)nExclusive ] )
			{
				sel[ (size_t)nExclusive ] = false;
				sel[ (size_t)nClicked ]   = true;
				return;
			}
			sel[ (size_t)nClicked ] = !sel[ (size_t)nClicked ];
			// Never empty: toggling off the last selected row leaves it on.
			if ( std::none_of( sel.begin(), sel.end(), []( bool b ){ return b; } ) )
				sel[ (size_t)nClicked ] = true;
		}

		// ---- before / after (EffectPreview.cpp) ----
		namespace
		{
			// The label line above the picture. One Meta line plus a small
			// gap, all in logical px so Px() scales the whole block together.
			constexpr float kComparePreviewLabelH = 14.0f;
			constexpr float kComparePreviewGap    = 4.0f;
		}

		float ComparePreviewHeight( float flWidthPx )
		{
			// 16:9 on the picture, which is the shape the request asked for
			// and the shape almost every game presents at -- a strip at any
			// other ratio would letterbox the capture for no gain.
			const float flImageH = std::max( 0.0f, flWidthPx ) * 9.0f / 16.0f;
			return Px( kComparePreviewLabelH ) + Px( kComparePreviewGap ) + flImageH;
		}

		ComparePreviewLayout LayoutComparePreview( const ImRect &rcBlock )
		{
			ComparePreviewLayout out;
			const float flW = std::max( 0.0f, rcBlock.GetWidth() );
			const float flLabelH = Px( kComparePreviewLabelH );
			const float flImageY = rcBlock.Min.y + flLabelH + Px( kComparePreviewGap );
			const float flImageH = flW * 9.0f / 16.0f;

			out.rcImage = ImRect( rcBlock.Min.x, flImageY, rcBlock.Min.x + flW, flImageY + flImageH );
			// The two labels split the line in half; each is aligned to its
			// own half's outer edge, which puts them directly over the half
			// they name.
			out.rcLeftLabel  = ImRect( rcBlock.Min.x, rcBlock.Min.y,
			                           rcBlock.Min.x + flW * 0.5f, rcBlock.Min.y + flLabelH );
			out.rcRightLabel = ImRect( rcBlock.Min.x + flW * 0.5f, rcBlock.Min.y,
			                           rcBlock.Min.x + flW, rcBlock.Min.y + flLabelH );
			// The divider sits on the picture's midpoint, which is where
			// abpreview::SplitColumn() splits the texture -- the same line,
			// stated once per side of the boundary and tested to agree.
			out.flDividerX = rcBlock.Min.x + flW * 0.5f;
			return out;
		}
		ComparePreviewStatus ComparePreviewStatusFor( bool bEnabled, bool bSupported, bool bHaveFrame )
		{
			// Ordered by what the user can do about it. "Not SDR" is checked
			// before "switched off" because the switch is greyed out in that
			// case anyway (the kSdrOnly reason), so telling them to turn it
			// on would be advice they cannot take.
			if ( !bSupported )
				return { ComparePreviewState::Placeholder,
				         "Preview unavailable: these effects only run on an SDR picture." };
			if ( !bEnabled )
				return { ComparePreviewState::Placeholder,
				         "Turn Adaptive Brightness on to preview it." };
			if ( !bHaveFrame )
				return { ComparePreviewState::Placeholder,
				         "Open the overlay over a game to preview." };
			return { ComparePreviewState::Ready, "" };
		}
	}
}
