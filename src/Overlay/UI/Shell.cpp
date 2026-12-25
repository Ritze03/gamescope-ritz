// Shell.cpp -- the menu: its state, its keyboard and the frame. What it is made of is in ShellState.h,
// what it looks like in superdoc/features/overlay-shell.md and superdoc/ui/STYLING-GUIDE.md.
#include "Shell.h"
#include "ShellState.h"

#include "Controls.h"
#include "Peek.h"

#include "Overlay/Fonts.h"
#include "Overlay/Palette.h"
#include "Overlay/PanelAudio.h"
#include "Overlay/PanelConfig.h"
#include "Overlay/PanelDisplay.h"
#include "Overlay/PanelCursor.h"
#include "Overlay/PanelChangelog.h"
#include "Overlay/PanelDiagnostics.h"
#include "Overlay/PanelLog.h"
#include "Overlay/PanelShaders.h"
#include "Overlay/PanelSystem.h"
#include "Overlay/PanelKeybinds.h"
#include "Overlay/PanelInput.h"
#include "Overlay/FpsDisplay.h"
#include "Overlay/Crosshair.h"
#include "Overlay/Zoom.h"
#include "Overlay/Autoclicker.h"
#include "Overlay/NullBinds.h"
#include "Overlay/TrueSens.h"
#include "Overlay/PanelFrameGen.h"
#include "Overlay/PanelMotionBlur.h"
#include "Overlay/PanelLagBuffer.h"
#include "Overlay/PanelSteamOverlay.h"
#include "Overlay/Pane.h"
#include "Overlay/Pictures.h"

#include "Audio/Volume.h"
#include "Config/ConfigManager.h"
#include "Keybinds.h"
#include "SettingsOverlay.h"
#include "convar.h"
#include "steamcompmgr.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>

namespace gamescope::ui::shell
{
	namespace
	{
		constexpr float kArmTimeout = 6.0f;   // seconds

		// Asked for from another thread, done in the next frame.
		std::atomic<bool> s_bPaletteRequested{ false }, s_bLauncherRequested{ false }, s_bPaletteCloseRequested{ false };
		std::atomic<bool> s_bPreserveQueryOnNextOpen{ false };
		std::atomic<const char *> s_pszAreaRequested{ nullptr };
		std::atomic<bool> s_bOverlayHiddenNotice{ false };
		// Said to other threads.
		std::atomic<bool> s_bLauncherOnlyPublished{ false }, s_bPaletteOpenPublished{ false };
		std::atomic<uint64_t> s_ulActiveAreaHash{ 0 };
		bool s_bLayerDown = true;

		uint64_t AreaHash( std::string_view sv )
		{
			uint64_t ul = 1469598103934665603ull;
			for ( char c : sv )
			{
				ul ^= (uint64_t)(unsigned char)c;
				ul *= 1099511628211ull;
			}
			return ul;
		}
	}

	// The one list of areas. The rail's own order is RailOrder().
	void RegisterAll( Registry &reg )
	{
		PanelDisplay_RegisterAreas( reg );
		PanelShaders_RegisterArea( reg );
		PanelFrameGen_RegisterArea( reg );
		PanelMotionBlur_RegisterArea( reg );
		PanelSystem_RegisterArea( reg );
		PanelAudio_RegisterArea( reg );
		FpsDisplay_RegisterArea( reg );
		Crosshair_RegisterArea( reg );
		Zoom_RegisterArea( reg );
		PanelInput_RegisterArea( reg );
		Autoclicker_RegisterArea( reg );
		NullBinds_RegisterArea( reg );
		TrueSens_RegisterArea( reg );
		PanelDiagnostics_RegisterArea( reg );
		PanelLog_RegisterArea( reg );
		PanelChangelog_RegisterArea( reg );
		PanelConfig_RegisterAreas( reg );
		PanelCursor_RegisterArea( reg );
		PanelKeybinds_RegisterArea( reg );
		PanelSteamOverlay_RegisterArea( reg );
	}

	void OpenPalette()
	{
		CloseDrop();
		s_bPaletteOpen = true;
		if ( !s_bPreserveQueryOnNextOpen.exchange( false, std::memory_order_acq_rel ) )
			s_sPaletteQuery.clear();
		s_nPaletteSel = 0;
		s_flPaletteCaretAt = (float)ImGui::GetTime();
		// The key that opened it is not its first letter.
		ImGui::GetIO().InputQueueCharacters.resize( 0 );
	}

	void CloseShell()
	{
		if ( SettingsOverlay_IsCapturingInput() )
			SettingsOverlay_SetVisible( false );
	}

	namespace
	{
		void ResetTransient()
		{
			s_sArmedAction.clear();
			CloseDrop();
			StopHold();
			ForgetFrame();
			s_sEditing.clear();
			s_bMore = false;
			s_bPaletteOpen = false;
			s_bKeyNav = false;
			s_nInlineFocus = -1;
		}

		// ---- keyboard ------------------------------------------------------------------------------------
		bool Down( ImGuiKey k, bool bRepeat = false ) { return ImGui::IsKeyPressed( k, bRepeat ); }
		bool EnterKey() { return Down( ImGuiKey_Enter ) || Down( ImGuiKey_KeypadEnter ); }

		// V, held, takes the menu away.
		void RunPeekKey()
		{
			const ImGuiIO &io = ImGui::GetIO();
			if ( ImGui::IsKeyDown( ImGuiKey_V ) && !io.KeyCtrl && !io.KeyShift && !io.KeyAlt && !io.KeySuper && !io.WantTextInput
				&& !s_bPaletteOpen && !DropOpen() && s_sEditing.empty() && !IsModalOpen() && !keybinds::CaptureActive() )
				peek::Look();
		}

		void StepArea( int nDir )
		{
			const std::vector<const Area *> areas = Reg().RailAreas();
			int nAt = 0;
			for ( size_t i = 0; i < areas.size(); i++ )
				if ( areas[ i ]->Id() == s_sSelectedArea )
					nAt = (int)i;
			const int nNext = std::clamp( nAt + nDir, 0, (int)areas.size() - 1 );
			if ( areas.empty() || nNext == nAt )
				return;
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
				else if ( SelectedEntry() || !s_sSelectedFold.empty() || s_ulSelectedLine )
				{
					Select( nullptr );
					s_ulSelectedLine = 0;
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
			s_bKeyNav = true;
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

		// Typing goes into the query directly: ImGui's own field would take the arrows, which belong to
		// the list.
		void RunPaletteKeyboard( const std::vector<PaletteItem> &items )
		{
			if ( !s_bPaletteOpen || DropKeyboard() || !s_sEditing.empty() )
				return;
			ImGuiIO &io = ImGui::GetIO();
			if ( Down( ImGuiKey_Escape ) )
			{
				s_bPaletteOpen = false;
				return;
			}
			if ( const int nCount = (int)items.size(); nCount > 0 )
			{
				const int nUp = Down( ImGuiKey_DownArrow, true ) ? 1 : Down( ImGuiKey_UpArrow, true ) ? -1 : 0;
				s_nPaletteSel = std::clamp( s_nPaletteSel + nUp, 0, nCount - 1 );
				const std::string sId = items[ (size_t)s_nPaletteSel ].sId;
				const Ref r = FindRef( sId );
				const int nDir = Down( ImGuiKey_RightArrow, true ) ? 1 : Down( ImGuiKey_LeftArrow, true ) ? -1 : 0;
				if ( nDir && r )
					AdjustValue( r.Adjust(), nDir, io.KeyShift );
				if ( EnterKey() )
				{
					if ( s_bLauncherOnly && r && r.GetKind() == Kind::Switch )
						Toggle( r );
					else
						PaletteJump( sId );
					return;
				}
			}
			bool bTyped = false;
			for ( int i = 0; i < io.InputQueueCharacters.Size; i++ )
				if ( const ImWchar c = io.InputQueueCharacters[ i ]; c >= 0x20 && c != 0x7F )
				{
					AppendUtf8( s_sPaletteQuery, (unsigned int)c );
					bTyped = true;
				}
			io.InputQueueCharacters.resize( 0 );
			if ( Down( ImGuiKey_Backspace, true ) )
			{
				io.KeyCtrl ? PopWord( s_sPaletteQuery ) : PopUtf8( s_sPaletteQuery );
				bTyped = true;
			}
			if ( bTyped )
			{
				s_nPaletteSel = 0;
				s_flPaletteCaretAt = (float)ImGui::GetTime();
			}
		}

		// What the search finds: settings, and pages by their name.
		std::vector<PaletteItem> Items()
		{
			std::vector<PaletteItem> out = Build( Reg(), s_sPaletteQuery ), pages;
			const std::string sQ = ToLowerAscii( s_sPaletteQuery );
			for ( const Area *p : Reg().RailAreas() )
				if ( const size_t n = ToLowerAscii( p->Title() ).find( sQ ); !sQ.empty() && n != std::string::npos )
					pages.push_back( PaletteItem{ p->Id(), p->Id(), p->Title(), false, n == 0 ? kScoreExact : kScoreTitle } );
			// A page whose name begins with it stands first, another one behind the names that contain it.
			for ( const PaletteItem &pg : pages )
				out.insert( pg.nScore == kScoreExact ? out.begin() : std::find_if( out.begin(), out.end(), []( const PaletteItem &i ) { return i.nScore > kScoreTitle; } ), pg );
			if ( !sQ.empty() && out.size() > 40 )
				out.resize( 40 );
			return out;
		}
	}

	// ---- asked for from outside --------------------------------------------------------------------------
	void RequestPalette()  { s_bPaletteRequested.store( true, std::memory_order_release ); }
	float Covers( float flMenuAlpha ) { return s_bLauncherOnly ? 0.0f : flMenuAlpha * ( 1.0f - peek::Amount() ); }
	void RequestLauncher() { s_bLauncherRequested.store( true, std::memory_order_release ); }
	void RequestArea( const char *pszAreaId ) { s_pszAreaRequested.store( pszAreaId, std::memory_order_release ); }
	bool AreaActive( const char *pszAreaId ) { return pszAreaId && s_ulActiveAreaHash.load( std::memory_order_acquire ) == AreaHash( pszAreaId ); }
	bool LauncherOnlyActive() { return SettingsOverlay_IsCapturingInput() && s_bLauncherOnlyPublished.load( std::memory_order_acquire ); }
	bool PaletteActive()      { return SettingsOverlay_IsCapturingInput() && s_bPaletteOpenPublished.load( std::memory_order_acquire ); }
	void RequestClosePalette() { s_bPaletteCloseRequested.store( true, std::memory_order_release ); }
	void RequestLauncherClosePreservingQuery() { s_bPreserveQueryOnNextOpen.store( true, std::memory_order_release ); }
	void NotifyOverlayHidden() { s_bOverlayHiddenNotice.store( true, std::memory_order_release ); }

	// ---- the frame ------------------------------------------------------------------------------------------
	void Draw()
	{
		palette::EnsureThemeLoaded();
		palette::g_LiveTheme.flDarkening = g_BackgroundLiveTheme.flDarkening;
		const ImGuiIO &io = ImGui::GetIO();
		SetScale( palette::DisplayScale() );
		kit::BeginFrame();
		controls::PublishDragStateAndFlush();
		RunPeekKey();
		peek::BeginFrame();
		controls::SetClipboardHooks( &gamescope_clipboard_text, &gamescope_post_selection );
		controls::InstallImGuiClipboard();
		// The menu has its own keys: ImGui's navigation would move a second, invisible focus.
		ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;

		// Opening it again starts clean, not in the middle of a question.
		const bool bCapturing = SettingsOverlay_IsCapturingInput();
		if ( s_bOverlayHiddenNotice.exchange( false, std::memory_order_acq_rel ) || !bCapturing )
			s_bLayerDown = true;
		if ( bCapturing && s_bLayerDown )
		{
			s_bLayerDown = false;
			s_bLauncherOnly = false;
			ResetTransient();
		}
		if ( s_bPaletteRequested.exchange( false, std::memory_order_acq_rel ) )
		{
			OpenPalette();
			s_bLauncherOnly = false;
		}
		if ( s_bLauncherRequested.exchange( false, std::memory_order_acq_rel ) )
		{
			OpenPalette();
			s_bLauncherOnly = true;
		}
		if ( const char *pszArea = s_pszAreaRequested.exchange( nullptr, std::memory_order_acq_rel ) )
			if ( const Area *p = Reg().FindArea( pszArea ); p && p->Available() )
			{
				SetSelectedArea( pszArea );
				Select( nullptr );
				s_eFocusRegion = Region::Sheet;
				s_bPaletteOpen = false;
				s_bLauncherOnly = false;
			}
		if ( s_bPaletteCloseRequested.exchange( false, std::memory_order_acq_rel ) )
			s_bPaletteOpen = false;
		WatchRecording( s_bPaletteOpen || IsModalOpen() );
		s_bLauncherOnlyPublished.store( s_bLauncherOnly, std::memory_order_release );
		s_bPaletteOpenPublished.store( s_bPaletteOpen, std::memory_order_release );

		const auto Layout = [ & ]
		{
			const float flUser = palette::g_LiveTheme.flDisplayScale;
			const bool bSelected = SelectedEntry() || s_ulSelectedLine;
			s_View.f = Frame::For( io.DisplaySize.x, io.DisplaySize.y, Scale(), flUser, palette::g_LiveTheme.flOutsideMargin, Host(), bSelected );
			s_View.o = ImVec2( s_View.f.x, s_View.f.y );
			SetCompact( s_View.f.bCompact );
		};
		Layout();
		if ( s_View.f.w <= 0.0f || s_View.f.h <= 0.0f )
			return;

		if ( s_bLauncherOnly )
		{
			Reg().SyncDynamicAreas();
			Reg().SnapshotShown();
			std::vector<PaletteItem> items = Items();
			RunPaletteKeyboard( items );
			if ( !s_bPaletteOpen )
			{
				// Jumping to a row cleared bLauncherOnly: then the menu follows in the next frame.
				if ( s_bLauncherOnly )
					CloseShell();
				DrawPaletteWindow( true, items );
				TraceFrame( '.' );
				return;
			}
			DrawPaletteWindow( true, items );
			if ( !s_bPaletteOpen && s_bLauncherOnly )
				CloseShell();   // a click beside it
			DrawDrop();
			kit::DrawTip( ImGui::GetForegroundDrawList() );
			TraceFrame( 'L' );
			return;
		}
		TraceFrame( 'S' );

		RunKeyboard();
		std::vector<PaletteItem> items;
		if ( s_bPaletteOpen )
		{
			items = Items();
			RunPaletteKeyboard( items );
		}
		// Areas that rebuild themselves do it here, before anything holds a pointer into them.
		Reg().SyncDynamicAreas();
		if ( s_sSelectedArea.rfind( "audio.", 0 ) == 0 )
			gamescope::Audio::KeepPolling();
		Reg().SnapshotShown();
		if ( !s_sArmedAction.empty() && ( (float)ImGui::GetTime() - s_flArmedAt > kArmTimeout || !Reg().FindEntry( s_sArmedAction ) ) )
			s_sArmedAction.clear();
		if ( !s_sEditing.empty() && s_nEditSeen >= 0 && ImGui::GetFrameCount() - s_nEditSeen > 3 && s_nEditSeen > ImGui::GetFrameCount() - 30 )
			s_sEditing.clear();   // its field is not on the page any more

		const Area *pArea = SelectedArea();
		s_ulActiveAreaHash.store( AreaHash( pArea ? std::string_view( pArea->Id() ) : std::string_view{} ), std::memory_order_release );
		Layout();   // a key may have selected something
		const Frame &f = s_View.f;
		const ImRect rcWin = s_View.Rc( 0.0f, 0.0f, f.w, f.h );
		if ( peek::Amount() < 1.0f )
			kit::Shadow( ImGui::GetBackgroundDrawList(), rcWin, u( 16.0f ), u( 24.0f ), u( 80.0f ), 0.42f * ( 1.0f - peek::Amount() ) );

		ImGui::SetNextWindowPos( rcWin.Min );
		ImGui::SetNextWindowSize( rcWin.GetSize() );
		ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( 0.0f, 0.0f ) );
		ImGui::PushStyleVar( ImGuiStyleVar_WindowBorderSize, 0.0f );
		ImGui::PushStyleVar( ImGuiStyleVar_WindowRounding, u( 16.0f ) );
		ImGui::PushStyleColor( ImGuiCol_WindowBg, WithAlpha( Col( Role::Surface ), palette::WindowOpacity() ) );
		if ( ImGui::Begin( "##e2slab", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings
			| ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav ) && pArea )
		{
			const bool bFree = !s_bPaletteOpen && !DropOpen() && !IsModalOpen();
			const bool bUnder = f.bSide && f.bDrawer && s_View.Rc( f.SideX(), f.SideTop(), f.side, f.SideH() ).Contains( io.MousePos );
			s_bInput = bFree && !bUnder;
			// A press on the ground lets go of the selection.
			if ( Press( "ground", rcWin ).bPressed )
				Select( nullptr );
			DrawTopBar();
			DrawRail();
			DrawHeader( *pArea );
			DrawList( *pArea );
			s_bInput = bFree;
			DrawSide( *pArea );
			s_bInput = true;
			kit::Rim( rcWin, u( 16.0f ), Col( Role::Rim ) );
		}
		ImGui::End();
		ImGui::PopStyleColor();
		ImGui::PopStyleVar( 3 );

		if ( IsModalOpen() )
		{
			CloseDrop();
			s_bPaletteOpen = false;
		}
		DrawModal( rcWin );
		DrawPaletteWindow( false, items );
		DrawDrop();
		overlay::Pictures_DrawTestSheet();
		kit::DrawTip( ImGui::GetForegroundDrawList() );
	}
}
