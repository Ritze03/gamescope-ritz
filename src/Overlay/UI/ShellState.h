// ShellState.h -- what the files of the menu share: the selection, one view on "an entry or a
// parameter", and the painters. Only src/Overlay/UI/Shell*.cpp include it; everybody else uses Shell.h.
//
//   Shell.cpp          the areas, Draw()
//   ShellKeys.cpp      the keyboard
//   ShellState.cpp     what is selected, folded and opened; a setting as text
//   ShellCommands.cpp  the overlay_e2_* console commands
//   ShellFrame.cpp     window, top bar, rail, page header
//   ShellList.cpp      the cards and their rows, the Log's and About's text
//   ShellControl.cpp   every control, on rectangles
//   ShellSide.cpp      the right column
//   ShellPicker.cpp    the colour picker
//   ShellSearch.cpp    search and Launcher
#pragma once

#include "Colors.h"
#include "CommandPalette.h"
#include "Frame.h"
#include "Kit.h"
#include "Registry.h"
#include "Tokens.h"
#include "../DelayView.h"
#include "../LogSelection.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <functional>
#include <set>
#include <utility>
#include <cstdint>
#include <string>
#include <vector>

namespace gamescope::ui::shell
{
	// ---- one setting, wherever it is declared ----------------------------------
	// An Entry or a Parameter: the same questions, one answer.
	struct Ref
	{
		const Entry     *pE = nullptr;
		const Parameter *pP = nullptr;

		Ref() = default;
		Ref( const Entry *p ) : pE( p ) {}
		Ref( const Parameter *p ) : pP( p ) {}
		explicit operator bool() const { return pE || pP; }
		bool operator==( const Ref & ) const = default;

		const std::string &Id() const       { return pE ? pE->Id() : pP->Id(); }
		const std::string &Title() const    { return pE ? pE->Title() : pP->Title(); }
		const std::string &Help() const     { return pE ? pE->HelpText() : pP->HelpText(); }
		const std::string &Short() const    { return pE ? pE->ShortText() : pP->ShortText(); }
		const std::string &Unit() const     { return pE ? pE->Unit() : pP->Unit(); }
		const std::string &ZeroWord() const { return pE ? pE->ZeroWord() : pP->ZeroWord(); }
		const std::vector<Option> &Options() const { return pE ? pE->Options() : pP->Options(); }
		const AnyBind &Bind() const         { return pE ? pE->Binding() : pP->Binding(); }
		Value Shown() const                 { return pE ? pE->ShownValue() : pP->Binding().Get(); }
		const Value &Default() const        { return pE ? pE->DefaultValue() : pP->DefaultValue(); }
		Kind  GetKind() const               { return pE ? pE->GetKind() : pP->GetKind(); }
		bool  HasRange() const              { return pE ? pE->HasRange() : pP->HasRange(); }
		float Lo() const                    { return pE ? pE->Lo() : pP->Lo(); }
		float Hi() const                    { return pE ? pE->Hi() : pP->Hi(); }
		float StepSize() const              { return pE ? pE->StepSize() : pP->StepSize(); }
		// The row this belongs to: a parameter's owner, else itself.
		const Entry *Row() const            { return pE ? pE : pP->Owner(); }
		std::string Key() const             { return pE ? Registry::KeyOf( *pE ) : Registry::KeyOf( *pP ); }
		bool  HasDefault() const            { return pE ? pE->HasDefault() : pP->HasDefault(); }
		bool  AtDefault() const             { return pE ? pE->IsAtDefault() : pP->IsAtDefault(); }
		bool  Is( CompositeKind e ) const   { return pE && pE->GetKind() == Kind::Composite && pE->GetCompositeKind() == e; }
		bool  IsNumber() const              { const Kind k = GetKind(); return k == Kind::Slider || k == Kind::Stepper || Is( CompositeKind::Hue ); }
		Adjustable Adjust() const           { return pE ? Adjustable::Of( *pE ) : Adjustable::Of( *pP ); }
		// Why it cannot be changed, "" = it can. A parameter also has its row's reason.
		std::string Reason() const;
		bool  SeenInGame() const            { const Entry *p = Row(); return p && p->IsSeenInGame(); }
	};
	Ref FindRef( const std::string &sId );

	int   AsInt( const Value &v );
	float AsFloat( const Value &v );
	bool  AsBool( const Value &v );

	// ---- text of a value --------------------------------------------------------
	std::string ValueText( const Ref &r );                       // now
	std::string ShownText( const Ref &r );                       // what its control says: Entry::Shows()
	std::string ValueTextOf( const Ref &r, const Value &v );     // ... for another one
	std::string DefaultText( const Ref &r );
	std::string WasText( const Ref &r );                         // what a reset goes back to
	// ... for what is stored under its key: in a parent profile, in an import.
	std::string StoredText( const Ref &r, const std::function<ParentRaw( const std::string & )> &fnRaw );
	std::string LongName( const Ref &r );                        // "Motion blur: Samples"
	// One line of a list of changes: the name, its page, before and after.
	struct Change { std::string sName, sPage, sWas, sNow; bool bCode = false; };
	void DrawChange( const ImRect &rc, const Change &c );        // ShellSide.cpp; rc: from the name to the value
	// What two sets of stored values differ in, in the menu's words and order. Takes the keys it has said
	// out of `keys`; the rest has no row.
	std::vector<Change> StoredChanges( std::set<std::string> &keys, const std::function<ParentRaw( const std::string & )> &fnWas,
	                                   const std::function<ParentRaw( const std::string & )> &fnNow );
	const char *OptionLabel( const Ref &r, int nValue );
	const char *AnchorName( int nVert, int nHoriz );
	std::string ColorCode( const Entry &e );                     // #RRGGBB, #RRGGBBAA with an opacity
	std::string ColorCode( const Entry &e, int nRgb, float flAlpha );

	// ---- marks: this value is not the default --------------------------------------
	enum class Mark : unsigned char { Nothing, Own, Parent };
	Mark  MarkOf( const Ref &r );
	Mark  RowMark( const Entry &e );         // with its number on the row and its opacity
	void  ResetRow( const Ref &r );          // the same set, back to the default or to the parent's
	bool  InGameProfile();
	std::string RowDefaultText( const Entry &e );
	std::string RowWasText( const Entry &e, bool *pbParent );    // ... of a row; true: its parent profile's
	std::vector<Ref> ChangedOn( const Area &area );
	std::vector<Ref> ChangedEverywhere();      // on every page of the rail
	const Parameter *Lead( const Entry &e );  // the number a switch carries on its row
	bool  HasMore( const Entry &e );          // more to set in the right column

	// ---- state ---------------------------------------------------------------------
	enum class Region : unsigned char { Rail, Sheet, Inspector };

	Registry &Reg();
	void  RunKeyboard();                        // ShellKeys.cpp
	inline bool Down( ImGuiKey k, bool bRepeat = false ) { return ImGui::IsKeyPressed( k, bRepeat ); }
	inline bool EnterKey() { return Down( ImGuiKey_Enter ) || Down( ImGuiKey_KeypadEnter ); }
	void  RegisterAll( Registry &reg );         // Shell.cpp: the list of areas
	const Area *SelectedArea();
	void  SetSelectedArea( const std::string &sAreaId );
	// The pages that were open, like a browser's: every change of page is a step, wherever it came
	// from (SetSelectedArea). Lives as long as gamescope runs.
	bool  WalkPages( int nDir );               // -1 back, 1 forward; false: there is none
	const Entry *SelectedEntry();
	void  Select( const Entry *pEntry );
	void  GoTo( const std::string &sId );      // an entry, a parameter or an area, wherever it is
	void  OpenPalette();
	void  CloseShell();
	SideHost Host();
	void  SetHost( SideHost e );
	std::string PaletteValueText( const std::string &sId );
	void  PaletteJump( const std::string &sId );

	inline std::string s_sSelectedArea;
	inline float       s_flListAt = 0.0f, s_flListTo = -1.0f;   // how far down the page is and is to be, design px; -1: where it starts
	inline std::string s_sSelectedEntry;                // "" = nothing: the picture at rest
	inline std::string s_sSelectedFold;                 // the keyboard stands on a caption that folds
	inline LogSelection s_LogSel;                       // the Log
	inline bool        s_bLogToEnd = true;              // it opens at its end, without gliding there
	inline Region      s_eFocusRegion = Region::Sheet;
	inline int         s_nInspectorFocus = 0;           // index into SideRows()
	inline int         s_nInlineFocus = -1;             // the same under the row, without a right column
	inline int         s_nBankChip = 0;
	inline bool        s_bKeyNav = false;               // the last step came from the keyboard: show where it is
	inline bool        s_bMore = false;                 // the full help is open
	inline bool        s_bInput = true;                 // what is being drawn may take the pointer
	inline bool        s_bKeyAct = false;               // a key just changed something
	inline float       s_flActAt = -1.0f;               // when somebody last clicked or used a key
	inline float       s_ySel0 = 0.0f, s_ySel1 = 0.0f;  // where the selected row was drawn
	inline bool        s_bReveal = false;               // bring the selected row into view
	inline float       s_flAreaAt = -1.0f, s_flEntryAt = -1.0f;   // since when it is shown
	inline std::vector<std::string> s_Folds;            // captions that are not as they start
	inline std::vector<RailGroup>   s_OpenGroups;
	bool  FoldOpen( const Area &area, const CardView &c );
	void  ToggleFold( const Area &area, const CardView &c );
	bool  GroupOpen( RailGroup e );
	void  ToggleGroup( RailGroup e );

	// A row that asks twice.
	inline std::string s_sArmedAction;
	inline float       s_flArmedAt = 0.0f;

	// The value that is being typed, and where it stands.
	inline std::string s_sEditing;                      // WhereId()
	inline std::string s_sEditNext;                     // pressed while another was typed in: that one ends first, and keeps its text
	inline bool        s_bEditNew = false;              // the field has not been drawn yet
	inline void StartTyping( const std::string &sWhere )
	{
		if ( !s_sEditing.empty() )
			s_sEditNext = sWhere;
		else
			s_sEditing = sWhere, s_bEditNew = true;
	}
	inline void EndTyping() { s_sEditing = std::exchange( s_sEditNext, {} ); s_bEditNew = !s_sEditing.empty(); }
	inline int         s_nEditSeen = -1;
	enum class Where : char { List = 'l', Side = 's', Search = 'p' };
	inline std::string WhereId( const std::string &sId, Where e ) { return (char)e + sId; }

	// Search.
	inline bool        s_bPaletteOpen = false;
	inline bool        s_bLauncherOnly = false;
	inline std::string s_sPaletteQuery;
	inline bool        s_bPaletteAll = false;            // Ctrl+A: the next letter replaces the query
	inline int         s_nPaletteSel = 0;
	inline float       s_flPaletteCaretAt = 0.0f;

	// What the side column lists under the selected row: its parameters and parts.
	std::vector<Ref> SideRows( const Entry &e );
	// The rows of the page in the order they are shown (up and down).
	struct ListStop { const Entry *pE = nullptr; std::string sFold; };
	std::vector<ListStop> ListStops( const Area &area );

	// ---- drawing ----------------------------------------------------------------------
	inline float u( float fl ) { return Px( fl ); }
	inline float ur( float fl ) { return std::round( Px( fl ) ); }
	ImU32 White( float flAlpha );
	ImU32 Black( float flAlpha );
	void  Fill( const ImRect &rc, ImU32 col, float flRound = 0.0f, ImDrawFlags f = 0 );   // flRound: base

	// The frame that is being drawn: base units to screen px.
	struct View
	{
		Frame f;
		ImVec2 o;      // the window's top left, px
		float X( float fl ) const { return o.x + std::round( Px( fl ) ); }
		float Y( float fl ) const { return o.y + std::round( Px( fl ) ); }
		ImRect Rc( float x, float y, float w, float h ) const { return ImRect( X( x ), Y( y ), X( x + w ), Y( y + h ) ); }
	};
	inline View s_View;

	// An area that can be pressed. Nothing but s_bInput and the clip rectangle decide whether it can.
	struct Hit { bool bHover = false, bHeld = false, bPressed = false; ImGuiID id = 0; };
	Hit  Press( const char *pszId, const ImRect &rc, bool bEnabled = true );
	// The scroll bar: rcBar is what is drawn, rcHit what can be caught. True while a hand moves it.
	bool ScrollBar( kit::Scroll &s, const ImRect &rcBar, const ImRect &rcHit );

	// ---- the Log (ShellList.cpp) --------------------------------------------------------
	bool LogKeys();                  // Ctrl+A, Ctrl+C, Shift and the arrows, Page Up ...; true: it was one of its keys
	void LogCopied( size_t nLines ); // says so above the list for a moment
	// The Export page says the same.
	constexpr const char *kClipboardOff = "Clipboard sync is off, so this copy stays inside Gamescope-Ritz and the desktop will not see it. Turn it on in Settings > System > Clipboard sync.";

	// ---- controls (ShellControl.cpp) ----------------------------------------------------
	struct At
	{
		Where eWhere = Where::List;
		bool  bFocus = false;       // the keyboard stands here
		bool  bPlain = false;       // right column: no explanation, no text of its parts
		bool  bSmall = false;       // a row of a grid
		float flRoom = 0.0f;        // the row's inner width, base units
	};
	// Draws the row's control with its right edge at x1, centred on cy; returns its left edge. bDead: grey.
	float Control( const Ref &r, float x1, float cy, const At &at, bool bDead );
	bool  SwitchAt( const char *pszId, const ImRect &rc, bool bOn, bool bBig, bool bDead, bool bFocus = false );
	ImRect SwitchRect( float x1, float cy, bool bBig );
	// The slider on any rectangle 28 high; fl is 0..1. Returns true while it moves, and says with which button.
	struct Slide { bool bChanged = false, bFine = false, bActive = false; float fl = 0.0f; };
	Slide SliderAt( const char *pszId, const ImRect &rc, float fl, bool bDead, float flEndPad = 8.0f );
	void  SliderFor( const Ref &r, const ImRect &rc, const At &at, bool bDead, bool bBig );
	void  HueBar( const Ref &r, const ImRect &rc, const At &at, bool bDead );
	// The number, which can be typed over. Right edge x1. Returns its left edge.
	float NumberAt( const Ref &r, float x1, float cy, TypeRole eRole, const At &at, bool bDead );
	// One line of typing. True once: Enter, or it was left. *pbDone: it is over, taken or not.
	constexpr float kChipsApart = 760.0f;              // a row this wide has them 14 apart, else 5
	float ChipsWidth( const Ref &r, float flRoom );    // the chips of a Bank; closer together where there is less room
	bool  EditAt( const char *pszId, const ImRect &rc, std::string *ps, bool *pbDone, TypeRole eRole, bool bRight );
	bool  Segments( const Ref &r, const ImRect &rc, const At &at, bool bDead, bool bFill );
	// The same for any options: the index of what was pressed, or -1.
	int   SegmentsAt( const char *pszId, const ImRect &rc, const Option *opts, size_t nOpts, int nNow, bool bDead, bool bFill );
	float SegmentsWidth( const Ref &r );                       // base units
	bool  IsSegmented( const Ref &r, float flRoomBase );
	enum class Look : unsigned char { Plain, Main, Red, Danger };
	bool  ButtonAt( const char *pszId, const ImRect &rc, const char *pszText, Look e = Look::Plain, bool bDead = false, bool bFocus = false );
	float ButtonWidth( const char *pszText );                  // base units
	void  SwatchAt( const char *pszId, const ImRect &rc, const Entry &e, bool bDead );
	void  MarkAt( const Entry &e, const Ref &r, float x, float cy, bool bDead );
	void  Commit( const Ref &r, const Value &v );
	void  Toggle( const Ref &r );
	bool  Activate( const Ref &r, Where eWhere );               // Space, Enter
	void  StopHold();
	void  WatchRecording( bool bCovered );                       // once per frame, before anything is drawn

	// Dropdowns (ShellControl.cpp): one list at a time, under its button.
	void  OpenDrop( const Ref &r, Where eWhere );   // a choice, or the lines of a List
	void  HangDrop( const ImRect &rc );            // the button it hangs on, each frame while it is open
	void  CloseDrop();
	bool  DropOpen();
	bool  DropOpenFor( const Ref &r );
	bool  DropKeyboard();         // true: it took the frame's keys
	void  DrawDrop();

	// ---- the parts of the menu --------------------------------------------------------
	void DrawTopBar();
	// A badge behind a name, the way a List's sTag is written ("[Game]"); returns its width, room for it included.
	float TagAt( float x, float cy, const std::string &sTag, bool bDraw = true );
	void DrawRail();
	void DrawHeader( const Area &area );
	void DrawList( const Area &area );
	void DrawSide( const Area &area );
	// Where the added delay is shown; each returns what it takes up, in px, and 0 takes nothing.
	// A card's picture: its height, rc has none of its own.
	inline float CardPictureAt( CardPicture e, const ImRect &rc, bool bDraw )
	{
		std::string sGo;
		const float h = overlay::DelayCard( e, rc.Min, rc.GetWidth(), bDraw, &sGo );
		if ( !sGo.empty() )
			GoTo( sGo );
		return h;
	}
	// In the top bar, from rc's left edge: its width. bWord: with "Added delay" in front.
	inline float DelayHeaderAt( const ImRect &rc, bool bWord, bool bDraw ) 
	{
		const float p = std::round( u( 10.0f ) );   // the pointer's box is this much wider on both sides
		return overlay::DelayHeader( ImRect( rc.Min.x + p, rc.Min.y, rc.Max.x, rc.Max.y ), bWord, bDraw ) + 2.0f * p;
	}
	// Below the help text of the selected row: its height.
	inline float DelaySavingAt( const std::string &sRow, ImVec2 v, float w, bool bDraw ) { return overlay::DelaySavingLine( sRow, v, w, bDraw ); }
	// How far a page that was just opened has faded in, and how much lower it still stands (px).
	float AreaFade( float *pflRise, float flDelay );
	void DrawPicker( const Entry &e, float x, float *py, float w, bool bDead );
	void DrawPaletteWindow( bool bLauncher, const std::vector<PaletteItem> &items );
	void ForgetFrame();           // the menu was closed

	void TraceFrame( char c );    // overlay_e2_trace

	// A line of a row's list in the side column or under a row: label, mark, control.
	void DrawRowLine( const Ref &r, const ImRect &rc, const At &at );
	// "Lead text", the lead stronger, wrapped as one paragraph; its height.
	float LeadProse( ImVec2 pos, float w, const std::string &sLead, const std::string &sText, float flLineH, bool bDraw );
	ImU32 SeverityCol( int n );
}
