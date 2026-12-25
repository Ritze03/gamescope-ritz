#include "Registry.h"
#include "AutoScale.h"   // IsFiniteBits()
#include "Tokens.h"   // Approach() -- StepRailAccordionAnim()'s own motion, I7

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace gamescope::ui
{
	// =====================================================================
	//  Law reporting
	// =====================================================================
	namespace
	{
		LawRecorder *s_pRecorder = nullptr;

		// Handed back to a caller whose chain broke a law, so the rest of the
		// fluent chain writes into a discard target instead of dereferencing
		// nothing. Only ever reached when a violation has already been
		// reported -- in a shipping build ReportViolation() has aborted by
		// then and these are unreachable.
		Entry     &SinkEntry();
		Parameter &SinkParam();

		// The Six Budget, SPEC §5.2 clause 3 -- raised 6 -> 7, 2026-09-06
		// (requests-2026-09-07.md item 7 / superdoc/features/shader-effects.md's
		// "Adaptive Brightness"). Adaptive Brightness's mode moved from the
		// row's own Choice back into a Param so it lives in the Inspector's
		// params column like every other knob, and its six existing params
		// (strength, target, up_speed, down_speed, min_gain, max_gain) are
		// each independently meaningful with no honest merge -- up_speed and
		// down_speed in particular are a deliberate, documented asymmetry
		// (see shader-effects.md), not padding. Raising the shared constant
		// by one was judged the smaller cost than losing a real capability to
		// stay under the old ceiling; the law's name and enum (`SixBudget`)
		// are unchanged; the raised number is the historical exception, not
		// a precedent for more headroom without the same scrutiny.
		//
		// RAISED AGAIN 7 -> 8, 2026-09-07 (Local adaptation --
		// requests-2026-09-08.md / shader-effects.md). Adaptive Brightness
		// grew an eighth param, "Local adaptation", the control for the
		// per-pixel tone curve that answers "it can't handle a lot of
		// different brightness differences on the screen". The 2026-09-06
		// note above said the next param was the signal to PROMOTE the row
		// to a category rather than raise the number again, and that is
		// still the right answer -- the promotion is recorded as owed work
		// rather than done inside a tone-curve change, whose risk is
		// unrelated to a shell-layout move (PanelShaders.cpp's header
		// carries the full argument). SPEC §5.2's ceiling is a
		// crowding heuristic, not a correctness bound: the cost of one more
		// row is measured, linear and already pinned by
		// test_overlay_shell.cpp. Adaptive Brightness is the ONLY row above
		// two params in the whole registry, so this constant exists for it
		// alone -- which is exactly why promoting it, not raising it a third
		// time, is what happens next.
		// RAISED AGAIN 8 -> 10, 2026-09-14 (Adaptive Brightness V2's own
		// darkening -- superdoc/features/shader-effects.md's "Adaptive
		// Brightness V2" section, the user: "Make it able to make the
		// image darker (both full and on parts of the image)"). The
		// warning just above is about ADAPTIVE BRIGHTNESS specifically
		// not raising this constant a THIRD time for its OWN growth --
		// it stands, and Adaptive Brightness has not asked for a ninth
		// param. This raise is a DIFFERENT row (Adaptive Brightness V2)
		// adding two genuinely new params (Max darken, Darken) for a
		// real new capability, not a repeat of the same row's padding.
		// Checked, not assumed, before raising: P3b's own tests
		// (tests/test_overlay_shell.cpp, "an entry at the six-param
		// budget overflows the drawer at 2.0x") already prove the
		// Inspector's Configure body SCROLLS past whatever this
		// constant is -- that test reads ui::ParamBudget() live, so it
		// keeps proving the same thing at 10 with no edit needed -- so a
		// taller row costs a scrollbar, not a layout break, at every
		// scale already pinned. See PanelShaders.cpp's V2 row for why
		// folding an existing param (the alternative that avoids a
		// raise) was rejected instead.
		constexpr size_t kParamBudget = 10;
	}

	size_t ParamBudget() { return kParamBudget; }

	const char *LawName( Law eLaw )
	{
		switch ( eLaw )
		{
			case Law::Prefix:         return "Prefix Law";
			case Law::OneLevel:       return "One-Level Rule";
			case Law::SixBudget:      return "Six Budget";
			case Law::UniqueId:       return "id uniqueness";
			case Law::HelpRequired:   return "Help() is required";
			case Law::ReasonRequired: return "DisabledUnless() requires a reason";
			case Law::Dynamic:        return "a dynamic area is malformed";
		}
		return "unknown law";
	}

	namespace
	{
		size_t Utf8Next( const std::string &s, size_t i )
		{
			i++;
			while ( i < s.size() && ( (unsigned char)s[ i ] & 0xC0 ) == 0x80 )
				i++;
			return i;
		}

		// Removes the last code point.
		void PopCodepoint( std::string &s )
		{
			if ( s.empty() )
				return;
			size_t i = s.size() - 1;
			while ( i > 0 && ( (unsigned char)s[ i ] & 0xC0 ) == 0x80 )
				i--;
			s.erase( i );
		}
	}

	NoteWrap WrapNote( const std::string &sText, float flWidth,
	                   const std::function<float( const std::string & )> &fnMeasure, int nMaxLines )
	{
		NoteWrap out;
		nMaxLines = std::max( nMaxLines, 1 );
		if ( sText.empty() )
			return out;
		if ( !( flWidth > 0.0f ) )
		{
			out.truncated = true;
			return out;
		}
		const auto Fits = [ & ]( const std::string &s ) { return fnMeasure( s ) <= flWidth; };

		// Every line the text needs, unbounded; trimmed to nMaxLines afterwards.
		std::vector<std::string> all;
		size_t nPara = 0;
		while ( nPara <= sText.size() )
		{
			const size_t nEnd = std::min( sText.find( '\n', nPara ), sText.size() );
			const std::string sPara = sText.substr( nPara, nEnd - nPara );
			nPara = nEnd + 1;

			std::string sLine;
			size_t p = 0;
			bool bAny = false;
			while ( p < sPara.size() )
			{
				while ( p < sPara.size() && sPara[ p ] == ' ' )
					p++;
				if ( p >= sPara.size() )
					break;
				const size_t q = std::min( sPara.find( ' ', p ), sPara.size() );
				std::string sWord = sPara.substr( p, q - p );
				p = q;
				bAny = true;

				const std::string sTry = sLine.empty() ? sWord : sLine + " " + sWord;
				if ( Fits( sTry ) )
				{
					sLine = sTry;
					continue;
				}
				if ( !sLine.empty() )
				{
					all.push_back( sLine );
					sLine.clear();
				}
				// A word wider than a whole line is cut by characters.
				while ( !Fits( sWord ) && sWord.size() > 1 )
				{
					std::string sHead;
					size_t i = 0;
					while ( i < sWord.size() )
					{
						const size_t j = Utf8Next( sWord, i );
						if ( !sHead.empty() && !Fits( sHead + sWord.substr( i, j - i ) ) )
							break;
						sHead += sWord.substr( i, j - i );
						i = j;
					}
					all.push_back( sHead );
					sWord.erase( 0, i );
				}
				sLine = sWord;
			}
			if ( !sLine.empty() || !bAny )
				all.push_back( sLine );   // an empty paragraph is a blank line
			if ( nEnd >= sText.size() )
				break;
		}
		// A trailing blank line from a final '\n' is not a line.
		while ( !all.empty() && all.back().empty() )
			all.pop_back();

		if ( (int)all.size() <= nMaxLines )
		{
			out.lines = std::move( all );
			return out;
		}

		out.truncated = true;
		out.lines.assign( all.begin(), all.begin() + ( nMaxLines - 1 ) );
		std::string sLast;
		for ( size_t i = (size_t)nMaxLines - 1; i < all.size(); i++ )
			sLast += ( sLast.empty() ? "" : " " ) + all[ i ];
		const auto Ellipsised = [ & ]( const std::string &s ) { return s + "..."; };
		while ( !sLast.empty() && !Fits( Ellipsised( sLast ) ) )
		{
			const size_t sp = sLast.find_last_of( ' ' );
			if ( sp != std::string::npos )
				sLast.erase( sp );
			else
				PopCodepoint( sLast );
		}
		out.lines.push_back( Ellipsised( sLast ) );
		return out;
	}

	const char *KindName( Kind eKind )
	{
		switch ( eKind )
		{
			case Kind::Switch:    return "switch";
			case Kind::Slider:    return "slider";
			case Kind::Stepper:   return "stepper";
			case Kind::Choice:    return "choice";
			case Kind::Text:      return "text";
			case Kind::Bank:      return "bank";
			case Kind::Action:    return "action";
			case Kind::Meter:     return "meter";
			case Kind::Facts:     return "facts";
			case Kind::Composite: return "composite";
			case Kind::Note:      return "note";
		}
		return "unknown";
	}

	LawRecorder::LawRecorder()
	{
		m_pPrev = s_pRecorder;
		s_pRecorder = this;
	}

	LawRecorder::~LawRecorder()
	{
		s_pRecorder = m_pPrev;
	}

	bool LawRecorder::Caught( Law eLaw ) const
	{
		return std::any_of( m_Violations.begin(), m_Violations.end(),
			[ eLaw ]( const Violation &v ) { return v.eLaw == eLaw; } );
	}

	void ReportViolation( Law eLaw, const std::string &sId, const std::string &sMessage )
	{
		if ( s_pRecorder )
		{
			s_pRecorder->m_Violations.push_back( { eLaw, sId, sMessage } );
			return;
		}

		// No recorder: this is a real build, RegisterAll() is running at
		// startup, and the registry is malformed. Abort loudly rather than
		// ship a UI whose laws do not hold -- a law that only warns is a
		// convention, which is the exact thing SPEC.md §5.2 exists to replace.
		fprintf( stderr, "ui::Registry: %s violated by '%s': %s\n",
			LawName( eLaw ), sId.c_str(), sMessage.c_str() );
		abort();
	}

	// =====================================================================
	//  Values / bindings
	// =====================================================================
	std::string ValueToString( const Value &v )
	{
		if ( const bool *p = std::get_if<bool>( &v ) )
			return *p ? "on" : "off";
		if ( const int *p = std::get_if<int>( &v ) )
			return std::to_string( *p );
		if ( const float *p = std::get_if<float>( &v ) )
		{
			// Issue #85's drag-snap fix (AnyBind::SnapDragsTo()) only
			// normalises -0.0f on the pointer-drag path -- it cannot reach a
			// -0.0f that arrives any other way: a config file persisted from
			// before that fix shipped, a hand-edited config, or the
			// `overlay_e2_set` console command (Registry.cpp's own comment
			// documents that command as deliberately unsnapped, "a console
			// write is someone naming a number on purpose"). This is the one
			// formatter every one of those paths funnels through -- Get()
			// straight off a bound value is never routed back through
			// Set() -- so normalising here, not just at the write, is what
			// actually guarantees "-0" never reaches the screen. printf's
			// "%g" formats -0.0 as the literal text "-0", which is the
			// display-only case a write-side fix cannot touch.
			double flVal = (double)*p;
			// Issue #101: quantisation noise that reaches this function from
			// ANY path -- AdjustValue()'s arrow keys before SnapFloatToStep()
			// existed, a pre-fix config, a hand-edited one, `overlay_e2_set`
			// -- can be a magnitude like 1.565e-07 rather than exactly 0.0,
			// and "%.4g" renders anything smaller than 1e-4 in scientific
			// notation ("1.565e-07"), never as a plain decimal.
			//
			// 1e-4 is not a new number invented for this: it is the exact
			// tolerance ValueEquals() (below) already uses to call two floats
			// "the same setting" for the reset chip, so "close enough to zero
			// to print as zero" and "close enough to the default to count as
			// at it" are the same one comparison instead of two that could
			// disagree. It is also, not coincidentally, precisely where
			// "%.4g" itself switches to scientific notation for a small
			// value -- so collapsing anything smaller reads as "never
			// scientific notation" and "residue displays as zero" solved by
			// the same line.
			//
			// This cannot damage a legitimately small-valued parameter: every
			// Step() and Range() this codebase declares for a float today is
			// >= 0.05 (see PanelShaders.cpp, PanelDisplay.cpp, PanelConfig.cpp,
			// FpsDisplay.cpp), five hundred times this floor, so a real
			// registered value never sits anywhere near it -- only drift
			// does. A future parameter that genuinely needed values this
			// small would need this floor lowered (or the fuller, step-aware
			// rule below) rather than living with it silently; nothing here
			// claims that day cannot come.
			if ( std::fabs( flVal ) < 1e-4 )
				flVal = 0.0;
			char sz[ 32 ];
			snprintf( sz, sizeof( sz ), "%.4g", flVal );
			return sz;
		}
		if ( const std::string *p = std::get_if<std::string>( &v ) )
			return *p;
		return {};
	}

	Value AnyBind::Get() const { return m_Get ? m_Get() : Value{}; }
	void  AnyBind::Set( const Value &v ) const { if ( m_Set ) m_Set( v ); }

	// ---- the pointer-drag flag (see Registry.h) --------------------------
	namespace
	{
		bool s_bPointerDragActive = false;
	}
	void SetPointerDragActive( bool bActive ) { s_bPointerDragActive = bActive; }
	bool IsPointerDragActive()                { return s_bPointerDragActive; }

	namespace
	{
		thread_local int s_nResetting = 0;
		struct ResetScope { ResetScope() { s_nResetting++; } ~ResetScope() { s_nResetting--; } };
	}
	bool IsResetting() { return s_nResetting > 0; }

	// ---- Step()'s quantisation -------------------------------------------
	// The user, 2026-08-24: "Add sensible step sizes for all sliders, so they
	// have up to 100 individual positions. It should allow, to set even values
	// more easily."
	//
	// WHY THE BINDING AND NOT THE WIDGET. controls::Slider() computes its
	// value straight from the pointer's x, and knows nothing about a
	// registration. Quantising here instead puts the grid on the one path
	// every route to the value already shares -- the drag, the arrow keys and
	// `overlay_e2_set` all land in Binding().Set() -- so a round number is
	// what reaches the config file, not merely what the label prints. It also
	// needs no second copy of the step anywhere.
	//
	// WHY ONLY DURING A DRAG. A drag is the only route that can produce an
	// off-grid value at all: AdjustValue() already moves by exactly the
	// declared step, the reset chip writes the declared default verbatim, and
	// a console write is someone naming a number on purpose. Snapping those
	// too would cost three real things and buy nothing:
	//
	//   * the DEFAULT would become unreachable wherever it is not on the grid
	//     -- `display.sdr_on_hdr_brightness` defaults to 203 nits (SDR
	//     reference white) on a 10-nit grid, and a reset chip that cannot
	//     restore its own default is worse than a coarse drag;
	//   * SPEC §3.4's Shift = fine adjust (x0.1 of the step) would become a
	//     dead key on every stepped slider, which is the exact defect D24
	//     found on `display.filter.sharpness` and fixed;
	//   * `overlay_e2_set <id> <n>` would stop being able to set the value it
	//     was told to, and it is the tool the tests use to prove a binding
	//     drives the compositor.
	//
	// Anchored at zero, not at Lo(): every step chosen in the registrations
	// divides both ends of its range, so a zero-anchored grid contains Lo and
	// Hi and no clamp is needed here (SliderBehavior already clamps the input
	// to the range). That also makes this independent of declaration order --
	// Step() does not care whether Range() has been called yet.
	// Shared by SnapDragsTo() (below) and AdjustValue()'s keyboard/palette
	// arrow-key path. Both routes step a float by repeated +/- flStep, which
	// accumulates ordinary binary floating-point error (0.05f has no exact
	// binary representation) into a residue that never lands back on exactly
	// zero -- issue #101, "-1.565e-07" instead of "0". Rounding to the nearest
	// multiple of the step, on a grid anchored at zero, collapses that
	// residue every time rather than letting it compound: one function, one
	// definition of "on the grid", used by every path that can produce an
	// off-grid float (SPEC's own precedent against two snapping rules that
	// can disagree -- see AnyBind::SnapDragsTo()'s header comment).
	float SnapFloatToStep( float flVal, float flStep )
	{
		if ( flStep <= 0.0f )
			return flVal;
		float flSnapped = (float)( std::round( (double)flVal / (double)flStep ) * (double)flStep );
		// -0.0f == 0.0f is true, so this assignment normalises -0.0f to +0.0f
		// without touching any nonzero value; prevents a "-0" display state
		// distinct from "0" (issue #85).
		if ( flSnapped == 0.0f )
			flSnapped = 0.0f;
		return flSnapped;
	}

	AnyBind &AnyBind::SnapDragsTo( float flStep )
	{
		if ( flStep <= 0.0f || !m_Set )
			return *this;

		auto set = m_Set;
		m_Set = [ set, flStep ]( const Value &v )
		{
			if ( !IsPointerDragActive() )
			{
				set( v );
				return;
			}
			if ( const float *p = std::get_if<float>( &v ) )
				set( Value{ SnapFloatToStep( *p, flStep ) } );
			else if ( const int *p = std::get_if<int>( &v ) )
				set( Value{ (int)std::lround( std::round( (double)*p / flStep ) * flStep ) } );
			else
				set( v );
		};
		return *this;
	}

	// =====================================================================
	//  Parameter
	// =====================================================================
	Parameter &Parameter::Default( Value v )        { m_Default = std::move( v ); return *this; }
	// Gated on Slider because a Stepper's arithmetic is already the step, and
	// a Stepper anchored somewhere off its own grid is a documented, wanted
	// state (D13.3: an existing fps_limit of 144 loads, displays and works).
	// Snapping there would move a value nobody dragged.
	Parameter &Parameter::Step( float s )
	{
		m_flStep = s;
		if ( m_eKind == Kind::Slider )
			m_Bind.SnapDragsTo( s );
		return *this;
	}

	// A param never names its own control (AddParam()'s comment): options
	// present means Choice, a range means Slider, neither means Switch. So
	// Range() is the declaration that resolves the kind -- the caller states a
	// FACT about the value ("it is bounded"), and the kind follows from it.
	// Guarded against clobbering a Choice, because "a bounded set of options"
	// is still a Choice.
	Parameter &Parameter::Range( float lo, float hi )
	{
		m_flLo = lo;
		m_flHi = hi;
		m_bHasRange = true;
		if ( m_eKind != Kind::Choice )
			m_eKind = Kind::Slider;
		return *this;
	}
	Parameter &Parameter::Unit( const char *psz )   { m_sUnit = psz ? psz : ""; return *this; }
	Parameter &Parameter::ZeroMeans( const char *psz ) { m_sZeroMeans = psz ? psz : ""; return *this; }
	Parameter &Parameter::Keywords( const char *psz )  { m_sKeywords = psz ? psz : ""; return *this; }
	Parameter &Parameter::Key( const char *psz )       { m_sKey = psz ? psz : ""; return *this; }

	Parameter &Parameter::Help( const char *pszHelp )
	{
		// LAW 4, at the point of the call. The other half -- "never called at
		// all" -- can only be decided once registration is over, and lives in
		// Registry::SelfTest().
		if ( !pszHelp || !*pszHelp )
		{
			ReportViolation( Law::HelpRequired, m_sId,
				"Help() was called with empty text. Every entry and every "
				"parameter needs one short description of what it does "
				"(SPEC.md 5.2 clause 1)." );
			return *this;
		}
		m_sHelp = pszHelp;
		return *this;
	}

	Parameter &Parameter::DisabledUnless( std::function<bool()> pred, const char *pszReason )
	{
		if ( !pszReason || !*pszReason )
		{
			ReportViolation( Law::ReasonRequired, m_sId,
				"DisabledUnless() needs a reason string -- a control that greys "
				"out without saying why is the most common inconsistency in the "
				"old code (API.md 3.2)." );
			return *this;
		}
		m_Enabled = std::move( pred );
		m_sReason = pszReason;
		return *this;
	}

	// Deliberately does NOT walk to Owner(): see the header. A param is
	// disabled only by its own predicate; the renderer greys a param under a
	// disabled parent by drawing the whole block dim, which is the inherit
	// half, and a param that IS the cause stays live because nothing here
	// asks the parent.
	namespace
	{
		std::string MainOffReason( const Area &area )
		{
			const Entry *pMain = area.MainEntry();
			return "Works once " + ( pMain ? pMain->Title() : area.Title() ) + " is on";
		}
	}

	std::string Parameter::DisabledReason() const
	{
		if ( m_pOwner && !IsReadOnly( m_eKind ) && m_pOwner->MainGreys() )
			return MainOffReason( *m_pOwner->m_pArea );
		if ( !m_Enabled || m_Enabled() )
			return {};
		return m_sReason;
	}

	Parameter &Parameter::Param( const char *pszLeaf, const char *pszTitle, AnyBind bind )
	{
		return Param( pszLeaf, pszTitle, std::move( bind ), nullptr, 0 );
	}

	Parameter &Parameter::Param( const char *pszLeaf, const char *pszTitle, AnyBind bind,
	                             const Option *pOptions, size_t nOptions )
	{
		// Sibling, not child: the new Parameter is added to the SAME Entry.
		if ( !m_pOwner )
			return SinkParam();
		return m_pOwner->AddParam( pszLeaf, pszTitle, std::move( bind ), pOptions, nOptions );
	}

	Entry &Parameter::Live( const char *pszLeaf, std::function<Fact()> fn )
	{
		if ( !m_pOwner )
			return SinkEntry();
		return m_pOwner->Live( pszLeaf, std::move( fn ) );
	}

	// =====================================================================
	//  Entry
	// =====================================================================
	Entry &Entry::Default( Value v )                 { m_Default = std::move( v ); return *this; }
	Entry &Entry::Default( Value a, Value b )        { m_Default = std::move( a ); m_DefaultB = std::move( b ); return *this; }
	Entry &Entry::Range( float lo, float hi )        { m_flLo = lo; m_flHi = hi; m_bHasRange = true; return *this; }
	Entry &Entry::Step( float s )
	{
		m_flStep = s;
		if ( m_eKind == Kind::Slider )    // see Parameter::Step()'s note
			m_Bind.SnapDragsTo( s );
		return *this;
	}
	Entry &Entry::Unit( const char *psz )            { m_sUnit = psz ? psz : ""; return *this; }
	Entry &Entry::ZeroMeans( const char *psz )       { m_sZeroMeans = psz ? psz : ""; return *this; }
	Entry &Entry::Keywords( const char *psz )        { m_sKeywords = psz ? psz : ""; return *this; }
	Entry &Entry::ShownWhen( std::function<bool()> fn )
	{
		m_Shown = std::move( fn );
		if ( m_pArea )
		{
			m_pArea->m_bAnyShownWhen = true;
			m_pArea->m_bShownValid   = false;
		}
		return *this;
	}
	// ---- texts, parts, cards (2026-12-25) ---------------------------------------
	std::string Entry::BriefText() const
	{
		if ( !m_sBrief.empty() )
			return m_sBrief;
		// The first sentence of the help. The caller leaves it out if it does not fit.
		size_t n = m_sHelp.size();
		for ( size_t i = 0; i + 1 < m_sHelp.size(); i++ )
			if ( ( m_sHelp[ i ] == '.' || m_sHelp[ i ] == '!' || m_sHelp[ i ] == '?' ) && m_sHelp[ i + 1 ] == ' ' )
			{
				n = i + ( m_sHelp[ i ] == '.' ? 0 : 1 );
				break;
			}
		std::string s = m_sHelp.substr( 0, n );
		if ( !s.empty() && s.back() == '.' )
			s.pop_back();
		return s;
	}

	Entry &Entry::PartOf( const char *pszParentId )
	{
		m_sPartOf = pszParentId ? pszParentId : "";
		return *this;
	}

	std::vector<const Entry *> Entry::Parts() const
	{
		std::vector<const Entry *> out;
		if ( m_pArea )
			for ( size_t i = 0; i < m_pArea->EntryCount(); i++ )
			{
				const Entry &e = m_pArea->EntryAt( i );
				if ( e.m_sPartOf == m_sId && e.m_sId != m_sAlpha )
					out.push_back( &e );
			}
		return out;
	}

	const Entry *Entry::AlphaRow() const
	{
		if ( m_pArea && !m_sAlpha.empty() )
			for ( size_t i = 0; i < m_pArea->EntryCount(); i++ )
				if ( m_pArea->EntryAt( i ).m_sId == m_sAlpha )
					return &m_pArea->EntryAt( i );
		return nullptr;
	}

	namespace
	{
		// A switch that is off says nothing about its amount.
		bool SwitchedOff( const Entry &e )
		{
			const Value v = e.GetKind() == Kind::Switch ? e.Binding().Get() : Value{};
			const bool *p = std::get_if<bool>( &v );
			return p && !*p;
		}
	}

	const Entry *Entry::RowPart() const
	{
		if ( !SwitchedOff( *this ) )
			for ( const Entry *p : Parts() )
				if ( p->IsOnRow() )
					return p;
		return nullptr;
	}

	const Parameter *Entry::RowParam() const
	{
		if ( !SwitchedOff( *this ) )
			for ( const auto &p : m_Params )
				if ( p->IsOnRow() )
					return p.get();
		return nullptr;
	}

	CardDecl &Area::Card( const char *pszName, std::initializer_list<const char *> ids, int nColumn )
	{
		CardDecl &c = m_Cards.emplace_back();
		c.m_sName = pszName ? pszName : "";
		c.m_Ids.assign( ids.begin(), ids.end() );
		c.m_nColumn = nColumn;
		return c;
	}

	const Entry *CardView::Only() const
	{
		if ( rows.size() + ( pHead ? 1u : 0u ) != 1 )
			return nullptr;
		return pHead ? pHead : rows.front();
	}

	std::vector<CardView> Area::Cards() const
	{
		std::vector<const Entry *> left;
		for ( size_t i = 0; i < EntryCount(); i++ )
			if ( const Entry &e = EntryAt( i ); !e.IsPart() && e.Id() != m_sMainSwitch )
				left.push_back( &e );
		const auto Take = [ & ]( const std::string &sId ) -> const Entry *
		{
			for ( size_t i = 0; i < left.size(); i++ )
				if ( left[ i ]->Id() == sId )
				{
					const Entry *p = left[ i ];
					left.erase( left.begin() + (ptrdiff_t)i );
					return p;
				}
			return nullptr;
		};

		std::vector<CardView> out;
		for ( const CardDecl &c : m_Cards )
		{
			CardView v;
			v.sName   = c.Name();
			v.nColumn = c.Column();
			v.pDecl   = &c;
			v.pHead   = c.HeadId().empty() ? nullptr : Take( c.HeadId() );
			for ( const std::string &sId : c.Ids() )
				if ( const Entry *p = Take( sId ) )
					v.rows.push_back( p );
			if ( v.pHead || !v.rows.empty() || c.Picture() != CardPicture::Nothing )
				out.push_back( std::move( v ) );
		}

		// What is left goes by its registry group, each group one card.
		const size_t nDeclared = out.size();
		std::vector<size_t> groupOf;
		for ( const Entry *p : left )
		{
			const size_t g = p->m_nGroup;
			size_t i = std::find( groupOf.begin(), groupOf.end(), g ) - groupOf.begin();
			if ( i == groupOf.size() )
			{
				groupOf.push_back( g );
				CardView v;
				v.sName   = g < m_Groups.size() ? m_Groups[ g ].sName : "";
				v.nColumn = std::max( 0, GroupPin( g ) );
				out.push_back( std::move( v ) );
			}
			out[ nDeclared + i ].rows.push_back( p );
		}
		// A heading that only repeats the page's name says nothing.
		if ( !out.empty() && out.front().sName == m_sTitle )
			out.front().sName.clear();
		return out;
	}

	std::string Area::UnknownCardId() const
	{
		const auto Has = [ & ]( const std::string &sId )
		{
			return sId.empty() || std::any_of( m_Entries.begin(), m_Entries.end(),
				[ & ]( const auto &p ) { return p->Id() == sId; } );
		};
		for ( const CardDecl &c : m_Cards )
		{
			if ( !Has( c.HeadId() ) )
				return c.HeadId();
			for ( const std::string &sId : c.Ids() )
				if ( !Has( sId ) )
					return sId;
		}
		return {};
	}

	bool Area::MainIsOff() const { return m_bMainGreys && MainEntry() && !MainOn(); }

	Area &Area::AlsoUsedBy( std::function<bool()> fnUsed, const char *pszHelp, std::initializer_list<const char *> ids )
	{
		for ( const auto &p : m_Entries )
			for ( const char *pszId : ids )
				if ( p->m_sId == pszId )
				{
					p->m_UsedElsewhere = fnUsed;
					p->m_sHelp += std::string( " " ) + pszHelp;
				}
		return *this;
	}

	void Registry::Report( std::function<void( Area & )> fnRegister )
	{
		if ( m_pReportArea )
			fnRegister( *m_pReportArea );
		else
			m_Reports.push_back( std::move( fnRegister ) );
	}

	void Registry::ReportsGoTo( Area &area, const char *pszGroup )
	{
		area.Group( pszGroup );
		m_pReportArea = &area;
		for ( const auto &fn : m_Reports )
			fn( area );
		m_Reports.clear();
	}

	const Entry *Registry::FindHiddenEntry( const std::string &sId ) const
	{
		for ( const auto &pArea : m_Areas )
			for ( const auto &p : pArea->m_Entries )
				if ( p->Id() == sId )
					return p.get();
		return nullptr;
	}

	const Entry *Registry::RowOf( const Entry &e ) const
	{
		const Entry *p = e.IsPart() ? FindEntry( e.PartOfId() ) : &e;
		return p ? p : &e;
	}

	Entry &Entry::Key( const char *psz )             { m_sKey = psz ? psz : ""; return *this; }
	Entry &Entry::Items( std::function<std::vector<ListItem>()> fn ) { m_Items = std::move( fn ); return *this; }
	Entry &Entry::ListAction( const char *pszLabel, std::function<void()> fn, bool bDanger,
	                          std::function<std::string()> fnDisabledReason, bool bOnDoubleClick )
	{
		m_ListActions.push_back( ui::ListVerb{ pszLabel ? pszLabel : "", std::move( fn ), bDanger,
		                                         std::move( fnDisabledReason ), bOnDoubleClick } );
		return *this;
	}
	Entry &Entry::ListActionRow2( const char *pszLabel, std::function<void()> fn, bool bDanger,
	                              std::function<std::string()> fnDisabledReason )
	{
		m_ListActions.push_back( ui::ListVerb{ pszLabel ? pszLabel : "", std::move( fn ), bDanger,
		                                         std::move( fnDisabledReason ), false, 1 } );
		return *this;
	}
	int Entry::ListStripCount() const
	{
		for ( const ui::ListVerb &v : m_ListActions )
			if ( v.nRow > 0 )
				return 2;
		return 1;
	}
	Entry &Entry::Validate( std::function<std::string( const std::string & )> fn ) { m_Validate = std::move( fn ); return *this; }

	// ---- reset (P3b) ----------------------------------------------------
	namespace
	{
		// Two Values are "the same setting value" if they agree. Floats get a
		// tolerance because a default declared as 0.9f and a value that has
		// been through a JSON round-trip are the same setting to a user, and
		// a reset chip that never switches off would be worse than none.
		bool ValueEquals( const Value &a, const Value &b )
		{
			if ( const float *pA = std::get_if<float>( &a ) )
			{
				if ( const float *pB = std::get_if<float>( &b ) )
					return std::fabs( *pA - *pB ) < 1e-4f;
			}
			return a == b;
		}
	}

	bool Parameter::HasDefault() const
	{
		return !std::holds_alternative<std::monostate>( m_Default );
	}

	bool Parameter::IsAtDefault() const
	{
		if ( !HasDefault() || !m_Bind.IsBound() )
			return true;
		return ValueEquals( m_Bind.Get(), m_Default );
	}

	void Parameter::ResetToDefault() const
	{
		const ResetScope scope;
		if ( HasDefault() && m_Bind.IsBound() )
			m_Bind.Set( m_Default );
	}

	// All three of these treat the SECOND AXIS exactly like the first.
	// A composite bound to two values (the anchor's row and column) is one
	// setting, so "differs from default" and "reset" have to mean the pair
	// -- an anchor sitting at the right column but the wrong row is not at
	// its default, and resetting it must move both. Reading only m_Bind
	// would leave the grid able to show an un-resettable half.
	bool Entry::HasDefault() const
	{
		if ( !std::holds_alternative<std::monostate>( m_Default ) )
			return true;
		if ( !std::holds_alternative<std::monostate>( m_DefaultB ) )
			return true;
		for ( const auto &pParam : m_Params )
			if ( pParam->HasDefault() )
				return true;
		return false;
	}

	bool Entry::IsAtDefault() const
	{
		SyncRange();
		if ( !std::holds_alternative<std::monostate>( m_Default ) && m_Bind.IsBound() )
			if ( !ValueEquals( m_Bind.Get(), m_Default ) )
				return false;
		if ( !std::holds_alternative<std::monostate>( m_DefaultB ) && m_BindB.IsBound() )
			if ( !ValueEquals( m_BindB.Get(), m_DefaultB ) )
				return false;

		// The row's parameters count as part of the row -- that is what
		// makes one reset the successor to a whole group link.
		for ( const auto &pParam : m_Params )
			if ( !pParam->IsAtDefault() )
				return false;
		return true;
	}

	void Entry::ResetToDefault() const
	{
		// Launch-option lock, live-QC fix #4 (superdoc/features/
		// launch-option-lock.md): a launch-locked row's value cannot
		// change for the session no matter which door is used -- the
		// row's own control was already refused by SetById() and by
		// being disabled in the UI, but ResetToDefault() is a second
		// door (the Inspector's VALUES-header "reset" link and
		// CONFIGURE's own "reset") that wrote straight to m_Bind without
		// asking. Guarded here, at the one choke point every reset call
		// site already goes through, rather than only at each UI call
		// site, so a future caller inherits the guard for free. The UI
		// call sites ALSO hide the affordance on a locked row (Shell.cpp)
		// so the player never sees a "reset" that silently does nothing.
		if ( IsLaunchLocked() )
			return;
		const ResetScope scope;
		SyncRange();
		if ( !std::holds_alternative<std::monostate>( m_Default ) && m_Bind.IsBound() )
			m_Bind.Set( m_Default );
		if ( !std::holds_alternative<std::monostate>( m_DefaultB ) && m_BindB.IsBound() )
			m_BindB.Set( m_DefaultB );
		for ( const auto &pParam : m_Params )
			pParam->ResetToDefault();
	}

	Entry &Entry::Samples( std::function<SampleWindow()> fn )
	{
		m_Samples = std::move( fn );
		return *this;
	}

	Entry &Entry::Confirm( const char *pszPrompt )
	{
		m_sConfirm = pszPrompt ? pszPrompt : "";
		return *this;
	}

	Entry &Entry::InspectorVerb( const char *pszLabel, const char *pszVerb, std::function<void()> fn,
	                             std::function<bool()> fnShown )
	{
		m_sInspVerbLabel = pszLabel ? pszLabel : "";
		m_sInspVerbVerb  = pszVerb ? pszVerb : "";
		m_InspVerbFn     = std::move( fn );
		m_InspVerbShown  = std::move( fnShown );
		return *this;
	}

	Entry &Entry::InspectorSwitch( const char *pszLabel, std::function<bool()> fnGet,
	                               std::function<void( bool )> fnSet )
	{
		m_sInspSwitchLabel = pszLabel ? pszLabel : "";
		m_InspSwitchGet    = std::move( fnGet );
		m_InspSwitchSet    = std::move( fnSet );
		return *this;
	}

	Entry &Entry::Help( const char *pszHelp )
	{
		if ( !pszHelp || !*pszHelp )
		{
			ReportViolation( Law::HelpRequired, m_sId,
				"Help() was called with empty text. Every entry and every "
				"parameter needs one short description of what it does "
				"(SPEC.md 5.2 clause 1)." );
			return *this;
		}
		m_sHelp = pszHelp;
		return *this;
	}

	Entry &Entry::DisabledUnless( std::function<bool()> pred, const char *pszReason )
	{
		if ( !pszReason || !*pszReason )
		{
			ReportViolation( Law::ReasonRequired, m_sId,
				"DisabledUnless() needs a reason string -- a control that greys "
				"out without saying why is the most common inconsistency in the "
				"old code (API.md 3.2)." );
			return *this;
		}
		m_Enabled = std::move( pred );
		m_sReason = pszReason;
		return *this;
	}

	Entry &Entry::AlsoDisabledUnless( std::function<bool()> pred, const char *pszReason )
	{
		if ( !pszReason || !*pszReason )
		{
			ReportViolation( Law::ReasonRequired, m_sId,
				"AlsoDisabledUnless() needs a reason string, exactly like "
				"DisabledUnless() -- see that law's own message." );
			return *this;
		}
		m_AlsoEnabled = std::move( pred );
		m_sAlsoReason = pszReason;
		return *this;
	}

	// See the header comment: a SECOND, independent slot from DisabledUnless
	// above, so registering this never clobbers a row's existing predicate
	// (or vice versa -- a row can call these two calls in either order).
	Entry &Entry::LockedByLaunchOption( std::function<bool()> pred, const char *pszReason )
	{
		if ( !pszReason || !*pszReason )
		{
			ReportViolation( Law::ReasonRequired, m_sId,
				"LockedByLaunchOption() needs a reason string, exactly like "
				"DisabledUnless() -- see that law's own message." );
			return *this;
		}
		m_LaunchLockPred = std::move( pred );
		m_sLaunchLockReason = pszReason;
		return *this;
	}

	bool Entry::IsLaunchLocked() const
	{
		return m_LaunchLockPred && m_LaunchLockPred();
	}

	bool Entry::ReadOnly() const
	{
		// SPEC §5.1 also lists the frametime Graph composite as read-only.
		if ( m_eKind == Kind::Composite )
			return m_eComposite == CompositeKind::Graph;
		return IsReadOnly( m_eKind );
	}

	bool Entry::MainGreys() const
	{
		return m_pArea && m_pArea->MainIsOff() && m_pArea->MainEntry() != this
		    && !( m_UsedElsewhere && m_UsedElsewhere() );
	}

	std::string Entry::DisabledReason() const
	{
		// The launch-option lock wins when both apply: it names an actual
		// fix ("remove it from the launch options"), where the row's own
		// DisabledUnless() reason usually just explains why the CONTROL is
		// currently inert (wrong filter selected, HDR off, ...) -- not
		// useful to show while the real blocker is the launch flag.
		if ( IsLaunchLocked() )
			return m_sLaunchLockReason;
		if ( !ReadOnly() && MainGreys() )
			return MainOffReason( *m_pArea );
		if ( m_Enabled && !m_Enabled() )
			return m_sReason;
		if ( m_AlsoEnabled && !m_AlsoEnabled() )
			return m_sAlsoReason;
		return {};
	}

	Parameter &Entry::Param( const char *pszLeaf, const char *pszTitle, AnyBind bind )
	{
		return AddParam( pszLeaf, pszTitle, std::move( bind ), nullptr, 0 );
	}

	Parameter &Entry::Param( const char *pszLeaf, const char *pszTitle, AnyBind bind,
	                         const Option *pOptions, size_t nOptions )
	{
		return AddParam( pszLeaf, pszTitle, std::move( bind ), pOptions, nOptions );
	}

	Parameter &Entry::AddParam( const char *pszLeaf, const char *pszTitle, AnyBind bind,
	                            const Option *pOptions, size_t nOptions )
	{
		// ---- LAW 2, the One-Level Rule's runtime half ---------------------
		// The type system already makes a Param-owning-a-Param unsayable; a
		// dot in the leaf is the other way someone could try to express one,
		// by smuggling the nesting into the id.
		if ( !pszLeaf || !*pszLeaf )
		{
			ReportViolation( Law::Prefix, m_sId,
				"Param() needs a leaf name; the id is synthesised as "
				"'<parent>.<leaf>' (SPEC.md 5.2 clause 2)." );
			return SinkParam();
		}
		if ( strchr( pszLeaf, '.' ) )
		{
			ReportViolation( Law::OneLevel, m_sId,
				std::string( "Param leaf '" ) + pszLeaf + "' contains a dot. A Param is one "
				"level deep; it cannot own Params (SPEC.md 5.2 clause 3)." );
			return SinkParam();
		}

		// ---- LAW 3, the Six Budget ----------------------------------------
		if ( m_Params.size() >= kParamBudget )
		{
			ReportViolation( Law::SixBudget, m_sId,
				"'" + m_sId + "' has " + std::to_string( kParamBudget + 1 ) + " parameters. A row may "
				"own at most " + std::to_string( kParamBudget ) + ". Promote '"
				+ m_sId + "' to a category (SPEC.md 5.2 clause 3)." );
			return SinkParam();
		}

		// ---- LAW 1, the Prefix Law ----------------------------------------
		// Not checked -- CONSTRUCTED. The caller supplies a leaf and never an
		// id, so a Param's config key is a child of its parent's by the only
		// route that exists.
		const std::string sId = m_sId + "." + pszLeaf;

		// ---- LAW 4, id uniqueness -----------------------------------------
		if ( m_pRegistry && !m_pRegistry->ClaimId( sId ) )
			return SinkParam();

		auto up = std::make_unique<Parameter>();
		Parameter &p = *up;
		p.m_sId    = sId;
		p.m_sTitle = pszTitle ? pszTitle : "";
		p.m_Bind   = std::move( bind );
		p.m_pOwner = this;
		// A param's kind is inferred the same way an entry's Choice is: options
		// present means a choice, absent means a binary. Sliders and steppers
		// declare themselves by calling Range()/Step() and are resolved by
		// Kind() below -- a param never names its own control, which is what
		// keeps it identical to its parent in every host (SPEC 5.3).
		if ( pOptions && nOptions )
		{
			p.m_eKind = Kind::Choice;
			p.m_Options.assign( pOptions, pOptions + nOptions );
		}
		m_Params.push_back( std::move( up ) );
		return p;
	}

	Entry &Entry::Live( const char *pszLeaf, std::function<Fact()> fn )
	{
		m_Lives.emplace_back( pszLeaf ? pszLeaf : "", std::move( fn ) );
		return *this;
	}

	// =====================================================================
	//  Area
	// =====================================================================
	Area &Area::Keywords( const char *psz )                 { m_sKeywords = psz ? psz : ""; return *this; }
	Area &Area::Summary( std::function<std::string()> fn )  { m_Summary = std::move( fn ); return *this; }
	Area &Area::AvailableWhen( std::function<bool()> fn )    { m_Available = std::move( fn ); return *this; }
	Area &Area::Badge( std::function<std::string()> fn )     { m_Badge = std::move( fn ); return *this; }
	Area &Area::WarnWhen( std::function<bool()> fn )         { m_Warn = std::move( fn ); return *this; }

	const Entry *Area::MainEntry() const
	{
		if ( !m_sMainSwitch.empty() )
			for ( size_t i = 0; i < EntryCount(); i++ )
				if ( EntryAt( i ).Id() == m_sMainSwitch )
					return &EntryAt( i );
		return nullptr;
	}

	bool Area::MainOn() const
	{
		const Entry *pMain = MainEntry();
		const Value v = pMain ? pMain->Binding().Get() : Value{};
		const bool *p = std::get_if<bool>( &v );
		return p && *p;
	}

	Area::OnOff Area::State() const
	{
		if ( m_OnState || MainEntry() )
			return ( m_OnState ? m_OnState() : MainOn() ) ? OnOff::On : OnOff::Off;
		return OnOff::NoState;
	}

	bool Area::ToggleMain() const
	{
		const Entry *pMain = MainEntry();
		if ( !pMain || pMain->IsLaunchLocked() || !pMain->DisabledReason().empty() )
			return false;
		pMain->Binding().Set( Value{ !MainOn() } );
		return true;
	}

	PictureKind Entry::PictureOf() const
	{
		return m_ePicture != PictureKind::Nothing || !m_pArea ? m_ePicture : m_pArea->RowPicture();
	}

	bool Entry::IsSeenInGame() const { return m_SeenInGame ? *m_SeenInGame : m_pArea && m_pArea->IsSeenInGame(); }

	// A content body and registered rows are the CORRECT shape together --
	// Log's filter bank and text filter are what make its lines usable, so
	// an area is never "rows or content", it is rows AND, optionally, a
	// content body beneath them. See Registry.h's Content() comment for the
	// distinction this has to keep from the escape hatch P5 deleted.
	Area &Area::Content( std::function<std::vector<ContentLine>()> fn )
	{
		m_Content = std::move( fn );
		return *this;
	}

	Area &Area::FollowsTail( std::function<bool()> fn )
	{
		m_FollowTail = std::move( fn );
		return *this;
	}

	Area &Area::RowsInInspector()
	{
		m_bRowsInInspector = true;
		return *this;
	}

	// ---- dynamic areas (P3b) --------------------------------------------
	// See Registry.h's Rebuilds() comment for why this exists and what it
	// costs.
	Area &Area::Rebuilds( std::function<uint64_t()> fnGeneration,
	                      std::function<void( Area & )> fnBuild )
	{
		if ( !fnGeneration || !fnBuild )
		{
			ReportViolation( Law::Dynamic, m_sId,
				"Rebuilds() needs both a generation function and a builder." );
			return *this;
		}
		m_Generation = std::move( fnGeneration );
		m_Build      = std::move( fnBuild );
		return *this;
	}

	bool Area::SyncIfStale()
	{
		if ( !m_Build )
			return false;

		const uint64_t ulGen = m_Generation();
		if ( m_bBuilt && ulGen == m_ulGeneration )
			return false;

		// Give back every id the previous build claimed, params included,
		// so the rebuild does not collide with the build it replaces. This
		// is the whole reason ID UNIQUENESS survives a dynamic area.
		if ( m_pRegistry )
		{
			for ( const auto &pEntry : m_Entries )
			{
				for ( size_t j = 0; j < pEntry->ParamCount(); ++j )
					m_pRegistry->ReleaseId( pEntry->ParamAt( j ).Id() );
				m_pRegistry->ReleaseId( pEntry->Id() );
			}
		}

		m_Entries.clear();
		m_bAnyShownWhen = false;
		m_bShownValid   = false;
		m_Groups.clear();
		m_Cards.clear();

		m_Build( *this );
		m_ulGeneration = ulGen;
		m_bBuilt = true;

		// HELP IS REQUIRED, and the Prefix Law, over the rows that were
		// just built. Registry::SelfTest() ran once after RegisterAll() and
		// has no way to see these -- without this line a dynamic row could
		// ship with no Help() at all, which is the one law a rebuild would
		// otherwise slip past.
		if ( m_pRegistry )
			m_pRegistry->SelfTestArea( *this );

		return true;
	}

	void Area::Group( const char *pszName )
	{
		m_Groups.push_back( { pszName ? pszName : "", false, m_Entries.size() } );
	}

	void Area::GroupCount( const char *pszName )
	{
		m_Groups.push_back( { pszName ? pszName : "", true, m_Entries.size() } );
	}

	void Area::GroupColumn( int nColumn )
	{
		if ( !m_Groups.empty() )
			m_Groups.back().nColumn = nColumn < 0 ? -1 : nColumn;
	}

	// The wanted count, collapsed to the columns that have a shown row: each
	// distinct pinned column with a shown group counts once, and every shown
	// unpinned group may fill one more. Capped at the request, floor 1.
	int Area::WantedColumns() const
	{
		if ( m_nWantedColumns <= 0 )
			return 0;
		const int nWant = std::min( m_nWantedColumns, 8 );
		bool bPinned[ 8 ] = {};
		int  nPinned = 0, nFree = 0;
		size_t nLastFree = (size_t)-1;
		for ( size_t i = 0, n = EntryCount(); i < n; ++i )
		{
			const Entry *p = &EntryAt( i );
			// A full-width Note sits above the columns, in no group's column.
			if ( p->IsFullWidthNote() )
				continue;
			const int nPin = GroupPin( p->m_nGroup );
			if ( nPin >= 0 )
			{
				const int c = std::min( nPin, nWant - 1 );
				if ( !bPinned[ c ] ) { bPinned[ c ] = true; ++nPinned; }
			}
			else if ( p->m_nGroup != nLastFree )
			{
				nLastFree = p->m_nGroup;
				++nFree;
			}
		}
		return std::max( 1, std::min( nWant, nPinned + nFree ) );
	}

	const Entry &Area::NoEntry() { return SinkEntry(); }

	void Area::SnapshotShown() const
	{
		if ( !m_bAnyShownWhen )
			return;
		std::vector<size_t> v;
		for ( size_t r = 0; r < m_Entries.size(); ++r )
			if ( m_Entries[ r ]->Shown() )
				v.push_back( r );
		if ( !m_bShownValid || v != m_ShownRaw )
			m_ShownRaw = std::move( v );
		m_bShownValid = true;
	}

	void Registry::SnapshotShown() const
	{
		for ( const auto &pArea : m_Areas )
			pArea->SnapshotShown();
	}

	Entry &Area::Emit( const char *pszId, const char *pszTitle, Kind eKind, AnyBind bind )
	{
		const std::string sId = pszId ? pszId : "";

		if ( sId.empty() )
		{
			ReportViolation( Law::UniqueId, m_sId, "an entry was registered with an empty id." );
			return SinkEntry();
		}
		if ( m_pRegistry && !m_pRegistry->ClaimId( sId ) )
			return SinkEntry();

		auto up = std::make_unique<Entry>();
		Entry &e = *up;
		e.m_sId        = sId;
		e.m_sTitle     = pszTitle ? pszTitle : "";
		e.m_eKind      = eKind;
		e.m_Bind       = std::move( bind );
		e.m_pArea      = this;
		e.m_pRegistry  = m_pRegistry;
		e.m_nGroup     = m_Groups.empty() ? 0 : m_Groups.size() - 1;
		m_Entries.push_back( std::move( up ) );
		m_bShownValid = false;
		return e;
	}

	Entry &Area::Switch ( const char *pszId, const char *pszTitle, AnyBind b ) { return Emit( pszId, pszTitle, Kind::Switch,  std::move( b ) ); }
	Entry &Area::Slider ( const char *pszId, const char *pszTitle, AnyBind b ) { return Emit( pszId, pszTitle, Kind::Slider,  std::move( b ) ); }
	Entry &Area::Stepper( const char *pszId, const char *pszTitle, AnyBind b ) { return Emit( pszId, pszTitle, Kind::Stepper, std::move( b ) ); }
	Entry &Area::Text   ( const char *pszId, const char *pszTitle, AnyBind b ) { return Emit( pszId, pszTitle, Kind::Text,    std::move( b ) ); }

	Entry &Area::Choice( const char *pszId, const char *pszTitle, AnyBind b,
	                     const Option *pOptions, size_t nOptions )
	{
		Entry &e = Emit( pszId, pszTitle, Kind::Choice, std::move( b ) );
		e.m_Options.assign( pOptions, pOptions + nOptions );
		return e;
	}

	Entry &Area::Bank( const char *pszId, const char *pszTitle, AnyBind b,
	                   const Option *pOptions, size_t nOptions )
	{
		Entry &e = Emit( pszId, pszTitle, Kind::Bank, std::move( b ) );
		e.m_Options.assign( pOptions, pOptions + nOptions );
		return e;
	}

	Entry &Area::Action( const char *pszId, const char *pszTitle, const char *pszVerb,
	                     std::function<void()> fn )
	{
		Entry &e = Emit( pszId, pszTitle, Kind::Action, {} );
		e.m_sVerb  = pszVerb ? pszVerb : "";
		e.m_Action = std::move( fn );
		return e;
	}

	Entry &Area::Meter( const char *pszId, const char *pszTitle,
	                    std::function<double()> fn, double flLo, double flHi )
	{
		Entry &e = Emit( pszId, pszTitle, Kind::Meter, {} );
		e.m_Scalar    = std::move( fn );
		e.m_flLo      = (float)flLo;
		e.m_flHi      = (float)flHi;
		e.m_bHasRange = true;
		return e;
	}

	Entry &Area::Facts( const char *pszId, const char *pszTitle, std::function<std::string()> fnSummary )
	{
		Entry &e = Emit( pszId, pszTitle, Kind::Facts, {} );
		e.m_Summary = std::move( fnSummary );
		return e;
	}

	Entry &Area::Note( const char *pszId, const char *pszTitle, std::function<std::string()> fnText )
	{
		Entry &e = Emit( pszId, pszTitle, Kind::Note, {} );
		e.m_Summary = std::move( fnText );   // a Note's text is its summary, read the same way
		return e;
	}

	Entry &Area::Composite( const char *pszId, const char *pszTitle, CompositeKind eKind,
	                        AnyBind bindA, AnyBind bindB )
	{
		Entry &e = Emit( pszId, pszTitle, Kind::Composite, std::move( bindA ) );
		e.m_eComposite = eKind;
		e.m_BindB      = std::move( bindB );
		return e;
	}

	// =====================================================================
	//  Registry
	// =====================================================================
	std::string Area::BadgeText() const
	{
		if ( m_Badge )
			return m_Badge();
		if ( m_pRegistry && m_pRegistry->m_DefaultBadge )
			return m_pRegistry->m_DefaultBadge();
		return {};
	}

	Registry &Registry::DefaultBadge( std::function<std::string()> fn )
	{
		m_DefaultBadge = std::move( fn );
		return *this;
	}

	Registry &Registry::Inheritance( std::function<std::string()> fnParent,
	                                 std::function<InheritState( const std::string & )> fnState,
	                                 std::function<bool( const std::string & )> fnReset )
	{
		m_fnParent = std::move( fnParent );
		m_fnState  = std::move( fnState );
		m_fnReset  = std::move( fnReset );
		return *this;
	}

	Area &Registry::Add( const char *pszId, const char *pszTitle, Section eSection )
	{
		const std::string sId = pszId ? pszId : "";
		ClaimId( sId );

		auto up = std::make_unique<Area>();
		Area &a = *up;
		a.m_sId       = sId;
		a.m_sTitle    = pszTitle ? pszTitle : "";
		a.m_eSection  = eSection;
		a.m_pRegistry = this;
		m_Areas.push_back( std::move( up ) );
		return a;
	}

	std::vector<const Area *> Registry::RailAreas() const
	{
		std::vector<const Area *> out;
		for ( size_t i = 0; i < RailOrderCount(); ++i )
		{
			const Area *pArea = FindArea( RailOrder()[ i ].pszAreaId );
			if ( pArea && pArea->Available() )
				out.push_back( pArea );
		}
		return out;
	}

	// =========================================================================
	//  Rail order & groups -- see the declarations' own comment in Registry.h
	// =========================================================================
	const char *RailGroupName( RailGroup eGroup )
	{
		switch ( eGroup )
		{
			case RailGroup::Display:  return "DISPLAY";
			case RailGroup::Motion:   return "MOTION";
			case RailGroup::Overlay:  return "OVERLAY";
			case RailGroup::Input:    return "INPUT";
			case RailGroup::Audio:    return "AUDIO";
			case RailGroup::Misc:     return "MISC";
			case RailGroup::Settings: return "SETTINGS";
			case RailGroup::Other:    return "OTHER";
			// RailGroupForId() never returns this -- it is the accordion's
			// own "every group closed" value (see that section below) --
			// but the switch stays exhaustive rather than falling through.
			case RailGroup::Nothing:     return "";
		}
		return "";
	}

	namespace
	{
		// Eight groups since 2026-10-22 (AUDIO; seven since 2026-10-04, MOTION; six since 2026-09-27, I7;
		// MISC briefly gone 2026-11-27) -- see the section comment above
		// the RailGroup enum in Registry.h for the user's own table and the
		// reasoning behind the split. input.general is not a registered
		// Area yet (a sibling task adds it); its slot sits here anyway --
		// RailAreas() below tolerates a slot FindArea() cannot resolve.
		constexpr RailSlot kRailOrder[] = {
			// ---- DISPLAY -- unchanged by I7; the user named only the
			// first three ("reorder SOME of the categories"), and the
			// other three were already in this relative order.
			{ "display.general",       RailGroup::Display },
			{ "display.resolution",    RailGroup::Display },
			{ "display.upscaling",     RailGroup::Display },
			{ "display.frame_limiter", RailGroup::Display },
			{ "display.hdr",           RailGroup::Display },
			{ "image.shaders",         RailGroup::Display },
			// ---- MOTION -- 2026-10-04: the three features that work on the
			// game's FRAMES over time. Frame generation moved here from
			// DISPLAY (where it sat below Shaders); Motion blur and the Lag
			// spike buffer are new. Each is its own switch and they work alone
			// or together (the library's pacer composes them).
			{ "image.framegen",        RailGroup::Motion },
			{ "image.motionblur",      RailGroup::Motion },
			// Lag spike buffer: disabled 2026-11-07, never registered; RailAreas() skips this slot.
			{ "image.lagbuffer",       RailGroup::Motion },
			// ---- OVERLAY -- I7: things drawn OVER the game. setup.cursor
			// moves here from Settings (it is the pointer's own on-screen
			// appearance, the same "drawn over the game" concern as the
			// HUD/Crosshair/Zoom it now sits beside).
			{ "system.hud",            RailGroup::Overlay },
			{ "system.crosshair",      RailGroup::Overlay },
			{ "system.zoom",           RailGroup::Overlay },
			{ "setup.cursor",          RailGroup::Overlay },
			// ---- INPUT -- I7: things that intercept or rewrite input.
			// input.general carries Force grab cursor (moved out of
			// display.general by the sibling task) and Force grab keyboard.
			{ "input.general",         RailGroup::Input },
			{ "system.autoclicker",    RailGroup::Input },
			{ "system.null_binds",     RailGroup::Input },
			{ "system.true_sens",      RailGroup::Input },
			// ---- AUDIO -- 2026-10-22: the game's sound. Mixer is volume
			// only; Effects holds the compressor/limiter (Dynamics) that
			// used to be a group inside the Mixer. A Visualizer joins later.
			{ "audio.mixer",           RailGroup::Audio },
			{ "audio.effects",         RailGroup::Audio },
			// ---- MISC -- removed 2026-11-27 with the Friends list, restored
			// the same day at the user's request to hold the Steam Overlay
			// area ("Put it into the "Misc" tab, instead of "Settings"").
			{ "setup.steam_overlay",   RailGroup::Misc },
			// ---- SETTINGS -- unchanged by I7 except Cursor's departure.
			{ "setup.profiles",        RailGroup::Settings },
			{ "system.general",        RailGroup::Settings },
			{ "setup.appearance",      RailGroup::Settings },
			{ "setup.keybinds",        RailGroup::Settings },
			// ---- OTHER -- unchanged.
			{ "system.diagnostics",    RailGroup::Other },   // "Compatibility" (2026-11-08)
			{ "system.log",            RailGroup::Other },
			{ "system.changelog",      RailGroup::Other },
		};
	}

	const RailSlot *RailOrder()      { return kRailOrder; }
	size_t          RailOrderCount() { return sizeof( kRailOrder ) / sizeof( kRailOrder[ 0 ] ); }

	RailGroup RailGroupForId( const std::string &sAreaId )
	{
		for ( size_t i = 0; i < RailOrderCount(); ++i )
			if ( sAreaId == kRailOrder[ i ].pszAreaId )
				return kRailOrder[ i ].eGroup;
		return RailGroup::Other;   // an area not yet placed in the table
	}

	// =========================================================================
	//  The rail accordion -- see the declarations' own comment in Registry.h
	// =========================================================================
	std::vector<const Area *> VisibleRailAreas( const std::vector<const Area *> &railAreas,
	                                             RailGroup eOpen )
	{
		std::vector<const Area *> out;
		for ( const Area *pArea : railAreas )
			if ( pArea && RailGroupFor( *pArea ) == eOpen )
				out.push_back( pArea );
		return out;
	}

	float RailContentHeightPx( const std::vector<const Area *> &railAreas, RailGroup eOpen )
	{
		using namespace railmetrics;

		float     y              = kPad;
		RailGroup eLastGroup     = RailGroup::Nothing;
		bool      bFirst         = true;
		// I5 (2026-09-27, spacing): whether the group we just FINISHED
		// walking was the open one -- if so its own row block still owes
		// the trailing half-gap (kHeaderGapOpen) before the NEXT header,
		// mirrored exactly against DrawRail()'s own Walk() in Shell.cpp
		// (see that function's own comment on why the gap moved here
		// instead of staying entirely above the first row).
		bool      bPrevShowedRows  = false;
		int       nRowsInPrevGroup = 0;

		for ( const Area *pArea : railAreas )
		{
			if ( !pArea )
				continue;
			const RailGroup eGroup = RailGroupFor( *pArea );

			// A header is drawn on every group change -- ALWAYS, regardless
			// of which group (if any) is open, exactly the way DrawRail()'s
			// own Walk() decides where to call fnSection().
			if ( bFirst || eGroup != eLastGroup )
			{
				if ( !bFirst && bPrevShowedRows )
				{
					// The group just finished: its own row block (rest
					// height, every row fully open) plus the trailing
					// half-gap before THIS new header.
					y += (float)nRowsInPrevGroup * kItemH;
					y += kHeaderGapOpen;
				}
				eLastGroup       = eGroup;
				bFirst           = false;
				nRowsInPrevGroup = 0;

				// I5: the OPEN group's own header gets the halved gap above
				// its first row (kHeaderGapOpen); a closed header keeps the
				// full kHeaderGap to its neighbour, I3's own fix untouched.
				const bool bThisShowsRows = ( eGroup == eOpen );
				y += kHeaderH + ( bThisShowsRows ? kHeaderGapOpen : kHeaderGap );
				bPrevShowedRows = bThisShowsRows;
			}

			// Only the OPEN group's rows take height -- a collapsed group's
			// areas are not drawn and take no height (D2/D6).
			if ( eGroup == eOpen )
				++nRowsInPrevGroup;
		}

		// The table ends mid-group: if the LAST group was the open one, its
		// row block still counts (but earns no trailing gap -- there is no
		// next header to space it from).
		if ( bPrevShowedRows )
			y += (float)nRowsInPrevGroup * kItemH;

		return y + kPad;
	}

	// =========================================================================
	//  The rail accordion's two independent heights -- see the declarations'
	//  own comment in Registry.h (I7, 2026-09-27) for the bug this fixes.
	// =========================================================================
	void StepRailAccordionAnim( RailAccordionAnim &s, RailGroup eNewOpen, float flNewOpenTargetH,
	                             float flDurationSeconds, float flDeltaTime )
	{
		if ( eNewOpen != s.eOpenGroup )
		{
			// The group that WAS commanded open takes the closing slot,
			// starting from whatever height it had already reached -- a
			// group clicked shut before it finished opening reverses
			// smoothly instead of jumping to full height first. See the
			// struct's own "KNOWN TRADEOFF" comment for what happens when
			// the closing slot is already occupied by an earlier switch.
			if ( s.eOpenGroup != RailGroup::Nothing )
			{
				s.eClosingGroup = s.eOpenGroup;
				s.flClosingH    = s.flOpenH;
			}
			s.eOpenGroup = eNewOpen;
			s.flOpenH    = 0.0f;   // the newly opening group always grows from 0
		}

		const float flOpenTarget = ( s.eOpenGroup != RailGroup::Nothing ) ? flNewOpenTargetH : 0.0f;
		s.flOpenH = Approach( s.flOpenH, flOpenTarget, flDurationSeconds, flDeltaTime );

		if ( s.eClosingGroup != RailGroup::Nothing )
		{
			s.flClosingH = Approach( s.flClosingH, 0.0f, flDurationSeconds, flDeltaTime );
			if ( s.flClosingH <= 0.0f )
			{
				s.flClosingH    = 0.0f;
				s.eClosingGroup = RailGroup::Nothing;
			}
		}
	}

	bool Registry::ClaimId( const std::string &sId )
	{
		if ( std::find( m_ClaimedIds.begin(), m_ClaimedIds.end(), sId ) != m_ClaimedIds.end() )
		{
			ReportViolation( Law::UniqueId, sId,
				"'" + sId + "' is already registered. Every area, entry and param id is "
				"unique registry-wide -- the palette, the config key and ui_snapshot all "
				"address a setting by it." );
			return false;
		}
		m_ClaimedIds.push_back( sId );
		return true;
	}

	void Registry::ReleaseId( const std::string &sId )
	{
		auto it = std::find( m_ClaimedIds.begin(), m_ClaimedIds.end(), sId );
		if ( it != m_ClaimedIds.end() )
			m_ClaimedIds.erase( it );
	}

	const Area *Registry::FindArea( const std::string &sId ) const
	{
		for ( const auto &pArea : m_Areas )
			if ( pArea->Id() == sId )
				return pArea.get();
		return nullptr;
	}

	const Entry *Registry::FindEntry( const std::string &sId ) const
	{
		for ( const auto &pArea : m_Areas )
			for ( const auto &p : pArea->m_Entries )
				if ( p->Shown() && p->Id() == sId )
					return p.get();
		return nullptr;
	}

	const Parameter *Registry::FindParam( const std::string &sId ) const
	{
		for ( const auto &pArea : m_Areas )
			for ( const auto &p : pArea->m_Entries )
			{
				if ( !p->Shown() )
					continue;
				const Entry &e = *p;
				for ( size_t j = 0; j < e.ParamCount(); ++j )
					if ( e.ParamAt( j ).Id() == sId )
						return &e.ParamAt( j );
			}
		return nullptr;
	}

	size_t Registry::SelfTest()
	{
		size_t nFound = 0;
		for ( const auto &pArea : m_Areas )
			nFound += SelfTestArea( *pArea );
		return nFound;
	}

	size_t Registry::SyncDynamicAreas()
	{
		size_t nRebuilt = 0;
		for ( auto &pArea : m_Areas )
			nRebuilt += pArea->SyncIfStale() ? 1u : 0u;
		return nRebuilt;
	}

	// One area's worth of SelfTest(). Split out so a dynamic area can be
	// re-checked after every rebuild (Area::SyncIfStale) against exactly
	// the same two laws, rather than against a second, drifting copy of
	// them.
	size_t Registry::SelfTestArea( const Area &area )
	{
		size_t nFound = 0;

		auto RequireHelp = [ & ]( const std::string &sId, const std::string &sHelp, const char *pszWhat )
		{
			if ( !sHelp.empty() )
				return;
			++nFound;
			ReportViolation( Law::HelpRequired, sId,
				std::string( pszWhat ) + " '" + sId + "' never called Help(). Every "
				"registration must say, in at most three sentences, what the setting "
				"does -- it is the Inspector's Configure description and there is no "
				"other way to author one (SPEC.md 5.2 clause 1)." );
		};

		for ( size_t i = 0; i < area.EntryCount(); ++i )
		{
			const Entry &e = area.EntryAt( i );
			RequireHelp( e.Id(), e.HelpText(), "entry" );
			if ( e.IsPart() )
			{
				const auto it = std::find_if( area.m_Entries.begin(), area.m_Entries.end(),
					[ & ]( const auto &p ) { return p->Id() == e.PartOfId(); } );
				if ( it == area.m_Entries.end() || ( *it )->IsPart() )
				{
					++nFound;
					ReportViolation( Law::OneLevel, e.Id(),
						"'" + e.Id() + "' is part of '" + e.PartOfId() + "', which must be a row of "
						"the same area and not a part itself." );
				}
			}

			for ( size_t j = 0; j < e.ParamCount(); ++j )
			{
				const Parameter &p = e.ParamAt( j );
				RequireHelp( p.Id(), p.HelpText(), "param" );

				// The Prefix Law, re-checked. Synthesis already guarantees
				// it; verifying it anyway is what turns "unrepresentable"
				// into something a test can actually observe.
				const std::string sWant = e.Id() + ".";
				if ( p.Id().compare( 0, sWant.size(), sWant ) != 0 )
				{
					++nFound;
					ReportViolation( Law::Prefix, p.Id(),
						"'" + p.Id() + "' is not a child of '" + e.Id() + "'. A Param's id "
						"must be '<parent>.<leaf>' (SPEC.md 5.2 clause 2)." );
				}
			}
		}

		return nFound;
	}

	// =====================================================================
	//  Adjustable (see Registry.h)
	// =====================================================================
	Adjustable Adjustable::Of( const Entry &e )
	{
		Adjustable adj{ e.GetKind(), &e.Binding(), e.HasRange(),
		                e.Lo(), e.Hi(), e.StepSize(), &e.Options(),
		                e.GetCompositeKind() };
		if ( e.GetKind() == Kind::Composite && e.GetCompositeKind() == CompositeKind::List )
			adj.nListCount = (int)e.ListItems().size();
		if ( e.GetKind() == Kind::Composite && e.GetCompositeKind() == CompositeKind::Anchor && e.BindingB().IsBound() )
			adj.pBindB = &e.BindingB();
		return adj;
	}

	Adjustable Adjustable::Of( const Parameter &p )
	{
		return Adjustable{ p.GetKind(), &p.Binding(), p.HasRange(),
		                   p.Lo(), p.Hi(), p.StepSize(), &p.Options() };
	}

	std::optional<Value> NumberFromConsole( double flTyped, bool bInt, bool bHasRange, float flLo, float flHi )
	{
		if ( !IsFiniteBits( flTyped ) )
			return std::nullopt;
		if ( bHasRange )
			flTyped = std::clamp( flTyped, (double)flLo, (double)flHi );
		if ( bInt )
			return Value{ (int)std::clamp( std::trunc( flTyped ), (double)INT_MIN, (double)INT_MAX ) };
		return Value{ (float)flTyped };
	}

	bool AdjustValue( const Adjustable &adj, int nDir, bool bFine )
	{
		if ( nDir == 0 || adj.pBind == nullptr || !adj.pBind->IsBound() )
			return false;
		if ( IsReadOnly( adj.eKind ) )
			return false;

		const Value vNow = adj.pBind->Get();

		switch ( adj.eKind )
		{
			// A switch is ordered even though it is binary: right is on, left
			// is off. Toggling on either arrow would make the key's meaning
			// depend on the current value, which is the one thing an
			// adjust-in-place list must not do -- holding Right down a list
			// of switches should end with them all on, not oscillating.
			case Kind::Switch:
			{
				if ( const bool *p = std::get_if<bool>( &vNow ) )
				{
					const bool bNew = nDir > 0;
					if ( bNew == *p )
						return false;
					adj.pBind->Set( Value{ bNew } );
					return true;
				}
				return false;
			}

			// A choice steps through its own option list, in declaration
			// order, and STOPS at both ends rather than wrapping. Wrapping
			// would mean a held arrow key never settles, and it would make
			// "press Right until it is what I want" unreliable.
			case Kind::Choice:
			{
				if ( adj.pOptions == nullptr || adj.pOptions->empty() )
					return false;
				const int *p = std::get_if<int>( &vNow );
				if ( p == nullptr )
					return false;

				int nAt = -1;
				for ( size_t i = 0; i < adj.pOptions->size(); i++ )
				{
					if ( ( *adj.pOptions )[ i ].nValue == *p )
					{
						nAt = (int)i;
						break;
					}
				}
				// A value not in the list (a config holding something the
				// build no longer offers) steps to the first option rather
				// than refusing -- otherwise that row is unfixable from the
				// keyboard, which is exactly the unreachable state the
				// Reachability Law forbids.
				const int nNext = nAt < 0 ? 0
					: std::clamp( nAt + nDir, 0, (int)adj.pOptions->size() - 1 );
				if ( nNext == nAt )
					return false;
				adj.pBind->Set( Value{ ( *adj.pOptions )[ (size_t)nNext ].nValue } );
				return true;
			}

			// A Color composite's value is a PACKED 0xRRGGBB int, so the
			// generic int step below moved it by one -- i.e. it nudged the
			// blue channel's least significant bit. Harmless, imperceptible
			// and meaningless: a colour is not an ordered scalar, and there
			// is no direction "right" could sensibly mean. Refused here for
			// the same reason a Bank is (SPEC 3.12), and like the Bank it
			// keeps its own route -- the Inspector's R/G/B body (OKLCH
			// before request #5, 2026-09-04), which is the control the row
			// actually offers.
			//
			// Anchor and Hue are NOT refused: an anchor's axes and a hue's
			// degrees are both genuinely ordered.
			case Kind::Composite:
				if ( adj.eComposite == CompositeKind::Color )
					return false;
				// A List's value is an index into its items, so the arrow
				// keys step it exactly as a Choice steps its options: one
				// item at a time, stopping at both ends, and "nothing
				// selected" (-1) lands on the first item -- the same "first
				// arrow lands inside the list" rule ListBoxStep() applies.
				if ( adj.eComposite == CompositeKind::List )
				{
					const int *p = std::get_if<int>( &vNow );
					if ( p == nullptr || adj.nListCount <= 0 )
						return false;
					const int nNext = *p < 0 ? 0 : std::clamp( *p + nDir, 0, adj.nListCount - 1 );
					if ( nNext == *p )
						return false;
					adj.pBind->Set( Value{ nNext } );
					return true;
				}
				// An Anchor walks its nine positions in reading order, stopping at
				// both ends like a Choice.
				if ( adj.pBindB != nullptr )
				{
					const Value vNowB = adj.pBindB->Get();
					const int *pV = std::get_if<int>( &vNow ), *pH = std::get_if<int>( &vNowB );
					if ( pV == nullptr || pH == nullptr )
						return false;
					const int nAt = std::clamp( *pV, 0, 2 ) * 3 + std::clamp( *pH, 0, 2 );
					const int nNext = std::clamp( nAt + nDir, 0, 8 );
					if ( nNext == nAt )
						return false;
					if ( nNext / 3 != *pV )
						adj.pBind->Set( Value{ nNext / 3 } );
					if ( nNext % 3 != *pH )
						adj.pBindB->Set( Value{ nNext % 3 } );
					return true;
				}
				[[fallthrough]];

			case Kind::Slider:
			case Kind::Stepper:
			{
				if ( const int *p = std::get_if<int>( &vNow ) )
				{
					// An int step is never fractional, so Shift cannot mean
					// x0.1 here; it stays one unit rather than rounding to
					// zero and looking like a dead key.
					const int nStep = adj.flStep > 0.0f ? std::max( 1, (int)adj.flStep ) : 1;
					int nNew = *p + nDir * nStep;
					if ( adj.bHasRange )
						nNew = std::clamp( nNew, (int)adj.flLo, (int)adj.flHi );
					if ( nNew == *p )
						return false;
					adj.pBind->Set( Value{ nNew } );
					return true;
				}
				if ( const float *p = std::get_if<float>( &vNow ) )
				{
					// No declared step means 100 notches across the range --
					// the same resolution a drag gives, so the keyboard and
					// the pointer land on the same set of values.
					float flStep = adj.flStep;
					if ( flStep <= 0.0f )
						flStep = adj.bHasRange ? ( adj.flHi - adj.flLo ) / 100.0f : 1.0f;
					if ( bFine )
						flStep *= 0.1f;

					float flNew = *p + (float)nDir * flStep;
					// Quantise to the grid this step actually moved on
					// (flStep, already halved for a fine adjust) before
					// clamping -- see SnapFloatToStep()'s comment. A held
					// arrow key adds the same binary-inexact flStep dozens of
					// times; without this, stepping down N times and back up
					// N never returns to exactly the value it started from.
					flNew = SnapFloatToStep( flNew, flStep );
					if ( adj.bHasRange )
						flNew = std::clamp( flNew, adj.flLo, adj.flHi );
					if ( flNew == *p )
						return false;
					adj.pBind->Set( Value{ flNew } );
					return true;
				}
				return false;
			}

			// Text, Bank and Action have no ordering an arrow key could
			// follow: a Bank's value is a SET (SPEC §3.12), text is not
			// ordered, and an action has no value at all. Refusing here is
			// what lets a caller pass any selection without a kind check.
			default:
				return false;
		}
	}

	// D25. The same taxonomy AdjustValue()'s switch encodes, asked as a
	// question instead of performed. Kept immediately below it, and pinned to
	// it by test, because two copies of a taxonomy in different files is
	// exactly how the Position Grid's two call sites drifted (D15.1).
	bool CanAdjust( const Adjustable &adj )
	{
		if ( adj.pBind == nullptr || !adj.pBind->IsBound() )
			return false;
		if ( IsReadOnly( adj.eKind ) )
			return false;

		switch ( adj.eKind )
		{
			case Kind::Switch:
			case Kind::Slider:
			case Kind::Stepper:
				return true;

			// An empty option list has nothing to step through, and the
			// arrow would be a dead key rather than a refused one.
			case Kind::Choice:
				return adj.pOptions != nullptr && !adj.pOptions->empty();

			// A packed colour is not an ordered scalar -- see the Composite
			// case above for why. Anchor, Hue, Strip and Graph are.
			case Kind::Composite:
				if ( adj.eComposite == CompositeKind::List )
					return adj.nListCount > 0;
				return adj.eComposite != CompositeKind::Color;

			// Text, Bank, Action: no ordering an arrow could follow.
			default:
				return false;
		}
	}

	// =====================================================================
	//  Sinks
	// =====================================================================
	namespace
	{
		Entry &SinkEntry()
		{
			static Entry s_Sink;
			return s_Sink;
		}

		Parameter &SinkParam()
		{
			static Parameter s_Sink;
			return s_Sink;
		}
	}

	std::vector<std::string> DescribePages( const Registry &reg )
	{
		std::vector<std::string> out;
		const auto Cells = [ & ]( std::initializer_list<std::string> cells )
		{
			std::string s;
			for ( std::string c : cells )
			{
				std::replace_if( c.begin(), c.end(), []( char ch ) { return ch == '\t' || ch == '\n'; }, ' ' );
				s += ( s.empty() ? "" : "\t" ) + ( c.empty() ? std::string( "-" ) : c );
			}
			out.push_back( std::move( s ) );
		};
		const auto Notes = []( const std::vector<Option> &opts )
		{
			std::string s;
			for ( const Option &o : opts )
				s += ( s.empty() ? "" : "|" ) + std::string( o.pszLabel ? o.pszLabel : "" )
				   + ( o.pszNote ? std::string( "=" ) + o.pszNote : "" );
			return s;
		};
		const auto Row = [ & ]( const Entry &e, const char *pszShown )
		{
			Cells( { "#row", e.Id(), pszShown, e.Title(), e.PartOfId(), std::to_string( (int)e.GetKind() ),
			         std::to_string( (int)e.PictureOf() ), std::to_string( (int)e.GetRowStyle() ), e.LeadsToId(),
			         e.DisabledReason(), Notes( e.Options() ), e.BriefText(), e.ShortText(), e.HelpText() } );
			for ( size_t i = 0; i < e.ParamCount(); i++ )
			{
				const Parameter &p = e.ParamAt( i );
				Cells( { "#row", p.Id(), pszShown, p.Title(), e.Id(), std::to_string( (int)p.GetKind() ), "0", "0", "",
				         p.DisabledReason(), Notes( p.Options() ), p.DeclaredBrief(), p.ShortText(), p.HelpText() } );
			}
		};
		for ( size_t a = 0; a < reg.AreaCount(); a++ )
		{
			const Area &area = reg.AreaAt( a );
			Cells( { "#area", area.Id(), area.Title(), area.SummaryText(), area.TagText(), area.UnknownCardId() } );
			for ( const CardView &c : area.Cards() )
			{
				std::string sIds;
				for ( const Entry *p : c.rows )
					sIds += ( sIds.empty() ? "" : " " ) + p->Id();
				Cells( { "#card", area.Id(), c.sName, c.pDecl ? c.pDecl->CaptionText() : "", std::to_string( c.nColumn ),
				         c.pHead ? c.pHead->Id() : "", sIds } );
			}
			for ( size_t i = 0; i < area.EntryCount(); i++ )
				Row( area.EntryAt( i ), "shown" );
			area.ForEachHidden( [ & ]( const Entry &e ) { Row( e, "hidden" ); } );
		}
		return out;
	}
}
