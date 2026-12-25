// LiveViewMath.h -- the arithmetic of the live game picture (LiveView.cpp): how large a copy
// is, which game pixels it holds, how often one is made and what may be said about it.
// No ImGui, no Vulkan; tests/test_live_view.cpp.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gamescope::overlay
{
	// What the picture is worth right now (DESIGN: live / starting / still / none).
	enum class LiveStatus : uint8_t
	{
		Nothing,   // nothing to show and there will not be: say why ("None" is an X11 macro)
		Starting,  // just asked for, the first one is on its way
		Live,      // what the game shows now
		Still,     // the game gives no picture at the moment; this is its last one
	};
}

namespace gamescope::overlay::live
{
	inline constexpr uint32_t kMaxW = 1600, kMaxH = 1000;      // no copy is larger
	inline constexpr uint64_t kMinIntervalNs = 13'000'000ull;  // 60 Hz: every frame, 120: every 2nd, 144: every 2nd, 240: every 4th
	inline constexpr uint64_t kLapseNs = 250'000'000ull;       // not asked for this long: stop copying
	inline constexpr uint64_t kReleaseNs = 10'000'000'000ull;  // ... and this long: give the memory back
	inline constexpr uint64_t kLiveNs = 300'000'000ull;        // a picture this much older than the newest composite is a still
	inline constexpr uint64_t kStartNs = 400'000'000ull;       // so long after the first call a still is still "starting"

	struct Size { uint32_t w = 0, h = 0; bool operator==( const Size & ) const = default; };
	struct Rect
	{
		float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
		float W() const { return x1 - x0; }
		float H() const { return y1 - y0; }
		bool operator==( const Rect & ) const = default;
	};

	// The copy of flW x flH game pixels that is drawn at most flBoxW x flBoxH large: same shape,
	// never more pixels than the game has there, never more than the limit.
	inline Size CopySize( float flW, float flH, float flBoxW, float flBoxH )
	{
		if ( !( flW >= 1.0f ) || !( flH >= 1.0f ) )
			return {};
		const float k = std::min( { 1.0f, std::max( flBoxW, 1.0f ) / flW, std::max( flBoxH, 1.0f ) / flH, float( kMaxW ) / flW, float( kMaxH ) / flH } );
		return { std::max( 1u, uint32_t( std::lround( flW * k ) ) ), std::max( 1u, uint32_t( std::lround( flH * k ) ) ) };
	}

	// flW x flH whole game pixels around a point (0..1 of the frame), moved inside the frame, cut
	// to it if it is larger.
	inline Rect Region( float flCenterX, float flCenterY, float flW, float flH, uint32_t uGameW, uint32_t uGameH )
	{
		const auto Axis = []( float c, float n, uint32_t uGame, float &a, float &b )
		{
			n = std::clamp( std::round( n ), 1.0f, std::max( 1.0f, float( uGame ) ) );
			a = std::clamp( std::floor( c * float( uGame ) - n * 0.5f + 0.5f ), 0.0f, std::max( 0.0f, float( uGame ) - n ) );
			b = a + n;
		};
		Rect r;
		Axis( flCenterX, flW, uGameW, r.x0, r.x1 );
		Axis( flCenterY, flH, uGameH, r.y0, r.y1 );
		return r;
	}

	// Images grow in steps, so that a picture whose size is animated is not a new image each frame.
	inline Size Capacity( Size have, Size need )
	{
		if ( have.w >= need.w && have.h >= need.h )
			return have;
		const auto Up = []( uint32_t uHave, uint32_t uNeed, uint32_t uMax )
		{
			const uint32_t u = uNeed > uHave && uHave ? std::max( uNeed, uHave + uHave / 2 ) : std::max( uNeed, uHave );
			return std::max( uNeed, std::min( ( u + 63u ) & ~63u, uMax ) );
		};
		return { Up( have.w, need.w, kMaxW ), Up( have.h, need.h, kMaxH ) };
	}

	// Time that only passes while something is painted. A still game brings no paints, and the menu
	// over it is as open after a minute as after a second: neither a request nor the memory of its
	// picture may lapse in a pause.
	struct PaintClock
	{
		uint64_t ulTime = 1, ulLast = 0;   // never 0: that is "not asked"
		uint64_t At( uint64_t ulNow )
		{
			if ( ulLast && ulNow > ulLast )
				ulTime += std::min<uint64_t>( ulNow - ulLast, 50'000'000ull );
			ulLast = ulNow;
			return ulTime;
		}
	};

	inline bool Due( uint64_t ulNow, uint64_t ulLast, uint64_t ulInterval = kMinIntervalNs )
	{
		return !ulLast || ulNow - ulLast >= ulInterval;
	}

	// Times: the newest composite, the last one that found the picture equal to what the game
	// shows, now, the first call since the picture was last hidden.
	inline LiveStatus StatusOf( bool bHave, bool bUnreadable, uint64_t ulComposite, uint64_t ulConfirmed, uint64_t ulNow, uint64_t ulSince )
	{
		if ( bHave && ulConfirmed + kLiveNs >= ulComposite && ulConfirmed >= ulSince )
			return LiveStatus::Live;
		if ( bUnreadable )
			return bHave ? LiveStatus::Still : LiveStatus::Nothing;
		if ( !bHave || ulNow - ulSince < kStartNs )
			return LiveStatus::Starting;
		return LiveStatus::Still;
	}

	// Where a picture goes in a box, and which part of the game is seen there. Whole output pixels.
	struct Placement { Rect box, game; };
	inline Placement Place( const Rect &rc, const Rect &game, bool bCover )
	{
		Placement p{ rc, game };
		if ( game.W() <= 0.0f || game.H() <= 0.0f || rc.W() <= 0.0f || rc.H() <= 0.0f )
			return p;
		const float kx = rc.W() / game.W(), ky = rc.H() / game.H();
		// The same shape up to a pixel of rounding: neither bars nor a cut, just filled.
		if ( std::fabs( game.W() * ky - rc.W() ) < 1.0f || std::fabs( game.H() * kx - rc.H() ) < 1.0f )
			return p;
		if ( bCover )
		{
			const float k = std::max( kx, ky ), w = rc.W() / k, h = rc.H() / k;
			p.game.x0 = game.x0 + std::floor( ( game.W() - w ) * k * 0.5f ) / k;
			p.game.y0 = game.y0 + std::floor( ( game.H() - h ) * k * 0.5f ) / k;
			p.game.x1 = p.game.x0 + w;
			p.game.y1 = p.game.y0 + h;
			return p;
		}
		const float k = std::min( kx, ky ), w = std::round( game.W() * k ), h = std::round( game.H() * k );
		p.box.x0 = std::floor( ( rc.x0 + rc.x1 - w ) * 0.5f );
		p.box.y0 = std::floor( ( rc.y0 + rc.y1 - h ) * 0.5f );
		p.box.x1 = p.box.x0 + w;
		p.box.y1 = p.box.y0 + h;
		return p;
	}
}
