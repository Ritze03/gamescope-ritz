// ShellFrame.cpp -- what stands around the page: the top bar, the rail and the page's header.
#include "ShellState.h"

#include "Controls.h"
#include "Icons.h"

#include "Overlay/PanelChangelog.h"

#include "Config/ConfigManager.h"

#include <algorithm>
#include <cmath>

namespace gamescope::ui::shell
{
	namespace
	{
		float W( TypeRole e, const char *psz ) { return std::ceil( MeasureText( e, psz ).x ); }
		ImU32 Lerp2( Role a, Role b, float t ) { return kit::Mix( Col( a ), Col( b ), t ); }

		// The program's icon (icon.svg) without its tile: the frame in the accent colour.
		void ProgramIcon( ImVec2 p, float flPx )
		{
			const float k = flPx / 354.0f;
			const auto P = [ & ]( float x, float y ) { return ImVec2( p.x + ( x - 79.0f ) * k, p.y + ( y - 79.0f ) * k ); };
			ImDrawList *pDl = kit::Dl();
			pDl->PathRect( P( 120.0f, 160.0f ), P( 392.0f, 352.0f ), 40.0f * k );
			pDl->PathStroke( Col( Role::AccentBase ), ImDrawFlags_Closed, 32.0f * k );
			pDl->AddRectFilled( P( 192.0f, 212.0f ), P( 320.0f, 300.0f ), Col( Role::IconBlock ), 20.0f * k );
		}
	}

	float TagAt( float x, float cy, const std::string &sTag, bool bDraw )
	{
		std::string s = sTag;
		std::erase_if( s, []( char c ) { return c == '[' || c == ']'; } );
		if ( s.empty() )
			return 0.0f;
		const float w = W( TypeRole::Meta, s.c_str() ) + ur( 16.0f );
		const ImRect rc( x, std::round( cy ) - ur( 10.0f ), x + w, std::round( cy ) + ur( 10.0f ) );
		if ( bDraw )
		{
			Fill( rc, Accent( 0.18f ), 5.0f );
			DrawText( rc, TypeRole::Meta, Col( Role::AccentText ), s.c_str(), TextAlign::Center );
		}
		return w + u( 12.0f );
	}

	float AreaFade( float *pflRise, float flDelay )
	{
		*pflRise = 0.0f;
		if ( s_flAreaAt < 0.0f )
			return 1.0f;
		const float flDur = MotionDuration( 0.17f, Motion::Fade );
		const float t = flDur > 0.0f ? ImSaturate( ( (float)ImGui::GetTime() - s_flAreaAt - flDelay ) / flDur ) : 1.0f;
		if ( t >= 1.0f )
			return 1.0f;
		kit::NoteMoving();
		if ( GetAnimations() == Animations::Full )
			*pflRise = u( 6.0f ) * ( 1.0f - Ease( t ) );
		return Ease( t );
	}

	void DrawTopBar()
	{
		const View &v = s_View;
		const Frame &f = v.f;
		const bool c = f.bCompact, bMini = f.bIconRail;
		const float cy = v.Y( f.top * 0.5f );
		const auto Mid = [ & ]( float x0, float x1, float h ) { const float y = std::round( cy - u( h * 0.5f ) ); return ImRect( x0, y, x1, y + ur( h ) ); };

		// The name over the rail.
		{
			const float flIcon = ur( bMini || !c ? 28.0f : 26.0f ), x = v.X( bMini || c ? 14.0f : 20.0f ), flGap = ur( c ? 9.0f : 10.0f );
			const char *psz = "Gamescope-Ritz";
			const ImRect rc( x, v.Y( 0.0f ), x + flIcon + ( bMini ? 0.0f : flGap + W( TypeRole::Name, psz ) ), v.Y( f.top ) );
			const Hit h = Press( "brand", rc );
			ProgramIcon( ImVec2( x, std::round( cy - flIcon * 0.5f ) ), flIcon );
			if ( !bMini )
				DrawText( ImRect( x + flIcon + flGap, rc.Min.y, rc.Max.x + 2.0f, rc.Max.y ), TypeRole::Name, Col( Role::TextPrimary ), psz );
			if ( h.bHover )
				kit::Tip( psz, ( "Version " + PanelChangelog_Version() + ". Opens About." ).c_str(), 0.7f );
			if ( h.bPressed )
				GoTo( "system.changelog" );
		}

		const std::string sProfile = config::SessionProfile();
		const bool bGame = InGameProfile(), bWide = !f.bInline && f.rail + f.list + 2.0f * f.gut + f.side <= f.w + 1.0f;
		const float X1 = f.rail, X3 = bWide ? f.SideX() : X1 + ( bMini ? 160.0f : c ? 300.0f : 380.0f );
		const float flSearch = bWide ? f.list : X3 - X1 - 24.0f;
		{
			const ImRect rc = Mid( v.X( X1 ), v.X( X1 + flSearch ), c ? 32.0f : 36.0f );
			const Hit h = Press( "search", rc );
			Fill( rc, Lerp2( Role::Field1, Role::Field2, kit::Hover( h.id, h.bHover ) ), 9.0f );
			kit::Loupe( ImVec2( rc.Min.x + u( 14.0f + 7.5f ), cy ), Col( Role::TextBody ) );
			float x1 = rc.Max.x - u( 7.0f );
			if ( !bMini )
			{
				const float w = W( TypeRole::Key, "Ctrl F" ) + ur( 14.0f );
				const ImRect rcKey = Mid( x1 - w, x1, 22.0f );
				Fill( rcKey, White( 0.10f ), 5.0f );
				DrawText( rcKey, TypeRole::Key, Col( Role::TextBody ), "Ctrl F", TextAlign::Center );
				x1 = rcKey.Min.x - u( 11.0f );
			}
			DrawText( ImRect( rc.Min.x + u( 40.0f ), rc.Min.y, x1, rc.Max.y ), TypeRole::Bar, Col( Role::TextBody ), "Search settings" );
			if ( h.bPressed )
				OpenPalette();
		}

		// Delay, profile, close. When it gets narrow: first the word Profile goes, then Added delay, then the delay.
		const float flRight = v.X( f.w - f.gut ), flClose = ur( 32.0f );
		const float flRoom = flRight - flClose - v.X( X3 );
		const float wP = W( TypeRole::BarStrong, sProfile.c_str() ) + u( 24.0f + ( bGame ? 58.0f : 0.0f ) );
		const float w1 = W( TypeRole::Bar, "Profile" ) + u( 8.0f );
		const float xD = v.X( X3 - ( bWide ? 0.0f : 10.0f ) );
		const auto Delay = [ & ]( bool bWord, bool bDraw ) { return DelayHeaderAt( Mid( xD, flRight - flClose - wP, 32.0f ), bWord, bDraw ); };
		const float wD = Delay( false, false ), wDW = Delay( true, false );
		if ( wD > 0.0f && flRoom > wP + wD + u( 4.0f ) )
		{
			const bool bWord = flRoom > wP + wDW + u( 4.0f );
			const ImRect rc = Mid( xD, xD + ( bWord ? wDW : wD ), 32.0f );
			const Hit h = Press( "delay", rc );
			Fill( rc, Dim( Col( Role::Field2 ), kit::Hover( h.id, h.bHover ) ), 8.0f );
			Delay( bWord, true );
			if ( h.bPressed )
				GoTo( "diagnostics.delay_profiler" );
		}
		{
			const ImRect rc = Mid( flRight - flClose, flRight, 32.0f );
			const Hit h = Press( "close", rc );
			Fill( rc, Dim( Col( Role::Field2 ), kit::Hover( h.id, h.bHover ) ), 8.0f );
			kit::Cross( rc.GetCenter(), Col( Role::TextBody ) );
			if ( h.bPressed )
				CloseShell();

			const bool bWord = flRoom > wP + wDW + w1 + u( 14.0f );
			const float flName = W( TypeRole::BarStrong, sProfile.c_str() ), flTag = bGame ? TagAt( 0.0f, 0.0f, "Game", false ) - u( 4.0f ) : 0.0f;
			const float x1 = rc.Min.x - u( 2.0f ), x0 = ImMax( x1 - u( 20.0f ) - ( bWord ? w1 : 0.0f ) - flName - flTag, v.X( X1 + flSearch ) + u( 8.0f ) );
			const ImRect rcP = Mid( x0, x1, 32.0f );
			const Hit hp = Press( "profile", rcP );
			// The right button opens the list of the Profiles page here, on any page.
			const Ref list = FindRef( "profiles.list" );
			if ( list && hp.bHover && ImGui::IsMouseClicked( ImGuiMouseButton_Right ) )
				OpenDrop( list, Where::List );
			const bool bList = list && DropOpenFor( list );
			if ( bList )
				HangDrop( rcP );
			else if ( hp.bHover )
				kit::Tip( ( "Profile " + sProfile ).c_str(), "Right click to switch. A click opens the Profiles page.", 0.5f );
			Fill( rcP, Dim( Col( Role::Field2 ), kit::Hover( hp.id, hp.bHover || bList ) ), 8.0f );
			float x = rcP.Min.x + u( 10.0f );
			if ( bWord )
			{
				DrawText( ImRect( x, rcP.Min.y, rcP.Max.x, rcP.Max.y ), TypeRole::Bar, Col( Role::TextBody ), "Profile" );
				x += w1;
			}
			DrawText( ImRect( x, rcP.Min.y, rcP.Max.x - u( 9.0f ) - flTag, rcP.Max.y ), TypeRole::BarStrong, Col( Role::TextPrimary ), sProfile.c_str() );
			if ( bGame )
				TagAt( rcP.Max.x - u( 10.0f ) - flTag + u( 8.0f ), cy, "Game" );
			if ( hp.bPressed )
				GoTo( "setup.profiles" );
		}
	}

	// ---- the rail ---------------------------------------------------------------------------------
	namespace
	{
		kit::Scroll s_RailScroll;
		std::string s_sRailShown;             // the area the rail was scrolled to
		RailGroup   s_eRailShow = RailGroup::Nothing;   // a category that was just opened
	}

	void DrawRail()
	{
		const View &v = s_View;
		const Frame &f = v.f;
		const bool c = f.bCompact, bMini = f.bIconRail;
		const float p = c ? 8.0f : 12.0f, ip = bMini ? 11.0f : c ? 10.0f : 12.0f, ic = c ? 18.0f : 20.0f, gp = c ? 12.0f : 14.0f;
		const float flIn = bMini ? 0.0f : ip + ( c ? 14.0f : 16.0f ) - ( c ? 9.0f : 11.0f ), flBoxPad = bMini ? ip : c ? 9.0f : 11.0f, ga = c ? 10.0f : 12.0f;
		const ImRect rcAll( v.X( 0.0f ), v.Y( f.top ), v.X( f.rail ), v.Y( f.h ) );
		const Area *pOpen = SelectedArea();

		struct Cat { RailGroup e; std::vector<const Area *> areas; };
		std::vector<Cat> cats;
		for ( const Area *pArea : Reg().RailAreas() )
		{
			const RailGroup e = RailGroupFor( *pArea );
			if ( cats.empty() || cats.back().e != e )
				cats.push_back( { e, {} } );
			cats.back().areas.push_back( pArea );
		}

		// Not rounded: the fractions of many rows add up. Each row lies on whole pixels by itself.
		const float hG = u( f.group ), hA = u( f.area ), flFoot = u( c ? 6.0f : 10.0f );
		const auto R = [ & ]( float x0, float y0, float x1, float y1 ) { return ImRect( x0, std::round( y0 ), x1, std::round( y1 ) ); };
		const auto SubsH = [ & ]( const Cat &g ) { return GroupOpen( g.e ) ? (float)g.areas.size() * hA + flFoot : 0.0f; };

		// Where everything ends up, so that scrolling goes to the right place at once.
		float flGoal = 0.0f, ySel0 = -1.0f, ySel1 = 0.0f, yCat0 = -1.0f, yCat1 = 0.0f;
		for ( const Cat &g : cats )
		{
			for ( size_t i = 0; i < g.areas.size(); i++ )
				if ( g.areas[ i ] == pOpen )
				{
					ySel0 = GroupOpen( g.e ) ? flGoal + hG + (float)i * hA : flGoal;
					ySel1 = ySel0 + ( GroupOpen( g.e ) ? hA : hG );
				}
			if ( g.e == s_eRailShow )
			{
				yCat0 = flGoal;
				yCat1 = flGoal + hG + SubsH( g );
			}
			flGoal += hG + SubsH( g );
		}
		const bool bOver = s_bInput && ImGui::IsWindowHovered( ImGuiHoveredFlags_AllowWhenBlockedByActiveItem ) && rcAll.Contains( ImGui::GetIO().MousePos );
		s_RailScroll.Step( rcAll.GetHeight(), flGoal, bOver );
		if ( pOpen && s_sRailShown != pOpen->Id() && ySel0 >= 0.0f )
		{
			s_sRailShown = pOpen->Id();
			s_RailScroll.Reveal( ySel0, ySel1, u( 26.0f ) );
		}
		if ( s_eRailShow != RailGroup::Nothing && yCat0 >= 0.0f )
			s_RailScroll.Reveal( yCat0, yCat1, u( 26.0f ) );
		s_eRailShow = RailGroup::Nothing;

		ImGui::PushClipRect( rcAll.Min, rcAll.Max, true );
		ImGui::PushID( "rail" );
		// Laid out where everything ends; flOff: what is still missing while categories above open or close.
		float y = rcAll.Min.y - s_RailScroll.Pos(), flOff = s_RailScroll.Rest().y;
		for ( const Cat &g : cats )
		{
			const bool bOpenG = GroupOpen( g.e );
			const char *pszName = RailGroupName( g.e );
			int nAt = -1, nLit = 0;
			for ( size_t i = 0; i < g.areas.size(); i++ )
			{
				if ( g.areas[ i ] == pOpen )
					nAt = (int)i;
				nLit += g.areas[ i ]->State() == Area::OnOff::On;
			}
			ImGui::PushID( (int)g.e );
			{
				const kit::Slide slide( ImVec2( 0.0f, flOff ) );
				const ImRect rc = R( v.X( p ), y, v.X( f.rail - p ), y + hG );
				const Hit h = Press( "cat", rc );
				const float hv = kit::Hover( h.id, h.bHover ), t = kit::Glide( h.id ^ 9u, !bOpenG && nAt >= 0 ? 1.0f : 0.0f, tok::kDurState, Motion::Fade );
				Fill( rc, kit::Mix( Dim( Col( Role::Field1 ), hv ), Col( Role::SelectionRail ), t ), 9.0f );
				if ( const Icon *pIcon = IconForRailGroup( g.e ) )
					glyph::RailIcon( *pIcon, ImVec2( rc.Min.x + u( ip + ic * 0.5f ), rc.GetCenter().y ), u( ic ), Col( Role::TextPrimary ), !bOpenG && nLit ? Col( Role::AccentBase ) : 0 );
				if ( bMini )
				{
					if ( h.bHover )
						kit::Tip( pszName );
				}
				else
				{
					DrawText( ImRect( rc.Min.x + u( ip + ic + gp ), rc.Min.y, rc.Max.x - u( ip + 14.0f ), rc.Max.y ), TypeRole::RailGroup, Col( Role::TextPrimary ), pszName );
					kit::ChevronDown( ImVec2( rc.Max.x - u( ip + 7.0f ), rc.GetCenter().y ), kit::Mix( Col( Role::TextMeta ), Col( Role::TextPrimary ), t ),
						-90.0f * ( 1.0f - kit::Glide( h.id ^ 11u, bOpenG ? 1.0f : 0.0f, tok::kDurGlide ) ) );
				}
				if ( h.bPressed )
				{
					ToggleGroup( g.e );
					if ( GroupOpen( g.e ) )
						s_eRailShow = g.e;
				}
			}
			y += hG;

			const ImGuiID idH = ImGui::GetID( "open" );
			const float flH = kit::Glide( idH, SubsH( g ), tok::kDurGlide );
			const float flIn1 = kit::Glide( idH ^ 5u, bOpenG ? 1.0f : 0.0f, tok::kDurGlide, Motion::Fade );
			if ( flH >= 0.5f )
			{
				const bool bGrows = flH != SubsH( g );
				const kit::Slide slide( ImVec2( 0.0f, flOff ), bGrows );
				ImRect rcSubs = R( v.X( p ), y, v.X( f.rail - p ), y + flH );
				if ( bGrows )
					rcSubs.Max.y = y + flH;
				ImGui::PushClipRect( rcSubs.Min, rcSubs.Max, true );
				const int nVtx = kit::Dl()->VtxBuffer.Size;
				if ( bMini )
					Fill( R( rcSubs.Min.x, y, rcSubs.Max.x, y + (float)g.areas.size() * hA ), Col( Role::Field1 ), 9.0f );
				const float x0 = v.X( p + flIn );
				if ( nAt >= 0 )
				{
					const float yy = y + (float)nAt * hA;
					ImRect rcHl = R( x0, yy, rcSubs.Max.x, yy + hA );
					rcHl.TranslateY( kit::Glide( idH ^ 3u, (float)nAt * hA, tok::kDurGlide ) - (float)nAt * hA );
					Fill( rcHl, Col( Role::SelectionRail ), 9.0f );
					if ( s_eFocusRegion == Region::Rail && s_bKeyNav )
						kit::Ring( rcHl, u( 9.0f ), Col( Role::AccentBase ), u( 1.5f ) );
				}
				for ( size_t i = 0; i < g.areas.size(); i++ )
				{
					const Area &a = *g.areas[ i ];
					const bool bOn = (int)i == nAt;
					const ImRect rc = R( x0, y + (float)i * hA, rcSubs.Max.x, y + (float)( i + 1 ) * hA );
					ImGui::PushID( (int)i );
					const Hit h = Press( "area", rc );
					ImGui::PopID();
					const float hv = kit::Hover( h.id, h.bHover && !bOn ), t = kit::Glide( h.id ^ 13u, bOn ? 1.0f : 0.0f, tok::kDurState, Motion::Fade );
					Fill( rc, Dim( Col( Role::Field1 ), hv ), 9.0f );
					const ImU32 col = Lerp2( Role::TextBody, Role::TextPrimary, ImMax( hv, t ) );
					const ImVec2 vIcon( rc.Min.x + u( flBoxPad + ic * 0.5f ), rc.GetCenter().y );
					if ( const Icon *pIcon = IconFor( a.Id().c_str() ) )
						glyph::RailIcon( *pIcon, vIcon, u( ic ), col, a.State() == Area::OnOff::On ? Col( Role::AccentBase ) : 0 );
					else
						DrawText( ImRect( vIcon.x - u( ic ), rc.Min.y, vIcon.x + u( ic ), rc.Max.y ), TypeRole::AreaOpen, col, a.Title().substr( 0, 1 ).c_str(), TextAlign::Center );
					if ( a.Warns() )
						glyph::WarnDot( ImVec2( vIcon.x + u( ic * 0.5f ), vIcon.y - u( ic * 0.5f - 1.0f ) ), u( 6.0f ) );
					if ( bMini )
					{
						if ( h.bHover )
							kit::Tip( a.Title().c_str() );
					}
					else
					{
						const TypeRole eRole = bOn ? TypeRole::AreaOpen : TypeRole::Area;
						const float x = rc.Min.x + u( flBoxPad + ic + ga ), flName = W( TypeRole::AreaOpen, a.Title().c_str() );
						const std::string sTag = a.TagText();
						const float flTag = sTag.empty() ? 0.0f : W( TypeRole::Tag, sTag.c_str() );
						const bool bTag = flTag > 0.0f && x + flName + u( 10.0f ) + flTag + u( ip ) < rc.Max.x;
						DrawText( ImRect( x, rc.Min.y, rc.Max.x - u( ip ) - ( bTag ? flTag + u( 6.0f ) : 0.0f ) + 1.0f, rc.Max.y ), eRole, col, a.Title().c_str() );
						if ( bTag )
							DrawText( ImRect( rc.Max.x - u( ip ) - flTag - 1.0f, rc.Min.y, rc.Max.x - u( ip ) + 1.0f, rc.Max.y ), TypeRole::Tag, bOn ? Col( Role::TextPrimary ) : Col( Role::TextBody ), sTag.c_str(), TextAlign::Right );
					}
					if ( h.bPressed )
						GoTo( a.Id() );
				}
				if ( flIn1 < 1.0f )
					kit::FadeVertices( kit::Dl(), nVtx, flIn1 );
				ImGui::PopClipRect();
			}
			y += SubsH( g );
			flOff += flH - SubsH( g );
			ImGui::PopID();
		}
		ImGui::PopID();
		ImGui::PopClipRect();
		kit::FadeEdges( rcAll, ImMin( s_RailScroll.flPos, u( 22.0f ) ), ImClamp( flGoal - rcAll.GetHeight() - s_RailScroll.flPos, 0.0f, u( 22.0f ) ) );
	}

	// ---- the page's name -----------------------------------------------------------------------------
	void DrawHeader( const Area &area )
	{
		const View &v = s_View;
		const Frame &f = v.f;
		const bool c = f.bCompact;
		float flRise = 0.0f;
		const float flAlpha = AreaFade( &flRise, 0.0f );
		const int nVtx = kit::Dl()->VtxBuffer.Size;
		const ImRect rc( v.X( f.rail + f.px ), v.Y( f.top ), v.X( f.rail + f.list - f.px ), v.Y( f.top + f.head - ( c ? 6.0f : 8.0f ) ) );
		kit::Slide rise( ImVec2( 0.0f, flRise ) );
		const float cy = rc.GetCenter().y;
		float x1 = rc.Max.x;
		if ( const Entry *pMain = area.MainEntry() )
		{
			const std::string sWhy = pMain->DisabledReason();
			const ImRect rcS = SwitchRect( x1, cy, true );
			ImGui::PushID( pMain->Id().c_str() );
			const bool bPressed = SwitchAt( "main", rcS, AsBool( pMain->Binding().Get() ), true, !sWhy.empty() );
			ImGui::PopID();
			if ( !sWhy.empty() && s_bInput && ImGui::IsMouseHoveringRect( rcS.Min, rcS.Max ) )
				kit::Tip( pMain->Title().c_str(), sWhy.c_str(), 0.4f );
			if ( bPressed )
				Toggle( pMain );
			x1 = rcS.Min.x - u( 18.0f );
		}
		if ( const size_t n = ChangedOn( area ).size() )
		{
			const std::string s = std::to_string( n ) + ( InGameProfile() ? " for this game" : " changed" );
			const float w = W( TypeRole::Control, s.c_str() );
			DrawText( ImRect( x1 - w - 1.0f, rc.Min.y, x1 + 1.0f, rc.Max.y ), TypeRole::Control, Col( Role::TextBody ), s.c_str(), TextAlign::Right );
			x1 -= w + u( 16.0f );
		}
		const std::string sLine = area.SummaryText();
		const float h1 = u( c ? 26.0f : 35.0f ), h2 = u( c ? 19.0f : 22.0f ), y = std::round( cy - ( h1 + h2 ) * 0.5f );
		DrawText( ImRect( rc.Min.x - u( ( c ? 23.0f : 28.0f ) * 0.045f ), y, x1, y + h1 ), TypeRole::Display, Col( Role::TextPrimary ), area.Title().c_str() );
		DrawText( ImRect( rc.Min.x, y + h1, x1, y + h1 + h2 ), TypeRole::Sentence, Col( Role::TextBody ), sLine.c_str() );
		rise.End();
		if ( flAlpha < 1.0f )
			kit::FadeVertices( kit::Dl(), nVtx, flAlpha );
	}

	void ForgetFrame()
	{
		s_sRailShown.clear();
		s_flAreaAt = s_flEntryAt = -1.0f;
	}
}
