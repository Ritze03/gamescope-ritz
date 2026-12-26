// Audio dynamics for the game's captured audio: a stereo-linked compressor
// followed by a look-ahead peak limiter. Pure DSP (no PipeWire, no I/O), so the
// unit tests drive it offline; the live call site is the capture sink's
// playback process callback (src/Audio/Capture.cpp), on PipeWire's realtime
// thread, between the per-plane copy and the final [-1,1] clamp.
//
//   Why own code: no plugin dependency (plan D6).
//   Why ONE gain for all channels (the detector is the loudest channel of each
//   frame): per-channel gains would shift the stereo image whenever one side is
//   louder - in a shooter the direction of a footstep IS the information.
//   Why there is a delay (plan D14: <= 2 ms total, 1.5 today): both must know that a
//   sound is coming to be at the right gain when it arrives. Half of it is the
//   compressor's, so a shot is turned down as a whole and keeps its shape; half the limiter's.
//
// ---- Threading contract (for the caller that wires this in) --------------
//   Prepare()        non-RT, NOT concurrent with Process(). Allocates. Call it
//                    again whenever the rate or channel count changes (it
//                    resets all state).
//   SetParams()      any thread, any time, wait-free (relaxed atomics). Process()
//                    snapshots the parameters once per block, so a change takes
//                    effect at the next block. Calls must be serialised among
//                    themselves (one UI thread), as a block could otherwise see
//                    a mix of two calls' values - harmless but not intended.
//   Process()        RT thread only, one thread. No allocation, locks,
//                    syscalls or logging.
//   LatencyFrames()  any thread.
//
// ---- Switching on and off -----------------------------------------------
// Off (settled) is a bit-exact, zero-delay pass-through that never touches the
// delay line. A toggle is a crossfade, not a cut: turning on keeps the output dry
// while the delay lines and the loudness average fill (about 12 ms) and then fades to the processed
// signal over 8 ms; turning off fades back over 8 ms and then goes quiet. The
// make-up gain glides (10 ms) so a preset switch is not a step in level. During
// the fades the output is a blend with the unprocessed signal, so the ceiling
// is only guaranteed once fully on (and from the first frame for a processor that
// is already enabled when its first block arrives).
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace gamescope::Audio::Dynamics
{
	// What the user can set: the "Advanced" parameters, and what a preset is.
	// The knee width and the limiter's release are internal constants.
	struct Params
	{
		bool bEnabled = false;       // false: bit-exact pass-through, zero delay
		float flThresholdDb = -24.0f; // dBFS, where compression starts
		float flRatio = 1.0f;         // x:1; 1 = compressor bypassed
		float flAttackMs = 10.0f;
		float flReleaseMs = 150.0f;
		float flMakeupDb = 0.0f;
		float flCeilingDb = -1.0f;    // dBFS, the limiter's output ceiling
	};

	enum class Preset : uint8_t
	{
		Off,
		EvenOut,
		Night,
		LimiterOnly,
	};
	inline constexpr size_t kPresetCount = 4;

	// A preset is a complete Params set (the UI shows and edits it as such).
	// Values (all with the limiter at -1 dBFS, so a sum of sounds can't clip):
	//   Even out      -24 dBFS, 2.5:1, 1 ms, 150 ms, +6 dB: footsteps come up
	//                 relative to gunfire.
	//   Night         -30 dBFS, 3.5:1, 1 ms, 150 ms, +10 dB: a hard squeeze for quiet hours.
	//   Both by measurement, superdoc/features/audio-dynamics-tuning.md: as much for the
	//   footsteps as 3:1 and 6:1 with 10 and 5 ms gave, but those let the crack of a shot
	//   through at full level and then pressed its body away.
	//   Limiter only compressor bypassed (1:1, 0 dB make-up); only peaks change.
	Params PresetParams( Preset ePreset );
	const char *PresetName( Preset ePreset );

	inline constexpr uint32_t kMaxChannels = 8;
	inline constexpr float kAttackShare = 0.5f; // of Attack is the time constant: 86 % is done when it is over
	inline constexpr float kHoldMs = 30.0f; // the volume stays down this long before Release starts

	class Processor
	{
	public:
		// Non-RT. false (and Process() stays a no-op pass-through) for 0 or more
		// than kMaxChannels channels or a rate outside 8-384 kHz.
		bool Prepare( uint32_t uSampleRate, uint32_t uChannels );

		void SetParams( const Params &params );

		// Look-ahead delay in frames the audio currently gets: 0 while disabled.
		uint32_t LatencyFrames() const;

		// The look-ahead for a rate, ~1.5 ms (never more than 2 ms at any rate).
		static uint32_t LookaheadFrames( uint32_t uSampleRate );

		// In place on planar float: ppChannels[c][0..uFrames). RT-safe.
		void Process( float *const *ppChannels, uint32_t uFrames );

		// Samples the final hard clamp had to catch beyond 0.001 dB over the
		// ceiling. The limiter is meant to do the work, so anything but 0 is a
		// bug; kept for the tests (and a debug line, if wanted).
		uint64_t BackstopHits() const { return m_uBackstopHits.load( std::memory_order_relaxed ); }

		// Any thread. For the picture of the curve: how loud the input is to the compressor (linear,
		// a sine reads as its peak; the raw peak while the compressor is bypassed; falling slowly) and how many blocks were processed, so a reader knows when it has stopped.
		// Only while on.
		float InputPeak() const { return m_flInputPeak.load( std::memory_order_relaxed ); }
		uint32_t Blocks() const { return m_uBlocks.load( std::memory_order_relaxed ); }

	private:
		struct Biquad
		{
			float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
			float z1[kMaxChannels] = {}, z2[kMaxChannels] = {};
			float Run( float x, uint32_t c )
			{
				const float y = b0 * x + z1[c];
				z1[c] = b1 * x - a1 * y + z2[c];
				z2[c] = b2 * x - a2 * y;
				return y;
			}
		};

		void Reset();
		void MakeWeighting();

		// ---- Set by Prepare() ----
		uint32_t m_uSampleRate = 0;
		uint32_t m_uChannels = 0;
		uint32_t m_uLookahead = 0; // the whole delay in frames: the two below
		uint32_t m_uWarmup = 0;    // so long it stays dry when turned on: the delay lines and the average fill
		uint32_t m_uCompLook = 0;  // so early the compressor hears a sound
		uint32_t m_uLimitLook = 0; // L, the limiter's
		uint32_t m_uHoldFrames = 0;
		float m_flPowerCoef = 0.0f;
		Biquad m_BassCut, m_Presence;      // what the compressor listens to; the sound itself is not filtered
		std::vector<float> m_vCompDelay;   // channels x m_uCompLook
		float m_flLimiterReleaseCoef = 0.0f;
		std::vector<float> m_vDelay;       // channels x L, the limiter's look-ahead
		std::vector<float> m_vGainRing;    // L+1 smoothed gains, for the boxcar
		std::vector<uint64_t> m_vMinIndex; // sliding-minimum deque (L+1 slots)
		std::vector<float> m_vMinValue;

		// ---- Parameters (any thread writes, the RT thread reads) ----
		std::atomic<bool> m_bEnabled{ false };
		std::atomic<float> m_flThresholdDb{ -24.0f };
		std::atomic<float> m_flRatio{ 1.0f };
		std::atomic<float> m_flAttackMs{ 10.0f };
		std::atomic<float> m_flReleaseMs{ 150.0f };
		std::atomic<float> m_flMakeupDb{ 0.0f };
		std::atomic<float> m_flCeilingDb{ -1.0f };

		// ---- RT-thread state ----
		struct Snapshot // the last block's parameters while on (held through a fade-out)
		{
			float flThresholdDb = -24.0f, flRatio = 1.0f, flAttackMs = 10.0f, flReleaseMs = 150.0f;
			float flMakeupDb = 0.0f, flCeilingDb = -1.0f;
			bool operator==( const Snapshot & ) const = default;
		} m_Snap;
		bool m_bRunning = false; // state is live: on, or fading out
		bool m_bFresh = true;    // no Process() call since Prepare()
		uint32_t m_uFill = 0;    // frames since coming on, capped at m_uWarmup
		uint32_t m_uSettle = 0;  // frames left in which the reduction keeps pace with the make-up
		float m_flMix = 0.0f;    // 0 dry .. 1 processed
		float m_flFadeStep = 0.0f;
		float m_flMakeupCoef = 0.0f;
		float m_flMakeupCur = 0.0f; // dB, glides to the target
		float m_flCompHeld = 0.0f;     // dB of reduction: release-held peak
		uint32_t m_uHold = 0;          // frames left before the reduction starts to go back
		float m_aflPower[kMaxChannels] = {}; // weighted mean power
		size_t m_nCompPos = 0;
		float m_flCompReduction = 0.0f; // dB of reduction: after the attack smoothing
		float m_flLimiterGain = 1.0f;  // release-smoothed target gain
		double m_dGainSum = 0.0;       // running sum of m_vGainRing
		size_t m_nDelayPos = 0;
		size_t m_nGainPos = 0;
		size_t m_nMinHead = 0; // deque: oldest entry
		size_t m_nMinCount = 0;
		uint64_t m_uFrame = 0;
		std::atomic<uint64_t> m_uBackstopHits{ 0 }; // read by the UI thread
		std::atomic<float> m_flInputPeak{ 0.0f };   // read by the UI thread
		std::atomic<uint32_t> m_uBlocks{ 0 };
	};
}
