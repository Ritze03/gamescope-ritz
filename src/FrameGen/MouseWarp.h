#pragma once

// MouseWarp.h -- the host's pure part of Mouse warp (superdoc/features/frame-generation-mouse-warp.md; the library
// calls it "mouse turn"): when it is in force, the config word, the fallback order, the camera-fit hand-over and the
// status words. No GPU, no Xlib; unit tested (tests/test_mouse_warp.cpp).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>

#include "FrameGenHost.h"

namespace fghost
{
	// Mouse warp acts only on Frame generation's own V4.0 / V4.0 Hybrid. `c` is the effective config (Motion blur's own
	// settings clear c.v4).
	inline bool MouseWarpInForce( const Config &c )
	{
		return c.enabled && c.mouseWarp && c.motion == Motion::V3 && c.v4;
	}

	// The UI protection the library gets: while it turns the picture the crosshair must be Crosshair V2's, or it turns
	// with the picture. The stored setting is not changed.
	inline UiProt EffectiveUi( UiProt eUser, bool bTurn )
	{
		return bTurn ? UiProt::CrosshairV2 : eUser;
	}

	// The camera's focal length over the picture height, from the "Field of view" setting (the Source convention:
	// horizontal degrees at 4:3, so tan(vertical / 2) = 0.75 tan(fov / 2), at any aspect). 90 gives 2/3.
	inline float MouseFocal( int nFov )
	{
		const double flHalf = std::clamp( nFov, kMouseFovMin, kMouseFovMax ) * 3.14159265358979323846 / 360.0;
		return float( 0.5 / ( 0.75 * std::tan( flHalf ) ) );
	}

	// The game has captured the mouse: it hides its cursor (no cursor image, or it holds a pointer lock: the same rule
	// wlserver_mousemotion() uses) and our overlay (shell or launcher) is closed. The HOST's pointer lock is not asked.
	inline bool PointerCaptured( bool bCursorHasImage, bool bPointerLocked, bool bOverlayOpen )
	{
		return ( !bCursorHasImage || bPointerLocked ) && !bOverlayOpen;
	}

	// ---- Dynamic -------------------------------------------------------

	// Nothing at kMouseFadeLowFps and below, everything from kMouseFadeHighFps, linear in between (the user's numbers).
	inline constexpr float kMouseFadeLowFps = 60.0f, kMouseFadeHighFps = 95.0f;

	// The fade, 0..1, for the game's smoothed frame rate. No rate yet (<= 0): 1, as with Dynamic off. Below 2 % it is 0,
	// so a game capped at 60 whose measured rate wobbles around 60 reads as paused and not as barely on.
	inline float MouseFade( float flGameFps )
	{
		if ( !( flGameFps > 0.0f ) )
			return 1.0f;
		const float f = std::clamp( ( flGameFps - kMouseFadeLowFps ) / ( kMouseFadeHighFps - kMouseFadeLowFps ), 0.0f, 1.0f );
		return f < 0.02f ? 0.0f : f;
	}

	// What the pacer gets: Inputs::mouseAmount and Inputs::mouseCatchUp. The Catch-up slider counts only with Dynamic off;
	// otherwise Catch-up is 100 % before fading.
	struct MouseStrengths
	{
		float flAmount = 1.0f, flCatchUp = 0.0f;
	};

	inline MouseStrengths ApplyMouseDynamic( MouseDynamic e, int nCatchUpPercent, float flFade )
	{
		MouseStrengths s{ 1.0f, float( nCatchUpPercent ) / 100.0f };
		if ( e == MouseDynamic::CatchUp )
			s.flCatchUp = flFade;
		else if ( e == MouseDynamic::Whole )
			s = { flFade, 1.0f };
		return s;
	}

	// The game's frame rate for the fade, from the arrivals of its real frames: an exponential mean of the intervals with a
	// time constant of 0.5 s, weighted per frame (one tau's worth of frames), each interval first clamped to half .. twice
	// the mean, so one hitch moves it by about 1 / (frames in 0.5 s) and not by its length. A young mean is a running
	// mean. An interval over kGapMs (a pause, a loading screen) is not counted; the mean is kept.
	// Why not Pacer::Report::gameFps: that is the median of 8 intervals, published every 250 ms.
	class GameRate
	{
	public:
		static constexpr double kTauMs = 500.0, kGapMs = 500.0;

		void Reset() { *this = GameRate(); }

		// ulKey: the window; another one starts over.
		void Arrive( uint64_t ulNs, uint64_t ulKey )
		{
			if ( ulKey != m_ulKey )
			{
				Reset();
				m_ulKey = ulKey;
			}
			if ( m_ulLast && ulNs <= m_ulLast )
				return;
			const double flMs = m_ulLast ? double( ulNs - m_ulLast ) / 1e6 : 0.0;
			m_ulLast = ulNs;
			if ( !( flMs > 0.0 ) || flMs > kGapMs )
				return;
			const double x = m_nCount ? std::clamp( flMs, m_flMs * 0.5, m_flMs * 2.0 ) : flMs;
			m_nCount = std::min( m_nCount + 1, 1 << 20 );
			m_flMs += std::min( 1.0, std::max( m_flMs / kTauMs, 1.0 / double( m_nCount ) ) ) * ( x - m_flMs );
		}

		// 0 until two frames have arrived.
		float Fps() const { return m_flMs > 0.0 ? float( 1000.0 / m_flMs ) : 0.0f; }

	private:
		uint64_t m_ulKey = 0, m_ulLast = 0;
		double m_flMs = 0.0;
		int m_nCount = 0;
	};

	// The settings in ONE word, so the render thread never reads the switch and the field of view apart:
	// bit 0 on, bits 1-7 catch-up percent, bits 8-15 field of view, bits 16-17 Dynamic.
	inline uint32_t PackMouse( const Config &c )
	{
		return ( c.mouseWarp ? 1u : 0u )
			| ( uint32_t( std::clamp( c.mouseCatchUp, 0, 100 ) ) << 1 )
			| ( uint32_t( std::clamp( c.mouseFov, kMouseFovMin, kMouseFovMax ) ) << 8 )
			| ( uint32_t( c.mouseDynamic ) << 16 );
	}

	inline void UnpackMouse( uint32_t u, Config *c )
	{
		c->mouseWarp = ( u & 1u ) != 0;
		c->mouseCatchUp = std::min( int( ( u >> 1 ) & 0x7Fu ), 100 );
		c->mouseFov = std::clamp( int( ( u >> 8 ) & 0xFFu ), kMouseFovMin, kMouseFovMax );
		const uint32_t uDynamic = ( u >> 16 ) & 0x3u;
		c->mouseDynamic = uDynamic <= uint32_t( MouseDynamic::Whole ) ? MouseDynamic( uDynamic ) : MouseDynamic::Off;
	}

	// The part of the word the library's settings depend on; 0 while Mouse warp is not in force, so with it off no
	// change of these rows re-applies anything. Catch-up and Dynamic are the pacer's alone.
	inline uint32_t MouseLibraryKey( const Config &c )
	{
		return MouseWarpInForce( c ) ? PackMouse( c ) & 0xFF01u : 0u;
	}

	// Fallback order: a refused request is first retried WITHOUT the turn (`drop` also gives the user's UI protection
	// back), so V4.0 is kept. On failure `want` is left without the turn: the further fallbacks (V3, ...) cannot turn
	// anyway. `apply` is settingsError / setSettings / reconfigure as a bool.
	template <class Settings, class Drop, class Apply>
	bool TryWithoutTurnFirst( Settings &want, Drop drop, Apply apply )
	{
		if ( apply( want ) )
			return true;
		if ( !want.mouseTurn )
			return false;
		drop( want );
		return apply( want );
	}

	// One camera fit, named with its pair, for Pacer::OnCameraFit().
	struct CameraFitMsg
	{
		uint64_t prevId = 0, currId = 0;
		float shiftX = 0.0f, shiftY = 0.0f;
		bool valid = false;
		uint32_t serial = 0;
	};

	// The hand-over from the renderer to the pacer: names each estimate serial with its pair, reads the library's fits
	// only once that estimate's command buffer has finished, and queues them in order, each serial once. All but Take()
	// are the render thread's.
	class CameraFits
	{
	public:
		static constexpr int kQueue = 8;    // the library's ring holds 4
		static constexpr int kNamed = 8;

		// Forget everything: the serials or the pair ids start over (renderer re-created, size or format change, a gap,
		// the turn switched).
		void Reset()
		{
			for ( Named_t &n : m_Named )
				n = Named_t();
			m_nNext = 0;
			m_uNewest = m_uLast = 0;
			std::lock_guard<std::mutex> lock( m_Mutex );
			m_nHead = m_nCount = 0;
		}

		// recordEstimate() of the pair succeeded; lastEstimateSerial() was uBefore before it and is uSerial after it.
		void NoteEstimate( uint32_t uBefore, uint32_t uSerial, uint64_t ulPrevId, uint64_t ulCurrId )
		{
			// Unchanged = this estimate records no fit (the turn is inactive): the serial is an older pair's, even right after a Reset().
			if ( uSerial == 0 || uSerial == uBefore || uSerial == m_uNewest )
				return;
			if ( uSerial < m_uNewest )
				Reset();   // the numbering started over: a stale m_uLast would block every later fit
			m_uNewest = uSerial;
			m_Named[ m_nNext ] = Named_t{ uSerial, ulPrevId, ulCurrId, kPending };
			m_nNext = ( m_nNext + 1 ) % kNamed;
		}

		// The command buffer holding the estimates noted since the last call was submitted as ulSeq.
		void Submitted( uint64_t ulSeq )
		{
			for ( Named_t &n : m_Named )
				if ( n.ulSeq == kPending )
					n.ulSeq = ulSeq;
		}

		// Once per composite. `read( fit, after )` is Interpolator::readCameraFit(); ulCompleted the device's last
		// finished submission. A fit of a serial not known to have finished is left for a later call.
		template <class Fit, class Read>
		void Drain( Read read, uint64_t ulCompleted )
		{
			uint32_t uDone = 0;
			for ( const Named_t &n : m_Named )
				if ( n.uSerial > uDone && n.ulSeq != kPending && n.ulSeq <= ulCompleted )
					uDone = n.uSerial;
			Fit fit{};
			for ( int i = 0; i < kQueue && uDone > m_uLast && read( fit, m_uLast ); i++ )
			{
				if ( fit.serial <= m_uLast || fit.serial > uDone )
					break;
				m_uLast = fit.serial;
				for ( const Named_t &n : m_Named )
				{
					if ( n.uSerial != fit.serial )
						continue;
					Push( { n.ulPrevId, n.ulCurrId, fit.shiftPx[ 0 ], fit.shiftPx[ 1 ], fit.valid, fit.serial } );
					break;
				}
			}
		}

		// The pacer's thread: the oldest queued fit.
		bool Take( CameraFitMsg *pOut )
		{
			std::lock_guard<std::mutex> lock( m_Mutex );
			if ( !m_nCount )
				return false;
			*pOut = m_Queue[ m_nHead ];
			m_nHead = ( m_nHead + 1 ) % kQueue;
			m_nCount--;
			return true;
		}

	private:
		static constexpr uint64_t kPending = ~0ull;
		struct Named_t { uint32_t uSerial = 0; uint64_t ulPrevId = 0, ulCurrId = 0, ulSeq = 0; };

		void Push( const CameraFitMsg &msg )
		{
			std::lock_guard<std::mutex> lock( m_Mutex );
			if ( m_nCount == kQueue )
			{
				m_nHead = ( m_nHead + 1 ) % kQueue;   // full: drop the oldest
				m_nCount--;
			}
			m_Queue[ ( m_nHead + m_nCount++ ) % kQueue ] = msg;
		}

		Named_t m_Named[ kNamed ];
		int m_nNext = 0;
		uint32_t m_uNewest = 0, m_uLast = 0;
		std::mutex m_Mutex;
		CameraFitMsg m_Queue[ kQueue ];
		int m_nHead = 0, m_nCount = 0;
	};

	// What the status words are made from. The pacer's numbers are Pacer::Report's.
	struct MouseWarpState
	{
		bool bOn = false;            // the setting
		bool bV4 = false;            // V4.0 / V4.0 Hybrid is what Frame generation runs
		bool bActive = false;        // the library can turn (mouseTurnActive())
		bool bCaptured = false;      // PointerCaptured()
		bool bGenerating = false;
		bool bReady = false;         // the calibration
		float flStrength = 0, flGain = 0, flLagMs = 0, flMatch = 0, flTurnPx = 0;
		uint32_t uFits = 0;
		MouseDynamic eDynamic = MouseDynamic::Off;
		float flFade = 1.0f;
	};

	// The state words. "" while the setting is off. The settings overlay is itself open when this is read there,
	// so the paused text also says whether the calibration is already done. No numbers in here: the log writes a new
	// line whenever these words change.
	inline constexpr const char *kMousePausedSlow = "paused: the game runs at 60 FPS or less (Dynamic Catch-up)";

	inline std::string MouseWarpStateText( const MouseWarpState &s )
	{
		if ( !s.bOn )
			return "";
		if ( !s.bV4 )
			return "Not active: needs V4.0 or V4.0 Hybrid";
		if ( !s.bActive )
			return "Not active: cannot turn the picture right now";
		// The pacer keeps the learned factor (gain, negative) while it is not in use (bReady false: spectating, a picture
		// that follows clearly less than expected), so "learned" is gain != 0.
		const bool bLearned = s.flGain != 0.0f;
		if ( !s.bCaptured )
			return bLearned ? "paused: a menu or the overlay is open (learned)" : "paused: a menu or the overlay is open";
		if ( !s.bGenerating )
			return bLearned ? "ready, no generated pictures right now" : "paused: not generating frames";
		if ( s.flStrength > 0.0f )
			return "active";
		// Dynamic "whole" at 60 FPS and below: strength 0 by design (bReady false is the pacer's own refusal).
		if ( bLearned && s.bReady && s.eDynamic == MouseDynamic::Whole && s.flFade <= 0.0f )
			return kMousePausedSlow;
		return bLearned ? "paused: the picture does not follow the mouse" : "learning, move the mouse";
	}

	// The overlay's one line: the state words and, while Dynamic is not off, its fade.
	inline std::string MouseWarpText( const MouseWarpState &s )
	{
		std::string sText = MouseWarpStateText( s );
		if ( s.bOn && s.bV4 && s.bActive && s.eDynamic != MouseDynamic::Off && sText != kMousePausedSlow )
			sText += std::string( s.eDynamic == MouseDynamic::CatchUp ? ", dynamic catch-up " : ", dynamic " )
				+ std::to_string( std::lround( s.flFade * 100.0f ) ) + " %";
		return sText;
	}

	// The state from the effective config, the last pacing status and MouseTurnActive().
	inline MouseWarpState MouseState( const Config &c, const PacingStatus &st, bool bActive )
	{
		MouseWarpState s;
		s.bOn = c.enabled && c.mouseWarp;
		s.bV4 = c.motion == Motion::V3 && c.v4;
		s.bActive = bActive;
		s.bCaptured = st.pointerCaptured;
		s.bGenerating = st.fgActive;
		s.bReady = st.mouseReady;
		s.flStrength = st.mouseStrength;
		s.flGain = st.mouseGain;
		s.flLagMs = st.mouseLagMs;
		s.flMatch = st.mouseMatch;
		s.flTurnPx = st.mouseTurnPx;
		s.uFits = st.mouseFits;
		s.eDynamic = c.mouseDynamic;
		s.flFade = st.mouseFade;
		return s;
	}

	// The calibration's numbers, plain ASCII.
	inline std::string MouseWarpNumbers( const MouseWarpState &s )
	{
		char sz[ 192 ];
		snprintf( sz, sizeof( sz ), "in use %s strength %.2f gain %.3f px/count lag %.1f ms match %.2f turn %.1f px fits %u",
			s.bReady ? "yes" : "no", double( s.flStrength ), double( s.flGain ), double( s.flLagMs ), double( s.flMatch ), double( s.flTurnPx ), unsigned( s.uFits ) );
		return sz;
	}

	// The stats overlay's and the status log's piece: the state and the calibration's numbers. Plain ASCII.
	inline std::string MouseWarpLogText( const MouseWarpState &s )
	{
		return s.bOn ? "mouse warp: " + MouseWarpText( s ) + ", " + MouseWarpNumbers( s ) : "";
	}
}
