// Dialog.cpp -- the menu's dialogs (superdoc/ui/STYLING-GUIDE.md "Dialogs") and the controls they are
// made of. One at a time, on a dark layer over the menu; PanelConfig.cpp has the bodies.
#include "Controls.h"

#include "ShellState.h"

#include "Overlay/Fonts.h"

#include <algorithm>
#include <optional>
#include <cmath>

namespace gamescope::ui
{
	using namespace shell;

	namespace
	{
		struct State
		{
			bool      bOpen = false;
			bool      bShown = false;       // still fading out after bOpen went
			double    flAt = 0.0;           // since when it opens or closes
			int       nFrame = -1;          // it opened in this one: its keys and clicks were for what is below
			ModalSpec spec;
			float     flBodyH = 0.0f;       // of the last frame: the body measures itself while it draws
		};
		State s;

		float RowH() { return ur( s_View.f.bCompact ? 38.0f : 44.0f ); }
		constexpr float kCapH = 30.0f, kPadX = 24.0f, kOptH = 32.0f;

		// Colour of the ground of a list or a text in a dialog.
		void Well( const ImRect &rc, bool bError = false )
		{
			Fill( rc, Black( 0.24f ), 9.0f );
			if ( bError )
				kit::Ring( rc, u( 9.0f ), Col( Role::Warn ), u( 1.5f ) );
		}

		std::vector<kit::Scroll> s_Scrolls;
		std::vector<ImGuiID> s_ScrollIds;
		kit::Scroll &ScrollFor( ImGuiID id )
		{
			for ( size_t i = 0; i < s_ScrollIds.size(); i++ )
				if ( s_ScrollIds[ i ] == id )
					return s_Scrolls[ i ];
			s_ScrollIds.push_back( id );
			s_Scrolls.emplace_back();
			return s_Scrolls.back();
		}
	}

	// ---- layout ----------------------------------------------------------------------------------
	RowCtx ModalNextRow( ModalBodyCtx &ctx )
	{
		return RowCtx{ ModalNextBlock( ctx, RowH() ) };
	}
	ImRect ModalNextBlock( ModalBodyCtx &ctx, float flHeightPx )
	{
		const ImRect rc( ctx.rcBody.Min.x, ctx.flCursorY, ctx.rcBody.Max.x, ctx.flCursorY + flHeightPx );
		ctx.flCursorY += flHeightPx;
		return rc;
	}

	float ModalWidthPx( float flSlabWidthPx, float flWantedBase )
	{
		return std::floor( std::min( Px( flWantedBase > 0.0f ? flWantedBase : 440.0f ), std::max( Px( 240.0f ), flSlabWidthPx - Px( 16.0f ) ) ) );
	}

	ImVec2 LargeModalPx( ImVec2 v )
	{
		const auto Of = []( float flSlab, float flPart, float flMin, float flMax )
		{
			return std::floor( std::min( std::clamp( flSlab * flPart, Px( flMin ), Px( flMax ) ), std::max( 0.0f, flSlab - Px( 16.0f ) ) ) );
		};
		return ImVec2( Of( v.x, 0.62f, 980.0f, 1500.0f ), Of( v.y, 0.75f, 660.0f, 1100.0f ) );
	}

	float LargeModalScale( ImVec2 v )
	{
		return std::min( { 1.0f, v.x / Px( 660.0f ), v.y / Px( 480.0f ) } );
	}

	bool ClickBeside( const ImRect &rc, double flOpenedAt )
	{
		const ImGuiIO &io = ImGui::GetIO();
		return ImGui::IsMouseClicked( ImGuiMouseButton_Left, false ) && ImGui::IsMousePosValid( &io.MousePos ) && !rc.Contains( io.MousePos ) && ImGui::GetTime() - flOpenedAt > io.MouseDoubleClickTime;
	}

	ModalPaneRowLayout LayOutModalPaneRow( const ImRect &rcBody, float flTopPx, int nPanes, float flFirstColBase, float flBoxHeightPx )
	{
		ModalPaneRowLayout out;
		out.nPanes = std::clamp( nPanes, 1, 2 );
		const float flGap = Px( 16.0f ), flTitleH = Px( kCapH ), flBoxH = std::max( 0.0f, flBoxHeightPx );
		const float flRoom = std::max( 0.0f, rcBody.GetWidth() - ( out.nPanes == 2 ? flGap : 0.0f ) );
		const float flCol0 = out.nPanes < 2 ? flRoom : flFirstColBase > 0.0f ? std::min( Px( flFirstColBase ), flRoom * 0.55f ) : flRoom * 0.5f;
		float x = rcBody.Min.x;
		for ( int i = 0; i < out.nPanes; ++i )
		{
			const float w = i == 0 ? flCol0 : flRoom - flCol0;
			out.rcTitle[ i ] = ImRect( x, flTopPx, x + w, flTopPx + flTitleH );
			out.rcBox[ i ]   = ImRect( x, flTopPx + flTitleH, x + w, flTopPx + flTitleH + flBoxH );
			x += w + flGap;
		}
		out.flBottom = flTopPx + flTitleH + flBoxH + Px( tok::kS );
		return out;
	}

	ModalPaneRowLayout ModalPaneRow( ModalBodyCtx &ctx, const char *const *ppszTitles, int nPanes, float flFirstColBase, float flBoxHeightBase )
	{
		float flBoxH = Px( flBoxHeightBase );
		if ( ctx.flMaxBodyPx > 0.0f )
		{
			const float flLeft = ctx.flMaxBodyPx - ( ctx.flCursorY - ctx.rcBody.Min.y ) - Px( kCapH + tok::kS );
			flBoxH = std::min( flBoxH, std::max( flLeft, Px( 96.0f ) ) );
		}
		const ModalPaneRowLayout lay = LayOutModalPaneRow( ctx.rcBody, ctx.flCursorY, nPanes, flFirstColBase, flBoxH );
		for ( int i = 0; i < lay.nPanes; ++i )
		{
			if ( ppszTitles && ppszTitles[ i ] )
				DrawText( ImRect( lay.rcTitle[ i ].Min.x + u( 2.0f ), lay.rcTitle[ i ].Min.y, lay.rcTitle[ i ].Max.x, lay.rcTitle[ i ].Max.y - u( 5.0f ) ),
					TypeRole::Title, Col( Role::TextPrimary ), ppszTitles[ i ] );
			Well( lay.rcBox[ i ] );
		}
		ctx.flCursorY = lay.flBottom;
		return lay;
	}

	static std::optional<kit::Slide> s_PaneSlide;   // of the pane between Begin and End

	ModalPane ModalPaneBegin( const ImRect &rcBox, const char *pszId )
	{
		ImGui::PushID( pszId );
		ModalPane pane;
		pane.bOpen = true;
		pane.rcInner = kit::Inset( rcBox, 0.0f, u( 6.0f ) );
		ImGui::PushClipRect( pane.rcInner.Min, pane.rcInner.Max, true );
		const kit::Scroll &sc = ScrollFor( ImGui::GetID( "scroll" ) );
		pane.flOriginY = pane.flCursorY = pane.rcInner.Min.y - sc.Pos();
		s_PaneSlide.emplace( sc.Rest() );
		return pane;
	}
	ImRect ModalPaneNextRow( ModalPane &pane, float flHeightBase )
	{
		const float h = Px( flHeightBase > 0.0f ? flHeightBase : 30.0f );
		const ImRect rc( pane.rcInner.Min.x, pane.flCursorY, pane.rcInner.Max.x, pane.flCursorY + h );
		pane.flCursorY += h;
		return rc;
	}
	void ModalPaneReveal( ModalPane &pane, const ImRect &rcRow )
	{
		ScrollFor( ImGui::GetID( "scroll" ) ).Reveal( rcRow.Min.y - pane.flOriginY, rcRow.Max.y - pane.flOriginY, u( 4.0f ) );
	}
	void ModalPaneEnd( ModalPane &pane )
	{
		s_PaneSlide.reset();
		kit::Scroll &sc = ScrollFor( ImGui::GetID( "scroll" ) );
		sc.Step( pane.rcInner.GetHeight(), pane.flCursorY - pane.flOriginY, s_bInput && ImGui::IsMouseHoveringRect( pane.rcInner.Min, pane.rcInner.Max ) );
		kit::FadeEdges( pane.rcInner, ImMin( sc.flPos, u( 18.0f ) ), ImMin( sc.Max() - sc.flPos, u( 18.0f ) ) );
		ImGui::PopClipRect();
		ImGui::PopID();
		pane = ModalPane{};
	}

	// ---- open and close --------------------------------------------------------------------------------
	void OpenModal( ModalSpec spec )
	{
		// One at a time: a dialog that asks for a second one is a bug in its body.
		IM_ASSERT( !s.bOpen && "OpenModal() called while a modal is already open" );
		if ( s.bOpen )
			return;
		s = State{};
		s.bOpen   = s.bShown = true;
		s.flAt    = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;
		s.nFrame  = ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : -1;
		s.flBodyH = RowH() * std::max( 1.0f, spec.flMinBodyRows );
		s.spec    = std::move( spec );
		s_Scrolls.clear();
		s_ScrollIds.clear();
	}
	void CloseModal()
	{
		if ( s.bOpen && ImGui::GetCurrentContext() )
			s.flAt = ImGui::GetTime();
		s.bOpen = false;
	}
	bool IsModalOpen() { return s.bOpen; }

	void DrawModal( const ImRect &rcSlab )
	{
		if ( !s.bShown )
			return;
		const bool bLive = s.bOpen, bFull = GetAnimations() == Animations::Full;
		const float flDur = bFull ? ( bLive ? tok::kDurPopIn : tok::kDurPopOut ) : MotionDuration( tok::kDurState, Motion::Fade );
		const float t = flDur > 0.0f ? ImSaturate( (float)( ImGui::GetTime() - s.flAt ) / flDur ) : 1.0f;
		if ( !bLive && t >= 1.0f )
		{
			s = State{};
			return;
		}
		if ( t < 1.0f )
			kit::NoteMoving();
		const float e = bLive ? Ease( t ) : 1.0f - t * t;
		const float flRise = bFull ? ( 1.0f - e ) * u( 10.0f ) : 0.0f;

		ImGui::SetNextWindowPos( rcSlab.Min );
		ImGui::SetNextWindowSize( rcSlab.GetSize() );
		if ( bLive )
			ImGui::SetNextWindowFocus();
		ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( 0.0f, 0.0f ) );
		ImGui::PushStyleVar( ImGuiStyleVar_WindowBorderSize, 0.0f );
		if ( ImGui::Begin( "##e2modalhost", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollWithMouse
			| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNav
			| ( bLive ? 0 : ImGuiWindowFlags_NoInputs ) ) )   // while it fades, a click is for what is under it
		{
			const bool bWas = s_bInput;
			s_bInput = bLive;
			ImGui::PushID( "e2modal" );
			ImDrawList *pDl = kit::Dl();
			const int nVtx = pDl->VtxBuffer.Size;
			Fill( rcSlab, Black( 0.46f ), 16.0f );

			// Only its rows get lower in a small window, its type keeps its size: a dialog has the room.
			const bool bType = Compact();
			SetCompact( false );
			const float flScale = Scale();
			if ( s.spec.bLarge )
				SetScale( flScale * LargeModalScale( rcSlab.GetSize() ) );
			const float flTitle = ur( 60.0f ), flFoot = ur( 68.0f );
			const ImVec2 vLarge = LargeModalPx( rcSlab.GetSize() );
			const float flMaxBody = std::max( 0.0f, ( s.spec.bLarge ? vLarge.y : rcSlab.GetHeight() - ur( 16.0f ) ) - flTitle - flFoot );
			if ( s.spec.bLarge )
				s.flBodyH = flMaxBody;
			const float w = s.spec.bLarge ? vLarge.x : ModalWidthPx( rcSlab.GetWidth(), s.spec.flWidthBase ), h = flTitle + ImMin( s.flBodyH, flMaxBody ) + flFoot;
			const ImVec2 v( std::round( rcSlab.GetCenter().x - w * 0.5f ), std::round( rcSlab.GetCenter().y - h * 0.5f ) );
			const ImRect rc( v, ImVec2( v.x + w, v.y + std::round( h ) ) );
			kit::Slide rise( ImVec2( 0.0f, flRise ) );
			kit::Floating( pDl, rc, u( 14.0f ), Col( Role::Popup ), 24.0f, 70.0f, 0.5f );

			const float flPad = ur( kPadX );
			DrawText( ImRect( rc.Min.x + flPad, rc.Min.y + ur( 20.0f ), rc.Max.x - flPad, rc.Min.y + ur( 48.0f ) ), TypeRole::Dialog, Col( Role::TextPrimary ), s.spec.sTitle.c_str() );

			ModalBodyCtx ctx;
			ctx.rcBody      = ImRect( rc.Min.x + flPad, rc.Min.y + flTitle, rc.Max.x - flPad, rc.Max.y - flFoot );
			ctx.flCursorY   = ctx.rcBody.Min.y;
			ctx.flMaxBodyPx = flMaxBody;
			if ( s.spec.fnBody )
				s.spec.fnBody( ctx );
			if ( bLive && !s.spec.bLarge )
			{
				const float flNew = std::max( ctx.flCursorY - ctx.rcBody.Min.y, u( 30.0f ) );
				if ( flNew != s.flBodyH )
					kit::NoteMoving();
				s.flBodyH = flNew;
			}

			const char *pszPrimary = s.spec.sPrimaryLabel.empty() ? "OK" : s.spec.sPrimaryLabel.c_str();
			const float y0 = rc.Max.y - ur( 20.0f ) - ur( 30.0f ), w1 = ur( ButtonWidth( pszPrimary ) ), w0 = ur( ButtonWidth( "Cancel" ) );
			const ImRect rc1( rc.Max.x - flPad - w1, y0, rc.Max.x - flPad, y0 + ur( 30.0f ) );
			const ImRect rc0( rc1.Min.x - ur( 8.0f ) - w0, y0, rc1.Min.x - ur( 8.0f ), y0 + ur( 30.0f ) );
			const bool bOk = !s.spec.fnPrimaryEnabled || s.spec.fnPrimaryEnabled();
			const bool bCancel = ButtonAt( "cancel", rc0, "Cancel" );
			const bool bGo = ButtonAt( "primary", rc1, pszPrimary, s.spec.bPrimaryDanger ? Look::Danger : Look::Main, !bOk );
			rise.End();
			kit::FadeVertices( pDl, nVtx, e );
			SetCompact( bType );
			SetScale( flScale );

			if ( bLive && s.nFrame != ImGui::GetFrameCount() )
			{
				const bool bEsc = ImGui::IsKeyPressed( ImGuiKey_Escape, false );
				// In the field of one line, too: the body has taken over what was typed.
				const bool bEnter = ( ImGui::IsKeyPressed( ImGuiKey_Enter, false ) || ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, false ) ) && !ImGui::IsAnyItemActive() && bOk;
				const bool bBackdrop = s.spec.bCloseOnBackdrop && ClickBeside( rc, s.flAt );
				// The callback may open the next dialog: this one is closed first.
				if ( bCancel || bEsc || bBackdrop )
				{
					const std::function<void()> fn = s.spec.fnCancel;
					CloseModal();
					if ( fn )
						fn();
				}
				else if ( ( bGo || bEnter ) && ( !s.spec.fnValidate || s.spec.fnValidate() ) )
				{
					const std::function<void()> fn = s.spec.fnPrimary;
					CloseModal();
					if ( fn )
						fn();
				}
			}
			ImGui::PopID();
			s_bInput = bWas;
		}
		ImGui::End();
		ImGui::PopStyleVar( 2 );
	}

	// ---- the controls ------------------------------------------------------------------------------------
	namespace controls
	{
		bool Switch( const RowCtx &row, const char *pszId, bool *pbValue )
		{
			if ( !SwitchAt( pszId, SwitchRect( row.rc.Max.x, row.rc.GetCenter().y, false ), *pbValue, false, false ) )
				return false;
			*pbValue = !*pbValue;
			return true;
		}

		bool Text( const RowCtx &row, const char *pszId, std::string *psValue, bool *pbEditing, const char *pszPlaceholder, const char *pszError )
		{
			ImGui::PushID( pszId );
			const float cy = std::round( row.rc.GetCenter().y );
			const ImRect rc( row.rc.Max.x - ur( 210.0f ), cy - ur( 15.0f ), row.rc.Max.x, cy + ur( 15.0f ) );
			bool bTaken = false;
			if ( *pbEditing )
			{
				bool bDone = false;
				bTaken = EditAt( "text", rc, psValue, &bDone, TypeRole::Code, false );
				*pbEditing = !bDone;
			}
			else
			{
				const Hit h = Press( "field", rc );
				Fill( rc, Black( 0.26f + 0.10f * kit::Hover( h.id, h.bHover ) ), 8.0f );
				DrawText( kit::Inset( rc, u( 12.0f ), 0.0f ), psValue->empty() ? TypeRole::Control : TypeRole::Code, Col( psValue->empty() ? Role::TextMeta : Role::TextPrimary ),
					psValue->empty() ? ( pszPlaceholder ? pszPlaceholder : "" ) : psValue->c_str() );
				if ( h.bPressed )
					*pbEditing = true;
			}
			if ( pszError )
				kit::Ring( rc, u( 8.0f ), Col( Role::Danger ), u( 1.5f ) );
			ImGui::PopID();
			return bTaken;
		}

		bool TextMultiline( const ImRect &rc, const char *pszId, std::string *psValue, bool bReadOnly, const char *pszPlaceholder, bool bError )
		{
			if ( rc.GetWidth() <= 0.0f || rc.GetHeight() <= 0.0f )
				return false;
			ImGui::PushID( pszId );
			if ( bError )
				kit::Ring( rc, u( 9.0f ), Col( Role::Warn ), u( 1.5f ) );
			ImGui::PushFont( FontOf( TypeRole::Code ), u( 12.0f * 1.3f ) );   // 12 px type
			ImGui::SetCursorScreenPos( rc.Min );
			ImGui::PushStyleColor( ImGuiCol_FrameBg, IM_COL32_BLACK_TRANS );
			ImGui::PushStyleColor( ImGuiCol_Text, Col( bReadOnly ? Role::TextBody : Role::TextPrimary ) );
			ImGui::PushStyleColor( ImGuiCol_TextSelectedBg, Accent( 0.35f ) );
			ImGui::PushStyleColor( ImGuiCol_NavCursor, IM_COL32_BLACK_TRANS );
			ImGui::PushStyleColor( ImGuiCol_ScrollbarBg, IM_COL32_BLACK_TRANS );
			ImGui::PushStyleColor( ImGuiCol_ScrollbarGrab, White( 0.18f ) );
			ImGui::PushStyleColor( ImGuiCol_ScrollbarGrabHovered, White( 0.28f ) );
			ImGui::PushStyleColor( ImGuiCol_ScrollbarGrabActive, White( 0.34f ) );
			ImGui::PushStyleVar( ImGuiStyleVar_FramePadding, ImVec2( u( 14.0f ), u( 12.0f ) ) );
			ImGui::PushStyleVar( ImGuiStyleVar_FrameBorderSize, 0.0f );
			ImGui::PushStyleVar( ImGuiStyleVar_ScrollbarSize, u( 8.0f ) );
			ImGui::PushStyleVar( ImGuiStyleVar_ScrollbarRounding, u( 4.0f ) );
			const auto Resize = []( ImGuiInputTextCallbackData *p )
			{
				if ( p->EventFlag == ImGuiInputTextFlags_CallbackResize )
					p->Buf = TextBufferResize( *(std::string *)p->UserData, p->BufTextLen );
				return 0;
			};
			ImGui::BeginDisabled( !s_bInput );
			const bool bEdited = ImGui::InputTextMultiline( "##ml", psValue->data(), psValue->capacity() + 1, rc.GetSize(),
				ImGuiInputTextFlags_CallbackResize | ( bReadOnly ? ImGuiInputTextFlags_ReadOnly : 0 ), Resize, psValue );
			ImGui::EndDisabled();
			ImGui::PopStyleVar( 4 );
			ImGui::PopStyleColor( 8 );
			ImGui::PopFont();
			if ( psValue->empty() && pszPlaceholder && !ImGui::IsItemActive() )
				DrawText( ImRect( rc.Min.x + u( 14.0f ), rc.Min.y + u( 12.0f ), rc.Max.x - u( 14.0f ), rc.Min.y + u( 34.0f ) ), TypeRole::Body, Col( Role::TextMeta ), pszPlaceholder );
			ImGui::PopID();
			return bEdited;
		}

		bool Segmented( const ImRect &rcGroup, const char *pszId, int *pnValue, const Option *pOptions, size_t nOptions )
		{
			const int n = SegmentsAt( pszId, rcGroup, pOptions, nOptions, *pnValue, false, true );
			if ( n < 0 || pOptions[ n ].nValue == *pnValue )
				return false;
			*pnValue = pOptions[ n ].nValue;
			return true;
		}

		bool Button( const ImRect &rc, const char *pszId, const char *pszText ) { return ButtonAt( pszId, rc, pszText ); }
		float ButtonWidthPx( const char *pszText ) { return ur( ButtonWidth( pszText ) ); }

		// ---- checkbox ----
		bool CheckboxAt( const ImRect &rc, const char *pszId, CheckState *peState, const char *pszLabel, bool bDisabled, bool bKeyFocus, const char *pszNote )
		{
			const Hit h = Press( pszId, rc, !bDisabled );
			const bool bChanged = !bDisabled && ( h.bPressed || ( bKeyFocus && s_bInput && ImGui::IsKeyPressed( ImGuiKey_Space, false ) ) );
			if ( bChanged )
				*peState = CheckNext( *peState );
			Fill( kit::Inset( rc, u( 4.0f ), 0.0f ), Dim( Col( Role::Field1 ), kit::Hover( h.id, h.bHover && !bDisabled ) ), 7.0f );
			if ( bKeyFocus )
				kit::Ring( kit::Inset( rc, u( 4.0f ), 0.0f ), u( 7.0f ), Col( Role::AccentBase ), u( 1.5f ) );
			const float a = bDisabled ? 0.5f : 1.0f;
			const ImVec2 p( rc.Min.x + ur( 10.0f ), std::round( rc.GetCenter().y ) - ur( 8.0f ) );
			const ImRect rcBox( p, ImVec2( p.x + ur( 16.0f ), p.y + ur( 16.0f ) ) );
			const ImU32 ink = Dim( Col( Role::Ink ), a );
			if ( *peState == CheckState::Off )
				kit::Ring( rcBox, u( 4.0f ), White( 0.34f * a ), u( 1.5f ) );
			else
			{
				Fill( rcBox, Dim( Col( Role::AccentBase ), a ), 4.0f );
				if ( *peState == CheckState::On )
				{
					ImDrawList *pDl = kit::Dl();
					pDl->PathLineTo( ImVec2( p.x + u( 4.0f ), p.y + u( 8.2f ) ) );
					pDl->PathLineTo( ImVec2( p.x + u( 6.9f ), p.y + u( 11.1f ) ) );
					pDl->PathLineTo( ImVec2( p.x + u( 12.1f ), p.y + u( 5.0f ) ) );
					pDl->PathStroke( ink, 0, u( 2.0f ) );
				}
				else
					Fill( ImRect( p.x + u( 4.0f ), p.y + u( 7.0f ), p.x + u( 12.0f ), p.y + u( 9.0f ) ), ink );
			}
			const float x0 = rcBox.Max.x + u( 10.0f ), x1 = rc.Max.x - u( 8.0f ), xn = x0 + std::ceil( MeasureText( TypeRole::Control, pszLabel ? pszLabel : "" ).x ) + u( 10.0f );
			if ( pszLabel )
				DrawText( ImRect( x0, rc.Min.y, x1, rc.Max.y ), TypeRole::Control, Dim( Col( Role::TextPrimary ), a ), pszLabel );
			if ( pszNote && *pszNote && xn < x1 )
				DrawText( ImRect( xn, rc.Min.y, x1, rc.Max.y ), TypeRole::Meta, Dim( Col( Role::TextMeta ), a ), pszNote );
			return bChanged;
		}

		// ---- a list to choose from ----
		bool ListBox( const ImRect &rcBody, const char *pszId, int *pnSelected, const ListBoxItem *pItems, size_t nItems, std::vector<bool> *pMulti, int nExclusive )
		{
			bool bChanged = false;
			const int nCount = (int)nItems;
			const bool bMulti = pMulti && pMulti->size() == nItems;
			const ImRect rcIn = kit::Inset( rcBody, u( 6.0f ), u( 6.0f ) );
			const float h = ur( kOptH );
			ImGui::PushID( pszId );
			kit::Scroll &sc = ScrollFor( ImGui::GetID( "scroll" ) );
			ImGuiStorage *pStorage = ImGui::GetStateStorage();
			const ImGuiID idAnchor = ImGui::GetID( "anchor" );
			const auto Click = [ & ]( int i, bool bCtrl )
			{
				if ( bMulti )
				{
					const std::vector<bool> before = *pMulti;
					int nAnchor = pStorage->GetInt( idAnchor, -1 );
					if ( nAnchor < 0 )
						nAnchor = *pnSelected;
					ListBoxMultiClick( *pMulti, i, bCtrl, nExclusive, ImGui::GetIO().KeyShift, &nAnchor );
					pStorage->SetInt( idAnchor, nAnchor );
					bChanged |= before != *pMulti;
				}
				bChanged |= *pnSelected != i;
				*pnSelected = i;
			};

			const bool bOver = s_bInput && ImGui::IsMouseHoveringRect( rcBody.Min, rcBody.Max );
			if ( bOver && !ImGui::IsAnyItemActive() )
			{
				constexpr struct { ImGuiKey k; ListBoxNav e; } kKeys[] = { { ImGuiKey_DownArrow, ListBoxNav::Down }, { ImGuiKey_UpArrow, ListBoxNav::Up }, { ImGuiKey_Home, ListBoxNav::Home }, { ImGuiKey_End, ListBoxNav::End } };
				for ( const auto &key : kKeys )
					if ( ImGui::IsKeyPressed( key.k ) )
						if ( const int n = ListBoxStep( *pnSelected, nCount, key.e ); n >= 0 && n != *pnSelected )
						{
							Click( n, false );
							sc.Reveal( (float)n * h, (float)( n + 1 ) * h, 0.0f );
						}
			}
			sc.Step( rcIn.GetHeight(), h * (float)nCount, bOver );
			ImGui::PushClipRect( rcIn.Min, rcIn.Max, true );
			kit::Slide lines( sc.Rest() );
			for ( int i = 0; i < nCount; ++i )
			{
				const float y = rcIn.Min.y + h * (float)i - sc.Pos();
				if ( y > rcIn.Max.y || y + h < rcIn.Min.y )
					continue;
				const ImRect rc( rcIn.Min.x, y, rcIn.Max.x, y + h );
				ImGui::PushID( i );
				const Hit hit = Press( "o", rc );
				if ( hit.bPressed )
					Click( i, ImGui::GetIO().KeyCtrl );
				const bool bOn = bMulti ? (bool)( *pMulti )[ (size_t)i ] : i == *pnSelected;
				if ( bOn )
					Fill( rc, Col( Role::Selection ), 8.0f );
				Fill( rc, Dim( Col( Role::Field1 ), kit::Hover( hit.id, hit.bHover ) ), 8.0f );
				kit::Radio( ImVec2( rc.Min.x + u( 16.0f ), rc.GetCenter().y ), 12.0f, bOn );
				const ListBoxItem &item = pItems[ i ];
				float x = rc.Min.x + u( 34.0f ), x1 = rc.Max.x - u( 10.0f );
				const char *pszLabel = item.pszLabel ? item.pszLabel : "";
				if ( item.pszTag && *item.pszTag )
				{
					// Behind the name, as on the page.
					const float wT = std::ceil( MeasureText( TypeRole::Meta, item.pszTag ).x ) + ur( 16.0f );
					const float xT = std::round( ImMin( x + MeasureText( TypeRole::ControlStrong, pszLabel ).x + u( 10.0f ), x1 - wT ) ), cy = std::round( rc.GetCenter().y );
					const ImRect rcT( xT, cy - ur( 10.0f ), xT + wT, cy + ur( 10.0f ) );
					Fill( rcT, Accent( 0.18f ), 5.0f );
					DrawText( rcT, TypeRole::Meta, Col( Role::AccentText ), item.pszTag, TextAlign::Center );
					DrawText( ImRect( x, rc.Min.y, xT - u( 6.0f ), rc.Max.y ), TypeRole::ControlStrong, Col( Role::TextPrimary ), pszLabel );
					x = rcT.Max.x;
					pszLabel = "";
				}
				if ( item.pszSecondary && *item.pszSecondary )
				{
					// The name goes first; what it inherits only where there is room.
					const float w2 = MeasureText( TypeRole::Meta, item.pszSecondary ).x;
					if ( x + MeasureText( TypeRole::ControlStrong, pszLabel ).x + u( 12.0f ) + w2 <= x1 )
					{
						DrawText( ImRect( x1 - w2 - 1.0f, rc.Min.y, x1, rc.Max.y ), TypeRole::Meta, Col( Role::TextMeta ), item.pszSecondary );
						x1 -= w2 + u( 12.0f );
					}
				}
				DrawText( ImRect( x, rc.Min.y, x1, rc.Max.y ), TypeRole::ControlStrong, Col( Role::TextPrimary ), pszLabel );
				ImGui::PopID();
			}
			lines.End();
			kit::FadeEdges( rcIn, ImMin( sc.flPos, u( 18.0f ) ), ImMin( sc.Max() - sc.flPos, u( 18.0f ) ) );
			ImGui::PopClipRect();
			ImGui::PopID();
			return bChanged;
		}
	}
}
