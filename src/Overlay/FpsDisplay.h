// M4 FPS display -- see superdoc/planning/SPEC.md's "Per-feature sections ->
// 3. FPS display" and superdoc/planning/DECISIONS.md #16/#17.
//
// Scope reduction (2026-09-03, the user's own call -- see CHANGELOG.md and
// superdoc/meta/TERMINOLOGY.md's "profiler" entry): this HUD used to be a
// small performance profiler (CPU/GPU load, a frametime graph, a percentile
// row, Now Playing) built on top of the FPS readout. All of that is gone.
// This file draws exactly one thing: the FPS integer, positioned by a
// 9-point anchor plus pixel margins. Phase 2 (2026-09-03, same day) rebuilt
// the `system.hud` settings area on top of what Phase 1 left -- update
// modes, hide-above-X, a plain backdrop (removed again 2026-09-09), a
// two-way text-colour choice and a lag-spike reaction, a drop shadow -- see
// superdoc/features/fps-display.md for the whole feature as it stands now.
//
// Lifetime note (the subtlety that milestone is most likely to get wrong):
// this readout has its own visibility flag, entirely independent of the
// settings panel's `cv_settings_overlay_visible`. It must keep rendering
// every composited frame while the settings panel is closed. To keep that
// guarantee bulletproof against however SettingsOverlay.cpp evolves under
// other in-flight work, this owns a fully separate ImGui context, offscreen
// texture, general-queue submission and timeline semaphore from
// SettingsOverlay's -- structurally the same shape (see SettingsOverlay.h's
// own comments for why that shape looks the way it does), just a second,
// independent instance of it, so nothing here can accidentally get coupled
// to the settings panel's own toggle state.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <vector>

class CVulkanCmdBuffer;
struct FrameInfo_t;

namespace gamescope
{
	namespace ui { class Registry; }

	// -------------------------------------------------------------------
	// The readout's pure arithmetic (2026-09-05), kept free of ImGui, Vulkan
	// and the file-local state in FpsDisplay.cpp so tests/test_fps_counter.cpp
	// can pin it down on its own. Everything in here is a function of its
	// arguments only.
	// -------------------------------------------------------------------
	namespace fpsmath
	{
		// Smoothing samples the commit count once per second, then glides
		// the shown integer to the new value over 300 ms and holds it for
		// the remaining 700 ms -- the user's own spec, verbatim. Immediate
		// counts over a rolling 100 ms window.
		inline constexpr uint64_t kSmoothingWindowNs = 1000ull * 1000000ull;
		inline constexpr uint64_t kGlideNs           =  300ull * 1000000ull;
		inline constexpr uint64_t kImmediateWindowNs =  100ull * 1000000ull;

		// Frames per second from a commit-count delta over a wall-clock
		// delta. Zero time yields zero rather than a division by zero.
		inline float RateFromCounts( uint64_t ulDeltaCount, uint64_t ulDeltaNs )
		{
			if ( ulDeltaNs == 0 )
				return 0.0f;
			return (float)( (double)ulDeltaCount * 1e9 / (double)ulDeltaNs );
		}

		inline float Smoothstep( float t )
		{
			t = std::clamp( t, 0.0f, 1.0f );
			return t * t * ( 3.0f - 2.0f * t );
		}

		// The value shown `ulElapsedNs` after a glide from `flFrom` to `flTo`
		// began: smoothstep-eased through the 300 ms move, then pinned to
		// `flTo` for the rest of the second (the hold).
		inline float GlideValue( float flFrom, float flTo, uint64_t ulElapsedNs )
		{
			if ( ulElapsedNs >= kGlideNs )
				return flTo;
			const float t = (float)ulElapsedNs / (float)kGlideNs;
			return flFrom + ( flTo - flFrom ) * Smoothstep( t );
		}

		// True while the glide is still moving (the first 300 ms); false in
		// the hold phase. The repaint-timer thread ticks fast only while
		// this is true for the live glide.
		inline bool GlideMoving( uint64_t ulElapsedNs )
		{
			return ulElapsedNs < kGlideNs;
		}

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
				else if ( ulNowNanos - ulImmediateStartNs >= kImmediateWindowNs )
				{
					flImmediateFps = bRate
						? (float)( dImmediateSum / std::max( nImmediateN, 1 ) )
						: RateFromCounts( ulCount - ulImmediateStartCount, ulNowNanos - ulImmediateStartNs );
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
				else if ( ulNowNanos - ulSmoothingStartNs >= kSmoothingWindowNs )
				{
					const float flTarget = bRate
						? (float)( dSmoothingSum / std::max( nSmoothingN, 1 ) )
						: RateFromCounts( ulCount - ulSmoothingStartCount, ulNowNanos - ulSmoothingStartNs );
					dSmoothingSum = 0.0;
					nSmoothingN = 0;
					// Glide from whatever is on screen right now. A glide can't
					// still be in flight here (300 < 1000), so this is the held
					// value; the first window ever just snaps to its target.
					flShownFrom = bSeeded
						? GlideValue( flShownFrom, flShownTo, ulNowNanos - ulGlideStartNs )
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
				bGliding = GlideMoving( ulGlideElapsedNs );
				return GlideValue( flShownFrom, flShownTo, ulGlideElapsedNs );
			}
		};

		// Any other number of the menu that is read anew all the time, shown like the HUD's in its
		// Smoothing mode: a mean over a second, then the glide. Starts at the first value, also after
		// a second in which nobody asked. Step() may be called several times a frame.
		struct SmoothNumber
		{
			RateWindows w;
			uint64_t    ulLast = 0;
			float Step( uint64_t ulNow, float fl )
			{
				if ( ulLast == 0 || ulNow - ulLast > kSmoothingWindowNs )
				{
					w = {};
					w.bRateSource = w.bSeeded = true;
					w.flShownFrom = w.flShownTo = w.flImmediateFps = fl;
				}
				ulLast = ulNow;
				return w.Step( ulNow, 0, true, fl, false );
			}
			// A value that only a click changes: shown at once.
			float Set( float fl ) { ulLast = 0; w.bGliding = false; return w.flShownTo = fl; }
			float Target() const { return w.flShownTo; }
			bool  Gliding() const { return w.bGliding; }
		};

		// The game counts as "delivering frames" if it committed within the
		// last 100 ms (a 10 fps floor; below that the HUD falls back to timer
		// repaints, which at that rate cost nothing noticeable).
		constexpr uint64_t kGameRunningNs = 100ull * 1000000ull;
		constexpr uint64_t kKeepaliveNs = 500ull * 1000000ull;

		// Whether the repaint-timer thread may force a repaint now. Never
		// while the game is delivering frames: each game frame repaints the
		// HUD anyway, so a forced repaint would only be an EXTRA paint, and
		// under VRR an extra paint is an extra scanout (the monitor bursts
		// to a high refresh rate). Idle game: glide ticks every wake, plus a
		// keepalive every 500 ms.
		inline bool TimerShouldRepaint( bool bGliding, uint64_t ulSinceLastCommitNs, uint64_t ulSinceLastRequestNs )
		{
			if ( ulSinceLastCommitNs < kGameRunningNs )
				return false;
			return bGliding || ulSinceLastRequestNs >= kKeepaliveNs;
		}

		// How many digit cells the readout's box is sized for: the number's
		// own digit count, never fewer than 3. 0-999 sit in a 3-cell box
		// that never resizes; 1000 grows it to 4, 12345 to 5. Capped at 7
		// so a corrupt sample cannot ask for an absurd box (FpsDisplay.cpp's
		// buffers hold 7 digits).
		//
		// Why not a fixed 4- or 5-cell pin: the normal readout would then
		// sit in a box twice as wide as its digits. Why not the exact
		// count with no floor: a 2-digit reading would shrink the box every
		// time the game dipped below 100, which is the jitter the pin
		// exists to prevent.
		// The readout's text for one number: "%d", or with Leading zeros on
		// (fps_display.leading_zeros, 2026-12-01) "%03d", so at least three
		// characters and never truncated (1000 stays "1000"). Each number of a
		// "game > output" line is formatted on its own.
		inline int FormatFps( char *pszOut, size_t nSize, int nFps, bool bLeadingZeros )
		{
			return snprintf( pszOut, nSize, bLeadingZeros ? "%03d" : "%d", nFps );
		}

		inline int PinnedDigitCount( int nFps )
		{
			nFps = std::max( nFps, 0 );
			int nDigits = 1;
			while ( nFps >= 10 )
			{
				nFps /= 10;
				++nDigits;
			}
			return std::clamp( nDigits, 3, 7 );
		}

		// FpsDisplaySettings::update_mode <-> the Choice row's int. Two
		// modes since 2026-09-05: 0 = Smoothing, 1 = Immediate. The removed
		// "per_second" (and anything unrecognised) maps to Smoothing, which
		// subsumed it, so an existing config loads unchanged.
		inline int UpdateModeToInt( std::string_view sMode )
		{
			return sMode == "immediate" ? 1 : 0;
		}
		inline const char *UpdateModeFromInt( int n )
		{
			return n == 1 ? "immediate" : "smoothing";
		}

		// fps_display.fps_shown (2026-10-04): 0 = "game", 1 = "output",
		// 2 = "both"; anything unrecognised is "game".
		inline int FpsShownToInt( std::string_view sShown )
		{
			return sShown == "output" ? 1 : sShown == "both" ? 2 : 0;
		}
		inline const char *FpsShownFromInt( int n )
		{
			return n == 1 ? "output" : n == 2 ? "both" : "game";
		}

		// "FPS shown" = Both draws two numbers while the Frame generation switch is on,
		// "<game> > <output>" while frame generation is visibly generating and
		// "<game> - <output>" while it is on but passing through (2026-10-05; see
		// PlanShown() for the switch-off lone number).
		// Plain ASCII, the overlay font atlas is Latin-1 only.
		inline const char *BothSeparator( bool bGenerating )
		{
			return bGenerating ? " > " : " - ";
		}

		// What "FPS shown" draws, from the Frame generation SWITCH and the latched
		// "generating" state (2026-10-05, both from the user's review of the Both
		// mode):
		//   bPair           Both draws two numbers only while the switch is on
		//                   ("When the actual switch is off, it should only show the
		//                   single number" -- even if motion blur or the lag spike
		//                   buffer drive the pacer); off, it is the lone game number
		//                   exactly like Game mode.
		//   bOutputFromPacer the output number is the pacer's presentedFps only while
		//                   generating -- the same latched state that draws '>', so
		//                   number and separator change together ("It should then still
		//                   show, what is actually being rendered (games 340 in this
		//                   case)"); otherwise it is the game's own rate. A latch that
		//                   lingers after the switch went off does not count.
		struct ShownPlan
		{
			bool bPair = false;
			bool bOutputFromPacer = false;
		};
		inline ShownPlan PlanShown( bool bFrameGenSwitchOn, bool bLatchedGenerating )
		{
			ShownPlan p;
			p.bPair = bFrameGenSwitchOn;
			p.bOutputFromPacer = bFrameGenSwitchOn && bLatchedGenerating;
			return p;
		}

		// A pacing status older than this counts as "not generating": it is republished
		// about every 250 ms while the pacer is driven, and not at all while it is idle
		// or its paints are skipped.
		constexpr uint64_t kPacingStaleNs = 1000ull * 1000ull * 1000ull;
		// The separator goes back from '>' to '-' only after "generating" has been
		// false this long; the other way it is immediate. A safety net on top of the
		// library's own signal (pacing.h Report::generating: Generate state and a
		// generated frame presented within 1 s, no multiplier gate).
		constexpr uint64_t kGeneratingLatchNs = 1500ull * 1000ull * 1000ull;

		// Is the library's "generating" signal usable right now: frame generation on,
		// a status that says so, and that status not stale. ulPublishedNs / ulNowNanos
		// are get_time_in_nanos() values.
		inline bool GeneratingSignal( bool bFrameGenOn, bool bValid, bool bGenerating, uint64_t ulPublishedNs, uint64_t ulNowNanos )
		{
			return bFrameGenOn && bValid && bGenerating
			    && ulNowNanos >= ulPublishedNs && ulNowNanos - ulPublishedNs <= kPacingStaleNs;
		}

		// '>' immediately, '-' only after kGeneratingLatchNs of continuous "not
		// generating". Starts on '-'.
		struct GeneratingLatch
		{
			bool     bShown = false;
			uint64_t ulFalseSinceNs = 0;   // 0 = the signal is currently true (or never seen false)

			bool Step( bool bSignal, uint64_t ulNowNanos )
			{
				if ( bSignal )
				{
					bShown = true;
					ulFalseSinceNs = 0;
				}
				else
				{
					if ( ulFalseSinceNs == 0 )
						ulFalseSinceNs = ulNowNanos;
					if ( bShown && ulNowNanos - ulFalseSinceNs >= kGeneratingLatchNs )
						bShown = false;
				}
				return bShown;
			}
		};

		// ---- the visibility floor (2026-09-14) ---------------------------
		//
		// The ink used to be read straight off the glyph's metric box (ImFontGlyph::X0/Y0/X1/Y1). That box is the
		// rasteriser's tight bitmap, and its edge row is whatever slice of
		// the outline's curve fell into the last pixel -- for a round '0'
		// (the pinned reference) that is the cap-height / baseline
		// OVERSHOOT, which at some sizes clips one pixel row by only a few
		// percent: at 36 px the top row peaks at 8/255 coverage, at 12 px
		// the bottom row at 15/255, at 18 px the top row at 2/255. Such a
		// row exists in the atlas and in the HUD's own texture, and yet
		// never reaches the screen in the default configuration: ImGui's
		// straight-alpha blend stores the texel as colour x coverage, and
		// the composite's COVERAGE blend then multiplies by the coverage
		// again, so a white row of coverage c lands on a dark game at
		// roughly c^2 -- 8/255 becomes +0.1 of a count and rounds back into
		// the background. The margin was being measured to a row nobody
		// could see, and the digits sat 1 px further from the edge than
		// configured at exactly the sizes whose overshoot phase produced
		// such a row (12, 14 at the bottom; 18, 36 at the top; and the same
		// on the horizontal axis at 26-28, where the '0' bakes an empty
		// left column). See fps-display.md's "Margin" section, 2026-09-14.
		//
		// Superseded for the screen's edge on 2026-12-26 (kEdgeFloor* below): 1/16 is where a pixel can be
		// proven, not where a person sees it. These floors still align texts with each other and with
		// the plate, where a pixel more or less is a change of look.
		//
		// The rule then: the margin is measured to the first row / column
		// that can actually SHOW -- one whose strongest pixel can change
		// what is on screen by at least 1/16 of full scale over its most
		// favourable background. That one criterion gives a different
		// coverage floor per blend path, because the three paths turn
		// coverage into on-screen change differently:
		//
		//   Fixed digits, no outline  -- white over black through the
		//     coverage blend: encode( decode(c) * c ) >= 16/255, first
		//     true at c = 47/255. (The premultiplied colour is decoded from
		//     sRGB by the sampler and multiplied by the raw alpha.)
		//   An outline (either mode)  -- the outermost drawn pixel is the
		//     black ring, which is straight alpha over the game: a white
		//     pixel darkens by 255 * c, so c >= 16/255.
		//   Inverted digits, no outline -- alphamode.h recovers the
		//     coverage and applies it in LINEAR light, so on black the row
		//     lands at encode( c ): 16/255 is reached at c = 2/255. Any
		//     real ink shows, exactly as the metric box always assumed.
		//
		// tests/test_fps_counter.cpp derives all three from the blend
		// formulae, so a change to either the floors or the shaders that
		// disagrees with the other fails a test rather than moving a pixel.
		inline constexpr int kInkFloorFixed    = 47;
		inline constexpr int kInkFloorOutline  = 16;
		inline constexpr int kInkFloorInverted = 2;

		// ---- what touches the edge (2026-12-26) ---------------------------
		// A row or column is the HUD's outermost one when a pixel in it is at least HALF drawn: 50 %
		// opaque, or for Inverted (blended in linear light) half as bright as full. `Why half:` with an outline at
		// 13 px the dip of a round digit put 13 % black into one more row, which counted, and nobody
		// saw anything there: the user's "one pixel off the bottom edge". The glyph's edge rows are
		// either nearly solid or such a fringe; the fringe may leave the screen, the solid row touches.
		// tests/test_fps_counter.cpp derives them.
		inline constexpr int kEdgeFloorFixed    = 128;
		inline constexpr int kEdgeFloorDrawn    = 128;   // text and outline together, as opacity
		inline constexpr int kEdgeFloorInverted = 55;
		inline int EdgeFloor( bool bInvertedMode ) { return bInvertedMode ? kEdgeFloorInverted : kEdgeFloorFixed; }

		inline int InkCoverageFloor( bool bInvertedMode, bool bOutline )
		{
			if ( bOutline )
				return kInkFloorOutline;
			return bInvertedMode ? kInkFloorInverted : kInkFloorFixed;
		}

		// The bounding box, in bitmap pixels and half-open, of every pixel
		// in an 8-bit coverage bitmap whose value reaches `nFloor`. `pAlpha`
		// is the top-left coverage byte, `nStride` the byte distance between
		// rows, and `nStep` the byte distance between neighbouring pixels
		// in a row (1 for an Alpha8 atlas, 4 for an RGBA32 one pointed at
		// its alpha byte). `bAny` is false when nothing reaches the floor,
		// and the box is then all zeros. This is the whole of the
		// measurement above; MeasureInkExtent() only supplies the atlas
		// rect of each pinned-reference glyph.
		struct InkBox
		{
			int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
			bool bAny = false;
		};

		inline InkBox ScanInk( const uint8_t *pAlpha, int nWidth, int nHeight, int nStride, int nStep, int nFloor )
		{
			InkBox box;
			if ( !pAlpha || nWidth <= 0 || nHeight <= 0 )
				return box;
			nFloor = std::max( nFloor, 1 ); // a floor of 0 would count the padding as ink
			int x0 = nWidth, y0 = nHeight, x1 = -1, y1 = -1;
			for ( int y = 0; y < nHeight; y++ )
			{
				const uint8_t *pRow = pAlpha + (ptrdiff_t)y * nStride;
				for ( int x = 0; x < nWidth; x++ )
				{
					if ( pRow[(ptrdiff_t)x * nStep] < nFloor )
						continue;
					x0 = std::min( x0, x );
					x1 = std::max( x1, x );
					y0 = std::min( y0, y );
					y1 = std::max( y1, y );
				}
			}
			if ( x1 < 0 )
				return box;
			box.x0 = x0;
			box.y0 = y0;
			box.x1 = x1 + 1;
			box.y1 = y1 + 1;
			box.bAny = true;
			return box;
		}

		// ---- the outline -------------------------------------------------
		// Where the text is stamped again in black, in the order it is drawn: rings one pixel
		// apart out to the radius, each stamp on a whole pixel. Below 1 px the ring keeps its
		// one pixel and gets fainter instead. Drawn and measured from this one list: a radius
		// between two whole pixels reaches differently far to each side.
		struct Stamp { int x, y; };
		inline std::vector<Stamp> OutlineStamps( float flRadius )
		{
			std::vector<Stamp> v;
			if ( flRadius <= 0.0f )
				return v;
			const float flGeom = std::max( flRadius, 1.0f );
			const int nRings = (int)std::ceil( flGeom );
			for ( int nRing = 1; nRing <= nRings; nRing++ )
			{
				const float r = flGeom * (float)nRing / (float)nRings;
				const int n = std::clamp( (int)std::ceil( 2.0f * 3.14159265f * r / 0.75f ), 8, 48 );
				for ( int i = 0; i < n; i++ )
				{
					const float a = 2.0f * 3.14159265f * (float)i / (float)n;
					v.push_back( { (int)std::lround( std::cos( a ) * r ), (int)std::lround( std::sin( a ) * r ) } );
				}
			}
			return v;
		}

		// ScanInk() for a glyph as it is drawn: every stamp of the outline and the text itself over
		// each other, so faint rows add up. An outline fainter than 1 is measured like a solid one:
		// its slider must not move the number. The box is in the same bitmap pixels and may start below 0.
		inline InkBox ScanOutline( const uint8_t *pAlpha, int nWidth, int nHeight, int nStride, int nStep, std::vector<Stamp> stamps, int nFloor )
		{
			InkBox box;
			if ( stamps.empty() )
				return box;
			stamps.push_back( { 0, 0 } );   // the text
			int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
			for ( const Stamp &s : stamps )
			{
				x0 = std::min( x0, s.x ); x1 = std::max( x1, s.x );
				y0 = std::min( y0, s.y ); y1 = std::max( y1, s.y );
			}
			x1 += nWidth;
			y1 += nHeight;
			const auto Shows = [ & ]( int x, int y )
			{
				float flLeft = 1.0f;
				for ( const Stamp &s : stamps )
				{
					const int a = x - s.x, b = y - s.y;
					if ( a >= 0 && b >= 0 && a < nWidth && b < nHeight )
						flLeft *= 1.0f - (float)pAlpha[ (ptrdiff_t)b * nStride + (ptrdiff_t)a * nStep ] / 255.0f;
				}
				return ( 1.0f - flLeft ) * 255.0f >= (float)nFloor;
			};
			const auto Row = [ & ]( int y ) { for ( int x = x0; x < x1; x++ ) if ( Shows( x, y ) ) return true; return false; };
			const auto Column = [ & ]( int x ) { for ( int y = y0; y < y1; y++ ) if ( Shows( x, y ) ) return true; return false; };
			while ( y0 < y1 && !Row( y0 ) ) y0++;
			if ( y0 >= y1 )
				return box;
			while ( !Row( y1 - 1 ) ) y1--;
			while ( !Column( x0 ) ) x0++;
			while ( !Column( x1 - 1 ) ) x1--;
			return { x0, y0, x1, y1, true };
		}

		inline InkBox Union( const InkBox &a, const InkBox &b )
		{
			if ( !a.bAny || !b.bAny )
				return a.bAny ? a : b;
			return { std::min( a.x0, b.x0 ), std::min( a.y0, b.y0 ), std::max( a.x1, b.x1 ), std::max( a.y1, b.y1 ), true };
		}
	}

	// Called once per paint_all(), on the steamcompmgr thread. Reads
	// gamescope-ritz's fps_display config (loaded lazily on first call) and,
	// when enabled and not currently hidden by "hide above X", draws the
	// readout (game frame rate, outline, text-colour treatment per config)
	// into its own offscreen texture and appends a Layer_t for it to
	// *pFrameInfo. A no-op when disabled.
	void FpsDisplay_AddLayer( FrameInfo_t *pFrameInfo );
	// Adds the layer of this paint also where the open menu hides it: to pFrameInfo, the picture as it
	// would be without the menu, which the delay profiler times. After FpsDisplay_AddLayer(). Returns whether there is one.
	bool FpsDisplay_AddPlayLayer( FrameInfo_t *pFrameInfo );
	// Whether the readout itself is on (the layer also exists for the crosshair alone).
	bool FpsDisplay_ReadoutEnabled();

	// 2026-09-05: pre-pays the readout's one-time costs so its first visible
	// frame does not hitch -- the same lesson as the Shell's startup warm-up
	// in SettingsOverlay.cpp and Notifications::WarmUp(): ImGui 1.92 bakes
	// glyphs lazily, and ImGui_ImplVulkan_UpdateTexture() then does a
	// blocking vkQueueWaitIdle() on the first frame that shows a never-
	// before-drawn glyph. This creates the HUD's ImGui context and texture,
	// draws the digits 0-9 at the configured Hero size in one hidden frame
	// and submits it -- WITHOUT pushing a layer, so nothing reaches the
	// screen and the layer count is untouched. A no-op unless the HUD is
	// enabled, the output size is known, or once it has run. Safe to call
	// from paint_all() before or after FpsDisplay_AddLayer(); intended to be
	// called from the Shell's startup warm-up block.
	void FpsDisplay_WarmUp();

	// Called right after vulkan_composite()/vulkan_screenshot() obtain their
	// compute-queue command buffer, before recording any dispatches that
	// might sample the FPS display's texture -- same cross-queue
	// synchronization role as SettingsOverlay_WaitForRender(), against this
	// feature's own timeline semaphore. A no-op if nothing was rendered this
	// frame.
	void FpsDisplay_WaitForRender( CVulkanCmdBuffer *pComputeCmdBuffer );

	// Issue #22, same contract as SettingsOverlay_CommitReads() -- call once
	// the compute submission is on the queue. No-op when nothing is pending.
	void FpsDisplay_CommitReads();

	// `status:` line: the HUD pictures drawn, and the paints that showed an older one than
	// wanted (the draw had not finished), since the last call.
	void FpsDisplay_TakeDrawStats( uint64_t &ulDraws, uint64_t &ulLatePaints );

	// Declares this feature's settings as the E2 `system.hud` area: the
	// master switch, placement (anchor + margins), font size, update mode,
	// hide-above-X, text colour and outline size -- see
	// this file's header comment and superdoc/features/fps-display.md.
	//
	// This REPLACED FpsDisplay_DrawSettingsPanel(), the six-tab panel issue
	// #59 built and P5 deleted. It is a declaration, not a draw call: it places no pixel,
	// runs at startup rather than per frame, and takes no ImGui context --
	// which is what let the last escape hatch for this area go.
	//
	// Only the SETTINGS half of FpsDisplay.cpp moved. The HUD drawn over the
	// game keeps its own ImGui context, its own offscreen texture and its
	// own submission path, all untouched by the redesign.
	void FpsDisplay_RegisterArea( ui::Registry &reg );
}
