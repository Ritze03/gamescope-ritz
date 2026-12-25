// The delay profiler's smoothing and splitting (Compatibility area). Pure (every time comes
// in with the call, no globals but Global()), tests/test_delay_profile.cpp.
// What is measured and what is estimated: superdoc/features/delay-profiler.md.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <mutex>

#include "DelaySavings.h"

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

	constexpr uint64_t kWindow = 1'000'000'000ull;      // smoothing window
	constexpr uint64_t kOverlayHold = 500'000'000ull;   // after the menu closed: still not play
	constexpr uint64_t kStale = 3'000'000'000ull;       // older than the last play paint by this: gone
	constexpr uint64_t kGpuEvery = 100'000'000ull;      // GPU timestamps at most this often
	constexpr size_t kFrames = 240;                     // new game frames the graph holds
	constexpr double kLateShare = 0.10;                 // more pictures than this a refresh late: no wake-up saving

	// Mean of the last complete window of samples.
	class Mean
	{
	public:
		void Add( double v, uint64_t ulNow )
		{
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
		void Drop() { m_flSum = 0.0; m_n = 0; }
		// The value, or flNone if there is none as fresh as ulPlayedUntil.
		double Get( uint64_t ulPlayedUntil, double flNone = -1.0 ) const
		{
			return m_ulAt && m_ulAt + kStale >= ulPlayedUntil ? m_flValue : flNone;
		}

	private:
		double m_flSum = 0.0, m_flValue = 0.0;
		uint32_t m_n = 0;
		uint64_t m_ulStart = 0, m_ulAt = 0;
	};

	// The most frequent reason of the last complete window, kept apart for the frames that
	// saved something and those that did not. The window works like Mean's.
	class Reasons
	{
	public:
		using Why = delaysave::Why;
		void Add( Why e, bool bSaves, uint64_t ulNow )
		{
			if ( !m_n++ )
				m_ulStart = ulNow;
			m_aun[ bSaves ][ (size_t)e ]++;
			if ( ulNow - m_ulStart >= kWindow || !m_ulAt || ulNow > m_ulAt + kStale )
			{
				for ( int b = 0; b < 2; b++ )
				{
					const uint32_t *pMax = std::max_element( m_aun[ b ], std::end( m_aun[ b ] ) );
					m_ae[ b ] = *pMax ? Why( pMax - m_aun[ b ] ) : Why::NoData;
				}
				m_ulAt = ulNow;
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
		uint32_t m_n = 0;
		uint64_t m_ulStart = 0, m_ulAt = 0;
	};

	// One paint that reached the screen with a new game frame.
	struct Paint
	{
		uint64_t ulReady = 0;    // the game frame's fence signalled
		uint64_t ulStart = 0;    // paint_all() began
		uint64_t ulEnd = 0;      // Present() returned
		bool bComposited = false;
		bool bOnArrival = false;
		uint32_t uWhy = 0;
		uint32_t nEffects = 0;          // how many Shaders effects are on
		bool bHoldHalf = false;         // frame generation's Pacing is Low latency
		bool bDesktop = true;           // a desktop shows our picture (not DRM)
		float flLeadMs = -1.0f;         // the wake-up lead in use
		float flEffectsGpuMs = -1.0f;   // the effects pre-pass's own GPU timer
		float flHoldMs = -1.0f;         // frame generation's hold (pacer)
		float flBlurMs = -1.0f;         // motion blur: half its window
		delaysave::FrameFacts facts;    // for the parts and the savings
	};

	// Everything in ms; -1 = no value.
	struct Snapshot
	{
		bool bPlayed = false;
		bool bComposited = false;
		uint32_t uWhy = 0;
		uint32_t nEffects = 0;
		bool bVrr = false, bHoldHalf = false, bDesktop = true;
		// Consecutive, together the total: in line, waiting (with missed refreshes), drawing, head start.
		double flLine = -1, flWait = -1, flDraw = -1, flHead = -1, flTotal = -1;
		double flHost = -1;                          // the desktop's own time: NOT in the total
		double flMissed = -1;                        // of flWait: refreshes the picture came too late for
		double flArrivalShare = -1, flExtraShare = -1, flLateShare = -1, flVsyncShare = -1;
		double flGpu = -1, flMotionSearch = -1, flEffects = -1, flBehind = -1, flHold = -1, flBlur = -1;
		double flLead = -1;
		// The switches during play, and what each saves (on) or would save (off). Wake-up signed.
		delaysave::Shown eShown = delaysave::Shown::OnRefresh;   // Unknown: the host reports nothing one can rely on
		bool bWakeOn = true, bOutputOn = true, bOutputAtLeast = false;
		double flWakeSaves = 0, flOutputSaves = 0;
		delaysave::Why eWake = delaysave::Why::NoData, eOutput = delaysave::Why::NoData;
	};

	// ---- one line per module -------------------------------------------------
	// For anything that draws the delay (THEME-API.md): the snapshot as a list, so
	// that no painter has to know which number may be added to which.
	enum class Kind : uint8_t
	{
		NoData,        // nothing played yet
		Measured,      // a consecutive span; the only kind that adds up to the total
		PartOf,        // measured, but contained in `eParent`: never add it
		Estimate,      // on top of the total, not a measured span
		SharedPass,    // on, inside the one GPU pass: no time of its own
		NotMeasured,   // on, but nothing measures it here
		Off,
		Outside,       // measured, but not added by gamescope: beside every sum (the desktop)
	};
	enum class Id : uint8_t
	{
		Wait, Draw, Host,                       // Host is Outside, the other two are in the total
		Gpu, Effects, MotionSearch,             // parts
		Upscale, Hud, Zoom,                     // shared pass
		FrameGen, MotionBlur,                   // estimates
		Line, HeadStart,                        // in the total
		Behind, DrawRest,                       // parts of Draw
		Count,
	};
	// The total's causes in the order in time. One below delaysave::kShown is left out of a picture.
	inline constexpr Id kCauses[] = { Id::Line, Id::Wait, Id::Draw, Id::HeadStart };

	struct Entry
	{
		Id eId;
		const char *pszLabel;
		Kind eKind = Kind::NoData;
		double flMs = -1;                       // Measured, Outside, PartOf and Estimate only
		Id eParent = Id::Count;                 // PartOf: inside which entry
		const char *pszArea = "";               // the area that sets it; "" = none
		const char *pszNote = "";               // what the value reads instead of a number
		// For a picture: what to print in tenths of a ms (the causes' add up to nTotal exactly, which
		// separately rounded numbers do not), a word for inside a bar, one line of what happens
		// there, the row or area that changes it with its name, and a sentence for a tooltip.
		int nTenths = 0;
		const char *pszShort = "";
		char szText[ 80 ] = "";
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
		double flTotal = -1;                    // the Measured ones added; -1 = play first
		bool bHostMissing = false;              // there is a desktop, but it does not report its time
		double flEstimates = 0;                 // comes on top; say so when you show it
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
	inline void DrawnFor( uint32_t uWhy, uint32_t nEffects, char *psz, size_t cb )
	{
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

	constexpr const char *HoldText( bool bHalf ) { return bHalf ? "holds back half a game frame" : "holds back one game frame"; }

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
		constexpr const char *kTipDraw = "Gamescope-Ritz puts effects, HUD, crosshair and new frames into the picture.";
		constexpr const char *kTipHead = "It starts a little before the refresh, so it is done in time. What is left over is waiting time.";
		constexpr const char *kTipHost = "Your desktop puts the picture on the screen. It does that for every window, so it does not count as added by Gamescope-Ritz.";
		constexpr const char *kTipHold = "A frame in between can only be made once the next real frame is there. So every picture is held back this long.";
		constexpr const char *kTipBlur = "Every picture contains earlier moments, so on average it is a little older.";
		constexpr const char *kTipLine = "The game is faster than its pictures are taken, so finished ones wait behind older ones.";
		Breakdown b{ {
			{ .eId = Id::Wait, .pszLabel = "Waiting for the screen", .pszShort = "waiting",
			  .pszGo = "display.adaptive_sync", .pszGoLabel = "Adaptive sync", .pszTip = kTipWait },
			{ .eId = Id::Draw, .pszLabel = "Drawing", .pszShort = "drawing", .pszTip = kTipDraw },
			{ .eId = Id::Host, .pszLabel = "Your desktop", .pszShort = "desktop",
			  .pszGo = "display.block_direct_scanout", .pszGoLabel = "Direct scanout", .pszTip = kTipHost },
			{ Id::Gpu, "Graphics card work" },
			{ .eId = Id::Effects, .pszLabel = "Shader effects", .pszArea = "image.shaders" },
			{ .eId = Id::MotionSearch, .pszLabel = "Motion search", .pszArea = "image.framegen" },
			{ .eId = Id::Upscale, .pszLabel = "FSR / NIS", .pszArea = "display.upscaling" },
			{ .eId = Id::Hud, .pszLabel = "HUD and crosshair", .pszArea = "system.hud" },
			{ .eId = Id::Zoom, .pszLabel = "Zoom", .pszArea = "system.zoom" },
			{ .eId = Id::FrameGen, .pszLabel = "Frame generation", .pszArea = "image.framegen",
			  .pszGo = "framegen.priority", .pszGoLabel = "Pacing", .pszTip = kTipHold },
			{ .eId = Id::MotionBlur, .pszLabel = "Motion blur", .pszArea = "image.motionblur",
			  .pszGo = "motion_blur.amount", .pszGoLabel = "Blur amount", .pszTip = kTipBlur },
			{ .eId = Id::Line, .pszLabel = "Frames in line", .pszShort = "in line",
			  .pszGo = "display.fps_limit", .pszGoLabel = "FPS limit", .pszTip = kTipLine },
			{ .eId = Id::HeadStart, .pszLabel = "Head start", .pszShort = "head start",
			  .pszGo = "display.low_latency_wakeup", .pszGoLabel = "Low-latency wake-up", .pszTip = kTipHead },
			{ Id::Behind, "Behind the game on the graphics card" },
			{ Id::DrawRest, "HUD and the rest" },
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
		const auto Set = [ & ]( Id e, bool bOn, double fl, Kind eKind, const char *pszNone, Id eParent = Id::Count )
		{
			Entry &x = At( e );
			x.eKind = !bOn ? Kind::Off : fl < 0 ? Kind::NotMeasured : eKind;
			x.flMs = bOn ? fl : -1;
			x.nTenths = detail::Tenths( x.flMs );
			x.eParent = eParent;
			x.pszNote = !bOn ? "off" : fl < 0 ? pszNone : "";
		};
		const auto Shared = [ & ]( Id e, uint32_t uBits )
		{
			Entry &x = At( e );
			x.eKind = s.uWhy & uBits ? Kind::SharedPass : Kind::Off;
			x.pszNote = s.uWhy & uBits ? "in the shared pass" : "off";
		};
		const auto Text = [ & ]( Id e, const char *psz ) { snprintf( At( e ).szText, sizeof( At( e ).szText ), "%s", psz ); };
		Set( Id::Line, true, flLine, Kind::Measured, "-" );
		Set( Id::Wait, true, flWait, Kind::Measured, "-" );
		Set( Id::Draw, true, flDraw, Kind::Measured, "-" );
		Set( Id::HeadStart, true, flHead, Kind::Measured, "-" );
		Set( Id::Host, s.bDesktop, s.flHost, Kind::Outside, "not reported" );
		if ( !s.bDesktop )
			At( Id::Host ).pszNote = "none";
		Set( Id::Gpu, s.bComposited, s.flGpu, Kind::PartOf, "not measured", Id::Draw );
		if ( !s.bComposited )
			At( Id::Gpu ).pszNote = "none";   // passed straight through
		Set( Id::Effects, s.uWhy & kEffects, s.flEffects, Kind::PartOf, "not measured", Id::Gpu );
		Set( Id::MotionSearch, s.uWhy & kFrameGen, s.flMotionSearch, Kind::PartOf, "not measured", Id::Gpu );
		Set( Id::Behind, s.bComposited, s.flBehind, Kind::PartOf, "not measured", Id::Draw );
		Set( Id::DrawRest, true, flDraw < 0 ? -1.0 : std::max( 0.0, flDraw - std::max( 0.0, At( Id::Effects ).flMs ) - std::max( 0.0, At( Id::MotionSearch ).flMs ) ), Kind::PartOf, "-", Id::Draw );
		Shared( Id::Upscale, kFsr | kNis );
		Shared( Id::Hud, kHud );
		Shared( Id::Zoom, kZoom );
		Set( Id::FrameGen, s.uWhy & kFrameGen, s.flHold, Kind::Estimate, "not generating" );
		Set( Id::MotionBlur, s.uWhy & kMotionBlur, s.flBlur, Kind::Estimate, "not applied" );
		b.bHostMissing = s.bDesktop && s.flTotal >= 0 && s.flHost < 0;
		for ( const Entry &e : b.aEntries )
			if ( e.eKind == Kind::Estimate )
				b.flEstimates += e.flMs;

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
			char sz[ 64 ];
			DrawnFor( s.uWhy, s.nEffects, sz, sizeof( sz ) );
			snprintf( At( Id::Draw ).szText, sizeof( Entry::szText ), "for %s", sz );
		}
		else
			Text( Id::Draw, "nothing is drawn over the game" );
		const bool bHudFirst = !( s.uWhy & kEffects ) && ( s.uWhy & kHud );
		At( Id::Draw ).pszGo = bHudFirst ? "system.hud" : "image.shaders";
		At( Id::Draw ).pszGoLabel = bHudFirst ? "HUD" : "Shaders";
		Text( Id::HeadStart, "begins early, to be ready in time" );
		Text( Id::Host, "also without Gamescope-Ritz" );
		Text( Id::FrameGen, HoldText( s.bHoldHalf ) );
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
		// The causes rounded so that they add up: down first, the missing tenths to the largest remainders.
		int nDown = 0;
		for ( Id e : kCauses )
			nDown += At( e ).nTenths = (int)std::floor( std::max( 0.0, At( e ).flMs ) * 10.0 + 1e-6 );
		b.nTotal = std::max( detail::Tenths( b.flTotal ), nDown );
		b.nWithout = b.nTotal + b.nSaved;
		int nLeft = b.nTotal - nDown;
		for ( ; nLeft > 0; nLeft-- )
		{
			Entry *pMost = nullptr;
			for ( Id e : kCauses )
				if ( !pMost || At( e ).flMs * 10.0 - At( e ).nTenths > pMost->flMs * 10.0 - pMost->nTenths )
					pMost = &At( e );
			pMost->nTenths++;
		}
		return b;
	}
	inline Breakdown Explain( const Snapshot &s ) { return Explain( s, Switches{ s.bWakeOn, s.bOutputOn } ); }

	// The "Details" under the breakdown, ready to print. flHighest: the largest of Profiler::Frames().
	struct Detail
	{
		const char *pszLabel;
		char szValue[ 40 ];
	};
	constexpr size_t kDetails = 8;
	inline void Details( const Breakdown &b, const Snapshot &s, double flHighest, Detail ( &aOut )[ kDetails ] )
	{
		const auto Put = [ & ]( size_t i, const char *pszLabel, double fl, const char *pszNone )
		{
			aOut[ i ].pszLabel = pszLabel;
			if ( fl >= 0 )
				snprintf( aOut[ i ].szValue, sizeof( aOut[ i ].szValue ), "%.1f ms", fl );
			else
				snprintf( aOut[ i ].szValue, sizeof( aOut[ i ].szValue ), "%s", pszNone );
		};
		const auto PutEntry = [ & ]( size_t i, const char *pszLabel, Id e )
		{
			// Off costs nothing, which is a number; not measured is not.
			Put( i, pszLabel, b[ e ].eKind == Kind::Off ? 0.0 : b[ e ].flMs, b[ e ].pszNote );
		};
		PutEntry( 0, "Drawing: effects", Id::Effects );
		Put( 1, "Highest of the last 240 pictures", flHighest > 0 ? flHighest : -1.0, "-" );
		PutEntry( 2, "Drawing: search for motion", Id::MotionSearch );
		PutEntry( 3, "Work of the graphics card", Id::Gpu );
		PutEntry( 4, "Drawing: HUD and the rest", Id::DrawRest );
		PutEntry( 5, "Behind the game on the graphics card", Id::Behind );
		Put( 6, "Wake-up lead", s.flLead, "-" );
		Put( 7, "New pictures go out", -1.0, s.bPlayed ? b.pszGoOut : "-" );
	}

	// ---- frame generation's hold, live ----------------------------------------
	// The one value that goes on while the menu is open: the pacer runs behind it. Smoothed with
	// a time constant of 0.7 s; the printed number changes at most four times a second.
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
		// The menu or launcher is in the picture being painted: values freeze.
		// True on the first menu paint after play: the values are now what the picture keeps.
		bool Overlay( uint64_t ulNow )
		{
			std::scoped_lock lock( m_Mutex );
			m_ulFrozenUntil = ulNow + kOverlayHold;
			const bool bFirst = !m_bNewStretch;
			m_bNewStretch = true;
			for ( Mean *p : { &m_Line, &m_Wait, &m_Draw, &m_Head, &m_Host, &m_Missed, &m_Late, &m_Vsync, &m_Arrival, &m_Extra, &m_Lead,
			                  &m_WakeSaves, &m_OutputSaves, &m_AtLeast, &m_Gpu, &m_Search, &m_Behind, &m_Effects, &m_Hold, &m_Blur } )
				p->Drop();
			m_WakeWhy.Drop();
			m_OutputWhy.Drop();
			return bFirst;
		}

		void Note( const Paint &p )
		{
			using namespace delaysave;
			if ( !p.ulReady || p.ulReady > p.ulStart || p.ulEnd < p.ulStart )
				return;
			const Saved saved = Of( p.facts, p.ulReady, p.ulStart );
			const double flWait = delaysave::Ms( p.ulStart - p.ulReady );
			const double flLine = std::min( InLineMs( p.facts ), flWait ), flHead = HeadStartMs( p.facts, p.ulEnd );
			std::scoped_lock lock( m_Mutex );
			if ( p.ulStart < m_ulFrozenUntil )
				return;
			m_bPlayed = true;
			m_ulPlayedUntil = p.ulEnd;
			m_Last = p;
			if ( !p.bComposited )
				m_Last.uWhy = 0;
			m_Line.Add( flLine, p.ulEnd );
			m_Wait.Add( flWait - flLine, p.ulEnd );
			m_Draw.Add( Ms( p.ulEnd - p.ulStart ), p.ulEnd );
			m_Head.Add( flHead, p.ulEnd );
			m_Arrival.Add( p.bOnArrival ? 1.0 : 0.0, p.ulEnd );
			m_Extra.Add( p.facts.eCause == Cause::Extra ? 1.0 : 0.0, p.ulEnd );
			m_WakeSaves.Add( saved.flWake, p.ulEnd );
			m_WakeWhy.Add( saved.eWake, saved.flWake >= kShown, p.ulEnd );
			m_OutputSaves.Add( saved.flOutput, p.ulEnd );
			m_OutputWhy.Add( saved.eOutput, saved.flOutput >= kShown, p.ulEnd );
			if ( saved.flOutput > 0 )
				m_AtLeast.Add( saved.bAtLeast ? 1.0 : 0.0, p.ulEnd );
			// The graph: only the stretch of play since the menu was last open. The desktop is not
			// in it, nor is a missed refresh, which only the desktop's later report tells.
			if ( m_bNewStretch )
			{
				m_bNewStretch = false;
				m_uFrames = m_uNext = 0;
			}
			m_aflFrames[ m_uNext ] = float( flWait + Ms( p.ulEnd - p.ulStart ) + flHead * Vsync( p.ulEnd ) );
			m_uNext = ( m_uNext + 1 ) % kFrames;
			if ( m_uFrames < kFrames ) m_uFrames++;
			if ( p.flLeadMs >= 0 ) m_Lead.Add( p.flLeadMs, p.ulEnd );
			if ( p.flEffectsGpuMs >= 0 ) m_Effects.Add( p.flEffectsGpuMs, p.ulEnd );
			if ( p.flHoldMs >= 0 ) m_Hold.Add( p.flHoldMs, p.ulEnd );
			if ( p.flBlurMs >= 0 ) m_Blur.Add( p.flBlurMs, p.ulEnd );
		}

		// A new game frame's commit to the host, when its presentation feedback says "shown".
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
			m_Late.Add( h.bLate ? 1.0 : 0.0, ulPresented );
			if ( eShown != delaysave::Shown::Unknown )
				m_Vsync.Add( eShown == delaysave::Shown::OnRefresh ? 1.0 : 0.0, ulPresented );
		}

		// True at most every kGpuEvery during play: time this composite on the GPU.
		bool GpuDue( uint64_t ulNow )
		{
			std::scoped_lock lock( m_Mutex );
			if ( ulNow < m_ulFrozenUntil || ulNow < m_ulGpuDue )
				return false;
			m_ulGpuDue = ulNow + kGpuEvery;
			return true;
		}

		// GPU time of one composite submitted at ulSubmit; flSearchMs < 0: no motion search in it;
		// flBehindMs: what it waited for the graphics card before that (the game's work, mostly).
		void Gpu( uint64_t ulSubmit, uint64_t ulNow, double flMs, double flSearchMs, double flBehindMs = -1.0 )
		{
			std::scoped_lock lock( m_Mutex );
			if ( ulSubmit < m_ulFrozenUntil )
				return;
			m_Gpu.Add( flMs, ulNow );
			if ( flSearchMs >= 0 ) m_Search.Add( flSearchMs, ulNow );
			if ( flBehindMs >= 0 ) m_Behind.Add( flBehindMs, ulNow );
		}

		// The delay of the last new game frames in ms, oldest first; returns how many.
		size_t Frames( float ( &aflOut )[ kFrames ] ) const
		{
			std::scoped_lock lock( m_Mutex );
			const size_t uFirst = m_uFrames < kFrames ? 0 : m_uNext;
			for ( size_t i = 0; i < m_uFrames; i++ )
				aflOut[ i ] = m_aflFrames[ ( uFirst + i ) % kFrames ];
			return m_uFrames;
		}

		// The largest of them, 0 = none.
		double Highest() const
		{
			std::scoped_lock lock( m_Mutex );
			return m_uFrames ? *std::max_element( m_aflFrames, m_aflFrames + m_uFrames ) : 0.0;
		}

		Snapshot Read() const
		{
			using delaysave::Why;
			using delaysave::Shown;
			std::scoped_lock lock( m_Mutex );
			const uint64_t t = m_ulPlayedUntil;
			Snapshot s;
			s.bPlayed = m_bPlayed;
			if ( !m_bPlayed )
				return s;
			s.bComposited = m_Last.bComposited;
			s.uWhy = m_Last.uWhy;
			s.nEffects = m_Last.nEffects;
			s.bVrr = m_Last.facts.bVrr;
			s.bHoldHalf = m_Last.bHoldHalf;
			s.bDesktop = m_Last.bDesktop;
			s.bWakeOn = m_Last.facts.bWakeOn;
			s.bOutputOn = m_Last.facts.bOutputOn;
			s.flLine = m_Line.Get( t );
			s.flWait = m_Wait.Get( t );
			s.flDraw = m_Draw.Get( t );
			s.flHost = m_Host.Get( t );
			s.flMissed = m_Missed.Get( t );
			s.flLateShare = m_Late.Get( t );
			s.flVsyncShare = m_Vsync.Get( t );
			s.flArrivalShare = m_Arrival.Get( t );
			s.flExtraShare = m_Extra.Get( t );
			s.flLead = m_Lead.Get( t );
			s.flGpu = s.bComposited ? m_Gpu.Get( t ) : -1.0;
			s.flBehind = s.bComposited ? m_Behind.Get( t ) : -1.0;
			s.flMotionSearch = s.uWhy & kFrameGen ? m_Search.Get( t ) : -1.0;
			s.flEffects = s.uWhy & kEffects ? m_Effects.Get( t ) : -1.0;
			s.flHold = s.uWhy & kFrameGen ? m_Hold.Get( t ) : -1.0;
			s.flBlur = s.uWhy & kMotionBlur ? m_Blur.Get( t ) : -1.0;

			// A picture shown without waiting for a refresh has no head start, and an earlier or
			// later wake-up does not move it: both count for the share that did wait.
			const double flVsync = Vsync( t );
			const double flHead = m_Head.Get( t ), flWake = m_WakeSaves.Get( t, kNone ), flOutput = m_OutputSaves.Get( t );
			s.flHead = flHead >= 0 ? flHead * flVsync : -1.0;
			s.flWakeSaves = flWake == kNone ? 0.0 : flWake * flVsync;
			s.eWake = m_WakeWhy.Get( s.flWakeSaves >= delaysave::kShown );
			// How the host shows pictures: told by its reports, and on DRM by us being the one.
			s.eShown = !s.bDesktop ? ( m_Last.facts.bTorn ? Shown::AtOnce : Shown::OnRefresh )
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
				s.flWait += std::max( 0.0, s.flMissed );
				s.flTotal = std::max( 0.0, s.flLine ) + s.flWait + s.flDraw + std::max( 0.0, s.flHead );
			}
			return s;
		}

	private:
		static constexpr double kNone = -1e9;   // a signed mean without a value
		static double Ms( uint64_t ulNs ) { return delaysave::Ms( ulNs ); }
		// The share of pictures the host showed on a refresh; without its feedback all of them.
		double Vsync( uint64_t t ) const { const double fl = m_Vsync.Get( t ); return fl < 0 ? 1.0 : fl; }

		mutable std::mutex m_Mutex;
		Mean m_Line, m_Wait, m_Draw, m_Head, m_Host, m_Missed, m_Late, m_Vsync, m_Arrival, m_Extra, m_Lead;
		Mean m_WakeSaves, m_OutputSaves, m_AtLeast, m_Gpu, m_Search, m_Behind, m_Effects, m_Hold, m_Blur;
		Reasons m_WakeWhy, m_OutputWhy;
		uint64_t m_ulFrozenUntil = 0, m_ulPlayedUntil = 0, m_ulGpuDue = 0;
		bool m_bPlayed = false, m_bNewStretch = false;
		float m_aflFrames[ kFrames ] = {};
		size_t m_uNext = 0, m_uFrames = 0;
		Paint m_Last;
	};

	inline Profiler &Global()
	{
		static Profiler s_Profiler;
		return s_Profiler;
	}
}
