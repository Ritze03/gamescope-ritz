#include "ProfileExport.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <optional>

#include <nlohmann/json.hpp>

#include "ConfigManager.h"

// -fno-exceptions build: every access below is type-checked first and parsing
// uses allow_exceptions=false, same rule as ConfigManager.cpp.

namespace gamescope::config::profile_export
{
    using json = nlohmann::json;

    namespace
    {
        constexpr int kExportVersion = 1;

        // The metadata keys of a profile file; never exported.
        constexpr const char *kMetaKeys[] = { "schema_version", "name", "kind", "app_id", "game_name", "inherits" };

        std::vector<ExportGroup> BuildGroups()
        {
            std::vector<ExportGroup> g;
            auto add = [&]( const char *pszId, const char *pszParent, const char *pszLabel, const char *pszNote,
                            bool bTick, std::vector<std::string> paths )
            {
                g.push_back( ExportGroup{ pszId, pszParent, pszLabel, pszNote, bTick, std::move( paths ) } );
            };

            // Parent = the Shell's rail group, label = its area (plus the section
            // or effect when an area is split), in the rail's order. A split area
            // lists explicit paths, so a setting added later is in no group until
            // someone places it (the unassigned-key test). Ids are not exported.
            // ---- Display
            add( "display.general", "Display", "General", "VRR, tearing, Auto V-Sync, low latency", true,
                 { "gamescope.vrr_enabled", "gamescope.tearing_enabled", "gamescope.auto_vsync",
                   "gamescope.low_latency_wakeup", "gamescope.low_latency_output", "gamescope.ultra_low_latency",
                   "gamescope.force_windows_fullscreen" } );
            add( "display.resolution", "Display", "Resolution", "depends on this screen", false,
                 { "gamescope.nested_width", "gamescope.nested_height", "gamescope.nested_refresh_hz",
                   "gamescope.nested_lock_aspect", "gamescope.nested_sync_window" } );
            add( "display.upscaling", "Display", "Upscaling", "", true,
                 { "gamescope.filter", "gamescope.scaler", "gamescope.sharpness" } );
            add( "display.frame_limiter", "Display", "Frame limiter", "", true, { "gamescope.fps_limit", "gamescope.fps_limit_kept" } );
            add( "display.hdr", "Display", "HDR", "", true,
                 { "gamescope.hdr_enabled", "gamescope.sdr_gamut_wideness", "gamescope.sdr_on_hdr_brightness_nits",
                   "gamescope.hdr_input_gain", "gamescope.sdr_input_gain" } );
            add( "display.shaders.enabled", "Display", "Shaders: main switch", "", true, { "reshade.enabled" } );
            add( "display.shaders.preview", "Display", "Shaders: Preview (split screen)", "", true, { "reshade.preview_split" } );
            add( "display.shaders.saturation", "Display", "Shaders: Saturation", "", true, { "reshade.saturation" } );
            add( "display.shaders.vibrancy", "Display", "Shaders: Vibrancy", "", true, { "reshade.vibrancy" } );
            add( "display.shaders.color_boost", "Display", "Shaders: Color Boost", "", true, { "reshade.color_boost" } );
            add( "display.shaders.pre_sharpen", "Display", "Shaders: Pre-Sharpen", "", true, { "reshade.pre_sharpen" } );
            add( "display.shaders.sharpener", "Display", "Shaders: Sharpener", "", true, { "reshade.sharpener" } );
            add( "display.shaders.bloom", "Display", "Shaders: Bloom", "", true, { "reshade.bloom" } );
            add( "display.shaders.shadow_lift", "Display", "Shaders: Shadow Control", "", true, { "reshade.shadow_lift" } );
            add( "display.shaders.adaptive_brightness", "Display", "Shaders: Adaptive Brightness", "", true,
                 { "reshade.adaptive_brightness" } );
            add( "display.shaders.adaptive_gamma", "Display", "Shaders: Adaptive Gamma", "", true, { "reshade.adaptive_gamma" } );
            add( "display.shaders.adaptive_brightness_v2", "Display", "Shaders: Adaptive Brightness V2", "", true,
                 { "reshade.adaptive_brightness_v2" } );
            // ---- Motion
            add( "motion.framegen", "Motion", "Frame generation", "switch, multiplier, quality", true,
                 { "framegen.enabled", "framegen.mode", "framegen.multiplier", "framegen.target_fps", "framegen.priority",
                   "framegen.extra_pictures",
                   "framegen.motion_version", "framegen.v4_edge_detection", "framegen.v4_quality_unlock", "framegen.v3_hybrid_variant", "framegen.quality", "framegen.learned_half",
                   "framegen.expert",
                   "framegen.mouse_warp", "framegen.mouse_catch_up", "framegen.mouse_fov",
                   "framegen.mouse_dynamic" } );
            add( "motion.framegen_protection", "Motion", "Frame generation: Artifact protection", "", true,
                 { "framegen.v3_guard", "framegen.safety", "framegen.safety_level", "framegen.hud_protection",
                   "framegen.hud_protection_level", "framegen.ui_protection",
                   "framegen.ui_box_height" } );
            add( "motion.framegen_pausing", "Motion", "Frame generation: Pausing and limits", "", true,
                 { "framegen.pause_at_refresh", "framegen.pause_when_cursor_visible", "framegen.gpu_limit" } );
            add( "motion.framegen_learned", "Motion", "Frame generation: Learned motion", "", true,
                 { "framegen.learned_zero_test", "framegen.learned_static_guard" } );
            add( "motion.framegen_v3", "Motion", "Frame generation: Motion version 3", "", true,
                 { "framegen.v3_smear", "framegen.v3_occl_soft", "framegen.v3_unsure", "framegen.v3_scene_cut",
                   "framegen.v3_colour_window", "framegen.v3_detail_split" } );
            add( "motion.framegen_search", "Motion", "Frame generation: Motion search", "", true,
                 { "framegen.search_radius", "framegen.search_radius_top", "framegen.pyramid_min_side",
                   "framegen.search_penalty" } );
            add( "motion.framegen_debug", "Motion", "Frame generation: Debug", "", true,
                 { "framegen.debug", "framegen.debug_only_generated", "framegen.debug_stats", "framegen.debug_view" } );
            add( "motion.blur", "Motion", "Motion blur", "switch, samples, amount, pausing", true,
                 { "motion_blur.enabled", "motion_blur.samples", "motion_blur.amount", "motion_blur.relative",
                   "motion_blur.weights", "motion_blur.pause_when_cursor_visible" } );
            add( "motion.blur_interpolation", "Motion", "Motion blur: Interpolation", "", true,
                 { "motion_blur.same_as_framegen", "motion_blur.motion_version", "motion_blur.quality",
                   "motion_blur.learned_half" } );
            // ---- Overlay
            add( "overlay.hud", "Overlay", "HUD", "switch, readout, visibility", true,
                 { "fps_display.enabled", "fps_display.hide_above_enabled", "fps_display.hide_above_fps",
                   "fps_display.lag_detection_enabled", "fps_display.fps_shown", "fps_display.leading_zeros",
                   "fps_display.update_mode" } );
            add( "overlay.hud_placement", "Overlay", "HUD: Placement", "", true,
                 { "fps_display.anchor", "fps_display.margin_x", "fps_display.margin_y", "fps_display.margin" } );
            add( "overlay.hud_appearance", "Overlay", "HUD: Appearance", "", true,
                 { "fps_display.font", "fps_display.font_size", "fps_display.font_scale_3x5", "fps_display.font_scale_5x7",
                   "fps_display.outline_strength", "fps_display.background", "fps_display.color_mode",
                   "fps_display.color_fps", "fps_display.color_fps_own", "fps_display.text_opacity" } );
            add( "overlay.hud_modules", "Overlay", "HUD: Style and modules", "", true,
                 { "fps_display.style",
                   "fps_display.modules.fps", "fps_display.modules.low", "fps_display.modules.frametime",
                   "fps_display.modules.frametime_graph", "fps_display.modules.cpu_load", "fps_display.modules.cpu_temp",
                   "fps_display.modules.gpu_load", "fps_display.modules.gpu_temp", "fps_display.modules.gpu_power",
                   "fps_display.modules.vram", "fps_display.modules.ram" } );
            add( "overlay.crosshair", "Overlay", "Crosshair", "switch, line, dot, outline", true,
                 { "crosshair.enabled", "crosshair.line_enabled", "crosshair.line_length", "crosshair.line_width",
                   "crosshair.line_gap", "crosshair.line_color", "crosshair.line_opacity", "crosshair.dot_enabled",
                   "crosshair.dot_size", "crosshair.dot_color", "crosshair.dot_opacity", "crosshair.outline_enabled",
                   "crosshair.outline_width", "crosshair.outline_opacity", "crosshair.outline_color" } );
            add( "overlay.crosshair_autohide", "Overlay", "Crosshair: Auto-hide", "", true,
                 { "crosshair.hide_on_right_click", "crosshair.hide_mode", "crosshair.hide_time_ms",
                   "crosshair.hide_animate_back", "crosshair.hide_when_cursor_visible" } );
            add( "overlay.crosshair_scaling", "Overlay", "Crosshair: Scaling", "", true,
                 { "crosshair.apply_scaling", "crosshair.scale_from", "crosshair.scale_width", "crosshair.scale_height" } );
            add( "overlay.zoom", "Overlay", "Zoom", "", true, { "zoom" } );
            // ---- Input
            add( "input.general", "Input", "General", "grab cursor and keyboard", true,
                 { "gamescope.force_grab_cursor", "gamescope.force_grab_keyboard", "gamescope.force_grab_fullscreen_only" } );
            add( "input.autoclicker", "Input", "Autoclicker", "", true, { "autoclicker" } );
            add( "input.null_binds", "Input", "Null binds", "", true, { "null_binds" } );
            // ---- Audio
            add( "audio.mixer", "Audio", "Mixer", "capture game audio", true, { "audio.capture" } );
            add( "audio.effects", "Audio", "Effects", "dynamics", true, { "audio.dynamics" } );
            // ---- Settings
            add( "settings.appearance", "Settings", "Appearance: Notifications", "", true, { "notifications" } );
            add( "settings.system", "Settings", "System", "clipboard sync", true, { "system" } );
            return g;
        }

        // `overlay.*` is global.json's section and can never be in a profile
        // file; listed anyway so a pasted one is "excluded", not "unknown".
        // `lag_buffer`: the Lag Spike Buffer is being withdrawn.
        const std::vector<std::string> &Excluded()
        {
            static const std::vector<std::string> s = { "overlay", "lag_buffer" };
            return s;
        }

        bool PathCovers( const std::string &sPath, const std::string &sKey )
        {
            return sKey == sPath ||
                ( sKey.size() > sPath.size() && sKey.compare( 0, sPath.size(), sPath ) == 0 && sKey[ sPath.size() ] == '.' );
        }

        const ExportGroup *GroupOf( const std::vector<ExportGroup> &groups, const std::string &sKey )
        {
            for ( const ExportGroup &g : groups )
                for ( const std::string &sPath : g.paths )
                    if ( PathCovers( sPath, sKey ) )
                        return &g;
            return nullptr;
        }

        bool IsExcluded( const std::string &sKey )
        {
            for ( const std::string &sPath : Excluded() )
                if ( PathCovers( sPath, sKey ) )
                    return true;
            return false;
        }

        // ---- json helpers -------------------------------------------------------
        void Flatten( const json &j, const std::string &sPrefix, std::map<std::string, json> &out )
        {
            if ( j.is_object() )
            {
                for ( auto it = j.begin(); it != j.end(); ++it )
                    Flatten( *it, sPrefix.empty() ? it.key() : sPrefix + "." + it.key(), out );
            }
            else if ( !sPrefix.empty() )
                out[ sPrefix ] = j;
        }

        void SetPath( json &root, const std::string &sKey, const json &value )
        {
            json *p = &root;
            size_t nStart = 0;
            for ( ;; )
            {
                const size_t nDot = sKey.find( '.', nStart );
                if ( nDot == std::string::npos )
                {
                    ( *p )[ sKey.substr( nStart ) ] = value;
                    return;
                }
                json &sub = ( *p )[ sKey.substr( nStart, nDot - nStart ) ];
                if ( !sub.is_object() )
                    sub = json::object();
                p = &sub;
                nStart = nDot + 1;
            }
        }

        bool SameValue( const json &a, const json &b )
        {
            if ( a.is_number() && b.is_number() )
            {
                const double x = a.get<double>(), y = b.get<double>();
                return std::fabs( x - y ) <= 1e-6 * std::max( 1.0, std::max( std::fabs( x ), std::fabs( y ) ) );
            }
            return a == b;
        }

        // Would ConfigManager read `v` where the default is `def`? A value of
        // another type is silently replaced by the default there, which is
        // exactly the "unreadable" this layer must not let through.
        bool Readable( const json &def, const json &v )
        {
            if ( def.is_null() )
                return !v.is_object(); // optional value: its type is not in the default
            if ( def.is_number_integer() ) // JGetInt: integers only, and it must fit an int
            {
                if ( v.is_number_unsigned() )
                    return v.get<uint64_t>() <= uint64_t( std::numeric_limits<int>::max() );
                if ( v.is_number_integer() )
                {
                    const int64_t n = v.get<int64_t>();
                    return n >= std::numeric_limits<int>::min() && n <= std::numeric_limits<int>::max();
                }
                return false;
            }
            if ( def.is_number() ) // JGetFloat: any number, as long as it is a finite float
                return v.is_number() && std::isfinite( v.get<float>() );
            return def.type() == v.type(); // bool (JGetBool), string (JGetString)
        }

        // Pasted text comes from other people: refuse the oversize or deeply nested
        // before parsing or flattening it. One linear scan of '{' / '[' outside strings.
        constexpr size_t kMaxTextBytes = 1024 * 1024;
        constexpr int kMaxNesting = 16;

        bool TextWithinLimits( const std::string &sText )
        {
            if ( sText.size() > kMaxTextBytes )
                return false;
            int nDepth = 0;
            bool bInString = false;
            for ( size_t i = 0; i < sText.size(); i++ )
            {
                const char c = sText[ i ];
                if ( bInString )
                {
                    if ( c == '\\' )
                        i++;
                    else if ( c == '"' )
                        bInString = false;
                }
                else if ( c == '"' )
                    bInString = true;
                else if ( c == '{' || c == '[' )
                {
                    if ( ++nDepth > kMaxNesting )
                        return false;
                }
                else if ( ( c == '}' || c == ']' ) && nDepth > 0 )
                    nDepth--;
            }
            return true;
        }

        // ---- json helpers: sections come from ConfigManager ---------------------
        json StripMeta( json j )
        {
            if ( j.is_object() )
                for ( const char *psz : kMetaKeys )
                    j.erase( psz );
            return j;
        }

        std::optional<json> ReadJsonFile( const std::string &sPath )
        {
            std::ifstream f( sPath );
            if ( !f )
                return std::nullopt;
            json j = json::parse( f, nullptr, false );
            if ( j.is_discarded() )
                return std::nullopt;
            return j;
        }

        const std::map<std::string, json> &DefaultsFlat()
        {
            static const std::map<std::string, json> s = []
            {
                std::map<std::string, json> m;
                Flatten( SettingsToSectionsJson( Settings{} ), "", m );
                return m;
            }();
            return s;
        }

        // ---- parsing ---------------------------------------------------------------
        struct Parsed
        {
            ParsedExport info;
            std::map<std::string, json> leaves; // pasted settings, dotted
        };

        Parsed ParseImpl( const std::string &sText )
        {
            Parsed p;
            p.info.text = sText;
            auto fail = [&]( const char *psz ) -> Parsed
            {
                p.info.error = psz;
                return p;
            };
            if ( !TextWithinLimits( sText ) )
                return fail( "This text is too large or too deeply nested to be a settings export." );
            json j = json::parse( sText, nullptr, false );
            if ( j.is_discarded() )
                return fail( "That is not valid JSON." );
            if ( !j.is_object() )
                return fail( "That is not a settings export." );
            auto itVer = j.find( "gamescope_ritz_export" );
            if ( itVer == j.end() || !itVer->is_number() )
                return fail( "That is not a Gamescope-Ritz settings export." );
            if ( itVer->get<double>() > kExportVersion )
                return fail( "This export is from a newer version. Update Gamescope-Ritz to import it." );
            auto itSettings = j.find( "settings" );
            if ( itSettings == j.end() || !itSettings->is_object() )
                return fail( "The export has no settings." );
            auto itProfile = j.find( "profile" );
            if ( itProfile != j.end() && itProfile->is_string() )
                p.info.profile = itProfile->get<std::string>();

            Flatten( *itSettings, "", p.leaves );
            // An export of an older build: the blur's own Learned ran with Frame generation's precision.
            if ( const auto itOwn = p.leaves.find( "motion_blur.motion_version" ), itHalf = p.leaves.find( "framegen.learned_half" );
                 itOwn != p.leaves.end() && itOwn->second == "learned" && itHalf != p.leaves.end() )
                p.leaves.emplace( "motion_blur.learned_half", itHalf->second );   // keeps one that is there
            const std::map<std::string, json> &defs = DefaultsFlat();
            const std::vector<ExportGroup> &groups = Groups();
            std::set<std::string> present;
            for ( const auto &[ sKey, v ] : p.leaves )
            {
                auto itDef = defs.find( sKey );
                const ExportGroup *pGroup = GroupOf( groups, sKey );
                if ( itDef == defs.end() || !pGroup || !Readable( itDef->second, v ) )
                {
                    p.info.unknown_count++;
                    p.info.unknown_keys.push_back( sKey );
                    continue;
                }
                present.insert( pGroup->id );
            }
            for ( const ExportGroup &g : groups )
                if ( present.count( g.id ) )
                    p.info.groups_present.push_back( g.id );
            p.info.valid = true;
            return p;
        }

        // ---- the plan shared by Diff and Apply -----------------------------------------
        struct Plan
        {
            bool ok = false;
            std::string error;
            json oldSections, newSections;
            std::vector<DiffRow> rows;
            int unchanged = 0;
            std::vector<std::string> skipped;
            int touched = 0; // pasted values in ticked groups, whatever became of them
            int unknown = 0;
            std::optional<ProfileMeta> destMeta; // existing destination
        };

        Plan MakePlan( const ParsedExport &parsed, const std::string &sDest, bool bNew, const GroupSet &ticked )
        {
            Plan plan;
            Parsed p = ParseImpl( parsed.text );
            if ( !p.info.valid )
            {
                plan.error = p.info.error;
                return plan;
            }
            if ( ticked.empty() )
            {
                plan.error = "Nothing selected.";
                return plan;
            }
            plan.unknown = p.info.unknown_count;

            Settings destSettings;
            if ( !bNew )
            {
                FlushPendingWrites();
                plan.destMeta = LoadProfileMeta( sDest );
                std::optional<Settings> o = LoadProfile( sDest );
                if ( !plan.destMeta || !o )
                {
                    plan.error = "There is no profile named '" + sDest + "'.";
                    return plan;
                }
                destSettings = *o;
            }
            const json jOld = SettingsToSectionsJson( destSettings );
            std::map<std::string, json> oldFlat;
            Flatten( jOld, "", oldFlat );
            const std::map<std::string, json> &defs = DefaultsFlat();
            const std::vector<ExportGroup> &groups = Groups();

            plan.oldSections = plan.newSections = jOld;
            for ( const auto &[ sKey, v ] : p.leaves )
            {
                const ExportGroup *pGroup = GroupOf( groups, sKey );
                auto itDef = defs.find( sKey );
                if ( !pGroup || itDef == defs.end() || !ticked.count( pGroup->id ) )
                    continue;
                plan.touched++;
                if ( !Readable( itDef->second, v ) )
                {
                    plan.skipped.push_back( sKey );
                    continue;
                }
                auto itOld = oldFlat.find( sKey );
                const json oldValue = itOld != oldFlat.end() ? itOld->second : itDef->second;
                if ( SameValue( oldValue, v ) )
                {
                    plan.unchanged++;
                    continue;
                }
                plan.rows.push_back( DiffRow{ pGroup->label, sKey, sKey, oldValue.dump(), v.dump() } );
                SetPath( plan.newSections, sKey, v );
            }
            plan.ok = true;
            return plan;
        }

        std::string UniqueName( const std::string &sWanted )
        {
            std::string sBase = SanitizeProfileName( sWanted ).value_or( "" );
            if ( sBase.empty() )
                sBase = "Imported";
            if ( !ProfileExists( sBase ) )
                return sBase;
            for ( int n = 2; n < 10000; n++ )
            {
                const std::string s = sBase + " " + std::to_string( n );
                if ( !ProfileExists( s ) )
                    return s;
            }
            return sBase + " 10000";
        }
    }

    // ---- groups -------------------------------------------------------------------
    const std::vector<ExportGroup> &Groups()
    {
        static const std::vector<ExportGroup> s = BuildGroups();
        return s;
    }

    GroupSet DefaultTicks()
    {
        GroupSet out;
        for ( const ExportGroup &g : Groups() )
            if ( g.default_ticked )
                out.insert( g.id );
        return out;
    }

    const std::vector<std::string> &ExcludedPaths() { return Excluded(); }

    std::vector<std::string> AllSettingsKeys()
    {
        std::vector<std::string> out;
        for ( const auto &[ sKey, v ] : DefaultsFlat() )
            out.push_back( sKey );
        return out;
    }

    std::vector<std::string> UnassignedKeys( const std::vector<ExportGroup> &groups )
    {
        std::vector<std::string> out;
        for ( const auto &[ sKey, v ] : DefaultsFlat() )
            if ( !GroupOf( groups, sKey ) && !IsExcluded( sKey ) )
                out.push_back( sKey );
        return out;
    }

    // ---- export -------------------------------------------------------------------
    ExportResult ExportSettings( const std::string &sProfile, const GroupSet &ticked, bool bResolved )
    {
        ExportResult r;
        FlushPendingWrites();
        std::optional<ProfileMeta> oMeta = LoadProfileMeta( sProfile );
        if ( !oMeta )
        {
            r.error = "There is no profile named '" + sProfile + "'.";
            return r;
        }
        std::optional<json> oSections;
        const bool bInherits = oMeta->kind == ProfileKind::Game && !oMeta->inherits.empty();
        if ( bInherits && !bResolved )
        {
            oSections = ReadJsonFile( ProfilePath( oMeta->name ) );
            if ( oSections )
                oSections = StripMeta( std::move( *oSections ) );
        }
        else if ( std::optional<Settings> o = LoadProfile( oMeta->name ) )
            oSections = SettingsToSectionsJson( *o );
        if ( !oSections )
        {
            r.error = "Could not read profile '" + sProfile + "'.";
            return r;
        }

        std::map<std::string, json> flat;
        Flatten( *oSections, "", flat );
        json jSettings = json::object();
        for ( const auto &[ sKey, v ] : flat )
        {
            const ExportGroup *pGroup = GroupOf( Groups(), sKey );
            if ( pGroup && !IsExcluded( sKey ) && ticked.count( pGroup->id ) )
                SetPath( jSettings, sKey, v );
        }
        json j = json::object();
        j[ "gamescope_ritz_export" ] = kExportVersion;
        j[ "profile" ] = oMeta->name;
        j[ "settings" ] = std::move( jSettings );
        r.text = j.dump( 2 );
        r.ok = true;
        return r;
    }

    // ---- parse / diff / apply -------------------------------------------------------------
    ParsedExport ParseExport( const std::string &sText )
    {
        return ParseImpl( sText ).info;
    }

    DiffResult DiffImport( const ParsedExport &parsed, const std::string &sDestProfile, const GroupSet &ticked )
    {
        DiffResult d;
        Plan plan = MakePlan( parsed, sDestProfile, sDestProfile.empty(), ticked );
        if ( !plan.ok )
            return d;
        d.rows = std::move( plan.rows );
        d.count = int( d.rows.size() );
        d.unchanged = plan.unchanged;
        d.before = SettingsFromSectionsJson( plan.oldSections );
        d.after = SettingsFromSectionsJson( plan.newSections );
        d.skipped_keys = std::move( plan.skipped );
        return d;
    }

    std::string CheckImport( const ParsedExport &parsed, const std::string &sDest, bool bNewProfile,
                             const GroupSet &ticked )
    {
        Plan plan = MakePlan( parsed, sDest, bNewProfile, ticked );
        if ( !plan.ok )
            return plan.error.empty() ? std::string( "Could not import" ) : plan.error;
        if ( plan.touched == 0 )
            return "Nothing in the selected groups is in this export.";
        return {};
    }

    ApplyResult ApplyImport( const ParsedExport &parsed, const std::string &sDest, bool bNewProfile,
                             const GroupSet &ticked )
    {
        ApplyResult r;
        Plan plan = MakePlan( parsed, sDest, bNewProfile, ticked );
        if ( !plan.ok )
        {
            r.error = plan.error;
            return r;
        }
        if ( plan.touched == 0 )
        {
            r.error = "Nothing in the selected groups is in this export.";
            return r;
        }
        const Settings settingsNew = SettingsFromSectionsJson( plan.newSections );
        r.skipped = int( plan.skipped.size() );
        r.skipped_keys = plan.skipped;
        r.unknown = plan.unknown;

        if ( bNewProfile )
        {
            ProfileMeta meta;
            meta.name = UniqueName( sDest );
            meta.kind = ProfileKind::General;
            ProfileOp op = CreateProfile( meta, &settingsNew );
            if ( !op )
            {
                r.error = op.error;
                return r;
            }
            r.destination = meta.name;
            r.applied = int( plan.rows.size() );
            r.success = true;
            return r;
        }

        r.destination = plan.destMeta->name;
        if ( plan.rows.empty() )
        {
            r.success = true; // everything pasted already matches: nothing to write
            return r;
        }
        // D10: one .bak per profile, an older one overwritten, made BEFORE the change.
        const std::string sFile = ProfilePath( plan.destMeta->name );
        std::error_code ec;
        std::filesystem::copy_file( sFile, sFile + ".bak", std::filesystem::copy_options::overwrite_existing, ec );
        if ( ec )
        {
            r.error = "Could not back up '" + plan.destMeta->name + "' first, so nothing was changed.";
            return r;
        }
        if ( !SaveProfile( *plan.destMeta, settingsNew ) )
        {
            r.error = "Could not write '" + plan.destMeta->name + "'.";
            return r;
        }
        BumpConfigGeneration();
        r.applied = int( plan.rows.size() );
        r.success = true;
        return r;
    }
}
