// What drawing one picture is made of, stage by stage in the order they run. Pure (every time comes
// in with the call), tests/test_delay_stages.cpp. superdoc/features/delay-profiler.md, "Stages".
//
// The graphics card's stages are timestamps between the dispatches of the one command buffer; a full
// barrier stands before every dispatch, so they never overlap. What shares one dispatch is one
// stage: it is named after everything in it and never split.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace delayprofile
{
	enum class Stage : uint8_t
	{
		Prepare,     // CPU: from the start of the paint until the work is handed to the graphics card
		Behind,      // the graphics card is still busy with the game
		FrameGen,    // Frame generation and Motion blur, one command buffer
		ReShade,     // the user's own file
		Measure,     // the statistics of the adaptive brightness effects
		Bloom,
		Contrast,    // Adaptive Brightness V2's local contrast
		Sharpener,   // its edge pass; the sharpening itself is in Effects
		Effects,     // every effect that is on, in one pass
		Zoom,
		Upscale,     // FSR or NIS, and shrinking the picture
		Hud,         // HUD and crosshair, one layer
		Output,      // the layers put together, colours, FSR's sharpening
		Capture,     // a copy for a recording
		HandOver,    // CPU: until the picture is handed on
		Count,
	};
	constexpr size_t kStages = (size_t)Stage::Count;

	// Where the menu's own work stands between the timestamps, after the stages.
	enum class Mark : uint8_t
	{
		Menu = (uint8_t)Stage::Count,   // pictures in the menu, the blurred game, the menu on top
		PlayUpscale,    // the picture as it would be without the menu, drawn beside the real one:
		PlayFull,       // ... put together with HUD and crosshair
		PlayBare,       // ... and without them
		Count,
	};
	constexpr Mark At( Stage e ) { return Mark( e ); }
	constexpr size_t kMarks = (size_t)Mark::Count;

	// What the graphics card and the threads around it said about one paint. ms, and ns of the clock.
	struct GpuTimes
	{
		std::array<double, kMarks> aMs{};   // Stage or Mark
		bool   bPlay = false;               // the Play marks are there
		bool   bHudApart = false;           // ... both of them
		double flFrameGen = 0;              // its own command buffer, submitted first
		double flReShade = 0;               // the CPU hands it over and waits for it before the composite
		double flExec = 0;                  // the composite's command buffer
		double flMenuCpu = 0;               // recording the menu's part of it
		double flMenuLate = 0;              // the composite waited this long for the menu's own drawing
		uint64_t ulRecord = 0;              // vulkan_composite() began
		uint64_t ulSubmit = 0, ulDone = 0;
	};

	struct StageTimes
	{
		std::array<double, kStages> aMs{};
		double flMenu = 0;                  // everything of this paint that is only there with the menu
		double &operator[]( Stage e )       { return aMs[ (size_t)e ]; }
		double  operator[]( Stage e ) const { return aMs[ (size_t)e ]; }
		double  Sum() const { double fl = 0; for ( double x : aMs ) fl += x; return fl; }
	};

	// The final passes as they would be without the menu, from the last picture that was drawn that way.
	struct PlayPass
	{
		bool   bKnown = false;
		double flUpscale = 0, flHud = 0, flOutput = 0;
		constexpr void Take( const GpuTimes &g )
		{
			if ( !g.bPlay )
				return;
			bKnown = true;
			flUpscale = g.aMs[ (size_t)Mark::PlayUpscale ];
			const double flFull = g.aMs[ (size_t)Mark::PlayFull ];
			// The same pass with and without the layer, measured one after the other.
			flHud = g.bHudApart ? std::max( 0.0, flFull - g.aMs[ (size_t)Mark::PlayBare ] ) : 0.0;
			flOutput = flFull - flHud;
		}
	};

	// The stages of one composited paint from ulStart to ulEnd. Without a menu they add up to it exactly.
	// flMenuCpu: the menu's own part of the CPU time before the composite. pPlay: the menu is in the
	// picture; the final passes are the ones it would have without. bComposited: whether the picture
	// would be drawn at all without the menu: if not, only the CPU's way to the desktop is left.
	inline StageTimes StagesOf( uint64_t ulStart, uint64_t ulEnd, const GpuTimes &g, double flMenuCpu = 0, const PlayPass *pPlay = nullptr, bool bComposited = true )
	{
		const auto Ms = []( uint64_t a, uint64_t b ) { return b > a ? double( b - a ) / 1e6 : 0.0; };
		const double flAll = Ms( ulStart, ulEnd );
		StageTimes s;
		s[ Stage::HandOver ] = Ms( g.ulDone, ulEnd );
		if ( !bComposited )
		{
			s[ Stage::Prepare ] = std::max( 0.0, Ms( ulStart, g.ulRecord ) - flMenuCpu );
			s.flMenu = std::max( 0.0, flAll - s.Sum() );
			return s;
		}
		flMenuCpu += g.flMenuCpu;
		double flPrepare = Ms( ulStart, g.ulSubmit ) - g.flReShade;
		// Frame generation runs in whichever wait comes first.
		const double flReShade = g.flReShade > 0 ? std::max( 0.0, g.flReShade - g.flFrameGen ) : 0.0;
		// Busy with something else: what the wait is longer than the work that was waited for.
		double flBehind = Ms( g.ulSubmit, g.ulDone ) - g.flExec - ( g.flReShade > 0 ? 0.0 : g.flFrameGen );
		if ( flBehind < 0 )   // the graphics card worked while the rest was still being prepared
		{
			flPrepare += flBehind;
			flBehind = 0;
		}
		s[ Stage::Prepare ] = std::max( 0.0, flPrepare - flMenuCpu );
		s[ Stage::Behind ] = std::max( 0.0, flBehind - g.flMenuLate );
		s[ Stage::FrameGen ] = g.flFrameGen;
		s[ Stage::ReShade ] = flReShade;
		for ( Stage e : { Stage::Measure, Stage::Bloom, Stage::Contrast, Stage::Sharpener, Stage::Effects, Stage::Zoom, Stage::Capture } )
			s[ e ] = g.aMs[ (size_t)e ];
		s[ Stage::Upscale ] = pPlay ? pPlay->flUpscale : g.aMs[ (size_t)Stage::Upscale ];
		s[ Stage::Hud ] = pPlay ? pPlay->flHud : 0.0;
		s[ Stage::Output ] = pPlay ? pPlay->flOutput : g.aMs[ (size_t)Stage::Output ];
		s.flMenu = pPlay ? std::max( 0.0, flAll - s.Sum() ) : 0.0;
		return s;
	}

	// Sampled stages against the mean of every drawing: they are made to add up to it. What is left
	// over is the wait for the graphics card, the one stage that differs from picture to picture.
	inline void FitTo( StageTimes &s, double flDraw )
	{
		double fl = flDraw - s.Sum();
		for ( Stage e : { Stage::Behind, Stage::HandOver, Stage::Prepare } )
		{
			const double flNew = std::max( 0.0, s[ e ] + fl );
			fl -= flNew - s[ e ];
			s[ e ] = flNew;
		}
		if ( const double flSum = s.Sum(); fl < 0 && flSum > 0 )
			for ( double &x : s.aMs )
				x *= std::max( 0.0, flDraw ) / flSum;
	}

	// Rounds n parts to tenths so that they add up to nTotal: down first, the missing ones go to the
	// largest remainders. Where they are more than it already, the largest gives.
	template <typename Get, typename Set> inline void RoundTo( int nTotal, size_t n, Get &&ms, Set &&put )
	{
		constexpr size_t kMax = 32;
		int an[ kMax ] = {}, nDown = 0;
		n = std::min( n, kMax );
		for ( size_t i = 0; i < n; i++ )
			nDown += an[ i ] = (int)( std::max( 0.0, ms( i ) ) * 10.0 + 1e-6 );
		for ( int nLeft = nTotal - nDown; nLeft > 0 && n; nLeft-- )
		{
			size_t m = 0;
			for ( size_t i = 1; i < n; i++ )
				if ( ms( i ) * 10.0 - an[ i ] > ms( m ) * 10.0 - an[ m ] )
					m = i;
			an[ m ]++;
		}
		for ( ; nDown > nTotal && n; nDown-- )
			( *std::max_element( an, an + n ) )--;
		for ( size_t i = 0; i < n; i++ )
			put( i, an[ i ] );
	}
}
