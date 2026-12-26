// ShellSide.cpp -- the right column: the picture, and below it what the selected setting is, its
// options and values. With nothing selected: what the picture shows and what was changed on this page.
#include "ShellState.h"

#include "Controls.h"
#include "Peek.h"

#include "Overlay/LiveView.h"
#include "Overlay/Palette.h"
#include "Overlay/Pane.h"

#include "Clipboard/ClipboardSync.h"
#include "Config/ConfigManager.h"
#include "main.hpp"

#include <algorithm>
#include <cmath>

namespace gamescope::ui::shell
{
	namespace
	{
		// One bar per sample, the newest at the right edge; with fixed slots it fills from the left.
		void Graph( const ImRect &rc, const SampleWindow &win )
		{
			Fill( rc, Black( 0.24f ), 8.0f );
			if ( !win.pflSamples || !win.nCount || win.flCeiling <= 0.0f )
				return;
			const ImRect r = kit::Inset( rc, u( 6.0f ), u( 6.0f ) );
			const int nSlots = win.nAxisSlots ? (int)win.nAxisSlots : ImMax( 1, (int)( r.GetWidth() / u( 3.0f ) ) );
			const int n = ImMin( (int)win.nCount, nSlots );
			const float flPitch = r.GetWidth() / (float)nSlots, x0 = win.nAxisSlots ? r.Min.x : r.Max.x - flPitch * (float)n;
			for ( int i = 0; i < n; i++ )
			{
				const float v = win.pflSamples[ win.nCount - (size_t)n + (size_t)i ], h = ImSaturate( v / win.flCeiling ) * r.GetHeight();
				// Its height exactly, its sides on whole pixels.
				kit::Box( kit::Dl(), ImVec2( kit::Whole( x0 + flPitch * (float)i ), r.Max.y - h ), ImVec2( kit::Whole( x0 + flPitch * (float)( i + 1 ) - ImMin( 1.0f, flPitch * 0.3f ) ), r.Max.y ),
					win.flOutlier > 0.0f && v >= win.flOutlier ? Col( Role::Warn ) : Col( Role::AccentBase ), 0.0f, 0, 1.0f );
			}
		}

		kit::Scroll s_Scroll;
		std::string s_sShown;            // the setting and page the column was scrolled for
		float s_flContent = 0.0f;        // last frame's height

		float W( TypeRole e, const char *psz ) { return std::ceil( MeasureText( e, psz ).x ); }

		// What each picture is, for the text at rest.
		struct Caption { PictureKind e; const char *pszTitle, *pszText; };
		constexpr Caption kCaptions[] = {
			{ PictureKind::Pace, "Even pictures", "A limit gives every picture the same time, and the graphics card a rest." },
			{ PictureKind::FrameTiming, "Even pictures", "When the game's pictures meet the refreshes of the screen." },
			{ PictureKind::Rate, "Even pictures", "When the game's pictures meet the refreshes of the screen." },
			{ PictureKind::Scaling, "The game on your screen", "Drawn to scale." },
			{ PictureKind::Pixels, "The game on your screen", "How its pixels are enlarged." },
			{ PictureKind::HdrCurve, "Brightness", "What the game sends, and what the screen makes of it." },
			{ PictureKind::FrameGen, "What you see", "Tinted pictures are made in between." },
			{ PictureKind::MotionBlur, "One shown picture", "Several moments mixed, like a shutter that stays open." },
			{ PictureKind::LiveCompare, "Before and after", "Drag the line, a right click puts it back." },
			{ PictureKind::Hud, "Your HUD", "Exactly as it is drawn over the game." },
			{ PictureKind::Crosshair, "The middle of the screen", "Enlarged. One square is one pixel." },
			{ PictureKind::Zoom, "Zoom", "What you see while it is active." },
			{ PictureKind::Cursor, "Your cursor", "Click a shape to use it." },
			{ PictureKind::Keyboard, "Your keys", "Select an action to see its keys, click them to record new ones." },
			{ PictureKind::NullBinds, "Two keys at once", "What you press, and what reaches the game." },
			{ PictureKind::Autoclicker, "One second", "Every line is one click." },
			{ PictureKind::TrueSens, "One full turn", "How far your hand moves for it. With True Sens it is the same in every game." },
			{ PictureKind::AudioCurve, "Loudness", "What the game plays, and what you hear." },
			{ PictureKind::About, "Gamescope-Ritz", "A fork of gamescope, the micro-compositor for games." },
			{ PictureKind::Window, "This menu", "Its window over the game." },
			{ PictureKind::ToastPlacement, "Notifications", "Where they appear, drawn to scale." },
		};

		// The column's flow: what is drawn next goes to y.
		struct Flow
		{
			float x, w, y, top;   // top: where the content begins, scrolled
			void Text( TypeRole e, float flLineH, ImU32 col, const std::string &s, float flBelow = 0.0f, int nLines = 0, bool *pbCut = nullptr, ImVec2 *pvEnd = nullptr )
			{
				if ( !s.empty() )
					y += kit::Prose( ImVec2( x, y ), w, e, flLineH, col, s.c_str(), nLines, pbCut, pvEnd ) + u( flBelow );
			}
			void Head( const char *psz, bool bFirst = false )
			{
				if ( !bFirst )
					y += ur( s_View.f.bCompact ? 10.0f : 16.0f );
				DrawText( ImRect( x, y, x + w, y + ur( 20.0f ) ), TypeRole::Title, Col( Role::TextPrimary ), psz );
				y += ur( 24.0f );
			}
		};

		// A line of text that can be clicked at its own width.
		bool Link( const char *psz, float x, float cy, bool bRight = false, TypeRole eRole = TypeRole::Meta )
		{
			const float w = W( eRole, psz );
			const ImRect rc( bRight ? x - w : x, cy - u( 11.0f ), bRight ? x : x + w, cy + u( 11.0f ) );
			const Hit h = Press( psz, kit::Inset( rc, -u( 4.0f ), 0.0f ) );
			DrawText( ImRect( rc.Min.x, rc.Min.y, rc.Max.x + 2.0f, rc.Max.y ), eRole, kit::Mix( Col( Role::AccentText ), Col( Role::AccentHi ), kit::Hover( h.id, h.bHover ) ), psz );
			return h.bPressed;
		}

		// One of the choices as a line: mark, name, and what it means where there is room.
		void OptionLine( const Ref &r, const Option &o, const ImRect &rc, float flName, bool bDead )
		{
			const bool bOn = o.nValue == AsInt( r.Bind().Get() );
			ImGui::PushID( r.Id().c_str() );
			ImGui::PushID( o.nValue );
			const Hit h = Press( "opt", rc, !bDead );
			ImGui::PopID();
			ImGui::PopID();
			Fill( rc, bOn ? Col( Role::Selection ) : Dim( Col( Role::Field1 ), kit::Hover( h.id, h.bHover ) ), 8.0f );
			const float d = bDead ? 0.6f : 1.0f;
			kit::Radio( ImVec2( rc.Min.x + u( 16.0f ), rc.GetCenter().y ), 12.0f, bOn );
			float x = rc.Min.x + u( 34.0f );
			DrawText( ImRect( x, rc.Min.y, rc.Max.x, rc.Max.y ), TypeRole::OptionStrong, Dim( Col( Role::TextPrimary ), d ), o.pszLabel );
			if ( flName > 0.0f && o.pszNote )
				DrawText( ImRect( x + flName + u( 12.0f ), rc.Min.y, rc.Max.x - u( 8.0f ), rc.Max.y ), TypeRole::Option, Dim( Col( Role::TextBody ), d ), o.pszNote );
			if ( h.bPressed && !bOn )
				Commit( r, Value{ o.nValue } );
		}

		// Nine places as a small grid.
		void Places( const Entry &e, Flow &f )
		{
			f.y += ur( 6.0f );
			const float hC = ur( 32.0f ), gIn = ur( 3.0f );
			const ImRect rc( f.x, f.y, f.x + f.w, f.y + 3.0f * hC + 4.0f * gIn );
			Fill( rc, Col( Role::Field1 ), 9.0f );
			const int nV = AsInt( e.Binding().Get() ), nH = AsInt( e.BindingB().Get() );
			const float w = ( f.w - 4.0f * gIn ) / 3.0f;
			ImGui::PushID( "nine" );
			for ( int i = 0; i < 9; i++ )
			{
				const float xc = f.x + gIn + (float)( i % 3 ) * ( w + gIn ), yc = f.y + gIn + (float)( i / 3 ) * ( hC + gIn );
				const ImRect c( std::round( xc ), yc, std::round( xc + w ), yc + hC );
				ImGui::PushID( i );
				const Hit h = Press( "c", c );
				ImGui::PopID();
				const bool bOn = i == nV * 3 + nH;
				const float hv = kit::Hover( h.id, h.bHover && !bOn );
				Fill( c, kit::Mix( Dim( Col( Role::Field1 ), hv ), Col( Role::AccentSeg ), kit::Glide( h.id ^ 3u, bOn ? 1.0f : 0.0f, tok::kDurState, Motion::Fade ) ), 6.0f );
				std::string sName = AnchorName( i / 3, i % 3 );
				sName[ 0 ] = (char)std::toupper( sName[ 0 ] );
				DrawText( c, TypeRole::Control, bOn ? IM_COL32_WHITE : kit::Mix( Col( Role::TextBody ), Col( Role::TextPrimary ), hv ), sName.c_str(), TextAlign::Center );
				if ( h.bPressed )
				{
					if ( i / 3 != nV ) e.Binding().Set( Value{ i / 3 } );
					if ( i % 3 != nH ) e.BindingB().Set( Value{ i % 3 } );
				}
			}
			ImGui::PopID();
			f.y = rc.Max.y + ur( 12.0f );
		}

		// The accent colour: the whole circle, and nine to pick.
		void Hues( const Entry &e, Flow &f, bool bDead )
		{
			f.y += ur( 12.0f );
			At at;
			at.eWhere = Where::Side;
			HueBar( &e, ImRect( f.x, f.y, f.x + f.w, f.y + ur( 16.0f ) ), at, bDead );
			f.y += ur( 16.0f + 6.0f + 14.0f );
			struct Hue { const char *psz; float fl; };
			constexpr Hue kHues[] = { { "Cyan", 218 }, { "Blue", 262 }, { "Violet", 300 }, { "Pink", 345 }, { "Red", 20 }, { "Orange", 52 }, { "Yellow", 92 }, { "Green", 148 }, { "Teal", 185 } };
			const float flNow = AsFloat( e.Binding().Get() ), d = ur( 28.0f ), flStep = ( f.w - d ) / 8.0f;
			for ( int i = 0; i < 9; i++ )
			{
				const ImVec2 c( f.x + d * 0.5f + (float)i * flStep, f.y + d * 0.5f );
				const Hit h = Press( kHues[ i ].psz, ImRect( c.x - d * 0.5f, c.y - d * 0.5f, c.x + d * 0.5f, c.y + d * 0.5f ), !bDead );
				const float k = 1.0f + 0.12f * kit::Hover( h.id, h.bHover );
				kit::Dl()->AddCircleFilled( c, u( 14.0f ) * k, palette::OklchToImU32( 0.80f, AccentChroma( kHues[ i ].fl ), kHues[ i ].fl ) | IM_COL32_A_MASK );
				if ( std::fabs( flNow - kHues[ i ].fl ) < 0.5f )
					kit::Dl()->AddCircle( c, u( 18.0f ) * k, IM_COL32_WHITE, 0, u( 2.0f ) );
				if ( h.bHover )
					kit::Tip( ( std::string( kHues[ i ].psz ) + ", " + std::to_string( (int)kHues[ i ].fl ) + "°" ).c_str(), i == 0 ? "The default" : "" );
				if ( h.bPressed )
					Commit( &e, std::holds_alternative<int>( e.Binding().Get() ) ? Value{ (int)kHues[ i ].fl } : Value{ kHues[ i ].fl } );
			}
			f.y += d + ur( 16.0f );
		}

		// Values that are only shown: everything a page of numbers has to say.
		void Readout( const Entry &e, Flow &f )
		{
			if ( const SampleWindow win = e.SampleData(); win.nCount )
			{
				const ImRect rc( f.x, f.y, f.x + f.w, f.y + ur( 72.0f ) );
Graph( rc, win );
				f.y = rc.Max.y + ur( 10.0f );
			}
			for ( size_t i = 0; i < e.LiveCount(); i++ )
			{
				const Fact fact = e.LiveAt( i ).second();
				if ( fact.sLabel.empty() && fact.sValue.empty() )
					continue;
				if ( fact.sLabel.empty() )
					f.Text( TypeRole::Meta, 18.0f, Col( Role::TextMeta ), fact.sValue, 6.0f );
				else if ( fact.sValue.empty() )
					f.Head( fact.sLabel.c_str() );
				else
				{
					const float wL = W( TypeRole::Meta, fact.sLabel.c_str() ), wV = W( TypeRole::Meta, fact.sValue.c_str() );
					DrawText( ImRect( f.x, f.y, f.x + f.w, f.y + ur( 24.0f ) ), TypeRole::Meta, Col( Role::TextBody ), fact.sLabel.c_str() );
					if ( wL + wV + u( 16.0f ) < f.w )
					{
						DrawText( ImRect( f.x, f.y, f.x + f.w, f.y + ur( 24.0f ) ), TypeRole::Meta, Col( Role::TextPrimary ), fact.sValue.c_str(), TextAlign::Right );
						f.y += ur( 24.0f );
					}
					else
					{
						f.y += ur( 22.0f );
						f.Text( TypeRole::Meta, 18.0f, Col( Role::TextPrimary ), fact.sValue, 6.0f );
					}
				}
			}
			f.y += ur( 6.0f );
		}

		std::string PageOf( const Ref &r )
		{
			for ( const Area *pArea : Reg().RailAreas() )
				for ( size_t i = 0; i < pArea->EntryCount(); i++ )
					if ( &pArea->EntryAt( i ) == r.Row() )
						return pArea->Title();
			return {};
		}

		// ---- nothing selected ---------------------------------------------------------------------------
		void AtRest( const Area &area, PictureKind ePic, Flow &f )
		{
			const Frame &v = s_View.f;
			std::string sTitle, sText, sFact;
			for ( const Caption &c : kCaptions )
				if ( c.e == ePic )
				{
					sTitle = c.pszTitle;
					sText = c.pszText;
				}
			const overlay::LivePicture &lp = overlay::LiveView_Get( overlay::LiveSource::Whole );
			if ( ePic == PictureKind::LiveCompare && overlay::Pane::GameHdr() )
				sText = "This game shows HDR. The effects run on SDR games only.";
			else if ( ePic == PictureKind::LiveCompare && !lp.bEffects )
				sText = area.MainEntry() && !area.MainOn() ? "Turn on Shaders to compare." : "Turn on an effect to compare.";
			else if ( ( ePic == PictureKind::Hud || ePic == PictureKind::Crosshair ) && overlay::Pane::IsGame( ePic ) )
				sText += " Press the picture to see it in the game.";
			if ( area.Id() == "setup.profiles" )
			{
				sTitle = "What this profile changes";
				sText = "Click a line to go to that setting.";
			}
			if ( sTitle.empty() )
			{
				sTitle = config::SessionGameName();
				if ( sTitle.empty() )
					sTitle = "Your game";
				switch ( lp.eStatus )
				{
					case overlay::LiveStatus::Live:     sText = "Hold V, or press the picture, to see it without the menu."; break;
					case overlay::LiveStatus::Starting: break;
					case overlay::LiveStatus::Still:    sText = "The last picture the game gave. Hold V to see the game."; break;
					case overlay::LiveStatus::Nothing:  sText = "Hold V to see it without the menu."; break;
				}
				if ( lp.nGameWidth > 0 )
					sFact = std::to_string( lp.nGameWidth ) + " × " + std::to_string( lp.nGameHeight )
						+ ( g_nOutputRefresh > 0 ? ", " + std::to_string( ( g_nOutputRefresh + 500 ) / 1000 ) + " Hz" : "" );
			}
			const float h = ur( v.bCompact ? 26.0f : 30.0f ), wF = sFact.empty() ? 0.0f : W( TypeRole::Option, sFact.c_str() ) + u( 12.0f );
			DrawText( ImRect( f.x, f.y, f.x + f.w - wF, f.y + h ), TypeRole::Setting, Col( Role::TextPrimary ), sTitle.c_str() );
			DrawText( ImRect( f.x, f.y, f.x + f.w, f.y + h ), TypeRole::Option, Col( Role::TextBody ), sFact.c_str(), TextAlign::Right );
			f.y += h;
			f.Text( TypeRole::Option, v.bCompact ? 18.0f : 21.0f, Col( Role::TextBody ), sText );

			const bool bAll = area.Id() == "setup.profiles";
			const std::vector<Ref> rows = bAll ? ChangedEverywhere() : ChangedOn( area );
			if ( rows.empty() )
				return;
			f.y += ur( v.bCompact ? 14.0f : 22.0f );
			f.Head( bAll ? InGameProfile() ? "Set for this game" : "Different from the defaults" : InGameProfile() ? "Set for this game on this page" : "Changed on this page", true );
			const float hR = ur( v.bCompact ? 28.0f : 32.0f );
			for ( const Ref &r : rows )
			{
				const ImRect rc( f.x - ur( 8.0f ), f.y, f.x + f.w + ur( 8.0f ), f.y + hR );
				const Hit hit = Press( r.Id().c_str(), rc );
				Fill( rc, Dim( Col( Role::Field1 ), kit::Hover( hit.id, hit.bHover ) ), 7.0f );
				DrawChange( ImRect( f.x, rc.Min.y, f.x + f.w, rc.Max.y ), { LongName( r ), bAll && v.side > 400.0f ? PageOf( r ) : std::string(), WasText( r ), ValueText( r ), r.Is( CompositeKind::Color ) } );
				if ( hit.bPressed )
					GoTo( r.Id() );
				f.y += hR;
			}
		}

		// ---- what is selected in the Log ----------------------------------------------------------------
		bool LogLine( const Area &area, Flow &f )
		{
			if ( !s_LogSel.Any() )
				return false;
			const std::vector<ContentLine> &lines = area.ContentLines();
			const auto Head = [ & ]( const std::string &sTitle )
			{
				DrawText( ImRect( f.x, f.y, f.x + f.w, f.y + ur( 32.0f ) ), TypeRole::Setting, Col( Role::TextPrimary ), sTitle.c_str() );
				f.y += ur( 34.0f );
			};
			const size_t nSel = s_LogSel.sel.size();
			size_t nShown = 0, nOf[ 4 ] = {};
			const ContentLine *pOne = nullptr;
			for ( const ContentLine &l : lines )
				if ( s_LogSel.Has( l.ulSeq ) )
				{
					nShown++;
					nOf[ ImClamp( l.nSeverity, 0, 3 ) ]++;
					pOne = &l;
				}
			if ( nSel == 1 && pOne )
			{
				Head( "Line " + std::to_string( pOne->ulSeq ) );
				const char *pszSev = LogSeverityName( pOne->nSeverity );
				const float w = W( TypeRole::Control, pszSev );
				DrawText( ImRect( f.x, f.y, f.x + w + 2.0f, f.y + ur( 20.0f ) ), TypeRole::Control, SeverityCol( ImClamp( pOne->nSeverity, 0, 3 ) ), pszSev );
				DrawText( ImRect( f.x + w + u( 5.0f ), f.y, f.x + f.w, f.y + ur( 20.0f ) ), TypeRole::Control, Col( Role::TextBody ), ( "from " + pOne->sScope ).c_str() );
				f.y += ur( 32.0f );
				f.Text( TypeRole::Code, 20.0f, Col( Role::TextPrimary ), pOne->sText );
			}
			else
			{
				Head( std::to_string( nSel ) + ( nSel == 1 ? " line selected" : " lines selected" ) );
				float x = f.x;
				for ( int n : { 3, 2, 0, 1 } )   // the order of the chips above the list
					if ( nOf[ n ] )
					{
						const std::string s = std::to_string( nOf[ n ] ) + " " + LogSeverityName( n );
						const float w = W( TypeRole::Control, s.c_str() );
						DrawText( ImRect( x, f.y, x + w + 2.0f, f.y + ur( 20.0f ) ), TypeRole::Control, SeverityCol( n ), s.c_str() );
						x += w + u( 16.0f );
					}
				f.y += nShown ? ur( 32.0f ) : 0.0f;
				if ( nShown < nSel )
				{
					f.Text( TypeRole::Body, 20.0f, Col( Role::TextBody ), std::to_string( nSel - nShown ) + ( nSel - nShown == 1 ? " of them is" : " of them are" ) + " hidden by the filters and will not be copied." );
					f.y += ur( 8.0f );
				}
			}
			f.y += ur( 12.0f );
			f.Text( TypeRole::Meta, 18.0f, Col( Role::TextMeta ), "Ctrl+C copies, Esc clears the selection. Shift selects a range, Ctrl adds or removes one line, Ctrl+A selects all." );
			if ( !g_bClipboardSyncEnabled.load( std::memory_order_relaxed ) )
			{
				f.y += ur( 8.0f );
				f.Text( TypeRole::Meta, 18.0f, Col( Role::TextMeta ), kClipboardOff );
			}
			return true;
		}

		// s in at most nLines lines, room for "More" behind the last one, best after a whole sentence.
		std::string Clamp( const std::string &s, float w, int nLines, bool *pbCut )
		{
			const char *p = s.c_str(), *pEnd = p + s.size();
			for ( int i = 0; i < nLines; i++ )
			{
				while ( *p == ' ' )
					p++;
				p = kit::WrapAt( TypeRole::Body, p, pEnd, i + 1 == nLines ? w - TypeSizePx( TypeRole::Body ) / kEmToFont * 3.6f : w );
				if ( p == pEnd )
					return s;
			}
			*pbCut = true;
			std::string o( s.c_str(), p );
			if ( const size_t n = o.rfind( ". " ); n != std::string::npos && (float)n > (float)o.size() * 0.45f )
				o.resize( n + 1 );
			while ( !o.empty() && std::string_view( ",;: " ).find( o.back() ) != std::string_view::npos )
				o.pop_back();
			return o;
		}

		// A value of the selected setting that is worth the big slider (Entry::BigSlider()).
		void BigRow( const Ref &r, const ImRect &rc, float flTop, float flName, const At &at )
		{
			const kit::Of of( WhereId( r.Id(), at.eWhere ) );
			const std::string sWhy = r.Reason();
			const float x0 = rc.Min.x + ur( 8.0f ), x1 = rc.Max.x - ur( 8.0f ), y = rc.Min.y + flTop, cy = y + flName * 0.5f;
			const peek::Row keep( WhereId( r.Id(), at.eWhere ), rc.Min, rc.Max, ImVec2( u( 10.0f ), u( 5.0f ) ) );
			if ( at.bFocus )
				kit::Ring( rc, u( 8.0f ), Col( Role::AccentBase ), u( 1.5f ) );
			const float xv = NumberAt( r, x1, cy, TypeRole::SideValue, at, !sWhy.empty() ) - u( 12.0f );
			const float w = ImMin( W( TypeRole::SideLabel, r.Title().c_str() ), xv - x0 - u( 27.0f ) );
			DrawText( ImRect( x0, y, x0 + w + 1.0f, y + flName ), TypeRole::SideLabel, Dim( Col( Role::TextPrimary ), sWhy.empty() ? 1.0f : 0.60f ), r.Title().c_str() );
			MarkAt( *r.Row(), r, x0 + w + u( 5.0f ), cy, !sWhy.empty() );
			SliderFor( r, ImRect( x0, y + flName, x1, y + flName + ur( 28.0f ) ), at, !sWhy.empty(), true );
			if ( s_bInput && ImRect( x0, y, x0 + w, y + flName ).Contains( ImGui::GetIO().MousePos ) )
				kit::Tip( r.Title().c_str(), sWhy.empty() ? r.Short().c_str() : sWhy.c_str(), 0.7f );
		}

		// ---- the selected setting -----------------------------------------------------------------------
		void Details( const Entry &e, Flow &f )
		{
			const kit::Of of( WhereId( e.Id(), Where::Side ) );
			const Frame &v = s_View.f;
			const bool c = v.bCompact;
			const std::string sWhy = e.DisabledReason();
			const Parameter *pLead = Lead( e );
			const bool bSwitch = e.GetKind() == Kind::Switch, bOn = !bSwitch || AsBool( e.Binding().Get() );
			const Ref val = pLead ? Ref( pLead ) : Ref( &e );
			const bool bDead = !sWhy.empty() || ( pLead && !bOn );
			const std::vector<Option> &opts = e.Options();
			const bool bChoice = e.GetKind() == Kind::Choice;
			const bool bTiles = e.GetRowStyle() == RowStyle::Tiles;   // their notes stand in the tiles
			const bool bNotes = bChoice && !bTiles && std::count_if( opts.begin(), opts.end(), []( const Option &o ) { return o.pszNote && *o.pszNote; } ) > 1;
			At at;
			at.eWhere = Where::Side;
			at.bPlain = true;

			// Name, value, switch. While its slider stands alone over the game that brings its own.
			const bool bAlone = val.GetKind() == Kind::Slider && !bDead && peek::Row::Held( WhereId( val.Id(), Where::Side ) );
			if ( bAlone )
				f.y += ur( c ? 28.0f : 34.0f );
			else
			{
				const float h = ur( c ? 28.0f : 34.0f ), cy = f.y + h * 0.5f;
				float x1 = f.x + f.w;
				const peek::Row keep( WhereId( val.Id(), Where::Side ), ImVec2( f.x, f.y ), ImVec2( x1, f.y + h ), ImVec2( u( 18.0f ), u( 12.0f ) ) );
				// The name is there to be read, so it is never grey. What cannot be used is, for the row's own
				// reason only: a switch that is off greys its number, never itself.
				if ( bSwitch )
				{
					const ImRect rcS = SwitchRect( x1, cy, false );
					if ( SwitchAt( "sw", rcS, bOn, false, !sWhy.empty() ) )
						Toggle( &e );
					x1 = rcS.Min.x - u( 16.0f );
				}
				if ( ( val.GetKind() == Kind::Slider || val.GetKind() == Kind::Stepper ) && bOn )
					x1 = NumberAt( val, x1, cy, TypeRole::Hero, at, bDead ) - u( 16.0f );
				else if ( bChoice && !bNotes && !bTiles )
				{
					const std::string s = ValueText( &e );
					const float w = ImMin( W( TypeRole::HeroWord, s.c_str() ), f.w * 0.55f );
					DrawText( ImRect( x1 - w - 1.0f, f.y, x1 + 1.0f, f.y + h ), TypeRole::HeroWord, Col( Role::TextPrimary ), s.c_str(), TextAlign::Right );
					x1 -= w + u( 16.0f );
				}
				else if ( e.GetRowStyle() == RowStyle::Ways )
				{
					const std::string s = e.SummaryText();
					if ( const float w = W( TypeRole::Hero, s.c_str() ); !s.empty() && std::isdigit( (unsigned char)s[ 0 ] ) )
					{
						DrawText( ImRect( x1 - w - 1.0f, f.y, x1 + 1.0f, f.y + h ), TypeRole::Hero, Col( Role::TextPrimary ), s.c_str(), TextAlign::Right );
						x1 -= w + u( 16.0f );
					}
				}
				// The name gets smaller before it is cut.
				const float flFull = FontSizeOf( TypeRole::Setting ), wT = kit::TextWidth( TypeRole::Setting, flFull, e.Title().c_str() ), flRoom = x1 - f.x;
				const float flSize = wT > flRoom ? ImMax( flFull * 0.72f, std::floor( flFull * flRoom / wT * 0.99f ) ) : flFull;
				if ( kit::TextWidth( TypeRole::Setting, flSize, e.Title().c_str() ) <= flRoom + 1.0f )
					kit::Text( kit::Dl(), ImVec2( f.x, kit::Baseline( cy, flSize ) ), TypeRole::Setting, flSize, Col( Role::TextPrimary ), e.Title().c_str() );
				else
					DrawText( ImRect( f.x, f.y, x1, f.y + h ), TypeRole::Group, Col( Role::TextPrimary ), e.Title().c_str() );
				f.y += h;
			}
			const float flUnderName = f.y;
			if ( !sWhy.empty() )
			{
				const Area *pArea = SelectedArea();
				const Entry *pMain = pArea && pArea->MainIsOff() ? pArea->MainEntry() : nullptr;
				f.Text( TypeRole::Body, c ? 19.0f : 22.0f, Col( Role::WarnText ), pMain && pMain != &e ? "Works once " + pMain->Title() + " is on" : sWhy, 6.0f );
			}
			if ( val.GetKind() == Kind::Slider && !bDead )
			{
				f.y += ur( c ? 2.0f : 6.0f );
				const ImRect rc( f.x, f.y, f.x + f.w, f.y + ur( 28.0f ) );
				const ImRect rcName( rc.Min.x, rc.Min.y - ur( 26.0f ), rc.Max.x, rc.Min.y - ur( 4.0f ) );
				const peek::Row keep( WhereId( val.Id(), Where::Side ), bAlone ? rcName.Min : rc.Min, ImVec2( rc.Max.x, rc.Max.y + ur( 20.0f ) ), ImVec2( u( 18.0f ), u( 12.0f ) ) );
				if ( bAlone )
				{
					DrawText( rcName, TypeRole::SideLabel, Col( Role::TextPrimary ), ( pLead && pLead->Title() != e.Title() ? e.Title() + ", " + pLead->Title() : e.Title() ).c_str() );
					DrawText( rcName, TypeRole::SideValue, Col( Role::TextPrimary ), ValueText( val ).c_str(), TextAlign::Right );
				}
				SliderFor( val, rc, at, false, true );
				f.y += ur( 48.0f + ( c ? 8.0f : 12.0f ) );
			}
			if ( const std::string sEff = e.NoEffectText(); !sEff.empty() && sWhy.empty() )
			{
				const float h = kit::Prose( ImVec2( 0, 0 ), f.w - u( 24.0f ), TypeRole::Control, 19.0f, 0, sEff.c_str() );
				const ImRect rc( f.x, f.y + ur( 2.0f ), f.x + f.w, f.y + ur( 18.0f ) + h );
				Fill( rc, Col( Role::Field1 ), 8.0f );
				kit::Prose( ImVec2( rc.Min.x + u( 12.0f ), rc.Min.y + ur( 8.0f ) ), f.w - u( 24.0f ), TypeRole::Control, 19.0f, Col( Role::TextPrimary ), sEff.c_str() );
				f.y = rc.Max.y + ur( 10.0f );
			}
			if ( e.GetKind() == Kind::Composite && e.GetCompositeKind() == CompositeKind::Hue )
				Hues( e, f, bDead );
			if ( e.GetKind() == Kind::Composite && e.GetCompositeKind() == CompositeKind::Anchor && e.PictureOf() == PictureKind::Hud && sWhy.empty() )   // a notification's place is picked in its picture
				Places( e, f );

			float flRow = u( 6.0f );
			for ( const Option &o : opts )
				flRow += W( TypeRole::Segment, o.pszLabel ) + u( 14.0f );
			const bool bInRow = bChoice && !bNotes && flRow < f.w && !opts.empty();
			if ( bInRow && sWhy.empty() )
			{
				f.y += ur( 6.0f );
				const ImRect rc( f.x, f.y, f.x + f.w, f.y + ur( 36.0f ) );
				Segments( &e, rc, at, false, true );
				f.y = rc.Max.y + ur( 12.0f );
			}

			// The text, shortened until More is pressed.
			if ( !e.HelpText().empty() )
			{
				const bool bShort = !e.ShortText().empty();
				const float flLine = c ? 19.0f : 22.0f;
				bool bCut = false;
				const std::string sText = s_bMore ? e.HelpText() : !bShort ? Clamp( e.HelpText(), f.w, c ? 3 : 5, &bCut ) : c ? Clamp( e.ShortText(), f.w, 3, &bCut ) : e.ShortText();
				ImVec2 vEnd( f.x, f.y );
				if ( !c && f.y == flUnderName )
					f.y += ur( 2.0f );
				const float y0 = f.y;
				f.Text( TypeRole::Body, flLine, Col( Role::TextBody ), sText, 0.0f, 0, nullptr, &vEnd );
				const bool bLonger = bCut || ( bShort && e.HelpText().size() > e.ShortText().size() + 12 );
				if ( bLonger || s_bMore )
				{
					const char *psz = s_bMore ? "Less" : "More";
					// Behind the last word if there is room, else on a line of its own.
					float x = vEnd.x + kit::TextWidth( TypeRole::Body, FontSizeOf( TypeRole::Body ), " " ), cy = vEnd.y + u( flLine ) * 0.5f;
					if ( x + W( TypeRole::Body, psz ) > f.x + f.w || vEnd.y < y0 )
					{
						x = f.x;
						cy = f.y + u( flLine ) * 0.5f;
						f.y += ur( flLine );
					}
					if ( Link( psz, x, cy, false, TypeRole::Body ) )
						s_bMore = !s_bMore;
				}
				f.y += ur( c ? 8.0f : 12.0f );
			}

			f.y += DelaySavingAt( e.Id(), ImVec2( f.x, f.y ), f.w, true );

			if ( bChoice && !bInRow )
			{
				float flName = 0.0f, flAll = 0.0f;
				for ( const Option &o : opts )
				{
					flName = ImMax( flName, W( TypeRole::OptionStrong, o.pszLabel ) + u( 6.0f ) );
					flAll = ImMax( flAll, o.pszNote ? W( TypeRole::Option, o.pszNote ) : 0.0f );
				}
				const bool bFits = bNotes && flName + flAll + u( 44.0f ) <= f.w;
				if ( bNotes && !bFits )
					for ( const Option &o : opts )
						if ( o.nValue == AsInt( e.Binding().Get() ) && o.pszNote && *o.pszNote )
						{
							// The name and what it does in one paragraph.
							const float flLine = ur( c ? 19.0f : 22.0f ), flSize = FontSizeOf( TypeRole::Body ), wB = kit::TextWidth( TypeRole::AreaOpen, flSize, o.pszLabel ) + kit::TextWidth( TypeRole::Body, flSize, " " );
							const char *p = o.pszNote, *pEnd = p + strlen( p ), *pCut = kit::WrapAt( TypeRole::Body, p, pEnd, f.w - wB );
							DrawText( ImRect( f.x, f.y, f.x + f.w, f.y + flLine ), TypeRole::AreaOpen, Col( Role::TextPrimary ), o.pszLabel );
							DrawText( ImRect( f.x + wB, f.y, f.x + f.w + 2.0f, f.y + flLine ), TypeRole::Body, Col( Role::TextBody ), std::string( p, pCut ).c_str() );
							f.y += flLine;
							while ( pCut < pEnd && *pCut == ' ' )
								pCut++;
							f.Text( TypeRole::Body, c ? 19.0f : 22.0f, Col( Role::TextBody ), pCut );
							f.y += ur( c ? 8.0f : 12.0f );
						}
				const bool bTwo = !bFits && flName + u( 40.0f ) < f.w * 0.5f;
				const float hO = ur( c ? 27.0f : 32.0f ), xL = f.x - u( 10.0f ), wL = f.w + u( 20.0f );
				for ( size_t i = 0; i < opts.size(); i++ )
				{
					const float w = bTwo ? std::floor( wL * 0.5f ) : wL, x = xL + ( bTwo && i % 2 ? w : 0.0f ), y = f.y + (float)( bTwo ? i / 2 : i ) * hO;
					OptionLine( &e, opts[ i ], ImRect( x, y, x + w, y + hO ), bFits ? flName : 0.0f, !sWhy.empty() );
				}
				f.y += hO * (float)( bTwo ? ( opts.size() + 1 ) / 2 : opts.size() ) + ur( c ? 8.0f : 12.0f );
			}

			// Its own values.
			const std::vector<Ref> rows = SideRows( e );
			std::string sGroup;
			std::vector<std::string> groups;
			const auto GroupOf = []( const Ref &r ) -> std::string
			{
				const Area *pArea = SelectedArea();
				for ( size_t i = 0; r.pE && pArea && i < pArea->EntryCount(); i++ )
					if ( &pArea->EntryAt( i ) == r.pE && pArea->GroupOf( i ) < pArea->Groups().size() )
						return pArea->Groups()[ pArea->GroupOf( i ) ].sName;
				return {};
			};
			for ( const Ref &r : rows )
				if ( std::find( groups.begin(), groups.end(), GroupOf( r ) ) == groups.end() )
					groups.push_back( GroupOf( r ) );
			const float hR = ur( c ? 36.0f : 42.0f );
			for ( const std::string &sG : groups )
			{
				if ( groups.size() > 1 && !sG.empty() )
					f.Head( sG.c_str(), &sG == &groups.front() );
				for ( size_t i = 0; i < rows.size(); i++ )
				{
					if ( GroupOf( rows[ i ] ) != sG )
						continue;
					at.bFocus = s_bKeyNav && s_eFocusRegion == Region::Inspector && s_nInspectorFocus == (int)i;
					if ( rows[ i ].GetKind() == Kind::Note )   // "Tip" and its sentence, nothing to set
					{
						f.y += ur( 12.0f );
						f.y += LeadProse( ImVec2( f.x, f.y ), f.w, rows[ i ].Title(), rows[ i ].pE->SummaryText(), c ? 20.0f : 21.0f, true ) + ur( 10.0f );
						continue;
					}
					const bool bBig = rows[ i ].pE && rows[ i ].pE->IsBigSlider();
					const float hN = ur( c ? 28.0f : 32.0f ), hT = ur( c ? 6.0f : 8.0f ), hRow = bBig ? hT + hN + ur( 48.0f ) : hR;
					const ImRect rc( f.x - ur( 8.0f ), f.y, f.x + f.w + ur( 8.0f ), f.y + hRow );
					if ( at.bFocus )
						s_Scroll.Reveal( rc.Min.y - f.top, rc.Max.y - f.top, u( 8.0f ) );
					if ( bBig )
						BigRow( rows[ i ], ImRect( rc.Min.x, rc.Min.y, rc.Max.x, rc.Max.y ), hT, hN, at );
					else
						DrawRowLine( rows[ i ], rc, at );
					f.y += hRow;
				}
			}
			if ( !rows.empty() )
				f.y += ur( 10.0f );

			if ( e.GetKind() == Kind::Composite && e.GetCompositeKind() == CompositeKind::Color )
				DrawPicker( e, f.x, &f.y, f.w, !sWhy.empty() );
			if ( e.HasInspectorSwitch() )
			{
				DrawText( ImRect( f.x, f.y, f.x + f.w - u( 60.0f ), f.y + hR ), TypeRole::SideLabel, Col( Role::TextPrimary ), e.InspectorSwitchLabel().c_str() );
				if ( SwitchAt( "inspswitch", SwitchRect( f.x + f.w, f.y + hR * 0.5f, false ), e.InspectorSwitchValue(), false, false ) )
					e.SetInspectorSwitch( !e.InspectorSwitchValue() );
				f.y += hR;
			}
			if ( e.InspectorVerbShown() )
			{
				const float w = ur( ButtonWidth( e.InspectorVerbVerb().c_str() ) );
				DrawText( ImRect( f.x, f.y, f.x + f.w - w - u( 12.0f ), f.y + hR ), TypeRole::SideLabel, Col( Role::TextPrimary ), e.InspectorVerbLabel().c_str() );
				if ( ButtonAt( "inspverb", ImRect( f.x + f.w - w, f.y + ( hR - ur( 30.0f ) ) * 0.5f, f.x + f.w, f.y + ( hR + ur( 30.0f ) ) * 0.5f ), e.InspectorVerbVerb().c_str() ) )
					e.InvokeInspectorVerb();
				f.y += hR + ur( 6.0f );
			}
			if ( e.LiveCount() && e.GetRowStyle() != RowStyle::Ways )
				Readout( e, f );

			if ( val.GetKind() == Kind::Slider && !bDead && val.SeenInGame() )
			{
				kit::Mouse( ImVec2( f.x + u( 7.0f ), f.y + u( 10.0f ) ), Col( Role::TextBody ) );
				DrawText( ImRect( f.x + u( 23.0f ), f.y, f.x + f.w, f.y + ur( 20.0f ) ), TypeRole::Meta, Col( Role::TextBody ), "Drag with the right button to see it in the game" );
				f.y += ur( 32.0f );
			}
		}

		// The line at the bottom: the default, a way back, the key in the settings file. Its height, px.
		float Foot( const Entry &e, const ImRect &rcSide, float P )
		{
			const Kind eKind = e.GetKind();
			if ( eKind == Kind::Note || ( eKind == Kind::Composite && e.GetCompositeKind() == CompositeKind::List ) )
				return 0.0f;
			const bool c = s_View.f.bCompact;
			const bool bFact = IsReadOnly( eKind ) || eKind == Kind::Action;
			const Mark m = bFact ? Mark::Nothing : RowMark( e );
			const std::string sDef = bFact || !e.HasDefault() ? std::string() : RowDefaultText( e );
			bool bParent = false;
			const std::string sWas = m == Mark::Own ? RowWasText( e, &bParent ) : std::string();
			std::string s;
			if ( bFact )
				s = eKind == Kind::Action ? "" : "Read only";
			else if ( bParent )
				s = ( c ? "" : "Set for this game, " ) + Reg().InheritedParent() + ( sWas.empty() ? " differs" : " has " + sWas );
			else if ( m == Mark::Parent )
				s = "Comes from the profile " + Reg().InheritedParent();
			else if ( !sDef.empty() )
				s = "Default " + sDef;
			const char *pszReset = bParent && !c ? "Reset to inherited" : "Reset";
			std::string sKey = bFact ? std::string() : Registry::KeyOf( e );   // nothing of it is in the file
			if ( sKey == "gamescope.fps_limit_kept" )   // where the limit itself is written; the other one only remembers it
				sKey = "gamescope.fps_limit";
			const float w0 = rcSide.GetWidth() - 2.0f * P, w1 = W( TypeRole::Meta, s.c_str() ) + ( m == Mark::Own && !e.IsLaunchLocked() ? u( 16.0f ) + W( TypeRole::Meta, pszReset ) : 0.0f );
			const bool bTwo = !sKey.empty() && !s.empty() && w1 + u( 16.0f ) + W( TypeRole::Key, sKey.c_str() ) > w0;
			const float h1 = ur( c ? 36.0f : 44.0f ), h = h1 + ( bTwo ? ur( 20.0f ) : 0.0f );
			const float y0 = rcSide.Max.y - h, x0 = rcSide.Min.x + P, x1 = rcSide.Max.x - P;
			Fill( ImRect( rcSide.Min.x, y0, rcSide.Max.x, y0 + ImMax( 1.0f, ur( 1.0f ) ) ), Col( Role::Line ) );
			const float cy = bTwo ? y0 + h * 0.5f - u( 10.0f ) : y0 + h * 0.5f;
			DrawText( ImRect( x0, cy - u( 12.0f ), x1, cy + u( 12.0f ) ), TypeRole::Meta, Col( Role::TextBody ), s.c_str() );
			if ( m == Mark::Own && !e.IsLaunchLocked() && Link( pszReset, x0 + W( TypeRole::Meta, s.c_str() ) + u( 16.0f ), cy ) )
				ResetRow( &e );
			const float cyK = bTwo ? cy + u( 20.0f ) : cy;
			DrawText( ImRect( bTwo ? x0 : x0 + w1 + u( 12.0f ), cyK - u( 12.0f ), x1, cyK + u( 12.0f ) ), TypeRole::Key, Col( Role::TextMeta ), sKey.c_str(), bTwo ? TextAlign::Left : TextAlign::Right );
			return h;
		}
	}

	void DrawChange( const ImRect &rc, const Change &c )
	{
		const TypeRole eNow = c.bCode ? TypeRole::Code : TypeRole::ValueNow, eWas = c.bCode ? TypeRole::Code : TypeRole::ValueWas;
		const float w = rc.GetWidth(), wN = ImMin( W( eNow, c.sNow.c_str() ), w * 0.36f ), wW = ImMin( W( eWas, c.sWas.c_str() ), w * 0.30f );
		float x = rc.Max.x;
		DrawText( ImRect( x - wN - 1.0f, rc.Min.y, x + 1.0f, rc.Max.y ), eNow, Col( Role::TextPrimary ), c.sNow.c_str(), TextAlign::Right );
		x -= wN + u( 13.0f );
		if ( !c.sWas.empty() )
			kit::ChevronRight( ImVec2( x, rc.GetCenter().y ), Col( Role::TextMeta ), 3.5f, 7.0f );
		x -= u( 13.0f );
		DrawText( ImRect( x - wW - 1.0f, rc.Min.y, x + 1.0f, rc.Max.y ), eWas, Col( Role::TextMeta ), c.sWas.c_str(), TextAlign::Right );
		x -= wW + u( 10.0f );
		DrawText( ImRect( rc.Min.x, rc.Min.y, x, rc.Max.y ), TypeRole::Option, Col( Role::TextPrimary ), c.sName.c_str() );
		const float xP = rc.Min.x + W( TypeRole::Option, c.sName.c_str() ) + u( 9.0f );
		if ( !c.sPage.empty() && xP + u( 30.0f ) < x )
			DrawText( ImRect( xP, rc.Min.y, x, rc.Max.y ), TypeRole::Meta, Col( Role::TextMeta ), c.sPage.c_str() );
	}

	void DrawSide( const Area &area )
	{
		const View &v = s_View;
		const Frame &f = v.f;
		if ( !f.bSide )
			return;
		const ImRect rc = v.Rc( f.SideX(), f.SideTop(), f.side, f.SideH() );
		if ( f.bDrawer )
		{
			kit::Floating( kit::Dl(), rc, u( 12.0f ), Col( Role::Popup ), 24.0f, 70.0f, 0.5f );
			Press( "drawer", rc );   // nothing under it takes the pointer
		}
		else
			Fill( rc, Col( Role::Card ), 12.0f );

		const Entry *pE = SelectedEntry();
		if ( pE && pE->GetKind() == Kind::Composite && pE->GetCompositeKind() == CompositeKind::List && !s_bKeyNav )
			pE = nullptr;   // a clicked profile: what it changes stays; the keyboard stands on the list itself
		// While a slider's row stays alone over the game its picture need not be made.
		PictureKind ePic = pE ? pE->PictureOf() : area.PictureOf();
		if ( ePic == PictureKind::Nothing )
			ePic = area.PictureOf() != PictureKind::Nothing && !pE ? area.PictureOf() : PictureKind::Live;
		std::string sSel;
		if ( pE )
			sSel = s_eFocusRegion == Region::Inspector && s_nInspectorFocus < (int)SideRows( *pE ).size() && s_nInspectorFocus >= 0 ? SideRows( *pE )[ (size_t)s_nInspectorFocus ].Id() : pE->Id();
		const ImRect rcPic( rc.Min.x, rc.Min.y, rc.Max.x, rc.Min.y + ur( f.pane ) );
		if ( overlay::Pane::Draw( ePic, rcPic, sSel, s_bInput ) )
			peek::Look();
		kit::RoundTop( rcPic, u( 12.0f ) );

		const float P = ur( f.bCompact ? 14.0f : 20.0f );
		const std::string sShown = area.Id() + "/" + ( pE ? pE->Id() : !s_LogSel.Any() ? "0" : s_LogSel.sel.size() == 1 ? std::to_string( s_LogSel.sel[ 0 ] ) : "lines" );
		if ( s_sShown != sShown )
		{
			s_sShown = sShown;
			s_Scroll = kit::Scroll{};
			s_flEntryAt = (float)ImGui::GetTime();
		}
		const float flFoot = pE ? Foot( *pE, rc, P ) : 0.0f;
		const ImRect rcDet( rc.Min.x, rcPic.Max.y, rc.Max.x, rc.Max.y - flFoot );
		s_Scroll.Step( rcDet.GetHeight(), s_flContent, s_bInput && ImGui::IsMouseHoveringRect( rcDet.Min, rcDet.Max ) );

		ImGui::PushClipRect( rcDet.Min, rcDet.Max, true );
		ImGui::PushID( sShown.c_str() );
		const int nVtx = kit::Dl()->VtxBuffer.Size;
		const float flTop = rcDet.Min.y - s_Scroll.Pos();
		kit::Slide slide( s_Scroll.Rest() );
		Flow flow{ rc.Min.x + P, rc.GetWidth() - 2.0f * P, flTop + ur( f.bCompact ? 10.0f : 16.0f ), flTop };
		if ( pE )
			Details( *pE, flow );
		else if ( !area.HasContent() || !LogLine( area, flow ) )
			AtRest( area, ePic, flow );
		slide.End();
		s_flContent = flow.y + ur( f.bCompact ? 6.0f : 14.0f ) - flTop;
		const float flDur = MotionDuration( tok::kDurRegion, Motion::Fade ), a = flDur > 0.0f ? ImSaturate( ( (float)ImGui::GetTime() - s_flEntryAt ) / flDur ) : 1.0f;
		if ( a < 1.0f )
		{
			kit::NoteMoving();
			kit::FadeVertices( kit::Dl(), nVtx, Ease( a ) );
		}
		ImGui::PopID();
		ImGui::PopClipRect();
		kit::FadeEdges( rcDet, ImMin( s_Scroll.flPos, u( 22.0f ) ), ImClamp( s_Scroll.Max() - s_Scroll.flPos - 4.0f, 0.0f, u( 22.0f ) ) );
		kit::Rim( rc, u( 12.0f ), Col( Role::Rim ) );
	}
}
