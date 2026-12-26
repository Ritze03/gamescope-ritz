// ShellSearch.cpp -- search over the menu, and the Launcher: the same list alone over the game.
#include "ShellState.h"

#include "Controls.h"
#include "Icons.h"
#include "Peek.h"

#include "Overlay/Palette.h"

#include <algorithm>
#include <cmath>

namespace gamescope::ui::shell
{
	namespace
	{
		float W( TypeRole e, const char *psz ) { return std::ceil( MeasureText( e, psz ).x ); }

		kit::Scroll s_Scroll;
		std::string s_sSeenQuery;
		int   s_nSeenSel = -1;
		bool  s_bWasOpen = false, s_bWasLauncher = false;
		double s_flAt = -9.0;                    // since it opened or closed
		std::vector<PaletteItem> s_Last;         // what is drawn while it goes

		const Area *AreaOf( const PaletteItem &it )
		{
			if ( const Area *p = Reg().FindArea( it.sId ) )
				return p;
			const Ref r = FindRef( it.sId );
			for ( size_t a = 0; r && a < Reg().AreaCount(); a++ )
				for ( size_t i = 0; i < Reg().AreaAt( a ).EntryCount(); i++ )
					if ( &Reg().AreaAt( a ).EntryAt( i ) == r.Row() )
						return &Reg().AreaAt( a );
			return nullptr;
		}

		// The name, with the part that was typed in the accent.
		void Name( const ImRect &rc, const std::string &s )
		{
			const std::string l = ToLowerAscii( s ), q = ToLowerAscii( s_sPaletteQuery );
			const size_t n = q.empty() ? std::string::npos : l.find( q );
			if ( n == std::string::npos || W( TypeRole::Bar, s.c_str() ) > rc.GetWidth() )
				return DrawText( rc, TypeRole::Bar, Col( Role::TextPrimary ), s.c_str() );
			float x = rc.Min.x;
			const auto Part = [ & ]( const std::string &p, Role e )
			{
				if ( p.empty() )
					return;
				DrawText( ImRect( x, rc.Min.y, rc.Max.x + 4.0f, rc.Max.y ), TypeRole::Bar, Col( e ), p.c_str() );
				x += MeasureText( TypeRole::Bar, p.c_str() ).x;
			};
			Part( s.substr( 0, n ), Role::TextPrimary );
			Part( s.substr( n, q.size() ), Role::AccentText );
			Part( s.substr( n + q.size() ), Role::TextPrimary );
		}

		void Row( const PaletteItem &it, int i, const ImRect &rc, bool bLauncher )
		{
			const kit::Of of( WhereId( it.sHiddenId.empty() ? it.sId : it.sHiddenId, Where::Search ) );
			ImGui::PushID( ( it.sId + "/" + it.sHiddenId ).c_str() );   // several hidden rows can lead to one place
			const bool bOn = i == s_nPaletteSel;
			const Hit h = Press( "hit", rc, s_bPaletteOpen );
			const ImVec2 d = ImGui::GetIO().MouseDelta;
			if ( h.bHover && ( d.x != 0.0f || d.y != 0.0f ) )
			{
				s_nPaletteSel = i;
				s_nSeenSel = i;   // the pointer does not scroll the list
			}
			Fill( rc, Dim( Col( Role::Selection ), kit::Glide( h.id ^ 7u, bOn ? 1.0f : 0.0f, tok::kDurState, Motion::Fade ) ), 9.0f );
			// A row that is not on its page right now shows its own value, but only its page changes it.
			const bool bHidden = !it.sHiddenId.empty();
			const Area *pArea = AreaOf( it );
			const Ref r = bHidden ? Ref( Reg().FindHiddenEntry( it.sHiddenId ) ) : FindRef( it.sId );
			float x = rc.Min.x + ur( 14.0f ), x1 = rc.Max.x - ur( 14.0f );
			const float cy = rc.GetCenter().y;
			if ( const Icon *pIcon = pArea ? IconFor( pArea->Id().c_str() ) : nullptr )
				glyph::RailIcon( *pIcon, ImVec2( x + u( 9.0f ), cy ), u( 18.0f ), Col( Role::TextBody ), pArea->State() == Area::OnOff::On ? Col( Role::AccentBase ) : 0 );
			x += ur( 30.0f );
			if ( r && !it.bReadOnly )
			{
				const peek::Row keep( WhereId( it.sId, Where::Search ), rc.Min, rc.Max, ImVec2( u( 8.0f ), u( 5.0f ) ) );
				At at;
				at.eWhere = Where::Search;
				at.bPlain = true;
				at.flRoom = 400.0f;
				x1 = Control( r, x1, cy, at, bHidden || !r.Reason().empty() ) - u( 12.0f );
			}
			else if ( r )
			{
				const std::string s = PaletteValueText( it.sId );
				const float w = ImMin( W( TypeRole::Fact, s.c_str() ), rc.GetWidth() * 0.45f );
				DrawText( ImRect( x1 - w - 1.0f, rc.Min.y, x1 + 1.0f, rc.Max.y ), TypeRole::Fact, Col( Role::TextBody ), s.c_str(), TextAlign::Right );
				x1 -= w + u( 12.0f );
			}
			else
			{
				kit::ChevronRight( ImVec2( x1 - u( 3.0f ), cy ), Col( Role::TextMeta ) );
				x1 -= u( 18.0f );
			}
			const float wN = ImMin( W( TypeRole::Bar, it.sLabel.c_str() ), ImMax( 0.0f, x1 - x ) );
			Name( ImRect( x, rc.Min.y, x + wN + 1.0f, rc.Max.y ), it.sLabel );
			x += wN + u( 12.0f );
			if ( pArea && x + u( 30.0f ) < x1 )
				DrawText( ImRect( x, rc.Min.y, x1, rc.Max.y ), TypeRole::Tag, Col( Role::TextMeta ), ( std::string( RailGroupName( RailGroupFor( *pArea ) ) ) + " / " + pArea->Title() ).c_str() );
			if ( h.bPressed )
			{
				if ( bLauncher && r && !bHidden && r.GetKind() == Kind::Switch )
					Toggle( r );
				else
					PaletteJump( it.sId );
			}
			ImGui::PopID();
		}
	}

	bool LauncherAlone() { return s_bLauncherOnly; }

	void DrawPaletteWindow( bool bLauncher, const std::vector<PaletteItem> &items )
	{
		const double flNow = ImGui::GetTime();
		if ( s_bPaletteOpen != s_bWasOpen )
		{
			s_flAt = flNow;
			s_bWasOpen = s_bPaletteOpen;
			if ( s_bPaletteOpen )
			{
				s_Scroll = kit::Scroll{};
				s_nSeenSel = 0;
				s_sSeenQuery.clear();
				s_bWasLauncher = bLauncher;
			}
		}
		if ( s_bPaletteOpen )
			s_Last = items;
		const bool bFull = GetAnimations() == Animations::Full;
		const float flDur = bFull ? s_bPaletteOpen ? tok::kDurPopIn : tok::kDurPopOut : MotionDuration( tok::kDurState, Motion::Fade );
		const float t = flDur > 0.0f ? ImSaturate( (float)( flNow - s_flAt ) / flDur ) : 1.0f;
		if ( !s_bPaletteOpen && ( t >= 1.0f || s_Last.empty() || s_bWasLauncher != bLauncher ) )
		{
			s_Last.clear();
			return;
		}
		if ( t < 1.0f )
			kit::NoteMoving();
		const float e = s_bPaletteOpen ? Ease( t ) : 1.0f - t * t, flAlpha = s_bPaletteOpen ? ImMin( 1.0f, Ease( t / 0.55f ) ) : 1.0f - t;

		const Frame &f = s_View.f;
		const bool c = f.bCompact;
		const ImVec2 vAll = ImGui::GetIO().DisplaySize;
		const float w = ur( bLauncher ? 680.0f : ImMin( ImClamp( f.list, 520.0f, 720.0f ), f.w - 16.0f ) );
		const float x = std::round( bLauncher ? ( vAll.x - w ) * 0.5f : s_View.X( ImMin( f.rail, f.w - w / Scale() - 8.0f ) ) );
		const float y = std::round( bLauncher ? vAll.y * 0.20f : s_View.Y( 6.0f ) );
		const float hQ = ur( c ? 54.0f : 62.0f ), hR = ur( c ? 36.0f : 40.0f ), hF = ur( c ? 40.0f : 44.0f );
		const int nMax = c ? 8 : 9, n = (int)s_Last.size();
		const float hL = n ? hR * (float)ImMin( n, nMax ) : ur( 48.0f );
		const ImRect rc( x, y, x + w, y + hQ + hL + ur( 8.0f ) + hF );

		ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( 0.0f, 0.0f ) );
		ImGui::PushStyleVar( ImGuiStyleVar_WindowBorderSize, 0.0f );
		// The menu steps back while the search lies over it; over the game alone nothing does.
		if ( !bLauncher )
		{
			const ImRect rcWin = s_View.Rc( 0.0f, 0.0f, f.w, f.h );
			ImGui::SetNextWindowPos( rcWin.Min );
			ImGui::SetNextWindowSize( rcWin.GetSize() );
			ImGui::Begin( "##e2searchveil", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings
				| ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing );
			Fill( rcWin, Black( 0.46f * flAlpha ), 16.0f );
			ImGui::End();
		}

		const float flOut = u( 90.0f );
		ImGui::SetNextWindowPos( ImVec2( rc.Min.x - flOut, rc.Min.y - flOut ) );
		ImGui::SetNextWindowSize( ImVec2( rc.GetWidth() + 2.0f * flOut, rc.GetHeight() + 2.0f * flOut ) );
		if ( s_bPaletteOpen && !DropOpen() )
			ImGui::SetNextWindowFocus();
		ImGui::Begin( "##e2search", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground
			| ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollWithMouse | ( s_bPaletteOpen ? 0 : ImGuiWindowFlags_NoInputs ) );
		const bool bInput = s_bInput;
		s_bInput = s_bPaletteOpen && !DropOpen();
		ImDrawList *pDl = kit::Dl();
		const int nVtx = pDl->VtxBuffer.Size;
		// It unrolls from its upper edge.
		const float flShift = t < 1.0f && bFull ? ( 1.0f - e ) * u( -8.0f ) : 0.0f;
		kit::Slide in( ImVec2( 0.0f, flShift ) );
		kit::Floating( pDl, rc, u( 14.0f ), bLauncher ? OverGame( Col( Role::Palette ) ) : Col( Role::Palette ), 24.0f, 70.0f, bLauncher ? OverGame( 0.50f ) : 0.50f );
		Press( "ground", rc );   // the dropdown and the menu below keep still

		// What was typed.
		{
			float xx = rc.Min.x + ur( 22.0f );
			const float cy = rc.Min.y + hQ * 0.5f;
			const char *pszCount = nullptr;
			const std::string sCount = s_sPaletteQuery.empty() ? std::to_string( n ) + " settings" : n >= 40 ? "best 40" : std::to_string( n ) + " found";
			pszCount = sCount.c_str();
			const float wC = W( TypeRole::Meta, pszCount );
			DrawText( ImRect( rc.Max.x - ur( 22.0f ) - wC - 1.0f, rc.Min.y, rc.Max.x - ur( 22.0f ) + 1.0f, rc.Min.y + hQ ), TypeRole::Meta, Col( Role::TextMeta ), pszCount, TextAlign::Right );
			const float flRoom = rc.Max.x - ur( 44.0f ) - wC - xx, wQ = MeasureText( TypeRole::Query, s_sPaletteQuery.c_str() ).x;
			// A long query shows its end.
			ImGui::PushClipRect( ImVec2( xx, rc.Min.y ), ImVec2( xx + flRoom, rc.Min.y + hQ ), true );
			const float xo = ImMin( 0.0f, flRoom - wQ - u( 6.0f ) );
			if ( s_bPaletteAll )
				Fill( ImRect( xx + xo, cy - u( 13.0f ), xx + xo + wQ, cy + u( 13.0f ) ), Accent( 0.35f ), 3.0f );
			kit::Text( pDl, ImVec2( xx + xo, kit::Baseline( cy, FontSizeOf( TypeRole::Query ) ) ), TypeRole::Query, FontSizeOf( TypeRole::Query ), Col( Role::TextPrimary ), s_sPaletteQuery.c_str() );
			xx += xo + wQ + u( s_sPaletteQuery.empty() ? 0.0f : 2.0f );
			const bool bLit = std::fmod( flNow - s_flPaletteCaretAt, 1.06 ) < 0.60;
			if ( bLit )
				Fill( ImRect( std::round( xx ), std::round( cy - u( 13.0f ) ), std::round( xx ) + ur( 2.0f ), std::round( cy + u( 13.0f ) ) ), Col( Role::AccentBase ) );
			kit::NoteMoving();
			if ( s_sPaletteQuery.empty() )
				DrawText( ImRect( xx + u( 10.0f ), rc.Min.y, xx + flRoom, rc.Min.y + hQ ), TypeRole::Query, Col( Role::TextMeta ), "Search settings" );
			ImGui::PopClipRect();
		}

		// The list.
		const ImRect rcL( rc.Min.x + ur( 8.0f ), rc.Min.y + hQ, rc.Max.x - ur( 8.0f ), rc.Min.y + hQ + hL );
		s_Scroll.Step( hL, hR * (float)n, s_bInput && ImGui::IsMouseHoveringRect( rcL.Min, rcL.Max ) );
		if ( s_sSeenQuery != s_sPaletteQuery )
		{
			s_sSeenQuery = s_sPaletteQuery;
			s_Scroll.Jump( 0.0f );
			s_nSeenSel = s_nPaletteSel;
		}
		else if ( s_nSeenSel != s_nPaletteSel )
		{
			s_nSeenSel = s_nPaletteSel;
			s_Scroll.Reveal( (float)s_nPaletteSel * hR, (float)( s_nPaletteSel + 1 ) * hR, 0.0f );
		}
		ImGui::PushClipRect( rcL.Min, rcL.Max, true );
		if ( !n )
			DrawText( kit::Inset( rcL, ur( 14.0f ), 0.0f ), TypeRole::Bar, Col( Role::TextBody ), "Nothing has this name. Try a part of a word." );
		kit::Slide lines( s_Scroll.Rest() );
		for ( int i = (int)( s_Scroll.flPos / hR ); i < n && (float)i * hR < s_Scroll.flPos + hL; i++ )
		{
			const float yy = rcL.Min.y + (float)i * hR - s_Scroll.Pos();
			Row( s_Last[ (size_t)i ], i, ImRect( rcL.Min.x, yy, rcL.Max.x, yy + hR ), bLauncher );
		}
		lines.End();
		ImGui::PopClipRect();
		if ( n > nMax )
		{
			const float hB = ImMax( u( 24.0f ), hL * hL / ( hR * (float)n ) ), yB = rcL.Min.y + s_Scroll.flPos / ImMax( 1.0f, s_Scroll.Max() ) * ( hL - hB );
			Fill( ImRect( rc.Max.x - ur( 6.0f ), yB, rc.Max.x - ur( 3.0f ), yB + hB ), White( 0.26f ), 1.5f );
		}

		// What the marked one is.
		{
			const ImRect rcF( rc.Min.x, rc.Max.y - hF, rc.Max.x, rc.Max.y );
			Fill( rcF, Black( 0.20f ), 14.0f, ImDrawFlags_RoundCornersBottom );
			float x1 = rcF.Max.x - ur( 22.0f );
			std::string sText;
			if ( s_nPaletteSel >= 0 && s_nPaletteSel < n )
			{
				const PaletteItem &it = s_Last[ (size_t)s_nPaletteSel ];
				if ( const Ref r = it.sHiddenId.empty() ? FindRef( it.sId ) : Ref( Reg().FindHiddenEntry( it.sHiddenId ) ) )
				{
					const std::string sKey = r.Key();
					sText = !r.Short().empty() ? r.Short() : !r.Help().empty() ? r.Help() : r.Title();
					const float wK = W( TypeRole::Key, sKey.c_str() );
					DrawText( ImRect( x1 - wK - 1.0f, rcF.Min.y, x1 + 1.0f, rcF.Max.y ), TypeRole::Key, Col( Role::TextMeta ), sKey.c_str(), TextAlign::Right );
					x1 -= wK + u( 18.0f );
				}
				else
					sText = "Opens this page";
			}
			DrawText( ImRect( rcF.Min.x + ur( 22.0f ), rcF.Min.y, x1, rcF.Max.y ), TypeRole::Meta, Col( Role::TextBody ), sText.c_str() );
		}

		in.End();
		if ( t < 1.0f )
		{
			if ( bFull )
			{
				const float flCut = rc.Min.y + rc.GetHeight() * e;
				for ( ImDrawCmd &cmd : pDl->CmdBuffer )
					if ( cmd.ClipRect.w > flCut + flShift )
						cmd.ClipRect.w = ImMax( cmd.ClipRect.y, flCut + flShift );
			}
			kit::FadeVertices( pDl, nVtx, flAlpha );
		}
		s_bInput = bInput;
		ImGui::End();
		ImGui::PopStyleVar( 2 );

		// A click beside it closes it.
		if ( s_bPaletteOpen && !DropOpen() && ClickBeside( rc, s_flAt ) )
			s_bPaletteOpen = false;
	}
}
