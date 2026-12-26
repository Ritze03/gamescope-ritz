// ProfileSplit.h -- which part of the library's timestamp chain is work for the estimate, for the
// generated frames and for the UI protection (pure, unit-tested in tests/test_framegen_profile.cpp).
//
// Interpolator::readTimings() gives one chain: every value is "time since the stamp before", over
// several command buffers. The first stamp of a command buffer therefore holds the wait since the one
// before it too, up to a whole frame of the game. Only a stamp recorded straight behind its
// predecessor is work; the others are left out:
//   * `ui_detect` (an observe), unless it is the very first;
//   * `luma` (the estimate), unless it is the very first or its observe is in the same command buffer;
//   * the first stamp of a generated frame, unless it directly follows the estimate: the first one of
//     a pair is recorded with its estimate, every other one in a later composite.
// An older pair's generated frames may stand between the observe and the estimate (Pacing: Low latency).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <algorithm>

namespace fghost
{
	namespace profile
	{
		struct Split
		{
			// In ticks. Negative = the chain says nothing about it.
			double flObserve = -1.0;    // the UI protection's work for one frame of the game
			double flPatch = -1.0;      // and for one generated frame (part of flSynth)
			double flEstimate = -1.0;   // the estimate alone
			double flSynth = -1.0;      // one generated frame (one sample of a blurred one)
			int nSynth = 0, nBlurred = 0;
			// Every generated frame at its price, a blurred one as its samples.
			double Synths( int nSamples ) const { return flSynth >= 0.0 ? flSynth * ( nSynth - nBlurred + nBlurred * std::max( nSamples, 1 ) ) : 0.0; }
		};

		// nSamples: what a blurred frame counts for. bEstContig: the estimate was recorded in the command
		// buffer of the observe before it.
		inline Split SplitChain( const char *const *ppNames, const uint64_t *pTicks, size_t nStamps, int nSamples, bool bEstContig )
		{
			enum class Part { None, Observe, Estimate, Synth };
			Split r;
			uint64_t ulDetect = 0, ulInpaint = 0, ulPatch = 0, ulEst = 0, ulWhole = 0;
			int nDetect = 0, nInpaint = 0, nPatch = 0, nWhole = 0;
			bool bEst = false, bWhole = false;   // bWhole: every stamp of the current generated frame is work
			Part ePart = Part::None;
			const char *pszPrev = "";
			for ( size_t i = 0; i < nStamps; i++ )
			{
				const char *const pszName = ppNames[ i ];
				const auto Is = [ & ]( const char *psz ) { return !strcmp( pszName, psz ); };
				const auto After = [ & ]( const char *psz ) { return !strcmp( pszPrev, psz ); };
				if ( Is( "ui_detect" ) || Is( "ui_inpaint" ) )
				{
					if ( Is( "ui_inpaint" ) )
						ulInpaint += pTicks[ i ], nInpaint++;
					else if ( i == 0 )
						ulDetect += pTicks[ i ], nDetect++;
					ePart = Part::Observe;
				}
				else if ( Is( "luma" ) )
				{
					bEst = true;
					if ( i == 0 || ( ePart == Part::Observe && bEstContig ) )
						ulEst += pTicks[ i ];
					ePart = Part::Estimate;
				}
				else
				{
					// V1 and Learned; V3 and V4; V2. V2 makes up for a tail its estimate lacks in the generated
					// frame, before `morph`: the same names as in the estimate, so only outside of it.
					const bool bEstimating = ePart == Part::Estimate;
					const bool bStart = Is( "lookup" ) || ( Is( "mismatch" ) && !After( "lookup" ) )
						|| Is( "blur lookup" ) || ( Is( "blur resolve" ) && !After( "blur mismatch" ) )
						|| Is( "project" ) || ( ( Is( "synth" ) || Is( "blur synth" ) ) && !After( "project" ) )
						|| ( ( Is( "morph" ) || Is( "blur morph" ) ) && ( bEstimating || !( After( "coverage" ) || After( "field clean" ) ) ) )
						|| ( !bEstimating && ( Is( "field clean" ) || ( Is( "pixel field" ) && !After( "field clean" ) ) ) );
					if ( bStart )
					{
						bWhole = bEstimating;
						ePart = Part::Synth;
						r.nSynth++;
						nWhole += bWhole;
					}
					if ( Is( "blur lookup" ) || Is( "blur synth" ) || Is( "blur morph" ) )
					{
						r.nBlurred++;
						if ( bWhole )
							nWhole += std::max( nSamples, 1 ) - 1;
					}
					if ( Is( "ui_patch" ) )
						ulPatch += pTicks[ i ], nPatch++;
					if ( ePart == Part::Estimate )
						ulEst += pTicks[ i ];
					else if ( bWhole )
						ulWhole += pTicks[ i ];
				}
				pszPrev = pszName;
			}
			if ( nDetect + nInpaint )
				r.flObserve = ( nDetect ? double( ulDetect ) / nDetect : 0.0 ) + ( nInpaint ? double( ulInpaint ) / nInpaint : 0.0 );
			if ( nPatch )
				r.flPatch = double( ulPatch ) / nPatch;
			if ( bEst )
				r.flEstimate = double( ulEst );
			// Only whole ones: with V2 and V3 the first stamp is nearly all of the work.
			if ( nWhole )
				r.flSynth = double( ulWhole ) / nWhole;
			return r;
		}
	}
}
