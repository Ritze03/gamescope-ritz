// The registry -- one declaration per setting, yielding the sheet row, the
// palette entry and the Inspector's content.
//
// API.md is the contract; SPEC.md §5.2 is the reasoning. The whole point of
// this file is that four laws are enforced HERE, at registration, rather than
// in a style guide:
//
//   1. THE PREFIX LAW      a Param's id is synthesised as "<parent>.<leaf>",
//                          so it cannot name an unrelated setting.
//   2. THE SIX BUDGET      a row owns at most 10 Params (raised 6 -> 7 -> 8
//                          -> 10, most recently 2026-09-14 -- see Registry.cpp's kParamBudget
//                          comment); the next one past that aborts.
//   3. ID UNIQUENESS       every Entry and every Param id is unique registry-wide.
//   4. HELP IS REQUIRED    .Help() must be called with non-empty text.
//
// Two of the design's guarantees are enforced by the TYPE SYSTEM instead and
// therefore have no runtime check at all, which is stronger:
//
//   * ONE LEVEL. `Param` is a distinct type from `Entry`. Its `Param()` is a
//     *sibling* factory -- it forwards to the parent Entry and returns another
//     child of that same Entry (this is what makes API.md §7's two chained
//     `.Param()` calls read the way they do). There is no operation anywhere
//     that produces a Param owned by a Param, so the One-Level Rule is not
//     checked; it is unsayable.
//   * DETAILS IS READ-ONLY. `.Live()` takes std::function<Fact()> and has no
//     Bind overload, so a control cannot be constructed in Details. Putting a
//     setting in the diagnostics panel is a compile error, not a review catch.
//
// There is deliberately NO Inspector authoring API here -- no ui::Panel, no
// PaneCtx, no Inspect(lambda). SPEC.md §5.2 clause 0. Adding a fifth generator
// means editing this header, which shows up in a diff.
//
// Free of ImGui on purpose: registration is data, and the laws are the part of
// the design most worth testing (tests/test_overlay_ui.cpp).
#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace gamescope::ui
{
	// =====================================================================
	//  Law violations
	// =====================================================================
	enum class Law : uint8_t
	{
		Prefix,          // a Param id that is not "<parent>.<leaf>"
		OneLevel,        // a Param leaf containing a dot
		SixBudget,       // the 7th Param on one row
		UniqueId,        // an id already registered
		HelpRequired,    // .Help() missing or empty
		ReasonRequired,  // .DisabledUnless() with an empty reason
		Dynamic,         // P3b: a dynamic area rebuilt with no builder
	};

	const char *LawName( Law eLaw );

	// The Six Budget's own ceiling (Registry.cpp's kParamBudget, raised
	// 6 -> 7 2026-09-06 -- see that constant's own comment). Exposed so a
	// user-visible string (Shell.cpp's Inspector "PARAMETERS n of N"
	// header) reads the live number instead of a second, hand-copied
	// literal that can silently disagree with it again -- exactly what
	// happened here: the header still said "of 6" after the budget moved
	// to 7 (requests-2026-09-07.md item 12).
	size_t ParamBudget();

	struct Violation
	{
		Law         eLaw;
		std::string sId;
		std::string sMessage;
	};

	// A law violation is a boot failure: RegisterAll() runs once at startup,
	// and a registry that breaks a law is a programming error that must not
	// reach a user. The default handler prints and aborts.
	//
	// LawRecorder is the ONE seam that changes what happens after a violation
	// fires -- never whether it fires. While one is alive, violations are
	// collected instead of aborting, which is what lets tests assert that a
	// law caught the thing it is supposed to catch without terminating the
	// test binary. Nothing in the shipping build constructs one.
	class LawRecorder
	{
	public:
		LawRecorder();
		~LawRecorder();
		LawRecorder( const LawRecorder & ) = delete;
		LawRecorder &operator=( const LawRecorder & ) = delete;

		const std::vector<Violation> &Violations() const { return m_Violations; }
		bool Caught( Law eLaw ) const;
		size_t Count() const { return m_Violations.size(); }

	private:
		friend void ReportViolation( Law, const std::string &, const std::string & );
		std::vector<Violation> m_Violations;
		LawRecorder           *m_pPrev = nullptr;
	};

	void ReportViolation( Law eLaw, const std::string &sId, const std::string &sMessage );

	// =====================================================================
	//  Values and bindings
	// =====================================================================
	using Value = std::variant<std::monostate, bool, int, float, std::string>;

	std::string ValueToString( const Value &v );

	// When a setting is applied. Derived from the binding, never typed into a
	// row (API.md §9).
	enum class Applies : uint8_t { Live, NextFrame, NeedsRestart };

	// ---- is a pointer dragging a control right now? -----------------------
	// Published once a frame by the control atoms (Controls.cpp's shared
	// prologue) and read here. It lives in this ImGui-free file on purpose:
	// D19.1's rule is that a registration must never have to ask ImGui a
	// question, because a registration's getters and setters are also reached
	// from the console thread, where there is no context at all. A plain bool
	// is answerable from anywhere, and answers "no" off the render thread,
	// which is the correct answer there.
	//
	// Two things consume it: `overlay.display_scale`, whose apply waits for
	// the drag to end, and Step()'s quantisation below.
	void SetPointerDragActive( bool bActive );
	bool IsPointerDragActive();

	// True while Entry::ResetToDefault() runs the setters: the one moment a setter
	// is handed the default because the user gave the value UP, not because they
	// picked it (Config/ThemeDefaults.h tells the two apart).
	bool IsResetting();

	// A type-erased binding. `Cfg()` (schema-backed, knows its destination
	// file) arrives in P2 with the config seam; `Bind()` covers the transient
	// and getter/setter cases the atoms need today.
	class AnyBind
	{
	public:
		AnyBind() = default;

		bool  IsBound() const { return (bool)m_Get; }
		Value Get() const;
		void  Set( const Value &v ) const;

		// Wraps this binding's setter so that a write made DURING A POINTER
		// DRAG is rounded to the nearest multiple of `flStep`. Applied by
		// Entry::Step()/Parameter::Step() on slider kinds; see Registry.cpp
		// for why only the drag is quantised.
		AnyBind &SnapDragsTo( float flStep );

		template <typename T>
		static AnyBind Of( T *p )
		{
			AnyBind b;
			b.m_Get = [ p ] { return Value( *p ); };
			b.m_Set = [ p ]( const Value &v ) { if ( const T *q = std::get_if<T>( &v ) ) *p = *q; };
			return b;
		}

		template <typename T>
		static AnyBind Of( std::function<T()> get, std::function<void( T )> set )
		{
			AnyBind b;
			b.m_Get = [ get ] { return Value( get() ); };
			b.m_Set = [ set ]( const Value &v ) { if ( const T *q = std::get_if<T>( &v ) ) set( *q ); };
			return b;
		}

	private:
		std::function<Value()>             m_Get;
		std::function<void( const Value &)> m_Set;
	};

	template <typename T> AnyBind Bind( T *p ) { return AnyBind::Of<T>( p ); }

	// =====================================================================
	//  The taxonomy
	// =====================================================================
	// SPEC.md §3's eleven kinds. Segmented and Dropdown are one Kind (Choice)
	// because the helper measures and picks between them -- "a caller cannot
	// pick wrong because a caller does not pick" (API.md §12.6).
	enum class Kind : uint8_t
	{
		Switch, Slider, Stepper, Choice, Text, Bank, Action, Meter, Facts, Composite,
		// Note (2026-11-25): read-only running text, word-wrapped over a fixed
		// number of lines (Entry::Lines). Not one of SPEC's eleven; see Area::Note().
		Note,
	};

	// A Note's tone: Normal is the body text colour, Warn the orange status
	// colour (Role::WarnText) for "nothing was stored, here is what to do".
	enum class NoteTone : uint8_t { Normal, Warn };

	// How many lines a Note may reserve at most (Entry::Lines() clamps to it).
	inline constexpr int kNoteMaxLines = 8;

	// The line pitch of a Note's text, base units. A Note of n lines is as tall as
	// one 44-unit row plus (n - 1) of these, so Lines( 1 ) is exactly a row
	// and every further line costs one text line, not another 44.
	namespace notemetrics
	{
		inline constexpr float kLineH = 22.0f;
	}

	// A Note's text broken into lines for a width, pure and ImGui-free (the shell
	// passes a font measure; a test passes character counts). Greedy word wrap,
	// a '\n' is a hard break, a word wider than the width is cut by characters.
	// More than `nMaxLines` lines: the text is cut and the LAST line ends in
	// "..." (cut at a word where it can), `truncated` is set. Empty text: no lines.
	struct NoteWrap
	{
		std::vector<std::string> lines;
		bool                     truncated = false;
	};
	NoteWrap WrapNote( const std::string &sText, float flWidth,
	                   const std::function<float( const std::string & )> &fnMeasure, int nMaxLines );

	// List (2026-09-06): the Profiles area's tall list of saved profiles
	// with its verb strip (Create / Copy / Edit / Delete) underneath. Its
	// band spans the WHOLE row width, label column included -- the one
	// composite that does, because the user's sketch has the list leading
	// the sheet edge to edge (see Band.cpp's List case for the rule).
	enum class CompositeKind : uint8_t { Anchor, Hue, Strip, Graph, Color, List };

	// The kind's own name, for Details' binding grid. A lookup rather than a
	// string a call site passes, so the grid cannot be told a kind that is
	// not the one the registration actually has.
	const char *KindName( Kind eKind );

	// SPEC §2.3's table, as a function, "which the helper decides from the
	// control kind, never the caller". A control that can display its own
	// value must never duplicate it in the value column.
	constexpr bool UsesValueColumn( Kind eKind )
	{
		switch ( eKind )
		{
			case Kind::Switch: case Kind::Slider: case Kind::Stepper:
			case Kind::Meter:  case Kind::Composite:
				return true;
			// Choice (segmented cell / dropdown value), Text (the field), Bank
			// (the lit chips) all self-display. Facts' summary is a string in
			// the control zone, not a value. Action has no value.
			case Kind::Choice: case Kind::Text: case Kind::Bank:
			case Kind::Action: case Kind::Facts: case Kind::Note:
				return false;
		}
		return false;
	}

	// SPEC §5.1: a read-only kind opens the Inspector in Details and its
	// CONFIGURE cell reads `ro`. Not a flag anyone sets.
	constexpr bool IsReadOnly( Kind eKind )
	{
		return eKind == Kind::Meter || eKind == Kind::Facts || eKind == Kind::Note;
	}

	struct Option
	{
		int         nValue = 0;
		const char *pszLabel = nullptr;
		const char *pszNote = nullptr;   // optional: one short line that explains this option
	};

	// What a Composite(Graph) draws: a window of samples, newest last, plus
	// the scale to draw them against. Borrowed, never owned -- the provider
	// hands out a pointer into its own ring buffer for the duration of one
	// frame, exactly as the HUD's own graph already reads it.
	struct SampleWindow
	{
		const float *pflSamples = nullptr;
		size_t       nCount     = 0;
		float        flCeiling  = 0.0f;   // value mapped to the band's full height
		float        flOutlier  = 0.0f;   // at or above this draws in the warn colour; 0 marks none

		// 0 rolls (newest right-aligned); >0 is a fixed axis of that many
		// slots filled from the left, so a warm-up cannot read as a full
		// window. See controls::GraphBody().
		size_t       nAxisSlots = 0;
	};

	// A Details readout. Returned by .Live(); deliberately has no setter.
	struct Fact
	{
		std::string sLabel;
		std::string sValue;
		std::string sNote = {};   // the sentence below it (RowStyle::Ways)
	};

	// One line of a Composite(List) -- what Entry::Items() returns. Owned
	// strings, not pointers: the provider is called at draw time and the
	// area that supplies them is dynamic (rebuilt on every profile change),
	// so a pointer into its storage would dangle exactly when it matters.
	struct ListItem
	{
		std::string sLabel;       // "Rust" -- never empty
		std::string sTag;         // "[Game]"; empty draws no tag
		std::string sSecondary;   // "inherits Comp"; empty draws none
	};

	// One verb of a Composite(List)'s strip -- Entry::ListAction(). Drawn
	// as equal-width chips under the list, by the shell. `fnDisabledReason`
	// answers "" when the verb is usable; anything else dims the chip and
	// is printed in the Inspector's CONFIGURE page as the reason (the same
	// contract as DisabledUnless(), per verb).
	struct ListVerb
	{
		std::string                  sLabel;
		std::function<void()>        fn;
		bool                         bDanger = false;
		std::function<std::string()> fnDisabledReason;
		// Opt-in, defaults false for every existing call site: when true,
		// Shell.cpp also fires this verb on a genuine double-click of a row
		// (Controls.h's ListBoxResult::bDoubleClicked), on top of whatever a
		// single click or Enter already did through the composite's own
		// binding. At most one verb per list should set this -- added
		// 2026-09-14 for a list's Join verb, so a list that wants
		// "double-click acts, single click only selects" can say so without
		// changing what any other List composite's click already does.
		bool                         bOnDoubleClick = false;
		// Which strip the chip sits on: 0 = the strip under the list (every
		// existing verb), 1 = the second strip (Entry::ListActionRow2()).
		int                          nRow = 0;
	};

	// Profiles v2 (2026-09-06): a row's relation to the session profile's
	// parent. Asked by the shell through Registry::KeyStateFor() for every
	// row that resolves to a config key; None for a row that does not, or
	// while the session profile has no parent.
	enum class InheritState : uint8_t { Plain, Inherited, Overridden };   // Plain, not None: Xlib #defines None

	class Entry;
	class Area;
	class Registry;

	// =====================================================================
	//  Parameter -- inspector-preferred depth attached to an Entry
	// =====================================================================
	// API.md calls this type `Param`; it is spelled `Parameter` here for one
	// mechanical reason: C++ forbids a member function whose name matches its
	// enclosing class, and this type needs a `.Param()` member for API.md §7's
	// chained declarations to compile. The concept, the fluent surface and the
	// laws are exactly API.md's.
	//
	// Its fluent surface is a strict subset of Entry's (API.md §4.2). It has
	// no .Live() that binds anything, and its .Param() is a SIBLING factory on
	// the parent -- never a nesting one.
	class Parameter
	{
	public:
		Parameter &Default( Value v );
		Parameter &Help( const char *pszHelp );
		Parameter &Range( float flLo, float flHi );
		Parameter &Step( float flStep );
		Parameter &Unit( const char *pszUnit );
		Parameter &ZeroMeans( const char *pszWord );
		Parameter &Keywords( const char *pszKeywords );
		Parameter &DisabledUnless( std::function<bool()> pred, const char *pszReason );
		// See Entry::Brief(), Entry::Short() and Entry::OnRow().
		Parameter &Brief( const char *psz ) { m_sBrief = psz ? psz : ""; return *this; }
		Parameter &Short( const char *psz ) { m_sShort = psz ? psz : ""; return *this; }
		Parameter &OnRow()                  { m_bOnRow = true; return *this; }
		const std::string &DeclaredBrief() const { return m_sBrief; }
		const std::string &ShortText() const     { return m_sShort.empty() ? m_sHelp : m_sShort; }
		bool IsOnRow() const                     { return m_bOnRow; }
		// See Entry::Key().
		Parameter &Key( const char *pszDottedKey );

		// Sibling factory -- forwards to the owning Entry and returns another
		// child of that same Entry. This is what keeps API.md §7's chained
		// .Param() calls legal while leaving "a Param owning a Param"
		// unsayable: there is no operation, on any type, that nests.
		Parameter &Param( const char *pszLeaf, const char *pszTitle, AnyBind bind );
		Parameter &Param( const char *pszLeaf, const char *pszTitle, AnyBind bind,
		                  const Option *pOptions, size_t nOptions );
		Entry &Live( const char *pszLeaf, std::function<Fact()> fn );

		const std::string &Id() const    { return m_sId; }
		const std::string &Title() const { return m_sTitle; }
		const std::string &HelpText() const { return m_sHelp; }
		// The blob `.Keywords()` recorded. Read by the command palette, which
		// is the reason the setter has existed since P1 -- until now nothing
		// consumed it, so a keyword list was a declaration with no reader.
		const std::string &KeywordText() const { return m_sKeywords; }
		const std::string &ConfigKey() const { return m_sKey; }
		Kind  GetKind() const            { return m_eKind; }
		const AnyBind &Binding() const   { return m_Bind; }
		const Value &DefaultValue() const { return m_Default; }
		const Entry *Owner() const       { return m_pOwner; }
		const std::vector<Option> &Options() const { return m_Options; }

		// ---- P3 read side ------------------------------------------------
		// SPEC §5.3: a Param is drawn "at the same 44 height and the same
		// grammar" as its parent, and §5.2's promotion path turns one into an
		// Entry outright. So the renderer must be able to ask a Param exactly
		// what it asks an Entry -- these are Entry's accessors, name for name,
		// and deliberately not one more. A Param still cannot SAY anything an
		// Entry cannot; it can now only be READ the same way.
		bool  HasRange() const           { return m_bHasRange; }
		float Lo() const                 { return m_flLo; }
		float Hi() const                 { return m_flHi; }
		float StepSize() const           { return m_flStep; }
		const std::string &Unit() const  { return m_sUnit; }
		const std::string &ZeroWord() const { return m_sZeroMeans; }
		bool  UsesValue() const          { return UsesValueColumn( m_eKind ); }

		// A Param's fluent surface has no .Dropdown() (API.md's "strict
		// subset" of Entry's -- see this class's own header comment): always
		// false, so DrawSharedControl<TDecl>()'s templated Choice case can
		// read this on a Parameter exactly as it does on an Entry without a
		// second, kind-specific branch.
		bool  DropdownStyle() const      { return false; }
		bool  SegmentedStyle() const     { return false; }

		// SPEC §3.13: "A parameter inherits its parent's reason, EXCEPT when
		// it is the cause of it." That exception is why this reads the Param's
		// OWN predicate and never walks to Owner() -- a param that gates its
		// parent must stay reachable while the parent is greyed, which was a
		// real bug in the first version.
		std::string DisabledReason() const;

		// ---- reset (P3b) -------------------------------------------------
		bool HasDefault() const;
		bool IsAtDefault() const;
		void ResetToDefault() const;

	private:
		friend class Entry;

		std::string m_sId, m_sTitle, m_sHelp, m_sUnit, m_sZeroMeans, m_sKeywords, m_sReason, m_sKey;
		std::string m_sBrief, m_sShort;
		bool        m_bOnRow = false;
		Kind        m_eKind = Kind::Switch;
		AnyBind     m_Bind;
		Value       m_Default;
		float       m_flLo = 0.0f, m_flHi = 0.0f, m_flStep = 0.0f;
		bool        m_bHasRange = false;
		std::vector<Option> m_Options;
		std::function<bool()> m_Enabled;
		Entry      *m_pOwner = nullptr;
	};

	// The pictures a row or an area can declare (Entry::Picture, Area::Picture).
	// Overlay/Pictures.cpp is the ONE place that draws them, into any rectangle.
	// A new picture is one enumerator here and one case there.
	// `Nothing`, not `None`: X11's headers `#define None 0L`.
	enum class PictureKind : uint8_t
	{
		Nothing = 0,
		AdaptiveBrightness,   // the before/after strip (EffectPreview.cpp)
		UiBox,                // the game's pixels under the UI-protection box (UiBoxPreview.cpp)
		LiveCompare,          // the running game, left without and right with the Shaders effects
		Hud,                  // the HUD as configured (HudPreview.h)
		SharpCompare,         // the middle of the game in real pixels, without and with the effects
		Delay,                // the latency monitor: what gamescope and its modules add
		DelayLine,            // the same in one line
		Crosshair,            // the real crosshair, enlarged
		Zoom,                 // the zoom's shape, size and factor over the game
		Cursor,               // the pointer in real size and enlarged, and every shape
		FrameGen,             // timeline: real and generated frames, and the hold
		FrameTiming,          // game frames meeting refreshes: limit, VRR, V-Sync, tearing
		MotionBlur,           // which moments a picture averages
		Scaling,              // the game's picture inside the output, to scale
		AudioCurve,           // the loudness curve
		HdrCurve,             // how bright regular and HDR content is shown
		NullBinds,            // hand and game when two opposite keys are held
		Autoclicker,          // the click train
		TrueSens,             // mouse way for one turn: Low, High, this game
		ToastPlacement,       // where notifications appear, to scale
		// ---- the menu of 2026-12-25. Declared by the pages; until its painter exists a
		// picture has no size and the page shows the game (Pictures.cpp).
		Live,                 // the running game itself: a row of a page that has a picture of its own
		Rate,                 // the screen's rate and the one the game is told
		Pace,                 // even pictures under a limit, and the frame budget
		Pixels,               // a small game enlarged with the chosen filter
		Gamut,                // how far SDR gamut wideness opens the colours
		SplitPreview,         // the whole game with "Preview (split screen)"
		Cost,                 // what each Motion version costs the graphics card
		Ramp,                 // from which mismatch on Artifact safety shows the real frame
		MouseTurn,            // Mouse warp turning the finished picture
		DebugViews,           // the test views of frame generation
		NumberTrace,          // the HUD's number against the real rate (Update mode)
		CrosshairHide,        // the crosshair at five moments of hiding
		Envelope,             // how the volume follows a loud moment (Attack, Release)
		Keyboard,             // keyboard and mouse with the bound keys
		Menu,                 // this menu in small, from its real layout
		Window,               // the menu's window over the game: margin, blur, darkening, opacity
		About,                // the icon, the name and the version
		Aim,                  // how far the aim moves, without and with zoom
		RecordSteps,          // the three steps of a True Sens recording
		ColorPicker,          // the kinds of colour picker
		Count
	};

	// How a row shows itself when one line with a control is not enough. A theme that
	// does not know a style draws the plain row, which works for every one of them.
	enum class RowStyle : uint8_t
	{
		Plain,
		Bar,        // a Choice as buttons over the whole width
		Tiles,      // a Choice as tiles: the option, its note and Entry::OptionValueText()
		HudTiles,   // a Choice as tiles with a small picture of the HUD in that style
		Place,      // Composite(Anchor) as a small screen to click on
		Ways,       // the calculator of True Sens: Entry::Lives() as "name, value, sentence"
		Delay,      // the delay profiler
	};

	// A picture inside a card, above its rows (CardDecl::Draws).
	enum class CardPicture : uint8_t
	{
		Nothing,
		DelayShort,     // "Added delay" on Display > General
		DelayProfiler,  // the whole delay profiler
		FrameGenCost,   // more delay, graphics card, on your screen
		Profiles,       // the list of saved profiles with its verbs
	};

	// =====================================================================
	//  Entry -- one setting: row + palette entry + inspector content
	// =====================================================================
	class Entry
	{
	public:
		Entry &Default( Value v );
		Entry &Default( Value vA, Value vB );          // composites with two axes (Anchor)
		Entry &Help( const char *pszHelp );            // REQUIRED -- law 4
		Entry &Range( float flLo, float flHi );
		// The range and the default are read again whenever someone asks: for a value whose
		// unit depends on the game ("Crosshair box size" in pixels of the game).
		struct LiveRange { float flLo = 0.0f, flHi = 1.0f; Value def; };
		Entry &RangeFrom( std::function<LiveRange()> fn ) { m_RangeFn = std::move( fn ); m_bHasRange = true; SyncRange(); return *this; }
		Entry &Step( float flStep );
		Entry &Unit( const char *pszUnit );
		Entry &ZeroMeans( const char *pszWord );
		Entry &Keywords( const char *pszKeywords );

		// ---- texts and place in the page (2026-12-25, superdoc/ui/THEME-API.md) ----
		// All optional. Brief(): a few words shown under the name while there is room;
		// without it the first sentence of the help, if that fits. Short(): the help in
		// plain, few words for the right column; the full Help() stays behind "More".
		Entry &Brief( const char *psz ) { m_sBrief = psz ? psz : ""; return *this; }
		Entry &Short( const char *psz ) { m_sShort = psz ? psz : ""; return *this; }
		const std::string &DeclaredBrief() const { return m_sBrief; }
		std::string BriefText() const;
		const std::string &ShortText() const { return m_sShort.empty() ? m_sHelp : m_sShort; }

		// PartOf( id ): this row belongs to another row of the same area. It is not on the
		// page but under that row in the right column (Entry::Parts()), and keeps
		// everything a row has: its id, kind, conditions, key and place in the search.
		// Why not Param(): a Param's id is made from its parent's, so moving a setting
		// under another one would change the id every search, command and doc knows.
		// A part owns no parts itself.
		Entry &PartOf( const char *pszParentId );
		bool  IsPart() const { return !m_sPartOf.empty(); }
		const std::string &PartOfId() const { return m_sPartOf; }
		// The shown parts of this row in the order they were declared, without the opacity
		// a colour names with Alpha().
		std::vector<const Entry *> Parts() const;

		// OnRow(): the value of this part (or Param) is also read, and changed, on its
		// parent's row, left of the control: "Strong", "120 fps", "36 px box". pszSuffix
		// is appended to the value. RowPart(): the one to show now, or null (none, hidden,
		// or the parent is a switch that is off).
		Entry &OnRow( const char *pszSuffix = "" ) { m_bOnRow = true; m_sRowSuffix = pszSuffix; return *this; }
		bool  IsOnRow() const { return m_bOnRow; }
		const std::string &RowSuffix() const { return m_sRowSuffix; }
		const Entry *RowPart() const;
		const Parameter *RowParam() const;

		// A Composite(Color) that can be see-through names the row of its opacity
		// (0..1): the colour picker shows that as its last slider and the code gets two
		// more digits. Marks that row PartOf() this one.
		Entry &Alpha( const char *pszOpacityId ) { m_sAlpha = pszOpacityId ? pszOpacityId : ""; return *this; }
		const Entry *AlphaRow() const;

		// LeadsTo( id ): while this row is hidden the search still finds it and opens the
		// row that decides about it (which must be shown). A hidden part leads to its
		// parent without saying so. Without either a hidden row cannot be found.
		Entry &LeadsTo( std::function<std::string()> fn ) { m_LeadsTo = std::move( fn ); return *this; }
		Entry &LeadsTo( const char *pszId ) { return LeadsTo( [ s = std::string( pszId ) ]{ return s; } ); }
		std::string LeadsToId() const { return m_LeadsTo ? m_LeadsTo() : m_sPartOf; }

		// An Action's button text when it changes with the state ("Record" / "Record again").
		Entry &VerbText( std::function<std::string()> fn ) { m_VerbText = std::move( fn ); return *this; }

		// True while this Action is what the user does next: its button is filled with the accent.
		Entry &NextStepWhen( std::function<bool()> fn ) { m_NextStep = std::move( fn ); return *this; }
		bool   IsNextStep() const { return m_NextStep && m_NextStep(); }

		// Says in one line why changing this row has no effect right now although it can be
		// changed ("" = it has one).
		Entry &NoEffectWhen( std::function<std::string()> fn ) { m_NoEffect = std::move( fn ); return *this; }
		std::string NoEffectText() const { return m_NoEffect ? m_NoEffect() : std::string(); }

		Entry &Style( RowStyle e ) { m_eRowStyle = e; return *this; }
		RowStyle GetRowStyle() const { return m_eRowStyle; }
		// RowStyle::Tiles: a short live value per option ("6.9 ms").
		Entry &OptionValue( std::function<std::string( int )> fn ) { m_OptionValue = std::move( fn ); return *this; }
		std::string OptionValueText( int nValue ) const { return m_OptionValue ? m_OptionValue( nValue ) : std::string(); }

		// Row-level visibility (2026-11-07): the row exists only while `fn` is true.
		// Area::EntryCount()/EntryAt() skip a hidden row, so the sheet, the column
		// count, keyboard navigation and the command palette all behave as if it
		// were not declared. `fn` must be cheap and read already-known state; the
		// answer may change at run time. Why: "Block direct scanout" is only for the
		// Wayland backend and must be neither shown nor findable on the others.
		Entry &ShownWhen( std::function<bool()> fn );
		bool   Shown() const { return !m_Shown || m_Shown(); }

		// The value text of a row whose number alone says too little (2026-10-05:
		// the Crosshair box size's "2.5% . 24 px", the pixel figure depending on the
		// game's resolution). Replaces FormatDeclValue()'s "value + unit" for this
		// Entry in every host that draws the value (sheet row, Inspector row), so
		// they cannot disagree; ZeroMeans still wins at 0. Entry-only: no Parameter
		// has needed one.
		using ValueTextFn = std::function<std::string( const Value & )>;
		Entry &ValueText( ValueTextFn fn ) { m_ValueText = std::move( fn ); return *this; }
		const ValueTextFn &ValueTextOf() const { return m_ValueText; }

		// ---- Kind::Note only (2026-11-25) ---------------------------------
		// `Lines( n )`: the lines the row RESERVES, 1..kNoteMaxLines. Its height is
		// always that many lines whatever the text; longer text ends in "..." on the
		// last line and the Inspector carries the whole text. An empty text keeps the
		// height. Why: the owner's rule for True Sens: the controls must not move
		// while the text changes.
		// `FullWidth()`: the row spans the sheet above the columns (declare it first)
		// instead of sitting in its column. One column: no difference.
		// `Tone( fn )`: Normal or Warn, re-read when drawn.
		Entry &Lines( int n ) { m_nNoteLines = n < 1 ? 1 : ( n > kNoteMaxLines ? kNoteMaxLines : n ); return *this; }
		Entry &FullWidth() { m_bNoteFullWidth = true; return *this; }
		Entry &Tone( std::function<NoteTone()> fn ) { m_NoteTone = std::move( fn ); return *this; }
		bool   IsNote() const { return m_eKind == Kind::Note; }
		int    NoteLines() const { return m_nNoteLines; }
		bool   IsFullWidthNote() const { return m_eKind == Kind::Note && m_bNoteFullWidth; }
		NoteTone NoteToneNow() const { return m_NoteTone ? m_NoteTone() : NoteTone::Normal; }

		// A short warn-coloured status the sheet row draws left of its value (e.g.
		// "Restart to apply"). Evaluated every frame; an empty string draws nothing.
		// The label zone gives up the width it needs. Why: a row that needs a restart
		// must say so on the row, not only in its help text.
		Entry &StatusWhen( std::function<std::string()> fn ) { m_StatusWhen = std::move( fn ); return *this; }
		std::string StatusText() const { return m_StatusWhen ? m_StatusWhen() : std::string(); }

		// The yellow warning dot (glyph::WarnDot) on the sheet row, left of the value (and
		// of the status). Mirrors Area::WarnWhen. Why: the user: "direct scanout should
		// get the yellow circle, if it isnt on".
		Entry &WarnWhen( std::function<bool()> fn ) { m_WarnWhen = std::move( fn ); return *this; }
		bool   Warns() const { return m_WarnWhen && m_WarnWhen(); }

		// One disabled mechanism, and there is no overload without a reason
		// (API.md §5). The reason renders in Configure; the row draws at 0.55.
		Entry &DisabledUnless( std::function<bool()> pred, const char *pszReason );
		// A second condition with its own reason, asked only while
		// DisabledUnless() allows the row: for a row that greys for two
		// different things and has to say which one.
		Entry &AlsoDisabledUnless( std::function<bool()> pred, const char *pszReason );

		// ---- launch-option lock (superdoc/features/launch-option-lock.md) --
		// A SECOND, independent disabled mechanism, deliberately not folded
		// into DisabledUnless() above: that call OVERWRITES whatever
		// predicate/reason a row already carries (m_Enabled/m_sReason are a
		// single slot), and several of the rows this locks already have
		// their own DisabledUnless() for an unrelated reason (Sharpness's
		// "only FSR/NIS sharpen", the Custom-resolution steppers' "pick
		// Custom above", ...). Folding the launch-option check into that
		// same slot would silently drop whichever of the two conditions
		// registered first -- the exact bug a caller combining them by hand
		// would hit. So this keeps its own predicate/reason and
		// DisabledReason() ORs the two: the row is disabled if EITHER says
		// so, and the launch-option wording wins when both are true, since
		// it names an actual fix ("remove it from the launch options")
		// where the generic reason usually does not.
		//
		// The predicate is caller-supplied rather than this header knowing
		// about LaunchOptions.h/Opt -- keeps the registry (deliberately
		// free of everything but ImGui-free data, see this file's own
		// header) decoupled from a concrete flag enum. A call site passes
		// `[]{ return LaunchOptions::Given( LaunchOptions::Opt::Filter ); }`
		// and a reason built from LaunchOptions::Spelling() of that flag.
		Entry &LockedByLaunchOption( std::function<bool()> pred, const char *pszReason );
		// True only while the predicate above is both SET and currently
		// true -- i.e. the row is disabled specifically because of a launch
		// flag, as opposed to disabled for some other, unrelated reason.
		// This is what the Shell asks to decide whether to paint the
		// "LAUNCH OPTION" tag after the label (Shell.cpp's
		// DrawLaunchLockTag()) -- a row disabled for the OTHER reason (HDR
		// off, wrong filter, ...) still greys out via DisabledReason() but
		// draws no tag, since nothing about it was pinned by a flag.
		bool IsLaunchLocked() const;

		Entry &Validate( std::function<std::string( const std::string & )> fn );

		// ---- destructive actions (P3b) -----------------------------------
		// Arms an Action so that ONE press cannot perform it: the first press
		// swaps the verb for `pszPrompt` and reddens the chip, and only a
		// second, deliberate press invokes. Disarms on a timeout, on
		// selecting something else, or on the Inspector closing.
		//
		// WHY THIS IS A REGISTRY FEATURE RATHER THAN A MODAL THE CALLER
		// OPENS. This user has been explicit, after an agent wiped a config:
		// "There can be a button for it, but never delete configs
		// automatically." A confirmation that a call site has to remember to
		// build is a confirmation the next call site forgets -- and the
		// registry has no way to host a modal anyway, because a category
		// file cannot place a pixel (SPEC §5.2 clause 0). Declaring the
		// prompt makes the two-press flow a property of the DECLARATION, so
		// an action that destroys something is armed by construction.
		//
		// Only meaningful on Kind::Action; it is the verb chip that arms.
		Entry &Confirm( const char *pszPrompt );
		const std::string &ConfirmPrompt() const { return m_sConfirm; }
		bool  NeedsConfirm() const { return !m_sConfirm.empty(); }

		// ---- launcher visibility (issue #91) ------------------------------
		// Read-only entries are excluded from the palette structurally, via
		// ReadOnly() -- see CommandPalette.cpp's Build(). This flag is for
		// the rest: an entry that DOES have a setter but still makes no
		// sense to jump to from the launcher (the rationale belongs at the
		// call site). Default false, so no existing entry's palette
		// visibility changes without an explicit call.
		Entry &HideFromPalette() { m_bExcludeFromPalette = true; return *this; }
		bool  ExcludedFromPalette() const { return m_bExcludeFromPalette; }

		// ---- an Inspector-only verb (2026-11-05) ---------------------------
		// One button that lives ONLY in the Inspector: a labelled row with a
		// verb chip, drawn under the title on the row's own page (Configure and
		// Details) and in the AREA'S OVERVIEW -- the page an area opens on --
		// so it is reachable without first selecting the row. Enter/Space
		// fires it from the keyboard (Inspector focus; in the Overview, the
		// first shown verb of the area). `fnShown` (optional) hides it while
		// it is not relevant. Meant for a read-only (Facts) row whose one
		// related action does not deserve a sheet row of its own.
		//
		// Why: the Diagnostics area's "open the Hyprland docs" button sat in
		// the sheet as a row of its own; the user: "It should only show this
		// button on the inspector rail on the right side".
		// Not in the palette: like every read-only row, a jump target with
		// nothing to act on there; the area's keywords carry the search.
		Entry &InspectorVerb( const char *pszLabel, const char *pszVerb, std::function<void()> fn,
		                      std::function<bool()> fnShown = {} );
		bool  HasInspectorVerb() const { return (bool)m_InspVerbFn; }
		bool  InspectorVerbShown() const { return m_InspVerbFn && ( !m_InspVerbShown || m_InspVerbShown() ); }
		const std::string &InspectorVerbLabel() const { return m_sInspVerbLabel; }
		const std::string &InspectorVerbVerb() const  { return m_sInspVerbVerb; }
		void  InvokeInspectorVerb() const { if ( m_InspVerbFn ) m_InspVerbFn(); }

		// ---- Inspector-only switch (2026-11-07) ------------------------------
		// One bool switch drawn on the CONFIGURE page under the Inspector verb,
		// for a read-only (Facts) row that has one related setting. The row stays
		// a readout, so its "nothing here to set" note is not drawn when this is
		// set. Not a palette row, like the verb.
		// Why: the Diagnostics area's "Silence warning" belongs on the Direct
		// scanout row's Inspector, not as a sheet row of its own (the user marked
		// the spot on a screenshot).
		Entry &InspectorSwitch( const char *pszLabel, std::function<bool()> fnGet,
		                        std::function<void( bool )> fnSet );
		bool  HasInspectorSwitch() const { return (bool)m_InspSwitchGet; }
		const std::string &InspectorSwitchLabel() const { return m_sInspSwitchLabel; }
		bool  InspectorSwitchValue() const { return m_InspSwitchGet && m_InspSwitchGet(); }
		void  SetInspectorSwitch( bool b ) const { if ( m_InspSwitchSet ) m_InspSwitchSet( b ); }

		// ---- presentation flag: dropdown instead of segmented (2026-09-06) --
		// A Kind::Choice presents as a segmented strip when it fits and as
		// Choice's own auto-downgrade dropdown when it does not (SPEC §3.2/
		// §3.3) -- a caller has no say in that, on purpose (API.md §12.6).
		// This is the one override: it forces controls::Dropdown() instead of
		// controls::Choice() regardless of the measured fit, for an option
		// SET that is user-created or unbounded rather than a fixed few words
		// -- profiles.inherits (one row per saved profile) is the first and,
		// so far, only user. ui-design-guide.md's Dropdown entry has the
		// "when to use this vs segmented" rule. Still plain Kind::Choice with
		// an int index everywhere else that matters: the palette,
		// overlay_e2_set/get, the Inspector and persistence all keep reading
		// it exactly as before -- only the Sheet/Inspector row painter's
		// choice of atom changes.
		Entry &Dropdown() { m_bDropdownStyle = true; return *this; }
		bool  DropdownStyle() const { return m_bDropdownStyle; }

		// ---- presentation flag: segmented despite long labels (2026-11-07) --
		// Lifts ONLY SPEC §3.2's 8-character label rule for this Choice. The
		// option-count cap and the measured fit test stay, so a row too wide
		// for its lane still falls back to a dropdown (user decision D8).
		// Why: the user's workbench layout wants segmented buttons for labels
		// a little over eight characters; the fit test is what keeps a row
		// from being cramped, so the char rule is the one safe thing to lift.
		Entry &Segmented() { m_bSegmentedStyle = true; return *this; }
		bool  SegmentedStyle() const { return m_bSegmentedStyle; }

		// ---- presentation flag: capture a key chord (2026-09-08) ----------
		// A Kind::Text row whose value is a KEY CHORD. Exactly the same shape
		// as Dropdown() above and for the same reason: the row is still a
		// plain Kind::Text with a std::string binding everywhere that matters
		// (the palette, overlay_e2_set/get, the Inspector, persistence and
		// reset all keep reading it as before), and only the Sheet/Inspector
		// row painter's choice of atom changes -- controls::Chord() instead of
		// controls::Text().
		//
		// WHY A CAPTURE FIELD AND NOT A TEXT FIELD. The chord grammar
		// (`LCtrl+RShift`) is writable, and the console can still write it --
		// that is what `overlay_e2_set` and `ritz_keybind` are for, and it is
		// how the binding tests drive one. But asking a player to TYPE a
		// keysym name in order to change a keyboard shortcut is the wrong
		// question: they know the chord as a thing their hands do. So the
		// field listens instead, and the typed form stays as the scriptable
		// and documented fallback rather than as the interface. The listening
		// itself is not this file's business -- Keybinds.cpp arms it, swallows
		// the keys while it is armed, and hands back the chord.
		//
		// `pszAction` is the keybinds::ActionInfo id the chip arms (a plain
		// string, so this file still knows nothing of Keybinds.h). Named on
		// the row rather than parsed out of its id since 2026-09-22: the
		// Zoom and Autoclicker tabs carry their own copy of their hotkey row
		// (`zoom.bind`, `autoclicker.bind`) beside the Keybinds area's
		// `keybinds.<action>`, and ids are unique registry-wide, so the id
		// can no longer be what says which action a chip belongs to.
		Entry &Chord( const char *pszAction ) { m_sChordAction = pszAction; return *this; }
		bool  ChordStyle() const { return !m_sChordAction.empty(); }
		const std::string &ChordAction() const { return m_sChordAction; }

		// ---- the row's picture (2026-09-07; any row or area 2026-12-24) ----
		// WHICH picture belongs to this row, see PictureKind above. Today's Shell
		// draws it in the Inspector, above VALUES. Named, not a callback: the registry
		// stays a declaration of data, and a `std::function<void( ImRect )>`
		// here would be a general-purpose custom-draw escape hatch, which is
		// precisely the door SPEC §5.2's laws exist to keep shut.
		Entry &Picture( PictureKind eKind ) { m_ePicture = eKind; return *this; }
		PictureKind PictureOf() const;   // its own, else its area's when that is for the rows too

		// The effect of this row can (or cannot) be judged in the game's picture, see
		// Area::SeenInGame(). Unset = as the area says. Its Params follow it.
		Entry &SeenInGame( bool bSeen = true ) { m_SeenInGame = bSeen; return *this; }
		bool   IsSeenInGame() const;

		// ---- Composite(Anchor): a picture of the screen (2026-12-24) --------
		// Instead of the 3x3 grid the band shows a small screen with the placed thing
		// on it, to scale; it can be clicked and dragged. `scene` gives the sizes in
		// screen pixels, the two bindings are the margins from the anchored edges
		// (int, px), which a drag sets too. See superdoc/ui/STYLING-GUIDE.md.
		struct AnchorScene { float flScreenW = 0, flScreenH = 0, flW = 0, flH = 0; };
		Entry &AnchorPicture( std::function<AnchorScene()> scene, AnyBind marginX, AnyBind marginY )
		{
			m_AnchorScene = std::move( scene );
			m_AnchorMarginX = std::move( marginX );
			m_AnchorMarginY = std::move( marginY );
			return *this;
		}
		// One margin for both edges: a drag to a corner sets the smaller of the two distances.
		Entry &AnchorPicture( std::function<AnchorScene()> scene, AnyBind margin )
		{
			m_bAnchorOneMargin = true;
			return AnchorPicture( std::move( scene ), margin, margin );
		}
		bool AnchorOneMargin() const  { return m_bAnchorOneMargin; }
		bool HasAnchorPicture() const { return (bool)m_AnchorScene; }
		AnchorScene GetAnchorScene() const { return m_AnchorScene(); }
		const AnyBind &AnchorMarginX() const { return m_AnchorMarginX; }
		const AnyBind &AnchorMarginY() const { return m_AnchorMarginY; }

		// ---- the config key (Profiles v2, 2026-09-06) ----------------------
		// The dotted key this row's binding reads and writes in a profile
		// file ("fps_display.enabled", "reshade.vibrancy.strength") --
		// what the inheritance markers look up in config::OverriddenKeys().
		// A row whose registry id IS its config key (crosshair.line_length,
		// notifications.muted) need not declare one: Registry::KeyStateFor()
		// falls back to the id. A row that never resolves to a real key
		// (audio.*, cursor.*, the Log's filter) simply shows no marker --
		// see KeyStateFor()'s comment for why that is by design.
		Entry &Key( const char *pszDottedKey );
		const std::string &ConfigKey() const { return m_sKey; }

		// ---- Composite(List)'s items and verbs -----------------------------
		// The list's lines, exactly Samples()'s shape: a READ, re-asked every
		// frame the band is on screen, never a setter. The binding (axis A)
		// is the selected INDEX into this vector; -1 selects nothing.
		Entry &Items( std::function<std::vector<ListItem>()> fn );
		std::vector<ListItem> ListItems() const { return m_Items ? m_Items() : std::vector<ListItem>{}; }

		// One verb of the strip under the list. Declared like Action()'s
		// callback, drawn by the shell as equal-width chips in declaration
		// order. Not a fifth generator: these are the list's own actions, as
		// Action()'s verb is the row's, and a category still places no pixel.
		Entry &ListAction( const char *pszLabel, std::function<void()> fn, bool bDanger = false,
		                   std::function<std::string()> fnDisabledReason = {},
		                   bool bOnDoubleClick = false );
		// The same verb on a SECOND strip under the first (Profiles: Export and
		// Import sit one line below Create, Copy, Edit, Delete). A list with no
		// second-strip verb is exactly as tall as before; one with any is one
		// 44-unit line taller (Band.h). Indices from ListActionAt() still
		// run over every verb in declaration order, whichever strip it is on.
		Entry &ListActionRow2( const char *pszLabel, std::function<void()> fn, bool bDanger = false,
		                       std::function<std::string()> fnDisabledReason = {} );
		// 1, or 2 when any verb is on the second strip.
		int ListStripCount() const;
		size_t ListActionCount() const { return m_ListActions.size(); }
		const ListVerb &ListActionAt( size_t i ) const { return m_ListActions[ i ]; }

		// ---- generator 3: Configure rows ---------------------------------
		// Takes a LEAF, never an id. The full id is synthesised from the
		// parent, which is what makes the Prefix Law unrepresentable to break
		// rather than merely checked (API.md §4.2).
		Parameter &Param( const char *pszLeaf, const char *pszTitle, AnyBind bind );
		Parameter &Param( const char *pszLeaf, const char *pszTitle, AnyBind bind,
		                  const Option *pOptions, size_t nOptions );

		// ---- generator 4: Details readouts -------------------------------
		// std::function<Fact()> and nothing else. There is no Bind overload,
		// so Details cannot contain a control (SPEC §5.2 clause 4).
		Entry &Live( const char *pszLeaf, std::function<Fact()> fn );

		// ---- Composite(Graph)'s sample window ----------------------------
		// Exactly Meter's shape -- std::function returning a READ, with no
		// setter anywhere -- and for the same reason: a graph is read-only
		// by construction (ReadOnly() already returns true for Graph), so
		// there must be no route through which one could be given a
		// binding. This is not a fifth generator; it is the graph's value,
		// the way Meter() takes its scalar and Facts() its summary.
		Entry &Samples( std::function<SampleWindow()> fn );
		SampleWindow SampleData() const { return m_Samples ? m_Samples() : SampleWindow{}; }

		// A read-only row whose readouts ARE its page (2026-12-22, the delay
		// profiler; the user: "all of the values sitting inside of the inspector
		// rail"). Its CONFIGURE page -- the one the Inspector opens on -- draws
		// the Samples() graph, if any, and then the .Live() facts, in place of the
		// "nothing to set" sentence; DETAILS does not repeat them. In those facts
		// an empty value is a heading, an empty label a note across the page, and
		// both empty draws nothing. Data only: no draw callback.
		Entry &ReadoutPage() { m_bReadoutPage = true; return *this; }
		bool   IsReadoutPage() const { return m_bReadoutPage; }

		const std::string &Id() const       { return m_sId; }
		const std::string &Title() const    { return m_sTitle; }
		const std::string &HelpText() const { return m_sHelp; }
		// See Parameter::KeywordText().
		const std::string &KeywordText() const { return m_sKeywords; }
		const std::string &Unit() const     { return m_sUnit; }
		const std::string &ZeroWord() const { return m_sZeroMeans; }
		Kind  GetKind() const               { return m_eKind; }
		CompositeKind GetCompositeKind() const { return m_eComposite; }
		const AnyBind &Binding() const      { return m_Bind; }
		const Value &DefaultValue() const   { SyncRange(); return m_Default; }

		// ---- the second axis (composites only) ---------------------------
		// Area::Composite() is the ONLY factory that takes two bindings, and
		// Default( vA, vB ) the only setter that fills both. A composite
		// whose value is genuinely two numbers -- the anchor's row and
		// column -- would otherwise have to smuggle the pair through one
		// binding as a packed int or a string, which is exactly how the two
		// legacy Position Grid call sites drifted apart (SPEC §4.4).
		//
		// There is no third axis and no way to ask for one: a call site
		// passes bindA and bindB by position and cannot name a bindC.
		const AnyBind &BindingB() const     { return m_BindB; }
		const Value &DefaultValueB() const  { return m_DefaultB; }
		bool  HasRange() const              { return m_bHasRange; }
		float Lo() const                    { SyncRange(); return m_flLo; }
		float Hi() const                    { SyncRange(); return m_flHi; }
		float StepSize() const              { return m_flStep; }
		// ---- the option set, fixed or live (2026-09-06, requests item 7) --
		// Normally the set is copied once at registration. OptionsFrom()
		// makes it a READ, re-asked whenever the shell, the palette or
		// `overlay_e2_set` looks at the row -- which is what lets ONE row's
		// list follow another row's value (display.resolution.size follows
		// the Aspect above it) instead of needing one registered row per
		// list. The answer is cached and only re-assigned when it actually
		// differs, so a caller that iterates Options() and asks again inside
		// the loop cannot have the vector reallocated under it.
		//
		// Labels are borrowed `const char *` exactly as in the fixed form,
		// so a provider must return pointers with static lifetime.
		Entry &OptionsFrom( std::function<std::vector<Option>()> fn )
		{
			m_OptionsFn = std::move( fn );
			return *this;
		}
		const std::vector<Option> &Options() const
		{
			if ( m_OptionsFn )
			{
				std::vector<Option> now = m_OptionsFn();
				bool bSame = now.size() == m_Options.size();
				for ( size_t i = 0; bSame && i < now.size(); i++ )
					bSame = now[i].nValue == m_Options[i].nValue && now[i].pszLabel == m_Options[i].pszLabel;
				if ( !bSame )
					m_Options = std::move( now );
			}
			return m_Options;
		}

		size_t ParamCount() const { return m_Params.size(); }
		const Parameter &ParamAt( size_t i ) const { return *m_Params[ i ]; }
		size_t LiveCount() const { return m_Lives.size(); }
		const std::pair<std::string, std::function<Fact()>> &LiveAt( size_t i ) const { return m_Lives[ i ]; }

		bool ReadOnly() const;
		bool UsesValue() const { return UsesValueColumn( m_eKind ); }

		// ---- read side, for the shell -----------------------------------
		// The shell renders a registration; these are how it reads one.
		// Deliberately all const and all trivial: there is no way to reach
		// the stored std::functions themselves, only to ask them for their
		// current answer, so a renderer cannot rebind anything it draws.
		std::string Verb() const         { return m_VerbText ? m_VerbText() : m_sVerb; }
		void Invoke() const              { if ( m_Action ) m_Action(); }
		std::string SummaryText() const  { return m_Summary ? m_Summary() : std::string(); }
		double Scalar() const            { return m_Scalar ? m_Scalar() : 0.0; }

		// The disabled predicate's reason, or "" when enabled.
		std::string DisabledReason() const;

		// ---- reset (P3b) -------------------------------------------------
		// D6 decided that "differs from default" is shown by the accent left
		// edge and that the RESET ACTION moves into the Inspector -- but no
		// phase had implemented either half, so until now the E2 shell had
		// no way to reset anything at all. The legacy Config panel's four
		// per-group reset links (issue #43) would have been silently lost by
		// migrating that panel, which is exactly the kind of quiet feature
		// loss this project has suffered before.
		//
		// Reset is per-ROW and includes the row's PARAMETERS, because that
		// is what makes it the successor to a group link rather than a
		// weaker thing: the legacy "UI Scale" group is, in E2, the `UI scale`
		// row with dock and notification scale as its parameters, so one
		// reset there restores exactly what the old link did.
		//
		// A row that never declared a Default has nothing to reset TO, and
		// says so by having no affordance rather than by resetting to zero.
		bool HasDefault() const;
		bool IsAtDefault() const;
		void ResetToDefault() const;

	private:
		friend class Area;
		friend class Registry;
		friend class Parameter;

		Parameter &AddParam( const char *pszLeaf, const char *pszTitle, AnyBind bind,
		                     const Option *pOptions, size_t nOptions );

		std::string m_sId, m_sTitle, m_sHelp, m_sUnit, m_sZeroMeans, m_sKeywords, m_sReason, m_sKey;
		std::string m_sBrief, m_sShort, m_sPartOf, m_sRowSuffix, m_sAlpha;
		bool        m_bOnRow = false;
		RowStyle    m_eRowStyle = RowStyle::Plain;
		std::function<std::string()>      m_LeadsTo, m_NoEffect;
		std::function<std::string( int )> m_OptionValue;
		std::string m_sConfirm;   // Confirm() -- a destructive Action's second-press prompt
		std::function<bool()> m_Shown;   // ShownWhen()
		std::function<std::vector<ListItem>()> m_Items;        // Composite(List)
		std::vector<ListVerb>                  m_ListActions;  // Composite(List)
		bool        m_bExcludeFromPalette = false;   // HideFromPalette() -- issue #91
		std::string m_sInspVerbLabel, m_sInspVerbVerb;           // InspectorVerb()
		std::function<void()> m_InspVerbFn;
		std::function<bool()> m_InspVerbShown;
		std::string m_sInspSwitchLabel;                          // InspectorSwitch()
		std::function<bool()> m_InspSwitchGet;
		std::function<void( bool )> m_InspSwitchSet;
		bool        m_bReadoutPage        = false;   // ReadoutPage()
		bool        m_bDropdownStyle      = false;   // Dropdown() -- Profiles v2, 2026-09-06
		bool        m_bSegmentedStyle     = false;   // Segmented() -- 2026-11-07
		std::string m_sChordAction;                  // Chord() -- keybinds, 2026-09-08; empty = not a chord row
		PictureKind m_ePicture            = PictureKind::Nothing;   // Picture()
		std::optional<bool> m_SeenInGame;            // SeenInGame()
		ValueTextFn m_ValueText;                     // ValueText() -- 2026-10-05
		std::function<bool()>        m_WarnWhen;     // WarnWhen() -- 2026-11-13
		std::function<std::string()> m_StatusWhen;   // StatusWhen() -- 2026-11-08
		int                          m_nNoteLines = 1;        // Lines() -- Kind::Note
		bool                         m_bNoteFullWidth = false; // FullWidth() -- Kind::Note
		std::function<NoteTone()>    m_NoteTone;              // Tone() -- Kind::Note
		Kind          m_eKind      = Kind::Switch;
		CompositeKind m_eComposite = CompositeKind::Anchor;
		AnyBind     m_Bind, m_BindB;
		std::function<AnchorScene()> m_AnchorScene;   // AnchorPicture()
		AnyBind     m_AnchorMarginX, m_AnchorMarginY;
		bool        m_bAnchorOneMargin = false;
		void SyncRange() const
		{
			if ( !m_RangeFn )
				return;
			LiveRange r = m_RangeFn();
			m_flLo = r.flLo;
			m_flHi = r.flHi;
			m_Default = std::move( r.def );
		}
		std::function<LiveRange()> m_RangeFn;               // RangeFrom()
		mutable Value m_Default;
		Value       m_DefaultB;
		mutable float m_flLo = 0.0f, m_flHi = 0.0f;
		float       m_flStep = 0.0f;
		bool        m_bHasRange = false;
		mutable std::vector<Option> m_Options;                    // cache when m_OptionsFn is set
		std::function<std::vector<Option>()> m_OptionsFn;         // OptionsFrom() -- a live option set
		std::function<bool()> m_Enabled;
		std::function<bool()> m_LaunchLockPred;   // LockedByLaunchOption()
		std::function<bool()> m_AlsoEnabled;      // AlsoDisabledUnless()
		std::function<bool()> m_UsedElsewhere;    // Area::AlsoUsedBy()
		bool MainGreys() const;                   // the page's main switch is off and greys this row
		std::string m_sAlsoReason;
		std::string           m_sLaunchLockReason;
		std::function<std::string( const std::string & )> m_Validate;
		std::function<double()>      m_Scalar;    // Meter
		std::function<std::string()> m_Summary;   // Facts
		std::function<void()>        m_Action;    // Action
		std::function<SampleWindow()> m_Samples;  // Composite(Graph)
		std::string m_sVerb;
		std::function<std::string()> m_VerbText;     // VerbText()
		std::function<bool()>        m_NextStep;     // NextStepWhen()

		std::vector<std::unique_ptr<Parameter>> m_Params;
		std::vector<std::pair<std::string, std::function<Fact()>>> m_Lives;

		Area     *m_pArea = nullptr;
		Registry *m_pRegistry = nullptr;
		size_t    m_nGroup = 0;
	};

	// The STRUCTURAL class of a content line. Data, not styling: exactly like
	// ContentLine::nSeverity, the area states a class and the shell alone
	// decides the type role, colour and indent it draws with. The Log emits
	// only Plain; the Changelog emits the rest (see Overlay/ChangelogParse.h).
	//
	// Anything a parser cannot classify MUST come back as Plain rather than be
	// dropped -- a malformed document should read as unstyled text, never as
	// missing text.
	enum class ContentKind : uint8_t
	{
		Plain = 0,   // ordinary text; the Log's every line
		Heading,     // `#` / `##` -- a document or date heading
		Subheading,  // `###` -- a category within a heading
		Bullet,      // `- ...` -- one entry
		BulletCont,  // an indented continuation of the bullet above it
	};

	// One line of an area's content body. See Area::Content().
	struct ContentLine
	{
		int         nSeverity = 0;   // 0 info, 1 debug, 2 warn, 3 error
		std::string sScope;          // subsystem tag, drawn as a dim prefix; may be empty
		std::string sText;

		// ---- structure (P7) -----------------------------------------------
		ContentKind eKind = ContentKind::Plain;

		// A bullet's lead-in -- the `**Foo**` of `- **Foo**: rest` -- with its
		// asterisks already removed. Empty for every other kind, and for a
		// bullet that has none. Kept SEPARATE from sText rather than merged
		// with a marker, for two reasons: the shell can give it its own role
		// without re-parsing, and no literal `**` can reach the screen by way
		// of a formatting decision made in the wrong place.
		std::string sLead;

		// ---- identity and time (P6) ---------------------------------------
		// Both default to 0, which means "this content has no such thing" --
		// the Changelog's prose has neither, the Log has both. Every field
		// here is DATA; the shell alone decides how any of it is drawn, which
		// is the same split sScope already has (the area supplies the tag, the
		// shell chooses the brackets, the colour and the column).

		// A stable, unique number for this line, used BOTH as the line number
		// the shell prints AND as the identity a selection is remembered by.
		// It must not shift when a filter hides neighbouring lines or when a
		// bounded buffer evicts older ones -- a positional index would do
		// neither, and selecting line 12 only to have it become a different
		// line on the next frame is the bug this field exists to prevent.
		// 0 means the content is not numbered and not selectable.
		uint64_t ulSeq = 0;

		// Milliseconds since the Unix epoch, or 0 for "no timestamp".
		// Deliberately a SCALAR rather than a preformatted string: formatting
		// is a presentation decision, so it belongs to the shell (which also
		// needs to know the rendered width to align the column), exactly as
		// nSeverity is a scale here and a colour only once the shell maps it.
		uint64_t ulTimeMs = 0;
	};

	// =====================================================================
	//  Area -- one rail item / one sheet
	// =====================================================================
	// SPEC §8.1, after D8. NOTE (requests-2026-09-06.md item 1): the rail's
	// actual on-screen grouping and order are no longer derived from this
	// field -- Shell.cpp's own kRailOrder table (local to DrawRail()) is
	// the one place that lists all areas' rail groups and positions now,
	// deliberately independent of both this enum and each area's own
	// registration order. This enum still exists because Registry::Add()
	// takes one and every Area still carries it, but nothing outside this
	// header reads GetSection() any more. Left in place rather than
	// removed, to avoid an unrelated diff across every panel file's
	// reg.Add() call for a value none of them can see used.
	enum class Section : uint8_t { Display, System, Setup };

	// A card of a page: a named group of rows (2026-12-25). Area::Card() is optional; a
	// row no card names lands in a card with its registry group's name, so a new setting
	// needs nothing here.
	class CardDecl
	{
	public:
		// One short line under the name.
		CardDecl &Caption( const char *psz )  { m_sCaption = psz ? psz : ""; return *this; }
		// The switch that is the heading of the card; its rows are named as usual.
		CardDecl &Head( const char *pszId )   { m_sHead = pszId; return *this; }
		// A click on the name opens and closes it.
		CardDecl &Folds( bool bStartsOpen = false ) { m_bFolds = true; m_bStartsOpen = bStartsOpen; return *this; }
		// Spans the page above the columns.
		CardDecl &Wide()                      { m_bWide = true; return *this; }
		CardDecl &Draws( CardPicture e )      { m_ePicture = e; return *this; }
		// Rows whose id starts with this stand in two or three short columns after the
		// others, and one reason for all of them is said once.
		CardDecl &Grid( const char *pszPrefix ) { m_sGrid = pszPrefix; return *this; }

		const std::string &Name() const       { return m_sName; }
		const std::string &CaptionText() const { return m_sCaption; }
		const std::string &HeadId() const     { return m_sHead; }
		const std::vector<std::string> &Ids() const { return m_Ids; }
		int  Column() const                   { return m_nColumn; }
		bool CanFold() const                  { return m_bFolds; }
		bool StartsOpen() const               { return !m_bFolds || m_bStartsOpen; }
		bool IsWide() const                   { return m_bWide; }
		CardPicture Picture() const           { return m_ePicture; }
		bool InGrid( const std::string &sId ) const { return !m_sGrid.empty() && sId.compare( 0, m_sGrid.size(), m_sGrid ) == 0; }

	private:
		friend class Area;
		std::string m_sName, m_sCaption, m_sHead, m_sGrid;
		std::vector<std::string> m_Ids;
		int         m_nColumn = 0;
		bool        m_bFolds = false, m_bStartsOpen = false, m_bWide = false;
		CardPicture m_ePicture = CardPicture::Nothing;
	};

	// One card as it stands on the page right now: Area::Cards().
	struct CardView
	{
		std::string                sName;             // "" = no heading
		int                        nColumn = 0;
		const Entry               *pHead = nullptr;   // the switch in the heading
		std::vector<const Entry *> rows;
		const CardDecl            *pDecl = nullptr;   // null: made from a registry group
		// The one row a click anywhere on the card selects, or null when it has several.
		const Entry *Only() const;
	};

	class Area
	{
	public:
		// ---- the cards of the page ----------------------------------------
		// Declares one card in page order: its name, the ids of its rows, its column when
		// the page has two. Ids of rows that are hidden, parts or unknown are skipped.
		CardDecl &Card( const char *pszName, std::initializer_list<const char *> ids = {}, int nColumn = 0 );
		// The page: the declared cards, then one per registry group for the rows none of
		// them names. Without the main switch, without parts, and never an empty card.
		std::vector<CardView> Cards() const;
		// A declared id that no row of the area has: "" or the first one (a test's question).
		std::string UnknownCardId() const;

		// A short word for the navigation ("72 fps", "2 on"); "" draws none.
		Area &Tag( std::function<std::string()> fn ) { m_Tag = std::move( fn ); return *this; }
		std::string TagText() const { return m_Tag ? m_Tag() : std::string(); }
		// While the main switch is off every other row that can be set is greyed out
		// ("Works once Show HUD is on"). Rows need no DisabledUnless() of their own for it.
		Area &MainGreysRows() { m_bMainGreys = true; return *this; }
		bool  MainIsOff() const;   // greys rows, and is off now
		// Rows something else uses as well: while fnUsed says so the main switch being off does not
		// grey them. pszHelp is added to the help text of each. Call it after the rows are declared.
		Area &AlsoUsedBy( std::function<bool()> fnUsed, const char *pszHelp, std::initializer_list<const char *> ids );

		Area &Keywords( const char *pszKeywords );
		Area &Summary( std::function<std::string()> fn );
		Area &AvailableWhen( std::function<bool()> fn );

		// ---- the rail's warning sign (2026-11-05) -------------------------
		// While `fn` answers true the Shell's rail draws a warning triangle on
		// this area's row AND on its group's heading, so a problem is visible
		// even with the group closed or the rail collapsed to icons. `fn` runs
		// on the paint thread every frame the rail is drawn, so it must be a
		// cheap read of already-published state: no blocking, no child process.
		// Why: the user, about Diagnostics: "if something is active in the
		// diagnostics, it should show a warning sign on the OTHER category and
		// the Diagnostics tab name, to tell the user, to look there."
		Area &WarnWhen( std::function<bool()> fn );
		bool  Warns() const { return m_Warn && m_Warn(); }

		// ---- on or off (2026-12-24, superdoc/ui/THEME-API.md) --------------
		// MainSwitch( id ): the Switch row of this area that turns the whole thing
		// on and off, so a navigation can draw a lamp and flip it. OnState( fn ) is for an
		// area that has no such row but is still doing something or not (the frame
		// limiter with a limit, Shaders with one effect on): a lamp, nothing to flip. With
		// both, State() is the lamp ("something works") and MainOn() the switch: Shaders is
		// switched on and still unlit while no effect is.
		// Both optional; both cheap reads, asked every frame the navigation is drawn.
		// Why declared and not guessed from the first row: "Preview" is the first
		// switch of Shaders, "Adaptive sync" of General.
		enum class OnOff : uint8_t { NoState, Off, On };
		Area &MainSwitch( const char *pszEntryId ) { m_sMainSwitch = pszEntryId; return *this; }
		Area &OnState( std::function<bool()> fn )  { m_OnState = std::move( fn ); return *this; }
		OnOff State() const;
		bool  MainOn() const;
		// The main switch's row, or null (none declared, or not shown right now).
		const Entry *MainEntry() const;
		// Flips it like a click on its row. False: no main switch, or the row is
		// greyed out or locked by a launch option (ask MainEntry()->DisabledReason()).
		bool  ToggleMain() const;

		// Changes here can be judged in the game's picture: the menu fades away while
		// one of its values is being dragged (UI/Peek.h). A row can say otherwise
		// with its own SeenInGame( bool ).
		Area &SeenInGame() { m_bSeenInGame = true; return *this; }
		bool  IsSeenInGame() const { return m_bSeenInGame; }

		// The picture that explains this area (PictureKind). Today's Shell draws only
		// the rows' pictures; a theme may give the area's a place of its own.
		// bRows: also the picture of every row that has none of its own (all of them change it).
		Area &Picture( PictureKind eKind, bool bRows = false ) { m_ePicture = eKind; m_bRowPicture = bRows; return *this; }
		PictureKind RowPicture() const { return m_bRowPicture ? m_ePicture : PictureKind::Nothing; }
		PictureKind PictureOf() const { return m_ePicture; }

		// ---- the layer badge (P3b) ---------------------------------------
		// A short tag drawn right-aligned in the sheet header. It exists for
		// issue #43's question, which a settings UI must never leave
		// ambiguous: WHERE DOES WHAT I CHANGE HERE GET WRITTEN? For the
		// config areas that is "global", "app <id>" or "global only", and
		// the answer differs per area -- Appearance always writes
		// global.json even when a per-game override is active, which is a
		// routing rule the session state alone cannot express.
		//
		// It is an AREA property, not a row one, because it describes the
		// file a whole sheet routes to. A row-level badge would repeat the
		// same word down the sheet and still not be visible from Overview.
		Area &Badge( std::function<std::string()> fn );
		// The area's own badge, else the registry's default (Profiles v2:
		// the session profile, on every area that did not say otherwise --
		// see Registry::DefaultBadge()), else "".
		std::string BadgeText() const;

		void Group( const char *pszName );
		void GroupCount( const char *pszName );

		// ---- column control (2026-11-07) ----------------------------------
		// Columns( n ): the column count this area WANTS, replacing the
		// rows-per-column rule. Width still caps it (a narrow sheet gives 1).
		// WantedColumns() collapses the request to the number of columns that
		// have a SHOWN row, so an area whose second-column group is entirely
		// hidden (ShownWhen) lays out as one column. 0 = no request.
		// GroupColumn( c ) pins the MOST RECENTLY declared group to column c
		// (0-based) instead of greedy packing; a pin beyond the real column
		// count falls back to the last column. Unpinned groups stay greedy and
		// count the pinned weight. Call it right after Group()/GroupCount().
		// Why: greedy packing alone cannot give an area under 13 rows two
		// columns, or keep Status in the right one, as the user laid out on a
		// visual workbench.
		Area &Columns( int n ) { m_nWantedColumns = n; return *this; }
		void  GroupColumn( int nColumn );
		int   WantedColumns() const;
		// The pinned column of group `nGroup` (an index from GroupOf()), or -1.
		int   GroupPin( size_t nGroup ) const
		{
			return nGroup < m_Groups.size() ? m_Groups[ nGroup ].nColumn : -1;
		}

		// ---- the complete taxonomy. There are no other factories. --------
		Entry &Switch ( const char *pszId, const char *pszTitle, AnyBind bind );
		Entry &Slider ( const char *pszId, const char *pszTitle, AnyBind bind );
		Entry &Stepper( const char *pszId, const char *pszTitle, AnyBind bind );
		Entry &Choice ( const char *pszId, const char *pszTitle, AnyBind bind,
		                const Option *pOptions, size_t nOptions );
		Entry &Text   ( const char *pszId, const char *pszTitle, AnyBind bind );
		Entry &Bank   ( const char *pszId, const char *pszTitle, AnyBind bind,
		                const Option *pOptions, size_t nOptions );
		Entry &Action ( const char *pszId, const char *pszTitle, const char *pszVerb,
		                std::function<void()> fn );
		Entry &Meter  ( const char *pszId, const char *pszTitle,
		                std::function<double()> fn, double flLo, double flHi );
		Entry &Facts  ( const char *pszId, const char *pszTitle,
		                std::function<std::string()> fnSummary );
		Entry &Composite( const char *pszId, const char *pszTitle, CompositeKind eKind,
		                  AnyBind bindA, AnyBind bindB = {} );
		// Read-only running text (a tip, the outcome of an action). `fnText` is
		// re-read whenever the row is drawn; `pszTitle` heads its Inspector page.
		// `.Lines( n )` / `.FullWidth()` / `.Tone( fn )` shape it; see Entry.
		Entry &Note   ( const char *pszId, const char *pszTitle,
		                std::function<std::string()> fnText );

		// ================================================================
		//  CONTENT AREAS -- P3c
		// ================================================================
		// An area whose body is CONTENT rather than a list of settings.
		// Log is the only one: a settings sheet made of log lines is not a
		// settings sheet, and pretending each line is a row would put
		// thousands of them through the Six Budget and the Prefix Law for
		// no reason.
		//
		// Content() HANDS THE SHELL DATA AND NOTHING ELSE: a function
		// returning lines. The call site cannot place a pixel (SPEC §5.2
		// clause 0), cannot choose a font, a colour or a width, and cannot
		// lay anything out. The shell draws the view, exactly as it draws
		// every control.
		//
		// That distinction is why this outlived the migration seam it was
		// written to be contrasted with. P5 deleted Area::Escape(), which
		// handed a call site the sheet's own child window and let it run
		// arbitrary ImGui with every law suspended; it was temporary from
		// the day it was written and reached zero call sites in P3c. The
		// difference was never the amount of code -- it is that an escape
		// hatch takes the DRAWING away from the shell, and this does not.
		// Keep it that way: a Content() overload that took a draw callback
		// would be Escape() again under a third name.
		//
		// A content area STILL DECLARES ROWS, and they are still ordinary
		// rows: Log's filter bank, its text filter and its buffer facts all
		// go through the same grammar, the same Inspector and the same
		// help. They are drawn above the content. So an area is never
		// "rows or content" -- it is rows AND, optionally, a content body
		// beneath them.
		Area &Content( std::function<std::vector<ContentLine>()> fn );
		bool  HasContent() const { return (bool)m_Content; }
		std::vector<ContentLine> ContentLines() const
		{
			return m_Content ? m_Content() : std::vector<ContentLine>{};
		}

		// Whether the content view sticks to its newest line. Read by the
		// shell; declared by the area so the behaviour is a property of the
		// registration rather than shell state a category cannot see.
		Area &FollowsTail( std::function<bool()> fn );
		bool  FollowTail() const { return !m_FollowTail || m_FollowTail(); }

		// ---- where a content area's rows are hosted (P6) ------------------
		// By default a content area draws its rows in the SHEET, above the
		// body. RowsInInspector() moves them to the Inspector instead, so the
		// sheet is the content and nothing else.
		//
		// WHY THIS IS A HOSTING FLAG AND NOT A SECOND KIND OF ROW. The Log's
		// rows are the reason: sources, severity, text filter and auto-scroll
		// do not describe the log, they describe THE VIEW OF IT. Stacked above
		// the body they cost ~360px of the sheet -- the six-row toolbar the
		// conformance audit flagged -- and push the thing you came to read off
		// the screen. Moved into the Inspector they are still ordinary rows:
		// same grammar, same help, same palette entries, same Ctrl+D reset.
		// Only the region that draws them changes, which is precisely what the
		// Inspector is for.
		//
		// It is an AREA property because it is one decision about one screen's
		// shape. A per-row version would let an area scatter half its controls
		// into the Inspector and leave the rest behind, which is not a layout
		// anyone would choose on purpose.
		Area &RowsInInspector();
		bool  AreRowsInInspector() const { return m_bRowsInInspector; }

		// ================================================================
		//  DYNAMIC AREAS -- P3b
		// ================================================================
		// An area whose ROW SET is discovered at runtime instead of being
		// declared at startup. Audio is the first and, so far, the only
		// one: PipeWire streams appear and disappear while the overlay is
		// open, so "one row per active stream" cannot be written down in
		// RegisterAll().
		//
		// WHY THIS IS A REGISTRY FEATURE AND NOT A TRICK IN THE AUDIO
		// FILE. The obvious workaround is a fixed pool of N slots, each
		// bound to "whichever stream is currently at index i" and greyed
		// when there are fewer than i streams. That fits the existing laws
		// with no changes at all -- and it is wrong, for a reason worth
		// recording: slot identity would be POSITIONAL. A stream ending
		// shifts every stream after it down one slot, so the slider under
		// the pointer silently changes which application it controls. That
		// is not a cosmetic problem; it is the volume of the wrong program
		// moving. Identity has to come from the stream, so the row's id
		// has to come from the stream, so the row set has to be rebuilt.
		//
		// HOW THE FOUR LAWS SURVIVE IT:
		//
		//   * ID UNIQUENESS holds because a rebuild RELEASES the ids the
		//     previous build claimed before the builder runs. Ids are also
		//     derived from the PipeWire node id, which the server does not
		//     reuse while a node lives, so two live streams cannot collide.
		//   * THE PREFIX LAW is untouched -- a rebuilt Entry mints its
		//     Params through the same synthesis every other Entry uses.
		//   * THE SIX BUDGET is untouched, and is checked per Entry as it
		//     is built, exactly as at startup.
		//   * HELP IS REQUIRED is the one that genuinely changes, and it
		//     is stated plainly rather than hidden: Registry::SelfTest()
		//     runs once after RegisterAll(), so a row built later has
		//     never been through it. SyncIfStale() therefore re-runs the
		//     help and prefix checks over THIS AREA after every rebuild.
		//
		// THE CONSEQUENCE, STATED. A law violation aborts (D11.6), and a
		// rebuild happens mid-session, so a malformed dynamic row is a
		// mid-session abort rather than a boot failure. That is a real
		// widening of when the guillotine can fall. It is acceptable only
		// because a dynamic row is GENERATED -- no human types one -- so
		// the failure is in one code path that a unit test can run against
		// a fabricated stream list without a compositor. tests/
		// test_overlay_ui.cpp does exactly that.
		//
		// `fnGeneration` is polled every frame and must be cheap; the
		// builder runs only when its answer changes. Make it a function of
		// everything the ROWS depend on (the set of streams AND their
		// names), never of the values those rows read -- a generation that
		// changed with the volume would rebuild the area mid-drag.
		Area &Rebuilds( std::function<uint64_t()> fnGeneration,
		                std::function<void( Area & )> fnBuild );
		bool  IsDynamic() const { return (bool)m_Build; }

		// Rebuilds if the generation moved. Returns true if it rebuilt.
		// The shell calls this once per frame, BEFORE it reads anything
		// out of the area -- a rebuild frees every Entry the area held, so
		// no Entry pointer may be held across it. Selection is by id
		// string and therefore survives.
		bool SyncIfStale();

		const std::string &Id() const    { return m_sId; }
		const std::string &Title() const { return m_sTitle; }
		Section GetSection() const       { return m_eSection; }
		// The SHOWN entries only (Entry::ShownWhen): EntryAt( i ) is the i-th shown
		// one, so every loop over 0..EntryCount() skips a hidden row for free.
		//
		// THE SHOWN SET IS A SNAPSHOT, not a live answer. A ShownWhen predicate
		// may depend on a value a control on the SAME sheet changes, and a click
		// runs that setter in the middle of the draw pass; evaluated live, the
		// row set shrank under a loop that had already counted it and indexed
		// past the entry list (a crash, 2026-11-20). So the set is taken at ONE
		// point per frame -- Registry::SnapshotShown(), right after the dynamic
		// areas resync at the top of the shell's draw -- and EntryCount(),
		// EntryAt(), GroupOf() and WantedColumns() all read it. A click that
		// flips a predicate shows from the NEXT frame. An area never snapshotted
		// (tests, startup, SelfTest) takes its first one lazily. Areas without a
		// ShownWhen row skip all of it.
		size_t  EntryCount() const
		{
			if ( !m_bAnyShownWhen )
				return m_Entries.size();
			if ( !m_bShownValid )
				SnapshotShown();
			return m_ShownRaw.size();
		}
		// An index >= EntryCount() yields the shared inert sink Entry (the same
		// one a rejected registration returns), never a read past m_Entries.
		const Entry &EntryAt( size_t i ) const { return EntryPtr( i ); }
		// The rows that are hidden right now.
		void ForEachHidden( const std::function<void( const Entry & )> &fn ) const
		{
			if ( m_bAnyShownWhen )
				for ( const auto &p : m_Entries )
					if ( !p->Shown() )
						fn( *p );
		}

		// Re-evaluates every ShownWhen predicate once and keeps the answer until
		// the next call. Cheap no-op without a ShownWhen row.
		void SnapshotShown() const;

		// Whether this area is currently offerable at all (SPEC's rail hides
		// what a machine cannot do). No predicate means always available.
		bool Available() const { return !m_Available || m_Available(); }

		// The area's own one-line summary, for the Overview card. Empty when
		// none was registered.
		std::string SummaryText() const { return m_Summary ? m_Summary() : std::string(); }

		struct GroupBand { std::string sName; bool bCounted = false; size_t nFirstEntry = 0; int nColumn = -1; };
		const std::vector<GroupBand> &Groups() const { return m_Groups; }

		// Which band entry `i` sits under. Recorded on the Entry when it was
		// emitted -- i.e. the band that was open at the moment of declaration
		// -- rather than re-derived from nFirstEntry ranges at draw time. The
		// two would agree today; only one of them stays right if a band is
		// ever declared with no entries under it.
		size_t GroupOf( size_t i ) const { return EntryPtr( i ).m_nGroup; }

	private:
		friend class Registry;
		friend class Entry;

		Entry &Emit( const char *pszId, const char *pszTitle, Kind eKind, AnyBind bind );

		// The i-th shown entry, or the inert sink when i is out of range.
		const Entry &EntryPtr( size_t i ) const
		{
			if ( !m_bAnyShownWhen )
				return i < m_Entries.size() ? *m_Entries[ i ] : NoEntry();
			if ( !m_bShownValid )
				SnapshotShown();
			return i < m_ShownRaw.size() && m_ShownRaw[ i ] < m_Entries.size()
			     ? *m_Entries[ m_ShownRaw[ i ] ] : NoEntry();
		}
		static const Entry &NoEntry();

		std::string m_sId, m_sTitle, m_sKeywords;
		Section     m_eSection = Section::Display;
		std::function<std::string()> m_Summary;
		std::function<bool()>        m_Warn;       // WarnWhen()
		std::string                  m_sMainSwitch;   // MainSwitch()
		std::function<bool()>        m_OnState;
		bool                         m_bSeenInGame = false;
		PictureKind                  m_ePicture = PictureKind::Nothing;
		bool                         m_bRowPicture = false;
		std::function<std::string()> m_Badge;
		std::function<bool()>        m_Available;
		std::function<std::vector<ContentLine>()> m_Content;  // content areas -- see Content()
		std::function<bool()>        m_FollowTail;
		bool                         m_bRowsInInspector = false;  // see RowsInInspector()
		std::function<uint64_t()>    m_Generation;  // dynamic areas -- see Rebuilds()
		std::function<void( Area & )> m_Build;
		uint64_t                     m_ulGeneration = 0;
		bool                         m_bBuilt = false;
		std::vector<std::unique_ptr<Entry>> m_Entries;
		bool                         m_bAnyShownWhen = false;   // an entry has ShownWhen()
		// The snapshot (see EntryCount()): raw indices into m_Entries of the shown
		// rows. Dropped (m_bShownValid = false) whenever m_Entries changes.
		mutable std::vector<size_t>  m_ShownRaw;
		mutable bool                 m_bShownValid = false;
		int                          m_nWantedColumns = 0;      // Columns()
		std::vector<GroupBand>       m_Groups;
		std::deque<CardDecl>         m_Cards;       // Card(); a deque so a returned reference stays
		std::function<std::string()> m_Tag;
		bool                         m_bMainGreys = false;
		Registry   *m_pRegistry = nullptr;
	};

	// =====================================================================
	//  Registry
	// =====================================================================
	class Registry
	{
	public:
		Area &Add( const char *pszId, const char *pszTitle, Section eSection );

		size_t AreaCount() const { return m_Areas.size(); }
		const Area &AreaAt( size_t i ) const { return *m_Areas[ i ]; }
		const Area *FindArea( const std::string &sId ) const;

		// Every registered id, Params included. Lookup for the palette, and
		// the uniqueness law's own bookkeeping.
		// Both read the LIVE predicates (not the frame snapshot): the console thread
		// calls them too, and a hidden row must not be findable at once.
		const Entry *FindEntry( const std::string &sId ) const;
		// What a page only reports, nothing one can set, stands in one place for all of them:
		// Compatibility > Current state. Report() registers such a read-only row from where its
		// data lives; ReportsGoTo() names the area, before or after, the order does not matter.
		void Report( std::function<void( Area & )> fnRegister );
		void ReportsGoTo( Area &area, const char *pszGroup );
		// Also while it is hidden: for the search (Entry::LeadsTo) and for tests.
		const Entry *FindHiddenEntry( const std::string &sId ) const;
		// The row of the page a setting is reached through: itself, or the row it is a part of.
		const Entry *RowOf( const Entry &e ) const;
		const Parameter *FindParam( const std::string &sId ) const;

		// Takes the per-frame shown-row snapshot of every area (Area::EntryCount()).
		// The shell calls it once per frame, right after SyncDynamicAreas().
		void SnapshotShown() const;

		// Runs after RegisterAll(). Checks the two laws that cannot be decided
		// at the moment of the call that breaks them:
		//   * HELP IS REQUIRED -- an Entry or Param may legally be built one
		//     fluent call at a time, so "no Help() yet" is only a violation
		//     once registration is over.
		//   * THE PREFIX LAW, re-checked. Param ids are synthesised, so this
		//     can only fail if someone reaches past the synthesis; checking it
		//     anyway costs nothing and makes the law visible in a test.
		// Returns the number of violations reported.
		size_t SelfTest();

		// The same two checks SelfTest() makes, over ONE area. A dynamic
		// area's rows are built after SelfTest() has already run, so this
		// is how they are still held to the laws -- see Area::Rebuilds().
		size_t SelfTestArea( const Area &area );

		// Rebuilds every dynamic area whose generation moved. The shell
		// calls this once per frame, before it reads anything out of an
		// area. Returns how many rebuilt. See Area::Rebuilds().
		size_t SyncDynamicAreas();

		// ---- Profiles v2 (2026-09-06): the session, registry-wide -------
		// The badge every area shows unless it declared its own -- issue
		// #43's question ("where does what I change here get written?")
		// now has ONE answer for every routed area, the session profile,
		// and only Appearance ("global only") differs. Set once, by the
		// Profiles area's registration, so no other panel has to know what
		// a profile is.
		Registry &DefaultBadge( std::function<std::string()> fn );

		// The inheritance seam. Three answers the shell needs and the
		// registry cannot know on its own: the session profile's parent
		// (empty = none), what state a dotted key is in, and how to drop an
		// override. Registered by the Profiles area beside DefaultBadge();
		// until then every row answers Plain and the markers stay off.
		//
		// The registry stays free of the config layer on purpose: it is
		// data plus laws, testable without a disk, and the panels that own
		// the bindings are the ones that know the keys (Entry::Key()).
		Registry &Inheritance( std::function<std::string()> fnParent,
		                       std::function<InheritState( const std::string & )> fnState,
		                       std::function<bool( const std::string & )> fnReset );
		std::string InheritedParent() const { return m_fnParent ? m_fnParent() : std::string(); }
		bool ResetKeyToInherited( const std::string &sKey ) const { return m_fnReset && m_fnReset( sKey ); }

		// The rail's items, in RailOrder()'s fixed order below -- never
		// registration order. Skips an id RailOrder() names but this
		// registry never registered (a test's own trimmed-down registry)
		// and an area that is registered but not Available(). Shell.cpp's
		// DrawRail() and its keyboard cycling both call this, so the
		// pointer, the keyboard and Ctrl+Left/Right can never disagree
		// about the sequence.
		std::vector<const Area *> RailAreas() const;

		// The key a declaration resolves to -- its Key(), else its id --
		// and that key's state. A key the config layer does not know
		// answers Plain, which is what makes it safe to fall back to the id:
		// a row whose id merely LOOKS like a key ("audio.stream") gets no
		// marker rather than a wrong one.
		template <typename TDecl>
		InheritState KeyStateFor( const TDecl &decl ) const
		{
			if ( !m_fnState )
				return InheritState::Plain;
			return m_fnState( decl.ConfigKey().empty() ? decl.Id() : decl.ConfigKey() );
		}
		template <typename TDecl>
		static std::string KeyOf( const TDecl &decl )
		{
			return decl.ConfigKey().empty() ? decl.Id() : decl.ConfigKey();
		}

	private:
		friend class Area;
		friend class Entry;

		std::function<std::string()>                          m_DefaultBadge;
		std::function<std::string()>                          m_fnParent;
		std::function<InheritState( const std::string & )>    m_fnState;
		std::function<bool( const std::string & )>            m_fnReset;

		// Returns false (and reports Law::UniqueId) if the id is taken.
		bool ClaimId( const std::string &sId );

		// Gives an id back, so a dynamic area's rebuild does not collide
		// with the build it replaces. Only Area::SyncIfStale() calls this,
		// and only for ids that area itself claimed.
		void ReleaseId( const std::string &sId );

		std::vector<std::unique_ptr<Area>> m_Areas;
		std::vector<std::function<void( Area & )>> m_Reports;   // waiting for ReportsGoTo()
		Area *m_pReportArea = nullptr;
		std::vector<std::string>           m_ClaimedIds;
	};

	// =====================================================================
	//  Rail order & groups -- presentation, not registry structure
	// =====================================================================
	// requests-2026-09-06.md item 1 first shaped this into four groups:
	// "Reorder the left sidebar: DISPLAY (General, Resolution, Upscaling,
	// Frame limiter, HDR, Shaders); MISC (HUD, Mixer, Crosshair); SETTINGS
	// (Profiles, System, Appearance); OTHER (Log, Changelog)." REGROUPED to
	// six groups 2026-09-27 (I7, rail regroup task), the user's own table:
	// "Display: General, Resolution, Upscaling [+ the pre-existing Frame
	// limiter, HDR, Shaders, kept in their relative order -- the user said
	// 'reorder SOME of the categories', naming only the first three].
	// Overlay: HUD, Crosshair, Zoom, Cursor. Input: General [new, added by
	// a sibling task -- Force grab cursor/keyboard], Autoclicker, Null
	// binds. Misc: Mixer. Settings: Profiles, System, Appearance,
	// Keybinds [unchanged except Cursor left for Overlay]." Why a sixth and
	// seventh group instead of folding into MISC/SETTINGS: MISC had grown
	// to seven areas (HUD, Mixer, Crosshair, Zoom, Autoclicker, Null
	// binds, and one social feature) spanning three unrelated concerns -- things drawn
	// over the game (HUD/Crosshair/Zoom/Cursor), things that intercept
	// input (Autoclicker/Null binds, soon General's grab toggles too) and
	// one unrelated social feature -- so OVERLAY and INPUT split
	// those two concerns out into their own tabs, leaving MISC as the true
	// leftover (see below).
	//
	// Deliberately NOT Section above (see that enum's own comment) and NOT
	// derived from registration order -- this is its own fixed, hand-
	// ordered table. It lives HERE, in Registry.h/.cpp, rather than in
	// Shell.cpp (where the rail is actually drawn), for one reason: this
	// test binary does not link Shell.cpp or any panel file (see
	// tests/meson.build's own comment on why Registry is kept ImGui-free),
	// so a table that lived only in Shell.cpp could not be pinned by a
	// plain unit test. Putting it beside Section, which every area's own
	// reg.Add() call already takes, keeps the one other rail-ordering
	// concept in the same file.
	//
	// input.general does not exist as a registered Area yet -- a sibling
	// task adds it (the Force grab cursor/keyboard toggles, moved out of
	// display.general). Its slot is in the table below anyway:
	// Registry::RailAreas() already tolerates a slot whose id FindArea()
	// cannot resolve (skipped, not a crash -- see that function and the
	// "falls back to Other"/"RailAreas() follows the fixed order" tests),
	// which is exactly the property that lets the rail table and the area
	// that fills it land in separate commits without either one breaking.
	//
	// `Nothing` was added 2026-09-27 for the rail accordion (I2, D2/D6): it
	// is never an area's group (RailGroupForId() never returns it) -- it is
	// the ACCORDION's own value, meaning "every group is closed right now".
	// `Nothing`, not `None`: same reason PictureKind and InheritState above
	// both avoid it -- X11's headers, which a translation unit that
	// includes this one (steamcompmgr.cpp) transitively pulls in,
	// `#define None 0L`, so `RailGroup::None` failed to compile there even
	// though this header alone never sees an X11 include. See the
	// accordion section below.
	//
	// MOTION (2026-10-04) is the seventh group, between DISPLAY and OVERLAY: Frame
	// generation (moved out of DISPLAY) and Motion blur. The user's own words for
	// the architecture it sits on: "you're basically only building the GUI in this
	// chat and most of the stuff should go into the frame gen itself" -- the two
	// features are separate switches that work alone and together ("all of them are
	// kind of separate, but they can all be turned on at the same time"), so they
	// are one group of their own rather than two more rows in DISPLAY.
	//
	// AUDIO (2026-10-22) is a group between INPUT and MISC: Mixer (volume
	// only) and Effects (the compressor/limiter, "Dynamics"). The user: "We should
	// have a seperate audio category. 1. Mixer (Volume Only) 2. Effects (Compressor
	// Only for now) 3. Visualizer ..." (the Visualizer is a later task). Mixer left
	// MISC. MISC, left holding only the Friends list, was removed with it on
	// 2026-11-27 and restored the same day to hold the Steam Overlay area, at the
	// user's request: "Put it into the "Misc" tab, instead of "Settings"".
	enum class RailGroup : uint8_t { Display, Motion, Overlay, Input, Audio, Misc, Settings, Other, Nothing };

	const char *RailGroupName( RailGroup eGroup );

	struct RailSlot { const char *pszAreaId; RailGroup eGroup; };

	// The table itself, and its length -- exposed as data (not just a
	// lookup) so a test can walk every slot directly, the same way
	// test_overlay_ui.cpp's icon census walks its own pinned area list.
	const RailSlot *RailOrder();
	size_t          RailOrderCount();

	// An id RailOrder() does not name (an area registered and not yet
	// placed in the table) answers Other -- the same fallback an unplaced
	// area gets when it reaches the rail at all.
	RailGroup RailGroupForId( const std::string &sAreaId );
	inline RailGroup RailGroupFor( const Area &area ) { return RailGroupForId( area.Id() ); }

	// =====================================================================
	//  The rail accordion (2026-09-27, I2 -- D2/D6)
	// =====================================================================
	// The user, dictating the request this implements: "make the categories
	// that we have now look like tabs and when one of them is pressed, it
	// extends the options for the category like tabs below it." Only one
	// group open at a time; opening a group closes the others; the group
	// does not have to stay open (clicking it again collapses it, and
	// RailGroup::Nothing -- "every group closed" -- is a legal state).
	//
	// WHY THIS IS HERE AND NOT IN Shell.cpp, same reason RailOrder() is
	// (see that table's own comment): the test binary that has to pin this
	// rule links no ImGui and no Shell.cpp, so a rule that lived only in
	// DrawRail() could not be pinned by a plain unit test. This is genuinely
	// UI interaction state, not registration -- but it is PURE state, no
	// ImGui, no registry instance required, so it belongs beside the other
	// rail presentation logic rather than forcing a fourth file into scope.
	//
	// WHY "select an area -> open its group" HAS NO WRAPPER HERE: it is
	// exactly RailGroupForId( sAreaId ) -- already declared, already tested
	// above. Shell.cpp's own SetSelectedArea() helper (the one place every
	// one of its selection-changing call sites routes through) calls that
	// directly; a same-named forwarding function here would be a second
	// name for one fact.

	// A press on a group's OWN header. Closes it if it was the open one,
	// opens it (implicitly closing whatever else was open, since there is
	// only ever one RailGroup value) otherwise.
	inline RailGroup AccordionOnHeaderClicked( RailGroup eCurrentlyOpen, RailGroup eClicked )
	{
		return ( eCurrentlyOpen == eClicked ) ? RailGroup::Nothing : eClicked;
	}

	// The rows DrawRail() actually draws (and Up/Down actually reaches) for
	// a given open group: every area in `railAreas` (RailOrder() order,
	// already filtered to Available() -- Registry::RailAreas()'s own
	// return) whose group is `eOpen`. RailGroup::Nothing -> empty: every group
	// collapsed. Every group's HEADER is still always drawn regardless of
	// this list -- only the AREA rows underneath a closed header vanish.
	std::vector<const Area *> VisibleRailAreas( const std::vector<const Area *> &railAreas,
	                                             RailGroup eOpen );

	// The rail's row-height constants, named here rather than left as
	// literals inside Shell.cpp's DrawRail(), for one reason: RailContentHeightPx()
	// below has to compute EXACTLY the number DrawRail()'s own Walk() does, and
	// duplicating the three magic numbers by hand in two files is exactly the kind
	// of thing that silently drifts. Both read these same constants, so they
	// cannot disagree. Base units (scale 1.0) -- Shell.cpp's own Px() is the
	// identity there, which is what lets a test call this with no ImGui context
	// and no display_scale at all.
	namespace railmetrics
	{
		inline constexpr float kItemH     = 40.0f;   // index.html's .ri
		// I6 (2026-09-27, post-QC round 3): 26 -> 30. QC's finding 1 ("the
		// headers still read dimmer and smaller than the module labels under
		// them ... the two shots are nearly indistinguishable at header
		// level") is only half a colour problem: a 26px band could not hold
		// the module rows' OWN tok::kIconBox (24px) glyph with any margin at
		// all, which is why I5 had to shrink the header glyph to 18px -- and
		// an 18px glyph in its own narrower column is exactly what put the
		// header icon/label columns 3-7px off the module rows' below them
		// (QC finding 3). 30px holds a full 24px icon box with 3px of margin
		// each side, so the header draws its glyph in the SAME box, at the
		// SAME x, as the rows it owns, and has room for TypeRole::Title
		// (Mono 600 14.5) instead of the smaller Section (Mono 500 13.5).
		// The fit budget is nowhere near this: the busiest real group (MISC,
		// 7 areas) lands at ~472px against 878px at 1080p/scale 1 -- see the
		// "busiest group still fits" test, which is what pins that claim.
		// I8 (2026-09-27, post-I7): 30 -> kItemH (40). The user: "The
		// individual categories seem kind of small, tallness-wise, compared
		// to the actual tabs below them, which looks kind of off." I6's own
		// 30px was sized to fit the module rows' 24px icon box with margin
		// to spare, not to MATCH the rows' own 40px height -- so even after
		// I6 fixed the icon/label column alignment (QC finding 3), the pill
		// itself stayed visibly shorter than the rows it sits above, which
		// is exactly what read as "off". Derived from kItemH rather than a
		// second literal, so the header and the rows it owns can never
		// drift apart again the way 26 -> 30 -> ? already did once. Every
		// draw inside the header pill (icon, chevron, the open pill's own
		// accent bar) is already positioned off rcHdr's own y0/y1 or its
		// vertical centre, and Label()/DrawText() already centres text
		// vertically in whatever rect it is given (Controls.cpp's DrawText,
		// `rcClip.Min.y + ( rcClip.GetHeight() - size.y ) * 0.5f`) -- so
		// raising this one constant re-centres everything with it; nothing
		// else needed a coordinate change. TypeRole::Title (Mono 600 14.5)
		// is kept, not stepped up: a module row's OWN 40px-tall rcItem
		// already carries its Label text (Sans 400 16) with the same kind
		// of vertical headroom, so a header pill with visible space above
		// and below its (smaller, by design -- see I6's own comment) Title
		// text at 40px matches the rows' existing rhythm rather than
		// looking empty; stepping the role up would also blur the
		// deliberate header/row type distinction I6 built (bold mono
		// upper-case vs plain sans) for no gain on the actual complaint,
		// which was tallness, not smallness of the glyphs. The fit budget
		// is nowhere near this either: the busiest real group (DISPLAY, 6
		// areas) lands at ~568px against 878px at 1080p/scale 1 -- see the
		// "busiest group still fits" test.
		inline constexpr float kHeaderH   = kItemH;   // the group header/tab -- same height as a module row
		// I3 (2026-09-27, post-QC): 4 -> 8 (tok::kXS -> tok::kS). At 4px a
		// closed header's own SurfaceRaised tint sat close enough to the next
		// header's that the QC pass ("Open and closed headers barely differ
		// ... they read as section dividers") could not tell two adjacent
		// PILLS apart from one continuous band with an internal rule. There
		// is no height budget pressure to weigh against this: the accordion
		// only ever draws ONE group's rows at once, so the busiest real
		// group (MISC, 6-7 areas) still lands at ~376px against an 878px
		// budget at 1080p/scale 1 (see the "busiest group still fits" test)
		// -- the four extra px per header change is nowhere near the limit.
		//
		// I6 (2026-09-27, post-QC round 3): 8 -> 12 (tok::kM). QC measured
		// I5's split as "about 4px above the first row and 5px below the
		// last one ... the old top gap was only about 6px, so the change is
		// barely visible" -- correct, and the cause is the BASE, not the
		// split: half of 8 is 4, and 4px at scale 1 is under the threshold
		// where an eye reads a gap as a gap at all. Raising the base to
		// tok::kM makes the halves 6px each, which IS a visible breathing
		// gap, and the wider closed-to-closed gap is itself part of QC's
		// finding 1 (four pills with 12px of rail between them read as four
		// tabs; with 8px they read as one banded column).
		inline constexpr float kHeaderGap = 12.0f;   // tok::kM, after a CLOSED header (I3, I6)
		// I5 (2026-09-27, spacing): half of kHeaderGap. The user, on I3's own
		// result: "the spacing towards the last shown module and the next
		// category is zero, but it should get half of the spacing thats on
		// the top (top decreases, bottom increases)." I3 put the WHOLE gap
		// above an open group's first row and none below its last one; this
		// splits that one T into T/2 above and T/2 below, so the open
		// group's own row block now sits centred in its gap on both sides
		// instead of hugging the header above it and the next header below.
		// Only the OPEN group's own header-to-row and row-to-next-header
		// gaps use this -- a CLOSED header's gap to its neighbour is
		// untouched (still the full kHeaderGap, I3's own "visible gap
		// between adjacent pills" fix, which this must not undo).
		// I6: still exactly half of kHeaderGap, so the user's own "half of
		// the spacing thats on the top" survives the base change -- but now
		// 6.0f rather than 4.0f. Measured against the ORIGINAL (pre-I5) rail
		// that the user was looking at when they complained: top 8 -> 6
		// ("top decreases"), bottom 0 -> 6 ("bottom increases"), and 6px is
		// above the perceptibility floor 4px sat under.
		inline constexpr float kHeaderGapOpen = kHeaderGap * 0.5f;   // 6.0f
		inline constexpr float kPad       = 8.0f;    // tok::kS, top and bottom of the rail
	}

	// The rail's total content height, full-width mode, with `eOpen` the
	// open group (RailGroup::Nothing -> every group collapsed, just the
	// headers) -- the same arithmetic DrawRail()'s own measuring Walk()
	// does (rc.y0 + pad, then a header advance on every group change, then
	// an item advance for every VISIBLE row), factored out so a test can
	// ask "does the busiest group still fit the rail at 1080p" without an
	// ImGui context. `railAreas` is RailOrder() order, already filtered to
	// Available() -- pass Registry::RailAreas()'s own return.
	//
	// This is the RAIL AT REST -- eOpen's rows fully grown, every other
	// group fully collapsed -- never the mid-animation state I5's own
	// per-frame block height (Shell.cpp's s_flRowsBlockAnim) passes through.
	// Selection-follow scrolling (DrawRail()'s own flActiveTop) and this
	// function both read the SAME rest arithmetic on purpose, so the rail's
	// scroll offset never jitters with the accordion's own in-flight
	// animation -- see this task's own ui-design-guide.md entry.
	float RailContentHeightPx( const std::vector<const Area *> &railAreas, RailGroup eOpen );

	// =====================================================================
	//  The rail accordion's row reveal (2026-09-27, I5)
	// =====================================================================
	// The open/close MOTION itself reuses Tokens.h's existing "one easing,
	// three durations" system verbatim (tok::kDurRegion, the same 160 ms
	// SPEC §8.4 already spends on "rail collapse" -- literally named for
	// this -- and the same Approach()/Ease() pair s_flRailAnim already
	// drives the rail's WIDTH with): Shell.cpp Approach()es one absolute
	// pixel height (not a 0..1 fraction) toward whichever group's rows are
	// meant to be showing, every frame, so switching groups mid-animation
	// eases smoothly from whatever height was on screen rather than
	// snapping. That is already a pure, already-tested helper (Approach()'s
	// own Ease() unit tests, tests/test_overlay_ui.cpp) -- reused rather
	// than re-derived here, per this doc's own instruction to look for an
	// existing motion token before inventing one.
	//
	// What is NEW is the per-ROW consequence of that one animated block
	// height: as it grows or shrinks, whole rows reveal or hide top-down,
	// and the row straddling the current height is a PARTIAL reveal, not a
	// pop. This is the pure arithmetic for that -- no ImGui, so a test can
	// pin it -- used by DrawRail()'s own Walk() for both the visual clip
	// height (a partial row is drawn but cut off, not skipped) and for
	// which rows may be interacted with (only a FULLY visible row gets an
	// InvisibleButton -- "hit-testing only for fully visible rows", the
	// simpler of the two options this task's brief offered).
	//
	// `flRowsBlockH` is the animated block's current height in px;
	// `nRowIndexInGroup` is the row's own 0-based position within its
	// group (0 = the row directly under the header); `flItemH` is
	// railmetrics::kItemH, passed rather than read from the namespace so
	// this stays a plain function of its arguments. Returns 0 (not drawn,
	// not hit-tested) .. flItemH (fully visible, hit-tested) -- clamped, so
	// a negative or over-long block height cannot produce a negative or
	// over-tall row.
	inline float RowVisibleHeightPx( float flRowsBlockH, int nRowIndexInGroup, float flItemH )
	{
		if ( nRowIndexInGroup < 0 || flItemH <= 0.0f )
			return 0.0f;
		const float flRemaining = flRowsBlockH - (float)nRowIndexInGroup * flItemH;
		return std::clamp( flRemaining, 0.0f, flItemH );
	}

	// =====================================================================
	//  The rail accordion's TWO independent heights (2026-09-27, I7)
	// =====================================================================
	// `Why:` the user -- "When i open a category above the currently open
	// one, it animates nicely, but when i open one below, it doesnt." I5's
	// design (see RailContentHeightPx()'s own comment just above) shared
	// ONE animated height across whichever group's rows were "currently
	// displayed", reusing it as a single physical slot that both shrank
	// (the closing group) and grew (the opening group) in one motion. That
	// slot always relocated to sit right under the NEWLY opened group's own
	// header, and the group that had just closed vanished from the y-walk
	// INSTANTLY, not eased -- there was no second height left to animate it
	// with. Whether that instant collapse was visible depended on table
	// order: a group below the newly-opened one collapsing is off-screen
	// from where the eye is looking (nothing between the top of the rail
	// and the just-opened header changed), so "opening above" read as a
	// clean reveal. A group ABOVE the newly-opened one collapsing shifts
	// every header AFTER it -- including the one you just clicked -- up by
	// the old group's full height in the very same frame the click lands,
	// so "opening below" read as the clicked header teleporting before
	// anything animated at all.
	//
	// The fix is exactly what the brief's own fallback describes: two
	// independent heights instead of one shared slot. `RailAccordionAnim`
	// tracks an OPENING group (always eases 0 -> its own rest height) and,
	// separately, a CLOSING group (whatever was open a moment ago, eases
	// its own last height -> 0) at once. Neither one's arithmetic knows or
	// cares where the other sits in the table -- DrawRail()'s own Walk()
	// (Shell.cpp) just asks, for every group it visits in top-down order,
	// "is this the opening one, the closing one, or neither", so a closing
	// group ABOVE the opening one shrinks in place exactly like a closing
	// group below it does: both push or pull every header after them by
	// their own currently-animated height, symmetrically, regardless of
	// which side of the newly-clicked header they happen to be on.
	//
	// Pure and ImGui-free like every other rail helper here, so the state
	// machine itself -- "a switch starts the old group shrinking from
	// wherever it was and the new group growing from zero, concurrently" --
	// is unit-tested without needing Shell.cpp's own DrawRail() or an ImGui
	// context (tests/test_overlay_ui.cpp). What that test CANNOT prove is
	// the on-screen consequence (a header's own y no longer jumping) --
	// that needs a real capture, which this task's own screenshots provide
	// (mid-transition, both directions).
	//
	// KNOWN TRADEOFF: only one closing slot exists. A THIRD header click
	// landing while an earlier switch's closing group has not yet reached
	// 0 (i.e. two switches inside one ~160 ms window) makes the group that
	// was still shrinking give up its slot to the group being superseded,
	// snapping the first one shut rather than letting it finish easing.
	// This is not a new limitation -- the OLD single-slot design already
	// re-targeted its one slot on every rapid re-click, discarding
	// whatever the previous target had eased toward -- it is just now
	// visible on the (separate) closing side too. A human re-clicking two
	// DIFFERENT headers inside one animation's duration is the only way to
	// see it, and it never produces a stuck or negative height (the
	// superseded group's row space is simply not drawn from the next frame
	// on, the same "not currently tracked -> 0 height" rule every group
	// outside both slots already follows).
	struct RailAccordionAnim
	{
		RailGroup eOpenGroup    = RailGroup::Nothing;   // the commanded-open group; Nothing = fully closed
		float     flOpenH       = 0.0f;                 // its row block's height, eases toward its rest height
		RailGroup eClosingGroup = RailGroup::Nothing;    // the group easing shut, if any
		float     flClosingH    = 0.0f;                  // its row block's height, eases toward 0
	};

	// Advances `s` by one frame toward `eNewOpen` (RailGroup::Nothing legally
	// closes everything) whose REST row-block height is `flNewOpenTargetH`
	// (ignored, effectively 0, when eNewOpen is Nothing -- VisibleRailAreas()
	// already returns empty for it, so a caller can pass either 0 or the
	// stale previous value with the same result). `flDurationSeconds` is
	// normally tok::kDurRegion, passed rather than read from Tokens.h
	// directly so a caller (or a test, or a debug convar slowing the
	// animation down for a verification capture) can override it.
	//
	// On a CHANGE of which group is commanded open, the group that WAS open
	// (if any) takes over the closing slot at whatever height it had
	// already reached -- so clicking a header shut before it finished
	// opening reverses smoothly from wherever it was, rather than jumping
	// to its full rest height first. The newly-commanded group always
	// starts its own grow from 0, symmetric with the closing group's own
	// shrink to 0 -- see this struct's own comment for why that symmetry is
	// the whole fix.
	void StepRailAccordionAnim( RailAccordionAnim &s, RailGroup eNewOpen, float flNewOpenTargetH,
	                             float flDurationSeconds, float flDeltaTime );

	// =====================================================================
	//  Adjustable -- "step this declaration's value by one"
	// =====================================================================
	// SPEC §8.2 gives the same meaning to the arrow keys in three places: on
	// a focused Sheet row, on an Inspector row, and on the highlighted
	// palette result ("adjust the highlighted entry's value IN PLACE,
	// without leaving the list").
	//
	// WHY THIS IS ONE FUNCTION AND NOT THREE. Those three hosts having their
	// own stepping code is precisely how the two legacy Position Grid call
	// sites drifted apart (D15.1's argument, applied to behaviour rather than
	// geometry). A slider that steps by 1 in the Sheet and by its full range
	// in the palette is the same class of defect as a control that renders
	// and does nothing (#25, #68), and it would not be visible in either host
	// alone.
	//
	// It is a VIEW over an Entry or a Parameter -- both expose the same six
	// accessors this needs -- so neither type has to grow a method and the
	// function stays free of the registry's ownership rules.
	struct Adjustable
	{
		Kind                        eKind    = Kind::Switch;
		const AnyBind              *pBind    = nullptr;
		bool                        bHasRange = false;
		float                       flLo = 0.0f, flHi = 0.0f, flStep = 0.0f;
		const std::vector<Option>  *pOptions = nullptr;

		// Which composite, when eKind is Composite. Carried because not
		// every composite has an ordering an arrow key can follow: an
		// Anchor's axes and a Hue's degrees do, a packed 0xRRGGBB colour
		// does not. Anchor for a Parameter, which is never a composite.
		CompositeKind               eComposite = CompositeKind::Anchor;

		// Composite(List) only: how many items the index may step across.
		// Filled by Of(Entry) from the entry's own provider, so the arrow
		// keys stop at the list's real ends rather than at a declared Range
		// the list does not have.
		int                         nListCount = 0;

		// Composite(Anchor) only: the horizontal axis, so the arrow keys reach all
		// nine positions and not just the three of the vertical one.
		const AnyBind              *pBindB = nullptr;

		static Adjustable Of( const Entry &e );
		static Adjustable Of( const Parameter &p );
	};

	// Steps the bound value by `nDir` (-1 / +1). `bFine` is SPEC §3.4's
	// Shift modifier: x0.1 of the normal step on a continuous range.
	//
	// Returns false and writes nothing when the declaration cannot be
	// stepped -- a read-only kind, an unbound binding, or a kind whose value
	// is not ordered (Text, Bank, Action, Facts, Meter). A caller therefore
	// never has to know the taxonomy to decide whether an arrow key applies.
	bool AdjustValue( const Adjustable &adj, int nDir, bool bFine );

	// D25: whether an arrow key means ANYTHING on this declaration -- i.e.
	// whether the launcher can offer it in place, or has to send the user to
	// the full overlay for it.
	//
	// WHY THIS IS NOT "CALL AdjustValue AND SEE". AdjustValue() answers a
	// different question: "did this particular press change the value". It
	// returns false for a Choice already on its last option and for a slider
	// already at its ceiling, and both of those rows ARE adjustable -- the
	// other arrow moves them. A launcher that decided adjustability by trying
	// the step would mislabel every row sitting at an end stop, which is the
	// half of the registry a user is most likely to be looking at (a maxed
	// sharpness, a switch already on).
	//
	// So this is the TAXONOMY question only: kind, read-only-ness, and
	// whether the binding exists. It deliberately reads nothing out of the
	// binding, so it is stable frame to frame and does not flicker a row's
	// hint as its value moves. test_overlay_palette.cpp pins it against
	// AdjustValue() in both directions so the two cannot drift.
	bool CanAdjust( const Adjustable &adj );

	// Makes a TYPED number storable (`overlay_e2_set`): clamped to the declared
	// range, truncated when the binding holds an int. Returns nothing for NaN and
	// infinity. Why: a slider cannot produce either, so no setter behind one
	// expects them, and the console used to hand both straight to the config.
	std::optional<Value> NumberFromConsole( double flTyped, bool bInt, bool bHasRange, float flLo, float flHi );

	// The pages as text for a script (overlay_e2_dump_keys): one "#card" line per card in
	// page order, one "#row" line per row, part and Param, hidden ones too. Tab separated.
	std::vector<std::string> DescribePages( const Registry &reg );
}
