#pragma once

// TrueSens.h -- "True Sens" (2026-11-25): the same hand distance per 360 degree
// turn in every game. The user's own request (the feature request pasted
// 2026-11-25):
//   *"Store two global values, which are the "true sensitivity" of the player.
//   One for "Low" and one for "High". These should be stored globally."*
//   *"All of the values for this should be game specific and fully independent
//   of the selected profile."*
//   *"Also let the player set a DPI, so he can change that, if he changes his
//   DPI on the mouse (ignore that mice arent precise, when it comes to dpi's)"*
//   *"The sensitivity multiplier should only be applied, when the cursor is not
//   visible at the moment (to detect ingame from inventories)"*
// See superdoc/features/true-sens.md for the whole feature.
//
// THE MATHS. A game needs a fixed number of mouse counts for one 360 degree turn
// at its in-game setting: `counts_360`, measured with the multiplier OFF. The
// player's true sensitivity is a hand distance `true_inches` per turn (counts /
// DPI at recording time). Target counts = true_inches * dpi, and
//     multiplier = counts_360 / (true_inches * dpi)
// scales the game's mouse movement so its turn takes exactly the player's own
// distance. The game may have been changed since the recording: `counts_360` was
// measured at `recorded_sens`, the game is set to `ingame_sens` now, and the counts
// used are counts_360 * recorded_sens / ingame_sens (EffectiveCounts). The calculator (the same numbers, for a game that should be set in
// its own options instead) is `typed * counts_360 / target_counts`, assuming the
// game's turn per count is proportional to its sensitivity value.
//
// THIS FILE has two halves. The first (namespace `gamescope::truesens`) is PURE:
// no Config / wlserver / ImGui includes, no threads, no clocks, so the unit test
// (tests/test_truesens.cpp) links only this header, the pattern of NullBinds.h.
// The second half, at the bottom, declares the glue TrueSens.cpp implements:
// the mouse hook, the per-frame tick and the interface the settings area, hint
// and picture call.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>

namespace gamescope::truesens
{
	// ---- constants --------------------------------------------------------------

	inline constexpr int kDefaultDpi = 800;
	inline constexpr int kMinDpi = 100;
	inline constexpr int kMaxDpi = 32000;

	// D18: a bad recording must not make the mouse unusable.
	inline constexpr double kMinMultiplier = 0.05;
	inline constexpr double kMaxMultiplier = 20.0;

	// A multiplier this close to 1 is 1: a game recorded at the player's own
	// sensitivity is passed through untouched (no whole-count rounding for a
	// factor that is 1 within rounding).
	inline constexpr double kUnityBand = 0.001;

	// The fewest net counts a recording may end on and still count. A real 360
	// degree turn is thousands of counts (a fast, low-DPI setup is around 3000;
	// 800 DPI at 30 cm per turn is about 9400); a recording below 200 means the
	// player barely moved or, far more likely, that no counts arrived at all
	// (the game hid the cursor without locking the mouse -- see true-sens.md).
	// 200 is high enough to refuse "I pressed Stop straight away" and a nudged
	// mouse, low enough that no real turn is refused.
	inline constexpr double kMinRecordingCounts = 200.0;

	inline constexpr double kCmPerInch = 2.54;

	// ---- number plumbing ---------------------------------------------------------

	// The build uses -ffast-math (meson.build), which lets the compiler assume no
	// NaN or infinity exists and delete a std::isnan()/std::isfinite() branch. A
	// previous worker found exactly that in a unit test. So finiteness is read
	// off the bit pattern: an IEEE double is NaN or infinity exactly when its
	// 11 exponent bits are all ones. Plain integer code, immune to fast-math.
	inline bool IsFinite( double d )
	{
		uint64_t u;
		std::memcpy( &u, &d, sizeof( u ) );
		return ( ( u >> 52 ) & 0x7FFu ) != 0x7FFu;
	}

	// A usable positive quantity: finite and strictly greater than zero.
	inline bool IsPositive( double d )
	{
		return IsFinite( d ) && d > 0.0;
	}

	inline int ClampDpi( int dpi )
	{
		return dpi < kMinDpi ? kMinDpi : ( dpi > kMaxDpi ? kMaxDpi : dpi );
	}

	// ---- conversions -------------------------------------------------------------

	inline double InchesFromCounts( double counts, int dpi )
	{
		if ( !IsPositive( counts ) || dpi <= 0 )
			return 0.0;
		return counts / (double)dpi;
	}

	inline double TargetCounts( double inches, int dpi )
	{
		if ( !IsPositive( inches ) || dpi <= 0 )
			return 0.0;
		return inches * (double)dpi;
	}

	inline double CmFromInches( double inches )
	{
		return inches * kCmPerInch;
	}

	// 1.0 (leave the game alone) for any invalid input: no recorded game counts,
	// no recorded true distance, or anything non-finite. Otherwise clamped to
	// [kMinMultiplier, kMaxMultiplier]; within kUnityBand of 1 it is exactly 1.0
	// (no scaling).
	inline double Multiplier( double game_counts, double true_inches, int dpi )
	{
		if ( !IsPositive( game_counts ) || !IsPositive( true_inches ) || dpi <= 0 )
			return 1.0;
		const double target = true_inches * (double)dpi;
		if ( !IsPositive( target ) )
			return 1.0;
		const double m = game_counts / target;
		if ( !IsPositive( m ) )
			return 1.0;
		const double c = m < kMinMultiplier ? kMinMultiplier : ( m > kMaxMultiplier ? kMaxMultiplier : m );
		return std::fabs( c - 1.0 ) < kUnityBand ? 1.0 : c;
	}

	// The counts one turn takes at the value the game is set to NOW: `counts_360` was
	// measured at `recorded`, and a game's turn per count is taken as proportional to its
	// sensitivity value, so counts per turn go with 1 / value. Unchanged (counts_360) when
	// either value is unknown (0) or invalid.
	inline double EffectiveCounts( double counts_360, double recorded, double entered )
	{
		if ( !IsPositive( counts_360 ) || !IsPositive( recorded ) || !IsPositive( entered ) )
			return counts_360;
		const double c = counts_360 * recorded / entered;
		return IsPositive( c ) ? c : counts_360;
	}

	// The calculator: the in-game value to set so the game's turn matches the
	// true sensitivity, given the value `typed` the game was recorded at.
	// nullopt for invalid input. Not clamped -- it is a number to type into
	// another program, not something this program applies.
	inline std::optional<double> IngameSensForTarget( double typed, double game_counts, double true_inches, int dpi )
	{
		if ( !IsPositive( typed ) || !IsPositive( game_counts ) )
			return std::nullopt;
		const double target = TargetCounts( true_inches, dpi );
		if ( !IsPositive( target ) )
			return std::nullopt;
		const double v = typed * game_counts / target;
		if ( !IsPositive( v ) )
			return std::nullopt;
		return v;
	}

	// ---- the recorder ------------------------------------------------------------

	enum class Target : int
	{
		Idle = 0, // no recording (not "None": X11/X.h #defines None)
		Low,
		High,
		Game,
	};

	struct OpResult
	{
		bool ok = true;
		std::string reason; // plain language, set when !ok
	};

	struct RecordResult
	{
		bool ok = false;
		Target target = Target::Idle;
		double counts = 0.0;  // |net X sum|, the number a valid recording stores
		double sum_y = 0.0;   // diagnostics only (D3: Y never enters the result)
		uint64_t samples = 0; // how many motion events were summed
		std::string reason;   // plain language, set when !ok
	};

	inline constexpr const char *kReasonNoMovement =
		"No mouse movement was seen. The game has to hold the mouse (cursor hidden) while you turn.";
	inline constexpr const char *kReasonTooLittle =
		"Too little mouse movement was seen. Turn one full 360\xC2\xB0 and end where you started.";
	inline constexpr const char *kReasonZoom = "Zoom was active while recording. Record again with Zoom off.";

	// The pure verdict on one recording, shared by Recorder::Stop() and by the
	// glue (whose hook accumulates into atomics instead). `invalid_reason` is
	// the reason a running recording was marked invalid, empty when it was not.
	inline RecordResult Evaluate( Target target, double sum_x, double sum_y, uint64_t samples, const std::string &invalid_reason )
	{
		RecordResult r;
		r.target = target;
		r.sum_y = IsFinite( sum_y ) ? sum_y : 0.0;
		r.samples = samples;
		const double ax = IsFinite( sum_x ) ? std::fabs( sum_x ) : 0.0;
		r.counts = ax;
		if ( !invalid_reason.empty() )
		{
			r.reason = invalid_reason;
			return r;
		}
		if ( samples == 0 || ax <= 0.0 )
		{
			r.reason = kReasonNoMovement;
			return r;
		}
		if ( ax < kMinRecordingCounts )
		{
			r.reason = kReasonTooLittle;
			return r;
		}
		r.ok = true;
		return r;
	}

	// One recording, no threads, no clocks. The NET signed X movement of exactly
	// one turn (D11): corrections back and forth cancel, and only the absolute
	// value is taken at the end.
	class Recorder
	{
	public:
		bool Active() const { return m_target != Target::Idle; }
		Target CurrentTarget() const { return m_target; }
		double SumX() const { return m_sumX; }
		double SumY() const { return m_sumY; }
		uint64_t Samples() const { return m_samples; }

		// Starts (or restarts) a recording; the sums begin at zero.
		void Start( Target target )
		{
			m_target = target;
			m_sumX = 0.0;
			m_sumY = 0.0;
			m_samples = 0;
			m_invalid.clear();
		}

		// A motion event while recording. Ignored when idle.
		void OnDelta( double dx, double dy )
		{
			if ( !Active() )
				return;
			if ( IsFinite( dx ) )
				m_sumX += dx;
			if ( IsFinite( dy ) )
				m_sumY += dy;
			m_samples++;
		}

		// A running recording can no longer be trusted (Zoom came on, D15).
		// The first reason wins; Stop() then reports it and stores nothing.
		void Invalidate( const std::string &reason )
		{
			if ( Active() && m_invalid.empty() )
				m_invalid = reason;
		}

		// Ends the recording and returns its verdict. Idle again afterwards;
		// stopping while idle returns a not-ok result with a reason.
		RecordResult Stop()
		{
			if ( !Active() )
			{
				RecordResult r;
				r.reason = "No recording is running.";
				return r;
			}
			RecordResult r = Evaluate( m_target, m_sumX, m_sumY, m_samples, m_invalid );
			Start( Target::Idle );
			return r;
		}

	private:
		Target m_target = Target::Idle;
		double m_sumX = 0.0;
		double m_sumY = 0.0;
		uint64_t m_samples = 0;
		std::string m_invalid;
	};

	// ---- the whole-count carry (D26) ----------------------------------------------

	// Scaled mouse movement leaves in WHOLE counts, the remainder is carried into
	// the next movement. `acc += scaled; out = trunc( acc ); acc -= out`, per axis.
	// A game that reads whole counts (through Xwayland, Wine, an engine with
	// integer deltas) cuts or rounds a fractional delta away: 100 events of 1 count
	// at 0.3x arrive as 0.3 each and the game sees nothing. Handing on whole counts
	// makes every scaled event deliver something the game keeps.
	//
	// The invariant, for any inputs, any factors and any number of calls:
	// |sum(out) - sum(scaled in)| < 1 per axis (what is not yet delivered is the
	// carry, and the carry is always under one count). Nothing is lost over time.
	//
	// Truncation toward zero, not rounding to nearest, because a count is only
	// emitted once a FULL count has accrued: with rounding, a hand that wobbles
	// +2 -2 at 0.3x emits +1 -1 every cycle (a jitter of the aim from movement
	// that nets zero), with truncation nothing leaves until the movement adds up.
	//
	// The carry is in OUTPUT counts, so it needs no reset when the factor changes
	// (Zoom's fade changes its factor every frame); it is dropped only when scaling
	// stops, which is the caller's call to Reset().
	class WholeCountCarry
	{
	public:
		void Reset()
		{
			m_carryX = 0.0;
			m_carryY = 0.0;
		}

		// `dx`, `dy`: movement already multiplied by every scale. On return they
		// hold whole numbers. A non-finite input is dropped (yields 0, carries 0).
		void Apply( double &dx, double &dy )
		{
			dx = Axis( dx, m_carryX );
			dy = Axis( dy, m_carryY );
		}

		double CarryX() const { return m_carryX; }
		double CarryY() const { return m_carryY; }

	private:
		// A sum such as 100 x 0.3 lands a hair under 30 in binary floating point;
		// without a tolerance that count would arrive one event late. 1e-9 of a
		// count is far below anything a mouse produces and keeps |carry| < 1.
		static constexpr double kTolerance = 1e-9;

		static double Axis( double d, double &carry )
		{
			if ( !IsFinite( d ) )
				return 0.0;
			const double acc = d + carry;
			const double out = std::trunc( acc + ( acc < 0.0 ? -kTolerance : kTolerance ) );
			carry = acc - out;
			return out;
		}

		double m_carryX = 0.0;
		double m_carryY = 0.0;
	};

	// ---- text helpers ------------------------------------------------------------

	inline std::string FormatFixed( double v, int decimals )
	{
		char buf[64];
		std::snprintf( buf, sizeof( buf ), "%.*f", decimals, v );
		return buf;
	}

	// Up to 4 decimals, trailing zeros trimmed: 7 -> "7", 0.8 -> "0.8", 4.3356 -> "4.3356".
	inline std::string FormatTrimmed( double v )
	{
		std::string t = FormatFixed( v, 4 );
		while ( t.back() == '0' )
			t.pop_back();
		if ( t.back() == '.' )
			t.pop_back();
		return t;
	}

	// "34.2 cm per 360°"; "not recorded" for 0 or anything invalid.
	// "34.6 cm" / "not recorded": the page says once that it is one full turn.
	inline std::string FormatCm( double inches )
	{
		return IsPositive( inches ) ? FormatFixed( CmFromInches( inches ), 1 ) + " cm" : std::string( "not recorded" );
	}

	// Three significant digits (0.435, 4.34, 43.4, 434), which is more than any game's own menu takes.
	inline std::string FormatThreeDigits( double v )
	{
		if ( !IsPositive( v ) )
			return "\xE2\x80\x93";
		int nDecimals = 2;
		for ( double d = v; d >= 10.0 && nDecimals > 0; d /= 10.0 )
			nDecimals--;
		for ( double d = v; d < 1.0 && nDecimals < 6; d *= 10.0 )
			nDecimals++;
		std::string s = FormatFixed( v, nDecimals );
		if ( s.find( '.' ) != std::string::npos )
		{
			while ( s.back() == '0' )
				s.pop_back();
			if ( s.back() == '.' )
				s.pop_back();
		}
		return s;
	}

	// Where the player stands: which recording is missing for the chosen Low or High and this game,
	// and what the line under the page's name says.
	struct Standing
	{
		bool   bRecording = false;  // one waits for its first click or runs
		bool   bHigh = false;       // the chosen one
		bool   bEnabled = false;    // this game's switch
		double dInches = 0.0;       // the chosen one's hand distance, 0 = not recorded
		double dCounts = 0.0;       // this game's effective counts for one turn, 0 = not recorded
		int    nDpi = kDefaultDpi;

		const char *Name() const { return bHigh ? "High" : "Low"; }
		bool   Complete() const { return IsPositive( dInches ) && IsPositive( dCounts ); }
		double Mult() const { return Complete() ? Multiplier( dCounts, dInches, nDpi ) : 0.0; }
		bool   Same() const { return Complete() && std::fabs( Mult() - 1.0 ) < 0.005; }
		// What to record next, Idle = nothing.
		Target Next() const
		{
			return !IsPositive( dInches ) ? ( bHigh ? Target::High : Target::Low ) : !IsPositive( dCounts ) ? Target::Game : Target::Idle;
		}
		std::string Line() const
		{
			if ( bRecording )
				return "A recording is waiting, close the menu to go on";
			if ( Next() == Target::Game )
				return "Now record this game";
			if ( Next() != Target::Idle )
				return std::string( "Start by recording your " ) + Name() + " sensitivity";
			if ( !bEnabled )
				return "Everything is recorded, turn it on to use it";
			if ( Same() )
				return std::string( "Ready: this game already feels like your " ) + Name();
			return std::string( "Ready: your mouse is " ) + ( Mult() < 1.0 ? "slowed" : "sped up" ) + " to " +
			       FormatFixed( Mult(), 2 ) + " \xC3\x97 in this game";
		}
	};

	inline std::string FormatCmPer360( double inches )
	{
		if ( !IsPositive( inches ) )
			return "not recorded";
		return FormatFixed( CmFromInches( inches ), 1 ) + " cm per 360\xC2\xB0";
	}

	// "0.82x"; "not recorded" for 0 (nothing to show a multiplier for).
	inline std::string FormatMultiplier( double mult )
	{
		if ( !IsPositive( mult ) )
			return "not recorded";
		return FormatFixed( mult, 2 ) + "x";
	}

	// "12345 counts per 360°"; "not recorded" for 0.
	inline std::string FormatCounts360( double counts )
	{
		if ( !IsPositive( counts ) )
			return "not recorded";
		return FormatFixed( counts, 0 ) + " counts per 360\xC2\xB0";
	}

	inline const char *TargetName( Target t )
	{
		switch ( t )
		{
			case Target::Low: return "low";
			case Target::High: return "high";
			case Target::Game: return "game";
			default: return "none";
		}
	}

	// ---- the recording's phases and its two left clicks (D24) ---------------------
	// idle -> armed -> recording -> (finished, until the tick has evaluated) -> idle.
	// Record ARMS; the first counting left click starts the recording (sums at zero, the
	// reference picture is taken); the second ends it. `Finished` is the short state
	// between the second click (input thread) and the tick (compositor thread) that stores
	// the result and opens the Shell again.
	enum class Phase : int
	{
		Idle = 0,
		Armed,
		Recording,
		Finished,
	};

	// What one button event does to the phase. Pure: the glue calls it from the input
	// thread (wlserver_dispatch_mouse_button's game branch) with the live inputs.
	struct ClickStep
	{
		Phase next = Phase::Idle;
		bool  swallow = false;  // keep the event from the game (the release of it is dropped too)
		bool  started = false;  // Armed -> Recording: the sums start at zero NOW
		bool  finished = false; // Recording -> Finished: the tick evaluates
	};

	// Only a LEFT PRESS, from the user (not the Autoclicker's synthetic one), while the
	// game holds the mouse (`bCursorHidden`: no cursor image or the pointer locked, the
	// motion hook's condition) counts. Anything else changes nothing and is not swallowed.
	// Why only while hidden: a click in a game menu (cursor visible) is the player
	// navigating, not marking the start or the end of the turn.
	inline ClickStep StepOnButton( Phase phase, bool bLeft, bool bPressed, bool bCursorHidden, bool bSynthetic )
	{
		ClickStep s;
		s.next = phase;
		if ( !bLeft || !bPressed || !bCursorHidden || bSynthetic )
			return s;
		if ( phase == Phase::Armed )
		{
			s.next = Phase::Recording;
			s.swallow = true;
			s.started = true;
		}
		else if ( phase == Phase::Recording )
		{
			s.next = Phase::Finished;
			s.swallow = true;
			s.finished = true;
		}
		return s;
	}

	// The lasting hint drawn while a recording is armed or runs (TrueSensHud.cpp, D16, D24):
	// two plain lines. Both empty for Idle: nothing to show. `Finished` (a frame at most)
	// keeps the recording text.
	struct HintText
	{
		std::string title;  // what is being recorded
		std::string action; // what to do
	};

	// The three steps of a recording, the same words as in the menu's picture of them.
	inline constexpr const char *kRecordingSteps[] = { "Aim, left click", "Turn around once", "Left click again" };

	// `bPair` = both pictures stand below the text, so it may speak of them.
	inline HintText HintLines( Target t, Phase phase, bool bPair = true )
	{
		HintText h;
		switch ( t )
		{
			case Target::Low: h.title = "Recording your Low sensitivity"; break;
			case Target::High: h.title = "Recording your High sensitivity"; break;
			case Target::Game: h.title = "Recording this game"; break;
			default: return h;
		}
		if ( phase == Phase::Armed )
			h.action = "Aim at a spot you can find again, then left click";
		else if ( phase == Phase::Recording || phase == Phase::Finished )
			h.action = bPair ? "Turn around once until both pictures match, then left click again"
			                 : "Turn around once to the same spot, then left click again";
		else
			return HintText{};
		return h;
	}

	// The area's read-only "Recording" row: always a value.
	inline std::string RecordingStatusText( Target t, Phase phase, double flNetCounts )
	{
		if ( t == Target::Idle || phase == Phase::Idle )
			return "None";
		const char *pszName = t == Target::Low ? "Low" : t == Target::High ? "High" : "Game";
		if ( phase == Phase::Armed )
			return std::string( pszName ) + ", waiting for the first click";
		return std::string( pszName ) + ", " + FormatFixed( flNetCounts, 0 ) + " counts so far";
	}

	// ---- the reference picture (TrueSensHud.cpp) -------------------------------
	// Two square halves under the hint plate: the left one a frozen crop of the middle of the
	// game picture, the right one a live view of the same part (D25).

	// A crop rectangle in picture pixels; !ok = nothing to crop (picture too small).
	struct CropRect
	{
		int x = 0, y = 0, w = 0, h = 0;
		bool ok = false;
	};

	// Side of the shown part, as a fraction of the picture's HEIGHT: the centre square whose side
	// is 12.5 % of the height. Drawn into a square of 25 % of the OUTPUT height, that is 2x.
	constexpr double kReferenceHeightFraction = 0.125;

	// The centre square of a `w` x `h` picture, side = h / 8 (integer division, so it is
	// centred to within one pixel). Pictures under 8 px high have nothing sensible to show: !ok.
	inline CropRect ReferenceCrop( int w, int h )
	{
		CropRect r;
		if ( w < 1 || h < 8 )
			return r;
		const int side = h / 8;
		if ( side > w )
			return r;
		r.w = side;
		r.h = side;
		r.x = ( w - side ) / 2;
		r.y = ( h - side ) / 2;
		r.ok = true;
		return r;
	}

	// Integer reduction that makes a `w` x `h` crop fit in a `maxSide` square texture (1 = none).
	inline int ReferenceDownscale( int w, int h, int maxSide )
	{
		const int big = w > h ? w : h;
		if ( maxSide < 1 || big <= maxSide )
			return 1;
		return ( big + maxSide - 1 ) / maxSide;
	}

	// Where the pair is drawn, in WHOLE output px: the picture is 2 * side wide and `side` high, its
	// left edge at x and its top at y; the left half is [x, x + side), the right [x + side, x + 2 * side).
	// `side` is always even. !ok = no room, draw nothing.
	struct PairRect
	{
		int x = 0, y = 0, side = 0;
		bool ok = false;
	};

	// side = 25 % of the output height (so each half shows 12.5 % of it at 2x), horizontally centred,
	// top at `flPlateBottom + 8 * flScale`. If the bottom would come closer than 8 % of the height to
	// the screen centre (the spot the player aims at) the side shrinks (2:1 is kept); below 24 px
	// nothing is drawn. One helper for the HUD drawing AND the live request, so the halves never drift.
	inline PairRect ReferencePair( int nOutW, int nOutH, float flPlateBottom, float flScale )
	{
		PairRect r;
		if ( nOutW <= 0 || nOutH <= 0 || !( flScale > 0.0f ) )
			return r;
		int side = (int)( 0.25 * nOutH + 0.5 ) & ~1;
		const int y = (int)( flPlateBottom + 8.0f * flScale + 0.5f );
		const double flMaxBottom = nOutH * 0.5 - nOutH * 0.08;
		if ( y + side > flMaxBottom )
			side = (int)( flMaxBottom - y ) & ~1;
		if ( side * 2 > nOutW )
			side = ( nOutW / 2 ) & ~1;
		if ( side < 24 )
			return r;
		r.side = side;
		r.y = y;
		r.x = ( nOutW - 2 * side ) / 2;
		r.ok = true;
		return r;
	}

	// What the HUD draws under the hint plate (the owner's wish: the live view already while armed, so the
	// starting point can be set accurately). Nothing = nothing; LiveOnly = pair frame, left half empty (plate
	// fill), right half live; Pair = frozen left, live right; FrozenAlone = the frozen square, centred.
	// `bLiveFailed` = the composite cannot build the live view (or Zoom holds the slot).
	enum class PairLook : int { Nothing = 0, LiveOnly, Pair, FrozenAlone };

	inline PairLook LookFor( Phase phase, bool bFrozenShown, bool bLiveFailed )
	{
		if ( phase != Phase::Armed && phase != Phase::Recording )
			return PairLook::Nothing;
		if ( bLiveFailed )
			return ( phase == Phase::Recording && bFrozenShown ) ? PairLook::FrozenAlone : PairLook::Nothing;
		return ( phase == Phase::Recording && bFrozenShown ) ? PairLook::Pair : PairLook::LiveOnly;
	}

	// The lone frozen square (the live half cannot be built): centred, same side and top.
	inline int ReferenceSingleX( int nOutW, int side )
	{
		return ( nOutW - side ) / 2;
	}
}

// ---- the glue (TrueSens.cpp) ----------------------------------------------------

namespace gamescope
{
	// THE HOOK, called from wlserver_mousemotion() (src/wlserver.cpp) on the input
	// thread with wlserver_lock() held, after the settings overlay's capture gate
	// and BEFORE Zoom's own mouse scaling. `bCursorHidden` is the hidden-cursor
	// signal the Zoom already uses (no cursor image OR pointer locked), NOT
	// wlserver.bCursorHidden. May modify dx, dy (multiplies them by the game's
	// multiplier, as doubles: no rounding here). Returns true when it scaled this
	// event. Relaxed-atomic reads only: no config, no allocation, no locks.
	bool TrueSens_OnMotion( double &dx, double &dy, bool bCursorHidden );

	// The LAST step before wlserver_perform_rel_pointer_motion() (D26): hands the
	// scaled movement on in whole counts and carries the remainder (the
	// truesens::WholeCountCarry). `bScaled` = True Sens scaled this event (the
	// return of TrueSens_OnMotion) OR Zoom_MouseScale() returned something other
	// than 1; when false the delta is left untouched, bit for bit, and the carry
	// is dropped. Same thread and lock as the hook; no config, no locks.
	void TrueSens_CarryWholeCounts( double &dx, double &dy, bool bScaled );

	// Once a frame from paint_all(), beside NullBinds_Tick(), on the compositor
	// thread. Loads the values on the first call and keeps the hook's atomics
	// current; also runs the debug commands and watches Zoom during a recording.
	// Everything works without the settings window ever being opened.
	void TrueSens_Tick();

	// ---- the interface the settings area, the hint and the picture call ---------
	// All on the compositor thread (the setters write ConfigManager and refresh
	// the hook's atomics at once).

	// Recording state.
	bool TrueSens_RecordingActive();                              // true while armed OR recording (also the one frame between the second click and the tick)
	truesens::Phase TrueSens_RecordingPhase();                    // Idle / Armed / Recording / Finished
	truesens::Target TrueSens_RecordingTarget();                  // Idle when no recording is armed or runs
	double TrueSens_RecordingNet();                               // |net X| so far (0 while armed)
	std::string TrueSens_LastOutcome();                           // text of the last outcome (stored, failed, refused, cancelled); "" before any
	bool TrueSens_LastOutcomeWarns();                             // true: nothing was stored because something went wrong (failure, refusal). false: stored, cancelled, none yet
	// Start/Stop take wlserver_lock() themselves, so they must be called on the compositor thread
	// WITHOUT the lock held (the Shell's Action callbacks and the debug commands run there; never
	// call them from a wlserver-thread ConCommand, it would deadlock).
	truesens::OpResult TrueSens_StartRecording( truesens::Target t ); // ARMS (no movement summed, no picture yet). !ok: Zoom active / already armed or running / bad target
	truesens::RecordResult TrueSens_StopRecording();              // CANCEL: ends an armed or running recording, stores nothing ("Recording cancelled. Nothing was stored."); !ok result
	// THE BUTTON HOOK, called from wlserver_dispatch_mouse_button()'s GAME branch on the input
	// thread with wlserver_lock() held, before the seat is told (atomics only). `bLeft`: the
	// button is BTN_LEFT. `bCursorHidden`: the motion hook's condition. Returns true when this
	// press is True Sens' own click (the caller keeps it, and its release, from the game).
	// Presses only; a release is never asked.
	bool TrueSens_OnMousePress( bool bLeft, bool bCursorHidden );

	// This game's values.
	bool TrueSens_GetEnabled();
	void TrueSens_SetEnabled( bool bEnabled );
	bool TrueSens_GetUseHigh();                                   // false = Low, true = High
	void TrueSens_SetUseHigh( bool bHigh );
	float TrueSens_GetRecordedSens();                             // the value the game was at when recorded; 0 = unknown
	float TrueSens_GetIngameSens();                               // 0 = unset
	void TrueSens_SetIngameSens( float flValue );
	uint64_t TrueSens_IngameGeneration();                         // changes when the stored in-game value changes or a recording replaces it
	double TrueSens_GameCounts360();                              // 0 = not recorded

	// Global values.
	int TrueSens_GetDpi();
	void TrueSens_SetDpi( int dpi );
	double TrueSens_LowInches();                                  // 0 = not recorded
	double TrueSens_HighInches();

	// Derived, read-only.
	double TrueSens_Multiplier();                                 // in use; 1.0 = none (off or incomplete)
	std::optional<double> TrueSens_CalcIngameSens();              // calculator result for the chosen Low/High
	std::string TrueSens_LowText();                               // "34.2 cm per 360°" / "not recorded"
	std::string TrueSens_HighText();
	std::string TrueSens_GameText();                              // "12345 counts per 360°" / "not recorded"
	std::string TrueSens_MultiplierText();                        // "0.82x" / "not recorded" when no multiplier acts
	const std::string &TrueSens_SessionKey();                     // the config key of this session's game entry
	bool TrueSens_SessionKeyShared();                             // true = the shared unknown-game entry
}

// The recording hint (TrueSensHud.cpp): draws it into the HUD layer's draw list
// (FpsDisplay.cpp calls it, only while TrueSens_RecordingActive()). Returns the
// plate's bottom edge in px (0 = nothing drawn); the reference picture goes below it.
struct ImDrawList;
namespace gamescope { float TrueSens_DrawHud( ImDrawList *pDrawList, float flWidth, float flHeight, float flYOffset ); }

// The reference picture (TrueSensHud.cpp). All on the compositor thread.
class LogScope;
namespace gamescope
{
	LogScope &TrueSens_LogScope();   // the "truesens" log scope (TrueSens.cpp)
	// Ask paint_all for one capture of the game picture (called by the tick once the first click started the recording);
	// drops any older picture first. The result arrives in a later paint, or never (no
	// picture, one log line says why).
	void TrueSens_ReferenceRequest();
	// Drop the picture and forget any capture still on its way (a recording ended).
	void TrueSens_ReferenceClear();
	// Changes whenever the picture appears, changes or goes: the HUD layer folds it into its
	// redraw hash (a new picture under the same texture id adds no draw command).
	uint64_t TrueSens_ReferenceGeneration();
}

// The live half (TrueSensHud.cpp): filled into FrameInfo_t::zoom by paint_all(), right after
// Zoom_FillRequest(); vulkan_composite() builds the projection. It is NOT Zoom (zoom.md).
struct FrameInfo_t;
namespace gamescope { void TrueSens_FillLiveRequest( FrameInfo_t *pFrameInfo ); }

// The settings area (TrueSensArea.cpp), declared outside the namespace like
// NullBinds_RegisterArea so Shell.cpp's RegisterAll() names it plainly.
namespace gamescope::ui { class Registry; }
namespace gamescope { void TrueSens_RegisterArea( ui::Registry &reg ); }
