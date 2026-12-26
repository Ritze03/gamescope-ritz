// M6 Shaders panel -- see PanelShaders.h and superdoc/planning/SPEC.md's
// Feature 2 ("ReShade effects -- Vibrancy, Sharpness, and (later) Adaptive
// Brightness").
//
// Two sharpness controls exist in this overlay on purpose (DECISIONS.md
// #12): PanelDisplay.cpp's "Sharpness" control is gamescope's own built-in
// post-upscale RCAS/NIS sharpen (only live when Filter is FSR or NIS); this
// panel's "Pre-Sharpen" is a separate pass that runs pre-upscale, at source
// resolution, and works regardless of which filter is active (including
// Linear/Nearest/Pixel, where the built-in sharpen is a no-op). The two can
// be combined and can visibly double up if both are pushed hard -- that's an
// accepted trade-off of shipping both, not a bug.
//
// HOW A CONTROL REACHES THE SCREEN (DECISIONS.md #27, 2026-09-05). The four
// effects are a native compute pre-pass compiled into the binary at build
// time (src/shaders/cs_effects_layer0.comp, dispatched from
// vulkan_composite() in rendervulkan.cpp). Every setter here writes the plain
// host struct g_nativeEffects (rendervulkan.hpp); vulkan_composite() reads
// it each frame and uploads it as the shader's uniform block. There is no
// runtime compile, no file on disk, and no uniform-by-name lookup that a
// stale shader could silently drop -- the failure mode the previous ReShade
// .fx design had (a stale copy under the legacy ~/.local/share/gamescope/
// reshade tree won the search and no-op'd every control it didn't declare)
// is structurally gone: the shader and this panel ship in the same binary,
// and a GLSL error fails the build.
//
// Thread safety: this panel is called from SettingsOverlay_AddLayer() on
// the steamcompmgr thread, same as PanelDisplay.cpp (see that file's own
// comment for the full argument) -- the same thread vulkan_composite() and
// the backends read g_nativeEffects on, so it is a plain struct with no
// locking, same discipline as g_upscaleFilterSharpness (main.cpp).
// g_eLastBaseLayerColorspace is a relaxed atomic for the same
// single-writer/single-reader-per-frame reason it always was.
#include "PanelShaders.h"

#include <atomic>
#include <cstdint>
#include <string>

#include "main.hpp"
#include "rendervulkan.hpp"
#include "Config/ConfigManager.h"
#include "EffectPreview.h"
#include "Fonts.h"

#include "imgui.h"
#include "UltraLowLatency.h"

extern std::string g_reshade_effect;   // rendervulkan.cpp: the user's own file, "" = none

// Defined in rendervulkan.cpp, updated every frame vulkan_composite() sees a
// base layer -- see that file's comment on g_eLastBaseLayerColorspace for
// why it's tracked there (that's where the base layer's real colourspace is
// already being read) and exposed here as a plain extern, the same pattern
// PanelDisplay.cpp uses for cv_adaptive_sync/cv_hdr_enabled.
extern std::atomic<GamescopeAppTextureColorspace> g_eLastBaseLayerColorspace;

namespace gamescope
{
	static bool s_bConfigLoaded = false;
	static uint64_t s_ulLoadedGeneration = 0;
	static config::Settings s_CachedSettings;

	// M7: routes through config::IsSessionOverrideActive() instead of always
	// writing global.json -- PanelConfig.cpp is the only thing that ever
	// flips that flag. Superseded M6's original "always global.json"
	// simplification.
	static void QueueSave()
	{
		config::EnqueueRoutedWrite( s_CachedSettings );
	}

	// The one place config state becomes render state. Called after every
	// edit, after every (re)load, and once at startup (see
	// PanelShaders_ApplyStartupConfig) so g_nativeEffects can never lag the
	// settings -- a full copy of a dozen scalars is cheaper than keeping
	// per-field setters honest.
	static void PushToRenderer( const config::Settings &settings )
	{
		const auto &r = settings.reshade;
		NativeEffectsState_t &e = g_nativeEffects;

		// The page's main switch: no flag set = no work, and no half of a preview.
		if ( !r.enabled || config::UltraLowLatency() )
		{
			e = NativeEffectsState_t{};
			e.bAllOff = true;
			return;
		}
		e.bAllOff = false;

		// Preview (split screen) (NEW 2026-09-14): a bare bool, no
		// exclusion logic -- see rendervulkan.hpp's bPreviewSplit comment
		// for why it is deliberately outside AnyEnabled().
		e.bPreviewSplit = r.preview_split;

		e.bShadowLift  = r.shadow_lift.enabled;
		e.flShadowLift = r.shadow_lift.strength;

		e.bSaturation            = r.saturation.enabled;
		e.flSaturation           = r.saturation.strength;
		e.bSaturationProtectSkin = r.saturation.protect_skin_tones;

		e.bVibrancy  = r.vibrancy.enabled;
		e.flVibrancy = r.vibrancy.strength;

		e.bColorBoost  = r.color_boost.enabled;
		e.flColorBoost = r.color_boost.strength;

		e.bPreSharpen  = r.pre_sharpen.enabled;
		e.flPreSharpen = r.pre_sharpen.strength.value_or( 0.5f );

		// Sharpener (2026-12-24): its extra dispatch is recorded only while on.
		e.bSharpener    = r.sharpener.enabled;
		e.flShStrength  = r.sharpener.strength;
		e.flShAntiAlias = r.sharpener.antialiasing;
		e.flShDetail    = r.sharpener.detail;
		e.flShHalo      = r.sharpener.halo_protection;
		e.flShNoise     = r.sharpener.noise_protection;

		// Bloom (2026-09-08). The three dispatches that build the glow are
		// recorded by vulkan_composite() only while bBloom is set, so the
		// switch is genuinely "do this work or don't", not a masked uniform.
		e.bBloom          = r.bloom.enabled;
		e.flBloomThreshold = r.bloom.threshold;
		e.flBloomIntensity = r.bloom.intensity;
		e.flBloomRadius    = r.bloom.radius;

		// Adaptive Brightness: consumed by cs_effects_measure.comp (the
		// adapt maths) and cs_effects_layer0.comp (the visible gain).
		e.bAdaptiveBrightness = r.adaptive_brightness.enabled;
		e.bAbDynamic    = r.adaptive_brightness.mode == "dynamic";
		e.flAbTarget    = r.adaptive_brightness.target_luminance;
		e.flAbUpSpeed   = r.adaptive_brightness.adapt_up_speed;
		e.flAbDownSpeed = r.adaptive_brightness.adapt_down_speed;
		e.flAbMinGain   = r.adaptive_brightness.min_gain;
		e.flAbMaxGain   = r.adaptive_brightness.max_gain;
		e.flAbStrength  = r.adaptive_brightness.strength;
		e.flAbLocal     = r.adaptive_brightness.local_strength;
		// Dark floor (2026-09-14, split into a per-effect field the SAME
		// day): this effect's OWN copy -- see this file's standalone
		// "Leave dark scenes alone (Adaptive Brightness)" row below.
		e.flAbDarkFloor = r.adaptive_brightness.dark_floor;

		// Adaptive Gamma (2026-09-08): the same statistics, one exponent.
		// The exclusion with Adaptive Brightness is NOT applied here -- the
		// struct carries what the config says, and EffectsPushData_t drops
		// the flag for the frame. Masking it here too would make the panel
		// and the uniform disagree about what the user's config holds.
		e.bAdaptiveGamma = r.adaptive_gamma.enabled;
		e.flAgTarget     = r.adaptive_gamma.target_luminance;
		e.flAgMaxLift    = r.adaptive_gamma.max_lift;
		e.flAgMaxDarken  = r.adaptive_gamma.max_darken;
		e.flAgStrength   = r.adaptive_gamma.strength;
		e.flAgUpSpeed    = r.adaptive_gamma.adapt_up_speed;
		e.flAgDownSpeed  = r.adaptive_gamma.adapt_down_speed;
		e.flAgLocal      = r.adaptive_gamma.local_strength;
		// Dark floor (2026-09-14, split into a per-effect field the SAME
		// day): this effect's OWN copy -- see this file's "dark_floor"
		// Param, registered as this row's own eighth Param below.
		e.flAgDarkFloor  = r.adaptive_gamma.dark_floor;

		// Adaptive Brightness V2 (2026-09-14): a NEW, ADDITIVE effect --
		// see ConfigSchema.h's ReshadeAdaptiveBrightnessV2Settings. The
		// three-way exclusion with the two effects above is NOT applied
		// here either, for the same reason it is not applied to Adaptive
		// Gamma's own fields just above: this struct carries what the
		// config says, and EffectsPushData_t (rendervulkan.cpp) drops
		// whichever loses for the frame.
		e.bAdaptiveV2   = r.adaptive_brightness_v2.enabled;
		e.bV2Scene      = r.adaptive_brightness_v2.mode != "off";
		e.bV2Knee       = r.adaptive_brightness_v2.shape == "knee";
		e.flV2Lift      = r.adaptive_brightness_v2.lift;
		e.flV2Target    = r.adaptive_brightness_v2.target_luminance;
		e.flV2MaxLift   = r.adaptive_brightness_v2.max_lift;
		e.flV2Detail    = r.adaptive_brightness_v2.detail;
		e.flV2Scale     = r.adaptive_brightness_v2.scale;
		e.flV2AdaptSpeed = r.adaptive_brightness_v2.adapt_speed;
		e.flV2Clarity   = r.adaptive_brightness_v2.clarity;   // Stage 3, 2026-09-14
		e.flV2MaxDarken = r.adaptive_brightness_v2.max_darken; // DARKENING, 2026-09-14
		e.flV2Darken    = r.adaptive_brightness_v2.darken;     // DARKENING, 2026-09-14
	}

	static void PushAllToRenderer()
	{
		PushToRenderer( s_CachedSettings );
	}

	void PanelShaders_ApplyStartupConfig( const config::Settings &config )
	{
		PushToRenderer( config );
	}

	static void EnsureConfigLoaded()
	{
		const uint64_t ulGeneration = config::ConfigGeneration();
		if ( s_bConfigLoaded && ulGeneration == s_ulLoadedGeneration )
			return;

		// M7: resolves against the current session's effective config
		// (per-game snapshot when active, global.json otherwise) instead of
		// always global.json -- see config::ResolveEffective(). Re-run on
		// every PanelConfig-triggered generation bump too (profile applied,
		// override toggled, another game's config copied in), not just the
		// first draw.
		s_CachedSettings = config::ResolvedSettings();
		s_ulLoadedGeneration = ulGeneration;

		// Defensive: ConfigSchema.h's default member initializer already
		// gives this a value (0.5f) and ConfigManager.cpp's loader
		// preserves that default when the on-disk value is absent/null,
		// but guard here too rather than dereferencing an empty optional
		// below if either of those ever drifts.
		if ( !s_CachedSettings.reshade.pre_sharpen.strength.has_value() )
			s_CachedSettings.reshade.pre_sharpen.strength = 0.5f;

		s_bConfigLoaded = true;

		// A (re)load -- a previous session's saved config on the very first
		// draw, or a PanelConfig-triggered profile/override change
		// mid-session -- must apply immediately, not wait for the user to
		// touch a widget.
		PushAllToRenderer();
	}

	static bool IsBaseLayerSdr()
	{
		const GamescopeAppTextureColorspace eColorspace = g_eLastBaseLayerColorspace.load( std::memory_order_relaxed );
		return eColorspace == GAMESCOPE_APP_TEXTURE_COLORSPACE_LINEAR
			|| eColorspace == GAMESCOPE_APP_TEXTURE_COLORSPACE_SRGB;
	}

	// =====================================================================
	//  E2 (P3) -- the effects, declared instead of drawn
	// =====================================================================
	// P5 deleted the legacy group drawers this replaced, along with the
	// floating window that hosted them.
	//
	// SHAPE: one switch row per effect, each owning its own parameters. This
	// is the taxonomy's intended shape for exactly this data -- an effect is
	// one decision ("is this on") with tuning behind it, so the sheet stays
	// one row per effect deep no matter how many knobs an effect grows.
	// (index.html declared three at E2's original writing; Shadow Control
	// (request #3, 2026-09-04) is the fourth, added the same shape; Vibrancy
	// (2026-09-08, alongside the Vibrancy -> Saturation rename) is the
	// fifth; Adaptive Gamma (2026-09-08) is the sixth; Bloom (2026-09-08) is
	// the seventh -- and the first one that is not a per-pixel function, so
	// it is also the first whose switch turns extra DISPATCHES on rather
	// than only a flag bit. An eighth, the experimental Brightness Map
	// effect (2026-09-09), briefly held the second spatial slot; it was
	// removed 2026-09-14 at the user's request -- see
	// superdoc/features/shader-effects.md's History note.) Color Boost
	// (2026-10-29, 1 param) is another one-switch colour row, after Vibrancy.
	//
	// THE SIX BUDGET (now seven), AND WHY ADAPTIVE BRIGHTNESS SITS EXACTLY
	// ON IT. Saturation has 2 params, Vibrancy 1, Pre-Sharpen 1, Bloom 3
	// (2026-09-08), Adaptive Brightness 8,
	// Adaptive Gamma 7, Shadow Control
	// 1 -- the maximum a row
	// may own before Registry.cpp aborts registration and tells the author
	// to promote it to a category. The budget was NOT raised again for
	// Adaptive Gamma and did not need to be: it has fewer knobs because it
	// has fewer mechanisms (no gain to bound, no shadow cap, no mode).
	// Adaptive Brightness fits, but with zero headroom, and that is worth
	// saying out loud: the NEXT parameter added to this effect does not
	// "just" overflow a limit, it is the signal that Adaptive Brightness has
	// become a category rather than a setting.
	//
	// THE SECOND RAISE, 7 -> 8 (2026-09-07, Local adaptation). The note left
	// here after the first raise said the next param was the signal to
	// PROMOTE, not to raise again. That note was not wrong and this raise
	// does not pretend otherwise -- promoting Adaptive Brightness to its own
	// rail category is still the right end state, and it is now recorded as
	// owed work (superdoc/planning/requests-2026-09-08.md). It was not done
	// in the same change as the local operator for two reasons, both about
	// what a user would get: the promotion moves the effect out of
	// "Shaders", where every capture, doc and keyword currently points at
	// it, and it is a shell-layout change whose risk has nothing to do with
	// the tone curve this request is actually about. Landing them together
	// would make one hard-to-judge diff out of two easy ones. The measured
	// cost of the raise itself is one more Inspector row, which
	// test_overlay_shell.cpp already shows scrolls at 2.0x and fits at 1.0x
	// with room to spare.
	//
	// Request #16 (2026-09-06) asked for a MODE on Adaptive Brightness, and
	// it briefly lived as the row's own three-way Choice (Off | Whole image
	// | Dynamic) rather than a seventh param, to stay under the budget --
	// see the git history on this file for that shape. Request #17
	// (2026-09-07, requests-2026-09-07.md item 7) asked for the opposite:
	// "the mode selector should be inside of the inspector rail. In the main
	// view, it should still only be a switch." That put the mode back
	// exactly where a knob belongs (the Inspector's params column) but made
	// it a genuine seventh param on a row that already had six.
	//
	// THE BUDGET DECISION (superdoc/features/shader-effects.md has the full
	// write-up). Every one of the six existing params -- strength, target,
	// up_speed, down_speed, min_gain, max_gain -- is independently
	// documented and independently meaningful; up_speed/down_speed in
	// particular are a deliberate asymmetry (adapting to a brighter vs a
	// darker scene), not two names for one idea, so merging them would be a
	// real loss, not a tidy-up. No honest merge or relocation existed, so
	// Registry.cpp's kParamBudget was raised 6 -> 7 instead (its own comment
	// carries the same reasoning) -- a one-time, evidenced exception, not a
	// standing invitation to keep adding params here.
	//
	// EVERY WRITE GOES THROUGH SetEffectEnabled()/SetEffectFloat() below --
	// edit the cached config field, push the whole struct to the renderer,
	// queue the save. Writing a config field alone would compile and look
	// right in the UI while doing nothing on screen until the next config
	// reload; the push is what makes the frame after the click different.
	static config::Settings &Cfg()
	{
		EnsureConfigLoaded();
		return s_CachedSettings;
	}

	// One reason string for all effects, so the SDR gate cannot drift
	// between them. It replaces the legacy orange banner: SPEC §3.13 makes a
	// reason mandatory on every disabled control, which puts the explanation
	// on the control that is actually greyed instead of at the top of a panel.
	static bool EffectsUsable() { return IsBaseLayerSdr(); }
	static constexpr const char *kSdrOnly =
		"The effects only work with a normal (SDR) picture, this game shows HDR";

	// Dark floor, Adaptive Brightness's own copy (2026-09-14; split from a
	// shared control into two per-effect ones the SAME day) -- the row's
	// ninth Param since 2026-09-16, and the only one of the nine that does
	// nothing whatever while the effect itself is off, so it alone carries
	// a gate.
	static bool AdaptiveBrightnessEnabled()
	{
		return EffectsUsable() && Cfg().reshade.adaptive_brightness.enabled;
	}
	static constexpr const char *kNeedsAdaptiveBrightness =
		"turn Adaptive Brightness on to use this -- it fades that effect specifically, "
		"and does nothing on its own";

	static void SetEffectEnabled( bool *pbField, bool bOn )
	{
		*pbField = bOn;
		PushAllToRenderer();
		QueueSave();
	}

	static void SetEffectFloat( float *pflField, float flValue )
	{
		*pflField = flValue;
		PushAllToRenderer();
		QueueSave();
	}

	// Sharpener and Pre-Sharpen are mutually exclusive (2026-12-24): one after
	// the other would sharpen the same picture twice. Same visible interaction
	// as the adaptive effects below, turning one on turns the other off.
	static void SetSharpenerEnabled( bool bOn )
	{
		if ( bOn )
			Cfg().reshade.pre_sharpen.enabled = false;
		SetEffectEnabled( &Cfg().reshade.sharpener.enabled, bOn );
	}

	static void SetPreSharpenEnabled( bool bOn )
	{
		if ( bOn )
			Cfg().reshade.sharpener.enabled = false;
		SetEffectEnabled( &Cfg().reshade.pre_sharpen.enabled, bOn );
	}

	// THE TWO ADAPTIVE EFFECTS ARE MUTUALLY EXCLUSIVE (2026-09-08). Adaptive
	// Brightness and Adaptive Gamma both aim the frame's mid-tones at a
	// Target, and both read the SAME statistics -- the measure pass grades
	// its taps but knows nothing about either effect, so its p50 is always
	// the PRE-effect median. Run together, the second one would fit its
	// curve to a median the first has already moved and correct the picture
	// twice; the result is not "both, a bit" but a visible over-lift with no
	// setting that fixes it.
	//
	// `Why a radio and not a greyed-out switch:` greying Adaptive Gamma
	// while Adaptive Brightness is on would leave a config that somehow has
	// both stuck (neither row toggleable), and greying only one of them
	// makes the pair asymmetric for no reason a user could infer. Turning
	// one on turning the other off is a familiar interaction and it is
	// VISIBLE: both switches sit in the same Effects band, so the user sees
	// the other one go dark in the same frame. `Why not compose them and
	// document the result:` the composed result is not a look anybody would
	// choose -- see the doc's measured numbers. The host enforces the same
	// rule again (EffectsPushData_t drops Adaptive Gamma when Adaptive
	// Brightness is on) so a hand-edited config with both cannot produce the
	// double correction either.
	static void SetAdaptiveBrightnessEnabled( bool bOn )
	{
		auto &r = Cfg().reshade;
		r.adaptive_brightness.enabled = bOn;
		if ( bOn )
		{
			r.adaptive_gamma.enabled = false;
			// THREE-WAY, 2026-09-14: Adaptive Brightness V2 joins the same
			// exclusion (see this file's header note on the row itself for
			// why -- same mid-tones, same target, same statistics).
			r.adaptive_brightness_v2.enabled = false;
		}
		PushAllToRenderer();
		QueueSave();
	}

	static void SetAdaptiveGammaEnabled( bool bOn )
	{
		auto &r = Cfg().reshade;
		r.adaptive_gamma.enabled = bOn;
		if ( bOn )
		{
			r.adaptive_brightness.enabled = false;
			r.adaptive_brightness_v2.enabled = false;   // three-way, 2026-09-14
		}
		PushAllToRenderer();
		QueueSave();
	}

	// ADAPTIVE BRIGHTNESS V2 (NEW 2026-09-14) joins the SAME three-way
	// exclusion as the two setters above: it aims the same mid-tones at the
	// same target from the same pre-effect statistics (its own content-only
	// anchor is still a statistic of the SAME graded frame), so running it
	// alongside either of the older two would correct the picture twice.
	// The user's decision was explicit that the older two are UNCHANGED and
	// this is a THIRD, additive choice -- not a replacement -- so the
	// exclusion widens to three rather than the older two being retired.
	static void SetAdaptiveV2Enabled( bool bOn )
	{
		auto &r = Cfg().reshade;
		r.adaptive_brightness_v2.enabled = bOn;
		if ( bOn )
		{
			r.adaptive_brightness.enabled = false;
			r.adaptive_gamma.enabled = false;
		}
		PushAllToRenderer();
		QueueSave();
	}

	// Adaptive Brightness's mode: a Param, not the row's own value (request
	// #17, 2026-09-07) -- the row itself is a plain on/off Switch again, and
	// this two-way choice lives in the Inspector's params column with the
	// other six knobs. `enabled` and `mode` are independent config fields
	// (ConfigSchema.h), so this only ever writes `mode`; the Switch's own
	// SetEffectEnabled() owns `enabled`.
	enum AbModeChoice : int { kAbWholeImage = 0, kAbDynamic = 1 };
	static const ui::Option kAbModeOptions[] = {
		{ kAbWholeImage, "Whole image" },
		{ kAbDynamic,    "Dynamic" },
	};
	static int GetAbMode()
	{
		return Cfg().reshade.adaptive_brightness.mode == "dynamic" ? kAbDynamic : kAbWholeImage;
	}
	static void SetAbMode( int n )
	{
		Cfg().reshade.adaptive_brightness.mode = ( n == kAbDynamic ) ? "dynamic" : "whole_image";
		PushAllToRenderer();
		QueueSave();
	}

	void PanelShaders_RegisterArea( ui::Registry &reg )
	{
		ui::Area &a = reg.Add( "image.shaders", "Shaders", ui::Section::Display );
		a.Picture( ui::PictureKind::LiveCompare, true );
		a.Keywords( "shader effect vibrancy color boost colour vibrance saturation sharpen antialiasing adaptive brightness gamma contrast "
		            "exposure shadow control lift darkness bloom glow local tone" );
		static const auto EffectsOn = []{
			const auto &r = Cfg().reshade;
			return ( r.saturation.enabled ? 1 : 0 )
			     + ( r.vibrancy.enabled ? 1 : 0 )
			     + ( r.color_boost.enabled ? 1 : 0 )
			     + ( r.sharpener.enabled ? 1 : 0 )
			     + ( r.pre_sharpen.enabled ? 1 : 0 )
			     + ( r.bloom.enabled ? 1 : 0 )
			     + ( r.adaptive_brightness.enabled ? 1 : 0 )
			     + ( r.adaptive_gamma.enabled ? 1 : 0 )
			     + ( r.adaptive_brightness_v2.enabled ? 1 : 0 )
			     + ( r.shadow_lift.enabled ? 1 : 0 );
		};
		a.Summary( []{
			const int n = EffectsOn();
			if ( !Cfg().reshade.enabled )
				return std::string( "All effects are off, your choice is kept" );
			if ( n == 0 )
				return std::string( "10 effects, all off" );
			std::string s = std::to_string( n ) + " of 10 effects on";
			if ( const float flUs = vulkan_effects_gpu_us(); flUs >= 0.0f )
			{
				char sz[ 32 ];
				std::snprintf( sz, sizeof( sz ), ", adds %.1f ms", flUs / 1000.0f );
				s += sz;
			}
			return s;
		} );
		a.MainSwitch( "image.shaders.enabled" );
		// Lit while an effect works, not while the switch alone is on.
		HeldOffByUltra( a, "image.shaders.held_off", []{ return Cfg().reshade.enabled && ( EffectsOn() > 0 || !g_reshade_effect.empty() ); } );
		a.Columns( 2 );
		a.MainGreysRows();
		a.Tag( []{ const int n = Cfg().reshade.enabled && !config::UltraLowLatency() ? EffectsOn() : 0; return n ? std::to_string( n ) + " on" : std::string(); } );
		a.Card( "Preview", { "image.shaders.preview_split" } );
		a.Card( "Colour", { "image.shaders.saturation", "image.shaders.vibrancy", "image.shaders.color_boost" } ).CountsOn();
		a.Card( "Sharpening", { "image.shaders.presharpen", "image.shaders.sharpener" } ).CountsOn();
		a.Card( "Brightness", { "image.shaders.bloom", "image.shaders.shadow_lift", "image.shaders.adaptive_brightness",
		                        "image.shaders.adaptive_gamma", "image.shaders.adaptive_brightness_v2" }, 1 ).CountsOn();
		a.SeenInGame();

		// PREVIEW (SPLIT SCREEN) -- NEW 2026-09-14, the user's own testing
		// aid: "Create a feature for the shaders itself, that's called
		// something like preview mode. It should only apply the shader to
		// the right half of the screen ... so you can judge what an effect
		// you can actually achieve." Deliberately the FIRST row in the
		// area, above the "Effects" band -- it is not itself one of the
		// ten effects the Summary/GroupCounts count, it applies to
		// whichever of them are already on. An empty Group() first: without
		// it this row's own m_nGroup (0, the "no Group() call yet" default)
		// would coincide with the first effect GroupCount band pushed right
		// below, which would draw that header above this row and count it
		// as an extra switch in that band's on/total badge.
		a.Group( "" );
		a.Switch( "image.shaders.enabled", "Shaders",
			ui::AnyBind::Of<bool>(
				[]{ return Cfg().reshade.enabled; },
				[]( bool b ) { SetEffectEnabled( &Cfg().reshade.enabled, b ); } ) )
			.Key( "reshade.enabled" )
			.Help( "Turns all effects on this page on or off together, and a ReShade effect file of "
			       "your own too. Which ones are on, and how strong they are, is kept." )
			.Default( true )
			.Keywords( "shader effect reshade all off on main switch" );
		a.Switch( "image.shaders.preview_split", "Preview (split screen)",
			ui::AnyBind::Of<bool>(
				[]{ return Cfg().reshade.preview_split; },
				[]( bool b ) { SetEffectEnabled( &Cfg().reshade.preview_split, b ); } ) )
			.Key( "reshade.preview_split" )
			.Picture( ui::PictureKind::SplitPreview )
			.Brief( "Compare on the real game" )
			.Short( "The untouched game on the left half, all effects on the right. Only the display "
			        "is split, the work stays the same. Your own ReShade file is not split." )
			.Help( "Shows the untouched game on the left half and every effect below on the "
			       "right half, so you can judge what an effect really does. The whole frame is "
			       "still processed, only what is displayed differs. A user ReShade .fx file is "
			       "not included in the split." )
			.Default( false )
			.Keywords( "preview split half compare before after side by side" );

		// GroupCount, not Group: SPEC §2.5 lets a band carry a `n / m` count
		// for a switch set, and the shell computes it from the band's own
		// switch rows. Independent binaries are separate rows -- they are
		// NOT a Bank, because they can be turned on for unrelated reasons
		// (SPEC §3.12's governing rule).
		// Three effect bands (2026-11-08, "a page full of effect settings is
		// really bad to actually look at"), each with its own n / m count.
		a.GroupCount( "Colour" );

		// Renamed from "Vibrancy" 2026-09-08 (see this file's Vibrancy switch
		// just below, and superdoc/features/shader-effects.md's "Saturation
		// / Vibrancy split"): the user pointed out this effect behaves like
		// an iPhone "Saturation" slider -- a flat multiplier, the same
		// relative boost for every pixel no matter how saturated it already
		// is -- not that app's "Vibrancy". The id, config key and maths are
		// otherwise unchanged.
		a.Switch( "image.shaders.saturation", "Saturation",
			ui::AnyBind::Of<bool>(
				[]{ return Cfg().reshade.saturation.enabled; },
				[]( bool b ) { SetEffectEnabled( &Cfg().reshade.saturation.enabled, b ); } ) )
			.Key( "reshade.saturation.enabled" )
			.Brief( "All colours" )
			.Short( "Makes dull colours more vivid and leaves vivid ones alone." )
			.Help( "Makes dull colours more vivid, while leaving already-vivid colours alone." )
			.Default( false )
			.Keywords( "saturation vibrancy colour vividness" )
			.DisabledUnless( EffectsUsable, kSdrOnly )
			.Param( "strength", "Saturation",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.saturation.strength; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.saturation.strength, f ); } ) )
				.OnRow()
				.Key( "reshade.saturation.strength" )
				.Help( "Colour intensity. 1 is unchanged, 0 is black and white, 3 is maximum boost." )
				.Range( 0.0f, 3.0f )
				.Step( 0.05f )   // 61 positions; 1.00, the default, is the neutral notch
				.Default( 1.0f )
			.Param( "protect_skin", "Protect skin tones",
				ui::AnyBind::Of<bool>(
					[]{ return Cfg().reshade.saturation.protect_skin_tones; },
					[]( bool b ) { SetEffectEnabled( &Cfg().reshade.saturation.protect_skin_tones, b ); } ) )
				.Key( "reshade.saturation.protect_skin_tones" )
				.Short( "Keeps faces from turning orange." )
				.Help( "Keeps the saturation boost off skin tones, so faces don't turn orange." )
				.Default( true );

		// NEW 2026-09-08: the effect the user actually meant by "Vibrancy"
		// -- boosts a pixel's saturation IN PROPORTION to how saturated it
		// already is, so punchy colours get punchier and near-neutral
		// colours are left close to alone. Placed directly after Saturation
		// so the two read together. `Why no "protect skin tones" here:`
		// skin tones sit at a moderate, not extreme, saturation, so this
		// effect already gives them a moderate rather than maximal boost --
		// the shape Saturation's protect-skin toggle exists to force onto a
		// FLAT multiplier is closer to this effect's default behaviour.
		a.Switch( "image.shaders.vibrancy", "Vibrancy",
			ui::AnyBind::Of<bool>(
				[]{ return Cfg().reshade.vibrancy.enabled; },
				[]( bool b ) { SetEffectEnabled( &Cfg().reshade.vibrancy.enabled, b ); } ) )
			.Key( "reshade.vibrancy.enabled" )
			.Brief( "Pale colours gain most" )
			.Short( "Makes strong colours even stronger, greys stay grey." )
			.Help( "Makes already-punchy colours even punchier, while leaving dull, near-grey "
			       "colours close to alone." )
			.Default( false )
			.Keywords( "vibrancy saturation colour punch pop" )
			.DisabledUnless( EffectsUsable, kSdrOnly )
			.Param( "strength", "Strength",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.vibrancy.strength; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.vibrancy.strength, f ); } ) )
				.OnRow()
				.Key( "reshade.vibrancy.strength" )
				.Help( "How much punchier the already-punchy colours get. 0 is unchanged." )
				.Range( 0.0f, 5.0f )
				.Step( 0.05f )   // 101 positions; 0.00, the default, is neutral
				.Default( 0.0f );

		// NEW 2026-10-29: the opposite direction to Vibrancy, directly
		// after it so the two read together. Muted colours are boosted
		// greatly, colours already near their strongest are left alone, so
		// nothing blows out. One param, no skin-tone toggle (YAGNI).
		a.Switch( "image.shaders.color_boost", "Color Boost",
			ui::AnyBind::Of<bool>(
				[]{ return Cfg().reshade.color_boost.enabled; },
				[]( bool b ) { SetEffectEnabled( &Cfg().reshade.color_boost.enabled, b ); } ) )
			.Key( "reshade.color_boost.enabled" )
			.Brief( "More colour, nothing clips" )
			.Short( "Lifts washed-out colours the most and leaves strong ones alone, so nothing blows "
			        "out." )
			.Help( "Makes colours more vibrant: dull, washed-out colours are boosted the most, "
			       "while colours that are already strong are left alone, so nothing blows out." )
			.Default( false )
			.Keywords( "color boost colour vibrance vibrant saturation muted washed out" )
			.DisabledUnless( EffectsUsable, kSdrOnly )
			.Param( "strength", "Strength",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.color_boost.strength; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.color_boost.strength, f ); } ) )
				.OnRow()
				.Key( "reshade.color_boost.strength" )
				.Help( "How strongly dull colours are boosted. 0 is unchanged." )
				.Range( 0.0f, 3.0f )
				.Step( 0.05f )
				.Default( 0.5f );

		a.GroupCount( "Post-processing" );

		// SHARPENER -- NEW 2026-12-24, this project's own sharpener (the user:
		// "It should handle anti-aliasing, while increasing sharpness and
		// adding detail"). Strength alone is enough to use it; the other four
		// each answer one separate complaint (jags, flat surfaces, halos,
		// grain). See superdoc/features/shader-effects-sharpener.md.
		using SharpenerDefaults = config::ReshadeSharpenerSettings;
		a.Switch( "image.shaders.sharpener", "Sharpener",
			ui::AnyBind::Of<bool>(
				[]{ return Cfg().reshade.sharpener.enabled; },
				[]( bool b ) { SetSharpenerEnabled( b ); } ) )
			.Key( "reshade.sharpener.enabled" )
			.Brief( "Crisp, without jaggies" )
			.Short( "Smooths jagged edges, then sharpens and brings out detail. Works with any "
			        "Filter. Turn FSR's or NIS's Sharpness down to 0 % while you use it, or the "
			        "picture is sharpened twice. Turns Pre-Sharpen off." )
			.Help( "Smooths jagged edges, then sharpens the picture and brings out surface detail. "
			       "Works with any Filter. FSR and NIS add sharpening of their own: turn their "
			       "Sharpness down to 0 % while you use this, or the picture is sharpened twice. "
			       "Turning this on turns Pre-Sharpen off." )
			.Default( SharpenerDefaults{}.enabled )
			// FSR's and NIS's own sharpening runs on top, even at native size
			// (UpscaleFilterGate.h): say so on the row, not only in the help.
			.StatusWhen( []() -> std::string {
				if ( !Cfg().reshade.sharpener.enabled || !EffectsUsable() )
					return {};
				const GamescopeUpscaleFilter eFilter = UpscaleFilterInForce( g_wantedUpscaleFilter, config::UltraLowLatency() );
				if ( eFilter == GamescopeUpscaleFilter::FSR )
					return "FSR sharpens too";
				if ( eFilter == GamescopeUpscaleFilter::NIS )
					return "NIS sharpens too";
				return {};
			} )
			.Keywords( "sharpener sharpen sharpness anti aliasing antialiasing aa jagged edges stairs "
			           "smooth detail texture clarity crisp halo noise grain" )
			.DisabledUnless( EffectsUsable, kSdrOnly )
			.Param( "strength", "Strength",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.sharpener.strength; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.sharpener.strength, f ); } ) )
				.OnRow()
				.Key( "reshade.sharpener.strength" )
				.Help( "How strong the sharpening is. 0 leaves only the anti-aliasing." )
				.Range( 0.0f, 1.0f )
				.Step( 0.05f )
				.Default( SharpenerDefaults{}.strength )
			.Param( "antialiasing", "Anti-aliasing",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.sharpener.antialiasing; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.sharpener.antialiasing, f ); } ) )
				.Key( "reshade.sharpener.antialiasing" )
				.Help( "How much jagged edges are smoothed. Lower it if a game with pixel art or "
				       "hard-edged text looks too soft. 0 turns it off." )
				.Range( 0.0f, 1.0f )
				.Step( 0.05f )
				.Default( SharpenerDefaults{}.antialiasing )
			.Param( "detail", "Detail",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.sharpener.detail; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.sharpener.detail, f ); } ) )
				.Key( "reshade.sharpener.detail" )
				.Help( "Brings out fine surface structure such as fabric, stone and leaves. "
				       "0 sharpens outlines only. Needs some Strength." )
				.Range( 0.0f, 1.0f )
				.Step( 0.05f )
				.Default( SharpenerDefaults{}.detail )
			.Param( "halo_protection", "Halo protection",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.sharpener.halo_protection; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.sharpener.halo_protection, f ); } ) )
				.Key( "reshade.sharpener.halo_protection" )
				.Help( "Stops bright or dark rims around outlines. Lower it for a harder, more "
				       "etched look." )
				.Range( 0.0f, 1.0f )
				.Step( 0.05f )
				.Default( SharpenerDefaults{}.halo_protection )
			.Param( "noise_protection", "Noise protection",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.sharpener.noise_protection; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.sharpener.noise_protection, f ); } ) )
				.Key( "reshade.sharpener.noise_protection" )
				.Help( "Keeps film grain and noise from being sharpened. Raise it for grainy "
				       "games, lower it if faint surface detail is missing." )
				.Range( 0.0f, 1.0f )
				.Step( 0.05f )
				.Default( SharpenerDefaults{}.noise_protection );

		a.Switch( "image.shaders.presharpen", "Pre-Sharpen",
			ui::AnyBind::Of<bool>(
				[]{ return Cfg().reshade.pre_sharpen.enabled; },
				[]( bool b ) { SetPreSharpenEnabled( b ); } ) )
			.Key( "reshade.pre_sharpen.enabled" )
			.Brief( "Before the picture is resized" )
			.Short( "Sharpens the picture before it is resized. Works with any Filter." )
			.Help( "Sharpens the picture before it's resized, so it works with any Filter -- unlike "
			       "the Upscaling area's Sharpness, which only works with FSR or NIS. Turning this "
			       "on turns Sharpener off." )
			.Default( false )
			.Keywords( "presharpen sharpen pre upscale clarity" )
			.DisabledUnless( EffectsUsable, kSdrOnly )
			.Param( "strength", "Strength",
				ui::AnyBind::Of<float>(
					// ConfigSchema.h makes this an optional<float> with a 0.5
					// default; EnsureConfigLoaded() already guarantees it is
					// engaged, and this guards anyway rather than dereferencing
					// an empty optional if that ever drifts.
					[]{
						auto &s = Cfg().reshade.pre_sharpen;
						if ( !s.strength.has_value() ) s.strength = 0.5f;
						return *s.strength;
					},
					[]( float f ) {
						auto &s = Cfg().reshade.pre_sharpen;
						s.strength = f;
						PushAllToRenderer();
						QueueSave();
					} ) )
				.OnRow()
				.Key( "reshade.pre_sharpen.strength" )
				.Help( "How strong the sharpening is." )
				.Range( 0.0f, 2.0f )
				.Step( 0.05f )   // 41 positions
				.Default( 0.5f );

		// BLOOM -- NEW 2026-09-08. The user's request, verbatim: "Add a
		// bloom shader for more casual games." A glow around bright areas,
		// aimed at looking good rather than at competitive clarity -- so it
		// is off by default and its help text says what it is for.
		//
		// `Where it sits in this band, and why:` immediately after
		// Pre-Sharpen, because those two are the only SPATIAL effects here
		// (the only ones that read a pixel's neighbours), and because the
		// pipeline runs Pre-Sharpen and then Bloom -- so the pair reads in
		// pipeline order in the panel too. Everything above it is a
		// per-pixel colour operation and everything below it is tone.
		//
		// THREE PARAMS, and no more. Threshold, Intensity and Radius are
		// the three questions a bloom actually has ("what glows", "how
		// much", "how far"); the two obvious candidates for a fourth were
		// weighed and rejected. A KNEE / falloff shape was rejected because
		// the bright pass has no separate knee to expose -- the
		// contribution is already a smooth function of how far above the
		// threshold a pixel is (effects_curve.h's bloom_weight), and the
		// only thing a control there could do is make it harder, which is
		// the setting that shimmers. A SEPARATE COLOUR/TINT was rejected
		// because the glow is built from grade()'s own output, so it
		// already carries the picture's colour -- a tint would be a second,
		// contradicting answer to a question Saturation and Vibrancy above
		// already own.
		using BloomDefaults = config::ReshadeBloomSettings;
		a.Switch( "image.shaders.bloom", "Bloom",
			ui::AnyBind::Of<bool>(
				[]{ return Cfg().reshade.bloom.enabled; },
				[]( bool b ) { SetEffectEnabled( &Cfg().reshade.bloom.enabled, b ); } ) )
			.Key( "reshade.bloom.enabled" )
			.Brief( "Bright spots glow" )
			.Short( "A soft glow around bright things, like a camera. For atmosphere, not for clear "
			        "sight." )
			.Help( "Adds a soft glow around bright things, the way a camera does -- a look for "
			       "atmospheric games rather than for competitive clarity. Off by default." )
			.Default( BloomDefaults{}.enabled )
			.Keywords( "bloom glow light halo haze soft dreamy cinematic" )
			.DisabledUnless( EffectsUsable, kSdrOnly )
			.Param( "threshold", "Threshold",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.bloom.threshold; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.bloom.threshold, f ); } ) )
				.Key( "reshade.bloom.threshold" )
				.Short( "How bright something must be to glow. Lower makes more of the picture hazy." )
				.Help( "How bright something has to be before it glows, and how quickly it "
				       "picks up once it is. Higher means only the brightest lights glow; "
				       "lower makes more of the picture hazy." )
				.Range( 0.0f, 1.0f )
				.Step( 0.05f )   // 21 positions; 0.75, the default, is on the grid
				.Default( BloomDefaults{}.threshold )
			.Param( "intensity", "Intensity",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.bloom.intensity; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.bloom.intensity, f ); } ) )
				.OnRow()
				.Key( "reshade.bloom.intensity" )
				.Short( "How strong the glow is. Bright areas never turn plain white." )
				.Help( "How strong the glow is. The glow is blended so it can never blow a "
				       "bright area out to pure white, however high this goes." )
				.Range( 0.0f, 2.0f )
				.Step( 0.05f )   // 41 positions, the same grid Pre-Sharpen's Strength uses
				.Default( BloomDefaults{}.intensity )
			.Param( "radius", "Radius",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.bloom.radius; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.bloom.radius, f ); } ) )
				.Key( "reshade.bloom.radius" )
				.Short( "0 is a tight rim of light, 1 a wide soft haze." )
				.Help( "How far the glow spreads out from a bright area -- a tight halo at 0, a "
				       "wide soft haze at 1." )
				.Range( 0.0f, 1.0f )
				.Step( 0.05f )   // 21 positions
				.Default( BloomDefaults{}.radius );

		// Request #3 (2026-09-04): "a darkness booster for dark games" --
		// titled "Shadow Control" (renamed from "Shadow lift" 2026-09-05);
		// the entry id and every config key deliberately keep the
		// shadow_lift spelling so existing configs and saved palette
		// entries keep working. It lifts shadows (brightens dark areas so
		// detail becomes visible) while leaving highlights alone. One param,
		// well under the six budget -- see this section's header comment.
		// Neutral (0.0, identity) is the default, so an existing config is
		// unaffected.
		a.GroupCount( "Brightness control" );
		a.Switch( "image.shaders.shadow_lift", "Shadow Control",
			ui::AnyBind::Of<bool>(
				[]{ return Cfg().reshade.shadow_lift.enabled; },
				[]( bool b ) { SetEffectEnabled( &Cfg().reshade.shadow_lift.enabled, b ); } ) )
			.Key( "reshade.shadow_lift.enabled" )
			.Brief( "Brighter shadows" )
			.Short( "Brightens dark areas so you see more in them. Bright areas stay as they are." )
			.Help( "Brightens dark areas so detail in dark games is easier to see, while leaving "
			       "bright areas alone." )
			.Default( false )
			.Keywords( "shadow control lift dark brightness gamma boost darkness" )
			.DisabledUnless( EffectsUsable, kSdrOnly )
			.Param( "strength", "Strength",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.shadow_lift.strength; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.shadow_lift.strength, f ); } ) )
				.OnRow()
				.Key( "reshade.shadow_lift.strength" )
				.Help( "How much darker areas are brightened." )
				.Range( 0.0f, 1.0f )
				.Step( 0.05f )   // 21 positions
				.Default( 0.0f );

		// NINE PARAMS of kParamBudget's 10 (see this section's header
		// comment for the raises and why each one happened; the ninth,
		// "Leave dark scenes alone", folded in here 2026-09-16 once V2's
		// 8 -> 10 raise freed the slot it had been denied).
		// Back in the Brightness control GroupCount band as a plain Switch (request
		// #17, 2026-09-07): the mode is now the row's first Param instead of
		// the row's own value, so it shows in the Inspector's params column
		// like the other eight.
		//
		// The .Default()s below read the compiled-in ConfigSchema.h values
		// (as PanelCursor.cpp's rows do) rather than repeating literals:
		// the two drifted once (panel said 1.5s/2.5s/0.8/1.6, schema said
		// 1.0s/1.0s/0.5/2.0) and a "reset to default" then landed on a
		// value no fresh install ever had.
		using AbDefaults = config::ReshadeAdaptiveBrightnessSettings;
		a.Switch( "image.shaders.adaptive_brightness", "Adaptive Brightness",
			ui::AnyBind::Of<bool>(
				[]{ return Cfg().reshade.adaptive_brightness.enabled; },
				[]( bool b ) { SetAdaptiveBrightnessEnabled( b ); } ) )
			.Key( "reshade.adaptive_brightness.enabled" )
			.Brief( "Holds an even brightness" )
			.Short( "Adjusts the brightness as you play, like your eyes do. Turns Adaptive Gamma and "
			        "Adaptive Brightness V2 off." )
			.Help( "Adjusts the picture as you play, like your eyes adjusting. See the Mode param "
			       "for Whole image vs. Dynamic. Turning this on turns Adaptive Gamma off -- they "
			       "aim the same mid-tones at the same target." )
			.Default( AbDefaults{}.enabled )
			.Keywords( "adaptive brightness eye adaptation exposure auto dynamic contrast gamma "
			           "whole image tone mapping" )
			.DisabledUnless( EffectsUsable, kSdrOnly )
			// The Inspector's before/after strip (2026-09-07 request):
			// a frame captured from the game the moment the page appears,
			// split down the middle -- untouched on the left, this effect
			// applied on the right -- re-graded on the CPU as the params
			// below are dragged. See src/Overlay/EffectPreview.cpp.
			// Declared, not drawn: Registry.h's PictureKind names it and
			// Shell.cpp decides where and how big it goes.
			.Param( "mode", "Mode",
				ui::AnyBind::Of<int>( GetAbMode, SetAbMode ),
				kAbModeOptions, std::size( kAbModeOptions ) )
				.Key( "reshade.adaptive_brightness.mode" )
				.Short( "Whole image: one brightness for everything. Dynamic: lifts dark scenes and tames "
				        "bright ones, for very dark or bright maps." )
				.Help( "Whole image: one brightness gain from the average. Dynamic: lifts dark "
				       "scenes, tames bright ones and rolls off the highlights so nothing blows "
				       "out -- for maps that are much darker or brighter than the rest." )
				.Default( (int)( AbDefaults{}.mode == "dynamic" ? kAbDynamic : kAbWholeImage ) )
			.Param( "strength", "Strength",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_brightness.strength; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_brightness.strength, f ); } ) )
				.OnRow()
				.Key( "reshade.adaptive_brightness.strength" )
				.Short( "From untouched to fully adjusted." )
				.Help( "How strong the effect is: blends between the untouched picture and the "
				       "fully adjusted one." )
				.Range( 0.0f, 1.0f )
				.Step( 0.05f )   // 21 positions
				.Default( AbDefaults{}.strength )
			.Param( "target", "Target brightness",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_brightness.target_luminance; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_brightness.target_luminance, f ); } ) )
				.Key( "reshade.adaptive_brightness.target_luminance" )
				.Short( "The brightness the picture settles at." )
				.Help( "Where the picture settles once adjusted -- Whole image aims its average "
				       "here, Dynamic aims its mid-tones here." )
				.Range( 0.1f, 0.9f )
				.Step( 0.05f )   // 17 positions; both ends sit on the grid
				.Default( AbDefaults{}.target_luminance )
			.Param( "up_speed", "Adapt to brighter",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_brightness.adapt_up_speed; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_brightness.adapt_up_speed, f ); } ) )
				.Key( "reshade.adaptive_brightness.adapt_up_speed" )
				.Short( "How long it takes after the scene gets brighter. You see it when the scene "
				        "changes." )
				.Help( "How long it takes to settle after the scene gets brighter (the picture "
				       "is dimmed). Shorter reacts faster; longer is calmer." )
				.Range( 0.1f, 5.0f )
				.Step( 0.1f )    // 50 positions, one per tenth of a second
				.Unit( "s" )
				.Default( AbDefaults{}.adapt_up_speed )
			.Param( "down_speed", "Adapt to darker",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_brightness.adapt_down_speed; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_brightness.adapt_down_speed, f ); } ) )
				.Key( "reshade.adaptive_brightness.adapt_down_speed" )
				.Short( "How long it takes after the scene gets darker. You see it when the scene "
				        "changes." )
				.Help( "How long it takes to settle after the scene gets darker (the picture is "
				       "lifted). Shorter reacts faster; longer is calmer." )
				.Range( 0.1f, 5.0f )
				.Step( 0.1f )    // 50 positions, as above
				.Unit( "s" )
				.Default( AbDefaults{}.adapt_down_speed )
			.Param( "min_gain", "Min gain",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_brightness.min_gain; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_brightness.min_gain, f ); } ) )
				.Key( "reshade.adaptive_brightness.min_gain" )
				.Short( "How dark it may make the picture. Only acts in bright scenes." )
				.Help( "How dark the adjustment may make the picture. In Dynamic, also how far "
				       "the deepest shadows may be pushed down." )
				.Range( 0.3f, 1.0f )   // widened from 0.5..1.0, 2026-09-07 request
				.Step( 0.05f )   // 15 positions; Shift+arrow still subdivides it
				.Default( AbDefaults{}.min_gain )
			.Param( "max_gain", "Max gain",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_brightness.max_gain; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_brightness.max_gain, f ); } ) )
				.Key( "reshade.adaptive_brightness.max_gain" )
				.Short( "How bright it may make the picture. 1.0 means it never brightens." )
				.Help( "How bright the adjustment may make the picture. In Dynamic it caps both "
				       "the gain and how far the mid-tones may be lifted on top of it, so 1.0 "
				       "really does mean \"do not brighten\"." )
				.Range( 1.0f, 4.0f )   // widened from 1.0..2.0, 2026-09-07 request
				.Step( 0.1f )    // 31 positions; a finer 0.05 step would be 61, too fine
				                 // over the wider span for a slider to feel graduated
				.Default( AbDefaults{}.max_gain )
			// Local adaptation (2026-09-07): the eighth param, and the one
			// that took the budget 7 -> 8 -- see this section's header.
			// Dynamic only, hence the "in Dynamic" wording; in Whole image
			// the host masks it to 0 (rendervulkan.cpp's EffectsPushData_t)
			// because that mode has no per-pixel curve to fit locally.
			.Param( "local_strength", "Local adaptation",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_brightness.local_strength; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_brightness.local_strength, f ); } ) )
				.Key( "reshade.adaptive_brightness.local_strength" )
				.Short( "In Dynamic: how much each part of the picture is adjusted by itself, for a dark "
				        "room with a bright window. 0 is one setting for all." )
				.Help( "In Dynamic, how much each part of the picture is adjusted for its own "
				       "brightness rather than the whole frame's -- so a dark room and a bright "
				       "window can both be readable at once. 0% is one setting for the whole "
				       "picture." )
				.Range( 0.0f, 1.0f )
				.Step( 0.05f )   // 21 positions, as Strength has -- and no
				                 // Unit, exactly as Strength has none: both
				                 // are 0..1 dry/wet mixes, and a "%" suffix
				                 // on a 0..1 range would read "0.50 %"
				.Default( AbDefaults{}.local_strength )
			// DARK FLOOR (2026-09-14, split from a single shared
			// reshade.dark_floor field into one per effect -- the user:
			// "Make the 'Leave dark scenes alone' part individual settings
			// for both Adaptive Gamma and Adaptive Brightness"; see
			// ConfigSchema.h's kCurrentSchemaVersion 4->5 comment for the
			// migration). This shipped that day as a STANDALONE row
			// (`image.shaders.adaptive_brightness_dark_floor`) purely
			// because this row was then at kParamBudget's ceiling of 8 with
			// nothing spare, so a ninth Param was unrepresentable -- while
			// Adaptive Gamma's identical control, having one slot free, was
			// a normal Param. That read on screen as a dimmed, full-width
			// slider sitting under this effect's switch like a peer effect,
			// which it never was. Adaptive Brightness V2 took kParamBudget
			// 8 -> 10 on 2026-09-14/15 for its own two darkening params, so
			// the constraint is gone and this is a ninth Param of ten here,
			// matching Adaptive Gamma exactly -- same label, help, range,
			// step and default. The gate stays: unlike the other params
			// this one does nothing at all while the effect is off, and it
			// said so before the move.
			.Param( "dark_floor", "Leave dark scenes alone",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_brightness.dark_floor; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_brightness.dark_floor, f ); } ) )
				.Key( "reshade.adaptive_brightness.dark_floor" )
				.Short( "Scenes darker than this stay dark instead of turning grey. 0 turns this off." )
				.Help( "Below this scene brightness the effect fades out, so a truly dark scene "
				       "stays dark instead of being lifted to grey. 0 turns this off." )
				.Range( 0.0f, 0.5f )
				.Step( 0.01f )
				.Default( AbDefaults{}.dark_floor )
				.Keywords( "dark floor black crush destroy binarise binarize near black" )
				.DisabledUnless( AdaptiveBrightnessEnabled, kNeedsAdaptiveBrightness );

		// ADAPTIVE GAMMA -- NEW 2026-09-08. The user's request, verbatim:
		// "Make something similar, but make it gamma based. Call it adaptive
		// gamma." The same measured statistics, and the whole operator is
		// ONE exponent fitted to land the smoothed median on Target: no
		// levels gain, no white point, no shoulder. See
		// src/shaders/effects_curve.h's ADAPTIVE GAMMA block for the
		// arithmetic and superdoc/features/shader-effects.md for the
		// measurements.
		//
		// EIGHT PARAMS as of 2026-09-14 -- Strength, Target brightness, Max
		// lift, Max darken, Adapt to brighter/darker (2026-09-09), Local
		// adaptation, and Leave dark scenes alone (2026-09-14, this row's
		// own copy of the dark-floor split) -- of Registry.cpp's
		// kParamBudget, which was 8 with zero headroom when they landed and
		// is 10 since Adaptive Brightness V2. Fewer MECHANISMS than Adaptive
		// Brightness even so: there is no gain to bound and no shadow cap,
		// so min_gain/max_gain/mode have no counterpart here -- the params
		// this row does have are Target's own bounds and its adaptation
		// controls, not a second exposure path.
		//
		// `Why Max lift and Max darken are params at all, rather than two
		// constants in the header:` Target reaches the picture ONLY through
		// the exponent, so whatever clamps the exponent decides where Target
		// stops doing anything -- and 2026-09-08 cost a whole session to the
		// discovery that a clamped slider looks exactly like a working one.
		// Every limit that can stop this effect is therefore a control the
		// user can see and move, and the Diagnostics row below names which
		// one is binding right now. Placed immediately after Adaptive
		// Brightness because the two are alternatives to each other.
		using AgDefaults = config::ReshadeAdaptiveGammaSettings;
		a.Switch( "image.shaders.adaptive_gamma", "Adaptive Gamma",
			ui::AnyBind::Of<bool>(
				[]{ return Cfg().reshade.adaptive_gamma.enabled; },
				[]( bool b ) { SetAdaptiveGammaEnabled( b ); } ) )
			.Key( "reshade.adaptive_gamma.enabled" )
			.Brief( "Same goal, nothing clips" )
			.Short( "Bends the mid-tones towards a target as you play. Black and white stay put, so "
			        "nothing blows out. Turns the two Adaptive Brightness effects off." )
			.Help( "Adjusts the picture's contrast as you play by bending the mid-tones toward a "
			       "target, leaving black and white exactly where they are -- so nothing can blow "
			       "out. Turning this on turns Adaptive Brightness off." )
			.Default( AgDefaults{}.enabled )
			.Keywords( "adaptive gamma contrast curve exposure auto tone midtones dark bright" )
			.DisabledUnless( EffectsUsable, kSdrOnly )
			// The same before/after strip Adaptive Brightness declares, and
			// deliberately the same PictureKind: the two effects are
			// mutually exclusive, so only one of them can ever be the one
			// being previewed, and EffectPreview.cpp picks whichever is on.
			.Param( "strength", "Strength",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_gamma.strength; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_gamma.strength, f ); } ) )
				.OnRow()
				.Key( "reshade.adaptive_gamma.strength" )
				.Short( "From untouched to fully adjusted." )
				.Help( "How strong the effect is: blends between the untouched picture and the "
				       "fully adjusted one." )
				.Range( 0.0f, 1.0f )
				.Step( 0.05f )   // 21 positions, as Adaptive Brightness's Strength has
				.Default( AgDefaults{}.strength )
			.Param( "target", "Target brightness",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_gamma.target_luminance; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_gamma.target_luminance, f ); } ) )
				.Key( "reshade.adaptive_gamma.target_luminance" )
				.Short( "Where the middle tones settle. Black and white stay put." )
				.Help( "Where the picture's mid-tones settle. Higher lifts the whole middle of the "
				       "picture; black and white stay where they are either way." )
				.Range( 0.1f, 0.9f )
				.Step( 0.05f )   // 17 positions; both ends sit on the grid
				.Default( AgDefaults{}.target_luminance )
			.Param( "max_lift", "Max lift",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_gamma.max_lift; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_gamma.max_lift, f ); } ) )
				.Key( "reshade.adaptive_gamma.max_lift" )
				.Short( "How far a dark scene may be brightened. 1.0 means not at all." )
				.Help( "How far the mid-tones may be brightened on a dark scene. 1.0 means \"do not "
				       "brighten\". Raise it if the Diagnostics line says Max lift is what's "
				       "stopping Target brightness." )
				.Range( 1.0f, 4.0f )
				.Step( 0.1f )    // 31 positions, as Adaptive Brightness's Max gain has
				.Default( AgDefaults{}.max_lift )
			.Param( "max_darken", "Max darken",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_gamma.max_darken; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_gamma.max_darken, f ); } ) )
				.Key( "reshade.adaptive_gamma.max_darken" )
				.Short( "How far a bright scene may be darkened. 1.0 means not at all. Above 1.5 deep "
				        "shadows go black. Only acts in bright scenes." )
				.Help( "How far the mid-tones may be darkened on a bright scene. 1.0 means \"do not "
				       "darken\". Above about 1.5 the deepest shadows start to go black." )
				.Range( 1.0f, 4.0f )
				.Step( 0.1f )    // 31 positions, the same grid as Max lift
				.Default( AgDefaults{}.max_darken )
			// ADAPTATION SPEED, this row's own pair -- 2026-09-09, the user:
			// "For adaptive gamma, there should also be some value, to
			// adjust the speed of it". Until now the measure pass's EMA was
			// driven unconditionally by Adaptive Brightness's two speeds,
			// i.e. by sliders that are not even reachable while this effect
			// is the one running (the two are mutually exclusive). TWO, not
			// the one "some value" literally asks for, because this row
			// already pairs its directions everywhere else (Max lift / Max
			// darken) and because "react quickly when the scene brightens,
			// ease slowly into darkness" is a setting one number cannot
			// express -- exactly the argument that kept Adaptive
			// Brightness's own pair intact when the budget was tight. Same
			// range, step, unit and defaults as that row's, so switching
			// between the two effects does not change how fast the picture
			// follows the scene. That took this row to 7 params of
			// kParamBudget's 8 at the time; the budget was NOT raised. (An
			// eighth, this row's own "Leave dark scenes alone" copy of the
			// 2026-09-14 dark-floor split, fills the last slot below.)
			.Param( "up_speed", "Adapt to brighter",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_gamma.adapt_up_speed; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_gamma.adapt_up_speed, f ); } ) )
				.Key( "reshade.adaptive_gamma.adapt_up_speed" )
				.Short( "How long it takes after the scene gets brighter. You see it when the scene "
				        "changes." )
				.Help( "How long it takes to settle after the scene gets brighter (the mid-tones "
				       "are darkened). Shorter reacts faster; longer is calmer." )
				.Range( 0.1f, 5.0f )
				.Step( 0.1f )    // 50 positions, one per tenth of a second
				.Unit( "s" )
				.Default( AgDefaults{}.adapt_up_speed )
			.Param( "down_speed", "Adapt to darker",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_gamma.adapt_down_speed; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_gamma.adapt_down_speed, f ); } ) )
				.Key( "reshade.adaptive_gamma.adapt_down_speed" )
				.Short( "How long it takes after the scene gets darker. You see it when the scene "
				        "changes." )
				.Help( "How long it takes to settle after the scene gets darker (the mid-tones are "
				       "lifted). Shorter reacts faster; longer is calmer." )
				.Range( 0.1f, 5.0f )
				.Step( 0.1f )    // 50 positions, as above
				.Unit( "s" )
				.Default( AgDefaults{}.adapt_down_speed )
			.Param( "local_strength", "Local adaptation",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_gamma.local_strength; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_gamma.local_strength, f ); } ) )
				.Key( "reshade.adaptive_gamma.local_strength" )
				.Short( "How much each part of the picture is adjusted by itself. No effect if the "
				        "picture is evenly lit." )
				.Help( "How much each part of the picture is adjusted for its own brightness rather "
				       "than the whole frame's, so a dark room and a bright window can both be "
				       "readable. Does nothing on a picture that is evenly lit." )
				.Range( 0.0f, 1.0f )
				.Step( 0.05f )   // 21 positions, as Adaptive Brightness's own has
				.Default( AgDefaults{}.local_strength )
			// DARK FLOOR -- this row's own EIGHTH param, and the reason the
			// header comment above says "zero headroom" (2026-09-14). Split
			// the SAME day from a single shared reshade.dark_floor field
			// into one copy per effect (the user's follow-up request:
			// "Make the 'Leave dark scenes alone' part individual settings
			// for both Adaptive Gamma and Adaptive Brightness") -- unlike
			// Adaptive Brightness's copy just below in this file, THIS one
			// fits as a normal Param because this row had a spare slot
			// (7 of 8) rather than none.
			.Param( "dark_floor", "Leave dark scenes alone",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_gamma.dark_floor; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_gamma.dark_floor, f ); } ) )
				.Key( "reshade.adaptive_gamma.dark_floor" )
				.Short( "Scenes darker than this stay dark instead of turning grey. 0 turns this off." )
				.Help( "Below this scene brightness the effect fades out, so a truly dark scene "
				       "stays dark instead of being lifted to grey. 0 turns this off." )
				.Range( 0.0f, 0.5f )
				.Step( 0.01f )
				.Default( AgDefaults{}.dark_floor )
				.Keywords( "dark floor black crush destroy binarise binarize near black" );

		// ADAPTIVE BRIGHTNESS V2 -- NEW 2026-09-14. A NEW, ADDITIVE effect --
		// the user's decision, verbatim: "Call it 'Adaptive brightness V2'
		// in the GUI. Implement it fully, so I can test it later. DO NOT
		// REMOVE THE ORIGINAL!" -- so Adaptive Brightness and Adaptive
		// Gamma above are UNCHANGED, and this is a THIRD choice, alongside
		// them, not a replacement. See superdoc/planning/adaptive-
		// brightness-v2-plan.md for the whole design and
		// src/shaders/effects_curve.h's own block for every formula.
		//
		// WHY IT EXISTS ALONGSIDE THE OTHER TWO. Every operator shipped so
		// far lifts with x^g, and x^g for g < 1 has an INFINITE slope at
		// black -- on a near-black scene (the user's own capture, 73.5% at
		// code 0..1) the exponent is driven to its floor and code 4 lands
		// on 90: structural binarisation, not a tuning error (plan section
		// 3.2). This effect's curve bends into a straight line of slope S
		// (the user's own Max lift) at black instead, so the LARGEST
		// amplification anywhere in the frame is S, by construction --
		// black can never be pushed past white the way it could before.
		//
		// TEN PARAMS (Shape, Target, Max lift, Lift, Adaptation, Adapt
		// speed, Detail, Clarity, Max darken, Darken), at kParamBudget's 10
		// -- zero headroom again. Clarity (Stage 3, plan section 4.9) used
		// to be the last of the seven left spare when Stage 1+2 shipped
		// 2026-09-14; Max darken/Darken (the SAME day, later) needed a
		// ninth and tenth, so Registry.cpp's kParamBudget went 8 -> 10 --
		// see that constant's own comment and shader-effects.md's row-
		// budget note for why raising it, not folding an existing param,
		// was the right call this time.
		using V2Defaults = config::ReshadeAdaptiveBrightnessV2Settings;
		enum V2ShapeChoice : int { kV2Toe = 0, kV2Knee = 1 };
		static const ui::Option kV2ShapeOptions[] = {
			{ kV2Toe,  "Toe" },
			{ kV2Knee, "Knee" },
		};
		enum V2ModeChoice : int { kV2Off = 0, kV2Scene = 1 };
		static const ui::Option kV2ModeOptions[] = {
			{ kV2Off,   "Off" },
			{ kV2Scene, "Scene" },
		};
		a.Switch( "image.shaders.adaptive_brightness_v2", "Adaptive Brightness V2",
			ui::AnyBind::Of<bool>(
				[]{ return Cfg().reshade.adaptive_brightness_v2.enabled; },
				[]( bool b ) { SetAdaptiveV2Enabled( b ); } ) )
			.Key( "reshade.adaptive_brightness_v2.enabled" )
			.Brief( "Lifts dark spots" )
			.Short( "Lifts dark scenes without turning them grey, even almost black ones. Turns "
			        "Adaptive Brightness and Adaptive Gamma off." )
			.Help( "A newer take on Adaptive Brightness: lifts dark scenes without ever turning "
			       "them into flat grey, even on a near-black map. Turning this on turns Adaptive "
			       "Brightness and Adaptive Gamma off -- all three aim the same mid-tones at the "
			       "same target." )
			.Default( V2Defaults{}.enabled )
			.Keywords( "adaptive brightness v2 shadow lift toe knee gamma dark scene contrast "
			           "binarise binarize black clarity see enemies pvp" )
			.DisabledUnless( EffectsUsable, kSdrOnly )
			.Param( "shape", "Shape",
				ui::AnyBind::Of<int>(
					[]{ return (int)( Cfg().reshade.adaptive_brightness_v2.shape == "knee" ? kV2Knee : kV2Toe ); },
					[]( int n ) {
						Cfg().reshade.adaptive_brightness_v2.shape = ( n == kV2Knee ) ? "knee" : "toe";
						PushAllToRenderer();
						QueueSave();
					} ),
				kV2ShapeOptions, std::size( kV2ShapeOptions ) )
				.Key( "reshade.adaptive_brightness_v2.shape" )
				.Short( "Toe presses bright parts together a little, nothing ever blows out. Knee leaves "
				        "them alone and takes it from the middle tones." )
				.Help( "Toe compresses highlights a little everywhere, so nothing ever clips. Knee "
				       "leaves highlights exactly alone and puts the trade in the mid-tones just "
				       "above the lifted shadows instead -- closer to a monitor's Shadow Boost." )
				.Default( (int)( V2Defaults{}.shape == "knee" ? kV2Knee : kV2Toe ) )
			.Param( "target", "Target brightness",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_brightness_v2.target_luminance; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_brightness_v2.target_luminance, f ); } ) )
				.Key( "reshade.adaptive_brightness_v2.target_luminance" )
				.Short( "The one brightness that never changes. Darker is lifted towards it, brighter is "
				        "darkened towards it once Darken is on. 0.5 already looks milky." )
				.Help( "The one brightness this effect leaves EXACTLY alone -- everything darker is "
				       "lifted toward it, everything brighter is darkened toward it once Darken is on "
				       "(2026-09-15). Where the CONTENT median is put on a dark scene (black itself is "
				       "excluded, so a mostly-void frame doesn't chase the void). Lower than the older "
				       "effects' default -- this reads the content, not the void, and 0.5 reads milky." )
				.Range( 0.1f, 0.9f )
				.Step( 0.05f )
				.Default( V2Defaults{}.target_luminance )
			.Param( "max_lift", "Max lift",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_brightness_v2.max_lift; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_brightness_v2.max_lift, f ); } ) )
				.Key( "reshade.adaptive_brightness_v2.max_lift" )
				.Short( "The most a dark spot may be brightened. 1.0 means not at all, 8.0 shows almost "
				        "everything but with grain on flat walls." )
				.Help( "The hardest any dark step may be amplified, anywhere in the frame. This is "
				       "the anti-binarisation guarantee: 1.0 means \"do not lift at all\"; 8.0 makes "
				       "a 3-code shape readable at the cost of visible dither on flat walls." )
				.Range( 1.0f, 8.0f )
				.Step( 0.5f )
				.Default( V2Defaults{}.max_lift )
			.Param( "lift", "Lift",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_brightness_v2.lift; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_brightness_v2.lift, f ); } ) )
				.OnRow()
				.Key( "reshade.adaptive_brightness_v2.lift" )
				.Short( "How much dark shapes are always brightened. This one helps against dark players "
				        "on a sunny map." )
				.Help( "The lift that is ALWAYS there, whatever Adaptation says: how much a dark "
				       "shape on a bright world is raised, on the darker side of Target brightness. "
				       "The control that fixes a dark player model turning almost invisible on a "
				       "sunny map. Everything darker than Target moves; Target itself never does." )
				.Range( 0.0f, 1.0f )
				.Step( 0.05f )
				.Default( V2Defaults{}.lift )
			.Param( "mode", "Adaptation",
				ui::AnyBind::Of<int>(
					[]{ return (int)( Cfg().reshade.adaptive_brightness_v2.mode == "off" ? kV2Off : kV2Scene ); },
					[]( int n ) {
						Cfg().reshade.adaptive_brightness_v2.mode = ( n == kV2Off ) ? "off" : "scene";
						PushAllToRenderer();
						QueueSave();
					} ),
				kV2ModeOptions, std::size( kV2ModeOptions ) )
				.Key( "reshade.adaptive_brightness_v2.mode" )
				.Short( "Off: the same lift all the time, the picture never shifts. Scene: dark maps are "
				        "lifted more as you play." )
				.Help( "Off: a purely static shadow lift with no exposure movement at all -- the "
				       "mode to pick if you never want the picture to shift. Scene: a genuinely dark "
				       "map deepens the lift toward Target brightness as you play." )
				.Default( (int)( V2Defaults{}.mode == "off" ? kV2Off : kV2Scene ) )
			.Param( "adapt_speed", "Adapt speed",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_brightness_v2.adapt_speed; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_brightness_v2.adapt_speed, f ); } ) )
				.Key( "reshade.adaptive_brightness_v2.adapt_speed" )
				.Short( "How fast it follows slow changes. Sudden ones, like a flashbang, are followed at "
				        "once." )
				.Help( "In Scene mode, how fast a GRADUAL scene change is followed. A flashbang or "
				       "walking through a door is not gradual -- this effect snaps instantly for "
				       "those instead of sliding, so there is only one speed to tune here." )
				.Range( 0.1f, 5.0f )
				.Step( 0.1f )
				.Unit( "s" )
				.Default( V2Defaults{}.adapt_speed )
			.Param( "detail", "Detail",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_brightness_v2.detail; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_brightness_v2.detail, f ); } ) )
				.Key( "reshade.adaptive_brightness_v2.detail" )
				.Short( "Texture in brightened parts. 1.0 keeps it, higher adds, 0 flattens it." )
				.Help( "Texture and outline contrast inside lifted regions. 1.0 preserves it exactly "
				       "as it was before the lift (Weber contrast, the cue a silhouette needs); "
				       "higher boosts it, 0 flattens lifted regions to a plain wash." )
				.Range( 0.0f, 2.0f )
				.Step( 0.05f )
				.Default( V2Defaults{}.detail )
			// CLARITY -- Stage 3 (NEW 2026-09-14), the row the seven params
			// above left spare in kParamBudget. A second, FINER guided-
			// filter pair (r2 = r/4) gives the 4..16px "silhouette band" --
			// the one term in this whole effect that targets an object's
			// OWN outline rather than exposure, edge-aware and bounded the
			// same way Detail is (a hard edge has a ~= 1 in both filters,
			// so nothing is added there -- no rim). See
			// superdoc/planning/adaptive-brightness-v2-plan.md section 4.9
			// and effects_common.h's v2_coef_sample_fine().
			.Param( "clarity", "Clarity",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_brightness_v2.clarity; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_brightness_v2.clarity, f ); } ) )
				.Key( "reshade.adaptive_brightness_v2.clarity" )
				.Short( "Makes outlines stand out without changing the brightness. 0 is off." )
				.Help( "Makes a silhouette's own outline pop without touching exposure -- a second, "
				       "finer filter than Detail's, at the scale a limb or a weapon reads at. 0 is "
				       "off; a hard, already-visible edge is left alone either way, so this cannot "
				       "turn into an unsharp-mask rim." )
				.Range( 0.0f, 1.0f )
				.Step( 0.05f )
				.Default( V2Defaults{}.clarity )
			// DARKENING -- NEW 2026-09-14. The user's own request: "Make it
			// able to make the image darker (both full and on parts of the
			// image)". Everything above this row is UNCHANGED; these two
			// are the darkening mirror of Max lift/Lift, at their own "off"
			// defaults (1.0 / 0.0) -- see effects_curve.h's DARKENING block
			// for the exact secant proof and superdoc/features/shader-
			// effects.md for the row-budget decision (kParamBudget raised
			// 8 -> 10 rather than folding an existing param, since the
			// Inspector's Configure body already scrolls past its own
			// budget -- P3b, tests/test_overlay_shell.cpp -- so a taller
			// row costs nothing this row's own precedent (2026-09-06's
			// 6 -> 7 raise) had to argue for from scratch).
			.Param( "max_darken", "Max darken",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_brightness_v2.max_darken; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_brightness_v2.max_darken, f ); } ) )
				.Key( "reshade.adaptive_brightness_v2.max_darken" )
				.Short( "The most a bright spot may be darkened. 1.0 means not at all, and Darken then "
				        "does nothing." )
				.Help( "The hardest anything above Target may be darkened, anywhere in the frame -- "
				       "the mirror of Max lift, on the OTHER side of Target. 1.0 means \"do not darken "
				       "at all\", and this whole row is a no-op, whatever Darken is set to; higher lets "
				       "a washed-out bright map be pulled back down, never below raw/Max-darken, so a "
				       "dark enemy silhouette in front of it keeps its own contrast instead of "
				       "vanishing into the glare. Above 1.0, the picture above Target can end up "
				       "DARKER than the raw scene, not merely less bright than the lift curve alone "
				       "would have made it -- and Target becomes the exact brightness nothing ever "
				       "moves past, which pins the shadows below it a hair differently than at 1.0 "
				       "even at Darken 0 (both sides of Target are now measured against Target itself, "
				       "not against the lift curve's own continuation past it)." )
				.Range( 1.0f, 4.0f )
				.Step( 0.5f )
				.Default( V2Defaults{}.max_darken )
			.Param( "darken", "Darken",
				ui::AnyBind::Of<float>(
					[]{ return Cfg().reshade.adaptive_brightness_v2.darken; },
					[]( float f ) { SetEffectFloat( &Cfg().reshade.adaptive_brightness_v2.darken, f ); } ) )
				.Key( "reshade.adaptive_brightness_v2.darken" )
				.Short( "How much bright areas such as sky are always darkened. Needs Max darken above "
				        "1.0. 0 is off." )
				.Help( "The darken that is ALWAYS there, whatever Adaptation says: how much a bright "
				       "area (sky, a lit wall) is pulled down below its own raw value, once Max darken "
				       "is raised above 1.0 (like Lift, this needs its own Max slider off the floor to "
				       "do anything -- at Max darken 1.0 this is a no-op, whatever it is set to). 0 is "
				       "off. Mirrors Lift; the two apply on opposite sides of Target brightness, in "
				       "the same frame, and Target itself never moves either way. With Max darken "
				       "raised, going above 0 here is still its own visible change: everything "
				       "brighter than Target starts being COMPRESSED toward it instead of merely "
				       "having its own lift-curve overshoot undone." )
				.Range( 0.0f, 1.0f )
				.Step( 0.05f )
				.Default( V2Defaults{}.darken );

		// The "effect file" / "compiled" / "loaded from" / "uniforms" rows
		// that used to live here diagnosed the runtime-compiled .fx drifting
		// from the binary. The effects are compiled into the binary now
		// (DECISIONS.md #27), so that failure cannot happen and the rows
		// lost their consumer; only the SDR gate is left to explain.
		reg.Report( []( ui::Area &a )
		{
			a.Facts( "image.shaders_facts", "Shaders", []{
				return std::string( IsBaseLayerSdr() ? "SDR base layer" : "HDR, no effects" );
			} )
				.Brief( "What the effects work on" )
				.Help( "Shows whether these effects are currently active. Read-only." )
				.Keywords( "effect colourspace sdr hdr pipeline" )
				.Live( "base layer", []{
					return ui::Fact{ "base layer", IsBaseLayerSdr()
						? "SDR (linear or sRGB)"
						: "HDR (scRGB or PQ) -- the SDR-only gate is active" };
				} )
				.Live( "effects", []{
					return ui::Fact{ "effects", "built into this binary -- nothing is loaded from disk" };
				} )
				// PRE-PASS TIMING (NEW 2026-09-14, Stage 0). Every cost figure
				// this page used to state ("sub-millisecond", "~0.2-0.3ms") was
				// an ESTIMATE -- vulkan_composite() had no GPU timing until this
				// pass added a vkCmdWriteTimestamp pair around the whole
				// pre-pass. -1.0 (vulkan_effects_gpu_us()'s "no measurement")
				// covers both "the device does not support timestamps" and
				// "the pre-pass has not run yet", so this reads that once
				// rather than asking two questions.
				.Live( "pre-pass", []{
					const float flUs = vulkan_effects_gpu_us();
					if ( flUs < 0.0f )
						return ui::Fact{ "pre-pass", "not measured -- GPU timestamps are unsupported here, or nothing has run yet" };
					char szLine[64];
					snprintf( szLine, sizeof( szLine ), "%.2f ms (%.0f us)", flUs / 1000.0f, flUs );
					return ui::Fact{ "pre-pass", std::string( szLine ) };
				} )
				// WHICH LIMIT IS BINDING (2026-09-08). A clamped slider looks
				// exactly like a working one: the user spent a session moving
				// Target brightness and Max gain over ranges where the maths
				// could not respond, because nothing on screen said so. This
				// names the constraint in the same words `effects_ab_log`
				// prints, classified by effects_curve.h's ab_dyn_binding() from
				// the frame the Inspector's preview already captures -- one
				// classifier, so the panel and a trace cannot disagree. It
				// describes the FRAME's curve (Local adaptation redistributes
				// inside these same bounds, it never widens them).
				// Serves BOTH adaptive effects (Adaptive Gamma, 2026-09-08):
				// they are mutually exclusive, so exactly one classifier can
				// apply at a time and the row never has to choose.
				.Live( "adaptive limit", []{
					std::string sLine;
					if ( !gamescope::overlay::AbPreview_BindingLine( sLine ) )
						sLine = "not measured -- turn Adaptive Brightness or Adaptive Gamma on over an SDR game";
					return ui::Fact{ "adaptive limit", sLine };
				} );
		} );
	}

}
