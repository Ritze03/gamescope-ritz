// The delay profiler's smoothing and splitting (Compatibility area). Pure (every time comes
// in with the call, no globals but Global()), tests/test_delay_profile.cpp.
// What is measured and what is estimated: superdoc/features/delay-profiler.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>

namespace delayprofile
{
	// Why a paint was composited (bit per reason).
	enum Why : uint32_t
	{
		kFsr = 1u << 0, kNis = 1u << 1, kEffects = 1u << 2, kHud = 1u << 3, kZoom = 1u << 4,
		kFrameGen = 1u << 5, kMotionBlur = 1u << 6, kReshade = 1u << 7, kFilter = 1u << 8,
		kColor = 1u << 9, kBlur = 1u << 10, kFade = 1u << 11, kToast = 1u << 12, kHdr = 1u << 13,
	};

	constexpr uint64_t kWindow = 1'000'000'000ull;      // smoothing window
	constexpr uint64_t kOverlayHold = 500'000'000ull;   // after the menu closed: still not play
	constexpr uint64_t kStale = 3'000'000'000ull;       // older than the last play paint by this: gone
	constexpr uint64_t kGpuEvery = 100'000'000ull;      // GPU timestamps at most this often
	constexpr size_t kFrames = 240;                     // new game frames the graph holds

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
		// The value, or -1 if there is none as fresh as ulPlayedUntil.
		double Get( uint64_t ulPlayedUntil ) const
		{
			return m_ulAt && m_ulAt + kStale >= ulPlayedUntil ? m_flValue : -1.0;
		}

	private:
		double m_flSum = 0.0, m_flValue = 0.0;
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
		float flEffectsGpuMs = -1.0f;   // the effects pre-pass's own GPU timer
		float flHoldMs = -1.0f;         // frame generation's hold (pacer)
		float flBlurMs = -1.0f;         // motion blur: half its window
	};

	// Everything in ms; -1 = no value.
	struct Snapshot
	{
		bool bPlayed = false;
		bool bComposited = false;
		uint32_t uWhy = 0;
		double flWait = -1, flDraw = -1, flHost = -1, flTotal = -1;
		double flArrivalShare = -1;
		double flGpu = -1, flMotionSearch = -1, flEffects = -1, flHold = -1, flBlur = -1;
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
	};
	enum class Id : uint8_t
	{
		Wait, Draw, Host,                       // the three spans of the total
		Gpu, Effects, MotionSearch,             // parts
		Upscale, Hud, Zoom,                     // shared pass
		FrameGen, MotionBlur,                   // estimates
		Count,
	};
	struct Entry
	{
		Id eId;
		const char *pszLabel;
		Kind eKind = Kind::NoData;
		double flMs = -1;                       // Measured, PartOf and Estimate only
		Id eParent = Id::Count;                 // PartOf: inside which entry
		const char *pszArea = "";               // the area that sets it; "" = none
		const char *pszNote = "";               // what the value reads instead of a number
	};
	struct Breakdown
	{
		Entry aEntries[ (size_t)Id::Count ];    // indexed by Id
		double flTotal = -1;                    // the Measured ones added; -1 = play first
		bool bHostMissing = false;              // the total lacks the desktop's part: "+ desktop"
		double flEstimates = 0;                 // comes on top; say so when you show it
		const Entry &operator[]( Id e ) const { return aEntries[ (size_t)e ]; }
	};

	inline Breakdown Explain( const Snapshot &s )
	{
		Breakdown b{ {
			{ Id::Wait, "Waiting for refresh" }, { Id::Draw, "Drawing" }, { Id::Host, "Desktop showing it" },
			{ Id::Gpu, "Graphics card work" },
			{ .eId = Id::Effects, .pszLabel = "Shader effects", .pszArea = "image.shaders" },
			{ .eId = Id::MotionSearch, .pszLabel = "Motion search", .pszArea = "image.framegen" },
			{ .eId = Id::Upscale, .pszLabel = "FSR / NIS", .pszArea = "display.upscaling" },
			{ .eId = Id::Hud, .pszLabel = "HUD and crosshair", .pszArea = "system.hud" },
			{ .eId = Id::Zoom, .pszLabel = "Zoom", .pszArea = "system.zoom" },
			{ .eId = Id::FrameGen, .pszLabel = "Frame generation", .pszArea = "image.framegen" },
			{ .eId = Id::MotionBlur, .pszLabel = "Motion blur", .pszArea = "image.motionblur" },
		} };
		if ( !s.bPlayed )
		{
			for ( Entry &e : b.aEntries )
				e.pszNote = "-";
			return b;
		}
		const auto Set = [ & ]( Id e, bool bOn, double fl, Kind eKind, const char *pszNone, Id eParent = Id::Count )
		{
			Entry &x = b.aEntries[ (size_t)e ];
			x.eKind = !bOn ? Kind::Off : fl < 0 ? Kind::NotMeasured : eKind;
			x.flMs = bOn ? fl : -1;
			x.eParent = eParent;
			x.pszNote = !bOn ? "off" : fl < 0 ? pszNone : "";
		};
		const auto Shared = [ & ]( Id e, uint32_t uBits )
		{
			Entry &x = b.aEntries[ (size_t)e ];
			x.eKind = s.uWhy & uBits ? Kind::SharedPass : Kind::Off;
			x.pszNote = s.uWhy & uBits ? "in the shared pass" : "off";
		};
		Set( Id::Wait, true, s.flWait, Kind::Measured, "-" );
		Set( Id::Draw, true, s.flDraw, Kind::Measured, "-" );
		Set( Id::Host, true, s.flHost, Kind::Measured, "not measured" );
		Set( Id::Gpu, s.bComposited, s.flGpu, Kind::PartOf, "not measured", Id::Draw );
		if ( !s.bComposited )
			b.aEntries[ (size_t)Id::Gpu ].pszNote = "none";   // passed straight through
		Set( Id::Effects, s.uWhy & kEffects, s.flEffects, Kind::PartOf, "not measured", Id::Gpu );
		Set( Id::MotionSearch, s.uWhy & kFrameGen, s.flMotionSearch, Kind::PartOf, "not measured", Id::Gpu );
		Shared( Id::Upscale, kFsr | kNis );
		Shared( Id::Hud, kHud );
		Shared( Id::Zoom, kZoom );
		Set( Id::FrameGen, s.uWhy & kFrameGen, s.flHold, Kind::Estimate, "not generating" );
		Set( Id::MotionBlur, s.uWhy & kMotionBlur, s.flBlur, Kind::Estimate, "not applied" );
		b.flTotal = s.flTotal;
		b.bHostMissing = s.flTotal >= 0 && s.flHost < 0;
		for ( const Entry &e : b.aEntries )
			if ( e.eKind == Kind::Estimate )
				b.flEstimates += e.flMs;
		return b;
	}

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
			for ( Mean *p : { &m_Wait, &m_Draw, &m_Host, &m_Arrival, &m_Gpu, &m_Search, &m_Effects, &m_Hold, &m_Blur } )
				p->Drop();
			return bFirst;
		}

		void Note( const Paint &p )
		{
			std::scoped_lock lock( m_Mutex );
			if ( p.ulStart < m_ulFrozenUntil || !p.ulReady || p.ulReady > p.ulStart || p.ulEnd < p.ulStart )
				return;
			m_bPlayed = true;
			m_ulPlayedUntil = p.ulEnd;
			m_bComposited = p.bComposited;
			m_uWhy = p.bComposited ? p.uWhy : 0;
			m_Wait.Add( Ms( p.ulStart - p.ulReady ), p.ulEnd );
			m_Draw.Add( Ms( p.ulEnd - p.ulStart ), p.ulEnd );
			m_Arrival.Add( p.bOnArrival ? 1.0 : 0.0, p.ulEnd );
			// The graph: only the stretch of play since the menu was last open.
			if ( m_bNewStretch )
			{
				m_bNewStretch = false;
				m_uFrames = m_uNext = 0;
			}
			// The desktop's feedback comes on its own, so the latest one is added.
			const double flHost = m_ulHostAt && m_ulHostAt + kStale >= p.ulEnd ? m_flLastHost : 0.0;
			m_aflFrames[ m_uNext ] = float( Ms( p.ulEnd - p.ulReady ) + flHost );
			m_uNext = ( m_uNext + 1 ) % kFrames;
			if ( m_uFrames < kFrames ) m_uFrames++;
			if ( p.flEffectsGpuMs >= 0 ) m_Effects.Add( p.flEffectsGpuMs, p.ulEnd );
			if ( p.flHoldMs >= 0 ) m_Hold.Add( p.flHoldMs, p.ulEnd );
			if ( p.flBlurMs >= 0 ) m_Blur.Add( p.flBlurMs, p.ulEnd );
		}

		// Commit to the host until its presentation feedback says "shown".
		void Host( uint64_t ulCommit, uint64_t ulPresented )
		{
			std::scoped_lock lock( m_Mutex );
			if ( ulCommit < m_ulFrozenUntil || ulPresented < ulCommit || ulPresented - ulCommit > kWindow )
				return;
			m_flLastHost = Ms( ulPresented - ulCommit );
			m_ulHostAt = ulPresented;
			m_Host.Add( m_flLastHost, ulPresented );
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

		// GPU time of one composite submitted at ulSubmit; flSearchMs < 0: no motion search in it.
		void Gpu( uint64_t ulSubmit, uint64_t ulNow, double flMs, double flSearchMs )
		{
			std::scoped_lock lock( m_Mutex );
			if ( ulSubmit < m_ulFrozenUntil )
				return;
			m_Gpu.Add( flMs, ulNow );
			if ( flSearchMs >= 0 ) m_Search.Add( flSearchMs, ulNow );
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

		Snapshot Read() const
		{
			std::scoped_lock lock( m_Mutex );
			const uint64_t t = m_ulPlayedUntil;
			Snapshot s;
			s.bPlayed = m_bPlayed;
			if ( !m_bPlayed )
				return s;
			s.bComposited = m_bComposited;
			s.uWhy = m_uWhy;
			s.flWait = m_Wait.Get( t );
			s.flDraw = m_Draw.Get( t );
			s.flHost = m_Host.Get( t );
			s.flArrivalShare = m_Arrival.Get( t );
			s.flGpu = m_bComposited ? m_Gpu.Get( t ) : -1.0;
			s.flMotionSearch = m_uWhy & kFrameGen ? m_Search.Get( t ) : -1.0;
			s.flEffects = m_uWhy & kEffects ? m_Effects.Get( t ) : -1.0;
			s.flHold = m_uWhy & kFrameGen ? m_Hold.Get( t ) : -1.0;
			s.flBlur = m_uWhy & kMotionBlur ? m_Blur.Get( t ) : -1.0;
			// The three consecutive parts, so they may be added; without the desktop's
			// part the total is the other two, and the panel says so.
			if ( s.flWait >= 0 && s.flDraw >= 0 )
				s.flTotal = s.flWait + s.flDraw + ( s.flHost >= 0 ? s.flHost : 0.0 );
			return s;
		}

	private:
		static double Ms( uint64_t ulNs ) { return double( ulNs ) / 1e6; }

		mutable std::mutex m_Mutex;
		Mean m_Wait, m_Draw, m_Host, m_Arrival, m_Gpu, m_Search, m_Effects, m_Hold, m_Blur;
		uint64_t m_ulFrozenUntil = 0, m_ulPlayedUntil = 0, m_ulGpuDue = 0;
		bool m_bPlayed = false, m_bComposited = false, m_bNewStretch = false;
		float m_aflFrames[ kFrames ] = {};
		size_t m_uNext = 0, m_uFrames = 0;
		double m_flLastHost = 0.0;
		uint64_t m_ulHostAt = 0;
		uint32_t m_uWhy = 0;
	};

	inline Profiler &Global()
	{
		static Profiler s_Profiler;
		return s_Profiler;
	}
}
