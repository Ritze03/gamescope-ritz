// The "Frame generation" settings area -- see PanelFrameGen.h.
//
// SHAPE. Eleven per-profile rows -- Frame generation (the on/off switch), Multiplier
// (2x..8x / Target fps), Target fps, Priority, Pause at refresh rate, Limit to GPU speed, Motion version, Quality,
// Artifact safety, Static HUD protection, UI protection, Crosshair box size -- plus
// one live Status line. Every row's id IS its config key (`framegen.mode`,
// `framegen.target_fps`, ...), which is how the Shell's per-profile
// inherited/overridden dot and "Reset to inherited" find it -- no `.Key()`
// override needed (config::IsSettingsKey() answers from the serializer).
// The Multiplier row sets TWO keys (mode, and the multiplier for a fixed choice)
// but is tied to `framegen.mode`: the Shell's marker follows one key per row.
// `Why two rows:` the user asked for "a single toggle to enable and disable
// framegen in general, and then below that should just be the multiplier. It
// shouldn't be combined into one."
// Every edit calls fghost::SetConfig() at once; the renderer applies the
// presets live (a V1 Quality change costs it one GPU wait, which is its business;
// on V2 it is free, see FrameGenHost.cpp's EnsureReady()).
//
// QUALITY AND MOTION VERSION also serve the Motion blur area (2026-10-22): Frame
// generation and Motion blur run on ONE interpolator. Motion blur has its own two rows
// (`motion_blur.motion_version` / `motion_blur.quality`) and a "Use Frame generation's
// settings" switch (default on) that makes it follow these; with the switch off and the blur
// on, the blur's own pair is what the interpolator runs (every shown frame is a blurred
// one, so it cannot be V2 for one and V1 for the other). The merge of the two is in
// FrameGenHost.cpp's RecordBaseLayer(); this file knows nothing of it.
// `Why one Quality for both versions:` the user, on seeing Quality / Performance twice
// (V1's Quality, V2's "V2 mode"): "Right now we have quality with the options quality and
// performance and v2 mode with quality and performance. This could realistically be a
// single selector for just quality and performance, and just pass it the same way for v1
// and v2 since both of them have the same options."
//
// `Why only these:` the library's expert knobs are deliberately not exposed -- only the
// defaults were visually reviewed, so a slider would hand the user settings nobody has
// looked at. The one exception (2026-11-19) is the "Motion search" group at the end
// of the area (search radius, coarsest-level radius, pyramid smallest level, search
// penalty): the user asked to watch what more reach does while a game runs.
// EXPERT SETTINGS (2026-11-20). The Learned, V3 and Motion search rows (13 in all; the Motion guard is no
// Expert row since 2026-11-23, it sits above Artifact safety while V3 is selected) are hidden
// (ShownWhen) unless the "Expert settings" switch (`framegen.expert`) is on AND the row acts on the
// effective motion version; while it is off the renderer gets their DEFAULTS
// (config::FrameGenEffective(), applied in PushToRenderer()), the stored values stay.
// `Why:` the user: "When expert settings is turned off, it should always use the defaults, so
// there are no \"ghost settings\"" -- a value you cannot see must not act.
// See superdoc/features/frame-generation-settings.md.
// `Why no keybind:` frame generation is a standing mode of the picture, not a
// momentary action; the Frame generation switch is the on/off.
#include "FgStats.h"
#include "PaneTime.h"
#include "PanelFrameGen.h"
#include "UI/ShellState.h"   // keeping the edge detection's row selected

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <string>

#include "Config/ConfigManager.h"
#include "FrameGen/FrameGenDebug.h"   // kDebugViewKeys, DebugViewFromKey()
#include "FrameGen/FrameGenHost.h"
#include "FrameGen/MouseWarp.h"   // MouseWarpText(), MouseState()
#include "FrameGen/FrameGenV3.h"   // MotionFromKeys(): motion_version + variant -> Motion + blend
#include "main.hpp"   // g_nNestedWidth / g_nNestedHeight, the game-size fallback
#include "steamcompmgr.hpp"   // steamcompmgr_framegen_pace_counts()
#include "UltraLowLatency.h"

namespace gamescope
{
	namespace
	{
		bool s_bConfigLoaded = false;
		uint64_t s_ulLoadedGeneration = 0;
		config::Settings s_Settings;

		// ---- string <-> enum <-> option index --------------------------------
		// The config stores readable strings (matching autoclicker.mode); the
		// Choice rows bind ints; fghost wants its own enums. These are the
		// only three places that translate, and an unknown string falls to the
		// default the schema documents.
		// The Multiplier row folds the kind of multiplier and its value into one
		// choice ("up to 8x", "a target FPS mode"): 2..8 = fixed multiplier,
		// 9 = Dynamic: as many as the Target fps needs (not a multiplier, just the next free id).
		constexpr int kTargetChoice = 9;
		constexpr ui::Option kModeOptions[] = {
			{ kTargetChoice, "Dynamic" }, { 2, "2×" }, { 3, "3×" }, { 4, "4×" }, { 5, "5×" },
			{ 6, "6×" }, { 7, "7×" }, { 8, "8×" } };
		constexpr ui::Option kPriorityOptions[] = {
			{ 0, "Low latency", "Least delay. Can stutter when the game runs unevenly." },
			{ 1, "Smoothness", "Evenly spaced. Costs about one game frame of delay." } };
		constexpr ui::Option kQualityOptions[] = { { 0, "Quality" }, { 1, "Performance" } };
		// V4's advanced edge detection; the ids are Config::v4Edges' values (fghost::kV4EdgeKeys).
		constexpr ui::Option kEdgeOptions[] = { { 0, "Off", "V4 as it is" }, { 1, "Performance", "Keeps your character whole" },
			{ 2, "Quality", "Also a cleaner background" } };
		// Display order V1, V2, V3, V3 Hybrid, V3.5, V3.5 Hybrid, Learned; the values stay the kMotionKeys indices (a Choice maps a click to
		// Option::nValue, not to the array position).
		constexpr ui::Option kMotionOptions[]  = {
			{ 0, "V1", "The standard, runs everywhere" }, { 1, "V2", "Bends the picture, cheapest" },
			{ 3, "V3", "Fills hidden areas, 3× the cost of V1" }, { 4, "V3 Hybrid", "V3 with a learned blend" },
			{ 5, "V3.5", "V3 with better motion detection" }, { 6, "V3.5 Hybrid", "V3.5 with a learned blend" },
			{ 7, "V4", "New search, a third below V3.5" }, { 8, "V4 Hybrid", "V4 with a learned blend" },
			{ 2, "Learned", "A small neural network, slow" } };
		// V3 Hybrid's variant (2026-11-23): the ids are blend - 1.
		// Built from the variant table (fghost/HybridVariants.h); the labels are string literals.
		const std::array<ui::Option, fghost::kHybridBlendMax> &VariantOptions()
		{
			static const std::array<ui::Option, fghost::kHybridBlendMax> k = []
			{
				std::array<ui::Option, fghost::kHybridBlendMax> a{};
				for ( int i = 0; i < fghost::kHybridBlendMax; i++ )
					a[ i ] = { i, fghost::HybridLabel( i + 1 ) };
				return a;
			}();
			return k;
		}
		constexpr ui::Option kSafetyOptions[]  = { { 4, "Very low" }, { 0, "Low" }, { 1, "Default" }, { 2, "High" } };   // off = the switch (index 3)
		// Debug view: ids = fghost::kDebugViewKeys indices (FrameGenDebug.h), the row's order.
		constexpr ui::Option kDebugViewOptions[] = {
			{ 0, "Off", "The normal picture" }, { 1, "UI highlighted", "What counts as UI, in colour" },
			{ 2, "UI removed", "The picture without the UI" }, { 3, "Motion map", "Where the picture moves" },
			{ 4, "Held areas", "What Mouse warp keeps still" } };
		constexpr ui::Option kHudOptions[]     = { { 1, "Normal" }, { 2, "Strong" } };
		// Motion guard (Motion version 3; 2026-11-20): the ids are fghost::Config::v3Guard's values, the index into kGuardKeys.
		constexpr ui::Option kGuardOptions[]   = { { 0, "Off" }, { 1, "Guard" }, { 2, "V2 motion" } };
		// Mouse warp's Dynamic Catch-up (2026-12-23): the ids are fghost::MouseDynamic's values, the index into kMouseDynamicKeys.
		constexpr ui::Option kMouseDynamicOptions[] = { { 0, "Off" }, { 1, "Catch-up only" }, { 2, "Whole effect" } };
		// The ids are the fghost::UiProt values (= framegen::UiProtection's); the order
		// here is the GUI's: V2 sits next to V1 so the two can be compared at a glance.
		// Id 4 = Whole screen V2 (2026-11-23): not a library value; the host runs Crosshair V2 with a full-frame box (ToHostConfig()).
		constexpr ui::Option kUiOptions[]      = {
			{ 0, "Off", "Nothing is protected" }, { 1, "Crosshair", "A small box in the middle" },
			{ 3, "Crosshair V2", "The box, newer detection" }, { 2, "Whole screen", "Everything that stands still" },
			{ 4, "Whole screen V2", "Everywhere, newer detection" } };

		// Motion search reach (2026-11-19). The Choice ids ARE the pyramid's smallest-level sides (flow pixels):
		// each change re-creates the library's buffers and waits for the GPU, so a short list, not a free slider.
		// A stored value between two entries shows the nearest one and is not rewritten until the user picks.
		constexpr int kPyramidSides[] = { 16, 24, 32, 48, 64, 96, 128, 256 };
		constexpr ui::Option kPyramidOptions[] = {
			{ 16, "16" }, { 24, "24" }, { 32, "32" }, { 48, "48 (default)" },
			{ 64, "64" }, { 96, "96" }, { 128, "128" }, { 256, "256" } };

		int NearestPyramidSide( int nSide )
		{
			int nBest = kPyramidSides[ 0 ];
			for ( const int n : kPyramidSides )
				if ( std::abs( n - nSide ) < std::abs( nBest - nSide ) )
					nBest = n;
			return nBest;
		}

		constexpr const char *kPriorityKeys[] = { "low_latency", "smoothness" };
		constexpr const char *kQualityKeys[] = { "quality", "performance" };
		// Index 0-3 = fghost::Motion's values; 4 = "v3_hybrid", which is Motion::V3 plus a blend (no fifth enum value); 5 = "v3_5" and
		// 6 = "v3_5_hybrid" (2026-11-25), Motion::V3 plus the library's v3Motion = 1 (and the blend for the Hybrid);
		// 7 = "v4" and 8 = "v4_hybrid" (2026-12-22), Motion::V3 plus Config::v4 (and the blend for the Hybrid).
		constexpr const char *kMotionKeys[]  = { "v1", "v2", "learned", "v3", "v3_hybrid", "v3_5", "v3_5_hybrid", "v4", "v4_hybrid" };
		constexpr const char *kSafetyKeys[]  = { "low", "default", "high", "off", "very_low" };
		constexpr const char *kHudKeys[]     = { "off", "normal", "strong" };
		constexpr const char *kGuardKeys[]   = { "off", "guard", "v2_motion" };
		constexpr const char *kMouseDynamicKeys[] = { "off", "catch_up", "whole" };
		// Indexed by fghost::UiProt, so the index IS the option id above; the fifth, "whole_screen_v2", has no UiProt value of its own.
		constexpr const char *kUiKeys[]      = { "off", "crosshair", "whole_screen", "crosshair_v2", "whole_screen_v2" };
		constexpr int kUiWholeScreenV2 = 4;

		int IndexOf( const std::string &s, const char *const *ppszKeys, int n, int nFallback )
		{
			for ( int i = 0; i < n; ++i )
				if ( s == ppszKeys[ i ] )
					return i;
			return nFallback;
		}

		int ClampIdx( int n, int nMax ) { return n < 0 ? 0 : ( n > nMax ? nMax : n ); }

		// The row's value for the stored mode + multiplier, and back.
		int ModeChoice( const config::FrameGenSettings &f )
		{
			if ( f.mode == "target" )
				return kTargetChoice;
			if ( f.multiplier >= 2 )
				return f.multiplier > fghost::kMaxMultiplier ? fghost::kMaxMultiplier : f.multiplier;
			return 2;
		}

		void SetModeChoice( config::FrameGenSettings &f, int n )
		{
			if ( n == kTargetChoice )
			{
				f.mode = "target";
			}
			else
			{
				f.mode = "fixed";
				f.multiplier = n < 2 ? 2 : ( n > fghost::kMaxMultiplier ? fghost::kMaxMultiplier : n );
			}
		}

		// Target fps: 0 = the display's refresh, else 30..1000. A drag that lands
		// in the dead zone 1..29 snaps to whichever end is nearer, so the slider
		// can still be dragged back to "Display refresh".
		int NormalizeTarget( int n )
		{
			if ( n < 15 )
				return 0;
			return n < 30 ? 30 : ( n > 1000 ? 1000 : n );
		}

		// The config keeps the Crosshair box as a percentage of the game's height; the host
		// takes 1/100000 of the height.
		int BoxE5( float flPercent )
		{
			return std::clamp( (int)std::lround( flPercent * 1000.0f ), fghost::kUiBoxMinE5, fghost::kUiBoxMaxE5 );
		}

		// The game's frame size for the "px" figure: the renderer's own once it has
		// seen a frame (the layer-0 size is what the library protects), else the
		// nested resolution the game was asked for.
		void GameSize( uint32_t *puW, uint32_t *puH )
		{
			if ( !fghost::GameFrameSize( puW, puH ) )
			{
				*puW = g_nNestedWidth > 0 ? (uint32_t)g_nNestedWidth : 1920u;
				*puH = g_nNestedHeight > 0 ? (uint32_t)g_nNestedHeight : 1080u;
			}
		}

		// The box in pixels of the game, which is what the row counts, and back. The stored share
		// keeps the box fitting when the game's resolution changes.
		int BoxPx( float flPercent )
		{
			uint32_t uW = 0, uH = 0, uBoxW = 0, uBoxH = 0;
			GameSize( &uW, &uH );
			fghost::UiBoxPixels( uW, uH, BoxE5( flPercent ), &uBoxW, &uBoxH );
			return (int)uBoxW;
		}
		// 20 % of the screen's height, but never more than 20 % of the game's: older builds
		// that share the config read no more than that.
		int BoxPxMax()
		{
			uint32_t uW = 0, uH = 0;
			GameSize( &uW, &uH );
			const uint32_t uOut = g_nOutputHeight > 0 ? (uint32_t)g_nOutputHeight : uH;
			return std::max( 9, (int)std::min( { ( std::min( uOut, uH ) + 2 ) / 5, uW, uH } ) );
		}
		void SetBoxPx( int n )
		{
			uint32_t uW = 0, uH = 0;
			GameSize( &uW, &uH );
			n = std::clamp( n, 8, BoxPxMax() );
			// The default stays exactly the default, whatever it comes to in pixels.
			const float flDefault = config::FrameGenSettings{}.ui_box_height;
			s_Settings.framegen.ui_box_height = n == BoxPx( flDefault ) ? flDefault : std::clamp( float( n ) * 100.0f / float( uH ), 0.5f, 20.0f );
		}

		fghost::Config ToHostConfig( const config::FrameGenSettings &f )
		{
			fghost::Config c;
			c.enabled = f.enabled;
			c.mode = f.mode == "target" ? fghost::Mode::Target : fghost::Mode::Fixed;
			c.multiplier = f.multiplier;   // SetConfig() normalises (fixed below 2x -> disabled, above 8x -> 8x)
			c.targetFps = f.target_fps;
			c.priority = IndexOf( f.priority, kPriorityKeys, 2, 1 ) == 1
				? fghost::Priority::Smoothness : fghost::Priority::LowLatency;
			c.extraPictures = f.extra_pictures;
			c.pauseAtRefresh = f.pause_at_refresh;
			c.pauseWhenCursorVisible = f.pause_when_cursor_visible;
			c.gpuLimit = f.gpu_limit;
			c.quality = IndexOf( f.quality, kQualityKeys, 2, 0 ) == 1
				? fghost::Quality::Performance : fghost::Quality::Quality;
			c.safety = (fghost::Safety)IndexOf( f.safety, kSafetyKeys, 5, 1 );
			c.hud = (fghost::HudProtect)IndexOf( f.hud_protection, kHudKeys, 3, 2 );
			{
				const int nUi = IndexOf( f.ui_protection, kUiKeys, 5, 1 );
				c.uiWholeFrame = nUi == kUiWholeScreenV2;
				c.ui = c.uiWholeFrame ? fghost::UiProt::CrosshairV2 : (fghost::UiProt)nUi;
			}
			c.uiBoxE5 = BoxE5( f.ui_box_height );
			{
				// "v3_hybrid" = Motion::V3 plus the blend (1..2 = Fluidity, Consistency); every other version has blend 0.
				const fghost::MotionChoice m = fghost::MotionFromKeys( f.motion_version, f.v3_hybrid_variant );
				c.motion = m.motion;
				c.v3Blend = m.blend;
				c.v3Motion = m.v3Motion;
				c.v4 = m.v4;
				c.v4Edges = fghost::V4EdgesEffective( f.motion_version, f.v4_edge_detection, f.v4_quality_unlock );
			}
			c.mouseWarp = f.mouse_warp;
			c.mouseCatchUp = f.mouse_catch_up;
			c.mouseFov = f.mouse_fov;
			c.mouseDynamic = (fghost::MouseDynamic)IndexOf( f.mouse_dynamic, kMouseDynamicKeys, 3, 0 );
			c.learnedZeroTest = f.learned_zero_test;
			c.learnedStaticGuard = f.learned_static_guard;
			c.searchRadius = f.search_radius;   // SetConfig() clamps all four to the library's ranges
			c.searchRadiusTop = f.search_radius_top;
			c.pyramidMinSide = f.pyramid_min_side;
			c.searchPenalty = f.search_penalty;
			c.v3Smear = f.v3_smear;   // ... and the four V3 values
			c.v3OcclSoft = f.v3_occl_soft;
			c.v3Unsure = f.v3_unsure;
			c.v3SceneCut = f.v3_scene_cut;
			c.v3ColourWindow = f.v3_colour_window;   // ... and its two switches
			c.v3DetailSplit = f.v3_detail_split;
			c.v3Guard = IndexOf( f.v3_guard, kGuardKeys, 3, 0 );   // ... and the motion guard (fallback: the default Off)
			return c;
		}

		// The one place config state becomes renderer state: after every edit,
		// after every (re)load, and at startup / profile switch via
		// PanelFrameGen_ApplyStartupConfig().
		void PushToRenderer( const config::FrameGenSettings &f )
		{
			// The effective values: with Expert settings off the 13 tuning values are the defaults (no "ghost settings").
			config::FrameGenSettings e = config::FrameGenEffective( f );
			if ( config::UltraLowLatency() )
				e.enabled = e.debug_stats = false;
			fghost::SetConfig( ToHostConfig( e ) );
			// Debug options: the children are already false while the master switch is off.
			fghost::DebugConfig d;
			d.onlyGenerated = e.debug_only_generated;
			d.stats = e.debug_stats;
			d.view = fghost::DebugViewFromKey( e.debug_view );
			fghost::SetDebugConfig( d );
			fgstats::SetEnabled( d.stats );   // the stats overlay (src/Overlay/FgStats.cpp); false while Debug options is off
		}

		void EnsureConfigLoaded()
		{
			const uint64_t ulGeneration = config::ConfigGeneration();
			if ( s_bConfigLoaded && ulGeneration == s_ulLoadedGeneration )
				return;
			s_Settings = config::ResolvedSettings();
			s_ulLoadedGeneration = ulGeneration;
			s_bConfigLoaded = true;
			// A (re)load -- first draw, or a profile switch -- applies now,
			// not when the user next touches a row.
			PushToRenderer( s_Settings.framegen );
		}

		void PersistAndPush()
		{
			PushToRenderer( s_Settings.framegen );
			config::EnqueueRoutedWrite( s_Settings );
		}

		// The motion version the interpolator actually runs (Motion blur's own one while the blur is on and
		// "Use Frame generation's settings" is off: it then borrows these rows).
		bool EffectiveMotionIsLearned()
		{
			const config::Settings &st = s_Settings;
			const bool bBlurOwn = st.motion_blur.enabled && !st.motion_blur.same_as_framegen;
			return ( bBlurOwn ? st.motion_blur.motion_version : st.framegen.motion_version ) == "learned";
		}

		// The same for Motion version 3 (2026-11-19): its four rows are usable only while V3 is what the interpolator
		// runs (and something is on). The rows that only drive settings V3 itself ignores (the search radii, the pyramid
		// side, the search penalty) are greyed while it runs with the Motion guard off; with the guard on they act on its V2 search.
		bool EffectiveMotionIsV3()
		{
			const config::Settings &st = s_Settings;
			const bool bBlurOwn = st.motion_blur.enabled && !st.motion_blur.same_as_framegen;
			const std::string &s = bBlurOwn ? st.motion_blur.motion_version : st.framegen.motion_version;
			// V3 Hybrid, V3.5 and V4 are V3 for every row rule, except: the rows V4 ignores are hidden (V4InForce()), and V3.5 greys
			// Colour-weighted matching (V35InForce()).
			return s == "v3" || s == "v3_hybrid" || s == "v3_5" || s == "v3_5_hybrid" || s == "v4" || s == "v4_hybrid";
		}

		// Which of the edge detection's two rows is there: the choice (all of them), or plain V4's on/off switch.
		bool V4AllEdgesRow()
		{
			EnsureConfigLoaded();
			return fghost::V4AllEdges( s_Settings.framegen.motion_version, s_Settings.framegen.v4_quality_unlock );
		}
		bool V4PlainSelected()
		{
			EnsureConfigLoaded();
			return s_Settings.framegen.motion_version == "v4";
		}
		bool V4EdgeSwitchRow() { return V4PlainSelected() && !s_Settings.framegen.v4_quality_unlock; }
		const char *V4EdgesRowId() { return V4EdgeSwitchRow() ? "framegen.v4_edges_switch" : "framegen.v4_edge_detection"; }

		// V4 runs (Frame generation's own row, unless Motion blur has its own plain V3): it ignores the Motion guard,
		// Colour-weighted matching and Detail from one frame.
		bool V4InForce()
		{
			const config::Settings &st = s_Settings;
			const bool bBlurOwn = st.motion_blur.enabled && !st.motion_blur.same_as_framegen;
			return !bBlurOwn && ( st.framegen.motion_version == "v4" || st.framegen.motion_version == "v4_hybrid" );
		}

		// V3.5 runs (Frame generation's own row, unless Motion blur has its own plain V3): V3's colour-weighted matching has no effect then.
		bool V35InForce()
		{
			const config::Settings &st = s_Settings;
			const bool bBlurOwn = st.motion_blur.enabled && !st.motion_blur.same_as_framegen;
			return !bBlurOwn && ( st.framegen.motion_version == "v3_5" || st.framegen.motion_version == "v3_5_hybrid" );
		}

		// V3 Hybrid is the SELECTED Motion version (Frame generation's own row, whatever Motion blur runs): the variant
		// row's visibility. Not an Expert row: the user compares the variants live.
		// The Motion guard row: shown whenever V3 (Hybrid included) is the version in force, Expert settings on or off.
		bool ShowGuardRow()
		{
			EnsureConfigLoaded();
			return EffectiveMotionIsV3() && !V4InForce();
		}

		bool HybridSelected()
		{
			EnsureConfigLoaded();
			const std::string &s = s_Settings.framegen.motion_version;
			return s == "v3_hybrid" || s == "v3_5_hybrid" || s == "v4_hybrid";
		}

		// Under V3 the search settings act only on the Motion guard's V2 search (V3 itself ignores them), so
		// the rows are usable under V3 while the guard is not Off and greyed while it is Off.
		bool V3GuardOn()
		{
			// The stored guard always acts (no Expert row since 2026-11-23); FrameGenEffective() leaves it alone.
			return EffectiveMotionIsV3() && !V4InForce() && config::FrameGenEffective( s_Settings.framegen ).v3_guard != "off";
		}

		// The version rule of the two search-row groups (which motion versions the rows act on), without "something is on".
		bool RadiusVersionApplies()
		{
			return !EffectiveMotionIsLearned() && ( !EffectiveMotionIsV3() || V3GuardOn() );
		}

		// Pyramid side and penalty: every version; under V3 only while the Motion guard is on (V3 builds its own
		// pyramid and ignores both; a pyramid change would rebuild the buffers without changing V3's picture).
		bool PenaltyVersionApplies()
		{
			return !EffectiveMotionIsV3() || V3GuardOn();
		}

		// Expert settings (2026-11-20): the 12 tuning rows are parts of the switch (2026-12-25). A row is
		// SHOWN while it acts on the effective motion version, and inactive while the switch is off.
		bool ExpertOn()
		{
			EnsureConfigLoaded();
			return s_Settings.framegen.expert;
		}

		bool ShowLearnedRows() { EnsureConfigLoaded(); return EffectiveMotionIsLearned(); }
		bool ShowV3Rows()      { EnsureConfigLoaded(); return EffectiveMotionIsV3(); }
		bool ShowV3OnlyRows()  { return ShowV3Rows() && !V4InForce(); }   // Colour-weighted matching, Detail from one frame
		bool ShowRadiusRows()  { EnsureConfigLoaded(); return RadiusVersionApplies(); }
		bool ShowPenaltyRows() { EnsureConfigLoaded(); return PenaltyVersionApplies(); }

		// Debug options (2026-11-23): its three rows are parts of the switch, inactive while it is off (like ExpertOn()).
		bool DebugOn()
		{
			EnsureConfigLoaded();
			return s_Settings.framegen.debug;
		}

		bool MouseWarpOn()
		{
			EnsureConfigLoaded();
			return s_Settings.framegen.mouse_warp;
		}

		// The Catch-up slider is in force, and shown, only with Dynamic Catch-up off (ApplyMouseDynamic()).
		bool MouseDynamicOff()
		{
			EnsureConfigLoaded();
			return IndexOf( s_Settings.framegen.mouse_dynamic, kMouseDynamicKeys, 3, 0 ) == 0;
		}

		bool MouseWarpRowUsable()
		{
			EnsureConfigLoaded();
			return V4InForce();
		}

		bool MouseWarpRuns()
		{
			return s_Settings.framegen.enabled && MouseWarpOn() && MouseWarpRowUsable();
		}

		// The box size row: only the two Crosshair modes have a box. Mouse warp forces Crosshair V2, so
		// the size counts then too, whatever UI protection says; only Whole screen V2 keeps its own.
		bool ShowBoxRow()
		{
			EnsureConfigLoaded();
			const std::string &s = s_Settings.framegen.ui_protection;
			return s == "crosshair" || s == "crosshair_v2" || ( MouseWarpRuns() && s != "whole_screen_v2" );
		}

		bool SafetyOn() { EnsureConfigLoaded(); return s_Settings.framegen.safety != "off"; }
		bool HudProtectionOn() { EnsureConfigLoaded(); return s_Settings.framegen.hud_protection != "off"; }

		// The name of the chosen Motion version, as the row shows it.
		std::string MotionLabel()
		{
			EnsureConfigLoaded();
			const int n = IndexOf( s_Settings.framegen.motion_version, kMotionKeys, 9, 0 );
			for ( const ui::Option &o : kMotionOptions )
				if ( o.nValue == n )
					return o.pszLabel;
			return {};
		}

		// V3 and V4 find failed spots by themselves and know no levels of Artifact safety.
		bool HasSafetyLevels()
		{
			EnsureConfigLoaded();
			return !EffectiveMotionIsV3();
		}

		// Where the search leads while a row of the fine tuning is hidden: the switch over it, or once
		// that is on the version that has the row.
		std::string ExpertGate() { return ExpertOn() ? "framegen.motion_version" : "framegen.expert"; }

		bool TargetMode()
		{
			EnsureConfigLoaded();
			return s_Settings.framegen.mode == "target";
		}

		// ---- the Status line (decision D18) -----------------------------------
		// One compact line, always. Pure over its inputs so the strings are one
		// place; the live caller below feeds it the two fghost snapshots.
		//   Off                       -> "Off"
		//   generating (activeN >= 2) -> target: "60->280 · target 280 (×4.6) · +13 ms"
		//                                fixed:  "60->120 · 2× · +8 ms"
		//                                (a fixed multiplier the display saturates reads
		//                                 "60->280 · 8× (×4.6) · +13 ms"; a 10-bit / HDR
		//                                 game appends " · 10-bit" / " · HDR")
		//   otherwise the reason      -> the renderer's (HDR, 10-bit, YCbCr, ...) when it
		//                                 refuses, else pacing's (game already at the
		//                                 refresh or target, GPU too slow, VRR, warming
		//                                 up, ...)
		//   nothing published yet     -> "Waiting for frames"
		// The font is Basic Latin + Latin-1 only, so the arrow is "->" (U+2192
		// is not in the atlas); "·" and "×" are Latin-1 and render. The FG / UI GPU
		// times used to be on this line; the user found it overloaded and they now
		// live only in the debug log.
		std::string StatusLine( const config::FrameGenSettings &f, const fghost::PacingStatus &ps, const fghost::RenderStatus &rs )
		{
			if ( !f.enabled )
				return "Off";
			const int nChoice = ModeChoice( f );

			if ( ps.valid && ps.activeN >= 2 )
			{
				char sz[ 192 ];
				int n = std::snprintf( sz, sizeof( sz ), "%.0f->%.0f", ps.gameFps, ps.presentedFps );
				std::string s( sz, n > 0 ? (size_t)n : 0 );
				if ( nChoice == kTargetChoice )
				{
					std::snprintf( sz, sizeof( sz ), " · target %.0f (×%.1f)", ps.targetFps, ps.effectiveMultiplier );
					s += sz;
				}
				else
				{
					std::snprintf( sz, sizeof( sz ), " · %d×", nChoice );
					s += sz;
					// The display cannot show N x the game: say what it actually does.
					if ( ps.effectiveMultiplier > 0.0f && ps.effectiveMultiplier < float( nChoice ) - 0.15f )
					{
						std::snprintf( sz, sizeof( sz ), " (×%.1f)", ps.effectiveMultiplier );
						s += sz;
					}
				}
				std::snprintf( sz, sizeof( sz ), " · +%.0f ms", ps.delayMs );
				s += sz;
				// The game's format when it is not plain 8-bit: "HDR", "10-bit", "16-bit float".
				if ( rs.formatTag && rs.formatTag[ 0 ] )
				{
					s += " · ";
					s += rs.formatTag;
				}
				// V4 was asked for but Motion version 3 runs.
				if ( ( f.motion_version == "v4" || f.motion_version == "v4_hybrid" )
					&& !( s_Settings.motion_blur.enabled && !s_Settings.motion_blur.same_as_framegen ) )
				{
					const int nEdges = fghost::V4EdgesEffective( f.motion_version, f.v4_edge_detection, f.v4_quality_unlock );
					if ( !fghost::V4Active() )
						s += " · " + fghost::V4Label( false );
					// The chosen edge detection could not be created: V4 runs without it.
					else if ( fghost::V4EdgesActive() != nEdges )
						s += " · " + fghost::V4EdgesLabel( nEdges, true );
				}
				// V2 was asked for but the library refused it for this content or GPU: its reason.
				if ( rs.motionNote && rs.motionNote[ 0 ] )
				{
					s += " · V1: ";
					s += rs.motionNote;
				}
				return s;
			}

			if ( rs.reason != fghost::Unavailable::Ok )
				return fghost::UnavailableText( rs.reason );

			if ( ps.valid )
			{
				const std::string sReason = fghost::PassReasonText( ps.reason );
				if ( !sReason.empty() )
					return sReason;
			}
			return "Waiting for frames";
		}
	}

	void PanelFrameGen_ApplyStartupConfig( const config::Settings &config )
	{
		PushToRenderer( config.framegen );
	}

	void PanelFrameGen_RegisterArea( ui::Registry &reg )
	{
		ui::Area &a = reg.Add( "image.framegen", "Frame generation", ui::Section::Display );
		a.Picture( ui::PictureKind::FrameGen, true );
		a.MainSwitch( "framegen.enabled" );

		a.Keywords( "frame generation framegen interpolation fluid motion smooth fps multiplier "
		            "target priority latency smoothness optical flow fsr3 fmf frames" );
		a.Summary( []
		{
			EnsureConfigLoaded();
			if ( !s_Settings.framegen.enabled )
				return std::string( "Only the frames of the game are shown" );
			const fghost::PacingStatus ps = fghost::GetPacingStatus();
			if ( ps.valid && ps.activeN >= 2 )
			{
				// The rates the Cost card and the picture name, not a second reading of them.
				if ( const overlay::panetime::FrameGenView v = overlay::panetime::FrameGenNow(); v.bMeasured )
					return overlay::panetime::Fmt( "%.0f fps from the game, %.0f fps on your screen", v.flGame, v.flOut );
			}
			return StatusLine( s_Settings.framegen, ps, fghost::GetRenderStatus() );
		} );
		a.Tag( []
		{
			EnsureConfigLoaded();
			if ( !s_Settings.framegen.enabled || config::UltraLowLatency() )
				return std::string();
			const int n = ModeChoice( s_Settings.framegen );
			return n == kTargetChoice ? std::string( "fps" ) : std::to_string( n ) + "×";
		} );
		a.MainGreysRows();
		HeldOffByUltra( a, "framegen.held_off", []{ EnsureConfigLoaded(); return s_Settings.framegen.enabled; } );

		a.Card( "Multiplier", { "framegen.mode", "framegen.target_fps" } );
		a.Card( "Pacing", { "framegen.priority" } );
		a.Card( "Motion", { "framegen.motion_version", "framegen.v4_edge_detection", "framegen.v4_edges_switch", "framegen.quality" } );
		a.Card( "Artifact protection", { "framegen.v3_guard", "framegen.safety", "framegen.hud_protection", "framegen.ui_protection" } );
		a.Card( "Cost", {}, 1 ).Draws( ui::CardPicture::FrameGenCost );
		a.Card( "Advanced", { "framegen.expert", "framegen.debug" }, 1 );
		a.Card( "Pausing and limits", { "framegen.pause_at_refresh", "framegen.pause_when_cursor_visible", "framegen.gpu_limit" }, 1 );
		a.Card( "Mouse warp (Experimental)", {}, 1 ).Head( "framegen.mouse_warp" ).Caption( "Follows your mouse sooner" );

		a.Columns( 2 );

		a.Group( "Frame generation" );
		a.GroupColumn( 0 );

		a.Switch( "framegen.enabled", "Frame generation",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.enabled; },
				[]( bool b ) { EnsureConfigLoaded(); s_Settings.framegen.enabled = b; PersistAndPush(); } ) )
			.Picture( ui::PictureKind::Live )
			.Short( "Makes extra frames between the game's own. Adds delay, so it is not for fast "
			        "shooters." )
			.Help( "Generates extra frames between the game's own frames. Adds delay, so it is "
			       "not suited to twitch shooters." )
			.Default( false )
			.Keywords( "frame generation framegen fg interpolation fluid motion smooth fps enable on off switch toggle" );

		a.Choice( "framegen.mode", "Multiplier",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return ModeChoice( s_Settings.framegen ); },
				[]( int n ) { EnsureConfigLoaded(); SetModeChoice( s_Settings.framegen, n ); PersistAndPush(); } ),
			kModeOptions, std::size( kModeOptions ) )
			.Short( "How many frames you see per frame of the game, or with Dynamic as many as the "
			        "Target fps needs. It stops when the game reaches your refresh rate. A frame "
			        "limit holds the game, this multiplies the result." )
			.Help( "How many frames are shown per game frame, 2× to 8× the game's rate, or with "
			       "Dynamic as many as the Target fps needs. It keeps generating until the game "
			       "reaches your refresh rate (or the target); a multiplier your display cannot show "
			       "just fills every refresh. The Frame limiter caps the game and this multiplies the "
			       "capped rate." )
			.Default( kTargetChoice )
			.Keywords( "frame generation framegen fg multiplier 2x 3x 4x 5x 6x 7x 8x double triple quadruple target fps dynamic interpolation" )
			.Style( ui::RowStyle::Bar );

		a.Slider( "framegen.target_fps", "Target fps",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.target_fps; },
				[]( int n ) { EnsureConfigLoaded(); s_Settings.framegen.target_fps = NormalizeTarget( n ); PersistAndPush(); } ) )
			.Brief( "Rate to aim for" )
			.Short( "The frame rate to aim for. 0 means the refresh rate of your screen. More than "
			        "that only helps in a window or with tearing." )
			.Help( "The frame rate to aim for with Dynamic. The number of generated frames follows "
			       "the game's frame times on every frame: if the game drops from 120 to 100 fps with "
			       "a target of 240, it generates more per game frame at once. 0 aims at your "
			       "display's refresh rate. A target above the refresh rate only takes effect where "
			       "frames faster than the refresh can be shown (a desktop window, or tearing); on a "
			       "normal display the refresh rate is the limit." )
			.Range( 0.0f, 1000.0f ).Step( 5.0f ).Unit( "fps" )
			.ZeroMeans( "Display refresh" )
			.Default( 0 )
			.Keywords( "frame generation target fps frame rate dynamic refresh" )
			.ShownWhen( TargetMode )
			.LeadsTo( "framegen.mode" );

		a.Choice( "framegen.priority", "Pacing",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return IndexOf( s_Settings.framegen.priority, kPriorityKeys, 2, 1 ); },
				[]( int n ) { EnsureConfigLoaded(); s_Settings.framegen.priority = kPriorityKeys[ ClampIdx( n, 1 ) ]; PersistAndPush(); } ),
			kPriorityOptions, std::size( kPriorityOptions ) )
			.Short( "Low latency adds the least delay but can stutter when the game runs unevenly. "
			        "Smoothness spaces all frames evenly and costs about one game frame of delay." )
			.Help( "Low latency adds the least delay, but motion can stutter when the game's "
			       "frame times jitter. Smoothness spaces the frames perfectly evenly and adds "
			       "about one game frame of delay. With Adaptive sync it also asks to wait for "
			       "the screen, even with Allow tearing on; a window rule of your desktop can "
			       "still force tearing." )
			.Segmented()
			.Default( 1 )
			.Keywords( "frame generation priority low latency smoothness input lag jitter pacing" )
			.Style( ui::RowStyle::Tiles )
			.OptionValue( []( int n )
			{
				// What it adds, as the Cost card, the picture and the Delay profiler say. The other one's:
				// worked out from that.
				return overlay::panetime::Ms( overlay::panetime::FrameGenAdds( n == 1 ).flMs );
			} );

		// Why it is there at all, and off: superdoc/features/frame-generation-pacing.md, "One picture per refresh".
		a.Switch( "framegen.extra_pictures", "Extra pictures (Legacy)",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.extra_pictures; },
				[]( bool b ) { EnsureConfigLoaded(); s_Settings.framegen.extra_pictures = b; PersistAndPush(); } ) )
			.Brief( "As in earlier versions" )
			.Help( "Makes about a tenth more pictures than your screen shows, as earlier versions did, "
			       "which can judder on a screen with a variable refresh rate." )
			.Default( false )
			.Keywords( "frame generation framegen pacing legacy old extra more pictures frames refresh rate oversupply surplus judder stutter vrr" )
			.ShownWhen( steamcompmgr_framegen_pace_counts )
			.PartOf( "framegen.priority" );

		a.Choice( "framegen.motion_version", "Motion version",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return IndexOf( s_Settings.framegen.motion_version, kMotionKeys, 9, 0 ); },
				[]( int n ) { EnsureConfigLoaded(); s_Settings.framegen.motion_version = kMotionKeys[ ClampIdx( n, 8 ) ]; PersistAndPush(); } ),
			kMotionOptions, std::size( kMotionOptions ) )
			.Picture( ui::PictureKind::Cost )
			.Brief( "Which method makes them" )
			.Short( "How the frames in between are made. Switching shows real frames for an instant. "
			        "V3.5, V4, the hybrids and Learned are experimental." )
			.Help( "V2 is a newer, experimental way of making the in-between frames: it bends the "
			       "picture along the motion and stretches it over gaps instead of falling back to "
			       "the real frame spot by spot, and it is cheaper on the GPU. The delay is the same "
			       "as V1. It works in every game format, HDR and 10-bit included; a GPU without the "
			       "shader features it needs stays on V1 (the Status line says why). Switching shows "
			       "real frames for an instant. Motion blur follows this and Quality unless you turn "
			       "off its \"Use Frame generation's settings\" switch; then, while Motion blur is "
			       "on, its own two settings are used instead. V3: fills areas that one of the two "
			       "frames hides and never keeps patches of a real frame; smears where it is unsure; "
			       "costs about three times V1. V3 Hybrid: Motion version 3 with a learned blend "
			       "(experimental). V3.5 (experimental): V3 with improved motion detection: smoother, "
			       "connected motion, fewer wrong vectors on flat surfaces, camera turns and zooms; "
			       "about 0.5 ms more per frame pair at 1080p. V3.5 Hybrid: V3.5 with the learned "
			       "blend. The first switch to either may stall for a moment. V4 (experimental): a "
			       "new way of finding the motion, with V3's picture generation on top; about a third "
			       "less GPU time than V3.5 at 2x on Quality. V4 Hybrid: V4 with the learned blend. "
			       "The first switch to either may stall for a moment. Where V4 cannot run, V3 runs "
			       "instead and the Status line says so. Learned is an experimental, opt-in "
			       "estimator: a small neural network finds the motion instead of V1's search, then "
			       "V1 makes the picture. It costs several times V1's GPU time (1080p 2x on an RX "
			       "7900 XTX: about 1.4 ms, V1 0.3 ms) ; the Quality row's "
			       "Performance takes about a quarter off that. Static HUD text over moving scenery can "
			       "still get a little torn; the Zero-motion test (shown with Expert settings on) "
			       "fixes most of it. Two identical frames are left alone. If it cannot run the "
			       "Status line says why and V1 runs." )
			.Default( 0 )
			.Keywords( "frame generation motion version v1 v2 v3 v3.5 v4 v4.0 hybrid learned neural network ml net morph interpolation algorithm experimental fluid smear" );

		a.Choice( "framegen.v4_edge_detection", "Advanced edge detection",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return IndexOf( s_Settings.framegen.v4_edge_detection, fghost::kV4EdgeKeys, fghost::kV4EdgesMax + 1, 0 ); },
				[]( int n ) { EnsureConfigLoaded(); s_Settings.framegen.v4_edge_detection = fghost::kV4EdgeKeys[ ClampIdx( n, fghost::kV4EdgesMax ) ]; PersistAndPush(); } ),
			kEdgeOptions, std::size( kEdgeOptions ) )
			.Dropdown()   // beside segments the name would be cut off
			.Picture( ui::PictureKind::Cost )
			.Brief( "Keeps your character whole" )
			.Short( "For fast camera turns in third-person games. Performance keeps your character whole; Quality also "
			        "cleans the background around it. Not the Quality row, which sets how finely motion is calculated." )
			.TextsWhen( []
				{
					EnsureConfigLoaded();
					const config::FrameGenSettings &f = s_Settings.framegen;
					return fghost::V4EdgesEffective( f.motion_version, f.v4_edge_detection, f.v4_quality_unlock ) == 2;   // Quality runs
				},
				"Can break up fine details",
				"Quality follows edges very closely and can get too close to fine details. If the HUD or thin parts break up, "
				"go back to Performance." )
			.Help( "For fast camera turns in third-person games, where parts of your character can dissolve or turn blocky. "
			       "Off: V4 as it is. Performance: your character stays whole much more often, for little more GPU time. "
			       "Quality: also a cleaner background around it, for more GPU time and memory; it is made for V4 Hybrid. "
			       "Quality follows edges very closely: if the HUD or thin parts break up, go back to Performance. "
			       "Experimental. Not the Quality row, which sets how finely motion is calculated." )
			.Default( 0 )
			.Keywords( "frame generation v4 advanced edge detection third person character figure camera turn outline halo "
			           "background performance quality off experimental" )
			.ShownWhen( V4AllEdgesRow );

		// Plain V4's form of the same setting: Off and Performance as a switch. A stored higher choice shows as on and is only
		// written over when the user turns the switch.
		a.Switch( "framegen.v4_edges_switch", "Advanced edge detection",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return fghost::V4EdgesEffective( "v4", s_Settings.framegen.v4_edge_detection, false ) != 0; },
				[]( bool b )
				{
					EnsureConfigLoaded();
					if ( b == ( fghost::V4EdgesEffective( "v4", s_Settings.framegen.v4_edge_detection, false ) != 0 ) )
						return;
					s_Settings.framegen.v4_edge_detection = fghost::kV4EdgeKeys[ b ? 1 : 0 ];
					PersistAndPush();
				} ) )
			.Key( "framegen.v4_edge_detection" )
			.Picture( ui::PictureKind::Cost )
			.Brief( "Keeps your character whole" )
			.Help( "For fast camera turns in third-person games: V4 remembers what moves with the camera, so your character "
			       "stays whole much more often, for little more GPU time. V4 Hybrid also offers Quality." )
			.Default( false )
			.Keywords( "frame generation v4 advanced edge detection third person character figure camera turn outline halo "
			           "performance experimental" )
			.ShownWhen( V4EdgeSwitchRow );

		a.Switch( "framegen.v4_quality_unlock", "Quality with V4",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.v4_quality_unlock; },
				[]( bool b )
				{
					EnsureConfigLoaded();
					const ui::Entry *pSelected = ui::shell::SelectedEntry();
					const bool bOnEdges = pSelected && pSelected->Id() == V4EdgesRowId();
					s_Settings.framegen.v4_quality_unlock = b;
					PersistAndPush();
					// The row this switch belongs to is the other one now: it stays selected.
					if ( bOnEdges )
						ui::shell::Select( ui::shell::Reg().FindEntry( V4EdgesRowId() ) );
				} ) )
			.Brief( "Made for V4 Hybrid" )
			.Help( "Quality is made for V4 Hybrid; with V4 it can leave ghosts around moving figures in fast turns." )
			.Default( false )
			.Keywords( "frame generation v4 advanced edge detection quality unlock ghosts" )
			.ShownWhen( V4PlainSelected )
			.PartOf( []{ return std::string( V4EdgesRowId() ); } );

		a.Choice( "framegen.v3_hybrid_variant", "Hybrid variant",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return std::max( 1, fghost::HybridBlendFromKey( s_Settings.framegen.v3_hybrid_variant ) ) - 1; },
				[]( int n ) { EnsureConfigLoaded(); s_Settings.framegen.v3_hybrid_variant = fghost::HybridKey( ClampIdx( n, fghost::kHybridBlendMax - 1 ) + 1 ); PersistAndPush(); } ),
			VariantOptions().data(), VariantOptions().size() )
			.Picture( ui::PictureKind::Live )
			.Brief( "Smoother, or steadier" )
			.Short( "Fluidity is sharper but can show double edges. Consistency has fewer of them and "
			        "is a little softer. Experimental, judge by eye." )
			.Help( "Fluidity: sharper, can show double contours at edges. Consistency: fewer double "
			       "contours at edges, a little softer. Both are experimental; judge them by eye. Takes effect at once. "
			       "Under V3 and V3.5 it has no effect while Detail from one frame is on." )
			.Default( 0 )
			.Segmented()
			.Keywords( "frame generation v3 v4 hybrid variant learned blend fluidity consistency experiment compare" )
			.ShownWhen( HybridSelected )
			.PartOf( "framegen.motion_version" )
			.OnRow();

		a.Choice( "framegen.quality", "Quality",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return IndexOf( s_Settings.framegen.quality, kQualityKeys, 2, 0 ); },
				[]( int n ) { EnsureConfigLoaded(); s_Settings.framegen.quality = kQualityKeys[ ClampIdx( n, 1 ) ]; PersistAndPush(); } ),
			kQualityOptions, std::size( kQualityOptions ) )
			.Picture( ui::PictureKind::Cost )
			.Brief( "Performance is cheaper" )
			.Short( "Performance costs roughly half and is a little less clean; thin, fast detail can "
			        "get lost." )
			.TextsWhen( []{ EnsureConfigLoaded(); return s_Settings.framegen.motion_version == "learned"; },
				"Performance uses half precision",
				"Performance runs the network at half precision: about a quarter less time (1.1 "
				"instead of 1.4 ms at 1080p) and half the memory, hardly visible." )
			.Help( "Quality is the default look; Performance is cheaper on the GPU and a little "
			       "less clean. Motion version V1: Performance estimates motion at a quarter "
			       "resolution and can miss thin, fast detail (roughly 35-50% cheaper; 1440p 2x: "
			       "0.50 -> 0.25 ms per game frame, RX 7900 XTX); switching pauses the picture for "
			       "an instant. Motion version V2: Quality works out a motion value for every pixel "
			       "and keeps the side of the picture that is still visible at edges, Performance "
			       "is a simpler warp, a little less clean around moving edges (1080p 2x, RX 7900 "
			       "XTX: V1 0.30, V2 Quality 0.24, V2 Performance 0.14 ms per game frame); "
			       "switching does not interrupt the picture. Motion versions V3 and V4: Performance "
			       "estimates motion at a quarter resolution instead of half. Learned: Quality runs "
			       "the network at full precision, Performance at half precision: half the memory "
			       "and about a quarter less GPU time (1080p 2x: about 1.1 ms instead of 1.4) for a "
			       "tiny, hardly visible difference; the resolution stays the same." )
			.Segmented()
			.Default( 0 )
			.Keywords( "frame generation quality performance cost gpu motion estimation v2 mode learned precision half full fp16 fp32 float memory" );

		a.Switch( "framegen.expert", "Expert settings",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.expert; },
				[]( bool b ) { EnsureConfigLoaded(); s_Settings.framegen.expert = b; PersistAndPush(); } ) )
			.Picture( ui::PictureKind::Live )
			.Brief( "Fine tuning of the Motion version" )
			.Short( "Fine tuning of the chosen Motion version. While it is off the defaults are used, "
			        "your own values are kept. Point at a name to read what it does." )
			.Help( "Shows the tuning settings of the selected Motion version. While it is off they are "
			       "hidden and their defaults are used; your own values are kept and apply again when "
			       "you turn it back on." )
			.Default( false )
			.Keywords( "frame generation expert advanced tuning settings options experimental hidden show" );

		a.Switch( "framegen.debug", "Debug options",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.debug; },
				[]( bool b ) { EnsureConfigLoaded(); s_Settings.framegen.debug = b; PersistAndPush(); } ) )
			.Picture( ui::PictureKind::DebugViews )
			.Brief( "Test views and numbers" )
			.Short( "Test views and numbers. While it is off all of them are off, your choices are "
			        "kept." )
			.Help( "Shows test views and readouts for judging frame generation, in the Debug group "
			       "at the bottom. Everything in that group is off while this is off; your own "
			       "choices there are kept and apply again when you turn it back on." )
			.Default( false )
			.Keywords( "frame generation debug options test views readouts stats only generated hidden show" );

		a.Group( "Artifact protection" );
		a.GroupColumn( 0 );

		// Motion guard (2026-11-20; moved here, out of Expert settings, and back to Off by default 2026-11-23): shown
		// while V3 is selected, directly above Artifact safety. `Why:` the user: "Also show the V3 motion guard not
		// under the expert settings. Make it off by default and show it above the artifact safety, while V3 is
		// selected (otherwise, hide it)".
		a.Choice( "framegen.v3_guard", "Motion guard",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return IndexOf( s_Settings.framegen.v3_guard, kGuardKeys, 3, 0 ); },
				[]( int n ) { EnsureConfigLoaded(); s_Settings.framegen.v3_guard = kGuardKeys[ ClampIdx( n, 2 ) ]; PersistAndPush(); } ),
			kGuardOptions, std::size( kGuardOptions ) )
			.Picture( ui::PictureKind::Cost )
			.Brief( "Checks the motion of V3" )
			.Short( "Experimental. Guard lets V2's search correct V3 and removes some large errors. "
			        "V2 motion removes more, but loses V3's strength in fast motion. Both cost about "
			        "0.3 ms per real frame. Only with V3." )
			.Help( "Experiment. Off (default): Motion version 3 alone. Guard: V2's motion search also runs "
			       "and corrects V3 where V2 matches the two frames clearly better. Reduces some large "
			       "artifacts (objects held in front of a moving background, frame edges); does not fix a "
			       "radar or minimap. About +0.34 ms per real frame and 14 MiB. V2 motion: V2's motion "
			       "everywhere, V3's picture generation on top. Removes more of V3's large artifacts but "
			       "loses V3's advantage on fast motion (looks like V2 there). About +0.31 ms per real "
			       "frame. While it is not Off, the Motion search rows and Search penalty act on it. "
			       "Only used while Motion version is V3." )
			.Segmented()
			.Default( 0 )
			.Keywords( "frame generation v3 motion guard v2 motion artifacts experiment large artifacts" )
			.ShownWhen( ShowGuardRow )
			.LeadsTo( "framegen.motion_version" );

		a.Switch( "framegen.safety", "Artifact safety",
			ui::AnyBind::Of<bool>(
				SafetyOn,
				[]( bool b )
				{
					EnsureConfigLoaded();
					config::FrameGenSettings &f = s_Settings.framegen;
					if ( b == ( f.safety != "off" ) )
						return;
					if ( b )
						f.safety = f.safety_level;
					else
					{
						f.safety_level = f.safety;
						f.safety = "off";
					}
					PersistAndPush();
				} ) )
			.Picture( ui::PictureKind::Ramp )
			.Brief( "Real frame for bad spots" )
			.Short( "Where a made frame goes wrong, the real frame shows instead. The level High does "
			        "it early, Very low late. Off is smoothest, but fast flicks smear." )
			.Help( "Decides when a pixel the motion estimate got wrong falls back to the real frame. "
			       "Each level sets the mismatch range (0-255 levels) between fully interpolated and "
			       "fully real: High 8-28, Default 12-40, Low 16-56, Very low 40-68 (smoothest ramp, ghosts "
			       "more where the motion is wrong). All four also show the real "
			       "frame when more than 15% of the picture is untrusted or on a scene cut. Off "
			       "never falls back: smoothest, but expect smearing on fast flicks and blended "
			       "scene cuts. The V3 and V4 Motion versions have no mismatch ranges (they have "
			       "their own Smear and Unsure settings): for them only Off matters, which stops "
			       "their failed-estimate fallback." )
			.FromSettings( []( const config::Settings &s ) { return ui::Value{ s.framegen.safety != "off" }; } )
			.Default( true )
			.Keywords( "frame generation artifact safety artefacts ghosting trust fallback" )
			.NoEffectWhen( []{ return HasSafetyLevels() ? std::string() : MotionLabel() + " has no levels, only on and off."; } );

		// The level behind the switch: the switch keeps it in framegen.safety_level while it is off.
		a.Choice( "framegen.safety.level", "Level",
			ui::AnyBind::Of<int>(
				[]
				{
					EnsureConfigLoaded();
					const config::FrameGenSettings &f = s_Settings.framegen;
					return IndexOf( f.safety != "off" ? f.safety : f.safety_level, kSafetyKeys, 5, 1 );
				},
				[]( int n )
				{
					EnsureConfigLoaded();
					config::FrameGenSettings &f = s_Settings.framegen;
					( f.safety != "off" ? f.safety : f.safety_level ) = kSafetyKeys[ ClampIdx( n, 4 ) ];
					PersistAndPush();
				} ),
			kSafetyOptions, std::size( kSafetyOptions ) )
			.PartOf( "framegen.safety" )
			.OnRow()
			.ShownWhen( HasSafetyLevels )
			.Picture( ui::PictureKind::Ramp )
			.Brief( "High switches early, Very low late" )
			.Short( "High shows the real frame early, Very low late." )
			.Help( "Decides when a pixel the motion estimate got wrong falls back to the real frame. Each "
			       "level sets the mismatch range (0-255 levels) between fully interpolated and fully real: "
			       "High 8-28, Default 12-40, Low 16-56, Very low 40-68 (smoothest ramp, ghosts more where "
			       "the motion is wrong)." )
			.FromSettings( []( const config::Settings &s ) { return ui::Value{ IndexOf( s.framegen.safety != "off" ? s.framegen.safety : s.framegen.safety_level, kSafetyKeys, 5, 1 ) }; } )
			.Default( 1 )
			.Key( "framegen.safety_level" )
			.Keywords( "frame generation artifact safety level strength" )
			.DisabledUnless( SafetyOn, "Artifact safety is off" );

		a.Switch( "framegen.hud_protection", "Static HUD protection",
			ui::AnyBind::Of<bool>(
				HudProtectionOn,
				[]( bool b )
				{
					EnsureConfigLoaded();
					config::FrameGenSettings &f = s_Settings.framegen;
					if ( b == ( f.hud_protection != "off" ) )
						return;
					if ( b )
						f.hud_protection = f.hud_protection_level;
					else
					{
						f.hud_protection_level = f.hud_protection;
						f.hud_protection = "off";
					}
					PersistAndPush();
				} ) )
			.Picture( ui::PictureKind::UiBox )
			.Brief( "Keeps fixed text steady" )
			.Short( "Holds still text, bars and lists steady. The level Strong holds harder, but can "
			        "keep slow motion near them back. It does not make them exact, UI protection "
			        "does." )
			.Help( "A soft bias towards \"stay put\" when frames are generated, so a motionless "
			       "or see-through HUD wobbles less. It only nudges the motion estimate: it "
			       "cannot make a HUD pixel-exact (that is UI protection below). Strong "
			       "can hold back genuinely slow motion near the HUD. Under Motion version 3 it "
			       "steadies fixed overlays (text, lists, panels) against fast scene motion and "
			       "does not affect slow movement. Strong holds overlays harder but can cost a "
			       "little picture quality in busy scenes; it does not fix a radar or minimap "
			       "whose map itself moves. V4 uses this setting too, in its own way; its effect "
			       "there is untested." )
			.FromSettings( []( const config::Settings &s ) { return ui::Value{ s.framegen.hud_protection != "off" }; } )
			.Default( true )
			.Keywords( "frame generation static hud protection ui wobble see-through" )
			.NoEffectWhen( []{ EnsureConfigLoaded(); return V4InForce() ? std::string( "Not tested with V4 yet." ) : std::string(); } );

		// The level behind the switch: the switch keeps it in framegen.hud_protection_level while it is off.
		a.Choice( "framegen.hud_protection.level", "Level",
			ui::AnyBind::Of<int>(
				[]
				{
					EnsureConfigLoaded();
					const config::FrameGenSettings &f = s_Settings.framegen;
					return IndexOf( f.hud_protection != "off" ? f.hud_protection : f.hud_protection_level, kHudKeys, 3, 2 );
				},
				[]( int n )
				{
					EnsureConfigLoaded();
					config::FrameGenSettings &f = s_Settings.framegen;
					( f.hud_protection != "off" ? f.hud_protection : f.hud_protection_level ) = kHudKeys[ ClampIdx( n, 2 ) ];
					PersistAndPush();
				} ),
			kHudOptions, std::size( kHudOptions ) )
			.PartOf( "framegen.hud_protection" )
			.OnRow()
			.Picture( ui::PictureKind::UiBox )
			.Brief( "Strong holds harder" )
			.Short( "Strong holds harder, but can keep slow motion near the HUD back." )
			.Help( "Strong holds overlays harder, but can hold back genuinely slow motion near the HUD and "
			       "cost a little picture quality in busy scenes." )
			.FromSettings( []( const config::Settings &s ) { return ui::Value{ IndexOf( s.framegen.hud_protection != "off" ? s.framegen.hud_protection : s.framegen.hud_protection_level, kHudKeys, 3, 2 ) }; } )
			.Default( 2 )
			.Key( "framegen.hud_protection_level" )
			.Keywords( "frame generation static hud protection level strength" )
			.DisabledUnless( HudProtectionOn, "Static HUD protection is off" );

		a.Choice( "framegen.ui_protection", "UI protection",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return IndexOf( s_Settings.framegen.ui_protection, kUiKeys, 5, 1 ); },
				[]( int n ) { EnsureConfigLoaded(); s_Settings.framegen.ui_protection = kUiKeys[ ClampIdx( n, 4 ) ]; PersistAndPush(); } ),
			kUiOptions, std::size( kUiOptions ) )
			.Picture( ui::PictureKind::UiBox )
			.Brief( "Keeps the crosshair exact" )
			.Short( "Keeps a still crosshair exact, or with Whole screen everything that stands "
			        "still. The V2 kinds are for thin things like text and lines, not for wide "
			        "panels. See-through or changing parts cannot be protected." )
			.Help( "Keeps a still crosshair in the middle of the screen pixel-exact. Crosshair V2 "
			       "only protects pixels that stay still and stand out from what is behind them, "
			       "never pastes over moving content and has no fill-in step, so the specks and "
			       "moving patterns around the crosshair are gone, and a moving background no "
			       "longer drags a copy of it along, so no second crosshair while panning (an "
			       "opaque, unchanging crosshair only). Crosshair is the older method, kept to compare. Whole screen does the "
			       "older method for every solid still HUD element too (minimap, ammo, text), at "
			       "a small extra cost. Whole screen V2 uses Crosshair V2's method on the whole "
			       "picture; it costs more GPU time than the other modes. The V2 modes protect thin elements "
			       "(crosshairs, text, lines) but not wide solid panels; Whole screen protects solid "
			       "panels but can miss thin lines over a moving picture. None can protect see-through or changing UI. Off for "
			       "racing games or anything without a fixed HUD. Select this row or the box size "
			       "to see what lies under the box. While Mouse warp is on, Crosshair V2 is used "
			       "whatever is chosen here (your choice is kept); Whole screen V2 stays as it is." )
			.Default( 1 )
			.Keywords( "frame generation ui protection crosshair v2 hud whole screen minimap static pixel exact specks artifacts" );

		a.Slider( "framegen.ui_box_height", "Crosshair box size",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return BoxPx( s_Settings.framegen.ui_box_height ); },
				[]( int n ) { EnsureConfigLoaded(); SetBoxPx( n ); PersistAndPush(); } ) )
			.PartOf( "framegen.ui_protection" )
			.OnRow( " box" )
			.BigSlider()
			.Picture( ui::PictureKind::UiBox )
			.Brief( "Where it looks" )
			.Short( "The square in the middle where the crosshair is looked for, in pixels of the "
			        "game. It must cover the whole crosshair; a bit more room does no harm." )
			.Help( "The side of the square in the middle of the screen where frame generation looks for "
			       "the crosshair, in pixels of the game, up to 20 % of the height of your display. It "
			       "should cover the crosshair's solid pixels; protection reaches a pixel or two beyond "
			       "its edge, so the soft rim may stick out, and a bit of extra room is harmless. If the "
			       "resolution of the game changes, the box changes with it." )
			.RangeFrom( []{ return ui::Entry::LiveRange{ 8.0f, (float)BoxPxMax(), BoxPx( config::FrameGenSettings{}.ui_box_height ) }; } )
			.Step( 1.0f ).Unit( "px" )
			.Keywords( "frame generation ui protection crosshair box size area percent height pixels specks" )
			.ShownWhen( ShowBoxRow );

		a.Group( "Pausing and limits" );
		a.GroupColumn( 1 );

		a.Switch( "framegen.pause_at_refresh", "Pause at refresh rate",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.pause_at_refresh; },
				[]( bool b ) { EnsureConfigLoaded(); s_Settings.framegen.pause_at_refresh = b; PersistAndPush(); } ) )
			.Brief( "Stops when the game is fast enough" )
			.Short( "Stops making frames once the game alone reaches your refresh rate. Turn it off "
			        "with tearing or in a window. Has no effect with Dynamic." )
			.Help( "Only for the fixed multipliers (2× to 8×); with Dynamic this switch has no effect "
			       "and the target is used as set. On: frame generation stops once the game alone "
			       "reaches your refresh rate, so the GPU does no pointless work. Off: it keeps "
			       "generating above your refresh rate (e.g. 800 fps): useful with tearing or in a "
			       "desktop window, where only the newest frame is shown; it costs GPU time, and on a "
			       "real display without tearing it cannot go past the refresh rate." )
			.Default( true )
			.Keywords( "frame generation pause refresh rate stop cap limit above uncapped tearing multiplier" )
			.NoEffectWhen( []{ return TargetMode() ? std::string( "Changes nothing with Dynamic." ) : std::string(); } );

		a.Switch( "framegen.pause_when_cursor_visible", "Pause while cursor visible",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.pause_when_cursor_visible; },
				[]( bool b ) { EnsureConfigLoaded(); s_Settings.framegen.pause_when_cursor_visible = b; PersistAndPush(); } ) )
			.Brief( "Keeps menus clean" )
			.Short( "Shows only real frames while the game shows a mouse cursor, so menus stay clean." )
			.Help( "Shows the game's real frames while its mouse cursor is visible, so menus and "
			       "settings screens do not get interpolation artifacts. Generation resumes by "
			       "itself when the cursor hides again." )
			.Default( false )
			.Keywords( "frame generation pause cursor mouse visible menu settings artifacts" );

		a.Switch( "framegen.gpu_limit", "Limit to GPU speed",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.gpu_limit; },
				[]( bool b ) { EnsureConfigLoaded(); s_Settings.framegen.gpu_limit = b; PersistAndPush(); } ) )
			.Brief( "The game keeps its speed" )
			.Short( "Makes fewer frames when the graphics card cannot keep up, so the game keeps its "
			        "speed. Off: always the chosen rate, even if the game gets slower." )
			.Help( "On: when frame generation takes too much of the GPU it lowers the output rate, "
			       "and as a last resort shows only real frames, so the game itself keeps its frame "
			       "rate. Off: always generate at the chosen rate, even if that slows the game down." )
			.Default( false )
			.Keywords( "frame generation limit gpu speed cost guard keep up slow lower output rate pass through" );

		a.GroupColumn( 1 );

		reg.Report( []( ui::Area &a )
		{
			a.Facts( "framegen.status", "Frame generation", []
			{
				EnsureConfigLoaded();
				const fghost::PacingStatus ps = fghost::GetPacingStatus();
				return std::string( !s_Settings.framegen.enabled ? "off" : ps.valid && ps.activeN >= 2 ? "generating" : "real frames only" );
			} )
				.Live( "now", []
				{
					EnsureConfigLoaded();
					return ui::Fact{ "", StatusLine( s_Settings.framegen, fghost::GetPacingStatus(), fghost::GetRenderStatus() ) };
				} )
				.Brief( "What it does right now" )
				.Short( "What frame generation does right now, or why it shows only real frames." )
				.Help( "What frame generation is doing right now, or why it is passing real frames "
				       "through: the game already reaching the refresh rate or target, a GPU too slow "
				       "to keep up, variable refresh, or HDR / 10-bit content. When the GPU is the "
				       "limit it generates fewer frames before giving up. MangoHud with output timing "
				       "shows the presented rate; this fork's HUD shows the game rate, the "
				       "presented rate, or both, per its FPS shown choice (Game / Output / Both)." )
				.Keywords( "frame generation status fps presented delay latency reason" );
		} );

		a.Group( "Learned motion" );
		a.GroupColumn( 1 );


		a.Switch( "framegen.learned_zero_test", "Zero-motion test",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.learned_zero_test; },
				[]( bool b ) { EnsureConfigLoaded(); s_Settings.framegen.learned_zero_test = b; PersistAndPush(); } ) )
			.Picture( ui::PictureKind::Live )
			.Brief( "Finds what stands still" )
			.Short( "Treats a spot as still when that fits as well as the motion the network found. "
			        "Fixes most dragged text and HUD, for almost no cost." )
			.Help( "On: wherever keeping a spot still fits the two real frames as well as the "
			       "network's motion, that spot is treated as not moving. This fixes most of the "
			       "warped, dragged static text and HUD (money counters, menu titles). It costs "
			       "almost nothing (about 0.006 ms at 1080p). Off: the network's raw motion, for "
			       "comparing. Only used while Motion version is Learned." )
			.Default( true )
			.Keywords( "frame generation learned zero motion test still static hud text warp experimental" )
			.ShownWhen( ShowLearnedRows )
			.PartOf( "framegen.expert" )
			.DisabledUnless( ExpertOn, "Expert settings is off" )
			.LeadsTo( ExpertGate );

		a.Switch( "framegen.learned_static_guard", "Static guard",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.learned_static_guard; },
				[]( bool b ) { EnsureConfigLoaded(); s_Settings.framegen.learned_static_guard = b; PersistAndPush(); } ) )
			.Picture( ui::PictureKind::Live )
			.Brief( "Keeps still areas still" )
			.Short( "Still areas show a plain mix of the two real frames and stay clean. Costs about "
			        "0.05 ms per new frame." )
			.Help( "On: where both real frames are the same and the motion there is small, the "
			       "in-between frame shows a plain blend of the two real frames instead of the "
			       "network's picture, so still areas stay clean. It costs one extra full-screen "
			       "pass per generated frame (about 0.05 ms at 1080p). It does not repair a HUD "
			       "that sits on fast-moving scenery. Off by default. Only used while Motion "
			       "version is Learned." )
			.Default( false )
			.Keywords( "frame generation learned static guard still blend time mix clean experimental" )
			.ShownWhen( ShowLearnedRows )
			.PartOf( "framegen.expert" )
			.DisabledUnless( ExpertOn, "Expert settings is off" )
			.LeadsTo( ExpertGate );

		a.Group( "Motion version 3 and 4" );
		a.GroupColumn( 1 );

		a.Slider( "framegen.v3_smear", "Smear",
			ui::AnyBind::Of<float>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.v3_smear; },
				[]( float fl )
				{
					EnsureConfigLoaded();
					s_Settings.framegen.v3_smear = std::clamp( std::round( fl * 20.0f ) / 20.0f, 0.0f, 1.0f );
					PersistAndPush();
				} ) )
			.Picture( ui::PictureKind::Live )
			.Brief( "Where it is unsure" )
			.Short( "How strongly unsure spots are smeared along the motion. 0 is sharper, but a "
			        "wrong spot then shows as a sharp ghost." )
			.Help( "How strongly the picture is smeared along the motion where the estimate is "
			       "unsure. 0 does not smear: sharper, but a wrong spot then shows as a sharp ghost. "
			       "V4 applies it only to spots that clearly failed, and also adds a short blur of "
			       "its own where the motion is uncertain; this setting scales that blur too, and "
			       "0 turns it off. "
			       "Used by the V3 and V4 Motion versions." )
			.Range( 0.0f, 1.0f ).Step( 0.05f )
			.Default( 0.35f )
			.Keywords( "frame generation v3 v4 v4.0 smear blur unsure motion ghost sharp" )
			.ShownWhen( ShowV3Rows )
			.PartOf( "framegen.expert" )
			.DisabledUnless( ExpertOn, "Expert settings is off" )
			.LeadsTo( ExpertGate );

		a.Slider( "framegen.v3_occl_soft", "Occlusion softness",
			ui::AnyBind::Of<float>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.v3_occl_soft; },
				[]( float fl )
				{
					EnsureConfigLoaded();
					s_Settings.framegen.v3_occl_soft = std::clamp( std::round( fl * 20.0f ) / 20.0f, 0.25f, 4.0f );
					PersistAndPush();
				} ) )
			.Picture( ui::PictureKind::Live )
			.Brief( "Edges of hidden areas" )
			.Short( "How soft the edge is where something hides behind a moving object. Higher is "
			        "softer." )
			.Help( "How soft the decision is about areas that one of the two real frames hides "
			       "(behind a moving object). Higher is a softer, more one-sided transition at the "
			       "edge of such an area. Used by the V3 and V4 Motion versions." )
			.Range( 0.25f, 4.0f ).Step( 0.05f )
			.Default( 1.0f )
			.Keywords( "frame generation v3 v4 v4.0 occlusion softness hidden edge disocclusion" )
			.ShownWhen( ShowV3Rows )
			.PartOf( "framegen.expert" )
			.DisabledUnless( ExpertOn, "Expert settings is off" )
			.LeadsTo( ExpertGate );

		a.Slider( "framegen.v3_unsure", "Unsure sensitivity",
			ui::AnyBind::Of<float>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.v3_unsure; },
				[]( float fl )
				{
					EnsureConfigLoaded();
					s_Settings.framegen.v3_unsure = std::clamp( std::round( fl * 20.0f ) / 20.0f, 0.25f, 4.0f );
					PersistAndPush();
				} ) )
			.Picture( ui::PictureKind::Live )
			.Brief( "When a spot counts as unsure" )
			.Short( "Higher trusts worse matches: less smearing, more risk of wrong spots." )
			.Help( "How readily a spot counts as unsure. Higher trusts worse matches: less "
			       "smearing, more risk of wrong spots. Used by the V3 and V4 Motion versions." )
			.Range( 0.25f, 4.0f ).Step( 0.05f )
			.Default( 1.0f )
			.Keywords( "frame generation v3 v4 v4.0 unsure sensitivity trust match smear" )
			.ShownWhen( ShowV3Rows )
			.PartOf( "framegen.expert" )
			.DisabledUnless( ExpertOn, "Expert settings is off" )
			.LeadsTo( ExpertGate );

		a.Slider( "framegen.v3_scene_cut", "Scene cut threshold",
			ui::AnyBind::Of<float>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.v3_scene_cut; },
				[]( float fl )
				{
					EnsureConfigLoaded();
					s_Settings.framegen.v3_scene_cut = std::clamp( std::round( fl * 20.0f ) / 20.0f, 0.0f, 4.0f );
					PersistAndPush();
				} ) )
			.Picture( ui::PictureKind::Live )
			.Brief( "When a cut counts as a cut" )
			.Short( "Shows a real frame when two frames differ this much. On fast motion that looks "
			        "like lag. 0 means never." )
			.Help( "0 = Never (default). Above 0, a real frame is shown instead of generated ones "
			       "when two frames differ this much; on fast motion that looks like lag. Used by "
			       "the V3 and V4 Motion versions." )
			.Range( 0.0f, 4.0f ).Step( 0.05f )
			.Default( 0.0f )
			.ZeroMeans( "Never" )
			.Keywords( "frame generation v3 v4 v4.0 scene cut threshold histogram cut transition" )
			.ShownWhen( ShowV3Rows )
			.PartOf( "framegen.expert" )
			.DisabledUnless( ExpertOn, "Expert settings is off" )
			.LeadsTo( ExpertGate );

		a.Switch( "framegen.v3_colour_window", "Colour-weighted matching",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.v3_colour_window; },
				[]( bool b ) { EnsureConfigLoaded(); s_Settings.framegen.v3_colour_window = b; PersistAndPush(); } ) )
			.Picture( ui::PictureKind::Live )
			.Brief( "Uses colour to find motion" )
			.Short( "Experimental. Uses colour to find motion. Can sharpen coloured moving things, "
			        "can break areas next to flat dark ones. +0.05 ms." )
			.Help( "Experiment: weights the motion search by colour similarity. Can sharpen clearly "
			       "coloured moving objects; can break areas next to flat dark regions. +0.05 ms." )
			.Default( false )
			.Keywords( "frame generation v3 colour color weighted matching window motion search experiment" )
			.ShownWhen( ShowV3OnlyRows )
			.PartOf( "framegen.expert" )
			.DisabledUnless( ExpertOn, "Expert settings is off" )
			.AlsoDisabledUnless( []{ EnsureConfigLoaded(); return !V35InForce(); }, "Not used by V3.5" )
			.LeadsTo( ExpertGate );

		a.Switch( "framegen.v3_detail_split", "Detail from one frame",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.v3_detail_split; },
				[]( bool b ) { EnsureConfigLoaded(); s_Settings.framegen.v3_detail_split = b; PersistAndPush(); } ) )
			.Picture( ui::PictureKind::Live )
			.Brief( "Crisper texture and text" )
			.Short( "Experimental. Takes fine detail from one frame only: slightly crisper texture "
			        "and text. +0.06 ms per new frame." )
			.Help( "Experiment: blends only the coarse picture and takes fine detail from one frame. "
			       "Slightly crisper texture and text. +0.06 ms per generated frame." )
			.Default( false )
			.Keywords( "frame generation v3 detail split one frame texture text sharp crisp experiment" )
			.ShownWhen( ShowV3OnlyRows )
			.PartOf( "framegen.expert" )
			.DisabledUnless( ExpertOn, "Expert settings is off" )
			.LeadsTo( ExpertGate );

		a.Group( "Motion search" );
		a.GroupColumn( 1 );

		a.Slider( "framegen.search_radius", "Search radius",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.search_radius; },
				[]( int n ) { EnsureConfigLoaded(); s_Settings.framegen.search_radius = std::clamp( n, 1, 12 ); PersistAndPush(); } ) )
			.Picture( ui::PictureKind::Live )
			.Brief( "How far it looks" )
			.Short( "How far each step of the search looks. More follows faster motion and costs "
			        "time: 12 instead of 2 can take four times as long." )
			.Help( "How far the motion search looks around its guess at each step, in pixels of "
			       "the motion map, 1 to 12. A larger radius follows faster motion between two real "
			       "frames. Above 6 a wider, slower search runs. Large values cost GPU time and can "
			       "make frame generation lower its output rate: 12 / 12 / 16 at 1080p measured 1.29 ms "
			       "per game frame in V1 against 0.29 ms at the defaults (this fork's V1 budget at 1080p "
			       "is 0.33 ms). Motion versions V1 and V2, and V3 while Motion guard is on; Learned motion and V3 with the guard off ignore it." )
			.Range( 1.0f, 12.0f ).Step( 1.0f )
			.Default( 2 )
			.Keywords( "frame generation expert motion search radius reach fast motion vectors v1 v2" )
			.ShownWhen( ShowRadiusRows )
			.PartOf( "framegen.expert" )
			.DisabledUnless( ExpertOn, "Expert settings is off" )
			.LeadsTo( ExpertGate );

		a.Slider( "framegen.search_radius_top", "Search radius (coarsest level)",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.search_radius_top; },
				[]( int n ) { EnsureConfigLoaded(); s_Settings.framegen.search_radius_top = std::clamp( n, 1, 12 ); PersistAndPush(); } ) )
			.Picture( ui::PictureKind::Live )
			.Brief( "For the fastest movement" )
			.Short( "The same for the smallest picture. It sets the fastest motion that can be found. "
			        "Above 6 it gets slow." )
			.Help( "The search radius on the smallest, coarsest picture of the motion search, 1 to "
			       "12. It sets the longest motion that can be found: each finer level doubles it. "
			       "Defaults 2 and 6 reach about 250 pixels between two real frames at 1080p. Above 6 "
			       "the wider search runs; large values cost GPU time and can make frame generation "
			       "lower its output rate (see Search radius). Motion versions V1 and V2, and V3 "
			       "while Motion guard is on; Learned motion and V3 with the guard off ignore it." )
			.Range( 1.0f, 12.0f ).Step( 1.0f )
			.Default( 6 )
			.Keywords( "frame generation expert motion search radius coarsest top level reach long vectors v1 v2" )
			.ShownWhen( ShowRadiusRows )
			.PartOf( "framegen.expert" )
			.DisabledUnless( ExpertOn, "Expert settings is off" )
			.LeadsTo( ExpertGate );

		a.Choice( "framegen.pyramid_min_side", "Pyramid smallest level",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return NearestPyramidSide( s_Settings.framegen.pyramid_min_side ); },
				[]( int n ) { EnsureConfigLoaded(); s_Settings.framegen.pyramid_min_side = NearestPyramidSide( n ); PersistAndPush(); } ),
			kPyramidOptions, std::size( kPyramidOptions ) )
			.Picture( ui::PictureKind::Live )
			.Brief( "The coarsest step" )
			.Short( "How small the coarsest picture may get. Smaller finds longer motion, costs a "
			        "little and can match wrongly. Changing it pauses the picture for an instant." )
			.Help( "How small the coarsest picture of the motion search may get, as the shorter "
			       "side in pixels of the motion map. A smaller value adds levels: motion can be longer "
			       "(16 gives 6 levels instead of 4 at 1080p), costs a little more and risks a wrong "
			       "match on the coarsest level. Changing it re-creates the frame generation buffers and "
			       "pauses the picture for an instant. Large reach costs GPU time and can make frame "
			       "generation lower its output rate (see Search radius). Applies to every motion "
			       "version; V3 builds its own and uses it only for the Motion guard's V2 search." )
			.Default( 48 )
			.Keywords( "frame generation expert motion search pyramid levels smallest minimum side reach long vectors" )
			.ShownWhen( ShowPenaltyRows )
			.PartOf( "framegen.expert" )
			.DisabledUnless( ExpertOn, "Expert settings is off" )
			.LeadsTo( ExpertGate );

		a.Slider( "framegen.search_penalty", "Search penalty",
			ui::AnyBind::Of<float>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.search_penalty; },
				[]( float fl )
				{
					EnsureConfigLoaded();
					s_Settings.framegen.search_penalty = std::clamp( std::round( fl * 20.0f ) / 20.0f, 0.0f, 4.0f );
					PersistAndPush();
				} ) )
			.Picture( ui::PictureKind::Live )
			.Brief( "Prefers calm motion" )
			.Short( "Higher gives steadier motion on flat surfaces, lower follows small fast detail." )
			.Help( "What the motion search pays for each step away from its guess. Higher gives "
			       "steadier motion on flat or repeating surfaces, lower follows small fast detail "
			       "more freely. 0 to 4 here; a profile file may hold up to 255. Motion versions V1, V2 and Learned, and V3 while Motion guard is on (otherwise V3 ignores it)." )
			.Range( 0.0f, 4.0f ).Step( 0.05f )
			.Default( 0.5f )
			.Keywords( "frame generation expert motion search penalty lambda steady flat repetitive detail v1 v2" )
			.ShownWhen( ShowPenaltyRows )
			.PartOf( "framegen.expert" )
			.DisabledUnless( ExpertOn, "Expert settings is off" )
			.LeadsTo( ExpertGate );

		// Mouse warp (experimental, 2026-12-22; superdoc/features/frame-generation-mouse-warp.md).
		// A card headed by its switch; the settings are parts of it.
		a.Group( "Mouse warp (Experimental)" );
		a.GroupColumn( 1 );

		const char *pszNeedsV4 = "Needs Motion version V4 or V4 Hybrid";
		const char *pszWarpOff = "Mouse warp is off";
		a.Switch( "framegen.mouse_warp", "Mouse warp",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.mouse_warp; },
				[]( bool b ) { EnsureConfigLoaded(); s_Settings.framegen.mouse_warp = b; PersistAndPush(); } ) )
			.Picture( ui::PictureKind::MouseTurn )
			.Short( "Turns every shown picture by the mouse movement since the game drew it. Needs V4 "
			        "or V4 Hybrid and a game that holds the mouse. The Crosshair box must cover the "
			        "whole crosshair, or its tips turn too." )
			.Help( "Makes the view react to your mouse sooner: each shown picture is turned "
			       "by the movement you made since the game drew it. Needs Motion version V4 or V4 Hybrid "
			       "and a game that has captured the mouse. Move the mouse first so it learns how the game turns. Nothing turns while "
			       "the game is as fast as your display. UI protection is then Crosshair V2 (or Whole "
			       "screen V2, if chosen). The Crosshair box must cover the whole crosshair, or its tips "
			       "turn with the picture: select Crosshair box size to see the box. Thin lines outside "
			       "it, such as a sniper scope's, turn too; a larger box keeps them in place." )
			.Default( false )
			.Keywords( "frame generation mouse warp turn latency delay lag input experimental v4 camera" )
			.DisabledUnless( MouseWarpRowUsable, pszNeedsV4 );

		a.Choice( "framegen.mouse_dynamic", "Dynamic Catch-up",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return IndexOf( s_Settings.framegen.mouse_dynamic, kMouseDynamicKeys, 3, 0 ); },
				[]( int n ) { EnsureConfigLoaded(); s_Settings.framegen.mouse_dynamic = kMouseDynamicKeys[ ClampIdx( n, 2 ) ]; PersistAndPush(); } ),
			kMouseDynamicOptions, std::size( kMouseDynamicOptions ) )
			.Picture( ui::PictureKind::MouseTurn )
			.Brief( "Less of it at low fps" )
			.Short( "Lets the game's frame rate decide: full from 95 fps, nothing at 60 and below. "
			        "Off: you set Catch-up yourself." )
			.Help( "Lets the game's own frame rate set how much Mouse warp does: full from 95 FPS, nothing "
			       "at 60 and below, even steps in between. Off: no fading, you set Catch-up yourself. "
			       "Catch-up only: only Catch-up fades. Whole effect: the whole turn fades. In both, "
			       "Catch-up counts as 100 % from 95 FPS up." )
			.Default( 0 )
			.Keywords( "frame generation mouse warp dynamic fade fps frame rate catch up strength" )
			.PartOf( "framegen.mouse_warp" )
			.ShownWhen( []{ return MouseWarpRowUsable(); } )
			.DisabledUnless( MouseWarpOn, pszWarpOff );

		a.Slider( "framegen.mouse_catch_up", "Catch-up",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.mouse_catch_up; },
				[]( int n ) { EnsureConfigLoaded(); s_Settings.framegen.mouse_catch_up = std::clamp( n, 0, 100 ); PersistAndPush(); } ) )
			.Picture( ui::PictureKind::MouseTurn )
			.Brief( "How far the view runs ahead" )
			.Short( "100 % follows the mouse at once, 0 % only takes back the delay of frame "
			        "generation. Lower it if moving enemies lag behind the crosshair." )
			.Help( "How far the view runs ahead of the game's own picture. 100 %: follows the mouse at "
			       "once. 0 %: only removes the delay frame generation adds. Lower it if moving enemies "
			       "seem to lag behind the crosshair. Shown while Dynamic Catch-up is Off." )
			.Range( 0.0f, 100.0f ).Step( 5.0f ).Unit( "%" )
			.Default( fghost::kMouseCatchUpDefault )
			.Keywords( "frame generation mouse warp catch up latency delay ahead enemies" )
			.PartOf( "framegen.mouse_warp" )
			.ShownWhen( []{ return MouseWarpRowUsable() && MouseDynamicOff(); } )
			.DisabledUnless( MouseWarpOn, pszWarpOff );

		a.Slider( "framegen.mouse_fov", "Field of view",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.mouse_fov; },
				[]( int n ) { EnsureConfigLoaded(); s_Settings.framegen.mouse_fov = std::clamp( n, fghost::kMouseFovMin, fghost::kMouseFovMax ); PersistAndPush(); } ) )
			.Picture( ui::PictureKind::MouseTurn )
			.Brief( "As set in the game" )
			.Short( "The same value as in the game's own settings, mostly 90. A wrong one moves the "
			        "sides slightly wrong in quick turns." )
			.Help( "The game's field of view, as the game's own setting shows it (most games: 90). "
			       "A wrong value makes the sides of the picture move slightly wrong in quick turns." )
			.Range( float( fghost::kMouseFovMin ), float( fghost::kMouseFovMax ) ).Step( 1.0f ).Unit( "deg" )
			.Default( fghost::kMouseFovDefault )
			.Keywords( "frame generation mouse warp field of view fov" )
			.PartOf( "framegen.mouse_warp" )
			.ShownWhen( []{ return MouseWarpRowUsable(); } )
			.DisabledUnless( MouseWarpOn, pszWarpOff );

		a.Facts( "framegen.mouse_warp_status", "Mouse warp status", []
		{
			EnsureConfigLoaded();
			fghost::MouseWarpState s = fghost::MouseState( ToHostConfig( s_Settings.framegen ), fghost::GetPacingStatus(), fghost::MouseTurnActive() );
			s.bV4 = V4InForce();
			return s.bOn ? fghost::MouseWarpText( s ) : std::string( "Off" );
		} )
			.Picture( ui::PictureKind::Live )
			.Brief( "What it does right now" )
			.Short( "Whether it turns the picture. It pauses while this menu is open." )
			.Help( "Whether Mouse warp is turning the picture. While this overlay is open it is paused; "
			       "\"learned\" means it already knows how the game turns." )
			.Keywords( "frame generation mouse warp status learning active paused" )
			.PartOf( "framegen.mouse_warp" )
			.ShownWhen( []{ return MouseWarpRowUsable(); } )
			.DisabledUnless( MouseWarpOn, pszWarpOff );

		// Debug options (2026-11-23; superdoc/features/frame-generation-debug.md): last group, shown only while the switch is on.
		a.Group( "Debug" );
		a.GroupColumn( 1 );

		// The first row of the group. One Choice, not three switches: the library draws one view at a time. Ids = kDebugViewKeys'
		// order (FrameGenDebug.h), not the library enum's. Labels are longer than 8 characters, so it measures into a dropdown.
		a.Choice( "framegen.debug_view", "Debug view",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return fghost::DebugViewFromKey( s_Settings.framegen.debug_view ); },
				[]( int n ) { EnsureConfigLoaded(); s_Settings.framegen.debug_view = fghost::kDebugViewKeys[ ClampIdx( n, fghost::kDebugViewCount - 1 ) ]; PersistAndPush(); } ),
			kDebugViewOptions, std::size( kDebugViewOptions ) )
			.Picture( ui::PictureKind::DebugViews )
			.Brief( "What the method sees" )
			.Short( "Draws a test view onto the made frames. The two UI views need UI protection." )
			.Help( "Draws a test view onto the generated frames. UI highlighted marks what UI protection "
			       "treats as UI: magenta is pasted back, cyan is recognised but changed in this frame, the "
			       "yellow line is the box. UI removed shows the picture with that UI filled in from nearby "
			       "pixels, without any marking. With Crosshair and Whole screen this is the game's frame as "
			       "frame generation uses it. Crosshair V2 and Whole screen V2 keep the UI in the picture for "
			       "frame generation, so there the fill is made only for this view. A large UI area keeps its "
			       "middle. The UI views need UI protection. Motion map tints moving areas: the "
			       "colour is the direction, the strength the speed. Held areas marks in red what Mouse warp keeps "
			       "still instead of turning. The game's own frames are not marked." )
			.Default( 0 )
			.Keywords( "frame generation debug view ui protection highlighted removed filtered motion map vectors direction test" )
			.PartOf( "framegen.debug" )
			.DisabledUnless( DebugOn, "Debug options is off" );

		a.Switch( "framegen.debug_only_generated", "Only generated frames",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.debug_only_generated; },
				[]( bool b ) { EnsureConfigLoaded(); s_Settings.framegen.debug_only_generated = b; PersistAndPush(); } ) )
			.Picture( ui::PictureKind::DebugViews )
			.Brief( "Hides the real frames" )
			.Short( "Leaves the game's own frames out, to judge the made ones. No change with "
			        "Smoothness, there every frame is made." )
			.Help( "Shows only the generated frames and skips the game's own, to judge the generated "
			       "picture. With Pacing Low latency at 2x the picture then updates at half the rate. "
			       "With Pacing Smoothness every shown frame is already a generated one, so this "
			       "changes nothing. Shows the game's frames while nothing is being generated." )
			.Default( false )
			.Keywords( "frame generation debug only generated frames skip real game frames judge interpolated" )
			.PartOf( "framegen.debug" )
			.DisabledUnless( DebugOn, "Debug options is off" )
			.NoEffectWhen( []{ EnsureConfigLoaded(); return s_Settings.framegen.priority == "smoothness"
				? std::string( "Changes nothing with Smoothness: every frame is a made one already." ) : std::string(); } );

		a.Switch( "framegen.debug_stats", "Stats overlay",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return s_Settings.framegen.debug_stats; },
				[]( bool b ) { EnsureConfigLoaded(); s_Settings.framegen.debug_stats = b; PersistAndPush(); } ) )
			.Picture( ui::PictureKind::DebugViews )
			.Brief( "Numbers over the game" )
			.Short( "Version, frame rates, delay and graphics time in the top left corner." )
			.Help( "Shows frame generation's numbers in the top left corner: motion version, frame "
			       "rates, multiplier, delay and GPU time." )
			.Default( false )
			.Keywords( "frame generation debug stats statistics overlay readout numbers multiplier delay gpu time" )
			.PartOf( "framegen.debug" )
			.DisabledUnless( DebugOn, "Debug options is off" );

		// Motion blur runs on the same interpolator, also with Frame generation off: what it reads from
		// this page stays usable then. The view too, or one left on could not be turned off.
		a.AlsoUsedBy( []{ EnsureConfigLoaded(); return config::MotionBlurUsesFrameGen( s_Settings.motion_blur ); },
			"Motion blur uses this too.",
			{ "framegen.v3_guard", "framegen.safety", "framegen.safety.level",
			  "framegen.hud_protection", "framegen.hud_protection.level", "framegen.ui_protection", "framegen.ui_box_height",
			  "framegen.expert", "framegen.learned_zero_test", "framegen.learned_static_guard", "framegen.v3_smear",
			  "framegen.v3_occl_soft", "framegen.v3_unsure", "framegen.v3_scene_cut", "framegen.v3_colour_window",
			  "framegen.v3_detail_split", "framegen.search_radius", "framegen.search_radius_top",
			  "framegen.pyramid_min_side", "framegen.search_penalty", "framegen.debug", "framegen.debug_view" } );
		// These three only while Motion blur has no choice of its own.
		a.AlsoUsedBy( []{ EnsureConfigLoaded(); return config::MotionBlurUsesFrameGenVersion( s_Settings.motion_blur ); },
			"Motion blur uses this too, unless it has its own settings.",
			{ "framegen.motion_version", "framegen.v3_hybrid_variant", "framegen.quality" } );
	}
}
