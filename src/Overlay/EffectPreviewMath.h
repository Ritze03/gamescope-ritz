#pragma once

// EffectPreviewMath.h -- the numbers of a captured frame and the settings of the adaptive effect that is
// on, for the line that says which limit holds it back (EffectPreview.cpp). No ImGui, no Vulkan.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "shaders/effects_curve.h"

namespace gamescope::overlay::abpreview
{
	// The statistics a captured frame carries: the smoothed values the GPU's
	// per-pixel pass read for that frame, plus Local adaptation's 16x16 map.
	struct Stats
	{
		float flMean = 0.0f;
		float flP2   = 0.0f;
		float flP50  = 0.0f;
		float flP98  = 0.0f;
		const float *pflLocal = nullptr;   // nGrid * nGrid, row-major; may be null
		int   nGrid  = 16;
		// Adaptive Brightness V2's own content-median anchor (NEW
		// 2026-09-14) -- filled by V2AnchorFromPixels() above, NOT by the
		// GPU capture (this effect's anchor is not threaded through the
		// history readback the other four statistics are).
		float flV2Anchor = 0.5f;
	};

	// The slider positions, straight from the panel. Names match
	// NativeEffectsState_t's, deliberately -- this is the same parameter set.
	//
	// ONE STRUCT FOR BOTH ADAPTIVE EFFECTS (Adaptive Gamma, 2026-09-08).
	// They are mutually exclusive, so only one of them can ever be the one
	// the strip is showing; `bGamma` says which. The three fields that mean
	// the same thing in both -- Target, Strength, Local adaptation -- are
	// shared rather than duplicated with an `Ag` prefix; the bounds are not
	// shared, because a gain bound and an exponent bound are different
	// numbers with different units. The caller fills whichever set applies.
	struct Params
	{
		bool  bGamma     = false;   // Adaptive Gamma instead of Adaptive Brightness
		bool  bDynamic   = false;   // Adaptive Brightness's Dynamic mode
		float flTarget   = 0.5f;
		float flMinGain  = 0.3f;    // Adaptive Brightness only
		float flMaxGain  = 4.0f;    // Adaptive Brightness only
		float flStrength = 1.0f;
		float flLocal    = 0.0f;
		float flMaxLift   = 4.0f;   // Adaptive Gamma only: exponent floor = 1/this
		float flMaxDarken = 1.5f;   // Adaptive Gamma only: exponent ceiling

		// Adaptive Brightness V2 (NEW 2026-09-14) -- a THIRD choice, mutually
		// exclusive with the two above (bGamma/bDynamic are then both
		// false). flTarget/flStrength are NOT reused here: V2 has no
		// dry/wet mix (dropped per the plan -- Lift is the always-on
		// strength) and its own Target is a separate field below, because
		// it means something different (the CONTENT median, not the whole
		// frame's).
		bool  bV2       = false;
		bool  bV2Scene  = true;    // Adaptation: Off vs Scene
		bool  bV2Knee   = false;   // Shape: toe vs knee
		float flV2Lift    = 0.5f;
		float flV2Target  = 0.35f;
		float flV2MaxLift = 4.0f;
		// DARKENING (NEW 2026-09-14) -- the mirror pair; see effects_curve.h.
		float flV2MaxDarken = 1.0f;
		float flV2Darken    = 0.0f;
	};

	// Adaptive Brightness V2's own content-median anchor (plan 4.4), computed
	// directly from the CAPTURED strip's pixels rather than from a GPU-side
	// history texel -- a BASE-ONLY approximation, same as ApplyPixel()'s own
	// v2 branch below (no guided filter on the CPU preview; see that
	// function's comment). Good enough to judge a slider by on a
	// 256x144 strip, not a substitute for the GPU's own measure pass.
	inline float V2AnchorFromPixels( const uint8_t *pRgb, int nWidth, int nHeight, bool *pbVoid = nullptr )
	{
		if ( pbVoid ) *pbVoid = false;
		if ( !pRgb || nWidth <= 0 || nHeight <= 0 )
			return 0.5f;
		// A plain sorted-vector rank window (this runs once per Inspector
		// open/param change, not per pixel) -- 256*144 luma samples is a
		// trivial sort at this cadence.
		std::vector<float> vContent;
		vContent.reserve( (size_t)nWidth * nHeight );
		for ( int i = 0; i < nWidth * nHeight; i++ )
		{
			const uint8_t *p = pRgb + (size_t)i * 3;
			const float luma = ( 0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2] ) / 255.0f;
			if ( luma > gamescope::effects_curve::ABV2_BLACK )
				vContent.push_back( luma );
		}
		if ( vContent.size() < (size_t)( 0.01 * nWidth * nHeight ) )
		{
			if ( pbVoid ) *pbVoid = true;
			return 0.5f;   // "void" -- see the shader's own handling
		}
		std::sort( vContent.begin(), vContent.end() );
		const size_t n = vContent.size();
		const size_t lo = (size_t)( 0.25 * n ), hi = (size_t)( 0.75 * n );
		double total = 0.0;
		size_t taps = 0;
		for ( size_t i = lo; i < std::max( hi, lo + 1 ); i++ )
		{
			if ( i >= n ) break;
			total += vContent[i];
			taps++;
		}
		return taps > 0 ? (float)std::clamp( total / (double)taps, 0.0, 1.0 ) : 0.5f;
	}
}
