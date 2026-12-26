// ShellState.cpp -- what the menu knows: a setting as text, its mark, what is selected, folded and
// opened. Draws nothing. Shell.cpp adds the areas, the keyboard and the frame.
#include "ShellState.h"

#include "Config/ConfigManager.h"
#include "convar.h"

#include <algorithm>
#include <cmath>
#include <string>

void force_repaint( void );   // steamcompmgr.cpp

namespace gamescope::ui::shell
{
	namespace
	{
		Registry *s_pRegistry = nullptr;

		ConVar<int> cv_overlay_e2_host(
			"overlay_e2_host", 0,
			"The menu's right column: 0 always, 1 only with a selected row, 2 never. Same three Ctrl+I cycles.",
			[]( ConVar<int> & ) { force_repaint(); } );   // over a still game nothing else asks for the frame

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
		constexpr const char *k[ 3 ][ 3 ] = { { "top left", "top", "top right" }, { "left", "middle", "right" }, { "bottom left", "bottom", "bottom right" } };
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

	// "1.00 ×", "−24 dB": as many decimals as the step has, so that a value stands still in a drag, and
	// more only where a typed value needs them.
	static std::string NumberText( float v, float flStep, std::string sUnit )
	{
		const auto Needs = []( float f ) { int d = 0; for ( float k = f; d < 2 && std::fabs( k - std::round( k ) ) > 1e-3f * ImMax( 1.0f, std::fabs( k ) * 0.01f ); d++ ) k *= 10.0f; return d; };
		char sz[ 48 ];
		snprintf( sz, sizeof( sz ), "%.*f", ImMax( Needs( flStep ), Needs( v ) ), std::fabs( v ) );
		std::string s = ( v < 0.0f && strtof( sz, nullptr ) != 0.0f ? "\u2212" : "" ) + std::string( sz );
		sUnit.erase( 0, sUnit.find_first_not_of( ' ' ) == std::string::npos ? sUnit.size() : sUnit.find_first_not_of( ' ' ) );
		return s + ( sUnit.empty() ? "" : sUnit == "deg" ? "°" : sUnit == "x" ? " ×" : sUnit == ":1" ? " : 1" : " " + sUnit );
	}

	std::string ValueTextOf( const Ref &r, const Value &v )
	{
		if ( std::holds_alternative<bool>( v ) )
			return std::get<bool>( v ) ? "on" : "off";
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
		if ( r.IsNumber() )
			return NumberText( AsFloat( v ), r.StepSize(), r.Unit() );
		std::string s = ValueToString( v );
		if ( s.empty() && r.GetKind() == Kind::Text )
			return "empty";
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
	std::string ShownText( const Ref &r ) { return r.IsNumber() ? ValueTextOf( r, r.Shown() ) : ValueText( r ); }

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

	static bool SetForThisGame( const Ref &r )
	{
		return InGameProfile() && ( r.pE ? Reg().KeyStateFor( *r.pE ) : Reg().KeyStateFor( *r.pP ) ) == InheritState::Overridden;
	}

	// The value a reset goes back to: the parent profile's in a game's profile, else the default. Empty
	// if it is not known.
	std::string WasText( const Ref &r )
	{
		if ( !SetForThisGame( r ) )
			return DefaultText( r );
		return StoredText( r, []( const std::string &sKey ) { return Reg().ParentStored( sKey ); } );
	}

	std::string StoredText( const Ref &r, const std::function<ParentRaw( const std::string & )> &fnRaw )
	{
		const ParentRaw raw = fnRaw( r.Key() );
		if ( r.Is( CompositeKind::Anchor ) )
		{
			std::string s = ValueToString( raw.parent );   // "top-right"
			std::replace( s.begin(), s.end(), '-', ' ' );
			return s;
		}
		const std::optional<Value> o = r.pE ? Registry::StoredValue( *r.pE, raw ) : Registry::StoredValue( *r.pP, raw );
		if ( !o )
			return {};
		if ( r.Is( CompositeKind::Color ) )
			if ( const Entry *pA = r.pE->AlphaRow() )
				return ColorCode( *r.pE, AsInt( *o ), AsFloat( Registry::StoredValue( *pA, fnRaw( Registry::KeyOf( *pA ) ) ).value_or( pA->DefaultValue() ) ) );
		return ValueTextOf( r, *o );
	}

	std::string LongName( const Ref &r )
	{
		const Entry *pOwner = r.pP ? r.pP->Owner() : nullptr;
		return !pOwner ? r.Title() : pOwner->Title() == r.Title() ? r.Title() + ", amount" : pOwner->Title() + ": " + r.Title();
	}

	std::vector<Change> StoredChanges( std::set<std::string> &keys, const std::function<ParentRaw( const std::string & )> &fnWas,
	                                   const std::function<ParentRaw( const std::string & )> &fnNow )
	{
		std::vector<Change> out;
		std::set<std::string> done;
		std::vector<const Entry *> alphas;   // these are part of their colour's code
		for ( size_t a = 0; a < Reg().AreaCount(); a++ )
			for ( size_t i = 0; i < Reg().AreaAt( a ).EntryCount(); i++ )
				if ( const Entry *p = Reg().AreaAt( a ).EntryAt( i ).AlphaRow() )
					alphas.push_back( p );
		const auto Add = [ & ]( const Area &area, const Ref &r )
		{
			if ( !r.Bind().IsBound() || IsReadOnly( r.GetKind() ) || r.GetKind() == Kind::Action || ( r.pE && std::find( alphas.begin(), alphas.end(), r.pE ) != alphas.end() ) )
				return;
			const std::string sKey = r.Key(), sAlpha = r.pE && r.pE->AlphaRow() ? Registry::KeyOf( *r.pE->AlphaRow() ) : std::string();
			if ( !keys.count( sKey ) && !keys.count( sAlpha ) )
				return;
			const std::string sWas = StoredText( r, fnWas ), sNow = StoredText( r, fnNow );
			if ( sWas.empty() && sNow.empty() )
				return;   // cannot be said here
			if ( sWas != sNow && !done.count( sKey ) )
				out.push_back( { LongName( r ), area.Title(), sWas, sNow, r.Is( CompositeKind::Color ) } );
			done.insert( sKey );
			done.insert( sAlpha );
		};
		for ( size_t a = 0; a < Reg().AreaCount(); a++ )
			for ( size_t i = 0; i < Reg().AreaAt( a ).EntryCount(); i++ )
			{
				const Entry &e = Reg().AreaAt( a ).EntryAt( i );
				Add( Reg().AreaAt( a ), &e );
				for ( size_t p = 0; p < e.ParamCount(); p++ )
					Add( Reg().AreaAt( a ), &e.ParamAt( p ) );
			}
		for ( const std::string &s : done )
			keys.erase( s );
		return out;
	}

	std::string PaletteValueText( const std::string &sId )
	{
		const Ref r = FindRef( sId );
		return !r || r.GetKind() == Kind::Action ? std::string() : ShownText( r );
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
		// A number or a colour that reads like the default is the default.
		bool bParams = false;
		for ( size_t i = 0; r.pE && i < r.pE->ParamCount(); i++ )
			bParams |= !r.pE->ParamAt( i ).IsAtDefault();
		if ( !bParams && ( r.IsNumber() || r.Is( CompositeKind::Color ) ) && ValueText( r ) == DefaultText( r ) )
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

	std::string RowWasText( const Entry &e, bool *pbParent )
	{
		const Parameter *p = Lead( e );
		*pbParent = SetForThisGame( &e ) || ( p && SetForThisGame( p ) ) || ( e.AlphaRow() && SetForThisGame( e.AlphaRow() ) );
		if ( !*pbParent )
			return RowDefaultText( e );
		// A part that is not set for the game follows the parent, so it stands there as it is.
		const auto Text = []( const Ref &r ) { return SetForThisGame( r ) || r.Is( CompositeKind::Color ) ? WasText( r ) : ValueText( r ); };
		const std::string s = Text( &e ), sLead = p ? Text( p ) : std::string();
		return s + ( s.empty() || sLead.empty() ? "" : ", " ) + sLead;
	}

	void ResetRow( const Ref &r )
	{
		const auto One = []( const Ref &q )
		{
			if ( MarkOf( q ) != Mark::Own || q.Row()->IsLaunchLocked() )
				return;   // locked: what is stored is not what runs, and stays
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

	std::vector<Ref> ChangedEverywhere()
	{
		std::vector<Ref> out;
		for ( const Area *pArea : Reg().RailAreas() )
			for ( const Ref &r : ChangedOn( *pArea ) )
				out.push_back( r );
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
	bool HasMore( const Entry &e ) { return !SideRows( e ).empty() || e.AlphaRow(); }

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

	namespace
	{
		struct Visit { std::string sArea, sEntry, sFold; float flScroll = -1.0f; };
		constexpr size_t kMaxVisits = 50;
		std::vector<Visit> s_Visits;   // the one that is open is among them, at s_nVisit
		size_t s_nVisit = 0;
		bool   s_bWalking = false;

		void NoteLeft()   // where the page stands, to come back to it
		{
			if ( s_nVisit < s_Visits.size() )
				s_Visits[ s_nVisit ] = { s_sSelectedArea, s_sSelectedEntry, s_sSelectedFold, s_flListAt };
		}
	}

	bool WalkPages( int nDir )
	{
		size_t n = s_nVisit;
		do
			n += (size_t)nDir;   // below 0 is past the end too
		while ( n < s_Visits.size() && ( !Reg().FindArea( s_Visits[ n ].sArea ) || !Reg().FindArea( s_Visits[ n ].sArea )->Available()
			|| s_Visits[ n ].sArea == s_sSelectedArea ) );
		if ( n >= s_Visits.size() )
			return false;
		NoteLeft();
		s_nVisit = n;
		const Visit to = s_Visits[ n ];
		s_bWalking = true;
		SetSelectedArea( to.sArea );
		s_bWalking = false;
		Select( to.sEntry.empty() ? nullptr : Reg().FindEntry( to.sEntry ) );
		s_sSelectedFold = to.sFold;
		s_bReveal  = false;
		s_flListTo = to.flScroll;
		return true;
	}

	void SetSelectedArea( const std::string &sAreaId )
	{
		if ( s_sSelectedArea != sAreaId )
		{
			if ( !s_bWalking )
			{
				NoteLeft();
				if ( s_nVisit + 1 < s_Visits.size() )
					s_Visits.resize( s_nVisit + 1 );   // a new way from here: what lay ahead is gone
				if ( s_Visits.size() == kMaxVisits )
					s_Visits.erase( s_Visits.begin() );
				s_Visits.push_back( { sAreaId, {}, {}, -1.0f } );
				s_nVisit = s_Visits.size() - 1;
			}
			s_flListAt = s_flListTo = -1.0f;
			s_sSelectedArea = sAreaId;
			s_LogSel.Clear();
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
	void SetHost( SideHost e ) { cv_overlay_e2_host.SetValue( (int)e ); }
}
