// The keys of the open menu: what they do is in superdoc/features/overlay-shell.md.
#include "ShellState.h"

#include "Controls.h"
#include "Shell.h"

#include "SettingsOverlay.h"

#include <algorithm>
#include <string>
#include <vector>

namespace gamescope::ui::shell
{
	namespace
	{
		void StepArea( int nDir )
		{
			const std::vector<const Area *> areas = Reg().RailAreas();
			int nAt = 0;
			if ( areas.empty() )
				return;
			for ( size_t i = 0; i < areas.size(); i++ )
				if ( areas[ i ]->Id() == s_sSelectedArea )
					nAt = (int)i;
			const int n = (int)areas.size(), nNext = ( nAt + nDir + n ) % n;   // round at both ends
			SetSelectedArea( areas[ (size_t)nNext ]->Id() );
			Select( nullptr );
		}

		void StepRow( const Area &area, int nDir )
		{
			const std::vector<ListStop> stops = ListStops( area );
			if ( stops.empty() )
				return;
			int nAt = -1;
			for ( size_t i = 0; i < stops.size(); i++ )
				if ( s_sSelectedFold.empty() ? stops[ i ].pE && stops[ i ].pE->Id() == s_sSelectedEntry : stops[ i ].sFold == s_sSelectedFold )
					nAt = (int)i;
			const int nLast = (int)stops.size() - 1;
			const ListStop &to = stops[ (size_t)( nAt < 0 ? ( nDir > 0 ? 0 : nLast ) : std::clamp( nAt + nDir, 0, nLast ) ) ];
			Select( to.pE );
			s_sSelectedFold = to.sFold;
			s_bReveal = true;
		}

		// Left and right on one setting. False: it did not move.
		bool StepValue( const Ref &r, int nDir, bool bFine )
		{
			if ( !r.Reason().empty() )
				return false;
			if ( r.GetKind() == Kind::Bank )
			{
				const int n = std::clamp( s_nBankChip + nDir, 0, std::max( 0, (int)r.Options().size() - 1 ) );
				const bool bMoved = n != s_nBankChip;
				s_nBankChip = n;
				return bMoved;
			}
			if ( const Parameter *pL = r.pE && AsBool( r.pE->Binding().IsBound() ? r.pE->Binding().Get() : Value{} ) ? Lead( *r.pE ) : nullptr )
				return AdjustValue( Adjustable::Of( *pL ), nDir, bFine );
			return AdjustValue( r.Adjust(), nDir, bFine );
		}
	}

	void RunKeyboard()
	{
		const ImGuiIO &io = ImGui::GetIO();
		if ( IsModalOpen() )
			return;
		if ( io.KeyCtrl && Down( ImGuiKey_F ) )
			return OpenPalette();
		if ( s_bPaletteOpen )
			return;   // RunPaletteKeyboard() has the keys
		if ( DropKeyboard() )
			return;
		// The side buttons walk the pages, whatever had the keyboard; not in the middle of a drag.
		if ( const int nWalk = ImGui::IsMouseClicked( kMouseBack ) ? -1 : ImGui::IsMouseClicked( kMouseForward ) ? 1 : 0; nWalk && !ImGui::IsMouseDown( 0 ) )
		{
			s_sEditing.clear();
			ImGui::ClearActiveID();
			WalkPages( nWalk );
			return;
		}
		// Keys of the text that is being typed, not of the menu.
		const bool bTyping = !s_sEditing.empty() || io.WantTextInput;
		if ( !bTyping && Down( ImGuiKey_Slash ) && ( io.KeyCtrl || io.KeyShift ) )
		{
			s_bMore = SelectedEntry() && !s_bMore;
			return;
		}
		if ( !bTyping && io.KeyCtrl && Down( ImGuiKey_I ) )
			return SetHost( (SideHost)( ( (int)Host() + 1 ) % 3 ) );
		if ( !bTyping && io.KeyCtrl && Down( ImGuiKey_LeftArrow, true ) )
			return StepArea( -1 );
		if ( !bTyping && io.KeyCtrl && Down( ImGuiKey_RightArrow, true ) )
			return StepArea( 1 );
		if ( !bTyping && io.KeyAlt && !io.KeyCtrl )
		{
			// Never on to the value of the selected row.
			if ( const int nWalk = Down( ImGuiKey_LeftArrow, true ) ? -1 : Down( ImGuiKey_RightArrow, true ) ? 1 : 0 )
			{
				WalkPages( nWalk );
				return;
			}
		}
		if ( !bTyping && io.KeyCtrl && Down( ImGuiKey_D ) )
		{
			if ( const Entry *pE = SelectedEntry() )
			{
				ResetRow( pE );
				for ( size_t i = 0; i < pE->ParamCount(); ++i )
					ResetRow( &pE->ParamAt( i ) );
			}
			return;
		}
		if ( !bTyping && LogKeys() )
			return;
		const bool bNav = SettingsOverlay_IsShellKeyboardNavEnabled();
		if ( bNav && !io.KeyCtrl && !ImGui::IsAnyItemActive() && Down( ImGuiKey_Tab ) )
		{
			s_eFocusRegion = (Region)( ( (int)s_eFocusRegion + ( io.KeyShift ? 2 : 1 ) ) % 3 );
			s_bKeyNav = true;
			return;
		}
		if ( Down( ImGuiKey_Escape ) )
		{
			// One thing at a time: a question, typing, the selection, the menu.
			if ( !s_sArmedAction.empty() )
				s_sArmedAction.clear();
			else if ( !s_sEditing.empty() || ImGui::IsAnyItemActive() )
			{
				s_sEditing.clear();
				ImGui::ClearActiveID();
			}
			else if ( SelectedEntry() || !s_sSelectedFold.empty() || s_LogSel.Any() )
			{
				Select( nullptr );
				s_LogSel.Clear();
			}
			else
				CloseShell();
			return;
		}
		if ( !bNav || io.KeyCtrl || ImGui::IsAnyItemActive() || !s_sEditing.empty() )
			return;

		const int nUp = Down( ImGuiKey_DownArrow, true ) ? 1 : Down( ImGuiKey_UpArrow, true ) ? -1 : 0;
		const int nDir = Down( ImGuiKey_RightArrow, true ) ? 1 : Down( ImGuiKey_LeftArrow, true ) ? -1 : 0;
		const bool bGo = Down( ImGuiKey_Space ) || EnterKey();
		if ( !nUp && !nDir && !bGo )
			return;
		s_bKeyNav = s_bKeyAct = true;
		if ( s_eFocusRegion == Region::Rail )
		{
			if ( nUp )
				StepArea( nUp );
			if ( nDir > 0 )
				s_eFocusRegion = Region::Sheet;
			return;
		}
		const Area *pArea = SelectedArea();
		const Entry *pE = SelectedEntry();
		if ( s_eFocusRegion == Region::Inspector )
		{
			const std::vector<Ref> rows = pE ? SideRows( *pE ) : std::vector<Ref>{};
			if ( !pE )
			{
				if ( nDir < 0 )
					s_eFocusRegion = Region::Sheet;
				return;
			}
			s_nInspectorFocus = std::clamp( s_nInspectorFocus + nUp, 0, std::max( 0, (int)rows.size() - 1 ) );
			const Ref r = rows.empty() ? Ref( pE ) : rows[ (size_t)s_nInspectorFocus ];
			if ( bGo )
			{
				if ( IsReadOnly( r.GetKind() ) && pE->InspectorVerbShown() )
					pE->InvokeInspectorVerb();
				else
					Activate( r, Where::Side );
			}
			else if ( nDir && !StepValue( r, nDir, io.KeyShift ) && nDir < 0 )
				s_eFocusRegion = Region::Sheet;   // nothing more to the left: back to the page
			return;
		}
		if ( !pArea )
			return;
		if ( !s_sSelectedFold.empty() && ( nDir || bGo ) )
		{
			for ( const CardView &c : pArea->Cards() )
				if ( c.sName == s_sSelectedFold && ( bGo || FoldOpen( *pArea, c ) == ( nDir < 0 ) ) )
					ToggleFold( *pArea, c );
			return;
		}
		const std::vector<Ref> rows = pE && s_View.f.bInline ? SideRows( *pE ) : std::vector<Ref>{};
		if ( nUp > 0 && s_nInlineFocus + 1 < (int)rows.size() )
		{
			s_nInlineFocus++;
			s_bReveal = true;
			return;
		}
		if ( nUp < 0 && s_nInlineFocus >= 0 )
		{
			s_nInlineFocus--;
			s_bReveal = true;
			return;
		}
		if ( nUp )
			return StepRow( *pArea, nUp );
		if ( !pE )
			return;
		const Ref r = s_nInlineFocus >= 0 && s_nInlineFocus < (int)rows.size() ? rows[ (size_t)s_nInlineFocus ] : Ref( pE );
		if ( bGo )
			Activate( r, Where::List );
		else if ( !StepValue( r, nDir, io.KeyShift ) && nDir < 0 )
			s_nInlineFocus = -1;
	}
}
