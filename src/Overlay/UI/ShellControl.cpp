// ShellControl.cpp -- every control of the menu, drawn on rectangles in all its states. The sizes are
// the design's (superdoc/ui/STYLING-GUIDE.md, "Controls").
#include "ShellState.h"

#include "Controls.h"
#include "Peek.h"

#include "Overlay/Fonts.h"
#include "Overlay/Palette.h"
#include "Keybinds.h"

#include <algorithm>
#include <cmath>

namespace gamescope::ui::shell
{
	namespace
	{
		constexpr float kDeadText = 0.60f, kDeadControl = 0.46f;

		ImU32 Lit( bool bDead ) { return bDead ? palette::White( 0.36f ) : Col( Role::AccentBase ); }
		ImU32 Soft( ImU32 col, bool bDead, float k = kDeadControl ) { return bDead ? Dim( col, k ) : col; }
		ImGuiID Id( const char *psz ) { return ImGui::GetID( psz ); }
		float W( TypeRole e, const char *psz ) { return MeasureText( e, psz ).x; }
	}

	ImU32 White( float fl ) { return palette::White( fl ); }
	ImU32 Black( float fl ) { return palette::Black( fl ); }
	void  Fill( const ImRect &rc, ImU32 col, float flRound, ImDrawFlags f )
	{
		if ( rc.GetWidth() > 0.0f && rc.GetHeight() > 0.0f )
			kit::Box( kit::Dl(), rc.Min, rc.Max, col, u( flRound ), f );
	}

	Hit Press( const char *pszId, const ImRect &rc, bool bEnabled )
	{
		Hit h;
		h.id = Id( pszId );
		if ( !kit::AddItem( rc, h.id, pszId, bEnabled && s_bInput ) || !bEnabled )
			return h;
		if ( !s_bInput && ImGui::GetActiveID() != h.id )
			return h;
		h.bPressed = ImGui::ButtonBehavior( rc, h.id, &h.bHover, &h.bHeld, ImGuiButtonFlags_PressedOnClick | ImGuiButtonFlags_AllowOverlap );
		return h;
	}

	bool ScrollBar( kit::Scroll &s, const ImRect &rcBar, const ImRect &rcHit )
	{
		if ( s.Max() < 1.0f )
			return false;
		// Only one can be held: where in the thumb it was caught, or which way the track pages.
		static float s_flGrab = 0.0f;
		static int s_nPage = 0;
		static double s_flNext = 0.0;
		const float H = rcBar.GetHeight(), flMin = u( 32.0f ), y = ImGui::GetIO().MousePos.y - rcBar.Min.y;
		const Hit h = Press( "scrollbar", rcHit );
		const double flNow = ImGui::GetTime();
		if ( h.bPressed )
		{
			const kit::Thumb t = kit::ThumbAt( s, s.flPos, H, flMin );
			s_nPage  = y < t.y ? -1 : y >= t.y + t.h ? 1 : 0;
			s_flGrab = y - t.y;
			s_flNext = flNow;
		}
		if ( h.bHeld && ImGui::IsMousePosValid() )
		{
			kit::Thumb t = kit::ThumbAt( s, s.flGoal, H, flMin );
			if ( !s_nPage )
			{
				t.y = y - s_flGrab;
				s.Jump( kit::ThumbTo( s, t, H ) );
			}
			else
			{
				if ( flNow >= s_flNext && ( s_nPage < 0 ? y < t.y : y >= t.y + t.h ) )
				{
					s.To( s.flGoal + (float)s_nPage * s.flView * 0.9f );
					s_flNext = flNow + ( h.bPressed ? 0.35 : 0.08 );
				}
				kit::NoteMoving();
			}
		}
		kit::Thumb t = kit::ThumbAt( s, s.flPos, H, flMin );
		if ( s.flPos == s.flGoal && !h.bHeld )   // between two pixels only while it moves
			t = { std::round( t.y ), std::round( t.h ) };
		const float k = kit::Hover( h.id, h.bHover || h.bHeld );
		const ImRect rc( rcBar.Min.x - u( 2.0f ) * k, rcBar.Min.y + t.y, rcBar.Max.x, rcBar.Min.y + t.y + t.h );
		Fill( rc, White( h.bHeld ? 0.52f : 0.26f + 0.12f * k ), rc.GetWidth() / Scale() * 0.5f );
		return h.bHeld;
	}

	void Commit( const Ref &r, const Value &v ) { r.Bind().Set( v ); }

	void Toggle( const Ref &r )
	{
		if ( r.GetKind() == Kind::Switch && r.Bind().IsBound() && r.Reason().empty() )
			Commit( r, Value{ !AsBool( r.Bind().Get() ) } );
	}

	// ---- switch ---------------------------------------------------------------------
	ImRect SwitchRect( float x1, float cy, bool bBig )
	{
		const float w = ur( bBig ? 50.0f : 42.0f ), h = ur( bBig ? 28.0f : 24.0f ), y = std::round( cy - h * 0.5f );
		return ImRect( x1 - w, y, x1, y + h );
	}
	bool SwitchAt( const char *pszId, const ImRect &rc, bool bOn, bool bBig, bool bDead, bool bFocus )
	{
		const Hit h = Press( pszId, rc, !bDead );
		const float t  = kit::Glide( h.id, bOn ? 1.0f : 0.0f, tok::kDurKnob );
		const float hv = kit::Hover( h.id, h.bHover || bFocus );
		const float flR = rc.GetHeight() * 0.5f, d = u( bBig ? 22.0f : 18.0f );
		const ImU32 colOff = Soft( White( 0.19f + 0.07f * hv ), bDead );
		const ImU32 colOn  = bDead ? Lit( true ) : kit::Mix( Col( Role::AccentBase ), Col( Role::AccentHi ), hv );
		kit::Dl()->AddRectFilled( rc.Min, rc.Max, kit::Mix( colOff, colOn, t ), flR );
		const float x = ImLerp( rc.Min.x + flR, rc.Max.x - flR, t );
		kit::Dl()->AddCircleFilled( ImVec2( x, rc.GetCenter().y ), d * 0.5f,
			kit::Mix( Soft( White( 0.92f ), bDead ), Col( Role::Ink ), t ) );
		return h.bPressed;
	}

	// ---- slider ----------------------------------------------------------------------
	namespace
	{
		// The slider that is held: Shift goes on from where it is at a tenth of the speed, in the
		// smallest step that can be typed, and that step stays until the button is let go.
		struct { ImGuiID id = 0; int nButton = 0; float flOff = 0.0f, flV = 0.0f, flP = 0.0f; bool bShift = false, bFine = false, bMoved = false; } s_Drag;

		// Where the binding stands whose new keys are being pressed (on the page, and once more in the
		// right column), in the last frame it was drawn.
		struct { std::vector<ImRect> rc; int nFrame = -9; } s_Recording;
		void NoteRecording( const ImRect &rc )
		{
			if ( s_Recording.nFrame != ImGui::GetFrameCount() )
				s_Recording.rc.clear();
			s_Recording.nFrame = ImGui::GetFrameCount();
			s_Recording.rc.push_back( rc );
		}
	}

	Slide SliderAt( const char *pszId, const ImRect &rc, float fl, bool bDead, float flEndPad )
	{
		Slide s;
		s.fl = fl;
		const ImGuiID id = Id( pszId );
		const ImGuiIO &io = ImGui::GetIO();
		if ( !kit::AddItem( rc, id, pszId, !bDead && s_bInput ) || bDead )
		{
			// It went grey or out of sight in the middle of a drag: the pointer is free again.
			if ( ImGui::GetActiveID() == id && ( bDead || !io.MouseDown[ s_Drag.nButton ] ) )
				ImGui::ClearActiveID();
			return s;
		}
		const bool bOver = s_bInput && ImGui::ItemHoverable( rc, id, ImGuiItemFlags_AllowOverlap );
		for ( int n = 0; bOver && n < 2; n++ )
			if ( ImGui::IsMouseClicked( n ) && ImGui::GetActiveID() == 0 )
			{
				ImGui::SetActiveID( id, ImGui::GetCurrentWindow() );
				s_Drag = {};
				s_Drag.id = id;
				s_Drag.nButton = n;
			}
		if ( ImGui::GetActiveID() != id || s_Drag.id != id )
			return s;
		if ( !io.MouseDown[ s_Drag.nButton ] )
		{
			ImGui::ClearActiveID();
			return s;
		}
		SetPointerDragActive( true );
		const float flPad = u( flEndPad );
		const float p = ( io.MousePos.x - rc.Min.x - flPad ) / ImMax( 1.0f, rc.GetWidth() - 2.0f * flPad );
		if ( io.KeyShift )
		{
			s_Drag.flV = s_Drag.bShift ? ImSaturate( s_Drag.flV + ( p - s_Drag.flP ) * 0.1f ) : fl;
			s_Drag.flOff = s_Drag.flV - p;
			s_Drag.bFine = true;
		}
		else
			s_Drag.flV = ImSaturate( p + s_Drag.flOff );
		s_Drag.bMoved |= io.MouseDelta.x != 0.0f && !ImGui::IsMouseClicked( s_Drag.nButton );
		s_Drag.bShift = io.KeyShift;
		s_Drag.flP = p;
		s.bActive = true;
		s.bFine = s_Drag.bFine;
		s.bChanged = s_Drag.flV != fl;
		s.fl = s_Drag.flV;
		return s;
	}

	namespace
	{
		float FracOf( const Ref &r, float fl ) { const float d = r.Hi() - r.Lo(); return d != 0.0f ? ImSaturate( ( fl - r.Lo() ) / d ) : 0.0f; }

		// Where the knob is drawn: it glides after a click or a key and sticks to the pointer in a drag.
		float KnobAt( ImGuiID id, float fl, bool bActive )
		{
			if ( bActive && s_Drag.bMoved )
			{
				kit::SetGlide( id, fl );
				return fl;
			}
			return kit::Glide( id, fl, tok::kDurSurface );
		}

		// Sets r to what fraction fl means, on its step.
		void SetFraction( const Ref &r, float fl, bool bFine, float flLo, float flHi, float flStep )
		{
			const float flGrid = bFine ? FineStep( flStep ) : flStep;
			float v = flLo + fl * ( flHi - flLo );
			if ( flGrid > 0.0f )
				v = std::round( v / flGrid ) * flGrid;
			v = ImClamp( v, flLo, flHi );
			const Value vNow = r.Bind().Get();
			if ( std::holds_alternative<int>( vNow ) )
			{
				if ( (int)std::lround( v ) != std::get<int>( vNow ) )
					Commit( r, Value{ (int)std::lround( v ) } );
			}
			else if ( std::fabs( v - AsFloat( vNow ) ) > 1e-6f )
				Commit( r, Value{ v } );
		}

		// A row with a control on it is the selected one as soon as the control is used.
		void Picked( const Ref &r, const At &at )
		{
			// A value of a setting that stands on its row (Entry::PartOf()): the setting is what is chosen.
			const Entry *pRow = r.Row();
			if ( pRow && pRow->IsPart() )
				if ( const Entry *pOf = Reg().FindEntry( pRow->PartOfId() ) )
					pRow = pOf;
			if ( at.eWhere == Where::List && pRow != SelectedEntry() )
				Select( pRow );
			s_bKeyNav = false;
		}
	}

	void SliderFor( const Ref &r, const ImRect &rc, const At &at, bool bDead, bool bBig )
	{
		const kit::Of of( WhereId( r.Id(), at.eWhere ) );
		const float flNow = AsFloat( r.Shown() );
		ImGui::PushID( r.Id().c_str() );
		const ImGuiID id = Id( "slider" );
		const bool bWas = ImGui::GetActiveID() == id;
		const Slide s = SliderAt( "slider", rc, FracOf( r, flNow ), bDead );
		if ( s.bActive && !bWas )
			Picked( r, at );
		if ( s.bActive && s_Drag.nButton == 1 && r.SeenInGame() && at.eWhere != Where::Search )
			peek::Hold();
		if ( s.bChanged )
			SetFraction( r, s.fl, s.bFine, r.Lo(), r.Hi(), r.StepSize() > 0.0f ? r.StepSize()
				: std::holds_alternative<int>( r.Bind().Get() ) ? 1.0f : ( r.Hi() - r.Lo() ) / 200.0f );

		const bool  bOver = s_bInput && !bDead && ImGui::GetHoveredID() == id;
		const float hv = kit::Hover( id, bOver || s.bActive );
		const float f  = KnobAt( id, FracOf( r, AsFloat( r.Shown() ) ), s.bActive );
		const float x  = rc.Min.x + u( 8.0f ) + f * ( rc.GetWidth() - u( 16.0f ) ), cy = rc.GetCenter().y;
		const float y0 = std::round( cy - u( 3.0f ) ), y1 = y0 + ur( 6.0f ), flR = u( 3.0f );
		ImDrawList *pDl = kit::Dl();
		pDl->AddRectFilled( ImVec2( rc.Min.x, y0 ), ImVec2( rc.Max.x, y1 ), Soft( Col( Role::TrackOff ), bDead ), flR );
		pDl->AddRectFilled( ImVec2( rc.Min.x, y0 ), ImVec2( x, y1 ),
			bDead ? Lit( true ) : kit::Mix( Col( Role::AccentBase ), Col( Role::AccentHi ), s.bActive ? 1.0f : 0.0f ), flR, ImDrawFlags_RoundCornersLeft );
		pDl->AddCircleFilled( ImVec2( x, cy ), u( 8.0f + 2.0f * hv ), bDead ? IM_COL32( 140, 143, 148, 255 ) : Col( Role::AccentHandle ) );

		if ( bBig )
		{
			// Below: both ends and the default.
			const float flTop = rc.Max.y + u( 2.0f );
			const auto Lab = [ & ]( float flX, const char *psz, float flAlign )
			{
				DrawText( ImRect( flX - ( flAlign > 0.0f ? u( 200.0f ) * flAlign : 0.0f ), flTop, flX + u( 200.0f ) * ( 1.0f - flAlign ), flTop + u( 18.0f ) ),
				          TypeRole::Brief, Col( Role::TextBody ), psz, flAlign == 0.0f ? TextAlign::Left : flAlign == 1.0f ? TextAlign::Right : TextAlign::Center );
			};
			const auto Val = [ & ]( float v ) { return std::holds_alternative<int>( r.Bind().Get() ) ? Value{ (int)std::lround( v ) } : Value{ v }; };
			Lab( rc.Min.x, ValueTextOf( r, Val( r.Lo() ) ).c_str(), 0.0f );
			Lab( rc.Max.x, ValueTextOf( r, Val( r.Hi() ) ).c_str(), 1.0f );
			if ( r.HasDefault() )
			{
				const float d = FracOf( r, AsFloat( r.Default() ) ), xd = rc.Min.x + u( 8.0f ) + d * ( rc.GetWidth() - u( 16.0f ) );
				pDl->AddRectFilled( ImVec2( xd - u( 1.0f ), rc.Min.y + u( 21.0f ) ), ImVec2( xd + u( 1.0f ), rc.Min.y + u( 27.0f ) ), White( 0.6f ), u( 1.0f ) );
				if ( d > 0.2f && d < 0.8f )
					Lab( xd, "default", 0.5f );
			}
		}
		ImGui::PopID();
	}

	// The accent hue: the rainbow itself is the track.
	void HueBar( const Ref &r, const ImRect &rc, const At &at, bool bDead )
	{
		const kit::Of of( WhereId( r.Id(), at.eWhere ) );
		ImGui::PushID( r.Id().c_str() );
		const float flLo = 0.0f, flHi = 360.0f, flNow = AsFloat( r.Bind().Get() );
		const ImGuiID id = Id( "slider" );
		const bool bWas = ImGui::GetActiveID() == id;
		const ImRect rcHit( rc.Min.x, rc.GetCenter().y - u( 14.0f ), rc.Max.x, rc.GetCenter().y + u( 14.0f ) );
		const Slide s = SliderAt( "slider", rcHit, flNow / 360.0f, bDead, 4.0f );
		if ( s.bActive && !bWas )
			Picked( r, at );
		if ( s.bChanged )
			SetFraction( r, s.fl, true, flLo, flHi, 1.0f );
		ImDrawList *pDl = kit::Dl();
		constexpr int kParts = 24;
		const float flR = rc.GetHeight() * 0.5f, flW = rc.GetWidth() - 2.0f * flR;
		const auto At_ = [ & ]( float t ) { const float h = t * 359.9f; const ImU32 c = palette::OklchToImU32( 0.80f, AccentChroma( h ), h ); return Soft( c | IM_COL32_A_MASK, bDead ); };
		pDl->PathArcTo( ImVec2( rc.Min.x + flR, rc.GetCenter().y ), flR, IM_PI * 0.5f, IM_PI * 1.5f );
		pDl->PathFillConvex( At_( 0.0f ) );
		pDl->PathArcTo( ImVec2( rc.Max.x - flR, rc.GetCenter().y ), flR, -IM_PI * 0.5f, IM_PI * 0.5f );
		pDl->PathFillConvex( At_( 1.0f ) );
		for ( int i = 0; i < kParts; i++ )
		{
			const float a = (float)i / kParts, b = (float)( i + 1 ) / kParts;
			const ImU32 ca = At_( a ), cb = At_( b );
			kit::Grad( pDl, ImVec2( rc.Min.x + flR + a * flW, rc.Min.y ), ImVec2( rc.Min.x + flR + b * flW, rc.Max.y ), ca, cb, cb, ca );
		}
		const float f = KnobAt( id, AsFloat( r.Bind().Get() ) / 360.0f, s.bActive );
		const float x = rc.Min.x + f * ( rc.GetWidth() - u( 8.0f ) ), cy = rc.GetCenter().y, hh = rc.GetHeight() * 0.5f + u( 4.0f );
		pDl->AddRectFilled( ImVec2( x - u( 2.0f ), cy - hh - u( 2.0f ) ), ImVec2( x + u( 10.0f ), cy + hh + u( 2.0f ) ), Col( Role::Ink ), u( 6.0f ) );
		pDl->AddRectFilled( ImVec2( x, cy - hh ), ImVec2( x + u( 8.0f ), cy + hh ), bDead ? IM_COL32( 140, 143, 148, 255 ) : IM_COL32_WHITE, u( 4.0f ) );
		ImGui::PopID();
	}

	// ---- typing -------------------------------------------------------------------------
	bool EditAt( const char *pszId, const ImRect &rc, std::string *ps, bool *pbDone, TypeRole eRole, bool bRight )
	{
		static std::string s_s;
		static bool s_bWasActive = false;
		const int nFrame = ImGui::GetFrameCount();
		const bool bNew = std::exchange( s_bEditNew, false ) || nFrame - s_nEditSeen > 1;   // a dialog's field only comes and goes
		s_nEditSeen = nFrame;
		*pbDone = false;
		if ( bNew )
		{
			s_s = *ps;
			s_bWasActive = false;
		}
		// A field keeps its own shape while it is typed in; a number only gets one now.
		const float flRound = bRight ? 6.0f : 8.0f;
		Fill( rc, Black( bRight ? 0.34f : 0.26f ), flRound );
		kit::Ring( rc, u( flRound ), Col( Role::AccentBase ), u( 1.5f ) );
		const float flSize = FontSizeOf( eRole ), flPad = u( bRight ? 6.0f : 12.0f );
		ImGui::PushFont( FontOf( eRole ), flSize );
		const float flRoom = rc.GetWidth() - 2.0f * flPad, flText = ImMin( ImGui::CalcTextSize( s_s.c_str() ).x + u( 3.0f ), flRoom );
		const float x = bRight ? rc.Max.x - flPad - flText : rc.Min.x + flPad;
		ImGui::SetCursorScreenPos( ImVec2( x, rc.Min.y ) );
		// Always the whole room, also where a number begins further right: as wide as the number before the
		// new letter, ImGui scrolled to the cursor and never back, and only the last letter was left in view.
		ImGui::SetNextItemWidth( flRoom );
		ImGui::PushClipRect( rc.Min, rc.Max, true );
		ImGui::PushStyleColor( ImGuiCol_FrameBg, IM_COL32_BLACK_TRANS );
		ImGui::PushStyleColor( ImGuiCol_Text, Col( Role::TextPrimary ) );
		ImGui::PushStyleColor( ImGuiCol_TextSelectedBg, Accent( 0.35f ) );
		ImGui::PushStyleColor( ImGuiCol_NavCursor, IM_COL32_BLACK_TRANS );
		ImGui::PushStyleVar( ImGuiStyleVar_FramePadding, ImVec2( 0.0f, ImMax( 0.0f, ( rc.GetHeight() - flSize ) * 0.5f ) ) );
		ImGui::PushStyleVar( ImGuiStyleVar_FrameBorderSize, 0.0f );
		if ( !s_bWasActive )
			ImGui::SetKeyboardFocusHere();
		ImGui::PushID( pszId );   // not as the label, which is drawn beside the field
		if ( ImGuiInputTextState *pState = ImGui::GetInputTextState( ImGui::GetID( "##edit" ) ); pState && flText < flRoom )
			pState->Scroll.x = 0.0f;   // it was longer than the field before
		bool bEnter = ImGui::InputText( "##edit", s_s.data(), s_s.capacity() + 1,
			ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll | ImGuiInputTextFlags_CallbackResize,
			[]( ImGuiInputTextCallbackData *p ) { p->Buf = controls::TextBufferResize( *(std::string *)p->UserData, p->BufTextLen ); return 0; }, &s_s );
		ImGui::PopID();
		ImGui::PopClipRect();
		if ( ImGui::IsItemActive() && ImGui::IsKeyPressed( ImGuiKey_Tab, false ) )
		{
			bEnter = true;   // ImGui's own navigation, which would leave the field, is off here
			ImGui::ClearActiveID();
		}
		const bool bLeft = ImGui::IsItemDeactivated();
		s_bWasActive |= ImGui::IsItemActive();
		ImGui::PopStyleVar( 2 );
		ImGui::PopStyleColor( 4 );
		ImGui::PopFont();
		kit::NoteMoving();
		if ( !bEnter && !bLeft )
			return false;
		*pbDone = true;
		if ( !bEnter && ImGui::IsKeyPressed( ImGuiKey_Escape ) )
			return false;
		*ps = s_s.c_str();
		return true;
	}

	namespace
	{
		// What was typed for r, taken to the nearest value that is allowed.
		void CommitTyped( const Ref &r, std::string s )
		{
			for ( size_t p; ( p = s.find( "\xE2\x88\x92" ) ) != std::string::npos; )
				s.replace( p, 3, "-" );   // the minus this menu writes
			std::string n;
			for ( char c : s )
				if ( std::isdigit( (unsigned char)c ) || c == '-' || c == '.' || c == ',' )
					n += c == ',' ? '.' : c;
			char *pEnd = nullptr;
			const double fl = std::strtod( n.c_str(), &pEnd );
			if ( pEnd == n.c_str() || !std::isfinite( fl ) )
				return;
			const bool bHue = r.Is( CompositeKind::Hue );
			const bool bInt = std::holds_alternative<int>( r.Bind().Get() );
			const std::optional<Value> v = NumberFromConsole( bInt ? std::round( fl ) : fl, bInt, bHue || r.HasRange(), bHue ? 0.0f : r.Lo(), bHue ? 360.0f : r.Hi() );
			if ( v )
				Commit( r, *v );
		}
		std::string PlainNumber( const Ref &r )
		{
			const Value v = r.Bind().Get();
			char sz[ 32 ];
			if ( std::holds_alternative<int>( v ) )
				snprintf( sz, sizeof( sz ), "%d", std::get<int>( v ) );
			else
				snprintf( sz, sizeof( sz ), "%g", (double)std::round( AsFloat( v ) * 1000.0f ) / 1000.0 );
			return sz;
		}
	}

	float NumberAt( const Ref &r, float x1, float cy, TypeRole eRole, const At &at, bool bDead )
	{
		const kit::Of of( WhereId( r.Id(), at.eWhere ) );
		if ( at.eWhere == Where::Search )
			eRole = TypeRole::SideValue;   // its rows are lower than a page's
		const std::string s = ShownText( r ), sWhere = WhereId( r.Id(), at.eWhere );
		const float w = std::ceil( W( eRole, s.c_str() ) );
		ImGui::PushID( r.Id().c_str() );
		if ( s_sEditing == sWhere )
		{
			const float ww = ImMax( w + u( 14.0f ), u( 54.0f ) ), hh = ur( 13.0f );
			std::string sNew = PlainNumber( r );
			bool bDone = false;
			if ( EditAt( "num", ImRect( x1 - ww, std::round( cy ) - hh, x1, std::round( cy ) + hh ), &sNew, &bDone, eRole, true ) )
				CommitTyped( r, sNew );
			if ( bDone )
				EndTyping();
			ImGui::PopID();
			return x1 - ww;
		}
		const float flHalf = std::round( FontSizeOf( eRole ) * 0.5f );
		const ImRect rc( x1 - w, cy - flHalf, x1, cy + flHalf );
		const bool bType = r.IsNumber() && r.Bind().IsBound() && !bDead;
		bool bOver = false;
		if ( bType )
		{
			const ImRect rcHit( rc.Min.x - u( 4.0f ), rc.Min.y - u( 2.0f ), rc.Max.x + u( 4.0f ), rc.Max.y + u( 2.0f ) );
			const Hit h = Press( "val", rcHit );
			bOver = h.bHover;
			Fill( rcHit, Dim( Col( Role::Field2 ), kit::Hover( h.id, h.bHover ) ), 5.0f );
			if ( h.bHover )
				kit::Tip( "Click to type a number", r.GetKind() == Kind::Stepper ? "" : "Hold Shift while dragging the slider for small steps", 0.7f );
			if ( h.bPressed )
			{
				Picked( r, at );
				StartTyping( sWhere );
			}
		}
		// Beside another value (TypeRole::Control) it is as quiet as the words around it.
		DrawText( ImRect( rc.Min.x - 1.0f, rc.Min.y, rc.Max.x, rc.Max.y ), eRole, Soft( Col( eRole == TypeRole::Control && !bOver ? Role::TextBody : Role::TextPrimary ), bDead, kDeadText ), s.c_str(), TextAlign::Right );
		ImGui::PopID();
		return rc.Min.x;
	}

	namespace { float ChipGap( float flRoom ) { return ur( flRoom < kChipsApart ? 5.0f : 14.0f ); } }
	float ChipsWidth( const Ref &r, float flRoom )
	{
		float w = 0.0f;
		for ( const Option &o : r.Options() )
			w += std::ceil( W( TypeRole::Chip, o.pszLabel ) ) + ur( o.nSeverity >= 0 ? 34.0f : 20.0f ) + ( w > 0.0f ? ChipGap( flRoom ) : 0.0f );
		return w;
	}

	// ---- options side by side ---------------------------------------------------------------
	float SegmentsWidth( const Ref &r )
	{
		float w = 6.0f;
		for ( const Option &o : r.Options() )
			w += std::ceil( W( TypeRole::Control, o.pszLabel ) / Scale() ) + 22.0f;
		return w;
	}
	bool IsSegmented( const Ref &r, float flRoom )
	{
		const auto &opts = r.Options();
		if ( ( r.pE && r.pE->DropdownStyle() ) || opts.size() < 2 || opts.size() > 5 )
			return false;
		for ( const Option &o : opts )
			if ( std::string_view( o.pszLabel ? o.pszLabel : "" ).size() > 12 && !( r.pE && r.pE->SegmentedStyle() ) )
				return false;
		return SegmentsWidth( r ) < flRoom - 24.0f - ImMin( 170.0f, W( TypeRole::Label, r.Title().c_str() ) / Scale() );
	}
	int SegmentsAt( const char *pszId, const ImRect &rc, const Option *opts, size_t nOpts, int nNow, bool bDead, bool bFill )
	{
		ImGui::PushID( pszId );
		Fill( rc, Soft( Col( Role::Field1 ), bDead ), 9.0f );
		const TypeRole eRole = bFill ? TypeRole::Segment : TypeRole::Control;
		const float flIn = ur( 3.0f );
		float flSum = 0.0f;
		std::vector<float> ws;
		for ( size_t i = 0; i < nOpts; i++ )
		{
			ws.push_back( std::ceil( W( eRole, opts[ i ].pszLabel ) ) + u( bFill ? 12.0f : 22.0f ) );
			flSum += ws.back();
		}
		const float flMore = nOpts == 0 ? 0.0f : ( rc.GetWidth() - 2.0f * flIn - flSum ) / (float)nOpts;
		float x = rc.Min.x + flIn;
		std::vector<ImRect> cells;
		for ( float w : ws )
		{
			cells.push_back( ImRect( std::round( x ), rc.Min.y + flIn, std::round( x + w + flMore ), rc.Max.y - flIn ) );
			x += w + flMore;
		}
		for ( size_t i = 0; i < nOpts; i++ )
			if ( opts[ i ].nValue == nNow )
			{
				const float a = kit::Glide( Id( "tx" ), cells[ i ].Min.x - rc.Min.x, tok::kDurGlide ), b = kit::Glide( Id( "tw" ), cells[ i ].GetWidth(), tok::kDurGlide );
				Fill( ImRect( rc.Min.x + a, cells[ i ].Min.y, rc.Min.x + a + b, cells[ i ].Max.y ), bDead ? White( 0.10f ) : Col( Role::AccentSeg ), 6.0f );
			}
		int nPick = -1;
		for ( size_t i = 0; i < nOpts; i++ )
		{
			ImGui::PushID( (int)i );
			const bool bOn = opts[ i ].nValue == nNow;
			const Hit h = Press( "o", cells[ i ], !bDead );
			const float hv = kit::Hover( h.id, h.bHover && !bOn );
			Fill( cells[ i ], Dim( h.bHeld ? Col( Role::Field2 ) : Col( Role::Field1 ), hv ), 6.0f );
			DrawText( cells[ i ], eRole,
				Soft( bOn ? IM_COL32_WHITE : kit::Mix( Col( Role::TextBody ), Col( Role::TextPrimary ), hv ), bDead ), opts[ i ].pszLabel, TextAlign::Center );
			ImGui::PopID();
			if ( h.bPressed )
				nPick = (int)i;
		}
		ImGui::PopID();
		return nPick;
	}

	bool Segments( const Ref &r, const ImRect &rc, const At &at, bool bDead, bool bFill )
	{
		const kit::Of of( WhereId( r.Id(), at.eWhere ) );
		const auto &opts = r.Options();
		const int nNow = AsInt( r.Bind().Get() ), n = SegmentsAt( r.Id().c_str(), rc, opts.data(), opts.size(), nNow, bDead, bFill );
		if ( n < 0 )
			return false;
		Picked( r, at );
		if ( opts[ n ].nValue == nNow )
			return false;
		Commit( r, Value{ opts[ n ].nValue } );
		return true;
	}

	// ---- buttons ---------------------------------------------------------------------------------
	float ButtonWidth( const char *psz ) { return std::ceil( W( TypeRole::ControlStrong, psz ) / Scale() ) + 24.0f; }
	bool ButtonAt( const char *pszId, const ImRect &rc, const char *pszText, Look e, bool bDead, bool bFocus )
	{
		const Hit h = Press( pszId, rc, !bDead );
		const float hv = kit::Hover( h.id, h.bHover || bFocus );
		ImU32 colBg = kit::Mix( Col( Role::Field2 ), Col( Role::Field3 ), hv ), colText = Col( Role::TextPrimary );
		if ( e == Look::Main )
		{
			colBg = kit::Mix( Col( Role::AccentBase ), Col( Role::AccentHi ), hv );
			colText = Col( Role::Ink );
		}
		else if ( e == Look::Danger )
		{
			colBg = kit::Mix( Col( Role::Danger ), IM_COL32( 240, 140, 148, 255 ), hv );
			colText = Col( Role::Ink );
		}
		else if ( e == Look::Red )
		{
			colBg = kit::Mix( Col( Role::Field2 ), WithAlpha( Col( Role::Danger ), 0.26f ), hv );
			colText = kit::Mix( Col( Role::DangerText ), IM_COL32_WHITE, hv );
		}
		if ( h.bHeld && e == Look::Plain )
			colBg = Col( Role::FieldPress );
		if ( bDead && e == Look::Main )
			colBg = White( 0.36f );
		Fill( rc, Soft( colBg, bDead ), 8.0f );
		DrawText( rc, TypeRole::ControlStrong, Soft( colText, bDead && e != Look::Main ), pszText, TextAlign::Center );
		return h.bPressed;
	}

	void SwatchAt( const char *pszId, const ImRect &rc, const Entry &e, bool bDead )
	{
		const Hit h = Press( pszId, rc, !bDead );
		const float flR = u( rc.GetWidth() > u( 60.0f ) ? 8.0f : 5.0f );
		const Entry *pA = e.AlphaRow();
		const float a = pA ? AsFloat( pA->Binding().Get() ) : 1.0f;
		const int n = AsInt( e.Binding().Get() );
		// Blended here, so that it can be made paler as a whole.
		const auto On = [ & ]( ImU32 colUnder ) { return kit::Mix( colUnder, IM_COL32( ( n >> 16 ) & 255, ( n >> 8 ) & 255, n & 255, 255 ), ImSaturate( a ) ); };
		ImDrawList *pDl = kit::Dl();
		const int nVtx = pDl->VtxBuffer.Size;
		pDl->AddRectFilled( rc.Min, rc.Max, On( IM_COL32( 73, 78, 86, 255 ) ), flR );
		if ( a < 1.0f )
		{
			// A see-through colour lies on a checkerboard.
			const float q = ImMax( 2.0f, ur( 5.0f ) );
			ImGui::PushClipRect( kit::Inset( rc, 1.0f, 1.0f ).Min, kit::Inset( rc, 1.0f, 1.0f ).Max, true );
			for ( int j = 0; rc.Min.y + (float)j * q < rc.Max.y; j++ )
				for ( int i = j & 1; rc.Min.x + (float)i * q < rc.Max.x; i += 2 )
				{
					const ImVec2 a( rc.Min.x + (float)i * q, rc.Min.y + (float)j * q ), b( ImMin( a.x + q, rc.Max.x ), ImMin( a.y + q, rc.Max.y ) );
					const bool bCorner = ( a.x < rc.Min.x + flR || b.x > rc.Max.x - flR ) && ( a.y < rc.Min.y + flR || b.y > rc.Max.y - flR );
					if ( !bCorner )
						kit::Box( pDl, a, b, On( IM_COL32( 125, 130, 138, 255 ) ) );
				}
			ImGui::PopClipRect();
		}
		const float hv = kit::Hover( h.id, h.bHover );
		kit::Ring( rc, flR, White( 0.22f + 0.40f * hv ), u( 1.0f + 0.5f * hv ) );
		if ( bDead )
			kit::FadeVertices( pDl, nVtx, kDeadControl, 1.0f );
		if ( h.bPressed )
			Picked( &e, At{} );
	}

	// ---- the mark behind a name -----------------------------------------------------------------------
	void MarkAt( const Entry &e, const Ref &r, float x, float cy, bool bDead )
	{
		const Mark m = r.pP ? MarkOf( r ) : RowMark( e );
		if ( m == Mark::Nothing )
			return;
		const ImRect rc( std::round( x ), std::round( cy - u( 11.0f ) ), std::round( x ) + ur( 22.0f ), std::round( cy - u( 11.0f ) ) + ur( 20.0f ) );
		ImGui::PushID( r.Id().c_str() );
		const bool bLocked = r.Row()->IsResetLocked();
		const Hit h = Press( "mark", rc, !bLocked );
		ImGui::PopID();
		const float hv = kit::Hover( h.id, h.bHover );
		const std::string sParent = Reg().InheritedParent(), sDef = r.pP ? DefaultText( r ) : RowDefaultText( e );
		if ( m == Mark::Parent )
		{
			kit::ArrowUp( rc.GetCenter(), Soft( Col( Role::TextMeta ), bDead, kDeadText ) );
			if ( h.bHover )
				kit::Tip( ( "From the profile " + sParent ).c_str(), ( "This game follows it. The program's own default is " + sDef + "." ).c_str() );
			return;
		}
		if ( bLocked )
			return kit::ArrowBack( rc.GetCenter(), Soft( Col( Role::TextMeta ), bDead, kDeadText ) );
		Fill( rc, Dim( Col( Role::Field3 ), hv ), 6.0f );
		const int nVtx = kit::Dl()->VtxBuffer.Size;
		kit::ArrowBack( rc.GetCenter(), Dim( Col( Role::AccentBase ), 0.72f + 0.28f * hv ) );
		if ( bDead )
			kit::FadeVertices( kit::Dl(), nVtx, kDeadText, 1.0f );
		if ( h.bHover )
		{
			bool bParent = false;
			const std::string sWas = RowWasText( e, &bParent );
			kit::Tip( bParent ? "Set for this game" : "Changed",
				( bParent && sWas.empty() ? "Click to follow the profile " + sParent + " again."
				  : ( bParent ? "The profile " + sParent + " has " + sWas : "The default is " + sDef ) + ". Click to go back to it." ).c_str() );
		}
		if ( h.bPressed )
			ResetRow( r );
	}

	// ---- plus and minus -----------------------------------------------------------------------------
	namespace
	{
		struct { ImGuiID id = 0; double flSince = 0.0, flNext = 0.0; } s_Hold;

		void StepButton( const char *pszId, const ImRect &rc, const Ref &r, int nDir, const At &at, bool bDead )
		{
			const Hit h = Press( pszId, rc, !bDead );
			const double flNow = ImGui::GetTime();
			if ( h.bPressed )
			{
				Picked( r, at );
				s_Hold = { h.id, flNow, flNow + 0.4 };
				// What is being typed there is taken in the next frame: the step goes from it.
				if ( s_sEditing == WhereId( r.Id(), at.eWhere ) )
					s_Hold.flNext = flNow;
				else if ( !AdjustValue( r.Adjust(), nDir, false ) )
					s_Hold.id = 0;
			}
			else if ( s_Hold.id == h.id && h.id )
			{
				// Held: more of them after 0.4 s, faster and faster, in fives on a long way.
				if ( !h.bHeld && ImGui::GetActiveID() != h.id )
					s_Hold.id = 0;
				else
				{
					kit::NoteMoving();
					const double n = ( flNow - s_Hold.flSince - 0.4 ) * 1000.0;
					if ( flNow >= s_Hold.flNext && h.bHover )
					{
						const float flStep = r.StepSize() > 0.0f ? r.StepSize() : 1.0f;
						const int nTimes = n > 2600.0 && ( r.Hi() - r.Lo() ) / flStep > 200.0f ? 5 : 1;
						bool bAny = false;
						for ( int i = 0; i < nTimes; i++ )
							bAny |= AdjustValue( r.Adjust(), nDir, false );
						if ( !bAny )
							s_Hold.id = 0;
						s_Hold.flNext = n < 0.0 ? s_Hold.flSince + 0.4 : flNow + std::max( 0.030, 0.120 - n * 0.00005 );
					}
				}
			}
			const float hv = kit::Hover( h.id, h.bHover ), a = u( 8.0f ), b = u( 3.0f );
			const ImU32 col = Soft( h.bHeld ? Col( Role::FieldPress ) : kit::Mix( Col( Role::Field2 ), Col( Role::Field3 ), hv ), bDead );
			ImDrawList *pDl = kit::Dl();
			const float l = nDir < 0 ? a : b, q = nDir < 0 ? b : a;
			pDl->PathArcToFast( ImVec2( rc.Min.x + l, rc.Min.y + l ), l, 6, 9 );
			pDl->PathArcToFast( ImVec2( rc.Max.x - q, rc.Min.y + q ), q, 9, 12 );
			pDl->PathArcToFast( ImVec2( rc.Max.x - q, rc.Max.y - q ), q, 0, 3 );
			pDl->PathArcToFast( ImVec2( rc.Min.x + l, rc.Max.y - l ), l, 3, 6 );
			pDl->PathFillConvex( col );
			const ImU32 colG = Soft( kit::Mix( Col( Role::TextBody ), IM_COL32_WHITE, hv ), bDead );
			nDir < 0 ? kit::Minus( rc.GetCenter(), colG ) : kit::Plus( rc.GetCenter(), colG );
		}
	}
	// Recording new keys ends with the row it belongs to. A click anywhere else in the menu is a click on
	// that, never the new key, even if the button was already let go and it counts as recorded.
	void WatchRecording( bool bCovered )
	{
		const bool bDrawn = ImGui::GetFrameCount() - s_Recording.nFrame <= 2;
		const bool bElsewhere = bDrawn && ImGui::IsMouseClicked( 0 )
			&& std::none_of( s_Recording.rc.begin(), s_Recording.rc.end(), []( const ImRect &rc ) { return rc.Contains( ImGui::GetIO().MousePos ); } );
		if ( bElsewhere || ( keybinds::CaptureActive() && ( bCovered || !bDrawn ) ) )
			keybinds::CancelCapture();
	}

	void StopHold() { s_Hold.id = 0; }

	// ---- dropdowns --------------------------------------------------------------------------------------
	namespace
	{
		struct Drop
		{
			std::string sId;
			Where  eWhere = Where::List;
			bool   bOpen = false;
			double flAt = -1.0;            // since it opened or closed
			ImRect rcAnchor;               // its button, noted while that is drawn
			int    nSeen = -9;
			std::vector<Option> opts;
			std::vector<ListItem> items;   // of a List: what opts names, with its tag and second text
			int    nValue = 0, nFocus = -1;
			ImRect rc;
			bool   bUp = false, bPlaced = false;
			kit::Scroll scroll;
		} s_Drop;

		// The lines may change under the open list (a profile deleted elsewhere): a pick goes by number.
		bool DropStale( const Drop &d, const Ref &r )
		{
			if ( d.items.empty() )
				return r.Options().empty();
			const std::vector<ListItem> now = r.pE ? r.pE->ListItems() : std::vector<ListItem>{};
			return !std::equal( now.begin(), now.end(), d.items.begin(), d.items.end(), []( const ListItem &a, const ListItem &b ) { return a.sLabel == b.sLabel; } );
		}

		float DropWidth( const Drop &d )
		{
			float w = 0.0f, n = 0.0f;
			for ( const ListItem &i : d.items )
				w = ImMax( w, W( TypeRole::ControlStrong, i.sLabel.c_str() ) + u( 12.0f ) + TagAt( 0.0f, 0.0f, i.sTag, false ) + W( TypeRole::Control, i.sSecondary.c_str() ) );
			if ( !d.items.empty() )
				return ImMax( ImMin( u( 54.0f ) + w, u( 460.0f ) ), d.rcAnchor.GetWidth() );
			bool bNotes = false;
			for ( const Option &o : d.opts )
			{
				w = ImMax( w, W( TypeRole::ControlStrong, o.pszLabel ) );
				if ( o.pszNote && *o.pszNote )
				{
					bNotes = true;
					n = ImMax( n, W( TypeRole::Control, o.pszNote ) );
				}
			}
			const float flIn = u( 10.0f + 20.0f + 12.0f + 12.0f );
			return std::max( { bNotes ? ImMin( flIn + w + u( 18.0f ) + n, u( 460.0f ) ) : flIn + w, u( bNotes ? 380.0f : 150.0f ), d.rcAnchor.GetWidth() } );
		}
	}
	bool DropOpen() { return s_Drop.bOpen; }
	bool DropOpenFor( const Ref &r ) { return s_Drop.bOpen && s_Drop.sId == r.Id(); }
	void CloseDrop()
	{
		if ( !s_Drop.bOpen )
			return;
		s_Drop.bOpen = false;
		s_Drop.flAt = ImGui::GetTime();
	}
	void OpenDrop( const Ref &r, Where eWhere )
	{
		s_Drop = Drop{};
		s_Drop.sId = r.Id();
		s_Drop.eWhere = eWhere;
		s_Drop.bOpen = true;
		s_Drop.flAt = ImGui::GetTime();
		s_Drop.nSeen = ImGui::GetFrameCount();
		s_Drop.opts = r.Options();
		if ( r.pE && s_Drop.opts.empty() )
			s_Drop.items = r.pE->ListItems();
		for ( const ListItem &i : s_Drop.items )
			s_Drop.opts.push_back( { (int)s_Drop.opts.size(), i.sLabel.c_str() } );
		s_Drop.nValue = AsInt( r.Bind().Get() );
	}
	void HangDrop( const ImRect &rc )
	{
		s_Drop.rcAnchor = rc;
		s_Drop.nSeen = ImGui::GetFrameCount();
	}

	bool DropKeyboard()
	{
		if ( !s_Drop.bOpen )
			return false;
		const Ref r = FindRef( s_Drop.sId );
		if ( !r || DropStale( s_Drop, r ) || ImGui::GetFrameCount() - s_Drop.nSeen > 2 )
		{
			CloseDrop();
			return false;
		}
		const int nCount = (int)s_Drop.opts.size();
		const int nStep = ImGui::IsKeyPressed( ImGuiKey_DownArrow, true ) ? 1 : ImGui::IsKeyPressed( ImGuiKey_UpArrow, true ) ? -1 : 0;
		if ( ImGui::IsKeyPressed( ImGuiKey_Escape, false ) )
			CloseDrop();
		else if ( nStep )
		{
			for ( int i = 0; i < nCount && s_Drop.nFocus < 0; i++ )   // from the chosen one on
				if ( s_Drop.opts[ i ].nValue == s_Drop.nValue )
					s_Drop.nFocus = i;
			s_Drop.nFocus = std::clamp( s_Drop.nFocus + nStep, 0, nCount - 1 );
			s_Drop.scroll.Reveal( (float)s_Drop.nFocus * ur( 32.0f ), (float)( s_Drop.nFocus + 1 ) * ur( 32.0f ), 0.0f );
		}
		else if ( ImGui::IsKeyPressed( ImGuiKey_Enter, false ) || ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, false ) || ImGui::IsKeyPressed( ImGuiKey_Space, false ) )
		{
			// Not the one that is chosen already: selecting it does nothing on its page either.
			if ( s_Drop.nFocus >= 0 && s_Drop.nFocus < nCount && r.Reason().empty() && ( s_Drop.items.empty() || s_Drop.opts[ s_Drop.nFocus ].nValue != s_Drop.nValue ) )
				Commit( r, Value{ s_Drop.opts[ s_Drop.nFocus ].nValue } );
			CloseDrop();
		}
		return true;
	}

	void DrawDrop()
	{
		Drop &d = s_Drop;
		if ( d.sId.empty() || d.opts.empty() || d.rcAnchor.GetWidth() <= 0.0f )
			return;
		const double flNow = ImGui::GetTime();
		const float flDur = GetAnimations() == Animations::Full ? ( d.bOpen ? tok::kDurPopIn : tok::kDurPopOut ) : MotionDuration( tok::kDurState, Motion::Fade );
		const float t = flDur > 0.0f ? ImSaturate( (float)( flNow - d.flAt ) / flDur ) : 1.0f;
		if ( !d.bOpen && t >= 1.0f )
		{
			d = Drop{};
			return;
		}
		if ( t < 1.0f )
			kit::NoteMoving();

		const float flPad = ur( 5.0f ), flRowH = ur( 32.0f ), G = ur( 5.0f );
		const ImVec2 vAll = ImGui::GetIO().DisplaySize;
		if ( d.bOpen )
		{
			const float w = std::ceil( DropWidth( d ) ), h = 2.0f * flPad + flRowH * (float)d.opts.size();
			const float flBelow = vAll.y - 8.0f - d.rcAnchor.Max.y - G, flAbove = d.rcAnchor.Min.y - G - 8.0f;
			if ( !d.bPlaced )
				d.bUp = h > flBelow && flAbove > flBelow;
			const float hh = ImMin( h, d.bUp ? flAbove : flBelow );
			const float x = ImClamp( d.rcAnchor.Max.x - w, 8.0f, ImMax( 8.0f, vAll.x - w - 8.0f ) );
			const float y = d.bUp ? d.rcAnchor.Min.y - G - hh : d.rcAnchor.Max.y + G;
			d.rc = ImRect( std::round( x ), std::round( y ), std::round( x + w ), std::round( y + hh ) );
			if ( !d.bPlaced )
				for ( size_t i = 0; i < d.opts.size(); i++ )
					if ( d.opts[ i ].nValue == d.nValue )
					{
						d.scroll.flView = hh - 2.0f * flPad;
						d.scroll.flContent = h - 2.0f * flPad;
						d.scroll.Jump( ( (float)i + 0.5f ) * flRowH - d.scroll.flView * 0.5f );
					}
			d.bPlaced = true;
		}
		if ( !d.bPlaced )
			return;

		// It unrolls from the edge it hangs on; the text does not move with that edge.
		const float e = d.bOpen ? Ease( t ) : 1.0f - t * t, flAlpha = d.bOpen ? ImMin( 1.0f, Ease( t / 0.55f ) ) : 1.0f - t;
		const bool bMove = GetAnimations() == Animations::Full;
		const float flShift = bMove ? ( 1.0f - e ) * u( d.bUp ? 8.0f : -8.0f ) : 0.0f, flOut = u( 60.0f );
		ImGui::SetNextWindowPos( ImVec2( d.rc.Min.x - flOut, d.rc.Min.y - flOut ) );
		ImGui::SetNextWindowSize( ImVec2( d.rc.GetWidth() + 2.0f * flOut, d.rc.GetHeight() + 2.0f * flOut ) );
		ImGui::SetNextWindowFocus();
		ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( 0.0f, 0.0f ) );
		ImGui::PushStyleVar( ImGuiStyleVar_WindowBorderSize, 0.0f );
		const bool bShown = ImGui::Begin( "##e2drop", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings
			| ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoInputs );
		if ( bShown )
		{
			const kit::Of of( "d" + d.sId );
			ImDrawList *pDl = kit::Dl();
			const int nVtx = pDl->VtxBuffer.Size;
			ImRect rcClip( d.rc.Min.x - flOut, d.rc.Min.y - flOut, d.rc.Max.x + flOut, d.rc.Max.y + flOut );
			if ( bMove && e < 1.0f )
			{
				const float hh = d.rc.GetHeight() * ( 0.04f + 0.96f * e );
				if ( d.bUp ) rcClip.Min.y = d.rc.Max.y - hh; else rcClip.Max.y = d.rc.Min.y + hh;
			}
			ImGui::PushClipRect( rcClip.Min, rcClip.Max, false );
			kit::Slide in( ImVec2( 0.0f, flShift ) );
			const ImRect rc = d.rc;
			kit::Floating( pDl, rc, u( 10.0f ), Col( Role::Popup ), u( 16.0f ), u( 44.0f ), 0.42f );
			const ImVec2 m = ImGui::GetIO().MousePos;
			const ImRect rcIn = kit::Inset( rc, flPad, flPad );
			d.scroll.Step( rcIn.GetHeight(), flRowH * (float)d.opts.size(), d.bOpen && d.rc.Contains( m ) );
			ImGui::PushClipRect( ImVec2( rcIn.Min.x, ImMax( rcIn.Min.y, rcClip.Min.y ) ), ImVec2( rcIn.Max.x, ImMin( rcIn.Max.y, rcClip.Max.y ) ), true );
			float flName = 0.0f;
			for ( const Option &o : d.opts )
				flName = ImMax( flName, W( TypeRole::ControlStrong, o.pszLabel ) );
			int nPick = -1;
			kit::Slide lines( d.scroll.Rest() );
			for ( size_t i = 0; i < d.opts.size(); i++ )
			{
				const Option &o = d.opts[ i ];
				const float y = rcIn.Min.y + (float)i * flRowH - d.scroll.Pos();
				const ImRect rcRow( rcIn.Min.x, y, rcIn.Max.x, y + flRowH );
				kit::NoteItem( rcRow, "pick", d.bOpen, rcIn.Contains( rcRow.GetCenter() ) );
				const bool bOver = d.bOpen && rcRow.Contains( m ) && rcIn.Contains( m ), bOn = o.nValue == d.nValue;
				if ( bOver && ( ImGui::GetIO().MouseDelta.x != 0.0f || ImGui::GetIO().MouseDelta.y != 0.0f ) )
					d.nFocus = -1;
				if ( bOn )
					Fill( rcRow, Col( Role::Selection ), 8.0f );
				if ( bOver || (int)i == d.nFocus )
					Fill( rcRow, Col( Role::Field1 ), 8.0f );
				kit::Radio( ImVec2( rcRow.Min.x + u( 16.0f ), rcRow.GetCenter().y ), 12.0f, bOn );
				const float x = rcRow.Min.x + u( 34.0f );
				const float flTag = d.items.empty() ? 0.0f : TagAt( 0.0f, 0.0f, d.items[ i ].sTag, false );
				DrawText( ImRect( x, rcRow.Min.y, rcRow.Max.x - u( 8.0f ) - flTag, rcRow.Max.y ), TypeRole::ControlStrong, Col( Role::TextPrimary ), o.pszLabel );
				if ( !d.items.empty() )
				{
					// As on the page: the name, what it is, what it takes the rest from.
					float x2 = ImMin( x + W( TypeRole::ControlStrong, o.pszLabel ) + u( 12.0f ), rcRow.Max.x + u( 4.0f ) - flTag );
					x2 += TagAt( x2, rcRow.GetCenter().y, d.items[ i ].sTag );
					if ( rcRow.Max.x - x2 > u( 48.0f ) )
						DrawText( ImRect( x2, rcRow.Min.y, rcRow.Max.x - u( 8.0f ), rcRow.Max.y ), TypeRole::Control, Col( Role::TextBody ), d.items[ i ].sSecondary.c_str() );
				}
				if ( o.pszNote && *o.pszNote )
					DrawText( ImRect( x + flName + u( 18.0f ), rcRow.Min.y, rcRow.Max.x - u( 8.0f ), rcRow.Max.y ), TypeRole::Control, Col( Role::TextBody ), o.pszNote );
				if ( bOver && ImGui::IsMouseClicked( 0 ) )
					nPick = (int)i;
			}
			lines.End();
			ImGui::PopClipRect();
			in.End();
			ImGui::PopClipRect();
			kit::FadeVertices( pDl, nVtx, flAlpha );
			if ( nPick >= 0 )
			{
				const Ref r = FindRef( d.sId );
				d.nValue = d.opts[ nPick ].nValue;
				if ( r && r.Reason().empty() && AsInt( r.Bind().Get() ) != d.nValue )
					Commit( r, Value{ d.nValue } );
				CloseDrop();
			}
			else if ( d.bOpen && ( ClickBeside( d.rc, d.flAt ) || ( ImGui::IsMouseClicked( 1 ) && flNow > d.flAt && !d.rc.Contains( m ) ) || ( ImGui::GetIO().MouseWheel != 0.0f && !d.rc.Contains( m ) ) ) )
				CloseDrop();
		}
		ImGui::End();
		ImGui::PopStyleVar( 2 );
	}

	namespace
	{
		// The button of a dropdown; bText: only the words with a small chevron (a row's second value).
		float DropButton( const Ref &r, const std::string &sText, float x1, float cy, const At &at, bool bDead, bool bText )
		{
			const float w = std::ceil( W( TypeRole::Control, sText.c_str() ) ) + ur( bText ? 16.0f + 17.0f : 24.0f + 19.0f ), hh = ur( 15.0f );
			const ImRect rc( x1 - w, std::round( cy ) - hh, x1, std::round( cy ) + hh );
			const bool bOpen = s_Drop.bOpen && s_Drop.sId == r.Id() && s_Drop.eWhere == at.eWhere;
			ImGui::PushID( r.Id().c_str() );
			const Hit h = Press( "drop", rc, !bDead );
			ImGui::PopID();
			const float hv = kit::Hover( h.id, h.bHover || bOpen );
			if ( bText )
				Fill( rc, Dim( Col( Role::Field2 ), hv ), 8.0f );
			else
				Fill( rc, Soft( h.bHeld ? Col( Role::FieldPress ) : kit::Mix( Col( Role::Field2 ), Col( Role::Field3 ), hv ), bDead ), 8.0f );
			const float flPad = u( bText ? 8.0f : 12.0f );
			DrawText( ImRect( rc.Min.x + flPad, rc.Min.y, rc.Max.x, rc.Max.y ), TypeRole::Control,
				Soft( bText ? kit::Mix( Col( Role::TextBody ), Col( Role::TextPrimary ), hv ) : Col( Role::TextPrimary ), bDead, bText ? kDeadText : kDeadControl ), sText.c_str() );
			kit::ChevronDown( ImVec2( rc.Max.x - flPad - u( 5.0f ), rc.GetCenter().y ), Soft( Col( Role::TextMeta ), bDead ), 180.0f * kit::Glide( h.id ^ 7u, bOpen ? 1.0f : 0.0f, tok::kDurRegion ) );
			if ( bOpen )
				HangDrop( rc );
			if ( h.bPressed )
			{
				Picked( r, at );
				if ( bOpen )
					CloseDrop();
				else
				{
					OpenDrop( r, at.eWhere );
					s_Drop.rcAnchor = rc;
				}
			}
			return rc.Min.x;
		}

		// The value a row shares its line with: two choices change over on a click, more open a list,
		// a number is typed over.
		float PairAt( const Ref &r, const std::string &sSuffix, float x1, float cy, const At &at, bool bDead )
		{
			bDead |= !r.Reason().empty();
			if ( r.IsNumber() )
			{
				const float flSuffix = std::ceil( W( TypeRole::Control, sSuffix.c_str() ) );
				DrawText( ImRect( x1 - flSuffix - 1.0f, cy - u( 15.0f ), x1 + 2.0f, cy + u( 15.0f ) ), TypeRole::Control, Soft( Col( Role::TextBody ), bDead, kDeadText ), sSuffix.c_str() );
				return NumberAt( r, x1 - flSuffix, cy, TypeRole::Control, at, bDead );
			}
			const auto &opts = r.Options();
			const std::string s = ValueText( r ) + sSuffix;
			if ( opts.size() > 2 && !bDead )
				return DropButton( r, s, x1 + u( 2.0f ), cy, at, false, true );
			const float w = std::ceil( W( TypeRole::Control, s.c_str() ) );
			// Greyed it is only text, without the room of a button around it.
			const float flPad = bDead ? 0.0f : 8.0f, flOut = bDead ? 0.0f : 2.0f;
			const ImRect rc( x1 - w - u( 2.0f * flPad - flOut ), std::round( cy ) - ur( 15.0f ), x1 + u( flOut ), std::round( cy ) + ur( 15.0f ) );
			ImGui::PushID( r.Id().c_str() );
			const Hit h = Press( "pair", rc, !bDead && opts.size() == 2 );
			ImGui::PopID();
			const float hv = kit::Hover( h.id, h.bHover );
			Fill( rc, Dim( Col( Role::Field2 ), hv ), 8.0f );
			DrawText( ImRect( rc.Min.x + u( flPad ), rc.Min.y, rc.Max.x + 1.0f, rc.Max.y ), TypeRole::Control, Soft( kit::Mix( Col( Role::TextBody ), Col( Role::TextPrimary ), hv ), bDead, kDeadText ), s.c_str() );
			if ( opts.size() == 2 )
			{
				const Option &o = opts[ opts[ 0 ].nValue == AsInt( r.Bind().Get() ) ? 1 : 0 ];
				if ( h.bHover )
					kit::Tip( r.Title().c_str(), ( std::string( "Click for " ) + o.pszLabel + "." ).c_str(), 0.5f );
				if ( h.bPressed )
				{
					Picked( r, at );
					Commit( r, Value{ o.nValue } );
				}
			}
			return rc.Min.x + u( flPad );
		}

		float FactAt( const std::string &s, float x1, float cy, float flMax, bool bDead, bool bWarn = false )
		{
			const float w = ImMin( std::ceil( W( TypeRole::Fact, s.c_str() ) ), flMax );
			DrawText( ImRect( x1 - w - 1.0f, cy - u( 12.0f ), x1 + 1.0f, cy + u( 12.0f ) ), TypeRole::Fact,
				Soft( Col( bWarn ? Role::WarnText : Role::TextBody ), bDead, kDeadText ), s.c_str(), TextAlign::Right );
			return x1 - w;
		}

		float ChipsAt( const Ref &r, float x1, float cy, const At &at, bool bDead )
		{
			const auto &opts = r.Options();
			const uint32_t nMask = (uint32_t)AsInt( r.Bind().Get() );
			const float flGap = ChipGap( at.flRoom ), hh = ur( 13.0f );
			float x = x1 - ChipsWidth( r, at.flRoom );
			const float x0 = x;
			ImGui::PushID( r.Id().c_str() );
			for ( size_t i = 0; i < opts.size(); i++ )
			{
				const bool bDot = opts[ i ].nSeverity >= 0;
				const ImRect rc( x, std::round( cy ) - hh, x + std::ceil( W( TypeRole::Chip, opts[ i ].pszLabel ) ) + ur( bDot ? 34.0f : 20.0f ), std::round( cy ) + hh );
				const uint32_t nBit = 1u << (uint32_t)opts[ i ].nValue;
				const bool bOn = nMask & nBit;
				ImGui::PushID( (int)i );
				const Hit h = Press( "chip", rc, !bDead );
				ImGui::PopID();
				const float hv = kit::Hover( h.id, h.bHover ), t = kit::Glide( h.id ^ 3u, bOn ? 1.0f : 0.0f, tok::kDurState, Motion::Fade );
				Fill( rc, Soft( kit::Mix( kit::Mix( Col( Role::Field1 ), Col( Role::Field2 ), hv ), kit::Mix( Col( Role::Selection ), Col( Role::SelectionHover ), hv ), t ), bDead ), 7.0f );
				if ( bDot )
					kit::Dl()->AddCircleFilled( ImVec2( rc.Min.x + ur( 13.5f ), std::round( cy ) ), u( 4.0f ), Dim( SeverityCol( opts[ i ].nSeverity ), 0.35f + 0.65f * t ) );
				DrawText( ImRect( rc.Min.x + ( bDot ? ur( 14.0f ) : 0.0f ), rc.Min.y, rc.Max.x, rc.Max.y ), TypeRole::Chip, Soft( kit::Mix( Col( Role::TextMeta ), Col( Role::TextPrimary ), t ), bDead ), opts[ i ].pszLabel, TextAlign::Center );
				if ( at.bFocus && (int)i == s_nBankChip )
					kit::Ring( rc, u( 7.0f ), Col( Role::AccentBase ), u( 1.5f ) );
				if ( h.bPressed )
				{
					Picked( r, at );
					Commit( r, Value{ (int)( nMask ^ nBit ) } );
				}
				x = rc.Max.x + flGap;
			}
			ImGui::PopID();
			return x0;
		}

		// The keys of a binding, or "Press the new keys".
		float KeysAt( const Entry &e, float x1, float cy, const At &at, bool bDead )
		{
			keybinds::Action eArmed{};
			const bool bCapture = keybinds::CaptureActive( &eArmed ) && e.ChordAction() == keybinds::Info( eArmed ).pszId;
			ImGui::PushID( e.Id().c_str() );
			float x0 = x1;
			bool bPressed = false;
			if ( bCapture )
			{
				const char *psz = "Press the new keys";
				const float w = std::ceil( W( TypeRole::Control, psz ) ) + ur( 24.0f );
				const ImRect rc( x1 - w, std::round( cy ) - ur( 15.0f ), x1, std::round( cy ) + ur( 15.0f ) );
				bPressed = Press( "keys", rc ).bPressed;
				NoteRecording( ImRect( ImMin( rc.Min.x, x1 - u( at.flRoom ) ), cy - u( 22.0f ), x1, cy + u( 22.0f ) ) );
				Fill( rc, Black( 0.26f ), 8.0f );
				kit::Ring( rc, u( 8.0f ), Col( Role::AccentBase ), u( 1.5f ) );
				DrawText( rc, TypeRole::Control, Col( Role::AccentText ), psz, TextAlign::Center );
				x0 = rc.Min.x;
			}
			else
			{
				const std::string s = ValueToString( e.Binding().Get() );
				std::vector<std::string> parts;
				for ( size_t p = 0; p <= s.size(); )
				{
					const size_t q = ImMin( s.find( '+', p ), s.size() );
					if ( q > p )
						parts.push_back( s.substr( p, q - p ) );
					p = q + 1;
				}
				if ( parts.empty() )
					parts.push_back( "none" );
				const float flGap = ur( 5.0f ), hh = ur( 12.0f );
				float w = -flGap;
				for ( const std::string &p : parts )
					w += ur( kit::KeycapWidth( p.c_str() ) / Scale() ) + flGap;
				x0 = x1 - w;
				const Hit h = Press( "keys", ImRect( x0, cy - hh, x1, cy + hh ), !bDead );
				bPressed = h.bPressed;
				float x = x0;
				const int nVtx = kit::Dl()->VtxBuffer.Size;
				for ( const std::string &p : parts )
				{
					const float ww = ur( kit::KeycapWidth( p.c_str() ) / Scale() );
					kit::Keycap( ImRect( x, std::round( cy ) - hh, x + ww, std::round( cy ) + hh ), p.c_str(), h.bHover );
					x += ww + flGap;
				}
				if ( bDead )
					kit::FadeVertices( kit::Dl(), nVtx, kDeadControl, 1.0f );
				if ( h.bHover )
					kit::Tip( "Click, then press the new keys", "Esc keeps the old ones", 0.7f );
			}
			ImGui::PopID();
			if ( bPressed )
			{
				Picked( &e, at );
				if ( bCapture )
					keybinds::CancelCapture();
				else if ( const auto oAction = keybinds::ActionFromId( e.ChordAction() ) )
				{
					NoteRecording( ImRect( x0, cy - u( 22.0f ), x1, cy + u( 22.0f ) ) );
					keybinds::BeginCapture( *oAction );
				}
			}
			return x0;
		}

		float FieldAt( const Ref &r, float x1, float cy, const At &at, bool bDead )
		{
			std::string s = ValueToString( r.Bind().Get() );
			if ( std::holds_alternative<std::monostate>( r.Bind().Get() ) )
				s.clear();
			const std::string sWhere = WhereId( r.Id(), at.eWhere );
			const bool bEdit = s_sEditing == sWhere;
			const float w = ImClamp( std::ceil( W( TypeRole::Control, s.c_str() ) ) + u( 26.0f ), u( bEdit ? 200.0f : 120.0f ), u( ImMax( 140.0f, at.flRoom * 0.55f ) ) );
			const ImRect rc( x1 - std::ceil( w ), std::round( cy ) - ur( 15.0f ), x1, std::round( cy ) + ur( 15.0f ) );
			ImGui::PushID( r.Id().c_str() );
			if ( bEdit )
			{
				bool bDone = false;
				if ( EditAt( "text", rc, &s, &bDone, TypeRole::Control, false ) )
					Commit( r, Value{ s } );
				if ( bDone )
					EndTyping();
			}
			else
			{
				const Hit h = Press( "field", rc, !bDead );
				Fill( rc, Soft( Black( 0.26f + 0.10f * kit::Hover( h.id, h.bHover ) ), bDead ), 8.0f );
				DrawText( kit::Inset( rc, u( 12.0f ), 0.0f ), TypeRole::Control, Soft( Col( s.empty() ? Role::TextMeta : Role::TextPrimary ), bDead ), s.empty() ? "Type it" : s.c_str() );
				if ( h.bPressed )
				{
					Picked( r, at );
					StartTyping( sWhere );
				}
			}
			ImGui::PopID();
			return rc.Min.x;
		}
	}

	float Control( const Ref &r, float x1, float cy, const At &at, bool bDead )
	{
		const kit::Of of( WhereId( r.Id(), at.eWhere ) );
		const float flGap = u( 12.0f ), flLabel = W( TypeRole::Label, r.Title().c_str() ) / Scale();
		const float cw = at.flRoom;
		float x = x1;
		const Entry *pE = r.pE;
		const auto SliderW = [ & ]( float w ) { return ur( w ); };
		const auto SliderRc = [ & ]( float flX1, float w ) { return ImRect( flX1 - w, std::round( cy ) - ur( 14.0f ), flX1, std::round( cy ) + ur( 14.0f ) ); };
		if ( !r.Bind().IsBound() && r.GetKind() != Kind::Action && !IsReadOnly( r.GetKind() ) && r.GetKind() != Kind::Composite )
			return x;

		switch ( r.GetKind() )
		{
			case Kind::Switch:
			{
				const bool bOn = AsBool( r.Bind().Get() );
				const ImRect rc = SwitchRect( x1, cy, false );
				ImGui::PushID( r.Id().c_str() );
				if ( SwitchAt( "sw", rc, bOn, false, bDead ) )
				{
					Picked( r, at );
					Toggle( r );
				}
				ImGui::PopID();
				x = rc.Min.x;
				if ( const Parameter *pL = pE && bOn ? Lead( *pE ) : nullptr )
				{
					const std::string s = ValueText( pL );
					const float w = SliderW( ImClamp( ImMin( std::round( cw * 0.30f ), cw - flLabel - ( HasMore( *pE ) ? 18.0f : 0.0f )
						- ( RowMark( *pE ) != Mark::Nothing ? 30.0f : 0.0f ) - W( TypeRole::Value, s.c_str() ) / Scale() - 42.0f - 58.0f ), 64.0f, 200.0f ) );
					x -= flGap;
					SliderFor( pL, SliderRc( x, w ), at, bDead, false );
					x = NumberAt( pL, x - w - flGap, cy, TypeRole::Value, at, bDead );
				}
				break;
			}
			case Kind::Slider:
			{
				const float w = SliderW( ImClamp( std::round( ImMin( cw * 0.36f, cw - flLabel - W( TypeRole::Value, ShownText( r ).c_str() ) / Scale() - 52.0f ) ), 72.0f, 240.0f ) );
				SliderFor( r, SliderRc( x1, w ), at, bDead, false );
				x = NumberAt( r, x1 - w - flGap, cy, TypeRole::Value, at, bDead );
				break;
			}
			case Kind::Choice:
				if ( IsSegmented( r, cw ) )
				{
					const float w = ur( SegmentsWidth( r ) );
					Segments( r, ImRect( x1 - w, std::round( cy ) - ur( 15.0f ), x1, std::round( cy ) + ur( 15.0f ) ), at, bDead, false );
					x = x1 - w;
				}
				else
					x = DropButton( r, ValueText( r ), x1, cy, at, bDead, false );
				break;
			case Kind::Stepper:
			{
				const float b = ur( 30.0f ), g = ur( 2.0f ), y = std::round( cy ) - ur( 15.0f );
				ImGui::PushID( r.Id().c_str() );
				x = NumberAt( r, x1 - 2.0f * b - g - flGap, cy, TypeRole::Value, at, bDead );   // first: see StepButton()
				StepButton( "+", ImRect( x1 - b, y, x1, y + b ), r, 1, at, bDead );
				StepButton( "-", ImRect( x1 - 2.0f * b - g, y, x1 - b - g, y + b ), r, -1, at, bDead );
				ImGui::PopID();
				break;
			}
			case Kind::Action:
			{
				const bool bArmed = s_sArmedAction == r.Id();
				const bool bSide = at.eWhere == Where::Side;
				std::string sVerb = bArmed ? pE->ConfirmPrompt() : bSide ? pE->PlainVerb() : pE->Verb();
				if ( sVerb.empty() )
					sVerb = "Apply";
				const char *psz = sVerb.c_str();
				const float w = ur( ButtonWidth( psz ) );
				ImGui::PushID( r.Id().c_str() );
				const ImRect rc( x1 - w, std::round( cy ) - ur( 15.0f ), x1, std::round( cy ) + ur( 15.0f ) );
				if ( ButtonAt( "verb", rc, psz, pE->NeedsConfirm() ? Look::Red : pE->IsNextStep() || ( bSide && pE->HasNextStep() ) ? Look::Main : Look::Plain, bDead ) )
				{
					Picked( r, at );
					Activate( r, at.eWhere );
				}
				ImGui::PopID();
				x = rc.Min.x;
				break;
			}
			case Kind::Bank:
				x = ChipsAt( r, x1, cy, at, bDead );
				break;
			case Kind::Text:
				x = pE && pE->ChordStyle() ? KeysAt( *pE, x1, cy, at, bDead ) : FieldAt( r, x1, cy, at, bDead );
				break;
			case Kind::Composite:
				switch ( pE->GetCompositeKind() )
				{
					case CompositeKind::Color:
					{
						const float w = ur( 40.0f ), hh = ur( 11.0f );
						ImGui::PushID( r.Id().c_str() );
						SwatchAt( "swatch", ImRect( x1 - w, std::round( cy ) - hh, x1, std::round( cy ) + hh ), *pE, bDead );
						ImGui::PopID();
						const std::string s = ColorCode( *pE );
						x = x1 - w - flGap;
						const float ww = std::ceil( W( TypeRole::Code, s.c_str() ) );
						DrawText( ImRect( x - ww - 1.0f, cy - u( 12.0f ), x + 1.0f, cy + u( 12.0f ) ), TypeRole::Code, Soft( Col( Role::TextPrimary ), bDead, kDeadText ), s.c_str() );
						x -= ww;
						break;
					}
					case CompositeKind::Hue:
					{
						const float w = ur( ImClamp( std::round( cw * 0.42f ), 150.0f, 240.0f ) ), hh = ur( 7.0f );
						HueBar( r, ImRect( x1 - w, std::round( cy ) - hh, x1, std::round( cy ) + hh ), at, bDead );
						x = NumberAt( r, x1 - w - flGap, cy, TypeRole::Value, at, bDead );
						break;
					}
					case CompositeKind::Anchor:
					{
						const int v = AsInt( pE->Binding().Get() ), h = AsInt( pE->BindingB().Get() );
						const float d = u( 5.0f ), dh = u( 3.0f ), g = u( 3.0f ), w = 3.0f * d + 2.0f * g, y = cy - ( 3.0f * dh + 2.0f * g ) * 0.5f;
						for ( int i = 0; i < 9; i++ )
						{
							const ImVec2 a( x1 - w + (float)( i % 3 ) * ( d + g ), y + (float)( i / 3 ) * ( dh + g ) );
							kit::Dl()->AddRectFilled( a, ImVec2( a.x + d, a.y + dh ), i == v * 3 + h ? Lit( bDead ) : White( bDead ? 0.12f : 0.26f ), u( 1.0f ) );
						}
						x = FactAt( AnchorName( v, h ), x1 - w - flGap, cy, 1e4f, bDead );
						break;
					}
					default:
						x = FactAt( ValueText( r ), x1, cy, u( cw * 0.6f ), bDead );
						break;
				}
				break;
			case Kind::Facts:
			case Kind::Meter:
				// The button that makes this value stands behind it.
				if ( const Entry *pP = pE && !at.bPlain && !at.bSmall ? pE->RowPart() : nullptr; pP && pP->GetKind() == Kind::Action )
					x1 = Control( pP, x1, cy, at, !pP->DisabledReason().empty() ) - flGap;
				x = FactAt( ValueText( r ), x1, cy, u( ImMax( 80.0f, cw - flLabel - 2.0f * s_View.f.px ) ), bDead, pE && pE->Warns() );
				break;
			case Kind::Note:
				break;
		}

		// ... and what shares the line with it.
		if ( pE && !at.bPlain && !at.bSmall )
		{
			if ( pE->GetKind() != Kind::Switch )
				if ( const Parameter *pP = pE->RowParam() )
					x = PairAt( pP, "", x - flGap, cy, at, bDead );
			if ( const Entry *pP = pE->RowPart(); pP && pP->GetKind() != Kind::Action )
				x = PairAt( pP, pP->RowSuffix(), x - flGap, cy, at, bDead );
		}
		return x;
	}

	bool Activate( const Ref &r, Where eWhere )
	{
		if ( !r.Reason().empty() )
			return false;
		switch ( r.GetKind() )
		{
			case Kind::Switch:
				Toggle( r );
				return true;
			case Kind::Bank:
			{
				const auto &opts = r.Options();
				if ( opts.empty() )
					return false;
				s_nBankChip = std::clamp( s_nBankChip, 0, (int)opts.size() - 1 );
				Commit( r, Value{ (int)( (uint32_t)AsInt( r.Bind().Get() ) ^ ( 1u << (uint32_t)opts[ (size_t)s_nBankChip ].nValue ) ) } );
				return true;
			}
			case Kind::Choice:
				OpenDrop( r, eWhere );
				return true;
			case Kind::Text:
				if ( r.pE && r.pE->ChordStyle() )
				{
					if ( const auto oAction = keybinds::ActionFromId( r.pE->ChordAction() ) )
					{
						NoteRecording( ImRect() );
						keybinds::BeginCapture( *oAction );
					}
					return true;
				}
				[[fallthrough]];
			case Kind::Stepper:
			case Kind::Slider:
				StartTyping( WhereId( r.Id(), eWhere ) );
				return true;
			case Kind::Action:
				if ( r.pE->NeedsConfirm() && s_sArmedAction != r.Id() )
				{
					s_sArmedAction = r.Id();
					s_flArmedAt = (float)ImGui::GetTime();
				}
				else
				{
					s_sArmedAction.clear();
					r.pE->Invoke();
				}
				return true;
			default:
				return false;
		}
	}
}
