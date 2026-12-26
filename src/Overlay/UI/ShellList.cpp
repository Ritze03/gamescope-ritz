// ShellList.cpp -- the page: its cards in one or two columns, their rows, the Log and About's text.
//
// Rows are as high as the page allows: with the short explanation under each name where everything
// fits like that, else without. Each column decides for itself, so a card that grows in one column
// never takes the explanations away in the other.
#include "ShellState.h"

#include "Controls.h"
#include "Peek.h"

#include "Overlay/HudLayout.h"
#include "Overlay/HudPreview.h"
#include "Overlay/LiveView.h"
#include "Overlay/Palette.h"
#include "Overlay/PaneFx.h"

#include "Clipboard/ClipboardSync.h"
#include "Config/ConfigManager.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace gamescope::ui::shell
{
	namespace
	{
		float W( TypeRole e, const char *psz ) { return std::ceil( MeasureText( e, psz ).x ); }
		float Pad() { return s_View.f.px - 8.0f; }

		kit::Scroll s_Scroll;
		std::string s_sScrollArea;
		bool        s_bSelSeen = false;

		// The compact mode setting: 0 what fits, 1 never an explanation, 2 always one.
		int CompactMode()
		{
			const std::string &s = config::LiveSettings().overlay.compact_mode;
			return s == "enabled" ? 1 : s == "disabled" ? 2 : 0;
		}

		void Separator( const ImRect &rc )
		{
			if ( config::LiveSettings().overlay.separator_lines )
				kit::Box( kit::Dl(), ImVec2( rc.Min.x + ur( Pad() ), rc.Min.y ), ImVec2( rc.Max.x - ur( Pad() ), rc.Min.y + ImMax( 1.0f, ur( 1.0f ) ) ), Col( Role::Line ) );
		}

		// What a row can be: it sits in a list of others, or in a small grid.
		struct Opt { float flRowH = 0.0f; bool bSlim = false, bSmall = false, bLine = false, bBare = false, bRise = false; };
		// bBare: its name is the card's. bRise: directly under that, so its ground may reach into the heading.

		bool IsSelected( const Entry &e ) { return s_sSelectedEntry == e.Id(); }
		bool HasFocus( const Entry &e ) { return IsSelected( e ) && s_bKeyNav && s_eFocusRegion == Region::Sheet && s_nInlineFocus < 0; }
		bool Over( const ImRect &rc ) { return s_bInput && ImGui::IsWindowHovered( ImGuiHoveredFlags_AllowWhenBlockedByActiveItem ) && ImGui::IsMouseHoveringRect( rc.Min, rc.Max ); }

		// The ground of a row, and what it is to press it.
		void Ground( const Entry &e, const ImRect &rc, bool bFlat = false )
		{
			ImGui::PushID( e.Id().c_str() );
			const Hit h = Press( "row", rc );
			const float hv = kit::Hover( h.id, Over( rc ) && !IsSelected( e ) ), t = kit::Glide( h.id ^ 5u, IsSelected( e ) ? 1.0f : 0.0f, tok::kDurState, Motion::Fade );
			ImGui::PopID();
			if ( !bFlat )
				Fill( rc, kit::Mix( Dim( Col( Role::Field1 ), hv ), Col( Role::Selection ), t ), 8.0f );
			if ( HasFocus( e ) )
				kit::Ring( rc, u( 8.0f ), Col( Role::AccentBase ), u( 1.5f ) );
			if ( h.bPressed )
			{
				s_bKeyNav = false;
				Select( &e );
			}
			if ( IsSelected( e ) )
			{
				s_bSelSeen = true;
				s_ySel0 = rc.Min.y;
				s_ySel1 = rc.Max.y;
			}
		}

		// The name with what stands behind it: more in the right column, not the default.
		float NameAt( const Entry &e, const Ref &r, float x, float cy, float x1, TypeRole eRole, bool bDead )
		{
			const Mark m = r.pP ? MarkOf( r ) : RowMark( e );
			const bool bMore = r.pE && HasMore( e );
			const float flTail = ( bMore ? u( 16.0f ) : 0.0f ) + ( m != Mark::Nothing ? u( 27.0f ) : 0.0f );
			const float w = ImMin( W( eRole, r.Title().c_str() ), ImMax( 0.0f, x1 - x - flTail ) );
			DrawText( ImRect( x, cy - u( 14.0f ), x + w + 1.0f, cy + u( 14.0f ) ), eRole, bDead ? Dim( Col( Role::TextPrimary ), 0.60f ) : Col( Role::TextPrimary ), r.Title().c_str() );
			float xx = x + w;
			if ( bMore )
			{
				kit::ChevronRight( ImVec2( xx + u( 9.0f + 3.5f ), cy + u( 0.5f ) ), bDead ? Dim( Col( Role::TextMeta ), 0.60f ) : Col( Role::TextMeta ) );
				xx += u( 16.0f );
			}
			if ( m != Mark::Nothing )
			{
				MarkAt( e, r, xx + u( 5.0f ), cy, bDead );
				xx += u( 27.0f );
			}
			return xx;
		}

		// ---- rows of more than one line --------------------------------------------------------------
		float LineH() { return ur( s_View.f.bCompact ? 30.0f : 34.0f ); }

		// The line with the name above tiles and the like. It is left out where the card has the same name.
		float NameLine( const Entry &e, const ImRect &rc, float y, bool bBare, bool bDead, const std::string &sFact, const char *pszHint, bool bDraw )
		{
			if ( bBare && !pszHint )
				return 0.0f;
			const float h = bBare ? ur( 22.0f ) : LineH(), cy = y + h * 0.5f, x0 = rc.Min.x + ur( Pad() ), x1 = rc.Max.x - ur( Pad() );
			if ( bDraw && bBare )
			{
				DrawText( ImRect( x1 - ( x1 - x0 ) * 0.4f, y, x1 + 1.0f, y + h ), TypeRole::Fact, Col( Role::TextBody ), sFact.c_str(), TextAlign::Right );
				DrawText( ImRect( x0, y, x1, y + h ), TypeRole::Meta, Dim( Col( Role::TextBody ), bDead ? 0.60f : 1.0f ), ( (char)std::toupper( pszHint[ 0 ] ) + std::string( pszHint + 1 ) ).c_str() );
			}
			else if ( bDraw )
			{
				const float w = sFact.empty() ? 0.0f : W( TypeRole::Fact, sFact.c_str() );
				const float x = NameAt( e, &e, x0, cy, x1 - w - u( 12.0f ), TypeRole::Label, bDead );
				if ( w > 0.0f )
					DrawText( ImRect( x1 - w - 1.0f, y, x1 + 1.0f, y + h ), TypeRole::Fact, Col( Role::TextBody ), sFact.c_str(), TextAlign::Right );
				if ( pszHint && x + u( 10.0f ) + W( TypeRole::Meta, pszHint ) < x1 - w - u( 12.0f ) )
					DrawText( ImRect( x + u( 10.0f ), y, x1 - w, y + h ), TypeRole::Meta, Dim( Col( Role::TextBody ), bDead ? 0.60f : 1.0f ), pszHint );
			}
			return h + ( bBare ? ur( 6.0f ) : 0.0f );
		}

		float TextTiles( const Entry &e, const ImRect &rc, float y, bool bDead, bool bDraw )
		{
			const auto &opts = e.Options();
			const float g = ur( 8.0f ), x0 = rc.Min.x + ur( Pad() ), n = (float)opts.size();
			const float w = std::floor( ( rc.GetWidth() - 2.0f * ur( Pad() ) - g * ( n - 1.0f ) ) / ImMax( 1.0f, n ) );
			const auto TileX = [ & ]( size_t i ) { return x0 + std::round( (float)i * ( rc.GetWidth() - 2.0f * ur( Pad() ) + g ) / n ); };   // the last one ends where the row's inner edge is
			const bool bNotes = CompactMode() != 1;
			float hText = 0.0f;
			for ( const Option &o : opts )
				if ( bNotes && o.pszNote && *o.pszNote )
					hText = ImMax( hText, u( 5.0f ) + kit::Prose( ImVec2( 0, 0 ), w - u( 20.0f ), TypeRole::Meta, 18.0f, 0, o.pszNote ) );
			const float h = std::round( u( 11.0f + 20.0f + 12.0f ) + hText );
			if ( !bDraw )
				return h;
			const int nNow = AsInt( e.Binding().Get() );
			ImGui::PushID( e.Id().c_str() );
			for ( size_t i = 0; i < opts.size(); i++ )
			{
				const ImRect rcT( TileX( i ), y, TileX( i + 1 ) - g, y + h );
				ImGui::PushID( (int)i );
				const Hit hit = Press( "tile", rcT, !bDead );
				ImGui::PopID();
				const bool bOn = opts[ i ].nValue == nNow;
				const float hv = kit::Hover( hit.id, hit.bHover ), t = kit::Glide( hit.id ^ 3u, bOn ? 1.0f : 0.0f, tok::kDurState, Motion::Fade );
				const int nVtx = kit::Dl()->VtxBuffer.Size;
				Fill( rcT, kit::Mix( kit::Mix( Col( Role::Field1 ), Col( Role::Field2 ), hv ), Col( Role::Selection ), t ), 9.0f );
				kit::Rim( rcT, u( 9.0f ), Accent( 0.55f * t ) );
				const float cy = rcT.Min.y + u( 21.0f ), x = rcT.Min.x + u( 10.0f );
				kit::Radio( ImVec2( x + u( 7.0f ), cy ), 14.0f, bOn );
				const std::string sVal = e.OptionValueText( opts[ i ].nValue );
				const float flName = W( TypeRole::AreaOpen, opts[ i ].pszLabel ), flVal = sVal.empty() ? 0.0f : W( TypeRole::Tag, sVal.c_str() );
				DrawText( ImRect( x + u( 21.0f ), cy - u( 11.0f ), rcT.Max.x - u( 6.0f ), cy + u( 11.0f ) ), TypeRole::AreaOpen, Col( Role::TextPrimary ), opts[ i ].pszLabel );
				if ( flVal > 0.0f && flName + flVal + u( 50.0f ) < w )
					DrawText( ImRect( rcT.Max.x - u( 10.0f ) - flVal - 1.0f, cy - u( 11.0f ), rcT.Max.x - u( 10.0f ) + 1.0f, cy + u( 11.0f ) ), TypeRole::Tag, Col( Role::TextBody ), sVal.c_str(), TextAlign::Right );
				if ( bNotes && opts[ i ].pszNote )
					kit::Prose( ImVec2( x, rcT.Min.y + u( 36.0f ) ), w - u( 20.0f ), TypeRole::Meta, 18.0f, Col( Role::TextBody ), opts[ i ].pszNote );
				if ( bDead )
					kit::FadeVertices( kit::Dl(), nVtx, 0.46f, 1.0f );
				if ( hit.bPressed )
				{
					s_bKeyNav = false;
					Select( &e );
					Commit( &e, Value{ opts[ i ].nValue } );
				}
			}
			ImGui::PopID();
			return h;
		}

		// The styles of the HUD, each drawn as it would look.
		float HudTiles( const Entry &e, const ImRect &rc, float y, bool bDead, bool bDraw )
		{
			const auto &opts = e.Options();
			const float g = ur( 8.0f ), x0 = rc.Min.x + ur( Pad() ), n = (float)opts.size(), hPic = ur( s_View.f.bCompact ? 58.0f : 68.0f );
			const float w = std::floor( ( rc.GetWidth() - 2.0f * ur( Pad() ) - g * ( n - 1.0f ) ) / ImMax( 1.0f, n ) ), h = hPic + ur( 27.0f );
			const auto TileX = [ & ]( size_t i ) { return x0 + std::round( (float)i * ( rc.GetWidth() - 2.0f * ur( Pad() ) + g ) / n ); };   // the last one ends where the row's inner edge is
			if ( !bDraw )
				return h;
			const int nNow = AsInt( e.Binding().Get() );
			ImGui::PushID( e.Id().c_str() );
			for ( size_t i = 0; i < opts.size(); i++ )
			{
				const ImRect rcT( TileX( i ), y, TileX( i + 1 ) - g, y + h );
				ImGui::PushID( (int)i );
				const Hit hit = Press( "tile", rcT, !bDead );
				ImGui::PopID();
				const bool bOn = opts[ i ].nValue == nNow;
				const float hv = kit::Hover( hit.id, hit.bHover ), t = kit::Glide( hit.id ^ 3u, bOn ? 1.0f : 0.0f, tok::kDurState, Motion::Fade ), flDim = bDead ? 0.46f : 1.0f;
				// Off: grey, also the chosen one.
				Fill( rcT, Dim( kit::Mix( kit::Mix( Col( Role::Field1 ), Col( Role::Field2 ), hv ), bDead ? White( 0.16f ) : Col( Role::Selection ), t ), flDim ), 9.0f );
				kit::Rim( rcT, u( 9.0f ), Dim( bDead ? White( 0.55f * t ) : Accent( 0.55f * t ), flDim ) );
				const ImVec2 sz = overlay::HudPreview_At( kit::Dl(), ImVec2( 0, 0 ), 1.0f, opts[ i ].nValue, 0.0f );
				if ( sz.x > 0.0f && sz.y > 0.0f )
				{
					const float k = std::min( { ( w - u( 18.0f ) ) / sz.x, ( hPic - u( 18.0f ) ) / sz.y * ( i == 0 ? 0.80f : 1.0f ), u( 2.4f ) } );
					overlay::HudPreview_At( kit::Dl(), ImVec2( std::round( rcT.GetCenter().x - sz.x * k * 0.5f ), std::round( rcT.Min.y + ( hPic - sz.y * k ) * 0.5f + u( 2.0f ) ) ), k, opts[ i ].nValue, flDim, bDead );
				}
				DrawText( ImRect( rcT.Min.x, rcT.Min.y + hPic, rcT.Max.x, rcT.Min.y + hPic + u( 18.0f ) ), TypeRole::ControlStrong, Dim( Col( Role::TextPrimary ), flDim ), opts[ i ].pszLabel, TextAlign::Center );
				if ( hit.bPressed )
				{
					s_bKeyNav = false;
					Select( &e );
					Commit( &e, Value{ opts[ i ].nValue } );
				}
			}
			ImGui::PopID();
			return h;
		}

		// The whole screen in small: nine places to click, and the thing itself to drag. It is enlarged
		// until one can take hold of it.
		float Place( const Entry &e, const ImRect &rc, float y, bool bDead, bool bDraw )
		{
			const Entry::AnchorScene sc = e.GetAnchorScene();
			const float flSW = ImMax( 1.0f, sc.flScreenW ), flSH = ImMax( 1.0f, sc.flScreenH );
			const float W_ = std::round( ImMin( rc.GetWidth() - 2.0f * ur( Pad() ), u( s_View.f.bCompact ? 400.0f : 440.0f ) ) ), h = std::round( W_ * flSH / flSW );
			if ( !bDraw )
				return h;
			const float x0 = std::round( rc.GetCenter().x - W_ * 0.5f ), k = W_ / flSW;
			const ImRect rcP( x0, y, x0 + W_, y + h );
			ImDrawList *pDl = kit::Dl();
			ImGui::PushID( e.Id().c_str() );
			ImGui::PushID( "place" );
			const Hit hAll = Press( "all", rcP, !bDead );
			pDl->AddRectFilled( rcP.Min, rcP.Max, Col( Role::PaneGround ), u( 8.0f ) );
			if ( const overlay::LivePicture &lp = overlay::LiveView_Get( overlay::LiveSource::Whole ); lp.bReady )
			{
				const bool bGrey = bDead && panefx::Begin( pDl, panefx::Fx::Grey );
				pDl->AddImageRounded( lp.texAfter, rcP.Min, rcP.Max, ImVec2( 0, 0 ), lp.uvMax, bDead ? White( 0.46f ) : IM_COL32_WHITE, u( 8.0f ) );
				if ( bGrey )
					panefx::End( pDl );
			}
			pDl->AddRectFilled( rcP.Min, rcP.Max, WithAlpha( Col( Role::PaneGround ), 0.42f ), u( 8.0f ) );

			int nV = AsInt( e.Binding().Get() ), nH = AsInt( e.BindingB().Get() );
			int nMX = AsInt( e.AnchorMarginX().Get() ), nMY = AsInt( e.AnchorMarginY().Get() );
			const float flTW = ImMax( 1.0f, sc.flW ), flTH = ImMax( 1.0f, sc.flH );
			const float kk = ImClamp( ImMin( W_ * 0.27f / ( flTW * k ), h * 0.42f / ( flTH * k ) ), 1.0f, 4.0f );
			const ImVec2 sz( flTW * kk, flTH * kk );   // screen px of the game
			using namespace gamescope::hudlayout;

			ImGuiStorage *pSt = ImGui::GetStateStorage();
			const ImGuiID idX = ImGui::GetID( "gx" ), idY = ImGui::GetID( "gy" ), idMX = ImGui::GetID( "mx" ), idMY = ImGui::GetID( "my" );
			const ImVec2 mouse( ( ImGui::GetIO().MousePos.x - rcP.Min.x ) / k, ( ImGui::GetIO().MousePos.y - rcP.Min.y ) / k );
			const auto At_ = [ & ]{ return ImVec2( PlaceAxis( nH, flSW, sz.x, ImMax( 3.0f / k, (float)nMX ) ), PlaceAxis( nV, flSH, sz.y, ImMax( 3.0f / k, (float)nMY ) ) ); };
			ImVec2 at = At_();
			const bool bOverThing = mouse.x >= at.x && mouse.y >= at.y && mouse.x < at.x + sz.x && mouse.y < at.y + sz.y;
			const auto Store = [ & ]
			{
				if ( nV != AsInt( e.Binding().Get() ) ) e.Binding().Set( Value{ nV } );
				if ( nH != AsInt( e.BindingB().Get() ) ) e.BindingB().Set( Value{ nH } );
				if ( nMX != AsInt( e.AnchorMarginX().Get() ) || nMY != AsInt( e.AnchorMarginY().Get() ) )
					e.AnchorMarginX().Set( Value{ nMX } );   // both of them
			};
			if ( hAll.bPressed )
			{
				s_bKeyNav = false;
				Select( &e );
				pSt->SetInt( idMX, nMX );
				pSt->SetInt( idMY, nMY );
				pSt->SetFloat( idX, bOverThing ? mouse.x - at.x : -1.0f );
				pSt->SetFloat( idY, mouse.y - at.y );
				if ( !bOverThing )
				{
					nH = ImClamp( (int)( mouse.x * 3.0f / flSW ), 0, 2 );
					nV = ImClamp( (int)( mouse.y * 3.0f / flSH ), 0, 2 );
					Store();
				}
			}
			const bool bDrag = hAll.bHeld && pSt->GetFloat( idX, -1.0f ) >= 0.0f;
			if ( bDrag && ImGui::IsMouseDragging( 0, u( 2.0f ) ) )
			{
				SetPointerDragActive( true );
				// In the middle a margin means nothing: it stays what it was before the drag, not on its way.
				const int nKeepX = pSt->GetInt( idMX, nMX ), nKeepY = pSt->GetInt( idMY, nMY );
				DragAxis( ImClamp( mouse.x - pSt->GetFloat( idX ), 0.0f, flSW - sz.x ), sz.x, flSW, nH, nMX );
				DragAxis( ImClamp( mouse.y - pSt->GetFloat( idY ), 0.0f, flSH - sz.y ), sz.y, flSH, nV, nMY );
				if ( nH == 1 ) nMX = nKeepX;
				if ( nV == 1 ) nMY = nKeepY;
				// One margin for both edges: the nearer one.
				nMX = nMY = nH == 1 ? nMY : nV == 1 ? nMX : std::min( nMX, nMY );
				Store();
			}
			at = At_();
			for ( int i = 0; i < 9; i++ )
			{
				const float zw = ( W_ - u( 16.0f ) ) / 3.0f, zh = ( h - u( 16.0f ) ) / 3.0f;
				const ImVec2 a( rcP.Min.x + u( 4.0f ) + (float)( i % 3 ) * ( zw + u( 4.0f ) ), rcP.Min.y + u( 4.0f ) + (float)( i / 3 ) * ( zh + u( 4.0f ) ) );
				const ImRect z( a, ImVec2( a.x + zw, a.y + zh ) );
				const float hv = kit::Hover( ImGui::GetID( i ), hAll.bHover && !bOverThing && !hAll.bHeld && z.Contains( ImGui::GetIO().MousePos ) );
				Fill( z, White( 0.16f * hv ), 6.0f );
				if ( i != nV * 3 + nH )
					kit::Ring( kit::CentreIn( z, ur( 18.0f ), ur( 10.0f ) ), u( 3.0f ), White( ( 0.60f + 0.40f * hv ) * ( bDead ? 0.46f : 1.0f ) ), u( 1.5f ) );
			}
			// It glides to a new place, and sticks to the pointer in a drag.
			const ImGuiID idT = ImGui::GetID( "thing" );
			if ( bDrag )
			{
				kit::SetGlide( idT, at.x );
				kit::SetGlide( idT ^ 1u, at.y );
			}
			const kit::Slide slide( ImVec2( ( kit::Glide( idT, at.x, 0.22f ) - at.x ) * k, ( kit::Glide( idT ^ 1u, at.y, 0.22f ) - at.y ) * k ) );
			const ImVec2 a( rcP.Min.x + at.x * k, rcP.Min.y + at.y * k ), b( a.x + sz.x * k, a.y + sz.y * k );
			overlay::HudPreview_At( pDl, a, kk * k, -1, bDead ? 0.46f : 1.0f, bDead );
			kit::Ring( ImRect( a.x - u( 1.5f ), a.y - u( 1.5f ), b.x + u( 1.5f ), b.y + u( 1.5f ) ), u( 5.0f ), bDead ? White( 0.36f ) : Col( Role::AccentBase ), u( 1.5f ) );
			ImGui::PopID();
			ImGui::PopID();
			return h;
		}

		// Name, value and a sentence, one below the other: what a calculator says.
		float Ways( const Entry &e, const ImRect &rc, float y, bool bDraw )
		{
			const float x0 = rc.Min.x + ur( Pad() ), x1 = rc.Max.x - ur( Pad() );
			float yy = y;
			for ( size_t i = 0; i < e.LiveCount(); i++ )
			{
				const Fact f = e.LiveAt( i ).second();
				if ( f.sLabel.empty() && f.sValue.empty() )
					continue;
				if ( yy > y )
				{
					if ( bDraw && config::LiveSettings().overlay.separator_lines )
						kit::Box( kit::Dl(), ImVec2( x0, yy + ur( 4.0f ) ), ImVec2( x1, yy + ur( 4.0f ) + ImMax( 1.0f, ur( 1.0f ) ) ), Col( Role::Line ) );
					yy += ur( 14.0f );
				}
				else
					yy += ur( 5.0f );
				if ( bDraw )
				{
					DrawText( ImRect( x0, yy, x1, yy + ur( 20.0f ) ), TypeRole::Value, Col( Role::TextPrimary ), f.sLabel.c_str() );
					DrawText( ImRect( x0, yy, x1, yy + ur( 20.0f ) ), TypeRole::Value, Col( Role::TextPrimary ), f.sValue.c_str(), TextAlign::Right );
				}
				yy += ur( 20.0f );
				yy += kit::Prose( ImVec2( x0, yy ), x1 - x0, TypeRole::Meta, 18.0f, bDraw ? Col( Role::TextBody ) : 0, f.sNote.c_str() );
				yy += ur( 5.0f );
			}
			return yy - y;
		}

		// The saved profiles: click one to use it. The verbs stand below.
		float ProfileList( const Entry &e, const ImRect &rc, float y, bool bDraw )
		{
			const std::vector<ListItem> items = e.ListItems();
			const float hR = ur( s_View.f.bCompact ? 40.0f : 46.0f );
			const float h = hR * (float)items.size() + ur( 50.0f );
			if ( !bDraw )
				return h;
			const int nNow = AsInt( e.Binding().Get() );
			const bool bDead = !e.DisabledReason().empty();
			ImGui::PushID( e.Id().c_str() );
			int nDouble = -1;
			for ( size_t i = 0; i < items.size(); i++ )
			{
				const ImRect r( rc.Min.x, y + (float)i * hR, rc.Max.x, y + (float)( i + 1 ) * hR );
				ImGui::PushID( (int)i );
				const Hit hit = Press( "p", r, !bDead );
				ImGui::PopID();
				const bool bOn = (int)i == nNow;
				Fill( r, kit::Mix( Dim( Col( Role::Field1 ), kit::Hover( hit.id, hit.bHover && !bOn ) ), Col( Role::Selection ), kit::Glide( hit.id ^ 3u, bOn ? 1.0f : 0.0f, tok::kDurState, Motion::Fade ) ), 8.0f );
				if ( i )
					Separator( r );
				if ( bOn && HasFocus( e ) )
					kit::Ring( r, u( 8.0f ), Col( Role::AccentBase ), u( 1.5f ) );
				float x = r.Min.x + ur( Pad() );
				kit::Radio( ImVec2( x + u( 6.0f ), r.GetCenter().y ), 12.0f, bOn );
				x += u( 24.0f );
				DrawText( ImRect( x, r.Min.y, r.Max.x - u( 8.0f ), r.Max.y ), TypeRole::Value, Col( Role::TextPrimary ), items[ i ].sLabel.c_str() );
				x += W( TypeRole::Value, items[ i ].sLabel.c_str() ) + u( 12.0f );
				x += TagAt( x, r.GetCenter().y, items[ i ].sTag );
				DrawText( ImRect( x, r.Min.y, r.Max.x - ur( Pad() ), r.Max.y ), TypeRole::Label, Col( Role::TextBody ), items[ i ].sSecondary.c_str() );
				if ( hit.bPressed )
				{
					if ( ImGui::IsMouseDoubleClicked( 0 ) )
						nDouble = (int)i;
					s_bKeyNav = false;
					Select( &e );
					if ( !bOn )
						Commit( &e, Value{ (int)i } );
				}
			}
			if ( IsSelected( e ) )
			{
				s_bSelSeen = true;
				s_ySel0 = y + hR * (float)ImMax( nNow, 0 );
				s_ySel1 = s_ySel0 + hR;
			}
			// Create Copy Edit Export Import, and Delete away from them.
			const float yb = y + hR * (float)items.size() + ur( 10.0f );
			float x = rc.Min.x + ur( Pad() + 0.0f ), xr = rc.Max.x - ur( Pad() );
			float flNeed = 0.0f;
			for ( size_t i = 0; i < e.ListActionCount(); i++ )
				flNeed += ur( ButtonWidth( e.ListActionAt( i ).sLabel.c_str() ) ) + ur( 6.0f );
			const float flTight = flNeed > xr - x + ur( 6.0f ) ? ImMax( 0.6f, ( xr - x + ur( 6.0f ) ) / flNeed ) : 1.0f;
			for ( size_t i = 0; i < e.ListActionCount(); i++ )
			{
				const ListVerb &v = e.ListActionAt( i );
				const std::string sWhy = v.fnDisabledReason ? v.fnDisabledReason() : std::string();
				const float w = std::floor( ur( ButtonWidth( v.sLabel.c_str() ) ) * flTight );
				const ImRect r = v.bDanger ? ImRect( xr - w, yb, xr, yb + ur( 30.0f ) ) : ImRect( x, yb, x + w, yb + ur( 30.0f ) );
				ImGui::PushID( 1000 + (int)i );
				if ( ButtonAt( "verb", r, v.sLabel.c_str(), v.bDanger ? Look::Red : Look::Plain, !sWhy.empty() ) )
					v.fn();
				ImGui::PopID();
				if ( !sWhy.empty() && Over( r ) )
					kit::Tip( v.sLabel.c_str(), sWhy.c_str(), 0.3f );
				if ( v.bOnDoubleClick && nDouble >= 0 && sWhy.empty() )
					v.fn();
				if ( v.bDanger )
					xr = r.Min.x - ur( 6.0f );
				else
					x = r.Max.x + ur( 6.0f );
			}
			ImGui::PopID();
			return h;
		}

		// ---- one row ------------------------------------------------------------------------------------
		// Draws it at y, or only says how high it is. *pnFlex counts the rows whose height is the page's choice.
		float Row( const Entry &e, float x, float y, float w, const Opt &o, bool bDraw, int *pnFlex )
		{
			const kit::Of of( WhereId( e.Id(), Where::List ) );
			const float P = ur( Pad() );
			const std::string sWhy = bDraw ? e.DisabledReason() : std::string();
			const bool bDead = !sWhy.empty();
			RowStyle eStyle = e.GetRowStyle();
			if ( eStyle == RowStyle::Place && !e.HasAnchorPicture() )
				eStyle = RowStyle::Plain;

			if ( e.GetKind() == Kind::Note )
			{
				const std::string s = e.SummaryText();
				if ( s.empty() )
					return 0.0f;
				const auto Body = [ & ]( bool b )
				{
					const ImVec2 at( x + P, y + ur( 12.0f ) );
					const float hL = s_View.f.bCompact ? 20.0f : 22.0f;
					return e.NoteToneNow() == NoteTone::Warn ? kit::Prose( at, w - 2.0f * P, TypeRole::Body, hL, b ? Col( Role::WarnText ) : 0, s.c_str() )
					                                         : LeadProse( at, w - 2.0f * P, e.Title(), s, hL, b );
				};
				const float hT = Body( false );
				const ImRect rc( x, y, x + w, y + hT + ur( 22.0f ) );
				if ( bDraw )
				{
					Ground( e, rc );
					Body( true );
					if ( o.bLine )
						Separator( rc );
				}
				return rc.GetHeight();
			}
			if ( e.GetKind() == Kind::Composite && e.GetCompositeKind() == CompositeKind::List )
				return ProfileList( e, ImRect( x, y, x + w, y ), y, bDraw );

			if ( eStyle != RowStyle::Plain && eStyle != RowStyle::Delay && !o.bSmall )
			{
				const bool bHud = eStyle == RowStyle::HudTiles, bWays = eStyle == RowStyle::Ways;
				// The ground reaches equally far on every side of the tiles or the control: P, as at the sides.
				// Above it a name has its own air; with none the ground rises over the row's upper edge.
				const bool bNoName = bHud || ( o.bBare && ( eStyle == RowStyle::Bar || eStyle == RowStyle::Tiles ) );
				const float flTop = bWays ? ur( 6.0f ) : bNoName && !o.bRise ? P : bHud ? ur( 4.0f ) : 0.0f;
				const float flRise = !o.bRise ? 0.0f : bNoName ? P - flTop : eStyle == RowStyle::Place ? ur( 6.0f ) : 0.0f;
				const auto Body = [ & ]( bool b )
				{
					const ImRect rc( x, y, x + w, y );
					float yy = y + flTop;
					if ( !bHud && !bWays )
						yy += NameLine( e, rc, yy, o.bBare, bDead, eStyle == RowStyle::Place ? AnchorName( AsInt( e.Binding().Get() ), AsInt( e.BindingB().Get() ) ) : "",
							eStyle == RowStyle::Place ? "click a place, or drag the HUD" : nullptr, b );
					switch ( eStyle )
					{
						case RowStyle::Bar:
							if ( b )
								Segments( &e, ImRect( x + P, yy, x + w - P, yy + ur( 36.0f ) ), At{}, bDead, true );
							yy += ur( 36.0f );
							break;
						case RowStyle::Tiles:    yy += TextTiles( e, rc, yy, bDead, b ); break;
						case RowStyle::HudTiles: yy += HudTiles( e, rc, yy, bDead, b ); break;
						case RowStyle::Place:    yy += Place( e, rc, yy, bDead, b ); break;
						default:                 yy += Ways( e, rc, yy, b ); break;
					}
					return yy + ImMax( ur( 12.0f ), bWays ? 0.0f : P ) - y;
				};
				const float h = Body( false );
				if ( bDraw )
				{
					const ImRect rc( x, y, x + w, y + h );
					Ground( e, ImRect( x, y - flRise, x + w, y + h - ImMax( ur( 12.0f ), bWays ? 0.0f : P ) + ( bWays ? ur( 6.0f ) : P ) ) );
					if ( o.bLine )
						Separator( rc );
					Body( true );
				}
				return h;
			}

			const float h = o.bSmall ? ur( s_View.f.small ) : ur( o.flRowH );
			if ( !o.bSmall && pnFlex )
				( *pnFlex )++;
			if ( !bDraw )
				return h;
			const ImRect rc( x, y, x + w, y + h );
			const peek::Row keep( WhereId( e.Id(), Where::List ), rc.Min, rc.Max, ImVec2( u( 8.0f ), u( 5.0f ) ) );
			const bool bKept = peek::Row::Held( WhereId( e.Id(), Where::List ) );
			Ground( e, rc, bKept );
			if ( o.bLine && !bKept )
				Separator( rc );
			const float cy = rc.GetCenter().y;
			At at;
			at.bFocus = HasFocus( e );
			at.bSmall = o.bSmall;
			at.flRoom = w / Scale();
			float xl = Control( &e, rc.Max.x - P, cy, at, bDead ) - u( 12.0f );
			if ( e.IsLaunchLocked() )
			{
				const float wT = W( TypeRole::Meta, "Launch option" ) + ur( 16.0f );
				const ImRect rcTag( xl - wT, std::round( cy ) - ur( 10.0f ), xl, std::round( cy ) + ur( 10.0f ) );
				Fill( rcTag, WithAlpha( Col( Role::Warn ), 0.16f ), 5.0f );
				DrawText( rcTag, TypeRole::Meta, Col( Role::WarnText ), "Launch option", TextAlign::Center );
				xl = rcTag.Min.x - u( 12.0f );
			}
			const std::string sBrief = o.bSlim || o.bSmall ? std::string() : e.BriefText();
			const bool bBrief = !sBrief.empty() && W( TypeRole::Brief, sBrief.c_str() ) <= xl - rc.Min.x - P;
			NameAt( e, &e, rc.Min.x + P, bBrief ? cy - u( 9.5f ) : cy, xl, TypeRole::Label, bDead );
			if ( bBrief )
				DrawText( ImRect( rc.Min.x + P, cy + u( 1.5f ), xl + 1.0f, cy + u( 19.5f ) ), TypeRole::Brief, bDead ? Dim( Col( Role::TextBody ), 0.60f ) : Col( Role::TextBody ), sBrief.c_str() );
			return h;
		}

		// ---- one card -------------------------------------------------------------------------------------
		struct Size { float flFixed = 0.0f; int nFlex = 0; float H( float flRow ) const { return flFixed + (float)nFlex * ur( flRow ); } };

		// The heading: a switch, something that folds, or only a name.
		float Heading( const Area &area, const CardView &c, const ImRect &rcCard, bool bDraw )
		{
			const Frame &f = s_View.f;
			if ( c.sName.empty() && !c.pHead )
				return ur( 8.0f );
			const std::string sText = c.pDecl && CompactMode() != 1 ? c.pDecl->CaptionText() : std::string();
			const bool bFold = c.pDecl && c.pDecl->CanFold() && !c.pHead;
			const float flM = !sText.empty() || c.pHead ? ur( 4.0f ) : 0.0f, h = ur( sText.empty() ? f.cap : f.cap + 12.0f );
			if ( !bDraw )
				return h + 2.0f * flM;
			const ImRect rc( rcCard.Min.x + ur( 8.0f ), rcCard.Min.y + flM, rcCard.Max.x - ur( 8.0f ), rcCard.Min.y + flM + h );
			const float cy = rc.GetCenter().y, P = ur( Pad() );
			float x1 = rc.Max.x - P;
			std::string sLine = sText;
			bool bDead = false;
			if ( c.pHead )
			{
				const std::string sWhy = c.pHead->DisabledReason();
				bDead = !sWhy.empty();
				if ( bDead && !area.MainIsOff() )
					sLine = sWhy;
				Ground( *c.pHead, rc );
				const ImRect rcS = SwitchRect( x1, cy, false );
				ImGui::PushID( c.pHead->Id().c_str() );
				if ( SwitchAt( "sw", rcS, AsBool( c.pHead->Binding().Get() ), false, bDead ) )
				{
					s_bKeyNav = false;
					Select( c.pHead );
					Toggle( c.pHead );
				}
				ImGui::PopID();
				x1 = rcS.Min.x - u( 12.0f );
			}
			else if ( bFold )
			{
				ImGui::PushID( c.sName.c_str() );
				const Hit hit = Press( "fold", rc );
				ImGui::PopID();
				const bool bSel = s_sSelectedFold == c.sName;
				Fill( rc, bSel ? Col( Role::Selection ) : Dim( Col( Role::Field1 ), kit::Hover( hit.id, hit.bHover ) ), 8.0f );
				if ( bSel )
				{
					kit::Ring( rc, u( 8.0f ), Col( Role::AccentBase ), u( 1.5f ) );
					s_bSelSeen = true;
					s_ySel0 = rc.Min.y;
					s_ySel1 = rc.Max.y;
				}
				kit::ChevronDown( ImVec2( x1 - u( 5.0f ), cy ), Col( Role::TextMeta ), -90.0f * ( 1.0f - kit::Glide( hit.id ^ 3u, FoldOpen( area, c ) ? 1.0f : 0.0f, tok::kDurRegion ) ) );
				if ( hit.bPressed )
				{
					Select( nullptr );
					ToggleFold( area, c );
				}
				x1 -= u( 22.0f );
			}
			else if ( !c.sCount.empty() )
			{
				DrawText( ImRect( rc.Min.x, rc.Min.y, x1, rc.Max.y ), TypeRole::Tag, Col( Role::TextBody ), c.sCount.c_str(), TextAlign::Right );
				x1 -= W( TypeRole::Tag, c.sCount.c_str() ) + u( 12.0f );
			}
			// "(Experimental)" is said more quietly.
			const std::string sName = c.sName.empty() && c.pHead ? c.pHead->Title() : c.sName;
			const size_t nExp = sName.find( " (Experimental)" );
			const std::string s1 = sName.substr( 0, nExp ), s2 = nExp == std::string::npos ? std::string() : "(Experimental)";
			const float y = sLine.empty() ? cy : cy - u( 9.5f ), x0 = rc.Min.x + P;
			const float wN = ImMin( W( TypeRole::Group, s1.c_str() ), x1 - x0 );
			DrawText( ImRect( x0, y - u( 14.0f ), x0 + wN + 1.0f, y + u( 14.0f ) ), TypeRole::Group, bDead ? Dim( Col( Role::TextPrimary ), 0.60f ) : Col( Role::TextPrimary ), s1.c_str() );
			float x = x0 + wN;
			if ( !s2.empty() )
			{
				x += MeasureText( TypeRole::Group, " " ).x;
				DrawText( ImRect( x, y - u( 14.0f ), x1, y + u( 15.0f ) ), TypeRole::Chip, Dim( Col( Role::TextBody ), bDead ? 0.60f : 1.0f ), s2.c_str() );
				x += W( TypeRole::Chip, s2.c_str() );
			}
			if ( c.pHead )
			{
				if ( HasMore( *c.pHead ) )
				{
					kit::ChevronRight( ImVec2( x + u( 12.5f ), y + u( 0.5f ) ), Dim( Col( Role::TextMeta ), bDead ? 0.60f : 1.0f ) );
					x += u( 16.0f );
				}
				MarkAt( *c.pHead, c.pHead, x + u( 5.0f ), y, bDead );
			}
			else
				// A card that is one setting of the same name carries its mark.
				for ( const Entry *p : c.rows )
					if ( p->Title() == c.sName && p->GetRowStyle() != RowStyle::Plain )
						MarkAt( *p, p, x + u( 5.0f ), y, false );
			if ( !sLine.empty() )
				DrawText( ImRect( x0, cy + u( 0.5f ), x1, cy + u( 18.5f ) ), TypeRole::Meta, Dim( Col( Role::TextBody ), bDead ? 0.60f : 1.0f ), sLine.c_str() );
			return h + 2.0f * flM;
		}

		// Draws the card with its top left at (x, y), or says how high it is.
		Size Card( const Area &area, const CardView &c, float x, float y, float w, float flRowH, bool bSlim, bool bDraw )
		{
			Size s;
			const float y0 = y, xr = x + ur( 8.0f ), wr = w - 2.0f * ur( 8.0f );
			y += Heading( area, c, ImRect( x, y, x + w, y ), bDraw );
			const bool bOpen = FoldOpen( area, c );
			const float hPic = c.pDecl && bOpen ? CardPictureAt( c.pDecl->Picture(), ImRect( x + ur( s_View.f.px ), y, x + w - ur( s_View.f.px ), y ), bDraw ) : 0.0f;
			std::vector<const Entry *> rows, grid;
			if ( bOpen )
				for ( const Entry *p : c.rows )
					if ( p->GetRowStyle() != RowStyle::Delay )
						( c.pDecl && c.pDecl->InGrid( p->Id() ) ? grid : rows ).push_back( p );
			y += hPic;
			if ( hPic > 0.0f )
				y += rows.empty() && grid.empty() ? ur( s_View.f.px - 2.0f ) : ur( 6.0f );
			bool bAny = hPic > 0.0f;

			const auto Params = [ & ]( const Entry &e )
			{
				if ( !s_View.f.bInline || !IsSelected( e ) )
					return;
				const std::vector<Ref> refs = SideRows( e );
				for ( size_t i = 0; i < refs.size(); i++ )
				{
					if ( bDraw )
					{
						const ImRect rc( xr + ur( 22.0f ), y, xr + wr, y + ur( flRowH ) );
						Separator( rc );
						At at;
						at.bFocus = s_bKeyNav && s_nInlineFocus == (int)i;
						at.bPlain = true;
						DrawRowLine( refs[ i ], rc, at );
						if ( at.bFocus )
						{
							s_ySel0 = rc.Min.y;
							s_ySel1 = rc.Max.y;
						}
					}
					else
						s.nFlex++;
					y += bDraw ? ur( flRowH ) : 0.0f;
				}
			};
			if ( c.pHead && bOpen )
				Params( *c.pHead );

			for ( const Entry *p : rows )
			{
				Opt o;
				o.flRowH = bDraw ? flRowH : 0.0f;
				o.bSlim = bSlim;
				o.bLine = bAny;
				o.bBare = p->Title() == c.sName;
				o.bRise = !bAny && !c.pHead && !c.sName.empty();
				if ( bDraw )
				{
					// A row that is new on a page one is already looking at fades in.
					const int nVtx = kit::Dl()->VtxBuffer.Size;
					const bool bLate = s_flAreaAt >= 0.0f && (float)ImGui::GetTime() - s_flAreaAt > 0.25f;
					const float a = ImSaturate( kit::GlideFrom( ImGui::GetID( p->Id().c_str() ) ^ 77u, bLate ? -0.25f : 1.0f, 1.0f, 0.20f, Motion::Fade ) );
					y += Row( *p, xr, y, wr, o, true, nullptr );
					if ( a < 1.0f )
						kit::FadeVertices( kit::Dl(), nVtx, a );
				}
				else
					y += Row( *p, xr, y, wr, o, false, &s.nFlex );
				Params( *p );
				bAny = true;
			}
			// Why rows are greyed, for the cards that say so (CardDecl::SaysWhy).
			if ( bOpen && !c.sReason.empty() )
			{
				y += ur( 2.0f );
				y += kit::Prose( ImVec2( xr + ur( Pad() ), y ), wr - 2.0f * ur( Pad() ), TypeRole::Meta, 18.0f, bDraw ? Col( Role::WarnText ) : 0, c.sReason.c_str() );
				y += ur( 6.0f );
			}
			if ( !grid.empty() )
			{
				// Three beside each other only where every name fits.
				float flNeed = 0.0f;
				for ( const Entry *p : grid )
					flNeed = ImMax( flNeed, W( TypeRole::Label, p->Title().c_str() ) + ( RowMark( *p ) != Mark::Nothing ? u( 27.0f ) : 0.0f ) + u( 12.0f + 42.0f ) + 2.0f * ur( Pad() ) );
				const int nCols = wr >= u( 500.0f ) && ( wr - 2.0f * ur( 4.0f ) ) / 3.0f >= flNeed ? 3 : 2;
				const float gw = std::floor( ( wr - (float)( nCols - 1 ) * ur( 4.0f ) ) / (float)nCols ), gh = ur( s_View.f.small );
				for ( size_t i = 0; bDraw && i < grid.size(); i++ )
				{
					Opt o;
					o.bSmall = true;
					o.bLine = bAny || (int)i >= nCols;
					Row( *grid[ i ], xr + (float)( (int)i % nCols ) * ( gw + ur( 4.0f ) ), y + (float)( (int)i / nCols ) * gh, gw, o, true, nullptr );
				}
				y += gh * std::ceil( (float)grid.size() / (float)nCols );
			}
			if ( !rows.empty() || !grid.empty() )
				y += ur( 8.0f );
			s.flFixed = y - y0;
			return s;
		}

		// Every column of cards: declared, or in order until half of the height is reached.
		std::vector<std::vector<CardView>> Split( const std::vector<CardView> &cards, int nCols )
		{
			std::vector<std::vector<CardView>> cols( (size_t)nCols );
			const bool bDeclared = std::any_of( cards.begin(), cards.end(), []( const CardView &c ) { return c.nColumn > 0; } );
			const auto U = []( const CardView &c )
			{
				float fl = 70.0f + 42.0f * (float)c.rows.size() + ( c.pDecl && c.pDecl->Picture() != CardPicture::Nothing ? 60.0f : 0.0f );
				for ( const Entry *p : c.rows )
					if ( p->GetKind() == Kind::Composite && p->GetCompositeKind() == CompositeKind::List )
						fl += 190.0f;
				return fl;
			};
			float flAll = 0.0f, fl = 0.0f;
			for ( const CardView &c : cards )
				flAll += U( c );
			for ( const CardView &c : cards )
			{
				const size_t n = nCols < 2 ? 0 : bDeclared ? ( c.nColumn > 0 ? 1 : 0 ) : fl + U( c ) * 0.5f < flAll * 0.5f || cols[ 0 ].empty() ? 0 : 1;
				cols[ n ].push_back( c );
				fl += U( c );
			}
			return cols;
		}

		struct Plan { float flRow = 0.0f, flH = 0.0f; bool bSlim = false, bFits = true; std::vector<Size> sizes; };

		// The highest rows with which the column fits.
		Plan PlanColumn( const Area &area, const std::vector<CardView> &cards, float w, float flRoom )
		{
			const Frame &f = s_View.f;
			Plan p;
			float flFixed = 0.0f;
			int nFlex = 0;
			for ( const CardView &c : cards )
			{
				p.sizes.push_back( Card( area, c, 0.0f, 0.0f, w, 0.0f, false, false ) );
				flFixed += p.sizes.back().flFixed + ( p.sizes.size() > 1 ? ur( f.gap ) : 0.0f );
				nFlex += p.sizes.back().nFlex;
			}
			const auto Fits = [ & ]( float flRow ) { p.flRow = flRow; p.flH = flFixed + (float)nFlex * ur( flRow ); return p.flH <= flRoom + 0.5f; };
			const int nMode = CompactMode();
			if ( nMode != 1 )
				for ( int i = 0; i < f.nRoomy; i++ )
					if ( Fits( f.roomy[ i ] ) )
						return p;
			if ( nMode == 2 )
			{
				p.bFits = Fits( f.roomy[ f.nRoomy - 1 ] );
				return p;
			}
			p.bSlim = true;
			if ( nMode == 1 && Fits( f.bCompact ? 38.0f : 44.0f ) )
				return p;
			for ( int i = 0; i < f.nTight; i++ )
				if ( Fits( f.tight[ i ] ) )
					return p;
			p.bFits = Fits( f.tight[ 1 ] );
			return p;
		}

		// A card that somebody just made taller, by a click or a key, comes into view: whole,
		// or if it is too high for that, with the line that was used at the top. A card that
		// grows by itself moves nothing.
		std::vector<std::pair<ImGuiID, float>> s_Heights;   // of the cards on the page, as they are going to be
		void RevealGrown( ImGuiID id, float y, float h, float flTop )
		{
			const auto it = std::find_if( s_Heights.begin(), s_Heights.end(), [ id ]( const auto &p ) { return p.first == id; } );
			if ( it == s_Heights.end() )
				return s_Heights.emplace_back( id, h ), void();
			const float flGrown = h - std::exchange( it->second, h );
			if ( flGrown <= u( 2.0f ) || (float)ImGui::GetTime() - s_flActAt > 0.3f )
				return;
			const float yUsed = ( s_bKeyNav ? s_ySel0 : ImGui::GetIO().MousePos.y ) - flTop;
			if ( yUsed < y - u( 2.0f ) || yUsed > y + h )
				return;
			const float yTop = h + u( 60.0f ) > s_Scroll.flView && yUsed > y + u( 60.0f ) ? yUsed - u( 16.0f ) : y;
			const float to = ImMin( yTop - u( 26.0f ), y + h - s_Scroll.flView + u( 34.0f ) );
			if ( to > s_Scroll.flGoal + 1.0f )
				s_Scroll.To( to );
		}

		void CardAt( const Area &area, const CardView &c, const Size &s, float x, float y, float w, float flTop, const Plan &p )
		{
			ImGui::PushID( c.sName.empty() && c.pHead ? c.pHead->Id().c_str() : c.sName.c_str() );
			const ImGuiID id = ImGui::GetID( "card" );
			RevealGrown( id, y, s.H( p.flRow ), flTop );
			// Cards glide to a new place and a new height.
			const float H = s.H( p.flRow ), h = std::round( H ) + kit::Glide( id, H, tok::kDurGlide ) - H;
			const kit::Slide slide( ImVec2( kit::Glide( id ^ 1u, x, tok::kDurGlide ) - x, kit::Glide( id ^ 2u, y, tok::kDurGlide ) - y ), h != std::round( H ) );
			x = std::round( x );
			y = std::round( y ) + flTop;
			const ImRect rc( x, y, x + w, y + h );
			Fill( rc, Col( Role::Card ), 12.0f );
			kit::Rim( rc, u( 12.0f ), Col( Role::Rim ) );
			const Entry *pOnly = c.Only();
			const Hit hit = Press( "one", rc, pOnly != nullptr );
			ImGui::PushClipRect( rc.Min, rc.Max, true );
			Card( area, c, x, y, w, p.flRow, p.bSlim, true );
			ImGui::PopClipRect();
			if ( hit.bPressed )
				Select( pOnly );
			ImGui::PopID();
		}

		// ---- text pages ---------------------------------------------------------------------------------------
		// A document as cards: one for every heading. It never changes while the program runs.
		struct Para { ContentKind eKind; std::string sLead, sText; float y = 0.0f, h = 0.0f; };
		struct Doc
		{
			std::string sArea;
			float w = 0.0f, flScale = 0.0f, flH = 0.0f;
			struct Part { std::vector<Para> paras; float y = 0.0f, h = 0.0f; };
			std::vector<Part> parts;
		} s_Doc;

		void LayOutDoc( const Area &area, float w )
		{
			const Frame &f = s_View.f;
			if ( s_Doc.sArea != area.Id() )
			{
				s_Doc = Doc{};
				s_Doc.sArea = area.Id();
				for ( const ContentLine &l : area.ContentLines() )
				{
					if ( s_Doc.parts.empty() || l.eKind == ContentKind::Heading )
						s_Doc.parts.emplace_back();
					auto &v = s_Doc.parts.back().paras;
					if ( l.eKind == ContentKind::BulletCont && !v.empty() )
						v.back().sText += " " + l.sText;
					else if ( !( l.eKind == ContentKind::Plain && l.sText.empty() && v.empty() ) )
						v.push_back( { l.eKind, l.sLead, l.sText } );
				}
				std::erase_if( s_Doc.parts, []( const Doc::Part &p ) { return p.paras.empty(); } );
			}
			if ( s_Doc.w == w && s_Doc.flScale == Scale() )
				return;
			s_Doc.w = w;
			s_Doc.flScale = Scale();
			const float flIn = w - 2.0f * ur( f.px );
			float y = 0.0f;
			for ( Doc::Part &p : s_Doc.parts )
			{
				p.y = y;
				float yy = ur( 14.0f );
				for ( Para &a : p.paras )
				{
					a.y = yy;
					switch ( a.eKind )
					{
						case ContentKind::Heading:    a.h = ur( 24.0f ); yy += a.h; break;
						case ContentKind::Subheading: a.y += ur( 10.0f ); a.h = ur( 18.0f ); yy = a.y + a.h + ur( 5.0f ); break;
						case ContentKind::Plain:      a.h = a.sText.empty() ? ur( 9.0f ) : kit::Prose( ImVec2( 0, 0 ), flIn, TypeRole::Meta, 18.0f, 0, a.sText.c_str() ); yy += a.h; break;
						default:                      a.h = LeadProse( ImVec2( 0, 0 ), flIn, a.sLead, a.sText, f.bCompact ? 20.0f : 22.0f, false ); yy += a.h + ur( 7.0f ); break;
					}
				}
				p.h = yy + ur( 10.0f );
				y += p.h + ur( f.gap );
			}
			s_Doc.flH = ImMax( 0.0f, y - ur( f.gap ) );
		}

		void DrawDoc( float x, float y, float w, const ImRect &rcView )
		{
			const Frame &f = s_View.f;
			for ( const Doc::Part &p : s_Doc.parts )
			{
				const ImRect rc( x, y + p.y, x + w, y + p.y + p.h );
				if ( rc.Max.y < rcView.Min.y || rc.Min.y > rcView.Max.y )
					continue;
				Fill( rc, Col( Role::Card ), 12.0f );
				kit::Rim( rc, u( 12.0f ), Col( Role::Rim ) );
				for ( const Para &a : p.paras )
				{
					const ImVec2 at( x + ur( f.px ), rc.Min.y + a.y );
					if ( at.y + a.h < rcView.Min.y || at.y > rcView.Max.y )
						continue;
					const ImRect r( at.x, at.y, rc.Max.x - ur( f.px ), at.y + a.h );
					switch ( a.eKind )
					{
						case ContentKind::Heading:    DrawText( r, TypeRole::Group, Col( Role::TextPrimary ), a.sText.c_str() ); break;
						case ContentKind::Subheading: DrawText( r, TypeRole::Section, Col( Role::TextBody ), a.sText.c_str() ); break;
						case ContentKind::Plain:      kit::Prose( at, r.GetWidth(), TypeRole::Meta, 18.0f, Col( Role::TextBody ), a.sText.c_str() ); break;
						default:                      LeadProse( at, r.GetWidth(), a.sLead, a.sText, f.bCompact ? 20.0f : 22.0f, true ); break;
					}
				}
			}
		}

		// ---- the Log: its lines, what of them is selected, and where the list stands ----
		struct LogView
		{
			uint64_t           ulVersion = ~0ull;
			LogSelection::Seqs shown;             // the numbers of the lines, ascending
			size_t             nScope = 9;        // letters of the longest source, within reason
			float              hR = 0.0f;         // a row, px
			bool               bFollow = true;    // it stood at its end when a hand last moved it
			bool               bDrag = false, bScrolls = false;
			float              flDragY = 0.0f;
			std::string        sSaid;             // "Copied ..."
			double             flSaidAt = -10.0;
			bool AtEnd() const { return s_Scroll.flGoal >= s_Scroll.Max() - 1.0f; }
		} s_Log;

		// Takes over new lines. What stood in view stays there, also when old lines drop out above it.
		const std::vector<ContentLine> &LogLines( const Area &area )
		{
			const std::vector<ContentLine> &lines = area.ContentLines();
			const uint64_t ul = area.Live().fnVersion ? area.Live().fnVersion() : 0;
			if ( ul == s_Log.ulVersion )
				return lines;
			s_Log.ulVersion = ul;
			const size_t nTop = s_Log.hR > 0.0f ? (size_t)( s_Scroll.flPos / s_Log.hR ) : 0;
			const uint64_t ulTop = nTop < s_Log.shown.size() ? s_Log.shown[ nTop ] : 0;
			s_Log.shown.clear();
			s_Log.nScope = 9;
			for ( const ContentLine &l : lines )
			{
				s_Log.shown.push_back( l.ulSeq );
				s_Log.nScope = ImMax( s_Log.nScope, ImMin( l.sScope.size(), (size_t)18 ) );
			}
			if ( ulTop )
			{
				const auto it = std::lower_bound( s_Log.shown.begin(), s_Log.shown.end(), ulTop );
				const float d = ( (float)( it - s_Log.shown.begin() ) - (float)nTop ) * s_Log.hR;
				s_Scroll.flPos += d;
				s_Scroll.flGoal += d;
			}
			if ( area.Live().fnHas )
				s_LogSel.Forget( area.Live().fnHas );
			return lines;
		}

		void CopySelected( const std::vector<ContentLine> &lines )
		{
			const size_t n = s_LogSel.sel.size() - s_LogSel.Hidden( s_Log.shown );
			if ( !n )
				return;
			controls::ClipboardWrite( LogCopyText( lines, &s_LogSel ) );
			LogCopied( n );
		}

		// The Log: what is shown above, the lines below in a card of their own that scrolls.
		void DrawLog( const Area &area, const ImRect &rcAll )
		{
			const Frame &f = s_View.f;
			const bool bNarrow = f.list < 760.0f;
			const float P = ur( f.px ), hC = ur( 30.0f ), g = ur( 10.0f );
			const ImRect rcTop( rcAll.Min.x, rcAll.Min.y, rcAll.Max.x, rcAll.Min.y + ur( 14.0f ) * 2.0f + hC * 2.0f + g );
			Fill( rcTop, Col( Role::Card ), 12.0f );
			kit::Rim( rcTop, u( 12.0f ), Col( Role::Rim ) );
			// The chips stand closer together where they would run into the switch.
			float flWide = 0.0f, flSaved = 0.0f;
			for ( size_t i = 0; i < area.EntryCount(); i++ )
				if ( const Entry &e = area.EntryAt( i ); e.GetKind() == Kind::Bank )
				{
					flWide += ChipsWidth( &e, kChipsApart ) + ur( 32.0f );
					flSaved += ChipsWidth( &e, kChipsApart ) - ChipsWidth( &e, 0.0f ) + ur( 14.0f );
				}
				else if ( e.GetKind() == Kind::Switch )
					flWide += W( TypeRole::Label, e.Title().c_str() ) + u( 14.0f + 46.0f );
				else if ( e.GetKind() == Kind::Action && !bNarrow )
					flWide += ur( ButtonWidth( e.Verb().c_str() ) ) + u( 14.0f );
			const bool bTight = flWide > rcTop.GetWidth() - 2.0f * P;
			const float flChips = bTight ? 0.0f : kChipsApart;
			// And where even that is too much, the switch and the shorter button change places.
			const bool bSwap = bNarrow && flWide - flSaved > rcTop.GetWidth() - 2.0f * P;
			const float cy1 = rcTop.Min.y + ur( 14.0f ) + hC * 0.5f, cy2 = cy1 + hC + g;
			float x = rcTop.Min.x + P, x1 = rcTop.Max.x - P, xb = x1;
			for ( size_t i = area.EntryCount(); i-- > 0; )
			{
				const Entry &e = area.EntryAt( i );
				At at;
				at.flRoom = f.list;
				at.bFocus = HasFocus( e );
				if ( e.GetKind() == Kind::Action )
				{
					const bool bBelow = bNarrow && !bSwap;
					float &xx = bBelow ? xb : x1;
					xx = Control( &e, xx, bBelow ? cy2 : cy1, at, false ) - u( 14.0f );
				}
				else if ( e.GetKind() == Kind::Switch )
				{
					float &xx = bSwap ? xb : x1;
					const float cy = bSwap ? cy2 : cy1, xl = Control( &e, xx, cy, at, false ), w = W( TypeRole::Label, e.Title().c_str() );
					DrawText( ImRect( xl - u( 14.0f ) - w - 1.0f, cy - hC, xl - u( 14.0f ) + 1.0f, cy + hC ), TypeRole::Label, Col( Role::TextBody ), e.Title().c_str(), TextAlign::Right );
					xx = xl - u( 28.0f ) - w;
				}
			}
			const std::vector<ContentLine> &lines = LogLines( area );
			// What is selected, beside the field.
			const size_t nSel = s_LogSel.sel.size(), nHidden = s_LogSel.Hidden( s_Log.shown );
			const bool bSaid = ImGui::GetTime() - s_Log.flSaidAt < 2.0;
			if ( nSel || bSaid )
			{
				if ( bSaid )
					kit::NoteMoving();   // until it goes
				if ( nSel )
				{
					const ImRect rc( xb - ur( ButtonWidth( "Copy" ) ), cy2 - hC * 0.5f, xb, cy2 + hC * 0.5f );
					if ( ButtonAt( "copysel", rc, "Copy", Look::Plain, nHidden == nSel ) )
						CopySelected( lines );
					xb = rc.Min.x - u( 14.0f );
				}
				std::string s = bSaid ? s_Log.sSaid : std::to_string( nSel ) + ( nSel == 1 ? " line selected" : " lines selected" ) + ( nHidden ? ", " + std::to_string( nHidden ) + " hidden and not copied" : "" );
				if ( !bSaid && xb - W( TypeRole::Control, s.c_str() ) - rcTop.Min.x - P < ur( 200.0f ) )
					s = std::to_string( nSel ) + " selected" + ( nHidden ? ", " + std::to_string( nHidden ) + " hidden" : "" );
				const float w = ImMin( W( TypeRole::Control, s.c_str() ), ImMax( 0.0f, xb - rcTop.Min.x - P - ur( 120.0f ) ) );
				const ImRect rc( xb - w - 1.0f, cy2 - hC * 0.5f, xb + 1.0f, cy2 + hC * 0.5f );
				DrawText( rc, TypeRole::Control, Col( Role::TextBody ), s.c_str(), TextAlign::Right );
				if ( bSaid && !g_bClipboardSyncEnabled.load( std::memory_order_relaxed ) && Over( rc ) )
					kit::Tip( "Clipboard sync", kClipboardOff );
				xb = rc.Min.x - u( 14.0f );
			}
			for ( size_t i = 0; i < area.EntryCount(); i++ )
			{
				const Entry &e = area.EntryAt( i );
				if ( e.GetKind() == Kind::Bank )
				{
					const float w = ChipsWidth( &e, flChips );
					At at;
					at.bFocus = HasFocus( e );
					at.flRoom = flChips;
					Control( &e, x + w, cy1, at, false );
					x += w + ur( bTight ? 18.0f : 32.0f );
				}
				else if ( e.GetKind() == Kind::Text )
				{
					const ImRect rc( rcTop.Min.x + P, cy2 - hC * 0.5f, xb, cy2 + hC * 0.5f );
					const std::string sWhere = WhereId( e.Id(), Where::List );
					std::string s = ValueToString( e.Binding().Get() );
					ImGui::PushID( e.Id().c_str() );
					if ( s_sEditing == sWhere )
					{
						bool bDone = false;
						if ( EditAt( "text", rc, &s, &bDone, TypeRole::Code, false ) )
							Commit( &e, Value{ s } );
						if ( bDone )
							EndTyping();
					}
					else
					{
						const Hit h = Press( "field", rc );
						Fill( rc, Black( 0.26f + 0.10f * kit::Hover( h.id, h.bHover ) ), 8.0f );
						DrawText( kit::Inset( rc, u( 12.0f ), 0.0f ), TypeRole::Code, Col( s.empty() ? Role::TextMeta : Role::TextPrimary ), s.empty() ? e.Title().c_str() : s.c_str() );
						if ( h.bPressed )
							StartTyping( sWhere );
					}
					ImGui::PopID();
				}
			}

			const ImRect rcList( rcAll.Min.x, rcTop.Max.y + ur( f.gap ), rcAll.Max.x, rcAll.Max.y - ur( f.bCompact ? 14.0f : 16.0f ) );
			Fill( rcList, Col( Role::Card ), 12.0f );
			kit::Rim( rcList, u( 12.0f ), Col( Role::Rim ) );
			const ImRect rcIn = kit::Inset( rcList, ur( 8.0f ), ur( 8.0f ) );
			const float hR = s_Log.hR = ur( f.bCompact ? 26.0f : 29.0f ), flAll = hR * (float)lines.size(), flView = rcIn.GetHeight();
			const ImGuiIO &io = ImGui::GetIO();
			const float flWas = s_Scroll.flPos;
			s_Scroll.Step( flView, flAll, Over( rcList ) );
			if ( io.MouseWheel != 0.0f && Over( rcList ) )
				s_Log.bFollow = s_Log.AtEnd();
			if ( std::exchange( s_bLogToEnd, false ) && !s_LogSel.Any() )
			{
				s_Log.bFollow = true;
				if ( area.FollowTail() )
					s_Scroll.Jump( s_Scroll.Max() );
				if ( s_flListTo >= 0.0f )   // back on the page: where it was read
				{
					s_Scroll.Jump( s_flListTo * Scale() );
					s_Log.bFollow = s_Log.AtEnd();
				}
			}
			s_flListTo = -1.0f;

			// The whole list is one thing to press: a drag goes on when its first line has scrolled away.
			ImGui::PushID( "log" );
			const Hit h = Press( "lines", rcIn );
			const bool bMouse = ImGui::IsMousePosValid();
			const auto LineAt = [ & ]( float y ) { return (int)std::floor( ( y - rcIn.Min.y + s_Scroll.Pos() ) / hR ); };
			if ( h.bPressed )
			{
				Select( nullptr );
				if ( const int n = LineAt( io.MousePos.y ); n >= 0 && n < (int)lines.size() )
				{
					s_Log.flSaidAt = -10.0;   // "Copied ..." was about the last selection
					s_LogSel.Press( s_Log.shown, s_Log.shown[ (size_t)n ], io.KeyCtrl, io.KeyShift );
					s_Scroll.flPos = s_Scroll.flGoal = s_Scroll.Pos();   // what was pressed does not glide away
					s_Log.bDrag = true;
					s_Log.flDragY = io.MousePos.y;
				}
				else if ( !io.KeyCtrl && !io.KeyShift )
					s_LogSel.Clear();   // the empty ground
			}
			s_Log.bDrag = s_Log.bDrag && h.bHeld;
			if ( s_Log.bDrag && !lines.empty() )
			{
				bool bMoved = !h.bPressed && ( io.MouseWheel != 0.0f || ( bMouse && io.MousePos.y != s_Log.flDragY ) );
				if ( bMouse )
					s_Log.flDragY = io.MousePos.y;
				// It starts a little inside: at the screen's edge there may be no room outside.
				const float y = s_Log.flDragY, e = hR * 0.4f;
				const float flOut = y < rcIn.Min.y + e ? y - rcIn.Min.y - e : y > rcIn.Max.y - e ? y - rcIn.Max.y + e : 0.0f;
				// A click on the last line is not a drag beyond it.
				const bool bAway = y < rcIn.Min.y || y >= rcIn.Max.y || s_LogSel.ulCursor != s_LogSel.ulAnchor;
				if ( flOut != 0.0f && !h.bPressed && ( s_Log.bScrolls || ( bMoved && bAway ) ) )
				{
					s_Log.bScrolls = true;
					const float at = s_Scroll.flPos;
					s_Scroll.Jump( at + std::copysign( LogDragSpeed( std::fabs( flOut ) / Scale() ) * hR * ImMin( io.DeltaTime, 0.05f ), flOut ) );
					s_Log.bFollow = s_Log.AtEnd();
					bMoved = true;
					kit::NoteMoving();   // the pointer may stand still
				}
				else if ( flOut == 0.0f )
					s_Log.bScrolls = false;
				if ( bMoved )
					s_LogSel.RangeTo( s_Log.shown, s_Log.shown[ (size_t)ImClamp( LineAt( ImClamp( y, rcIn.Min.y, rcIn.Max.y - 1.0f ) ), 0, (int)lines.size() - 1 ) ] );
			}
			else
				s_Log.bScrolls = false;

			// New lines come into view, unless one has scrolled up or is selecting.
			if ( s_Log.bFollow && area.FollowTail() && !s_LogSel.Any() && !s_Log.bDrag )
			{
				const float flEnd = s_Scroll.Max();
				s_Scroll.flGoal = flEnd;
				s_Scroll.flPos  = LogFollow( ImClamp( flWas, 0.0f, flEnd ), flEnd, flView, io.DeltaTime, MotionDuration( 1.0f, Motion::Move ) > 0.0f );
				if ( s_Scroll.flPos != flEnd )
					kit::NoteMoving();
			}
			s_flListAt = s_Log.bFollow ? -1.0f : s_Scroll.flGoal / Scale();
			ImGui::PushClipRect( rcIn.Min, rcIn.Max, true );
			kit::Slide slide( s_Log.bScrolls ? ImVec2( 0.0f, s_Scroll.Pos() - s_Scroll.flPos ) : s_Scroll.Rest() );
			const int n0 = ImMax( 0, (int)( s_Scroll.flPos / hR ) ), n1 = ImMin( (int)lines.size(), n0 + (int)( rcIn.GetHeight() / hR ) + 2 );
			const float wTime = W( TypeRole::Key, "00:00:00.000" ), wSev = W( TypeRole::Key, "error" ) + u( 3.0f ), wScope = W( TypeRole::Key, "0" ) * (float)s_Log.nScope + u( 4.0f );   // as wide as the longest source: all letters have one width
			const int nOver = h.bHover && !h.bHeld ? LineAt( io.MousePos.y ) : -1;
			for ( int i = n0; i < n1; i++ )
			{
				const ContentLine &l = lines[ (size_t)i ];
				const ImRect rc( rcIn.Min.x, rcIn.Min.y + (float)i * hR - s_Scroll.Pos(), rcIn.Max.x, rcIn.Min.y + (float)( i + 1 ) * hR - s_Scroll.Pos() );
				// Neighbours that are selected are one area, drawn once: no seams while it moves.
				const auto On = [ & ]( int n ) { return n >= 0 && n < (int)lines.size() && s_LogSel.Has( lines[ (size_t)n ].ulSeq ); };
				if ( On( i ) && ( i == n0 || !On( i - 1 ) ) )
				{
					int n = i + 1;
					while ( n <= n1 && On( n ) )
						n++;
					Fill( ImRect( rc.Min.x, rc.Min.y - ( On( i - 1 ) ? hR : 0.0f ), rc.Max.x, rc.Min.y + (float)( n - i ) * hR ), Col( Role::Selection ), 8.0f );
				}
				Fill( rc, Dim( Col( Role::Field1 ), kit::Hover( ImGui::GetID( (void *)(uintptr_t)l.ulSeq ), i == nOver ) ), 8.0f );
				float xx = rc.Min.x + ur( Pad() );
				const auto Cell = [ & ]( const char *psz, float w, ImU32 col )
				{
					DrawText( ImRect( xx, rc.Min.y, xx + w, rc.Max.y ), TypeRole::Key, col, psz );
					xx += w + u( 16.0f );
				};
				if ( l.ulTimeMs )
					Cell( LogClock( l.ulTimeMs ).c_str(), wTime, Col( Role::TextMeta ) );
				const int nSev = ImClamp( l.nSeverity, 0, 3 );
				Cell( LogSeverityName( nSev ), wSev, SeverityCol( nSev ) );
				Cell( l.sScope.c_str(), wScope, Col( Role::TextMeta ) );
				DrawText( ImRect( xx, rc.Min.y, rc.Max.x - ur( Pad() ), rc.Max.y ), TypeRole::Key, nSev ? SeverityCol( nSev ) : Col( Role::TextPrimary ), l.sText.c_str() );
			}
			slide.End();
			ImGui::PopID();
			ImGui::PopClipRect();
			if ( flAll > rcIn.GetHeight() + 1.0f )
			{
				if ( ScrollBar( s_Scroll, ImRect( rcList.Max.x - ur( 6.0f ), rcIn.Min.y, rcList.Max.x - ur( 2.0f ), rcIn.Max.y ), ImRect( rcList.Max.x - ur( 14.0f ), rcIn.Min.y, rcList.Max.x, rcIn.Max.y ) ) )
					s_Log.bFollow = s_Log.AtEnd();
			}
		}
	}

	void LogCopied( size_t n )
	{
		s_Log.sSaid = "Copied " + std::to_string( n ) + ( n == 1 ? " line" : " lines" ) + ( g_bClipboardSyncEnabled.load( std::memory_order_relaxed ) ? "" : ", but Clipboard sync is off" );
		s_Log.flSaidAt = ImGui::GetTime();
	}

	bool LogKeys()
	{
		const Area *pArea = SelectedArea();
		if ( !pArea || !pArea->Live().fnLines || s_sScrollArea != pArea->Id() )
			return false;
		const ImGuiIO &io = ImGui::GetIO();
		const std::vector<ContentLine> &lines = LogLines( *pArea );
		if ( io.KeyCtrl )
		{
			if ( Down( ImGuiKey_A ) )
			{
				Select( nullptr );
				s_LogSel.All( s_Log.shown );
				return true;
			}
			if ( Down( ImGuiKey_C ) && s_LogSel.Any() )
			{
				CopySelected( lines );
				return true;
			}
			return false;
		}
		if ( ImGui::IsAnyItemActive() || lines.empty() || s_Log.hR <= 0.0f )
			return false;
		const float hR = s_Log.hR;
		const long nView = std::max( 1l, (long)( s_Scroll.flView / hR ) - 1 ), nAll = (long)lines.size();
		long nBy = Down( ImGuiKey_PageUp, true ) ? -nView : Down( ImGuiKey_PageDown, true ) ? nView : Down( ImGuiKey_Home ) ? -nAll : Down( ImGuiKey_End ) ? nAll : 0;
		if ( !io.KeyShift )
		{
			if ( nBy )
			{
				s_Scroll.To( s_Scroll.flGoal + (float)nBy * hR );
				s_Log.bFollow = s_Log.AtEnd();
			}
			return nBy != 0;
		}
		// With a setting selected the arrows are its own.
		if ( !nBy && ( s_LogSel.Any() || !SelectedEntry() ) )
			nBy = Down( ImGuiKey_UpArrow, true ) ? -1 : Down( ImGuiKey_DownArrow, true ) ? 1 : 0;
		if ( !nBy )
			return false;
		Select( nullptr );
		// With nothing selected: from the lowest line that is whole in view.
		const long nLow = std::clamp( (long)( ( s_Scroll.flPos + s_Scroll.flView ) / hR ) - 1, 0l, nAll - 1 );
		const size_t n = s_LogSel.Extend( s_Log.shown, nBy, s_Log.shown[ (size_t)nLow ] );
		const float flGoal = s_Scroll.flGoal;
		s_Scroll.Reveal( (float)n * hR, (float)( n + 1 ) * hR, 0.0f );
		if ( s_Scroll.flGoal != flGoal )
			s_Log.bFollow = s_Log.AtEnd();
		return true;
	}

	ImU32 SeverityCol( int n ) { return Col( n == 3 ? Role::Danger : n == 2 ? Role::WarnText : n == 1 ? Role::TextMeta : Role::TextBody ); }

	float LeadProse( ImVec2 pos, float w, const std::string &sLead, const std::string &sText, float flLineH, bool bDraw )
	{
		const float flStep = ur( flLineH ), flSpace = MeasureText( TypeRole::Label, " " ).x;
		float x = 0.0f, y = 0.0f;
		const auto Words = [ & ]( const std::string &s, TypeRole eRole, ImU32 col )
		{
			for ( size_t p = 0; p < s.size(); )
			{
				const size_t q = ImMin( s.find( ' ', p ), s.size() );
				if ( q > p )
				{
					const std::string sWord = s.substr( p, q - p );
					const float ww = MeasureText( eRole, sWord.c_str() ).x;
					if ( x > 0.0f && x + ww > w )
					{
						x = 0.0f;
						y += flStep;
					}
					if ( bDraw )
						DrawText( ImRect( pos.x + x, pos.y + y, pos.x + x + ww + 2.0f, pos.y + y + flStep ), eRole, col, sWord.c_str() );
					x += ww + flSpace;
				}
				p = q + 1;
			}
		};
		Words( sLead, TypeRole::Value, Col( Role::TextPrimary ) );
		if ( !sLead.empty() )
			x += u( 4.0f );
		Words( sText, TypeRole::Label, Col( Role::TextBody ) );
		return y + flStep;
	}

	void DrawRowLine( const Ref &r, const ImRect &rc, const At &at )
	{
		const kit::Of of( WhereId( r.Id(), at.eWhere ) );
		const Entry *pRow = r.Row();
		const std::string sWhy = r.Reason();
		const bool bDead = !sWhy.empty();
		const float P = ur( at.eWhere == Where::Side ? 8.0f : Pad() ), cy = rc.GetCenter().y;
		const peek::Row keep( WhereId( r.Id(), at.eWhere ), rc.Min, rc.Max, ImVec2( u( 8.0f ), u( 5.0f ) ) );
		const bool bKept = peek::Row::Held( WhereId( r.Id(), at.eWhere ) );
		ImGui::PushID( r.Id().c_str() );
		const Hit h = Press( "line", rc );
		ImGui::PopID();
		if ( !bKept )
			Fill( rc, Dim( Col( Role::Field1 ), kit::Hover( h.id, Over( rc ) || DropOpenFor( r ) ) ), 8.0f );
		if ( at.bFocus )
			kit::Ring( rc, u( 8.0f ), Col( Role::AccentBase ), u( 1.5f ) );
		At a = at;
		a.bPlain = true;
		a.flRoom = rc.GetWidth() / Scale() - ( at.eWhere == Where::Side ? 16.0f : 0.0f );   // the column's own width
		const float xl = Control( r, rc.Max.x - P, cy, a, bDead ) - u( 12.0f );
		const float x = NameAt( pRow ? *pRow : *r.pE, r, rc.Min.x + P, cy, xl, at.eWhere == Where::Side ? TypeRole::SideLabel : TypeRole::Label, bDead );
		if ( ( h.bHover || Over( ImRect( rc.Min.x, rc.Min.y, x, rc.Max.y ) ) ) && ImGui::GetIO().MousePos.x < xl )
			kit::Tip( r.Title().c_str(), bDead ? sWhy.c_str() : r.Short().c_str(), 0.7f );
	}


	void DrawList( const Area &area )
	{
		const View &v = s_View;
		const Frame &f = v.f;
		float flRise = 0.0f;
		const float flAlpha = AreaFade( &flRise, 0.025f );
		const int nVtx = kit::Dl()->VtxBuffer.Size;
		const ImRect rcView = v.Rc( f.rail, f.top + f.head, f.list, f.view );
		if ( s_sScrollArea != area.Id() )
		{
			s_sScrollArea = area.Id();
			s_Scroll = kit::Scroll{};
			s_Heights.clear();
			s_Log = LogView{};
			s_bLogToEnd = true;
		}
		if ( ImGui::IsMouseReleased( 0 ) || ImGui::IsMouseClicked( 0 ) || s_bKeyAct )
			s_flActAt = (float)ImGui::GetTime();
		s_bKeyAct = false;
		ImGui::PushID( area.Id().c_str() );
		if ( area.HasContent() && area.AreRowsInInspector() )
		{
			{
				const kit::Slide rise( ImVec2( 0.0f, flRise ) );
				DrawLog( area, rcView );
			}
			ImGui::PopID();
			if ( flAlpha < 1.0f )
				kit::FadeVertices( kit::Dl(), nVtx, flAlpha );
			return;
		}

		std::vector<CardView> cards = area.Cards(), wide;
		std::erase_if( cards, [ & ]( const CardView &c )
		{
			if ( !c.pDecl || !c.pDecl->IsWide() )
				return false;
			wide.push_back( c );
			return true;
		} );

		const float w = rcView.GetWidth(), g = ur( f.gap ), flView = rcView.GetHeight();
		const Plan pw = PlanColumn( area, wide, w, 1e6f );
		const float flWide = wide.empty() ? 0.0f : pw.flH + g;
		const auto PlanAll = [ & ]( int nCols )
		{
			std::pair<std::vector<std::vector<CardView>>, std::vector<Plan>> r{ Split( cards, nCols ), {} };
			for ( const auto &col : r.first )
				r.second.push_back( PlanColumn( area, col, nCols < 2 ? w : std::floor( ( w - g ) * 0.5f ), flView - flWide ) );
			return r;
		};
		const bool bDoc = area.HasContent();
		int nCols = area.WantedColumns() == 2 && f.bTwo ? 2 : 1;
		auto plan = PlanAll( nCols );
		if ( nCols == 1 && f.bTwo && !bDoc && !plan.second[ 0 ].bFits )
			plan = PlanAll( nCols = 2 );
		if ( nCols == 2 && plan.first[ 1 ].empty() )
			plan = PlanAll( nCols = 1 );

		float flAll = 0.0f;
		for ( const Plan &p : plan.second )
			flAll = ImMax( flAll, p.flH );
		flAll += flWide;
		if ( bDoc )
		{
			LayOutDoc( area, w );
			flAll += g + s_Doc.flH;
		}
		const ImRect rcClip( rcView.Min.x, rcView.Min.y, rcView.Max.x, rcView.Max.y + ur( f.gut ) );
		s_Scroll.Step( flView, flAll, Over( rcClip ) );
		if ( const float to = std::exchange( s_flListTo, -1.0f ); to >= 0.0f )
			s_Scroll.Jump( std::round( to * Scale() ) );
		const float flTop = rcView.Min.y - s_Scroll.Pos();

		s_bSelSeen = false;
		ImGui::PushClipRect( ImVec2( rcClip.Min.x - 1.0f, rcClip.Min.y ), ImVec2( rcClip.Max.x + 1.0f, rcClip.Max.y ), true );
		kit::Slide slide( ImVec2( 0.0f, flRise + s_Scroll.Rest().y ) );
		float y = 0.0f;
		for ( size_t i = 0; i < wide.size(); i++ )
		{
			CardAt( area, wide[ i ], pw.sizes[ i ], rcView.Min.x, y, w, flTop, pw );
			y += pw.sizes[ i ].H( pw.flRow ) + g;
		}
		const float wc = nCols < 2 ? w : std::floor( ( w - g ) * 0.5f );
		for ( size_t n = 0; n < plan.first.size(); n++ )
		{
			float yy = flWide;
			const Plan &p = plan.second[ n ];
			for ( size_t i = 0; i < plan.first[ n ].size(); i++ )
			{
				CardAt( area, plan.first[ n ][ i ], p.sizes[ i ], rcView.Min.x + (float)n * ( w - wc ), yy, wc, flTop, p );
				yy += p.sizes[ i ].H( p.flRow ) + g;
			}
		}
		if ( bDoc )
			DrawDoc( rcView.Min.x, flTop + flAll - s_Doc.flH, w, rcClip );
		slide.End();
		ImGui::PopClipRect();
		ImGui::PopID();

		if ( s_bReveal && s_bSelSeen )
			s_Scroll.Reveal( s_ySel0 - flTop, s_ySel1 - flTop, u( 30.0f ) );
		s_bReveal = false;
		s_flListAt = s_Scroll.flGoal / Scale();

		if ( flAll > flView + 1.0f )
		{
			const float x = v.X( f.rail + f.list + ( f.gut - 4.0f ) * 0.5f );
			ScrollBar( s_Scroll, ImRect( x, rcView.Min.y, x + ur( 4.0f ), rcView.Max.y ), ImRect( rcView.Max.x, rcView.Min.y, rcView.Max.x + ur( f.gut ), rcView.Max.y ) );
		}
		if ( flAlpha < 1.0f )
			kit::FadeVertices( kit::Dl(), nVtx, flAlpha );
		kit::FadeEdges( rcClip, ImMin( s_Scroll.flPos, u( 22.0f ) ), ImClamp( s_Scroll.Max() - s_Scroll.flPos, 0.0f, u( 30.0f ) ) );
	}
}
