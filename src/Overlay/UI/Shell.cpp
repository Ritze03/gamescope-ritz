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
		Registry *s_pRegistry = nullptr;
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

		ConVar<int> cv_overlay_e2_host(
			"overlay_e2_host", 0,
			"The menu's right column: 0 always, 1 only with a selected row, 2 never. Same three Ctrl+I cycles." );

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

		const Area *AreaOwning( const Entry *pEntry )
		{
			for ( size_t a = 0; pEntry && a < Reg().AreaCount(); ++a )
				for ( size_t i = 0; i < Reg().AreaAt( a ).EntryCount(); ++i )
					if ( &Reg().AreaAt( a ).EntryAt( i ) == pEntry )
						return &Reg().AreaAt( a );
			return nullptr;
		}
	}

	Registry &Reg()
	{
		if ( !s_pRegistry )
		{
			s_pRegistry = new Registry();
			RegisterAll( *s_pRegistry );
			s_pRegistry->SelfTest();
			if ( s_pRegistry->AreaCount() )
				SetSelectedArea( s_pRegistry->AreaAt( 0 ).Id() );
		}
		return *s_pRegistry;
	}

	// ---- one setting ---------------------------------------------------------------------------------
	std::string Ref::Reason() const
	{
		if ( pE )
			return pE->DisabledReason();
		const std::string s = pP->DisabledReason();
		return s.empty() && pP->Owner() ? pP->Owner()->DisabledReason() : s;
	}

	Ref FindRef( const std::string &sId )
	{
		if ( const Entry *p = Reg().FindEntry( sId ) )
			return p;
		return Reg().FindParam( sId );
	}

	int AsInt( const Value &v )
	{
		if ( const int *p = std::get_if<int>( &v ) )     return *p;
		if ( const float *p = std::get_if<float>( &v ) ) return (int)std::lround( *p );
		if ( const bool *p = std::get_if<bool>( &v ) )   return *p;
		return 0;
	}
	float AsFloat( const Value &v )
	{
		const float *p = std::get_if<float>( &v );
		return p ? *p : (float)AsInt( v );
	}
	bool AsBool( const Value &v ) { return AsInt( v ) != 0; }

	const char *AnchorName( int nVert, int nHoriz )
	{
		constexpr const char *k[ 3 ][ 3 ] = { { "Top left", "Top", "Top right" }, { "Left", "Middle", "Right" }, { "Bottom left", "Bottom", "Bottom right" } };
		return k[ std::clamp( nVert, 0, 2 ) ][ std::clamp( nHoriz, 0, 2 ) ];
	}

	const char *OptionLabel( const Ref &r, int nValue )
	{
		for ( const Option &o : r.Options() )
			if ( o.nValue == nValue && o.pszLabel )
				return o.pszLabel;
		return "";
	}

	std::string ColorCode( const Entry &e, int nRgb, float flAlpha )
	{
		char sz[ 16 ];
		if ( e.AlphaRow() )
			snprintf( sz, sizeof( sz ), "#%06X%02X", nRgb & 0xFFFFFF, (int)std::lround( std::clamp( flAlpha, 0.0f, 1.0f ) * 255.0f ) );
		else
			snprintf( sz, sizeof( sz ), "#%06X", nRgb & 0xFFFFFF );
		return sz;
	}
	std::string ColorCode( const Entry &e )
	{
		const Entry *pA = e.AlphaRow();
		return ColorCode( e, AsInt( e.Binding().Get() ), pA ? AsFloat( pA->Binding().Get() ) : 1.0f );
	}

	std::string ValueTextOf( const Ref &r, const Value &v )
	{
		if ( std::holds_alternative<bool>( v ) )
			return std::get<bool>( v ) ? "On" : "Off";
		if ( r.GetKind() == Kind::Choice )
			return OptionLabel( r, AsInt( v ) );
		if ( r.GetKind() == Kind::Bank )
		{
			std::string s;
			for ( const Option &o : r.Options() )
				if ( (uint32_t)AsInt( v ) & ( 1u << (uint32_t)o.nValue ) )
					s += ( s.empty() ? "" : ", " ) + std::string( o.pszLabel );
			return s.empty() ? "None" : s;
		}
		if ( r.Is( CompositeKind::Hue ) )
			return std::to_string( AsInt( v ) ) + "°";
		if ( r.Is( CompositeKind::Color ) )
			return ColorCode( *r.pE, AsInt( v ), r.pE->AlphaRow() ? AsFloat( r.pE->AlphaRow()->Binding().Get() ) : 1.0f );
		// 0 can be a word ("Unlimited"); a unit is always appended, never part of the value.
		if ( !r.ZeroWord().empty() && ( std::holds_alternative<int>( v ) || std::holds_alternative<float>( v ) ) && AsFloat( v ) == 0.0f )
			return r.ZeroWord();
		if ( r.pE && r.pE->ValueTextOf() )
			return r.pE->ValueTextOf()( v );
		std::string s = ValueToString( v );
		if ( !s.empty() && !r.Unit().empty() )
			s += " " + r.Unit();
		return s;
	}

	std::string ValueText( const Ref &r )
	{
		const Kind k = r.GetKind();
		if ( r.pE && ( k == Kind::Facts || k == Kind::Note ) )
			return r.pE->SummaryText();
		if ( r.pE && k == Kind::Meter )
		{
			char sz[ 32 ];
			snprintf( sz, sizeof( sz ), "%.0f%s", r.pE->Scalar(), r.Unit().c_str() );
			return sz;
		}
		if ( r.Is( CompositeKind::Anchor ) )
			return AnchorName( AsInt( r.Bind().Get() ), AsInt( r.pE->BindingB().Get() ) );
		if ( r.Is( CompositeKind::Graph ) || r.Is( CompositeKind::Strip ) )
			return r.pE->SummaryText();
		if ( r.Is( CompositeKind::List ) )
		{
			const std::vector<ListItem> items = r.pE->ListItems();
			const int n = AsInt( r.Bind().Get() );
			return n >= 0 && n < (int)items.size() ? ( items[ (size_t)n ].sTag.empty() ? "" : items[ (size_t)n ].sTag + " " ) + items[ (size_t)n ].sLabel : std::string();
		}
		return r.Bind().IsBound() ? ValueTextOf( r, r.Bind().Get() ) : std::string();
	}

	std::string DefaultText( const Ref &r )
	{
		if ( !r.HasDefault() )
			return {};
		if ( r.Is( CompositeKind::Anchor ) )
			return AnchorName( AsInt( r.Default() ), AsInt( r.pE->DefaultValueB() ) );
		if ( r.Is( CompositeKind::Color ) )
			if ( const Entry *pA = r.pE->AlphaRow() )
				return ColorCode( *r.pE, AsInt( r.Default() ), AsFloat( pA->DefaultValue() ) );
		return ValueTextOf( r, r.Default() );
	}

	std::string PaletteValueText( const std::string &sId )
	{
		const Ref r = FindRef( sId );
		return !r || r.GetKind() == Kind::Action ? std::string() : ValueText( r );
	}

	// ---- marks -----------------------------------------------------------------------------------------
	bool InGameProfile() { return !Reg().InheritedParent().empty(); }

	Mark MarkOf( const Ref &r )
	{
		if ( !r.Bind().IsBound() || IsReadOnly( r.GetKind() ) || r.GetKind() == Kind::Action )
			return Mark::Nothing;
		const InheritState e = r.pE ? Reg().KeyStateFor( *r.pE ) : Reg().KeyStateFor( *r.pP );
		if ( e == InheritState::Overridden )
			return Mark::Own;
		if ( !r.HasDefault() || r.AtDefault() )
			return Mark::Nothing;
		return e == InheritState::Inherited ? Mark::Parent : Mark::Own;
	}

	const Parameter *Lead( const Entry &e )
	{
		if ( e.GetKind() == Kind::Switch )
			for ( size_t i = 0; i < e.ParamCount(); i++ )
				if ( const Parameter &p = e.ParamAt( i ); p.IsOnRow() && p.GetKind() == Kind::Slider )
					return &p;
		return nullptr;
	}

	Mark RowMark( const Entry &e )
	{
		const Parameter *pL = AsBool( e.Binding().IsBound() ? e.Binding().Get() : Value{} ) ? Lead( e ) : nullptr;
		const Mark m[] = { MarkOf( &e ), pL ? MarkOf( pL ) : Mark::Nothing, e.AlphaRow() ? MarkOf( e.AlphaRow() ) : Mark::Nothing };
		for ( Mark w : { Mark::Own, Mark::Parent } )
			for ( Mark x : m )
				if ( x == w )
					return w;
		return Mark::Nothing;
	}

	std::string RowDefaultText( const Entry &e )
	{
		std::string s = DefaultText( &e );
		if ( const Parameter *p = Lead( e ); p && p->HasDefault() )
			s += ( s.empty() ? "" : ", " ) + DefaultText( p );
		return s;
	}

	void ResetRow( const Ref &r )
	{
		const auto One = []( const Ref &q )
		{
			if ( MarkOf( q ) != Mark::Own )
				return;
			const InheritState e = q.pE ? Reg().KeyStateFor( *q.pE ) : Reg().KeyStateFor( *q.pP );
			if ( e == InheritState::Overridden && Reg().ResetKeyToInherited( q.Key() ) )
				return;
			q.pE ? q.pE->ResetToDefault() : q.pP->ResetToDefault();
		};
		One( r );
		if ( !r.pE )
			return;
		if ( const Parameter *p = Lead( *r.pE ) )
			One( p );
		if ( const Entry *p = r.pE->AlphaRow() )
			One( p );
	}

	std::vector<Ref> ChangedOn( const Area &area )
	{
		std::vector<Ref> out;
		const auto Add = [ & ]( const Ref &r )
		{
			// In a game's profile only what is set for it counts, not what holds for every game.
			const InheritState e = r.pE ? Reg().KeyStateFor( *r.pE ) : Reg().KeyStateFor( *r.pP );
			if ( MarkOf( r ) == Mark::Own && ( !InGameProfile() || e == InheritState::Overridden ) )
				out.push_back( r );
		};
		for ( size_t i = 0; i < area.EntryCount(); i++ )
		{
			const Entry &e = area.EntryAt( i );
			Add( &e );
			for ( size_t p = 0; p < e.ParamCount(); p++ )
				Add( &e.ParamAt( p ) );
		}
		return out;
	}

	std::vector<Ref> SideRows( const Entry &e )
	{
		std::vector<Ref> out;
		const Parameter *pLead = Lead( e );
		for ( size_t i = 0; i < e.ParamCount(); i++ )
			if ( &e.ParamAt( i ) != pLead )
				out.push_back( &e.ParamAt( i ) );
		for ( const Entry *p : e.Parts() )
			out.push_back( p );
		return out;
	}
	bool HasMore( const Entry &e ) { return !SideRows( e ).empty(); }

	// ---- selection ---------------------------------------------------------------------------------------
	const Area *SelectedArea()
	{
		if ( const Area *p = Reg().FindArea( s_sSelectedArea ); p && p->Available() )
			return p;
		for ( size_t i = 0; i < Reg().AreaCount(); ++i )
			if ( Reg().AreaAt( i ).Available() )
				return &Reg().AreaAt( i );
		return nullptr;
	}

	bool GroupOpen( RailGroup e ) { return std::find( s_OpenGroups.begin(), s_OpenGroups.end(), e ) != s_OpenGroups.end(); }
	void ToggleGroup( RailGroup e )
	{
		if ( GroupOpen( e ) )
			std::erase( s_OpenGroups, e );
		else
		{
			if ( config::LiveSettings().overlay.rail_one_open )
				s_OpenGroups.clear();
			s_OpenGroups.push_back( e );
		}
	}

	void SetSelectedArea( const std::string &sAreaId )
	{
		if ( s_sSelectedArea != sAreaId )
		{
			s_sSelectedArea = sAreaId;
			s_ulSelectedLine = 0;
			s_flAreaAt = ImGui::GetCurrentContext() ? (float)ImGui::GetTime() : -1.0f;
		}
		if ( const RailGroup e = RailGroupForId( sAreaId ); !GroupOpen( e ) )
			ToggleGroup( e );
	}

	const Entry *SelectedEntry()
	{
		const Area *pArea = s_sSelectedEntry.empty() ? nullptr : SelectedArea();
		for ( size_t i = 0; pArea && i < pArea->EntryCount(); ++i )
			if ( pArea->EntryAt( i ).Id() == s_sSelectedEntry )
				return &pArea->EntryAt( i );
		return nullptr;
	}

	void Select( const Entry *pEntry )
	{
		const std::string sId = pEntry ? pEntry->Id() : std::string();
		s_sSelectedFold.clear();
		if ( !s_sArmedAction.empty() && s_sArmedAction != sId )
			s_sArmedAction.clear();
		if ( s_sSelectedEntry == sId )
			return;
		s_sSelectedEntry  = sId;
		s_nInspectorFocus = 0;
		s_nInlineFocus    = -1;
		s_nBankChip       = 0;
		s_bMore           = false;
		s_flEntryAt       = ImGui::GetCurrentContext() ? (float)ImGui::GetTime() : -1.0f;
	}

	void GoTo( const std::string &sId )
	{
		if ( Reg().FindArea( sId ) )
		{
			SetSelectedArea( sId );
			Select( nullptr );
			return;
		}
		const Ref r = FindRef( sId );
		if ( !r )
			return;
		const Entry *pRow = r.Row();
		const Area *pArea = AreaOwning( pRow );
		if ( !pArea )
			return;
		SetSelectedArea( pArea->Id() );
		if ( pRow->IsPart() )
			if ( const Entry *pTo = Reg().FindEntry( pRow->PartOfId() ) )
				pRow = pTo;
		// The page's own switch is no row.
		if ( pRow == pArea->MainEntry() )
			return Select( nullptr );
		for ( const CardView &c : pArea->Cards() )
			if ( !FoldOpen( *pArea, c ) && std::find( c.rows.begin(), c.rows.end(), pRow ) != c.rows.end() )
				ToggleFold( *pArea, c );
		Select( pRow );
		s_bReveal = true;
		if ( pRow != r.Row() || r.pP )
		{
			const std::vector<Ref> rows = SideRows( *pRow );
			for ( size_t i = 0; i < rows.size(); i++ )
				if ( rows[ i ] == r )
					( Host() == SideHost::Never ? s_nInlineFocus : s_nInspectorFocus ) = (int)i;
		}
	}

	void PaletteJump( const std::string &sId )
	{
		GoTo( sId );
		s_bPaletteOpen  = false;
		s_bLauncherOnly = false;   // the row is in the menu, so show the menu
		s_eFocusRegion  = Region::Sheet;
	}

	namespace
	{
		std::string FoldKey( const Area &area, const CardView &c ) { return area.Id() + "/" + c.sName; }
	}
	bool FoldOpen( const Area &area, const CardView &c )
	{
		if ( !c.pDecl || !c.pDecl->CanFold() )
			return true;
		const bool bChanged = std::find( s_Folds.begin(), s_Folds.end(), FoldKey( area, c ) ) != s_Folds.end();
		return c.pDecl->StartsOpen() != bChanged;
	}
	void ToggleFold( const Area &area, const CardView &c )
	{
		if ( !std::erase( s_Folds, FoldKey( area, c ) ) )
			s_Folds.push_back( FoldKey( area, c ) );
	}

	std::vector<ListStop> ListStops( const Area &area )
	{
		std::vector<ListStop> out;
		std::vector<CardView> cards = area.Cards();
		// As they stand on the page: wide ones, the left column, the right one.
		std::stable_sort( cards.begin(), cards.end(), []( const CardView &a, const CardView &b )
		{
			const auto At = []( const CardView &c ) { return c.pDecl && c.pDecl->IsWide() ? -1 : c.nColumn; };
			return At( a ) < At( b );
		} );
		for ( const CardView &c : cards )
		{
			if ( c.pHead )
				out.push_back( { c.pHead, "" } );
			else if ( c.pDecl && c.pDecl->CanFold() )
				out.push_back( { nullptr, c.sName } );
			if ( FoldOpen( area, c ) )
				for ( const Entry *p : c.rows )
					if ( p->GetRowStyle() != RowStyle::Delay )
						out.push_back( { p, "" } );
		}
		return out;
	}

	SideHost Host() { return (SideHost)std::clamp( cv_overlay_e2_host.Get(), 0, 2 ); }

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
			if ( Down( ImGuiKey_Slash ) && ( io.KeyCtrl || io.KeyShift ) )
			{
				s_bMore = SelectedEntry() && !s_bMore;
				return;
			}
			if ( io.KeyCtrl && Down( ImGuiKey_I ) )
				return cv_overlay_e2_host.SetValue( ( (int)Host() + 1 ) % 3 );
			if ( io.KeyCtrl && Down( ImGuiKey_LeftArrow, true ) )
				return StepArea( -1 );
			if ( io.KeyCtrl && Down( ImGuiKey_RightArrow, true ) )
				return StepArea( 1 );
			if ( io.KeyCtrl && Down( ImGuiKey_D ) )
			{
				if ( const Entry *pE = SelectedEntry() )
				{
					pE->ResetToDefault();
					for ( size_t i = 0; i < pE->ParamCount(); ++i )
						pE->ParamAt( i ).ResetToDefault();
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
		DismissDropdownOnOutsideClick( rcWin );
		DrawDropdownPopup( rcWin );
		DrawPaletteWindow( false, items );
		DrawDrop();
		overlay::Pictures_DrawTestSheet();
		kit::DrawTip( ImGui::GetForegroundDrawList() );
	}
}
