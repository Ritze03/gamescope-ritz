// ShellCommands.cpp -- the overlay_e2_* console commands: selecting, setting and reading every row by
// its id, keys and the pointer, the search. Scripts and tests drive the menu through these.
#include "ShellState.h"

#include "Overlay/Fonts.h"

#include "steamcompmgr.hpp"   // force_repaint()
#include "Config/ConfigManager.h"   // IsSettingsKey(), for overlay_e2_dump_keys
#include "convar.h"
#include "SettingsOverlay.h"

#include <linux/input-event-codes.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <type_traits>

namespace gamescope::ui::shell
{
	namespace
	{
		// Which surface drew on each frame, one character each: a wrong one between two others cannot be
		// caught by a screenshot. Off by default, and nothing is kept while it is off.
		constexpr size_t k_nDrawTraceMax = 4096;
		std::mutex        s_mutDrawTrace;
		std::string       s_sDrawTrace;
		std::atomic<bool> s_bDrawTraceOn{ false };

	}

	void TraceFrame( char c )
	{
		if ( !s_bDrawTraceOn.load( std::memory_order_relaxed ) )
			return;

		std::scoped_lock lock( s_mutDrawTrace );
		if ( s_sDrawTrace.size() < k_nDrawTraceMax )
			s_sDrawTrace.push_back( c );
	}

	// D31. The trace is read from a script, so it needs a console verb.
	// `dump` prints the string and leaves it, so a run can be sampled
	// more than once.

	namespace
	{
		void DrawTraceCmd( std::span<std::string_view> args )
		{
			// args[0] is the COMMAND NAME, as everywhere else in this file --
			// the verb is args[1]. Getting that wrong makes every call print
			// the usage line, which is how this was caught.
			const std::string_view svVerb = args.size() >= 2 ? args[ 1 ] : std::string_view( "dump" );

			if ( svVerb == "on" || svVerb == "off" )
			{
				const bool bOn = svVerb == "on";
				{
					std::scoped_lock lock( s_mutDrawTrace );
					s_sDrawTrace.clear();
				}
				s_bDrawTraceOn.store( bOn, std::memory_order_relaxed );
				console_log.infof( "overlay_e2_trace: %s", bOn ? "on (cleared)" : "off" );
				return;
			}

			if ( svVerb == "clear" )
			{
				std::scoped_lock lock( s_mutDrawTrace );
				s_sDrawTrace.clear();
				console_log.infof( "overlay_e2_trace: cleared" );
				return;
			}

			if ( svVerb == "dump" )
			{
				std::scoped_lock lock( s_mutDrawTrace );
				console_log.infof( "overlay_e2_trace: %zu frames: %s",
				                   s_sDrawTrace.size(),
				                   s_sDrawTrace.empty() ? "(empty)" : s_sDrawTrace.c_str() );
				return;
			}

			console_log.errorf( "overlay_e2_trace <on|off|clear|dump>" );
		}

		void SelectById( std::span<std::string_view> args );
		void SetById( std::span<std::string_view> args );
		void PaletteCmd( std::span<std::string_view> args );
		void GlyphSweep( std::span<std::string_view> args );
		void KeyCmd( std::span<std::string_view> args );
		void PointerCmd( std::span<std::string_view> args );
		void GetById( std::span<std::string_view> args );
		void DumpKeys( std::span<std::string_view> args );


		// P3. The same argument that produced overlay_e2_select above, applied
		// to the other half of the problem: a registration's SELECTION was
		// unaddressable from a script, and so is its VALUE.
		//
		// This matters more than it sounds. There is no synthetic-pointer
		// route to a control here -- pointer injection is permanently
		// forbidden for this project (AUTONOMOUS-DECISIONS.md D4, after
		// injected clicks twice landed in the user's own windows) -- so
		// without this, "does this row actually drive the compositor, or does
		// it merely render?" cannot be answered by anything except a human
		// with a mouse. That question is not academic: issues #25 (frame
		// limiter) and #68 (force grab cursor) were both controls that
		// rendered correctly while doing nothing, and both survived review.
		//
		// It writes through Entry::Binding().Set() -- the SAME call a click
		// makes, not a parallel path -- so a value that lands here lands
		// exactly where a click's would. Deliberately NOT a way to reach
		// anything a click cannot: it can only address registered ids, and it
		// refuses a read-only kind rather than pretending to set one.
		ConCommand cc_overlay_e2_set(
			"overlay_e2_set",
			"Set an E2 row or parameter by id: overlay_e2_set <id> <value>. Writes through the same "
			"binding a click writes through, which is what makes a binding verifiable without "
			"pointer input. Values: on/off for a switch, a number otherwise. "
			"Through gamescopectl the id and value must be ONE quoted argument: "
			"gamescopectl overlay_e2_set \"display.fps_limit 60\".",
			SetById );

		// D22. overlay_e2_set could WRITE a binding from a script but nothing
		// could READ one, so "did that click actually move the state?" -- the
		// only question a mouse walkthrough asks -- had no answer a script
		// could check. Every previous verification worked around it by
		// setting a value and looking at a screenshot, which confirms the
		// PAINT and not the binding. This reads through Binding().Get(), the
		// same value the row itself prints.
		ConCommand cc_overlay_e2_get(
			"overlay_e2_get",
			"Print an E2 row or parameter's current value: overlay_e2_get <id>. Reads through the "
			"same binding the row draws from, so it answers \"did that click move the state?\" "
			"rather than \"did something repaint?\". With no id, prints every registered row and "
			"its value.",
			GetById );

		// The settings audit's enumeration half (scripts/settings-audit.sh,
		// 2026-09-07). overlay_e2_get prints an id, a kind and a value --
		// enough to read a row, not enough to PROVE it persists: the audit
		// needs each declaration's config key, its value range and step (to
		// pick a different valid value), its options (to step a Choice), its
		// binding type (to format the value the way SetById parses it) and
		// whether the row is reachable at all. Walking Reg() here rather
		// than keeping a list in the script is the whole point: a row added
		// to any panel is audited on the next run without anyone editing
		// the script, and the script can never drift from the registry.
		//
		// Tab-separated, one row per line, a `#`-prefixed header naming the
		// columns, so the script reads columns by name rather than position.
		// Read-only, never writes anything.
		ConCommand cc_overlay_e2_dump_keys(
			"overlay_e2_dump_keys",
			"Print every registered E2 row and parameter as one tab-separated line: area, id, "
			"parent, kind, config key, resolved key, binding type, range, step, options, default, "
			"availability, disabled reason and current value. Machine-readable; the first line "
			"(`#`) names the columns. This is what scripts/settings-audit.sh enumerates from.",
			DumpKeys );

		ConCommand cc_overlay_e2_select(
			"overlay_e2_select",
			"Select an E2 rail area, and optionally a row inside it: overlay_e2_select <area-id> [row-id]. "
			"With no arguments, lists the registered area and row ids. "
			"Through gamescopectl the two ids must be ONE quoted argument -- gamescopectl collapses "
			"everything after the command name into a single field, which wlserver then re-splits: "
			"gamescopectl overlay_e2_select \"setup.profiles profiles.list\".",
			SelectById );

		// P4. The palette is KEYBOARD-ONLY by design, and this project
		// permanently forbids synthetic input of any kind (D4, after injected
		// events twice landed in the user's own windows). Without a console
		// surface the palette would therefore be the one feature in the
		// product that cannot be verified at all except by a human at a
		// keyboard -- and "it renders but does nothing" is exactly the defect
		// class (#25, #68) this branch keeps finding.
		//
		// It drives the SAME state the keys drive -- there is no parallel
		// path -- and `list` prints the ranked results, so the RANKING is
		// checkable from a script even though the drawing is not.
		ConCommand cc_overlay_e2_palette(
			"overlay_e2_palette",
			"Drive the E2 command palette: overlay_e2_palette <verb> [arg]. "
			"Verbs: open [query] | query <text> | sel <n> | adjust <-1|1> | enter | close | "
			"list | reach. Through gamescopectl the verb and its argument must be ONE quoted "
			"argument: gamescopectl overlay_e2_palette \"open margin\".",
			PaletteCmd );

		// Two things of one id share their clicks and their hover, and only pointing at them showed it.
		// scripts/overlay-ids.py walks every page and search result with this on.
		ConCommand cc_overlay_e2_ids(
			"overlay_e2_ids",
			"Look for controls that share an ImGui id: overlay_e2_ids <on|off|dump|items>. dump prints what "
			"was found since the last one, and a total; items prints everything that can be pressed right "
			"now, tab-separated: the row it belongs to, what it is, its rectangle in pixels, whether a "
			"press does something, whether it is in sight.",
			[]( std::span<std::string_view> args )
			{
				const std::string_view sv = args.size() >= 2 ? args[ 1 ] : "dump";
				if ( sv == "on" || sv == "off" )
				{
					kit::s_bCheckIds = sv == "on";
					kit::s_IdConflicts.clear();
					return;
				}
				if ( sv == "items" )
				{
					for ( const kit::Item &i : kit::Items() )
						console_log.infof( "item\t%s\t%s\t%d\t%d\t%d\t%d\t%d\t%d", i.sOf.empty() ? "-" : i.sOf.c_str(), i.sName.c_str(),
							(int)i.rc.Min.x, (int)i.rc.Min.y, (int)i.rc.Max.x, (int)i.rc.Max.y, i.bLive, i.bSeen );
					console_log.infof( "items end" );
					return;
				}
				for ( const std::string &s : kit::s_IdConflicts )
					console_log.infof( "same id twice: %s", s.c_str() );
				console_log.infof( "%d id conflicts", (int)kit::s_IdConflicts.size() );
				kit::s_IdConflicts.clear();
			} );

		// D18. The shell shipped "inspector ›" with a box in it, in the one
		// region you only see AFTER hiding the Inspector -- a corner nobody
		// visits, which is where a box glyph survives longest. Every string
		// the shell draws is a declaration in one of a dozen area files, so
		// no fixture-based test covers them; this walks the LIVE registry
		// instead, which is the only place all of them exist at once.
		ConCommand cc_overlay_e2_glyphs(
			"overlay_e2_glyphs",
			"Sweep every registered E2 string -- area titles, row and parameter names, help text, "
			"option labels and units -- for characters outside the font atlas's baked range "
			"(U+0020..U+00FF), which render as fallback boxes. Prints one line per offender and a "
			"total; prints nothing but the total when the registry is clean.",
			GlyphSweep );

		ConCommand cc_overlay_e2_key(
			"overlay_e2_key",
			"Send a REAL key event to the overlay: overlay_e2_key <chord> [chord...]. "
			"Chords are like \"ctrl+f\", \"shift+slash\", \"down\". It appends to the overlay's own "
			"input queue -- the same one wlserver_dispatch_key() writes to -- so the key is "
			"processed by the identical path a physical press takes, and it cannot reach any "
			"window, client or seat outside this overlay. Through gamescopectl the chords must be "
			"ONE quoted argument: gamescopectl overlay_e2_key \"tab down enter\".",
			KeyCmd );

		// D22. The pointer half of the same idea, and the reason this branch
		// could ship a mouse UI nobody had ever used a mouse on: D18 built
		// overlay_e2_key, every subsequent binding was verified with it, and
		// the CONTROLS -- which are driven by a pointer, not by a key -- kept
		// being "verified" by console commands that moved their bound state
		// directly. That proves the binding, never the hit box. See PointerCmd.
		ConCommand cc_overlay_e2_pointer(
			"overlay_e2_pointer",
			"Send a REAL pointer event to the overlay: overlay_e2_pointer <verb> [args]. "
			"Verbs: move <x> <y> | down [left|right|middle] | up [...] | click [x y] [button] | "
			"scroll <dx> <dy> | pos. Coordinates are PIXELS on the overlay surface, the same "
			"ones a screenshot shows, with the origin top-left. Like overlay_e2_key it appends "
			"to the overlay's own input queue, so the event takes the identical path a physical "
			"mouse takes and cannot reach any window, client or seat outside this overlay. "
			"Through gamescopectl the verb and its arguments must be ONE quoted argument: "
			"gamescopectl overlay_e2_pointer \"click 640 400\".",
			PointerCmd );

		// D31. The launcher-close flash was a WRONG-SURFACE defect, and the
		// two instruments this shell already had could not see it: a
		// screenshot samples one frame out of the ~12 the 200ms fade runs,
		// and overlay_e2_get reads bound state rather than what painted. This
		// records which branch of Draw() ran, per frame, so "the shell never
		// drew across the close" is a string a script can assert on instead
		// of an eye-witness claim.
		ConCommand cc_overlay_e2_trace(
			"overlay_e2_trace",
			"Record which E2 surface drew on each frame: overlay_e2_trace <on|off|clear|dump>. "
			"One character per frame -- 'L' the standalone launcher, 'S' the full shell, '.' the "
			"layer still drawing (fading) with neither surface painted. "
			"Off by default and free while off. Through gamescopectl the verb is one argument: "
			"gamescopectl overlay_e2_trace on.",
			DrawTraceCmd );


		// =================================================================
		//  D18: real key events, from a script
		// =================================================================
		// P4 had to report that NO REAL KEYPRESS WAS EVER SENT -- every
		// binding it added was verified by unit test and by console
		// equivalents that moved the same variables, never by a key. That is
		// a large gap for a shell whose headline feature is being
		// keyboard-driven, and it is the reason the three holes this commit
		// closes went unnoticed: the console commands drove the STATE, so
		// state-driving worked, and nobody had a way to press Tab.
		//
		// WHY THIS IS NOT THE BANNED THING. D4 forbids synthetic input
		// because injected events twice escaped into the user's own windows
		// -- ydotool and friends drive the whole seat, and anything focused
		// receives them. This drives NOTHING outside gamescope: it appends to
		// s_InputQueue, the overlay's own producer/consumer queue, which is
		// read by DrainInputQueue() on the steamcompmgr thread and fed to the
		// overlay's ImGui context and nowhere else. No compositor seat, no
		// wl_keyboard, no other client, no other window -- the events cannot
		// leave the overlay even in principle, because nothing else reads
		// that queue.
		//
		// It is also the SAME path a physical key takes, which is the whole
		// point: wlserver_dispatch_key() calls SettingsOverlay_QueueKeyEvent()
		// and so does this, with the same arguments. There is no parallel
		// input path to keep in step -- a key sent here is processed by
		// HandleKeyEvent(), mapped by ImGuiKeyForKeycode(), and delivered
		// through io.AddKeyEvent() exactly as the keyboard's would be, so a
		// binding verified this way is verified through its real mechanism.
		struct KeyName
		{
			const char *pszName;
			uint32_t    uCode;
			const char *pszText;   // the UTF-8 a real xkb lookup would yield, or null
		};

		// SPEC §8.2's table is the scope: the keys the shell actually binds,
		// plus the letters the palette's query line needs. Not a general
		// keyboard -- a general one would be a seat, which is the thing this
		// is careful not to be.
		constexpr KeyName kKeyNames[] = {
			{ "up",        KEY_UP,        nullptr },
			{ "down",      KEY_DOWN,      nullptr },
			{ "left",      KEY_LEFT,      nullptr },
			{ "right",     KEY_RIGHT,     nullptr },
			{ "enter",     KEY_ENTER,     nullptr },
			{ "space",     KEY_SPACE,     " "     },
			{ "esc",       KEY_ESC,       nullptr },
			{ "escape",    KEY_ESC,       nullptr },
			{ "tab",       KEY_TAB,       nullptr },
			{ "backspace", KEY_BACKSPACE, nullptr },
			{ "slash",     KEY_SLASH,     "/"     },
			{ "question",  KEY_SLASH,     "?"     },   // shift+slash on most layouts
		};

		bool LookupKey( const std::string &sName, uint32_t *puCode, const char **ppszText )
		{
			for ( const KeyName &k : kKeyNames )
			{
				if ( sName == k.pszName )
				{
					*puCode = k.uCode;
					*ppszText = k.pszText;
					return true;
				}
			}
			// A single letter or digit, which is what the palette's query
			// needs. KEY_A..KEY_Z are not contiguous in the Linux table, so
			// this is a lookup rather than arithmetic.
			if ( sName.size() == 1 )
			{
				static constexpr uint32_t kLetters[] = {
					KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I,
					KEY_J, KEY_K, KEY_L, KEY_M, KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R,
					KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z };
				static constexpr uint32_t kDigits[] = {
					KEY_0, KEY_1, KEY_2, KEY_3, KEY_4,
					KEY_5, KEY_6, KEY_7, KEY_8, KEY_9 };

				const char c = sName[ 0 ];
				if ( c >= 'a' && c <= 'z' ) { *puCode = kLetters[ c - 'a' ]; *ppszText = nullptr; return true; }
				if ( c >= '0' && c <= '9' ) { *puCode = kDigits[ c - '0' ];  *ppszText = nullptr; return true; }
			}
			return false;
		}

		void KeyCmd( std::span<std::string_view> args )
		{
			if ( args.size() < 2 )
			{
				console_log.infof( "overlay_e2_key <chord> [chord...]  e.g. \"ctrl+f\", \"down down enter\"" );
				console_log.infof( "  modifiers: ctrl shift alt   keys: a-z 0-9 up down left right" );
				console_log.infof( "             enter space esc tab backspace slash question" );
				return;
			}

			// gamescopectl collapses everything after the command name into
			// one field, which wlserver re-splits -- the same convention
			// overlay_e2_select and overlay_e2_palette already document. So
			// every argument is treated as a chord and they run in order.
			for ( size_t nArg = 1; nArg < args.size(); ++nArg )
			{
				std::string sChord( args[ nArg ] );
				std::transform( sChord.begin(), sChord.end(), sChord.begin(),
					[]( unsigned char c ) { return (char)std::tolower( c ); } );

				bool bCtrl = false, bShift = false, bAlt = false;
				std::string sKey;

				size_t nPos = 0;
				while ( nPos <= sChord.size() )
				{
					const size_t nPlus = sChord.find( '+', nPos );
					const std::string sPart = sChord.substr( nPos,
						nPlus == std::string::npos ? std::string::npos : nPlus - nPos );

					if      ( sPart == "ctrl"  || sPart == "control" ) bCtrl  = true;
					else if ( sPart == "shift" )                       bShift = true;
					else if ( sPart == "alt" )                         bAlt   = true;
					else if ( !sPart.empty() )                         sKey   = sPart;

					if ( nPlus == std::string::npos )
						break;
					nPos = nPlus + 1;
				}

				uint32_t uCode = 0;
				const char *pszText = nullptr;
				if ( !LookupKey( sKey, &uCode, &pszText ) )
				{
					console_log.errorf( "overlay_e2_key: unknown key \"%s\"", sKey.c_str() );
					return;
				}

				// Modifiers down, key down, key up, modifiers up -- the exact
				// order and the exact events a real keyboard produces, which
				// is what makes the chord's Ctrl actually held at the moment
				// the key arrives.
				if ( bCtrl )  SettingsOverlay_QueueKeyEvent( KEY_LEFTCTRL,  true );
				if ( bShift ) SettingsOverlay_QueueKeyEvent( KEY_LEFTSHIFT, true );
				if ( bAlt )   SettingsOverlay_QueueKeyEvent( KEY_LEFTALT,   true );

				// Text accompanies a press only when no Ctrl/Alt is held --
				// which is what xkb_state_key_get_utf8() yields on the real
				// path, where a modified key produces a control character
				// that wlserver_dispatch_key() already declines to forward.
				std::string sText;
				if ( pszText && !bCtrl && !bAlt )
					sText = pszText;
				else if ( !bCtrl && !bAlt && sKey.size() == 1 &&
				          ( ( sKey[ 0 ] >= 'a' && sKey[ 0 ] <= 'z' ) ||
				            ( sKey[ 0 ] >= '0' && sKey[ 0 ] <= '9' ) ) )
					sText = bShift ? std::string( 1, (char)std::toupper( sKey[ 0 ] ) ) : sKey;

				SettingsOverlay_QueueKeyEvent( uCode, true, sText );
				SettingsOverlay_QueueKeyEvent( uCode, false );

				if ( bAlt )   SettingsOverlay_QueueKeyEvent( KEY_LEFTALT,   false );
				if ( bShift ) SettingsOverlay_QueueKeyEvent( KEY_LEFTSHIFT, false );
				if ( bCtrl )  SettingsOverlay_QueueKeyEvent( KEY_LEFTCTRL,  false );
			}
		}

		// D22's read half. See cc_overlay_e2_get.
		void GetById( std::span<std::string_view> args )
		{
			const auto PrintOne = [ & ]( const std::string &sId, Kind eKind )
			{
				const std::string sValue = PaletteValueText( sId );
				console_log.infof( "%-40s %-10s %s", sId.c_str(), KindName( eKind ),
					sValue.empty() ? "-" : sValue.c_str() );
			};

			if ( args.size() >= 2 )
			{
				const std::string sId( args[ 1 ] );
				if ( const Entry *pE = Reg().FindEntry( sId ) )
					PrintOne( sId, pE->GetKind() );
				else if ( const Parameter *pP = Reg().FindParam( sId ) )
					PrintOne( sId, pP->GetKind() );
				else
					console_log.errorf( "overlay_e2_get: no such id \"%s\"", sId.c_str() );
				return;
			}

			// No id: the whole registry, rows and their parameters, in rail
			// order -- the same walk cc_overlay_e2_glyphs does, for the same
			// reason (these only ever coexist in the live registry).
			for ( size_t a = 0; a < Reg().AreaCount(); ++a )
			{
				const Area &area = Reg().AreaAt( a );
				for ( size_t e = 0; e < area.EntryCount(); ++e )
				{
					const Entry &entry = area.EntryAt( e );
					PrintOne( entry.Id(), entry.GetKind() );
					for ( size_t p = 0; p < entry.ParamCount(); ++p )
						PrintOne( entry.ParamAt( p ).Id(), entry.ParamAt( p ).GetKind() );
				}
			}
		}

		// See cc_overlay_e2_dump_keys. One line per Entry and per Param, in
		// registration order (the same walk GetById makes), tab-separated.
		void DumpKeys( std::span<std::string_view> )
		{
			const auto TypeName = []( const Value &v ) -> const char *
			{
				if ( std::holds_alternative<bool>( v ) )        return "bool";
				if ( std::holds_alternative<int>( v ) )         return "int";
				if ( std::holds_alternative<float>( v ) )       return "float";
				if ( std::holds_alternative<std::string>( v ) ) return "string";
				return "none";
			};
			const auto CompositeName = []( CompositeKind e ) -> const char *
			{
				switch ( e )
				{
					case CompositeKind::Anchor: return "anchor";
					case CompositeKind::Hue:    return "hue";
					case CompositeKind::Strip:  return "strip";
					case CompositeKind::Graph:  return "graph";
					case CompositeKind::Color:  return "color";
					case CompositeKind::List:   return "list";
				}
				return "unknown";
			};
			// A cell must never contain the separator or a line break, or
			// the script would read the wrong column for every cell after.
			const auto Cell = []( std::string s ) -> std::string
			{
				if ( s.empty() )
					return "-";
				for ( char &c : s )
					if ( c == '\t' || c == '\n' || c == '\r' )
						c = ' ';
				return s;
			};
			const auto Num = []( float f ) -> std::string
			{
				char sz[ 32 ];
				snprintf( sz, sizeof( sz ), "%g", (double)f );
				return sz;
			};
			const auto OptionText = []( const std::vector<Option> &opts ) -> std::string
			{
				std::string s;
				for ( const Option &o : opts )
				{
					if ( !s.empty() )
						s += "|";
					s += std::to_string( o.nValue ) + "=" + ( o.pszLabel ? o.pszLabel : "" );
				}
				return s;
			};
			const auto DefaultText = []( const auto &d ) -> std::string
			{
				return d.HasDefault() ? ValueToString( d.DefaultValue() ) : std::string();
			};

			console_log.infof( "%s", "#area\tid\tparent\tkind\tcomposite\tdeclared_key\tresolved_key"
				"\tsettings_key\ttype_a\ttype_b\tlo\thi\tstep\tunit\toptions\tdefault\tdefault_b"
				"\tarea_available\tdisabled_reason\treadonly\tbound\tvalue" );

			size_t nEntries = 0, nParams = 0;
			// Generic over Entry and Parameter: both expose the accessors
			// the columns need (Registry.h, "P3 read side"), and the few
			// that only an Entry has are guarded by `if constexpr`.
			const auto Line = [ & ]( const Area &area, const std::string &sParent, const auto &d )
			{
				using TDecl = std::decay_t<decltype( d )>;
				constexpr bool bEntry = std::is_same_v<TDecl, Entry>;

				const Value vA = d.Binding().IsBound() ? d.Binding().Get() : Value{};
				std::string sComposite, sTypeB, sDefaultB, sReadOnly = "no";
				if constexpr ( bEntry )
				{
					if ( d.GetKind() == Kind::Composite )
					{
						sComposite = CompositeName( d.GetCompositeKind() );
						if ( d.BindingB().IsBound() )
						{
							sTypeB = TypeName( d.BindingB().Get() );
							sDefaultB = ValueToString( d.DefaultValueB() );
						}
					}
					sReadOnly = d.ReadOnly() ? "yes" : "no";
				}
				else
				{
					sReadOnly = IsReadOnly( d.GetKind() ) ? "yes" : "no";
				}

				const std::string sResolved = Registry::KeyOf( d );
				const std::string sDisabled = d.DisabledReason();

				std::string sLine;
				sLine += Cell( area.Id() ) + "\t";
				sLine += Cell( d.Id() ) + "\t";
				sLine += Cell( sParent ) + "\t";
				sLine += Cell( KindName( d.GetKind() ) ) + "\t";
				sLine += Cell( sComposite ) + "\t";
				sLine += Cell( d.ConfigKey() ) + "\t";
				sLine += Cell( sResolved ) + "\t";
				sLine += ( config::IsSettingsKey( sResolved ) ? "yes" : "no" ) + std::string( "\t" );
				sLine += Cell( TypeName( vA ) ) + "\t";
				sLine += Cell( sTypeB ) + "\t";
				sLine += Cell( d.HasRange() ? Num( d.Lo() ) : "" ) + "\t";
				sLine += Cell( d.HasRange() ? Num( d.Hi() ) : "" ) + "\t";
				sLine += Cell( d.StepSize() > 0.0f ? Num( d.StepSize() ) : "" ) + "\t";
				sLine += Cell( d.Unit() ) + "\t";
				sLine += Cell( OptionText( d.Options() ) ) + "\t";
				sLine += Cell( DefaultText( d ) ) + "\t";
				sLine += Cell( sDefaultB ) + "\t";
				sLine += ( area.Available() ? "yes" : "no" ) + std::string( "\t" );
				sLine += Cell( sDisabled ) + "\t";
				sLine += sReadOnly + "\t";
				sLine += ( d.Binding().IsBound() ? "yes" : "no" ) + std::string( "\t" );
				sLine += Cell( PaletteValueText( d.Id() ) );
				console_log.infof( "%s", sLine.c_str() );
			};

			for ( size_t a = 0; a < Reg().AreaCount(); ++a )
			{
				const Area &area = Reg().AreaAt( a );
				for ( size_t e = 0; e < area.EntryCount(); ++e )
				{
					const Entry &entry = area.EntryAt( e );
					Line( area, std::string(), entry );
					nEntries++;
					for ( size_t p = 0; p < entry.ParamCount(); ++p )
					{
						Line( area, entry.Id(), entry.ParamAt( p ) );
						nParams++;
					}
				}
			}
			console_log.infof( "#end\t%zu areas\t%zu entries\t%zu params",
				Reg().AreaCount(), nEntries, nParams );
			for ( const std::string &s : DescribePages( Reg() ) )
				console_log.infof( "%s", s.c_str() );
		}

		// =================================================================
		//  D22: real pointer events, from a script
		// =================================================================
		// WHY THIS IS NOT THE BANNED THING, restated for the pointer because
		// the pointer is the half that actually caused the ban. D4 forbids
		// synthetic input because injected ydotool CLICKS twice escaped into
		// the user's own windows -- ydotool drives the whole seat, so a click
		// lands wherever the seat's focus happens to be, which is exactly the
		// accident that happened. This cannot do that, and not as a matter of
		// care: it appends to s_InputQueue, the overlay's own producer/
		// consumer queue, which DrainInputQueue() reads on the steamcompmgr
		// thread and feeds to the overlay's ImGui context and nowhere else.
		// There is no seat, no wl_pointer, no other client and no other
		// window on the far side of that queue -- an event put in here can
		// only ever arrive at this overlay, because nothing else reads it.
		// The ydotool hazard is absent structurally, not by convention.
		//
		// It is also the SAME path a physical mouse takes:
		// wlserver_mousemotion()/wlserver_mousebutton()/wlserver_mousewheel()
		// call SettingsOverlay_QueueMouseMotionAbsolute()/QueueMouseButton()/
		// QueueMouseWheel(), and so does this, with the same arguments. So a
		// hit box verified this way is verified through its real mechanism --
		// which is the whole point, because the defect this branch keeps
		// shipping is a control that DRAWS in one rect and HIT-TESTS in
		// another, and no console command that pokes the bound value can see
		// that. Only a click at a coordinate can.
		//
		// Coordinates are surface PIXELS, not the normalized 0..1 the queue
		// carries, because the thing a person has in hand when writing a test
		// is a screenshot. The conversion is done here, against the live
		// surface size, so the caller never has to know the texture size and
		// a test written at one resolution does not silently aim elsewhere at
		// another.
		uint32_t LinuxButtonFromName( const std::string &sName )
		{
			if ( sName.empty() || sName == "left"   || sName == "l" ) return BTN_LEFT;
			if ( sName == "right"  || sName == "r" )                  return BTN_RIGHT;
			if ( sName == "middle" || sName == "m" )                  return BTN_MIDDLE;
			return 0;
		}

		// Pixels -> the normalized coordinate the queue carries. Returns
		// false when the overlay has never been opened (no surface yet), so
		// the caller can say that rather than aiming at a zero-sized surface.
		bool QueuePointerMovePx( double flPxX, double flPxY )
		{
			uint32_t uWidth = 0, uHeight = 0;
			if ( !SettingsOverlay_GetSurfaceSize( &uWidth, &uHeight ) || uWidth == 0 || uHeight == 0 )
				return false;

			SettingsOverlay_QueueMouseMotionAbsolute( flPxX / (double)uWidth, flPxY / (double)uHeight );
			return true;
		}

		void PointerCmd( std::span<std::string_view> args )
		{
			if ( args.size() < 2 )
			{
				console_log.infof( "overlay_e2_pointer <verb> [args]" );
				console_log.infof( "  move <x> <y>              move the cursor to a surface pixel" );
				console_log.infof( "  down|up [left|right|mid]  press / release a button where it is" );
				console_log.infof( "  click [x y] [button]      move (if given), press, release" );
				console_log.infof( "  scroll <dx> <dy>          wheel, in wlserver_mousewheel units" );
				console_log.infof( "  pos                       print the cursor and the surface size" );
				return;
			}

			std::string sVerb( args[ 1 ] );
			std::transform( sVerb.begin(), sVerb.end(), sVerb.begin(),
				[]( unsigned char c ) { return (char)std::tolower( c ); } );

			const auto Number = [ & ]( size_t n, double *pOut ) -> bool
			{
				if ( n >= args.size() )
					return false;
				// strtod, not stod: gamescope builds with exceptions off, so
				// the throwing parse is not available here.
				const std::string s( args[ n ] );
				char *pszEnd = nullptr;
				const double flValue = std::strtod( s.c_str(), &pszEnd );
				if ( pszEnd == s.c_str() || !std::isfinite( flValue ) )
					return false;
				*pOut = flValue;
				return true;
			};

			if ( sVerb == "pos" )
			{
				uint32_t uWidth = 0, uHeight = 0;
				if ( !SettingsOverlay_GetSurfaceSize( &uWidth, &uHeight ) )
				{
					console_log.infof( "overlay_e2_pointer: no surface yet -- open the overlay first" );
					return;
				}
				double flX = 0.0, flY = 0.0;
				if ( SettingsOverlay_GetCursorPosition( &flX, &flY ) )
					console_log.infof( "cursor %.1f,%.1f  surface %ux%u", flX, flY, uWidth, uHeight );
				else
					console_log.infof( "cursor <unset>  surface %ux%u", uWidth, uHeight );
				return;
			}

			if ( sVerb == "move" )
			{
				double flX = 0.0, flY = 0.0;
				if ( !Number( 2, &flX ) || !Number( 3, &flY ) )
				{
					console_log.errorf( "overlay_e2_pointer move <x> <y>" );
					return;
				}
				if ( !QueuePointerMovePx( flX, flY ) )
					console_log.errorf( "overlay_e2_pointer: no surface yet -- open the overlay first" );
				return;
			}

			if ( sVerb == "scroll" )
			{
				double flX = 0.0, flY = 0.0;
				if ( !Number( 2, &flX ) || !Number( 3, &flY ) )
				{
					console_log.errorf( "overlay_e2_pointer scroll <dx> <dy>" );
					return;
				}
				SettingsOverlay_QueueMouseWheel( flX, flY );
				return;
			}

			if ( sVerb == "down" || sVerb == "up" )
			{
				const uint32_t uButton = LinuxButtonFromName(
					args.size() > 2 ? std::string( args[ 2 ] ) : std::string() );
				if ( uButton == 0 )
				{
					console_log.errorf( "overlay_e2_pointer: unknown button" );
					return;
				}
				SettingsOverlay_QueueMouseButton( uButton, sVerb == "down" );
				return;
			}

			if ( sVerb == "click" )
			{
				// "click 640 400 right" and "click" and "click right" all
				// parse: the coordinate pair is optional, and what follows it
				// (or stands alone) is the button.
				size_t nButtonArg = 2;
				double flX = 0.0, flY = 0.0;
				if ( Number( 2, &flX ) && Number( 3, &flY ) )
				{
					if ( !QueuePointerMovePx( flX, flY ) )
					{
						console_log.errorf( "overlay_e2_pointer: no surface yet -- open the overlay first" );
						return;
					}
					nButtonArg = 4;
				}

				const uint32_t uButton = LinuxButtonFromName(
					args.size() > nButtonArg ? std::string( args[ nButtonArg ] ) : std::string() );
				if ( uButton == 0 )
				{
					console_log.errorf( "overlay_e2_pointer: unknown button" );
					return;
				}

				// Press and release, in that order and in one batch -- which
				// is what a real click is, and which ImGui's own input-event
				// trickling is built to spread across two frames (see
				// UpdateInputEvents(): a second transition on the same button
				// stops the queue and defers to the next NewFrame()). The
				// press therefore lands on one drawn frame and the release on
				// the next, so a Button that fires on release fires exactly
				// once. Doing it as two console commands instead would leave
				// the split to IPC timing, which is not a guarantee.
				SettingsOverlay_QueueMouseButton( uButton, true );
				SettingsOverlay_QueueMouseButton( uButton, false );
				return;
			}

			console_log.errorf( "overlay_e2_pointer: unknown verb \"%s\"", sVerb.c_str() );
		}

		// D18's live sweep. See cc_overlay_e2_glyphs for why this walks the
		// registry rather than being a unit test: the strings it checks are
		// declared across a dozen area files and only ever coexist here.
		void GlyphSweep( std::span<std::string_view> args )
		{
			(void)args;
			int nBad = 0;

			// One checker, called on every string, so a new text-bearing
			// field cannot be half-covered: it is either passed to this or it
			// is not swept at all, and "not swept at all" is visible here.
			const auto Check = [ & ]( const char *pszWhere, const char *pszWhat,
			                          const std::string &s ) {
				const uint32_t cp = fonts::FirstUnbakedCodepoint( s.c_str() );
				if ( cp == 0 )
					return;
				nBad++;
				console_log.errorf( "  U+%04X in %s %s: \"%s\"",
					cp, pszWhere, pszWhat, s.c_str() );
			};

			for ( size_t a = 0; a < Reg().AreaCount(); ++a )
			{
				const Area &area = Reg().AreaAt( a );
				Check( area.Id().c_str(), "title", area.Title() );

				for ( size_t i = 0; i < area.EntryCount(); ++i )
				{
					const Entry &e = area.EntryAt( i );
					Check( e.Id().c_str(), "title", e.Title() );
					Check( e.Id().c_str(), "help",  e.HelpText() );
					Check( e.Id().c_str(), "unit",  e.Unit() );
					for ( const Option &o : e.Options() )
						Check( e.Id().c_str(), "option", o.pszLabel ? o.pszLabel : "" );

					for ( size_t p = 0; p < e.ParamCount(); ++p )
					{
						const Parameter &pa = e.ParamAt( p );
						Check( pa.Id().c_str(), "param title", pa.Title() );
						Check( pa.Id().c_str(), "param help",  pa.HelpText() );
						Check( pa.Id().c_str(), "param unit",  pa.Unit() );
						for ( const Option &o : pa.Options() )
							Check( pa.Id().c_str(), "param option", o.pszLabel ? o.pszLabel : "" );
					}
				}
			}

			if ( nBad == 0 )
				console_log.infof( "E2 glyphs: registry clean -- every string inside U+%04X..U+%04X",
					fonts::kBakedFirst, fonts::kBakedLast );
			else
				console_log.errorf( "E2 glyphs: %d string(s) would draw a fallback box", nBad );
		}

		void SelectById( std::span<std::string_view> args )
		{
			force_repaint();   // over a game that stands still nothing else asks for the new page
			if ( args.size() < 2 )
			{
				// The listing's first line is the CURRENT selection, so a
				// script can ask "what is selected right now?" -- the one
				// question "editing a row selects it" is actually about, and
				// the one thing this shell had no console readback for. Every
				// earlier verification of selection had to read a screenshot,
				// which is why the 2026-09-06 pass could only check one atom.
				const Entry *pSel = SelectedEntry();
				console_log.infof( "E2 selection: area=%s row=%s region=%s",
					s_sSelectedArea.empty() ? "(none)" : s_sSelectedArea.c_str(),
					pSel ? pSel->Id().c_str() : "(none)",
					s_eFocusRegion == Region::Sheet ? "sheet"
						: s_eFocusRegion == Region::Inspector ? "inspector" : "rail" );
				console_log.infof( "E2 areas:" );
				for ( size_t i = 0; i < Reg().AreaCount(); ++i )
				{
					const Area &a = Reg().AreaAt( i );
					console_log.infof( "  %-20s %s", a.Id().c_str(), a.Title().c_str() );
					for ( size_t j = 0; j < a.EntryCount(); ++j )
						console_log.infof( "      %s", a.EntryAt( j ).Id().c_str() );
				}
				return;
			}

			const std::string sArea( args[ 1 ] );
			if ( !Reg().FindArea( sArea ) )
			{
				console_log.errorf( "no such E2 area: %s", sArea.c_str() );
				return;
			}
			SetSelectedArea( sArea );

			// Through Select(), never around it. This used to assign
			// s_sSelectedEntry/s_eMode by hand -- a second selection path,
			// which then skipped the Inspector focus reset, the explain-page
			// close and (since it was added) the destructive-action disarm.
			// A console selection has to leave exactly the state a click
			// leaves, or every keyboard test driven from here is testing a
			// state the product never actually reaches.
			Select( nullptr );

			if ( args.size() >= 3 )
			{
				const std::string sRow( args[ 2 ] );
				const Entry *pEntry = Reg().FindEntry( sRow );
				if ( !pEntry )
				{
					console_log.errorf( "no such E2 row: %s", sRow.c_str() );
					return;
				}
				Select( pEntry );
			}
		}

		// See cc_overlay_e2_set's comment for why this exists. Writes through
		// the binding, never around it.
		void SetById( std::span<std::string_view> args )
		{
			force_repaint();
			if ( args.size() < 3 )
			{
				console_log.errorf( "usage: overlay_e2_set <id> <value>" );
				return;
			}

			const std::string sId( args[ 1 ] );
			const std::string sVal( args[ 2 ] );

			// A Param is addressable by the id the Prefix Law synthesised,
			// exactly as the palette addresses it -- so a parameter is as
			// verifiable as a row, which is the point.
			const Entry     *pEntry = Reg().FindEntry( sId );
			const Parameter *pParam = pEntry ? nullptr : Reg().FindParam( sId );
			if ( !pEntry && !pParam )
			{
				console_log.errorf( "no such E2 id: %s", sId.c_str() );
				return;
			}

			const Kind    eKind = pEntry ? pEntry->GetKind() : pParam->GetKind();
			const AnyBind &bind = pEntry ? pEntry->Binding() : pParam->Binding();

			if ( IsReadOnly( eKind ) || !bind.IsBound() )
			{
				console_log.errorf( "'%s' is a %s -- there is nothing to set",
					sId.c_str(), KindName( eKind ) );
				return;
			}

			// superdoc/features/launch-option-lock.md. Refuses ONLY the
			// launch-option lock, not every DisabledUnless() reason a row
			// might have (SharpnessApplies, ResolutionIsCustom, HdrOn, ...)
			// -- scripts/settings_audit.py and effects-regression.sh both
			// drive rows through this exact command with a "flip the gate,
			// then set the row" sequence that depends on a merely-gated row
			// staying writable here even while its gate reads false at the
			// moment of the call (audited, not merely assumed: both scripts
			// write a gate id immediately before the row id, relying on
			// this). A launch-option lock is different in kind -- nothing
			// this process does can turn it back off during the session, so
			// there is no "flip the gate first" available at all, and
			// refusing it here is what actually keeps the CLI value
			// meaningful against a stray `overlay_e2_set` the way it
			// already is against a profile switch (ritz_apply_config_live()).
			if ( pEntry && pEntry->IsLaunchLocked() )
			{
				console_log.errorf( "'%s' is locked by a launch option: %s",
					sId.c_str(), pEntry->DisabledReason().c_str() );
				return;
			}

			// The TYPE comes from what the binding currently holds, never from
			// the string's shape. Set() ignores a variant of the wrong
			// alternative, so guessing here would fail silently -- the one
			// failure mode this command exists to expose.
			const Value vNow = bind.Get();
			if ( std::holds_alternative<bool>( vNow ) )
			{
				const bool b = ( sVal == "1" || sVal == "on" || sVal == "true" );
				bind.Set( Value{ b } );
			}
			else if ( const bool bInt = std::holds_alternative<int>( vNow ); bInt || std::holds_alternative<float>( vNow ) )
			{
				// Only a slider's and a stepper's Range() is a limit on what may
				// be stored; a range elsewhere is not one.
				const bool bRanged = ( eKind == Kind::Slider || eKind == Kind::Stepper )
					&& ( pEntry ? pEntry->HasRange() : pParam->HasRange() );
				char *pszEnd = nullptr;
				const double flTyped = strtod( sVal.c_str(), &pszEnd );
				const std::optional<Value> v = pszEnd == sVal.c_str() ? std::nullopt : NumberFromConsole( flTyped, bInt, bRanged,
					pEntry ? pEntry->Lo() : pParam->Lo(), pEntry ? pEntry->Hi() : pParam->Hi() );
				if ( !v )
				{
					console_log.errorf( "'%s' is not a number '%s' can hold", sVal.c_str(), sId.c_str() );
					return;
				}
				bind.Set( *v );
			}
			else
			{
				bind.Set( Value{ sVal } );
			}

			// Read back rather than echo the request: what the binding
			// actually holds afterwards is the answer, and a setter that
			// clamped (SetFpsLimit does) should be seen to have clamped.
			console_log.infof( "%s = %s", sId.c_str(), ValueToString( bind.Get() ).c_str() );
		}

		// See cc_overlay_e2_palette. Every verb below moves the SAME three
		// variables the keyboard moves; none of them is a second code path.
		void PaletteCmd( std::span<std::string_view> args )
		{
			force_repaint();
			const std::string sVerb = args.size() >= 2 ? std::string( args[ 1 ] ) : "list";
			const std::string sArg  = args.size() >= 3 ? std::string( args[ 2 ] ) : "";

			if ( sVerb == "close" )
			{
				s_bPaletteOpen = false;
				console_log.infof( "palette closed" );
				return;
			}

			if ( sVerb == "reach" )
			{
				// Direction B's discoverability gate, reported over the LIVE
				// registry rather than a fixture. See AUTONOMOUS-DECISIONS
				// D16 for why this reports instead of aborting the build.
				std::string sWorst;
				const int nWorst = WorstCharsToReach( Reg(), 8, &sWorst );
				console_log.infof( "worst chars-to-reach (top 8): %d  (%s)",
					nWorst, sWorst.empty() ? "-" : sWorst.c_str() );
				return;
			}

			if ( sVerb == "open" )
			{
				s_bPaletteOpen = true;
				s_sPaletteQuery = sArg;
				s_nPaletteSel = 0;
			}
			else if ( sVerb == "query" )
			{
				s_bPaletteOpen = true;
				s_sPaletteQuery = sArg;
				s_nPaletteSel = 0;
			}
			else if ( sVerb == "sel" )
			{
				s_nPaletteSel = (int)strtol( sArg.c_str(), nullptr, 10 );
			}
			else if ( sVerb == "adjust" || sVerb == "enter" )
			{
				const std::vector<PaletteItem> items = Build( Reg(), s_sPaletteQuery );
				if ( items.empty() )
				{
					console_log.errorf( "palette: nothing matches '%s'", s_sPaletteQuery.c_str() );
					return;
				}
				const int nSel = std::clamp( s_nPaletteSel, 0, (int)items.size() - 1 );
				const std::string sId = items[ (size_t)nSel ].sId;

				if ( sVerb == "enter" )
				{
					PaletteJump( sId );
					console_log.infof( "palette: jumped to %s", sId.c_str() );
					return;
				}

				const int nDir = sArg.empty() ? 1 : (int)strtol( sArg.c_str(), nullptr, 10 );
				bool bOk = false;
				if ( const Entry *pE = Reg().FindEntry( sId ) )
					bOk = AdjustValue( Adjustable::Of( *pE ), nDir < 0 ? -1 : 1, false );
				else if ( const Parameter *pP = Reg().FindParam( sId ) )
					bOk = AdjustValue( Adjustable::Of( *pP ), nDir < 0 ? -1 : 1, false );

				// Read back, same contract as overlay_e2_set: what the
				// binding holds afterwards is the answer.
				console_log.infof( "palette: %s %s -> %s", sId.c_str(),
					bOk ? "adjusted" : "unchanged", PaletteValueText( sId ).c_str() );
				return;
			}
			else if ( sVerb != "list" )
			{
				console_log.errorf( "palette: unknown verb '%s'", sVerb.c_str() );
				return;
			}

			const std::vector<PaletteItem> items = Build( Reg(), s_sPaletteQuery );
			console_log.infof( "palette: query '%s' -> %zu results (sel %d)",
				s_sPaletteQuery.c_str(), items.size(), s_nPaletteSel );
			for ( size_t i = 0; i < items.size() && i < 12; i++ )
			{
				const PaletteItem &it = items[ i ];
				console_log.infof( "  %s%2zu  %-38s %-30s %s%s",
					(int)i == s_nPaletteSel ? "> " : "  ", i,
					it.sPath.c_str(), it.sLabel.c_str(),
					PaletteValueText( it.sId ).c_str(),
					it.bParam ? "  [param]" : "" );
			}
		}
	}
}
