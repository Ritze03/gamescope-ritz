// EffectPreview.cpp -- see EffectPreview.h.
//
// NOTHING HERE WRITES INTO THE COMPOSITING PATH. The capture reads layer 0
// and the history; this file only ever reads g_nativeEffects, which
// PanelShaders.cpp owns.

#include "EffectPreview.h"

#include "EffectPreviewMath.h"

#include "rendervulkan.hpp"

#include <algorithm>
#include <string>

// The base layer's colourspace, stashed per composite by rendervulkan.cpp.
// Declared the same way PanelShaders.cpp declares it -- one relaxed atomic
// written on the steamcompmgr thread, read here on the same thread.
extern std::atomic<GamescopeAppTextureColorspace> g_eLastBaseLayerColorspace;

namespace gamescope::overlay
{
	namespace
	{
		constexpr int kW = (int)kAbPreviewWidth;
		constexpr int kH = (int)kAbPreviewHeight;

		struct State
		{
			AbPreviewFrame_t frame;          // the captured pixels + statistics
		};

		State &St()
		{
			static State s;
			return s;
		}

		bool GammaIsTheOneOn()
		{
			return g_nativeEffects.bAdaptiveGamma && !g_nativeEffects.bAdaptiveBrightness;
		}
		bool V2IsTheOneOn()
		{
			return g_nativeEffects.bAdaptiveV2
				&& !g_nativeEffects.bAdaptiveBrightness && !g_nativeEffects.bAdaptiveGamma;
		}
		bool EitherIsOn()
		{
			return g_nativeEffects.bAdaptiveBrightness || g_nativeEffects.bAdaptiveGamma
				|| g_nativeEffects.bAdaptiveV2;
		}

		// The parameters the pre-pass is running with right now, for whichever
		// adaptive effect is on. Read from g_nativeEffects rather than from
		// the config: that struct IS what the shader was handed, it is written
		// by PanelShaders.cpp on this same (steamcompmgr) thread, and reading
		// it means the strip can never disagree with the frame about what
		// "current" means. `frame`'s pixels are needed for V2's own anchor
		// (EffectPreviewMath.h's V2AnchorFromPixels() -- not threaded
		// through the GPU capture, see that function's comment).
		abpreview::Params CurrentParams( const AbPreviewFrame_t &frame )
		{
			if ( V2IsTheOneOn() )
			{
				abpreview::Params p;
				p.bV2         = true;
				p.bV2Scene    = g_nativeEffects.bV2Scene;
				p.bV2Knee     = g_nativeEffects.bV2Knee;
				p.flV2Lift    = g_nativeEffects.flV2Lift;
				p.flV2Target  = g_nativeEffects.flV2Target;
				p.flV2MaxLift = g_nativeEffects.flV2MaxLift;
				p.flV2MaxDarken = g_nativeEffects.flV2MaxDarken;
				p.flV2Darken    = g_nativeEffects.flV2Darken;
				return p;
			}
			if ( GammaIsTheOneOn() )
			{
				abpreview::Params p;
				p.bGamma      = true;
				p.flTarget    = g_nativeEffects.flAgTarget;
				p.flMaxLift   = g_nativeEffects.flAgMaxLift;
				p.flMaxDarken = g_nativeEffects.flAgMaxDarken;
				p.flStrength  = g_nativeEffects.flAgStrength;
				p.flLocal     = g_nativeEffects.flAgLocal;
				return p;
			}

			abpreview::Params p;
			p.bDynamic   = g_nativeEffects.bAbDynamic;
			p.flTarget   = g_nativeEffects.flAbTarget;
			p.flMinGain  = g_nativeEffects.flAbMinGain;
			p.flMaxGain  = g_nativeEffects.flAbMaxGain;
			p.flStrength = g_nativeEffects.flAbStrength;
			// Whole image has no per-pixel curve to fit locally, and the host
			// masks the uniform to 0 there (EffectsPushData_t). Mirrored here
			// so the strip shows what the frame does, not what the slider says.
			p.flLocal    = g_nativeEffects.bAbDynamic ? g_nativeEffects.flAbLocal : 0.0f;
			return p;
		}

		bool BaseLayerIsSdr()
		{
			const GamescopeAppTextureColorspace eCs =
				g_eLastBaseLayerColorspace.load( std::memory_order_relaxed );
			return eCs == GAMESCOPE_APP_TEXTURE_COLORSPACE_LINEAR
				|| eCs == GAMESCOPE_APP_TEXTURE_COLORSPACE_SRGB;
		}
	}

	bool AbPreview_BindingLine( std::string &sOut )
	{
		State &st = St();

		const bool bEnabled   = EitherIsOn();
		const bool bSupported = BaseLayerIsSdr();
		if ( !bEnabled || !bSupported )
			return false;

		// Idempotent: one composite runs cs_effects_preview.comp (a 256x144 dispatch) and copies its
		// output and the effect's history back.
		vulkan_effects_preview_request();
		vulkan_effects_preview_fetch( &st.frame, st.frame.ulGeneration );
		if ( st.frame.ulGeneration == 0 )
			return false;

		const abpreview::Params p = CurrentParams( st.frame );
		namespace ecg = gamescope::effects_curve;
		if ( p.bV2 )
		{
			bool bVoid = false;
			const float flAnchor = abpreview::V2AnchorFromPixels( st.frame.rgb, kW, kH, &bVoid );
			sOut = ecg::abv2_binding_text( ecg::abv2_binding( p.flV2Lift, p.flV2Target, flAnchor,
			                                                 p.bV2Scene, bVoid ) );
			return true;
		}
		if ( p.bGamma )
		{
			// Adaptive Gamma's own classifier and its own wording: naming
			// "Max gain" on a row that has no such slider would send the
			// user hunting for a control that is not there.
			sOut = ecg::ag_binding_text( ecg::ag_binding( st.frame.flP50, p.flTarget,
			                                             p.flMaxLift, p.flMaxDarken, p.flStrength ) );
			return true;
		}
		if ( !p.bDynamic )
		{
			// Whole image has no curve to clamp: its single gain is
			// target/mean inside the user's bounds, so name the bound that
			// bites rather than pretending the Dynamic classifier applies.
			const float flWant = p.flTarget / std::max( st.frame.flMean, 0.001f );
			sOut = flWant > p.flMaxGain ? "gain is at Max gain"
			     : flWant < p.flMinGain ? "gain is at Min gain"
			                            : "none -- the average is on Target brightness";
			return true;
		}

		namespace ec = gamescope::effects_curve;
		sOut = ec::ab_binding_text( ec::ab_dyn_binding( st.frame.flP2, st.frame.flP50, st.frame.flP98,
		                                               p.flTarget, p.flMinGain, p.flMaxGain ) );
		return true;
	}
}
