// Issue #39 LOG panel -- see PanelLog.h. The two legacy tabs became one
// merged, filtered view; all that survives of them here is the pair of
// generation-gated snapshots BuildLines() reads.
#include "PanelLog.h"

#include "LogCapture.h"
#include "Palette.h"
#include "LogSelection.h"
#include "LogStore.h"
#include "UI/Controls.h"
#include "UI/ShellState.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "imgui.h"

namespace gamescope
{
	static LogStore s_Store;

	// A generation compare per stream unless something came. A steady stream is taken in thirty times a
	// second, and the glide of the list hides the steps.
	static void Refresh()
	{
		using Clock = std::chrono::steady_clock;
		static Clock::time_point s_At{};
		LogCapture::WakeOnNextLine();   // before the compare: over a still game nothing else asks for a frame
		const uint64_t ul0 = s_Store.Generation( LogStore::kGamescope ), ul1 = s_Store.Generation( LogStore::kGame );
		const bool b0 = ul0 != LogCapture::GetGamescopeLogGeneration(), b1 = ul1 != LogCapture::GetGameLogGeneration();
		if ( !b0 && !b1 )
			return;
		if ( Clock::now() - s_At < std::chrono::milliseconds( 33 ) )
			return ui::kit::NoteMoving();   // the next frame has them
		s_At = Clock::now();
		if ( b0 )
			s_Store.Take( LogStore::kGamescope, LogCapture::GetGamescopeLog( ul0 ) );
		if ( b1 )
			s_Store.Take( LogStore::kGame, LogCapture::GetGameLog( ul1 ) );
	}

	// =====================================================================
	//  The Log AREA (E2, P3 part C)
	// =====================================================================
	// The two tabs became the two members of `log.sources`. That is not a
	// cosmetic move: a tab bar says "look at one of these", and what a
	// reader of a log actually wants is "show me these two interleaved,
	// hide that one" -- which is a SET, and D7's rule for a chip bank is
	// exactly "one setting whose value is a set". The severity bank is the
	// same shape and was not expressible as a tab at all.
	//
	// NONE OF THIS FILTER STATE IS PERSISTED, deliberately. It is a view of
	// a session's own ring buffer, so there is no config key for it and
	// none was added -- a filter that survived a restart would hide lines
	// from a later session for a reason nobody remembers setting.
	namespace
	{
		LogFilter s_Filter;
		bool s_bAutoScroll = true;

		const std::vector<ui::ContentLine> &Lines( uint64_t *pulVersion = nullptr )
		{
			Refresh();
			return s_Store.Lines( s_Filter, pulVersion );
		}
	}

	void PanelLog_RegisterArea( ui::Registry &reg )
	{
		ui::Area &a = reg.Add( "system.log", "Log", ui::Section::System );
		a.Picture( ui::PictureKind::Live, true );

		a.Keywords( "log output stdout stderr console messages errors warnings" );
		a.Summary( []
		{
			Refresh();
			const size_t nErrors   = s_Store.Count( LogStore::kGamescope, LOG_ERROR ) + s_Store.Count( LogStore::kGame, LOG_ERROR );
			const size_t nWarnings = s_Store.Count( LogStore::kGamescope, LOG_WARNING ) + s_Store.Count( LogStore::kGame, LOG_WARNING );
			if ( !nErrors && !nWarnings )
				return std::string( "Nothing unusual in this session" );
			auto Count = []( size_t n, const char *psz ) { return std::to_string( n ) + " " + psz + ( n == 1 ? "" : "s" ); };
			return !nErrors ? Count( nWarnings, "warning" ) : !nWarnings ? Count( nErrors, "error" )
				: Count( nErrors, "error" ) + ", " + Count( nWarnings, "warning" );
		} );

		// ---- Filter ------------------------------------------------------
		a.Group( "Filter" );

		static constexpr ui::Option kSources[] = {
			{ 0, "gamescope" }, { 1, "game" },
		};
		a.Bank( "log.sources", "Sources",
			ui::AnyBind::Of<int>(
				[]{ return (int)s_Filter.nSources; },
				[]( int n ) { s_Filter.nSources = (uint32_t)n; } ),
			kSources, IM_ARRAYSIZE( kSources ) )
			.Short( "Which programs the list shows." )
			.Help( "Which captured streams the view shows. One setting whose value is a set -- "
			       "not two switches, because it is one decision about what you are reading." )
			.Default( 0b11 )
			.Keywords( "source subsystem filter gamescope game stream" );

		static constexpr ui::Option kSeverities[] = {
			{ 0, "error", nullptr, 3 }, { 1, "warn", nullptr, 2 }, { 2, "info", nullptr, 0 }, { 3, "debug", nullptr, 1 },
		};
		a.Bank( "log.severity", "Severity",
			ui::AnyBind::Of<int>(
				[]{ return (int)s_Filter.nSeverity; },
				[]( int n ) { s_Filter.nSeverity = (uint32_t)n; } ),
			kSeverities, IM_ARRAYSIZE( kSeverities ) )
			.Short( "Which kinds of lines the list shows. Hidden ones are kept." )
			.Help( "Which severities stay in view. Hidden lines are still captured, so "
			       "widening this brings them straight back." )
			.Default( 0b1111 )
			.Keywords( "severity error warning info debug level filter" );

		a.Text( "log.filter", "Text filter",
			ui::AnyBind::Of<std::string>(
				[]{ return s_Filter.sText; },
				[]( std::string s ) { s_Filter.sText = std::move( s ); } ) )
			.Help( "Keeps only lines containing this text." )
			.Default( std::string() )
			.Keywords( "filter search substring grep text find" );

		a.Switch( "log.autoscroll", "Auto-scroll",
			ui::AnyBind::Of<bool>(
				[]{ return s_bAutoScroll; },
				[]( bool b ) { s_bAutoScroll = b; } ) )
			.Short( "Keeps the newest line in view. Scrolling up pauses it." )
			.Help( "Keeps the newest line in view as the buffer grows. Scrolling up pauses it "
			       "either way; this is the master switch." )
			.Default( true )
			.Keywords( "autoscroll follow tail newest" );

		// ---- Diagnostics -------------------------------------------------
		a.Group( "Diagnostics" );

		a.Facts( "log.buffer", "Buffer",
			[]
			{
				const size_t nTotal = s_Store.Held( LogStore::kGamescope ) + s_Store.Held( LogStore::kGame );
				const size_t nErrors = s_Store.Count( LogStore::kGamescope, LOG_ERROR );
				char sz[ 64 ];
				std::snprintf( sz, sizeof( sz ), "%zu lines  ·  %zu error%s",
					nTotal, nErrors, nErrors == 1 ? "" : "s" );
				return std::string( sz );
			} )
			.Help( "What the capture rings currently hold." )
			.Keywords( "buffer capacity lines errors capture ring" )
			.Live( "gamescope", []
			{
				char sz[ 32 ];
				std::snprintf( sz, sizeof( sz ), "%zu lines", s_Store.Held( LogStore::kGamescope ) );
				return ui::Fact{ "gamescope", sz };
			} )
			.Live( "game", []
			{
				char sz[ 48 ];
				if ( !LogCapture::IsGameCaptureActive() )
					std::snprintf( sz, sizeof( sz ), "not capturing" );
				else
					std::snprintf( sz, sizeof( sz ), "%zu lines", s_Store.Held( LogStore::kGame ) );
				return ui::Fact{ "game", sz };
			} )
			.Live( "shown", []
			{
				char sz[ 32 ];
				std::snprintf( sz, sizeof( sz ), "%zu", Lines().size() );
				return ui::Fact{ "shown", sz };
			} );

		// ---- Copy (issue #81, now fixed) --------------------------------
		// This row used to ship DISABLED with a reason: the old
		// implementation called ImGui::SetClipboardText(), which -- with no
		// io.SetClipboardTextFn wired for the overlay's context -- wrote to
		// an internal buffer nothing outside this process could read.
		//
		// The fix is not an ImGui clipboard handler. gamescope *is* the
		// compositor, so it goes to the compositor's own clipboard:
		// gamescope_post_selection() broadcasts the text to every Xwayland
		// server, to gamescope's native Wayland clients, and (when nested)
		// to the host session's clipboard. See
		// superdoc/features/clipboard-sync.md.
		a.Action( "log.copy", "Copy all lines", "Copy all", []
			{
				ui::controls::ClipboardWrite( LogCopyText( Lines() ) );
				ui::shell::LogCopied( Lines().size() );
			} )
			.Short( "Copies every line the filters show." )
			.Help( "Copies every line the filters show as plain text to the clipboard, with its time and "
			       "level, where it can be pasted into a game, into another Gamescope-Ritz window, or -- "
			       "when Gamescope-Ritz is running nested -- into any application on the host session. "
			       "To copy only some of them, select them in the list and press Ctrl+C." )
			.Keywords( "copy clipboard export text" );

		// ---- the captured text itself ------------------------------------
		a.Content( ui::Area::LiveContent{
			.fnLines   = []() -> const std::vector<ui::ContentLine> & { return Lines(); },
			.fnVersion = []{ uint64_t ul; Lines( &ul ); return ul; },
			.fnHas     = []( uint64_t ul ) { return s_Store.Has( ul ); } } );
		a.FollowsTail( []{ return s_bAutoScroll; } );

		// THE SHEET IS THE LOG. Everything declared above configures the VIEW
		// -- which sources, which severities, which substring, whether to
		// follow the tail, and what the capture rings hold -- and none of it
		// is the thing you opened this screen to read. Stacked above the body
		// as ordinary sheet rows they took ~360px before the first line of
		// text (the six-row toolbar the conformance audit flagged as the Log
		// having become "a different design"). In the Inspector they keep
		// every property of a row -- grammar, help, reset, palette entry --
		// and give the whole sheet back to the content.
		a.RowsInInspector();
	}
}
