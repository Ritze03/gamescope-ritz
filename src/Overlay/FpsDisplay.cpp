// M4 FPS display -- see FpsDisplay.h and superdoc/planning/SPEC.md's
// "Per-feature sections -> 3. FPS display" for the design this follows.
//
// Render shape deliberately mirrors SettingsOverlay.cpp (own offscreen
// Vulkan texture on the general queue, own timeline semaphore for
// cross-queue sync with the compute-queue composite/screenshot paths, own
// Layer_t pushed into paint_all()'s frame) -- see that file's header
// comment for why that shape is correct here too. The one structural
// difference that matters: this owns a fully separate Dear ImGui *context*
// from SettingsOverlay's, not just separate textures/state. Two reasons:
//   1. Lifetime -- this must keep rendering every frame regardless of the
//      settings panel's own open/closed state (the subtlety this milestone
//      is explicitly about getting right), so it cannot share a NewFrame()/
//      Render() bracket gated on cv_settings_overlay_visible.
//   2. Isolation from concurrent work -- SettingsOverlay.cpp is being
//      actively extended by other in-flight milestones; not touching its
//      internals (and not being touched by them) is much safer with a
//      second, independent context than by threading a second draw pass
//      through its existing one.
// ImGui's "current context" is process-global, and SettingsOverlay.cpp's
// own EnsureImguiInit()/NewFrame()/Render() calls never explicitly save or
// restore it (reasonable in isolation -- M1 had no reason to expect a
// second context to ever exist). So FpsDisplay_AddLayer() is the side
// responsible for coexisting safely: it always explicitly
// ImGui::SetCurrentContext()s to its own context on entry and restores
// whatever was current beforehand on every exit path, so control always
// returns to paint_all() with the context unchanged from how it found it --
// correct regardless of whether SettingsOverlay's or this file's AddLayer
// runs first in a given frame. FpsDisplay_DrawSettingsPanel() is the
// opposite: it must *not* touch the current context at all, since it's
// meant to be called from inside SettingsOverlay's own NewFrame()/Render()
// bracket and draw its widgets into that context.

#include "FpsDisplay.h"
#include "SettingsOverlay.h"
#include "HudPixelFont.h"
#include "HudLayout.h"
#include "HudStyles.h"
#include "HudPreview.h"
#include "UI/Colors.h"
#include "UI/Tokens.h"
#include "OverlayRotation.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>

#include "rendervulkan.hpp"
#include "steamcompmgr.hpp"
#include "main.hpp"
#include "log.hpp"
#include "convar.h"
#include "Config/ConfigManager.h"
#include "Config/AppId.h"
#include "Fonts.h"
#include "Palette.h"
#include "UI/Kit.h"
#include "UI/Registry.h"
#include "Crosshair.h"
#include "LoadedEvent.h"
#include "FgStats.h"
#include "TrueSens.h"
#include "FrameGen/FrameGenHost.h"

#include "imgui.h"
#include "backends/imgui_impl_vulkan.h"

// Set in commit.cpp's commit_t::Signal(), the same computation that feeds
// mangoapp's app_frametime_ns field (DECISIONS.md #16/#17) -- read directly
// here rather than through mangoapp's own shared mangoapp_msg_v1 struct,
// which two independent writers race on (see commit.cpp's comment at the
// write site for why that struct isn't safe to read from here).
extern std::atomic<uint64_t> g_ulLastAppFrametimeNs;
// Also commit.cpp, same gate: a running count of focused-window commits.
// This is the frame-rate SOURCE since 2026-09-05; the frametime above only
// feeds the lag-spike detector now. See UpdateAndGetDisplayFps().
extern std::atomic<uint64_t> g_ulAppCommitCount;

namespace gamescope
{
	static LogScope s_FpsLog( "fps_display" );

	// -------------------------------------------------------------------
	// Config: loaded lazily once, cached locally, written back on edit.
	// -------------------------------------------------------------------

	static bool s_bConfigLoaded = false;
	static uint64_t s_ulLoadedGeneration = 0;
	static config::Settings s_Settings;

	// -------------------------------------------------------------------
	// Keeping the HUD's own readout fresh while the game client is idle.
	//
	// Same root cause and same remedy as SettingsOverlay.cpp's RequestRepaint()
	// (see that file's comment for the full "gamescope does not free-run"
	// background): paint_all() only runs when something marks the frame
	// dirty, and until this fix nothing in this file ever did, so
	// FpsDisplay_AddLayer() -- and everything above that only updates from
	// inside it -- stalled the instant the game client stopped producing
	// frames of its own.
	//
	// A single number still needs a periodic nudge: without one, a game that
	// stops committing frames (paused, alt-tabbed) leaves the last FPS value
	// frozen on screen instead of decaying/refreshing. 500ms matches this
	// file's own history of picking a cheap, unhurried cadence for exactly
	// this kind of keepalive.
	//
	// A FIRST ATTEMPT hung this off FpsDisplay_AddLayer itself -- call
	// force_repaint() from in there, gated to at most once per 500ms, the
	// same shape as a periodic interval check. Measured (headless, idle
	// client, HUD on): it produced exactly one extra frame and then went
	// silent forever. The reason is structural, not a bug in the gate:
	// force_repaint() only reaches the NEXT vblank -- steamcompmgr re-arms
	// its vblank timer on every tick regardless of demand
	// (steamcompmgr.cpp, ~16ms later at a 60Hz default), so the flag it sets
	// is consumed almost immediately, not held for 500ms. FpsDisplay_AddLayer
	// only runs from inside that one resulting paint, sees its own last
	// request was <500ms ago, correctly does NOT re-arm yet (that's the
	// no-busy-loop guarantee working as intended) -- and then nothing is
	// left to wake the loop up again at the 500ms mark, because the only
	// thing that ever calls this function is a paint that already happened.
	// A once-per-500ms gate evaluated only from inside the paint path can
	// throttle repaint REQUESTS; it cannot manufacture a request that fires
	// on a clock nothing is driving.
	//
	// So the actual 500ms clock has to live outside paint_all() entirely:
	// a small dedicated thread, sleeping in fixed steps and calling
	// force_repaint() only while the HUD is enabled. Started lazily, once,
	// from EnsureConfigLoaded() (see that function), which runs
	// unconditionally the first time ANYTHING touches this feature's
	// config -- a paint, opening the settings panel, the toggle command --
	// so it comes up even if a game client has never rendered a single
	// frame this session.
	//
	// s_bHudEnabledForTimer mirrors "does this file's layer have anything
	// to draw" -- the FPS readout's own `enabled` OR the crosshair's
	// (Overlay/Crosshair.cpp draws into this same layer, see
	// FpsDisplay_AddLayer) -- for this thread to read without touching
	// s_Settings itself (which, like the rest of this file's config state,
	// is only ever safely read/written from the render-thread call sites).
	// Recomputed by UpdateTimerFlag() at every place either half's enabled
	// state can change: EnsureConfigLoaded's own reload (which every paint
	// and every setter goes through), cc_toggle_fps_display, and the
	// `hud.enabled` registry switch. The crosshair's master switch calls
	// force_repaint(), and the paint that follows re-derives the flag.
	//
	// A static crosshair needs no keepalive of its own -- it is simply
	// re-composited with whatever frame is on screen -- but counting it
	// here is what keeps this layer's "nothing enabled -> no layer" logic
	// and the timer's "nothing enabled -> no repaints" logic reading the
	// same predicate, so they cannot disagree.
	static std::atomic<bool> s_bHudEnabledForTimer{ false };

	// Read by the repaint-timer thread: true while Smoothing's 300 ms glide
	// is mid-move AND Smoothing is the selected mode, so the thread asks
	// for a repaint every tick only when there is movement to carry. Set
	// and cleared by UpdateAndGetDisplayFps(), i.e. by the paints the
	// thread itself provokes -- the paint that sees the glide reach its
	// target clears it. If the HUD is switched off mid-glide the flag can
	// stay stale, which is harmless: the thread also checks
	// s_bHudEnabledForTimer, and the next paint after re-enabling
	// recomputes it.
	static std::atomic<bool> s_bGliding{ false };

	// The newest wanted HUD picture is not on screen yet (it is drawn off the paint's path,
	// OverlayRotation.h): the timer thread asks for a paint if the game is not delivering one.
	static std::atomic<bool> s_bPictureWaiting{ false };

	// A True Sens recording was running at the last FpsDisplay_AddLayer() pass: keeps the timer's
	// 500 ms repaints going, so the hint's end reaches the screen even on an idle client.
	static std::atomic<bool> s_bTrueSensForTimer{ false };

	bool FpsDisplay_ReadoutEnabled() { return s_Settings.fps_display.enabled; }

	static void UpdateTimerFlag()
	{
		s_bHudEnabledForTimer.store( s_Settings.fps_display.enabled || Crosshair_IsEnabled(), std::memory_order_relaxed );
	}

	static void EnsureRepaintTimerThread()
	{
		static std::atomic<bool> s_bStarted{ false };
		if ( s_bStarted.exchange( true ) )
			return;

		std::thread( []
		{
			// 2026-09-05: adaptive. Wakes every ~16 ms (one 60 Hz frame) but
			// only REQUESTS a repaint every 500 ms -- unless Smoothing's
			// glide is moving (s_bGliding), in which case every wake
			// requests one, so the 300 ms movement gets ~18 frames instead
			// of the one a 500 ms cadence would give it. The 16 ms wake is
			// an atomic load and a clock read; the thing worth rationing is
			// force_repaint() itself, which costs a full composite.
			//
			// 2026-12-15 (#109): requests ONLY while the game is not
			// delivering frames (fpsmath::TimerShouldRepaint). While it is,
			// each game frame repaints the HUD, so the number and the glide
			// advance with those; a forced repaint on top is an extra
			// scanout, which under VRR made the monitor burst to a high
			// refresh rate every second. For an idle client the glide still
			// cannot be driven from paint_all() alone, so the clock stays
			// here, off-thread.
			uint64_t ulLastKeepaliveNs = 0;
			uint64_t ulLastCommitCount = g_ulAppCommitCount.load( std::memory_order_relaxed );
			uint64_t ulLastCommitChangeNs = 0;
			for ( ;; )
			{
				std::this_thread::sleep_for( std::chrono::milliseconds( 16 ) );
				const uint64_t ulNow = get_time_in_nanos();
				const uint64_t ulCount = g_ulAppCommitCount.load( std::memory_order_relaxed );
				if ( ulCount != ulLastCommitCount )
				{
					ulLastCommitCount = ulCount;
					ulLastCommitChangeNs = ulNow;
				}
				const bool bWaiting = s_bPictureWaiting.load( std::memory_order_relaxed );
				if ( !bWaiting && !s_bHudEnabledForTimer.load( std::memory_order_relaxed ) && !s_bTrueSensForTimer.load( std::memory_order_relaxed ) )
					continue;
				if ( fpsmath::TimerShouldRepaint( bWaiting || s_bGliding.load( std::memory_order_relaxed ), ulNow - ulLastCommitChangeNs, ulNow - ulLastKeepaliveNs ) )
				{
					ulLastKeepaliveNs = ulNow;
					force_repaint();
				}
			}
		} ).detach();
	}

	// M7: reloads whenever PanelConfig.cpp bumps config::ConfigGeneration()
	// (profile applied, override toggled, another game's config copied in),
	// not just on this file's very first draw -- s_Settings.fps_display is
	// read directly every frame in DrawReadout()/FpsDisplay_AddLayer(), so a
	// plain reload is all a mid-session change needs here (unlike
	// PanelDisplay.cpp/PanelShaders.cpp, nothing else caches a "live" copy
	// of these fields to push).
	static void EnsureConfigLoaded()
	{
		// See s_bHudEnabledForTimer's own comment: this is the one call site
		// guaranteed to run the first time anything touches this feature,
		// independent of whether a game client has ever painted a frame.
		EnsureRepaintTimerThread();

		const uint64_t ulGeneration = config::ConfigGeneration();
		if ( s_bConfigLoaded && ulGeneration == s_ulLoadedGeneration )
			return;
		s_Settings = config::ResolvedSettings();
		s_ulLoadedGeneration = ulGeneration;
		s_bConfigLoaded = true;
		UpdateTimerFlag();
	}

	// M7: routes through config::IsSessionOverrideActive() instead of
	// always writing global.json -- superseded M4's original "always
	// global.json" simplification.
	static void PersistSettings()
	{
		config::EnqueueRoutedWrite( s_Settings );
	}

	// Debug/test-only override (2026-09-06, cc_fps_display_force below):
	// when >= 0, DrawReadout() shows exactly this integer instead of
	// UpdateAndGetDisplayFps()'s live reading, bypassing smoothing/immediate
	// windowing entirely -- so a screenshot-based regression test can pin an
	// exact digit count (e.g. 60/144/1000) without waiting on real frame
	// timing. -1 is "not forced", the default.
	static int s_nForcedFps = -1;

	// Console/gamescopectl affordance for testing without input capture
	// into the settings panel's own checkbox (that widget isn't clickable
	// until Milestone 2 lands) -- same shape as SettingsOverlay.cpp's
	// cc_toggle_settings_overlay.
	static ConCommand cc_toggle_fps_display(
		"toggle_fps_display", "Toggle the M4 FPS display readout on/off.",
		[]( std::span<std::string_view> args )
		{
			EnsureConfigLoaded();
			s_Settings.fps_display.enabled = !s_Settings.fps_display.enabled;
			PersistSettings();
			UpdateTimerFlag();

			// Same reasoning as SettingsOverlay.cpp's visibility ConVar
			// callback: the master toggle itself is a state change without a
			// game frame. The background repaint-timer thread (see
			// EnsureRepaintTimerThread) would eventually pick up the new
			// s_bHudEnabledForTimer value on its own within one 500ms tick,
			// but this makes the very first frame -- on OR off -- show up
			// immediately rather than after up to half a second of nothing.
			// force_repaint(), not hasRepaint, for the same reason as
			// everywhere else in this file: this runs outside paint_all()
			// entirely (a console/gamescopectl command callback), so only
			// g_bForceRepaint's top-of-loop consumption (and its nudge)
			// reliably reaches a possibly-idle main loop.
			force_repaint();
		} );

	// Debug/test affordance (2026-09-06): forces the HUD's displayed reading
	// to an exact integer, bypassing UpdateAndGetDisplayFps()'s smoothing/
	// immediate windowing entirely -- written for a regression test of the
	// anchor-edge alignment fix, which needs specific, repeatable digit
	// counts (60/144/1000) rather than whatever the real commit rate happens
	// to be. "-1" (or no argument) releases the override and returns to the
	// live reading. Same gamescope::ConCommand shape as wlserver.cpp's
	// wlserver_debug_mouse_button; through gamescopectl the argument must be
	// ONE quoted argument: gamescopectl fps_display_force "144".
	static ConCommand cc_fps_display_force(
		"fps_display_force", "Force the FPS HUD's displayed reading to an exact integer for "
		"testing, bypassing smoothing: fps_display_force \"<n>\". \"-1\" (or no argument) "
		"releases the override and returns to the live reading.",
		[]( std::span<std::string_view> args )
		{
			if ( args.size() < 2 )
			{
				s_nForcedFps = -1;
				force_repaint();
				return;
			}

			const std::optional<int> onValue = Parse<int>( args[1] );
			if ( !onValue )
			{
				s_FpsLog.errorf( "fps_display_force: bad value \"%.*s\"; usage: fps_display_force "
				                  "\"<n>\" (\"-1\" or no argument releases the override)",
				                  (int)args[1].size(), args[1].data() );
				return;
			}

			s_nForcedFps = *onValue;
			force_repaint();
		} );

	// -------------------------------------------------------------------
	// The number itself (2026-09-05 rewrite): COUNT commits, don't time them.
	//
	// commit.cpp's commit_t::Signal() bumps g_ulAppCommitCount once per
	// focused-window commit. Both update modes read that counter at paint
	// time and compute delta-count / delta-wall-time over a window of their
	// own -- fpsmath (FpsDisplay.h) holds the constants and the pure
	// arithmetic, so tests/test_fps_counter.cpp can pin them down.
	//
	// Why counting replaced the per-commit frametime (g_ulLastAppFrametimeNs)
	// as the rate source: steamcompmgr drains every finished commit in one
	// loop, and when two or more are drained together (the external layer presenting a
	// real frame and a generated one back to back guarantees it) the last
	// Signal() of the batch measures ~0 ms -- clamped to 0.1 ms, that is
	// 10 000 fps -- and this file, reading at most one sample per paint,
	// only ever saw that last write. Every mode then sat on the old 999
	// clamp. A count is immune: two commits in a batch are two commits,
	// whenever they arrived. The frametime is kept below for the lag-spike
	// detector only.
	// -------------------------------------------------------------------

	// Smoothing: a 1-second tumbling window. When it rolls over, the shown
	// value glides from what is on screen to the new rate over 300 ms
	// (smoothstep -- DrawReadout()'s lround() then walks the digits through
	// every intermediate integer) and holds for the remaining 700 ms. Until
	// the first window completes it shows the Immediate value, so the first
	// second is a real reading rather than a made-up 60.
	//
	// 2026-10-04: all of this state lives in a RateWindows so two independent
	// copies can run -- the game's (commit counter) and the pacer's
	// (presentedFps, see below). "FPS shown" = Both draws both numbers, and
	// each must keep its own smoothing: the game number must not restart when
	// generation starts or stops, and neither does the pacer's.
	struct RateWindows
	{
		uint64_t ulSmoothingStartNs = 0;
		uint64_t ulSmoothingStartCount = 0;
		bool     bSeeded = false;
		float    flShownFrom = 0.0f;
		float    flShownTo = 0.0f;
		uint64_t ulGlideStartNs = 0;

		// Immediate: the count over the last ~100 ms, republished each time
		// that window rolls over. Jittery by design -- that is what the mode
		// promises ("the very latest reading, jitter and all").
		uint64_t ulImmediateStartNs = 0;
		uint64_t ulImmediateStartCount = 0;
		float    flImmediateFps = 0.0f;

		// A rate source (presentedFps) is already a rate (published about
		// every 250 ms), so it has no count to diff: each window averages the
		// samples taken per call instead. bRateSource remembers which source
		// the windows were filled from, so a switch restarts both windows
		// instead of mixing a commit delta with a rate. (Each RateWindows now
		// keeps one source for life, so this only fires on the very first call.)
		bool   bRateSource = false;
		double dImmediateSum = 0.0;
		int    nImmediateN = 0;
		double dSmoothingSum = 0.0;
		int    nSmoothingN = 0;
		bool   bGliding = false;

		float Step( uint64_t ulNowNanos, uint64_t ulCount, bool bRate, float flRate, bool bImmediateMode )
		{
			if ( bRate != bRateSource )
			{
				bRateSource = bRate;
				ulImmediateStartNs = 0;
				ulSmoothingStartNs = 0;
				dImmediateSum = dSmoothingSum = 0.0;
				nImmediateN = nSmoothingN = 0;
			}
			if ( bRate )
			{
				dImmediateSum += flRate;
				nImmediateN++;
				dSmoothingSum += flRate;
				nSmoothingN++;
			}

			// ---- Immediate: ~100 ms tumbling window -----------------------
			if ( ulImmediateStartNs == 0 )
			{
				ulImmediateStartNs = ulNowNanos;
				ulImmediateStartCount = ulCount;
			}
			else if ( ulNowNanos - ulImmediateStartNs >= fpsmath::kImmediateWindowNs )
			{
				flImmediateFps = bRate
					? (float)( dImmediateSum / std::max( nImmediateN, 1 ) )
					: fpsmath::RateFromCounts( ulCount - ulImmediateStartCount, ulNowNanos - ulImmediateStartNs );
				ulImmediateStartNs = ulNowNanos;
				ulImmediateStartCount = ulCount;
				dImmediateSum = 0.0;
				nImmediateN = 0;
			}

			// ---- Smoothing: 1 s window -> 300 ms glide -> 700 ms hold ------
			if ( ulSmoothingStartNs == 0 )
			{
				ulSmoothingStartNs = ulNowNanos;
				ulSmoothingStartCount = ulCount;
			}
			else if ( ulNowNanos - ulSmoothingStartNs >= fpsmath::kSmoothingWindowNs )
			{
				const float flTarget = bRate
					? (float)( dSmoothingSum / std::max( nSmoothingN, 1 ) )
					: fpsmath::RateFromCounts( ulCount - ulSmoothingStartCount, ulNowNanos - ulSmoothingStartNs );
				dSmoothingSum = 0.0;
				nSmoothingN = 0;
				// Glide from whatever is on screen right now. A glide can't
				// still be in flight here (300 < 1000), so this is the held
				// value; the first window ever just snaps to its target.
				flShownFrom = bSeeded
					? fpsmath::GlideValue( flShownFrom, flShownTo, ulNowNanos - ulGlideStartNs )
					: flTarget;
				flShownTo = flTarget;
				ulGlideStartNs = ulNowNanos;
				bSeeded = true;
				ulSmoothingStartNs = ulNowNanos;
				ulSmoothingStartCount = ulCount;
			}

			if ( bImmediateMode || !bSeeded )
			{
				bGliding = false;
				return flImmediateFps;
			}

			const uint64_t ulGlideElapsedNs = ulNowNanos - ulGlideStartNs;
			bGliding = fpsmath::GlideMoving( ulGlideElapsedNs );
			return fpsmath::GlideValue( flShownFrom, flShownTo, ulGlideElapsedNs );
		}
	};
	static RateWindows s_GameWindows;   // the game's real frames (commit counter)
	static RateWindows s_PacedWindows;  // pacing's presentedFps, always running; the output number picks it only while generating (fpsmath::PlanShown)
	static fpsmath::GeneratingLatch s_GeneratingLatch; // Both mode's '>' vs '-'

	// The lag-spike detector's own sample source: the per-commit frametime,
	// consumed at most once per paint, as it always was. See
	// ComputeIsSpike() and commit.cpp's note on how batching fools it.
	static uint64_t s_ulLastRawFrametimeNs = 0;

	// -------------------------------------------------------------------
	// Lag-spike detection: a ring buffer of raw (unsmoothed) per-frame game
	// frametimes. Every entry is a real g_ulLastAppFrametimeNs sample
	// (commit_t::Signal()'s game-frame delta, DECISIONS.md #16/#17) -- never
	// the compositor's composite rate or the display's refresh rate, so it
	// stays on the same clock as the headline number.
	//
	// Scope reduction (2026-09-03): this used to also feed a frametime graph
	// and a percentile row (removed -- see superdoc/meta/TERMINOLOGY.md's
	// "profiler" entry). Phase 2 is the "a separate task" the old comment
	// here referred to: ComputeIsSpike() below is what finally reads this
	// buffer.
	//
	// Sized at 240 samples to match this repo's own spec text for this exact
	// feature (ui-mockup-precise-spec.md §11's FPS-config-window footer:
	// "sampling 500 ms · 240-frame window") rather than an invented number.
	static constexpr int kHistoryCapacity = 240;
	static float s_flFrametimeHistoryMs[kHistoryCapacity] = {};
	static int s_nHistoryCount = 0;  // valid samples so far (caps at kHistoryCapacity)
	static int s_nHistoryHead = 0;   // index the NEXT sample will be written to

	static void PushFrametimeSample( float flMs )
	{
		s_flFrametimeHistoryMs[s_nHistoryHead] = flMs;
		s_nHistoryHead = ( s_nHistoryHead + 1 ) % kHistoryCapacity;
		if ( s_nHistoryCount < kHistoryCapacity )
			++s_nHistoryCount;
	}

	// -------------------------------------------------------------------
	// Phase 2 lag-spike detection. No user-facing threshold by design (the
	// PLAN this task followed is explicit: "Do not add a user setting for
	// the threshold ... deliberately lean feature") -- these are fixed
	// constants, tuned once here rather than exposed as a control.
	//
	// Heuristic: a frame counts as a spike when it is both RELATIVELY much
	// slower than the recent median (kSpikeFactor) AND ABSOLUTELY slower by
	// a real amount (kSpikeMinDeltaMs). Relative alone would trip constantly
	// on a very fast, very stable game (240fps's own frame-to-frame jitter
	// is easily +75% of a ~4ms median without anything actually being
	// wrong); absolute alone would never trip on a game already running
	// slow, where every frame is "big" in milliseconds but nothing has
	// changed. The median (not the mean) is what "recent" is judged against
	// so one prior spike doesn't drag the baseline enough to mask the next.
	//
	// Detected state is held visible for kSpikeHoldNs after the triggering
	// frame -- a single bad frame lasts a fraction of a millisecond on
	// screen otherwise, which is not "perceptible", it's a flicker the eye
	// filters out. 700ms is long enough to register as a deliberate signal
	// without lingering into the next stutter's own window.
	// -------------------------------------------------------------------
	static constexpr float kSpikeFactor = 1.75f;
	static constexpr float kSpikeMinDeltaMs = 4.0f;
	static constexpr int kSpikeMedianWindow = 30; // most recent prior samples judged against
	static constexpr uint64_t kSpikeHoldNs = 700ull * 1000000ull; // 700ms

	static uint64_t s_ulLastSpikeDetectedNanos = 0;

	// Judges `flNewSampleMs` against the median of the samples already in
	// the ring buffer -- called BEFORE PushFrametimeSample() adds this one,
	// so a spike is never compared against itself.
	static bool ComputeIsSpike( float flNewSampleMs )
	{
		const int nCount = std::min( s_nHistoryCount, kSpikeMedianWindow );
		if ( nCount < 8 )
			return false; // not enough history yet to know what "normal" is

		float flWindow[kSpikeMedianWindow];
		for ( int i = 0; i < nCount; i++ )
		{
			const int nIdx = ( s_nHistoryHead - 1 - i + kHistoryCapacity ) % kHistoryCapacity;
			flWindow[i] = s_flFrametimeHistoryMs[nIdx];
		}
		std::nth_element( flWindow, flWindow + nCount / 2, flWindow + nCount );
		const float flMedian = flWindow[nCount / 2];

		return flNewSampleMs > flMedian * kSpikeFactor
		    && ( flNewSampleMs - flMedian ) > kSpikeMinDeltaMs;
	}

	// Whether a detected spike's hold window is still open. Read from
	// MeasureFpsModule() to decide the text treatment for this frame --
	// see that function's own comment.
	static bool IsSpikeActive()
	{
		return s_ulLastSpikeDetectedNanos != 0
		    && ( get_time_in_nanos() - s_ulLastSpikeDetectedNanos ) < kSpikeHoldNs;
	}

	// Phase 2's UpdateAndGetSmoothedFps() became this when update modes
	// arrived; 2026-09-05 replaced its EMA / per-second / instantaneous
	// trio with the two count-based modes above. Both are kept live
	// regardless of which is selected, so switching modes in the settings
	// panel never shows a stale value -- the bookkeeping is two timestamps
	// and two counts, so there is nothing to save by pausing the other one.
	struct DisplayRates { float flGame = 0.0f; float flOutput = 0.0f; bool bGenerating = false; bool bSwitchOn = false; };
	static DisplayRates UpdateAndGetDisplayFps()
	{
		const config::FpsDisplaySettings &cfg = s_Settings.fps_display;
		// fpsmath::UpdateModeToInt's rule: "immediate" is Immediate, anything
		// else -- "smoothing", the removed "per_second", garbage -- is Smoothing.
		const bool bImmediateMode = fpsmath::UpdateModeToInt( cfg.update_mode ) == 1;

		const uint64_t ulNowNanos = get_time_in_nanos();
		const uint64_t ulCount = g_ulAppCommitCount.load( std::memory_order_relaxed );

		// ---- lag-spike detection: frametime-based, unchanged -------------
		const uint64_t ulRaw = g_ulLastAppFrametimeNs.load( std::memory_order_relaxed );
		if ( ulRaw != 0 && ulRaw != s_ulLastRawFrametimeNs )
		{
			s_ulLastRawFrametimeNs = ulRaw;
			// Clamp a single wild sample (a resume-from-pause hitch) so it
			// cannot poison the median for the next 30 frames.
			const float flMs = std::clamp( (float)ulRaw / 1e6f, 0.1f, 2000.0f );
			// Judged against the history BEFORE it joins that history --
			// see ComputeIsSpike().
			if ( ComputeIsSpike( flMs ) )
				s_ulLastSpikeDetectedNanos = ulNowNanos;
			PushFrametimeSample( flMs );
		}

		// ---- the output rate: what is sent to the display ----------------
		// 2026-10-05 (user: "It should then still show, what is actually being
		// rendered (games 340 in this case)"): the output number is the pacer's
		// presentedFps ONLY while generating -- the latched signal that also draws
		// '>' -- and the game's own rate otherwise, so a 340 fps game passed
		// through on a 280 Hz display reads "340 - 340", not 280. The pacer's
		// rate (while the pacer is driven and has published a fresh status; it can
		// exceed the refresh with Pause at refresh rate off) always runs in its own
		// windows, fed the game's rate when there is no fresh status, so the
		// source flip is a pick between two warm, independent smoothings: no
		// window restarts, so no gap and no 0 on a flip. Both windows always run,
		// whatever "FPS shown" says, so changing it never shows a stale value.
		bool bSignal = false;
		bool bSwitchOn = false;
		float flPacedFps = -1.0f;
		if ( fghost::Active() )
		{
			const fghost::PacingStatus st = fghost::GetPacingStatus();
			const bool bFresh = st.valid && ulNowNanos >= st.publishedNs && ulNowNanos - st.publishedNs <= fpsmath::kPacingStaleNs;
			if ( bFresh && st.presentedFps > 0.0f )
				flPacedFps = st.presentedFps;
			bSwitchOn = fghost::Enabled();
			bSignal = fpsmath::GeneratingSignal( bSwitchOn, st.valid, st.generating, st.publishedNs, ulNowNanos );
		}

		DisplayRates r;
		r.flGame = s_GameWindows.Step( ulNowNanos, ulCount, false, 0.0f, bImmediateMode );
		const float flPaced = s_PacedWindows.Step( ulNowNanos, ulCount, true, flPacedFps >= 0.0f ? flPacedFps : r.flGame, bImmediateMode );
		r.bGenerating = s_GeneratingLatch.Step( bSignal, ulNowNanos );
		const fpsmath::ShownPlan plan = fpsmath::PlanShown( bSwitchOn, r.bGenerating );
		r.bSwitchOn = plan.bPair;
		// Not from the pacer: the output IS the game's number (the paced window
		// would only re-measure the same quantity from another phase).
		r.flOutput = plan.bOutputFromPacer ? flPaced : r.flGame;
		s_bGliding.store( s_GameWindows.bGliding || s_PacedWindows.bGliding, std::memory_order_relaxed );
		return r;
	}

	// -------------------------------------------------------------------
	// Render pipeline: own ImGui context, offscreen texture, general-queue
	// submission and timeline semaphore. See the file-level comment for
	// why this is a second, independent instance of SettingsOverlay.cpp's
	// pattern rather than sharing it.
	// -------------------------------------------------------------------

	static ImGuiContext *s_pImguiContext = nullptr;
	static bool s_bImguiInitialized = false;

	static std::array<OwningRc<CVulkanTexture>, OverlayRotation<>::kSlots> s_pOverlayTextures;
	static std::array<bool, OverlayRotation<>::kSlots> s_bTextureNeedsInitialBarrier{};
	static uint32_t s_uTextureWidth = 0;
	static uint32_t s_uTextureHeight = 0;
	// The HUD texture's format, and the format ImGui's main pipeline was
	// last built for -- see ResolveTextureFormat() and EnsureTexture():
	// B8G8R8A8_UNORM normally, R16G16B16A16_UNORM when the Inverted-mode
	// digit marker has to survive a low-opacity crosshair in the same
	// texture. The pipeline is re-created (ImGui_ImplVulkan_CreateMainPipeline)
	// whenever the two disagree, after the previous submission has drained.
	static VkFormat s_eTextureFormat = VK_FORMAT_B8G8R8A8_UNORM;
	static VkFormat s_ePipelineFormat = VK_FORMAT_B8G8R8A8_UNORM;
	static ImGui_ImplVulkan_PipelineInfo s_PipelineInfo = {};

	static std::unique_ptr<CVulkanCmdBuffer> s_pPrevCmdBuffer;
	static std::shared_ptr<VulkanTimelineSemaphore_t> s_pTimelineSemaphore;
	static uint64_t s_ulSignalCounter = 0;
	static uint64_t s_ulPrevSignalPoint = 0;
	static bool s_bHasPrevSubmission = false;

	// Drawing off the paint's path (OverlayRotation.h): two output-sized textures, drawn
	// into in turn; the composite samples the newest complete one and never waits for the
	// general queue while there is one.
	static OverlayRotation<> s_Rotation;
	static int s_nPushedSlot = -1;   // the slot this paint's layer samples
	static int s_nReadingSlot = -1;  // the slot the composite being recorded samples
	static uint64_t s_ulElements = 0; // which HUD elements the pictures hold
	static uint64_t s_ulDrawnHash = 0;   // what the newest picture holds (HashDrawData()); 0 = needs a draw
	static std::atomic<uint64_t> s_ulDraws{ 0 }, s_ulLatePaints{ 0 };   // `status:` line

	// Issue #22 return half. Identical mechanism to SettingsOverlay.cpp's
	// s_pReadDoneSemaphore -- see that file's comment for the full rationale.
	// This context is deliberately independent of the settings overlay's: the
	// HUD stays up while the settings panel is closed, so it owns its own
	// texture, its own semaphores and its own read-done bookkeeping.
	static std::shared_ptr<VulkanTimelineSemaphore_t> s_pReadDoneSemaphore;
	static uint64_t s_ulReadDoneCounter = 0;
	static uint64_t s_ulPendingReadDonePoint = 0;

	static uint64_t CompletedValue( const std::shared_ptr<VulkanTimelineSemaphore_t> &pSemaphore )
	{
		uint64_t ulValue = 0;
		g_device.vk.GetSemaphoreCounterValue( g_device.device(), pSemaphore->pVkSemaphore, &ulValue );
		return ulValue;
	}

	static uint64_t s_ulLastFrameTimeNanos = 0;

	static void EnsureImguiInit()
	{
		if ( s_bImguiInitialized )
			return;

		if ( s_pImguiContext != nullptr )
			return; // a previous ImGui_ImplVulkan_Init() attempt already failed once this run

		ImGuiContext *pPrevContext = ImGui::GetCurrentContext();

		IMGUI_CHECKVERSION();
		s_pImguiContext = ImGui::CreateContext();
		// M8 part 1 (issue #13) fix: the vendored ImGui version's own
		// CreateContext() only leaves the *new* context current when there
		// was no previous context -- otherwise it explicitly restores
		// whatever was current before the call (imgui.cpp's CreateContext():
		// "Restore previous context if any, else keep new one."). Since
		// SettingsOverlay.cpp's context is usually already current by the
		// time this runs (both are driven from the same paint_all() call),
		// relying on CreateContext() to leave s_pImguiContext current was
		// wrong -- it silently left SettingsOverlay's context active, so
		// every line below (GetIO(), fonts::Load(), ImGui_ImplVulkan_Init())
		// was operating on the WRONG context/atlas, corrupting
		// SettingsOverlay's font atlas and asserting
		// ("Already initialized a renderer backend!") the moment
		// ImGui_ImplVulkan_Init() tried to double-init that same IO. Found
		// while verifying M8's per-context font loading (Overlay/Fonts.cpp)
		// with both the settings overlay and the FPS HUD enabled together --
		// a real pre-existing latent bug, not something typography
		// introduced, but one this milestone's own correctness depends on.
		ImGui::SetCurrentContext( s_pImguiContext );

		ImGuiIO &io = ImGui::GetIO();
		io.IniFilename = nullptr;
		gamescope::ui::kit::HideImGuiMessages( io );

		// M8 part 1 (issue #13, typeface swapped to Geist by #53): builds
		// the Geist font atlas for this context (a separate context/atlas
		// from SettingsOverlay's own -- see the file-level comment and
		// Overlay/Fonts.h). Must happen before ImGui_ImplVulkan_Init()
		// below, same reasoning as SettingsOverlay.cpp's own
		// EnsureImguiInit().
		gamescope::fonts::Load();

		s_pTimelineSemaphore = g_device.CreateTimelineSemaphore( 0, /* bShared = */ false );
		s_pReadDoneSemaphore = g_device.CreateTimelineSemaphore( 0, /* bShared = */ false );

		s_ePipelineFormat = VK_FORMAT_B8G8R8A8_UNORM;

		ImGui_ImplVulkan_InitInfo init_info = {};
		init_info.ApiVersion = VK_API_VERSION_1_3;
		init_info.Instance = g_device.instance();
		init_info.PhysicalDevice = g_device.physDev();
		init_info.Device = g_device.device();
		init_info.QueueFamily = g_device.generalQueueFamily();
		init_info.Queue = g_device.generalQueue();
		init_info.DescriptorPool = VK_NULL_HANDLE;
		init_info.DescriptorPoolSize = 64;
		init_info.MinImageCount = 2;
		init_info.ImageCount = 2;
		init_info.PipelineCache = VK_NULL_HANDLE;
		init_info.UseDynamicRendering = true;
		init_info.PipelineInfoMain.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR;
		init_info.PipelineInfoMain.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
		init_info.PipelineInfoMain.PipelineRenderingCreateInfo.pColorAttachmentFormats = &s_ePipelineFormat;
		init_info.CheckVkResultFn = []( VkResult err )
		{
			if ( err != VK_SUCCESS )
				s_FpsLog.errorf( "ImGui Vulkan backend: VkResult %d", (int)err );
		};

		if ( !ImGui_ImplVulkan_Init( &init_info ) )
		{
			s_FpsLog.errorf( "ImGui_ImplVulkan_Init failed" );
			ImGui::SetCurrentContext( pPrevContext );
			return;
		}

		// Kept for EnsureTexture()'s pipeline re-creation on a format
		// switch: everything but the attachment format is reused as-is.
		s_PipelineInfo = init_info.PipelineInfoMain;

		s_bImguiInitialized = true;
		ImGui::SetCurrentContext( pPrevContext );
	}

	// CPU-waits for our own previous general-queue submission to retire, then
	// releases its command buffer. Mirrors SettingsOverlay.cpp's function of
	// the same name; called from RenderAndSubmit() (where it should return
	// immediately) and from EnsureTexture() before a resize drops the texture.
	static void DrainPrevSubmission()
	{
		if ( !s_bHasPrevSubmission )
			return;

		VkSemaphoreWaitInfo waitInfo = {
			.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
			.semaphoreCount = 1,
			.pSemaphores = &s_pTimelineSemaphore->pVkSemaphore,
			.pValues = &s_ulPrevSignalPoint,
		};
		g_device.vk.WaitSemaphores( g_device.device(), &waitInfo, UINT64_MAX );
		s_pPrevCmdBuffer.reset();
		s_bHasPrevSubmission = false;
	}

	// Which format the HUD texture takes this frame. 8 bits per channel is
	// plenty for the readout and the crosshair on their own -- and for the
	// Inverted-mode digit marker alone, since that marker (G == 0, see
	// MeasureFpsModule()'s textColor note and alphamode.h) is an exact zero
	// at any depth. It is NOT enough once the crosshair shares an Inverted
	// layer: a crosshair colour whose G was nudged from 0 to 1 so it is not
	// mistaken for a digit is stored premultiplied, and 1/255 * opacity
	// rounds back to 0 in 8 bits below 50 % opacity -- inverting a faint
	// red or blue crosshair. 16 bits keep it non-zero down to ~0.4 %
	// opacity, below which the crosshair contributes under half a count
	// anyway. Confined to exactly that combination so every other
	// configuration pays nothing; in that one it costs the same bytes the
	// retired double-height split texture (two 8-bit halves) did.
	static VkFormat ResolveTextureFormat( bool bInvertedMode, bool bCrosshair )
	{
		return ( bInvertedMode && bCrosshair ) ? VK_FORMAT_R16G16B16A16_UNORM : VK_FORMAT_B8G8R8A8_UNORM;
	}

	// Must run with the HUD's ImGui context current (the pipeline
	// re-creation below reads the backend data off it).
	static bool EnsureTexture( uint32_t uWidth, uint32_t uHeight, VkFormat eFormat )
	{
		if ( s_pOverlayTextures[ 0 ] && s_uTextureWidth == uWidth && s_uTextureHeight == uHeight && s_eTextureFormat == eFormat )
			return true;

		s_ulDrawnHash = 0;
		s_Rotation.Invalidate();

		// Drain before dropping the old textures (see DrainPrevSubmission) -- the in-flight general-queue
		// submission holds no Rc<> on it (it only names a raw VkImageView in
		// its VkRenderingAttachmentInfo). Same reasoning as the identical call
		// in SettingsOverlay.cpp's EnsureTexture().
		DrainPrevSubmission();

		CVulkanTexture::createFlags flags;
		flags.bSampled = true;
		flags.bColorAttachment = true;
		// The stretched crosshair (Apply Scaling) is cleared-and-copied
		// into this texture by Crosshair_RecordUpload() ahead of the render
		// pass: TRANSFER_DST for the clear and the buffer->image copy.
		flags.bTransferDst = true;
		// Written on the general queue, sampled on the compute queue: needs
		// CONCURRENT sharing across both families. See
		// CVulkanTexture::createFlags::bGeneralQueueShared.
		flags.bGeneralQueueShared = true;

		std::array<OwningRc<CVulkanTexture>, OverlayRotation<>::kSlots> pNewTextures;
		for ( OwningRc<CVulkanTexture> &pNewTexture : pNewTextures )
		{
			pNewTexture = new CVulkanTexture();
			if ( !pNewTexture->BInit( uWidth, uHeight, 1u, VulkanFormatToDRM( eFormat ), flags ) )
			{
				s_FpsLog.errorf( "failed to (re)create the FPS display's offscreen texture at %ux%u (format %d)", uWidth, uHeight, (int)eFormat );
				return false;
			}
		}

		// ImGui's pipeline names its colour attachment format at creation
		// (dynamic rendering), so a texture in a different format needs the
		// pipeline rebuilt to match. Safe here: DrainPrevSubmission() above
		// has already waited for the last command buffer that used the old
		// one. Rare by construction -- only when the Inverted+crosshair
		// combination is switched on or off.
		if ( s_ePipelineFormat != eFormat )
		{
			s_ePipelineFormat = eFormat;
			s_PipelineInfo.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
			s_PipelineInfo.PipelineRenderingCreateInfo.pColorAttachmentFormats = &s_ePipelineFormat;
			ImGui_ImplVulkan_CreateMainPipeline( &s_PipelineInfo );
		}

		s_pOverlayTextures = std::move( pNewTextures );
		s_uTextureWidth = uWidth;
		s_uTextureHeight = uHeight;
		s_eTextureFormat = eFormat;
		s_bTextureNeedsInitialBarrier.fill( true );
		return true;
	}

	// -------------------------------------------------------------------
	// Colour helpers. Issue #29 originally built these for a three-way
	// blend_mode (alpha/additive/inverted); Phase 2 (2026-09-03) replaced
	// that with a plain backdrop plus a text-colour mode (Fixed/Inverted)
	// orthogonal to it, and 2026-09-09 removed the backdrop outright at
	// the user's request -- so all that is left here is the text colour.
	// -------------------------------------------------------------------

	// Unpacks the 0xRRGGBB int config::FpsDisplaySettings::color_fps stores
	// on disk into an ImVec4 (0..1 floats, alpha ignored).
	static ImVec4 UnpackColorRgb( int nPacked, float flAlpha = 1.0f )
	{
		return ImVec4(
			( ( nPacked >> 16 ) & 0xFF ) / 255.0f,
			( ( nPacked >> 8 ) & 0xFF ) / 255.0f,
			( nPacked & 0xFF ) / 255.0f,
			flAlpha );
	}

	// Packs an ImU32 (ImGui's own channel order, IM_COL32) down to 0xRRGGBB, the
	// on-disk shape color_fps stores: what "Number colour" shows while it follows
	// the accent, and what the Custom colour switch captures as its start.
	// Until 2026-12-24 this only masked the alpha off, so red and blue came out
	// swapped and the row showed yellow for a cyan number.
	static int PackColorRgb( ImU32 col )
	{
		return (int)( ( ( col >> IM_COL32_R_SHIFT ) & 0xFFu ) << 16
		            | ( ( col >> IM_COL32_G_SHIFT ) & 0xFFu ) << 8
		            | ( ( col >> IM_COL32_B_SHIFT ) & 0xFFu ) );
	}

	// Resolves the FPS number's "value" text colour: the user's explicit
	// override when set, else `defaultColor` -- a Palette.h accent-family
	// token (never an invented literal). An unset override therefore moves
	// automatically if issue #37's hue-selectable accent work changes what
	// that Palette.h token resolves to at runtime; a set override is a
	// deliberate, explicit user choice and intentionally does NOT track the
	// accent hue.
	static ImVec4 ModuleColorVec4( const std::optional<int> &oOverride, ImU32 defaultColor, float flAlpha = 1.0f )
	{
		ImVec4 col = oOverride.has_value() ? UnpackColorRgb( *oOverride ) : gamescope::palette::ToVec4( defaultColor );
		col.w = flAlpha;
		return col;
	}

	// DrawModuleBackdrop() lived here until 2026-09-09: a plain
	// unrounded AddRectFilled behind the digits with a 12 %-white border,
	// drawn whenever fps_display.backdrop_opacity was nonzero. The user
	// asked for the backdrop to go, so the HUD draws the digits and their
	// outline and nothing else now -- what opacity 0 already did, made the
	// only behaviour. See superdoc/features/fps-display.md.

	// -------------------------------------------------------------------
	// Placement: 9 anchor positions (issue #26/#27's shared 3x3 grid
	// model) plus pixel margins -- this file's own copy of the same
	// kPlacements/ParsePlacement shape Notifications.cpp uses for
	// notification_placement (kept as a separate copy rather than a shared
	// header since Notifications.cpp's own version is a file-local static,
	// not exported).
	//
	// Scope reduction (2026-09-03): the named-layout system (per-module
	// manual x/y placement, layouts/<name>.json) is gone -- see
	// superdoc/meta/TERMINOLOGY.md's "profiler" entry and CHANGELOG.md.
	// With only one module left, placement goes back to this simpler
	// anchor + margin model.
	// -------------------------------------------------------------------

	namespace
	{
		// [vertical: top/center/bottom][horizontal: left/center/right]
		constexpr const char *kPlacements[3][3] = {
			{ "top-left",    "top-center",    "top-right"    },
			{ "center-left", "center",        "center-right" },
			{ "bottom-left", "bottom-center", "bottom-right" },
		};

		void ParsePlacement( const std::string &sPlacement, int &nVert, int &nHoriz )
		{
			for ( int v = 0; v < 3; v++ )
			{
				for ( int h = 0; h < 3; h++ )
				{
					if ( sPlacement == kPlacements[v][h] )
					{
						nVert = v;
						nHoriz = h;
						return;
					}
				}
			}
			// Unrecognized/legacy value -- fall back to this readout's
			// original hardcoded default (top-right).
			nVert = 0;
			nHoriz = 2;
		}

		std::string ComposePlacement( int nVert, int nHoriz )
		{
			return kPlacements[std::clamp( nVert, 0, 2 )][std::clamp( nHoriz, 0, 2 )];
		}

		// Resolves `anchor`'s named 3x3 cell, offset by the independent
		// margin_x/margin_y, into the box's top-left pixel position --
		// replaces the old per-module HudLayout::x/y/origin resolution
		// (ResolveModuleOrigin(), deleted with the rest of the module
		// framework) now that there is only ever one box to place. Clamped
		// fully on-screen so a large margin can never push the box off the
		// edge of the display.
		ImVec2 ResolveAnchoredOrigin( const std::string &sAnchor, float flMarginX, float flMarginY, ImVec2 boxSize, ImVec2 ioDisplay )
		{
			int nVert = 0, nHoriz = 2;
			ParsePlacement( sAnchor, nVert, nHoriz );

			const float flX = ( nHoriz == 0 ) ? flMarginX
				: ( nHoriz == 1 ) ? ( ioDisplay.x - boxSize.x ) * 0.5f
				: ( ioDisplay.x - flMarginX - boxSize.x );
			const float flY = ( nVert == 0 ) ? flMarginY
				: ( nVert == 1 ) ? ( ioDisplay.y - boxSize.y ) * 0.5f
				: ( ioDisplay.y - flMarginY - boxSize.y );

			return ImVec2(
				std::clamp( flX, 0.0f, std::max( 0.0f, ioDisplay.x - boxSize.x ) ),
				std::clamp( flY, 0.0f, std::max( 0.0f, ioDisplay.y - boxSize.y ) ) );
		}
	}

	// -------------------------------------------------------------------
	// The FPS module: number, outline, colour treatment.
	// Everything that made this a small profiler (CPU/GPU load, the
	// frametime graph, the percentile row, Now Playing) is gone -- see
	// this file's header comment.
	// -------------------------------------------------------------------

	// Measured layout: every string/size the draw half needs, computed once
	// so the readout's own box size is known before DrawFpsModuleContent()
	// draws into it.
	struct FpsModuleLayout
	{
		bool bDrawOutline = false;
		float flOutlineRadius = 0.0f; // px, 0 = no outline
		ImU32 textColor = 0;
		char szNum[32] = ""; // unpadded text actually drawn ("144" or "40 > 280") -- see flTextOffsetX
		char szPinned[24] = ""; // the widest it can get at this digit count ("000 > 000"), what the box is sized from
		ImVec2 numSize{};
		ImVec2 textSize{};
		float flContentWidth = 0.0f;
		float flContentHeight = 0.0f;
		// The gap between the pinned field width (>= 3 glyph cells,
		// fpsmath::PinnedDigitCount) and this number's own (unpadded) width,
		// added to the draw origin so the digits sit at the side of the
		// pinned-width box that faces the anchor -- see MeasureFpsModule()'s
		// own comment (2026-09-06: was always half this gap, i.e. always
		// centred, regardless of anchor).
		float flTextOffsetX = 0.0f;
		// 2026-09-07 margin fix: the extra shift (on top of flTextOffsetX)
		// that pulls the digits toward the anchor's facing edge, since
		// nothing else pins them to the readout's own invisible box -- see
		// MeasureFpsModule()'s own comment below and fps-display.md's
		// "Margin" section. Zero on an axis the anchor centres rather than
		// hugs an edge on.
		float flEdgeShiftX = 0.0f;
		float flEdgeShiftY = 0.0f;
		// Pixel font (fps_display.font == "pixel", hud-pixel-font.md): the
		// step the line is drawn at and the whole-pixel outline width. When
		// bPixel is set the ink-extent fields above are unused (bearing 0).
		bool bPixel = false;
		hudpixel::Step pixelStep{};
		int nPixelOutline = 0;
	};

	// The ink bounding box of `text` at `flFontSize`, in the same pixel
	// space AddText()/RenderText() place glyphs in relative to the pen
	// position they are drawn at (i.e. BEFORE that position's own per-draw
	// IM_TRUNC snap -- see DrawFpsModuleContent()'s outline comment for why
	// that snap does not disturb offsets measured relative to the pen
	// itself). This is NOT what ImFont::CalcTextSizeA() returns: that is
	// the ADVANCE box (cursor-to-cursor cell width, full line height from
	// the font's ascent/descent), whereas this is the tight box the glyphs'
	// own ink actually occupies -- the two differ by each glyph's side
	// bearing (left/right) and by how far short of the font's full
	// ascent/descent a digit's cap-height/no-descender ink falls (top/
	// bottom). That gap is exactly what let the margin land wrong before
	// 2026-09-07 -- see MeasureFpsModule()'s own
	// comment for how this is used to correct it, and fps-display.md's
	// "Margin" section for the measured numbers.
	//
	// 2026-09-14: "ink" is no longer the glyph's metric box
	// (ImFontGlyph::X0/Y0/X1/Y1) but the box of the atlas pixels whose
	// coverage reaches `nFloor` -- fpsmath::ScanInk() over the glyph's own
	// baked bitmap, fpsmath::InkCoverageFloor() for why the floor depends
	// on how the readout is blended. The metric box is the rasteriser's
	// tight bitmap and its edge row can be a few-percent sliver of a round
	// glyph's overshoot that never survives the composite's blend, which
	// put the digits 1 px further in than the margin at the sizes where
	// the overshoot's pixel phase produced such a row (FpsDisplay.h's own
	// comment above the floors carries the numbers). The metric box is
	// kept as the fallback for a glyph whose bitmap cannot be read (no
	// CPU pixels, or an empty rect) so the correction never disappears.
	using hudstyle::InkExtent;
	InkExtent hudstyle::MeasureInkExtent( ImFont *pFont, float flFontSize, const char *text, int nFloor )
	{
		ImFontBaked *pBaked = pFont->GetFontBaked( flFontSize );
		const float flScale = pBaked->Size > 0.0f ? flFontSize / pBaked->Size : 1.0f;

		InkExtent ext{ FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX };
		float flPenX = 0.0f;
		bool bAny = false;
		for ( const char *p = text; *p; )
		{
			// FindGlyph() bakes the glyph on demand, so its atlas rect is
			// live in the atlas's current texture by the time it returns.
			ImFontGlyph *pGlyph = pBaked->FindGlyph( (ImWchar)hudpixel::DecodeUtf8( p ) );
			if ( pGlyph && pGlyph->Visible )
			{
				// The metric box: what this measured until 2026-09-14, and
				// the fallback below.
				float flX0 = pGlyph->X0, flY0 = pGlyph->Y0, flX1 = pGlyph->X1, flY1 = pGlyph->Y1;

				ImFontAtlas *pAtlas = pFont->OwnerAtlas;
				ImTextureData *pTex = pAtlas ? pAtlas->TexData : nullptr;
				if ( pTex && pTex->Pixels && pTex->Width > 0 && pTex->Height > 0 )
				{
					// The glyph's rect in the atlas, from its UVs (the same
					// texels the quad samples; U/V are texel-edge aligned
					// so rounding recovers the packed rect exactly).
					const int nTexX0 = (int)std::lround( pGlyph->U0 * (float)pTex->Width );
					const int nTexX1 = (int)std::lround( pGlyph->U1 * (float)pTex->Width );
					const int nTexY0 = (int)std::lround( pGlyph->V0 * (float)pTex->Height );
					const int nTexY1 = (int)std::lround( pGlyph->V1 * (float)pTex->Height );
					const int nRectW = nTexX1 - nTexX0;
					const int nRectH = nTexY1 - nTexY0;
					if ( nRectW > 0 && nRectH > 0 && nTexX0 >= 0 && nTexY0 >= 0 && nTexX1 <= pTex->Width && nTexY1 <= pTex->Height )
					{
						const int nBpp = pTex->BytesPerPixel;
						// RGBA32 keeps coverage in the alpha byte; Alpha8 is
						// coverage alone.
						const uint8_t *pAlpha = (const uint8_t *)pTex->GetPixelsAt( nTexX0, nTexY0 ) + ( nBpp == 4 ? 3 : 0 );
						const fpsmath::InkBox box = fpsmath::ScanInk( pAlpha, nRectW, nRectH, pTex->Width * nBpp, nBpp, nFloor );
						if ( box.bAny )
						{
							// Map bitmap pixels back onto the metric box: the
							// quad stretches the rect linearly onto
							// [X0,X1) x [Y0,Y1), 1:1 when baked at this size.
							const float flPxW = ( pGlyph->X1 - pGlyph->X0 ) / (float)nRectW;
							const float flPxH = ( pGlyph->Y1 - pGlyph->Y0 ) / (float)nRectH;
							flX1 = pGlyph->X0 + (float)box.x1 * flPxW;
							flY1 = pGlyph->Y0 + (float)box.y1 * flPxH;
							flX0 = pGlyph->X0 + (float)box.x0 * flPxW;
							flY0 = pGlyph->Y0 + (float)box.y0 * flPxH;
						}
					}
				}

				ext.left   = std::min( ext.left,   flPenX + flX0 * flScale );
				ext.right  = std::max( ext.right,  flPenX + flX1 * flScale );
				ext.top    = std::min( ext.top,    flY0 * flScale );
				ext.bottom = std::max( ext.bottom, flY1 * flScale );
				bAny = true;
			}
			flPenX += pGlyph ? pGlyph->AdvanceX * flScale : 0.0f;
		}
		return bAny ? ext : InkExtent{ 0.0f, 0.0f, 0.0f, 0.0f };
	}

	// ---- worst-case digit bearings, HORIZONTAL AXIS ONLY, computed once
	// per setting (2026-09-29 fix) ---------------------------------------
	//
	// The report this fixes: with the outline ON, certain (font size,
	// digit) pairs sit 1px short of the margin at the RIGHT edge -- e.g.
	// "14" at 14px, and (measured during the fix) some sizes overflow PAST
	// the margin instead. Cause: the margin correction below used to be
	// measured off a SINGLE reference glyph, the pinned '0'-run (szPadded),
	// on the theory that a round '0' carries the font's deepest
	// cap-height/baseline overshoot in every direction, so any other digit
	// sits a safe pixel further IN, never further out. That theory is false
	// on the horizontal axis at some (size, outline) combinations, specific
	// to the outline's coverage floor (kInkFloorOutline, FpsDisplay.h): at
	// some sizes a different digit's own bitmap clears that floor's
	// threshold one column further toward the edge than '0's does (a real,
	// measured case: digit '4' at 14px/floor 16 has ext.right = 7 against
	// its own 6px advance -- its ink genuinely overshoots its own cell),
	// which made '0' understate how far the real digit can reach.
	//
	// **Scope: LEFT and RIGHT only.** The VERTICAL axis (top/bottom) keeps
	// the single-'0'-reference measurement and the 2026-09-28
	// `kBottomAnchorNudgePx` fix below UNCHANGED -- the user had already
	// signed off on that behaviour ("The FPS display looks perfectly fine",
	// re: the bottom edge, immediately before this task) and this task's
	// own report was specifically "the one pixel gap towards the SIDE".
	// Extending the worst-case scan to the vertical axis (an earlier cut of
	// this fix did exactly that) reopened the approved bottom-edge
	// behaviour: it produced a 1px bottom gap for the common case (a
	// leading/trailing digit set without an '8' in it) that the approved
	// 7d5c689 nudge did not have. Caught in review before merge; left
	// exactly as approved.
	//
	// The fix: compute the correction from ALL TEN digits, once, and cache
	// it -- never from whichever digit happens to be on screen. For LEFT
	// and RIGHT this takes the SMALLEST bearing (deepest ink reach) any of
	// '0'..'9' produces at the current (font size, ink floor) pair -- ink
	// floor already encodes both outline on/off and Fixed/Inverted colour
	// mode (InkCoverageFloor()), so no other input changes which digit is
	// deepest. Whichever digit is actually displayed, its own true bearing
	// is >= this minimum, so it can never overflow past the margin; a
	// shallower digit simply sits up to a few pixels further in, same trade
	// the single-'0' scheme always made, just now bounded by a real worst
	// case instead of an assumed one. The on-screen position therefore
	// still never depends on the displayed VALUE -- it depends only on the
	// settings that change glyph ink, the same contract the pinned-width
	// box sizing above already relies on.
	struct HorizDigitBearings { float left = 0.0f, right = 0.0f; };

	static HorizDigitBearings MeasureWorstCaseDigitBearingsHoriz( ImFont *pFont, float flFontSize, int nInkFloor )
	{
		HorizDigitBearings out;
		out.left = out.right = FLT_MAX;
		char szDigit[2] = { '0', '\0' };
		for ( char c = '0'; c <= '9'; c++ )
		{
			szDigit[0] = c;
			const ImVec2 adv = pFont->CalcTextSizeA( flFontSize, FLT_MAX, 0.0f, szDigit );
			const InkExtent ext = hudstyle::MeasureInkExtent( pFont, flFontSize, szDigit, nInkFloor );
			out.left  = std::min( out.left,  std::round( ext.left ) );
			out.right = std::min( out.right, std::round( adv.x - ext.right ) );
		}
		return out;
	}

	// Cached until (font, font size, ink floor) changes -- a slider release
	// or a Fixed/Inverted/outline toggle recomputes it once, every other
	// frame (and every value change) just reads the cache. Not a config
	// generation counter: these three inputs are exactly the ones that can
	// change which digit's bitmap is deepest, and comparing them directly is
	// cheaper and cannot go stale the way a missed invalidation could.
	static const HorizDigitBearings &CachedWorstCaseDigitBearingsHoriz( ImFont *pFont, float flFontSize, int nInkFloor )
	{
		struct Cache { ImFont *pFont = nullptr; float flFontSize = -1.0f; int nInkFloor = -1; HorizDigitBearings bearings; };
		static Cache s_Cache;
		if ( s_Cache.pFont != pFont || s_Cache.flFontSize != flFontSize || s_Cache.nInkFloor != nInkFloor )
		{
			s_Cache.pFont = pFont;
			s_Cache.flFontSize = flFontSize;
			s_Cache.nInkFloor = nInkFloor;
			s_Cache.bearings = MeasureWorstCaseDigitBearingsHoriz( pFont, flFontSize, nInkFloor );
		}
		return s_Cache.bearings;
	}

	// Phase 2's spike reaction used to have two halves: Fixed mode inverts
	// the number's own colour (below, still there), and Inverted mode --
	// which cannot invert an already-inverted digit against itself --
	// tinted the backdrop a muted warning red instead. That half went with
	// the backdrop on 2026-09-09, so Inverted mode has no spike indication
	// at all now; it already had none whenever the backdrop was switched
	// off, which was the setting's default-adjacent state.

	// M8 part 1 (issue #13, typeface swapped to Geist by #53): Geist Mono
	// is genuinely monospaced, so a fixed-cell-count string is tabular by
	// construction -- every digit occupies the same advance width, so the
	// readout cannot jitter horizontally as the number changes within its
	// digit count. Phase 2 kept exactly this approach rather than a
	// measured-max-width scheme: it was already correct and cheaper (no
	// per-frame measurement of "9", "99" and "999"). 2026-09-05 made the
	// cell count follow the number (never below 3) instead of clamping the
	// number to the cells -- see the pin comment inside.
	//
	// `nHoriz` is the anchor's horizontal side (0 left, 1 centre, 2 right --
	// ParsePlacement's own numbering), which decides which side of the
	// pinned-width box the unpadded digits hug (2026-09-06 fix): a two-digit
	// reading like "60" used to always sit centred in the pinned 3-cell box,
	// so with a right-hand anchor its digits weren't flush with the screen
	// edge and visibly drifted sideways as the digit count changed (e.g.
	// 60 -> 144). Left/right anchors now flush the digits to that same
	// side of the box; centre keeps the old centred behaviour. The box
	// itself (boxSize, and so ResolveAnchoredOrigin's placement of it) is
	// unchanged by this -- only where the digits sit inside it.
	static FpsModuleLayout MeasureFpsModule( int nFps, int nOut, bool bGenerating, int nVert, int nHoriz )
	{
		const config::FpsDisplaySettings &cfg = s_Settings.fps_display;
		FpsModuleLayout L;

		// The whole spike reaction hangs off the user's own switch: off
		// means no colour flip in Fixed mode, ever (Inverted mode has had
		// no spike reaction since the backdrop it tinted was removed,
		// 2026-09-09). The detector itself keeps running (see
		// ConfigSchema.h's lag_detection_enabled comment) so turning it
		// back on reacts immediately.
		const bool bSpike = cfg.lag_detection_enabled && IsSpikeActive();
		const bool bInvertedMode = cfg.color_mode == "inverted";
		const bool bPixel = cfg.font == "3x5" || cfg.font == "5x7";

		// ---- text colour + technique ----------------------------------
		if ( bInvertedMode )
		{
			// Single-sample invert (rendervulkan's ALPHA_BLENDING_MODE_INVERT,
			// wired up in FpsDisplay_AddLayer(), REDESIGNED 2026-09-27): the
			// compute-composite shader samples the game's own colour ONCE, at
			// the readout box's centre (FrameInfo_t::invertSamplePos), and
			// colours the WHOLE digit with that one inverted sample
			// (alphamode.h's g_hudInvertColor) -- not each glyph pixel
			// inverting its own spot, which is what used to happen here and
			// which the user reported as "just stays white" (see
			// alphamode.h's g_hudInvertColor comment for the root cause this
			// found, and superdoc/features/fps-display.md for the full
			// write-up). The glyph pass still hands the shader coverage, not
			// a colour: opaque, ignoring text_opacity (a partial alpha would
			// only dilute the invert).
			//
			// Pure opaque MAGENTA, (255, 0, 255), is the marker alphamode.h
			// reads (2026-09-06): a texel with G == 0 is "digit plus
			// black", its R is the digit's own coverage, and G > 0 means
			// "not a digit, composite normally". That is what lets the
			// black outline AND the crosshair -- in any colour the user
			// picks -- share this one layer. The contract on this
			// side: the outline is pure black (as the backdrop was too,
			// while there was one), and the crosshair nudges a G of 0 to 1
			// (Crosshair.cpp, CrosshairFrame::bReserveInvertMarker). It
			// replaced opaque white plus a luma selector, which could not
			// tell a white digit from a white crosshair and so needed a
			// second layer for the crosshair.
			L.textColor = IM_COL32( 255, 0, 255, 255 );
		}
		else // "fixed"
		{
			ImVec4 col = ModuleColorVec4( cfg.color_fps, gamescope::palette::kAccent, cfg.text_opacity );
			if ( bSpike )
				col = ImVec4( 1.0f - col.x, 1.0f - col.y, 1.0f - col.z, col.w ); // "just invert the text colour"
			L.textColor = ImGui::ColorConvertFloat4ToU32( col );
		}

		// ---- outline --------------------------------------------------
		// A SIZE in pixels, not an opacity: the setting is the outline's
		// radius, 0 to 4 px (the user asked for "the max outline size
		// should be 4.0"). It is always solid black -- an outline that
		// fades out as it grows would read as a blur, which is exactly
		// what the drop shadow it replaced was rejected for. Stacking
		// translucent offset copies could not stay solid at 4px anyway:
		// the overlapping copies would saturate the alpha byte long
		// before the ring closed.
		//
		// Black is also what Inverted mode's marker requires of anything
		// under a digit's edge (alphamode.h): pure black has G == 0 and
		// R == 0, so it never reads as digit coverage.
		L.flOutlineRadius = std::clamp( cfg.outline_strength, 0.0f, 4.0f );
		L.bDrawOutline = L.flOutlineRadius > 0.0f;

		// The box is sized off a run of '0' cells as long as the current
		// digit count, never fewer than 3 (fpsmath::PinnedDigitCount): 0-999
		// share one box that never resizes, and a four- or five-digit rate
		// -- an uncapped mailbox-mode client genuinely presents thousands
		// of frames a second -- widens it by exactly the cells it needs.
		// The old std::clamp( nFps, 0, 999 ) is gone (2026-09-05): it turned
		// the mis-sampled rate the counting rewrite fixed into a plausible-
		// looking fake, and it turned a real 1200 into 999 too. Only the
		// floor at 0 remains. The padding cells are still not what's drawn:
		// drawing a padded string put the leading blank's advance INSIDE
		// the text draw, leaving a visible gutter on the left of a two-
		// digit number (fixed 2026-09-03) -- so the pinned field is measured
		// for box sizing only, and the plain digits are placed within it
		// via flTextOffsetX (side depends on nHoriz -- see below).
		nFps = std::max( nFps, 0 );
		const int nDigits = fpsmath::PinnedDigitCount( nFps ); // 3..7; szPadded/szNum hold 7 digits + NUL
		char szPadded[8];
		for ( int i = 0; i < nDigits; i++ )
			szPadded[i] = '0';
		szPadded[nDigits] = '\0';
		fpsmath::FormatFps( L.szNum, sizeof( L.szNum ), std::min( nFps, 9999999 ), cfg.leading_zeros );
		// "FPS shown" = Both with the Frame generation switch on (nOut >= 0):
		// "<game> > <output>" while generating, "<game> - <output>" otherwise
		// (2026-10-05). With the switch off nOut is -1 and the pinned field is the
		// game-only one, as before Both existed, so the box does not keep a wide
		// empty half. The pinned field becomes
		// "<game zeros> X <output zeros>", each side padded to its own >= 3 cells
		// exactly like a lone number, so the box never resizes until one side
		// gains a digit. X is whichever of '>' / '-' is WIDER in the font, in both
		// states, so a flip of the separator never moves the box (the HUD sits
		// bottom-right: the user's "so it doesn't move around"). Plain ASCII: the
		// overlay font atlas is Latin-1 only, an arrow glyph would be missing.
		// szInkRef stays the game number's zero run in every mode: the vertical
		// ink bearings are measured off digits only (the '>' glyph
		// must not move the top/bottom correction), and the horizontal ones
		// come from the worst-case digit cache, so Game mode is byte-identical.
		char szInkRef[8];
		memcpy( szInkRef, szPadded, sizeof( szInkRef ) );
		char szPaddedFull[24];
		snprintf( szPaddedFull, sizeof( szPaddedFull ), "%s", szPadded );
		if ( nOut >= 0 )
		{
			nOut = std::min( nOut, 9999999 );
			char szOutZeros[8];
			const int nOutDigits = fpsmath::PinnedDigitCount( nOut );
			for ( int i = 0; i < nOutDigits; i++ )
				szOutZeros[i] = '0';
			szOutZeros[nOutDigits] = '\0';
			char szGame[16];
			snprintf( szGame, sizeof( szGame ), "%s", L.szNum );
			char szOut[16];
			fpsmath::FormatFps( szOut, sizeof( szOut ), nOut, cfg.leading_zeros );
			snprintf( L.szNum, sizeof( L.szNum ), "%s%s%s", szGame, fpsmath::BothSeparator( bGenerating ), szOut );
			char szPaddedGt[24], szPaddedDash[24];
			snprintf( szPaddedGt, sizeof( szPaddedGt ), "%s%s%s", szPadded, fpsmath::BothSeparator( true ), szOutZeros );
			snprintf( szPaddedDash, sizeof( szPaddedDash ), "%s%s%s", szPadded, fpsmath::BothSeparator( false ), szOutZeros );
			// Pixel font: monospaced, '>' and '-' are one cell each, so either
			// padded string is the widest.
			ImFont *pMeasureFont = bPixel ? nullptr : gamescope::fonts::Get( gamescope::fonts::Style::Hero );
			const float flGtW = bPixel ? 1.0f : pMeasureFont->CalcTextSizeA( cfg.font_size, FLT_MAX, 0.0f, szPaddedGt ).x;
			const float flDashW = bPixel ? 0.0f : pMeasureFont->CalcTextSizeA( cfg.font_size, FLT_MAX, 0.0f, szPaddedDash ).x;
			snprintf( szPaddedFull, sizeof( szPaddedFull ), "%s", flGtW >= flDashW ? szPaddedGt : szPaddedDash );
		}
		memcpy( L.szPinned, szPaddedFull, sizeof( L.szPinned ) );

		if ( bPixel )
		{
			// Pixel font: the ink box is exactly the cell grid, so there are no
			// bearings to correct (bearing 0 into EdgeShift) and the vector
			// font's ink measurement is bypassed. The outline is whole screen
			// pixels, so the margin lands on the outline's outer edge.
			const hudpixel::Step step = cfg.font == "3x5" ? hudpixel::MakeStep( 0, std::clamp( cfg.font_scale_3x5, 1, 4 ) )
				: hudpixel::MakeStep( 1, std::clamp( cfg.font_scale_5x7, 1, 4 ) );
			L.bPixel = true;
			L.pixelStep = step;
			L.nPixelOutline = (int)std::lround( L.flOutlineRadius );
			L.bDrawOutline = L.nPixelOutline > 0;
			L.numSize = ImVec2( (float)hudpixel::LineWidth( hudpixel::CountCells( szPaddedFull ), step ), (float)step.height );
			const float flUnpaddedW = (float)hudpixel::LineWidth( hudpixel::CountCells( L.szNum ), step );
			const float flGapPx = L.numSize.x - flUnpaddedW;
			L.flTextOffsetX = ( nHoriz == 0 ) ? 0.0f : ( nHoriz == 1 ) ? std::floor( flGapPx * 0.5f ) : flGapPx;
			L.textSize = L.numSize;
			L.flContentWidth = L.textSize.x;
			L.flContentHeight = L.textSize.y;
			L.flEdgeShiftX = fpsmath::EdgeShift( nHoriz, 0.0f, (float)L.nPixelOutline );
			L.flEdgeShiftY = fpsmath::EdgeShift( nVert, 0.0f, (float)L.nPixelOutline );
			return L;
		}

		ImFont *pFont = gamescope::fonts::Get( gamescope::fonts::Style::Hero );
		const float flFontSize = cfg.font_size; // still user-configurable (M4's own font-size slider) -- ImGui scales the baked Hero glyphs to whatever size is requested
		L.numSize = pFont->CalcTextSizeA( flFontSize, FLT_MAX, 0.0f, szPaddedFull );
		const ImVec2 unpaddedSize = pFont->CalcTextSizeA( flFontSize, FLT_MAX, 0.0f, L.szNum );
		const float flGap = L.numSize.x - unpaddedSize.x;
		// 0 (left anchor): flush against the box's left edge.
		// 1 (centre anchor): centred, as before this fix.
		// 2 (right anchor): flush against the box's right edge.
		L.flTextOffsetX = ( nHoriz == 0 ) ? 0.0f
			: ( nHoriz == 1 ) ? flGap * 0.5f
			: flGap;

		L.textSize = L.numSize;
		L.flContentWidth = L.textSize.x;
		L.flContentHeight = L.textSize.y;

		// ---- margin fix (2026-09-07) -----------------------------------
		// The rule (fps-display.md's "Margin"): the configured margin is
		// the distance from the screen edge to the OUTERMOST drawn pixel --
		// the outline's outer ring if an outline is drawn, else the glyph
		// ink's. ResolveAnchoredOrigin()/boxSize already put the BOX's own
		// edge exactly `margin` px from the screen edge (that math is exact
		// regardless of any of this -- boxSize cancels out of a far-edge
		// placement algebraically), but the box is INVISIBLE: nothing is
		// drawn behind the digits any more (the backdrop that used to fill
		// it went 2026-09-09), so nothing pins their own ink to it.
		//
		// They sit inset from it by each glyph's own side bearing /
		// cap-height-vs-ascent gap, since CalcTextSizeA measures the
		// ADVANCE box, not the tight ink MeasureInkExtent() above returns.
		// Measured 2026-09-07 at font size 36, outline off, margin 24
		// (build-release/verify-shots/hud-margin-2026-09-07/): the digit
		// ink landed at 31px from the left/right edges and 37-38px from the
		// top/bottom -- the 6px backdrop_padding of the time plus ~1px of
		// horizontal bearing and ~7-8px of vertical headroom the digits'
		// own cap-height/no-descender ink never uses. (That padding is gone
		// too; it cancelled out of this correction and out of the centred
		// axis alike, so removing it moved no pixel.)
		//
		// The correction: on whichever axis the anchor hugs an edge (not
		// centred), shift the digits by exactly enough to cancel that
		// bearing gap, so the outermost drawn pixel -- ink, or the
		// outline's ink-plus-radius when the outline is on and drawn
		// instead -- lands exactly `margin` px out.
		//
		// LEFT/RIGHT (horizontal): measured across every digit '0'..'9' and
		// cached (CachedWorstCaseDigitBearingsHoriz(), 2026-09-29) -- a
		// single pinned '0' reference used to stand in for "the font's
		// deepest digit" on the theory that its round overshoot is always
		// the worst case, which turned out false on this axis, with the
		// outline on, at some sizes -- see that function's own comment.
		// Taking the minimum bearing across all ten digits is
		// value-independent in exactly the same sense the pinned-width
		// scheme above already is: it depends on the font, size and ink
		// floor, never on which digit is actually being displayed.
		//
		// TOP/BOTTOM (vertical): still the single pinned '0'-run reference,
		// UNCHANGED since 7d5c689 (2026-09-28) -- the user had already
		// signed off on this axis's behaviour going into the 2026-09-29
		// task, which asked only about the horizontal side (see
		// CachedWorstCaseDigitBearingsHoriz()'s own comment for why the
		// worst-case scan does not extend here).
		//
		// The outline's own outward reach is never less than 1px once it
		// is drawn at all -- DrawFpsModuleContent()'s own sub-pixel-radius
		// path always stamps a whole-pixel ring and carries a radius under
		// 1.0 as that ring's alpha instead of shrinking its geometry (see
		// that function's comment), so a "radius 0.25" outline still
		// reaches exactly 1px out, not 0.25px.
		// Rounded to a whole pixel: RenderText() truncates the WHOLE pen
		// position to a pixel before adding each glyph's (unrounded) X0/Y0,
		// so a fractional bearing here would otherwise carry a fractional
		// pen position through that truncation and land the ink a
		// sub-pixel off from the intended column/row, so there is nothing
		// to gain from keeping this sub-pixel-precise and a whole pixel to
		// lose from not rounding it.
		//
		// 2026-09-14: the ink is measured to the first row/column that can
		// actually show on screen, not to the glyph's metric box -- the
		// floor depends on how this configuration blends (FpsDisplay.h's
		// InkCoverageFloor() and the comment above it). With an outline
		// the outermost drawn pixel is the ring, i.e. the same glyph
		// bitmap shifted out by the radius, so the ring's own visible edge
		// is this floor applied to the same bitmap: one measurement covers
		// both, and EdgeShift() adds the radius as before.
		const int nInkFloor = fpsmath::InkCoverageFloor( bInvertedMode, L.bDrawOutline );
		const HorizDigitBearings &horizBearings = CachedWorstCaseDigitBearingsHoriz( pFont, flFontSize, nInkFloor );
		const InkExtent inkPinned = hudstyle::MeasureInkExtent( pFont, flFontSize, szInkRef, nInkFloor );
		const float flBearingLeft   = horizBearings.left;
		const float flBearingRight  = horizBearings.right;
		const float flBearingTop    = std::round( inkPinned.top );
		const float flBearingBottom = std::round( L.numSize.y - inkPinned.bottom );
		const float flOutlineGeomRadius = L.bDrawOutline ? std::max( L.flOutlineRadius, 1.0f ) : 0.0f;

		// fpsmath::EdgeShift (FpsDisplay.h) is the pure arithmetic under
		// test in tests/test_fps_counter.cpp; this just supplies the two
		// sides' own bearings per axis.
		const float flBearingHoriz = ( nHoriz == 0 ) ? flBearingLeft : flBearingRight;
		const float flBearingVert  = ( nVert  == 0 ) ? flBearingTop  : flBearingBottom;
		L.flEdgeShiftX = fpsmath::EdgeShift( nHoriz, flBearingHoriz, flOutlineGeomRadius );
		L.flEdgeShiftY = fpsmath::EdgeShift( nVert,  flBearingVert,  flOutlineGeomRadius );

		return L;
	}

	// Pixel font draw (hud-pixel-font.md): every lit font pixel is a scale x
	// scale square on whole screen pixels (AddRectFilled without rounding is not
	// anti-aliased). The black outline is each lit pixel's square grown by the
	// outline width, all drawn first and fully opaque, so overlaps cannot
	// darken; the fills (no two overlap) go on top with the text colour.
	// Opacity is the text colour's own alpha, as in the vector path.
	void hudstyle::DrawPixelText( ImDrawList *pDrawList, ImVec2 pos, const hudpixel::Step &step, const char *text, ImU32 color, int nOutline )
	{
		const hudpixel::Face &face = hudpixel::kFaces[step.face];
		const float x0 = std::round( pos.x );
		const float y0 = std::round( pos.y );
		const float flAdv = (float)hudpixel::Advance( step );
		const float flScale = (float)step.scale;
		const float flOut = (float)nOutline;

		for ( int nPass = nOutline > 0 ? 0 : 1; nPass < 2; nPass++ )
		{
			const char *p = text;
			for ( int nCell = 0; *p; nCell++ )
			{
				const char *const *rows = hudpixel::GlyphRows( step.face, hudpixel::DecodeUtf8( p ) );
				if ( !rows )
					continue; // no glyph: a blank cell
				for ( int r = 0; r < face.h; r++ )
					for ( int c = 0; c < face.w; c++ )
					{
						if ( rows[r][c] != '#' )
							continue;
						const float px = x0 + (float)nCell * flAdv + (float)c * flScale;
						const float py = y0 + (float)r * flScale;
						if ( nPass == 0 )
							pDrawList->AddRectFilled( ImVec2( px - flOut, py - flOut ), ImVec2( px + flScale + flOut, py + flScale + flOut ), IM_COL32( 0, 0, 0, 255 ) );
						else
							pDrawList->AddRectFilled( ImVec2( px, py ), ImVec2( px + flScale, py + flScale ), color );
					}
			}
		}
	}

	// Draws the FPS module's content into the box [origin, origin+boxSize).
	//
	// Outline and digits both go into the SAME layer, drawn in that order.
	// Inverted mode does not change that: alphamode.h's invert blend tells
	// the digits apart from the black outline by the marker in the texel
	// (see MeasureFpsModule()'s textColor note), so there is nothing to
	// split across two layers -- and splitting it was what broke the
	// inversion, see FpsDisplay_AddLayer().
	static void DrawFpsModuleContent( ImDrawList *pDrawList, ImVec2 origin, ImVec2 boxSize, const FpsModuleLayout &L )
	{
		const config::FpsDisplaySettings &cfg = s_Settings.fps_display;

		if ( L.bPixel )
		{
			hudstyle::DrawPixelText( pDrawList, ImVec2( origin.x + L.flTextOffsetX + L.flEdgeShiftX, origin.y + L.flEdgeShiftY ),
				L.pixelStep, L.szNum, L.textColor, L.nPixelOutline );
			return;
		}

		const ImVec2 rectMin = origin;
		// L.flTextOffsetX places the unpadded digits within the pinned
		// field width, on the side the anchor faces -- see
		// MeasureFpsModule()'s own comment. L.flEdgeShiftX/Y is the
		// 2026-09-07 margin fix's own correction (zero on a centred axis).
		const ImVec2 textPos( rectMin.x + L.flTextOffsetX + L.flEdgeShiftX,
		                       rectMin.y + L.flEdgeShiftY );

		hudstyle::DrawTextOutlined( pDrawList, gamescope::fonts::Get( gamescope::fonts::Style::Hero ), cfg.font_size,
			textPos, L.szNum, L.textColor, L.flOutlineRadius );
	}

	void hudstyle::DrawTextOutlined( ImDrawList *pDrawList, ImFont *pFont, float flFontSize, ImVec2 textPos, const char *text, ImU32 color, float flOutline )
	{
		// ---- outline --------------------------------------------------
		// The digits stamped again in black, offset onto a set of rings
		// around the real text position; the fill then covers the middle,
		// leaving a solid black stroke of L.flOutlineRadius px. This is
		// the technique injected overlays (RTSS, MangoHud) use, because it
		// reads over any background instead of only over a darker one. It
		// replaced the old single-offset drop shadow on 2026-09-03.
		//
		// Why rings rather than the four axis-aligned offsets this started
		// with: four offsets only look solid while the radius is about a
		// pixel. Past that they read as a cross with open diagonals. So
		// the ring spacing is capped at 1px (concentric rings out to the
		// radius) and each ring's stamps are spaced at most ~0.75px apart
		// along it, which is what keeps a 4px outline continuous instead
		// of dotted. A 1px outline still costs only its single 8-stamp
		// ring, so the small end stays as cheap and as crisp as before.
		//
		// Bug (2026-09-04): the outline read visibly offset up-left of the
		// digits, worse at a bigger font AND a bigger outline. Root cause is
		// NOT this ring's own geometry -- the stamp angles are a full,
		// evenly-spaced sweep (i in [0, nStamps) over the full 2*pi), so
		// their float positions are provably symmetric around textPos
		// (confirmed both analytically -- an n-point evenly spaced ring
		// always sums to its centre -- and empirically, rendering the real
		// embedded Geist Mono SemiBold font at this module's actual min/max
		// settings and diffing the outline's ink bbox against the fill's:
		// exactly `radius` px on all four sides, every time).
		//
		// The real cause is downstream, in ImFont::RenderText() itself
		// (imgui_draw.cpp's "Align to be pixel perfect": `x =
		// IM_TRUNC(x); y = IM_TRUNC(y);`). Every AddText() call -- each of
		// these stamps, and the plain fill draw below -- independently
		// floors its OWN position to a whole pixel before rendering.
		// Flooring does not distribute over adding a fractional offset:
		// floor(textPos + r) generally != floor(textPos) + r for a
		// non-integer r, so a stamp offset by, say, +2.6px can floor to a
		// *different* pixel than textPos's own floor plus 2.6 would
		// suggest -- while a stamp offset by -2.6px floors the other way.
		// That is a real, per-stamp, direction-dependent rounding bias
		// (candidate 1's "wrong rounding, biasing toward negative x/y"),
		// and it is exactly why a bigger outline radius (more, farther-
		// flung stamps, more chances for one to floor the "wrong" way) and
		// a bigger font (the same sub-pixel misalignment is a larger
		// fraction of a thinner stroke, and more visible on more glyph
		// pixels) both make it read as more offset -- even though the
		// ideal, unrounded stamp cloud was centred the whole time.
		//
		// Fix: round each stamp's *offset* from textPos to a whole pixel
		// before adding it. That makes every stamp's own IM_TRUNC an exact
		// no-op relative to textPos's (floor(a + integer) == floor(a) +
		// integer, always) -- so every stamp lands on precisely the same
		// pixel grid as the fill, by construction, for any textPos,
		// font size or radius, rather than by the luck of where textPos's
		// fractional part happened to land.
		// Bug (2026-09-04, part 2): rounding each stamp's offset to a whole
		// pixel (above) is exactly what makes outline 1 and outline 4 land
		// flush -- but below radius 0.5 every one of the 8 stamps on the
		// only ring rounds to (0, 0), lands on textPos itself, and is
		// painted over by the fill. So anything under outline_strength 0.5
		// drew nothing, where a sub-pixel outline used to draw a faint
		// one -- the slider's 0.25 step makes that a reachable, live
		// setting.
		//
		// The geometry that fixed the lean must not regress, so keep it:
		// a sub-pixel radius is not a smaller solid ring (there is no such
		// thing on a whole-pixel grid), it is a physically faint 1px ring.
		// Below radius 1, stamp the SAME whole-pixel radius-1 ring the
		// solid path would use at outline_strength 1, and carry the
		// fractional radius as the ring's alpha instead of its size. At
		// radius 1.0 that alpha is exactly 255 -- bit-for-bit the solid
		// path's own colour -- so the transition across 1.0px has no
		// visible jump, and outline_strength 1 and 4 take the untouched
		// `else` geometry and are byte-for-byte unchanged.
		//
		// This can't be misread as glyph fill under Inverted mode's
		// luma selector (alphamode.h's alpha_mode_invert): the outline is
		// always drawn in pure black onto this layer, and blending black
		// at ANY alpha only ever pulls the destination's RGB (and so its
		// luma) toward zero, never up -- so a faint outline cannot cross
		// smoothstep(0.25, 0.80, layerLuma) into invert-select territory
		// regardless of how low its alpha goes. No Inverted-mode special
		// case needed.
		if ( flOutline > 0.0f )
		{
			const bool bSubPixel = flOutline < 1.0f;
			const float flGeomRadius = bSubPixel ? 1.0f : flOutline;
			const ImU32 outlineColor = bSubPixel
				? IM_COL32( 0, 0, 0, (int)std::round( std::clamp( flOutline, 0.0f, 1.0f ) * 255.0f ) )
				: IM_COL32( 0, 0, 0, 255 );

			const int nRings = (int)std::ceil( flGeomRadius );
			for ( int nRing = 1; nRing <= nRings; nRing++ )
			{
				const float flRadius = flGeomRadius * (float)nRing / (float)nRings;
				const int nStamps = std::clamp( (int)std::ceil( 2.0f * 3.14159265f * flRadius / 0.75f ), 8, 48 );
				for ( int i = 0; i < nStamps; i++ )
				{
					const float flAngle = 2.0f * 3.14159265f * (float)i / (float)nStamps;
					const ImVec2 pos( textPos.x + std::round( std::cos( flAngle ) * flRadius ),
					                  textPos.y + std::round( std::sin( flAngle ) * flRadius ) );
					pDrawList->AddText( pFont, flFontSize, pos, outlineColor, text );
				}
			}
		}

		pDrawList->AddText( pFont, flFontSize, textPos, color, text );
	}

	// What Strip and Panel show: the number as the Number style formats it, and the
	// sensors' last values.
	static hudstyle::Values StyledValues( const FpsModuleLayout &L, bool bSample )
	{
		const config::FpsDisplaySettings &cfg = s_Settings.fps_display;
		const ImU32 accent = cfg.color_mode == "inverted" ? L.textColor
			: ImGui::ColorConvertFloat4ToU32( ModuleColorVec4( cfg.color_fps, gamescope::palette::kAccent, cfg.text_opacity ) );
		if ( bSample )
			return hudstyle::SampleValues( L.szNum, L.szPinned, accent );
		hudstyle::Values v;
		v.sFps = L.szNum;
		v.sFpsPinned = L.szPinned;
		v.numberColor = L.textColor;
		v.accentColor = accent;
		v.sensors = hudsensors::Read( hudstyle::WantedSources( cfg ) );
		return v;
	}

	// Phase 2 (2026-09-03): "Hide if FPS above X" -- persists across calls
	// so the hysteresis below is a real Schmitt trigger, not re-derived
	// from scratch every frame. See DrawReadout()'s own comment.
	static bool s_bHiddenForHighFps = false;

	// Scope reduction (2026-09-03): DrawReadout() used to measure and place
	// a fixed sequence of modules (Fps/Cpu/Gpu/Media) each against its own
	// entry in a resolved config::HudLayout. That whole framework (ModuleKind,
	// kModuleOrder, MeasureModule, ModulePlacement, ResolveModuleOrigin,
	// DrawModule, and the CPU/GPU/Media modules themselves) is gone -- there
	// is exactly one module now, placed by the plain anchor+margin model
	// above.
	// `io_display` is the OUTPUT size, passed in rather than read from
	// io.DisplaySize -- a habit from the retired split mode (2026-09-05 to
	// 2026-09-06), when the texture was twice the output's height; the two
	// are equal again now, and the parameter stays because it keeps this
	// function independent of the texture's shape.
	// `vCentre` is the readout box's own centre, in the same OUTPUT pixel space
	// as io_display (i.e. FrameInfo_t::invertSamplePos's own convention) --
	// the point the single-sample Inverted colour mode samples layer 0 at
	// (FpsDisplay_AddLayer()). {-1,-1} when nothing was drawn this frame
	// (hidden for high FPS): harmless, since there are then no digit pixels
	// for alphamode.h's marker to colour.
	// `flBottom` is the box's bottom edge, for what is drawn below it.
	struct ReadoutBox { ImVec2 vCentre{ -1.0f, -1.0f }; float flBottom = 0.0f; };

	static int s_nLastFps = 0, s_nLastOut = -1;     // the last reading, for the menu's picture
	static bool s_bLastGenerating = false;

	static ReadoutBox DrawReadout( ImVec2 io_display )
	{
		const ReadoutBox kNotDrawn{};

		const config::FpsDisplaySettings &cfg = s_Settings.fps_display;

		// Still called even while forced: keeps the smoothing/immediate
		// bookkeeping (and the lag-spike detector, which reads its own
		// frametime source independently) live, so releasing the force
		// resumes on a real reading instead of a stale one. See
		// s_nForcedFps's own comment.
		const DisplayRates rates = UpdateAndGetDisplayFps();
		// "FPS shown" (fps_display.fps_shown): "game" is the game's own rate,
		// "output" the rate sent to the display (frame-generated frames
		// included), "both" draws two numbers: "game > output" while generating
		// (rates.bGenerating, library signal + latch) and "game - output" otherwise. Hide-above compares against the game number in
		// Both mode (the number the user means by "my frame rate"), and
		// against the one shown number otherwise.
		const bool bOutputOnly = cfg.fps_shown == "output";
		const bool bPair = cfg.fps_shown == "both" && rates.bSwitchOn && s_nForcedFps < 0;
		const float flLiveDisplayFps = bOutputOnly ? rates.flOutput : rates.flGame;
		const float flDisplayFps = ( s_nForcedFps >= 0 ) ? (float)s_nForcedFps : flLiveDisplayFps;

		s_nLastFps = (int)std::lround( flDisplayFps );
		s_nLastOut = bPair ? std::max( (int)std::lround( rates.flOutput ), 0 ) : -1;
		s_bLastGenerating = rates.bGenerating;

		// ---- "Hide if FPS above X", with hysteresis (Phase 2) ----------
		// A plain "hidden = fps > X" flips every frame the reading sits on
		// either side of X, which at a stable framerate means real visible
		// flicker (float jitter alone crosses an exact threshold often).
		// This is a one-sided Schmitt trigger instead: once hidden, only
		// UNhides at or below X itself; while shown, only hides once fps
		// climbs kHideHysteresisFps PAST X. That keeps "hide above X"
		// meaning what it says (X is still the line moving from shown to
		// hidden requires crossing) while making the reverse crossing
		// require a further 5fps of margin, which is enough that ordinary
		// frame-to-frame variance right at the line can't retrigger it.
		if ( cfg.hide_above_enabled )
		{
			constexpr float kHideHysteresisFps = 5.0f;
			s_bHiddenForHighFps = s_bHiddenForHighFps
				? ( flDisplayFps > cfg.hide_above_fps )
				: ( flDisplayFps > cfg.hide_above_fps + kHideHysteresisFps );
		}
		else
		{
			s_bHiddenForHighFps = false; // re-enabling the switch always starts fresh, visible
		}

		if ( s_bHiddenForHighFps )
			return kNotDrawn; // frame rate is comfortably high -- draw nothing this frame

		const int nFps = (int)std::lround( flDisplayFps );

		ImDrawList *pDrawList = ImGui::GetBackgroundDrawList();

		// nHoriz/nVert decide which side(s) of the pinned-width box the
		// digits hug (and, since 2026-09-07, which side(s) get the margin
		// correction) -- see MeasureFpsModule()'s own
		// comment. ResolveAnchoredOrigin() re-parses the same anchor string
		// for the box's own placement.
		int nVert = 0, nHoriz = 2;
		ParsePlacement( cfg.anchor, nVert, nHoriz );

		const config::FpsMargins margin = config::FpsMarginsOf( cfg );   // both edges, from the outermost drawn pixel
		const FpsModuleLayout L = MeasureFpsModule( nFps, s_nLastOut, rates.bGenerating, nVert, nHoriz );

		// Strip and Panel: laid out and drawn by HudStyles.cpp, placed by one rule for
		// all nine positions (hudlayout::PlaceAxis). Number stays below, untouched.
		if ( hudstyle::FromString( cfg.style ) != hudstyle::Style::Number )
		{
			const hudstyle::Hud hud( cfg, StyledValues( L, s_nForcedFps >= 0 ), nHoriz );
			const ImVec2 size = hud.Size();
			if ( size.x <= 0.0f )
				return kNotDrawn;
			const ImVec2 at( hudlayout::PlaceAxis( nHoriz, io_display.x, size.x, (float)margin.x ),
			                 hudlayout::PlaceAxis( nVert, io_display.y, size.y, (float)margin.y ) );
			hud.Draw( pDrawList, at );
			// The Inverted sample point stays on the screen, also under a HUD larger than it.
			return { ImVec2( std::min( at.x + size.x * 0.5f, io_display.x - 1.0f ), std::min( at.y + size.y * 0.5f, io_display.y - 1.0f ) ), at.y + size.y };
		}

		// The box is the pinned text field itself -- it used to be that
		// plus backdrop_padding on every side, which the draw origin then
		// added back in; both went with the backdrop (2026-09-09), and the
		// two cancelled exactly, so the digits land where they always did.
		const ImVec2 boxSize( L.flContentWidth, L.flContentHeight );
		const ImVec2 origin = ResolveAnchoredOrigin( cfg.anchor, (float)margin.x, (float)margin.y, boxSize, io_display );

		// Bottom-anchored placements (bottom-left/-centre/-right) sat 1px
		// above the true bottom edge at margin 0. 2026-09-28 first tried
		// fixing this by re-measuring the ink bearing off the actual drawn
		// digits every frame instead of the pinned '0'-run reference --
		// reverted the same day (see MeasureFpsModule()'s bearing comment
		// and fps-display.md's "Margin" section) because it made the
		// readout's position change by a pixel whenever the displayed
		// value changed, which the user called "definitely wrong". Their
		// own fix, verbatim: "The way it was previously was almost right,
		// you just had to add a single pixel offset, hardcoded, no logic
		// changes needed." So: a constant, value-independent nudge, bottom
		// anchors only.
		//
		// The gap is an EMPTY pixel row inside the box, below the ink --
		// the box itself is exactly `boxSize.y` tall and already sits flush
		// against ResolveAnchoredOrigin()'s own bound
		// (`ioDisplay.y - boxSize.y`) at margin 0, so nudging `origin.y`
		// down and then re-clamping to that SAME bound (as a first cut of
		// this fix did) just clamps the nudge straight back out -- nothing
		// moves. The fix has to widen the bound by the nudge amount, i.e.
		// deliberately let the box's own bottom edge sit 1px past the
		// screen edge, since it is that empty row -- not the box's
		// position -- that needs to leave the visible area.
		//
		// KEPT AS-IS through the 2026-09-29 horizontal-only fix above: the
		// user, immediately before that task, on this exact axis --
		// "The FPS display looks perfectly fine" -- and that task's own
		// report was specifically the SIDE ("the one pixel gap towards the
		// side"). An earlier cut of that fix extended the worst-case-digit
		// scan to top/bottom too and dropped this nudge; caught in review
		// before merge because it reopened this approved behaviour (a
		// leading/trailing digit set without an '8' in it landed with a
		// fresh 1px bottom gap the approved nudge did not have) -- reverted
		// back to exactly this block, unchanged since 7d5c689.
		constexpr float kBottomAnchorNudgePx = 1.0f;
		const ImVec2 nudgedOrigin = ( nVert == 2 && !L.bPixel )
			? ImVec2( origin.x, std::min( origin.y + kBottomAnchorNudgePx, std::max( 0.0f, io_display.y - boxSize.y ) + kBottomAnchorNudgePx ) )
			: origin;

		DrawFpsModuleContent( pDrawList, nudgedOrigin, boxSize, L );

		return { ImVec2( nudgedOrigin.x + boxSize.x * 0.5f, nudgedOrigin.y + boxSize.y * 0.5f ), nudgedOrigin.y + boxSize.y };
	}

	// What a draw would put in the texture. `Why:` the texture is drawn on the general
	// queue, the one the game renders on, and the composite (compute queue) waits for
	// that draw. A new draw every paint made every paint queue behind whatever the game
	// had in flight there, see frame-generation.md; a HUD that did not change has nothing
	// to wait for.
	static uint64_t HashDrawData( const ImDrawData *pData, uint64_t ulSeed )
	{
		uint64_t ulHash = ulSeed;
		auto Mix = [ &ulHash ]( const void *p, size_t cb )
		{
			ulHash = ulHash * 0x9E3779B97F4A7C15ull ^ std::hash<std::string_view>{}( std::string_view( (const char *)p, cb ) );
		};
		for ( const ImDrawList *pList : pData->CmdLists )
		{
			Mix( pList->VtxBuffer.Data, size_t( pList->VtxBuffer.Size ) * sizeof( ImDrawVert ) );
			Mix( pList->IdxBuffer.Data, size_t( pList->IdxBuffer.Size ) * sizeof( ImDrawIdx ) );
			Mix( pList->CmdBuffer.Data, size_t( pList->CmdBuffer.Size ) * sizeof( ImDrawCmd ) );
		}
		return ulHash | 1;
	}

	// Draws the current ImGui frame into slot nSlot (s_Rotation.Target(): no earlier draw is
	// in flight). Never waits on the CPU.
	static bool RenderAndSubmit( int nSlot )
	{
		DrainPrevSubmission();   // returns at once: it only frees the finished command buffer

		CVulkanTexture *pTexture = s_pOverlayTextures[ nSlot ].get();

		if ( !g_device.vk.CmdBeginRendering || !g_device.vk.CmdEndRendering )
		{
			s_FpsLog.errorf( "vkCmdBeginRendering/vkCmdEndRendering not available on this device" );
			return false;
		}

		auto cmdBuffer = g_device.generalCommandBuffer();
		if ( !cmdBuffer )
			return false;

		// Issue #22: this frame's LOAD_OP_CLEAR must come after the composite that last
		// sampled this texture. Normally long finished (Target() asks); the dependency is
		// the memory barrier for it, and the wait when there was no other picture.
		if ( s_Rotation.ReadPoint( nSlot ) )
			cmdBuffer->AddDependency( s_pReadDoneSemaphore, s_Rotation.ReadPoint( nSlot ) );

		VkCommandBuffer rawCmdBuffer = cmdBuffer->rawBuffer();

		if ( s_bTextureNeedsInitialBarrier[ nSlot ] )
		{
			VkImageMemoryBarrier barrier = {
				.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
				.srcAccessMask = 0,
				.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
				.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
				.newLayout = VK_IMAGE_LAYOUT_GENERAL,
				.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
				.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
				.image = pTexture->vkImage(),
				.subresourceRange = {
					.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
					.levelCount = 1,
					.layerCount = 1,
				},
			};
			g_device.vk.CmdPipelineBarrier( rawCmdBuffer,
				VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
				0, 0, nullptr, 0, nullptr, 1, &barrier );
			s_bTextureNeedsInitialBarrier[ nSlot ] = false;
		}

		// Apply Scaling's stretched crosshair raster: cleared-and-copied
		// straight into THIS texture, in this command buffer, before the
		// render pass -- which then LOADs instead of clearing, so the
		// readout still draws over the crosshair. Here and not in
		// Crosshair_Draw() because the copy has to be outside the render
		// pass, after DrainPrevSubmission() (so its staging buffer is free
		// to be rewritten) and after the initial layout barrier above.
		// Why a copy and not an ImGui image quad: see
		// crosshair::ResampleToOutput() -- everything ImGui draws goes
		// through its SRC_ALPHA blend, which is what crushed the stretched
		// crosshair's soft edges.
		const bool bCrosshairInTexture = Crosshair_RecordUpload( cmdBuffer.get(), pTexture );

		VkRenderingAttachmentInfo colorAttachment = {
			.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
			.imageView = pTexture->srgbView(),
			.imageLayout = VK_IMAGE_LAYOUT_GENERAL,
			.loadOp = bCrosshairInTexture ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR,
			.storeOp = VK_ATTACHMENT_STORE_OP_STORE,
			.clearValue = { .color = { .float32 = { 0.0f, 0.0f, 0.0f, 0.0f } } },
		};

		VkRenderingInfo renderingInfo = {
			.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
			.renderArea = { { 0, 0 }, { s_uTextureWidth, s_uTextureHeight } },
			.layerCount = 1,
			.colorAttachmentCount = 1,
			.pColorAttachments = &colorAttachment,
		};

		g_device.vk.CmdBeginRendering( rawCmdBuffer, &renderingInfo );
		ImGui_ImplVulkan_RenderDrawData( ImGui::GetDrawData(), rawCmdBuffer );
		g_device.vk.CmdEndRendering( rawCmdBuffer );

		const uint64_t ulSignalPoint = ++s_ulSignalCounter;
		cmdBuffer->AddSignal( s_pTimelineSemaphore, ulSignalPoint );

		g_device.submitInternal( cmdBuffer.get() );

		s_pPrevCmdBuffer = std::move( cmdBuffer );
		s_ulPrevSignalPoint = ulSignalPoint;
		s_bHasPrevSubmission = true;

		s_Rotation.Drawn( nSlot, ulSignalPoint );
		s_ulDraws.fetch_add( 1, std::memory_order_relaxed );

		return true;
	}

	// Where this frame's crosshair goes: the centre of the game's on-screen
	// rect, not the output's, so a letterboxed or offset game still gets the
	// crosshair on the game. paint_all() has already pushed the base plane
	// as layer 0 by the time this runs, and Layer_t's offset/scale ARE the
	// mapping the composite shader samples it with (composite.h's
	// sampleLayerEx: texcoord = (outputPixel + offset) * scale), so the
	// base's on-screen rect is [-offset, -offset + texSize / scale) in
	// output pixels. The "output pixels per game pixel" factor Apply
	// Scaling wants divides that on-screen size by the game's own buffer
	// size (g_uBaseLayerSourceWidth/Height, published by
	// paint_window_commit()) rather than by the texture's, because layer
	// 0's texture may already be gamescope's pre-emptively upscaled copy.
	// Falls back to the output centre at 1:1 when there is no base plane
	// this frame (nothing focused yet).
	static CrosshairFrame ResolveCrosshairFrame( const FrameInfo_t *pFrameInfo )
	{
		CrosshairFrame frame;
		frame.flCenterX = (float)g_nOutputWidth * 0.5f;
		frame.flCenterY = (float)g_nOutputHeight * 0.5f;

		if ( pFrameInfo->layers.count() > 0 )
		{
			const FrameInfo_t::Layer_t &base = pFrameInfo->layers.get( 0 );
			if ( base.zpos == (int)g_zposBase && base.tex && base.scale.x > 0.0f && base.scale.y > 0.0f )
			{
				const float flOnScreenW = (float)base.tex->width() / base.scale.x;
				const float flOnScreenH = (float)base.tex->height() / base.scale.y;
				frame.flCenterX = -base.offset.x + flOnScreenW * 0.5f;
				frame.flCenterY = -base.offset.y + flOnScreenH * 0.5f;
				// The reference is the game's own buffer size, or the
				// crosshair's "Scale from" size (Crosshair_ScaleReference).
				const crosshair::ScaleRef ref = Crosshair_ScaleReference( g_uBaseLayerSourceWidth, g_uBaseLayerSourceHeight );
				if ( ref.uWidth > 0 && ref.uHeight > 0 )
				{
					frame.flGamePixelScaleX = crosshair::RefPixelScale( flOnScreenW, ref.uWidth );
					frame.flGamePixelScaleY = crosshair::RefPixelScale( flOnScreenH, ref.uHeight );
					// Apply Scaling's raster path draws at this size and
					// positions its quad from the centre + this size + the
					// scale above (crosshair::ScaledQuad).
					frame.uGameWidth = ref.uWidth;
					frame.uGameHeight = ref.uHeight;
				}
			}
		}
		return frame;
	}

	void FpsDisplay_AddLayer( FrameInfo_t *pFrameInfo )
	{
		EnsureConfigLoaded();

		// This layer carries two independently switchable things: the FPS
		// readout and the crosshair (Overlay/Crosshair.cpp). It exists when
		// EITHER is on -- the crosshair must draw with the readout off --
		// and not at all when neither is, so a run with both off never
		// creates an ImGui context, a texture or a layer (the same
		// "nothing enabled -> no layer" guarantee this file always gave).
		const bool bReadout = s_Settings.fps_display.enabled;
		const bool bCrosshair = Crosshair_IsEnabled();
		const bool bFgStats = fgstats::Wanted();   // the frame generation stats block (FgStats.cpp), not part of the HUD
		// True Sens's lasting recording hint (TrueSensHud.cpp): the layer must exist while a recording runs even
		// with everything above off. When the recording stops and nothing else is on, the early return below
		// stops submitting the layer at all, so the hint cannot linger.
		const bool bTrueSens = gamescope::TrueSens_RecordingActive();
		// With the Number style (or no HUD) a game's frames are not recorded at all.
		hudsensors::SetRecording( bReadout && hudstyle::FromString( s_Settings.fps_display.style ) != hudstyle::Style::Number );
		s_bTrueSensForTimer.store( bTrueSens, std::memory_order_relaxed );
		s_nPushedSlot = -1;
		if ( !bReadout && !bCrosshair && !bFgStats && !bTrueSens )
		{
			s_ulElements = 0;   // switched on again, the old pictures are not shown
			s_bPictureWaiting.store( false, std::memory_order_relaxed );
			return;
		}

		// Idle-client keepalive lives entirely in the background repaint-
		// timer thread now (EnsureConfigLoaded -> EnsureRepaintTimerThread)
		// -- see that thread's own comment for why a per-paint request here
		// can't sustain a slower-than-vblank cadence by itself.

		if ( g_nOutputWidth == 0 || g_nOutputHeight == 0 )
			return;

		// See the file-level comment: always explicitly save/restore the
		// current ImGui context around this whole pass, since
		// SettingsOverlay.cpp's own calls assume nothing else touches it.
		ImGuiContext *pPrevContext = ImGui::GetCurrentContext();
		auto RestoreContext = [pPrevContext] { ImGui::SetCurrentContext( pPrevContext ); };

		EnsureImguiInit();
		if ( !s_bImguiInitialized )
			return; // EnsureImguiInit() already restored pPrevContext on failure

		ImGui::SetCurrentContext( s_pImguiContext );

		const bool bInvertedMode = bReadout && s_Settings.fps_display.color_mode == "inverted";

		// One output-sized texture and ONE layer in every combination
		// (2026-09-06). Inverted text colour puts the layer in
		// ALPHA_BLENDING_MODE_INVERT, whose shader (alphamode.h) tells the
		// digits apart from everything else by a marker the readout encodes
		// into the texel (magenta digits, G == 0 -- see MeasureFpsModule()'s
		// textColor note), so the crosshair can share the layer in any
		// colour: it only has to keep a non-zero G, which Crosshair.cpp
		// does by nudging 0 to 1 when asked (bReserveInvertMarker), and the
		// texture goes to 16 bits per channel for exactly that pairing so
		// the nudge survives premultiplication at low opacity
		// (ResolveTextureFormat()).
		//
		// This retired the "split mode" of 2026-09-05: the readout in the
		// top half and the crosshair in the bottom half of a double-height
		// texture, pushed as two Layer_t's (INVERT, then COVERAGE) because
		// the shader's old brightness selector could not tell a white digit
		// from a white crosshair. That spent one of the six layer slots
		// (k_nMaxLayers) on a HUD, and a busy frame (base + override +
		// external overlay + Steam overlay + cursor + mura is already six)
		// could drop the crosshair, or the whole HUD, for it.
		const bool bCrosshairSharesInvert = bInvertedMode && bCrosshair;

		if ( !EnsureTexture( g_nOutputWidth, g_nOutputHeight, ResolveTextureFormat( bInvertedMode, bCrosshair ) ) )
		{
			RestoreContext();
			return;
		}

		const uint64_t ulNowNanos = get_time_in_nanos();
		float flDeltaTime = s_ulLastFrameTimeNanos == 0
			? ( 1.0f / 60.0f )
			: float( ulNowNanos - s_ulLastFrameTimeNanos ) / 1e9f;
		s_ulLastFrameTimeNanos = ulNowNanos;
		flDeltaTime = std::clamp( flDeltaTime, 1.0f / 1000.0f, 1.0f );

		ImGuiIO &io = ImGui::GetIO();
		io.DisplaySize = ImVec2( (float)s_uTextureWidth, (float)s_uTextureHeight );
		io.DeltaTime = flDeltaTime;

		ImGui_ImplVulkan_NewFrame();
		ImGui::NewFrame();

		// Crosshair first, readout second, both into the background draw
		// list: if the readout is anchored dead centre it sits over the
		// crosshair rather than under it.
		bool bCrosshairAnimating = false;
		if ( bCrosshair && !LoadedEvent_CoversMiddle() )   // the icon stands there while the program says hello
		{
			CrosshairFrame frame = ResolveCrosshairFrame( pFrameInfo );
			frame.bReserveInvertMarker = bCrosshairSharesInvert;
			bCrosshairAnimating = Crosshair_Draw( ImGui::GetBackgroundDrawList(), frame, ulNowNanos );
		}
		// The readout box's own centre, in output pixel space -- the single-
		// sample Inverted colour mode's sample point (below). {-1,-1} (the
		// default) is never used as a real point: it only survives to the
		// layer push below when bReadout is false, and bInvertedMode
		// implies bReadout (its own definition, above), so a real Inverted-
		// mode layer always overwrites it with DrawReadout()'s real answer.
		ReadoutBox readout;
		if ( bReadout )
			readout = DrawReadout( ImVec2( (float)g_nOutputWidth, (float)g_nOutputHeight ) );
		if ( bFgStats )
		{
			// Below a top-left readout, never over it.
			float flYOffset = 0.0f;
			int nVert = 0, nHoriz = 2;
			ParsePlacement( s_Settings.fps_display.anchor, nVert, nHoriz );
			if ( nVert == 0 && nHoriz == 0 )
				flYOffset = readout.flBottom;
			fgstats::Draw( ImGui::GetBackgroundDrawList(), (float)g_nOutputWidth, (float)g_nOutputHeight, flYOffset );
		}

		if ( bTrueSens )
		{
			// Top centre; below a top-centre readout, never over it.
			float flYOffset = 0.0f;
			int nVert = 0, nHoriz = 2;
			ParsePlacement( s_Settings.fps_display.anchor, nVert, nHoriz );
			if ( nVert == 0 && nHoriz == 1 )
				flYOffset = readout.flBottom;
			gamescope::TrueSens_DrawHud( ImGui::GetBackgroundDrawList(), (float)g_nOutputWidth, (float)g_nOutputHeight, flYOffset );
		}

		ImGui::Render();

		const uint64_t ulHash = HashDrawData( ImGui::GetDrawData(),
			Crosshair_RasterGeneration() ^ ( gamescope::TrueSens_ReferenceGeneration() * 0x9E3779B97F4A7C15ull ) );

		// A picture with other elements in it (the crosshair just switched off, say) is
		// wrong rather than late: drop it and wait for the new one.
		const uint64_t ulElements = 1u | uint32_t( bReadout ) << 1 | uint32_t( bCrosshair ) << 2 | uint32_t( bFgStats ) << 3
			| uint32_t( bTrueSens ) << 4 | uint32_t( bInvertedMode ) << 5;
		if ( ulElements != s_ulElements )
		{
			s_ulElements = ulElements;
			s_Rotation.Invalidate();
			s_ulDrawnHash = 0;
		}
		// A game that delivers no frames has none to hold up: its repaints (a changed
		// setting, a screenshot) wait and show what was just drawn.
		static uint64_t s_ulSeenCommits = 0, s_ulSeenCommitNs = 0;
		const uint64_t ulCommits = g_ulAppCommitCount.load( std::memory_order_relaxed );
		if ( ulCommits != s_ulSeenCommits )
		{
			s_ulSeenCommits = ulCommits;
			s_ulSeenCommitNs = ulNowNanos;
		}
		const bool bIdle = ulNowNanos - s_ulSeenCommitNs >= fpsmath::kGameRunningNs;

		// Low-latency output off: every paint shows the newest picture and waits for its
		// draw, as before the rotation. Safe to switch with a draw in flight.
		const bool bWait = bIdle || !cv_ritz_low_latency_output;

		// Waiting happens only then, and with no picture at all (first frame, resize,
		// elements changed): on the CPU for a draw still in flight, on the GPU for the new one.
		if ( s_Rotation.Empty() || bWait )
			DrainPrevSubmission();

		uint64_t ulDrawDone = CompletedValue( s_pTimelineSemaphore );
		if ( ulHash != s_ulDrawnHash )
		{
			const int nTarget = s_Rotation.Target( ulDrawDone, CompletedValue( s_pReadDoneSemaphore ) );
			if ( nTarget >= 0 && RenderAndSubmit( nTarget ) )
			{
				s_ulDrawnHash = ulHash;
				ulDrawDone = CompletedValue( s_pTimelineSemaphore );
			}
		}

		RestoreContext();

		const int nShown = s_Rotation.Shown( bWait ? UINT64_MAX : ulDrawDone );
		const bool bLate = ulHash != s_ulDrawnHash || ( nShown >= 0 && s_Rotation.InFlight( ulDrawDone ) && s_Rotation.DrawPoint( nShown ) <= ulDrawDone );
		s_bPictureWaiting.store( bLate, std::memory_order_relaxed );
		if ( bLate )
			s_ulLatePaints.fetch_add( 1, std::memory_order_relaxed );
		if ( nShown < 0 )
			return;

		// While the right-click hide animation is moving, every frame needs
		// a successor -- requested from the paint itself, since a 200ms
		// animation at the timer thread's 500ms keepalive cadence is not an
		// animation. (Smoothing's glide gets the same per-frame cadence a
		// different way: the timer thread's fast ticks while s_bGliding.)
		// A static crosshair (idle, or fully hidden) asks for nothing.
		if ( bCrosshairAnimating )
			force_repaint();

		// ponytail: relies on the same paint_all()-level bValidContents
		// precondition SettingsOverlay.h documents at
		// SettingsOverlay_AddLayer() -- not re-derived here since it's
		// shared paint_all() behaviour, not specific to this feature.
		// The open menu hides it (cut by the window's edge it only disturbs), and shows it again
		// whenever it makes way for the game.
		const float flLeft = 1.0f - SettingsOverlay_Covers();
		if ( flLeft <= 0.0f )
			return;
		FrameInfo_t::Layer_t *layer = pFrameInfo->layers.push();
		if ( !layer )
		{
			// superdoc/planning/requests-2026-09-05-round2.md item 2: was a
			// silent drop -- log it, rate-limited.
			static uint32_t s_nDropped = 0;
			if ( ( ++s_nDropped % 600 ) == 1 )
				s_FpsLog.warnf( "HUD layer dropped: layer budget full (%d/%d), %u drop(s) so far",
				                 pFrameInfo->layers.count(), k_nMaxLayers, s_nDropped );
			return; // out of layer slots this frame
		}

		// The HUD layer sits BELOW the Shell (g_zposFpsDisplay <
		// g_zposSettingsOverlay, steamcompmgr.hpp) since the 2026-09-03
		// reorder -- the user wants the settings panel drawn over the HUD,
		// not the other way round.
		s_nPushedSlot = nShown;
		layer->tex = s_pOverlayTextures[ nShown ];
		layer->zpos = g_zposFpsDisplay;
		layer->offset = { 0.0f, 0.0f };
		layer->scale = { 1.0f, 1.0f };
		layer->opacity = flLeft;
		layer->filter = GamescopeUpscaleFilter::LINEAR;
		layer->blackBorder = false;
		layer->applyColorMgmt = false;
		layer->ctm = nullptr;
		layer->hdr_metadata_blob = nullptr;
		layer->colorspace = GAMESCOPE_APP_TEXTURE_COLORSPACE_SRGB;

		if ( bInvertedMode )
		{
			// ONE layer carries the whole readout, outline included, and
			// the crosshair: alphamode.h's alpha_mode_invert
			// separates the digits (drawn opaque magenta, G == 0) from
			// everything else (which keeps G > 0, or is black) by that
			// marker, and blends the rest exactly as
			// ALPHA_BLENDING_MODE_COVERAGE would.
			//
			// It was briefly split into two layers -- a normal backdrop +
			// outline layer with an invert-blended glyph layer above it --
			// and that is what broke Inverted mode on 2026-09-03. A blend
			// that reads the destination cannot sit above another layer
			// covering the same pixels: the lower layer had already
			// painted the backdrop and the black outline over the game
			// exactly where the digits land, so the invert inverted the
			// HUD's own dark pixels and the digits came out a constant
			// near-white no matter what the game was showing. Keep this in
			// one layer.
			layer->eAlphaBlendingMode = ALPHA_BLENDING_MODE_INVERT;
			// A single sample of layer 0 still only happens inside a real
			// compute-composite dispatch, so the frame MUST go through the
			// full path -- see bNeedsDestinationBlend's own comment in
			// rendervulkan.hpp (its name predates the 2026-09-27 redesign;
			// its job -- force full composite -- did not change).
			pFrameInfo->bNeedsDestinationBlend = true;
			pFrameInfo->invertSamplePos = { readout.vCentre.x, readout.vCentre.y };
		}
		else
		{
			layer->eAlphaBlendingMode = ALPHA_BLENDING_MODE_COVERAGE; // straight (non-premultiplied) alpha, same reasoning as SettingsOverlay's own layer
		}
	}

	// See FpsDisplay.h. Mirrors FpsDisplay_AddLayer()'s setup half exactly
	// -- same context save/restore, same EnsureImguiInit/EnsureTexture, same
	// NewFrame/Render/RenderAndSubmit -- and then STOPS: no
	// pFrameInfo->layers.push(). That last point is the whole contract. A
	// pushed layer would make this frame composite the warm-up texture, and
	// (worse) a second layer on the stack every frame forces the full
	// composite path for every frame after -- the layer budget note in
	// superdoc/features/fps-display.md.
	void FpsDisplay_WarmUp()
	{
		static bool s_bWarmedUp = false;
		if ( s_bWarmedUp )
			return;

		EnsureConfigLoaded();
		// An off HUD creates no context and no texture -- this file's
		// standing "nothing enabled -> nothing allocated" guarantee -- so
		// there is nothing to warm. Switching it on later pays the one-time
		// cost on that first frame, same as before this existed. Not
		// latched: if the HUD is turned on before the first game frame, the
		// next call still gets to warm it.
		if ( !s_Settings.fps_display.enabled )
			return;
		if ( g_nOutputWidth == 0 || g_nOutputHeight == 0 )
			return; // output size not known yet -- try again on the next call

		ImGuiContext *pPrevContext = ImGui::GetCurrentContext();

		EnsureImguiInit();
		s_bWarmedUp = true; // one shot either way: EnsureImguiInit() never retries a failed init, and a successful one needs no second pass
		if ( !s_bImguiInitialized )
			return; // EnsureImguiInit() already restored pPrevContext

		ImGui::SetCurrentContext( s_pImguiContext );

		if ( !EnsureTexture( g_nOutputWidth, g_nOutputHeight,
		                     ResolveTextureFormat( s_Settings.fps_display.color_mode == "inverted", Crosshair_IsEnabled() ) ) )
		{
			ImGui::SetCurrentContext( pPrevContext );
			return;
		}

		ImGuiIO &io = ImGui::GetIO();
		io.DisplaySize = ImVec2( (float)s_uTextureWidth, (float)s_uTextureHeight );
		io.DeltaTime = 1.0f / 60.0f;

		ImGui_ImplVulkan_NewFrame();
		ImGui::NewFrame();

		// The readout draws digits and nothing else (MeasureFpsModule /
		// DrawFpsModuleContent: the fill and every outline stamp are the
		// same digit string in the same Hero face at cfg.font_size), and
		// ImGui 1.92 bakes glyphs per (font, size) -- so this is exactly the
		// set the first real frame would otherwise bake, no more. The
		// crosshair (Crosshair.cpp) draws rects only and has no glyphs to
		// warm. Opaque colour on purpose: AddText() early-outs on alpha 0
		// and would bake nothing. Nothing reaches the screen -- no layer is
		// pushed -- and the next real frame's LOAD_OP_CLEAR wipes it. A
		// later font-size change bakes a new size on its first frame; that
		// one hitch is accepted (a slider release, not game start).
		ImFont *pFont = gamescope::fonts::Get( gamescope::fonts::Style::Hero );
		ImGui::GetBackgroundDrawList()->AddText( pFont, s_Settings.fps_display.font_size, ImVec2( 0.0f, 0.0f ), IM_COL32_WHITE, "0123456789" );
		if ( hudstyle::FromString( s_Settings.fps_display.style ) != hudstyle::Style::Number )
		{
			hudstyle::WarmGlyphs( s_Settings.fps_display, ImGui::GetBackgroundDrawList() );
			// The first call looks for every sensor (sysfs reads): here, not in a paint.
			hudsensors::Available( hudsensors::Source::CpuLoad );
		}

		ImGui::Render();
		// ImGui_ImplVulkan_RenderDrawData() in here performs the atlas
		// upload (ImGui_ImplVulkan_UpdateTexture -> vkQueueWaitIdle) that
		// this function exists to pre-pay. The picture itself is not one to
		// show, so it is invalidated at once.
		const int nTarget = s_Rotation.Target( CompletedValue( s_pTimelineSemaphore ), CompletedValue( s_pReadDoneSemaphore ) );
		if ( nTarget >= 0 )
			RenderAndSubmit( nTarget );
		s_Rotation.Invalidate();
		s_ulDrawnHash = 0;

		// Deliberately no layers.push() -- see the function comment.

		ImGui::SetCurrentContext( pPrevContext );
	}

	void FpsDisplay_WaitForRender( CVulkanCmdBuffer *pComputeCmdBuffer )
	{
		if ( s_nPushedSlot < 0 )
			return;

		// The sampled picture's draw is complete (except on the very first one), so this
		// stalls nothing; it is what makes the general queue's writes visible here.
		pComputeCmdBuffer->AddDependency( s_pTimelineSemaphore, s_Rotation.DrawPoint( s_nPushedSlot ) );

		// Issue #22 return half -- see s_pReadDoneSemaphore.
		s_nReadingSlot = s_nPushedSlot;
		s_ulPendingReadDonePoint = ++s_ulReadDoneCounter;
		pComputeCmdBuffer->AddSignal( s_pReadDoneSemaphore, s_ulPendingReadDonePoint );
	}

	// Called by vulkan_composite() once the compute submission is actually on
	// the queue: only now may the slot be waited for. See SettingsOverlay.cpp's
	// SettingsOverlay_CommitReads() for why this must happen here and not at
	// record time.
	void FpsDisplay_CommitReads()
	{
		if ( !s_ulPendingReadDonePoint )
			return;

		s_Rotation.Read( s_nReadingSlot, s_ulPendingReadDonePoint );
		s_ulPendingReadDonePoint = 0;
	}

	void FpsDisplay_TakeDrawStats( uint64_t &ulDraws, uint64_t &ulLatePaints )
	{
		ulDraws = s_ulDraws.exchange( 0, std::memory_order_relaxed );
		ulLatePaints = s_ulLatePaints.exchange( 0, std::memory_order_relaxed );
	}

	// -------------------------------------------------------------------
	// The HUD AREA (E2, P3 part C) -- the settings half of this file.
	//
	// Scope reduction (2026-09-03): this used to declare seven module
	// switches, a "hud.edit_layout" drag-editor action, per-module colour
	// overrides, and Diagnostics/Statistics groups full of graphs -- all
	// gone along with the profiler modules and the named-layout system they
	// depended on (see this file's header comment). Phase 1 left this tab
	// deliberately minimal: Show HUD, placement (anchor + margins), and font
	// size. Phase 2 (2026-09-03, this block) rebuilds it to the user's own
	// spec on top of that -- see superdoc/features/fps-display.md.
	//
	// Little helpers that turn FpsDisplaySettings' stored strings into the
	// small int a Choice row binds to, and back -- same shape as
	// ParsePlacement/ComposePlacement above, kept file-local since nothing
	// outside this settings block needs them.
	// -------------------------------------------------------------------

	namespace
	{
		// update_mode's string<->int lives in fpsmath (FpsDisplay.h) so the
		// legacy "per_second" -> Smoothing mapping is unit-tested; only the
		// option labels are here. Two modes since 2026-09-05.
		constexpr ui::Option kUpdateModeOptions[] = {
			{ 0, "Smoothing" },
			{ 1, "Immediate" },
		};

		constexpr ui::Option kFpsShownOptions[] = {
			{ 0, "Game" },
			{ 1, "Frame gen" },
			{ 2, "Game + FG" },
		};

		int FontToInt( const std::string &s ) { return s == "3x5" ? 1 : s == "5x7" ? 2 : 0; }
		const char *FontFromInt( int n ) { return n == 1 ? "3x5" : n == 2 ? "5x7" : "current"; }
		constexpr ui::Option kStyleOptions[] = { { 0, "Number" }, { 1, "Strip" }, { 2, "Panel" } };
		constexpr ui::Option kFontOptions[] = { { 0, "Current" }, { 1, "3x5" }, { 2, "5x7" } };

		int ColorModeToInt( const std::string &s ) { return s == "inverted" ? 1 : 0; }
		const char *ColorModeFromInt( int n ) { return n == 1 ? "inverted" : "fixed"; }
		constexpr ui::Option kColorModeOptions[] = {
			{ 0, "Fixed" },
			{ 1, "Inverted" },
		};
	}

	// ---- the menu's picture of the HUD (HudPreview.h) ----------------------------
	// The HUD measures only while it is on. The menu's pictures want the real rate also while it is
	// off: measured here then, once for each picture of the menu, and not at all with the menu closed.
	static void MeasureForPreview()
	{
		static int s_nFrame = -1;
		if ( s_Settings.fps_display.enabled || s_nForcedFps >= 0 || s_nFrame == ImGui::GetFrameCount() )
			return;
		s_nFrame = ImGui::GetFrameCount();
		const DisplayRates r = UpdateAndGetDisplayFps();
		s_bGliding.store( false, std::memory_order_relaxed );     // there is no HUD to repaint
		s_nLastFps = (int)std::lround( s_Settings.fps_display.fps_shown == "output" ? r.flOutput : r.flGame );
		s_nLastOut = r.bSwitchOn ? std::max( (int)std::lround( r.flOutput ), 0 ) : -1;
		s_bLastGenerating = r.bGenerating;
	}
	static FpsModuleLayout PreviewLayout()
	{
		MeasureForPreview();
		const bool bBoth = s_Settings.fps_display.fps_shown == "both", bLive = overlay::HudPreview_Live();
		return MeasureFpsModule( overlay::HudPreview_Fps(), !bBoth ? -1 : bLive ? s_nLastOut : 288, bLive ? s_bLastGenerating : true,
			overlay::HudPreview_Place().nVert, overlay::HudPreview_Place().nHoriz );
	}
	bool overlay::HudPreview_Live() { return s_nForcedFps < 0; }
	int overlay::HudPreview_Fps() { return s_nForcedFps >= 0 ? s_nForcedFps : std::max( 0, s_nLastFps ); }
	overlay::HudPlace overlay::HudPreview_Place()
	{
		EnsureConfigLoaded();
		HudPlace p;
		ParsePlacement( s_Settings.fps_display.anchor, p.nVert, p.nHoriz );
		const config::FpsMargins m = config::FpsMarginsOf( s_Settings.fps_display );
		p.nMarginX = m.x;
		p.nMarginY = m.y;
		return p;
	}
	void overlay::HudPreview_SetPlace( const HudPlace &at )
	{
		EnsureConfigLoaded();
		s_Settings.fps_display.anchor = ComposePlacement( at.nVert, at.nHoriz );
		s_Settings.fps_display.margin = s_Settings.fps_display.margin_x = s_Settings.fps_display.margin_y = at.nMarginX;
		PersistSettings();
	}
	ImVec2 overlay::HudPreview_Size()
	{
		EnsureConfigLoaded();
		const FpsModuleLayout L = PreviewLayout();
		if ( hudstyle::FromString( s_Settings.fps_display.style ) == hudstyle::Style::Number )
			return ImVec2( L.flContentWidth, L.flContentHeight );
		return hudstyle::Hud( s_Settings.fps_display, StyledValues( L, !HudPreview_Live() ), HudPreview_Place().nHoriz ).Size();
	}
	ImVec2 overlay::HudPreview_At( const HudPlace &at, ImVec2 vScreen )
	{
		const ImVec2 size = HudPreview_Size();
		return ImVec2( hudlayout::PlaceAxis( at.nHoriz, vScreen.x, size.x, (float)at.nMarginX ),
		               hudlayout::PlaceAxis( at.nVert, vScreen.y, size.y, (float)at.nMarginY ) );
	}
	void overlay::HudPreview_Draw( ImDrawList *pDl, ImVec2 at, float flScale, float flAlpha, bool bStutter )
	{
		EnsureConfigLoaded();
		config::FpsDisplaySettings &cfg = s_Settings.fps_display;
		const bool bNumber = hudstyle::FromString( cfg.style ) == hudstyle::Style::Number;
		const ImVec2 want = HudPreview_Size();
		// Enlarged by a larger font, not by stretching it.
		const config::FpsDisplaySettings saved = cfg;
		if ( flScale > 1.0f )
		{
			cfg.font_size *= flScale;
			cfg.outline_strength = std::min( 4.0f, cfg.outline_strength * flScale );
		}
		FpsModuleLayout L = PreviewLayout();
		if ( cfg.color_mode == "inverted" )
			L.textColor = IM_COL32_WHITE;
		else if ( bStutter && !( cfg.lag_detection_enabled && IsSpikeActive() ) )
			L.textColor ^= IM_COL32( 255, 255, 255, 0 );   // as MeasureFpsModule() does it

		// ImGui drops text outside the clip rect while it is added, before it is moved into
		// place below: drawn unclipped, and the real clip set afterwards.
		const ImVec4 clip( pDl->GetClipRectMin().x, pDl->GetClipRectMin().y, pDl->GetClipRectMax().x, pDl->GetClipRectMax().y );
		pDl->PushClipRect( ImVec2( -1e5f, -1e5f ), ImVec2( 1e5f, 1e5f ) );
		const int nFirstCmd = pDl->CmdBuffer.Size - 1, nFirst = pDl->VtxBuffer.Size;
		ImVec2 size;
		if ( bNumber )
		{
			size = ImVec2( L.flContentWidth, L.flContentHeight );
			DrawFpsModuleContent( pDl, ImVec2( 0, 0 ), size, L );
		}
		else
		{
			hudstyle::Values v = StyledValues( L, !HudPreview_Live() );
			v.bEncodedBlend = true;
			const hudstyle::Hud hud( cfg, v, HudPreview_Place().nHoriz );
			size = hud.Size();
			hud.Draw( pDl, ImVec2( 0, 0 ) );
		}
		cfg = saved;
		const float k = size.x > 0.0f ? want.x * flScale / size.x : 1.0f;
		for ( int i = nFirst; i < pDl->VtxBuffer.Size; i++ )
		{
			ImDrawVert &v = pDl->VtxBuffer[i];
			v.pos = ImVec2( at.x + v.pos.x * k, at.y + v.pos.y * k );
			v.col = ui::Dim( v.col, flAlpha );
		}
		for ( int i = nFirstCmd; i < pDl->CmdBuffer.Size; i++ )
			pDl->CmdBuffer[i].ClipRect = clip;
		pDl->PopClipRect();
	}

	ImVec2 overlay::HudPreview_At( ImDrawList *pDrawList, ImVec2 vAt, float flScale, int nStyle, float flAlpha, bool bGrey )
	{
		EnsureConfigLoaded();
		config::FpsDisplaySettings &cfg = s_Settings.fps_display;
		const std::string sStyle = cfg.style, sAnchor = cfg.anchor, sShown = cfg.fps_shown;
		if ( nStyle >= 0 )
		{
			// A tile shows a style, not this page's place: one number in the middle, or the values read from the left.
			cfg.style = hudstyle::ToString( nStyle );
			cfg.anchor = ComposePlacement( 0, cfg.style == "number" ? 1 : 0 );
			if ( sShown == "both" )
				cfg.fps_shown = "game";
		}
		const ImVec2 size = HudPreview_Size();
		if ( flAlpha > 0.0f && size.x > 0.0f )
		{
			const int nFirst = pDrawList->VtxBuffer.Size;
			HudPreview_Draw( pDrawList, vAt, flScale, flAlpha, false );
			for ( int i = nFirst; bGrey && i < pDrawList->VtxBuffer.Size; i++ )
			{
				ImU32 &c = pDrawList->VtxBuffer[i].col;
				const ImU32 y = ( ( ( c >> IM_COL32_R_SHIFT ) & 0xff ) * 54 + ( ( c >> IM_COL32_G_SHIFT ) & 0xff ) * 183 + ( ( c >> IM_COL32_B_SHIFT ) & 0xff ) * 19 ) >> 8;
				c = IM_COL32( y, y, y, ( c >> IM_COL32_A_SHIFT ) & 0xff );
			}
		}
		cfg.style = sStyle;
		cfg.anchor = sAnchor;
		cfg.fps_shown = sShown;
		return size;
	}

	// One distance to both edges (2026-12-25). The two old keys are written along, for builds
	// that know only those.
	static void SetMargin( int n )
	{
		EnsureConfigLoaded();
		config::FpsDisplaySettings &f = s_Settings.fps_display;
		f.margin = f.margin_x = f.margin_y = std::clamp( n, 0, 128 );
		PersistSettings();
	}

	void FpsDisplay_RegisterArea( ui::Registry &reg )
	{
		ui::Area &a = reg.Add( "system.hud", "HUD", ui::Section::System );
		a.Picture( ui::PictureKind::Hud, true );
		a.MainSwitch( "hud.enabled" );
		a.SeenInGame();

		a.Keywords( "hud fps overlay performance" );
		a.Summary( []
		{
			EnsureConfigLoaded();
			const config::FpsDisplaySettings &f = s_Settings.fps_display;
			if ( !f.enabled )
				return std::string( "Nothing is shown over the game" );
			std::string sWhere = f.anchor;
			std::replace( sWhere.begin(), sWhere.end(), '-', ' ' );
			return std::string( kStyleOptions[ (int)hudstyle::FromString( f.style ) ].pszLabel ) + ", " + sWhere;
		} );
		a.MainGreysRows();
		a.Card( "Style", { "hud.style" } );
		a.Card( "Placement", { "hud.anchor", "hud.margin" } );
		a.Card( "Visibility", { "hud.hide_above", "hud.lag_detection" } );
		a.Card( "Modules", { "hud.fps_shown", "hud.module_fps", "hud.module_low", "hud.module_frametime", "hud.module_frametime_graph",
		                     "hud.module_cpu_load", "hud.module_cpu_temp", "hud.module_gpu_load", "hud.module_gpu_temp",
		                     "hud.module_gpu_power", "hud.module_vram", "hud.module_ram" }, 1 ).Grid( "hud.module_" ).SaysWhy();
		a.Card( "Appearance", { "hud.font", "hud.color_mode", "hud.color_fps", "hud.outline_strength", "hud.background" }, 1 );

		// Number colour and Text opacity (below) only ever affect Fixed
		// mode: Inverted mode draws the digits as an opaque marker colour
		// that alphamode.h's shader replaces per-pixel (see
		// superdoc/features/fps-display.md's "Text colour: Fixed vs.
		// Inverted") -- neither an explicit colour override nor a partial
		// alpha survives that, so both rows grey out together with the same
		// reason the moment the mode is switched to Inverted.
		auto FixedColorApplies = []{ EnsureConfigLoaded(); return s_Settings.fps_display.color_mode != "inverted"; };
		constexpr const char *kInvertedColorReason = "Text colour is set to Inverted";

		// Background and the modules exist only in Strip and Panel. Greyed, not hidden:
		// a hidden row cannot be found by the search.
		auto StyledOn = []{ EnsureConfigLoaded(); return hudstyle::FromString( s_Settings.fps_display.style ) != hudstyle::Style::Number; };
		constexpr const char *kNumberReason = "The Number style shows only the frame rate. Pick Strip or Panel to see more.";

		// =================================================================
		//  HUD
		// =================================================================
		a.Columns( 2 );

		a.Group( "HUD" );
		a.GroupColumn( 0 );

		a.Switch( "hud.enabled", "Show HUD",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return s_Settings.fps_display.enabled; },
				[]( bool b )
				{
					EnsureConfigLoaded();
					s_Settings.fps_display.enabled = b;
					PersistSettings();
					UpdateTimerFlag();
					// See cc_toggle_fps_display's identical call for why: an
					// immediate frame for the toggle itself, on top of the
					// background repaint-timer thread that sustains the
					// cadence afterward.
					force_repaint();
				} ) )
			.Key( "fps_display.enabled" )
			.Help( "Shows your frame rate over the game. It stays visible even after you close "
			       "this settings menu." )
			.Default( config::FpsDisplaySettings{}.enabled )
			.Keywords( "hud overlay show fps display enable" );

		a.Choice( "hud.style", "Style",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return (int)hudstyle::FromString( s_Settings.fps_display.style ); },
				[]( int n ) { EnsureConfigLoaded(); s_Settings.fps_display.style = hudstyle::ToString( n ); PersistSettings(); } ),
			kStyleOptions, std::size( kStyleOptions ) )
			.Key( "fps_display.style" )
			.Help( "How the HUD looks. Number: just the frame rate. Strip: one line. Panel: a small "
			       "box with a frame time graph. Strip and Panel show everything you switch on "
			       "under Modules; Number never does." )
			.Default( 0 )
			.Keywords( "style look number strip panel compact detailed bar box graph hud overlay" )
			.Style( ui::RowStyle::HudTiles );

		// =================================================================
		//  Placement
		// =================================================================
		a.Group( "Placement" );
		a.GroupColumn( 0 );

		// The stored format is the same "top-right"/"center-left" string
		// kPlacements has always written. The two axes are a VIEW of that
		// string, not a new representation of it -- each setter re-parses
		// the current value before composing, rather than keeping a second
		// copy of the other axis that could drift.
		a.Composite( "hud.anchor", "Placement", ui::CompositeKind::Anchor,
			ui::AnyBind::Of<int>(
				[]
				{
					EnsureConfigLoaded();
					int nV = 0, nH = 2;
					ParsePlacement( s_Settings.fps_display.anchor, nV, nH );
					return nV;
				},
				[]( int nV )
				{
					EnsureConfigLoaded();
					int nOldV = 0, nH = 2;
					ParsePlacement( s_Settings.fps_display.anchor, nOldV, nH );
					s_Settings.fps_display.anchor = ComposePlacement( nV, nH );
					PersistSettings();
				} ),
			ui::AnyBind::Of<int>(
				[]
				{
					EnsureConfigLoaded();
					int nV = 0, nH = 2;
					ParsePlacement( s_Settings.fps_display.anchor, nV, nH );
					return nH;
				},
				[]( int nH )
				{
					EnsureConfigLoaded();
					int nV = 0, nOldH = 2;
					ParsePlacement( s_Settings.fps_display.anchor, nV, nOldH );
					s_Settings.fps_display.anchor = ComposePlacement( nV, nH );
					PersistSettings();
				} ) )
			.Key( "fps_display.anchor" )
			.Short( "Which corner or edge of the screen the HUD sticks to. The margin moves it a "
			        "bit away from there." )
			.Help( "Where the HUD sits. Click a spot, or drag the block. The margin is its "
			       "distance from the edges." )
			.AnchorPicture( []
				{
					// For the plain number about the digits themselves.
					ImVec2 v = overlay::HudPreview_Size();
					if ( const auto &c = s_Settings.fps_display; hudstyle::FromString( c.style ) == hudstyle::Style::Number && c.font == "current" )
						v.y = std::round( c.font_size * 0.72f );
					return ui::Entry::AnchorScene{ (float)g_nOutputWidth, (float)g_nOutputHeight, v.x, v.y };
				}, ui::AnyBind::Of<int>( []{ EnsureConfigLoaded(); return config::FpsMarginsOf( s_Settings.fps_display ).x; }, SetMargin ),
				   ui::AnyBind::Of<int>( []{ EnsureConfigLoaded(); return config::FpsMarginsOf( s_Settings.fps_display ).y; }, SetMargin ) )
			.Default( 0, 2 )
			.Keywords( "anchor placement position corner where margin offset" )
			.Style( ui::RowStyle::Place );



		a.Slider( "hud.margin", "Margin",
			ui::AnyBind::Of<int>( []{ EnsureConfigLoaded(); return config::FpsMargin( s_Settings.fps_display ); }, SetMargin ) )
			.ValueText( []( const ui::Value &v )
				{
					const config::FpsDisplaySettings &f = s_Settings.fps_display;
					const config::FpsMargins m = config::FpsMarginsOf( f );
					const int n = std::get<int>( v );
					return ( config::FpsMarginsDiffer( f ) && n == config::FpsMargin( f ) ? std::to_string( m.x ) + " / " + std::to_string( m.y ) : std::to_string( n ) ) + " px";
				} )
			.Range( 0.0f, 128.0f ).Step( 4.0f ).Unit( "px" )
			.Default( config::FpsDisplaySettings{}.margin_x )
			.Key( "fps_display.margin" )
			.FromSettings( []( const config::Settings &s ) { return ui::Value{ config::FpsMargin( s.fps_display ) }; } )
			.Brief( "From the screen edge" )
			.Help( "How far the HUD stays away from the edges of the screen. In a corner it is the "
			       "same distance to both edges. At 0 px it touches the edge, but nothing of it is cut "
			       "off." )
			.Keywords( "margin horizontal vertical offset edge distance x y hud" )
			.DisabledUnless( []{ int nV = 0, nH = 2; EnsureConfigLoaded(); ParsePlacement( s_Settings.fps_display.anchor, nV, nH ); return nV != 1 || nH != 1; },
				"The HUD is in the middle, away from every edge" );

		// "Backdrop opacity" (hud.backdrop_opacity) sat here until
		// 2026-09-09. The user asked for the backdrop to go, so the row
		// went with the drawing rather than being defaulted to 0 -- see
		// superdoc/features/fps-display.md. "Outline size" below is what
		// makes the number read over busy content now.

		// =================================================================
		//  Visibility
		// =================================================================
		a.Group( "Visibility" );
		a.GroupColumn( 0 );

		// "Hide if FPS above X" -- a Switch followed by its own Threshold
		// sheet row (a Param until 2026-11-08).
		// The hysteresis band that stops this flickering right at the
		// threshold is a fixed constant in DrawReadout(), not a setting --
		// see that function's own comment for the band and why.
		a.Switch( "hud.hide_above", "Hide above X",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return s_Settings.fps_display.hide_above_enabled; },
				[]( bool b ) { EnsureConfigLoaded(); s_Settings.fps_display.hide_above_enabled = b; PersistSettings(); } ) )
			.Key( "fps_display.hide_above_enabled" )
			.Brief( "Gone while the game is fast enough" )
			.Short( "Hides the HUD while the frame rate is high, and brings it back when it drops." )
			.Help( "Hides the HUD while the frame rate is above the threshold, so you only see it when "
			       "the game gets slow. It goes a few frames per second above the threshold and is back "
			       "as soon as the rate has dropped to it, so it does not flicker in and out." )
			.Default( config::FpsDisplaySettings{}.hide_above_enabled )
			.Keywords( "hide above threshold fps high framerate autohide" );

		a.Slider( "hud.hide_above_fps", "Threshold",
			ui::AnyBind::Of<float>(
				[]{ EnsureConfigLoaded(); return s_Settings.fps_display.hide_above_fps; },
				[]( float f ) { EnsureConfigLoaded(); s_Settings.fps_display.hide_above_fps = f; PersistSettings(); } ) )
			.Range( 30.0f, 300.0f )
			.Step( 5.0f )
			.Unit( "fps" )
			.Default( config::FpsDisplaySettings{}.hide_above_fps )
			.Key( "fps_display.hide_above_fps" )
			.SeenInGame( false )
			.Brief( "From this frame rate on" )
			.Help( "The frame rate the HUD disappears above." )
			.Keywords( "hide above threshold fps limit autohide" )
			.DisabledUnless( []{ EnsureConfigLoaded(); return s_Settings.fps_display.hide_above_enabled; }, "Hide above X is off" )
			.PartOf( "hud.hide_above" )
			.OnRow();

		a.Switch( "hud.lag_detection", "Lag spike detection",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return s_Settings.fps_display.lag_detection_enabled; },
				[]( bool b ) { EnsureConfigLoaded(); s_Settings.fps_display.lag_detection_enabled = b; PersistSettings(); } ) )
			.Key( "fps_display.lag_detection_enabled" )
			.Brief( "The number flashes on a stutter" )
			.Short( "The number changes colour for a moment when a frame takes far too long. Only "
			        "with the text colour Fixed." )
			.Help( "Reacts for a moment when a frame takes far longer than the ones around it. "
			       "The number flips colour for a moment. Only in Fixed text mode -- an "
			       "inverted number has no second colour to flip to." )
			.Default( config::FpsDisplaySettings{}.lag_detection_enabled )
			.Keywords( "lag spike stutter hitch detection warning frametime" );

		// =================================================================
		//  Readout
		// =================================================================
		a.Group( "Readout" );
		a.GroupColumn( 0 );

		a.Choice( "hud.fps_shown", "FPS shown",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return fpsmath::FpsShownToInt( s_Settings.fps_display.fps_shown ); },
				[]( int n ) { EnsureConfigLoaded(); s_Settings.fps_display.fps_shown = fpsmath::FpsShownFromInt( n ); PersistSettings(); } ),
			kFpsShownOptions, std::size( kFpsShownOptions ) )
			.Key( "fps_display.fps_shown" )
			.Brief( "Game or screen" )
			.Short( "Game: the game's own frames. Frame gen: what reaches the screen. Game + FG: both "
			        "numbers." )
			.Help( "Game: the game's own frame rate. Frame gen: what is actually sent to the "
			       "display (the game's own rate unless Frame generation is generating). Game + FG: with "
			       "the Frame generation switch on, two numbers, game > output while it is generating, "
			       "game - output while it passes frames through; with it off, just the game's number." )
			.FromSettings( []( const config::Settings &s ) { return ui::Value{ fpsmath::FpsShownToInt( s.fps_display.fps_shown ) }; } )
			.Default( 0 )
			.Keywords( "fps shown count generated fake frames frame generation framegen output both original real presented" );

		a.Switch( "hud.leading_zeros", "Leading zeros",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return s_Settings.fps_display.leading_zeros; },
				[]( bool b ) { EnsureConfigLoaded(); s_Settings.fps_display.leading_zeros = b; PersistSettings(); } ) )
			.Key( "fps_display.leading_zeros" )
			.Brief( "The width never changes" )
			.Help( "Pads each FPS number with zeros to three digits, so 60 shows as 060." )
			.Default( false )
			.Keywords( "leading zero zeros pad padding digits width 060" )
			.PartOf( "hud.fps_shown" );

		a.Choice( "hud.update_mode", "Update mode",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return fpsmath::UpdateModeToInt( s_Settings.fps_display.update_mode ); },
				[]( int n ) { EnsureConfigLoaded(); s_Settings.fps_display.update_mode = fpsmath::UpdateModeFromInt( n ); PersistSettings(); } ),
			kUpdateModeOptions, std::size( kUpdateModeOptions ) )
			.Key( "fps_display.update_mode" )
			.Picture( ui::PictureKind::NumberTrace )
			.Brief( "Calm, or every change" )
			.Short( "Smoothing reads once a second and glides there. Immediate shows the last tenth "
			        "of a second." )
			.Help( "How often the number changes. Smoothing takes a reading once a second, "
			       "glides to it and holds still until the next; Immediate shows the last "
			       "tenth of a second, jitter and all." )
			.Default( 0 )
			.Keywords( "update mode smoothing immediate every second refresh rate glide hold" )
			.PartOf( "hud.fps_shown" );

		// =================================================================
		//  Appearance
		// =================================================================
		a.Group( "Appearance" );
		a.GroupColumn( 1 );

		a.Choice( "hud.font", "Font",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return FontToInt( s_Settings.fps_display.font ); },
				[]( int n ) { EnsureConfigLoaded(); s_Settings.fps_display.font = FontFromInt( n ); PersistSettings(); } ),
			kFontOptions, std::size( kFontOptions ) )
			.Key( "fps_display.font" )
			.Brief( "Or a pixel font" )
			.Short( "This menu's font, or one of two sharp pixel fonts. Each keeps its own size." )
			.Help( "Which typeface the HUD's text uses: the overlay's own font, or one of two "
			       "sharp pixel fonts (3x5 and 5x7). Each font keeps its own size." )
			.Default( 0 )
			.Keywords( "font typeface pixel bitmap 3x5 5x7 text style" );

		a.Slider( "hud.font_size", "Font size",
			ui::AnyBind::Of<float>(
				[]{ EnsureConfigLoaded(); return s_Settings.fps_display.font_size; },
				[]( float f ) { EnsureConfigLoaded(); s_Settings.fps_display.font_size = f; PersistSettings(); } ) )
			.Key( "fps_display.font_size" )
			.ShownWhen( []{ EnsureConfigLoaded(); return s_Settings.fps_display.font == "current"; } )
			.Brief( "Everything grows with it" )
			.Help( "How tall the FPS number is. In Strip and Panel the rest scales with it." )
			.Range( 10.0f, 96.0f )
			.Step( 1.0f )
			.Unit( "px" )
			.Default( config::FpsDisplaySettings{}.font_size )
			.Keywords( "font size text scale hud" )   // 87 positions, whole px
			.PartOf( "hud.font" )
			.OnRow();

		a.Slider( "hud.font_scale_3x5", "Font size",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return s_Settings.fps_display.font_scale_3x5; },
				[]( int n ) { EnsureConfigLoaded(); s_Settings.fps_display.font_scale_3x5 = std::clamp( n, 1, 4 ); PersistSettings(); } ) )
			.Key( "fps_display.font_scale_3x5" )
			.ShownWhen( []{ EnsureConfigLoaded(); return s_Settings.fps_display.font == "3x5"; } )
			.Brief( "Whole steps, always sharp" )
			.Help( "How big the 3x5 font is: a whole multiplier of its pixel grid. Each font keeps its own size." )
			.Range( 1.0f, 4.0f )
			.Step( 1.0f )
			.Unit( "x" )
			.Default( config::FpsDisplaySettings{}.font_scale_3x5 )
			.Keywords( "font size text scale multiplier pixel 3x5 hud" )
			.PartOf( "hud.font" )
			.OnRow();

		a.Slider( "hud.font_scale_5x7", "Font size",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return s_Settings.fps_display.font_scale_5x7; },
				[]( int n ) { EnsureConfigLoaded(); s_Settings.fps_display.font_scale_5x7 = std::clamp( n, 1, 4 ); PersistSettings(); } ) )
			.Key( "fps_display.font_scale_5x7" )
			.ShownWhen( []{ EnsureConfigLoaded(); return s_Settings.fps_display.font == "5x7"; } )
			.Brief( "Whole steps, always sharp" )
			.Help( "How big the 5x7 font is: a whole multiplier of its pixel grid. Each font keeps its own size." )
			.Range( 1.0f, 4.0f )
			.Step( 1.0f )
			.Unit( "x" )
			.Default( config::FpsDisplaySettings{}.font_scale_5x7 )
			.Keywords( "font size text scale multiplier pixel 5x7 hud" )
			.PartOf( "hud.font" )
			.OnRow();

		a.Slider( "hud.outline_strength", "Outline size",
			ui::AnyBind::Of<float>(
				[]{ EnsureConfigLoaded(); return s_Settings.fps_display.outline_strength; },
				[]( float f ) { EnsureConfigLoaded(); s_Settings.fps_display.outline_strength = f; PersistSettings(); } ) )
			.Key( "fps_display.outline_strength" )
			.Brief( "Readable on bright pictures" )
			.Short( "A black outline around the number, for busy backgrounds." )
			.Help( "How thick a black outline to draw around the number, in pixels, so it "
			       "stands out against busy backgrounds. All the way down turns it off." )
			.Range( 0.0f, 4.0f )
			.Step( 0.25f )
			.Unit( "px" )
			.ZeroMeans( "Off" )
			.Default( config::FpsDisplaySettings{}.outline_strength )
			.Keywords( "outline border stroke edge text size thickness strength" );

		a.Slider( "hud.background", "Background",
			ui::AnyBind::Of<float>(
				[]{ EnsureConfigLoaded(); return s_Settings.fps_display.background; },
				[]( float f ) { EnsureConfigLoaded(); s_Settings.fps_display.background = f; PersistSettings(); } ) )
			.Key( "fps_display.background" )
			.Brief( "The dark plate behind it" )
			.Help( "How solid the dark plate behind Strip and Panel is. All the way down there is "
			       "no plate, just the text." )
			.Range( 0.0f, 1.0f )
			.Step( 0.05f )
			.ZeroMeans( "Off" )
			.Default( config::FpsDisplaySettings{}.background )
			.Keywords( "background backdrop plate box dark opacity transparency behind hud" )
			.DisabledUnless( StyledOn, kNumberReason )
			.AlsoDisabledUnless( FixedColorApplies, kInvertedColorReason );

		a.Choice( "hud.color_mode", "Text colour",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return ColorModeToInt( s_Settings.fps_display.color_mode ); },
				[]( int n ) { EnsureConfigLoaded(); s_Settings.fps_display.color_mode = ColorModeFromInt( n ); PersistSettings(); } ),
			kColorModeOptions, std::size( kColorModeOptions ) )
			.Key( "fps_display.color_mode" )
			.Brief( "Inverted: opposite of the game" )
			.Short( "Fixed uses the colour below. Inverted flips what is behind each digit: always "
			        "readable, and easy on OLED screens." )
			.Help( "Fixed uses one colour. Inverted uses the opposite of what the game shows "
			       "behind the HUD, so it stays readable everywhere and does not burn in on an "
			       "OLED screen; in Strip and Panel that applies to all text." )
			.Default( 0 )
			.Keywords( "color colour text fixed inverted accent oled readable" );

		// Same custom/accent-follow idiom as PanelCursor.cpp's
		// cursor.outline_color: the band's own bind resolves the accent
		// colour whenever the field is unset, and the "custom" Param
		// switches between std::nullopt (follow the accent) and a captured
		// literal, sharing this row's own Key so a reader of the audit
		// (or the settings JSON) sees one field, not two disagreeing ones.
		a.Composite( "hud.color_fps", "Number colour", ui::CompositeKind::Color,
			ui::AnyBind::Of<int>(
				[]
				{
					EnsureConfigLoaded();
					return s_Settings.fps_display.color_fps.has_value()
						? *s_Settings.fps_display.color_fps
						: PackColorRgb( gamescope::palette::kAccent );
				},
				[]( int nPacked )
				{
					EnsureConfigLoaded();
					if ( ui::IsResetting() )
						s_Settings.fps_display.color_fps.reset();   // back to following the accent
					else
						s_Settings.fps_display.color_fps = nPacked & 0xFFFFFF;
					PersistSettings();
				} ) )
			.Key( "fps_display.color_fps" )
			.DefaultFrom( []{ return ui::Value{ PackColorRgb( gamescope::palette::kAccent ) }; } )
			.Brief( "The frame rate number" )
			.Short( "Follows the accent colour until you set your own." )
			.Help( "Colour of the number in Fixed mode. Off follows your UI's own accent colour "
			       "automatically; on locks it to the colour you pick below." )
			.Keywords( "colour color number text tint accent fixed override value" )
			.DisabledUnless( FixedColorApplies, kInvertedColorReason )
			.Param( "custom", "Custom colour",
				ui::AnyBind::Of<bool>(
					[]{ EnsureConfigLoaded(); return s_Settings.fps_display.color_fps.has_value(); },
					[]( bool bCustom )
					{
						EnsureConfigLoaded();
						config::FpsDisplaySettings &f = s_Settings.fps_display;
						if ( bCustom == f.color_fps.has_value() )
							return;
						if ( !bCustom )   // the colour is kept for the next time
							f.color_fps_own = f.color_fps;
						f.color_fps = bCustom ? std::optional<int>( f.color_fps_own.value_or( PackColorRgb( gamescope::palette::kAccent ) ) ) : std::nullopt;
						PersistSettings();
					} ) )
				.Key( "fps_display.color_fps" )
				.Default( false )
				.Short( "Off: follows the accent colour. On: your own colour, picked below. It is kept "
				        "while this is off." )
				.Help( "Off matches your UI's own accent colour, so the number follows it "
				       "automatically. On locks it to the colour above." );

		a.Slider( "hud.text_opacity", "Text opacity",
			ui::AnyBind::Of<float>(
				[]{ EnsureConfigLoaded(); return s_Settings.fps_display.text_opacity; },
				[]( float f ) { EnsureConfigLoaded(); s_Settings.fps_display.text_opacity = f; PersistSettings(); } ) )
			.Key( "fps_display.text_opacity" )
			.Brief( "How solid the text is" )
			.Short( "How solid the number is. Inverted is always solid." )
			.Help( "How solid the number itself is, in Fixed mode. Inverted mode always draws it "
			       "fully opaque -- a partial alpha there would only dilute the invert." )
			.Range( 0.0f, 1.0f )
			.Step( 0.05f )
			.Default( config::FpsDisplaySettings{}.text_opacity )
			.Keywords( "text opacity transparency alpha fade number see-through" )
			.DisabledUnless( FixedColorApplies, kInvertedColorReason )
			.PartOf( "hud.color_mode" );

		// =================================================================
		//  Modules -- what Strip and Panel show
		// =================================================================
		a.Group( "Modules" );
		a.GroupColumn( 1 );

		using Modules = config::FpsDisplaySettings::Modules;
		using hudsensors::Source;
		struct ModuleRow { const char *pszLeaf, *pszTitle; bool Modules::*pField; Source eSource; const char *pszMissing, *pszHelp, *pszKeywords; };
		static constexpr ModuleRow kModuleRows[] = {
			{ "fps", "FPS", &Modules::fps, Source::Count, "",
			  "The frame rate, as set under Readout.", "fps frame rate framerate number" },
			{ "low", "1% low", &Modules::low, Source::Count, "",
			  "The frame rate of the slowest 1% of frames in the last 30 seconds. Close to the "
			  "normal frame rate means it runs smoothly.", "1% low one percent worst slow stutter smooth" },
			{ "frametime", "Frametime", &Modules::frametime, Source::Count, "",
			  "How long one frame takes on average, in milliseconds. 60 FPS is 16.7 ms.", "frametime frame time ms milliseconds" },
			{ "frametime_graph", "Frametime graph", &Modules::frametime_graph, Source::Count, "",
			  "The frame times of the last 5 seconds as bars; a high bar is a stutter. Only in "
			  "the Panel style.", "graph frametime frame time history bars chart stutter" },
			{ "cpu_load", "CPU load", &Modules::cpu_load, Source::CpuLoad, "This system does not report the CPU load",
			  "How busy the whole processor is. A game that needs only a few cores never gets "
			  "near 100%.", "cpu load usage processor percent" },
			{ "cpu_temp", "CPU temperature", &Modules::cpu_temp, Source::CpuTemp, "No CPU temperature sensor found",
			  "The processor's temperature.", "cpu temperature temp heat sensor degrees celsius" },
			{ "gpu_load", "GPU load", &Modules::gpu_load, Source::GpuLoad, "This graphics card does not report its load",
			  "How busy the graphics card is. Close to 100% means it is what limits the frame rate.",
			  "gpu load usage graphics card percent" },
			{ "gpu_temp", "GPU temperature", &Modules::gpu_temp, Source::GpuTemp, "This graphics card does not report its temperature",
			  "The graphics card's temperature.", "gpu temperature temp heat sensor degrees celsius graphics card" },
			{ "gpu_power", "GPU power", &Modules::gpu_power, Source::GpuPower, "This graphics card does not report its power use",
			  "How much power the graphics card draws, in watts.", "gpu power watt watts consumption graphics card" },
			{ "vram", "VRAM", &Modules::vram, Source::Vram, "This graphics card does not report its memory",
			  "How much graphics memory is in use, by all programs together.", "vram video memory graphics gpu" },
			{ "ram", "RAM", &Modules::ram, Source::Ram, "This system does not report its memory",
			  "How much main memory is in use, by all programs together.", "ram memory system" },
		};
		for ( const ModuleRow &row : kModuleRows )
		{
			const std::string sId = std::string( "hud.module_" ) + row.pszLeaf, sKey = std::string( "fps_display.modules." ) + row.pszLeaf;
			ui::Entry &e = a.Switch( sId.c_str(), row.pszTitle,
				ui::AnyBind::Of<bool>(
					[pField = row.pField]{ EnsureConfigLoaded(); return s_Settings.fps_display.modules.*pField; },
					[pField = row.pField]( bool b ) { EnsureConfigLoaded(); s_Settings.fps_display.modules.*pField = b; PersistSettings(); } ) )
				.Key( sKey.c_str() )
				.Help( row.pszHelp )
				.Default( config::FpsDisplaySettings{}.modules.*row.pField )
				.Keywords( row.pszKeywords )
				.DisabledUnless( StyledOn, kNumberReason );
			if ( row.pField == &Modules::frametime_graph )
				e.AlsoDisabledUnless( []{ EnsureConfigLoaded(); return hudstyle::FromString( s_Settings.fps_display.style ) == hudstyle::Style::Panel; }, "Only the Panel style has room for the graph" );
			else if ( row.eSource != Source::Count )
				e.AlsoDisabledUnless( [eSource = row.eSource]{ return hudsensors::Available( eSource ); }, row.pszMissing );
		}
	}
}
