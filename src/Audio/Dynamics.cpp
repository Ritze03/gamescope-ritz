#include "Audio/Dynamics.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstring>
#include <numbers>

// Built with -ffast-math (meson.build), which lets the compiler assume floats
// are never NaN or inf: std::isnan()/isfinite() may fold to "true". Everything
// that must survive bad input therefore looks at the bits instead.

namespace gamescope::Audio::Dynamics
{
	namespace
	{
		constexpr float kKneeDb = 6.0f;             // soft knee, internal
		constexpr float kLimiterReleaseMs = 50.0f;  // internal: not a user parameter
		constexpr float kSettleMs = 60.0f;          // after a change of the values, see Process()
		constexpr float kFadeMs = 8.0f;             // dry <-> processed crossfade on a toggle
		// What the compressor listens to: loudness, not the raw peak (Process()).
		constexpr float kBassCutHz = 120.0f;        // below it a sound hardly turns the rest down
		constexpr float kPresenceHz = 1500.0f;      // from about here on it counts a little more,
		constexpr float kPresenceDb = 4.0f;         // as it does for the ear
		constexpr float kPowerMs = 5.0f;            // the short average
		constexpr float kCrestDb = 6.0f;            // a peak may stand out this far before it counts by itself
		constexpr float kMakeupSmoothMs = 10.0f;    // make-up gain glides, so a preset switch doesn't step
		constexpr float kMaxInput = 1.0e6f;         // keeps gain * input finite
		constexpr float kDbPerLog2 = 6.02059991f;   // 20 * log10( 2 )

		bool IsFinite( float fl )
		{
			uint32_t u;
			std::memcpy( &u, &fl, sizeof( u ) );
			return ( u & 0x7f800000u ) != 0x7f800000u;
		}

		// A parameter that is NaN/inf (or out of range) must not poison the state.
		float Sane( float fl, float flLo, float flHi, float flFallback )
		{
			if ( !IsFinite( fl ) )
				return flFallback;
			return std::min( std::max( fl, flLo ), flHi );
		}

		float DbToLinear( float flDb ) { return exp2f( flDb * ( 1.0f / kDbPerLog2 ) ); }

		// One-pole coefficient for a time constant in ms.
		float TimeCoef( float flMs, uint32_t uRate ) { return expf( -1.0f / ( flMs * 0.001f * (float)uRate ) ); }
	}

	Params PresetParams( Preset ePreset )
	{
		Params p;
		switch ( ePreset )
		{
		case Preset::EvenOut:
			p = { true, -24.0f, 2.5f, 1.0f, 150.0f, 6.0f, -1.0f };
			break;
		case Preset::Night:
			p = { true, -30.0f, 3.5f, 1.0f, 150.0f, 10.0f, -1.0f };
			break;
		case Preset::LimiterOnly:
			p = { true, 0.0f, 1.0f, 10.0f, 100.0f, 0.0f, -1.0f };
			break;
		case Preset::Off:
		default:
			break; // bEnabled = false
		}
		return p;
	}

	const char *PresetName( Preset ePreset )
	{
		switch ( ePreset )
		{
		case Preset::EvenOut: return "Even out";
		case Preset::Night: return "Night";
		case Preset::LimiterOnly: return "Limiter only";
		case Preset::Off:
		default: return "Off";
		}
	}

	uint32_t Processor::LookaheadFrames( uint32_t uSampleRate )
	{
		// ceil( rate * 1.5 ms ), in integers: 44.1 kHz -> 67 (1.52 ms), 48 -> 72.
		return ( uSampleRate * 3u + 1999u ) / 2000u;
	}

	// The weighting: a high-pass and a high shelf, level at 1 kHz, so a threshold means the level of
	// a tone there. Textbook biquads (Bristow-Johnson).
	void Processor::MakeWeighting()
	{
		const auto Omega = [ this ]( float flHz ) { return 2.0f * std::numbers::pi_v<float> * std::min( flHz, 0.45f * (float)m_uSampleRate ) / (float)m_uSampleRate; };
		const auto Put = []( Biquad &q, float b0, float b1, float b2, float a0, float a1, float a2 ) { q = { b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0, {}, {} }; };
		{
			const float w = Omega( kBassCutHz ), c = std::cos( w ), al = std::sin( w ) * std::numbers::sqrt2_v<float> * 0.5f;
			Put( m_BassCut, 0.5f * ( 1.0f + c ), -( 1.0f + c ), 0.5f * ( 1.0f + c ), 1.0f + al, -2.0f * c, 1.0f - al );
		}
		{
			const float A = std::pow( 10.0f, kPresenceDb / 40.0f ), w = Omega( kPresenceHz ), c = std::cos( w ), s = 2.0f * std::sqrt( A ) * std::sin( w ) * std::numbers::sqrt2_v<float> * 0.5f;
			Put( m_Presence, A * ( ( A + 1 ) + ( A - 1 ) * c + s ), -2.0f * A * ( ( A - 1 ) + ( A + 1 ) * c ), A * ( ( A + 1 ) + ( A - 1 ) * c - s ),
				( A + 1 ) - ( A - 1 ) * c + s, 2.0f * ( ( A - 1 ) - ( A + 1 ) * c ), ( A + 1 ) - ( A - 1 ) * c - s );
		}
		const std::complex<double> z = std::polar( 1.0, -(double)Omega( 1000.0f ) );
		const auto At = [ & ]( const Biquad &q ) { return std::abs( ( (double)q.b0 + (double)q.b1 * z + (double)q.b2 * z * z ) / ( 1.0 + (double)q.a1 * z + (double)q.a2 * z * z ) ); };
		const float flNorm = (float)( 1.0 / ( At( m_BassCut ) * At( m_Presence ) ) );
		m_Presence.b0 *= flNorm;
		m_Presence.b1 *= flNorm;
		m_Presence.b2 *= flNorm;
	}

	bool Processor::Prepare( uint32_t uSampleRate, uint32_t uChannels )
	{
		m_uChannels = 0;
		if ( uChannels < 1 || uChannels > kMaxChannels || uSampleRate < 8000 || uSampleRate > 384000 )
			return false;

		m_uSampleRate = uSampleRate;
		m_uLookahead = LookaheadFrames( uSampleRate );
		m_uWarmup = m_uLookahead + (uint32_t)( 2.0f * kPowerMs * 0.001f * (float)uSampleRate );
		m_uCompLook = m_uLookahead / 2;
		m_uLimitLook = m_uLookahead - m_uCompLook;
		m_uHoldFrames = (uint32_t)( kHoldMs * 0.001f * (float)uSampleRate );
		m_flPowerCoef = TimeCoef( kPowerMs, uSampleRate );
		MakeWeighting();
		m_flLimiterReleaseCoef = TimeCoef( kLimiterReleaseMs, uSampleRate );
		m_flMakeupCoef = TimeCoef( kMakeupSmoothMs, uSampleRate );
		m_flFadeStep = 1.0f / ( kFadeMs * 0.001f * (float)uSampleRate );
		m_vCompDelay.assign( (size_t)uChannels * m_uCompLook, 0.0f );
		m_vDelay.assign( (size_t)uChannels * m_uLimitLook, 0.0f );
		m_vGainRing.assign( m_uLimitLook + 1, 1.0f );
		m_vMinIndex.assign( m_uLimitLook + 1, 0 );
		m_vMinValue.assign( m_uLimitLook + 1, 1.0f );
		m_uChannels = uChannels;
		m_bRunning = false;
		m_bFresh = true;
		m_uSettle = 0;
		Reset();
		return true;
	}

	void Processor::Reset()
	{
		std::fill( m_vDelay.begin(), m_vDelay.end(), 0.0f );
		std::fill( m_vCompDelay.begin(), m_vCompDelay.end(), 0.0f );
		for ( Biquad *q : { &m_BassCut, &m_Presence } )
			for ( uint32_t c = 0; c < kMaxChannels; c++ )
				q->z1[c] = q->z2[c] = 0.0f;
		for ( float &fl : m_aflPower )
			fl = 0.0f;
		m_uHold = 0;
		m_nCompPos = 0;
		std::fill( m_vGainRing.begin(), m_vGainRing.end(), 1.0f );
		m_dGainSum = (double)m_vGainRing.size();
		m_flCompHeld = 0.0f;
		m_flCompReduction = 0.0f;
		m_flLimiterGain = 1.0f;
		m_nDelayPos = 0;
		m_nGainPos = 0;
		m_nMinHead = 0;
		m_nMinCount = 0;
		m_uFrame = 0;
		m_uFill = 0;
		m_flMix = 0.0f;
	}

	void Processor::SetParams( const Params &p )
	{
		m_flThresholdDb.store( p.flThresholdDb, std::memory_order_relaxed );
		m_flRatio.store( p.flRatio, std::memory_order_relaxed );
		m_flAttackMs.store( p.flAttackMs, std::memory_order_relaxed );
		m_flReleaseMs.store( p.flReleaseMs, std::memory_order_relaxed );
		m_flMakeupDb.store( p.flMakeupDb, std::memory_order_relaxed );
		m_flCeilingDb.store( p.flCeilingDb, std::memory_order_relaxed );
		m_bEnabled.store( p.bEnabled, std::memory_order_relaxed );
	}

	uint32_t Processor::LatencyFrames() const
	{
		return ( m_uChannels && m_bEnabled.load( std::memory_order_relaxed ) ) ? m_uLookahead : 0;
	}

	void Processor::Process( float *const *ppChannels, uint32_t uFrames )
	{
		const bool bOn = m_bEnabled.load( std::memory_order_relaxed );
		if ( !m_uChannels || ( !bOn && !m_bRunning ) )
		{
			m_bFresh = false; // Off: leave the audio (and the delay line) alone
			return;
		}
		// Snapshot the parameters once per block -- while on. A fade-out keeps the
		// last "on" values: "Off" carries default numbers (ratio 1, make-up 0), and
		// applying those to the still-audible processed signal would step its gain.
		if ( bOn )
		{
			const auto Before = m_Snap;
			m_Snap.flThresholdDb = Sane( m_flThresholdDb.load( std::memory_order_relaxed ), -80.0f, 0.0f, 0.0f );
			m_Snap.flRatio = Sane( m_flRatio.load( std::memory_order_relaxed ), 1.0f, 20.0f, 1.0f );
			m_Snap.flAttackMs = Sane( m_flAttackMs.load( std::memory_order_relaxed ), 0.1f, 500.0f, 10.0f );
			m_Snap.flReleaseMs = Sane( m_flReleaseMs.load( std::memory_order_relaxed ), 1.0f, 5000.0f, 150.0f );
			m_Snap.flMakeupDb = Sane( m_flMakeupDb.load( std::memory_order_relaxed ), -24.0f, 24.0f, 0.0f );
			m_Snap.flCeilingDb = Sane( m_flCeilingDb.load( std::memory_order_relaxed ), -24.0f, 0.0f, -1.0f );
			// New values, or coming on: for a moment the reduction moves as fast as the make-up
			// glides. At its own attack and release it lagged behind, and every change of preset
			// was a jump up (new make-up, no reduction yet) or a hole (the old reduction, no make-up).
			if ( m_bRunning ? Before != m_Snap : !m_bFresh )
				m_uSettle = (uint32_t)( kSettleMs * 0.001f * (float)m_uSampleRate );
		}
		const float flMakeupTarget = m_Snap.flMakeupDb;
		if ( !m_bRunning )
		{
			// Coming on: the delay lines start empty, so the first frames of the
			// processed signal are silence, and the loudness average knows nothing yet.
			// The output stays DRY until both are filled and only then crossfades (kFadeMs) -- no
			// gap, no step. A processor that has never run yet (stream start) has
			// nothing to cross from and goes straight to fully on.
			Reset();
			m_bRunning = true;
			m_flMakeupCur = flMakeupTarget;
			if ( m_bFresh )
			{
				m_uFill = m_uWarmup;
				m_flMix = 1.0f;
			}
		}
		m_bFresh = false;

		const float flThresholdDb = m_Snap.flThresholdDb;
		const float flRatio = m_Snap.flRatio;
		const float flAttackOwn = TimeCoef( kAttackShare * m_Snap.flAttackMs, m_uSampleRate );
		const float flReleaseOwn = TimeCoef( m_Snap.flReleaseMs, m_uSampleRate );
		const float flCeiling = DbToLinear( m_Snap.flCeilingDb );
		float flMakeup = DbToLinear( m_flMakeupCur );
		// Ratio 1 stops adding reduction but lets what is already applied release at
		// its own pace (a preset switch from 3:1 must not drop 9 dB in one sample).
		const bool bCompress = flRatio > 1.0001f || m_flCompReduction > 0.0f;
		const float flSlope = 1.0f - 1.0f / flRatio; // dB removed per dB over the threshold

		const size_t nLook = m_uLimitLook, nCompLook = m_uCompLook;
		const size_t nWindow = nLook + 1; // the limiter's window: now + L frames back
		const double dInvWindow = 1.0 / (double)nWindow;
		float *pDelay = m_vDelay.data(), *pCompDelay = m_vCompDelay.data();
		const float flPowerCoef = m_flPowerCoef;
		const float flCrest = 2.0f * std::pow( 10.0f, kCrestDb / 10.0f );

		float flBlockPower = 0.0f;
		for ( uint32_t n = 0; n < uFrames; n++ )
		{
			// Bad input becomes 0 here and is written back, so nothing downstream ever sees a NaN.
			for ( uint32_t c = 0; c < m_uChannels; c++ )
			{
				float x = ppChannels[c][n];
				if ( !IsFinite( x ) )
					x = 0.0f;
				x = std::min( std::max( x, -kMaxInput ), kMaxInput );
				ppChannels[c][n] = x;
			}

			// Detector: how loud the loudest channel is, as mean power. Weighted, because a deep
			// boom at full level is not loud to the ear and used to turn the footsteps down with it;
			// averaged, because following the wave itself distorts it. A peak that stands out further
			// than music or speech has it counts at once, less that much, so a shot is turned down
			// from its first millisecond on, by about what its body needs. The factor 2: a sine
			// reads as its peak level.
			float flPower = 0.0f;
			if ( bCompress )
			{
				float flPeakPower = 0.0f;
				for ( uint32_t c = 0; c < m_uChannels; c++ )
				{
					// The tiny offsets keep silence out of the denormals.
					const float s = m_Presence.Run( m_BassCut.Run( ppChannels[c][n] + 1.0e-15f, c ), c ), s2 = s * s + 1.0e-20f;
					m_aflPower[c] = flPowerCoef * m_aflPower[c] + ( 1.0f - flPowerCoef ) * s2;
					flPower = std::max( flPower, m_aflPower[c] );
					flPeakPower = std::max( flPeakPower, s2 );
				}
				flPower = std::max( 2.0f * flPower, flPeakPower * 2.0f / flCrest );
			}
			else
				for ( uint32_t c = 0; c < m_uChannels; c++ )
					flPower = std::max( flPower, ppChannels[c][n] * ppChannels[c][n] );
			flBlockPower = std::max( flBlockPower, flPower );

			// ---- Compressor: soft-knee static curve, then attack, hold and release on the
			// reduction in dB (the held maximum is what the attack smooths, so the reduction
			// does not ripple with the waveform and the steady-state curve stays exact).
			// The make-up glides to its target (10 ms) so a preset switch or a slider
			// jump is not a step in level. The ceiling is not smoothed:
			// ponytail: a ceiling change steps; moving it down mid-window may count a
			// backstop hit or two while the look-ahead window catches up.
			if ( m_flMakeupCur != flMakeupTarget )
			{
				m_flMakeupCur = flMakeupTarget + m_flMakeupCoef * ( m_flMakeupCur - flMakeupTarget );
				if ( std::fabs( m_flMakeupCur - flMakeupTarget ) < 1.0e-3f )
					m_flMakeupCur = flMakeupTarget;
				flMakeup = DbToLinear( m_flMakeupCur );
			}
			float flGain = flMakeup;
			const bool bSettle = m_uSettle > 0;
			if ( bSettle )
				m_uSettle--;
			if ( bCompress )
			{
				// Nothing of the processed signal is heard at first: go straight there.
				const float flAttack = !bSettle ? flAttackOwn : m_uFill < m_uWarmup ? 0.0f : std::min( flAttackOwn, m_flMakeupCoef );
				const float flRelease = bSettle ? std::min( flReleaseOwn, m_flMakeupCoef ) : flReleaseOwn;
				float flOver = 0.5f * kDbPerLog2 * log2f( std::max( flPower, 1.0e-18f ) ) - flThresholdDb;
				float flReduction = 0.0f;
				if ( 2.0f * flOver >= kKneeDb )
					flReduction = flSlope * flOver;
				else if ( 2.0f * flOver > -kKneeDb )
				{
					float flK = flOver + 0.5f * kKneeDb;
					flReduction = flSlope * flK * flK / ( 2.0f * kKneeDb );
				}
				if ( flReduction >= m_flCompHeld - 0.1f )   // a steady tone comes back to a hair under it
				{
					m_flCompHeld = std::max( m_flCompHeld, flReduction );
					m_uHold = m_uHoldFrames;
				}
				else if ( m_uHold && !bSettle )
					m_uHold--;
				else
					m_flCompHeld = flRelease * m_flCompHeld + ( 1.0f - flRelease ) * flReduction;
				if ( m_flCompHeld < 1.0e-6f )
					m_flCompHeld = 0.0f; // no denormals while idle
				m_flCompReduction = flAttack * m_flCompReduction + ( 1.0f - flAttack ) * m_flCompHeld;
				if ( m_flCompReduction < 1.0e-6f )
					m_flCompReduction = 0.0f;
				flGain = DbToLinear( m_flMakeupCur - m_flCompReduction );
			}

			// ---- The gain meets the sound half the look-ahead later, so it is already on its way
			// down when a shot arrives.
			float flPeak = 0.0f;
			float aflIn[kMaxChannels], aflDry[kMaxChannels];
			for ( uint32_t c = 0; c < m_uChannels; c++ )
			{
				float *pSlot = pCompDelay + (size_t)c * nCompLook + m_nCompPos;
				aflDry[c] = ppChannels[c][n];
				aflIn[c] = *pSlot;
				*pSlot = aflDry[c];
				flPeak = std::max( flPeak, std::fabs( aflIn[c] ) );
			}
			m_nCompPos = ( m_nCompPos + 1 ) % nCompLook;

			// ---- Limiter. The gain needed to bring this frame's (post-compressor)
			// peak to the ceiling...
			float flSPeak = flPeak * flGain;
			float flReq = flSPeak > flCeiling ? flCeiling / flSPeak : 1.0f;

			// ...minimum over the last L+1 frames (monotonic deque: O(1) a frame)...
			const size_t nCap = nWindow;
			while ( m_nMinCount && m_vMinIndex[m_nMinHead] + nLook < m_uFrame )
			{
				m_nMinHead = ( m_nMinHead + 1 ) % nCap;
				m_nMinCount--;
			}
			while ( m_nMinCount && m_vMinValue[( m_nMinHead + m_nMinCount - 1 ) % nCap] >= flReq )
				m_nMinCount--;
			size_t nBack = ( m_nMinHead + m_nMinCount ) % nCap;
			m_vMinIndex[nBack] = m_uFrame;
			m_vMinValue[nBack] = flReq;
			m_nMinCount++;
			float flTarget = m_vMinValue[m_nMinHead];

			// ...with a smooth release. min() keeps r <= target, i.e. instant attack.
			m_flLimiterGain = std::min( flTarget, m_flLimiterReleaseCoef * m_flLimiterGain + ( 1.0f - m_flLimiterReleaseCoef ) * flTarget );

			// ...averaged over the same L+1 frames (a boxcar, so the gain ramps down
			// linearly instead of stepping). Why this holds the ceiling: the sample
			// leaving the delay line now entered L frames ago, and every one of the
			// L+1 terms averaged is a limiter gain computed at or after that
			// moment, whose minimum window contained that sample - so each term, and
			// therefore their mean, is <= the gain that sample needed.
			float &rOld = m_vGainRing[m_nGainPos];
			m_dGainSum += (double)m_flLimiterGain - (double)rOld;
			rOld = m_flLimiterGain;
			m_nGainPos = ( m_nGainPos + 1 ) % nWindow;
			float flLimit = (float)( m_dGainSum * dInvWindow );

			// ---- Mix: dry while the delay lines fill, then ramps to the processed
			// signal (on) or back to dry (off). Linear (equal-gain) because dry and
			// processed are the same signal 1.5 ms apart, i.e. correlated.
			if ( m_uFill < m_uWarmup )
				m_uFill++;
			else if ( bOn )
				m_flMix = std::min( 1.0f, m_flMix + m_flFadeStep );
			else
				m_flMix = std::max( 0.0f, m_flMix - m_flFadeStep );

			// ---- Out: the delayed compressed sample times the limiter gain.
			for ( uint32_t c = 0; c < m_uChannels; c++ )
			{
				float *pSlot = pDelay + (size_t)c * nLook + m_nDelayPos;
				const float flDry = aflDry[c];
				float y = *pSlot * flLimit;
				*pSlot = aflIn[c] * flGain;

				// The backstop: float rounding in the sum, or a ceiling that moved
				// mid-window, can leave a hair over; clamp it, and count real misses.
				if ( std::fabs( y ) > flCeiling )
				{
					if ( std::fabs( y ) > flCeiling * 1.0001f )
						m_uBackstopHits.store( m_uBackstopHits.load( std::memory_order_relaxed ) + 1, std::memory_order_relaxed ); // single writer
					y = std::min( std::max( y, -flCeiling ), flCeiling );
				}
				ppChannels[c][n] = m_flMix >= 1.0f ? y : flDry + m_flMix * ( y - flDry );
			}
			m_nDelayPos = ( m_nDelayPos + 1 ) % nLook;
			m_uFrame++;
		}

		// Falls about 30 dB in half a second.
		m_flInputPeak.store( std::max( std::sqrt( flBlockPower ), m_flInputPeak.load( std::memory_order_relaxed ) * std::exp( -7.0f * (float)uFrames / (float)m_uSampleRate ) ), std::memory_order_relaxed );
		m_uBlocks.store( m_uBlocks.load( std::memory_order_relaxed ) + 1, std::memory_order_relaxed ); // single writer

		// Faded all the way out: stop (and stop costing anything); the next
		// "on" starts clean.
		if ( !bOn && m_flMix <= 0.0f )
			m_bRunning = false;
	}
}
