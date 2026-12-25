// The E2 shell. See Shell.h for what this replaces and why.
//
// ---------------------------------------------------------------------------
// HOW THE THREE-REGION SPLIT IS BUILT, AND WHY THIS WAY
// ---------------------------------------------------------------------------
// Dear ImGui here is 1.92.9b, stock, NON-DOCKING branch -- so there is no
// dock-space, no splitter and no host-window machinery to lean on. The split
// is therefore made by hand, and made in the one way that keeps it from ever
// becoming a window-management problem again:
//
//   * ONE top-level ImGui window -- the slab. NoMove, NoResize, NoCollapse,
//     NoSavedSettings, NoBringToFrontOnFocus, no title bar. It is placed by
//     SetNextWindowPos/Size every frame from Layout.h's arithmetic, so its
//     position is a pure function of the surface size and display_scale and
//     there is no state anywhere that a user could drag out of alignment.
//   * THE REGIONS ARE CHILD WINDOWS INSIDE IT, at rects Layout.h computes.
//     A child window gives clipping and independent scrolling, which is all
//     the split actually needs; it gives no drag, no resize and no z-order,
//     which is all the split must never acquire.
//
// The reason to hand-roll rather than reach for splitters is not that the
// docking branch is unavailable -- it is that a splitter is a stored, mutable,
// per-user geometry, i.e. exactly the category of state whose bug history
// motivated this whole redesign. Region widths here come from SPEC §8.3's
// ladder and from nothing else. There is no persisted layout to corrupt,
// migrate or reset.
//
// The one piece of layout state the user does own is the Inspector's HOST
// (column / drawer / hidden, Ctrl+I). It is a single enum, it is not a
// geometry, and the ladder may override it downward -- see Layout.cpp.
//
#include "Shell.h"

#include "Band.h"
#include "Colors.h"
#include "CommandPalette.h"
#include "Controls.h"
#include "Layout.h"
#include "Lane.h"
#include "Peek.h"
#include "Registry.h"
#include "Row.h"
#include "Tokens.h"

#include "Overlay/Fonts.h"
#include "Overlay/Palette.h"
#include "Overlay/PanelAudio.h"
#include "Audio/Volume.h"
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

#include "Config/ConfigManager.h"   // IsSettingsKey(), for overlay_e2_dump_keys
#include "Overlay/Pictures.h"   // the rows' pictures

#include "convar.h"

// I5 (2026-09-27): force_repaint(), for the rail accordion's own animation
// -- see DrawRail()'s own comment on why an in-flight animation has to ask
// for its own next frame. The same header every other Overlay/*.cpp file
// that calls force_repaint() already includes (PanelConfig.cpp, Zoom.cpp,
// Crosshair.cpp, ...); this is that pattern's first use inside Shell.cpp
// itself.
#include "steamcompmgr.hpp"

// D18: overlay_e2_key pushes onto the overlay's OWN input queue, which is
// what makes a real key event reachable from a script. See cc_overlay_e2_key.
#include "SettingsOverlay.h"
#include "Keybinds.h"   // Entry::Chord()'s capture state, and the Keybinds area

#include "imgui.h"
#include "imgui_internal.h"

#include <linux/input-event-codes.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <mutex>
#include <string>
#include <type_traits>

namespace gamescope::ui::shell
{
	namespace
	{
		// =================================================================
		//  The gate
		// =================================================================
		// Spelled with an underscore, not the dot the design docs use for
		// it ("overlay.e2"), because every one of gamescope's ~200 ConVars
		// is snake_case and a lone dotted name would be the only one. The
		// concept is unchanged; see AUTONOMOUS-DECISIONS.md D12.
		//
		// =================================================================
		//  Shell state -- ALL of it. This list is meant to stay short.
		// =================================================================
		// Note what is absent: no window positions, no window sizes, no
		// z-order, no open/closed set, no per-panel anything. The shell has
		// one selected area, one selected row, one host preference and one
		// mode. That is the entire difference between this and the thing it
		// replaces.
		Registry     *s_pRegistry       = nullptr;
		std::string   s_sSelectedArea;
		// I2 (2026-09-27): which of the rail's groups (six since I7's own
		// regroup) is open right now. Not persisted -- like s_sSelectedArea,
		// an in-process static
		// -- and does not need to be: the rule is "the group holding the
		// current area opens by itself", so SetSelectedArea() below derives
		// it fresh every time the selection changes, and ResetTransient()
		// (the opening edge) derives it fresh every time the shell opens.
		// A manual header click (DrawRail) is the one write that does NOT
		// go through SetSelectedArea -- see AccordionOnHeaderClicked().
		RailGroup     s_eOpenRailGroup  = RailGroup::Other;
		std::string   s_sSelectedEntry;   // empty => Overview (SPEC §5.5)
		// The Inspector host preference lives in cv_overlay_e2_host below --
		// ONE storage, so the console, Ctrl+I, the spine and the close glyph
		// cannot disagree about which host is current.
		// Host() / SetHost() are the only accessors.
		bool          s_bModeOverridden  = false;
		InspectorMode s_eMode            = InspectorMode::Configure;

		// P6. The selected CONTENT line, by ContentLine::ulSeq, and 0 for
		// "none". One number, alongside the one selected area and the one
		// selected row -- it is the same kind of state as s_sSelectedEntry
		// and is kept here for the same reason: so there is exactly one place
		// a selection can live.
		//
		// It is a SEQ and not an index deliberately. The Log's buffer evicts
		// old lines and its filters hide others, so the line at index 12
		// changes identity between frames; selecting a line only to have the
		// Inspector describe a different one is the bug this avoids.
		uint64_t      s_ulSelectedLine   = 0;

		// Which of the two content hosts the Inspector is showing. Only ever
		// consulted for an area whose rows live in the Inspector.
		bool          s_bContentFilterHost = false;

		// P3: the id of the row whose Choice has downgraded to a dropdown AND
		// is currently open. One string, because exactly one dropdown can be
		// open at a time -- the alternative (a bool per row) is per-row state,
		// which is the category this shell exists to not have.
		//
		// It is needed at all because controls::Choice() auto-downgrades when
		// the segmented group does not fit the lane (API.md §12.6 -- "a caller
		// cannot pick wrong because a caller does not pick"). P2 had one Choice
		// with three short options and never saw the downgrade; a five-option
		// filter row in a narrow sheet does, and without a popup the control
		// would render correctly while doing nothing -- the exact failure mode
		// issues #25 and #68 were.
		std::string   s_sOpenDropdown;

		// D18: which Choice ids actually DREW as a dropdown, last frame.
		//
		// The keyboard needs this and cannot derive it. controls::Choice
		// decides segmented-vs-dropdown by measuring its own cells against
		// the lane it got (API.md §12.6), so the answer depends on the font,
		// the scale and the drawer -- and the shell must not re-derive it,
		// because a second copy of that decision is exactly the drawn-vs-
		// hit-tested divergence Controls.h exists to prevent.
		//
		// Without it, Enter on a SEGMENTED Choice would set s_sOpenDropdown,
		// the popup would never be drawn (the segmented branch draws no
		// popup), and the popup key handler would then swallow every key
		// with nothing on screen -- a keyboard trap, which is worse than the
		// gap it was meant to close.
		//
		// Two vectors and a swap rather than one set: RunKeyboard() runs
		// before any drawing, so it reads the COMPLETED record of the
		// previous frame while the current frame refills the other.
		std::vector<std::string> s_DropdownRows;      // last frame, complete
		std::vector<std::string> s_DropdownRowsBuild; // this frame, filling

		// Where the open dropdown's row sits, and what it holds. Recorded by
		// the row painter, consumed by DrawDropdownList() after the slab
		// window closes -- see that function for why the list cannot be drawn
		// where the row is.
		//
		// The options pointer is borrowed for the rest of ONE frame: it is
		// set during the draw and read a few calls later in the same frame,
		// never stored across one. Registry entries are stable for a frame by
		// construction (SyncDynamicAreas runs at the top, before anything
		// reads a row), which is the same lifetime rule the rest of the shell
		// already relies on.
		Rect                       s_rcDropdownAnchor {};
		const std::vector<Option> *s_pDropdownOptions = nullptr;
		int                        s_nDropdownValue   = 0;

		bool DrawsAsDropdown( const std::string &sId )
		{
			return std::find( s_DropdownRows.begin(), s_DropdownRows.end(), sId )
			     != s_DropdownRows.end();
		}

		// P3b: the id of the destructive Action currently ARMED -- one press
		// in, one press from happening (Entry::Confirm). One string for the
		// same reason as the dropdown above: exactly one can be armed, and
		// per-row state is the category this shell exists to not have.
		//
		// It DISARMS on a timeout, which is the property that matters: an
		// action left armed by someone who walked away must not be one click
		// from destroying a file when they come back.
		std::string   s_sArmedAction;
		float         s_flArmedAt = 0.0f;
		constexpr float kArmTimeout = 6.0f;   // seconds

		// P3c: the id of the Text row currently being EDITED. controls::Text
		// owns the display/input transition but needs one bit of caller
		// state to hold it in; one string, for the same reason as the two
		// above -- exactly one field can be open, and per-row state is the
		// category this shell exists to not have.
		std::string   s_sEditingText;

		// The one animated quantity: SPEC §8.4's 160 ms region duration,
		// used for the rail's collapse so the icon rail does not snap.
		float s_flRailAnim = shelltok::kRailFull;

		// I5 (2026-09-27): the rail accordion's own open/close animation --
		// see DrawRail()'s own comment for the full mechanism.
		// REDESIGNED I7 (2026-09-27): a single shared "displayed rows"
		// height/group pair (the I5 shape, one line above this comment in
		// every prior revision) made the group that had just closed vanish
		// from the rail's y-walk INSTANTLY rather than easing -- see
		// Registry.h's own RailAccordionAnim comment for the full bug and
		// fix. Now two independent heights, one per role (opening/closing),
		// both starting at RailGroup::Nothing/0 -- the very first draw
		// animates whatever group SetSelectedArea()/ResetTransient() opens
		// in from nothing, the same as every later open does, rather than
		// needing a special first-frame case.
		RailAccordionAnim s_railAccordionAnim;

		enum class Region : unsigned char { Rail, Sheet, Inspector };
		Region s_eFocusRegion = Region::Sheet;

		// Which region OPENED the dropdown named by s_sOpenDropdown. The
		// Sheet's row and the Inspector's copy of the very same selected
		// Entry (its "VALUES" control, DrawConfigure) render with the
		// IDENTICAL Id() every frame that Entry is selected -- that is the
		// normal, correct state, not an edge case. Comparing the id alone
		// let whichever region happened to draw LAST in the frame steal the
		// other's open popup: right id, wrong screen rect, wrong options
		// once a second entry's dropdown was involved. The id plus the
		// owning region is what makes the two copies independently
		// openable/closable. See DrawSharedControl's Choice case.
		Region s_eOpenDropdownRegion = Region::Sheet;

		// Which region opened the field named by s_sEditingText -- the exact
		// same disease as s_eOpenDropdownRegion just above, and it was
		// missing here (requests-2026-09-07 item 9/B, "manually editing a
		// spinner selects the element in the inspector rail"). The Sheet row
		// and the Inspector's own-row copy of the selected Entry render with
		// the IDENTICAL Id() every frame it is selected; comparing the id
		// alone meant a click that opened the SHEET's Stepper field this
		// frame also read back as "I am the one being edited" for the
		// INSPECTOR's copy of the SAME id, drawn later the SAME frame --
		// which opened ITS field too, called SetKeyboardFocusHere() a second
		// time, and won: the visible caret ended up in the Inspector's copy,
		// not the Sheet field the user actually clicked. Qualifying the
		// match by region makes the two copies independently
		// open/closeable, so opening one can never reach into the other's.
		Region s_eEditingRegion = Region::Sheet;

		// How far the rail is scrolled, in physical px. Non-zero only when
		// the item column is taller than the rail -- which it is from 2.0x
		// (and at 1.75x on a short slab). DrawRail() clamps it every frame,
		// so a scale change that makes the rail fit again resets it to 0
		// without needing to be told.
		float s_flRailScroll = 0.0f;

		// The last surface size Draw() saw, in physical pixels.
		//
		// WHY THIS EXISTS AND NOT ImGui::GetIO(). Every getter a registration
		// declares is reachable from the CONSOLE THREAD as well as from the
		// render thread -- overlay_e2_set, overlay_e2_palette and the glyph
		// sweep all call them -- and ImGui has no context there, so GetIO()
		// asserts and takes the compositor down with it. That is exactly the
		// class of bug D15 already fixed once for fonts::RebuildAll(); a
		// Facts row's Live callback reading ImGui::GetIO() from the console
		// thread aborted gamescope the same way. Two floats written once a
		// frame by the one thread that has a context, read by anyone.
		std::atomic<float> s_flSurfaceW = 0.0f;
		std::atomic<float> s_flSurfaceH = 0.0f;

		// =================================================================
		//  P5-adjacent: the three keyboard holes P4 reported (D18)
		// =================================================================
		// P4 shipped Tab to the Inspector and then had nothing to do there:
		// the region took focus and every key fell through to the sheet
		// underneath it. Same for the mode strip, which was pointer-only, and
		// for a downgraded Choice's popup, which ImGui's own nav could not
		// reach because the shell never enables keyboard nav.
		//
		// ONE index covers the whole Inspector, rather than a focus flag per
		// thing in it:
		//
		//     -1  the CONFIGURE / DETAILS mode strip
		//      0  the entry's own row, under VALUES
		//    1..n its parameters, in declaration order
		//
		// The strip is index -1 and not a separate mode because SPEC §8.2
		// already says what arrows do -- "move selection within the focused
		// region", and "inside a control: adjust". The strip IS a segmented
		// control, so Up onto it and Left/Right across it is the grammar the
		// table already gives, with no new key to learn or document.
		int s_nInspectorFocus = 0;

		// The highlighted item in an open dropdown. -1 means "no keyboard
		// highlight yet", so a popup opened by a click does not silently move
		// its own selection on the first Enter.
		int s_nPopupFocus = -1;

		// The chip the keyboard is pointed at inside the focused Bank.
		//
		// A Bank is the one kind AdjustValue() refuses (Registry.cpp: "Text,
		// Bank and Action have no ordering an arrow key could follow"), and it
		// has no popup either -- so before this it was the only control in the
		// product that a keyboard could not operate AT ALL. Both drawn
		// instances are the Log's filters, and this project may not synthesise
		// a pointer, so they were unreachable and untestable at once.
		//
		// The grammar is SPEC §8.2's, unchanged: Left/Right is "inside a
		// control: adjust" and Space/Enter is "activate / toggle". One index,
		// reset with the selection like s_nInspectorFocus, because a chip
		// index must not outlive the bank it indexes.
		int s_nBankChip = 0;

		// SPEC §6.3's Reachability Law: "with the Inspector closed, `?` or
		// `Ctrl+/` on a selected row opens Configure AND Details as one
		// full-sheet page with a back crumb, replacing the sheet content for
		// as long as you read it."
		//
		// It is a bool and not a stored id: the page always shows the CURRENT
		// selection, so there is no second copy of "which row" to drift out
		// of step with the sheet's own.
		bool s_bExplainPage = false;

		// =================================================================
		//  SPEC §6.3's inline param expansion (D20.3)
		// =================================================================
		// "A row that owns Params renders those Params inline in the Sheet,
		// beneath itself, in the Sheet's own Row grammar, whenever the
		// Inspector is unavailable -- collapsed by default, expanded with
		// `->` / click / `Space`, and marked with a `>` disclosure in place
		// of the chevron."
		//
		// This is the Reachability Law's specified MECHANISM, and until now
		// it did not exist while a comment in this file claimed it did. The
		// guarantee held anyway -- Ctrl+/ and Ctrl+K both reach every param
		// -- but "the sheet alone is a complete UI" was being kept by two
		// routes the spec describes as supplements, not as the mechanism.
		//
		// ONE EXPANSION AT A TIME, deliberately. SPEC §6.4 concedes that
		// inline expansion "reflows the sheet", which §8.3 otherwise forbids,
		// and accepts it only because the expansion is user-initiated. A
		// single open row bounds that reflow to one place: with several open
		// at once, expanding a row near the bottom of a column can move rows
		// you are not looking at, in a column you are not in. (SPEC §8.2's
		// old Esc ladder named "inline expansion" in the singular for the
		// same reason; D26 retired the ladder, not the argument.)
		std::string s_sExpandedEntry;

		// Where the keyboard is inside an expanded row: -1 is the row itself,
		// 0..n-1 its params. The Inspector's own s_nInspectorFocus is NOT
		// reused, even though it indexes the same params -- the two hosts can
		// both be alive in one session (Ctrl+I moves between them) and a
		// shared index would carry a focus from one into the other.
		int s_nInlineFocus = -1;

		// =================================================================
		//  P4: the command palette (SPEC §8.2, API.md §10)
		// =================================================================
		// Three pieces of state and no more, for the same reason the shell
		// has one selected row: the palette is a VIEW of the registry, not a
		// second place settings live. It holds a query, a highlight and an
		// open bit; everything it draws is recomputed from the registry each
		// frame by ui::Build().
		//
		// The results are NOT cached across frames on purpose. A cached
		// vector would have to be invalidated whenever a dynamic area
		// rebuilt (Area::Rebuilds() frees every Entry), and the alternative
		// -- rebuilding ~130 items against a short query -- is a few
		// microseconds of string search. Correctness for free beats a cache
		// with an invalidation rule nobody will remember to update.
		bool        s_bPaletteOpen = false;
		std::string s_sPaletteQuery;
		int         s_nPaletteSel  = 0;

		// The caret's blink phase. Reset on every keystroke so the caret is
		// solid while you type -- a caret that blinks through your own typing
		// reads as dropped input.
		float s_flPaletteCaretAt = 0.0f;

		// Item 2: set by RequestLauncherClosePreservingQuery(), on wlserver's
		// hotkey thread, the moment the Ctrl+Ctrl combo closes an open
		// launcher. Consumed here, in OpenPalette(), on the thread that owns
		// s_sPaletteQuery -- see that function's declaration in Shell.h for
		// why the text itself never crosses threads, only this one bit.
		std::atomic<bool> s_bPreserveQueryOnNextOpen{ false };

		void OpenPalette()
		{
			// Only one popup at a time: the palette is allowed to cover
			// everything (see DrawPalette()'s own comment on why), which
			// means a forced Dropdown popup (controls::Dropdown(), Profiles
			// v2) left open underneath it would be keyboard-dead and
			// invisible both. The auto-downgraded Choice's own popup
			// (s_sOpenDropdown) does not need the same call: it is drawn
			// and dismissed against the SLAB's rect, which the palette does
			// not cover in a way that orphans its state the way this one's
			// self-contained popup could.
			CloseDropdownPopup();
			s_bPaletteOpen = true;

			// Default: start clean, same as always. The one exception is the
			// bit above -- a query the user was still typing when Ctrl+Ctrl
			// closed the launcher survives to this reopen. Either way the
			// highlight resets to the first match rather than trying to
			// preserve a row index: the registry (dynamic areas) or the
			// query itself can differ between the close and this open, and a
			// stale index into a possibly-different result list is worse
			// than just re-landing on row 0.
			if ( !s_bPreserveQueryOnNextOpen.exchange( false, std::memory_order_acq_rel ) )
				s_sPaletteQuery.clear();
			s_nPaletteSel = 0;
			s_flPaletteCaretAt = (float)ImGui::GetTime();

			// Drop whatever text this frame already queued. The palette's own
			// handler runs LATER IN THE SAME FRAME as the Ctrl+K that opened
			// it, so a backend that puts 'k' in the character queue alongside
			// the chord -- which is backend-dependent, and this context's
			// input comes from wlserver rather than a stock ImGui backend --
			// would open the palette with "k" already typed into it.
			ImGui::GetIO().InputQueueCharacters.resize( 0 );
		}

		// D22. Set from wlserver's hotkey path (another thread), consumed by
		// Draw() on the thread that owns the shell's state. See
		// shell::RequestPalette() in Shell.h for why it is a request.
		std::atomic<bool> s_bPaletteRequested{ false };

		// D25: the LAUNCHER -- the same palette, drawn alone over the game.
		//
		// One bit, deliberately, and it is a MODE OF THE PALETTE rather than a
		// second surface: the launcher IS the palette, and giving it its own
		// query string, its own highlight and its own draw path would be the
		// two-code-paths mistake CommandPalette.h's header comment already
		// refuses for browse-versus-search. Everything below reads
		// s_bPaletteOpen; this only changes what is drawn BEHIND it and what
		// Esc gives back.
		//
		// D31: IT IS WRITTEN ON AN OPENING EDGE AND NOWHERE ELSE ON THE WAY
		// OUT. See Draw()'s opening-edge block for the whole argument; the
		// short version is that hiding the layer does not stop it drawing for
		// another ~200ms of fade, so anything cleared at hide time is a mode
		// change the user WATCHES.
		bool s_bLauncherOnly = false;

		// The published mirror of the above, for wlserver -- which decides on
		// its own thread whether Left Ctrl + Right Shift means "launcher" or "palette
		// over the shell" and cannot read s_bLauncherOnly without racing the
		// frame that is drawing it.
		std::atomic<bool> s_bLauncherOnlyPublished{ false };

		// Issue #88: the published mirror of s_bPaletteOpen, for the same
		// reason s_bLauncherOnlyPublished exists -- wlserver's hotkey thread
		// needs to know whether the combo already has something open (to
		// close it) without racing the frame that owns s_bPaletteOpen.
		std::atomic<bool> s_bPaletteOpenPublished{ false };

		std::atomic<bool> s_bLauncherRequested{ false };

		// Issue #88: the combo's "close" request -- consumed alongside the
		// two open requests above, on the same opening-request cadence but
		// spelled out separately because it means the opposite thing.
		std::atomic<bool> s_bPaletteCloseRequested{ false };

		// Phase 4: "put the shell on this rail area",
		// asked for from the wlserver thread. A bare const char* because every
		// caller passes a string literal (Shell.h's RequestArea contract) --
		// storing a std::string would need a lock the hotkey path must not
		// take, and a hash would lose the ability to say WHICH area was asked
		// for when it does not exist.
		std::atomic<const char *> s_pszAreaRequested{ nullptr };
		// What is on screen, republished every frame, so wlserver can turn its
		// binding into a toggle without reading s_sSelectedArea across threads.
		std::atomic<uint64_t> s_ulActiveAreaHash{ 0 };

		uint64_t AreaHash( std::string_view sv )
		{
			// FNV-1a. A hash rather than the string because this crosses a
			// thread boundary every frame and a collision costs one wrong
			// toggle, never a wrong action -- the area id is still matched
			// exactly by FindArea() on the thread that owns it.
			uint64_t ul = 1469598103934665603ull;
			for ( char c : sv )
			{
				ul ^= (uint64_t)(unsigned char)c;
				ul *= 1099511628211ull;
			}
			return ul;
		}

		// The overlay's layer went down at some point. See
		// shell::NotifyOverlayHidden(). It exists ONLY to catch a hide and a
		// re-open that both land between two frames, which the visible flag
		// alone cannot show -- Draw() would see `true` on both sides and miss
		// the edge entirely.
		std::atomic<bool> s_bOverlayHiddenNotice{ false };

		// D31: the layer is down, or has been down since the last frame.
		// Latches on the way down; the opening edge is the only thing that
		// clears it. Starts true so the process's first frame is an opening
		// edge like any other.
		bool s_bLayerDown = true;

		// D31: which surface actually drew, per frame, as a rolling string --
		// 'L' launcher, 'S' shell, 'H' the HUD layout editor (Phase 3), '.'
		// the layer is still drawing (fading) but neither surface painted.
		//
		// WHY THIS EXISTS. The defect it was written for is invisible to a
		// screenshot: catching a transient wrong-surface frame is luck, and
		// missing it is not evidence of absence. "Which branch drew on each of
		// the frames across the close?" is the question that actually decides
		// whether the shell can appear, and until this there was no way to ask
		// it from a script. Same argument that produced overlay_e2_key (D18)
		// and overlay_e2_get (D22), applied to the draw path rather than to
		// input or to state.
		//
		// Off by default and allocation-free while off: this is on the render
		// path, so it must cost nothing when nobody is looking.
		constexpr size_t k_nDrawTraceMax = 4096;
		std::mutex        s_mutDrawTrace;
		std::string       s_sDrawTrace;
		std::atomic<bool> s_bDrawTraceOn{ false };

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

		// =================================================================
		//  The console surface
		// =================================================================
		// Two commands that reach the same three pieces of state Ctrl+I and
		// a click reach, and nothing else. They exist because the shell's
		// state is otherwise only addressable by pointer, which makes it
		// unverifiable from a script and undiagnosable from a bug report --
		// "which host were you in?" has no answer today.
		//
		// This is the project's own idiom rather than a new one: ConVar and
		// ConCommand are gamescope's runtime tunable and debug-command
		// system, and every other subsystem exposes its state through them.
		// Deliberately NOT persisted and NOT a config field: they set live
		// state, exactly as clicking would.
		ConVar<int> cv_overlay_e2_host(
			"overlay_e2_host", 0,
			"E2 inspector host: 0 column, 1 drawer, 2 hidden. Same three Ctrl+I cycles." );

		InspectorHost Host()
		{
			return (InspectorHost)std::clamp( cv_overlay_e2_host.Get(), 0, 2 );
		}
		void SetHost( InspectorHost eHost )
		{
			cv_overlay_e2_host.SetValue( (int)eHost );
		}

		// D20.3. SPEC §6.3 renders params inline "whenever the Inspector is
		// unavailable", which is exactly the Hidden host: with a column or a
		// drawer the params are already on screen in the Inspector, and
		// drawing them twice would be two painters for one declaration.
		//
		// Asked of Host() -- the user's own preference -- rather than of the
		// solved ladder, because the ladder never produces Hidden on its own
		// (SPEC §8.3's step 3 is "reachable by choice and persisted, not only
		// by width"), so the two are the same answer wherever it matters and
		// this one is available without a Slab in hand.
		bool InlineMode()
		{
			return Host() == InspectorHost::Hidden;
		}

		// P3b. The Inspector body scrolls now (see DrawInspector), and a
		// scroll is a POINTER gesture -- precisely the input this project is
		// permanently forbidden to synthesise (D4). So the same argument that
		// produced overlay_e2_select and overlay_e2_set applies a third time:
		// without a console route, "does the Inspector actually scroll, and
		// does the sixth parameter become reachable?" can be answered only by
		// a human with a wheel, and the defect this fixes was one that no test
		// and no screenshot of the DEFAULT state could see.
		//
		// It is a REQUEST, not the scroll's storage. The value is pushed into
		// ImGui only on the frame it changes, so the wheel stays authoritative
		// the rest of the time and the two cannot fight each other.
		ConVar<float> cv_overlay_e2_scroll(
			"overlay_e2_scroll", 0.0f,
			"Scroll the E2 Inspector body to this pixel offset; a negative value scrolls to the "
			"bottom. Exists so the Inspector's scrolling is verifiable without pointer input." );
		float s_flScrollApplied = 0.0f;

		// I7 (2026-09-27, rail regroup): a debug multiplier on the rail
		// accordion's own animation duration (tok::kDurRegion), 1.0 (no
		// change) by default. Exists so a mid-transition frame is
		// reliably catchable by a screenshot for verification -- the real
		// 160 ms duration against the async screenshot pipeline's own
		// latency landed on the settled frame both times I5 tried to catch
		// one (see ui-design-guide.md's own note on that). Never read
		// outside DrawRail(); not a config field, same reasoning as
		// cv_overlay_e2_host/cv_overlay_e2_scroll above.
		ConVar<float> cv_overlay_e2_rail_anim_scale(
			"overlay_e2_rail_anim_scale", 1.0f,
			"Multiplies the rail accordion's open/close animation duration (normally 0.16s). "
			"Set above 1 to slow it down for a screenshot mid-transition; 1 restores normal speed." );

		void SelectById( std::span<std::string_view> args );
		void SetById( std::span<std::string_view> args );
		void PaletteCmd( std::span<std::string_view> args );
		void GlyphSweep( std::span<std::string_view> args );
		void KeyCmd( std::span<std::string_view> args );
		void PointerCmd( std::span<std::string_view> args );
		void GetById( std::span<std::string_view> args );
		void DumpKeys( std::span<std::string_view> args );

		// The palette's two helpers the console command reaches before the
		// drawing section defines them.
		void        PaletteJump( const std::string &sId );
		std::string PaletteValueText( const std::string &sId );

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
			"Chords are like \"ctrl+k\", \"shift+slash\", \"down\". It appends to the overlay's own "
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
		//  Registration
		// =================================================================
		// Six areas hosting legacy panel bodies through the migration seam,
		// plus one genuinely-E2 area.
		//
		// WHY ONE REAL AREA IN A PHASE THAT MIGRATES NOTHING. The Inspector
		// is specified as a pure function of a registration (SPEC §5.2
		// clause 0), so with only escaped areas -- which by construction
		// have no entries -- there would be no selection anywhere in the
		// product and both modes would be dead code shipped untested. The
		// area below is the shell describing ITSELF: its rows bind to the
		// shell's own runtime state and to a ConVar, never to a config
		// field, so it adds no on-disk key and cannot change how any
		// existing config loads. It is also the natural home for the
		// ladder readout a bug report wants.
		//
		// SECTIONS: three, per SPEC §8.1 as amended by D8 -- `IMAGE` folds
		// into DISPLAY and `AUDIO` into SYSTEM, because a section header
		// that groups exactly one item costs a line and buys nothing. Area
		// ids keep their original prefixes (`image.shaders` is still
		// `image.shaders`); only the rail's grouping moved.
		void RegisterAll( Registry &reg )
		{
			// ---- DISPLAY -------------------------------------------------
			// P3 part A: the four Gamescope tabs became three AREAS, not one
			// area with four group bands. SPEC §8.1's rail is the product's
			// only navigation and lists exactly these as rail items, so a tab
			// bar becomes rail items -- a four-group sheet would be the same
			// tab bar redrawn as headings. AUTONOMOUS-DECISIONS.md D13.1.
			PanelDisplay_RegisterAreas( reg );
			PanelShaders_RegisterArea( reg );
			// Frame generation (2026-10-04): per-profile like the Shaders above
			// it; its rail group is MOTION (Registry.cpp's kRailOrder), not
			// DISPLAY -- registration order is not rail order.
			PanelFrameGen_RegisterArea( reg );
			// Motion blur (2026-10-04): the second MOTION-group area, its own
			// switch next to Frame generation's (they work alone and together).
			PanelMotionBlur_RegisterArea( reg );
			// Lag spike buffer: disabled 2026-11-07 (fghost::kLagBufferAvailable), so
			// its area is not registered. Restore this call together with that switch.
			// ponytail: PanelLagBuffer_RegisterArea( reg );

			// ---- SYSTEM --------------------------------------------------
			// The System tab (2026-09-05, requests-2026-09-05.md item 5)
			// leads SYSTEM -- display.general leads DISPLAY the same way
			// (PanelDisplay.cpp's RegisterGeneral()), and a section's own
			// general/miscellaneous area reads naturally first rather than
			// buried after the section's more specific tabs. Phase A: just
			// the clipboard sync switch. See PanelSystem.h.
			PanelSystem_RegisterArea( reg );
			// Mixer follows, ahead of Monitor and Log -- SPEC §8.1's
			// amendment is explicit that the fold keeps the original
			// relative order.
			// P3 part B. The first DYNAMIC area: its rows are one per live
			// PipeWire stream, discovered at runtime rather than declared
			// here. See ui::Area::Rebuilds().
			PanelAudio_RegisterArea( reg );
			// P3 part C. FpsDisplay.cpp does two jobs; this declares the
			// SETTINGS half only. The HUD over the game is drawn from its
			// own separate context and was never in the redesign's scope.
			FpsDisplay_RegisterArea( reg );
			// The crosshair (2026-09-05): drawn from FpsDisplay.cpp's own
			// HUD layer but declared as its own area, right after the HUD it
			// shares that layer with. See Overlay/Crosshair.h.
			Crosshair_RegisterArea( reg );
			// The zoom (2026-09-14): drawn inside vulkan_composite() as its
			// own layer, declared here as its own MISC area. See Overlay/Zoom.h.
			Zoom_RegisterArea( reg );
			// ---- INPUT ---------------------------------------------------
			// input.general (2026-09-27): force grab cursor (moved out of
			// display.general above -- the user asked for it removed from
			// Display > General) and force grab keyboard (new). Registered
			// first so it leads INPUT's rail order, the same "general leads
			// its section" shape display.general and system.general
			// already use. See PanelInput.h/.cpp.
			PanelInput_RegisterArea( reg );
			// The autoclicker (2026-09-18): a click train on a chord, its
			// own INPUT area next to input.general because both are things
			// that change what the game receives via input, not a drawn
			// surface. See Overlay/Autoclicker.h.
			Autoclicker_RegisterArea( reg );
			// Null binds / WASD SOCD cleaning (2026-09-27): no layer, no
			// hotkey chord of its own -- it acts on the raw A/D/W/S keys
			// directly at wlserver_key()/wlserver_handle_key(). Grouped
			// here with input.general and the autoclicker: all three are
			// INPUT areas that change what the game receives without a
			// visible surface of their own. See Overlay/NullBinds.h.
			NullBinds_RegisterArea( reg );
			// True Sens (2026-11-25): the same hand distance per 360 degree turn
			// in every game; INPUT, after Null binds. See Overlay/TrueSens.h.
			TrueSens_RegisterArea( reg );
			// 2026-11-08: Compatibility (id system.diagnostics, was Diagnostics),
			// first in OTHER: Compatibility, Log, About.
			PanelDiagnostics_RegisterArea( reg );
			PanelLog_RegisterArea( reg );
			// P6. The second content area: version identity + the embedded
			// CHANGELOG.md. Sits next to Log because both answer a question
			// ABOUT the running system rather than configuring it.
			PanelChangelog_RegisterArea( reg );

			// ---- SETUP ---------------------------------------------------
			// P3 part B. The Config panel's three tabs became three areas,
			// on D13.1's reasoning -- setup.profiles, setup.pergame,
			// setup.appearance. The rail is now the eleven items SPEC §8.1
			// names.
			PanelConfig_RegisterAreas( reg );
			// The Cursor tab. Registered last, alongside Setup's other
			// global-only preference area (setup.appearance) rather than
			// inside PanelConfig_RegisterAreas() itself -- PanelConfig.cpp
			// is a different, concurrently-edited file's scope; this is its
			// own panel, PanelCursor.cpp, following the same pattern.
			PanelCursor_RegisterArea( reg );
			// The Keybinds area (2026-09-08). Setup's third global-only
			// preference area, alongside Appearance and Cursor and for the
			// same reason: which key opens the settings is about the
			// player's keyboard, not about the game. See
			// superdoc/features/keybinds.md.
			PanelKeybinds_RegisterArea( reg );
			// The Steam Overlay area (2026-11-27), last in SETTINGS: the two global
			// switches of the dummy-window route. See superdoc/features/steam-overlay.md.
			PanelSteamOverlay_RegisterArea( reg );
		}

		Registry &Reg()
		{
			if ( !s_pRegistry )
			{
				// Leaked on purpose: this outlives every frame and there is
				// no shutdown path that would observe the destructor.
				s_pRegistry = new Registry();
				RegisterAll( *s_pRegistry );
				s_pRegistry->SelfTest();
				s_sSelectedArea = s_pRegistry->AreaCount() ? s_pRegistry->AreaAt( 0 ).Id() : std::string();
				s_eOpenRailGroup = RailGroupForId( s_sSelectedArea );
			}
			return *s_pRegistry;
		}

		const Area *SelectedArea()
		{
			const Area *pArea = Reg().FindArea( s_sSelectedArea );
			if ( pArea && pArea->Available() )
				return pArea;
			for ( size_t i = 0; i < Reg().AreaCount(); ++i )
				if ( Reg().AreaAt( i ).Available() )
					return &Reg().AreaAt( i );
			return nullptr;
		}

		// I2 (2026-09-27), D2/D6: the ONE place s_sSelectedArea is written.
		// Every call site that changes the selected area -- a rail click, a
		// palette/launcher jump, StepArea() (Up/Down in the rail and
		// Ctrl+Left/Right both), the overlay_e2_select console command, and
		// wlserver's area-request path (the mixer binding) -- routes
		// through this, so "the group holding the current area opens by
		// itself" (closing whatever else was open) cannot be forgotten at a
		// seventh call site later. The registry's own first-selection
		// default (Reg(), just above) sets both fields directly instead of
		// calling this, since it runs before this function is even in
		// scope textually and it is establishing the initial state, not
		// reacting to a change.
		void SetSelectedArea( const std::string &sAreaId )
		{
			s_sSelectedArea  = sAreaId;
			s_eOpenRailGroup = RailGroupForId( sAreaId );
		}

		const Entry *SelectedEntry()
		{
			if ( s_sSelectedEntry.empty() )
				return nullptr;
			const Entry *pEntry = Reg().FindEntry( s_sSelectedEntry );
			// A selection only survives while its own area is the one on
			// screen -- the Inspector is a function of THIS sheet's
			// selection, never a sticky pointer into a category the user
			// has navigated away from. Checked by identity against the
			// current area's own entries rather than by comparing id
			// prefixes: SPEC §2.6 is explicit that an area id is not a
			// promise about the ids inside it.
			const Area *pArea = SelectedArea();
			if ( pEntry && pArea )
			{
				for ( size_t i = 0; i < pArea->EntryCount(); ++i )
					if ( &pArea->EntryAt( i ) == pEntry )
						return pEntry;
			}
			return nullptr;
		}

		void Select( const Entry *pEntry )
		{
			s_sSelectedEntry  = pEntry ? pEntry->Id() : std::string();
			s_bModeOverridden = false;   // SPEC §5.1: the mode choice is not remembered
			if ( pEntry )
				s_eMode = ModeFor( pEntry->GetKind(), pEntry->GetCompositeKind() );

			// A new selection means new Inspector contents, so the Inspector's
			// focus goes back to the top rather than pointing at a parameter
			// index the new row may not even have. Done HERE and not at each
			// caller: every route into a selection -- click, arrows, palette,
			// console -- goes through this function, which is what stops the
			// index outliving the thing it indexes.
			s_nInspectorFocus = 0;
			s_nBankChip       = 0;

			// D20.3: an inline expansion belongs to the row that owns it.
			// Selecting a different row collapses it and takes the inline
			// focus back to the row, for the same reason the Inspector's
			// index resets -- an index must not outlive the thing it indexes,
			// and a sheet that silently kept a foreign row expanded would
			// reflow around a row the user is no longer on.
			if ( s_sExpandedEntry != s_sSelectedEntry )
				s_sExpandedEntry.clear();
			s_nInlineFocus = -1;

			// SPEC §3.9's two-stage arm only means anything while the armed
			// chip is the thing under the user's hands. Moving the selection
			// used to leave `s_sArmedAction` set -- so arming `Delete saved
			// config`, walking away, and coming back made the NEXT SINGLE
			// PRESS destroy the file, which is the exact failure Confirm()
			// exists to make impossible. (This function's own comment above
			// already claimed "walking away disarms it"; it did not.)
			// Disarmed here rather than at each caller for the same reason
			// the focus index is: every route into a selection comes through
			// this function.
			if ( !s_sArmedAction.empty() && s_sArmedAction != s_sSelectedEntry )
				s_sArmedAction.clear();

			// The explain page shows the current selection, so moving the
			// selection while it is open would silently swap the page out from
			// under the reader. Closing it puts them back on the sheet they
			// just moved in, which is where they were looking.
			s_bExplainPage = false;
		}

		// =================================================================
		//  D26/D31: the transient set, and WHEN it is dropped
		// =================================================================
		// The transient set is the things that only make sense in the session
		// that created them: an armed delete, a half-open dropdown, a field
		// mid-edit, an explain page, an inline expansion, an open palette.
		// What is NOT in it -- and survives every open and close -- is the
		// arrangement the user chose: the selected area, the selected row and
		// the Inspector host.
		//
		// D31: THIS RUNS ON THE OPENING EDGE, NOT ON THE CLOSE. D26 cleared
		// it inside CloseShell(), one line before hiding the layer, and that
		// is a mode change the user watches: hiding does not stop the overlay
		// drawing, it starts a ~200ms fade during which every frame still
		// draws. So an explain page cleared at hide time is an explain page
		// that visibly vanishes and leaves the sheet fading out behind it.
		//
		// Moving it to the open satisfies exactly the same requirement -- the
		// next open is not sitting on a page nobody asked for -- while making
		// the close a pure fade of what was already on screen.
		void ResetTransient()
		{
			s_sArmedAction.clear();
			s_sOpenDropdown.clear();
			s_nPopupFocus     = -1;
			s_sEditingText.clear();
			s_bExplainPage    = false;
			s_sExpandedEntry.clear();
			s_nInlineFocus    = -1;
			s_bPaletteOpen    = false;

			// I2: the rail accordion's open group is a THIRD category,
			// neither transient (cleared) nor persisted (kept) -- it is
			// DERIVED, fresh, from the selected area every time the shell
			// opens. A header click can leave the open group disagreeing
			// with the selection (D2/D6 allows browsing another group's
			// header without losing your place, and allows every group
			// closed) -- but that is a within-session browsing state, not
			// an arrangement worth reopening on. The next open should show
			// the area you last landed on, not whichever group you last
			// happened to be poking at, so this recomputes it rather than
			// leaving the last manual open/close state sitting there.
			s_eOpenRailGroup = RailGroupForId( s_sSelectedArea );
		}

		// Esc's last rung, and the only place either surface closes itself --
		// the launcher included.
		//
		// D31: it does ONE thing, and that is the point. Closing must not
		// touch a single bit that Draw() branches on, because the ~12 frames
		// that follow it are still drawing. Anything cleared here is a mode
		// change the user WATCHES; that is what the launcher flash was.
		//
		// IDEMPOTENT, deliberately. Those same fading frames re-enter the
		// launcher branch and reach this again, and SetValue() runs the
		// ConVar's callback whether or not the value changed -- which would
		// re-fire NotifyOverlayHidden() once per frame for the whole fade.
		// Gating on "still capturing" makes the second and later calls free.
		void CloseShell()
		{
			if ( SettingsOverlay_IsCapturingInput() )
				SettingsOverlay_SetVisible( false );
		}

		InspectorMode CurrentMode( const Entry *pEntry )
		{
			if ( !pEntry )
				return InspectorMode::Configure;
			if ( s_bModeOverridden )
				return s_eMode;
			return ModeFor( pEntry->GetKind(), pEntry->GetCompositeKind() );
		}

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
				console_log.infof( "overlay_e2_key <chord> [chord...]  e.g. \"ctrl+k\", \"down down enter\"" );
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

		// =================================================================
		//  Small drawing helpers
		// =================================================================
		ImRect Rc( const Rect &r ) { return ImRect( ImVec2( r.x0, r.y0 ), ImVec2( r.x1, r.y1 ) ); }

		ImFont *FontFor( TypeRole eRole )
		{
			// The kit's six type roles onto the atlas's five baked styles.
			// Not a perfect map -- Fonts.cpp bakes what the LEGACY design
			// guide needed -- and deliberately not fixed here: a sixth
			// baked style is an atlas change, which is a rebuild, which is
			// issue #51's territory. P3 does the typography pass; P2 needs
			// the regions to be right, and a role that lands one style off
			// costs half a point of size, not a layout.
			using gamescope::fonts::Style;
			switch ( eRole )
			{
				case TypeRole::Title:   return gamescope::fonts::Get( Style::Title );
				case TypeRole::Section: return gamescope::fonts::Get( Style::Meta );
				case TypeRole::Label:   return gamescope::fonts::Get( Style::Label );
				case TypeRole::Body:    return gamescope::fonts::Get( Style::Label );
				case TypeRole::Value:   return gamescope::fonts::Get( Style::Value );
				case TypeRole::Meta:    return gamescope::fonts::Get( Style::Meta );
				default:                return gamescope::fonts::Get( Style::Label );
			}
		}

		// `flRounding` defaults to 0 (every existing call site's flat fill,
		// unchanged) -- I3 (2026-09-27) added the parameter for the rail
		// accordion's header pills, the guide's own "chip/badge" allowance
		// for a 1-2px radius against its otherwise-hard "controls are square"
		// rule (see ui-design-guide.md's Component styling section).
		// `eFlags` defaults to 0 (ImGui's own "round every corner" default
		// when flRounding > 0) -- I7 (2026-09-27) added it for the open rail
		// header's own accent bar, which needs ONLY its left two corners
		// rounded to trace the pill's own curve rather than all four (see
		// that call site's comment).
		void Fill( const Rect &r, ImU32 col, float flRounding = 0.0f, ImDrawFlags eFlags = 0 )
		{
			if ( !r.Empty() )
				ImGui::GetWindowDrawList()->AddRectFilled( ImVec2( r.x0, r.y0 ), ImVec2( r.x1, r.y1 ), col, flRounding, eFlags );
		}

		// A stroked (unfilled) rect at the same rounding -- Controls.cpp's
		// own Boundary() does the identical draw but is private to that
		// file, so this is the DrawRail()-local twin of it rather than a
		// second, differently-named copy of the same one line reused from a
		// header no one exposed it through.
		void Outline( const Rect &r, ImU32 col, float flRounding = 0.0f )
		{
			if ( !r.Empty() )
				ImGui::GetWindowDrawList()->AddRect( ImVec2( r.x0, r.y0 ), ImVec2( r.x1, r.y1 ), col, flRounding, 0, Hairline() );
		}

		// Every rule in the shell goes through here, so SPEC §8.3's
		// "max(1, floor(1 x scale))" is stated once.
		void HLine( float x0, float x1, float y, ImU32 col )
		{
			ImGui::GetWindowDrawList()->AddRectFilled( ImVec2( x0, y ), ImVec2( x1, y + Hairline() ), col );
		}
		void VLine( float x, float y0, float y1, ImU32 col )
		{
			ImGui::GetWindowDrawList()->AddRectFilled( ImVec2( x, y0 ), ImVec2( x + Hairline(), y1 ), col );
		}

		void Label( const Rect &rc, TypeRole eRole, ImU32 col, const char *pszText,
		            TextAlign eAlign = TextAlign::Left )
		{
			ImGui::PushFont( FontFor( eRole ) );
			DrawText( Rc( rc ), eRole, col, pszText, eAlign );
			ImGui::PopFont();
		}

		// D20.2. Which areas cannot be split into columns -- kept as its own
		// predicate rather than inlined at the call site so a future second
		// caller reuses it instead of re-deriving it and risking disagreement.
		bool AreaIsUnsplittable( const Area *pArea )
		{
			return pArea && pArea->HasContent();
		}

		// =================================================================
		//  Region 1 -- the rail (SPEC §8.1)
		// =================================================================
		// The rail's grouping/order table (RailGroup, RailOrder(),
		// RailGroupFor()) and Registry::RailAreas() live in Registry.h/.cpp
		// now, not here -- see that header's own comment on why (this test
		// binary does not link Shell.cpp, so a table that lived only here
		// could not be pinned by a plain unit test). This file only draws
		// from them.
		std::vector<const Area *> RailAreas() { return Reg().RailAreas(); }

		// `bIcons` is the LADDER's answer, never a threshold re-derived from
		// the width this function was handed. The width is animated (SPEC
		// §8.4's 160 ms region duration) and Approach() is an exponential,
		// so it never lands exactly on 60 -- asking `width <= 60` here left
		// the rail permanently one pixel too wide to count as collapsed,
		// which drew the full labels into a 60-wide strip and clipped them
		// to nothing. A presentation value must not make a semantic
		// decision; that is the general rule this signature encodes.
		void DrawRail( const Rect &rc, bool bIcons )
		{
			Fill( rc, Col( Role::SurfaceRail ) );
			// The divider is drawn at the BOTTOM of this function now, not
			// here -- see the comment down there (2026-09-14) for why: an
			// active row's accent band used to paint over this exact column
			// after the line was already down, which is what made the
			// selected row's divider read as "coloured according to the
			// backdrop" (the user's report).

			// These three read Registry.h's railmetrics namespace, not a
			// local literal -- RailContentHeightPx() (Registry.cpp) has to
			// compute EXACTLY this same number with no ImGui context at all
			// (test_overlay_ui.cpp's own fits-the-rail test), and reading
			// the same named constant in both places is what makes that
			// true by construction instead of by two numbers happening to
			// agree today.
			const float flItemH       = Px( railmetrics::kItemH );
			const float flPadX        = Px( 16.0f );
			const float flSecH        = Px( railmetrics::kHeaderH );
			const float flHdrGapOpen  = Px( railmetrics::kHeaderGapOpen );
			const float flHdrGapShut  = Px( railmetrics::kHeaderGap );

			const std::vector<const Area *> railAreas = RailAreas();

			// ---- the rail's vertical walk, defined ONCE ------------------
			//
			// WHY A WALK AND NOT A DRAW LOOP. The rail's height is fixed by
			// the slab; its content is not. At 2.0x eleven items plus three
			// section breaks are TALLER than the rail, and until this the
			// surplus was drawn past rc.y1 and simply lost: Appearance and
			// Shell fell off the bottom, unreachable by pointer. (The
			// palette still found them, which is why P4 did not notice.)
			// Scrolling needs the content height BEFORE the first item is
			// drawn, so the walk below is the single definition of where an
			// item sits and how tall the whole column is; the measure pass
			// and the draw pass call it with different visitors rather than
			// keeping two copies of the same arithmetic in step by hand.
			//
			// I2: in icon mode a header is now a full icon BUTTON (one per
			// group, see fnSection below), not the old bare divider rule --
			// so it takes a full item slot, same as an icon-mode area row.
			//
			// I5 (2026-09-27, animation + spacing): the walk takes the
			// group(s) whose ROWS are being shown and their current row-
			// BLOCK height(s) in px as explicit parameters, instead of
			// reading s_eOpenRailGroup and a fixed `count * flItemH`
			// directly. One arithmetic, two callers:
			//   - the REST calls just below (content height, active-item Y)
			//     pass s_eOpenRailGroup and ITS FULL rest height (every row
			//     open), and RailGroup::Nothing/0 for the closing slot --
			//     nothing is ever "closing" at rest -- exactly what this
			//     function always computed before I5, unchanged, which is
			//     what keeps selection-follow scrolling jitter-free while
			//     the accordion is mid-animation (see this task's own
			//     ui-design-guide.md entry and Registry.h's
			//     RailContentHeightPx() comment).
			//   - the DRAW call at the bottom of this function passes BOTH
			//     of s_railAccordionAnim's groups/heights, one opening
			//     (growing 0 -> its rest height) and one closing (shrinking
			//     its own last height -> 0), so BOTH visibly slide as they
			//     grow or shrink -- REDESIGNED I7 (2026-09-27) from a
			//     single shared slot; see Registry.h's own
			//     RailAccordionAnim comment for the bug that fixed and why
			//     a lone slot could not animate a group closing ABOVE the
			//     one opening.
			// A row beyond its block's current height is not drawn at all
			// (RowVisibleHeightPx() returns 0 for it); a row straddling it
			// is drawn but reports a PARTIAL visible height back to
			// fnItem() for the draw pass to clip and to gate hit-testing
			// with ("hit-testing only for fully visible rows" -- the
			// simpler of the two options this task's brief offered).
			const auto Walk = [ & ]( RailGroup eOpenRowsGroup, float flOpenRowsH,
			                         RailGroup eClosingRowsGroup, float flClosingRowsH,
			                         auto &&fnSection, auto &&fnItem ) -> float
			{
				float     y               = rc.y0 + Px( railmetrics::kPad );
				RailGroup eLastGroup      = RailGroup::Other;
				bool      bFirst          = true;
				bool      bPrevShowedRows = false;
				float     flPrevRowsH     = 0.0f;
				int       nRowIndex       = 0;
				float     yRowsStart      = 0.0f;

				for ( size_t i = 0; i < railAreas.size(); ++i )
				{
					const Area &area = *railAreas[ i ];
					const RailGroup eGroup = RailGroupFor( area );

					if ( bFirst || eGroup != eLastGroup )
					{
						// I5 (spacing): the group just finished owes its own
						// row-block height, plus the trailing half-gap
						// before THIS new header -- railmetrics::
						// kHeaderGapOpen's own comment has the full story.
						// Icon mode keeps its old zero-gap, flItemH-only
						// advance untouched (bIcons guards below).
						if ( !bFirst && bPrevShowedRows )
						{
							y += flPrevRowsH;
							y += bIcons ? 0.0f : flHdrGapOpen;
						}
						eLastGroup = eGroup;
						bFirst = false;
						fnSection( eGroup, y );

						const bool bThisIsOpen    = ( eGroup == eOpenRowsGroup );
						const bool bThisIsClosing = ( eGroup == eClosingRowsGroup );
						const bool bThisShowsRows = bThisIsOpen || bThisIsClosing;
						y += bIcons ? flItemH
						            : ( flSecH + ( bThisShowsRows ? flHdrGapOpen : flHdrGapShut ) );
						bPrevShowedRows = bThisShowsRows;
						flPrevRowsH     = bThisIsOpen ? flOpenRowsH : ( bThisIsClosing ? flClosingRowsH : 0.0f );
						nRowIndex  = 0;
						yRowsStart = y;
					}

					if ( eGroup == eOpenRowsGroup || eGroup == eClosingRowsGroup )
					{
						const float flBlockH   = ( eGroup == eOpenRowsGroup ) ? flOpenRowsH : flClosingRowsH;
						const float flVisibleH = RowVisibleHeightPx( flBlockH, nRowIndex, flItemH );
						if ( flVisibleH > 0.0f )
							fnItem( i, area, yRowsStart + (float)nRowIndex * flItemH, flVisibleH );
						++nRowIndex;
					}
				}

				// The table ends mid-group: the last group's own row block
				// still counts, but -- same as every OTHER group boundary
				// above -- earns no trailing gap since there is no next
				// header to space it from.
				if ( bPrevShowedRows )
					y += flPrevRowsH;
				return y;
			};

			const auto NoSection = []( RailGroup, float ) {};
			const auto NoItem    = []( size_t, const Area &, float, float ) {};

			// The OPEN group's full REST row-block height (every one of its
			// rows fully open) -- used by every REST call below, and as the
			// animated height's own Approach() TARGET further down. 0 when
			// s_eOpenRailGroup is RailGroup::Nothing (VisibleRailAreas()
			// already returns empty for it).
			const float flOpenGroupRestRowsH =
				(float)VisibleRailAreas( railAreas, s_eOpenRailGroup ).size() * flItemH;

			// Measure, then decide the scroll offset. Content height carries
			// the same top pad at the bottom so the last item does not sit
			// flush against the edge when the rail is scrolled fully down.
			// RailGroup::Nothing/0 for the closing slot -- rest state never
			// has one (see Walk()'s own comment).
			const float flContentH  = ( Walk( s_eOpenRailGroup, flOpenGroupRestRowsH,
			                                  RailGroup::Nothing, 0.0f, NoSection, NoItem )
			                             - rc.y0 ) + Px( railmetrics::kPad );
			const float flMaxScroll = std::max( 0.0f, flContentH - rc.Height() );

			// Keep the ACTIVE item on screen. StepArea() moves the selection
			// with Up/Down in the rail region, so following the selection is
			// what makes every area keyboard-reachable again; the wheel is
			// the pointer's equivalent and is the only reason a hover test
			// appears here.
			if ( flMaxScroll > 0.0f
			  && ImGui::IsMouseHoveringRect( ImVec2( rc.x0, rc.y0 ), ImVec2( rc.x1, rc.y1 ), false ) )
				s_flRailScroll -= ImGui::GetIO().MouseWheel * flItemH;

			float flActiveTop = -1.0f;
			Walk( s_eOpenRailGroup, flOpenGroupRestRowsH, RailGroup::Nothing, 0.0f, NoSection,
			      [ & ]( size_t, const Area &area, float y, float ) {
				if ( &area == SelectedArea() )
					flActiveTop = y - rc.y0;      // RailScroll() works rail-relative
			} );

			s_flRailScroll = RailScroll( s_flRailScroll, flContentH, rc.Height(),
			                             flActiveTop, flItemH, Px( tok::kS ) );

			// =============================================================
			//  I5 (2026-09-27): the accordion's own open/close ANIMATION.
			//  REDESIGNED I7 (2026-09-27): two independent heights -- see
			//  Registry.h's own RailAccordionAnim comment for the bug this
			//  fixes (a group closing ABOVE the one opening did not
			//  animate) and StepRailAccordionAnim() for the state machine.
			// =============================================================
			// Two absolute pixel heights (not 0..1 fractions -- see
			// Registry.h's RowVisibleHeightPx() comment), one growing
			// toward the newly-opened group's rest height and one
			// independently shrinking the just-closed group's own last
			// height to 0, using the SAME motion system (tok::kDurRegion,
			// 160 ms -- SPEC §8.4 already names this exact duration for
			// "rail collapse" -- and the Approach()/Ease() pair) s_flRailAnim
			// above already drives the rail's own WIDTH with. Reused, not
			// reinvented, per this task's own brief ("check ... for an
			// existing motion token ... and reuse it").
			//
			// cv_overlay_e2_rail_anim_scale multiplies the duration -- a
			// debug aid for catching a mid-transition frame on purpose
			// (this task's own verification), 1.0 (no change) by default.
			StepRailAccordionAnim( s_railAccordionAnim, s_eOpenRailGroup, flOpenGroupRestRowsH,
			                       tok::kDurRegion * cv_overlay_e2_rail_anim_scale.Get(),
			                       ImGui::GetIO().DeltaTime );

			// Snap each height once its remainder is under a physical pixel
			// -- the same idiom s_flRailAnim's own snap uses just below
			// this function, for the same reason: an exponential approach
			// never arrives on its own, and a row block forever 0.3 units
			// short keeps force_repaint()ing (below) and keeps its last row
			// on a fractional-pixel clip forever. Applied to BOTH heights
			// now, independently.
			const float flSnapEps      = 1.0f / std::max( Scale(), 0.01f );
			const float flOpenTargetNow = ( s_railAccordionAnim.eOpenGroup != RailGroup::Nothing )
			                              ? flOpenGroupRestRowsH : 0.0f;
			if ( std::abs( s_railAccordionAnim.flOpenH - flOpenTargetNow ) < flSnapEps )
				s_railAccordionAnim.flOpenH = flOpenTargetNow;
			if ( s_railAccordionAnim.eClosingGroup != RailGroup::Nothing
			  && s_railAccordionAnim.flClosingH < flSnapEps )
			{
				s_railAccordionAnim.flClosingH    = 0.0f;
				s_railAccordionAnim.eClosingGroup = RailGroup::Nothing;
			}

			// Issue #100's own idiom (SettingsOverlay.cpp's UpdateFadeAlpha):
			// an in-flight animation has to keep asking for its own next
			// frame, self-terminating the instant it lands exactly on the
			// snap above -- gamescope does not free-run, so nothing else
			// here would ever ask for the frames this animation needs while
			// the game itself sits idle. Either height still in flight is
			// enough to keep asking.
			if ( s_railAccordionAnim.flOpenH != flOpenTargetNow
			  || s_railAccordionAnim.eClosingGroup != RailGroup::Nothing )
				force_repaint();

			// Clip so an off-screen item is neither painted over the sheet
			// nor clickable -- ImGui culls an InvisibleButton outside the
			// window clip rect, which is exactly the wanted hit-test.
			ImGui::PushClipRect( ImVec2( rc.x0, rc.y0 ), ImVec2( rc.x1, rc.y1 ), true );

			// The warning dot (Area::WarnWhen): one pass over the areas, so a
			// group heading knows whether any area under it warns even while
			// the group is closed and its rows are not drawn.
			bool bGroupWarns[ 16 ] = {};
			for ( const Area *pA : railAreas )
			{
				const size_t g = (size_t)RailGroupFor( *pA );
				if ( g < 16 && pA->Warns() )
					bGroupWarns[ g ] = true;
			}

			Walk( s_railAccordionAnim.eOpenGroup, s_railAccordionAnim.flOpenH,
			      s_railAccordionAnim.eClosingGroup, s_railAccordionAnim.flClosingH,
				// I2 (2026-09-27): the group header is now a real tab/button,
				// not a static label -- SPEC's old bare section divider. A
				// press toggles the accordion (AccordionOnHeaderClicked --
				// Registry.h): closes it if it was open, opens it (closing
				// whatever else was) otherwise. This replaces the icon rail's
				// old bare HLine divider too -- each group is now ONE icon
				// button there (D2/D6's "each group becomes one icon
				// button"), the same size as an item row so its glyph has
				// the item icons' own box to sit in.
				[ & ]( RailGroup eGroup, float yRaw )
				{
					const float y      = yRaw - s_flRailScroll;
					const float flHdrH = bIcons ? flItemH : flSecH;

					// I3 (2026-09-27, post-QC -- see this section's own
					// ui-design-guide.md entry): a header used to be a
					// full-bleed rc.x0..rc.x1 rectangle, flush with the rail
					// edges and the next header, which is exactly why QC
					// read the accordion as "section dividers" rather than
					// tabs. Insetting it off BOTH rail edges (icon mode
					// stays full-width -- a 60px column has no edge to
					// spare, and IconForRailGroup()'s glyph already reads
					// against the item icons' own centred box) plus the
					// small rounding the guide's "chip/badge" allowance
					// (1-2px against the hard "controls are square" rule --
					// this pill is closer kin to a badge than a slider or a
					// switch) is what turns the band into a floating
					// button. The interactive rect is the SAME inset one,
					// not a wider hit target behind a narrower fill: a real
					// tab's click area is its own visible bounds.
					//
					// I6 (2026-09-27, post-QC round 3): icon mode gets a
					// pill too, and it is the WHOLE of QC finding 4b ("category
					// cells and module icons have the same size and weight, so
					// the hierarchy is lost"). A 60px column has no edge to
					// spare for the full-width pill's 8px inset, but it has
					// 4px: a tok::kXS inset all round, filled and outlined
					// exactly like the full-width pill, is a visibly BOXED
					// cell against an area row's bare centred glyph. The
					// interactive rect stays the FULL cell here, unlike the
					// full-width pill's "a real tab's click area is its own
					// visible bounds" rule -- in a 60px column that rule
					// would spend 8 of 60px of target width on a margin that
					// draws nothing, and there is no neighbouring control it
					// could steal a click from.
					const float flHdrInset = bIcons ? 0.0f : Px( tok::kS );
					const float flHdrRound = Px( 2.0f );
					const Rect  rcHdr { rc.x0 + flHdrInset, y, rc.x1 - Hairline() - flHdrInset, y + flHdrH };
					// What actually gets PAINTED. Identical to rcHdr in
					// full-width mode; in icon mode it is rcHdr pulled in by
					// tok::kXS on every side, which is the visible pill
					// inside the full-cell hit target described above.
					const float flPillIn = bIcons ? Px( tok::kXS ) : 0.0f;
					const Rect  rcPill { rcHdr.x0 + flPillIn, rcHdr.y0 + flPillIn,
					                     rcHdr.x1 - flPillIn, rcHdr.y1 - flPillIn };
					const bool  bOpen  = ( eGroup == s_eOpenRailGroup );

					ImGui::SetCursorScreenPos( ImVec2( rcHdr.x0, rcHdr.y0 ) );
					ImGui::PushID( (int)eGroup );
					if ( ImGui::InvisibleButton( "##railhdr", ImVec2( rcHdr.Width(), rcHdr.Height() ) ) )
						s_eOpenRailGroup = AccordionOnHeaderClicked( s_eOpenRailGroup, eGroup );
					const bool bHovered = ImGui::IsItemHovered();
					// I5 (2026-09-27, livelier styling): a PRESSED state --
					// the one interaction state I3's headers never grew --
					// asked for by this task's own brief ("a visible hover
					// state and a pressed state"). IsItemActive() is true
					// for the whole mouse-down-inside span, same lifetime
					// ImGui gives every other button in the kit.
					const bool bPressed = ImGui::IsItemActive();
					ImGui::PopID();

					// =================================================
					//  I6 (2026-09-27, post-QC round 3): the state fills
					// =================================================
					// QC finding 1 -- the user's own "dull", third time of
					// asking -- and finding 2 ("the hover state is barely
					// perceptible"). Both are one defect: every state this
					// pill had differed from the last by a few percent of
					// WHITE, and a few percent of white on a near-black rail
					// is a difference nobody sees without a colour picker.
					// Every rung below now differs from its neighbour by an
					// accent TINT (a hue change, not an alpha change) or by
					// an outline ROLE change -- both survive a glance:
					//   closed, rest     SurfaceRaised + LineControl ring
					//   closed, hover    + Accent(0.14), ring -> AccentBase
					//   closed, pressed  + Accent(0.26), ring -> AccentBase
					//   open             Accent(0.22/0.28/0.34) + AccentBase
					//                    ring + a 3px accent tab bar
					// Role::LineControl (white 42%) is SPEC §7.1's own role
					// for "EVERY interactive boundary"; I5 drew the resting
					// ring in Role::Line (white 10%, "row separators ...
					// decorative"), which is the role for a thing you are
					// NOT meant to click. A closed header is a button, so it
					// now draws the button's boundary -- that alone is most
					// of why the resting pill stops dissolving into the rail.
					if ( bOpen )
					{
						// Fill + a full outline, not fill alone: exactly the
						// ListBox's own precedent (this guide's "The outline-
						// only look shipped first and read as under-
						// selected... the fill was added, keeping the
						// outline rather than replacing it").
						//
						// I5: even the OPEN pill answers hover/press -- it
						// stayed static under the pointer before, which read
						// as "a label", not "a button you could press
						// again". I6 raises all three rungs by 6 points so
						// the open tab clears its own hovered-closed
						// neighbour (0.14) by a comfortable margin at rest.
						const float flAccentA = bPressed ? 0.34f : ( bHovered ? 0.28f : 0.22f );
						Fill( rcPill, Accent( flAccentA ), flHdrRound );
						Outline( rcPill, Col( Role::AccentBase ), flHdrRound );
						// I6: the open tab's own accent bar -- the SAME 2px
						// accent state edge (SPEC §8.1) an ACTIVE area row
						// already draws, at the SAME x (both start at the
						// group indent, which is exactly the header pill's
						// left edge) -- so "the open category" and "the
						// selected module inside it" read as one continuous
						// accent column down the rail instead of as two
						// unrelated marks.
						//
						// I7 (2026-09-27): the user -- "the active indicator
						// on the left (colored vertical line) doesnt span
						// the full width of the category box" (their "width"
						// means the pill's own vertical extent, top to
						// bottom -- the line's own long axis). I6's bar was
						// inset by kXS top AND bottom "so it never fights
						// the pill's rounded corners", which is exactly what
						// made it read as cut short: an 8px gap at each end
						// of a 30px-tall pill is a third of the bar simply
						// missing. Fixed properly instead of removing the
						// inset outright (a flush 90-degree corner sitting
						// inside a ROUNDED pill corner draws a small square
						// nub poking past the pill's own curve): the bar now
						// runs the pill's full y0..y1 with its own left two
						// corners rounded at the SAME flHdrRound the pill
						// itself uses, so it traces the pill's rounding
						// exactly instead of stopping short of it. Right
						// corners stay square -- the bar's right edge is
						// 3px inside the pill, nowhere near a curve to match.
						Fill( { rcPill.x0, rcPill.y0, rcPill.x0 + Px( 3.0f ), rcPill.y1 },
						      Col( Role::AccentBase ), flHdrRound, ImDrawFlags_RoundCornersLeft );
					}
					else
					{
						// A flat "control box" tint at rest -- SPEC's own
						// Role::SurfaceRaised ("control boxes, inactive
						// segments") -- is what makes a closed header read
						// as a pressable tab rather than as plain text, even
						// before the chevron/icon gives it away.
						Fill( rcPill, Col( Role::SurfaceRaised ), flHdrRound );
						if ( bPressed )
							// A preview of what this header becomes on
							// release, so pressing already reads as "about
							// to open".
							Fill( rcPill, Accent( 0.26f ), flHdrRound );
						else if ( bHovered )
							// I6: an accent tint, NOT I5's white-13 wash.
							// An area row can afford a white wash because it
							// sits on the plain rail; a header pill already
							// carries SurfaceRaised's own 6% white beneath
							// it, so white-13-on-white-6 was exactly the
							// "only just" difference QC could not see.
							Fill( rcPill, Accent( 0.14f ), flHdrRound );
						// Touched -> the ring goes accent too, so even where
						// the fill is subtle the pointer's target is
						// unmistakable.
						Outline( rcPill, ( bHovered || bPressed ) ? Col( Role::AccentBase )
						                                         : Col( Role::LineControl ),
						         flHdrRound );
					}

					// I6: Role::TextPrimary (92%), not I5's TextLabel (68%)
					// -- QC finding 1 in one line. A category header drawing
					// DIMMER than the module labels it owns has the
					// hierarchy upside down; 92% is the kit's brightest text
					// role, one tier above even an ACTIVE module row's own
					// label, so a header is now the brightest thing in the
					// rail whether it is open or closed. The ICON keeps the
					// rail's existing state rule (AccentIcon on the open
					// group) so the accent still says WHICH one is open.
					const ImU32 colHdrIcon = bOpen ? Col( Role::AccentIcon ) : Col( Role::TextPrimary );
					const ImU32 colHdr     = Col( Role::TextPrimary );

					if ( bIcons )
					{
						// =============================================
						//  I6 (2026-09-27, post-QC round 3), findings 4a
						//  and 4b -- the icon rail's own category cells.
						// =============================================
						// 4a: the tiny corner chevron badge is GONE, not
						// re-inset again. I4 already moved it once and QC
						// still read it as "a clipped artifact ... on or
						// over the cell border" at four separate y's: a 6px
						// glyph parked in the corner of a 60px cell has no
						// inset at which it looks deliberate rather than
						// like something that fell off, because at that size
						// the mark carries no shape -- it is three lit
						// pixels near an edge. The cue it was meant to give
						// ("this button opens a group") is now carried by
						// the CELL, not by a badge on it.
						// 4b: that cell is a boxed PILL -- a tok::kXS inset
						// all round, filled and outlined by the exact same
						// state ladder the full-width header just ran (the
						// code above this branch is shared, which is the
						// point: one ladder, two rail widths). An area row
						// in icon mode draws a bare, unboxed, full-size
						// glyph on the plain rail, so "boxed = category,
						// bare = module" is now the hierarchy, readable
						// without reading a single glyph.
						// The group glyph is drawn a notch DOWN from an area
						// row's own tok::kIconBox (24 -> 20) so the pill it
						// sits in stays visible around it; the pill, not the
						// glyph, is what has to carry the weight here.
						const Icon *pGroupIcon = IconForRailGroup( eGroup );
						if ( pGroupIcon )
							glyph::RailIcon( *pGroupIcon,
								ImVec2( ( rcHdr.x0 + rcHdr.x1 ) * 0.5f, ( rcHdr.y0 + rcHdr.y1 ) * 0.5f ),
								Px( 20.0f ), colHdrIcon );

						// Warning badge on the icon's top-right: the name is
						// hidden in this rail, so the dot rides on the icon.
						if ( bGroupWarns[ (size_t)eGroup ] )
							glyph::WarnDot( ImVec2( rcHdr.x1 - Px( 11.0f ), rcHdr.y0 + Px( 11.0f ) ), Px( 8.0f ) );

						if ( bHovered )
						{
							// I4 (2026-09-27, post-QC finding 2): plain
							// ImGui::SetTooltip() inherits whatever style
							// vars are on the stack at the point it is
							// called -- and the ##e2slab window below pushes
							// WindowPadding(0,0) for its own chrome and does
							// not pop it until after ImGui::End(), so this,
							// the first tooltip caller anywhere inside the
							// slab, rendered as an unpadded 1px box instead
							// of the guide's own Tooltips spec ("solid panel
							// rgba(6,8,10,.94), 1px rgba(255,255,255,.12)
							// border"). Scoping real padding/colours here
							// (rather than reworking the slab's push/pop
							// pairing, out of this fix's scope) keeps the
							// correction local to the one caller that needs
							// it. SetNextWindowPos() anchored off `rc.x1`
							// (the rail's own right edge, not rcHdr's)
							// parks it clear of the rail entirely, vertically
							// centred on the hovered icon, rather than
							// following the mouse into the icon's own cell.
							ImGui::SetNextWindowPos(
								ImVec2( rc.x1 + Px( tok::kS ), ( rcHdr.y0 + rcHdr.y1 ) * 0.5f ),
								ImGuiCond_Always, ImVec2( 0.0f, 0.5f ) );
							ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( Px( 8.0f ), Px( 6.0f ) ) );
							ImGui::PushStyleColor( ImGuiCol_PopupBg, IM_COL32( 6, 8, 10, 240 ) );
							ImGui::PushStyleColor( ImGuiCol_Border, IM_COL32( 255, 255, 255, 31 ) );
							ImGui::BeginTooltip();
							ImGui::TextUnformatted( RailGroupName( eGroup ) );
							ImGui::EndTooltip();
							ImGui::PopStyleColor( 2 );
							ImGui::PopStyleVar();
						}
					}
					else
					{
						const float flCy = ( rcHdr.y0 + rcHdr.y1 ) * 0.5f;

						// =============================================
						//  I6 (2026-09-27, post-QC round 3), finding 3:
						//  ONE icon column and ONE label column, shared
						//  by the header and the rows it owns.
						// =============================================
						// QC measured "header icons at x~177 with text at
						// x~197, module icons at x~180 with text at x~204:
						// a 3-7px stagger down the whole rail". Both causes
						// are here. (a) I5 drew the header glyph at 18px
						// against an area row's 24px tok::kIconBox, so two
						// glyphs whose BOXES started at the same x had
						// centres 3px apart and labels 6px apart; kHeaderH
						// was raised (Registry.h) precisely so the header can
						// afford the rows' own box -- I6 to 30, I8
						// (2026-09-27) on to kItemH itself (40) so the pill
						// is not just tall enough to fit the icon box but
						// exactly as tall as the row it sits above (the
						// user: "the individual categories seem kind of
						// small, tallness-wise, compared to the actual tabs
						// below them"). (b) the chevron sat BEFORE the icon
						// and ate part of the left pad.
						//
						// So: the header's icon box is now literally the
						// same arithmetic the item lambda below runs --
						//   x0 = <pill/indent left edge> + flPadX,
						//   box = tok::kIconBox wide, glyph centred in it,
						//   label at x0 + tok::kIconBox + tok::kM
						// -- and, since the header pill's own inset
						// (flHdrInset) equals the rows' own flGroupIndent
						// (both Px(tok::kS)), the two columns coincide
						// EXACTLY rather than nearly. Not an intentional
						// offset: a category and its modules reading off one
						// left edge is what makes the rail a list rather
						// than a stack of unrelated bands.
						const float  flIconBox  = Px( tok::kIconBox );
						const float  flIconX0   = rcHdr.x0 + flPadX;
						const Icon  *pGroupIcon = IconForRailGroup( eGroup );
						if ( pGroupIcon )
							glyph::RailIcon( *pGroupIcon,
								ImVec2( flIconX0 + flIconBox * 0.5f, flCy ), Px( 20.0f ), colHdrIcon );

						// ▸ collapsed / ▾ open -- the same drawn-chevron
						// disclosure convention DrawAffordance() already
						// uses for an inline-expandable row (D20.3): right
						// while closed, down while open. I6 moves it from
						// the pill's LEFT edge to its RIGHT edge: on the
						// left it occupied the very column the icon column
						// above had to start in (finding 3), and on the
						// right it matches the disclosure convention every
						// other expandable thing in the kit already uses.
						const float flChevron = Px( 10.0f );
						glyph::Chevron( ImVec2( rcHdr.x1 - Px( tok::kM ) - flChevron * 0.5f, flCy ),
						                flChevron, bOpen ? glyph::Dir::Down : glyph::Dir::Right, colHdrIcon );

						// I6: TypeRole::Title (Mono 600 14.5 UPPER), not
						// Section (Mono 500 13.5). QC asked for headers
						// "stronger in weight or size" than the module
						// labels; this is both -- a heavier weight AND a
						// bigger size than I5's Section -- and it is the
						// role SPEC already gives to "slab title, region
						// titles", which is exactly the tier a rail
						// category sits at. Nothing hard-coded: the whole
						// change is which existing TypeRole is named.
						const float flLabelX0 = flIconX0 + flIconBox + Px( tok::kM );
						Label( { flLabelX0, rcHdr.y0, rcHdr.x1 - Px( tok::kM ) - flChevron, rcHdr.y1 },
						       TypeRole::Title, colHdr, RailGroupName( eGroup ) );

						// The dot sits right after the name, clear of the
						// chevron, so the heading's width never changes.
						if ( bGroupWarns[ (size_t)eGroup ] )
						{
							const float flNameW = MeasureText( TypeRole::Title, RailGroupName( eGroup ) ).x;
							const float flWx = std::min( flLabelX0 + flNameW + Px( tok::kM ) + Px( 7.0f ),
							                             rcHdr.x1 - Px( tok::kM ) - flChevron - Px( tok::kM ) - Px( 7.0f ) );
							glyph::WarnDot( ImVec2( flWx, flCy ), Px( 9.0f ) );
						}
					}
				},
				[ & ]( size_t i, const Area &area, float yRaw, float flVisibleH )
			{
				const float y = yRaw - s_flRailScroll;
				const Rect rcItem { rc.x0, y, rc.x1, y + flItemH };
				const bool bActive = ( &area == SelectedArea() );

				// I5 (2026-09-27): a row the accordion's own animation has
				// only partly revealed (growing) or is about to hide
				// (shrinking) is drawn -- clipped to however much of it is
				// currently on screen -- but is not interactive:
				// "hit-testing only for fully visible rows", the simpler of
				// the two options this task's own brief offered. Nothing
				// else needs to know: StepArea()/keyboard nav walk the REST
				// layout (VisibleRailAreas()), never this draw pass, so a
				// mid-animation frame is never the one a Down-arrow or a
				// palette jump has to reason about.
				const bool bFullyVisible = flVisibleH >= flItemH - 0.5f;
				bool       bHovered      = false;

				if ( bFullyVisible )
				{
					ImGui::SetCursorScreenPos( ImVec2( rcItem.x0, rcItem.y0 ) );
					ImGui::PushID( (int)i );
					if ( ImGui::InvisibleButton( "##railitem", ImVec2( rcItem.Width(), rcItem.Height() ) ) )
					{
						SetSelectedArea( area.Id() );
						Select( nullptr );          // a new category starts at Overview
						s_eFocusRegion = Region::Sheet;
					}
					bHovered = ImGui::IsItemHovered();
					ImGui::PopID();
				}

				// A partially-revealed row still needs its own clip -- the
				// outer PushClipRect at the top of this function bounds the
				// whole rail, not this one row's currently-animated slice
				// of it -- so its icon/label do not draw past whatever
				// sliver flVisibleH allows, which is what makes the reveal
				// read as a smooth wipe rather than a row popping in whole.
				const bool bRowClipped = !bFullyVisible;
				if ( bRowClipped )
					ImGui::PushClipRect( ImVec2( rcItem.x0, rcItem.y0 ),
					                     ImVec2( rcItem.x1, rcItem.y0 + flVisibleH ), true );

				// I3 (2026-09-27, post-QC finding 1: "child rows visually
				// belong to [the open group] (e.g. a subtle indent)"). Every
				// row on screen already belongs to the one open group --
				// VisibleRailAreas()/the Walk's own gate guarantee that --
				// so indenting is unconditional here, not a per-row
				// decision. The indent matches the header pill's OWN inset
				// (flHdrInset in the section lambda above) so a row's
				// content lines up under its header's left edge exactly,
				// reading as "these rows are inside that tab" rather than
				// merely below it. Icon mode is unchanged (0): a 60px
				// column already centres its glyph in the full slot, same
				// as the header buttons above it, and has no room to spare
				// for a second margin.
				const float flGroupIndent = bIcons ? 0.0f : Px( tok::kS );

				// Both washes below stop one Hairline() short of rc.x1 rather
				// than filling the item's full width: that column is the
				// divider's, drawn once at the very end of this function over
				// the PLAIN rail background. Reaching the wash into it would
				// leave a translucent-over-translucent result that depends on
				// which colour sat underneath -- accent-tinted for the
				// selected row, plain for every other -- which is what made
				// the divider "coloured according to the backdrop" beside a
				// selected entry (the user's report). Insetting the wash
				// keeps that backdrop the same rail colour everywhere, so the
				// one draw of the divider composites identically regardless
				// of which row, if any, is selected or hovered.
				const Rect rcWash { rcItem.x0 + flGroupIndent, rcItem.y0, rc.x1 - Hairline(), rcItem.y1 };
				if ( bActive )
				{
					Fill( rcWash, Accent( 0.10f ) );
					// The 2px accent left edge "survives the icon collapse"
					// (SPEC §8.1) -- so it is drawn from the item's rect,
					// which both rail widths share, and never from a
					// per-mode constant. Moved in by the same indent as the
					// wash above it (2026-09-27) so it sits against the
					// icon/label it flags rather than dangling in the new
					// margin next to nothing.
					Fill( { rcItem.x0 + flGroupIndent, rcItem.y0, rcItem.x0 + flGroupIndent + Px( 2.0f ), rcItem.y1 }, Col( Role::AccentBase ) );
				}
				else if ( bHovered )
				{
					Fill( rcWash, IM_COL32( 255, 255, 255, 13 ) );
				}

				// SPEC §8.0's icon set (D20.1). The rail drew the area
				// title's INITIAL until now, which the pre-P5 shell test
				// found unusable the moment the ladder collapses the rail:
				// with the label gone, Mixer/Monitor are both `M`,
				// Profiles/Per-game both `P` and Shaders/Shell both `S`, so
				// three of eleven areas were unidentifiable at 1.5x and
				// above -- in the one state where the mark carries the
				// entire meaning of the item.
				//
				// The icon inherits the item's colour rather than owning
				// one: "TextLabel at rest, AccentIcon when the item is
				// active, so the icon is one of the accent's state jobs
				// (§7.7) and not decoration".
				const ImU32 colIcon = bActive ? Col( Role::AccentIcon ) : Col( Role::TextLabel );
				const float flIcon  = Px( tok::kIconBox );
				const Icon *pIcon   = IconFor( area.Id().c_str() );

				// An area with no glyph falls back to its initial -- the old
				// behaviour, for that one item. See Icons.h: a forgotten
				// icon must not remove an area from the rail.
				const char szInitial[ 2 ] = { area.Title().empty() ? '?' : area.Title()[ 0 ], '\0' };

				const auto DrawMark = [ & ]( const Rect &rcBox ) {
					if ( pIcon )
						glyph::RailIcon( *pIcon,
							ImVec2( ( rcBox.x0 + rcBox.x1 ) * 0.5f, ( rcBox.y0 + rcBox.y1 ) * 0.5f ),
							flIcon, colIcon );
					else
						Label( rcBox, TypeRole::Title, colIcon, szInitial, TextAlign::Center );
				};

				const bool bAreaWarns = area.Warns();
				if ( bIcons )
				{
					DrawMark( { rcItem.x0, rcItem.y0, rcItem.x1, rcItem.y1 } );
					if ( bAreaWarns )
						glyph::WarnDot( ImVec2( rcItem.x1 - Px( 11.0f ), rcItem.y0 + Px( 11.0f ) ), Px( 8.0f ) );
				}
				else
				{
					const float flX0 = rcItem.x0 + flGroupIndent + flPadX;
					DrawMark( { flX0, rcItem.y0, flX0 + flIcon, rcItem.y1 } );
					Label( { flX0 + flIcon + Px( tok::kM ), rcItem.y0, rcItem.x1 - Px( tok::kM ), rcItem.y1 },
					       TypeRole::Label, bActive ? Col( Role::TextPrimary ) : Col( Role::TextLabel ),
					       area.Title().c_str() );
					if ( bAreaWarns )
					{
						const float flLabelX = flX0 + flIcon + Px( tok::kM );
						const float flNameW  = MeasureText( TypeRole::Label, area.Title().c_str() ).x;
						const float flWx = std::min( flLabelX + flNameW + Px( tok::kM ) + Px( 6.0f ),
						                             rcItem.x1 - Px( tok::kM ) - Px( 6.0f ) );
						glyph::WarnDot( ImVec2( flWx, ( rcItem.y0 + rcItem.y1 ) * 0.5f ), Px( 8.0f ) );
					}
				}

				if ( bRowClipped )
					ImGui::PopClipRect();
			} );

			ImGui::PopClipRect();

			// The rail/sheet divider (moved here 2026-09-14 -- see the
			// comment at the top of this function). Drawn AFTER every row's
			// own fill (the active row's Accent(0.10f) band and the hovered
			// row's wash both span the row's full width, this column
			// included), so the divider is always the top-most thing at this
			// x regardless of which row -- if any -- is selected or hovered.
			// It does not need the clip rect above: it is not part of the
			// scrolling item list, and its own extent (rc.y0..rc.y1) never
			// depends on scroll.
			VLine( rc.x1 - Hairline(), rc.y0, rc.y1, Col( Role::LineRegion ) );

			// A scrollable rail says so: a thumb proportional to the visible
			// fraction, on the rail's own divider line. Without it the only
			// cue that Shell exists below the fold is pressing Down.
			if ( flMaxScroll > 0.0f )
			{
				const float flTrackX = rc.x1 - Px( 3.0f );
				const float flFrac   = rc.Height() / flContentH;
				const float flThumbH = std::max( Px( 24.0f ), rc.Height() * flFrac );
				const float flThumbY = rc.y0 + ( rc.Height() - flThumbH )
				                     * ( s_flRailScroll / flMaxScroll );
				Fill( { flTrackX, flThumbY, flTrackX + Px( 2.0f ), flThumbY + flThumbH },
				      Accent( 0.45f ) );
			}
		}

		// =================================================================
		//  Region 2 -- the sheet (SPEC §8.1)
		// =================================================================
		void DrawSheetHead( const Rect &rc, const Area *pArea, bool bInspectorHidden )
		{
			HLine( rc.x0, rc.x1, rc.y1 - Hairline(), Col( Role::LineRegion ) );

			char szCrumb[ 160 ];
			// D18: SPEC §6.3 asks the explanation page for "a back crumb".
			// It is the same crumb with one more segment, not a second
			// header -- so the page reads as somewhere you navigated TO, and
			// the way back is legible from the screen.
			//
			// D26: the crumb used to advertise `Esc back`, and Esc now closes
			// the overlay instead of unwinding a level. The key that opened
			// the page is a TOGGLE, so it is also the key that leaves it --
			// which is what the crumb names now. A crumb that still said
			// "Esc" would be a label promising the one thing Esc no longer
			// does, on the screen where that is most expensive.
			const Entry *pExplained = s_bExplainPage ? SelectedEntry() : nullptr;
			if ( pExplained )
				snprintf( szCrumb, sizeof( szCrumb ), "%s  /  %s  /  %s   -   ^/ back",
					pArea ? RailGroupName( RailGroupFor( *pArea ) ) : "",
					pArea ? pArea->Title().c_str() : "",
					pExplained->Title().c_str() );
			else
				snprintf( szCrumb, sizeof( szCrumb ), "%s  /  %s",
					pArea ? RailGroupName( RailGroupFor( *pArea ) ) : "",
					pArea ? pArea->Title().c_str() : "" );
			Label( { rc.x0 + Px( tok::kSheetPad ), rc.y0, rc.x1 - Px( tok::kSheetPad ), rc.y1 },
			       TypeRole::Section, Col( Role::TextPrimary ), szCrumb );

			if ( pArea )
			{
				// SPEC §8.1's header, and §1.1's D9 amendment naming exactly
				// what may live here: "the breadcrumb, the `differs N` chip,
				// and the `inspector hidden` chip -- never a live line-count,
				// a row-height count, a column count, a ladder-step number,
				// or a raw pixel-budget readout". The breadcrumb and the
				// layer badge shipped; the two chips did not, so a sheet
				// could not answer "have I changed anything here" without
				// scanning every row's state edge, and a hidden Inspector
				// announced itself only by the spine.
				//
				// `differs` is counted here from the area's own entries and
				// their params, on the rail counter's rule (SPEC §8.1: "the
				// counter means exactly one thing" -- a number nobody types
				// is a number that cannot lie about what it counts).
				int nDiffers = 0;
				for ( size_t i = 0; i < pArea->EntryCount(); ++i )
				{
					const Entry &e = pArea->EntryAt( i );
					if ( e.HasDefault() && !e.IsAtDefault() )
						nDiffers++;
					for ( size_t p = 0; p < e.ParamCount(); ++p )
					{
						const Parameter &pa = e.ParamAt( p );
						if ( pa.HasDefault() && !pa.IsAtDefault() )
							nDiffers++;
					}
				}

				std::string sChips;
				if ( bInspectorHidden )
					sChips = "inspector hidden";
				if ( nDiffers )
				{
					if ( !sChips.empty() )
						sChips += "   ";
					sChips += "differs " + std::to_string( nDiffers );
				}

				// Two labels, not one string, because the badge is the
				// area's own text and the chips are the shell's -- and the
				// badge keeps the right edge it has always had.
				const std::string sBadge = pArea->BadgeText();
				float flRight = rc.x1 - Px( tok::kSheetPad );
				if ( !sBadge.empty() )
				{
					Label( { rc.x0, rc.y0, flRight, rc.y1 },
					       TypeRole::Meta, Col( Role::TextMeta ), sBadge.c_str(), TextAlign::Right );
					flRight -= MeasureText( TypeRole::Meta, sBadge.c_str() ).x + Px( tok::kL );
				}
				if ( !sChips.empty() )
					Label( { rc.x0, rc.y0, flRight, rc.y1 },
					       TypeRole::Meta, Col( Role::TextMeta ), sChips.c_str(), TextAlign::Right );
			}
		}

		void DrawSheetFoot( const Rect &rc )
		{
			HLine( rc.x0, rc.x1, rc.y0, Col( Role::LineRegion ) );

			const Rect  rcText  = { rc.x0 + Px( tok::kSheetPad ), rc.y0,
			                        rc.x1 - Px( tok::kSheetPad ), rc.y1 };

			// Issue #97: this used to be the shell's navigation-key legend
			// (^K search, ^I inspector, ^/ explain, Tab region, Esc close),
			// responsive across five forms as the sheet narrowed. Those
			// hints are gone now, leaving only the one chord that opens the
			// Launcher -- one fixed form, so the width-driven fallback that
			// picked among several forms goes with it.
			static const char *const pszLegend = "L Ctrl + R Shift  launcher";

			Label( rcText, TypeRole::Meta, Col( Role::TextMeta ), pszLegend );
		}

		// =================================================================
		//  The row painter -- SPEC §2.2's grammar, one implementation
		// =================================================================
		// SPEC §3.13's disabled treatment ("row x 0.55") is applied with
		// ui::ScopedDim, which sits under Col()/Accent() in Colors.cpp rather
		// than at the call sites here -- see Colors.h for why the control
		// atoms cannot be dimmed any other way.

		// The value string for a row, with SPEC §2.3's two modifiers applied
		// in the order the spec states them: ZeroMeans replaces the whole
		// string (0 is a WORD -- "Unlimited", not "0 fps"), and the unit is
		// appended, never baked into the value by a call site. index.html's
		// rule, verbatim: "units are declared with `u`, never baked into the
		// value string."
		//
		// Templated over Entry and Parameter deliberately. They are distinct
		// TYPES on purpose -- that is what makes "a Param owning a Param"
		// unsayable (Registry.h) -- but SPEC §5.3 requires a Param to render
		// identically to the Entry it could be promoted into. One function
		// over both is what guarantees that; two functions would be two things
		// to keep in step, and they would drift.
		template <typename TDecl>
		std::string FormatDeclValue( const TDecl &decl )
		{
			if ( !decl.Binding().IsBound() )
				return {};
			const Value v = decl.Binding().Get();

			if ( !decl.ZeroWord().empty() )
			{
				const bool bZero =
					( std::holds_alternative<int>( v )   && std::get<int>( v ) == 0 ) ||
					( std::holds_alternative<float>( v ) && std::get<float>( v ) == 0.0f );
				if ( bZero )
					return decl.ZeroWord();
			}

			if constexpr ( std::is_same_v<TDecl, Entry> )
			{
				if ( decl.ValueTextOf() )
					return decl.ValueTextOf()( v );
			}

			std::string s = ValueToString( v );
			if ( !decl.Unit().empty() )
				s += " " + decl.Unit();
			return s;
		}

		// Request #14 (2026-09-05): a Stepper's number is being TYPED into.
		// The same one bit of state Text uses (s_sEditingText), keyed the same
		// way, so Esc, the keyboard guard and ResetTransient() already treat
		// a Stepper mid-edit exactly like a Text mid-edit without a second
		// variable to keep in step.
		//
		// `eRegion` is required, not defaulted: the Sheet row and the
		// Inspector's own-row copy of a selected Entry share one Id(), so
		// the id alone cannot say WHICH copy's field is open -- see
		// s_eEditingRegion's own comment for the bug this closes.
		template <typename TDecl>
		bool IsTypingInto( const TDecl &decl, Region eRegion )
		{
			return decl.GetKind() == Kind::Stepper && s_sEditingText == decl.Id() &&
			       s_eEditingRegion == eRegion;
		}

		// The value column, for the three row painters (sheet row, inline
		// param, Inspector param): ONE split and ONE value label, so the
		// three cannot lay the column out differently. Returns the two rects
		// the split produced; the caller draws its own title into *prcLabel
		// (its colour depends on selection, which only the caller knows) and
		// hands *prcValue to DrawSharedControl() so a Stepper can make the
		// number a target.
		//
		// While a Stepper is being typed into, the column is the atom's: the
		// split is sized to the FIELD (controls::StepperEditWidthPx, the
		// same measurement the atom lays out against) and no label is drawn,
		// so the field replaces the number in place and the row's height
		// and label never move.
		float ValueAnchorPx( Kind eKind, const RowCtx &row );   // defined with the row painters below

		template <typename TDecl>
		void SplitValueColumn( const TDecl &decl, const std::string &sValue, const RowCtx &row,
		                       Region eRegion, ImRect *prcLabel, ImRect *prcValue )
		{
			const bool bTyping = IsTypingInto( decl, eRegion );
			float flValueW = 0.0f;
			if ( bTyping )
				flValueW = controls::StepperEditWidthPx( decl.Unit().c_str() );
			else if ( decl.UsesValue() && !sValue.empty() )
				flValueW = MeasureText( TypeRole::Value, sValue.c_str() ).x;

			row.SplitLabelZone( flValueW, ValueAnchorPx( decl.GetKind(), row ), prcLabel, prcValue );

			if ( !bTyping && flValueW > 0.0f )
				Label( { prcValue->Min.x, prcValue->Min.y, prcValue->Max.x, prcValue->Max.y },
				       TypeRole::Value, Col( Role::TextPrimary ),
				       sValue.c_str(), TextAlign::Right );
		}

		// The four kinds an Entry and a Parameter both have. Entry-only kinds
		// (Action, Facts, Meter, Composite) stay in DrawEntryRow, because a
		// Parameter cannot be one and the type system should keep saying so.
		//
		// A Slider's INT-vs-FLOAT form is decided by what the binding actually
		// holds, never by a second declaration -- the same rule that makes the
		// slider handle come from SliderBehavior() rather than a constant
		// (Controls.h). A caller cannot declare an int slider and bind a float.
		template <typename TDecl>
		bool DrawSharedControl( const TDecl &decl, const RowCtx &row, const char *pszId,
		                        const std::string &sPopupKey, Region eRegion, int nBankChip = -1,
		                        const ImRect *prcValue = nullptr )
		{
			if ( !decl.Binding().IsBound() )
				return false;

			const Value v = decl.Binding().Get();
			switch ( decl.GetKind() )
			{
				case Kind::Switch:
				{
					bool b = std::holds_alternative<bool>( v ) && std::get<bool>( v );
					if ( controls::Switch( row, pszId, &b ) )
					{
						decl.Binding().Set( Value{ b } );
						return true;
					}
					return false;
				}
				case Kind::Slider:
				{
					if ( std::holds_alternative<int>( v ) )
					{
						int n = std::get<int>( v );
						const int nDef = std::holds_alternative<int>( decl.DefaultValue() )
							? std::get<int>( decl.DefaultValue() ) : 0;
						if ( controls::SliderInt( row, pszId, &n, (int)decl.Lo(), (int)decl.Hi(),
							nDef, std::holds_alternative<int>( decl.DefaultValue() ) ) )
						{
							decl.Binding().Set( Value{ n } );
							return true;
						}
						return false;
					}
					float f = std::holds_alternative<float>( v ) ? std::get<float>( v ) : 0.0f;
					const bool bHasDef = std::holds_alternative<float>( decl.DefaultValue() );
					const float flDef = bHasDef ? std::get<float>( decl.DefaultValue() ) : 0.0f;
					if ( controls::Slider( row, pszId, &f, decl.Lo(), decl.Hi(), flDef, bHasDef ) )
					{
						decl.Binding().Set( Value{ f } );
						return true;
					}
					return false;
				}
				case Kind::Stepper:
				{
					int n = std::holds_alternative<int>( v ) ? std::get<int>( v ) : 0;
					const int nStep = decl.StepSize() > 0.0f ? (int)decl.StepSize() : 1;
					// Typed entry (request #14) rides on Text's one bit of
					// editing state, keyed identically, and a typed value
					// commits through the SAME Binding().Set() the buttons
					// use -- so persistence, force_repaint and a derived
					// row (display.resolution.width's aspect lock) cannot
					// tell the two apart. Only a host that split a value
					// column can offer it; the palette has none.
					//
					// Region-qualified, same as s_sOpenDropdown's own check
					// below: the Sheet's row and the Inspector's own-row copy
					// of a selected Entry render with the IDENTICAL Id() --
					// comparing the id alone let whichever copy's field
					// opened THIS frame read back as open for the OTHER
					// copy too, drawn moments later, which stole the actual
					// ImGui keyboard focus. See s_eEditingRegion's comment.
					bool bEditing = ( s_sEditingText == sPopupKey && s_eEditingRegion == eRegion );
					controls::StepperEdit edit;
					edit.rcValue   = prcValue ? *prcValue : ImRect();
					edit.pbEditing = &bEditing;
					edit.pszUnit   = decl.Unit().c_str();
					bool bChanged = false;
					if ( controls::Stepper( row, pszId, &n, (int)decl.Lo(), (int)decl.Hi(), nStep,
						prcValue ? &edit : nullptr ) )
					{
						decl.Binding().Set( Value{ n } );
						bChanged = true;
					}
					if ( bEditing )
					{
						s_sEditingText   = sPopupKey;
						s_eEditingRegion = eRegion;
					}
					else if ( s_sEditingText == sPopupKey && s_eEditingRegion == eRegion )
						s_sEditingText.clear();
					return bChanged;
				}
				case Kind::Choice:
				{
					int n = std::holds_alternative<int>( v ) ? std::get<int>( v ) : 0;

					// Profiles v2 dropdown (2026-09-06): Registry.h's
					// Entry::Dropdown() presentation flag. A forced dropdown
					// owns its popup entirely inside Controls.cpp -- open
					// state, anchor, the pending commit -- rather than
					// through the s_sOpenDropdown machinery below, which
					// stays exactly as it was for the auto-downgrade case.
					// See controls::Dropdown()'s own header comment for why
					// the two mechanisms are kept apart rather than unified.
					if ( decl.DropdownStyle() )
					{
						const bool bRowSelected = ( eRegion == Region::Sheet ) &&
							SelectedEntry() && SelectedEntry()->Id() == sPopupKey;
						const controls::DropdownResult res = controls::Dropdown(
							row, pszId, &n, decl.Options().data(), decl.Options().size(), bRowSelected );
						if ( res.bChanged )
						{
							decl.Binding().Set( Value{ n } );
							return true;
						}
						return false;
					}

					// Region-qualified: see s_eOpenDropdownRegion. Without the
					// region half, the Sheet's copy of a selected Choice and
					// the Inspector's copy of the SAME entry -- drawn every
					// frame that entry is selected -- would both read as
					// "open" off the one shared id.
					const bool bOpen = ( s_sOpenDropdown == sPopupKey &&
					                     s_eOpenDropdownRegion == eRegion );
					const controls::ChoiceResult res = controls::Choice(
						row, pszId, &n, decl.Options().data(), decl.Options().size(), bOpen,
						decl.SegmentedStyle() );

					if ( res.bChanged )
					{
						decl.Binding().Set( Value{ n } );
						return true;
					}
					if ( !res.bSegmented )
					{
						// This row IS a dropdown this frame -- recorded so
						// the keyboard can tell, next frame, whether Enter
						// here should open a popup. See s_DropdownRows.
						s_DropdownRowsBuild.push_back( sPopupKey );

						if ( res.bWantsPopup && !bOpen )
						{
							// Opening only. Closing an ALREADY-open list is
							// DismissOpenDropdownOnOutsideClick()'s job now,
							// decided and swallowed before any row (this one
							// included) is drawn -- so a press on this same
							// control while its own list is open never
							// reaches here as a press at all: the control's
							// rect does not overlap its own list's, the
							// dismiss check ran first this frame, and it
							// already ate that click. See that function for
							// the ordering bug this replaces (the row line
							// and the collapsed control used to be immune to
							// closing, from either route).
							s_sOpenDropdown = sPopupKey;
							s_eOpenDropdownRegion = eRegion;
							s_nPopupFocus = -1;
						}

						// D18: the OPEN dropdown's list is not drawn here.
						// This records where it belongs; DrawDropdownList()
						// paints it after the slab window has closed.
						//
						// WHY IT MOVED. This used to be an ImGui popup
						// (OpenPopup / BeginPopup) and the list NEVER
						// APPEARED -- the caret lit up, the state was right,
						// and nothing was on screen. ImGui closes a popup
						// whose parent is not the focused window, and the
						// slab carries ImGuiWindowFlags_NoBringToFrontOnFocus
						// precisely so it can never come forward, so the
						// popup was opened and closed again every frame.
						// That is the SAME trap the palette hit and
						// documented (see DrawPalette's call site) -- and it
						// went unnoticed here because opening a dropdown
						// needed a click, which this project is forbidden to
						// synthesise, so no test and no screenshot had ever
						// opened one.
						if ( s_sOpenDropdown == sPopupKey && s_eOpenDropdownRegion == eRegion )
						{
							const ImRect rcRow = row.Bounds();
							s_rcDropdownAnchor = { rcRow.Min.x, rcRow.Min.y,
							                       rcRow.Max.x, rcRow.Max.y };
							s_pDropdownOptions = &decl.Options();
							s_nDropdownValue   = n;
						}
					}
					return false;
				}
				case Kind::Bank:
				{
					// The mask travels as an int because Value has no
					// unsigned alternative; the atom wants uint32_t. One
					// conversion each way, in the one place that knows both.
					uint32_t nMask = (uint32_t)( std::holds_alternative<int>( v ) ? std::get<int>( v ) : 0 );
					if ( controls::Bank( row, pszId, &nMask,
						decl.Options().data(), decl.Options().size(), nBankChip ) )
					{
						decl.Binding().Set( Value{ (int)nMask } );
						return true;
					}
					return false;
				}
				case Kind::Text:
				{
					std::string s = std::holds_alternative<std::string>( v )
						? std::get<std::string>( v ) : std::string();

					// Entry::Chord(): a Kind::Text row whose value is a key
					// chord, drawn as a capture chip instead of an input
					// field. Still the same string binding underneath, so
					// overlay_e2_set/get, the palette and reset all keep
					// working on it unchanged -- see Registry.h's Chord().
					//
					// The atom reports the PRESS; arming (and disarming) the
					// capture is Keybinds.cpp's, because the swallowing that
					// makes a capture safe happens on the wlserver thread and
					// no atom can reach it.
					if constexpr ( std::is_same_v<TDecl, Entry> )
					{
						if ( decl.ChordStyle() )
						{
							// Every chip bound to the armed action shows the
							// capture -- the Keybinds copy and the feature
							// tab's own copy of a row are the same chord.
							gamescope::keybinds::Action eArmed{};
							const bool bCapturing =
								gamescope::keybinds::CaptureActive( &eArmed ) &&
								decl.ChordAction() == gamescope::keybinds::Info( eArmed ).pszId;
							if ( controls::Chord( row, pszId, s.c_str(), bCapturing ) )
							{
								if ( bCapturing )
									gamescope::keybinds::CancelCapture();
								else if ( const auto oAction =
										gamescope::keybinds::ActionFromId( decl.ChordAction() ) )
									gamescope::keybinds::BeginCapture( *oAction );
							}
							return false;
						}
					}
					// Region-qualified for the same reason the Stepper case
					// above is -- see s_eEditingRegion's comment.
					bool bEditing = ( s_sEditingText == sPopupKey && s_eEditingRegion == eRegion );
					if ( controls::Text( row, pszId, &s, &bEditing ) )
					{
						decl.Binding().Set( Value{ s } );
						// Fall through to the state sync below rather than
						// returning early: the atom can commit a value and
						// close the field on the same frame.
					}
					if ( bEditing )
					{
						s_sEditingText   = sPopupKey;
						s_eEditingRegion = eRegion;
					}
					else if ( s_sEditingText == sPopupKey && s_eEditingRegion == eRegion )
						s_sEditingText.clear();
					return false;
				}
				default:
					return false;
			}
		}

		// SPEC §1's state-edge slot: "2px, at x=0 -- Accent / Accent@45% /
		// nothing". One slot, three values, and this function is the only
		// place that decides which.
		//
		// THIS IS D6's OTHER HALF. D6 chose exactly ONE encoding of "differs
		// from default" on the sheet -- this edge -- and deleted the other
		// two: the accent-recoloured value (which competed with the accent's
		// live/active job) and the reset dot (which DISPLACED the depth
		// chevron, so a row that both differed and had depth stopped
		// advertising its depth). The reset action moved to the Inspector,
		// and was built in P3b; the edge was not, which left the decision
		// half-implemented -- the sheet could not show which rows had
		// anything to reset, so "what have I changed here" was unanswerable
		// without opening every row in turn. The edge is the only one of the
		// three encodings that SCANS VERTICALLY, which is the whole reason
		// D6 kept it.
		//
		// Selection outranks differs because the two share the slot. A
		// selected row that also differs reads as selected, and the
		// Inspector it just opened is already showing the reset link.
		//
		// TEMPLATED over the declaration type (D20.3) so a Parameter drawn
		// inline in the Sheet gets the same edge from the same rule. D6's
		// amendment requires precisely that -- "the same rule now applies
		// uniformly to Params rendered inline in the Sheet (§6.3): they
		// gained the accent edge they never had" -- and a second copy of two
		// lines is exactly how two encodings of one state come back.
		template <typename TDecl>
		ImU32 StateEdgeColor( const TDecl &decl, bool bSelected )
		{
			if ( bSelected )
				return Col( Role::AccentBase );
			if ( decl.HasDefault() && !decl.IsAtDefault() )
				return Accent( 0.45f );
			return 0;
		}

		// =================================================================
		//  Composites -- SPEC §4.2's band
		// =================================================================
		// How many 44-tall lines a declaration occupies. ONE for every row in
		// the taxonomy; n for a Composite, and that n comes from Band.cpp's
		// kSpecs table rather than from anything a call site said (SPEC §4.2
		// clause 1: "n x 44, n in {2,3}. Nothing else.").
		//
		// Every place that advances a y cursor past a declaration goes
		// through this, so the sheet and the Inspector cannot disagree about
		// how tall a band is.
		int LinesFor( const Entry &entry )
		{
			// A Note's height is not a whole number of rows (NoteHeightPx() below);
			// this is its weight for the column packing: its height in rows, rounded up.
			if ( entry.IsNote() )
				return ( entry.NoteLines() + 2 ) / 2;
			if ( entry.GetKind() != Kind::Composite )
				return 1;
			// A List with a second verb strip is one line taller (Band.cpp), and
			// its own spec decides: Tokens.h's max was sized for one strip.
			const BandSpec spec = Band( entry.GetCompositeKind(), entry.ListStripCount() );
			return ImClamp( spec.nLines, tok::kBandMinLines,
			                spec.bSpansRow ? tok::kListBandLines + 1 : tok::kBandMaxLines );
		}

		// A Note (Kind::Note) is one 44-unit row plus one text line per extra line it
		// reserves, so Lines( 1 ) is exactly a row. Fixed by the declaration, never by
		// the text: the rows below must not move when the text changes.
		float NoteHeightPx( const Entry &entry )
		{
			return Px( tok::kRowH ) + (float)( entry.NoteLines() - 1 ) * Px( notemetrics::kLineH );
		}

		// The height of one sheet/Inspector line of `entry`, in px. EVERY place that
		// advances a y cursor past an entry goes through this, not Px( kRowH ) *
		// LinesFor(), so a Note cannot be mis-sized in one host.
		float EntryHeightPx( const Entry &entry )
		{
			return entry.IsNote() ? NoteHeightPx( entry )
			                      : Px( tok::kRowH ) * (float)LinesFor( entry );
		}

		// The nine anchors, named. A lookup and not a format string, so the
		// value column cannot be told a corner the grid cannot express.
		const char *AnchorName( int nVert, int nHoriz )
		{
			static const char *const kNames[ 3 ][ 3 ] = {
				{ "top-left",    "top",    "top-right"    },
				{ "left",        "centre", "right"        },
				{ "bottom-left", "bottom", "bottom-right" },
			};
			return kNames[ ImClamp( nVert, 0, 2 ) ][ ImClamp( nHoriz, 0, 2 ) ];
		}

		int AsInt( const Value &v )
		{
			if ( std::holds_alternative<int>( v ) )   return std::get<int>( v );
			if ( std::holds_alternative<float>( v ) ) return (int)std::get<float>( v );
			return 0;
		}

		float AsFloat( const Value &v )
		{
			if ( std::holds_alternative<float>( v ) ) return std::get<float>( v );
			if ( std::holds_alternative<int>( v ) )   return (float)std::get<int>( v );
			return 0.0f;
		}

		// SPEC §4.2 clause 2: line 1 carries the composite's RESOLVED VALUE
		// in the value column -- "the value column already tells you they are
		// 32 / 32 without showing two steppers, which is the whole calming
		// move in miniature" (§4.3).
		// A Meter's value comes from its SCALAR, not a binding -- it has no
		// binding at all (Registry.h: the kind is read-only and Area::Meter()
		// takes a std::function<double()>). Both the sheet's value column and
		// the palette need the same string, so it is computed once here.
		//
		// This existing as a function is the fix for the third instance of
		// one bug: PaletteValueText() special-cased Composite and Facts and
		// fell through to the binding for everything else, so a Meter --
		// bindingless -- printed EMPTY in the palette while the sheet showed
		// a number. Exactly what the composite rows did before D19.7 printed
		// the raw axis-A integer. A kind whose value is not in its binding
		// has to be taught to every formatter, so there is now one formatter
		// to teach.
		std::string MeterValue( const Entry &entry )
		{
			char sz[ 32 ];
			snprintf( sz, sizeof( sz ), "%.0f%s", entry.Scalar(),
				entry.Unit().empty() ? "" : entry.Unit().c_str() );
			return sz;
		}

		std::string CompositeValue( const Entry &entry )
		{
			switch ( entry.GetCompositeKind() )
			{
				case CompositeKind::Anchor:
				{
					std::string s = AnchorName( AsInt( entry.Binding().Get() ),
					                            AsInt( entry.BindingB().Get() ) );
					// The margins are Params (§4.3), so they are read from
					// the params themselves -- there is no second copy of
					// them for the value line to drift away from.
					if ( entry.ParamCount() >= 2 )
					{
						s += "  ·  " + ValueToString( entry.ParamAt( 0 ).Binding().Get() )
						   + " / "   + ValueToString( entry.ParamAt( 1 ).Binding().Get() );
					}
					return s;
				}
				case CompositeKind::Hue:
				{
					char sz[ 16 ];
					snprintf( sz, sizeof( sz ), "%.0f°", AsFloat( entry.Binding().Get() ) );
					return sz;
				}
				case CompositeKind::Color:
				{
					char sz[ 16 ];
					snprintf( sz, sizeof( sz ), "#%06X", AsInt( entry.Binding().Get() ) & 0xFFFFFF );
					return sz;
				}
				case CompositeKind::Graph:
				case CompositeKind::Strip:
					return entry.SummaryText();
				case CompositeKind::List:
				{
					// The selected item's label -- what the palette and
					// DETAILS' `now` print for the list, the same way a
					// Choice prints its option rather than its index.
					const int n = AsInt( entry.Binding().Get() );
					const std::vector<ListItem> items = entry.ListItems();
					if ( n < 0 || n >= (int)items.size() )
						return {};
					return items[ (size_t)n ].sTag.empty()
						? items[ (size_t)n ].sLabel
						: items[ (size_t)n ].sTag + " " + items[ (size_t)n ].sLabel;
				}
			}
			return {};
		}

		// =================================================================
		//  Profiles v2 (2026-09-06): the inherited / overridden marker
		// =================================================================
		// While the session profile is a game profile with a parent, a row
		// whose key the profile stores itself (config::OverriddenKeys()) is
		// OVERRIDDEN; every other resolvable row is INHERITED. The sheet
		// marks only the overridden ones -- a small accent dot after the
		// label -- and says nothing for inherited: the parent's values are
		// the baseline, and what a glance down a sheet should pick out is
		// where THIS game deviates, not the majority that does not. The
		// Inspector's CONFIGURE page names both states in words and carries
		// the `Reset to inherited` verb (DrawConfigure).
		//
		// Kept quiet by design (the design guide's "status dot" is the one
		// mark in its vocabulary this small): it shares neither the state
		// edge's slot (D6: differs-from-default) nor the affordance column
		// (SPEC §2.4: one glyph, by priority), so it cannot displace either.
		template <typename TDecl>
		void DrawInheritMark( const TDecl &decl, const ImRect &rcLabel, const char *pszTitle )
		{
			if ( Reg().KeyStateFor( decl ) != InheritState::Overridden )
				return;
			const float flR = Px( 2.5f );
			float x = rcLabel.Min.x + MeasureText( TypeRole::Label, pszTitle ).x + Px( tok::kS ) + flR;
			x = std::min( x, rcLabel.Max.x - flR );
			ImGui::GetWindowDrawList()->AddCircleFilled(
				ImVec2( x, rcLabel.GetCenter().y ), flR, Col( Role::AccentBase ) );
		}

		// =================================================================
		//  Launch-option lock: the "LAUNCH OPTION" warning tag
		// =================================================================
		// superdoc/features/launch-option-lock.md. Modelled directly on
		// DrawInheritMark() just above -- same idea (a small mark placed
		// right after the measured label, clamped to the label lane) for a
		// different fact: this row's live value was pinned by a `gamescope`
		// launch flag (Entry::IsLaunchLocked(), which Registry.h's own
		// comment explains is a SEPARATE slot from the ordinary
		// DisabledUnless() reason so neither clobbers the other), and it
		// will not accept an edit again until that flag is gone from the
		// launch options.
		//
		// Unlike the inherit dot, this draws a short badge rather than a
		// dot: the point is to be READ, not just noticed, so a player who
		// has never seen the row before still understands why it's greyed
		// without opening the Inspector. Role::Warn (amber) is this kit's
		// own "needs attention, not an error" hue (SPEC §7.5) -- distinct
		// from Role::Danger, which this is deliberately not: a
		// launch-locked row isn't broken, it's just not editable here.
		//
		// COLOUR (live-QC fix, superdoc/features/launch-option-lock.md):
		// the first cut filled the whole badge with Role::Warn and set
		// Role::WarnText text on top -- #F7A85C text on #F3821D fill,
		// measured 1.34:1, well under WCAG's 4.5:1 floor and hard to read
		// live (run2's captures). Two ways to fix a fill/text pair that
		// close in lightness: darken the text or darken the fill. Tried
		// dark-text-on-amber-fill first (Role::Surface's near-black RGB
		// opaque on Role::Warn) -- measures ~7.6:1, plenty -- but it
		// introduces a text/background pairing that exists NOWHERE else in
		// the kit (every other status role always draws its *Text variant
		// on a dark surface, never inverted onto its own fill), and
		// Role::WarnText already has a real, established job: this is
		// exactly what the Inspector's own DisabledReason() line already
		// draws in (see this function's own header comment on that reuse).
		// Kept it that job instead: Role::Surface opaque fill (same near-
		// black the row itself sits on) with a Role::Warn outline -- the
		// same fill+outline pill shape DrawRail() already uses for the
		// accordion header pill (Outline( rcPill, Col( Role::AccentBase ),
		// ... ), ~2398/2454 above) -- and Role::WarnText text on TOP of
		// that dark fill, its normal, already-used pairing. Measured
		// #F7A85C on Role::Surface's ~#090A0C: ~10.1:1, higher than the
		// dark-text alternative AND consistent with how WarnText is used
		// everywhere else in the kit.
		//
		// ScopedUndim: the row this tag rides on is already inside a
		// ScopedDim(bDisabled) (every launch-locked row IS disabled, by
		// construction) at 0.55 alpha by the time this runs. A tag whose
		// entire job is explaining WHY the row is dim would be defeating
		// its own purpose if it faded into that same grey -- so it draws
		// at full opacity, the one deliberate exception to "disabled means
		// 0.55" in the whole kit.
		void DrawLaunchLockTag( const Entry &entry, const ImRect &rcLabel, const char *pszTitle )
		{
			if ( !entry.IsLaunchLocked() )
				return;

			static constexpr const char *kTagText = "LAUNCH OPTION";

			const ScopedUndim undim;

			const ImVec2 vText = MeasureText( TypeRole::Meta, kTagText );
			const float flPadX = Px( tok::kXS );        // 4
			const float flPadY = Px( 2.0f );
			const float flTagW = vText.x + flPadX * 2.0f;
			const float flTagH = vText.y + flPadY * 2.0f;

			// Same placement rule as DrawInheritMark: right after the
			// measured label, clamped so it never spills past the label
			// lane. When the row is ALSO profile-overridden (both marks can
			// coexist -- e.g. a game profile stores its own value for a row
			// that a launch flag then overrides live), the inherit dot's
			// own footprint (a Px(2.5) circle plus its Px(kS) gap) is added
			// first so the two marks don't draw on top of each other.
			float x = rcLabel.Min.x + MeasureText( TypeRole::Label, pszTitle ).x + Px( tok::kS );
			if ( Reg().KeyStateFor( entry ) == InheritState::Overridden )
				x += Px( 2.5f ) * 2.0f + Px( tok::kS );
			x = std::min( x, rcLabel.Max.x - flTagW );
			x = std::max( x, rcLabel.Min.x );

			const float y0 = rcLabel.GetCenter().y - flTagH * 0.5f;
			const Rect rc{ x, y0, x + flTagW, y0 + flTagH };

			Fill( rc, WithAlpha( Col( Role::Surface ), 1.0f ), Px( 2.0f ) );
			Outline( rc, Col( Role::Warn ), Px( 2.0f ) );
			Label( rc, TypeRole::Meta, Col( Role::WarnText ), kTagText, TextAlign::Center );
		}

		// One composite band. Structurally the same function as DrawEntryRow
		// -- same selection fill, same hairline, same label/value split, same
		// affordance column -- differing only in that its bounds are n rows
		// tall and its control is a body rather than an atom. That is clause
		// 2 made literal: "scanning the sheet, a composite is
		// indistinguishable from a row until your eye reaches the control
		// column."
		// SPEC §2.4's affordance column: 28 base units holding AT MOST ONE
		// glyph, by a fixed priority -- chevron for depth, lock for read-only,
		// otherwise nothing.
		//
		// `RowCtx::Affordance()` shipped in P1 and had NO CALL SITES through
		// P4 (recorded as still-open in D18), so the column was allocated on
		// every row of the product and never painted: a sheet gave no sign
		// whatever that a row had parameters or a Details page behind it. With
		// the Inspector hidden that is the whole advertisement of depth, and
		// it is why the mockup's `▸` was never needed in the C++.
		//
		// The priority is a chain of returns rather than three independent
		// tests, so "never two" is structural (SPEC §2.4's "first match wins").
		void DrawAffordance( const Entry &entry, const RowCtx &row )
		{
			const ImRect rc = row.Affordance();
			const ImVec2 vC = rc.GetCenter();
			const float  flSize = Px( 11.0f );

			if ( entry.ParamCount() > 0 || entry.GetKind() == Kind::Facts )
			{
				// D20.3. SPEC §6.3 marks an inline-expandable row "with a `>`
				// disclosure in place of the chevron". Both marks are the same
				// drawn chevron (D18), so the disclosure is expressed by its
				// DIRECTION: right while collapsed, down while open -- which
				// is the one convention a disclosure triangle has ever had,
				// and it means the mark answers "is this row open?" rather
				// than only "does this row have depth?".
				const bool bInline = InlineMode() && entry.ParamCount() > 0;
				const bool bOpen   = bInline && s_sExpandedEntry == entry.Id();

				// SPEC §6.3's "click" route. The chevron gets its own hit box
				// ONLY in inline mode, where it is a real control; everywhere
				// else it stays what §2.4 describes, a mark that advertises
				// depth. Submitted after the row's own button so it wins the
				// overlap.
				//
				// D22 correction: this used to claim "ImGui resolves a hover
				// to the last item added", and that is simply not true --
				// ItemHoverable() rejects a later item while an earlier one
				// still holds g.HoveredId. Submitting later is NECESSARY but
				// not SUFFICIENT; the earlier item must also have been marked
				// SetNextItemAllowOverlap(), which DrawEntryRow now does. That
				// wrong belief is why every overlapped control in this kit was
				// unreachable by mouse, so it is corrected here rather than
				// quietly deleted.
				if ( bInline )
				{
					ImGui::SetCursorScreenPos( rc.Min );
					if ( ImGui::InvisibleButton( "##disc", rc.GetSize() ) )
					{
						if ( bOpen )
						{
							s_sExpandedEntry.clear();
							s_nInlineFocus = -1;
						}
						else
						{
							Select( &entry );
							s_sExpandedEntry = entry.Id();
							s_eFocusRegion   = Region::Sheet;
						}
					}
				}

				glyph::Chevron( vC, flSize, bOpen ? glyph::Dir::Down : glyph::Dir::Right,
				                Col( Role::TextMeta ) );
				return;
			}
			if ( entry.ReadOnly() )
				glyph::Lock( vC, flSize, Col( Role::TextMeta ) );
		}

		bool DrawCompositeBand( const Entry &entry, const Lane &laneBase, float flOriginPx,
		                        float flTopPx, bool bSelected, bool bAffordance )
		{
			BandLayout bl = LayOutBand( laneBase, flOriginPx, flTopPx, entry.GetCompositeKind(),
				entry.ListStripCount() );
			const ImRect rcBand = bl.rcBand;
			// An Anchor drawn as a picture: as tall as the band allows, in the screen's
			// own shape, right-bound like the grid.
			const Entry::AnchorScene scene = entry.HasAnchorPicture() ? entry.GetAnchorScene() : Entry::AnchorScene{};
			const bool bPicture = scene.flScreenW > 0.0f && scene.flScreenH > 0.0f;
			if ( bPicture )
			{
				const float flAspect = scene.flScreenW / scene.flScreenH;
				const float flW = ImMin( bl.line1.CtlWidthPx(), ( rcBand.GetHeight() - Px( 14.0f ) ) * flAspect );
				const float flCy = rcBand.GetCenter().y;
				bl.rcBody = ImRect( bl.rcBody.Max.x - flW, flCy - flW / flAspect * 0.5f, bl.rcBody.Max.x, flCy + flW / flAspect * 0.5f );
			}

			ImGui::SetCursorScreenPos( rcBand.Min );
			ImGui::PushID( entry.Id().c_str() );

			// The band's hit box covers the WHOLE band -- every line, not just
			// line 1 -- exactly like DrawEntryRow's own "##row" button covers
			// the whole row rather than stopping short of the control lane.
			// Restricting it to line 1 (as this used to) or to the columns
			// left of the body left every line below 1, outside the body,
			// dead: it looked clickable and was not (the "Toast placement" /
			// "Accent colour" report). SetNextItemAllowOverlap() below is
			// what keeps this safe -- see D22, same reason as the row's own
			// selector: the body's own atoms (grid cells, the hue rail,
			// swatches, ...) are submitted AFTER this button, so ImGui
			// resolves their hover/click in their favour wherever they
			// overlap it, and this button only wins the band's empty air.
			const ImRect rcHit = rcBand;
			ImGui::SetCursorScreenPos( rcHit.Min );
			// D22, same reason as the row's own selector -- see DrawEntryRow.
			// Line 1 of a composite carries its value readout and, for some
			// composites, an affordance drawn after this button.
			ImGui::SetNextItemAllowOverlap();
			const bool bClicked = ImGui::InvisibleButton( "##band", rcHit.GetSize() );
			const bool bHovered = ImGui::IsItemHovered();
			const peek::Row peekRow( entry.Id(), bAffordance ? peek::Host::Sheet : peek::Host::Inspector,
				rcBand.Min, rcBand.Max, peek::CanDrag( entry ) );

			// The List band spends its whole width on the list box and its
			// verb strip (Band.cpp), so the row-selection wash and the
			// hover tint would paint a 6-line accent slab behind a box
			// that already draws its own frame. The state edge stays -- it
			// is the sheet's one vertical "you are here" -- and the list's
			// own accent outline marks the selected item inside.
			const bool bList = entry.GetCompositeKind() == CompositeKind::List;
			if ( bSelected && !bList )
				Fill( { rcBand.Min.x, rcBand.Min.y, rcBand.Max.x, rcBand.Max.y }, Accent( 0.08f ) );
			else if ( bHovered && !bList )
				Fill( { rcBand.Min.x, rcBand.Min.y, rcBand.Max.x, rcBand.Max.y },
				      IM_COL32( 255, 255, 255, 10 ) );

			// Clause 1's consequence: the state edge spans the WHOLE band,
			// not just its first line, or a selected composite would look
			// like a selected row with n-1 unselected ones stacked under it.
			if ( const ImU32 colEdge = StateEdgeColor( entry, bSelected ) )
			{
				const ImRect rcEdge = bl.line1.StateEdge();
				Fill( { rcEdge.Min.x, rcBand.Min.y, rcEdge.Max.x, rcBand.Max.y }, colEdge );
			}
			HLine( rcBand.Min.x, rcBand.Max.x, rcBand.Max.y - Hairline(), Col( Role::Line ) );

			const bool bDisabled = !entry.DisabledReason().empty();
			const ScopedDim dim( bDisabled );

			// Clause 2: the label and the resolved value land in the SHEET's
			// own columns, through line 1's ordinary RowCtx.
			const std::string sValue = CompositeValue( entry );
			ImRect rcLabel, rcValue;
			const float flValueW = !sValue.empty()
				? MeasureText( TypeRole::Value, sValue.c_str() ).x : 0.0f;
			// bl.rcBody.Min.x is this band's REAL control edge -- flCtlMin
			// for a full-bleed body (Hue/Strip/Graph/Color: unchanged from
			// before) but well right of it for a fixed-width one (Anchor's
			// 96-wide grid, right-bound like Switch/Stepper), which is
			// exactly the case Row.h's two-argument SplitLabelZone() exists
			// for -- see the fixed-width-atom comment above ValueAnchorPx().
			bl.line1.SplitLabelZone( flValueW, bl.rcBody.Min.x, &rcLabel, &rcValue );

			// Not for the List: its line 1 IS list rows (Band.cpp's List case
			// gives up clause 2 on purpose), so a title there would sit under
			// the box. The palette, the crumb and the Inspector still carry
			// the entry's title.
			if ( !bList )
			{
				Label( { rcLabel.Min.x, rcLabel.Min.y, rcLabel.Max.x, rcLabel.Max.y },
				       TypeRole::Label,
				       bSelected ? Col( Role::TextPrimary ) : Col( Role::TextLabel ),
				       entry.Title().c_str() );
				DrawInheritMark( entry, rcLabel, entry.Title().c_str() );
				DrawLaunchLockTag( entry, rcLabel, entry.Title().c_str() );
				if ( flValueW > 0.0f )
					Label( { rcValue.Min.x, rcValue.Min.y, rcValue.Max.x, rcValue.Max.y },
					       TypeRole::Value, Col( Role::TextPrimary ), sValue.c_str(), TextAlign::Right );
			}

			// Clause 4 needs nothing here: the only rect this function draws
			// into below line 1 is bl.rcBody, which Band.cpp right-bound. The
			// label column of lines 2..n is air because nothing allocates it.
			if ( bDisabled )
				ImGui::BeginDisabled();

			// The band's half of "selection follows edit" (2026-09-08). A
			// composite's BODY is where the user's "slider" actually is --
			// the accent hue rail, a colour picker's three R/G/B rails, the
			// anchor grid, a list box row -- and until now none of them
			// selected the band they live in: this function returned its
			// bare "##band" click, which D22's AllowOverlap rule guarantees
			// does NOT fire for a press that lands on the body. Measured
			// before the fix: dragging the accent hue rail moved the hue
			// from 218 deg to 60 deg with the selection and the Inspector
			// left on the row above it.
			//
			// Same mechanism as DrawEntryRow's, for the same reason: every
			// body atom goes through the kit's own Begin(), so a press
			// always takes ActiveId, and one test covers a rail, a grid
			// cell, a swatch and a list row alike.
			const ImGuiID idActiveBefore = ImGui::GetActiveID();

			switch ( entry.GetCompositeKind() )
			{
				case CompositeKind::Anchor:
				{
					int nV = AsInt( entry.Binding().Get() );
					int nH = AsInt( entry.BindingB().Get() );
					if ( bPicture )
					{
						int nMx = AsInt( entry.AnchorMarginX().Get() ), nMy = AsInt( entry.AnchorMarginY().Get() );
						const int nV0 = nV, nH0 = nH, nMx0 = nMx, nMy0 = nMy;
						if ( controls::AnchorPicture( bl.rcBody, "picture", ImVec2( scene.flScreenW, scene.flScreenH ),
						                              ImVec2( scene.flW, scene.flH ), &nV, &nH, &nMx, &nMy ) )
						{
							if ( entry.AnchorOneMargin() )
								nMx = nMy = nH == 1 ? nMy : nV == 1 ? nMx : std::min( nMx, nMy );
							if ( nV != nV0 )   entry.Binding().Set( Value{ nV } );
							if ( nH != nH0 )   entry.BindingB().Set( Value{ nH } );
							if ( nMx != nMx0 ) entry.AnchorMarginX().Set( Value{ nMx } );
							if ( nMy != nMy0 && !entry.AnchorOneMargin() ) entry.AnchorMarginY().Set( Value{ nMy } );
						}
						break;
					}
					if ( controls::AnchorGrid( bl.rcBody, "grid", &nV, &nH ) )
					{
						entry.Binding().Set( Value{ nV } );
						entry.BindingB().Set( Value{ nH } );
					}
					break;
				}
				case CompositeKind::Hue:
				{
					float flHue = AsFloat( entry.Binding().Get() );
					if ( controls::HueBody( bl.rcBody, "hue", &flHue ) )
						entry.Binding().Set( Value{ flHue } );
					break;
				}
				case CompositeKind::Color:
				{
					// The stored value is, and stays, a packed 0xRRGGBB int
					// -- request #5 (2026-09-04) only changed the control
					// editing it, from OKLCH L/C/H rails to plain R/G/B ones,
					// so no config format changed for this row to exist.
					const int nPacked = AsInt( entry.Binding().Get() );
					float flR = (float)( ( nPacked >> 16 ) & 0xFF );
					float flG = (float)( ( nPacked >> 8 ) & 0xFF );
					float flB = (float)( nPacked & 0xFF );
					if ( controls::ColorBody( bl.rcBody, "col", &flR, &flG, &flB ) )
					{
						entry.Binding().Set( Value{ (int)(
							( ( (int)( flR + 0.5f ) & 0xFF ) << 16 ) |
							( ( (int)( flG + 0.5f ) & 0xFF ) << 8 ) |
							    ( (int)( flB + 0.5f ) & 0xFF ) ) } );
					}
					break;
				}
				case CompositeKind::Graph:
				{
					const SampleWindow win = entry.SampleData();
					controls::GraphBody( bl.rcBody, win.pflSamples, win.nCount,
					                     win.flCeiling, win.flOutlier, win.nAxisSlots );
					break;
				}
				case CompositeKind::Strip:
					// No call site registers a Strip: the audio fader stayed
					// a Slider row in P3b. Deliberately draws nothing rather
					// than inventing a body no declaration asks for -- a
					// control that renders and does nothing is #25 and #68.
					break;
				case CompositeKind::List:
				{
					// The items are re-asked every frame (Entry::Items() is a
					// read, like Samples()); the atom wants C strings, so
					// they are marshalled here and nowhere else.
					const std::vector<ListItem> items = entry.ListItems();
					std::vector<controls::ListBoxItem> atoms;
					atoms.reserve( items.size() );
					for ( const ListItem &it : items )
						atoms.push_back( controls::ListBoxItem{ it.sLabel.c_str(),
							it.sTag.empty() ? nullptr : it.sTag.c_str(),
							it.sSecondary.empty() ? nullptr : it.sSecondary.c_str() } );

					// The binding is read fresh and written only on a real
					// activation (a click, or Enter while hovering): the
					// list's own Up/Down move the highlight without
					// committing, so a wander through the list does not
					// switch profiles at every step. `bChanged` alone is
					// therefore deliberately NOT a write.
					int nSel = AsInt( entry.Binding().Get() );
					const controls::ListBoxResult res = controls::ListBox(
						bl.rcBody, "list", &nSel, atoms.data(), atoms.size(),
						/* nMaxVisibleRows */ 64 );
					if ( res.bActivated )
						entry.Binding().Set( Value{ nSel } );

					// A genuine double-click ALSO fires whichever one verb (at most
					// one, by convention -- see ListVerb's own comment) opted into it
					// via bOnDoubleClick, gated by the same disabled-reason rule the
					// strip below uses. A single click only selects (the Set()
					// above), a double-click also acts -- and no List composite
					// that never sets the flag is affected, Profiles'
					// Create/Copy/Edit/Delete included.
					if ( res.bDoubleClicked )
					{
						for ( size_t i = 0; i < entry.ListActionCount(); ++i )
						{
							const ListVerb &la = entry.ListActionAt( i );
							if ( !la.bOnDoubleClick )
								continue;
							const std::string sReason = la.fnDisabledReason ? la.fnDisabledReason() : std::string();
							if ( sReason.empty() && la.fn )
								la.fn();
							break;
						}
					}

					// The verb strips -- equal chips, declaration order, one strip per
					// row (ListVerb::nRow). A verb's index in the entry is kept so a
					// press on either strip finds the same ListActionAt() entry.
					for ( int nRow = 0; nRow < entry.ListStripCount(); ++nRow )
					{
						std::vector<controls::VerbSpec> verbs;
						std::vector<std::string> reasons;
						std::vector<size_t> entryIdx;
						verbs.reserve( entry.ListActionCount() );
						reasons.reserve( entry.ListActionCount() );
						for ( size_t i = 0; i < entry.ListActionCount(); ++i )
						{
							const ListVerb &la = entry.ListActionAt( i );
							if ( la.nRow != nRow )
								continue;
							reasons.push_back( la.fnDisabledReason ? la.fnDisabledReason() : std::string() );
							verbs.push_back( controls::VerbSpec{ la.sLabel.c_str(),
								la.bDanger ? controls::Intent::Danger : controls::Intent::Accent,
								reasons.back().empty() } );
							entryIdx.push_back( i );
						}
						const int nPressed = controls::VerbStrip( nRow == 0 ? bl.rcStrip : bl.rcStrip2,
							nRow == 0 ? "verbs" : "verbs2", verbs.data(), verbs.size() );
						if ( nPressed >= 0 && entry.ListActionAt( entryIdx[ (size_t)nPressed ] ).fn )
						{
							// Pressing a verb also selects the row, so the
							// Inspector shows the list's own page (its disabled
							// reasons, its facts) while the modal is up.
							Select( &entry );
							s_eFocusRegion = Region::Sheet;
							entry.ListActionAt( entryIdx[ (size_t)nPressed ] ).fn();
						}
					}
					break;
				}
			}

			const bool bControlEngaged =
				controls::ControlEngaged( idActiveBefore, ImGui::GetActiveID() );

			if ( bDisabled )
				ImGui::EndDisabled();

			// Clause 2: "line 1 reads as a row" -- including its affordance,
			// which is how a Graph band advertises that it is read-only and
			// how the Anchor advertises its two margins.
			if ( bAffordance && !bList )
				DrawAffordance( entry, bl.line1 );

			ImGui::PopID();
			return controls::ShouldSelectRow( bClicked, /* bValueChanged */ false,
			                                  bControlEngaged );
		}

		// The value's anchor for Row.h's two-argument SplitLabelZone().
		// Switch (a 40-wide track) and Stepper (a 44-wide group) are fixed,
		// narrow atoms right-bound well inside the control zone -- Place()'s
		// own right-anchoring law (Row.h) -- so anchoring the value at Lw, as
		// the one-argument overload does, stranded it far to their left
		// (screenshot-reported: switches and the FPS-limit spinner). Every
		// other value-bearing kind (Slider, Meter) fills the WHOLE control
		// zone, so its control's left edge is already flCtlMin -- exactly
		// what PlaceFull().Min.x below always returns, by construction,
		// regardless of kind. So this default is not a guess that happens to
		// match; it is flCtlMin spelled out, i.e. the one-argument overload's
		// own anchor -- which is why Slider and Meter rows are byte-for-byte
		// unaffected by every row now routing through this helper.
		float ValueAnchorPx( Kind eKind, const RowCtx &row )
		{
			switch ( eKind )
			{
				case Kind::Switch:  return row.Place( tok::kSwitchW ).Min.x;
				case Kind::Stepper: return row.Place( tok::kStepperW ).Min.x;
				default:            return row.PlaceFull().Min.x;
			}
		}

		// The colour a Note's text is drawn in: the body text colour, the status
		// orange for Tone Warn, the primary text colour while the row is selected.
		ImU32 NoteColor( const Entry &entry, bool bSelected )
		{
			if ( entry.NoteToneNow() == NoteTone::Warn )
				return Col( Role::WarnText );
			return bSelected ? Col( Role::TextPrimary ) : Col( Role::TextBody );
		}

		// A Note row (Kind::Note): read-only running text, word-wrapped to the lane's
		// label-to-control span, always NoteLines() lines tall whatever the text (a
		// longer text ends in "..." on the last line; the Inspector has it whole).
		// Selectable like a Facts row; no value, no control, no affordance column.
		// Left edge = the row labels', right edge = the controls' (the Facts value's).
		bool DrawNoteRow( const Entry &entry, const Lane &laneBase, float flOriginPx, float flTopPx,
		                  bool bSelected )
		{
			const RowCtx row = RowCtx::ForRow( laneBase, flOriginPx, flTopPx );
			const ImRect rb  = row.Bounds();
			const ImRect rcRow( rb.Min, ImVec2( rb.Max.x, rb.Min.y + NoteHeightPx( entry ) ) );

			ImGui::SetCursorScreenPos( rcRow.Min );
			ImGui::PushID( entry.Id().c_str() );
			const bool bClicked = ImGui::InvisibleButton( "##row", rcRow.GetSize() );
			const bool bHovered = ImGui::IsItemHovered();

			if ( bSelected )
				Fill( { rcRow.Min.x, rcRow.Min.y, rcRow.Max.x, rcRow.Max.y }, Accent( 0.08f ) );
			else if ( bHovered )
				Fill( { rcRow.Min.x, rcRow.Min.y, rcRow.Max.x, rcRow.Max.y }, IM_COL32( 255, 255, 255, 10 ) );

			if ( const ImU32 colEdge = StateEdgeColor( entry, bSelected ) )
			{
				const ImRect rcEdge = row.StateEdge();
				Fill( { rcEdge.Min.x, rcRow.Min.y, rcEdge.Max.x, rcRow.Max.y }, colEdge );
			}
			HLine( rcRow.Min.x, rcRow.Max.x, rcRow.Max.y - Hairline(), Col( Role::Line ) );

			ImRect rcLabel, rcValue;
			row.SplitLabelZone( 0.0f, &rcLabel, &rcValue );
			const float flX0 = rcLabel.Min.x;
			const float flX1 = row.PlaceFull().Max.x;

			const NoteWrap wrap = WrapNote( entry.SummaryText(), flX1 - flX0,
				[]( const std::string &sLine ) { return MeasureText( TypeRole::Label, sLine.c_str() ).x; },
				entry.NoteLines() );

			const ImU32 col   = NoteColor( entry, bSelected );
			const float flLn  = Px( notemetrics::kLineH );
			const float flTop = rcRow.Min.y + ( Px( tok::kRowH ) - flLn ) * 0.5f;
			for ( size_t i = 0; i < wrap.lines.size(); ++i )
				Label( { flX0, flTop + (float)i * flLn, flX1, flTop + (float)( i + 1 ) * flLn },
				       TypeRole::Label, col, wrap.lines[ i ].c_str() );

			ImGui::PopID();
			return controls::ShouldSelectRow( bClicked, false, false );
		}

		// One Inspector/sheet row of the Row grammar.
		bool DrawEntryRow( const Entry &entry, const Lane &laneBase, float flOriginPx, float flTopPx,
		                   bool bSelected, bool bAffordance = true )
		{
			// A composite is NOT a row (SPEC §4.2), and this is the one place
			// that says so. Everything downstream -- selection, the keyboard,
			// Configure -- goes on treating it as one declaration.
			if ( entry.GetKind() == Kind::Composite )
				return DrawCompositeBand( entry, laneBase, flOriginPx, flTopPx, bSelected, bAffordance );
			if ( entry.IsNote() )
				return DrawNoteRow( entry, laneBase, flOriginPx, flTopPx, bSelected );

			const RowCtx row = RowCtx::ForRow( laneBase, flOriginPx, flTopPx );
			const ImRect rcRow = row.Bounds();

			ImGui::SetCursorScreenPos( rcRow.Min );
			ImGui::PushID( entry.Id().c_str() );
			// D22: THE ROW'S SELECTOR MUST ALLOW OVERLAP, or it eats every
			// control in the row.
			//
			// This full-width button is submitted FIRST and spans the whole
			// row, including the lane the switch/slider/segmented atom is
			// drawn into afterwards. ImGui does not resolve an overlap to
			// "the last item added" -- ItemHoverable() rejects a later item
			// outright while g.HoveredId is already held by an earlier one
			// (imgui.cpp: `if (g.HoveredId != 0 && g.HoveredId != id &&
			// !g.HoveredIdAllowOverlap) return false;`), and rejects it again
			// on g.ActiveId while a button is held. So without this call the
			// row's own button won the hit test for the ENTIRE row and no
			// atom inside it could ever be hovered, pressed or dragged: the
			// controls painted perfectly and were inert to the mouse, which
			// is exactly what shipped.
			//
			// SetNextItemAllowOverlap() sets HoveredIdAllowOverlap/
			// ActiveIdAllowOverlap for this item, which lets the atoms
			// submitted after it take the hit test where they cover the row,
			// while the row still takes it everywhere they do not -- so
			// clicking the label still selects the row.
			ImGui::SetNextItemAllowOverlap();
			const bool bClicked = ImGui::InvisibleButton( "##row", rcRow.GetSize() );
			const bool bHovered = ImGui::IsItemHovered();
			const peek::Row peekRow( entry.Id(), bAffordance ? peek::Host::Sheet : peek::Host::Inspector,
				rcRow.Min, rcRow.Max, peek::CanDrag( entry ) );

			if ( bSelected )
				Fill( { rcRow.Min.x, rcRow.Min.y, rcRow.Max.x, rcRow.Max.y }, Accent( 0.08f ) );
			else if ( bHovered )
				Fill( { rcRow.Min.x, rcRow.Min.y, rcRow.Max.x, rcRow.Max.y }, IM_COL32( 255, 255, 255, 10 ) );

			if ( const ImU32 colEdge = StateEdgeColor( entry, bSelected ) )
			{
				const ImRect rcEdge = row.StateEdge();
				Fill( { rcEdge.Min.x, rcEdge.Min.y, rcEdge.Max.x, rcEdge.Max.y }, colEdge );
			}
			HLine( rcRow.Min.x, rcRow.Max.x, rcRow.Max.y - Hairline(), Col( Role::Line ) );

			// SPEC §3.13: a disabled row draws at 0.55 AND owes a reason,
			// which Configure shows. The reason is the predicate's own -- a
			// row is never greyed by a flag someone set separately, so a
			// greyed control that cannot say why is unrepresentable.
			const bool bDisabled = !entry.DisabledReason().empty();
			const ScopedDim dim( bDisabled );

			// The value string. Facts summarise themselves; everything else
			// prints its bound value, with unit and zero-word applied.
			std::string sValue;
			if ( entry.GetKind() == Kind::Facts )
				sValue = entry.SummaryText();
			else if ( entry.GetKind() == Kind::Meter )
				sValue = MeterValue( entry );
			else
				sValue = FormatDeclValue( entry );

			ImRect rcLabel, rcValue;
			// bAffordance is exactly the sheet/inspector distinction --
			// see its own use two switch cases down for DrawSharedControl.
			SplitValueColumn( entry, sValue, row,
				bAffordance ? Region::Sheet : Region::Inspector, &rcLabel, &rcValue );

			// Entry::StatusWhen(): a warn-coloured status (e.g. "Restart to apply") just
			// left of the value; the label zone gives up its width first.
			float flLeftOfValue = rcValue.Min.x - Px( tok::kM );
			if ( const std::string sStatus = entry.StatusText(); !sStatus.empty() )
			{
				const float flW = MeasureText( TypeRole::Meta, sStatus.c_str() ).x;
				const float flRight = flLeftOfValue;
				Label( { flRight - flW, rcValue.Min.y, flRight, rcValue.Max.y },
				       TypeRole::Meta, Col( Role::WarnText ), sStatus.c_str(), TextAlign::Right );
				flLeftOfValue = flRight - flW - Px( tok::kM );
				rcLabel.Max.x = std::max( rcLabel.Min.x, flLeftOfValue );
			}
			// Entry::WarnWhen(): the rail's yellow dot, just left of the value / status.
			if ( entry.Warns() )
			{
				glyph::WarnDot( ImVec2( flLeftOfValue - Px( 4.0f ), ( rcValue.Min.y + rcValue.Max.y ) * 0.5f ),
				                Px( 8.0f ) );
				rcLabel.Max.x = std::max( rcLabel.Min.x, flLeftOfValue - Px( 8.0f ) - Px( tok::kM ) );
			}

			Label( { rcLabel.Min.x, rcLabel.Min.y, rcLabel.Max.x, rcLabel.Max.y },
			       TypeRole::Label,
			       bSelected ? Col( Role::TextPrimary ) : Col( Role::TextLabel ),
			       entry.Title().c_str() );
			DrawInheritMark( entry, rcLabel, entry.Title().c_str() );
			DrawLaunchLockTag( entry, rcLabel, entry.Title().c_str() );

			// The control. Every atom is right-bound by construction --
			// RowCtx has no other kind of allocator (see Row.h).
			//
			// BeginDisabled() is what makes a greyed row NON-INTERACTIVE;
			// ScopedDim above is what makes it LOOK greyed. Both are needed --
			// the kit paints on the draw list, which ImGui's own alpha never
			// reaches -- and both are driven off the same one predicate, so
			// they cannot disagree about which rows are disabled.
			if ( bDisabled )
				ImGui::BeginDisabled();

			// requests-2026-09-07 item 8/A: "editing any element should
			// automatically select it, so it also pops up in the inspector
			// rail." bClicked (the invisible row button below) only fires
			// for a press that lands OUTSIDE every atom -- D22's own
			// AllowOverlap comment above explains why: a press that lands ON
			// an atom (a slider handle, a switch, a stepper's -/+ , a
			// segmented cell, a dropdown) resolves the hit test to THAT
			// atom, not to the row button beneath it, so dragging a slider
			// or flipping a switch on a row that was not already selected
			// changed the value but left the OLD row highlighted and the
			// Inspector showing the wrong thing. bValueChanged is this
			// function's second, independent way of returning "select me",
			// fed by the same atoms' own bChanged -- so a value-changing
			// interaction selects the row exactly as reliably as clicking
			// its label always did.
			//
			// 2026-09-08: a value change alone was NOT enough (the user:
			// "Nope, doesnt work. Even editing a slider should make it
			// select the line"). Opening a dropdown changes no value, and
			// nothing at all fired for a composite band -- see
			// DrawCompositeBand and controls::ShouldSelectRow's own comment
			// for the measured before/after. The third route below is the
			// general one: ImGui's ActiveId, snapshotted either side of the
			// control, says a press LANDED on this row's control whether or
			// not it moved anything.
			bool bValueChanged = false;
			const ImGuiID idActiveBefore = ImGui::GetActiveID();

			switch ( entry.GetKind() )
			{
				case Kind::Switch:
				case Kind::Slider:
				case Kind::Stepper:
				case Kind::Choice:
				// Bank and Text reached this switch's `default: break` until
				// P3c and therefore DREW NOTHING -- no area had used either
				// kind before the Log, so two declared, law-abiding, fully
				// bound controls rendered as an empty control column. That is
				// #25 and #68 exactly, produced by an unhandled enumerator
				// rather than by a missing implementation: both atoms have
				// existed in Controls.cpp since P1.
				case Kind::Bank:
				case Kind::Text:
					// bAffordance also tells the two hosts apart: it is true
					// only for the sheet. The focus ring therefore appears in
					// the one region the arrow keys are actually driving,
					// rather than on both copies of a selected row's bank.
					//
					// Text is deliberately excluded from the "select on
					// change" list above (DrawSharedControl's Text case
					// always returns false, by its own design) -- editing a
					// profile/game-id NAME field is not in item A's list and
					// stays exactly as it was.
					bValueChanged = DrawSharedControl( entry, row, "ctl", entry.Id(),
						bAffordance ? Region::Sheet : Region::Inspector,
						( bAffordance
							? ( s_eFocusRegion == Region::Sheet && bSelected )
							: ( s_eFocusRegion == Region::Inspector && s_nInspectorFocus == 0 ) )
						? s_nBankChip : -1,
						&rcValue );
					break;
				case Kind::Action:
				{
					// A destructive action is ARMED by its first press and
					// performed only by its second (Entry::Confirm). The
					// armed row is remembered by id, so exactly one action
					// can be armed at a time and walking away disarms it.
					const bool bArmed = entry.NeedsConfirm() && s_sArmedAction == entry.Id();
					if ( controls::Verb( row, "verb",
						bArmed ? entry.ConfirmPrompt().c_str() : entry.Verb().c_str(),
						entry.NeedsConfirm() ? controls::Intent::Danger : controls::Intent::Accent ) )
					{
						// "action press" is in item A's own list -- arming a
						// confirm as much as firing it outright.
						bValueChanged = true;
						if ( !entry.NeedsConfirm() )
						{
							entry.Invoke();
						}
						else if ( bArmed )
						{
							entry.Invoke();
							s_sArmedAction.clear();
						}
						else
						{
							s_sArmedAction = entry.Id();
							s_flArmedAt = (float)ImGui::GetTime();
						}
					}
					break;
				}
				case Kind::Meter:
					controls::Meter( row, (float)entry.Scalar(), entry.Lo(), entry.Hi() );
					break;
				case Kind::Facts:
				{
					// SPEC §2.3: a Facts row's summary is "a string in the
					// CONTROL zone, not a value" -- which is why
					// UsesValueColumn( Facts ) is false and the value
					// column above stayed empty. It is still right-bound,
					// through the same allocator every control uses.
					if ( !sValue.empty() )
					{
						const ImRect rc = row.PlacePx( MeasureText( TypeRole::Value, sValue.c_str() ).x );
						Label( { rc.Min.x, rc.Min.y, rc.Max.x, rc.Max.y },
						       TypeRole::Value, Col( Role::TextMeta ), sValue.c_str(), TextAlign::Right );
					}
					break;
				}
				default:
					break;   // the rest carry no control
			}

			// Read BEFORE EndDisabled() and before the affordance's own
			// disclosure button, so this answers "did a press land on this
			// row's CONTROL", not "did anything at all happen in this row".
			const bool bControlEngaged =
				controls::ControlEngaged( idActiveBefore, ImGui::GetActiveID() );

			if ( bDisabled )
				ImGui::EndDisabled();

			if ( bAffordance )
				DrawAffordance( entry, row );

			ImGui::PopID();
			// The Sheet's own row-loop call site is the only one that acts
			// on this return value (Select() + focus region) -- the
			// Inspector's "own row" copy of the selected Entry (bAffordance
			// false) discards it entirely, which is what keeps a value
			// changed FROM the Inspector's copy from re-selecting anything
			// or resetting the Inspector's own focus (item B: editing must
			// not jump selection INTO the Inspector's copy).
			return controls::ShouldSelectRow( bClicked, bValueChanged, bControlEngaged );
		}

		// =================================================================
		//  SPEC §6.3's inline param expansion (D20.3)
		// =================================================================
		// The Reachability Law's mechanism: "a row that owns Params renders
		// those Params inline in the Sheet, beneath itself, IN THE SHEET'S
		// OWN ROW GRAMMAR, whenever the Inspector is unavailable".
		//
		// THE PHRASE THAT MATTERS IS "the Sheet's own Row grammar", and it is
		// why this function is thirty lines rather than three hundred. It
		// allocates a RowCtx from the SAME lane the rows above it came from,
		// and hands it to the SAME DrawSharedControl the sheet row and the
		// Inspector both call. SPEC §6.3 clause 1 asks for exactly one
		// property -- "One code path. Params render with the Row grammar in
		// either host; the shell picks the host from the ladder, the painter
		// does not know which it is in" -- and a second painter here would
		// have made that sentence false in the act of implementing it.
		//
		// Returns the new y cursor, so a collapsed row costs the caller
		// nothing and an expanded one is just taller.
		float DrawInlineParams( const Entry &entry, const Lane &lane, float flOriginPx, float y )
		{
			if ( !InlineMode() || entry.ParamCount() == 0 || s_sExpandedEntry != entry.Id() )
				return y;

			// A disabled parent disables its params -- SPEC §3.13's
			// inheritance, the same OR of two predicates DrawConfigure uses.
			// Read once here rather than per param, because it is the
			// parent's answer and cannot differ between them.
			const std::string sParentReason = entry.DisabledReason();

			for ( size_t i = 0; i < entry.ParamCount(); ++i )
			{
				const Parameter &param = entry.ParamAt( i );
				const RowCtx     row   = RowCtx::ForRow( lane, flOriginPx, y );
				const ImRect     rcRow = row.Bounds();

				ImGui::SetCursorScreenPos( rcRow.Min );
				ImGui::PushID( entry.Id().c_str() );
				ImGui::PushID( (int)i + 2000 );

				// D22, same reason as the row's own selector -- see
				// DrawEntryRow. An expanded parameter row carries a real
				// control in its lane just as its entry row does.
				ImGui::SetNextItemAllowOverlap();
				const bool bClicked = ImGui::InvisibleButton( "##inlinerow", rcRow.GetSize() );
				const bool bHovered = ImGui::IsItemHovered();
				const peek::Row peekRow( param.Id(), peek::Host::Sheet, rcRow.Min, rcRow.Max,
					entry.IsSeenInGame() && param.GetKind() == Kind::Slider );

				// The keyboard's own place inside the expansion. Same Accent
				// 8% a selected sheet row uses -- D18's "one visual language
				// for 'the keys are pointed here', wherever here happens to
				// be" -- so a focused param reads identically in all three
				// hosts.
				const bool bFocused = ( s_eFocusRegion == Region::Sheet &&
				                        SelectedEntry() == &entry &&
				                        s_nInlineFocus == (int)i );
				if ( bFocused )
					Fill( { rcRow.Min.x, rcRow.Min.y, rcRow.Max.x, rcRow.Max.y }, Accent( 0.08f ) );
				else if ( bHovered )
					Fill( { rcRow.Min.x, rcRow.Min.y, rcRow.Max.x, rcRow.Max.y },
					      IM_COL32( 255, 255, 255, 10 ) );

				if ( bClicked )
				{
					s_nInlineFocus = (int)i;
					s_eFocusRegion = Region::Sheet;
				}

				// D6's amendment, applied to a param in the Sheet: "they
				// gained the accent edge they never had, and lost the reset
				// dot they did have, so a Param-in-Sheet reads exactly like a
				// top-level row."
				if ( const ImU32 colEdge = StateEdgeColor( param, false ) )
				{
					const ImRect rcEdge = row.StateEdge();
					Fill( { rcEdge.Min.x, rcEdge.Min.y, rcEdge.Max.x, rcEdge.Max.y }, colEdge );
				}
				HLine( rcRow.Min.x, rcRow.Max.x, rcRow.Max.y - Hairline(), Col( Role::Line ) );

				const std::string sReason = param.DisabledReason();
				const bool bDisabled = !sReason.empty() || !sParentReason.empty();
				const ScopedDim dim( bDisabled );

				ImRect rcLabel, rcValue;
				// DrawInlineParams renders only inside the Sheet -- see
				// DrawSharedControl's own Region::Sheet just below.
				SplitValueColumn( param, FormatDeclValue( param ), row,
					Region::Sheet, &rcLabel, &rcValue );

				Label( { rcLabel.Min.x, rcLabel.Min.y, rcLabel.Max.x, rcLabel.Max.y },
				       TypeRole::Label, Col( Role::TextLabel ), param.Title().c_str() );
				DrawInheritMark( param, rcLabel, param.Title().c_str() );

				if ( bDisabled )
					ImGui::BeginDisabled();
				DrawSharedControl( param, row, "ictl", param.Id(), Region::Sheet,
					bFocused ? s_nBankChip : -1, &rcValue );
				if ( bDisabled )
					ImGui::EndDisabled();

				ImGui::PopID();
				ImGui::PopID();

				y += Px( tok::kRowH );
			}
			return y;
		}

		// SPEC §2.5's group band: "Mono 500 10.5 UPPER TextMeta, 16 above /
		// 8 below, no box, no fill, no border. Right slot carries at most one
		// thing: a `4 / 7` count for a switch set, or all/none, or nothing."
		//
		// The count is computed here from the band's own entries rather than
		// supplied by a call site -- GroupCount() takes a name and nothing
		// else. That is the same rule as the rail counter (SPEC §8.1: "the
		// counter means exactly one thing"): a number nobody can type is a
		// number that cannot lie about what it counts.
		float DrawGroupBand( const Area &area, size_t nGroup, const Rect &rcCol, float y )
		{
			const Area::GroupBand &band = area.Groups()[ nGroup ];
			if ( band.sName.empty() )
				return y;

			y += Px( tok::kGroupSpaceAbove );
			const float flH = Px( 14.0f );

			std::string sUpper = band.sName;
			for ( char &c : sUpper )
				c = (char)toupper( (unsigned char)c );
			Label( { rcCol.x0, y, rcCol.x1, y + flH }, TypeRole::Section,
			       Col( Role::TextMeta ), sUpper.c_str() );

			if ( band.bCounted )
			{
				int nOn = 0, nTotal = 0;
				for ( size_t i = 0; i < area.EntryCount(); ++i )
				{
					const Entry &e = area.EntryAt( i );
					if ( area.GroupOf( i ) != nGroup || e.GetKind() != Kind::Switch )
						continue;
					++nTotal;
					const Value v = e.Binding().Get();
					if ( std::holds_alternative<bool>( v ) && std::get<bool>( v ) )
						++nOn;
				}
				if ( nTotal )
				{
					char sz[ 24 ];
					snprintf( sz, sizeof( sz ), "%d / %d", nOn, nTotal );
					Label( { rcCol.x0, y, rcCol.x1, y + flH }, TypeRole::Section,
					       Col( Role::TextMeta ), sz, TextAlign::Right );
				}
			}

			return y + flH + Px( tok::kGroupSpaceBelow );
		}

		// ---- a content area's body (Area::Content) -----------------------
		// The Log is the only one. Everything about how it LOOKS is decided
		// here, in the shell, because the registration hands over data and
		// nothing else -- no font, no colour, no width, no cursor. That is
		// what makes this a content view rather than an escape hatch.
		//
		// Severity is a small int on the line, mapped to a role here, so a
		// category cannot introduce a colour the palette does not have.
		ImU32 SeverityColor( int nSeverity )
		{
			switch ( nSeverity )
			{
				case 3:  return Col( Role::DangerText );
				case 2:  return Col( Role::WarnText );
				case 1:  return Col( Role::TextMeta );
				default: return Col( Role::TextBody );
			}
		}

		// A line's time-of-day column. EMPTY when the line carries no
		// timestamp, which is the whole reason ulTimeMs has 0 as a sentinel:
		// the rings only started stamping lines when the field was added, so
		// anything captured before that -- or arriving from a path that does
		// not stamp -- has no time to show. Rendering 0 through a clock would
		// print "01:00:00.000", a confident, precise and entirely invented
		// timestamp. Blank is the honest answer, and it keeps the column
		// aligned so the text still starts in the same place.
		std::string ContentTimeText( uint64_t ulTimeMs )
		{
			if ( ulTimeMs == 0 )
				return std::string();

			const std::time_t t = (std::time_t)( ulTimeMs / 1000 );
			std::tm tm {};
			localtime_r( &t, &tm );

			char sz[ 16 ];
			std::snprintf( sz, sizeof( sz ), "%02d:%02d:%02d.%03d",
				tm.tm_hour, tm.tm_min, tm.tm_sec, (int)( ulTimeMs % 1000 ) );
			return std::string( sz );
		}

		// ---- structured content (the Changelog) --------------------------
		// A content line may carry a ContentKind, which the area states as
		// DATA and the shell maps to a role here -- the same split
		// SeverityColor already makes. Four mappings, no new tokens: a
		// category cannot introduce a size or a colour the scale does not
		// have, which is what keeps this a content view rather than a second
		// styling language living in a document.
		TypeRole ContentRole( ContentKind eKind )
		{
			switch ( eKind )
			{
				case ContentKind::Heading:
				case ContentKind::Subheading:
					return TypeRole::Section;
				default:
					return TypeRole::Meta;
			}
		}

		// How far a kind is inset from the body's text edge, in base units.
		// The indent IS the structure on screen: categories sit inside their
		// date, bullets inside their category, and a wrapped bullet's tail
		// lines up under its first word rather than under its dash.
		float ContentIndent( ContentKind eKind )
		{
			switch ( eKind )
			{
				case ContentKind::Subheading: return tok::kS;
				case ContentKind::Bullet:     return tok::kM;
				case ContentKind::BulletCont: return tok::kM + tok::kM;
				default:                      return 0.0f;
			}
		}

		void DrawContentBody( const Area &area, const Rect &rcCol, float flTop, float flBottom )
		{
			const std::vector<ContentLine> vecLines = area.ContentLines();

			// Structured content mixes Meta with the taller Section role, so
			// the row height is measured from the tallest role actually
			// present. It stays UNIFORM either way: the clipper's exactness
			// depends on every row being the same height, and a per-line
			// height would cost a running offset table to scroll at all.
			bool bStructured = false;
			for ( const ContentLine &l : vecLines )
				bStructured |= ( l.eKind != ContentKind::Plain );

			const float flLineH = MeasureText(
				bStructured ? TypeRole::Section : TypeRole::Meta, "Xg" ).y + Px( 3.0f );
			const float flH     = ImMax( flLineH * 3.0f, flBottom - flTop - Px( tok::kM ) );

			const Rect rcBody { rcCol.x0, flTop, rcCol.x1, flTop + flH };
			Fill( rcBody, Col( Role::SurfaceRaised ) );

			if ( vecLines.empty() )
			{
				// SPEC §3.13's empty state: one centred line, TextMeta.
				Label( { rcBody.x0, rcBody.y0, rcBody.x1, rcBody.y0 + Px( 96.0f ) },
				       TypeRole::Meta, Col( Role::TextMeta ),
				       "nothing captured yet", TextAlign::Center );
				return;
			}

			// ---- fixed columns ----------------------------------------------
			// Measured once from the WIDEST value each column can hold, not
			// per line, so the gutter and the text edge are two straight
			// vertical lines down the whole body rather than a ragged edge
			// that shifts as line numbers gain a digit or a stamp goes blank.
			// This is the same right-binding rule the row lane follows.
			bool bAnyNumbered = false, bAnyTimed = false;
			uint64_t ulMaxSeq = 0;
			for ( const ContentLine &l : vecLines )
			{
				bAnyNumbered |= ( l.ulSeq != 0 );
				bAnyTimed    |= ( l.ulTimeMs != 0 );
				ulMaxSeq      = ImMax( ulMaxSeq, l.ulSeq );
			}

			char szWidest[ 24 ];
			std::snprintf( szWidest, sizeof( szWidest ), "%llu", (unsigned long long)ulMaxSeq );
			const float flNumW  = bAnyNumbered
				? MeasureText( TypeRole::Meta, szWidest ).x + Px( tok::kM ) : 0.0f;
			const float flTimeW = bAnyTimed
				? MeasureText( TypeRole::Meta, "00:00:00.000" ).x + Px( tok::kM ) : 0.0f;

			ImGui::SetCursorScreenPos( ImVec2( rcBody.x0, rcBody.y0 ) );
			if ( ImGui::BeginChild( "##content", ImVec2( rcBody.Width(), rcBody.Height() ),
				ImGuiChildFlags_None,
				ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_HorizontalScrollbar ) )
			{
				// Every line is exactly one visual row, so a uniform-height
				// clipper is exact at any buffer size -- only what is on
				// screen ever becomes draw data.
				const float flPadX = Px( tok::kS );
				ImGuiListClipper clipper;
				clipper.Begin( (int)vecLines.size(), flLineH );
				while ( clipper.Step() )
				{
					// The row origin is captured ONCE per step. It cannot be
					// read inside the loop: the per-line InvisibleButton that
					// makes a line selectable advances ImGui's cursor, so
					// re-reading it each iteration compounds the advance and
					// every line drifts further down than the last.
					const float flBaseY = ImGui::GetCursorScreenPos().y;

					for ( int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i )
					{
						const ContentLine &line = vecLines[ (size_t)i ];
						const float y = flBaseY
						              + (float)( i - clipper.DisplayStart ) * flLineH;

						// ---- selection -----------------------------------
						// Only numbered content is selectable: a line with no
						// seq has no identity to remember, so offering to
						// select it would be offering a selection that cannot
						// survive the next frame. That is what makes the
						// Changelog's prose inert here without a second code
						// path -- it simply carries no seq.
						const bool bSelectable = ( line.ulSeq != 0 );
						const bool bSel = bSelectable && line.ulSeq == s_ulSelectedLine;
						bool bHovered = false;

						if ( bSelectable )
						{
							ImGui::SetCursorScreenPos( ImVec2( rcBody.x0, y ) );
							ImGui::PushID( (int)( line.ulSeq & 0x7fffffffu ) );
							ImGui::SetNextItemAllowOverlap();
							if ( ImGui::InvisibleButton( "l",
								ImVec2( ImMax( 1.0f, rcBody.Width() ), flLineH ) ) )
							{
								s_ulSelectedLine = line.ulSeq;
								// A line and a row are alternative answers to
								// "what is the Inspector describing", so
								// taking one clears the other.
								Select( nullptr );
								s_bContentFilterHost = false;
								s_eFocusRegion = Region::Sheet;
							}
							bHovered = ImGui::IsItemHovered();
							ImGui::PopID();
						}

						// The SAME selected/hover treatment an ordinary row
						// gets (see DrawEntryRow) -- a log line is a different
						// kind of content, not a different design language.
						if ( bSel )
							Fill( { rcBody.x0, y, rcBody.x1, y + flLineH }, Accent( 0.08f ) );
						else if ( bHovered )
							Fill( { rcBody.x0, y, rcBody.x1, y + flLineH },
							      IM_COL32( 255, 255, 255, 10 ) );

						float x = rcBody.x0 + flPadX;

						// Line number, right-aligned in its column so the
						// digits line up as the numbers grow.
						if ( flNumW > 0.0f )
						{
							if ( line.ulSeq != 0 )
							{
								char szNum[ 24 ];
								std::snprintf( szNum, sizeof( szNum ), "%llu",
									(unsigned long long)line.ulSeq );
								Label( { x, y, x + flNumW - Px( tok::kS ), y + flLineH },
								       TypeRole::Meta, Col( Role::TextMeta ), szNum,
								       TextAlign::Right );
							}
							x += flNumW;
						}

						if ( flTimeW > 0.0f )
						{
							const std::string sTime = ContentTimeText( line.ulTimeMs );
							if ( !sTime.empty() )
								Label( { x, y, x + flTimeW - Px( tok::kS ), y + flLineH },
								       TypeRole::Meta, Col( Role::TextMeta ), sTime.c_str() );
							x += flTimeW;
						}

						if ( !line.sScope.empty() )
						{
							const std::string sTag = "[" + line.sScope + "]";
							const float flW = MeasureText( TypeRole::Meta, sTag.c_str() ).x;
							Label( { x, y, x + flW, y + flLineH }, TypeRole::Meta,
							       Col( Role::TextMeta ), sTag.c_str() );
							x += flW + Px( tok::kXS );
						}

						// ---- the text, by structural kind ------------------
						// A heading gets an accent band because it is the only
						// thing in this body a reader SCANS for -- the block a
						// date opens is what they came to find. Everything
						// else separates on role, indent and text colour
						// alone: there is no bold face at Meta's weight, so
						// emphasis is carried by brightness (a bullet's
						// lead-in at TextPrimary against its sentence at
						// TextMeta) rather than by a weight that would have to
						// be invented.
						const ContentKind eKind = line.eKind;
						const TypeRole eRole = ContentRole( eKind );
						x += Px( ContentIndent( eKind ) );

						if ( eKind == ContentKind::Heading )
							Fill( { rcBody.x0, y, rcBody.x1, y + flLineH }, Accent( 0.10f ) );

						ImU32 colText;
						switch ( eKind )
						{
							case ContentKind::Heading:    colText = Col( Role::AccentText ); break;
							case ContentKind::Subheading: colText = Col( Role::TextLabel ); break;
							default: colText = SeverityColor( line.nSeverity ); break;
						}

						if ( eKind == ContentKind::Bullet )
						{
							// The dash is drawn, not stored: the parser hands
							// over the entry, and what marks an entry on screen
							// is the shell's call.
							const float flDashW = MeasureText( eRole, "- " ).x;
							Label( { x, y, x + flDashW, y + flLineH }, eRole,
							       Col( Role::TextMeta ), "-" );
							x += flDashW;

							if ( !line.sLead.empty() )
							{
								const float flW = MeasureText( eRole, line.sLead.c_str() ).x;
								Label( { x, y, ImMin( x + flW, rcBody.x1 - flPadX ),
								         y + flLineH },
								       eRole, Col( Role::TextPrimary ), line.sLead.c_str() );
								// The gap between lead-in and sentence is drawn,
								// not stored -- but a bullet whose lead-in is
								// followed straight by punctuation
								// (`- **A bold clause**, then the rest`) must
								// NOT get one, or it renders as "clause ,
								// then". The colon form already had its colon
								// eaten by the parser and does need the gap.
								const char chNext = line.sText.empty() ? '\0' : line.sText.front();
								const bool bTightPunct =
									chNext == ',' || chNext == '.' || chNext == ';' ||
									chNext == '!' || chNext == '?' || chNext == ')';

								x += flW;
								if ( !bTightPunct )
									x += MeasureText( eRole, " " ).x;
							}
						}

						if ( !line.sText.empty() )
							Label( { x, y, rcBody.x1 - flPadX, y + flLineH }, eRole,
							       colText, line.sText.c_str() );
					}
				}
				clipper.End();

				// The standard log-window idiom, kept: stick to the bottom
				// while the view is already at the bottom, stop the instant
				// the reader scrolls up, resume when they scroll back down.
				// The scroll position IS the state -- but the area can
				// withdraw the behaviour outright, which is what Log's
				// auto-scroll switch does.
				if ( area.FollowTail() && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0f )
					ImGui::SetScrollHereY( 1.0f );
			}
			ImGui::EndChild();
		}

		// I4 (2026-09-27, post rail-polish task finding 4 / this task): the
		// sheet's own hand-applied wheel scroll (below), factored out so the
		// Inspector body -- D26's OTHER half of the same shared ScrollView
		// mechanism, and reported by that task as having "the identical
		// structure and the same dead wheel" -- gets it by calling this
		// rather than by a second hand-rolled copy. IsWindowHovered() is
		// only ever true for whichever ImGui window currently owns the
		// mouse, so calling this once from each of the sheet's and the
		// Inspector's own child (they can never both be hovered at once)
		// never double-applies one wheel event to two regions. See
		// DrawSheetBody's own comment just below the one call site left
		// inline for the diagnosis of WHY ImGui's native "apply wheel to
		// the hovered scrollable window" pass does not do this on its own.
		void ApplyChildWheelScroll()
		{
			if ( ImGui::IsWindowHovered() && ImGui::GetIO().MouseWheel != 0.0f )
				ImGui::SetScrollY( ImGui::GetScrollY() - ImGui::GetIO().MouseWheel * Px( tok::kRowH ) * 3.0f );
		}

		// flOccludedPx: how much of `rc`'s right side the Inspector drawer
		// floats over, 0 when it does not (D17). The sheet's REGION is
		// deliberately unchanged -- only the lane inside it gives way.
		void DrawSheetBody( const Rect &rcRegion, const Area *pArea, float flOccludedPx = 0.0f,
		                    int nColumns = 1 )
		{
			if ( !pArea )
				return;

			ImGui::SetCursorScreenPos( ImVec2( rcRegion.x0, rcRegion.y0 ) );
			if ( ImGui::BeginChild( "##sheetrows", ImVec2( rcRegion.Width(), rcRegion.Height() ),
				ImGuiChildFlags_None, ImGuiWindowFlags_NoSavedSettings ) )
			{
				// I3 (2026-09-27, rail-polish task finding 4). D26 below made
				// the SHEET'S CONTENT follow its own scroll offset once ImGui
				// applies one -- but nothing ever made ImGui apply one from a
				// mouse wheel here in the first place, so a sheet taller than
				// its region was reachable by nothing at all: no wheel, no
				// scrollbar drag (SPEC never draws one over the sheet), stuck
				// forever with its tail end painted UNDER the footer bar.
				// Confirmed live (a private headless sway + nested gamescope
				// instance, `overlay_e2_pointer scroll` -- see
				// AUTONOMOUS-DECISIONS / this task's own report for the
				// repro): with the mouse hovering "##sheetrows" and a
				// genuinely nonzero `ImGui::GetScrollMaxY()`, a wheel event
				// correctly reaches `io.MouseWheel` as nonzero on the very
				// frame BeginChild runs -- and Dear ImGui's own automatic
				// "apply wheel to the hovered scrollable window" pass
				// (`UpdateMouseWheel()`, called once from `NewFrame()`) never
				// moves `GetScrollY()` off zero, through this overlay's
				// queued/drained input path. The DIAGNOSIS stops there --
				// why ImGui's own pass does not fire is unproven, and the
				// Inspector body a few hundred lines down (D26's other half)
				// has the identical gap and the identical reliance on that
				// same native pass, so this is not sheet-specific. The FIX
				// here does not depend on the diagnosis: apply the wheel by
				// hand, exactly the way DrawRail() already does for its own
				// (never-a-BeginChild, always hand-rolled) scroll -- three
				// rows per notch, a plain desktop-scroll amount for a body
				// whose rows come in 44px bands. `SetScrollY()` clamps to
				// [0, ScrollMax] internally, so an initial 0-vs-stale
				// ScrollMax race on the child's first frame cannot send this
				// negative or past the bottom. ApplyChildWheelScroll() above
				// is this same check, factored out so the Inspector body
				// gets it too -- see that function's own comment.
				ApplyChildWheelScroll();

				// D26: THE SHEET SCROLLS BY THE SAME ONE MECHANISM THE
				// INSPECTOR DOES -- see ScrollView in Layout.h.
				//
				// This region is where "the scrollbar moves but the content
				// doesn't" came from, and it is worth being precise about
				// why, because the shape of the bug is invisible: every row
				// below was laid out from `rc.y0`, the sheet body's fixed
				// SCREEN coordinate. ImGui scrolls a child by moving its
				// cursor, not by translating the draw list, so a body that
				// never reads the cursor is pinned to the screen no matter
				// what the scroll offset is. The scrollbar was real -- the
				// rows' own InvisibleButtons pushed the content extent past
				// the child's height, so a range existed and the thumb slid
				// along it -- and it drove nothing at all.
				//
				// P3b fixed exactly this in the Inspector body and the
				// explain page, and did it inline in both. The sheet, the
				// largest scrolling region in the shell, was simply not one
				// of the places that got the four lines. That is the reason
				// the arithmetic is a named function now rather than a third
				// copy: the next body gets it by calling it.
				//
				// `rc` from here down is the SCROLLED body -- same width,
				// same height, origin moved by the scroll -- so every
				// existing absolute-y calculation below pans as one piece
				// with no other edit.
				const ScrollView view =
					ScrollView::Begin( rcRegion, ImGui::GetCursorScreenPos().y );
				const Rect rc = view.rcBody;

				// D20.2. Column geometry -- widths, origins and the per-column
				// lane the drawer may have narrowed -- comes from Layout.cpp
				// and nowhere else. This function decides WHICH ROWS go in a
				// column; it does not decide where a column is.
				const SheetColumnSet cols =
					LayOutSheetColumns( rc.Width(), flOccludedPx, nColumns, Scale() );

				// ---- pack the groups into the columns --------------------
				// THE UNIT OF PACKING IS A GROUP, NEVER A ROW. index.html's
				// own sheet does this ("greedy balance by row weight, not by
				// group count") and it is the right rule for a reason the
				// mockup does not have to state: a group split across a
				// column boundary either orphans its rows under no heading or
				// forces the band to be repeated at the top of the next
				// column. The first is unreadable and the second makes one
				// declared group look like two. Keeping a group whole costs
				// some balance and buys the row grammar intact.
				//
				// Weight is LINES, not rows -- a composite is n x 44 (SPEC
				// §4.2), so counting it as one would let a column holding
				// three composites overflow while looking short.
				struct Block { size_t nFirst = 0, nCount = 0; size_t nGroup = 0; int nLines = 0; };
				std::vector<Block> blocks;

				// Area::RowsInInspector(): the rows are hosted by the
				// Inspector, so the sheet packs NOTHING and the content body
				// below gets the whole region. Skipping the packing loop --
				// rather than packing and then not drawing -- is what makes
				// the body start at the top instead of below an invisible
				// 360px of reserved row space.
				const bool bRowsElsewhere = pArea->AreRowsInInspector();

				for ( size_t i = 0; !bRowsElsewhere && i < pArea->EntryCount(); ++i )
				{
					// A full-width Note is drawn above the columns, below.
					if ( pArea->EntryAt( i ).IsFullWidthNote() )
						continue;
					const size_t nGroup = pArea->GroupOf( i );
					// A band is emitted when the group index CHANGES, so a
					// group declared with no entries under it draws nothing
					// at all -- an empty heading is the one thing a band
					// must never be. Same rule, now expressed as "a block
					// starts where the group changes".
					if ( blocks.empty() || nGroup != blocks.back().nGroup )
						blocks.push_back( Block{ i, 0, nGroup, 0 } );

					blocks.back().nCount++;
					blocks.back().nLines += LinesFor( pArea->EntryAt( i ) );
				}

				// Greedy: each group goes to the column that is shortest so
				// far. index.html's algorithm, kept identical so the mockup
				// stays the tiebreaker it is declared to be.
				// The pure placement is PackBlocks() (Layout.cpp): the band's
				// own height counts too, and a group pinned with
				// Area::GroupColumn() is placed before the greedy pass.
				std::vector<int> blkLines, blkPin;
				for ( const Block &blk : blocks )
				{
					blkLines.push_back( blk.nLines );
					blkPin.push_back( pArea->GroupPin( blk.nGroup ) );
				}
				const std::vector<int> colOf = PackBlocks( blkLines, blkPin, cols.nColumns );

				// ---- draw ------------------------------------------------
				float yOf[ kMaxSheetColumns ];
				float flTopY = rc.y0 + Px( tok::kM );

				// Full-width Notes (Entry::FullWidth): one band across the sheet above
				// the columns, in the lane of a one-column sheet, so the text starts at
				// column 0's label edge and ends at the last column's control edge. The
				// columns start below it; an area without one starts where it always did.
				if ( !bRowsElsewhere )
				{
					const SheetColumnSet colsFull =
						LayOutSheetColumns( rc.Width(), flOccludedPx, 1, Scale() );
					const Lane &laneFull     = colsFull.cols[ 0 ].lane;
					const float flOriginFull = rc.x0 + colsFull.cols[ 0 ].rc.x0;
					for ( size_t i = 0; i < pArea->EntryCount(); ++i )
					{
						const Entry &entry = pArea->EntryAt( i );
						if ( !entry.IsFullWidthNote() )
							continue;
						if ( DrawEntryRow( entry, laneFull, flOriginFull, flTopY, SelectedEntry() == &entry ) )
						{
							Select( &entry );
							s_eFocusRegion = Region::Sheet;
						}
						flTopY += EntryHeightPx( entry );
					}
				}
				for ( int c = 0; c < cols.nColumns; ++c )
					yOf[ c ] = flTopY;

				for ( size_t b = 0; b < blocks.size(); ++b )
				{
					const Block &blk = blocks[ b ];
					const int    c   = colOf[ b ];

					// Each column has its OWN lane, and right-binding holds
					// within it: every rect a row places comes from this
					// column's lane and this column's origin, so SPEC §2.2's
					// two hard vertical lines exist once per column rather
					// than once per sheet.
					const Lane &lane      = cols.cols[ c ].lane;
					const float flOriginX = rc.x0 + cols.cols[ c ].rc.x0;
					const Rect  rcCol { flOriginX, rc.y0,
					                    flOriginX + Px( lane.flWidth ), rc.y1 };

					if ( blk.nGroup < pArea->Groups().size() )
						yOf[ c ] = DrawGroupBand( *pArea, blk.nGroup, rcCol, yOf[ c ] );

					for ( size_t k = 0; k < blk.nCount; ++k )
					{
						const Entry &entry = pArea->EntryAt( blk.nFirst + k );
						const bool   bSel  = ( SelectedEntry() == &entry );

						if ( DrawEntryRow( entry, lane, flOriginX, yOf[ c ], bSel ) )
						{
							Select( &entry );
							s_eFocusRegion = Region::Sheet;
						}
						// n x 44 for a composite, 44 for everything else --
						// from Band.cpp, never from a call site (SPEC §4.2
						// clause 1).
						yOf[ c ] += EntryHeightPx( entry );

						// SPEC §6.3's inline expansion, beneath the row that
						// owns the params -- see DrawInlineParams.
						yOf[ c ] = DrawInlineParams( entry, lane, flOriginX, yOf[ c ] );
					}
				}

				// A content area's body, beneath its own rows (Area::Content).
				// Only ever one column here: Solve() forces nColumns to 1 for
				// an area with a content body, because one scrolling body
				// cannot be cut in half.
				bool bFillsRegion = false;
				if ( pArea->HasContent() )
				{
					bFillsRegion = true;
					const Lane &lane      = cols.cols[ 0 ].lane;
					const float flOriginX = rc.x0 + cols.cols[ 0 ].rc.x0;
					const Rect  rcCol { flOriginX, rc.y0,
					                    flOriginX + Px( lane.flWidth ), rc.y1 };
					DrawContentBody( *pArea, rcCol, yOf[ 0 ] + Px( tok::kM ), rc.y1 );

					// A content body SIZES ITSELF to what is left of the
					// region and scrolls internally, in its own nested
					// child. So the sheet's extent is the region, not the
					// rows above it -- and it takes no trailing pad, or the
					// sheet would grow a few pixels of scroll range that
					// exist purely to be scrolled past.
					yOf[ 0 ] = std::max( yOf[ 0 ], rc.y1 );
				}

				// ---- hand ImGui the extent ------------------------------
				// The other half of the mechanism. Without this the child
				// has no scroll range and everything past the bottom edge
				// is drawn and clipped away; the rows' own InvisibleButtons
				// give a range only by accident, and one measured from
				// where the buttons happened to land rather than from the
				// TALLEST column -- which for a two-column sheet is not
				// generally the last one drawn. A Dummy at the origin
				// states it exactly, once, however many columns there are.
				float flBottom = view.flOriginY;
				for ( int c = 0; c < cols.nColumns; ++c )
					flBottom = std::max( flBottom, yOf[ c ] );

				ImGui::SetCursorScreenPos( ImVec2( rc.x0, view.flOriginY ) );
				ImGui::Dummy( ImVec2( 1.0f, view.ContentHeight(
					flBottom, bFillsRegion ? 0.0f : Px( tok::kM ) ) ) );
			}
			ImGui::EndChild();
		}

		// =================================================================
		//  Region 3 -- the Inspector (SPEC §5)
		// =================================================================
		// NOTE THE SHAPE OF THIS CODE, because it is the design's main
		// defence: every function below takes a `const Entry &` and reads
		// it. None of them takes a callback, a lambda, a draw list from a
		// category, or a string a panel typed. There is no parameter
		// anywhere in this section through which a category file could
		// place a pixel in the Inspector -- that is SPEC §5.2 clause 0
		// enforced by there being nothing to call rather than by a rule
		// someone has to remember.
		void DrawModeStrip( const Rect &rc, const Entry *pEntry )
		{
			HLine( rc.x0, rc.x1, rc.y1 - Hairline(), Col( Role::LineRegion ) );

			const float flCloseW = Px( 22.0f ) + Px( tok::kS );

			// The mode strip's own close glyph -- SPEC §8.05 names it as
			// one of the three ways the Inspector is hidden. Drawn (and
			// hit-tested) before the `!pEntry` early return below (issue
			// #95): Overview has no mode cells, but the strip -- and its
			// close button -- are still on screen and must stay clickable.
			const Rect rcClose { rc.x1 - Px( 14.0f ) - Px( 22.0f ), rc.y0, rc.x1 - Px( 14.0f ), rc.y1 };
			ImGui::SetCursorScreenPos( ImVec2( rcClose.x0, rcClose.y0 + ( rcClose.Height() - Px( 22.0f ) ) * 0.5f ) );
			if ( ImGui::InvisibleButton( "##inspclose", ImVec2( Px( 22.0f ), Px( 22.0f ) ) ) )
				SetHost( InspectorHost::Hidden );
			Label( rcClose, TypeRole::Meta,
			       ImGui::IsItemHovered() ? Col( Role::TextPrimary ) : Col( Role::TextMeta ),
			       "x", TextAlign::Center );

			if ( !pEntry )
			{
				// SPEC §5.1: Overview "replaces the strip entirely".
				Label( { rc.x0 + Px( 14.0f ), rc.y0, rc.x1 - Px( 14.0f ) - flCloseW, rc.y1 },
				       TypeRole::Section, Col( Role::TextMeta ), "OVERVIEW" );
				return;
			}

			const ModeCounts counts = CountsFor( *pEntry );
			const InspectorMode eActive = CurrentMode( pEntry );
			const float flCellW  = ( rc.Width() - 2.0f * Px( 14.0f ) - flCloseW ) * 0.5f;

			for ( int i = 0; i < 2; ++i )
			{
				const InspectorMode eMode = i == 0 ? InspectorMode::Configure : InspectorMode::Details;
				const bool bOn = eMode == eActive;
				const Rect rcCell { rc.x0 + Px( 14.0f ) + i * flCellW, rc.y0,
				                    rc.x0 + Px( 14.0f ) + ( i + 1 ) * flCellW, rc.y1 };

				ImGui::SetCursorScreenPos( ImVec2( rcCell.x0, rcCell.y0 ) );
				ImGui::PushID( i );
				if ( ImGui::InvisibleButton( "##mode", ImVec2( rcCell.Width(), rcCell.Height() ) ) )
				{
					s_eMode = eMode;
					s_bModeOverridden = true;
				}
				ImGui::PopID();

				// SPEC §5.1: the cells "are not tabs the designer fills;
				// they are a readout of what depth this selection actually
				// has". The counter is therefore computed from the
				// registration every frame (Layout.cpp's CountsFor) and is
				// never a number anyone typed.
				char szCell[ 48 ];
				const bool bRo = eMode == InspectorMode::Configure && counts.bReadOnly;
				const int  nCount = eMode == InspectorMode::Configure ? counts.nConfigure : counts.nDetails;
				if ( bRo )
					snprintf( szCell, sizeof( szCell ), "CONFIGURE  ro" );
				else
					snprintf( szCell, sizeof( szCell ), "%s  %d",
						eMode == InspectorMode::Configure ? "CONFIGURE" : "DETAILS", nCount );

				// D18: the strip is keyboard-reachable now (Tab to the
				// Inspector, Up onto index -1), so it needs to be able to
				// SHOW that it has the focus. Without this the keys worked
				// and nothing on screen said so, which is the same "renders
				// but does nothing" in reverse and just as hard to trust.
				if ( s_eFocusRegion == Region::Inspector && s_nInspectorFocus < 0 )
					Fill( { rcCell.x0, rcCell.y0, rcCell.x1, rcCell.y1 }, Accent( 0.10f ) );

				Label( rcCell, TypeRole::Section,
				       bOn ? Col( Role::AccentSeg ) : ( bRo ? Col( Role::TextMeta ) : Col( Role::TextLabel ) ),
				       szCell, TextAlign::Center );
				if ( bOn )
					Fill( { rcCell.x0, rcCell.y1 - Px( 2.0f ), rcCell.x1, rcCell.y1 }, Col( Role::AccentBase ) );
			}
			// Close glyph already drawn above, before the !pEntry return.
		}

		float DrawWrapped( const Rect &rc, TypeRole eRole, ImU32 col, const char *pszText, float y )
		{
			ImGui::PushFont( FontFor( eRole ) );
			const float flWrap = rc.Width();
			const ImVec2 size = ImGui::CalcTextSize( pszText, nullptr, false, flWrap );
			ImGui::GetWindowDrawList()->AddText( nullptr, ImGui::GetFontSize(),
				ImVec2( rc.x0, y ), col, pszText, nullptr, flWrap );
			ImGui::PopFont();
			return y + size.y;
		}

		// The first entry of the area whose Inspector verb is shown: the one
		// Enter/Space fires from the Overview.
		const Entry *FirstOverviewVerb( const Area &area )
		{
			for ( size_t i = 0; i < area.EntryCount(); ++i )
				if ( area.EntryAt( i ).InspectorVerbShown() )
					return &area.EntryAt( i );
			return nullptr;
		}

		// ---- an entry's Inspector-only verb (Entry::InspectorVerb) --------
		// One row: the verb's label on the left, its chip on the right (the
		// "Reset to inherited" row's geometry). Returns the y below it, or `y`
		// unchanged when the entry has none shown. bFocused is the keyboard
		// ring, drawn as the selected-row fill.
		float DrawInspectorVerbRow( const Rect &rcIn, float y, const Entry &entry, bool bFocused )
		{
			if ( !entry.InspectorVerbShown() )
				return y;
			const char *pszVerb = entry.InspectorVerbVerb().c_str();
			const float flVerbW = MeasureText( TypeRole::Meta, pszVerb ).x + Px( tok::kVerbPadX ) * 2.0f;
			const Rect  rcLine { rcIn.x0, y, rcIn.x1, y + Px( tok::kControlH ) };
			if ( bFocused )
				Fill( rcLine, Accent( 0.10f ) );
			Label( { rcLine.x0, rcLine.y0, rcLine.x1 - flVerbW - Px( tok::kM ), rcLine.y1 },
			       TypeRole::Label, Col( Role::TextLabel ), entry.InspectorVerbLabel().c_str() );
			controls::VerbSpec verb{ pszVerb, controls::Intent::Accent, true };
			ImGui::PushID( entry.Id().c_str() );
			ImGui::PushID( "##inspverb" );
			const int nPressed = controls::VerbStrip(
				ImRect( rcLine.x1 - flVerbW, rcLine.y0, rcLine.x1, rcLine.y1 ), "verb", &verb, 1 );
			ImGui::PopID();
			ImGui::PopID();
			if ( nPressed == 0 )
				entry.InvokeInspectorVerb();
			return y + Px( tok::kControlH ) + Px( tok::kS );
		}

		// ---- an entry's Inspector-only switch (Entry::InspectorSwitch) -----
		// One labelled switch row in the Row grammar's lane. Returns the y below
		// it, or `y` unchanged when the entry has none.
		float DrawInspectorSwitchRow( const Rect &rcIn, float y, const Entry &entry )
		{
			if ( !entry.HasInspectorSwitch() )
				return y;
			const Lane   lane = Lane::ForColumn( rcIn.Width() / Scale() );
			const RowCtx row  = RowCtx::ForRow( lane, rcIn.x0, y );
			ImRect rcLabel, rcValue;
			row.SplitLabelZone( 0.0f, &rcLabel, &rcValue );
			Label( { rcLabel.Min.x, rcLabel.Min.y, rcLabel.Max.x, rcLabel.Max.y },
			       TypeRole::Label, Col( Role::TextLabel ), entry.InspectorSwitchLabel().c_str() );
			bool b = entry.InspectorSwitchValue();
			ImGui::PushID( entry.Id().c_str() );
			if ( controls::Switch( row, "inspswitch", &b ) )
				entry.SetInspectorSwitch( b );
			ImGui::PopID();
			return y + Px( tok::kRowH );
		}

		// ---- a readout page (Entry::ReadoutPage) --------------------------
		// The graph, then the facts. Label and value each wrap in their own half,
		// so neither can be cut or run into the other at any Inspector width.
		float DrawReadoutPage( const Rect &rcIn, float y, const Entry &entry )
		{
			const SampleWindow win = entry.SampleData();
			if ( win.nCount )
			{
				const ImRect rcGraph( rcIn.x0, y, rcIn.x1, y + Px( 72.0f ) );
				controls::GraphBody( rcGraph, win.pflSamples, win.nCount,
				                     win.flCeiling, win.flOutlier, win.nAxisSlots );
				y = rcGraph.Max.y + Px( tok::kS );
			}

			const float flSplit = rcIn.x0 + rcIn.Width() * 0.5f;
			for ( size_t i = 0; i < entry.LiveCount(); ++i )
			{
				const Fact fact = entry.LiveAt( i ).second();
				if ( fact.sLabel.empty() && fact.sValue.empty() )
					continue;
				if ( fact.sLabel.empty() )
				{
					y = DrawWrapped( rcIn, TypeRole::Meta, Col( Role::TextMeta ), fact.sValue.c_str(), y )
						+ Px( tok::kS );
				}
				else if ( fact.sValue.empty() )
				{
					y += Px( tok::kXS );
					HLine( rcIn.x0, rcIn.x1, y, Col( Role::Line ) );
					y += Px( tok::kM );
					y = DrawWrapped( rcIn, TypeRole::Section, Col( Role::TextMeta ), fact.sLabel.c_str(), y )
						+ Px( tok::kS );
				}
				else
				{
					const float yLabel = DrawWrapped( { rcIn.x0, y, flSplit - Px( tok::kS ), rcIn.y1 },
						TypeRole::Label, Col( Role::TextLabel ), fact.sLabel.c_str(), y );
					const float yValue = DrawWrapped( { flSplit, y, rcIn.x1, rcIn.y1 },
						TypeRole::Meta, Col( Role::AccentValue ), fact.sValue.c_str(), y );
					y = std::max( yLabel, yValue ) + Px( tok::kXS );
				}
			}
			return y;
		}

		// ---- CONFIGURE (SPEC §5.1, §5.3) ---------------------------------
		// Returns the y of the content's bottom edge. Every Inspector body
		// returns it, and DrawInspector turns the total into the child's
		// scroll range -- see the note there. The layout below is otherwise
		// untouched: still one absolute `y` walking down, still the same row
		// grammar and the same lane.
		float DrawConfigure( const Rect &rc, const Entry &entry )
		{
			const float flPad = Px( tok::kInspectorPad );
			const Rect  rcIn  { rc.x0 + flPad, rc.y0 + flPad, rc.x1 - flPad, rc.y1 };
			float y = rcIn.y0;

			Label( { rcIn.x0, y, rcIn.x1, y + Px( 18.0f ) }, TypeRole::Title,
			       Col( Role::TextPrimary ), entry.Title().c_str() );
			y += Px( shelltok::kTitleLine );

			// Generator 1: .Help(). Required by law, so this is never empty.
			y = DrawWrapped( rcIn, TypeRole::Body, Col( Role::TextBody ), entry.HelpText().c_str(), y );
			y += Px( tok::kM );

			// The disabled reason or the validation error, if there is one.
			const std::string sReason = entry.DisabledReason();
			if ( !sReason.empty() )
			{
				y = DrawWrapped( rcIn, TypeRole::Body, Col( Role::WarnText ), sReason.c_str(), y );
				y += Px( tok::kS );
			}

			// A List's verbs owe a reason too when they are dimmed -- the
			// same contract DisabledUnless() has for a row, one line per
			// verb, so a greyed "Delete" can always be explained here.
			for ( size_t i = 0; i < entry.ListActionCount(); ++i )
			{
				const ListVerb &la = entry.ListActionAt( i );
				const std::string sWhy = la.fnDisabledReason ? la.fnDisabledReason() : std::string();
				if ( sWhy.empty() )
					continue;
				const std::string sLine = la.sLabel + ": " + sWhy;
				y = DrawWrapped( rcIn, TypeRole::Body, Col( Role::WarnText ), sLine.c_str(), y );
				y += Px( tok::kS );
			}

			// Profiles v2: the row's relation to the session profile's
			// parent, in words, and the one verb that changes it. Only while
			// there IS a parent and the row resolves to a config key -- see
			// DrawInheritMark() for the sheet-side half and Registry.h's
			// KeyStateFor() for what "resolves" means.
			{
				const std::string sParent = Reg().InheritedParent();
				const InheritState eOwn = Reg().KeyStateFor( entry );
				std::vector<std::string> vOverridden;
				if ( !sParent.empty() )
				{
					if ( eOwn == InheritState::Overridden )
						vOverridden.push_back( Registry::KeyOf( entry ) );
					for ( size_t i = 0; i < entry.ParamCount(); ++i )
						if ( Reg().KeyStateFor( entry.ParamAt( i ) ) == InheritState::Overridden )
							vOverridden.push_back( Registry::KeyOf( entry.ParamAt( i ) ) );
				}
				if ( !sParent.empty() && ( eOwn != InheritState::Plain || !vOverridden.empty() ) )
				{
					if ( vOverridden.empty() )
					{
						const std::string sLine = "inherited from " + sParent;
						y = DrawWrapped( rcIn, TypeRole::Meta, Col( Role::TextMeta ), sLine.c_str(), y );
						y += Px( tok::kS );
					}
					// Launch-option lock, live-QC fix #4: a launch-locked
					// row's config value cannot change for the session
					// through ANY door (SetById() refuses it, the row's own
					// control is disabled) -- "Reset to inherited" is a
					// third door, ResetKeyToInherited() by string key rather
					// than through Entry::ResetToDefault(), so it needed
					// its own guard rather than inheriting that function's.
					// Hidden outright (entry.IsLaunchLocked() below) rather
					// than shown-but-refused: the row is a plain Entry
					// (LockedByLaunchOption() is Entry-only, per Registry.h),
					// so `entry` itself is always the right thing to ask.
					else if ( entry.IsLaunchLocked() )
					{
						const std::string sWord = vOverridden.size() > 1 && eOwn != InheritState::Overridden
							? "overridden (parameters)" : "overridden";
						y = DrawWrapped( rcIn, TypeRole::Meta, Col( Role::AccentValue ), sWord.c_str(), y );
						y += Px( tok::kS );
					}
					else
					{
						// "overridden" and, on the same line, the verb. Chip
						// geometry is the verb atom's own (VerbAt's padding);
						// only its rect is chosen here, right-bound like
						// every other control in the Inspector.
						const char *pszVerb = "Reset to inherited";
						const float flVerbW = MeasureText( TypeRole::Meta, pszVerb ).x + Px( tok::kVerbPadX ) * 2.0f;
						const float flLineH = Px( tok::kControlH );
						const Rect  rcLine { rcIn.x0, y, rcIn.x1, y + flLineH };
						const std::string sWord = vOverridden.size() > 1 && eOwn != InheritState::Overridden
							? "overridden (parameters)" : "overridden";
						Label( { rcLine.x0, rcLine.y0, rcLine.x1 - flVerbW - Px( tok::kM ), rcLine.y1 },
						       TypeRole::Meta, Col( Role::AccentValue ), sWord.c_str() );
						controls::VerbSpec verb{ pszVerb, controls::Intent::Neutral, true };
						ImGui::PushID( "##inherit" );
						const int nPressed = controls::VerbStrip(
							ImRect( rcLine.x1 - flVerbW, rcLine.y0, rcLine.x1, rcLine.y1 ), "reset", &verb, 1 );
						ImGui::PopID();
						if ( nPressed == 0 )
						{
							// The row AND its parameters, the same scope
							// ResetToDefault() has (D6): one press puts the
							// whole declaration back on the parent.
							for ( const std::string &sKey : vOverridden )
								Reg().ResetKeyToInherited( sKey );
						}
						y += flLineH + Px( tok::kS );
					}
				}
			}

			y = DrawInspectorVerbRow( rcIn, y, entry,
				s_eFocusRegion == Region::Inspector && s_nInspectorFocus == 0 && entry.ReadOnly() );

			y = DrawInspectorSwitchRow( rcIn, y, entry );

			// A Note's Inspector page carries its WHOLE text (the sheet row may end in
			// "..."), in the sheet's tone.
			if ( entry.IsNote() )
			{
				const std::string sText = entry.SummaryText();
				return sText.empty() ? y
					: DrawWrapped( rcIn, TypeRole::Body, NoteColor( entry, false ), sText.c_str(), y );
			}

			if ( entry.IsReadoutPage() )
				return DrawReadoutPage( rcIn, y, entry );

			if ( entry.ReadOnly() && !entry.HasInspectorSwitch() )
			{
				// SPEC §5.1: "For a read-only row the values block is
				// replaced by one sentence saying so and pointing at
				// Details." (A row with an Inspector switch has something
				// to set, so it skips the sentence.)
				return DrawWrapped( rcIn, TypeRole::Body, Col( Role::TextMeta ),
					"This row is a readout -- there is nothing here to set. Its live values are in DETAILS.", y );
			}

			// A List band is six lines of list box and verb strip; drawing
			// it a second time in the Inspector's VALUES block (as every
			// other row is) put a duplicate list, with a duplicate Create
			// / Copy / Edit / Delete, beside the real one. The sheet's copy
			// is the control; this page carries its help, its verbs'
			// reasons (above) and its facts (DETAILS).
			if ( entry.GetKind() == Kind::Composite && entry.GetCompositeKind() == CompositeKind::List )
			{
				const std::string sNow = CompositeValue( entry );
				const std::string sLine = sNow.empty()
					? std::string( "Nothing selected. Its live facts are in DETAILS." )
					: "Selected: " + sNow + ". Its live facts are in DETAILS.";
				return DrawWrapped( rcIn, TypeRole::Body, Col( Role::TextMeta ), sLine.c_str(), y );
			}

			// The row's picture, if it declared one (Registry.h's PictureKind). Above
			// VALUES, not below the params: it is what the params are judged against,
			// so it has to be on screen while they are dragged. Its height is asked for
			// before anything is drawn, so the rows below never move.
			if ( entry.PictureOf() != PictureKind::Nothing )
			{
				const ImVec2 sz = overlay::Pictures_Size( entry.PictureOf(), rcIn.Width() );
				overlay::Pictures_Draw( entry.PictureOf(), ImRect( rcIn.x0, y, rcIn.x0 + sz.x, y + sz.y ) );
				y += sz.y + Px( tok::kM );
			}

			// The values block: the row's own control as an Inspector row,
			// then its Params, all at the same 44 height and the same
			// grammar (SPEC §5.3's amendment -- 44, not 40, because the
			// Sheet is the host a promoted parameter ends up in).
			HLine( rcIn.x0, rcIn.x1, y, Col( Role::Line ) );
			y += Px( tok::kS );
			Label( { rcIn.x0, y, rcIn.x1, y + Px( 14.0f ) }, TypeRole::Section,
			       Col( Role::TextMeta ), "VALUES" );

			// The reset link, right-aligned on the VALUES header -- D6's
			// "reset moves into the Inspector", and the successor to the
			// legacy Config panel's per-group links (issue #43). It resets
			// the row AND its parameters together, which is what makes it a
			// GROUP reset and not merely a row one: the old "UI Scale" group
			// is exactly the `UI scale` row plus its two params.
			//
			// It appears only when there is something to undo, so the
			// Inspector does not carry a permanently-dead affordance --
			// and, since the launch-option lock's live-QC fix #4, only
			// when the row isn't launch-locked: Entry::ResetToDefault()
			// itself is now a guarded no-op for a locked row (Registry.cpp),
			// but showing a "reset" that silently does nothing is its own
			// bug (run2/04's evidence), so it's hidden here too.
			if ( entry.HasDefault() && !entry.IsAtDefault() && !entry.IsLaunchLocked() )
			{
				const char *pszReset = "reset";
				const float flResetW = MeasureText( TypeRole::Meta, pszReset ).x + Px( tok::kS ) * 2.0f;
				const Rect rcReset { rcIn.x1 - flResetW, y - Px( tok::kXS ),
				                     rcIn.x1, y + Px( 18.0f ) };
				ImGui::SetCursorScreenPos( ImVec2( rcReset.x0, rcReset.y0 ) );
				ImGui::PushID( "##resetrow" );
				const bool bReset = ImGui::InvisibleButton( "r",
					ImVec2( rcReset.Width(), rcReset.Height() ) );
				const bool bHover = ImGui::IsItemHovered();
				ImGui::PopID();
				Label( rcReset, TypeRole::Meta,
				       bHover ? Col( Role::AccentBase ) : Col( Role::TextMeta ),
				       pszReset, TextAlign::Center );
				if ( bReset )
					entry.ResetToDefault();
			}
			y += Px( shelltok::kSectionLine );

			const Lane lane = Lane::ForColumn( rcIn.Width() / Scale() );
			// D18: index 0 is the entry's own row. It reuses the row's
			// existing SELECTED fill rather than inventing a focus treatment
			// -- inside the Inspector "selected" and "focused" are the same
			// thing, because the Inspector only ever shows one entry.
			const bool bFocusOwnRow =
				( s_eFocusRegion == Region::Inspector && s_nInspectorFocus == 0 );
			// SPEC §2.4's affordance column belongs to the SHEET: it
			// advertises that there is depth behind a row. Inside the
			// Inspector you are already in that depth, so a chevron here
			// would point at nothing -- and a lock is redundant next to the
			// mode strip's own `ro` marker.
			DrawEntryRow( entry, lane, rcIn.x0, y, bFocusOwnRow, /* bAffordance */ false );
			y += EntryHeightPx( entry );

			// index.html's `parameters  <n> of N` header. The denominator is
			// the Six Budget itself (ui::ParamBudget(), Registry.cpp's
			// kParamBudget) -- read live rather than a hand-copied literal,
			// which is exactly what silently went stale (requests-2026-09-07
			// item 12: this string still said "of 6" after the budget was
			// raised to 7) -- so the header is also the place the budget is
			// visible to a user rather than only to a test.
			if ( entry.ParamCount() )
			{
				y += Px( tok::kM );
				const std::string sHead =
					controls::ParametersHeaderText( entry.ParamCount(), ParamBudget() );
				Label( { rcIn.x0, y, rcIn.x1, y + Px( 14.0f ) }, TypeRole::Section,
				       Col( Role::TextMeta ), sHead.c_str() );
				y += Px( shelltok::kSectionLine );
			}

			for ( size_t i = 0; i < entry.ParamCount(); ++i )
			{
				const Parameter &param = entry.ParamAt( i );
				const RowCtx row = RowCtx::ForRow( lane, rcIn.x0, y );
				const peek::Row peekRow( param.Id(), peek::Host::Inspector, row.Bounds().Min, row.Bounds().Max,
					entry.IsSeenInGame() && param.GetKind() == Kind::Slider );

				// D18: params are keyboard-focusable (index 1..n), and the
				// fill is the same Accent 8% a selected sheet row uses -- one
				// visual language for "the keys are pointed here", wherever
				// here happens to be.
				if ( s_eFocusRegion == Region::Inspector &&
				     s_nInspectorFocus == (int)i + 1 )
				{
					const ImRect rcF = row.Bounds();
					Fill( { rcF.Min.x, rcF.Min.y, rcF.Max.x, rcF.Max.y }, Accent( 0.08f ) );
				}

				HLine( row.Bounds().Min.x, row.Bounds().Max.x, row.Bounds().Max.y - Hairline(), Col( Role::Line ) );

				// SPEC §3.13's inheritance: a param under a disabled parent is
				// itself disabled, EXCEPT when it is the cause -- which is why
				// this is an OR of two independent predicates rather than a
				// walk up to the owner. `bReason` is the param's own; `sReason`
				// (the parent's, computed above) supplies the inherit half.
				const std::string sParamReason = param.DisabledReason();
				const bool bParamDisabled = !sParamReason.empty() || !sReason.empty();
				const ScopedDim dimParam( bParamDisabled );

				ImRect rcLabel, rcValue;
				// This loop is the Inspector's own -- see DrawSharedControl's
				// Region::Inspector just below.
				SplitValueColumn( param, FormatDeclValue( param ), row,
					Region::Inspector, &rcLabel, &rcValue );

				Label( { rcLabel.Min.x, rcLabel.Min.y, rcLabel.Max.x, rcLabel.Max.y },
				       TypeRole::Label, Col( Role::TextLabel ), param.Title().c_str() );
				DrawInheritMark( param, rcLabel, param.Title().c_str() );

				ImGui::PushID( (int)i + 1000 );
				if ( bParamDisabled )
					ImGui::BeginDisabled();
				// The SAME painter the sheet row uses -- SPEC §5.3's "a
				// promoted parameter ends up in the Sheet" only holds if the
				// two are literally one code path.
				DrawSharedControl( param, row, "pctl", param.Id(), Region::Inspector,
					( s_eFocusRegion == Region::Inspector &&
					  s_nInspectorFocus == (int)i + 1 ) ? s_nBankChip : -1,
					&rcValue );
				if ( bParamDisabled )
					ImGui::EndDisabled();
				ImGui::PopID();
				y += Px( tok::kRowH );

				// The param's own reason, under its row. The parent's is
				// already printed once at the top; repeating it per param
				// would be noise.
				if ( !sParamReason.empty() )
				{
					y = DrawWrapped( rcIn, TypeRole::Meta, Col( Role::WarnText ),
					                 sParamReason.c_str(), y ) + Px( tok::kXS );
				}
			}
			return y;
		}

		// ---- DETAILS (SPEC §5.1, §5.4) -----------------------------------
		float DrawDetails( const Rect &rc, const Entry &entry )
		{
			const float flPad = Px( tok::kInspectorPad );
			const Rect  rcIn  { rc.x0 + flPad, rc.y0 + flPad, rc.x1 - flPad, rc.y1 };
			float y = rcIn.y0;

			Label( { rcIn.x0, y, rcIn.x1, y + Px( 18.0f ) }, TypeRole::Title,
			       Col( Role::TextPrimary ), entry.Title().c_str() );
			y += Px( 24.0f );

			y = DrawInspectorVerbRow( rcIn, y, entry,
				s_eFocusRegion == Region::Inspector && s_nInspectorFocus == 0 && entry.ReadOnly() );

			// The binding grid. Typed by nobody -- every row below is read
			// off the registration, which is what makes Details impossible
			// to fill with prose someone wanted somewhere.
			const float flKeyW = rcIn.Width() * 0.34f;
			const auto Grid = [ & ]( const char *pszKey, const std::string &sVal )
			{
				if ( sVal.empty() )
					return;
				Label( { rcIn.x0, y, rcIn.x0 + flKeyW, y + Px( 16.0f ) },
				       TypeRole::Section, Col( Role::TextMeta ), pszKey );
				// Wrapped, not clipped: a binding grid whose whole job is
				// to answer "what is this bound to" cannot afford to
				// truncate the answer, and `now` for a Facts row is a
				// whole sentence.
				const float yAfter = DrawWrapped( { rcIn.x0 + flKeyW, y, rcIn.x1, rcIn.y1 },
				                                  TypeRole::Meta, Col( Role::TextPrimary ), sVal.c_str(), y );
				y = std::max( y + Px( 20.0f ), yAfter + Px( tok::kXS ) );
			};

			// A composite's `now` is its RESOLVED value, the same string the
			// band's line 1 and the palette show. Printing its A-axis
			// binding put `0` under a VALUES line reading
			// `top-right · 32 / 32`, two lines apart on the same page.
			Grid( "NOW", ( entry.GetKind() == Kind::Facts || entry.IsNote() )
				? entry.SummaryText()
				: entry.GetKind() == Kind::Composite
					? CompositeValue( entry )
				: ( entry.Binding().IsBound() ? ValueToString( entry.Binding().Get() ) : std::string() ) );
			Grid( "DEFAULT", ValueToString( entry.DefaultValue() ) );
			if ( entry.HasRange() )
			{
				char sz[ 64 ];
				snprintf( sz, sizeof( sz ), "%g .. %g", entry.Lo(), entry.Hi() );
				Grid( "RANGE", sz );
			}
			if ( !entry.Options().empty() )
			{
				std::string sOpts;
				for ( const Option &opt : entry.Options() )
					sOpts += ( sOpts.empty() ? "" : " · " ) + std::string( opt.pszLabel ? opt.pszLabel : "" );
				Grid( "OPTIONS", sOpts );
			}
			Grid( "KIND", KindName( entry.GetKind() ) );
			Grid( "KEY", entry.Id() );

			// The .Live() block -- generator 4. SPEC §5.4: the lambda runs
			// "only for the selected entry", which is exactly what this
			// loop's placement guarantees; nothing calls it for a row that
			// is not on screen in this mode.
			if ( entry.LiveCount() && !entry.IsReadoutPage() )
			{
				y += Px( tok::kS );
				HLine( rcIn.x0, rcIn.x1, y, Col( Role::Line ) );
				y += Px( tok::kM );
				Label( { rcIn.x0, y, rcIn.x1, y + Px( 14.0f ) }, TypeRole::Section,
				       Col( Role::TextMeta ), "LIVE" );
				y += Px( shelltok::kSectionLine );

				for ( size_t i = 0; i < entry.LiveCount(); ++i )
				{
					const Fact fact = entry.LiveAt( i ).second();
					Label( { rcIn.x0, y, rcIn.x0 + flKeyW, y + Px( 16.0f ) },
					       TypeRole::Section, Col( Role::TextMeta ), fact.sLabel.c_str() );
					y = DrawWrapped( { rcIn.x0 + flKeyW, y, rcIn.x1, rcIn.y1 },
					                 TypeRole::Meta, Col( Role::AccentValue ), fact.sValue.c_str(), y );
					y += Px( tok::kXS );
				}
			}
			return y;
		}

		// ---- OVERVIEW (SPEC §5.5) ----------------------------------------
		float DrawOverview( const Rect &rc, const Area *pArea )
		{
			const float flPad = Px( tok::kInspectorPad );
			const Rect  rcIn  { rc.x0 + flPad, rc.y0 + flPad, rc.x1 - flPad, rc.y1 };
			float y = rcIn.y0;

			if ( !pArea )
				return y;

			char szTitle[ 128 ];
			snprintf( szTitle, sizeof( szTitle ), "%s / %s",
				RailGroupName( RailGroupFor( *pArea ) ), pArea->Title().c_str() );
			Label( { rcIn.x0, y, rcIn.x1, y + Px( 18.0f ) }, TypeRole::Title,
			       Col( Role::TextPrimary ), szTitle );
			y += Px( 26.0f );

			const std::string sSummary = pArea->SummaryText();
			if ( !sSummary.empty() )
			{
				y = DrawWrapped( rcIn, TypeRole::Body, Col( Role::TextBody ), sSummary.c_str(), y );
				y += Px( tok::kM );
			}

			// The area's picture (Area::Picture), where nothing is selected yet.
			if ( pArea->PictureOf() != PictureKind::Nothing )
			{
				const ImVec2 sz = overlay::Pictures_Size( pArea->PictureOf(), rcIn.Width() );
				overlay::Pictures_Draw( pArea->PictureOf(), ImRect( rcIn.x0, y, rcIn.x0 + sz.x, y + sz.y ) );
				y += sz.y + Px( tok::kM );
			}

			// The area's Inspector-only verbs (Entry::InspectorVerb), here so
			// they are reachable on the page an area opens on. Keyboard focus
			// in the Overview fires the first shown one (see the key handler).
			for ( size_t i = 0; i < pArea->EntryCount(); ++i )
			{
				const Entry &eV = pArea->EntryAt( i );
				y = DrawInspectorVerbRow( rcIn, y, eV,
					s_eFocusRegion == Region::Inspector && &eV == FirstOverviewVerb( *pArea ) );
			}

			// SPEC §5.5's budget line: "sheet 9 rows · inspector 14 params
			// · 0 unreachable". The count that would say so if the
			// Inspector ever did become a junk drawer.
			int nParams = 0;
			for ( size_t i = 0; i < pArea->EntryCount(); ++i )
				nParams += (int)pArea->EntryAt( i ).ParamCount();

			HLine( rcIn.x0, rcIn.x1, y, Col( Role::Line ) );
			y += Px( tok::kM );
			char szBudget[ 128 ];
			snprintf( szBudget, sizeof( szBudget ), "sheet %d rows · inspector %d params · 0 unreachable",
				(int)pArea->EntryCount(), nParams );
			return DrawWrapped( rcIn, TypeRole::Meta, Col( Role::TextMeta ), szBudget, y );
		}

		// =================================================================
		//  The Inspector's two CONTENT hosts (P6)
		// =================================================================
		// An area whose rows live in the Inspector (Area::RowsInInspector)
		// replaces CONFIGURE/DETAILS with LINE/FILTER:
		//
		//   LINE   -- what the selected content line is.
		//   FILTER -- the rows that decide which lines are shown at all.
		//
		// Both still obey SPEC §5.2 clause 0: they take a `const Area &` and
		// read it. Nothing a category registered can place a pixel here; the
		// Log supplies lines and rows and the shell decides everything about
		// how either is drawn.
		void DrawContentModeStrip( const Rect &rc, const Area &area )
		{
			HLine( rc.x0, rc.x1, rc.y1 - Hairline(), Col( Role::LineRegion ) );

			const float flCloseW = Px( 22.0f ) + Px( tok::kS );
			const float flCellW  = ( rc.Width() - 2.0f * Px( 14.0f ) - flCloseW ) * 0.5f;

			for ( int i = 0; i < 2; ++i )
			{
				const bool bFilter = ( i == 1 );
				const bool bOn     = ( bFilter == s_bContentFilterHost );
				const Rect rcCell { rc.x0 + Px( 14.0f ) + i * flCellW, rc.y0,
				                    rc.x0 + Px( 14.0f ) + ( i + 1 ) * flCellW, rc.y1 };

				ImGui::SetCursorScreenPos( ImVec2( rcCell.x0, rcCell.y0 ) );
				ImGui::PushID( 200 + i );
				if ( ImGui::InvisibleButton( "##cmode", ImVec2( rcCell.Width(), rcCell.Height() ) ) )
					s_bContentFilterHost = bFilter;
				ImGui::PopID();

				// Same rule as the ordinary strip: the counter is a READOUT of
				// what depth the selection actually has, computed here, never
				// a number anyone typed.
				char szCell[ 48 ];
				if ( bFilter )
					snprintf( szCell, sizeof( szCell ), "FILTER  %d", (int)area.EntryCount() );
				else if ( s_ulSelectedLine )
					snprintf( szCell, sizeof( szCell ), "LINE  %llu",
						(unsigned long long)s_ulSelectedLine );
				else
					snprintf( szCell, sizeof( szCell ), "LINE" );

				if ( s_eFocusRegion == Region::Inspector && s_nInspectorFocus < 0 )
					Fill( { rcCell.x0, rcCell.y0, rcCell.x1, rcCell.y1 }, Accent( 0.10f ) );

				Label( rcCell, TypeRole::Section,
				       bOn ? Col( Role::AccentSeg ) : Col( Role::TextLabel ),
				       szCell, TextAlign::Center );
				if ( bOn )
					Fill( { rcCell.x0, rcCell.y1 - Px( 2.0f ), rcCell.x1, rcCell.y1 },
					      Col( Role::AccentBase ) );
			}

			const Rect rcClose { rc.x1 - Px( 14.0f ) - Px( 22.0f ), rc.y0, rc.x1 - Px( 14.0f ), rc.y1 };
			ImGui::SetCursorScreenPos( ImVec2( rcClose.x0,
				rcClose.y0 + ( rcClose.Height() - Px( 22.0f ) ) * 0.5f ) );
			if ( ImGui::InvisibleButton( "##cinspclose", ImVec2( Px( 22.0f ), Px( 22.0f ) ) ) )
				SetHost( InspectorHost::Hidden );
			Label( rcClose, TypeRole::Meta,
			       ImGui::IsItemHovered() ? Col( Role::TextPrimary ) : Col( Role::TextMeta ),
			       "x", TextAlign::Center );
		}

		// ---- LINE: what the selected content line is ----------------------
		float DrawContentLine( const Rect &rc, const Area &area )
		{
			const float flPad = Px( tok::kInspectorPad );
			const Rect  rcIn  { rc.x0 + flPad, rc.y0 + flPad, rc.x1 - flPad, rc.y1 };
			float y = rcIn.y0;

			if ( !s_ulSelectedLine )
			{
				return DrawWrapped( rcIn, TypeRole::Body, Col( Role::TextMeta ),
					"No line selected. Click a line in the log to see what it is.", y );
			}

			const std::vector<ContentLine> vecLines = area.ContentLines();
			const ContentLine *pLine = nullptr;
			for ( const ContentLine &l : vecLines )
				if ( l.ulSeq == s_ulSelectedLine )
					pLine = &l;

			if ( !pLine )
			{
				// The selection is real but currently filtered out or evicted.
				// Saying which is far more useful than showing nothing -- the
				// line number is still on screen in the strip.
				return DrawWrapped( rcIn, TypeRole::Body, Col( Role::TextMeta ),
					"That line is no longer in view -- the current filter hides it, or the "
					"capture buffer has since dropped it.", y );
			}

			char szTitle[ 48 ];
			std::snprintf( szTitle, sizeof( szTitle ), "line %llu",
				(unsigned long long)pLine->ulSeq );
			Label( { rcIn.x0, y, rcIn.x1, y + Px( 18.0f ) }, TypeRole::Title,
			       Col( Role::TextPrimary ), szTitle );
			y += Px( shelltok::kTitleLine );

			// The text itself, in the severity colour it has in the body, so
			// the Inspector and the line agree at a glance.
			y = DrawWrapped( rcIn, TypeRole::Body, SeverityColor( pLine->nSeverity ),
			                 pLine->sText.c_str(), y );
			y += Px( tok::kM );

			HLine( rcIn.x0, rcIn.x1, y, Col( Role::Line ) );
			y += Px( tok::kS );
			Label( { rcIn.x0, y, rcIn.x1, y + Px( 14.0f ) }, TypeRole::Section,
			       Col( Role::TextMeta ), "FACTS" );
			y += Px( shelltok::kSectionLine );

			static const char *kSeverityName[] = { "info", "debug", "warn", "error" };
			const std::string sTime = ContentTimeText( pLine->ulTimeMs );

			const std::pair<const char *, std::string> facts[] = {
				{ "time",     sTime.empty() ? std::string( "not recorded" ) : sTime },
				{ "severity", kSeverityName[ std::clamp( pLine->nSeverity, 0, 3 ) ] },
				{ "source",   pLine->sScope.empty() ? std::string( "--" ) : pLine->sScope },
			};

			for ( const auto &f : facts )
			{
				Label( { rcIn.x0, y, rcIn.x1, y + Px( 18.0f ) }, TypeRole::Meta,
				       Col( Role::TextMeta ), f.first );
				Label( { rcIn.x0, y, rcIn.x1, y + Px( 18.0f ) }, TypeRole::Meta,
				       Col( Role::TextBody ), f.second.c_str(), TextAlign::Right );
				y += Px( 22.0f );
			}

			return y;
		}

		// ---- FILTER: the rows that decide what the body shows -------------
		float DrawContentFilter( const Rect &rc, const Area &area )
		{
			const float flPad = Px( tok::kInspectorPad );
			const Rect  rcIn  { rc.x0 + flPad, rc.y0 + flPad, rc.x1 - flPad, rc.y1 };
			float y = rcIn.y0;

			const Lane lane = Lane::ForColumn( rcIn.Width() / Scale() );

			// The rows are drawn with the SAME grammar as the sheet's -- same
			// lane, same 44 height, same selected fill, same controls. That is
			// the point of hosting rather than reimplementing: moving a row
			// between regions must not change what it is.
			size_t nLastGroup = (size_t)-1;
			// Whether the selected row is one of THIS area's -- decided while
			// walking the rows we are already walking, rather than by adding
			// an Entry->Area accessor for one comparison.
			bool bSelectedIsOurs = false;
			for ( size_t i = 0; i < area.EntryCount(); ++i )
			{
				const size_t nGroup = area.GroupOf( i );
				if ( nGroup != nLastGroup && nGroup < area.Groups().size() )
				{
					const Rect rcCol { rcIn.x0, y, rcIn.x0 + Px( lane.flWidth ), rc.y1 };
					y = DrawGroupBand( area, nGroup, rcCol, y );
					nLastGroup = nGroup;
				}

				const Entry &entry = area.EntryAt( i );
				const bool bSel = ( SelectedEntry() == &entry );
				bSelectedIsOurs |= bSel;

				// No affordance column: SPEC §2.4's chevron advertises that
				// there is depth BEHIND a row, and inside the Inspector you
				// are already in that depth.
				if ( DrawEntryRow( entry, lane, rcIn.x0, y, bSel, false ) )
				{
					Select( &entry );
					s_eFocusRegion = Region::Inspector;
				}
				y += EntryHeightPx( entry );
			}

			// The selected row's help and its reset, beneath the list. This is
			// the substance of CONFIGURE without a third mode cell: help is
			// required by law so it is never empty, and reset is the one
			// action a filter row actually needs.
			if ( const Entry *pSel = SelectedEntry() )
			{
				if ( bSelectedIsOurs )
				{
					y += Px( tok::kM );
					HLine( rcIn.x0, rcIn.x1, y, Col( Role::Line ) );
					y += Px( tok::kS );

					Label( { rcIn.x0, y, rcIn.x1, y + Px( 14.0f ) }, TypeRole::Section,
					       Col( Role::TextMeta ), pSel->Title().c_str() );
					y += Px( shelltok::kSectionLine );

					y = DrawWrapped( rcIn, TypeRole::Body, Col( Role::TextBody ),
					                 pSel->HelpText().c_str(), y );

					const std::string sReason = pSel->DisabledReason();
					if ( !sReason.empty() )
					{
						y += Px( tok::kS );
						y = DrawWrapped( rcIn, TypeRole::Body, Col( Role::WarnText ),
						                 sReason.c_str(), y );
					}

					// Same launch-option-lock hide as the VALUES-header
					// reset above -- CONFIGURE's own reset is a second UI
					// call site over the same guarded Entry::ResetToDefault().
					if ( pSel->HasDefault() && !pSel->IsAtDefault() && !pSel->IsLaunchLocked() )
					{
						y += Px( tok::kS );
						const char *pszReset = "reset";
						const float flResetW =
							MeasureText( TypeRole::Meta, pszReset ).x + Px( tok::kS ) * 2.0f;
						const Rect rcReset { rcIn.x0, y, rcIn.x0 + flResetW, y + Px( 20.0f ) };
						ImGui::SetCursorScreenPos( ImVec2( rcReset.x0, rcReset.y0 ) );
						ImGui::PushID( "##cfgreset" );
						const bool bReset = ImGui::InvisibleButton( "r",
							ImVec2( rcReset.Width(), rcReset.Height() ) );
						const bool bHover = ImGui::IsItemHovered();
						ImGui::PopID();
						Label( rcReset, TypeRole::Meta,
						       bHover ? Col( Role::AccentBase ) : Col( Role::TextMeta ),
						       pszReset, TextAlign::Center );
						if ( bReset )
							pSel->ResetToDefault();
						y += Px( 22.0f );
					}
				}
			}

			return y;
		}

		void DrawInspector( const Regions &regions, const LadderResult &ladder )
		{
			const Entry *pEntry = SelectedEntry();
			const bool bDrawer = ladder.eHost == InspectorHost::Drawer;

			// ---------------------------------------------------------
			// WHY THE WHOLE REGION IS ONE CHILD WINDOW.
			// ---------------------------------------------------------
			// The drawer must paint OVER the sheet, and ImGui's stock
			// z-order is not negotiable: every child window renders after
			// its parent's own draw commands, in the order the children
			// were begun. So an inspector background painted onto the
			// slab's draw list -- however late in the frame -- still loses
			// to the sheet's child, and the sheet's rows show straight
			// through the drawer. (They did; that is what this shape
			// fixes.)
			//
			// Putting the entire region in a child begun AFTER the sheet's
			// puts it above by the same rule, with no draw-list surgery
			// and no channel splitting. The outer child does not scroll --
			// it exists to own the z-order and the clip rect; the mode
			// strip is fixed inside it and only the body scrolls, in a
			// nested child.
			ImGui::SetCursorScreenPos( ImVec2( regions.rcInspector.x0, regions.rcInspector.y0 ) );
			// The drawer variant stays at its own near-opaque constant: it
			// floats OVER the sheet (the whole reason for the child-window
			// shape above) and must occlude the rows behind it, the same
			// reason the dropdown/palette popups below double-coat
			// Role::Surface rather than respecting window_opacity. The
			// docked Inspector fill is a real region of the slab, so it
			// follows the same transparency the slab background does
			// (requests-2026-09-06.md item 2). WithAlpha(), not Dim(): the
			// slider is meant to set the FINAL drawn alpha directly, so 1.0
			// means opaque -- Dim() would have scaled Role::SurfaceInspector's
			// own baked-in alpha instead, leaving 1.0 still see-through
			// (requests-2026-09-07 item 9; see WithAlpha()'s own comment).
			ImGui::PushStyleColor( ImGuiCol_ChildBg, bDrawer
				? IM_COL32( 12, 14, 17, 251 )       // index.html's .insp.drawer
				: WithAlpha( Col( Role::SurfaceInspector ), gamescope::palette::WindowOpacity() ) );
			ImGui::PushStyleVar( ImGuiStyleVar_ChildBorderSize, 0.0f );

			const bool bOpen = ImGui::BeginChild( "##insp",
				ImVec2( regions.rcInspector.Width(), regions.rcInspector.Height() ),
				ImGuiChildFlags_None,
				ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
				ImGuiWindowFlags_NoScrollWithMouse );
			if ( bOpen )
			{
				// The sheet/Inspector divider (2026-09-14 -- the user's report:
				// "no separator line in the click GUI between the options and
				// the inspector rail"). It IS one line, drawn once, split in
				// two around the mode strip's own bottom rule rather than run
				// as a single rect through it -- DrawModeStrip/
				// DrawContentModeStrip both paint an HLine across this exact
				// row (Col(Role::LineRegion), same translucent white), and a
				// vertical rect spanning straight through it would composite
				// that one row with itself: two 22%-white draws stacked read
				// as ~39%, a visibly brighter dot exactly where the two rules
				// cross. Stopping the first segment one row above the rule and
				// resuming the second one row below it means every pixel of
				// the frame is painted by exactly one draw call -- the same
				// "adjacent, never overlapping" rule DrawRail's own right-edge
				// line already uses against the slab bar's bottom rule
				// (issue #96's fix), applied here to a mid-column T-junction
				// instead of a corner.
				const ImU32 colDivider = bDrawer ? Col( Role::AccentBase ) : Col( Role::LineRegion );
				VLine( regions.rcInspector.x0, regions.rcInspector.y0,
				       regions.rcModeStrip.y1 - Hairline(), colDivider );
				VLine( regions.rcInspector.x0, regions.rcModeStrip.y1,
				       regions.rcInspector.y1, colDivider );

				// P6. A content area whose rows live here shows LINE/FILTER
				// instead of CONFIGURE/DETAILS -- see DrawContentModeStrip.
				const Area *pContentArea = SelectedArea();
				const bool  bContentHost = pContentArea && pContentArea->AreRowsInInspector();

				if ( bContentHost )
					DrawContentModeStrip( regions.rcModeStrip, *pContentArea );
				else
					DrawModeStrip( regions.rcModeStrip, pEntry );

				ImGui::SetCursorScreenPos( ImVec2( regions.rcInspectorBody.x0, regions.rcInspectorBody.y0 ) );
				// ChildBg is still the fill pushed above for "##insp" --
				// PushStyleColor's scope is the style stack, not the BeginChild
				// call it sat next to, so without this override "##inspbody"
				// silently re-painted the SAME translucent fill a second time
				// over its own rect (its draw list runs after "##insp"'s own,
				// being the later-begun nested child). That is what was
				// erasing the new divider above for the entire body height --
				// the divider is drawn once, on "##insp"'s list, then
				// "##inspbody" repainted straight over that whole column the
				// instant it opened. One fill for the region, drawn once, is
				// what "a real region of the slab" (the comment above) meant;
				// this restores that rather than adding a second one.
				ImGui::PushStyleColor( ImGuiCol_ChildBg, IM_COL32( 0, 0, 0, 0 ) );
				if ( ImGui::BeginChild( "##inspbody",
					ImVec2( regions.rcInspectorBody.Width(), regions.rcInspectorBody.Height() ),
					ImGuiChildFlags_None, ImGuiWindowFlags_NoSavedSettings ) )
				{
					// -------------------------------------------------
					// WHY THIS IS NOT A SECOND LAYOUT PATH.
					// -------------------------------------------------
					// The bodies lay out with an absolute `y` painted
					// onto the draw list, which is what keeps the row
					// grammar and the lane identical to the sheet's. The
					// bug was never that grammar -- it was that `y`
					// started at the REGION's y0, a fixed screen
					// coordinate, and that nothing ever told ImGui how
					// tall the result was.
					//
					// Both halves are ScrollView's job now (Layout.h);
					// this call site used to spell them out inline, and
					// the sheet -- which needed the same four lines --
					// never got them. See D26.
					//
					// The alternative -- rewriting the bodies onto
					// ImGui's cursor with Dummy/SameLine spacing -- would
					// have meant one layout model in the sheet and
					// another in the Inspector, which is precisely the
					// second path SPEC §5.3 exists to prevent (a promoted
					// parameter has to land in the sheet unchanged).

					// I4 (2026-09-27): the same hand-applied wheel the sheet
					// uses (see DrawSheetBody / ApplyChildWheelScroll) --
					// before this, cv_overlay_e2_scroll below was the
					// Inspector body's ONLY working scroll path, since it
					// has the identical BeginChild-relies-on-ImGui's-own-
					// wheel-pass structure the sheet did. Applied BEFORE the
					// console's request so that on the one frame both could
					// fire, the deliberate debug override still wins.
					ApplyChildWheelScroll();

					// The console's scroll request, applied only on the frame
					// it changes -- see cv_overlay_e2_scroll.
					const float flScrollReq = cv_overlay_e2_scroll.Get();
					if ( flScrollReq != s_flScrollApplied )
					{
						s_flScrollApplied = flScrollReq;
						ImGui::SetScrollY( flScrollReq < 0.0f
							? ImGui::GetScrollMaxY() : flScrollReq );
					}

					const ScrollView view = ScrollView::Begin(
						regions.rcInspectorBody, ImGui::GetCursorScreenPos().y );
					const Rect rcBody = view.rcBody;

					float flBottom = view.flOriginY;
					if ( bContentHost )
						flBottom = s_bContentFilterHost
							? DrawContentFilter( rcBody, *pContentArea )
							: DrawContentLine( rcBody, *pContentArea );
					else if ( !pEntry )
						flBottom = DrawOverview( rcBody, SelectedArea() );
					else if ( CurrentMode( pEntry ) == InspectorMode::Configure )
						flBottom = DrawConfigure( rcBody, *pEntry );
					else
						flBottom = DrawDetails( rcBody, *pEntry );

					// The trailing pad is the same one the top has, so a
					// fully-scrolled body does not end flush against the
					// frame.
					ImGui::SetCursorScreenPos( ImVec2( rcBody.x0, view.flOriginY ) );
					ImGui::Dummy( ImVec2( 1.0f,
						view.ContentHeight( flBottom, Px( tok::kInspectorPad ) ) ) );
				}
				ImGui::EndChild();
				ImGui::PopStyleColor();   // the transparent "##inspbody" ChildBg pushed above
			}
			ImGui::EndChild();
			ImGui::PopStyleVar();
			ImGui::PopStyleColor();
		}

		// =================================================================
		//  The full-sheet explanation page (SPEC §6.3, §8.2 -- D18)
		// =================================================================
		// "With the Inspector closed, `?` or `Ctrl+/` on a selected row opens
		// Configure AND Details as one full-sheet page with a back crumb,
		// replacing the sheet content for as long as you read it."
		//
		// This is the Reachability Law's third clause. All three are now
		// built: params render inline in the Sheet (D20.3, DrawInlineParams
		// above), the palette reaches every setting (P4), and this page is
		// how explanation is reached without the Inspector.
		//
		// THIS COMMENT USED TO SAY "params render inline (P3)" WHILE NO SUCH
		// CODE EXISTED. That is worth recording rather than quietly fixing:
		// the pre-P5 shell test found it, and a comment asserting a mechanism
		// that was never written is how the next reader concludes a law is
		// covered when it is not. The claim is true now because
		// DrawInlineParams exists -- not because the sentence was edited.
		//
		// It calls the SAME two bodies the Inspector calls, in the same
		// order, with a wider rect. That is the whole implementation, and it
		// is deliberate: an explanation page that formatted its own version
		// of Configure would be a second painter for the same declaration --
		// SPEC §5.2 clause 0's exact prohibition, and the thing that makes
		// "one code path" true here rather than merely claimed.
		void DrawExplainPage( const Rect &rc, const Entry &entry )
		{
			ImGui::SetCursorScreenPos( ImVec2( rc.x0, rc.y0 ) );
			if ( ImGui::BeginChild( "##explain", ImVec2( rc.Width(), rc.Height() ),
				ImGuiChildFlags_None, ImGuiWindowFlags_NoSavedSettings ) )
			{
				// The same one scroll mechanism the sheet and the Inspector
				// body use -- ScrollView in Layout.h. Configure + Details
				// together are taller than the Inspector's body ever is, so
				// this page needs it more than either.
				const ScrollView view =
					ScrollView::Begin( rc, ImGui::GetCursorScreenPos().y );
				Rect rcBody = view.rcBody;

				float flBottom = DrawConfigure( rcBody, entry );

				// The seam between the two halves, so the page reads as two
				// sections rather than one long run of rows.
				flBottom += Px( tok::kXL );
				HLine( rc.x0 + Px( tok::kInspectorPad ), rc.x1 - Px( tok::kInspectorPad ),
				       flBottom, Col( Role::LineRegion ) );
				flBottom += Px( tok::kM );

				rcBody.y0 = flBottom;
				flBottom = DrawDetails( rcBody, entry );

				ImGui::SetCursorScreenPos( ImVec2( rc.x0, view.flOriginY ) );
				ImGui::Dummy( ImVec2( 1.0f,
					view.ContentHeight( flBottom, Px( tok::kInspectorPad ) ) ) );
			}
			ImGui::EndChild();
		}

		// ---- the hidden Inspector's spine (SPEC §8.05, from E1) -----------
		void DrawSpine( const Rect &rc )
		{
			ImGui::SetCursorScreenPos( ImVec2( rc.x0, rc.y0 ) );
			const bool bClicked = ImGui::InvisibleButton( "##spine", ImVec2( rc.Width(), rc.Height() ) );
			const bool bHovered = ImGui::IsItemHovered();
			if ( bClicked )
				SetHost( InspectorHost::Column );

			Fill( rc, bHovered ? Accent( 0.16f ) : IM_COL32( 255, 255, 255, 10 ) );
			VLine( rc.x0, rc.y0, rc.y1, bHovered ? Col( Role::AccentBase ) : Col( Role::LineRegion ) );

			// SPEC §8.05: the spine "names itself, so the region is
			// discoverable by someone who never learned Ctrl+I". CSS gets
			// that from `writing-mode: vertical-rl`; ImGui has no rotated
			// text and no vertical writing mode, so the letters are stacked
			// one per line instead.
			//
			// Chosen over the two alternatives on purpose: rotating a glyph
			// run by hand means pushing rotated quads into the draw list
			// and losing the atlas's hinting at 0.5x, and a rotated font
			// variant means a second baked atlas for eleven characters.
			// Stacked letters keep both, and at 20 base units wide the
			// column is one glyph wide either way.
			// D18: the marker after the word was "›" (U+203A), which is
			// OUTSIDE Fonts.cpp's baked Latin-1 range and drew as a fallback
			// box -- the one real box glyph the shell had. It is a chevron
			// now, and a drawn one.
			//
			// It points DOWN, which is the faithful reading of the mockup
			// rather than a departure from it: index.html sets the spine
			// `writing-mode: vertical-rl`, so its `›` is rotated a quarter
			// turn clockwise along with the letters and points down on
			// screen. The letters here are stacked instead of rotated, so
			// the mark is rotated to match what the mockup actually shows.
			static const char *const kSpineText = "inspector";
			const ImU32 col = bHovered ? Col( Role::AccentSeg ) : Col( Role::TextMeta );
			ImGui::PushFont( FontFor( TypeRole::Meta ) );
			const float flLineH = ImGui::GetFontSize() * 0.92f;
			// Nine letters, one blank line, one chevron -- the same eleven
			// slots the string used to occupy, so the spine's vertical
			// centring is unchanged.
			const float flTotal = flLineH * 11.0f;
			float y = rc.y0 + ( rc.Height() - flTotal ) * 0.5f;
			for ( const char *p = kSpineText; *p; ++p )
			{
				const ImVec2 size = ImGui::CalcTextSize( p, p + 1 );
				ImGui::GetWindowDrawList()->AddText(
					ImVec2( rc.x0 + ( rc.Width() - size.x ) * 0.5f, y ), col, p, p + 1 );
				y += flLineH;
			}
			ImGui::PopFont();

			y += flLineH;   // the blank slot the space used to hold
			glyph::Chevron( ImVec2( rc.x0 + rc.Width() * 0.5f, y + flLineH * 0.5f ),
			                Px( tok::kGlyphChevron ), glyph::Dir::Down, col );
		}

		// =================================================================
		//  The slab bar (SPEC §8.1's 40-base title strip)
		// =================================================================
		void DrawSlabBar( const Rect &rc )
		{
			Fill( rc, Accent( 0.10f ) );

			// D26: THE BAR'S BOTTOM RULE IS THE ACCENT, AND IT IS THE TOKEN.
			//
			// The slab's own frame is Accent( 0.42f ) (the Begin() border
			// below), so a LineRegion rule here read as a stray grey seam
			// crossing a blue frame -- which is what was reported. Matching
			// the frame's own alpha makes the bar's underline a continuation
			// of the border rather than a second, different boundary.
			//
			// Accent() is the C++ equivalent of the mockup's
			// `rgba(var(--accRGB), a)`: it resolves against the user's
			// configured accent hue every call. A literal here would be a
			// blue that stayed blue after the accent changed -- the exact
			// defect reported against the mockup, and the reason this is
			// routed through the token rather than through an IM_COL32.
			//
			// This DIVERGES FROM index.html, deliberately: the mockup's
			// .slabbar uses `border-bottom: 1px solid var(--lineRegion)`.
			// The mockup is the tiebreaker where the design is silent; it is
			// not the tiebreaker against the user looking at the result and
			// saying the line is the wrong colour.
			//
			// Insetting both ends by Hairline() (2026-09-14 QC round 2): the
			// slab window's own ImGuiCol_Border (Accent(0.42f), same colour,
			// pushed where "##e2slab" is opened) runs along all four window
			// edges, including this bar's left and right corners at this
			// same y -- an uninset rule doubled that one corner pixel on each
			// side. The border is ImGui's own window-border draw and cannot
			// be split into segments the way an in-house rule can, so this
			// rule yields the corner column to it instead.
			HLine( rc.x0 + Hairline(), rc.x1 - Hairline(), rc.y1 - Hairline(), Accent( 0.42f ) );

			const float flDot = Px( 6.0f );
			Fill( { rc.x0 + Px( tok::kM ), rc.y0 + ( rc.Height() - flDot ) * 0.5f,
			        rc.x0 + Px( tok::kM ) + flDot, rc.y0 + ( rc.Height() + flDot ) * 0.5f },
			      Col( Role::AccentBase ) );

			Label( { rc.x0 + Px( tok::kM ) + flDot + Px( tok::kS ), rc.y0, rc.x1, rc.y1 },
			       TypeRole::Title, Col( Role::TextPrimary ), "GAMESCOPE-RITZ" );

			// D26: the right-aligned "settings" was REMOVED. It was a bare
			// Label -- no id, no hit box, no state read and nothing keyed off
			// it -- so it labelled nothing and was not a signpost to anything;
			// it restated the window's own purpose in the window's own title
			// bar. SPEC §8.1 puts `app <id>` and the config-file chip on the
			// left of this bar and the ⌕ ▤ ✕ glyphs on the right; that is queued
			// separately, and this deliberately leaves the right end EMPTY for
			// it rather than parking a placeholder in the slot.
		}

		// =================================================================
		//  The command palette (SPEC §8.2, API.md §10)
		// =================================================================
		// Which area owns an entry. The palette jumps by id, and the shell's
		// selection is (area, entry) -- so this is the one lookup that turns
		// a flat search result back into a place in the rail. By identity,
		// never by id prefix: SPEC §2.6 states outright that an area id is
		// not a promise about the keys inside it.
		const Area *AreaOwning( const Entry *pEntry )
		{
			if ( !pEntry )
				return nullptr;
			for ( size_t a = 0; a < Reg().AreaCount(); ++a )
			{
				const Area &area = Reg().AreaAt( a );
				for ( size_t i = 0; i < area.EntryCount(); ++i )
					if ( &area.EntryAt( i ) == pEntry )
						return &area;
			}
			return nullptr;
		}

		// "Enter -- jump & select." Selecting the parent row, opening the
		// Inspector in Configure and landing on the param is what makes
		// SPEC §5.2's "one keystroke from anywhere" true for a Param as well
		// as a row.
		void PaletteJump( const std::string &sId )
		{
			const Entry     *pEntry = Reg().FindEntry( sId );
			const Parameter *pParam = pEntry ? nullptr : Reg().FindParam( sId );

			if ( pParam )
				pEntry = pParam->Owner();
			if ( !pEntry )
				return;

			const Area *pArea = AreaOwning( pEntry );
			if ( !pArea )
				return;

			SetSelectedArea( pArea->Id() );
			Select( pEntry );

			// A param lives in Configure by definition (SPEC §5.1: "arriving
			// from the palette on a parameter -- opens Configure"), even when
			// the parent row's own kind would have opened Details.
			if ( pParam )
			{
				s_eMode = InspectorMode::Configure;
				s_bModeOverridden = true;
			}

			// The Reachability Law (SPEC §6.3): with the Inspector hidden the
			// param has no column to be focused in, so the host is promoted
			// to one. Jumping to a setting and landing somewhere it is not
			// visible would be the one failure this whole index exists to
			// prevent.
			if ( pParam && Host() == InspectorHost::Hidden )
				SetHost( InspectorHost::Drawer );

			s_bPaletteOpen = false;
			s_eFocusRegion = Region::Sheet;

			// D25: Enter is what promotes the LAUNCHER to the full shell.
			//
			// This is the answer to "what happens when a result cannot be
			// adjusted in place". A composite, a text field, a bank -- their
			// controls do not fit a 38px result row, and the launcher does not
			// grow one. Enter takes you to the row in the full overlay, which
			// is exactly what Enter already meant here ("jump & select"), so
			// the launcher does not invent a second Enter.
			//
			// It costs the launcher's purity, and that is the right trade: the
			// user's complaint was that the KEYBIND dragged the shell in
			// unasked. An Enter the user pressed on a row they chose is not
			// that. The alternative -- showing a result you cannot act on --
			// turns a dead row into a puzzle, and the Reachability Law (SPEC
			// §6.3) is the whole reason this index exists.
			s_bLauncherOnly = false;
		}

		// The query field, hand-rolled on io.InputQueueCharacters.
		//
		// WHY NOT ImGui::InputText -- direction B's FEASIBILITY.md §2 worked
		// this out and E2 reaches the same answer, so the reasoning is
		// recorded here rather than re-derived by the next reader:
		//
		//   * IT OWNS LEFT/RIGHT. InputTextEx() calls SetKeyOwner() on
		//     ImGuiKey_LeftArrow/RightArrow while active and offers no
		//     callback to decline them. SPEC §8.2 gives those two keys to
		//     "adjust the highlighted entry's value IN PLACE" -- the
		//     palette's headline behaviour -- so the field cannot have them.
		//   * ITS ESC IS THE WRONG VERB. Esc on an active InputText reverts
		//     the buffer to what it held on focus; SPEC's Esc ladder wants
		//     the palette DISMISSED.
		//   * IT BUYS NO IME HERE. InputText positions a candidate window
		//     through io.SetPlatformImeDataFn, and this ImGui context has no
		//     platform backend at all (custom Wayland input, ImGui_ImplVulkan
		//     for rendering), so that pointer is null either way.
		//
		// What we lose against InputText: no selection, no caret placement,
		// no clipboard paste, no dead-key composition. All four are
		// acceptable for a search box that is at most a couple of words, and
		// three of the four are already absent everywhere else in this
		// overlay.
		//
		// io.InputQueueCharacters is filled by wlserver from the compositor's
		// own xkb state, so what arrives here is already layout-correct UTF-8
		// -- a German keyboard's 'z' arrives as 'z'.
		void PaletteConsumeInput()
		{
			ImGuiIO &io = ImGui::GetIO();

			bool bTyped = false;
			for ( int i = 0; i < io.InputQueueCharacters.Size; i++ )
			{
				const ImWchar c = io.InputQueueCharacters[ i ];
				// Printable only. Control characters arrive here too and
				// would otherwise become invisible query bytes that match
				// nothing -- a search box that silently stops working.
				if ( c >= 0x20 && c != 0x7F )
				{
					AppendUtf8( s_sPaletteQuery, (unsigned int)c );
					bTyped = true;
				}
			}
			// We are the SOLE consumer while the palette is open, so the
			// queue is cleared here rather than left for a widget below to
			// pick up the same characters a second time.
			io.InputQueueCharacters.resize( 0 );

			if ( ImGui::IsKeyPressed( ImGuiKey_Backspace, true ) )
			{
				if ( io.KeyCtrl )
					PopWord( s_sPaletteQuery );
				else
					PopUtf8( s_sPaletteQuery );
				bTyped = true;
			}

			if ( bTyped )
			{
				// Any edit re-ranks the list, so the old highlight index
				// points at a different setting. Returning to the top is the
				// only answer that cannot silently adjust the wrong row when
				// the next key is an arrow.
				s_nPaletteSel = 0;
				s_flPaletteCaretAt = (float)ImGui::GetTime();
			}
		}

		// Tells Peek that a key stepped this value; hands the answer through.
		bool NotePeekKey( const Entry &e, peek::Host eHost, bool bMoved )
		{
			peek::KeyStep( e.Id(), eHost, e.IsSeenInGame(), bMoved );
			return bMoved;
		}
		bool NotePeekKey( const Parameter &p, peek::Host eHost, bool bMoved )
		{
			peek::KeyStep( p.Id(), eHost, p.Owner() && p.Owner()->IsSeenInGame(), bMoved );
			return bMoved;
		}

		// V, held: the game, and the row the keys point at.
		void RunPeekKey()
		{
			const ImGuiIO &io = ImGui::GetIO();
			if ( !ImGui::IsKeyDown( ImGuiKey_V ) || io.KeyCtrl || io.KeyShift || io.KeyAlt || io.KeySuper
				|| io.WantTextInput || s_bPaletteOpen || !s_sOpenDropdown.empty() || !s_sEditingText.empty()
				|| IsModalOpen() || keybinds::CaptureActive() )
				return;
			const Entry *pSel = SelectedEntry();
			const bool bInspector = s_eFocusRegion == Region::Inspector;
			const int nParam = !pSel ? -1 : bInspector ? s_nInspectorFocus - 1 : s_nInlineFocus;
			const peek::Host eHost = bInspector ? peek::Host::Inspector : peek::Host::Sheet;
			peek::Look( !pSel ? std::string()
				: peek::Row::Key( nParam >= 0 && nParam < (int)pSel->ParamCount() ? pSel->ParamAt( nParam ).Id() : pSel->Id(), eHost ) );
		}

		// SPEC §8.2's palette keys. Returns true when the palette consumed
		// the frame's keyboard, so the shell's own navigation stays quiet
		// underneath it.
		bool RunPaletteKeyboard( const std::vector<PaletteItem> &items )
		{
			if ( !s_bPaletteOpen )
				return false;

			ImGuiIO &io = ImGui::GetIO();

			if ( ImGui::IsKeyPressed( ImGuiKey_Escape, false ) )
			{
				s_bPaletteOpen = false;
				return true;
			}

			const int nCount = (int)items.size();
			if ( nCount > 0 )
			{
				if ( ImGui::IsKeyPressed( ImGuiKey_DownArrow, true ) )
					s_nPaletteSel = std::min( s_nPaletteSel + 1, nCount - 1 );
				if ( ImGui::IsKeyPressed( ImGuiKey_UpArrow, true ) )
					s_nPaletteSel = std::max( s_nPaletteSel - 1, 0 );

				s_nPaletteSel = std::clamp( s_nPaletteSel, 0, nCount - 1 );
				const PaletteItem &sel = items[ (size_t)s_nPaletteSel ];

				// ADJUST IN PLACE. The palette is not only a jump list --
				// this is the half that makes a known setting changeable
				// without leaving the search results at all.
				const int nDir = ImGui::IsKeyPressed( ImGuiKey_RightArrow, true ) ? +1
				               : ImGui::IsKeyPressed( ImGuiKey_LeftArrow, true )  ? -1 : 0;
				if ( nDir != 0 )
				{
					// The SAME adjuster the Sheet's arrow keys use, so a
					// value cannot step differently in the two hosts.
					if ( const Entry *pE = Reg().FindEntry( sel.sId ) )
						NotePeekKey( *pE, peek::Host::Launcher, AdjustValue( Adjustable::Of( *pE ), nDir, io.KeyShift ) );
					else if ( const Parameter *pP = Reg().FindParam( sel.sId ) )
						NotePeekKey( *pP, peek::Host::Launcher, AdjustValue( Adjustable::Of( *pP ), nDir, io.KeyShift ) );
				}

				if ( ImGui::IsKeyPressed( ImGuiKey_Enter, false ) ||
				     ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, false ) )
				{
					PaletteJump( sel.sId );
					return true;
				}
			}

			PaletteConsumeInput();
			return true;
		}

		// The palette's own value readout. A control that self-displays
		// (Choice, Text, Bank) still needs a string here, because the palette
		// has no room to draw the control itself -- so this resolves a
		// Choice to its option LABEL rather than printing the raw int, which
		// would be the one place in the product a user sees a magic number.
		std::string PaletteValueText( const std::string &sId )
		{
			const Entry     *pE = Reg().FindEntry( sId );
			const Parameter *pP = pE ? nullptr : Reg().FindParam( sId );
			if ( !pE && !pP )
				return {};

			const Kind eKind = pE ? pE->GetKind() : pP->GetKind();
			if ( eKind == Kind::Action )
				return {};
			// A composite's value is its RESOLVED value -- `top-right ·
			// 32 / 32`, `#6ED274` -- which the band already computes. Reading
			// its A-axis binding straight out printed the raw int (`0` for an
			// anchor, `8116985` for a colour), so the palette showed one
			// thing and the row it jumps to showed another.
			if ( eKind == Kind::Composite && pE )
				return CompositeValue( *pE );
			if ( eKind == Kind::Facts || eKind == Kind::Note )
				return pE ? pE->SummaryText() : std::string();
			// A Meter's value is its scalar; it has no binding to fall
			// through to, so without this the palette printed nothing for
			// the one row whose whole point is a live number.
			if ( eKind == Kind::Meter && pE )
				return MeterValue( *pE );

			const AnyBind &bind = pE ? pE->Binding() : pP->Binding();
			if ( !bind.IsBound() )
				return {};

			const Value v = bind.Get();
			if ( eKind == Kind::Choice )
			{
				const std::vector<Option> &opts = pE ? pE->Options() : pP->Options();
				if ( const int *p = std::get_if<int>( &v ) )
					for ( const Option &o : opts )
						if ( o.nValue == *p && o.pszLabel )
							return o.pszLabel;
			}

			std::string s = ValueToString( v );
			const std::string &sUnit = pE ? pE->Unit() : pP->Unit();
			if ( !s.empty() && !sUnit.empty() )
				s += " " + sUnit;
			return s;
		}

		// The panel itself. index.html's `.pal`: 820 wide, anchored 14% down
		// the slab, a 52-tall query line, a scrolling result list of 38-tall
		// rows and a 36-tall legend.
		// =================================================================
		//  The open dropdown's list (D18)
		// =================================================================
		// Drawn from the shell's own draw list in a sibling window opened
		// AFTER the slab's, for the two reasons the palette records at its
		// own call site and one more that is specific to popups:
		//
		//   1. z-order. The rows live in a CHILD window (`##sheetrows`,
		//      `##inspbody`), and a child's draw list is emitted after its
		//      parent's regardless of fill order -- so a list painted into
		//      the slab's list renders UNDERNEATH the very row it drops from.
		//   2. focus. ImGui closes an open popup whose parent window is not
		//      the focused one, and the slab carries NoBringToFrontOnFocus
		//      specifically so it never comes forward. An ImGui popup here
		//      was therefore opened and closed on the same frame, forever.
		//
		// So the list is ours: our rect, our hit test, our keyboard. The
		// keyboard state it draws (s_nPopupFocus) is the same state
		// RunKeyboard() moves -- there is no second copy and no parallel
		// path, which is the property that lets the console drive it too.
		//
		// The rect is its OWN function, shared with
		// DismissOpenDropdownOnOutsideClick() below, so the thing that
		// decides "was this click inside the list" and the thing that PAINTS
		// the list can never disagree about where it is. Empty when nothing
		// is open, or the row that owns it did not draw this frame.
		Rect ComputeOpenDropdownRect( const Rect &rcSlab )
		{
			if ( s_sOpenDropdown.empty() ||
			     s_pDropdownOptions == nullptr || s_pDropdownOptions->empty() )
				return Rect{};

			const std::vector<Option> &opts = *s_pDropdownOptions;
			const float flRowH = Px( 34.0f );
			const float flPadY = Px( tok::kXS );

			// Right-aligned under the control, because the control is
			// right-aligned in its lane and a list that dropped from the
			// row's LEFT edge would not line up with the thing it came from.
			float flW = Px( 180.0f );
			for ( const Option &o : opts )
				flW = std::max( flW, MeasureText( TypeRole::Value,
					o.pszLabel ? o.pszLabel : "" ).x + Px( tok::kXL ) * 2.0f );
			flW = std::min( flW, s_rcDropdownAnchor.Width() );

			const float flH = flRowH * (float)opts.size() + flPadY * 2.0f;
			const float x1  = std::min( s_rcDropdownAnchor.x1, rcSlab.x1 - Px( tok::kS ) );
			const float x0  = x1 - flW;

			// Flip above the row when there is no room below it -- a list
			// that runs off the bottom of the slab is the same "the control
			// is there but you cannot reach it" failure the drawer had.
			float y0 = s_rcDropdownAnchor.y1;
			if ( y0 + flH > rcSlab.y1 - Px( tok::kS ) )
				y0 = std::max( rcSlab.y0, s_rcDropdownAnchor.y0 - flH );

			return Rect{ x0, y0, x1, y0 + flH };
		}

		// Item 1 (2026-08-29): "The opened list should ALWAYS close, when
		// anything else than a list element itself is clicked" -- verbatim.
		// Called from Draw(), BEFORE a single row/rail/inspector/title-bar
		// widget is drawn this frame, so it sees the press before any
		// widget's own ButtonBehavior can claim it.
		//
		// THE ORDERING BUG THIS REPLACES. Closing used to happen at the END
		// of the frame, inside DrawDropdownList(), which runs after the slab
		// -- and every row's own controls::Choice() -- has already been
		// drawn and has already reacted to this SAME click. A control's own
		// ButtonBehavior fires on mouse-RELEASE, not press, so the dropdown
		// row's own toggle (the previous fix) and this end-of-frame
		// outside-click test were racing two DIFFERENT edges of the SAME
		// click. The outside-click test also excluded the whole anchor rect
		// (the row's own bounds, not just the list) so the toggle could have
		// first say on it -- which is what made the row line, and the
		// collapsed control itself, immune to closing by EITHER route: the
		// toggle only fired for a press-then-release both landing on the
		// control's own hit rect, and the outside-click test was told not to
		// look at that rect at all.
		//
		// Fix: decide on the PRESS, before anything else runs, and swallow
		// it -- zero the press edge in ImGui's own IO -- so nothing drawn
		// later this frame can treat this same physical mouse-down as the
		// start of its own click. That is a deliberate behaviour change: a
		// press on some OTHER control while a list is open now only closes
		// the list, it never also activates that control (including the
		// control that owns the list itself) -- the user clicks again,
		// which is what a native dropdown does.
		void DismissOpenDropdownOnOutsideClick( const Rect &rcSlab )
		{
			if ( s_sOpenDropdown.empty() )
				return;
			if ( !ImGui::IsMouseClicked( ImGuiMouseButton_Left ) )
				return;

			const Rect  rcList  = ComputeOpenDropdownRect( rcSlab );
			const ImVec2 vMouse = ImGui::GetIO().MousePos;
			if ( !rcList.Empty() && rcList.Contains( vMouse.x, vMouse.y ) )
				return; // inside the list itself -- its own item click handles this

			s_sOpenDropdown.clear();
			s_nPopupFocus = -1;

			// Swallow. Without this, a control under the cursor still sees
			// MouseClicked this same frame and can arm itself (ButtonBehavior
			// SetActiveID on the click edge) -- on the control that OWNS this
			// very list, that is the close-then-immediately-reopen this whole
			// function exists to stop.
			ImGui::GetIO().MouseClicked[ ImGuiMouseButton_Left ] = false;
		}

		void DrawDropdownList( const Rect &rcSlab )
		{
			if ( s_sOpenDropdown.empty() )
				return;

			// Self-heal: the row that owns this dropdown was not drawn this
			// frame -- the user navigated to another area, or a dynamic area
			// rebuilt underneath it. Leaving the state set would leave the
			// keyboard captured by a list that is not on screen, which is the
			// worst of the failure modes this whole commit is closing.
			if ( s_pDropdownOptions == nullptr || s_pDropdownOptions->empty() )
			{
				s_sOpenDropdown.clear();
				s_nPopupFocus = -1;
				return;
			}

			const std::vector<Option> &opts = *s_pDropdownOptions;
			const Rect  rc      = ComputeOpenDropdownRect( rcSlab );
			const float flRowH  = Px( 34.0f );
			const float flPadY  = Px( tok::kXS );

			ImGui::SetNextWindowPos( ImVec2( rcSlab.x0, rcSlab.y0 ) );
			ImGui::SetNextWindowSize( ImVec2( rcSlab.Width(), rcSlab.Height() ) );
			ImGui::SetNextWindowFocus();
			ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( 0.0f, 0.0f ) );
			ImGui::PushStyleVar( ImGuiStyleVar_WindowBorderSize, 0.0f );

			const ImGuiWindowFlags flags =
				ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
				ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
				ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings |
				ImGuiWindowFlags_NoBackground;

			if ( ImGui::Begin( "##e2dropdown", nullptr, flags ) )
			{
				// Two coats, as the palette does: Role::Surface is the slab's
				// own translucency, which is right for a region and wrong for
				// a list that must be read against the rows behind it.
				Fill( rc, Col( Role::Surface ) );
				Fill( rc, Col( Role::Surface ) );
				ImGui::GetWindowDrawList()->AddRect(
					ImVec2( rc.x0, rc.y0 ), ImVec2( rc.x1, rc.y1 ),
					Col( Role::AccentBase ), 0.0f, 0, Hairline() );

				for ( size_t i = 0; i < opts.size(); ++i )
				{
					const Rect rcItem { rc.x0, rc.y0 + flPadY + flRowH * (float)i,
					                    rc.x1, rc.y0 + flPadY + flRowH * (float)( i + 1 ) };

					ImGui::SetCursorScreenPos( ImVec2( rcItem.x0, rcItem.y0 ) );
					ImGui::PushID( (int)i );
					const bool bClicked = ImGui::InvisibleButton( "##opt",
						ImVec2( rcItem.Width(), rcItem.Height() ) );
					const bool bHovered = ImGui::IsItemHovered();
					ImGui::PopID();

					// The keyboard's highlight wins once it exists; before
					// that the CURRENT value is marked. Exactly one row is
					// marked either way -- see RunKeyboard's popup rung.
					const bool bMarked = s_nPopupFocus >= 0
						? ( (int)i == s_nPopupFocus )
						: ( opts[ i ].nValue == s_nDropdownValue );

					if ( bMarked )
						Fill( rcItem, Accent( 0.16f ) );
					else if ( bHovered )
						Fill( rcItem, palette::White( 0.06f ) );

					Label( { rcItem.x0 + Px( tok::kM ), rcItem.y0, rcItem.x1 - Px( tok::kM ), rcItem.y1 },
					       TypeRole::Value,
					       bMarked ? Col( Role::AccentSeg ) : Col( Role::TextPrimary ),
					       opts[ i ].pszLabel ? opts[ i ].pszLabel : "", TextAlign::Right );

					if ( bClicked )
					{
						if ( const Entry *pE = Reg().FindEntry( s_sOpenDropdown ) )
							pE->Binding().Set( Value{ opts[ i ].nValue } );
						else if ( const Parameter *pP = Reg().FindParam( s_sOpenDropdown ) )
							pP->Binding().Set( Value{ opts[ i ].nValue } );
						s_sOpenDropdown.clear();
						s_nPopupFocus = -1;
					}
				}

				// Dismissal on a click outside the list is handled earlier
				// in the frame -- see DismissOpenDropdownOnOutsideClick(),
				// called from Draw() before any row is drawn. By the time
				// this function runs, the list either stayed open because
				// that click landed inside it (an item click, just above),
				// or it is already closed and this function returned at the
				// top.
			}
			ImGui::End();
			ImGui::PopStyleVar( 2 );
		}

		// D25: can the highlighted result be stepped from the list itself, or
		// does it need the full overlay? One lookup, used by the legend, by
		// the row's own affordance and by the mouse, so the three cannot
		// disagree about a row.
		bool PaletteItemAdjustable( const std::string &sId )
		{
			if ( const Entry *pE = Reg().FindEntry( sId ) )
				return CanAdjust( Adjustable::Of( *pE ) );
			if ( const Parameter *pP = Reg().FindParam( sId ) )
				return CanAdjust( Adjustable::Of( *pP ) );
			return false;
		}

		// D25: `rcFrame` is the rectangle the panel is centred inside, and
		// `bLauncher` says whether there is a shell behind it.
		//
		// The launcher passes the WHOLE SURFACE and suppresses the scrim. Both
		// follow from there being nothing behind it to dim or to be measured
		// against: a scrim with no shell under it is a hard-edged dark
		// rectangle floating on the game, and centring inside a slab that is
		// not drawn would put the launcher off-centre on screen for no visible
		// reason.
		void DrawPalette( const Rect &rcSlab, const std::vector<PaletteItem> &items,
		                  bool bLauncher )
		{
			// D31: the panel's metrics are `shelltok::kPalette*` rather than
			// literals, because SolvePalettePanel() solves the fixed vertical
			// position from exactly these and the test asserts against the
			// same constants. See Layout.h.
			const float flW    = std::min( Px( shelltok::kPaletteW ),
			                               ( rcSlab.x1 - rcSlab.x0 ) - Px( 2.0f * tok::kXL ) );
			const float flQH   = Px( shelltok::kPaletteQueryH );
			const float flRowH = Px( shelltok::kPaletteRowH );
			const float flFootH= Px( shelltok::kPaletteFootH );
			const float flPad  = Px( 16.0f );

			// The list is capped at 60 rows, exactly as the mockup caps it.
			// Beyond that the answer is a better query, not more scrolling --
			// and it bounds the per-frame draw cost regardless of registry
			// size.
			const int nShown = std::min( (int)items.size(), 60 );

			const float x0 = rcSlab.x0 + ( ( rcSlab.x1 - rcSlab.x0 ) - flW ) * 0.5f;

			// D31: THE PANEL IS CENTRED ONCE, AT ITS MAXIMUM ROW COUNT.
			//
			// The report: *"do not dynamically move it according to the
			// current height ... So it doesnt start moving the search bar"*.
			// The old y0 was a fixed 14% down the frame, which did not move
			// but also was not centred; centring it on the CURRENT height is
			// the obvious next step and is exactly the defect the user got
			// in ahead of. So the position comes from SolvePalettePanel(),
			// whose inputs are the frame and the scale-derived row metrics
			// and deliberately NOT the match count -- see Layout.h. Nothing
			// a user can type is an input to this, so nothing they type can
			// move the query line.
			//
			// HOW MANY ROWS ACTUALLY FIT is decided in there too, and for the
			// reason it always was: the panel used to take nine rows
			// unconditionally and then clamp the finished rect to the slab.
			// The clamp moved rc.y1 and the footer draws from rc.y1, so at
			// 2.0x the footer slid up over the last result row while the
			// rows stayed laid out against the unclamped height.
			const float flMargin = Px( tok::kM );
			const ui::PalettePanel panel = ui::SolvePalettePanel(
				rcSlab.y0, rcSlab.y1 - rcSlab.y0,
				flQH, flRowH, flFootH, flMargin, shelltok::kPaletteRowCap );

			const float y0 = panel.flTop;

			// At least one row: a palette showing none of its results is
			// worse than one that overlaps its legend.
			const float flAvailH = ( rcSlab.y1 - flMargin ) - y0;
			const int   nVisible = std::clamp( std::min( nShown, panel.nMaxRows ),
			                                   1, panel.nMaxRows );

			const float flListH = nShown > 0 ? flRowH * (float)nVisible
			                                 : std::min( Px( 60.0f ), std::max( 0.0f, flAvailH - flQH - flFootH ) );

			const float flH = flQH + flListH + flFootH;
			const Rect  rc  = { x0, y0, x0 + flW, y0 + flH };

			ImDrawList *pDraw = ImGui::GetWindowDrawList();

			// A scrim, so the palette reads as ABOVE the shell rather than as
			// another region of it. It is also what makes the 2px accent
			// edges behind it stop competing for attention.
			//
			// D25: not in launcher mode. There is no shell to separate it
			// from, and dimming the game is the opposite of what a launcher is
			// for -- you are looking at the game while you change the setting.
			if ( !bLauncher )
			{
				pDraw->AddRectFilled( ImVec2( rcSlab.x0, rcSlab.y0 ), ImVec2( rcSlab.x1, rcSlab.y1 ),
				                      IM_COL32( 0, 0, 0, 150 ) );
			}

			// The panel is filled TWICE, deliberately. Role::Surface is
			// rgba(9,10,12,.88) -- the slab's own translucency, which is
			// correct for a region that wants the game behind it but wrong
			// for a modal list: at 88% the sheet's controls read straight
			// through the result rows and the two sets of text compete. Two
			// coats reach ~98.6% without inventing a colour token that exists
			// nowhere in SPEC §7.1.
			Fill( rc, Col( Role::Surface ) );
			Fill( rc, Col( Role::Surface ) );
			pDraw->AddRect( ImVec2( rc.x0, rc.y0 ), ImVec2( rc.x1, rc.y1 ), Accent( 0.42f ),
			                0.0f, 0, Hairline() );

			// ---- query line ------------------------------------------------
			// D18: the prompt is the mockup's magnifier again. P4 substituted
			// ">" because U+2315 falls outside Fonts.cpp's baked Latin-1
			// range -- correct at the time, but widening the range would not
			// have helped: no bundled Geist face carries U+2315 at all. It is
			// drawn instead, so it is immune to both.
			const Rect rcQ = { rc.x0, rc.y0, rc.x1, rc.y0 + flQH };
			glyph::Magnifier( ImVec2( rcQ.x0 + flPad + Px( tok::kGlyphSearch ) * 0.5f,
			                          ( rcQ.y0 + rcQ.y1 ) * 0.5f ),
			                  Px( tok::kGlyphSearch ), Col( Role::AccentValue ) );

			const float flQTextX = rcQ.x0 + flPad + Px( 26.0f );
			if ( s_sPaletteQuery.empty() )
			{
				Label( { flQTextX, rcQ.y0, rcQ.x1 - flPad, rcQ.y1 }, TypeRole::Value,
				       Col( Role::TextMeta ), "search every setting and parameter" );
			}
			else
			{
				Label( { flQTextX, rcQ.y0, rcQ.x1 - flPad, rcQ.y1 }, TypeRole::Value,
				       Col( Role::TextPrimary ), s_sPaletteQuery.c_str() );
			}

			// The caret. Solid for 500 ms after the last keystroke, then a
			// 1 Hz blink -- so it never blinks while you are typing.
			{
				const float flAge = (float)ImGui::GetTime() - s_flPaletteCaretAt;
				if ( flAge < 0.5f || std::fmod( flAge, 1.0f ) < 0.5f )
				{
					ImGui::PushFont( FontFor( TypeRole::Value ) );
					const float flTextW = s_sPaletteQuery.empty() ? 0.0f
						: MeasureText( TypeRole::Value, s_sPaletteQuery.c_str() ).x;
					ImGui::PopFont();
					const float flCx = flQTextX + flTextW + Px( 2.0f );
					const float flCh = Px( 20.0f );
					pDraw->AddRectFilled(
						ImVec2( flCx, ( rcQ.y0 + rcQ.y1 - flCh ) * 0.5f ),
						ImVec2( flCx + std::max( 1.0f, Px( 1.5f ) ), ( rcQ.y0 + rcQ.y1 + flCh ) * 0.5f ),
						Accent( 1.0f ) );
				}
			}

			// The count chip: what this index actually covers. It is the
			// Overview card's "0 unreachable" argument in the one place a
			// user is asking "is it in here?".
			{
				size_t nAreas = 0, nEntries = 0, nParams = 0;
				for ( size_t a = 0; a < Reg().AreaCount(); ++a )
				{
					const Area &area = Reg().AreaAt( a );
					if ( !area.Available() )
						continue;
					nAreas++;
					nEntries += area.EntryCount();
					for ( size_t i = 0; i < area.EntryCount(); ++i )
						nParams += area.EntryAt( i ).ParamCount();
				}
				char sz[ 96 ];
				snprintf( sz, sizeof( sz ), "%zu areas · %zu settings · %zu params",
					nAreas, nEntries, nParams );
				Label( { rcQ.x0, rcQ.y0, rcQ.x1 - flPad, rcQ.y1 }, TypeRole::Meta,
				       Col( Role::TextMeta ), sz, TextAlign::Right );
			}
			// Inset by Hairline() on each end (2026-09-14 QC round 2): this
			// divider spans the full rc.x0..rc.x1 and would otherwise double
			// the panel's own AddRect border (Accent(0.42f), drawn above)
			// where the two meet at the left and right edges.
			HLine( rc.x0 + Hairline(), rc.x1 - Hairline(), rcQ.y1, Col( Role::Line ) );

			// ---- results ---------------------------------------------------
			const Rect rcList = { rc.x0, rcQ.y1, rc.x1, rcQ.y1 + flListH };

			// D25: THE PALETTE IS NOW CLICKABLE.
			//
			// It stays keyboard-DRIVEN -- it is a launcher, and the user said
			// so outright -- but "keyboard-driven" was being used to mean "has
			// no pointer contract at all", and the mouse works now. So every
			// key the legend advertises has a pointer equivalent here and
			// nothing else does: click a row to highlight it, click a chevron
			// to step it, click `open` to go to it in the full overlay.
			//
			// Hit-tested against our own rects rather than through
			// InvisibleButton, for the same reason DrawDropdownList is: the
			// chevrons sit INSIDE the row's own rect, and two overlapping
			// ImGui items need overlap flags and a submission order to
			// disambiguate, where two rect tests need neither. The pointer
			// state is read once, here, and applied after the loop so no
			// action mutates the list it is being chosen from.
			const ImVec2 vMouse  = ImGui::GetIO().MousePos;
			const bool   bClick  = ImGui::IsMouseClicked( ImGuiMouseButton_Left );
			int  nClickRow  = -1;   // row the pointer picked
			int  nClickStep = 0;    // -1 / +1 from a chevron
			bool bClickOpen = false;

			if ( nShown == 0 )
			{
				Label( { rcList.x0 + flPad, rcList.y0, rcList.x1 - flPad, rcList.y1 },
				       TypeRole::Meta, Col( Role::TextMeta ),
				       "nothing matches. Every setting and every parameter is in this index." );
			}
			else
			{
				// Scroll the window of visible rows so the highlight is
				// always inside it -- the list has no scrollbar and no
				// pointer contract, so this is the only thing keeping the
				// selection on screen.
				int nFirst = 0;
				if ( s_nPaletteSel >= nVisible )
					nFirst = s_nPaletteSel - nVisible + 1;
				nFirst = std::clamp( nFirst, 0, std::max( 0, nShown - nVisible ) );

				for ( int i = 0; i < nVisible; i++ )
				{
					const int nIdx = nFirst + i;
					if ( nIdx >= nShown )
						break;
					const PaletteItem &it = items[ (size_t)nIdx ];

					const Rect rcRow = { rcList.x0, rcList.y0 + flRowH * (float)i,
					                     rcList.x1, rcList.y0 + flRowH * (float)( i + 1 ) };
					const bool bOn    = ( nIdx == s_nPaletteSel );
					const bool bHover = rcRow.Contains( vMouse.x, vMouse.y );
					const peek::Row peekRow( it.sId, peek::Host::Launcher, ImVec2( rcRow.x0, rcRow.y0 ),
						ImVec2( rcRow.x1, rcRow.y1 ), /* bCanDrag */ false );
					if ( bOn )
					{
						Fill( rcRow, Accent( 0.14f ) );
						Fill( { rcRow.x0, rcRow.y0, rcRow.x0 + Px( 2.0f ), rcRow.y1 },
						      Col( Role::AccentBase ) );
					}
					else if ( bHover )
					{
						// The same 6% wash the dropdown's hover uses, so
						// "the pointer is on this" reads identically
						// everywhere in the shell.
						Fill( rcRow, palette::White( 0.06f ) );
					}

					// D5: the path column is the CONFIG KEY. See SPEC §2.6 --
					// it is what a reviewer checks against the on-disk JSON,
					// and an area id would print a prefix that does not exist
					// there for four of eleven areas.
					//
					// 260 rather than the mockup's 210: a real Param key
					// (`image.shaders.adaptive_brightness.down_speed`) is
					// longer than any key the mockup's demo registry holds,
					// and a truncated key is worth less than no key -- the
					// whole point of showing it is that it can be checked
					// against the file.
					const float flPathW = Px( 260.0f );
					Label( { rcRow.x0 + flPad, rcRow.y0, rcRow.x0 + flPad + flPathW, rcRow.y1 },
					       TypeRole::Meta, Col( Role::TextMeta ), it.sPath.c_str() );

					const float flValW  = Px( 120.0f );
					const float flChipW = it.bParam ? Px( 52.0f ) : 0.0f;

					// D25: the action zone -- the pointer's half of the
					// legend. Its width is reserved on EVERY row, not only
					// the one that draws it, so the label column does not
					// reflow as the highlight moves down the list.
					const float flActW = Px( 62.0f );
					const float flActR = rcRow.x1 - flPad - flValW - Px( tok::kS );
					const Rect  rcAct  = { flActR - flActW, rcRow.y0, flActR, rcRow.y1 };

					// The chip sits between the label and the value with a
					// gap on both sides, so a wide value cannot collide with
					// it the way a shared edge would let it.
					const float flChipR = rcAct.x0 - Px( tok::kS );
					Label( { rcRow.x0 + flPad + flPathW + Px( tok::kM ), rcRow.y0,
					         flChipR - flChipW - Px( tok::kS ), rcRow.y1 },
					       TypeRole::Label,
					       bOn ? Col( Role::TextPrimary ) : Col( Role::TextLabel ),
					       it.sLabel.c_str() );

					// The `param` chip is load-bearing for the
					// anti-junk-drawer argument (API.md §10): it is the
					// visible proof that a setting in the Inspector is
					// indexed exactly like a Sheet row.
					if ( it.bParam )
					{
						const Rect rcChip = { flChipR - flChipW, rcRow.y0 + Px( 9.0f ),
						                      flChipR, rcRow.y1 - Px( 9.0f ) };
						pDraw->AddRectFilled( ImVec2( rcChip.x0, rcChip.y0 ), ImVec2( rcChip.x1, rcChip.y1 ),
						                      Accent( 0.16f ) );
						Label( rcChip, TypeRole::Meta, Col( Role::AccentText ), "param", TextAlign::Center );
					}

					const std::string sVal = PaletteValueText( it.sId );
					if ( !sVal.empty() )
					{
						Label( { rcRow.x1 - flPad - flValW, rcRow.y0, rcRow.x1 - flPad, rcRow.y1 },
						       TypeRole::Value, Col( Role::AccentValue ), sVal.c_str(), TextAlign::Right );
					}

					// D25: the action zone, drawn for the row the pointer or
					// the keyboard is on. Two chevrons when the row can be
					// stepped from here, an `open` when it cannot -- which is
					// the whole answer to "what does a result you can't
					// adjust in place do", made visible on the row itself
					// rather than left for the user to discover by pressing
					// an arrow and watching nothing happen.
					if ( bOn || bHover )
					{
						const bool  bAdj = PaletteItemAdjustable( it.sId );
						const ImU32 colA = bOn ? Col( Role::AccentValue ) : Col( Role::TextMeta );

						if ( bAdj )
						{
							const float flHalf = rcAct.Width() * 0.5f;
							const Rect  rcDec { rcAct.x0, rcAct.y0, rcAct.x0 + flHalf, rcAct.y1 };
							const Rect  rcInc { rcAct.x0 + flHalf, rcAct.y0, rcAct.x1, rcAct.y1 };
							const float flCy = ( rcAct.y0 + rcAct.y1 ) * 0.5f;

							const bool bHovDec = rcDec.Contains( vMouse.x, vMouse.y );
							const bool bHovInc = rcInc.Contains( vMouse.x, vMouse.y );
							if ( bHovDec ) Fill( rcDec, palette::White( 0.08f ) );
							if ( bHovInc ) Fill( rcInc, palette::White( 0.08f ) );

							glyph::Chevron( ImVec2( ( rcDec.x0 + rcDec.x1 ) * 0.5f, flCy ),
							                Px( 14.0f ), glyph::Dir::Left, colA );
							glyph::Chevron( ImVec2( ( rcInc.x0 + rcInc.x1 ) * 0.5f, flCy ),
							                Px( 14.0f ), glyph::Dir::Right, colA );

							if ( bClick && bHovDec ) { nClickRow = nIdx; nClickStep = -1; }
							if ( bClick && bHovInc ) { nClickRow = nIdx; nClickStep = +1; }
						}
						else
						{
							if ( rcAct.Contains( vMouse.x, vMouse.y ) )
								Fill( rcAct, palette::White( 0.08f ) );
							Label( rcAct, TypeRole::Meta, colA, "open", TextAlign::Center );
							if ( bClick && rcAct.Contains( vMouse.x, vMouse.y ) )
							{
								nClickRow  = nIdx;
								bClickOpen = true;
							}
						}
					}

					// A click anywhere else on the row just moves the
					// highlight. Deliberately NOT "click to activate": the
					// launcher's headline behaviour is adjusting in place,
					// and a click that teleported you into the full overlay
					// would make the mouse the one input that cannot use it.
					if ( bClick && bHover && nClickRow != nIdx )
						nClickRow = nIdx;
				}
			}

			// D25: the pointer's actions, applied after the list has been
			// drawn -- PaletteJump() rebuilds the shell's selection and would
			// otherwise run while the loop was still walking `items`.
			if ( nClickRow >= 0 )
			{
				s_nPaletteSel = std::clamp( nClickRow, 0, nShown - 1 );
				const std::string sId = items[ (size_t)s_nPaletteSel ].sId;

				if ( nClickStep != 0 )
				{
					// The SAME adjuster the arrow keys and the sheet use.
					if ( const Entry *pE = Reg().FindEntry( sId ) )
						AdjustValue( Adjustable::Of( *pE ), nClickStep, ImGui::GetIO().KeyShift );
					else if ( const Parameter *pP = Reg().FindParam( sId ) )
						AdjustValue( Adjustable::Of( *pP ), nClickStep, ImGui::GetIO().KeyShift );
				}
				else if ( bClickOpen )
				{
					PaletteJump( sId );
				}
			}
			// D25: in launcher mode a click on the game AROUND the panel is a
			// dismissal, the way clicking off any launcher is. Not done when
			// there is a shell behind it -- there the click belongs to the
			// shell's own surface, and swallowing it would be a second,
			// invisible meaning for a click on a row.
			//
			// GUARDED ON THE POINTER ACTUALLY BEING SOMEWHERE. ImGui's MousePos
			// is (-FLT_MAX, -FLT_MAX) until the first motion event, and that
			// position is "outside the panel" by any rect test -- so without
			// this the FIRST click of a session dismissed the launcher no
			// matter where it was aimed. Caught in the acceptance run: a click
			// injected straight after opening, with no motion before it, closed
			// the launcher instead of hitting the row under the cursor.
			else if ( bLauncher && bClick &&
			          vMouse.x >= rcSlab.x0 && vMouse.x <= rcSlab.x1 &&
			          vMouse.y >= rcSlab.y0 && vMouse.y <= rcSlab.y1 &&
			          !rc.Contains( vMouse.x, vMouse.y ) )
			{
				s_bPaletteOpen = false;
			}

			// ---- legend ----------------------------------------------------
			// D25: the legend describes THE HIGHLIGHTED ROW, not the palette
			// in the abstract. A fixed legend promising "left/right adjust in
			// place" over a row that cannot be adjusted is worse than no
			// legend: it is an instruction that does nothing, which is the
			// same defect class as a control that renders and does nothing.
			//
			// Esc's wording changes too, because in launcher mode Esc gives
			// the GAME back rather than uncovering a shell.
			const Rect rcFoot = { rc.x0, rc.y1 - flFootH, rc.x1, rc.y1 };
			// Same inset as the query divider above, against the same
			// panel border (2026-09-14 QC round 2).
			HLine( rc.x0 + Hairline(), rc.x1 - Hairline(), rcFoot.y0, Col( Role::Line ) );

			const bool bSelAdjustable =
				nShown > 0 && s_nPaletteSel >= 0 && s_nPaletteSel < nShown &&
				PaletteItemAdjustable( items[ (size_t)s_nPaletteSel ].sId );

			std::string sLegend = "up/down move    ";
			if ( bSelAdjustable )
				sLegend += "left/right adjust in place    Enter jump & select    ";
			else if ( nShown > 0 )
				sLegend += "Enter open in the full overlay    ";
			sLegend += bLauncher ? "Esc back to the game" : "Esc dismiss";

			Label( { rcFoot.x0 + flPad, rcFoot.y0, rcFoot.x1 - flPad, rcFoot.y1 },
			       TypeRole::Meta, Col( Role::TextMeta ), sLegend.c_str() );
		}

		// =================================================================
		//  Keyboard (SPEC §8.2)
		// =================================================================
		// The rail's items, in drawn order -- EVERY area, not just the open
		// accordion group's (that filtered list is Registry.h's
		// VisibleRailAreas(), used by DrawRail() for what it actually draws
		// and by the fits-the-rail test; this is a different "visible",
		// predating the accordion: which areas exist in the rail at all,
		// skipping only an unavailable one). Both StepArea() callers --
		// Up/Down in the rail and Ctrl+Left/Right -- deliberately walk this
		// full list rather than the open group's alone: that is what lets
		// stepping off the open group's last area spill into the next
		// group's first one and open IT (I2, D2/D6's "moving onto another
		// group's area opens that group"), instead of stopping dead at a
		// group boundary the accordion happens to have collapsed.
		std::vector<const Area *> VisibleAreas()
		{
			// The same fixed rail order DrawRail() draws (item 1,
			// requests-2026-09-06.md) -- Ctrl+Left/Right must walk the
			// order the eye sees, not raw registration order.
			return RailAreas();
		}

		void StepArea( int nDir )
		{
			const std::vector<const Area *> areas = VisibleAreas();
			if ( areas.empty() )
				return;
			int nAt = 0;
			for ( size_t i = 0; i < areas.size(); i++ )
				if ( areas[ i ]->Id() == s_sSelectedArea )
					nAt = (int)i;
			const int nNext = std::clamp( nAt + nDir, 0, (int)areas.size() - 1 );
			if ( nNext == nAt )
				return;
			// SetSelectedArea() opens the landed-on area's group (I2) -- the
			// one line that makes both of this function's callers (Up/Down
			// in the rail, Ctrl+Left/Right) auto-open as they go, without
			// either needing to know the accordion exists.
			SetSelectedArea( areas[ (size_t)nNext ]->Id() );
			// The selection cannot survive an area change (SelectedEntry()
			// checks by identity against the current area), so clear it
			// rather than leave a stale id behind.
			Select( nullptr );
		}

		// Move the selection within the current sheet. A composite and a
		// Facts row are both selectable -- selecting a Facts row is the only
		// way to reach Details -- so nothing is skipped here.
		void StepRow( int nDir )
		{
			const Area *pArea = SelectedArea();
			if ( !pArea || pArea->EntryCount() == 0 )
				return;

			const Entry *pSel = SelectedEntry();
			int nAt = -1;
			for ( size_t i = 0; i < pArea->EntryCount(); ++i )
				if ( &pArea->EntryAt( i ) == pSel )
					nAt = (int)i;

			// From no selection, Down lands on the first row and Up on the
			// last -- so a fresh sheet is enterable from either key.
			const int nNext = nAt < 0
				? ( nDir > 0 ? 0 : (int)pArea->EntryCount() - 1 )
				: std::clamp( nAt + nDir, 0, (int)pArea->EntryCount() - 1 );
			Select( &pArea->EntryAt( (size_t)nNext ) );
		}

		// SPEC §3.12's bank, driven by SPEC §8.2's keys. One implementation,
		// shared by the sheet and the Inspector, so a bank cannot behave
		// differently in its two hosts -- the same rule DrawSharedControl
		// exists for. Returns true when it consumed the press.
		template <typename TDecl>
		bool RunBankKeyboard( const TDecl &decl, bool bActivate, int nDir )
		{
			const size_t nOpts = decl.Options().size();
			if ( decl.GetKind() != Kind::Bank || nOpts == 0 || !decl.Binding().IsBound() )
				return false;

			s_nBankChip = std::clamp( s_nBankChip, 0, (int)nOpts - 1 );

			if ( nDir != 0 )
			{
				// Stops at both ends rather than wrapping -- D16.6's rule for
				// a choice, and the same reason: a held key has to settle.
				const int nNext = std::clamp( s_nBankChip + nDir, 0, (int)nOpts - 1 );
				if ( nNext == s_nBankChip )
					return false;   // at an end: let the caller treat it as a region edge
				s_nBankChip = nNext;
				return true;
			}

			if ( bActivate )
			{
				const Value v = decl.Binding().Get();
				const uint32_t nMask = (uint32_t)( std::holds_alternative<int>( v ) ? std::get<int>( v ) : 0 );
				const uint32_t nBit  = 1u << (uint32_t)decl.Options()[ (size_t)s_nBankChip ].nValue;
				decl.Binding().Set( Value{ (int)( nMask ^ nBit ) } );
				return true;
			}
			return false;
		}

		void RunKeyboard()
		{
			const ImGuiIO &io = ImGui::GetIO();

			// A modal (Controls.h's ui::Modal, drawn later this same frame in
			// Draw()) owns the keyboard entirely while it is open -- Esc and
			// Enter are DrawModal()'s own to read, and nothing below may act
			// on an arrow key or a shortcut meant for a row the modal is
			// covering. Same rule as `s_bPaletteOpen` a few lines down, for
			// the same reason: a surface on top of the shell gets the input.
			if ( IsModalOpen() )
				return;

			// Ctrl+K: the command palette. Checked FIRST and before the
			// palette's own handler, so it also works while the palette is
			// already open (re-opening clears the query, which is what every
			// palette in every editor does).
			if ( io.KeyCtrl && ImGui::IsKeyPressed( ImGuiKey_K, false ) )
			{
				OpenPalette();
				return;
			}

			// While the palette is open it owns the keyboard entirely --
			// including plain character keys, which are query text rather
			// than shell shortcuts. Handled by the caller, which already has
			// the built item list; nothing below may run underneath it.
			if ( s_bPaletteOpen )
				return;

			// D18: an OPEN DROPDOWN owns the keyboard next, for the same
			// reason the palette does -- it is a list on top of the shell,
			// and an arrow key belongs to the thing in front.
			//
			// Why this is hand-driven rather than ImGui's popup nav: the
			// overlay never sets ImGuiConfigFlags_NavEnableKeyboard, so
			// BeginPopup() gets no nav focus and Selectable() never becomes
			// keyboard-reachable. Turning nav on globally would hand every
			// arrow key in the shell to ImGui's navigation and take the
			// adjust grammar of SPEC §8.2 away from the rows -- the same
			// trade D16.3 refused for InputText, refused again here.
			if ( !s_sOpenDropdown.empty() )
			{
				const Entry     *pE = Reg().FindEntry( s_sOpenDropdown );
				const Parameter *pP = pE ? nullptr : Reg().FindParam( s_sOpenDropdown );
				const std::vector<Option> *pOpts =
					pE ? &pE->Options() : pP ? &pP->Options() : nullptr;

				if ( !pOpts || pOpts->empty() )
				{
					s_sOpenDropdown.clear();
					s_nPopupFocus = -1;
					return;
				}

				if ( ImGui::IsKeyPressed( ImGuiKey_Escape, false ) )
				{
					s_sOpenDropdown.clear();
					s_nPopupFocus = -1;
					return;
				}

				const int nCount = (int)pOpts->size();
				const int nStep  = ImGui::IsKeyPressed( ImGuiKey_DownArrow, true ) ? +1
				                 : ImGui::IsKeyPressed( ImGuiKey_UpArrow,   true ) ? -1 : 0;
				if ( nStep != 0 )
				{
					// First arrow lands on the CURRENT value rather than
					// jumping off it, so "open, press Down, press Enter"
					// moves by exactly one -- which is what the same gesture
					// does in the sheet.
					if ( s_nPopupFocus < 0 )
					{
						const Value v = pE ? pE->Binding().Get() : pP->Binding().Get();
						const int nNow = std::holds_alternative<int>( v ) ? std::get<int>( v ) : 0;
						s_nPopupFocus = 0;
						for ( int i = 0; i < nCount; ++i )
							if ( ( *pOpts )[ i ].nValue == nNow )
								s_nPopupFocus = i;
					}
					else
					{
						// Stops at both ends rather than wrapping -- D16.6's
						// rule for a choice, applied to the same choice in
						// its other host.
						s_nPopupFocus = std::clamp( s_nPopupFocus + nStep, 0, nCount - 1 );
					}
					return;
				}

				if ( ImGui::IsKeyPressed( ImGuiKey_Enter, false ) ||
				     ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, false ) ||
				     ImGui::IsKeyPressed( ImGuiKey_Space, false ) )
				{
					if ( s_nPopupFocus >= 0 && s_nPopupFocus < nCount )
					{
						const Value vNew{ ( *pOpts )[ s_nPopupFocus ].nValue };
						if ( pE ) pE->Binding().Set( vNew );
						else      pP->Binding().Set( vNew );
					}
					s_sOpenDropdown.clear();
					s_nPopupFocus = -1;
					return;
				}
				return;   // the popup swallows everything else
			}

			// D18: Ctrl+/ or ? -- "Configure + Details for the selected row
			// (full-sheet page when the Inspector is hidden)", SPEC §8.2 and
			// §6.3. The page is drawn whatever the host is; with a column or
			// a drawer up it is the same two bodies in a wider place, which
			// is strictly more readable rather than a different answer.
			//
			// Both spellings are accepted because "?" is Shift+Slash only on
			// some layouts, and this shell reads keys through ImGui's
			// physical key enum -- so the layout-independent binding is the
			// Ctrl one and the "?" is the convenience.
			if ( ImGui::IsKeyPressed( ImGuiKey_Slash, false ) &&
			     ( io.KeyCtrl || io.KeyShift ) )
			{
				if ( SelectedEntry() )
					s_bExplainPage = !s_bExplainPage;
				return;
			}

			// Ctrl+I: "cycle Inspector host: column -> drawer -> hidden".
			if ( io.KeyCtrl && ImGui::IsKeyPressed( ImGuiKey_I, false ) )
			{
				SetHost(
					Host() == InspectorHost::Column ? InspectorHost::Drawer :
					Host() == InspectorHost::Drawer ? InspectorHost::Hidden :
					                                  InspectorHost::Column );
				return;
			}

			// Ctrl+Left/Right: "previous / next rail item without leaving the
			// Sheet" (SPEC §8.2). Tested before the bare arrows below, which
			// would otherwise eat the same press as an adjust.
			if ( io.KeyCtrl && ImGui::IsKeyPressed( ImGuiKey_LeftArrow, true ) )
			{
				StepArea( -1 );
				return;
			}
			if ( io.KeyCtrl && ImGui::IsKeyPressed( ImGuiKey_RightArrow, true ) )
			{
				StepArea( +1 );
				return;
			}

			// Ctrl+D: "reset selected row AND its parameters to default".
			if ( io.KeyCtrl && ImGui::IsKeyPressed( ImGuiKey_D, false ) )
			{
				if ( const Entry *pE = SelectedEntry() )
				{
					pE->ResetToDefault();
					for ( size_t i = 0; i < pE->ParamCount(); ++i )
						pE->ParamAt( i ).ResetToDefault();
				}
				return;
			}

			// Tab / Shift+Tab: cycle region Rail -> Sheet -> Inspector.
			// Only when no item is active, so Tab inside a text field still
			// belongs to the text field.
			//
			// D22: Tab and the arrow keys are NAVIGATION -- moving a selection
			// around -- and they are the part settings_overlay_keyboard_nav
			// governs. COMMANDS (Esc, the palette, the Inspector host, reset,
			// the explain page) stay unconditional, because a command has no
			// mouse equivalent to fall back to and Esc in particular must
			// never become unreachable. The sheet, rail and inspector are a
			// mouse UI; this is the accessibility route to the same controls,
			// kept on by default and now switchable rather than silently
			// fighting ImGui's own nav for the same keys.
			if ( SettingsOverlay_IsShellKeyboardNavEnabled() &&
			     !io.KeyCtrl && !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed( ImGuiKey_Tab, false ) )
			{
				const int n = (int)s_eFocusRegion + ( io.KeyShift ? 2 : 1 );
				s_eFocusRegion = (Region)( n % 3 );
				return;
			}

			// =============================================================
			//  Esc (D26): dismiss what is ON TOP, or CLOSE THE OVERLAY
			// =============================================================
			// THE RULE, in one line: Esc closes the UI unless something
			// transient is up in front of it, in which case Esc takes that
			// away and the UI stays.
			//
			// WHAT CHANGED AND WHY. SPEC §8.2's ladder was "palette ->
			// drawer -> inline expansion -> overlay", and it made Esc a
			// general UNDO of the last navigation: from a fresh open with a
			// row selected it took three presses to get back to the game,
			// and each one silently rearranged the shell instead. The user's
			// report is the whole argument -- "pressing escape should close
			// the UI" -- and it is the behaviour every other surface here
			// already has: the launcher (D25) gives the game straight back
			// on Esc, and the two really-on-top layers below already
			// consumed Esc and stopped.
			//
			// WHAT COUNTS AS "ON TOP", and it is a short list on purpose:
			//
			//   * the command palette      -- RunPaletteKeyboard(), above
			//   * an open dropdown popup   -- the block above
			//   * a text field being edited
			//   * an ARMED destructive action
			//
			// All four are things a user put in front of the shell seconds
			// ago and can point at. What is deliberately NOT on the list:
			// the drawer, the explain page, the inline expansion and the
			// selection. Those are the shell's own arrangement -- they
			// persist, they have their own controls (Ctrl+I, the back
			// crumb), and unwinding them one Esc at a time is exactly the
			// behaviour being removed. Esc from any of them closes the UI.
			if ( ImGui::IsKeyPressed( ImGuiKey_Escape, false ) )
			{
				// SPEC §3.9: "the second fires, and Esc disarms." This is
				// UNCONDITIONAL and happens before any branch below, because
				// an armed delete surviving an Esc is a bug that has already
				// been found here once: the arm outlived the press and could
				// fire on a later Enter. Esc is the user saying "no", so
				// after this line nothing is armed no matter which rung runs.
				const bool bWasArmed = !s_sArmedAction.empty();
				s_sArmedAction.clear();
				if ( bWasArmed )
					return;

				// A field mid-edit owns Esc: it means "cancel this rename",
				// never "throw the whole overlay away". ImGui deactivates and
				// reverts the InputText itself; the shell's one bit of
				// caller state has to be dropped with it or the row would
				// stay stuck in its editing form.
				if ( !s_sEditingText.empty() || ImGui::IsAnyItemActive() )
				{
					s_sEditingText.clear();
					ImGui::ClearActiveID();
					return;
				}

				// Nothing is in front. Close.
				CloseShell();
				return;
			}

			// ---- movement and adjustment ---------------------------------
			// D22: the other half of what settings_overlay_keyboard_nav
			// governs (Tab is gated above) -- everything below moves or
			// adjusts a selection, which is the navigation model the mouse
			// now leads. Esc and the commands are already handled above, so
			// turning navigation off never traps anyone in the overlay.
			if ( !SettingsOverlay_IsShellKeyboardNavEnabled() )
				return;

			// A text field being edited owns every key below it; without this
			// guard typing "5" into a profile name would also step whatever
			// row happened to be selected.
			if ( ImGui::IsAnyItemActive() || !s_sEditingText.empty() )
				return;

			if ( s_eFocusRegion == Region::Rail )
			{
				// In the rail, up/down IS the rail -- SPEC §8.2's "move
				// selection within the focused region".
				if ( ImGui::IsKeyPressed( ImGuiKey_DownArrow, true ) ) StepArea( +1 );
				if ( ImGui::IsKeyPressed( ImGuiKey_UpArrow,   true ) ) StepArea( -1 );
				// Right crosses into the sheet, which is the region edge
				// rule ("At a region edge: cross").
				if ( ImGui::IsKeyPressed( ImGuiKey_RightArrow, true ) )
					s_eFocusRegion = Region::Sheet;
				return;
			}

			// D18: the Inspector, which Tab could reach and nothing could
			// then drive. Everything below this block is the SHEET's
			// keyboard; without the early return the Inspector's arrows fell
			// through to it and moved the sheet selection instead -- which is
			// what "focused but unreachable" looked like from the outside.
			if ( s_eFocusRegion == Region::Inspector )
			{
				const Entry *pIn = SelectedEntry();
				if ( !pIn )
				{
					// Overview: nothing to focus but an Inspector-only verb,
					// if the area has one. Left crosses back, so the
					// region is never a dead end you can only Tab out of.
					if ( ImGui::IsKeyPressed( ImGuiKey_LeftArrow, true ) )
						s_eFocusRegion = Region::Sheet;
					else if ( const Area *pOv = SelectedArea() )
						if ( const Entry *pV = FirstOverviewVerb( *pOv );
						     pV && ( ImGui::IsKeyPressed( ImGuiKey_Space, false ) ||
						             ImGui::IsKeyPressed( ImGuiKey_Enter, false ) ||
						             ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, false ) ) )
							pV->InvokeInspectorVerb();
					return;
				}

				const InspectorMode eMode = CurrentMode( pIn );

				// What is focusable right now. DETAILS holds readouts only,
				// so the strip is the only stop in it -- the index is clamped
				// rather than the keys being special-cased, so there is one
				// rule instead of two.
				const int nLast = ( eMode == InspectorMode::Configure && !pIn->ReadOnly() )
					? (int)pIn->ParamCount()
					: ( pIn->ReadOnly() && pIn->InspectorVerbShown() ? 0 : -1 );   // 0: the verb row
				s_nInspectorFocus = std::clamp( s_nInspectorFocus, -1, nLast );

				if ( ImGui::IsKeyPressed( ImGuiKey_DownArrow, true ) )
					s_nInspectorFocus = std::clamp( s_nInspectorFocus + 1, -1, nLast );
				if ( ImGui::IsKeyPressed( ImGuiKey_UpArrow, true ) )
					s_nInspectorFocus = std::clamp( s_nInspectorFocus - 1, -1, nLast );

				const int nDirIn = ImGui::IsKeyPressed( ImGuiKey_RightArrow, true ) ? +1
				                 : ImGui::IsKeyPressed( ImGuiKey_LeftArrow,  true ) ? -1 : 0;

				// ---- the mode strip ------------------------------------
				if ( s_nInspectorFocus < 0 )
				{
					if ( nDirIn != 0 )
					{
						// The strip is a two-cell segmented control, so
						// Left/Right pick a cell -- and, like every other
						// choice in the shell (D16.6), take their value from
						// the DIRECTION rather than toggling, so holding a
						// key settles instead of oscillating.
						s_eMode = nDirIn > 0 ? InspectorMode::Details : InspectorMode::Configure;
						s_bModeOverridden = true;
					}
					return;
				}

				// ---- a row: the entry itself (0) or a parameter (1..n) ---
				const bool bOwnRow = ( s_nInspectorFocus == 0 );
				const Parameter *pParam = bOwnRow ? nullptr
					: &pIn->ParamAt( (size_t)( s_nInspectorFocus - 1 ) );

				const std::string sReason = bOwnRow ? pIn->DisabledReason() : pParam->DisabledReason();
				const bool bBlocked = !sReason.empty() || !pIn->DisabledReason().empty();

				const bool bActivateIn = ImGui::IsKeyPressed( ImGuiKey_Space, false ) ||
				                         ImGui::IsKeyPressed( ImGuiKey_Enter, false ) ||
				                         ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, false );
				if ( bActivateIn && bOwnRow && pIn->ReadOnly() && pIn->InspectorVerbShown() )
				{
					pIn->InvokeInspectorVerb();
					return;
				}
				if ( bActivateIn && !bBlocked )
				{
					const Kind eKind = bOwnRow ? pIn->GetKind() : pParam->GetKind();
					const AnyBind &bind = bOwnRow ? pIn->Binding() : pParam->Binding();

					if ( eKind == Kind::Bank )
					{
						if ( bOwnRow ) RunBankKeyboard( *pIn,    true, 0 );
						else           RunBankKeyboard( *pParam, true, 0 );
					}
					else if ( eKind == Kind::Switch && bind.IsBound() )
					{
						const Value v = bind.Get();
						if ( const bool *p = std::get_if<bool>( &v ) )
							bind.Set( Value{ !*p } );
					}
					else if ( eKind == Kind::Choice )
					{
						// Opening the dropdown from the keyboard is what
						// makes a downgraded Choice reachable here at all;
						// the popup's own keys are handled at the top of
						// this function. Only when it really drew as one --
						// the Inspector's narrow lane downgrades far more
						// often than the sheet's, but not always.
						const std::string sId = bOwnRow ? pIn->Id() : pParam->Id();
						if ( DrawsAsDropdown( sId ) )
						{
							s_sOpenDropdown = sId;
							s_eOpenDropdownRegion = Region::Inspector;
							s_nPopupFocus = -1;
						}
					}
					else if ( eKind == Kind::Text || eKind == Kind::Stepper )
					{
						// A Stepper begins typed entry here too (request
						// #14): the same bit, the same key, so the atom
						// opens its field on the next frame. Region is
						// Inspector -- this whole branch only runs while
						// s_eFocusRegion is (see the guard above) -- so the
						// Sheet's own copy of the same id, if any, stays
						// unaffected (s_eEditingRegion's comment).
						s_sEditingText   = bOwnRow ? pIn->Id() : pParam->Id();
						s_eEditingRegion = Region::Inspector;
					}
					else if ( bOwnRow && eKind == Kind::Action )
					{
						if ( pIn->NeedsConfirm() && s_sArmedAction != pIn->Id() )
						{
							s_sArmedAction = pIn->Id();
							s_flArmedAt = (float)ImGui::GetTime();
						}
						else
						{
							pIn->Invoke();
							s_sArmedAction.clear();
						}
					}
					return;
				}

				if ( nDirIn != 0 && !bBlocked )
				{
					// The SAME adjuster the sheet and the palette use, over
					// the same Adjustable view -- D16.6's "one adjuster", now
					// with a third host rather than a third implementation.
					const Kind eDirKind = bOwnRow ? pIn->GetKind() : pParam->GetKind();
					const bool bMoved = eDirKind == Kind::Bank
						? ( bOwnRow ? RunBankKeyboard( *pIn,    false, nDirIn )
						            : RunBankKeyboard( *pParam, false, nDirIn ) )
						: bOwnRow
							? NotePeekKey( *pIn, peek::Host::Inspector, AdjustValue( Adjustable::Of( *pIn ), nDirIn, io.KeyShift ) )
							: NotePeekKey( *pParam, peek::Host::Inspector, AdjustValue( Adjustable::Of( *pParam ), nDirIn, io.KeyShift ) );

					// A kind with no ordered value (Text, Bank, Action) has
					// nothing to adjust, so Left there is a region edge --
					// "at a region edge: cross", SPEC §8.2.
					if ( !bMoved && nDirIn < 0 )
						s_eFocusRegion = Region::Sheet;
				}
				return;
			}

			// D20.3. Up/Down walk THROUGH an open inline expansion rather
			// than over it. SPEC §8.2 says the arrows "move selection within
			// the focused region", and once the params are drawn in the Sheet
			// they are in that region -- stepping straight past them would
			// make the expansion a display that the keyboard cannot enter,
			// which is the same defect as the pointer-only chip bank (§3.4)
			// in a project that cannot synthesise a pointer to compensate.
			{
				const Entry *pRow = SelectedEntry();
				const bool bExpanded = InlineMode() && pRow &&
				                       pRow->ParamCount() > 0 &&
				                       s_sExpandedEntry == pRow->Id();
				const int nLastParam = bExpanded ? (int)pRow->ParamCount() - 1 : -1;

				if ( ImGui::IsKeyPressed( ImGuiKey_DownArrow, true ) )
				{
					if ( bExpanded && s_nInlineFocus < nLastParam )
						s_nInlineFocus++;
					else
						StepRow( +1 );   // Select() collapses and resets the index
				}
				if ( ImGui::IsKeyPressed( ImGuiKey_UpArrow, true ) )
				{
					if ( bExpanded && s_nInlineFocus >= 0 )
						s_nInlineFocus--;
					else
						StepRow( -1 );
				}
			}

			const Entry *pSel = SelectedEntry();
			if ( !pSel )
				return;

			// ---- the keyboard is inside an expansion ---------------------
			// A focused param owns every key below, exactly as the Inspector's
			// focused param does -- and through the SAME adjuster and the same
			// bank helper, so a param cannot behave one way in the Inspector
			// and another in the Sheet. That is SPEC §6.3 clause 1 ("one code
			// path") holding for input as well as for drawing.
			if ( InlineMode() && s_sExpandedEntry == pSel->Id() &&
			     s_nInlineFocus >= 0 && s_nInlineFocus < (int)pSel->ParamCount() )
			{
				const Parameter &param = pSel->ParamAt( (size_t)s_nInlineFocus );

				// SPEC §3.13's inheritance, same OR of two predicates the
				// Inspector uses: a param under a disabled parent is disabled
				// EXCEPT when it is itself the cause.
				const bool bBlocked = !param.DisabledReason().empty() ||
				                      !pSel->DisabledReason().empty();

				const bool bActParam = ImGui::IsKeyPressed( ImGuiKey_Space, false ) ||
				                       ImGui::IsKeyPressed( ImGuiKey_Enter, false ) ||
				                       ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, false );
				if ( bActParam && !bBlocked )
				{
					if ( param.GetKind() == Kind::Bank )
					{
						RunBankKeyboard( param, true, 0 );
					}
					else if ( param.GetKind() == Kind::Switch && param.Binding().IsBound() )
					{
						const Value v = param.Binding().Get();
						if ( const bool *p = std::get_if<bool>( &v ) )
							param.Binding().Set( Value{ !*p } );
					}
					else if ( param.GetKind() == Kind::Text || param.GetKind() == Kind::Stepper )
					{
						s_sEditingText   = param.Id();
						s_eEditingRegion = Region::Sheet;
					}
					else if ( param.GetKind() == Kind::Choice && DrawsAsDropdown( param.Id() ) )
					{
						s_sOpenDropdown = param.Id();
						s_eOpenDropdownRegion = Region::Sheet;
						s_nPopupFocus = -1;
					}
					return;
				}

				const int nDirP = ImGui::IsKeyPressed( ImGuiKey_RightArrow, true ) ? +1
				                : ImGui::IsKeyPressed( ImGuiKey_LeftArrow,  true ) ? -1 : 0;
				if ( nDirP != 0 && !bBlocked )
				{
					const bool bMoved = param.GetKind() == Kind::Bank
						? RunBankKeyboard( param, false, nDirP )
						: NotePeekKey( param, peek::Host::Sheet, AdjustValue( Adjustable::Of( param ), nDirP, io.KeyShift ) );

					// A kind with nothing to adjust makes Left a way back out
					// of the expansion -- the same "at a region edge: cross"
					// rule the Inspector applies, with the expansion as the
					// thing being left.
					if ( !bMoved && nDirP < 0 )
						s_nInlineFocus = -1;
				}
				return;
			}

			// Space toggles a switch without leaving the row (SPEC §8.2), and
			// fires an Action. Enter does the same, so a user who never
			// learned which is which is not punished.
			const bool bActivate = ImGui::IsKeyPressed( ImGuiKey_Space, false ) ||
			                       ImGui::IsKeyPressed( ImGuiKey_Enter, false ) ||
			                       ImGui::IsKeyPressed( ImGuiKey_KeypadEnter, false );
			if ( bActivate && pSel->DisabledReason().empty() )
			{
				if ( pSel->GetKind() == Kind::Bank )
				{
					RunBankKeyboard( *pSel, true, 0 );
				}
				else if ( pSel->GetKind() == Kind::Switch && pSel->Binding().IsBound() )
				{
					const Value v = pSel->Binding().Get();
					if ( const bool *p = std::get_if<bool>( &v ) )
						pSel->Binding().Set( Value{ !*p } );
				}
				// D18: "Enter / Space -- activate / toggle / BEGIN ENTRY"
				// (SPEC §8.2). The last third was missing: controls::Text
				// owns the display/input transition but only ever entered it
				// from a click, so a text row was pointer-only -- and a
				// Choice that had downgraded to a dropdown could not be
				// opened at all without one.
				else if ( pSel->GetKind() == Kind::Text || pSel->GetKind() == Kind::Stepper )
				{
					// A Stepper's Enter is "begin entry" as well (request
					// #14): the number becomes a field, pre-selected.
					s_sEditingText   = pSel->Id();
					s_eEditingRegion = Region::Sheet;
				}
				else if ( pSel->GetKind() == Kind::Choice && DrawsAsDropdown( pSel->Id() ) )
				{
					// Only when it ACTUALLY drew as a dropdown. A segmented
					// Choice is already adjustable with Left/Right and draws
					// no popup, so opening one would swallow the keyboard
					// with nothing on screen. See s_DropdownRows.
					s_sOpenDropdown = pSel->Id();
					s_eOpenDropdownRegion = Region::Sheet;
					s_nPopupFocus = -1;
				}
				else if ( pSel->GetKind() == Kind::Action )
				{
					// A destructive action still ARMS first -- the keyboard
					// must not be a route around Entry::Confirm()'s two-stage
					// arm, or the confirmation would be pointer-only.
					if ( pSel->NeedsConfirm() && s_sArmedAction != pSel->Id() )
					{
						s_sArmedAction = pSel->Id();
						s_flArmedAt = (float)ImGui::GetTime();
					}
					else
					{
						pSel->Invoke();
						s_sArmedAction.clear();
					}
				}
				// D20.3: SPEC §6.3 lists `Space` as the third way to expand,
				// alongside `->` and a click. It is LAST in this chain on
				// purpose -- it only fires when the row's own control had
				// nothing to do with the press, so Space still toggles a
				// switch and still fires an action, and expansion gets the
				// rows where Space would otherwise have done nothing at all.
				else if ( InlineMode() && pSel->ParamCount() > 0 )
				{
					if ( s_sExpandedEntry == pSel->Id() )
					{
						s_sExpandedEntry.clear();
						s_nInlineFocus = -1;
					}
					else
					{
						s_sExpandedEntry = pSel->Id();
					}
				}
				return;
			}

			// Left/Right adjust the focused control, through the SAME
			// function the palette uses -- so a slider cannot step by one
			// amount here and another there.
			const int nDir = ImGui::IsKeyPressed( ImGuiKey_RightArrow, true ) ? +1
			               : ImGui::IsKeyPressed( ImGuiKey_LeftArrow,  true ) ? -1 : 0;
			if ( nDir != 0 && pSel->DisabledReason().empty() )
			{
				const bool bMoved = pSel->GetKind() == Kind::Bank
					? RunBankKeyboard( *pSel, false, nDir )
					: NotePeekKey( *pSel, peek::Host::Sheet, AdjustValue( Adjustable::Of( *pSel ), nDir, io.KeyShift ) );

				// D20.3, and A SPEC AMBIGUITY RESOLVED. SPEC §8.2 gives
				// Left/Right three jobs at once -- "inside a control:
				// adjust. At a region edge: cross. On a row with depth:
				// expand / collapse (inline mode)" -- without saying which
				// wins on a row that is both, and most rows that own params
				// also own an adjustable control.
				//
				// ADJUSTING WINS; expansion takes what is left over. The
				// alternative -- expansion first -- would silently stop the
				// arrow keys from changing a slider the moment somebody gave
				// that slider a parameter, i.e. a registration change would
				// alter an unrelated row's keyboard. This way the precedence
				// is a property of the row's own kind, and it reuses the
				// "didn't move" signal the region-edge rule already runs on.
				//
				// A row whose control cannot be adjusted (Facts, Text, Bank
				// at an end, Action) therefore expands on the first Right,
				// which is the common case for a row that owns params.
				// Everything else still reaches its params through the
				// chevron, Ctrl+/ and Ctrl+K.
				if ( !bMoved && InlineMode() && pSel->ParamCount() > 0 )
				{
					if ( nDir > 0 )
					{
						s_sExpandedEntry = pSel->Id();
					}
					else if ( s_sExpandedEntry == pSel->Id() )
					{
						s_sExpandedEntry.clear();
						s_nInlineFocus = -1;
					}
				}
			}
		}
	}

	// =====================================================================
	//  Public surface
	// =====================================================================
	void RequestPalette()
	{
		s_bPaletteRequested.store( true, std::memory_order_release );
	}

	void RequestLauncher()
	{
		s_bLauncherRequested.store( true, std::memory_order_release );
	}

	void RequestArea( const char *pszAreaId )
	{
		s_pszAreaRequested.store( pszAreaId, std::memory_order_release );
	}

	bool AreaActive( const char *pszAreaId )
	{
		if ( !pszAreaId )
			return false;
		return s_ulActiveAreaHash.load( std::memory_order_acquire ) == AreaHash( pszAreaId );
	}

	// D31: DERIVED, and that is what lets the mode survive a close.
	//
	// The flash fix stops every closing path from clearing s_bLauncherOnly,
	// so after the launcher closes the mode is still "launcher" -- correctly,
	// because that is what the fading frames must keep drawing. But wlserver
	// asks this question to decide what Left Ctrl + Right Shift means, and "a
	// launcher is up" must be FALSE the moment the layer goes down, or the
	// next press would read as "the launcher is already up" and decline to
	// open anything.
	//
	// Answering it as `layer up AND mode is launcher` makes those two facts
	// one fact. The stale mode is then unobservable rather than merely
	// unlikely to be observed, which is the same move the draw path makes and
	// the reason neither needs a clear-on-close to stay correct.
	bool LauncherOnlyActive()
	{
		return SettingsOverlay_IsCapturingInput() &&
		       s_bLauncherOnlyPublished.load( std::memory_order_acquire );
	}

	// Issue #88: same derivation as LauncherOnlyActive() and for the same
	// reason -- gating on capturing means a stale `true` left over from
	// before a hide (nothing on the closing path clears s_bPaletteOpen
	// itself) is unobservable rather than merely unlikely, and the very next
	// opening edge starts clean via ResetTransient() regardless.
	bool PaletteActive()
	{
		return SettingsOverlay_IsCapturingInput() &&
		       s_bPaletteOpenPublished.load( std::memory_order_acquire );
	}

	void RequestClosePalette()
	{
		s_bPaletteCloseRequested.store( true, std::memory_order_release );
	}

	void RequestLauncherClosePreservingQuery()
	{
		s_bPreserveQueryOnNextOpen.store( true, std::memory_order_release );
	}

	void NotifyOverlayHidden()
	{
		// D31: the notice, and ONLY the notice. This used to also clear the
		// published mirror, to stop a stale `true` from being read after a
		// hide -- a job LauncherOnlyActive()'s derivation now does for every
		// reader at once, including the ones that forget. Writing the mode
		// from here would be exactly the closing-path write the flash fix
		// exists to remove.
		//
		// The notice itself stays because it catches what the layer flag
		// cannot: a hide and a re-open that both land between two frames,
		// where Draw() would see `capturing` on both sides and miss the edge.
		s_bOverlayHiddenNotice.store( true, std::memory_order_release );
	}

#ifndef NDEBUG
	// =====================================================================
	//  DEBUG ONLY -- overlay_e2_demo_widgets
	// =====================================================================
	// A throwaway screen for screenshotting Controls.h's new ui::ListBox and
	// ui::Modal in isolation, ahead of the Profiles rebuild that will
	// actually wire them to real data. Not a panel, not an Area, not
	// reachable from any menu -- toggled from the console/gamescopectl only,
	// same as `overlay_e2_debug_hitboxes` a few files over.
	//
	// `#ifndef NDEBUG` IS THE STANDARD IDIOM for "does not exist in a
	// release build", used here rather than invented fresh -- but this
	// repo's OWN build-release configuration does not currently define
	// NDEBUG (confirmed against build-release/build.ninja's cpp_COMPILER
	// ARGS while building this), so as the project is configured today this
	// guard does not actually strip the command from a build-release
	// binary. That is a pre-existing gap in the project's debug/release
	// split, not something introduced here -- no other debug-gated
	// ConCommand precedent exists in this codebase to match instead (grepped
	// for one before adding this).
	namespace demowidgets
	{
		bool        s_bActive         = false;
		int         s_nListSelected   = -1;
		// Defaults ON so a single screenshot already shows the sketch's
		// "(when on) GameID + New profile name" pair -- there is no real
		// panel wiring here to drive it from the outside otherwise.
		bool        s_bGameSpecific   = true;
		std::string s_sGameId         = "252490";
		std::string s_sNewName;
		bool        s_bEditingGameId  = false;
		bool        s_bEditingName    = false;

		// A modal body's rows are ordinary rows -- so a LABEL is the same
		// thing a real sheet row draws for itself via SplitLabelZone(), not
		// something the widgets add on their own. This is that one call,
		// exactly as a Profiles panel would make it.
		RowCtx LabeledRow( ModalBodyCtx &ctx, const char *pszLabel )
		{
			RowCtx row = ModalNextRow( ctx );
			ImRect rcLabel, rcValue;
			row.SplitLabelZone( 0.0f, &rcLabel, &rcValue );
			DrawText( rcLabel, TypeRole::Label, Col( Role::TextLabel ), pszLabel );
			return row;
		}

		void Draw()
		{
			ImGuiIO &io = ImGui::GetIO();

			ImGui::SetNextWindowPos( ImVec2( 0.0f, 0.0f ) );
			ImGui::SetNextWindowSize( io.DisplaySize );
			ImGui::PushStyleColor( ImGuiCol_WindowBg, Col( Role::Surface ) );
			const ImGuiWindowFlags flags =
				ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
				ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
				ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings;
			if ( ImGui::Begin( "##e2demowidgets", nullptr, flags ) )
			{
				// The sketch's own four lines, verbatim.
				static constexpr controls::ListBoxItem kItems[] = {
					{ "Rust",     "[Game]", nullptr },
					{ "Profile1", nullptr,  nullptr },
					{ "Comp",     nullptr,  nullptr },
					{ "Casual",   nullptr,  nullptr },
				};

				const float flX = Px( tok::kXXL );
				const float flY = Px( tok::kXXL );
				const float flW = Px( 420.0f );
				const float flRowH = Px( tok::kControlH );
				const ImRect rcList( flX, flY, flX + flW, flY + flRowH * 4.0f );

				DrawText( { flX, flY - flRowH, flX + flW, flY }, TypeRole::Title,
				          Col( Role::TextPrimary ), "ui::ListBox demo" );
				controls::ListBox( rcList, "demo_profiles", &s_nListSelected,
				                   kItems, IM_ARRAYSIZE( kItems ) );
			}
			ImGui::End();
			ImGui::PopStyleColor();

			// The modal draws itself, above this window, once opened.
			if ( !IsModalOpen() )
			{
				ModalSpec spec;
				spec.sTitle        = "Create profile";
				spec.sPrimaryLabel = "Create";
				// s_bGameSpecific defaults true (see its own comment), so the
				// body is always 3 rows here -- stated up front so this
				// demo's one screenshot does not land on the pre-measurement
				// frame (ModalSpec::flMinBodyRows' own comment).
				spec.flMinBodyRows = 3.0f;
				spec.fnBody = []( ModalBodyCtx &ctx )
				{
					controls::Switch( LabeledRow( ctx, "Game specific" ), "gamespecific", &s_bGameSpecific );
					if ( s_bGameSpecific )
					{
						controls::Text( LabeledRow( ctx, "GameID" ), "gameid", &s_sGameId,
						                &s_bEditingGameId, "GameID" );
						controls::Text( LabeledRow( ctx, "New profile name" ), "name", &s_sNewName,
						                &s_bEditingName, "New profile name" );
					}
				};
				spec.fnPrimary = [] { s_bActive = false; };
				spec.fnCancel  = [] { s_bActive = false; };
				OpenModal( spec );
			}
			DrawModal( ImRect( ImVec2( 0.0f, 0.0f ), io.DisplaySize ) );
		}
	}

	ConCommand cc_overlay_e2_demo_widgets(
		"overlay_e2_demo_widgets",
		"Debug: toggles a throwaway screen showing Controls.h's ListBox and Create modal alone, for a screenshot.",
		[]( std::span<std::string_view> args )
		{
			(void)args;
			demowidgets::s_bActive = !demowidgets::s_bActive;
			if ( !demowidgets::s_bActive )
				CloseModal();
		} );
#endif // !NDEBUG

	void Draw()
	{
		// Issue #79's fix for this path -- see Palette.h. Without it the
		// shell would render at display_scale 1.0 for the life of the
		// process, because the lazy loader used to hang off the legacy
		// dock, which E2 never draws.
		gamescope::palette::EnsureThemeLoaded();

		// The kit's ONE scale input (Tokens.h). Pushed once, here, per
		// frame; nothing downstream reads palette:: directly.
		SetScale( gamescope::palette::DisplayScale() );

		RunPeekKey();
		peek::BeginFrame();

		const ImGuiIO &io = ImGui::GetIO();

		// Clipboard: gamescope's own CLIPBOARD behind ImGui's Ctrl+V / Ctrl+C
		// and behind the Paste button. Idempotent, so the context being rebuilt
		// is picked up again on its next frame.
		controls::SetClipboardHooks( &gamescope_clipboard_text, &gamescope_post_selection );
		controls::InstallImGuiClipboard();

#ifndef NDEBUG
		// See overlay_e2_demo_widgets above: replaces the whole shell frame
		// while active, exactly like the explain page replaces the sheet --
		// nothing here is real Area/Registry content, so nothing downstream
		// may see it.
		if ( demowidgets::s_bActive )
		{
			demowidgets::Draw();
			return;
		}
#endif

		// Publish the surface size for every reader that has no ImGui
		// context -- the console thread's, above all.
		s_flSurfaceW.store( io.DisplaySize.x, std::memory_order_relaxed );
		s_flSurfaceH.store( io.DisplaySize.y, std::memory_order_relaxed );

		// =================================================================
		//  D31: THE OPENING EDGE -- the only place the mode is decided
		// =================================================================
		// THE DEFECT THIS REPLACES. *"When i open the Launcher Style settings
		// (both CTRLs), and close it with Escape, the GUI shows up for a
		// split second."*
		//
		// Hiding the overlay does NOT stop it drawing. SettingsOverlay.cpp
		// fades the layer out over k_uOverlayFadeMs (200ms) and gates drawing
		// on `s_flCurrentAlpha > 0.0f`, so ~12 more frames run Draw() after
		// the hide. The launcher's Esc handler cleared s_bLauncherOnly and
		// THEN asked for the hide -- so every one of those 12 frames fell
		// past the launcher branch into the full shell and fading it out in
		// front of the game. Not a frame of flash: the whole fade.
		//
		// WHY THE FIX IS STRUCTURAL AND NOT AN ORDERING. Two bits decided
		// what was on screen -- "is the layer up" and "is it the launcher" --
		// and they were written by different code at different moments. Any
		// window in which they disagree is a window in which the wrong
		// surface draws, and reordering two lines only shrinks the window
		// until the next site forgets. So:
		//
		//   1. The mode is assigned ONLY on an opening edge (and by
		//      PaletteJump, which is a promotion the user asked for while the
		//      layer stays up). Nothing on the closing path writes it.
		//   2. LauncherOnlyActive() is DERIVED -- it reports the mode only
		//      while the layer is actually capturing -- so the mode surviving
		//      a close is not observable, and does not need clearing.
		//
		// Together: what is drawn cannot change as a consequence of closing,
		// because closing writes nothing that Draw() branches on. The flash
		// is not unlikely, it has nowhere to come from.
		//
		// The edge is `capturing now, and down at any point since the last
		// frame`. The notice covers the case the flag alone cannot: a hide
		// and a re-open that both land between two frames.
		const bool bCapturing = SettingsOverlay_IsCapturingInput();
		if ( s_bOverlayHiddenNotice.exchange( false, std::memory_order_acq_rel ) || !bCapturing )
			s_bLayerDown = true;

		if ( bCapturing && s_bLayerDown )
		{
			s_bLayerDown = false;

			// A fresh open is the SHELL unless a launcher request arrives
			// with it -- consumed just below, so this is the default and the
			// request is the exception. A Right Shift tap sends no request at
			// all, which is exactly how it opens the shell.
			s_bLauncherOnly = false;

			// D26's "the next open is not sitting on a page nobody asked
			// for", moved off the close. See ResetTransient().
			ResetTransient();
		}

		// D22: consume a palette request from wlserver's hotkey path. Done
		// here, before anything draws, so the palette opens on the SAME frame
		// the request is seen rather than a frame later -- the shortcut has
		// to feel like the key opened it.
		//
		// D25: two requests now, and the launcher's is consumed second so
		// that if both somehow arrive in one frame the launcher wins -- it is
		// the more specific ask, and it is the one with a keybind on it.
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
		// Phase 4's area binding (the mixer). Selected through Select( nullptr ) --
		// never by assigning s_sSelectedEntry by hand -- for exactly the
		// reason SelectById() gives: a selection made any other way skips the
		// Inspector reset and the destructive-action disarm, and every test
		// driven through it would then be testing a state the product never
		// reaches. An area that does not exist is ignored rather than
		// clearing the selection.
		//
		// AN AREA THAT IS NOT Available() IS IGNORED TOO, and that is not
		// belt-and-braces: SelectedArea() falls back to the first available
		// area when the selected one is hidden, so honouring a request for a
		// hidden area would silently drop the user on Display instead of
		// telling them anything.
		if ( const char *pszArea = s_pszAreaRequested.exchange( nullptr, std::memory_order_acq_rel ) )
		{
			const Area *pRequested = Reg().FindArea( pszArea );
			if ( pRequested && pRequested->Available() )
			{
				SetSelectedArea( pszArea );
				Select( nullptr );
				s_eFocusRegion = Region::Sheet;
				s_bPaletteOpen = false;
				s_bLauncherOnly = false;
			}
		}
		// Issue #88: the combo's close half. Mutually exclusive with the two
		// opens above by construction -- wlserver only ever sends one of the
		// three per press, deciding open-vs-close itself from PaletteActive()
		// before it sends anything -- so there is no ordering question
		// between this and OpenPalette() above. Setting s_bPaletteOpen here
		// is exactly what Esc and click-off already do (see
		// RunPaletteKeyboard()), so this reaches the shell through the same
		// path a user-initiated close does: the launcher branch below still
		// notices `!s_bPaletteOpen` and calls CloseShell() itself when there
		// was no shell behind it, and the non-launcher path below simply
		// stops drawing the palette, leaving the shell untouched.
		if ( s_bPaletteCloseRequested.exchange( false, std::memory_order_acq_rel ) )
			s_bPaletteOpen = false;
		s_bLauncherOnlyPublished.store( s_bLauncherOnly, std::memory_order_release );
		s_bPaletteOpenPublished.store( s_bPaletteOpen, std::memory_order_release );

		const Slab slab = Slab::For( io.DisplaySize.x, io.DisplaySize.y, Scale(),
		                                SlabFractionForMargin( palette::g_LiveTheme.flOutsideMargin ) );
		if ( slab.flWidthPx <= 0.0f || slab.flHeightPx <= 0.0f )
			return;

		// Slab-space rect, computed once here and reused by both
		// DismissOpenDropdownOnOutsideClick() (before anything draws) and
		// DrawDropdownList() (after the slab closes) -- the two calls this
		// frame that need to agree on where the slab is.
		const Rect rcSlab {
			( io.DisplaySize.x - slab.flWidthPx ) * 0.5f,
			( io.DisplaySize.y - slab.flHeightPx ) * 0.5f,
			( io.DisplaySize.x - slab.flWidthPx ) * 0.5f + slab.flWidthPx,
			( io.DisplaySize.y - slab.flHeightPx ) * 0.5f + slab.flHeightPx };

		// =================================================================
		//  D25: the launcher -- the palette ALONE, over the game
		// =================================================================
		// The whole of what the standalone launcher draws is below, and the
		// entire rest of Draw() is skipped: no slab, no rail, no sheet, no
		// inspector, no drawer, no dropdown, no spine.
		//
		// This is an EARLY RETURN rather than a set of `if ( !s_bLauncherOnly )`
		// guards threaded through the shell's 200 lines of region drawing.
		// The guards would be the version where a future region gets added
		// without one and quietly reappears behind the launcher; a return
		// cannot be forgotten, and it makes "the keybind does not pull the
		// shell in" a property of the control flow rather than of an
		// invariant somebody has to keep re-checking.
		//
		// What is deliberately kept from the full path: the theme load and
		// the scale push above (the launcher is the same product), ImGui's
		// nav disable (D18 -- nav would eat the arrow keys that adjust in
		// place, and its NavDisableMouseHover would suppress the pointer this
		// commit just gave the list), and SyncDynamicAreas() (the launcher
		// searches the same live registry, so a dynamic area must resync
		// before anything reads an Entry out of it).
		if ( s_bLauncherOnly )
		{
			ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
			Reg().SyncDynamicAreas();
			Reg().SnapshotShown();

			std::vector<PaletteItem> launcherItems = Build( Reg(), s_sPaletteQuery );
			RunPaletteKeyboard( launcherItems );

			// The palette is shut but we are in the launcher branch. Exactly
			// two things put us here, and the surviving mode is what tells
			// them apart:
			//
			//   * Esc, or a click off the panel. The launcher gives the GAME
			//     back -- it does not uncover a shell, because there is no
			//     shell to uncover and opening one is the behaviour D25
			//     exists to remove. RunPaletteKeyboard() only clears the open
			//     bit; closing the layer is ours.
			//   * PaletteJump(), which cleared s_bLauncherOnly itself to
			//     promote the launcher to the full shell at the chosen row
			//     (D25's Enter). The layer stays up. This frame paints
			//     nothing -- the launcher is gone, the shell has not started
			//     -- and the next frame is the full overlay.
			//
			// D31: THE ESC PATH NO LONGER WRITES THE MODE. It used to clear
			// s_bLauncherOnly here and then hide, which is what produced the
			// flash: hiding starts a ~200ms fade during which Draw() runs
			// another ~12 times, and every one of those frames now failed the
			// launcher test above and fell through to the full shell. The
			// user saw the entire fade of a surface they never opened.
			//
			// Leaving the mode alone is what makes that impossible rather
			// than unlikely -- those frames keep taking this branch, keep
			// painting nothing, and the shell has no path to the screen.
			// Nothing observes the stale mode either, because
			// LauncherOnlyActive() derives from the layer.
			if ( !s_bPaletteOpen )
			{
				if ( s_bLauncherOnly )
					CloseShell();

				TraceFrame( '.' );
				return;
			}

			// One top-level window over the whole surface. The launcher has
			// no slab to sit inside, so the surface IS its frame -- which is
			// also what centres it on screen rather than inside a rectangle
			// that is not being drawn.
			ImGui::SetNextWindowPos( ImVec2( 0.0f, 0.0f ) );
			ImGui::SetNextWindowSize( io.DisplaySize );
			ImGui::SetNextWindowFocus();
			ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( 0.0f, 0.0f ) );
			ImGui::PushStyleVar( ImGuiStyleVar_WindowBorderSize, 0.0f );

			const ImGuiWindowFlags launchFlags =
				ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
				ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
				ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings |
				ImGuiWindowFlags_NoBackground;

			if ( ImGui::Begin( "##e2launcher", nullptr, launchFlags ) )
			{
				DrawPalette( { 0.0f, 0.0f, io.DisplaySize.x, io.DisplaySize.y },
				             launcherItems, /* bLauncher = */ true );
			}
			ImGui::End();
			ImGui::PopStyleVar( 2 );

			TraceFrame( 'L' );
			return;
		}

		// D31: past the launcher's early return, so every frame that reaches
		// here is a frame the FULL SHELL draws. The launcher-close trace must
		// never contain one of these -- see cc_overlay_e2_trace.
		TraceFrame( 'S' );

		// D18: E2 implements SPEC §8.2's keyboard IN FULL -- regions, rows,
		// adjustment, the palette, the Inspector, the mode strip. ImGui's own
		// keyboard navigation is a SECOND model over the same keys, and the
		// two visibly fight: Tab moved the shell's region and ImGui's nav
		// cursor independently, leaving a focus rectangle around whichever
		// child window ImGui had picked and the shell's own focus somewhere
		// else. Arrows are worse -- nav would consume the very keys SPEC §8.2
		// gives to "adjust the highlighted entry's value in place".
		//
		// This is the same call D16.3 made about InputText, for the same
		// reason and with the same scope: the legacy overlay keeps its nav
		// (cv_settings_overlay_keyboard_nav still governs it), and only the
		// frames E2 draws turn it off.
		ImGuiIO &ioMutable = ImGui::GetIO();
		ioMutable.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;

		// Item 1: decide dropdown dismissal BEFORE a single row, the rail or
		// the title bar is drawn -- see DismissOpenDropdownOnOutsideClick()
		// for why the ordering is the fix. Uses last frame's anchor/options
		// (s_pDropdownOptions is reset to nullptr for THIS frame a few lines
		// down), which is correct: those are exactly what is on screen right
		// now, when this frame's input is read.
		DismissOpenDropdownOnOutsideClick( rcSlab );

		// Same ordering, for controls::Dropdown()'s own self-contained popup
		// (Profiles v2, 2026-09-06) -- see that function's header comment.
		DismissDropdownOnOutsideClick( Rc( rcSlab ) );

		// D18: hand the just-finished frame's dropdown record to the
		// keyboard, and start a fresh one for the frame about to be drawn.
		// Here, immediately before RunKeyboard(), because this is the one
		// point where the previous frame's record is complete and the next
		// one has not begun.
		s_DropdownRows.swap( s_DropdownRowsBuild );
		s_DropdownRowsBuild.clear();

		// The open dropdown's borrowed options pointer lives for exactly one
		// frame: cleared here, set by the row painter if that row is drawn,
		// read by DrawDropdownList at the end. If the row is gone, the
		// pointer stays null and DrawDropdownList closes the dropdown.
		s_pDropdownOptions = nullptr;

		RunKeyboard();

		// The palette's own keys, and its results, are computed here rather
		// than inside RunKeyboard() because both the key handler and the
		// painter need the SAME ranked list -- building it twice would let
		// the row Enter jumps to differ from the row that was highlighted.
		std::vector<PaletteItem> paletteItems;
		if ( s_bPaletteOpen )
		{
			paletteItems = Build( Reg(), s_sPaletteQuery );
			RunPaletteKeyboard( paletteItems );
		}

		// Dynamic areas resynchronise HERE, at the top of the frame, before
		// anything reads a row out of one. A rebuild frees every Entry the
		// area held, so no Entry pointer may be held across it -- doing it
		// once, first, is what guarantees nothing does. Selection is by id
		// string and survives (Registry.h's Rebuilds()).
		Reg().SyncDynamicAreas();

		// Audio streams are only queried while an AUDIO-group area is on
		// screen (this path runs only with the full Shell open).
		if ( s_sSelectedArea.rfind( "audio.", 0 ) == 0 )
			gamescope::Audio::KeepPolling();

		// The shown-row set of every area is fixed HERE for the rest of this
		// pass: a click that flips a ShownWhen predicate takes effect next frame
		// (Area::EntryCount()).
		Reg().SnapshotShown();

		// An armed destructive action disarms itself. Left armed, it would
		// be one press from deleting a file for as long as the overlay
		// stayed open -- which is exactly the "never delete a config
		// automatically" rule, one step removed.
		if ( !s_sArmedAction.empty() &&
		     ( (float)ImGui::GetTime() - s_flArmedAt > kArmTimeout ||
		       !Reg().FindEntry( s_sArmedAction ) ) )
			s_sArmedAction.clear();

		const Area *pArea = SelectedArea();

		// Publish what is on screen for wlserver's toggle (Shell.h's
		// AreaActive). Doing it every frame is what keeps it true after a rail
		// click, a palette jump, or an area going unavailable under the
		// selection -- SelectedArea() above is the one function that resolves
		// all three.
		s_ulActiveAreaHash.store( AreaHash( pArea ? std::string_view( pArea->Id() ) : std::string_view{} ),
			std::memory_order_release );

		LadderResult ladder = Solve( slab, Host(), pArea ? (int)pArea->EntryCount() : 0,
		                             AreaIsUnsplittable( pArea ),
		                             pArea ? pArea->WantedColumns() : 0 );

		// SPEC §8.4's 160 ms region duration, applied to the ONE region
		// dimension that changes without the surface changing. Note the
		// other prohibition it respects: "regions never move" -- the rail
		// changes width, nothing slides.
		s_flRailAnim = Approach( s_flRailAnim, ladder.flRailBase, tok::kDurRegion, io.DeltaTime );
		// Snap once the remainder is under a physical pixel. An exponential
		// approach never arrives, and a rail that is forever 0.3 base units
		// off its target keeps re-uploading the same vertex buffer and keeps
		// the region boundary on a fractional pixel.
		if ( std::abs( s_flRailAnim - ladder.flRailBase ) < 1.0f / std::max( Scale(), 0.01f ) )
			s_flRailAnim = ladder.flRailBase;
		else
			// Same idiom as the rail accordion's own force_repaint() (see
			// StepRailAccordionAnim() below): with nothing else dirtying the
			// frame, an Approach() that only advances when a frame gets
			// drawn can stall mid-transition until the next input wakes the
			// loop. Keep repainting while short of the snap epsilon above;
			// the snap itself stops the keepalive.
			force_repaint();
		const LadderResult ladderDrawn = [ & ] {
			LadderResult L = ladder;
			L.flRailBase = s_flRailAnim;
			return L;
		}();

		const Regions regions = Regions::For( slab, ladderDrawn );

		// The slab: centred, fixed, unmovable, unresizable, unsaved. Every
		// one of those flags is load-bearing -- together they are what make
		// "no window management" a property of the code rather than a
		// promise in a doc.
		ImGui::SetNextWindowPos( ImVec2( ( io.DisplaySize.x - slab.flWidthPx ) * 0.5f,
		                                 ( io.DisplaySize.y - slab.flHeightPx ) * 0.5f ) );
		ImGui::SetNextWindowSize( ImVec2( slab.flWidthPx, slab.flHeightPx ) );
		ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( 0.0f, 0.0f ) );
		ImGui::PushStyleVar( ImGuiStyleVar_WindowBorderSize, Hairline() );
		// overlay.window_opacity (requests-2026-09-06.md item 2): this is
		// the slab's own background, which the sheet draws directly onto
		// (it fills no background of its own) -- so setting it here is what
		// makes both "slab background" and "sheet fill" respect the slider
		// with one edit. WithAlpha(), not Dim(): the slider sets the FINAL
		// drawn alpha, so 1.0 means fully opaque (the theme colour, no
		// residual blend, game never shows through) -- Dim() would have
		// scaled Role::Surface's own baked-in 88%-alpha literal instead, so
		// 1.0 still rendered translucent (requests-2026-09-07 item 9; fixed
		// alongside the same bug in the Inspector fill above). Neither
		// function ever touches RGB or the text drawn on top.
		ImGui::PushStyleColor( ImGuiCol_WindowBg,
			WithAlpha( Col( Role::Surface ), gamescope::palette::WindowOpacity() ) );
		ImGui::PushStyleColor( ImGuiCol_Border, Accent( 0.42f ) );

		const ImGuiWindowFlags flags =
			ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
			ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
			ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings |
			ImGuiWindowFlags_NoBringToFrontOnFocus;

		if ( ImGui::Begin( "##e2slab", nullptr, flags ) )
		{
			// Everything below works in SCREEN space, offset by the slab's
			// own origin. Layout.h computes rects relative to the slab, so
			// this is the single translation between the two -- there is no
			// second place a coordinate system is chosen.
			const ImVec2 origin = ImGui::GetWindowPos();
			const auto Off = [ & ]( const Rect &r ) {
				return Rect{ r.x0 + origin.x, r.y0 + origin.y, r.x1 + origin.x, r.y1 + origin.y };
			};

			DrawSlabBar( Off( regions.rcSlabBar ) );
			DrawRail( Off( regions.rcRail ), ladder.RailIsIcons() );

			DrawSheetHead( Off( regions.rcSheetHead ), pArea,
			               ladderDrawn.eHost == InspectorHost::Hidden );

			// D17. A drawer overlays the sheet instead of taking width from
			// it, so at 2.0x it covered the sheet's entire control column. The
			// regions stay exactly as the ladder computed them -- the drawer
			// still floats, still costs no relayout -- and the sheet's LANE is
			// what gives way. Both rects are slab-space here, so the
			// difference needs no Off().
			const float flDrawerOverlapPx =
				ladderDrawn.eHost == InspectorHost::Drawer
					? std::max( 0.0f, regions.rcSheetBody.x1 - regions.rcInspector.x0 )
					: 0.0f;
			// D18: the explain page REPLACES the sheet body for as long as it
			// is open (SPEC §6.3), which is why it is a swap here rather than
			// an overlay: "replacing the sheet content" is what the spec
			// says, and an overlay would leave the rows underneath reachable
			// by pointer while the keyboard was somewhere else.
			if ( s_bExplainPage && SelectedEntry() )
				DrawExplainPage( Off( regions.rcSheetBody ), *SelectedEntry() );
			else
				DrawSheetBody( Off( regions.rcSheetBody ), pArea, flDrawerOverlapPx,
				               ladderDrawn.nColumns );
			DrawSheetFoot( Off( regions.rcSheetFoot ) );

			// The rail/sheet boundary is DrawRail()'s own right-edge line
			// (drawn from the same live, possibly-animated rc it was
			// called with above) -- a second line here at rcSheet.x0, which
			// Layout.cpp sets equal to rcRail.x1, painted directly against
			// it and doubled the rule's apparent width (issue #96).

			if ( ladderDrawn.eHost == InspectorHost::Hidden )
			{
				DrawSpine( Off( regions.rcSpine ) );
			}
			else
			{
				Regions screen = regions;
				screen.rcInspector     = Off( regions.rcInspector );
				screen.rcModeStrip     = Off( regions.rcModeStrip );
				screen.rcInspectorBody = Off( regions.rcInspectorBody );
				DrawInspector( screen, ladderDrawn );
			}
		}
		ImGui::End();

		ImGui::PopStyleColor( 2 );
		ImGui::PopStyleVar( 2 );

		// D18: the open dropdown's list, above the slab and below the
		// palette. Same sibling-window reason as the palette below, plus the
		// popup-focus one -- see DrawDropdownList. Same rcSlab
		// DismissOpenDropdownOnOutsideClick() used earlier this frame.
		DrawDropdownList( rcSlab );

		// controls::Dropdown()'s own self-contained popup (Profiles v2,
		// 2026-09-06) -- same slot, same reasoning, its own state.
		DrawDropdownPopup( Rc( rcSlab ) );

		// A Profiles-style modal (Controls.h's ui::Modal), above the slab
		// and its dropdown, below the palette -- the same ordering
		// DrawPalette() below is placed for, and for the same reason: a
		// sibling window opened later paints over both the slab and
		// whatever child windows it has open, regardless of what draws
		// into which window's own list first. `Rect` -> `ImRect`: Layout.h
		// deliberately stays ImGui-free (see its own comment), so this is
		// the one place the two coordinate types meet.
		DrawModal( ImRect( ImVec2( rcSlab.x0, rcSlab.y0 ), ImVec2( rcSlab.x1, rcSlab.y1 ) ) );

		// The palette gets its OWN top-level window, opened after the slab's
		// has closed.
		//
		// WHY NOT SIMPLY DRAW IT LAST INSIDE THE SLAB. The sheet's rows and
		// the Inspector's body are ImGui CHILD windows (`##sheetrows`,
		// `##inspbody`), and a child's draw list is emitted after its
		// parent's regardless of the order the two were filled in. Drawing
		// the palette into the slab's own list therefore put it UNDERNEATH
		// the very rows it is meant to cover -- the segmented controls and
		// switches painted straight through it. A sibling window ordered
		// after the slab is above both the parent and its children, which is
		// the only arrangement that holds no matter what the sheet does with
		// child windows later.
		//
		// The palette is the one surface in the shell allowed to cover
		// another: it is transient, keyboard-only, and dismisses on Esc.
		// SPEC §8.4's "regions never move" is about regions, not about a
		// modal index.
		if ( s_bPaletteOpen )
		{
			ImGui::SetNextWindowPos( ImVec2( ( io.DisplaySize.x - slab.flWidthPx ) * 0.5f,
			                                 ( io.DisplaySize.y - slab.flHeightPx ) * 0.5f ) );
			ImGui::SetNextWindowSize( ImVec2( slab.flWidthPx, slab.flHeightPx ) );
			ImGui::SetNextWindowFocus();
			ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( 0.0f, 0.0f ) );
			ImGui::PushStyleVar( ImGuiStyleVar_WindowBorderSize, 0.0f );

			// Deliberately NOT `flags | NoBackground`: the slab carries
			// ImGuiWindowFlags_NoBringToFrontOnFocus, which pins a window to
			// the BACK of the draw order and made SetNextWindowFocus() above
			// a no-op -- the palette rendered behind the sheet it is supposed
			// to cover. The palette is the one window here that must come
			// forward, so it is the one window that does not carry that flag.
			const ImGuiWindowFlags palFlags =
				ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
				ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
				ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings |
				ImGuiWindowFlags_NoBackground;
			if ( ImGui::Begin( "##e2palette", nullptr, palFlags ) )
			{
				const ImVec2 origin = ImGui::GetWindowPos();
				const Rect rcBody = {
					regions.rcBody.x0 + origin.x, regions.rcBody.y0 + origin.y,
					regions.rcBody.x1 + origin.x, regions.rcBody.y1 + origin.y };
				DrawPalette( rcBody, paletteItems, /* bLauncher = */ false );
			}
			ImGui::End();
			ImGui::PopStyleVar( 2 );
		}
		overlay::Pictures_DrawTestSheet();
	}
}
