// The delay profiler's smoothing and splitting (Delay profiler area). Pure (every time comes
// in with the call, no globals but Global()), tests/test_delay_profile.cpp.
// What is measured and what is estimated: superdoc/features/delay-profiler.md.
#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "DelaySavings.h"
#include "DelayStages.h"

namespace delayprofile
{
	// Why a paint was composited (bit per reason).
	enum Why : uint32_t
	{
		kFsr = 1u << 0, kNis = 1u << 1, kEffects = 1u << 2, kHud = 1u << 3, kZoom = 1u << 4,
		kFrameGen = 1u << 5, kMotionBlur = 1u << 6, kReshade = 1u << 7, kFilter = 1u << 8,
		kColor = 1u << 9, kBlur = 1u << 10, kFade = 1u << 11, kToast = 1u << 12, kHdr = 1u << 13,
		// What is in the HUD's layer (kHud), so that a crosshair alone is not called a HUD.
		kReadout = 1u << 14, kCrosshair = 1u << 15,
	};

	// The effects of the Shaders page, as bits, in the order their names are listed.
	inline constexpr const char *kFxNames[] = { "Saturation", "Vibrancy", "Color Boost", "Shadow Control", "Pre-Sharpen",
		"Sharpener", "Bloom", "Adaptive Brightness", "Adaptive Gamma", "Adaptive Brightness V2" };
	inline constexpr const char *kFxRows[] = { "image.shaders.saturation", "image.shaders.vibrancy", "image.shaders.color_boost",
		"image.shaders.shadow_lift", "image.shaders.presharpen", "image.shaders.sharpener", "image.shaders.bloom",
		"image.shaders.adaptive_brightness", "image.shaders.adaptive_gamma", "image.shaders.adaptive_brightness_v2" };
	enum Fx : uint32_t { kFxSharpener = 1u << 5, kFxBloom = 1u << 6, kFxAdaptive = 1u << 7, kFxGamma = 1u << 8, kFxV2 = 1u << 9 };

	constexpr uint64_t kWindow = 1'000'000'000ull;      // smoothing window
	constexpr uint64_t kOverlayHold = 500'000'000ull;   // after the menu closed: still not play
	constexpr uint64_t kStale = 3'000'000'000ull;       // older than the last play paint by this: gone
	constexpr uint64_t kGpuEvery = 100'000'000ull;      // GPU timestamps at most this often
	constexpr double kLateShare = 0.10;                 // more pictures than this a refresh late: no wake-up saving

	// How samples become a number: the mean of the last complete window (what was played), one that
	// glides with the samples (live), or the mean of everything since Drop() (who reads it says when).
	enum class Smooth : uint8_t { Window, Glide, SinceDrop };

	class Mean
	{
	public:
		Mean( Smooth e = Smooth::Window ) : m_e( e ) {}
		void Add( double v, uint64_t ulNow )
		{
			if ( m_e != Smooth::Window )
			{
				// Every sample counts the same and fades with its age. Not weighted by the time since the one
				// before: at 60 fps on 144 Hz the frames after a longer gap are those that waited longer.
				const double flKeep = m_e == Smooth::Glide && ulNow > m_ulAt ? std::exp( -double( ulNow - m_ulAt ) / 0.7e9 ) : 1.0;
				m_flSum = m_flSum * flKeep + v;
				m_flWeight = m_flWeight * flKeep + 1.0;
				m_flValue = m_flSum / m_flWeight;
				m_ulAt = ulNow;
				return;
			}
			if ( !m_n )
				m_ulStart = ulNow;
			m_flSum += v;
			m_n++;
			// The first sample, also after a long pause, shows at once.
			if ( ulNow - m_ulStart >= kWindow || !m_ulAt || ulNow > m_ulAt + kStale )
			{
				m_flValue = m_flSum / m_n;
				m_ulAt = ulNow;
				Drop();
			}
		}
		void Drop() { m_flSum = m_flWeight = 0.0; m_n = 0; }
		// The value, or flNone if there is none as fresh as ulPlayedUntil.
		double Get( uint64_t ulPlayedUntil, double flNone = -1.0 ) const
		{
			return m_ulAt && m_ulAt + kStale >= ulPlayedUntil ? m_flValue : flNone;
		}

	private:
		Smooth m_e;
		double m_flSum = 0.0, m_flWeight = 0.0, m_flValue = 0.0;
		uint32_t m_n = 0;
		uint64_t m_ulStart = 0, m_ulAt = 0;
	};

	// The most frequent reason of the last complete window, kept apart for the frames that
	// saved something and those that did not. The window works like Mean's.
	class Reasons
	{
	public:
		using Why = delaysave::Why;
		Reasons( Smooth e = Smooth::Window ) : m_e( e ) {}
		void Add( Why e, bool bSaves, uint64_t ulNow )
		{
			if ( !m_n++ )
				m_ulStart = ulNow;
			m_aun[ bSaves ][ (size_t)e ]++;
			const bool bDone = ulNow - m_ulStart >= kWindow || !m_ulAt || ulNow > m_ulAt + kStale;
			if ( bDone || m_e == Smooth::SinceDrop )
			{
				for ( int b = 0; b < 2; b++ )
				{
					const uint32_t *pMax = std::max_element( m_aun[ b ], std::end( m_aun[ b ] ) );
					m_ae[ b ] = *pMax ? Why( pMax - m_aun[ b ] ) : Why::NoData;
				}
				m_ulAt = ulNow;
				if ( m_e != Smooth::SinceDrop )
					Drop();
			}
		}
		void Drop()
		{
			m_n = 0;
			std::fill( &m_aun[ 0 ][ 0 ], &m_aun[ 0 ][ 0 ] + 2 * (size_t)Why::Count, 0u );
		}
		Why Get( bool bSaves ) const { return m_ae[ bSaves ] != Why::NoData ? m_ae[ bSaves ] : m_ae[ !bSaves ]; }

	private:
		uint32_t m_aun[ 2 ][ (size_t)Why::Count ] = {};
		Why m_ae[ 2 ] = { Why::NoData, Why::NoData };
		Smooth m_e;
		uint32_t m_n = 0;
		uint64_t m_ulStart = 0, m_ulAt = 0;
	};

	// One paint that put a new picture on the screen: a new game frame, or one that Frame generation
	// or Motion blur made.
	struct Paint
	{
		// The game frame's fence signalled. bPaced: the moment the picture shows instead, which for a
		// made one lies between two game frames (at t of the way from one's arrival to the other's).
		uint64_t ulReady = 0;
		uint64_t ulStart = 0;    // paint_all() began
		uint64_t ulEnd = 0;      // Present() returned
		bool bComposited = false;
		bool bOnArrival = false;
		bool bPaced = false;
		// bPaced: the first picture since a new game frame arrived, which had waited this long: the
		// wait it would have had without being held back. -1 = no new game frame since the last one.
		float flOwnWaitMs = -1.0f;
		uint32_t uWhy = 0;
		uint32_t uEffects = 0;          // the Shaders effects that are on (Fx)
		bool bDesktop = true;           // a desktop shows our picture (not DRM)
		float flLeadMs = -1.0f;         // the wake-up lead in use
		float flBlurMs = -1.0f;         // motion blur: half of what this picture mixes
		delaysave::FrameFacts facts;    // for the parts and the savings
	};

	// Everything in ms; -1 = no value.
	struct Snapshot
	{
		bool bPlayed = false;
		bool bComposited = false;
		uint32_t uWhy = 0, uEffects = 0;
		// Drawing, stage by stage, together flDraw. bHudApart: Stage::Hud is known; else HUD and
		// crosshair are in Stage::Output.
		bool bStages = false, bHudApart = false;
		StageTimes stages;
		bool bVrr = false, bDesktop = true;
		bool bGoesAtOnce = false;                    // a picture that is only passed on would not wait for a refresh
		// Consecutive, together the total: in line, held back by frame generation, waiting (with
		// missed refreshes), drawing, head start; and how much older motion blur makes the picture.
		double flLine = -1, flHold = -1, flWait = -1, flDraw = -1, flHead = -1, flBlur = -1, flTotal = -1;
		double flHost = -1;                          // the desktop's own time: NOT in the total
		double flMissed = -1;                        // of flWait: refreshes the picture came too late for
		double flRest = 0;                           // of flWait: from the paint to the next refresh, on Frame generation's own timer
		double flArrivalShare = -1, flExtraShare = -1, flLateShare = -1, flVsyncShare = -1;
		double flLead = -1, flRefresh = 0;
		// The switches during play, and what each saves (on) or would save (off). Wake-up signed.
		delaysave::Shown eShown = delaysave::Shown::OnRefresh;   // Unknown: the host reports nothing one can rely on
		bool bWakeOn = true, bOutputOn = true, bOutputAtLeast = false;
		double flWakeSaves = 0, flOutputSaves = 0;
		delaysave::Why eWake = delaysave::Why::NoData, eOutput = delaysave::Why::NoData;
		// Worked out while the menu is open (DelayMenu.h).
		bool   bMenu = false;
		bool   bPausedByMenu = false;                // frame generation is as it was while playing
		bool   bFgUnknown = false;                   // it was changed and this menu pauses it: worked out from its settings
		double flMenu = -1;                          // what the open menu adds to drawing: in no sum
	};

	// ---- one line per module -------------------------------------------------
	// For anything that draws the delay (THEME-API.md): the snapshot as a list, so
	// that no painter has to know which number may be added to which.
	enum class Kind : uint8_t
	{
		NoData,        // nothing played yet
		Added,         // one part of the total; they follow each other and add up to it
		Off,
		Outside,       // measured, but not added by gamescope: beside every sum (the desktop)
	};
	enum class Id : uint8_t { Line, FrameGen, MotionBlur, Wait, Draw, HeadStart, Host, Count };   // Host is Outside, the rest is in the total
	// The total's causes in the order of a bar. One below delaysave::kShown is left out of a picture.
	inline constexpr Id kCauses[] = { Id::Line, Id::FrameGen, Id::MotionBlur, Id::Wait, Id::Draw, Id::HeadStart };

	struct Entry
	{
		Id eId;
		const char *pszLabel;
		Kind eKind = Kind::NoData;
		double flMs = -1;                       // Added and Outside only
		const char *pszNote = "";               // what the value reads instead of a number
		// For a picture: what to print in tenths of a ms (the causes' add up to nTotal exactly, which
		// separately rounded numbers do not), a word for inside a bar, one line of what happens
		// there, the row or area that changes it with its name, and a sentence for a tooltip.
		int nTenths = 0;
		const char *pszShort = "";
		char szText[ 96 ] = "";
		const char *pszGo = "", *pszGoLabel = "";
		const char *pszTip = "";
	};

	// One of the two low-latency switches.
	struct Saving
	{
		enum class Number : uint8_t
		{
			NoData,      // nothing played yet
			Saves,       // flMs: on = it saves that now, off = it would
			Nothing,     // 0, szWhy says why
			WordsOnly,   // no honest number, szWhy says what it does
			Unknown,     // cannot be known in this position of the switch
		};
		const char *pszLabel;
		const char *pszRow;                     // the switch's registry row
		bool bOn = true;
		Number eNumber = Number::NoData;
		double flMs = 0;                        // never negative
		int nTenths = 0;
		bool bAtLeast = false;                  // a lower bound
		delaysave::Why eWhy = delaysave::Why::NoData;
		char szWhy[ 96 ] = "";
	};

	struct Switches
	{
		bool bWake = true, bOutput = true;
	};

	struct Breakdown
	{
		Entry aEntries[ (size_t)Id::Count ];    // indexed by Id
		double flTotal = -1;                    // the Added ones together; -1 = play first
		bool bHostMissing = false;              // there is a desktop, but it does not report its time
		// Low-latency wake-up, Low-latency output. flTotal already contains what they save:
		// flTotal + flSaved = flWithout, in tenths too.
		Saving aSavings[ 2 ] = { { "Low-latency wake-up", "display.low_latency_wakeup" }, { "Low-latency output", "display.low_latency_output" } };
		double flSaved = 0, flWithout = -1;
		int nTotal = 0, nSaved = 0, nWithout = 0;
		bool bWorkedOut = false;                // a switch was changed since play: every number is worked out
		bool bOnArrival = false;                // new pictures go out when they arrive
		const char *pszGoOut = "";              // the same in words
		const Entry &operator[]( Id e ) const { return aEntries[ (size_t)e ]; }
	};

	// What a redrawn picture was redrawn for: "new frames, 2 effects and more".
	inline void DrawnFor( uint32_t uWhy, uint32_t uEffects, char *psz, size_t cb )
	{
		const uint32_t nEffects = (uint32_t)std::popcount( uEffects );
		char szEffects[ 24 ];
		snprintf( szEffects, sizeof( szEffects ), nEffects > 1 ? "%u effects" : "an effect", nEffects );
		const bool bOnlyLayer = ( uWhy & kHud ) && !( uWhy & ( kReadout | kCrosshair ) );
		const struct { bool b; const char *psz; } aWhat[] = {
			{ ( uWhy & kFrameGen ) != 0, "new frames" }, { ( uWhy & kMotionBlur ) != 0, "blur" },
			{ ( uWhy & kEffects ) != 0, szEffects }, { ( uWhy & kReadout ) || bOnlyLayer, "the HUD" },
			{ ( uWhy & kCrosshair ) != 0, "the crosshair" }, { ( uWhy & kFsr ) != 0, "FSR" }, { ( uWhy & kNis ) != 0, "NIS" },
			{ ( uWhy & kFilter ) != 0, "the scaling filter" }, { ( uWhy & kZoom ) != 0, "Zoom" }, { ( uWhy & kReshade ) != 0, "ReShade" },
			{ ( uWhy & kHdr ) != 0, "HDR" }, { ( uWhy & kColor ) != 0, "colours" }, { ( uWhy & kBlur ) != 0, "the blurred background" },
			{ ( uWhy & kFade ) != 0, "a fade" }, { ( uWhy & kToast ) != 0, "a notification" },
		};
		const char *apsz[ 2 ] = {};
		int n = 0;
		for ( const auto &w : aWhat )
			if ( w.b && n++ < 2 )
				apsz[ n - 1 ] = w.psz;
		if ( !n )
			snprintf( psz, cb, "another window over the game" );
		else if ( n == 1 )
			snprintf( psz, cb, "%s", apsz[ 0 ] );
		else
			snprintf( psz, cb, n == 2 ? "%s and %s" : "%s, %s and more", apsz[ 0 ], apsz[ 1 ] );
	}

	namespace detail
	{
		inline int Tenths( double fl ) { return (int)std::lround( std::max( 0.0, fl ) * 10.0 ); }

		// The two switches' savings as a menu may show them, with the reason of every 0.
		inline void Explain( const Snapshot &s, Saving &wake, Saving &output )
		{
			using delaysave::Why;
			const auto Set = []( Saving &x, bool bOn, double flMs, Why eWhy, bool bAtLeast )
			{
				x.bOn = bOn;
				x.eWhy = eWhy;
				x.flMs = flMs >= delaysave::kShown ? flMs : 0.0;
				x.bAtLeast = bAtLeast && x.flMs > 0;
				x.eNumber = x.flMs > 0 ? Saving::Number::Saves
					: eWhy == Why::HostUnknown || eWhy == Why::HostSilent ? Saving::Number::Unknown
					: eWhy == Why::Limit || eWhy == Why::LateHost ? Saving::Number::WordsOnly
					: Saving::Number::Nothing;
				snprintf( x.szWhy, sizeof( x.szWhy ), "%s", delaysave::Text( eWhy ) );
			};
			const bool bTicks = s.eWake == Why::LateStart || s.eWake == Why::DrawLong || s.eWake == Why::SlowPicture;
			if ( bTicks && s.flLateShare > kLateShare )
			{
				// The longer lead might have caught those refreshes: whatever the leads say, the
				// switch may cost more than it saves here.
				Set( wake, s.bWakeOn, 0.0, Why::LateHost, false );
				snprintf( wake.szWhy, sizeof( wake.szWhy ), s.bWakeOn && s.flWakeSaves >= delaysave::kShown
					? "%d %% of pictures reach the screen a refresh late, try it off"
					: "%d %% of pictures reach the screen a refresh late", (int)std::lround( s.flLateShare * 100.0 ) );
			}
			else
				Set( wake, s.bWakeOn, s.flWakeSaves, s.eWake, false );
			Set( output, s.bOutputOn, s.flOutputSaves, s.eOutput, s.bOutputAtLeast );
		}
	}

	// now: the two switches as they are set now. Different from play (a click in the menu): the
	// numbers are worked out from the last play, bWorkedOut. Any other change since play is not
	// in here: the caller says that the numbers are from before it.
	inline Breakdown Explain( const Snapshot &s, Switches now )
	{
		using delaysave::kShown;
		constexpr const char *kTipWait = "The picture of the game is ready, but the screen can only take a new one at its next refresh.";
		constexpr const char *kTipDraw = "Gamescope-Ritz puts effects, HUD and crosshair into the picture and scales it to your screen.";
		constexpr const char *kTipHead = "It starts a little before the refresh, so it is done in time. What is left over is waiting time.";
		constexpr const char *kTipHost = "Your desktop puts the picture on the screen. It does that for every window, so it does not count as added by Gamescope-Ritz.";
		constexpr const char *kTipHold = "A picture between two of the game's can only be made once the second one is there. Its delay counts from the moment it shows.";
		constexpr const char *kTipBlur = "Every picture contains earlier moments, so on average it is a little older.";
		constexpr const char *kTipLine = "The game is faster than its pictures are taken, so finished ones wait behind older ones.";
		Breakdown b{ {
			{ .eId = Id::Line, .pszLabel = "Frames in line", .pszShort = "in line",
			  .pszGo = "display.fps_limit", .pszGoLabel = "FPS limit", .pszTip = kTipLine },
			{ .eId = Id::FrameGen, .pszLabel = "Frame generation", .pszShort = "new frames",
			  .pszGo = "image.framegen", .pszGoLabel = "Frame generation", .pszTip = kTipHold },
			{ .eId = Id::MotionBlur, .pszLabel = "Motion blur", .pszShort = "blur",
			  .pszGo = "image.motionblur", .pszGoLabel = "Motion blur", .pszTip = kTipBlur },
			{ .eId = Id::Wait, .pszLabel = "Waiting for the screen", .pszShort = "waiting",
			  .pszGo = "display.adaptive_sync", .pszGoLabel = "Adaptive sync", .pszTip = kTipWait },
			{ .eId = Id::Draw, .pszLabel = "Drawing", .pszShort = "drawing",
			  .pszGo = "display.ultra_low_latency", .pszGoLabel = "Ultra low latency", .pszTip = kTipDraw },
			{ .eId = Id::HeadStart, .pszLabel = "Head start", .pszShort = "head start",
			  .pszGo = "display.low_latency_wakeup", .pszGoLabel = "Low-latency wake-up", .pszTip = kTipHead },
			{ .eId = Id::Host, .pszLabel = "Your desktop", .pszShort = "desktop",
			  .pszGo = "display.block_direct_scanout", .pszGoLabel = "Direct scanout", .pszTip = kTipHost },
		} };
		b.aSavings[ 0 ].bOn = now.bWake;
		b.aSavings[ 1 ].bOn = now.bOutput;
		if ( !s.bPlayed )
		{
			for ( Entry &e : b.aEntries )
				e.pszNote = "-";
			for ( Saving &x : b.aSavings )
				snprintf( x.szWhy, sizeof( x.szWhy ), "%s", delaysave::Text( delaysave::Why::NoData ) );
			return b;
		}

		// ---- the savings, and the parts with the switches as they are now
		Saving &wake = b.aSavings[ 0 ], &output = b.aSavings[ 1 ];
		detail::Explain( s, wake, output );
		double flLine = std::max( 0.0, s.flLine ), flWait = s.flWait, flDraw = s.flDraw, flHead = std::max( 0.0, s.flHead );
		// The work on made pictures belongs to what makes them.
		const bool bFg = s.uWhy & kFrameGen, bBlur = s.uWhy & kMotionBlur;
		const double flMaking = s.bStages && ( bFg || bBlur ) ? std::min( s.stages[ Stage::FrameGen ], std::max( 0.0, flDraw ) ) : 0.0;
		if ( flDraw >= 0 )
			flDraw -= flMaking;
		b.flTotal = s.flTotal;
		if ( b.flTotal >= 0 )
		{
			const auto TakeFrom = []( double &flPart, double &flLeft ) { const double fl = std::min( flPart, flLeft ); flPart -= fl; flLeft -= fl; };
			// Off to on: the saving leaves the parts it is made of, and is never more than they hold.
			const auto SwitchedOn = [ & ]( Saving &x, double &flFirst, double &flThen )
			{
				double flLeft = x.flMs;
				TakeFrom( flFirst, flLeft );
				TakeFrom( flThen, flLeft );
				x.flMs -= flLeft;
				b.flTotal -= x.flMs;
			};
			if ( wake.bOn && !now.bWake )
				flHead += wake.flMs, b.flTotal += wake.flMs;
			else if ( !wake.bOn && now.bWake )
				SwitchedOn( wake, flHead, flWait );
			if ( output.bOn && !now.bOutput )
				flWait += output.flMs, b.flTotal += output.flMs;
			else if ( !output.bOn && now.bOutput )
				SwitchedOn( output, output.eWhy == delaysave::Why::Limit ? flLine : flWait, output.eWhy == delaysave::Why::Limit ? flWait : flLine );
		}
		b.bWorkedOut = wake.bOn != now.bWake || output.bOn != now.bOutput;
		if ( output.eWhy == delaysave::Why::HostUnknown && now.bOutput )
			snprintf( output.szWhy, sizeof( output.szWhy ), "unknown until you play with it" );
		wake.bOn = now.bWake;
		output.bOn = now.bOutput;

		// ---- the entries
		const auto At = [ & ]( Id e ) -> Entry & { return b.aEntries[ (size_t)e ]; };
		const auto Set = [ & ]( Id e, bool bOn, double fl, const char *pszNone )
		{
			Entry &x = At( e );
			x.eKind = !bOn ? Kind::Off : fl < 0 ? Kind::NoData : e == Id::Host ? Kind::Outside : Kind::Added;
			x.flMs = bOn ? fl : -1;
			x.nTenths = detail::Tenths( x.flMs );
			x.pszNote = !bOn ? "off" : fl < 0 ? pszNone : "";
		};
		const auto Text = [ & ]( Id e, const char *psz ) { snprintf( At( e ).szText, sizeof( At( e ).szText ), "%s", psz ); };
		Set( Id::Line, true, flLine, "-" );
		Set( Id::FrameGen, bFg, std::max( 0.0, s.flHold ) + flMaking, "-" );
		Set( Id::MotionBlur, bBlur, std::max( 0.0, s.flBlur ) + ( bFg ? 0.0 : flMaking ), "-" );
		Set( Id::Wait, true, flWait, "-" );
		Set( Id::Draw, true, flDraw, "-" );
		Set( Id::HeadStart, true, flHead, "-" );
		Set( Id::Host, s.bDesktop, s.flHost, "not reported" );
		if ( !s.bDesktop )
			At( Id::Host ).pszNote = "none";
		b.bHostMissing = s.bDesktop && s.flTotal >= 0 && s.flHost < 0;

		// ---- words
		b.bOnArrival = s.flArrivalShare > 0.5 || s.bVrr;
		b.pszGoOut = s.flExtraShare > 0.5 ? "on Frame generation's own timer" : s.flArrivalShare > 0.8 || s.bVrr ? "when they arrive"
			: s.flArrivalShare > 0.2 ? "some at once, some on the refresh" : "on the refresh";
		Text( Id::Line, "older pictures go first" );
		Text( Id::Wait, s.bVrr ? "short, the screen adapts" : s.flArrivalShare > 0.5 ? "hardly any, it goes out at once"
			: s.eShown == delaysave::Shown::Unknown ? delaysave::Text( delaysave::Why::HostSilent )
			: s.eShown == delaysave::Shown::AtOnce ? "until the next refresh, then it shows at once" : "until its next refresh" );
		if ( s.flLateShare > kLateShare && s.flMissed >= kShown )
			snprintf( At( Id::Wait ).szText, sizeof( Entry::szText ), "%d %% of pictures miss their refresh", (int)std::lround( s.flLateShare * 100.0 ) );
		if ( s.bComposited )
		{
			char sz[ 72 ];
			// What makes new pictures is a cause of its own; it is named where nothing else is drawn.
			const uint32_t uRest = s.uWhy & ~( kFrameGen | kMotionBlur );
			DrawnFor( uRest ? uRest : s.uWhy, s.uEffects, sz, sizeof( sz ) );
			snprintf( At( Id::Draw ).szText, sizeof( Entry::szText ), "for %s", sz );
		}
		else
			Text( Id::Draw, "nothing is drawn over the game" );
		Text( Id::HeadStart, "begins early, to be ready in time" );
		Text( Id::Host, "also without Gamescope-Ritz" );
		Text( Id::FrameGen, s.bFgUnknown ? "worked out, it is paused in this menu" : s.flHold < 0 ? "the game is fast enough alone" : s.bPausedByMenu ? "as it was while you played, paused in this menu" : "pictures wait for the game's next one" );
		Text( Id::MotionBlur, "mixes in earlier moments" );

		// ---- sums, in ms and in the tenths that are printed
		for ( Saving &x : b.aSavings )
		{
			x.nTenths = detail::Tenths( x.flMs );
			if ( x.bOn )
			{
				b.flSaved += x.flMs;
				b.nSaved += x.nTenths;
			}
		}
		if ( b.flTotal < 0 )
			return b;
		b.flWithout = b.flTotal + b.flSaved;
		b.nTotal = detail::Tenths( b.flTotal );
		b.nWithout = b.nTotal + b.nSaved;
		RoundTo( b.nTotal, std::size( kCauses ), [ & ]( size_t i ) { return At( kCauses[ i ] ).flMs; }, [ & ]( size_t i, int n ) { At( kCauses[ i ] ).nTenths = n; } );
		return b;
	}
	inline Breakdown Explain( const Snapshot &s ) { return Explain( s, Switches{ s.bWakeOn, s.bOutputOn } ); }

	// ---- what is inside a cause ----------------------------------------------------------------
	// Its stages in the order they run. The printed tenths add up to the cause's.
	struct Step
	{
		char szLabel[ 48 ] = "";
		char szText[ 128 ] = "";                // one line of what happens there
		const char *pszGo = "", *pszGoLabel = "";
		const char *pszGroup = "";              // the word for a summary: "Shaders"
		double flMs = 0, flAt = 0;              // flAt: ms after the first one began
		int nTenths = 0;
	};
	constexpr size_t kSteps = kStages + 1;
	inline size_t Steps( const Breakdown &b, const Snapshot &s, Id eCause, Step ( &aOut )[ kSteps ] )
	{
		size_t n = 0;
		const auto Put = [ & ]( double fl, const char *pszLabel, const char *pszText, const char *pszGo = "", const char *pszGoLabel = "", const char *pszGroup = "" )
		{
			Step &x = aOut[ n++ ];
			x = {};
			snprintf( x.szLabel, sizeof( x.szLabel ), "%s", pszLabel );
			snprintf( x.szText, sizeof( x.szText ), "%s", pszText );
			x.pszGo = pszGo;
			x.pszGoLabel = pszGoLabel;
			x.pszGroup = pszGroup;
			x.flMs = std::max( 0.0, fl );
		};
		const Entry &e = b[ eCause ];
		if ( e.eKind != Kind::Added )
			return 0;
		const StageTimes &t = s.stages;
		const bool bMade = s.bStages && t[ Stage::FrameGen ] > 0;
		if ( eCause == Id::Wait && s.flMissed >= delaysave::kShown )
		{
			char sz[ 80 ];
			snprintf( sz, sizeof( sz ), "%d %% of pictures come too late for theirs and wait for the next", (int)std::lround( std::max( 0.0, s.flLateShare ) * 100.0 ) );
			Put( e.flMs - s.flMissed, "Until the refresh", "the picture is there before the screen can take it", "display.adaptive_sync", "Adaptive sync" );
			Put( s.flMissed, "Missed refreshes", sz, "display.low_latency_wakeup", "Low-latency wake-up" );
		}
		else if ( eCause == Id::FrameGen && s.flHold >= 0 )
		{
			Put( s.flHold, "Holding back", "until the game's next picture is there", "framegen.priority", "Pacing" );
			if ( bMade )
				Put( t[ Stage::FrameGen ], "Making the new pictures", ( s.uWhy & kMotionBlur ) ? "the graphics card, with the blur in the same work" : "work of the graphics card", "framegen.motion_version", "Motion version" );
		}
		else if ( eCause == Id::MotionBlur && bMade && !( s.uWhy & kFrameGen ) )
		{
			Put( s.flBlur, "Older moments", "mixed into every picture", "motion_blur.amount", "Blur amount" );
			Put( t[ Stage::FrameGen ], "Making the blur", "work of the graphics card", "motion_blur.samples", "Quality" );
		}
		else if ( eCause == Id::Draw && s.bStages )
		{
			const auto At = [ & ]( Stage x ) { return t[ x ]; };
			Put( At( Stage::Prepare ), "Getting ready", "the processor collects everything for the picture", "", "", "getting ready" );
			if ( s.bComposited )
			{
				Put( At( Stage::Behind ), "Waiting for the graphics card", "it is still busy with the game; an FPS limit below its best helps", "display.fps_limit", "FPS limit", "busy graphics card" );
				if ( s.uWhy & kReshade )
					Put( At( Stage::ReShade ), "Your own ReShade file", "with the wait for it", "image.shaders", "Shaders", "Shaders" );
				// The effects: one alone is one stage, whatever it is made of.
				if ( const uint32_t u = s.uEffects; ( s.uWhy & kEffects ) && std::has_single_bit( u ) )
				{
					const int i = std::countr_zero( u );
					Put( At( Stage::Measure ) + At( Stage::Bloom ) + At( Stage::Contrast ) + At( Stage::Sharpener ) + At( Stage::Effects ),
						kFxNames[ i ], "an effect from Shaders", kFxRows[ i ], kFxNames[ i ], "Shaders" );
				}
				else if ( s.uWhy & kEffects )
				{
					// Every one that is on, also at 0.0: a list must not jump while it is read.
					const auto Fx = [ & ]( Stage x, uint32_t uFx, const char *pszText )
					{
						const int i = std::countr_zero( uFx & u );
						if ( uFx & u )
							Put( At( x ), kFxNames[ i ], pszText, kFxRows[ i ], kFxNames[ i ], "Shaders" );
					};
					Fx( Stage::Measure, kFxAdaptive | kFxGamma | kFxV2, "measures how bright the picture is" );
					Fx( Stage::Bloom, kFxBloom, "makes the glow" );
					Fx( Stage::Contrast, kFxV2, "finds bright and dark areas" );
					Fx( Stage::Sharpener, kFxSharpener, "looks for edges" );
					std::string sNames;
					for ( size_t i = 0; i < std::size( kFxNames ); i++ )
						if ( u & ( 1u << i ) )
							sNames += ( sNames.empty() ? "" : ", " ) + std::string( kFxNames[ i ] );
					Put( At( Stage::Effects ), "All effects in one go", sNames.c_str(), "image.shaders", "Shaders", "Shaders" );
				}
				if ( s.uWhy & kZoom )
					Put( At( Stage::Zoom ), "Zoom", "while you hold it", "system.zoom", "Zoom", "Zoom" );
				if ( ( s.uWhy & ( kFsr | kNis ) ) || At( Stage::Upscale ) > 0 )
					Put( At( Stage::Upscale ), "Upscaling", s.uWhy & kNis ? "NIS" : "FSR", "display.upscaling", "Upscaling", "Upscaling" );
				const bool bCross = s.uWhy & kCrosshair, bHud = ( s.uWhy & kReadout ) || !bCross;
				const char *pszHud = bHud && bCross ? "HUD and crosshair" : bHud ? "HUD" : "Crosshair";
				constexpr const char *kGoUltra = "display.ultra_low_latency";   // with it there is no such pass
				const char *pszFinal = s.uWhy & kFsr ? "sharpened by FSR, in your screen's colours" : "in your screen's size and colours";
				if ( ( s.uWhy & kHud ) && s.bHudApart )
				{
					Put( At( Stage::Hud ), pszHud, "laid over the picture", bHud ? "system.hud" : "system.crosshair", bHud ? "HUD" : "Crosshair", pszHud );
					Put( At( Stage::Output ), "Final picture", pszFinal, kGoUltra, "Ultra low latency", "final picture" );
				}
				else if ( s.uWhy & kHud )
					Put( At( Stage::Output ), "Final picture with the HUD", "one go: the HUD's share shows while this menu is open", "system.hud", "HUD", "final picture" );
				else
					Put( At( Stage::Output ), "Final picture", pszFinal, kGoUltra, "Ultra low latency", "final picture" );
				if ( At( Stage::Capture ) > 0 )
					Put( At( Stage::Capture ), "Copy for a recording", "something records the picture", "", "", "recording" );
			}
			Put( At( Stage::HandOver ), "Handing it on", s.bDesktop ? "to your desktop" : "to the screen", "", "", "getting ready" );
		}
		if ( n < 2 )
			return 0;
		RoundTo( e.nTenths, n, [ & ]( size_t i ) { return aOut[ i ].flMs; }, [ & ]( size_t i, int nT ) { aOut[ i ].nTenths = nT; } );
		double flAt = 0;
		for ( size_t i = 0; i < n; i++ )
		{
			aOut[ i ].flAt = flAt;
			flAt += aOut[ i ].flMs;
		}
		return n;
	}

	// "Upscaling 0.6, Shaders 0.3, HUD 0.1": what a cause is made of, largest first. "" = nothing to tell.
	inline std::string Summary( const Step *pSteps, size_t nSteps, size_t nMost = 3 )
	{
		struct Sum { std::string_view sGroup; int n; };
		std::vector<Sum> v;
		for ( size_t i = 0; i < nSteps; i++ )
		{
			const Step &x = pSteps[ i ];
			const std::string_view sGroup = *x.pszGroup ? x.pszGroup : x.szLabel;
			auto it = std::ranges::find( v, sGroup, &Sum::sGroup );
			if ( it == v.end() )
				it = v.insert( v.end(), { sGroup, 0 } );
			it->n += x.nTenths;
		}
		std::ranges::stable_sort( v, std::greater{}, &Sum::n );
		std::string s;
		for ( const Sum &x : v )
		{
			if ( !x.n || !nMost-- )
				break;
			s += ( s.empty() ? "" : ", " ) + std::string( x.sGroup ) + " " + std::to_string( x.n / 10 ) + "." + std::to_string( x.n % 10 );
		}
		return s;
	}

	// What Ultra low latency would take off the total right now: nothing is drawn over the game, and a
	// picture that is only passed on goes out as soon as the output allows. < 0 = not known.
	inline double UltraSaves( const Snapshot &s )
	{
		if ( s.flTotal < 0 || ( s.bComposited && !s.bStages ) )
			return -1;
		constexpr uint32_t kHeldOff = kEffects | kReshade | kHud | kReadout | kCrosshair | kFrameGen | kMotionBlur | kFsr | kNis;
		const bool bStillDrawn = s.bComposited && ( s.uWhy & ~kHeldOff );
		StageTimes t = s.stages;
		for ( Stage e : { Stage::FrameGen, Stage::ReShade, Stage::Measure, Stage::Bloom, Stage::Contrast, Stage::Sharpener, Stage::Effects, Stage::Hud } )
			t[ e ] = 0;
		if ( s.uWhy & ( kFsr | kNis ) )   // they act as Linear, which is part of the last pass
			t[ Stage::Upscale ] = 0;
		if ( !bStillDrawn )
			t[ Stage::Behind ] = t[ Stage::Upscale ] = t[ Stage::Output ] = 0;
		const double flDraw = s.bComposited ? t.Sum() : s.flDraw;
		double flWait = std::max( 0.0, s.flWait ), flHead = std::max( 0.0, s.flHead );
		if ( s.bGoesAtOnce && !bStillDrawn )
			flWait = flHead = 0;
		else if ( s.flExtraShare > 0.5 && s.flRefresh > 0 )
		{
			// Frame generation's timer goes, the refresh paces the pictures again: half a refresh on average.
			flWait = s.flRefresh * 0.5;
			flHead = std::max( 0.0, std::max( flDraw, 0.75 ) + 0.75 - flDraw );
		}
		else if ( flHead > 0 )   // on a refresh: the wake-up is as early as drawing needs, CVBlankTimer::MeasuredLead()
			flHead = std::max( 0.0, std::min( s.flDraw + flHead, std::max( flDraw, 0.75 ) + 0.75 ) - flDraw );
		return std::max( 0.0, s.flTotal - std::max( 0.0, s.flLine ) - flWait - flDraw - flHead );
	}

	// ---- frame generation's hold, live ----------------------------------------
	// How far the pacer runs behind the game (its own number; what frame generation adds to the delay
	// is Id::FrameGen). It runs behind the open menu too. Smoothed with a time constant of 0.7 s; the
	// printed number changes at most four times a second.
	class LiveHold
	{
	public:
		enum class State : uint8_t { Off, Live, LastPlay };   // Off = no number
		struct Out
		{
			State eState = State::Off;
			double flMs = -1;        // for a bar that glides
			double flShown = -1;     // for the printed number
		};
		// bOn: the switch; bGenerating: right now; flNow: the pacer's hold; flPlay: Snapshot::flHold.
		Out Update( uint64_t ulNow, bool bOn, bool bGenerating, double flNow, double flPlay )
		{
			if ( !bOn || !bGenerating )
			{
				m_ulAt = 0;
				// Paused, though it generated during play: the menu did that.
				return bOn && flPlay >= 0 ? Out{ State::LastPlay, flPlay, flPlay } : Out{};
			}
			if ( !m_ulAt || ulNow - m_ulAt > kWindow )
			{
				m_fl = m_flShown = flNow;
				m_ulShownAt = ulNow;
			}
			else
				m_fl += ( flNow - m_fl ) * ( 1.0 - std::exp( -double( ulNow - m_ulAt ) / 0.7e9 ) );
			m_ulAt = ulNow;
			if ( ulNow - m_ulShownAt >= 250'000'000ull )
			{
				m_flShown = m_fl;
				m_ulShownAt = ulNow;
			}
			return { State::Live, m_fl, m_flShown };
		}

	private:
		double m_fl = 0, m_flShown = 0;
		uint64_t m_ulAt = 0, m_ulShownAt = 0;
	};

	class Profiler
	{
	public:
		Profiler( Smooth e = Smooth::Window ) : m_e( e ) { for ( Mean *p : All() ) *p = Mean( e ); m_WakeWhy = m_OutputWhy = Reasons( e ); }

		// The menu or launcher is in the picture being painted: values freeze (DelayMenu.h goes on).
		// True on the first menu paint after play: the values are now what the picture keeps.
		bool Overlay( uint64_t ulNow )
		{
			std::scoped_lock lock( m_Mutex );
			m_ulFrozenUntil = ulNow + kOverlayHold;
			const bool bFirst = !m_bNewStretch;
			m_bNewStretch = true;
			DropAll();
			return bFirst;
		}

		// From here on only new samples count.
		void Restart()
		{
			std::scoped_lock lock( m_Mutex );
			DropAll();
			m_bStages = m_bPlayed = false;
		}

		// False: it does not count (not a new picture, or the values are frozen).
		bool Note( const Paint &p )
		{
			using namespace delaysave;
			if ( !p.ulReady || p.ulReady > p.ulStart || p.ulEnd < p.ulStart )
				return false;
			const Saved saved = Of( p.facts, p.ulReady, p.ulStart );
			const double flWait = delaysave::Ms( p.ulStart - p.ulReady );
			const double flLine = p.bPaced ? 0.0 : std::min( InLineMs( p.facts ), flWait ), flHead = HeadStartMs( p.facts, p.ulEnd );
			std::scoped_lock lock( m_Mutex );
			if ( p.ulStart < m_ulFrozenUntil )
				return false;
			m_bPlayed = true;
			m_ulPlayedUntil = p.ulEnd;
			m_Last = p;
			if ( !p.bComposited )
				m_Last.uWhy &= kFrameGen | kMotionBlur;
			m_Line.Add( flLine, p.ulEnd );
			// How long this picture waited, and how long the game's own did: the difference is what
			// holding back adds.
			m_Age.Add( flWait - flLine, p.ulEnd );
			if ( !p.bPaced || p.flOwnWaitMs >= 0 )
				m_Wait.Add( p.bPaced ? p.flOwnWaitMs : flWait - flLine, p.ulEnd );
			m_Paced.Add( p.bPaced ? 1.0 : 0.0, p.ulEnd );
			m_Draw.Add( Ms( p.ulEnd - p.ulStart ), p.ulEnd );
			m_Head.Add( flHead, p.ulEnd );
			m_Blur.Add( std::max( 0.0f, p.flBlurMs ), p.ulEnd );
			m_Arrival.Add( p.bOnArrival ? 1.0 : 0.0, p.ulEnd );
			m_Extra.Add( p.facts.eCause == Cause::Extra ? 1.0 : 0.0, p.ulEnd );
			m_WakeSaves.Add( saved.flWake, p.ulEnd );
			m_WakeWhy.Add( saved.eWake, saved.flWake >= kShown, p.ulEnd );
			m_OutputSaves.Add( saved.flOutput, p.ulEnd );
			m_OutputWhy.Add( saved.eOutput, saved.flOutput >= kShown, p.ulEnd );
			if ( saved.flOutput > 0 )
				m_AtLeast.Add( saved.bAtLeast ? 1.0 : 0.0, p.ulEnd );
			m_bNewStretch = false;
			if ( p.flLeadMs >= 0 ) m_Lead.Add( p.flLeadMs, p.ulEnd );
			return true;
		}

		// A new picture's commit to the host, when its presentation feedback says "shown".
		// ulTarget: the refresh it was painted for, 0 = none; eShown: how it says so.
		void Host( uint64_t ulCommit, uint64_t ulPresented, uint64_t ulTarget = 0, uint64_t ulRefresh = 0, delaysave::Shown eShown = delaysave::Shown::OnRefresh )
		{
			if ( ulPresented < ulCommit || ulPresented - ulCommit > kWindow )
				return;
			const delaysave::HostSplit h = delaysave::SplitHost( ulCommit, ulPresented, ulTarget, ulRefresh, eShown );
			std::scoped_lock lock( m_Mutex );
			if ( ulCommit < m_ulFrozenUntil )
				return;
			m_Host.Add( h.flDesktop, ulPresented );
			m_Missed.Add( h.flMissed, ulPresented );
			m_Rest.Add( h.flRest, ulPresented );
			m_Late.Add( h.bLate ? 1.0 : 0.0, ulPresented );
			if ( eShown != delaysave::Shown::Unknown )
				m_Vsync.Add( eShown == delaysave::Shown::OnRefresh ? 1.0 : 0.0, ulPresented );
		}

		// True at most every kGpuEvery during play: time this composite stage by stage.
		bool GpuDue( uint64_t ulNow )
		{
			std::scoped_lock lock( m_Mutex );
			if ( ulNow < m_ulFrozenUntil || ulNow < m_ulGpuDue )
				return false;
			m_ulGpuDue = ulNow + kGpuEvery;
			return true;
		}

		// The stages of a composited paint that began at ulStart. bHudApart: Stage::Hud is its own.
		void Stages( uint64_t ulStart, uint64_t ulNow, const StageTimes &t, bool bHudApart = false )
		{
			std::scoped_lock lock( m_Mutex );
			if ( ulStart < m_ulFrozenUntil )
				return;
			for ( size_t i = 0; i < kStages; i++ )
				m_aStage[ i ].Add( t.aMs[ i ], ulNow );
			m_Menu.Add( t.flMenu, ulNow );
			m_bStages = true;
			m_bHudApart = bHudApart;
		}

		// pPlay: what only play can tell (the desktop's reports), for a profiler of a menu's pictures.
		Snapshot Read( const Snapshot *pPlay = nullptr ) const
		{
			using delaysave::Why;
			using delaysave::Shown;
			std::scoped_lock lock( m_Mutex );
			const uint64_t t = m_ulPlayedUntil;
			Snapshot s;
			s.bPlayed = m_bPlayed;
			if ( !m_bPlayed )
				return s;
			const delaysave::FrameFacts &f = m_Last.facts;
			s.bComposited = m_Last.bComposited;
			s.uWhy = m_Last.uWhy;
			s.uEffects = m_Last.uEffects;
			s.bVrr = f.bVrr;
			s.bGoesAtOnce = f.bVrr || ( f.bTearing && f.bAsyncGame && !f.bOverlayUp );
			s.bDesktop = m_Last.bDesktop;
			s.bWakeOn = f.bWakeOn;
			s.bOutputOn = f.bOutputOn;
			s.flLine = m_Line.Get( t );
			s.flDraw = m_Draw.Get( t );
			s.flHost = pPlay ? pPlay->flHost : m_Host.Get( t );
			s.flMissed = pPlay ? pPlay->flMissed : m_Missed.Get( t );
			s.flLateShare = pPlay ? pPlay->flLateShare : m_Late.Get( t );
			s.flVsyncShare = pPlay ? pPlay->flVsyncShare : m_Vsync.Get( t );
			s.flArrivalShare = m_Arrival.Get( t );
			s.flExtraShare = m_Extra.Get( t );
			s.flLead = m_Lead.Get( t );
			s.flRefresh = delaysave::Ms( f.ulRefresh );
			s.flBlur = s.uWhy & kMotionBlur ? std::max( 0.0, m_Blur.Get( t ) ) : -1.0;

			// What frame generation holds back is what its pictures are older than the wait the game's
			// own would have had; where that is not more, nothing is held back.
			const double flAge = m_Age.Get( t );
			s.flWait = m_Wait.Get( t );
			if ( flAge >= 0 && ( s.flWait < 0 || s.flWait > flAge || !( s.uWhy & kFrameGen ) ) )
				s.flWait = flAge;
			if ( ( s.uWhy & kFrameGen ) && flAge >= 0 && m_Paced.Get( t ) > 0.01 )
				s.flHold = flAge - s.flWait;

			// A picture shown without waiting for a refresh has no head start, and an earlier or
			// later wake-up does not move it: both count for the share that did wait.
			const double flVsync = s.flVsyncShare < 0 ? 1.0 : s.flVsyncShare;
			const double flHead = m_Head.Get( t ), flWake = m_WakeSaves.Get( t, kNone ), flOutput = m_OutputSaves.Get( t );
			s.flHead = flHead >= 0 ? flHead * flVsync : -1.0;
			s.flWakeSaves = flWake == kNone ? 0.0 : flWake * flVsync;
			s.eWake = m_WakeWhy.Get( s.flWakeSaves >= delaysave::kShown );
			// How the host shows pictures: told by its reports, and on DRM by us being the one.
			s.eShown = !s.bDesktop ? ( f.bTorn ? Shown::AtOnce : Shown::OnRefresh )
				: s.flVsyncShare < 0 ? Shown::Unknown : s.flVsyncShare < 0.5 ? Shown::AtOnce : Shown::OnRefresh;
			const bool bTicks = s.eWake == Why::LateStart || s.eWake == Why::DrawLong || s.eWake == Why::SlowPicture;
			if ( s.eShown == Shown::Unknown && bTicks )
			{
				s.flWakeSaves = 0.0;   // nobody knows
				s.eWake = Why::HostSilent;
			}
			else if ( s.eShown == Shown::AtOnce && s.flWakeSaves < delaysave::kShown && ( bTicks || s.eWake == Why::OnArrival ) )
				s.eWake = Why::AtOnce;
			s.flOutputSaves = std::max( 0.0, flOutput );
			s.eOutput = m_OutputWhy.Get( s.flOutputSaves >= delaysave::kShown );
			s.bOutputAtLeast = m_AtLeast.Get( t ) > 0.5;

			// Consecutive parts, so they may be added. The desktop's is not one of them.
			if ( s.flWait >= 0 && s.flDraw >= 0 )
			{
				// A menu's pictures have no reports of their own; without any from play it is half a refresh.
				const double flRest = pPlay ? pPlay->flRest : m_Rest.Get( t );
				if ( s.flExtraShare > 0.5 && flVsync >= 0.5 && !s.bVrr )
					s.flRest = flRest > 0 ? flRest : pPlay && pPlay->flExtraShare <= 0.5 && s.flVsyncShare >= 0.5 ? s.flRefresh * 0.5 : 0.0;
				s.flWait += std::max( 0.0, s.flMissed ) + s.flRest;
				s.flTotal = std::max( 0.0, s.flLine ) + std::max( 0.0, s.flHold ) + std::max( 0.0, s.flBlur ) + s.flWait + s.flDraw + std::max( 0.0, s.flHead );
			}
			s.bStages = m_bStages && s.flDraw >= 0;
			if ( s.bStages )
			{
				for ( size_t i = 0; i < kStages; i++ )
					s.stages.aMs[ i ] = std::max( 0.0, m_aStage[ i ].Get( t ) );
				s.bHudApart = m_bHudApart;
				FitTo( s.stages, s.flDraw );
				s.flMenu = m_Menu.Get( t );
			}
			return s;
		}

	private:
		static constexpr double kNone = -1e9;   // a signed mean without a value
		static double Ms( uint64_t ulNs ) { return delaysave::Ms( ulNs ); }
		std::vector<Mean *> All()
		{
			std::vector<Mean *> v{ &m_Line, &m_Age, &m_Wait, &m_Paced, &m_Draw, &m_Head, &m_Host, &m_Missed, &m_Rest, &m_Late, &m_Vsync, &m_Arrival, &m_Extra, &m_Lead,
			                       &m_WakeSaves, &m_OutputSaves, &m_AtLeast, &m_Blur, &m_Menu };
			for ( Mean &m : m_aStage )
				v.push_back( &m );
			return v;
		}
		void DropAll()
		{
			for ( Mean *p : All() )
				p->Drop();
			m_WakeWhy.Drop();
			m_OutputWhy.Drop();
		}

		Smooth m_e;
		mutable std::mutex m_Mutex;
		Mean m_Line, m_Age, m_Wait, m_Paced, m_Draw, m_Head, m_Host, m_Missed, m_Rest, m_Late, m_Vsync, m_Arrival, m_Extra, m_Lead;
		Mean m_WakeSaves, m_OutputSaves, m_AtLeast, m_Blur, m_Menu, m_aStage[ kStages ];
		Reasons m_WakeWhy, m_OutputWhy;
		uint64_t m_ulFrozenUntil = 0, m_ulPlayedUntil = 0, m_ulGpuDue = 0;
		bool m_bPlayed = false, m_bNewStretch = false, m_bStages = false, m_bHudApart = false;
		Paint m_Last;
	};

	inline Profiler &Global()
	{
		static Profiler s_Profiler;
		return s_Profiler;
	}
}
