#include <array>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cstdlib>
#include <cstring>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>

#include <sys/wait.h>
#include <unistd.h>

#include <nlohmann/json.hpp>

#include "FrameGen/HybridVariants.h"
#include "Config/AppId.h"
#include "Config/ConfigManager.h"
#include "main.hpp"
#include "Config/ProfileExport.h"
#include "Overlay/FpsDisplay.h"
#include "Overlay/Zoom.h"
#include "Keybinds.h"
#include "Overlay/Autoclicker.h"
#include "Overlay/NullBinds.h"
#include "Overlay/TrueSens.h"
#include "log.hpp"

using namespace gamescope::config;

namespace
{
    // Points XDG_CONFIG_HOME at a fresh, unique temp directory for the
    // lifetime of this object, so every test runs against its own throwaway
    // config root and never touches a real ~/.config/gamescope-ritz - per the
    // milestone's requirement to never leave files in the user's real config
    // directory. Removes the directory tree on destruction.
    struct TempConfigHome
    {
        std::filesystem::path dir;

        TempConfigHome()
        {
            std::filesystem::path base = std::filesystem::temp_directory_path() /
                ( "gamescope-ritz-test-XXXXXX" );
            std::string sTemplate = base.string();
            char *pszResult = mkdtemp( sTemplate.data() );
            REQUIRE( pszResult != nullptr );
            dir = pszResult;
            setenv( "XDG_CONFIG_HOME", dir.c_str(), 1 );
            // Profiles v2: the session cache, the global.json mirror and
            // the migration flag are process-wide; each test starts clean.
            ResetSessionRoutingForTests();
        }

        ~TempConfigHome()
        {
            FlushPendingWrites();
            std::error_code ec;
            std::filesystem::remove_all( dir, ec );
            unsetenv( "XDG_CONFIG_HOME" );
            ResetSessionRoutingForTests();
        }
    };

    // Profiles v2: the per-layer sections live in profile files, so a
    // section round-trip goes through one ("T"). Overlay round-trips still
    // use SaveGlobal/LoadGlobal, the file that carries `overlay`.
    bool SaveSections( const Settings &s )
    {
        ProfileMeta m;
        m.name = "T";
        return SaveProfile( m, s );
    }

    Settings LoadSections()
    {
        return LoadProfile( "T" ).value_or( Settings{} );
    }

    EnvLookupFn MakeLookup( std::map<std::string, std::string> env )
    {
        return [env = std::move( env )]( const char *pszName ) -> const char * {
            auto it = env.find( pszName );
            return it == env.end() ? nullptr : it->second.c_str();
        };
    }
}

TEST_CASE( "ResolveAppId precedence", "[config]" )
{
    SECTION( "RITZ_GS_APPID always wins" )
    {
        auto lookup = MakeLookup( {
            { "RITZ_GS_APPID", "42" },
            { "STEAM_COMPAT_APP_ID", "100" },
            { "SteamAppId", "200" },
        } );
        REQUIRE( ResolveAppId( lookup ) == "42" );
    }

    // Renamed from GS_RITZ_APPID 2026-09-15 -- the old name is still
    // accepted as a fallback for one release, and the new name wins when
    // both are set.
    SECTION( "old GS_RITZ_APPID name still works when RITZ_GS_APPID is unset" )
    {
        auto lookup = MakeLookup( {
            { "GS_RITZ_APPID", "42" },
            { "STEAM_COMPAT_APP_ID", "100" },
        } );
        REQUIRE( ResolveAppId( lookup ) == "42" );
    }

    SECTION( "RITZ_GS_APPID wins when both the new and old names are set" )
    {
        auto lookup = MakeLookup( {
            { "RITZ_GS_APPID", "42" },
            { "GS_RITZ_APPID", "999" },
        } );
        REQUIRE( ResolveAppId( lookup ) == "42" );
    }

    SECTION( "the old name logs exactly one warning naming the new variable" )
    {
        std::vector<std::string> vecWarnings;
        uintptr_t ulListener = LogScope::AddGlobalLoggingListener(
            [ & ]( LogPriority ePriority, std::string_view, std::string_view svText )
            {
                if ( ePriority == LOG_WARNING && svText.find( "RITZ_GS_APPID" ) != std::string_view::npos )
                    vecWarnings.emplace_back( svText );
            } );

        auto lookup = MakeLookup( { { "GS_RITZ_APPID", "42" } } );
        REQUIRE( ResolveAppId( lookup ) == "42" );

        LogScope::RemoveGlobalLoggingListener( ulListener );
        REQUIRE( vecWarnings.size() == 1 );
    }

    SECTION( "STEAM_COMPAT_APP_ID wins over SteamAppId" )
    {
        auto lookup = MakeLookup( {
            { "STEAM_COMPAT_APP_ID", "100" },
            { "SteamAppId", "200" },
        } );
        REQUIRE( ResolveAppId( lookup ) == "100" );
    }

    SECTION( "SteamAppId used when nonzero" )
    {
        auto lookup = MakeLookup( { { "SteamAppId", "3746030" } } );
        REQUIRE( ResolveAppId( lookup ) == "3746030" );
    }

    SECTION( "literal SteamAppId=0 is treated as absent, falls through to STEAM_COMPAT_DATA_PATH" )
    {
        auto lookup = MakeLookup( {
            { "SteamAppId", "0" },
            { "STEAM_COMPAT_DATA_PATH", "/home/user/.steam/steam/steamapps/compatdata/731" },
        } );
        REQUIRE( ResolveAppId( lookup ) == "731" );
    }

    SECTION( "SteamAppId=0 with no compat data path resolves to nothing" )
    {
        auto lookup = MakeLookup( { { "SteamAppId", "0" } } );
        REQUIRE( ResolveAppId( lookup ) == std::nullopt );
    }

    SECTION( "nothing set resolves to nothing" )
    {
        auto lookup = MakeLookup( {} );
        REQUIRE( ResolveAppId( lookup ) == std::nullopt );
    }

    // Persistent-session topology (DECISIONS.md #21's "topology split"):
    // gamescope's process predates the game, so none of RITZ_GS_APPID/
    // STEAM_COMPAT_APP_ID/SteamAppId/STEAM_COMPAT_DATA_PATH were ever set on
    // it - this is indistinguishable from "nothing set" above, and that's
    // deliberate, not a gap: it must resolve to nothing, never to a stale or
    // wrong id. Named explicitly because it's the case decision 21 flagged
    // as unverified.
    SECTION( "persistent-session topology (no launch-time env vars) resolves to nothing, not a stale id" )
    {
        auto lookup = MakeLookup( {} );
        REQUIRE( ResolveAppId( lookup ) == std::nullopt );
    }

    // The dangerous case, guarded explicitly: "AppId=<n>" is a command-line
    // argument steamcompmgr.cpp's get_appid_from_pid() scrapes from a
    // "reaper" ancestor process's /proc/<pid>/cmdline, post-startup, per
    // window - it is NOT an environment variable, and never has been (see
    // superdoc/planning/appid-detection.md §3). If a future edit ever added
    // a bare "AppId" env-var lookup here (confusing the two), it would let a
    // leftover/unrelated "AppId" var from the launching shell silently
    // resolve to the wrong game. Assert it is never read.
    SECTION( "a bare \"AppId\" env var is never read - that name is the reaper's argv token, not an env var" )
    {
        auto lookup = MakeLookup( { { "AppId", "999999" } } );
        REQUIRE( ResolveAppId( lookup ) == std::nullopt );
    }
}

TEST_CASE( "SanitizeProfileName rejects path escapes", "[config]" )
{
    REQUIRE( SanitizeProfileName( "FPS" ) == "FPS" );
    REQUIRE( SanitizeProfileName( "My Profile-1" ) == "My Profile-1" );

    // '/' and '.' are entirely outside the allowlist, so both traversal
    // attempts collapse to something that can never leave profiles/.
    REQUIRE( SanitizeProfileName( "../../etc/passwd" ) == "etcpasswd" );
    REQUIRE( SanitizeProfileName( "/etc/passwd" ) == "etcpasswd" );
    REQUIRE( SanitizeProfileName( ".." ) == std::nullopt );
    REQUIRE( SanitizeProfileName( "." ) == std::nullopt );
    REQUIRE( SanitizeProfileName( "" ) == std::nullopt );
    REQUIRE( SanitizeProfileName( "   " ) == std::nullopt );
    REQUIRE( SanitizeProfileName( "  Trimmed  " ) == "Trimmed" );
}

TEST_CASE( "malformed JSON falls back to defaults instead of crashing", "[config]" )
{
    TempConfigHome home;

    std::filesystem::create_directories( ConfigRoot() );
    std::ofstream( GlobalConfigPath() ) << "{ not valid json !!";

    Settings s = LoadGlobal();
    REQUIRE( s.gamescope.filter == "LINEAR" ); // compiled-in default, not a crash
}

TEST_CASE( "a schema_version newer than this build refuses to guess", "[config]" )
{
    TempConfigHome home;

    std::filesystem::create_directories( ConfigRoot() );
    std::ofstream( GlobalConfigPath() ) << R"({"schema_version": 999, "gamescope": {"filter": "FSR"}})";

    Settings s = LoadGlobal();
    REQUIRE( s.gamescope.filter == "LINEAR" ); // rejected wholesale, not partially trusted
}

TEST_CASE( "a file that cannot be read is kept beside the first write over it", "[config]" )
{
    TempConfigHome home;
    const auto Text = []( const std::string &sPath )
    {
        std::ifstream f( sPath );
        return std::string( std::istreambuf_iterator<char>( f ), {} );
    };
    const std::string sFile = ConfigRoot() + "/profiles/Mine.json";
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );

    std::ofstream( sFile ) << "{ first !!";
    REQUIRE( SaveProfile( ProfileMeta{ "Mine" }, Settings{} ) );
    REQUIRE( Text( sFile + ".broken" ) == "{ first !!" );
    REQUIRE( LoadProfile( "Mine" ).has_value() );

    // A good file leaves nothing, and an older copy stays.
    REQUIRE( SaveProfile( ProfileMeta{ "Mine" }, Settings{} ) );
    REQUIRE_FALSE( std::filesystem::exists( sFile + ".broken-2" ) );
    std::ofstream( sFile ) << "{ second !!";
    REQUIRE( SaveProfile( ProfileMeta{ "Mine" }, Settings{} ) );
    REQUIRE( Text( sFile + ".broken" ) == "{ first !!" );
    REQUIRE( Text( sFile + ".broken-2" ) == "{ second !!" );
    REQUIRE( ListProfiles().size() == 1 );

    // global.json, also one of a newer build.
    std::ofstream( GlobalConfigPath() ) << R"({"schema_version": 999})";
    REQUIRE( SaveGlobal( Settings{} ) );
    REQUIRE( Text( GlobalConfigPath() + ".broken" ) == R"({"schema_version": 999})" );
}

TEST_CASE( "a profile file round-trips the per-layer sections atomically", "[config]" )
{
    TempConfigHome home;

    Settings s{};
    s.gamescope.filter = "FSR";
    s.gamescope.sharpness = 12;
    s.gamescope.vrr_enabled = true;
    s.fps_display.enabled = true;
    s.fps_display.font_size = 24.0f;

    REQUIRE( SaveSections( s ) );
    REQUIRE( std::filesystem::exists( ProfilePath( "T" ) ) );

    Settings loaded = LoadSections();
    REQUIRE( loaded.gamescope.filter == "FSR" );
    REQUIRE( loaded.gamescope.sharpness == 12 );
    REQUIRE( loaded.gamescope.vrr_enabled == true );
    REQUIRE( loaded.fps_display.enabled == true );
    REQUIRE( loaded.fps_display.font_size == 24.0f );
}

TEST_CASE( "HUD pixel-font sizes default, clamp to 1..4 on load, and font_size loads at least 10", "[config]" )
{
    TempConfigHome home;

    REQUIRE( Settings{}.fps_display.font_scale_3x5 == 4 );
    REQUIRE( Settings{}.fps_display.font_scale_5x7 == 3 );

    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 3, "name": "T", "kind": "general",
        "fps_display": { "font_size": 5.0, "font_scale_3x5": 0, "font_scale_5x7": 9 }
    })";
    Settings loaded = LoadSections();
    REQUIRE( loaded.fps_display.font_size == 10.0f );
    REQUIRE( loaded.fps_display.font_scale_3x5 == 1 );
    REQUIRE( loaded.fps_display.font_scale_5x7 == 4 );

    loaded.fps_display.font_scale_3x5 = 2;
    loaded.fps_display.font_scale_5x7 = 4;
    REQUIRE( SaveSections( loaded ) );
    Settings again = LoadSections();
    REQUIRE( again.fps_display.font_scale_3x5 == 2 );
    REQUIRE( again.fps_display.font_scale_5x7 == 4 );

    REQUIRE( Settings{}.fps_display.leading_zeros == false );
    again.fps_display.leading_zeros = true;
    REQUIRE( SaveSections( again ) );
    REQUIRE( LoadSections().fps_display.leading_zeros == true );
}

TEST_CASE( "HUD style, background and modules: an old profile keeps the plain number, the rest round-trips", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    std::ofstream( ProfilePath( "T" ) ) << R"({ "schema_version": 3, "name": "T", "kind": "general", "fps_display": { "enabled": true } })";
    REQUIRE( LoadSections().fps_display.style == "number" );

    std::ofstream( ProfilePath( "T" ) ) << R"({ "schema_version": 3, "name": "T", "kind": "general",
        "fps_display": { "style": "panel", "background": 7.0, "modules": { "vram": true, "fps": false } } })";
    Settings loaded = LoadSections();
    REQUIRE( loaded.fps_display.style == "panel" );
    REQUIRE( loaded.fps_display.background == 1.0f );
    REQUIRE( loaded.fps_display.modules.vram );
    REQUIRE_FALSE( loaded.fps_display.modules.fps );
    REQUIRE( loaded.fps_display.modules.low );   // not named: its default

    loaded.fps_display.background = 0.0f;
    loaded.fps_display.modules.gpu_power = true;
    REQUIRE( SaveSections( loaded ) );
    const Settings again = LoadSections();
    REQUIRE( again.fps_display.style == "panel" );
    REQUIRE( again.fps_display.background == 0.0f );
    REQUIRE( again.fps_display.modules.gpu_power );
    REQUIRE( again.fps_display.modules.vram );
    REQUIRE_FALSE( again.fps_display.modules.fps );
}

TEST_CASE( "overlay.display_scale round-trips through SaveGlobal/LoadGlobal at every UI-reachable value", "[config]" )
{
    for ( float flValue : { 0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 2.0f } )
    {
        TempConfigHome home;

        Settings s{};
        s.overlay.display_scale = flValue;

        REQUIRE( SaveGlobal( s ) );

        Settings loaded = LoadGlobal();
        REQUIRE( loaded.overlay.display_scale == flValue );
    }
}

// HUD Phase 2 (2026-09-03): round-trip tests for every field the rebuilt
// system.hud tab added -- same pattern as #70/#73's tests above.

TEST_CASE( "fps_display.update_mode round-trips", "[config]" )
{
    for ( const std::string &sValue : { std::string( "smoothing" ), std::string( "immediate" ) } )
    {
        TempConfigHome home;

        Settings s{};
        s.fps_display.update_mode = sValue;

        REQUIRE( SaveSections( s ) );

        Settings loaded = LoadSections();
        REQUIRE( loaded.fps_display.update_mode == sValue );
        REQUIRE( gamescope::fpsmath::UpdateModeFromInt( gamescope::fpsmath::UpdateModeToInt( loaded.fps_display.update_mode ) ) == sValue );
    }
}

// 2026-09-05: "per_second" was subsumed by Smoothing. A config written while
// it existed must still load, and the stored value must resolve to the
// Smoothing choice rather than an unknown one. The string itself is
// preserved on disk (ConfigManager does no rewriting); the mapping is
// fpsmath::UpdateModeToInt's fallback rule.
TEST_CASE( "fps_display.update_mode legacy per_second loads as Smoothing", "[config]" )
{
    TempConfigHome home;

    std::filesystem::create_directories( ConfigRoot() );
    std::ofstream( GlobalConfigPath() ) << R"({"fps_display": {"update_mode": "per_second"}})";

    Settings loaded = ResolvedSettings();
    REQUIRE( loaded.fps_display.update_mode == "per_second" );
    REQUIRE( gamescope::fpsmath::UpdateModeToInt( loaded.fps_display.update_mode ) == 0 );
    REQUIRE( std::string( gamescope::fpsmath::UpdateModeFromInt( gamescope::fpsmath::UpdateModeToInt( loaded.fps_display.update_mode ) ) ) == "smoothing" );
}

TEST_CASE( "fps_display.hide_above_enabled and hide_above_fps round-trip", "[config]" )
{
    for ( bool bValue : { true, false } )
    {
        TempConfigHome home;

        Settings s{};
        s.fps_display.hide_above_enabled = bValue;
        s.fps_display.hide_above_fps = 90.0f;

        REQUIRE( SaveSections( s ) );

        Settings loaded = LoadSections();
        REQUIRE( loaded.fps_display.hide_above_enabled == bValue );
        REQUIRE( loaded.fps_display.hide_above_fps == 90.0f );
    }
}

TEST_CASE( "fps_display.color_mode round-trips", "[config]" )
{
    for ( const std::string &sValue : { std::string( "fixed" ), std::string( "inverted" ) } )
    {
        TempConfigHome home;

        Settings s{};
        s.fps_display.color_mode = sValue;

        REQUIRE( SaveSections( s ) );

        Settings loaded = LoadSections();
        REQUIRE( loaded.fps_display.color_mode == sValue );
    }
}

// Outline thickness in px, 0..4 (2026-09-03: it was briefly a 0..1 opacity
// the same day -- an old 0..1 value is still a valid thickness, so both
// halves of the range must survive a round trip).
TEST_CASE( "fps_display.outline_strength round-trips across the whole 0-4 px range", "[config]" )
{
    for ( float flValue : { 0.0f, 0.25f, 0.5f, 1.0f, 2.5f, 4.0f } )
    {
        TempConfigHome home;

        Settings s{};
        s.fps_display.outline_strength = flValue;

        REQUIRE( SaveSections( s ) );

        Settings loaded = LoadSections();
        REQUIRE( loaded.fps_display.outline_strength == flValue );
    }
}

TEST_CASE( "fps_display.lag_detection_enabled round-trips", "[config]" )
{
    for ( bool bValue : { true, false } )
    {
        TempConfigHome home;

        Settings s{};
        s.fps_display.lag_detection_enabled = bValue;

        REQUIRE( SaveSections( s ) );

        Settings loaded = LoadSections();
        REQUIRE( loaded.fps_display.lag_detection_enabled == bValue );
    }
}

TEST_CASE( "fps_display.fps_shown round-trips, defaults to game, migrates the legacy bool", "[config]" )
{
    REQUIRE( Settings{}.fps_display.fps_shown == "game" );

    for ( const char *pszValue : { "game", "output", "both" } )
    {
        TempConfigHome home;

        Settings s{};
        s.fps_display.fps_shown = pszValue;

        REQUIRE( SaveSections( s ) );

        Settings loaded = LoadSections();
        REQUIRE( loaded.fps_display.fps_shown == pszValue );
    }

    // An existing config that predates the key loads as game.
    {
        TempConfigHome home;
        std::filesystem::create_directories( ConfigRoot() );
        std::ofstream( GlobalConfigPath() ) << R"({"fps_display": {"enabled": true}})";
        REQUIRE( ResolvedSettings().fps_display.fps_shown == "game" );
    }

    // Legacy count_generated_frames (true, no fps_shown) migrates to output.
    {
        TempConfigHome home;
        std::filesystem::create_directories( ConfigRoot() );
        std::ofstream( GlobalConfigPath() ) << R"({"fps_display": {"count_generated_frames": true}})";
        REQUIRE( ResolvedSettings().fps_display.fps_shown == "output" );
    }
    {
        TempConfigHome home;
        std::filesystem::create_directories( ConfigRoot() );
        std::ofstream( GlobalConfigPath() ) << R"({"fps_display": {"count_generated_frames": false}})";
        REQUIRE( ResolvedSettings().fps_display.fps_shown == "game" );
    }

    // fps_shown wins over the legacy key; garbage falls back to game.
    {
        TempConfigHome home;
        std::filesystem::create_directories( ConfigRoot() );
        std::ofstream( GlobalConfigPath() ) << R"({"fps_display": {"count_generated_frames": true, "fps_shown": "both"}})";
        REQUIRE( ResolvedSettings().fps_display.fps_shown == "both" );
    }
    {
        TempConfigHome home;
        std::filesystem::create_directories( ConfigRoot() );
        std::ofstream( GlobalConfigPath() ) << R"({"fps_display": {"fps_shown": "nonsense"}})";
        REQUIRE( ResolvedSettings().fps_display.fps_shown == "game" );
    }
}

// cursor_override_game (request #6, 2026-09-04): a separate opt-in from
// cursor_everywhere that substitutes the overlay's own pointer on the live
// compositing path (MouseCursor::getTexture(), steamcompmgr.cpp) instead of
// just the root-window fallback. Off by default -- see
// superdoc/features/cursor-pipeline.md.
TEST_CASE( "overlay.cursor_override_game round-trips", "[config]" )
{
    for ( bool bValue : { true, false } )
    {
        TempConfigHome home;

        Settings s{};
        s.overlay.cursor_override_game = bValue;

        REQUIRE( SaveGlobal( s ) );

        Settings loaded = LoadGlobal();
        REQUIRE( loaded.overlay.cursor_override_game == bValue );
    }
}

// Cursor Style: "pointy" persists, the default is "default", unknown strings load as default.
TEST_CASE( "overlay.cursor_style round-trips and unknown loads as default", "[config]" )
{
    {
        TempConfigHome home;
        REQUIRE( Settings{}.overlay.cursor_style == "default" );
        Settings s{};
        s.overlay.cursor_style = "pointy";
        REQUIRE( SaveGlobal( s ) );
        REQUIRE( LoadGlobal().overlay.cursor_style == "pointy" );
    }
    {
        TempConfigHome home;
        std::filesystem::create_directories( ConfigRoot() );
        std::ofstream( GlobalConfigPath() ) << "{ \"overlay\": { \"cursor_style\": \"sparkly\" } }";
        REQUIRE( LoadGlobal().overlay.cursor_style == "default" );
    }
}

// What the menu's themes store (Config/ThemeDefaults.h): all new keys, none in the
// way of an older build's display_scale / notification_scale / cursor_style.
TEST_CASE( "overlay theme keys round-trip and leave the old keys alone", "[config]" )
{
    TempConfigHome home;
    REQUIRE( SaveGlobal( Settings{} ) );
    {
        std::ifstream f( GlobalConfigPath() );
        const std::string sFile( std::istreambuf_iterator<char>( f ), {} );
        REQUIRE( sFile.find( "ui_scale" ) == std::string::npos );   // unset: not written
        REQUIRE_FALSE( LoadGlobal().overlay.ui_scale.has_value() );
        REQUIRE( LoadGlobal().overlay.animations == "full" );
    }
    Settings s{};
    s.overlay.display_scale = 1.5f;
    s.overlay.ui_scale = 1.125f;
    s.overlay.toast_scale = 0.75f;
    s.overlay.chosen = { "window_opacity", "cursor_style" };
    s.overlay.animations = "reduced";
    s.overlay.cursor_shape = "some_theme_arrow";
    REQUIRE( SaveGlobal( s ) );
    const Settings l = LoadGlobal();
    REQUIRE( l.overlay.display_scale == 1.5f );
    REQUIRE( l.overlay.ui_scale == 1.125f );
    REQUIRE( l.overlay.toast_scale == 0.75f );
    REQUIRE( l.overlay.chosen == s.overlay.chosen );
    REQUIRE( l.overlay.animations == "reduced" );
    REQUIRE( l.overlay.cursor_shape == "some_theme_arrow" );
    REQUIRE( l.overlay.cursor_style == "default" );
}

// The keys of the menu of 2026-12-25: absent in every older file, so each one has a
// value that keeps what such a file showed.
TEST_CASE( "the new menu's overlay keys round-trip, unknown words load as the default", "[config]" )
{
    {
        TempConfigHome home;
        std::filesystem::create_directories( ConfigRoot() );
        std::ofstream( GlobalConfigPath() ) << R"({"overlay": {"peek": false, "compact_mode": "x", "color_picker": 7,
            "keyboard_shape": "qwerty", "cursor_outline_color": 1122867}})";
        const Settings l = LoadGlobal();
        REQUIRE_FALSE( l.overlay.peek );   // nothing reads it, but an older build gets it back
        REQUIRE( l.overlay.compact_mode == "auto" );
        REQUIRE( l.overlay.color_picker == "hsva" );
        REQUIRE( l.overlay.keyboard_shape == "auto" );
        REQUIRE( ( l.overlay.rail_one_open && l.overlay.separator_lines && l.overlay.cursor_enabled ) );
        REQUIRE( l.overlay.cursor_outline_color_own == 1122867 );
    }
    TempConfigHome home;
    Settings s{};
    s.overlay.compact_mode = "enabled";
    s.overlay.rail_one_open = false;
    s.overlay.separator_lines = false;
    s.overlay.color_picker = "rgba";
    s.overlay.keyboard_shape = "iso";
    s.overlay.cursor_enabled = false;
    s.overlay.cursor_outline_color_own = 0x112233;
    REQUIRE( SaveGlobal( s ) );
    const Settings l = LoadGlobal();
    REQUIRE( l.overlay.compact_mode == "enabled" );
    REQUIRE_FALSE( l.overlay.rail_one_open );
    REQUIRE_FALSE( l.overlay.separator_lines );
    REQUIRE( l.overlay.color_picker == "rgba" );
    REQUIRE( l.overlay.keyboard_shape == "iso" );
    REQUIRE_FALSE( l.overlay.cursor_enabled );
    REQUIRE_FALSE( l.overlay.cursor_outline_color.has_value() );
    REQUIRE( l.overlay.cursor_outline_color_own == 0x112233 );
}

TEST_CASE( "a switch that is off remembers its number, level or colour", "[config]" )
{
    {
        TempConfigHome home;   // an older file: derived from what is set
        std::filesystem::create_directories( ConfigRoot() );
        std::ofstream( GlobalConfigPath() ) << R"({"gamescope": {"fps_limit": 97},
            "framegen": {"safety": "high", "hud_protection": "normal"},
            "fps_display": {"color_fps": 255, "margin_x": 11, "margin_y": 33, "anchor": "top-center"}})";
        const Settings l = ResolvedSettings();
        REQUIRE( l.gamescope.fps_limit_kept == 97 );
        REQUIRE( l.framegen.safety_level == "high" );
        REQUIRE( l.framegen.hud_protection_level == "normal" );
        REQUIRE( l.fps_display.color_fps_own == 255 );
        REQUIRE_FALSE( l.fps_display.margin.has_value() );
        REQUIRE( FpsMargin( l.fps_display ) == 33 );
        FpsDisplaySettings f = l.fps_display;   // in a corner both count, until the one margin is set
        REQUIRE_FALSE( FpsMarginsDiffer( f ) );
        f.anchor = "bottom-left";
        REQUIRE( FpsMarginsDiffer( f ) );
        REQUIRE( ( FpsMarginsOf( f ).x == 11 && FpsMarginsOf( f ).y == 33 && FpsMargin( f ) == 11 ) );
        f.margin = 8;
        REQUIRE( ( !FpsMarginsDiffer( f ) && FpsMarginsOf( f ).y == 8 ) );
        REQUIRE( l.reshade.enabled );
    }
    {
        TempConfigHome home;   // out of range: what the drawing makes of it, not the raw number
        std::filesystem::create_directories( ConfigRoot() );
        std::ofstream( GlobalConfigPath() ) << R"({"crosshair": {"line_length": -50, "dot_size": 100, "line_opacity": 7},
            "zoom": {"factor": 1e30}, "autoclicker": {"cps": 0}, "fps_display": {"margin_y": -3}})";
        const Settings l = ResolvedSettings();
        REQUIRE( ( l.crosshair.line_length == 0 && l.crosshair.dot_size == 100 && l.crosshair.line_opacity == 1.0f ) );
        REQUIRE( ( l.zoom.factor == 5.0f && l.autoclicker.cps == 1 && l.fps_display.margin_y == 0 ) );
    }
    TempConfigHome home;
    Settings s{};
    REQUIRE( s.gamescope.fps_limit_kept == 60 );
    s.gamescope.fps_limit_kept = 144;
    s.framegen.safety = "off";
    s.framegen.safety_level = "low";
    s.framegen.hud_protection = "off";
    s.framegen.hud_protection_level = "normal";
    s.framegen.ui_box_height = 100.0f * 37.0f / 1080.0f;
    s.fps_display.color_fps_own = 0xff8000;
    s.fps_display.margin = 5;
    s.reshade.enabled = false;
    REQUIRE( SaveSections( s ) );
    const Settings l = LoadSections();
    REQUIRE( l.gamescope.fps_limit == 0 );
    REQUIRE( l.gamescope.fps_limit_kept == 144 );
    REQUIRE( l.framegen.safety == "off" );
    REQUIRE( l.framegen.safety_level == "low" );
    REQUIRE( l.framegen.hud_protection_level == "normal" );
    REQUIRE( std::lround( l.framegen.ui_box_height * 1080.0f / 100.0f ) == 37 );
    REQUIRE_FALSE( l.fps_display.color_fps.has_value() );
    REQUIRE( l.fps_display.color_fps_own == 0xff8000 );
    REQUIRE( FpsMargin( l.fps_display ) == 5 );
    REQUIRE_FALSE( l.reshade.enabled );
}

// The two compatibility switches (Block direct scanout, Compress output images) are
// UNSET unless written: a global.json from before the keys existed loads them
// absent, a save of unset keys writes none, and a set key is written and kept.
TEST_CASE( "overlay compatibility switches are unset unless written", "[config]" )
{
    {
        TempConfigHome home;
        std::filesystem::create_directories( ConfigRoot() );
        std::ofstream( GlobalConfigPath() ) << "{ \"overlay\": {} }";
        Settings s = LoadGlobal();
        REQUIRE( !s.overlay.compress_output_images );
        REQUIRE( !s.overlay.diagnostics_block_scanout );
    }
    {
        // A save of untouched switches adds no key (so the file stays "absent").
        TempConfigHome home;
        Settings s{};
        REQUIRE( SaveGlobal( s ) );
        std::ifstream f( GlobalConfigPath() );
        const std::string sText( ( std::istreambuf_iterator<char>( f ) ), std::istreambuf_iterator<char>() );
        REQUIRE( sText.find( "compress_output_images" ) == std::string::npos );
        REQUIRE( sText.find( "diagnostics_block_scanout" ) == std::string::npos );
        REQUIRE( !LoadGlobal().overlay.compress_output_images );
    }
    for ( bool bValue : { true, false } )
    {
        TempConfigHome home;

        Settings s{};
        s.overlay.compress_output_images = bValue;
        s.overlay.diagnostics_block_scanout = !bValue;
        REQUIRE( SaveGlobal( s ) );
        Settings r = LoadGlobal();
        REQUIRE( r.overlay.compress_output_images == bValue );
        REQUIRE( r.overlay.diagnostics_block_scanout == !bValue );
        // A later save of the loaded settings keeps them present.
        REQUIRE( SaveGlobal( r ) );
        REQUIRE( LoadGlobal().overlay.compress_output_images == bValue );
    }
    {
        // An old file that carries both keys keeps them.
        TempConfigHome home;
        std::filesystem::create_directories( ConfigRoot() );
        std::ofstream( GlobalConfigPath() )
            << "{ \"overlay\": { \"compress_output_images\": false, \"diagnostics_block_scanout\": true } }";
        Settings s = LoadGlobal();
        REQUIRE( s.overlay.compress_output_images == false );
        REQUIRE( s.overlay.diagnostics_block_scanout == true );
    }
}

// The Steam overlay's two switches: global only, control Off and enabled On when absent.
TEST_CASE( "steam overlay switches default and round-trip through global.json", "[config]" )
{
    {
        TempConfigHome home;
        std::filesystem::create_directories( ConfigRoot() );
        std::ofstream( GlobalConfigPath() ) << "{ \"overlay\": {} }";
        Settings s = LoadGlobal();
        REQUIRE( s.overlay.steam_overlay_control == false );
        REQUIRE( s.overlay.steam_overlay_enabled == true );
    }
    for ( bool bValue : { true, false } )
    {
        TempConfigHome home;
        Settings s{};
        s.overlay.steam_overlay_control = bValue;
        s.overlay.steam_overlay_enabled = !bValue;
        REQUIRE( SaveGlobal( s ) );
        Settings r = LoadGlobal();
        REQUIRE( r.overlay.steam_overlay_control == bValue );
        REQUIRE( r.overlay.steam_overlay_enabled == !bValue );
    }
    {
        // Global only: a profile file never carries them.
        TempConfigHome home;
        Settings s{};
        s.overlay.steam_overlay_control = true;
        REQUIRE( SaveGlobal( s ) );
        std::ifstream f( GlobalConfigPath() );
        const std::string sGlobal( ( std::istreambuf_iterator<char>( f ) ), std::istreambuf_iterator<char>() );
        REQUIRE( sGlobal.find( "steam_overlay_control" ) != std::string::npos );
        REQUIRE( SaveSections( s ) );
        std::ifstream pf( ProfilePath( "T" ) );
        const std::string sProfile( ( std::istreambuf_iterator<char>( pf ) ), std::istreambuf_iterator<char>() );
        REQUIRE( !sProfile.empty() );
        REQUIRE( sProfile.find( "steam_overlay" ) == std::string::npos );
    }
}

// The drop shadow the outline replaced (2026-09-03): an old config still
// carrying shadow_strength must load cleanly and simply take
// outline_strength's default, not error and not inherit the old value.
TEST_CASE( "a config carrying the removed shadow_strength falls back to the outline default", "[config]" )
{
    TempConfigHome home;

    std::filesystem::create_directories( ConfigRoot() );
    std::ofstream( GlobalConfigPath() ) << R"({"fps_display": {
        "enabled": true,
        "shadow_strength": 0.75
    }})";

    Settings loaded = ResolvedSettings();
    REQUIRE( loaded.fps_display.enabled == true );
    REQUIRE( loaded.fps_display.outline_strength == Settings{}.fps_display.outline_strength );
}

// Phase 2 removed backdrop_enabled/backdrop_rounding/blend_mode outright
// (ConfigSchema.h's own comment) rather than deprecating them, and
// 2026-09-09 removed backdrop_opacity/backdrop_padding the same way when
// the backdrop itself went -- a config that still has any of those keys on
// disk must load cleanly, simply ignoring them, exactly like any other
// removed field this project has dropped (dock_scale,
// opacity_background, ...).
TEST_CASE( "a config carrying the removed backdrop keys loads and drops them", "[config]" )
{
    TempConfigHome home;

    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 3,
        "name": "T",
        "kind": "general",
        "fps_display": {
            "enabled": true,
            "font_size": 42.0,
            "outline_strength": 2.0,
            "backdrop_enabled": false,
            "backdrop_rounding": 4.0,
            "backdrop_opacity": 0.75,
            "backdrop_padding": 6.0,
            "blend_mode": "additive"
        }
    })";

    Settings loaded = LoadSections();
    // The keys the reader still knows survive the file's stale company --
    // an unknown key is skipped, it does not derail the object.
    REQUIRE( loaded.fps_display.enabled == true );
    REQUIRE( loaded.fps_display.font_size == 42.0f );
    REQUIRE( loaded.fps_display.outline_strength == 2.0f );
    // Compiled-in defaults for every field this file never wrote.
    REQUIRE( loaded.fps_display.update_mode == "smoothing" );
    REQUIRE( loaded.fps_display.color_mode == "fixed" );
    REQUIRE( loaded.fps_display.hide_above_enabled == false );
    REQUIRE( loaded.fps_display.lag_detection_enabled == true );

    // ...and the next write drops every removed key, rather than carrying a
    // value nothing reads forward forever.
    REQUIRE( SaveSections( loaded ) );
    std::ifstream in( ProfilePath( "T" ) );
    const std::string sWritten( ( std::istreambuf_iterator<char>( in ) ),
                                  std::istreambuf_iterator<char>() );
    REQUIRE( sWritten.find( "backdrop_opacity" ) == std::string::npos );
    REQUIRE( sWritten.find( "backdrop_padding" ) == std::string::npos );
    REQUIRE( sWritten.find( "backdrop_enabled" ) == std::string::npos );
    REQUIRE( sWritten.find( "backdrop_rounding" ) == std::string::npos );
    REQUIRE( sWritten.find( "blend_mode" ) == std::string::npos );
    // Not a blanket "the file shrank" assertion -- the live keys are still there.
    REQUIRE( sWritten.find( "outline_strength" ) != std::string::npos );
}

// Schema 4 -> 5 (2026-09-14, the user's follow-up: "Make the 'Leave dark
// scenes alone' part individual settings for both Adaptive Gamma and
// Adaptive Brightness"). Schema 4 -- the version this key was born at,
// earlier the SAME day -- had ONE shared "reshade.dark_floor" key read by
// both effects; ConfigManager.cpp's Migrate_4_to_5() must copy that single
// value into BOTH of the new per-effect keys, not just one, and not drop it
// on the floor. See ConfigSchema.h's kCurrentSchemaVersion comment.
TEST_CASE( "a schema-4 file's shared reshade.dark_floor migrates into both per-effect keys", "[config]" )
{
    TempConfigHome home;

    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 4,
        "name": "T",
        "kind": "general",
        "reshade": {
            "dark_floor": 0.12,
            "adaptive_gamma": {
                "max_lift": 3.5
            }
        }
    })";

    Settings loaded = LoadSections();
    // Both new keys take the OLD shared value -- not the compiled-in
    // default, and not only whichever effect object happened to already
    // exist in the file (adaptive_gamma's did, above; adaptive_brightness's
    // did not, and still must get it).
    REQUIRE_THAT( loaded.reshade.adaptive_brightness.dark_floor, Catch::Matchers::WithinAbs( 0.12, 1e-6 ) );
    REQUIRE_THAT( loaded.reshade.adaptive_gamma.dark_floor, Catch::Matchers::WithinAbs( 0.12, 1e-6 ) );
    // A field the file DID set under the effect the old key's sibling
    // object already had survives the migration untouched.
    REQUIRE_THAT( loaded.reshade.adaptive_gamma.max_lift, Catch::Matchers::WithinAbs( 3.5, 1e-6 ) );

    // ...and the next write drops the old shared key for good, never
    // carrying it forward once both new ones hold the value.
    REQUIRE( SaveSections( loaded ) );
    std::ifstream in( ProfilePath( "T" ) );
    const std::string sWritten( ( std::istreambuf_iterator<char>( in ) ),
                                  std::istreambuf_iterator<char>() );
    // The two NEW per-effect keys are present (as substrings of their own
    // object -- "dark_floor" appears twice, once per effect).
    size_t nCount = 0;
    for ( size_t pos = sWritten.find( "dark_floor" ); pos != std::string::npos;
          pos = sWritten.find( "dark_floor", pos + 1 ) )
        ++nCount;
    REQUIRE( nCount == 2 );
}

// A file with NO dark_floor key anywhere (schema 0..3, or a schema-4/5 file
// that never touched it) resolves both per-effect fields to their
// compiled-in default -- the ordinary "absent key -> default" story every
// additive field in this schema follows, unaffected by the migration above.
TEST_CASE( "a file with no dark_floor key at all resolves both per-effect fields to the default", "[config]" )
{
    TempConfigHome home;

    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 3,
        "name": "T",
        "kind": "general",
        "gamescope": { "filter": "FSR" }
    })";

    Settings loaded = LoadSections();
    REQUIRE_THAT( loaded.reshade.adaptive_brightness.dark_floor, Catch::Matchers::WithinAbs( 0.03, 1e-6 ) );
    REQUIRE_THAT( loaded.reshade.adaptive_gamma.dark_floor, Catch::Matchers::WithinAbs( 0.03, 1e-6 ) );
    REQUIRE( loaded.gamescope.filter == "FSR" );   // the file loaded at all
}

// Both new fields round-trip independently through SaveProfile/LoadProfile
// at values that DIFFER from each other and from the default -- the split
// itself, exercised the ordinary way rather than through a migration.
TEST_CASE( "reshade.adaptive_{brightness,gamma}.dark_floor round-trip independently", "[config]" )
{
    TempConfigHome home;

    Settings s{};
    s.reshade.adaptive_brightness.dark_floor = 0.08f;
    s.reshade.adaptive_gamma.dark_floor = 0.25f;
    REQUIRE( SaveSections( s ) );

    Settings loaded = LoadSections();
    REQUIRE_THAT( loaded.reshade.adaptive_brightness.dark_floor, Catch::Matchers::WithinAbs( 0.08, 1e-6 ) );
    REQUIRE_THAT( loaded.reshade.adaptive_gamma.dark_floor, Catch::Matchers::WithinAbs( 0.25, 1e-6 ) );
}

TEST_CASE( "queued writes flush to disk without blocking the caller inline", "[config]" )
{
    TempConfigHome home;

    Settings s{};
    s.overlay.display_scale = 1.35f;
    EnqueueGlobalWrite( s );
    FlushPendingWrites();

    REQUIRE( LoadGlobal().overlay.display_scale == 1.35f );
}

namespace
{
    // Points RITZ_GS_APPID at `sAppId` (highest-precedence env var,
    // ResolveAppId's decision 21 order) for the lifetime of the object, and
    // resets ConfigManager's session-routing cache (SessionAppId/
    // IsSessionOverrideActive/ConfigGeneration) on both construction and
    // destruction - production never re-resolves an app id mid-process, but
    // catch2 runs every [config]-tagged TEST_CASE in one shared process, so
    // each M7 routing test needs its own clean session identity.
    struct ScopedSessionAppId
    {
        explicit ScopedSessionAppId( const char *pszAppId )
        {
            ResetSessionRoutingForTests();
            if ( pszAppId )
                setenv( "RITZ_GS_APPID", pszAppId, 1 );
            else
                unsetenv( "RITZ_GS_APPID" );
        }

        ~ScopedSessionAppId()
        {
            unsetenv( "RITZ_GS_APPID" );
            ResetSessionRoutingForTests();
        }
    };
}

TEST_CASE( "an Appearance edit is never clobbered by a later routed write from a stale panel cache", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( nullptr );

    // Simulates PanelDisplay.cpp's EnsureConfigLoaded(): loads the full
    // resolved Settings once, at panel-open time, before the user ever
    // touches the Appearance area.
    Settings displayPanelCache = ResolvedSettings();

    // User edits an Appearance slider: PanelConfig.cpp's QueueGeneralSave()
    // mutates just the overlay field on its own cache and writes it.
    Settings generalTabCache = LoadGlobal();
    generalTabCache.overlay.display_scale = 1.3f;
    EnqueueGlobalWrite( generalTabCache );
    FlushPendingWrites();
    REQUIRE( LoadGlobal().overlay.display_scale == 1.3f );

    // User now edits a Display slider. PanelDisplay never reloaded its cache
    // (an Appearance edit deliberately never bumps ConfigGeneration), so its
    // own `overlay` sub-object is still the default. A routed write goes
    // into the session profile and never carries `overlay` at all.
    displayPanelCache.gamescope.filter = "FSR";
    EnqueueRoutedWrite( displayPanelCache );
    FlushPendingWrites();

    REQUIRE( LoadGlobal().overlay.display_scale == 1.3f );
    REQUIRE( ResolvedSettings().gamescope.filter == "FSR" );
    REQUIRE( ResolvedSettings().overlay.display_scale == 1.3f ); // the resolved struct is whole
}

TEST_CASE( "loading sweeps this config's own stale atomic-write temp files, but never a live writer's", "[config]" )
{
    // Covers #21: WriteFileAtomic's write-temp-then-rename can be
    // interrupted (process killed) between the temp write and the rename,
    // orphaning a "<path>.tmp-<pid>" file that nothing used to clean up.
    TempConfigHome home;

    Settings s{};
    s.overlay.display_scale = 1.4f;
    REQUIRE( SaveGlobal( s ) );

    std::string sGlobalPath = GlobalConfigPath();

    // A dead pid: fork a child that exits immediately and reap it, so its
    // pid is guaranteed to no longer be running by the time we use it -
    // this is what the sweep must remove.
    pid_t deadPid = fork();
    REQUIRE( deadPid >= 0 );
    if ( deadPid == 0 )
        _exit( 0 );
    int status = 0;
    REQUIRE( waitpid( deadPid, &status, 0 ) == deadPid );

    std::string sStaleTemp = sGlobalPath + ".tmp-" + std::to_string( (long)deadPid );
    std::string sLiveTemp = sGlobalPath + ".tmp-" + std::to_string( (long)getpid() );

    {
        std::ofstream stale( sStaleTemp );
        stale << "{}";
    }
    {
        std::ofstream live( sLiveTemp );
        live << "{}";
    }
    REQUIRE( std::filesystem::exists( sStaleTemp ) );
    REQUIRE( std::filesystem::exists( sLiveTemp ) );

    // LoadGlobal() sweeps global.json's own temp files as a side effect.
    LoadGlobal();

    // The dead pid's temp file is orphaned litter - gone.
    REQUIRE_FALSE( std::filesystem::exists( sStaleTemp ) );
    // This process's own pid is alive (it's us), so a temp file "owned" by
    // it must never be touched - it could belong to a write in flight.
    REQUIRE( std::filesystem::exists( sLiveTemp ) );

    // The real config file itself must be untouched by the sweep.
    REQUIRE( std::filesystem::exists( sGlobalPath ) );
    REQUIRE( LoadGlobal().overlay.display_scale == 1.4f );

    std::filesystem::remove( sLiveTemp );
}

// ---- issue #43: disabling an override must never delete the config file ----
// (DECISIONS.md #19's amendment.)

TEST_CASE( "panel geometry round-trips through SaveGlobal/LoadGlobal", "[config]" )
{
    TempConfigHome home;

    Settings global{};
    global.overlay.panel_geometry[ "display" ] = PanelGeometry{ 120.0f, 80.0f, 500.0f, 360.0f };
    global.overlay.panel_geometry[ "audio" ] = PanelGeometry{ 900.0f, 40.0f, 420.0f, 220.0f };
    REQUIRE( SaveGlobal( global ) );

    Settings loaded = LoadGlobal();
    REQUIRE( loaded.overlay.panel_geometry.size() == 2 );
    REQUIRE( loaded.overlay.panel_geometry.at( "display" ).x == 120.0f );
    REQUIRE( loaded.overlay.panel_geometry.at( "display" ).y == 80.0f );
    REQUIRE( loaded.overlay.panel_geometry.at( "display" ).w == 500.0f );
    REQUIRE( loaded.overlay.panel_geometry.at( "display" ).h == 360.0f );
    REQUIRE( loaded.overlay.panel_geometry.at( "audio" ).w == 420.0f );

    // Process-level UI preference, same "global.json only" rule as
}

TEST_CASE( "an unrecognized panel_geometry key in an old config is ignored, not fatal", "[config]" )
{
    TempConfigHome home;

    std::filesystem::create_directories( ConfigRoot() );
    // "fps" is the pre-issue-#27 key for the panel Chrome.h's PanelId enum
    // now calls SystemMonitor (Fps -> SystemMonitor rename, Chrome.h's own
    // comment) - an old config on disk can still carry it under a build
    // that no longer has a case for it in Chrome.cpp's PanelKey(). It must
    // parse harmlessly alongside a normal, currently-recognized entry, and
    // must not disturb an unrelated section of the same file.
    std::ofstream( GlobalConfigPath() ) << R"({
        "schema_version": 1,
        "gamescope": { "filter": "FSR" },
        "overlay": {
            "panel_geometry": {
                "fps": { "x": 10.0, "y": 10.0, "w": 300.0, "h": 200.0 },
                "system_monitor": { "x": 50.0, "y": 60.0, "w": 480.0, "h": 300.0 }
            }
        }
    })";

    Settings s = LoadGlobal();
    REQUIRE( ResolvedSettings().gamescope.filter == "FSR" ); // unrelated section untouched (migrated into Default)
    REQUIRE( s.overlay.panel_geometry.count( "fps" ) == 1 ); // parsed, not dropped
    REQUIRE( s.overlay.panel_geometry.at( "system_monitor" ).w == 480.0f );
}

TEST_CASE( "a malformed single panel_geometry entry is skipped, not the whole map or file", "[config]" )
{
    TempConfigHome home;

    std::filesystem::create_directories( ConfigRoot() );
    std::ofstream( GlobalConfigPath() ) << R"({
        "schema_version": 1,
        "gamescope": { "filter": "NIS" },
        "overlay": {
            "panel_geometry": {
                "shaders": "not an object",
                "audio": { "x": 5.0, "y": 5.0, "w": -10.0, "h": 200.0 },
                "config": { "x": 15.0, "y": 25.0, "w": 400.0, "h": 240.0 }
            }
        }
    })";

    Settings s = LoadGlobal();
    REQUIRE( ResolvedSettings().gamescope.filter == "NIS" ); // unrelated section untouched (migrated into Default)
    REQUIRE( s.overlay.panel_geometry.count( "shaders" ) == 0 ); // not an object
    REQUIRE( s.overlay.panel_geometry.count( "audio" ) == 0 );   // non-positive width
    REQUIRE( s.overlay.panel_geometry.at( "config" ).w == 400.0f ); // the one valid entry survives
}

TEST_CASE( "EnqueueGeometryWrite saves one panel's geometry without clobbering an unrelated concurrent write", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( nullptr );

    // An Appearance edit lands first.
    Settings appearanceEdit = LoadGlobal();
    appearanceEdit.overlay.accent_hue = 123.0f;
    EnqueueGlobalWrite( appearanceEdit );
    FlushPendingWrites();
    REQUIRE( LoadGlobal().overlay.accent_hue == 123.0f );

    // Chrome.cpp's own geometry autosave never loads or holds the other
    // overlay fields - it must not revert the edit above just because it
    // only means to save one panel's position (EnqueueGeometryWrite's own
    // comment: patches the in-memory mirror rather than a caller-supplied
    // whole struct).
    PanelGeometry geom{ 200.0f, 150.0f, 440.0f, 300.0f };
    EnqueueGeometryWrite( "audio", geom );
    FlushPendingWrites();

    Settings after = LoadGlobal();
    REQUIRE( after.overlay.accent_hue == 123.0f ); // survived the geometry write
    REQUIRE( after.overlay.panel_geometry.at( "audio" ).x == 200.0f );
    REQUIRE( after.overlay.panel_geometry.at( "audio" ).w == 440.0f );

    // And the reverse direction: a later Appearance edit (PanelConfig.cpp's
    // QueueGeneralSave(), which starts from a fresh LoadGlobal()) must not
    // lose the just-saved geometry either.
    Settings generalEdit = LoadGlobal();
    generalEdit.overlay.display_scale = 1.2f;
    EnqueueGlobalWrite( generalEdit );
    FlushPendingWrites();

    Settings final_ = LoadGlobal();
    REQUIRE( final_.overlay.display_scale == 1.2f );
    REQUIRE( final_.overlay.panel_geometry.at( "audio" ).w == 440.0f );
}

// ---- settings-audit 2026-09-07 item 1: the global-section per-field merge ----

TEST_CASE( "a second writer with a stale copy cannot revert another writer's global-section field", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( nullptr );

    // Two panels, two long-lived copies of the SAME `overlay` object:
    // PanelConfig.cpp's s_GeneralSettings (Appearance + the Profiles
    // filter) and PanelCursor.cpp's s_Settings. Distinct objects, which is
    // exactly what identifies the caller to the merge -- each panel passes
    // its own file-static struct.
    Settings appearance = LoadGlobal();
    Settings cursor     = LoadGlobal();   // loaded now; goes stale below

    // The Appearance area edits its own fields.
    appearance.overlay.accent_hue = 255.0f;
    appearance.overlay.display_scale = 1.05f;
    appearance.overlay.background_darkening = 0.85f;
    appearance.overlay.profiles_filter_other_games = false;
    EnqueueGlobalWrite( appearance );
    FlushPendingWrites();
    REQUIRE( LoadGlobal().overlay.accent_hue == 255.0f );

    // The Cursor area now saves ONE field from a copy that still holds the
    // pre-edit hue, scale, darkening and filter. Measured before the merge
    // (settings-audit 2026-09-07): this single write put nine Appearance/
    // Profiles fields back on disk, in all three routing situations.
    cursor.overlay.cursor_scale = 0.9f;
    EnqueueGlobalWrite( cursor );
    FlushPendingWrites();

    Settings after = LoadGlobal();
    REQUIRE( after.overlay.cursor_scale == 0.9f );            // the Cursor edit landed
    REQUIRE( after.overlay.accent_hue == 255.0f );            // and reverted nothing
    REQUIRE( after.overlay.display_scale == 1.05f );
    REQUIRE( after.overlay.background_darkening == 0.85f );
    REQUIRE_FALSE( after.overlay.profiles_filter_other_games );

    // Symmetric in the other direction: the Appearance copy is now the
    // stale one (it has never seen cursor_scale = 0.9).
    appearance.overlay.background_blur = 0.95f;
    EnqueueGlobalWrite( appearance );
    FlushPendingWrites();

    Settings final2 = LoadGlobal();
    REQUIRE( final2.overlay.background_blur == 0.95f );       // the Appearance edit landed
    REQUIRE( final2.overlay.cursor_scale == 0.9f );           // and reverted nothing

    // A deliberate revert is still a write: setting a field BACK to the
    // value this caller last wrote it to must reach disk, or the merge
    // would have turned "undo my own edit" into a no-op.
    appearance.overlay.accent_hue = 218.0f;
    EnqueueGlobalWrite( appearance );
    FlushPendingWrites();
    REQUIRE( LoadGlobal().overlay.accent_hue == 218.0f );
    REQUIRE( LoadGlobal().overlay.cursor_scale == 0.9f );
}

TEST_CASE( "EnqueueOverlayWrite merges per field too, against its own caller identity", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( nullptr );

    // Shell.cpp/Chrome.cpp write the bare OverlaySettings rather than a
    // whole Settings; that path is keyed by the OverlaySettings' address
    // and must obey the same rule.
    Settings appearance = LoadGlobal();
    OverlaySettings other = LoadGlobal().overlay;

    appearance.overlay.accent_hue = 300.0f;
    EnqueueGlobalWrite( appearance );
    FlushPendingWrites();

    other.notification_scale = 1.05f;   // stale for accent_hue
    EnqueueOverlayWrite( other );
    FlushPendingWrites();

    Settings after = LoadGlobal();
    REQUIRE( after.overlay.notification_scale == 1.05f );
    REQUIRE( after.overlay.accent_hue == 300.0f );
}

TEST_CASE( "gamescope.force_grab_cursor round-trips and defaults to off", "[config]" )
{
    // settings-audit 2026-09-07 item 2: "Force grab cursor" was saved but
    // never seeded at startup, so a stored `true` read as off after a
    // relaunch until some Display row happened to reload the area and
    // re-push it. The fix is main.cpp's apply_ritz_config_to_startup_state()
    // assigning g_bForceRelativeMouse from this field, beside the
    // g_bForceWindowsFullscreenStartup seed and before BOTH getopt loops,
    // so an explicit --force-grab-cursor still wins.
    //
    // Only the config-layer half is pinned here, for the same reason the
    // force_windows_fullscreen case above states: main.cpp is not linked
    // into this binary and there is no argv or CLI concept at this layer.
    // The seed itself is measured end-to-end by scripts/settings-audit.sh's
    // survives-restart column on the row this field backs -- input.
    // force_grab_cursor since 2026-09-27 (PanelInput.cpp; the row moved out
    // of display.general, this field and its startup seed did not), which
    // relaunches the real binary in all three routing situations.
    TempConfigHome home;

    Settings s{};
    REQUIRE_FALSE( s.gamescope.force_grab_cursor );

    s.gamescope.force_grab_cursor = true;
    REQUIRE( SaveSections( s ) );

    Settings loaded = LoadSections();
    REQUIRE( loaded.gamescope.force_grab_cursor );
}

TEST_CASE( "gamescope.force_grab_keyboard round-trips and defaults to off", "[config]" )
{
    // input.general's second row (2026-09-27, PanelInput.cpp): mirrors
    // -g/--grab's runtime effect on main.hpp's g_bGrabbed, the same
    // relationship force_grab_cursor above has to g_bForceRelativeMouse.
    // Only the config-layer round-trip is pinned here -- main.cpp (the CLI
    // flag) and SDLBackend.cpp/WaylandBackend.cpp (the live/backend-startup
    // paths) are not linked into this binary; see PanelInput.cpp's own
    // header comment for what "live" means per backend and
    // superdoc/features/input-general.md.
    TempConfigHome home;

    Settings s{};
    REQUIRE_FALSE( s.gamescope.force_grab_keyboard );

    s.gamescope.force_grab_keyboard = true;
    REQUIRE( SaveSections( s ) );

    Settings loaded = LoadSections();
    REQUIRE( loaded.gamescope.force_grab_keyboard );
}

TEST_CASE( "gamescope.nested_lock_aspect round-trips and defaults to on", "[config]" )
{
    // settings-audit 2026-09-07 item 3: the Custom size steppers' "Lock
    // aspect ratio" switch used to be a file-static bool, so it was the one
    // registered row with no config field at all. It is persisted beside
    // the size it constrains (ConfigSchema.h's own comment for why).
    TempConfigHome home;

    Settings s{};
    REQUIRE( s.gamescope.nested_lock_aspect );

    s.gamescope.nested_lock_aspect = false;
    REQUIRE( SaveSections( s ) );

    Settings loaded = LoadSections();
    REQUIRE_FALSE( loaded.gamescope.nested_lock_aspect );
}

// =========================================================================
//  An existing config must load with every value intact
// =========================================================================
// The user's two standing rules, and the ones this project has actually
// broken before: an existing config keeps loading with its values intact,
// and nothing deletes or rewrites one on its own. Profiles v2's migration is
// the one deliberate rewrite -- and it is asserted here to keep every value,
// with the old games/ files untouched (the migration tests below).
TEST_CASE( "a config written before the E2 rework loads with every value intact", "[config]" )
{
    TempConfigHome home;

    // A config as a user would already have it on disk -- every key the
    // Setup areas bind to, at a non-default value, so a field silently
    // reverting to its default is a failure rather than a coincidence.
    const std::string sGlobal = R"({
  "version": 1,
  "overlay": {
    "accent_hue": 291.0,
    "display_scale": 1.75,
    "dock_scale": 1.4,
    "notification_scale": 1.1,
    "opacity_windows_focused": 0.77,
    "opacity_windows_unfocused": 0.55,
    "opacity_dock": 0.66,
    "window_opacity": 0.6,
    "opacity_notifications": 0.88,
    "background_blur": 0.42,
    "background_darkening": 0.31,
    "notification_placement": "bottom-left"
  },
  "notifications": { "muted": true },
  "audio": { "manual_node_binary": "floorp" },
  "last_applied_profile": "Handheld 40 fps"
})";

    const std::filesystem::path pathGlobal = home.dir / "gamescope-ritz" / "global.json";
    std::filesystem::create_directories( pathGlobal.parent_path() );
    {
        std::ofstream f( pathGlobal );
        f << sGlobal;
    }

    Settings g = LoadGlobal();

    REQUIRE( g.overlay.accent_hue == 291.0f );
    REQUIRE( g.overlay.display_scale == 1.75f );
    // dock_scale is deliberately NOT asserted: it was removed 2026-08-24
    // with the dock. The key is still in the fixture above on purpose --
    // an old config carrying a removed key still loads.
    REQUIRE( g.overlay.notification_scale == 1.1f );
    // opacity_windows_focused/unfocused and opacity_dock are deliberately
    // NOT asserted: removed 2026-09-06 with the surfaces they targeted
    // (see ConfigSchema.h). The keys stay in the fixture above on purpose --
    // an old config carrying removed keys still loads.
    REQUIRE( g.overlay.window_opacity == 0.6f );
    REQUIRE( g.overlay.opacity_notifications == 0.88f );
    REQUIRE( g.overlay.background_blur == 0.42f );
    REQUIRE( g.overlay.background_darkening == 0.31f );
    REQUIRE( g.overlay.notification_placement == "bottom-left" );
    // The per-layer section moved into the Default profile the migration
    // created; a global-only audio node (no game to bind it to) and the
    // provenance breadcrumb are dropped, as documented.
    REQUIRE( ResolvedSettings().notifications.muted == true );
    REQUIRE( SessionProfile() == "Default" );
}

// dock_scale was removed 2026-08-24 with the dock itself. Existing configs
// carry the key. Reading a schema-3 config with it is completely uneventful
// (the parse looks keys up by name, so an unknown key is never consulted)
// and the file is not touched; writing drops it -- a real, one-way loss for
// a removed feature, asserted here rather than left as folklore.
TEST_CASE( "a config carrying the removed dock_scale key loads cleanly, and drops it on the next write", "[config]" )
{
    TempConfigHome home;

    const std::string sGlobal = R"({
  "schema_version": 3,
  "overlay": {
    "dock_scale": 1.4,
    "display_scale": 1.75,
    "notification_scale": 1.1
  },
  "profiles": { "last_general": "", "games": {} }
})";

    const std::filesystem::path pathGlobal = home.dir / "gamescope-ritz" / "global.json";
    std::filesystem::create_directories( pathGlobal.parent_path() );
    {
        std::ofstream f( pathGlobal );
        f << sGlobal;
    }
    const auto tWritten = std::filesystem::last_write_time( pathGlobal );

    Settings g = LoadGlobal();

    // The removed key did not disturb the keys around it.
    REQUIRE( g.overlay.display_scale == 1.75f );
    REQUIRE( g.overlay.notification_scale == 1.1f );

    // Reading did not rewrite the file - the key is still on disk, untouched.
    REQUIRE( std::filesystem::last_write_time( pathGlobal ) == tWritten );
    {
        std::ifstream in( pathGlobal );
        const std::string sStillOnDisk( ( std::istreambuf_iterator<char>( in ) ),
                                          std::istreambuf_iterator<char>() );
        REQUIRE( sStillOnDisk.find( "dock_scale" ) != std::string::npos );
    }

    // The next write drops it, and keeps everything the struct still has.
    EnqueueGlobalWrite( g );
    FlushPendingWrites();

    std::ifstream in( pathGlobal );
    const std::string sAfter( ( std::istreambuf_iterator<char>( in ) ),
                                std::istreambuf_iterator<char>() );
    REQUIRE( sAfter.find( "dock_scale" ) == std::string::npos );
    REQUIRE( sAfter.find( "display_scale" ) != std::string::npos );

    Settings reloaded = LoadGlobal();
    REQUIRE( reloaded.overlay.display_scale == 1.75f );
    REQUIRE( reloaded.overlay.notification_scale == 1.1f );
}

// ---- Requests #2/#3, 2026-09-04: vibrancy range + shadow lift -----------
//
// The field under test here is reshade.SATURATION as of 2026-09-08 (renamed
// from reshade.vibrancy -- see ConfigSchema.h's kCurrentSchemaVersion 3->4
// comment and shader-effects.md's "Saturation / Vibrancy split"). These
// cases predate that rename and still describe the 1->2 multiplier-range
// migration; only the struct field/JSON key they assert into moved.

TEST_CASE( "a fresh config (no file at all) resolves saturation strength to neutral (1.0), not greyscale", "[config]" )
{
    TempConfigHome home;

    // No file on disk yet - this exercises ConfigSchema.h's compiled-in
    // default member initializer, not JGetFloat's fallback path. Under the
    // old additive-boost meaning, 0.0 was neutral; under the new
    // multiplier meaning, 0.0 is full greyscale, so the struct default had
    // to move to 1.0 along with the semantic change, or a fresh install
    // would open with a desaturated screen.
    Settings s = ResolvedSettings();
    REQUIRE( s.reshade.saturation.strength == 1.0f );
}

TEST_CASE( "reshade.saturation.strength round-trips across the whole 0.0-3.0 multiplier range", "[config]" )
{
    for ( float flValue : { 0.0f, 0.5f, 1.0f, 1.5f, 2.0f, 3.0f } )
    {
        TempConfigHome home;

        Settings s{};
        s.reshade.saturation.strength = flValue;

        REQUIRE( SaveSections( s ) );

        Settings loaded = LoadSections();
        REQUIRE( loaded.reshade.saturation.strength == flValue );
    }
}

// A freshly-saved config already carries the current schema_version, so it
// takes the "nothing to migrate" path through Migrate_1_to_2 - this pins
// that a same-version round trip is a true no-op, not just "close enough".
TEST_CASE( "a config saved under the current schema round-trips saturation strength unmigrated", "[config]" )
{
    TempConfigHome home;

    Settings s{};
    s.reshade.saturation.strength = 0.0f; // greyscale under the CURRENT meaning
    REQUIRE( SaveSections( s ) );

    Settings loaded = LoadSections();
    REQUIRE( loaded.reshade.saturation.strength == 0.0f ); // not bumped to 1.0 again
}

// Request #2's actual concern: a schema-1 file (the only schema this fork
// ever shipped before today) must not have its untouched, neutral 0.0
// silently reread as full greyscale under the new 0.0-3.0 meaning.
// Migrate_1_to_2 (ConfigManager.cpp) shifts the whole old range onto the
// new one by the constant that carries old-neutral to new-neutral (+1.0),
// then clamps into 0.0..3.0 - exercised here at old min/neutral/max. The
// file below still writes the OLD "vibrancy" key (that is what a real
// schema-1 file has); Migrate_3_to_4 renames it to "saturation" in the
// same load, after Migrate_1_to_2 has already rescaled the value under it.
TEST_CASE( "a schema-1 config's vibrancy.strength migrates from the old additive scale to the new multiplier scale, under the renamed key", "[config]" )
{
    struct Case { float flOld; float flExpectedNew; };
    for ( const Case &c : { Case{ 0.0f, 1.0f }, Case{ -1.0f, 0.0f }, Case{ 1.0f, 2.0f }, Case{ -0.4f, 0.6f } } )
    {
        TempConfigHome home;
        std::filesystem::create_directories( ConfigRoot() );

        std::ofstream( GlobalConfigPath() ) << R"({
            "schema_version": 1,
            "reshade": { "vibrancy": { "enabled": true, "strength": )" << c.flOld << R"( } }
        })";

        Settings s = ResolvedSettings();
        REQUIRE( s.reshade.saturation.enabled == true );        // unrelated field untouched
        REQUIRE( s.reshade.saturation.strength == c.flExpectedNew );
        // The NEW Vibrancy effect has no old data to migrate: it must not
        // pick up the old vibrancy object's fields (wrong shape, wrong
        // scale) -- it simply takes its own compiled-in defaults.
        REQUIRE( s.reshade.vibrancy.enabled == false );
        REQUIRE( s.reshade.vibrancy.strength == 0.0f );
    }
}

// A config with no schema_version key at all (predates the field itself)
// takes the same migration path as an explicit schema_version 1 - both
// predate the vibrancy rename.
TEST_CASE( "a config with no schema_version field at all also migrates vibrancy.strength under the renamed key", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() );

    std::ofstream( GlobalConfigPath() ) << R"({
        "reshade": { "vibrancy": { "strength": 0.0 } }
    })";

    Settings s = ResolvedSettings();
    REQUIRE( s.reshade.saturation.strength == 1.0f );
}

// The 2026-09-08 rename itself: a schema-3 PROFILE file (the shape every
// profile on disk was in immediately before this change -- post value-
// rescale, pre key-rename; Profiles v2 means the "reshade" section lives in
// profiles/<Name>.json, never in global.json, so the file under test here
// is a profile file written directly, not global.json) with the OLD
// "vibrancy" key must load into the renamed "saturation" field without
// error, and the file must be rewritten under the new key the next time
// anything saves it (the general "an old config carrying the old key loads
// fine, and self-heals on next write" contract). Uses SaveSections/
// LoadSections's own profile name ("T") so this needs no extra helper.
TEST_CASE( "a schema-3 profile's vibrancy key renames to saturation on load and rewrites on save", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );

    std::ofstream( ConfigRoot() + "/profiles/T.json" ) << R"({
        "schema_version": 3,
        "name": "T",
        "kind": "general",
        "reshade": { "vibrancy": { "enabled": true, "strength": 2.5, "protect_skin_tones": false } }
    })";

    Settings s = LoadSections();
    REQUIRE( s.reshade.saturation.enabled == true );
    REQUIRE( s.reshade.saturation.strength == 2.5f );
    REQUIRE( s.reshade.saturation.protect_skin_tones == false );
    REQUIRE( s.reshade.vibrancy.enabled == false );   // new effect, no old data
    REQUIRE( s.reshade.vibrancy.strength == 0.0f );

    // Self-heal: saving what was just loaded rewrites the profile file
    // under the current schema shape -- checked by round-tripping
    // through the struct, since "vibrancy" now legitimately appears in the
    // file too (the new effect's own, separate, empty object).
    REQUIRE( SaveSections( s ) );
    Settings resaved = LoadSections();
    REQUIRE( resaved.reshade.saturation.strength == 2.5f );
    REQUIRE( resaved.reshade.saturation.protect_skin_tones == false );
    REQUIRE( resaved.reshade.vibrancy.strength == 0.0f );
}

// Color Boost (2026-10-29): additive key, no schema bump. A profile that never
// mentions it loads as off with the 1.0 default strength; one that sets it
// round-trips through SaveSections/LoadSections.
TEST_CASE( "reshade.color_boost defaults off at strength 0.5 and round-trips", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );

    std::ofstream( ConfigRoot() + "/profiles/T.json" ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "reshade": { "vibrancy": { "enabled": true, "strength": 1.0 } }
    })";
    Settings s = LoadSections();
    REQUIRE( s.reshade.color_boost.enabled == false );
    REQUIRE( s.reshade.color_boost.strength == 0.5f );

    s.reshade.color_boost.enabled = true;
    s.reshade.color_boost.strength = 2.35f;
    REQUIRE( SaveSections( s ) );
    Settings back = LoadSections();
    REQUIRE( back.reshade.color_boost.enabled == true );
    REQUIRE( back.reshade.color_boost.strength == 2.35f );
    REQUIRE( back.reshade.vibrancy.enabled == true );   // neighbour untouched
}

// Sharpener (2026-12-24): additive keys, no schema bump, off by default.
TEST_CASE( "reshade.sharpener defaults off and round-trips", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );

    std::ofstream( ConfigRoot() + "/profiles/T.json" ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "reshade": { "pre_sharpen": { "enabled": true, "strength": 1.0 } }
    })";
    Settings s = LoadSections();
    REQUIRE( s.reshade.sharpener.enabled == false );
    REQUIRE( s.reshade.sharpener.strength == 0.5f );

    s.reshade.sharpener = { true, 0.35f, 0.15f, 0.85f, 0.25f, 0.95f };
    REQUIRE( SaveSections( s ) );
    const auto sh = LoadSections().reshade.sharpener;
    REQUIRE( sh.enabled );
    REQUIRE( sh.strength == 0.35f );
    REQUIRE( sh.antialiasing == 0.15f );
    REQUIRE( sh.detail == 0.85f );
    REQUIRE( sh.halo_protection == 0.25f );
    REQUIRE( sh.noise_protection == 0.95f );
}

// Request #3: neutral (disabled, strength 0.0) is the default, so an
// existing config that never mentions shadow_lift at all - which is every
// config on disk today, since the field is brand new - is unaffected.
TEST_CASE( "an existing config with no shadow_lift key resolves to the neutral default", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() );

    std::ofstream( GlobalConfigPath() ) << R"({
        "schema_version": 2,
        "gamescope": { "filter": "FSR" }
    })";

    Settings s = ResolvedSettings();
    REQUIRE( s.reshade.shadow_lift.enabled == false );
    REQUIRE( s.reshade.shadow_lift.strength == 0.0f );
    REQUIRE( s.gamescope.filter == "FSR" ); // unrelated section untouched
}

TEST_CASE( "reshade.shadow_lift.enabled and strength round-trip", "[config]" )
{
    for ( float flValue : { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f } )
    {
        TempConfigHome home;

        Settings s{};
        s.reshade.shadow_lift.enabled = true;
        s.reshade.shadow_lift.strength = flValue;

        REQUIRE( SaveSections( s ) );

        Settings loaded = LoadSections();
        REQUIRE( loaded.reshade.shadow_lift.enabled == true );
        REQUIRE( loaded.reshade.shadow_lift.strength == flValue );
    }
}

// ---------------------------------------------------------------------
// Preview (split screen) (2026-09-14, superdoc/features/shader-effects.md):
// a bare bool, not its own settings struct -- same "additive key, old
// config has none, resolves to the compiled-in default" shape as
// shadow_lift's own tests just above.

TEST_CASE( "an existing config with no preview_split key resolves to the neutral default", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() );

    std::ofstream( GlobalConfigPath() ) << R"({
        "schema_version": 2,
        "gamescope": { "filter": "FSR" }
    })";

    Settings s = ResolvedSettings();
    REQUIRE( s.reshade.preview_split == false );
    REQUIRE( s.gamescope.filter == "FSR" ); // unrelated section untouched
}

TEST_CASE( "reshade.preview_split round-trips", "[config]" )
{
    for ( bool bValue : { true, false } )
    {
        TempConfigHome home;

        Settings s{};
        s.reshade.preview_split = bValue;

        REQUIRE( SaveSections( s ) );

        Settings loaded = LoadSections();
        REQUIRE( loaded.reshade.preview_split == bValue );
    }
}

// ---------------------------------------------------------------------
// Adaptive Brightness V2 (2026-09-14, superdoc/planning/adaptive-brightness-
// v2-plan.md / superdoc/features/shader-effects.md): a NEW, ADDITIVE effect
// -- ConfigSchema.h's ReshadeAdaptiveBrightnessV2Settings sits alongside the
// original adaptive_brightness/adaptive_gamma sections, unchanged. Purely
// additive keys, same "an old config has none and resolves to the
// compiled-in defaults" story as shadow_lift above.

TEST_CASE( "an existing config with no adaptive_brightness_v2 key resolves to the neutral default", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() );

    std::ofstream( GlobalConfigPath() ) << R"({
        "schema_version": 2,
        "gamescope": { "filter": "FSR" }
    })";

    Settings s = ResolvedSettings();
    REQUIRE( s.reshade.adaptive_brightness_v2.enabled == false );
    REQUIRE( s.reshade.adaptive_brightness_v2.mode == "scene" );
    REQUIRE( s.reshade.adaptive_brightness_v2.shape == "toe" );
    REQUIRE( s.reshade.adaptive_brightness_v2.lift == 0.5f );
    REQUIRE( s.reshade.adaptive_brightness_v2.target_luminance == 0.35f );
    REQUIRE( s.reshade.adaptive_brightness_v2.max_lift == 4.0f );
    REQUIRE( s.reshade.adaptive_brightness_v2.detail == 1.0f );
    REQUIRE( s.reshade.adaptive_brightness_v2.scale == 1.5f );
    REQUIRE( s.reshade.adaptive_brightness_v2.adapt_speed == 0.5f );
    REQUIRE( s.reshade.adaptive_brightness_v2.clarity == 0.0f );
    // DARKENING (NEW 2026-09-14) -- additive, off by default.
    REQUIRE( s.reshade.adaptive_brightness_v2.max_darken == 1.0f );
    REQUIRE( s.reshade.adaptive_brightness_v2.darken == 0.0f );
    REQUIRE( s.gamescope.filter == "FSR" ); // unrelated section untouched
}

TEST_CASE( "reshade.adaptive_brightness_v2: every field round-trips through a profile file", "[config]" )
{
    TempConfigHome home;

    Settings s{};
    s.reshade.adaptive_brightness_v2.enabled = true;
    s.reshade.adaptive_brightness_v2.mode = "off";
    s.reshade.adaptive_brightness_v2.shape = "knee";
    s.reshade.adaptive_brightness_v2.lift = 0.75f;
    s.reshade.adaptive_brightness_v2.target_luminance = 0.2f;
    s.reshade.adaptive_brightness_v2.max_lift = 6.5f;
    s.reshade.adaptive_brightness_v2.detail = 1.5f;
    s.reshade.adaptive_brightness_v2.scale = 2.5f;
    s.reshade.adaptive_brightness_v2.adapt_speed = 1.5f;
    s.reshade.adaptive_brightness_v2.clarity = 0.6f;
    // DARKENING (NEW 2026-09-14).
    s.reshade.adaptive_brightness_v2.max_darken = 2.5f;
    s.reshade.adaptive_brightness_v2.darken = 0.35f;

    REQUIRE( SaveSections( s ) );

    Settings loaded = LoadSections();
    const auto &v2 = loaded.reshade.adaptive_brightness_v2;
    REQUIRE( v2.enabled == true );
    REQUIRE( v2.mode == "off" );
    REQUIRE( v2.shape == "knee" );
    REQUIRE( v2.lift == 0.75f );
    REQUIRE( v2.target_luminance == 0.2f );
    REQUIRE( v2.max_lift == 6.5f );
    REQUIRE( v2.detail == 1.5f );
    REQUIRE( v2.scale == 2.5f );
    REQUIRE( v2.adapt_speed == 1.5f );
    REQUIRE( v2.clarity == 0.6f );
    REQUIRE( v2.max_darken == 2.5f );
    REQUIRE( v2.darken == 0.35f );
}

TEST_CASE( "reshade.adaptive_brightness_v2.mode and .shape reject unknown strings the same way the older effects do", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() );

    std::ofstream( GlobalConfigPath() ) << R"({
        "schema_version": 2,
        "reshade": { "adaptive_brightness_v2": { "mode": "bogus", "shape": "bogus" } }
    })";

    Settings s = ResolvedSettings();
    REQUIRE( s.reshade.adaptive_brightness_v2.mode == "scene" );
    REQUIRE( s.reshade.adaptive_brightness_v2.shape == "toe" );
}

// ---------------------------------------------------------------------
// Crosshair (2026-09-05, superdoc/features/crosshair.md): a normal
// per-layer section, serialised under the "crosshair" key. Every field
// round-trips; an old config with no such key resolves to the defaults
// (master switch off, so nothing changes for anyone until they opt in).
// ---------------------------------------------------------------------

namespace
{
    CrosshairSettings NonDefaultCrosshair()
    {
        CrosshairSettings c;
        c.enabled = true;
        c.line_enabled = false;
        c.line_length = 12;
        c.line_width = 1;
        c.line_gap = 0;
        c.line_color = 0x12ABCD;
        c.line_opacity = 0.35f;
        c.dot_enabled = true;
        c.dot_size = 3;
        c.dot_color = 0xFF00FF;
        c.dot_opacity = 0.7f;
        c.outline_enabled = false;
        c.outline_width = 3;
        c.outline_opacity = 0.15f;
        c.outline_color = 0x101010;
        c.hide_on_right_click = true;
        c.hide_mode = "shrink";
        c.hide_time_ms = 450;
        c.hide_animate_back = false;
        c.hide_when_cursor_visible = true;
        c.apply_scaling = true;
        c.scale_from = "custom";
        c.scale_width = 1440;
        c.scale_height = 1080;
        return c;
    }

    void RequireCrosshairEquals( const CrosshairSettings &a, const CrosshairSettings &b )
    {
        REQUIRE( a.enabled == b.enabled );
        REQUIRE( a.line_enabled == b.line_enabled );
        REQUIRE( a.line_length == b.line_length );
        REQUIRE( a.line_width == b.line_width );
        REQUIRE( a.line_gap == b.line_gap );
        REQUIRE( a.line_color == b.line_color );
        REQUIRE( a.line_opacity == b.line_opacity );
        REQUIRE( a.dot_enabled == b.dot_enabled );
        REQUIRE( a.dot_size == b.dot_size );
        REQUIRE( a.dot_color == b.dot_color );
        REQUIRE( a.dot_opacity == b.dot_opacity );
        REQUIRE( a.outline_enabled == b.outline_enabled );
        REQUIRE( a.outline_width == b.outline_width );
        REQUIRE( a.outline_opacity == b.outline_opacity );
        REQUIRE( a.outline_color == b.outline_color );
        REQUIRE( a.hide_on_right_click == b.hide_on_right_click );
        REQUIRE( a.hide_mode == b.hide_mode );
        REQUIRE( a.hide_time_ms == b.hide_time_ms );
        REQUIRE( a.hide_animate_back == b.hide_animate_back );
        REQUIRE( a.hide_when_cursor_visible == b.hide_when_cursor_visible );
        REQUIRE( a.apply_scaling == b.apply_scaling );
        REQUIRE( a.scale_from == b.scale_from );
        REQUIRE( a.scale_width == b.scale_width );
        REQUIRE( a.scale_height == b.scale_height );
    }
}

TEST_CASE( "crosshair: every field round-trips through a profile file", "[config]" )
{
    TempConfigHome home;

    Settings s{};
    s.crosshair = NonDefaultCrosshair();
    // Every value above differs from its default, so a field the serialiser
    // forgot would show up as the default coming back.
    REQUIRE( SaveSections( s ) );

    Settings loaded = LoadSections();
    RequireCrosshairEquals( loaded.crosshair, NonDefaultCrosshair() );
}

TEST_CASE( "crosshair: the defaults round-trip too, and the master switch defaults to off", "[config]" )
{
    TempConfigHome home;

    REQUIRE( Settings{}.crosshair.enabled == false );

    Settings s{};
    REQUIRE( SaveSections( s ) );
    RequireCrosshairEquals( LoadGlobal().crosshair, CrosshairSettings{} );
}

// "Hide when cursor visible" (2026-09-28, superdoc/features/crosshair.md):
// a separate switch from hide_on_right_click, off by default so nobody's
// crosshair starts disappearing in menus they never asked it to.
TEST_CASE( "crosshair.hide_when_cursor_visible defaults to off and round-trips independently of hide_on_right_click", "[config]" )
{
    TempConfigHome home;

    REQUIRE( CrosshairSettings{}.hide_when_cursor_visible == false );

    Settings s{};
    s.crosshair.enabled = true;
    s.crosshair.hide_on_right_click = false;    // the OTHER hide, left off
    s.crosshair.hide_when_cursor_visible = true; // only this one on
    REQUIRE( SaveSections( s ) );

    Settings loaded = LoadSections();
    REQUIRE( loaded.crosshair.hide_when_cursor_visible == true );
    REQUIRE( loaded.crosshair.hide_on_right_click == false );

    // And the reverse combination, to prove neither field leaks into the
    // other on save/load.
    s.crosshair.hide_on_right_click = true;
    s.crosshair.hide_when_cursor_visible = false;
    REQUIRE( SaveSections( s ) );
    loaded = LoadSections();
    REQUIRE( loaded.crosshair.hide_when_cursor_visible == false );
    REQUIRE( loaded.crosshair.hide_on_right_click == true );
}

// "Scale from" (2026-10-22, superdoc/features/crosshair.md): additive keys, so
// an older file resolves to the game's own resolution; out-of-range sizes
// clamp and an unknown scale_from falls back to "game".
TEST_CASE( "crosshair.scale_from defaults to the game's resolution and clamps on load", "[config]" )
{
    REQUIRE( CrosshairSettings{}.scale_from == "game" );

    // The serialiser writes values raw, so out-of-range ones reach the loader.
    TempConfigHome home;
    Settings s{};
    s.crosshair.scale_from = "custom";
    s.crosshair.scale_width = 99999;
    s.crosshair.scale_height = 1;
    REQUIRE( SaveSections( s ) );
    Settings loaded = LoadSections();
    REQUIRE( loaded.crosshair.scale_from == "custom" );
    REQUIRE( loaded.crosshair.scale_width == 7680 );
    REQUIRE( loaded.crosshair.scale_height == 200 );

    s.crosshair.scale_from = "bogus";
    REQUIRE( SaveSections( s ) );
    REQUIRE( LoadSections().crosshair.scale_from == "game" );
}

// ---------------------------------------------------------------------
// Zoom (2026-09-14, superdoc/features/zoom.md): the same shape as the
// crosshair's section -- per-layer, under "zoom", defaults when absent.
// ---------------------------------------------------------------------

TEST_CASE( "zoom: every field round-trips, and an absent section is the defaults", "[config]" )
{
    TempConfigHome home;

    REQUIRE( Settings{}.zoom.enabled == false );
    REQUIRE( Settings{}.zoom.mode == "hold" );

    Settings s{};
    s.zoom.enabled = true;
    s.zoom.mode = "toggle";
    s.zoom.shape = "rectangle";
    s.zoom.size = 0.35f;
    s.zoom.width = 0.8f;
    s.zoom.height = 0.25f;
    s.zoom.factor = 3.5f;
    s.zoom.mouse_scale = true;
    s.zoom.mouse_scale_hidden_only = true;
    s.zoom.consume_button = true;
    s.zoom.scroll_adjust = true;
    s.zoom.fade_ms = 350;
    s.zoom.sharpen = 0.65f;
    REQUIRE( SaveSections( s ) );

    const Settings loaded = LoadSections();
    REQUIRE( loaded.zoom.enabled == true );
    REQUIRE( loaded.zoom.mode == "toggle" );
    REQUIRE( loaded.zoom.shape == "rectangle" );
    REQUIRE( loaded.zoom.size == 0.35f );
    REQUIRE( loaded.zoom.width == 0.8f );
    REQUIRE( loaded.zoom.height == 0.25f );
    REQUIRE( loaded.zoom.factor == 3.5f );
    REQUIRE( loaded.zoom.mouse_scale == true );
    REQUIRE( loaded.zoom.mouse_scale_hidden_only == true );
    REQUIRE( loaded.zoom.consume_button == true );
    REQUIRE( loaded.zoom.scroll_adjust == true );
    REQUIRE( loaded.zoom.fade_ms == 350 );
    REQUIRE( loaded.zoom.sharpen == 0.65f );

    REQUIRE( Settings{}.zoom.mouse_scale_hidden_only == false );
    REQUIRE( Settings{}.zoom.consume_button == false );
    REQUIRE( Settings{}.zoom.scroll_adjust == false );
    REQUIRE( Settings{}.zoom.sharpen == 0.0f );
}

// ---------------------------------------------------------------------
// Null binds (2026-09-27, superdoc/features/null-binds.md): the same shape
// as the autoclicker's section above -- per-layer, under "null_binds",
// defaults (off) when absent.
// ---------------------------------------------------------------------

TEST_CASE( "null_binds: every field round-trips, and an absent section is off by default", "[config]" )
{
    TempConfigHome home;

    REQUIRE( Settings{}.null_binds.enabled == false );
    REQUIRE( Settings{}.null_binds.pair_ad == true );
    REQUIRE( Settings{}.null_binds.pair_ws == true );
    REQUIRE( Settings{}.null_binds.delay_ms == 5 );
    REQUIRE( Settings{}.null_binds.jitter_ms == 3 );

    Settings s{};
    s.null_binds.enabled = true;
    s.null_binds.pair_ad = false;
    s.null_binds.pair_ws = true;
    s.null_binds.delay_ms = 20;
    s.null_binds.jitter_ms = 7;
    REQUIRE( SaveSections( s ) );

    const Settings loaded = LoadSections();
    REQUIRE( loaded.null_binds.enabled == true );
    REQUIRE( loaded.null_binds.pair_ad == false );
    REQUIRE( loaded.null_binds.pair_ws == true );
    REQUIRE( loaded.null_binds.delay_ms == 20 );
    REQUIRE( loaded.null_binds.jitter_ms == 7 );
}

TEST_CASE( "null_binds: delay_ms and jitter_ms are clamped to their sliders' ranges on load", "[config]" )
{
    TempConfigHome home;

    Settings s{};
    s.null_binds.enabled = true;
    s.null_binds.delay_ms = 999;   // above gamescope::nullbinds::kMaxDelayMs (50)
    s.null_binds.jitter_ms = -5;   // below gamescope::nullbinds::kMinJitterMs (0)
    REQUIRE( SaveSections( s ) );

    const Settings loaded = LoadSections();
    REQUIRE( loaded.null_binds.delay_ms == gamescope::nullbinds::kMaxDelayMs );
    REQUIRE( loaded.null_binds.jitter_ms == gamescope::nullbinds::kMinJitterMs );
}

// ---------------------------------------------------------------------
// Frame generation (2026-10-04, Overlay/PanelFrameGen.cpp): per-profile,
// under "framegen", additive (no schema bump), readable-string enums.
// ---------------------------------------------------------------------

TEST_CASE( "framegen: every field round-trips, and an absent section is the Test-profile values", "[config]" )
{
    TempConfigHome home;

    REQUIRE( Settings{}.framegen.enabled == false );
    REQUIRE( Settings{}.framegen.mode == "target" );
    REQUIRE( Settings{}.framegen.multiplier == 2 );
    REQUIRE( Settings{}.framegen.target_fps == 0 );
    REQUIRE( Settings{}.framegen.priority == "smoothness" );
    REQUIRE( Settings{}.framegen.pause_at_refresh == true );
    REQUIRE( Settings{}.framegen.quality == "quality" );
    REQUIRE( Settings{}.framegen.safety == "default" );
    REQUIRE( Settings{}.framegen.hud_protection == "strong" );
    REQUIRE( Settings{}.framegen.ui_protection == "crosshair" );
    REQUIRE( Settings{}.framegen.ui_box_height == 2.5f );
    REQUIRE( Settings{}.framegen.motion_version == "v1" );

    Settings s{};
    s.framegen.enabled = true;
    s.framegen.mode = "target";
    s.framegen.multiplier = 8;
    s.framegen.target_fps = 240;
    s.framegen.priority = "smoothness";
    s.framegen.pause_at_refresh = false;
    s.framegen.quality = "performance";
    s.framegen.safety = "high";
    s.framegen.hud_protection = "strong";
    s.framegen.ui_protection = "whole_screen";
    REQUIRE( SaveSections( s ) );

    const Settings loaded = LoadSections();
    REQUIRE( loaded.framegen.pause_at_refresh == false );
    REQUIRE( loaded.framegen.enabled == true );
    REQUIRE( loaded.framegen.mode == "target" );
    REQUIRE( loaded.framegen.multiplier == 8 );
    REQUIRE( loaded.framegen.target_fps == 240 );
    REQUIRE( loaded.framegen.priority == "smoothness" );
    REQUIRE( loaded.framegen.quality == "performance" );
    REQUIRE( loaded.framegen.safety == "high" );
    REQUIRE( loaded.framegen.hud_protection == "strong" );
    REQUIRE( loaded.framegen.ui_protection == "whole_screen" );

    s.framegen.safety = "very_low";
    REQUIRE( SaveSections( s ) );
    REQUIRE( LoadSections().framegen.safety == "very_low" );

    // "off" must survive a round trip too (it is not the default).
    s.framegen.ui_protection = "off";
    REQUIRE( SaveSections( s ) );
    REQUIRE( LoadSections().framegen.ui_protection == "off" );

    // Crosshair V2 and the box size (2026-10-05).
    s.framegen.ui_protection = "crosshair_v2";
    s.framegen.ui_box_height = 3.7f;
    REQUIRE( SaveSections( s ) );
    const Settings loadedV2 = LoadSections();
    REQUIRE( loadedV2.framegen.ui_protection == "crosshair_v2" );
    REQUIRE_THAT( loadedV2.framegen.ui_box_height, Catch::Matchers::WithinAbs( 3.7, 1e-6 ) );
    // Out-of-range sizes clamp to 0.5..20 on load (the top was 10 until 2026-11-20).
    s.framegen.ui_box_height = 0.0f;
    REQUIRE( SaveSections( s ) );
    REQUIRE_THAT( LoadSections().framegen.ui_box_height, Catch::Matchers::WithinAbs( 0.5, 1e-6 ) );
    s.framegen.ui_box_height = 15.0f;
    REQUIRE( SaveSections( s ) );
    REQUIRE_THAT( LoadSections().framegen.ui_box_height, Catch::Matchers::WithinAbs( 15.0, 1e-6 ) );
    s.framegen.ui_box_height = 55.0f;
    REQUIRE( SaveSections( s ) );
    REQUIRE_THAT( LoadSections().framegen.ui_box_height, Catch::Matchers::WithinAbs( 20.0, 1e-6 ) );

    // The keys the Frame generation area's rows are bound to: the Shell's
    // inherited/overridden dot and "Reset to inherited" go through this.
    REQUIRE( IsSettingsKey( "framegen.enabled" ) );
    REQUIRE( IsSettingsKey( "framegen.mode" ) );
    REQUIRE( IsSettingsKey( "framegen.multiplier" ) );
    REQUIRE( IsSettingsKey( "framegen.target_fps" ) );
    REQUIRE( IsSettingsKey( "framegen.priority" ) );
    REQUIRE( IsSettingsKey( "framegen.pause_at_refresh" ) );
    REQUIRE( IsSettingsKey( "framegen.pause_when_cursor_visible" ) );
    REQUIRE( IsSettingsKey( "framegen.quality" ) );
    REQUIRE( IsSettingsKey( "framegen.safety" ) );
    REQUIRE( IsSettingsKey( "framegen.hud_protection" ) );
    REQUIRE( IsSettingsKey( "framegen.ui_protection" ) );
    REQUIRE( IsSettingsKey( "framegen.ui_box_height" ) );
    REQUIRE( IsSettingsKey( "framegen.motion_version" ) );
    REQUIRE( !IsSettingsKey( "framegen.v2_mode" ) );   // removed 2026-10-22: Quality serves both versions
    REQUIRE( !IsSettingsKey( "framegen.hold_game" ) );   // removed 2026-11-04: a saved key is ignored on load
}

// Motion version 2 (2026-10-22): an additive key, default when absent, round trip, and an
// unknown string keeps the default. Quality (below) also serves V2's mode: there is no
// separate V2 key, and an old `v2_mode` left in a file is ignored.
TEST_CASE( "framegen: motion_version round-trips, defaults when absent, invalid keeps the default; an old v2_mode is ignored", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );

    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "quality": "performance", "v2_mode": "quality" }
    })";
    Settings l = LoadSections();
    REQUIRE( l.framegen.motion_version == "v1" );
    REQUIRE( l.framegen.quality == "performance" );

    Settings s{};
    s.framegen.motion_version = "v2";
    s.framegen.quality = "performance";
    REQUIRE( SaveSections( s ) );
    l = LoadSections();
    REQUIRE( l.framegen.motion_version == "v2" );
    REQUIRE( l.framegen.quality == "performance" );

    s.framegen.motion_version = "v9";
    REQUIRE( SaveSections( s ) );
    l = LoadSections();
    REQUIRE( l.framegen.motion_version == "v1" );
}

// Learned motion (2026-10-26): a third motion_version plus three additive keys (precision, one
// setting with Quality since 2026-12-26; the zero-motion test and the static guard). Its net choice (`learned_net`) was removed
// 2026-11-25: Learned has one network.
TEST_CASE( "framegen: learned motion, precision, zero test and guard round-trip, default when absent", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );

    REQUIRE( Settings{}.framegen.learned_zero_test == true );
    REQUIRE( Settings{}.framegen.learned_static_guard == false );

    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "quality": "performance" }
    })";
    Settings l = LoadSections();
    REQUIRE( l.framegen.motion_version == "v1" );
    REQUIRE( l.framegen.quality == "performance" );
    REQUIRE( l.framegen.learned_zero_test == true );
    REQUIRE( l.framegen.learned_static_guard == false );

    Settings s{};
    s.framegen.motion_version = "learned";
    s.framegen.quality = "performance";
    s.framegen.learned_zero_test = false;
    s.framegen.learned_static_guard = true;
    s.motion_blur.motion_version = "learned";
    REQUIRE( SaveSections( s ) );
    l = LoadSections();
    REQUIRE( l.framegen.motion_version == "learned" );
    REQUIRE( l.framegen.quality == "performance" );
    REQUIRE( l.framegen.learned_zero_test == false );
    REQUIRE( l.framegen.learned_static_guard == true );
    REQUIRE( l.motion_blur.motion_version == "learned" );

    REQUIRE( !IsSettingsKey( "framegen.learned_net" ) );
    REQUIRE( IsSettingsKey( "framegen.learned_half" ) );
    REQUIRE( IsSettingsKey( "framegen.learned_zero_test" ) );
    REQUIRE( IsSettingsKey( "framegen.learned_static_guard" ) );
}

// A profile written by an older build holds `learned_net` (a name, a retired name or a number):
// every value is ignored without harm, the other Learned keys still load, and the next save
// no longer writes the key.
TEST_CASE( "framegen: a stored learned_net of any value is ignored and gone after the next save", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    for ( const char *pszValue : { "\"e1v5\"", "\"m2v3\"", "\"e2v5\"", "\"c2smoke\"", "\"nonsense\"", "7", "4", "null", "true" } )
    {
        std::ofstream( ProfilePath( "T" ) ) << "{ \"schema_version\": 5, \"name\": \"T\", \"kind\": \"general\", "
            "\"framegen\": { \"motion_version\": \"learned\", \"learned_net\": " << pszValue
            << ", \"learned_half\": true } }" << std::flush;
        const Settings l = LoadSections();
        REQUIRE( l.framegen.motion_version == "learned" );
        REQUIRE( l.framegen.quality == "performance" );
        REQUIRE( l.framegen.learned_zero_test == true );
        REQUIRE( SaveSections( l ) );
        std::ifstream in( ProfilePath( "T" ) );
        const std::string sWritten( ( std::istreambuf_iterator<char>( in ) ), std::istreambuf_iterator<char>() );
        REQUIRE( sWritten.find( "learned_net" ) == std::string::npos );
        REQUIRE( sWritten.find( "learned_half" ) != std::string::npos );
    }
}

// Quality and Learned's precision are one setting in two keys (2026-12-26). Older builds could set
// them apart: with Learned selected learned_half wins, otherwise quality. Both are written in step.
TEST_CASE( "quality: which of the two stored keys wins, and both are written in step", "[config][quality]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    const auto Half = []( const char *psz ) { return psz ? std::string( ", \"learned_half\": " ) + psz : std::string(); };
    for ( const char *pszVersion : { "v1", "v2", "v3", "v3_5_hybrid", "v4", "learned" } )
        for ( const bool bPerf : { false, true } )
            for ( const char *pszHalf : { (const char *)nullptr, "false", "true" } )
            {
                std::ofstream( ProfilePath( "T" ) ) << "{ \"schema_version\": 5, \"name\": \"T\", \"kind\": \"general\", \"framegen\": { "
                    "\"motion_version\": \"" << pszVersion << "\", \"quality\": \"" << ( bPerf ? "performance" : "quality" ) << "\"" << Half( pszHalf ) << " } }" << std::flush;
                INFO( pszVersion << " " << bPerf << " " << ( pszHalf ? pszHalf : "none" ) );
                const bool bWant = std::string( pszVersion ) == "learned" && pszHalf ? std::string( pszHalf ) == "true" : bPerf;
                const Settings l = LoadSections();
                REQUIRE( l.framegen.quality == ( bWant ? "performance" : "quality" ) );
                REQUIRE( SaveSections( l ) );
                std::ifstream in( ProfilePath( "T" ) );
                const nlohmann::json j = nlohmann::json::parse( in );
                REQUIRE( j[ "framegen" ][ "quality" ] == ( bWant ? "performance" : "quality" ) );
                REQUIRE( j[ "framegen" ][ "learned_half" ] == bWant );
                ResetSessionRoutingForTests();
                REQUIRE( LoadSections().framegen.quality == l.framegen.quality );
            }
}

// Motion blur's own pair. An older build has no motion_blur.learned_half: the blur's own Learned
// then ran with Frame generation's precision, and keeps it.
TEST_CASE( "quality: Motion blur has its own, and the two may differ", "[config][quality]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    const auto Load = []( const std::string &sFrameGen, const std::string &sBlur )
    {
        ResetSessionRoutingForTests();
        std::ofstream( ProfilePath( "T" ) ) << R"({ "schema_version": 5, "name": "T", "kind": "general", "framegen": )" << sFrameGen << ", \"motion_blur\": " << sBlur << " }" << std::flush;
        const Settings s = LoadSections();
        return std::pair( s.framegen.quality, s.motion_blur.quality );
    };
    const std::string sQ = "quality", sP = "performance";
    REQUIRE( Load( R"({ "motion_version": "v1", "quality": "quality", "learned_half": true })", R"({ "motion_version": "learned", "quality": "quality" })" ) == std::pair( sQ, sP ) );
    REQUIRE( Load( R"({ "motion_version": "v1", "quality": "performance", "learned_half": false })", R"({ "motion_version": "learned", "quality": "performance" })" ) == std::pair( sP, sQ ) );
    REQUIRE( Load( R"({ "motion_version": "learned", "quality": "quality", "learned_half": true })", R"({ "motion_version": "v2", "quality": "quality" })" ) == std::pair( sP, sQ ) );
    REQUIRE( Load( "{}", R"({ "motion_version": "learned", "quality": "performance" })" ) == std::pair( sQ, sP ) );

    Settings s{};
    s.framegen.motion_version = s.motion_blur.motion_version = "learned";
    s.motion_blur.same_as_framegen = false;
    s.motion_blur.quality = "performance";
    REQUIRE( SaveSections( s ) );
    ResetSessionRoutingForTests();
    REQUIRE( LoadSections().framegen.quality == "quality" );
    REQUIRE( LoadSections().motion_blur.quality == "performance" );
}

// A game profile stores only what differs. Files of an older build, whose parent holds two keys that
// disagree, are put in step at the start; what a game showed there stays.
TEST_CASE( "quality: game profiles that inherit keep what they showed", "[config][quality]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    const auto Child = []( const char *pszName, const char *pszSections )
    {
        std::ofstream( ProfilePath( pszName ) ) << "{ \"schema_version\": 5, \"name\": \"" << pszName << "\", \"kind\": \"game\", \"app_id\": \"" << pszName
            << "\", \"game_name\": \"" << pszName << "\", \"inherits\": \"P\"" << pszSections << " }" << std::flush;
    };
    std::ofstream( ProfilePath( "P" ) ) << R"({ "schema_version": 5, "name": "P", "kind": "general",
        "framegen": { "motion_version": "v1", "quality": "performance", "learned_half": false },
        "motion_blur": { "motion_version": "v1", "quality": "quality" } })" << std::flush;
    Child( "Full", R"(, "framegen": { "motion_version": "learned" })" );
    Child( "Plain", "" );
    Child( "Blur", R"(, "framegen": { "learned_half": true }, "motion_blur": { "same_as_framegen": false, "motion_version": "learned" })" );
    ResetSessionRoutingForTests();

    const auto Check = []
    {
        REQUIRE( LoadProfile( "Full" )->framegen.quality == "quality" );
        REQUIRE( LoadProfile( "Plain" )->framegen.quality == "performance" );
        REQUIRE( LoadProfile( "Blur" )->motion_blur.quality == "performance" );
    };
    Check();
    const auto Read = []( const char *psz ) { std::ifstream in( ProfilePath( psz ) ); return nlohmann::json::parse( in ); };
    REQUIRE( Read( "P" )[ "framegen" ][ "learned_half" ] == true );
    REQUIRE( !Read( "Plain" ).contains( "framegen" ) );
    // The parent is saved by this build: nobody below it changes.
    REQUIRE( SaveProfile( *LoadProfileMeta( "P" ), *LoadProfile( "P" ) ) );
    ResetSessionRoutingForTests();
    Check();

    // The user picks Performance for the game: the same as the parent has, so nothing is stored, and it holds.
    Settings s = *LoadProfile( "Full" );
    s.framegen.quality = "performance";
    REQUIRE( SaveProfile( *LoadProfileMeta( "Full" ), s ) );
    REQUIRE( !Read( "Full" )[ "framegen" ].contains( "quality" ) );
    ResetSessionRoutingForTests();
    REQUIRE( LoadProfile( "Full" )->framegen.quality == "performance" );
    // And back: both keys are stored.
    s.framegen.quality = "quality";
    REQUIRE( SaveProfile( *LoadProfileMeta( "Full" ), s ) );
    REQUIRE( Read( "Full" )[ "framegen" ][ "quality" ] == "quality" );
    REQUIRE( Read( "Full" )[ "framegen" ][ "learned_half" ] == false );
    ResetSessionRoutingForTests();
    REQUIRE( LoadProfile( "Full" )->framegen.quality == "quality" );
    // Resetting the row takes both keys.
    REQUIRE( KeysStoredWith( "framegen.quality" ) == std::vector<std::string>{ "framegen.quality", "framegen.learned_half" } );
}

TEST_CASE( "framegen: a stale multiplier is normalised and an unknown enum string keeps its default on load", "[config]" )
{
    TempConfigHome home;

    Settings s{};
    s.framegen.mode = "fixed";
    s.framegen.enabled = true;
    s.framegen.multiplier = 1;            // not a real choice -> normalised to 2; legacy fixed with < 2x had meant off
    s.framegen.priority = "fastest";      // unknown -> stays "smoothness"
    s.framegen.target_fps = 7;            // below 30 -> 30
    s.framegen.quality = "ultra";         // unknown -> stays "quality"
    s.framegen.safety = "";               // unknown -> stays "default"
    s.framegen.hud_protection = "max";    // unknown -> stays "strong"
    s.framegen.ui_protection = "all";     // unknown -> stays "crosshair"
    REQUIRE( SaveSections( s ) );

    Settings loaded = LoadSections();
    REQUIRE( loaded.framegen.multiplier == 2 );
    REQUIRE( loaded.framegen.enabled == true );   // explicit `enabled` wins
    REQUIRE( loaded.framegen.mode == "fixed" );
    REQUIRE( loaded.framegen.priority == "smoothness" );
    REQUIRE( loaded.framegen.target_fps == 30 );
    REQUIRE( loaded.framegen.quality == "quality" );
    REQUIRE( loaded.framegen.safety == "default" );
    REQUIRE( loaded.framegen.hud_protection == "strong" );
    REQUIRE( loaded.framegen.ui_protection == "crosshair" );

    s.framegen.mode = "fixed";
    s.framegen.multiplier = 12;           // above 8 -> 8
    s.framegen.target_fps = 5000;         // above 1000 -> 1000
    REQUIRE( SaveSections( s ) );
    loaded = LoadSections();
    REQUIRE( loaded.framegen.mode == "fixed" );
    REQUIRE( loaded.framegen.multiplier == 8 );
    REQUIRE( loaded.framegen.target_fps == 1000 );

    s.framegen.mode = "turbo";            // unknown mode -> derived from the multiplier
    REQUIRE( SaveSections( s ) );
    loaded = LoadSections();
    REQUIRE( loaded.framegen.mode == "fixed" );
}

// A profile written before Target fps existed has only "multiplier": the mode
// is derived from it (0 -> off, 2..8 -> fixed), so an old 3x profile stays 3x.
TEST_CASE( "framegen: a legacy config with no mode derives it from the multiplier", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );

    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "multiplier": 3, "quality": "performance" }
    })";
    Settings loaded = LoadSections();
    REQUIRE( loaded.framegen.mode == "fixed" );
    REQUIRE( loaded.framegen.multiplier == 3 );
    REQUIRE( loaded.framegen.target_fps == 0 );
    REQUIRE( loaded.framegen.priority == "smoothness" );   // the compiled-in default
    REQUIRE( loaded.framegen.quality == "performance" );

    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "multiplier": 0 }
    })";
    loaded = LoadSections();
    REQUIRE( loaded.framegen.mode == "fixed" );
    REQUIRE( loaded.framegen.enabled == false );
    REQUIRE( loaded.framegen.multiplier == 2 );

    // The old ceiling of 4 is gone: 8 is a real multiplier now.
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "multiplier": 8 }
    })";
    loaded = LoadSections();
    REQUIRE( loaded.framegen.mode == "fixed" );
    REQUIRE( loaded.framegen.multiplier == 8 );
    REQUIRE( loaded.framegen.enabled == true );
}

// The user's hand-tuned Test profile became the compiled-in defaults
// (2026-10-04); the master switches stay off.
TEST_CASE( "motion defaults: absent framegen / motion_blur / lag_buffer sections give the Test-profile values", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );

    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general"
    })";
    const Settings l = LoadSections();
    REQUIRE( l.framegen.enabled == false );
    REQUIRE( l.framegen.mode == "target" );
    REQUIRE( l.framegen.target_fps == 0 );
    REQUIRE( l.framegen.multiplier == 2 );
    REQUIRE( l.framegen.priority == "smoothness" );
    REQUIRE( l.framegen.pause_at_refresh == true );
    REQUIRE( l.framegen.quality == "quality" );
    REQUIRE( l.framegen.safety == "default" );
    REQUIRE( l.framegen.hud_protection == "strong" );
    REQUIRE( l.framegen.ui_protection == "crosshair" );
    REQUIRE( l.framegen.gpu_limit == false );
    REQUIRE( l.motion_blur.enabled == false );
    REQUIRE( l.motion_blur.samples == 4 );
    REQUIRE( l.motion_blur.amount == 50 );
    REQUIRE( l.motion_blur.relative == "shown" );
    REQUIRE( l.motion_blur.weights == "gaussian" );
    REQUIRE( l.lag_buffer.enabled == false );
    REQUIRE( l.lag_buffer.lookback_min == 5 );
    REQUIRE( l.lag_buffer.max_ms == 50 );
    REQUIRE( l.lag_buffer.test_mode == "off" );

    // A present framegen section with neither mode nor multiplier also keeps them.
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "quality": "performance" }
    })";
    const Settings l2 = LoadSections();
    REQUIRE( l2.framegen.mode == "target" );
    REQUIRE( l2.framegen.enabled == false );
}

TEST_CASE( "framegen: legacy mode off migrates to enabled=false", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );

    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "mode": "off", "multiplier": 4 }
    })";
    Settings loaded = LoadSections();
    REQUIRE( loaded.framegen.enabled == false );
    REQUIRE( loaded.framegen.mode == "fixed" );
    REQUIRE( loaded.framegen.multiplier == 4 );   // the stored multiplier is kept

    // An explicit `enabled` always wins over a legacy mode.
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "enabled": true, "mode": "off", "multiplier": 3 }
    })";
    loaded = LoadSections();
    REQUIRE( loaded.framegen.enabled == true );
    REQUIRE( loaded.framegen.mode == "fixed" );

    // Saving never writes "off" again.
    loaded.framegen.enabled = false;
    REQUIRE( SaveSections( loaded ) );
    loaded = LoadSections();
    REQUIRE( loaded.framegen.enabled == false );
    REQUIRE( loaded.framegen.mode == "fixed" );
}

TEST_CASE( "framegen: legacy fixed/target without enabled loads as enabled", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );

    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "mode": "fixed", "multiplier": 5 }
    })";
    Settings loaded = LoadSections();
    REQUIRE( loaded.framegen.enabled == true );
    REQUIRE( loaded.framegen.mode == "fixed" );
    REQUIRE( loaded.framegen.multiplier == 5 );

    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "mode": "target", "target_fps": 240 }
    })";
    loaded = LoadSections();
    REQUIRE( loaded.framegen.enabled == true );
    REQUIRE( loaded.framegen.mode == "target" );
    REQUIRE( loaded.framegen.target_fps == 240 );
}

// "Pause at refresh rate" (2026-10-04) is additive: a profile written before it
// loads as true (the capped behaviour), and both values round-trip. Artifact
// safety gained "off".
TEST_CASE( "framegen: a legacy config without pause_at_refresh loads as true; safety off round-trips", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );

    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "mode": "fixed", "multiplier": 4, "priority": "smoothness" }
    })";
    Settings loaded = LoadSections();
    REQUIRE( loaded.framegen.mode == "fixed" );
    REQUIRE( loaded.framegen.pause_at_refresh == true );
    // No stored safety key: the 2026-10-28 default ("default"), a saved "off" below keeps its value.
    REQUIRE( loaded.framegen.safety == "default" );

    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "mode": "fixed", "multiplier": 4, "pause_at_refresh": false, "safety": "off" }
    })";
    loaded = LoadSections();
    REQUIRE( loaded.framegen.pause_at_refresh == false );
    REQUIRE( loaded.framegen.safety == "off" );

    Settings s{};
    s.framegen.pause_at_refresh = true;
    s.framegen.safety = "off";
    REQUIRE( SaveSections( s ) );
    loaded = LoadSections();
    REQUIRE( loaded.framegen.pause_at_refresh == true );
    REQUIRE( loaded.framegen.safety == "off" );
}

TEST_CASE( "framegen: gpu_limit defaults to false when absent and round-trips", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    REQUIRE( Settings{}.framegen.gpu_limit == false );

    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "mode": "fixed", "multiplier": 4 }
    })";
    Settings loaded = LoadSections();
    REQUIRE( loaded.framegen.gpu_limit == false );

    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "gpu_limit": true }
    })";
    loaded = LoadSections();
    REQUIRE( loaded.framegen.gpu_limit == true );

    Settings s{};
    s.framegen.gpu_limit = true;
    REQUIRE( SaveSections( s ) );
    loaded = LoadSections();
    REQUIRE( loaded.framegen.gpu_limit == true );
    s.framegen.gpu_limit = false;
    REQUIRE( SaveSections( s ) );
    REQUIRE( LoadSections().framegen.gpu_limit == false );
}

// ---------------------------------------------------------------------
// Motion blur (2026-10-04, Overlay/PanelMotionBlur.cpp): per-profile, under
// "motion_blur", additive (no schema bump), readable-string enums.
// ---------------------------------------------------------------------

TEST_CASE( "motion_blur: every field round-trips, and an absent section is off/4/50/shown/gaussian", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );

    REQUIRE( Settings{}.motion_blur.enabled == false );
    REQUIRE( Settings{}.motion_blur.samples == 4 );
    REQUIRE( Settings{}.motion_blur.amount == 50 );
    REQUIRE( Settings{}.motion_blur.relative == "shown" );
    REQUIRE( Settings{}.motion_blur.weights == "gaussian" );
    REQUIRE( Settings{}.motion_blur.same_as_framegen == true );
    REQUIRE( Settings{}.motion_blur.motion_version == "v1" );
    REQUIRE( Settings{}.motion_blur.quality == "quality" );
    REQUIRE( Settings{}.motion_blur.pause_when_cursor_visible == false );

    // A profile written before the section existed loads the defaults.
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "mode": "fixed", "multiplier": 2 }
    })";
    Settings loaded = LoadSections();
    REQUIRE( loaded.motion_blur.enabled == false );
    REQUIRE( loaded.motion_blur.samples == 4 );
    REQUIRE( loaded.motion_blur.amount == 50 );
    REQUIRE( loaded.motion_blur.relative == "shown" );
    REQUIRE( loaded.motion_blur.weights == "gaussian" );
    REQUIRE( loaded.motion_blur.same_as_framegen == true );   // absent: follows Frame generation
    REQUIRE( loaded.motion_blur.motion_version == "v1" );
    REQUIRE( loaded.motion_blur.quality == "quality" );
    REQUIRE( loaded.motion_blur.pause_when_cursor_visible == false );   // absent: off

    Settings s{};
    s.motion_blur.enabled = true;
    s.motion_blur.pause_when_cursor_visible = true;
    s.motion_blur.samples = 7;            // every whole number 2..8 is a real choice
    s.motion_blur.amount = 85;
    s.motion_blur.relative = "game";
    s.motion_blur.weights = "even";
    s.motion_blur.same_as_framegen = false;
    s.motion_blur.motion_version = "v2";
    s.motion_blur.quality = "performance";
    REQUIRE( SaveSections( s ) );

    loaded = LoadSections();
    REQUIRE( loaded.motion_blur.enabled == true );
    REQUIRE( loaded.motion_blur.samples == 7 );
    REQUIRE( loaded.motion_blur.amount == 85 );
    REQUIRE( loaded.motion_blur.relative == "game" );
    REQUIRE( loaded.motion_blur.weights == "even" );
    REQUIRE( loaded.motion_blur.same_as_framegen == false );
    REQUIRE( loaded.motion_blur.motion_version == "v2" );
    REQUIRE( loaded.motion_blur.quality == "performance" );
    REQUIRE( loaded.motion_blur.pause_when_cursor_visible == true );

    // Independent of Frame generation's own switch of the same name.
    REQUIRE( loaded.framegen.pause_when_cursor_visible == false );

    // The keys the Motion blur area's rows are bound to (the Shell's
    // inherited/overridden dot and "Reset to inherited" go through this).
    REQUIRE( IsSettingsKey( "motion_blur.enabled" ) );
    REQUIRE( IsSettingsKey( "motion_blur.samples" ) );
    REQUIRE( IsSettingsKey( "motion_blur.amount" ) );
    REQUIRE( IsSettingsKey( "motion_blur.relative" ) );
    REQUIRE( IsSettingsKey( "motion_blur.weights" ) );
    REQUIRE( IsSettingsKey( "motion_blur.same_as_framegen" ) );
    REQUIRE( IsSettingsKey( "motion_blur.motion_version" ) );
    REQUIRE( IsSettingsKey( "motion_blur.quality" ) );
    REQUIRE( IsSettingsKey( "motion_blur.pause_when_cursor_visible" ) );
}

TEST_CASE( "motion_blur: samples and amount are clamped on load, an unknown enum string keeps its default", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );

    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "motion_blur": { "enabled": true, "samples": 1, "amount": 250, "relative": "wide", "weights": "box",
                        "motion_version": "v9", "quality": "ultra", "same_as_framegen": false }
    })";
    Settings loaded = LoadSections();
    REQUIRE( loaded.motion_blur.enabled == true );
    REQUIRE( loaded.motion_blur.samples == 2 );          // below 2 -> 2
    REQUIRE( loaded.motion_blur.amount == 100 );         // above 100 -> 100
    REQUIRE( loaded.motion_blur.relative == "shown" );   // unknown -> default
    REQUIRE( loaded.motion_blur.weights == "gaussian" ); // unknown -> default
    REQUIRE( loaded.motion_blur.motion_version == "v1" );
    REQUIRE( loaded.motion_blur.quality == "quality" );
    REQUIRE( loaded.motion_blur.same_as_framegen == false );

    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "motion_blur": { "samples": 16, "amount": -5 }
    })";
    loaded = LoadSections();
    REQUIRE( loaded.motion_blur.samples == 8 );          // the library takes 16, the UI offers 2..8
    REQUIRE( loaded.motion_blur.amount == 0 );
    REQUIRE( loaded.motion_blur.enabled == false );
    REQUIRE( loaded.motion_blur.pause_when_cursor_visible == false );   // key absent in a present object
}

// ---------------------------------------------------------------------
// Lag spike buffer (2026-10-04, Overlay/PanelLagBuffer.cpp): per-profile, under
// "lag_buffer", additive (no schema bump).
// ---------------------------------------------------------------------

TEST_CASE( "lag_buffer: every field round-trips, and an absent section is off/5/50/off", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );

    REQUIRE( Settings{}.lag_buffer.enabled == false );
    REQUIRE( Settings{}.lag_buffer.lookback_min == 5 );
    REQUIRE( Settings{}.lag_buffer.max_ms == 50 );
    REQUIRE( Settings{}.lag_buffer.test_mode == "off" );

    // A profile written before the section existed loads the defaults.
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "mode": "fixed", "multiplier": 2 }
    })";
    Settings loaded = LoadSections();
    REQUIRE( loaded.lag_buffer.enabled == false );
    REQUIRE( loaded.lag_buffer.lookback_min == 5 );
    REQUIRE( loaded.lag_buffer.max_ms == 50 );
    REQUIRE( loaded.lag_buffer.test_mode == "off" );

    Settings s;
    s.lag_buffer.enabled = true;
    s.lag_buffer.lookback_min = 9;
    s.lag_buffer.max_ms = 250;
    s.lag_buffer.test_mode = "max";
    REQUIRE( SaveSections( s ) );
    loaded = LoadSections();
    REQUIRE( loaded.lag_buffer.enabled == true );
    REQUIRE( loaded.lag_buffer.lookback_min == 9 );
    REQUIRE( loaded.lag_buffer.max_ms == 250 );
    REQUIRE( loaded.lag_buffer.test_mode == "max" );

    // "Force minimum" was removed 2026-10-04 (the buffer's floor is 0 ms, which is
    // what "off" already is): a profile that still stores "min" loads as "off".
    s.lag_buffer.test_mode = "min";
    REQUIRE( SaveSections( s ) );
    REQUIRE( LoadSections().lag_buffer.test_mode == "off" );

    // The keys the Lag spike buffer area's rows are bound to.
    REQUIRE( IsSettingsKey( "lag_buffer.enabled" ) );
    REQUIRE( IsSettingsKey( "lag_buffer.lookback_min" ) );
    REQUIRE( IsSettingsKey( "lag_buffer.max_ms" ) );
    REQUIRE( IsSettingsKey( "lag_buffer.test_mode" ) );
}

// Game audio capture (2026-10-07, Audio/Capture.{h,cpp}): per-profile, under
// "audio", additive (no schema bump), default ON.
TEST_CASE( "audio: capture defaults on, round-trips, and an absent section is on", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );

    REQUIRE( Settings{}.audio.capture == true );

    // A profile written before the section existed loads the default.
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "mode": "fixed", "multiplier": 2 }
    })";
    REQUIRE( LoadSections().audio.capture == true );

    Settings s;
    s.audio.capture = false;
    REQUIRE( SaveSections( s ) );
    REQUIRE( LoadSections().audio.capture == false );
    s.audio.capture = true;
    REQUIRE( SaveSections( s ) );
    REQUIRE( LoadSections().audio.capture == true );

    REQUIRE( IsSettingsKey( "audio.capture" ) );
}

// Dynamics (2026-10-21, Audio/Dynamics.{h,cpp}): per-profile, under "audio.dynamics",
// additive (no schema bump), default preset off.
TEST_CASE( "audio.dynamics: defaults, round-trip of the preset and every Advanced value, clamping", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );

    const Settings def;
    REQUIRE( def.audio.dynamics.preset == "off" );

    // A profile written before the key existed (an "audio" object with only capture,
    // and none at all) loads the defaults.
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "audio": { "capture": false }
    })";
    {
        const Settings s = LoadSections();
        REQUIRE( s.audio.capture == false );
        REQUIRE( s.audio.dynamics.preset == "off" );
        REQUIRE( s.audio.dynamics.ratio == def.audio.dynamics.ratio );
    }

    // Out-of-range values clamp; an unknown preset keeps off.
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "audio": { "dynamics": { "preset": "banana", "threshold_db": -500, "ratio": 99,
                                 "attack_ms": 0, "release_ms": 99999, "makeup_db": 80,
                                 "ceiling_db": 6 } }
    })";
    {
        const auto d = LoadSections().audio.dynamics;
        REQUIRE( d.preset == "off" );
        REQUIRE( d.threshold_db == -80.0f );
        REQUIRE( d.ratio == 20.0f );
        REQUIRE( d.attack_ms == 0.1f );
        REQUIRE( d.release_ms == 5000.0f );
        REQUIRE( d.makeup_db == 24.0f );
        REQUIRE( d.ceiling_db == 0.0f );
    }
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "audio": { "dynamics": { "threshold_db": 10, "ratio": 0.2, "attack_ms": 9999,
                                 "release_ms": -1, "makeup_db": -80, "ceiling_db": -90 } }
    })";
    {
        const auto d = LoadSections().audio.dynamics;
        REQUIRE( d.threshold_db == 0.0f );
        REQUIRE( d.ratio == 1.0f );
        REQUIRE( d.attack_ms == 500.0f );
        REQUIRE( d.release_ms == 1.0f );
        REQUIRE( d.makeup_db == -24.0f );
        REQUIRE( d.ceiling_db == -24.0f );
    }

    // (Last: SaveSections() makes later raw file writes invisible to LoadSections().)
    // Round trip: every value, for every preset string.
    for ( const char *pszPreset : { "off", "even_out", "night", "limiter_only", "custom" } )
    {
        Settings s;
        s.audio.dynamics.preset = pszPreset;
        s.audio.dynamics.threshold_db = -33.5f;
        s.audio.dynamics.ratio = 7.5f;
        s.audio.dynamics.attack_ms = 3.5f;
        s.audio.dynamics.release_ms = 420.0f;
        s.audio.dynamics.makeup_db = -4.5f;
        s.audio.dynamics.ceiling_db = -3.0f;
        REQUIRE( SaveSections( s ) );
        const Settings l = LoadSections();
        REQUIRE( l.audio.dynamics.preset == pszPreset );
        REQUIRE( l.audio.dynamics.threshold_db == -33.5f );
        REQUIRE( l.audio.dynamics.ratio == 7.5f );
        REQUIRE( l.audio.dynamics.attack_ms == 3.5f );
        REQUIRE( l.audio.dynamics.release_ms == 420.0f );
        REQUIRE( l.audio.dynamics.makeup_db == -4.5f );
        REQUIRE( l.audio.dynamics.ceiling_db == -3.0f );
    }

    for ( const char *pszKey : { "enabled", "preset", "preset_kept", "threshold_db", "ratio", "attack_ms", "release_ms", "makeup_db", "ceiling_db" } )
        REQUIRE( IsSettingsKey( std::string( "audio.dynamics." ) + pszKey ) );
}

TEST_CASE( "audio.dynamics: the switch keeps the preset, and an older build reads its own words", "[config]" )
{
    TempConfigHome home;
    const auto Load = []( const char *psz ) { return SettingsFromSectionsJson( nlohmann::json::parse( std::string( R"({"audio":{"dynamics":)" ) + psz + "}}" ) ).audio.dynamics; };
    const auto Is = []( const AudioDynamicsSettings &d, bool bOn, const char *pszPreset ) { return d.enabled == bOn && d.preset == pszPreset; };

    // Written before the switch: it is on, and nothing changes for the ear.
    REQUIRE( Is( Load( R"({"preset":"off","ratio":7})" ), true, "off" ) );
    REQUIRE( Load( R"({"preset":"off","ratio":7})" ).ratio == 7.0f );
    REQUIRE( Is( Load( R"({"preset":"night"})" ), true, "night" ) );
    REQUIRE( Is( Load( "{}" ), true, "off" ) );

    for ( const char *pszPreset : { "off", "even_out", "night", "limiter_only", "custom" } )
        for ( bool bOn : { true, false } )
        {
            Settings s;
            s.audio.dynamics.enabled = bOn;
            s.audio.dynamics.preset = pszPreset;
            s.audio.dynamics.ratio = 7.5f;
            const nlohmann::json j = SettingsToSectionsJson( s );
            REQUIRE( j[ "audio" ][ "dynamics" ][ "preset" ] == ( bOn ? pszPreset : "off" ) );
            const AudioDynamicsSettings d = SettingsFromSectionsJson( j ).audio.dynamics;
            REQUIRE( Is( d, bOn, pszPreset ) );
            REQUIRE( d.ratio == 7.5f );
            // An older build picks another one afterwards and leaves the new keys alone.
            nlohmann::json jOld = j;
            jOld[ "audio" ][ "dynamics" ][ "preset" ] = std::string( pszPreset ) == "even_out" ? "night" : "even_out";
            REQUIRE( Is( SettingsFromSectionsJson( jOld ).audio.dynamics, true, std::string( pszPreset ) == "even_out" ? "night" : "even_out" ) );
        }
    REQUIRE( Is( Load( R"({"enabled":true,"preset":"off","preset_kept":"night"})" ), true, "off" ) );     // ... or picks Off
    REQUIRE( Is( Load( R"({"enabled":false,"preset":"night","preset_kept":"night"})" ), false, "night" ) ); // a game's own preset, switched off in its parent
    REQUIRE( KeysStoredWith( "audio.dynamics.preset" ) == std::vector<std::string>{ "audio.dynamics.enabled", "audio.dynamics.preset", "audio.dynamics.preset_kept" } );
}

TEST_CASE( "audio.dynamics: Custom's values survive every preset in the file, also inherited by a game", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( "730" );
    Settings base;
    base.audio.dynamics.preset = "night";
    base.audio.dynamics.ratio = 11.0f;
    REQUIRE( CreateProfile( ProfileMeta{ "Base", ProfileKind::General, "", "", "" }, &base ).ok );
    REQUIRE( CreateProfile( ProfileMeta{ "CS", ProfileKind::Game, "730", "", "Base" }, &base ).ok );
    REQUIRE( SelectProfile( "CS" ) );

    static Settings panel;
    panel = ResolvedSettings();
    REQUIRE( ( panel.audio.dynamics.preset == "night" && panel.audio.dynamics.ratio == 11.0f ) );
    const auto Write = [ & ]( auto fn ) { fn( panel.audio.dynamics ); EnqueueRoutedWrite( panel ); FlushPendingWrites(); BumpConfigGeneration(); panel = ResolvedSettings(); return LoadProfile( "CS" )->audio.dynamics; };
    AudioDynamicsSettings d = Write( []( auto &q ) { q.preset = "custom"; q.threshold_db = -44.0f; } );
    REQUIRE( ( d.preset == "custom" && d.threshold_db == -44.0f && d.ratio == 11.0f ) );
    d = Write( []( auto &q ) { q.preset = "night"; } );
    d = Write( []( auto &q ) { q.enabled = false; } );
    REQUIRE( ( !d.enabled && d.preset == "night" && d.threshold_db == -44.0f ) );
    d = Write( []( auto &q ) { q.enabled = true; q.preset = "custom"; } );
    REQUIRE( ( d.enabled && d.preset == "custom" && d.threshold_db == -44.0f && d.ratio == 11.0f ) );
    REQUIRE( LoadProfile( "Base" )->audio.dynamics.threshold_db == base.audio.dynamics.threshold_db );
}

TEST_CASE( "lag_buffer: look-back and max are clamped on load, an unknown test mode keeps off, a stored min loads as off", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );

    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "lag_buffer": { "enabled": true, "lookback_min": 0, "max_ms": 999, "test_mode": "sideways" }
    })";
    Settings loaded = LoadSections();
    REQUIRE( loaded.lag_buffer.enabled == true );
    REQUIRE( loaded.lag_buffer.lookback_min == 1 );      // below 1 -> 1
    REQUIRE( loaded.lag_buffer.max_ms == 250 );          // above 250 -> 250
    REQUIRE( loaded.lag_buffer.test_mode == "off" );     // unknown -> default

    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "lag_buffer": { "enabled": true, "test_mode": "min" }
    })";
    REQUIRE( LoadSections().lag_buffer.test_mode == "off" );   // Force minimum was removed

    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "lag_buffer": { "lookback_min": 60, "max_ms": -10 }
    })";
    loaded = LoadSections();
    REQUIRE( loaded.lag_buffer.lookback_min == 10 );     // the library takes 600 s, the UI offers 10 min
    REQUIRE( loaded.lag_buffer.max_ms == 0 );
    REQUIRE( loaded.lag_buffer.enabled == false );
}

// zoom.scroll_adjust's pure arithmetic (Zoom_StepFactor, Overlay/Zoom.h):
// no compositor deps, so it needs no Zoom.cpp link at all -- see that
// header's own comment.
TEST_CASE( "Zoom_StepFactor: 0.25 per notch, clamped to 1.5..5.0", "[config]" )
{
    using gamescope::Zoom_StepFactor;

    REQUIRE( Zoom_StepFactor( 2.0f, 1 ) == 2.25f );
    REQUIRE( Zoom_StepFactor( 2.0f, -1 ) == 1.75f );
    REQUIRE( Zoom_StepFactor( 2.0f, 0 ) == 2.0f );
    REQUIRE( Zoom_StepFactor( 2.0f, 2 ) == 2.5f );

    // Clamped at both ends rather than wrapping or asserting.
    REQUIRE( Zoom_StepFactor( 4.9f, 1 ) == 5.0f );
    REQUIRE( Zoom_StepFactor( 1.6f, -1 ) == 1.5f );
    REQUIRE( Zoom_StepFactor( 5.0f, 100 ) == 5.0f );
    REQUIRE( Zoom_StepFactor( 1.5f, -100 ) == 1.5f );
}

// zoom.sharpen's ramp (Zoom_SharpenRamp, Overlay/Zoom.h, 2026-09-22): 0 for
// as long as the fade's phase 1 holds the current factor at 1.0, 1 once the
// current factor reaches the target, and safe (0, no division by zero) when
// the target itself is not actually magnified. No compositor deps, as
// Zoom_StepFactor above.
TEST_CASE( "Zoom_SharpenRamp: 0 at factor 1.0, 1 at target, linear between", "[config]" )
{
    using gamescope::Zoom_SharpenRamp;

    REQUIRE( Zoom_SharpenRamp( 1.0f, 3.0f ) == 0.0f );
    REQUIRE( Zoom_SharpenRamp( 2.0f, 3.0f ) == 0.5f );
    REQUIRE( Zoom_SharpenRamp( 3.0f, 3.0f ) == 1.0f );

    // Clamped, not extrapolated, past either end.
    REQUIRE( Zoom_SharpenRamp( 0.5f, 3.0f ) == 0.0f );
    REQUIRE( Zoom_SharpenRamp( 4.0f, 3.0f ) == 1.0f );

    // A target at or below 1.0 is never actually magnified -- no division
    // by zero, and no sharpening either.
    REQUIRE( Zoom_SharpenRamp( 1.0f, 1.0f ) == 0.0f );
    REQUIRE( Zoom_SharpenRamp( 1.0f, 0.5f ) == 0.0f );
}

// zoom.sharpen's 0..1 -> shader-units-amount curve (Zoom_SharpenAmount,
// Overlay/Zoom.h, retuned 2026-09-22): exact at both ends by construction
// (0 at k=0, kZoomSharpenMaxAmount at k=1, regardless of the curve-fit
// constant kZoomSharpenHalfK), monotonically increasing, and NOT linear --
// see that function's own comment for the measured gradient-energy-vs-
// amount table this inverts. No compositor deps, as the other Zoom.h
// helpers above.
TEST_CASE( "Zoom_SharpenAmount: 0 at k=0, kZoomSharpenMaxAmount at k=1, monotonic, clamped", "[config]" )
{
    using gamescope::Zoom_SharpenAmount;
    using gamescope::kZoomSharpenMaxAmount;
    using gamescope::kZoomSharpenHalfK;

    REQUIRE( Zoom_SharpenAmount( 0.0f ) == 0.0f );
    REQUIRE_THAT( Zoom_SharpenAmount( 1.0f ), Catch::Matchers::WithinAbs( kZoomSharpenMaxAmount, 1e-4 ) );

    // The curve itself, not just its endpoints (values from the same
    // formula computed independently -- see Zoom.h's comment table).
    REQUIRE_THAT( Zoom_SharpenAmount( 0.25f ), Catch::Matchers::WithinAbs( 0.1910, 1e-3 ) );
    REQUIRE_THAT( Zoom_SharpenAmount( 0.5f ), Catch::Matchers::WithinAbs( 0.4429, 1e-3 ) );
    REQUIRE_THAT( Zoom_SharpenAmount( 0.75f ), Catch::Matchers::WithinAbs( 0.7903, 1e-3 ) );

    // Monotonically increasing -- a higher slider position never sharpens
    // less.
    REQUIRE( Zoom_SharpenAmount( 0.25f ) < Zoom_SharpenAmount( 0.5f ) );
    REQUIRE( Zoom_SharpenAmount( 0.5f ) < Zoom_SharpenAmount( 0.75f ) );
    REQUIRE( Zoom_SharpenAmount( 0.75f ) < Zoom_SharpenAmount( 1.0f ) );

    // Clamped, not extrapolated, past either end.
    REQUIRE( Zoom_SharpenAmount( -1.0f ) == 0.0f );
    REQUIRE_THAT( Zoom_SharpenAmount( 2.0f ), Catch::Matchers::WithinAbs( kZoomSharpenMaxAmount, 1e-4 ) );
}

// The autoclicker's pacing arithmetic (Autoclicker_HalfPeriodNs,
// Overlay/Autoclicker.h, 2026-09-18): pinned for the same reason
// Zoom_StepFactor above is -- no compositor deps, so it needs no
// Autoclicker.cpp link at all.
//
// It is half a period, not a whole one, because the click has a 50% duty
// cycle: press, sleep this, release, sleep this. A game that polls button
// state rather than reading the event stream sees nothing at all if the
// press and the release land in the same instant.
TEST_CASE( "Autoclicker_HalfPeriodNs: 500ms/N, N clamped to 1..1000", "[config]" )
{
    using gamescope::Autoclicker_HalfPeriodNs;

    REQUIRE( Autoclicker_HalfPeriodNs( 1 ) == 500'000'000ull );
    REQUIRE( Autoclicker_HalfPeriodNs( 10 ) == 50'000'000ull );
    REQUIRE( Autoclicker_HalfPeriodNs( 1000 ) == 500'000ull );

    // Clamped at both ends rather than dividing by zero or running away.
    REQUIRE( Autoclicker_HalfPeriodNs( 0 ) == Autoclicker_HalfPeriodNs( 1 ) );
    REQUIRE( Autoclicker_HalfPeriodNs( -50 ) == Autoclicker_HalfPeriodNs( 1 ) );
    REQUIRE( Autoclicker_HalfPeriodNs( 100000 ) == Autoclicker_HalfPeriodNs( 1000 ) );

    // The config's own default is inside the slider's range, so the
    // compiled-in default never needs clamping to be usable.
    REQUIRE( Settings{}.autoclicker.cps >= gamescope::kAutoclickerMinCps );
    REQUIRE( Settings{}.autoclicker.cps <= gamescope::kAutoclickerMaxCps );
}

// The staged fade's pure arithmetic (Overlay/Zoom.h, 2026-09-16), pinned for
// the same reason Zoom_StepFactor above is: no compositor deps, and the whole
// staging rests on the first phase magnifying by EXACTLY 1.0.
TEST_CASE( "zoom staged fade: phase 1 is exactly 1.0x, phase 2 ramps", "[config]" )
{
    using gamescope::kZoomFadeSplit;
    using gamescope::Zoom_FadeAlpha;
    using gamescope::Zoom_FadeFactor;

    // THE load-bearing property: anywhere in the first phase the magnification
    // is bit-exactly 1.0, so the picture inside the shape is the frame beneath
    // it. Not "close to 1" -- a value a hair off shifts every texel.
    for ( float t : { 0.0f, 0.001f, 0.05f, kZoomFadeSplit } )
        REQUIRE( Zoom_FadeFactor( t, 3.0f ) == 1.0f );

    // ... and the shape is fully opaque by the time it starts moving, so the
    // outline is solid before the content ramps (the user's actual ask).
    REQUIRE( Zoom_FadeAlpha( 0.0f ) == 0.0f );
    REQUIRE( Zoom_FadeAlpha( kZoomFadeSplit ) == 1.0f );
    REQUIRE( Zoom_FadeAlpha( 1.0f ) == 1.0f );
    REQUIRE( Zoom_FadeAlpha( kZoomFadeSplit * 0.5f ) == 0.5f );

    // 2026-09-23: the split moved from an even 0.5 to 0.1 -- the user's
    // words, *"The outline of the projector should fade in in the first 10%
    // of the set time and the other 90% should be used for increasing the
    // zoom inside of the projector."* Phase 2 ends on the configured factor
    // exactly, and is monotone in between; a midpoint of the (now much
    // longer) second phase lands at exactly half the factor's range.
    REQUIRE( Zoom_FadeFactor( 1.0f, 3.0f ) == 3.0f );
    REQUIRE_THAT( Zoom_FadeFactor( 0.55f, 3.0f ), Catch::Matchers::WithinAbs( 2.0, 1e-4 ) );
    REQUIRE( Zoom_FadeFactor( 1.0f, 1.5f ) == 1.5f );
}

TEST_CASE( "Zoom_AdvanceFade: real-time integrator, reversible, clamped", "[config]" )
{
    using gamescope::Zoom_AdvanceFade;
    constexpr uint64_t kMs = 1'000'000;

    // A duration of 0 (or less) is instant in both directions -- the
    // pre-2026-09-16 behaviour, and what the "Instant" slider label promises.
    REQUIRE( Zoom_AdvanceFade( 0.0f, true, 0, 0 ) == 1.0f );
    REQUIRE( Zoom_AdvanceFade( 1.0f, false, 0, 0 ) == 0.0f );
    REQUIRE( Zoom_AdvanceFade( 0.0f, true, 0, -5 ) == 1.0f );

    // Framerate independence: the same wall-clock time in 100 small steps and
    // in one big one reach the same place.
    float flStepped = 0.0f;
    for ( int i = 0; i < 100; i++ )
        flStepped = Zoom_AdvanceFade( flStepped, true, 2 * kMs, 1000 );
    REQUIRE_THAT( flStepped, Catch::Matchers::WithinAbs( Zoom_AdvanceFade( 0.0f, true, 200 * kMs, 1000 ), 1e-4 ) );
    REQUIRE_THAT( flStepped, Catch::Matchers::WithinAbs( 0.2, 1e-4 ) );

    // Clamped at both ends, never overshooting into a wrapped or negative
    // progress no matter how long the delta was.
    REQUIRE( Zoom_AdvanceFade( 0.9f, true, 10'000 * kMs, 200 ) == 1.0f );
    REQUIRE( Zoom_AdvanceFade( 0.1f, false, 10'000 * kMs, 200 ) == 0.0f );

    // A re-press mid-fade-out reverses from where it got to instead of
    // restarting: the state is the progress, not a start timestamp.
    const float flHalfOut = Zoom_AdvanceFade( 1.0f, false, 100 * kMs, 200 );
    REQUIRE_THAT( flHalfOut, Catch::Matchers::WithinAbs( 0.5, 1e-4 ) );
    REQUIRE_THAT( Zoom_AdvanceFade( flHalfOut, true, 100 * kMs, 200 ), Catch::Matchers::WithinAbs( 1.0, 1e-4 ) );
}

TEST_CASE( "crosshair.hide_mode round-trips across all three modes", "[config]" )
{
    for ( const char *pszValue : { "fade", "focus", "shrink" } )
    {
        TempConfigHome home;

        Settings s{};
        s.crosshair.hide_mode = pszValue;

        REQUIRE( SaveSections( s ) );

        Settings loaded = LoadSections();
        REQUIRE( loaded.crosshair.hide_mode == pszValue );
    }
}

TEST_CASE( "crosshair: the three colours and three opacities round-trip independently", "[config]" )
{
    for ( int nColor : { 0x000000, 0xFFFFFF, 0x00FF00, 0x7F7F7F } )
    {
        TempConfigHome home;

        Settings s{};
        s.crosshair.line_color = nColor;
        s.crosshair.dot_color = nColor ^ 0x0000FF;
        s.crosshair.outline_color = nColor ^ 0xFF0000;
        s.crosshair.line_opacity = 0.25f;
        s.crosshair.dot_opacity = 0.5f;
        s.crosshair.outline_opacity = 0.75f;

        REQUIRE( SaveSections( s ) );

        Settings loaded = LoadSections();
        REQUIRE( loaded.crosshair.line_color == nColor );
        REQUIRE( loaded.crosshair.dot_color == ( nColor ^ 0x0000FF ) );
        REQUIRE( loaded.crosshair.outline_color == ( nColor ^ 0xFF0000 ) );
        REQUIRE( loaded.crosshair.line_opacity == 0.25f );
        REQUIRE( loaded.crosshair.dot_opacity == 0.5f );
        REQUIRE( loaded.crosshair.outline_opacity == 0.75f );
    }
}

TEST_CASE( "a config predating the crosshair loads with the crosshair off at its defaults", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() );
    std::ofstream( GlobalConfigPath() ) << R"({"fps_display": {"enabled": true}})";

    Settings loaded = ResolvedSettings();
    REQUIRE( loaded.fps_display.enabled == true );
    RequireCrosshairEquals( loaded.crosshair, CrosshairSettings{} );
}


// =============================================================================
//  Profiles v2 (2026-09-06, superdoc/features/profiles.md): schema
// =============================================================================

namespace
{
    std::string ReadText( const std::string &sPath )
    {
        std::ifstream f( sPath );
        return std::string( ( std::istreambuf_iterator<char>( f ) ), std::istreambuf_iterator<char>() );
    }

    void WriteText( const std::filesystem::path &path, const std::string &sText )
    {
        std::filesystem::create_directories( path.parent_path() );
        std::ofstream f( path );
        f << sText;
    }

    ProfileMeta General( const std::string &sName )
    {
        ProfileMeta m;
        m.name = sName;
        return m;
    }

    ProfileMeta Game( const std::string &sName, const std::string &sAppId, const std::string &sInherits = "" )
    {
        ProfileMeta m;
        m.name = sName;
        m.kind = ProfileKind::Game;
        m.app_id = sAppId;
        m.inherits = sInherits;
        return m;
    }

    std::vector<std::string> Names( const std::vector<ProfileMeta> &v )
    {
        std::vector<std::string> out;
        for ( const ProfileMeta &m : v )
            out.push_back( m.name );
        return out;
    }
}

TEST_CASE( "global.json carries overlay and the profile pointers, and no per-layer section", "[config]" )
{
    TempConfigHome home;

    Settings s{};
    s.gamescope.filter = "FSR";
    s.overlay.display_scale = 1.5f;
    REQUIRE( SaveGlobal( s ) );

    const std::string sText = ReadText( GlobalConfigPath() );
    REQUIRE( sText.find( "\"overlay\"" ) != std::string::npos );
    REQUIRE( sText.find( "\"profiles\"" ) != std::string::npos );
    // schema 5 (2026-09-14's dark-floor per-effect split bumped this from 4;
    // 4 was 2026-09-08's vibrancy -> saturation rename, from 3).
    REQUIRE( sText.find( "\"schema_version\": 5" ) != std::string::npos );
    REQUIRE( sText.find( "\"gamescope\"" ) == std::string::npos );
    REQUIRE( sText.find( "FSR" ) == std::string::npos );

    Settings loaded = LoadGlobal();
    REQUIRE( loaded.overlay.display_scale == 1.5f );
    REQUIRE( loaded.gamescope.filter == Settings{}.gamescope.filter );
}

TEST_CASE( "ProfileMeta round-trips for general, game and inheriting profiles, and ListProfiles reports them sorted", "[config]" )
{
    TempConfigHome home;
    REQUIRE( ListProfiles().empty() );

    REQUIRE( SaveProfile( General( "Comp" ), Settings{} ) );
    ProfileMeta rust = Game( "Rust", "252490", "Comp" );
    rust.game_name = "Rust";
    REQUIRE( SaveProfile( rust, Settings{} ) );
    REQUIRE( SaveProfile( Game( "Alone", "570" ), Settings{} ) );

    std::optional<ProfileMeta> oComp = LoadProfileMeta( "Comp" );
    REQUIRE( oComp.has_value() );
    REQUIRE( oComp->kind == ProfileKind::General );
    REQUIRE( oComp->inherits.empty() );

    std::optional<ProfileMeta> oRust = LoadProfileMeta( "Rust" );
    REQUIRE( oRust.has_value() );
    REQUIRE( oRust->kind == ProfileKind::Game );
    REQUIRE( oRust->app_id == "252490" );
    REQUIRE( oRust->game_name == "Rust" );
    REQUIRE( oRust->inherits == "Comp" );

    REQUIRE( Names( ListProfiles() ) == std::vector<std::string>{ "Alone", "Comp", "Rust" } );

    // A general profile's file carries no game keys at all.
    const std::string sComp = ReadText( ProfilePath( "Comp" ) );
    REQUIRE( sComp.find( "\"kind\": \"general\"" ) != std::string::npos );
    REQUIRE( sComp.find( "app_id" ) == std::string::npos );
    REQUIRE( sComp.find( "inherits" ) == std::string::npos );
}

// 2026-09-15: "Make it fully compatible with string based IDs (for different
// games and setting the ID manually)." An app id is an opaque string
// everywhere this fork owns it -- verify a non-numeric id (including a
// space and a dot, the two characters most likely to trip up something
// that quietly assumed digits) round-trips through the profile file, the
// games map key, SelectProfile/GameEntry and SessionAppId.
TEST_CASE( "a string app id (with a space, and with a dot) round-trips through profiles and the games map", "[config]" )
{
    TempConfigHome home;

    REQUIRE( SaveProfile( General( "Comp" ), Settings{} ) );
    REQUIRE( SaveProfile( Game( "My Game", "my game", "Comp" ), Settings{} ) );
    REQUIRE( SaveProfile( Game( "Dotted", "com.example.Game" ), Settings{} ) );

    std::optional<ProfileMeta> oSpace = LoadProfileMeta( "My Game" );
    REQUIRE( oSpace.has_value() );
    REQUIRE( oSpace->app_id == "my game" );

    std::optional<ProfileMeta> oDot = LoadProfileMeta( "Dotted" );
    REQUIRE( oDot.has_value() );
    REQUIRE( oDot->app_id == "com.example.Game" );

    {
        ScopedSessionAppId scoped( "my game" );
        REQUIRE( SelectProfile( "My Game" ) );
        REQUIRE( GameEntry( "my game" ).selected == "My Game" );
        REQUIRE( SessionProfile() == "My Game" );
    }
    {
        ScopedSessionAppId scoped( "com.example.Game" );
        REQUIRE( SelectProfile( "Dotted" ) );
        REQUIRE( GameEntry( "com.example.Game" ).selected == "Dotted" );
        REQUIRE( SessionProfile() == "Dotted" );
    }

    // The games map key survives a save/load through global.json verbatim.
    FlushPendingWrites();
    const std::string sGlobal = ReadText( GlobalConfigPath() );
    REQUIRE( sGlobal.find( "\"my game\"" ) != std::string::npos );
    REQUIRE( sGlobal.find( "\"com.example.Game\"" ) != std::string::npos );
}

TEST_CASE( "an inheriting game profile stores only the diff and follows its parent live", "[config]" )
{
    TempConfigHome home;

    Settings comp{};
    comp.gamescope.filter = "FSR";
    comp.gamescope.sharpness = 5;
    comp.reshade.saturation.strength = 1.4f;
    REQUIRE( SaveProfile( General( "Comp" ), comp ) );

    Settings rust = comp;
    rust.gamescope.sharpness = 9;
    rust.reshade.saturation.enabled = true; // one nested key differs
    REQUIRE( SaveProfile( Game( "Rust", "252490", "Comp" ), rust ) );

    // The file holds the two differing keys and nothing else of those
    // sections.
    const std::string sFile = ReadText( ProfilePath( "Rust" ) );
    REQUIRE( sFile.find( "\"sharpness\": 9" ) != std::string::npos );
    REQUIRE( sFile.find( "\"filter\"" ) == std::string::npos );
    REQUIRE( sFile.find( "\"strength\"" ) == std::string::npos );
    REQUIRE( sFile.find( "\"fps_display\"" ) == std::string::npos );

    // Resolved through the parent.
    std::optional<Settings> oRust = LoadProfile( "Rust" );
    REQUIRE( oRust.has_value() );
    REQUIRE( oRust->gamescope.filter == "FSR" );
    REQUIRE( oRust->gamescope.sharpness == 9 );
    REQUIRE( oRust->reshade.saturation.strength == 1.4f );
    REQUIRE( oRust->reshade.saturation.enabled );

    // Inheritance is live: edit the parent, the child follows -- except
    // where it overrides.
    comp.gamescope.filter = "NIS";
    comp.gamescope.sharpness = 1;
    REQUIRE( SaveProfile( General( "Comp" ), comp ) );
    oRust = LoadProfile( "Rust" );
    REQUIRE( oRust->gamescope.filter == "NIS" );
    REQUIRE( oRust->gamescope.sharpness == 9 );

    // A standalone game profile stores everything.
    REQUIRE( SaveProfile( Game( "Alone", "570" ), rust ) );
    REQUIRE( ReadText( ProfilePath( "Alone" ) ).find( "\"filter\"" ) != std::string::npos );
}

TEST_CASE( "a value set equal to the parent's reads as inherited -- the diff ceiling", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( "252490" );

    Settings comp{};
    comp.gamescope.sharpness = 5;
    REQUIRE( SaveProfile( General( "Comp" ), comp ) );
    Settings rust = comp;
    rust.gamescope.sharpness = 9;
    REQUIRE( SaveProfile( Game( "Rust", "252490", "Comp" ), rust ) );
    REQUIRE( SelectProfile( "Rust" ) );
    REQUIRE( OverriddenKeys().count( "gamescope.sharpness" ) == 1 );

    // Setting it back to the parent's value stores nothing: it is
    // inherited again, and will follow the parent from now on.
    rust.gamescope.sharpness = 5;
    EnqueueRoutedWrite( rust );
    REQUIRE( OverriddenKeys().empty() );
    FlushPendingWrites();
    comp.gamescope.sharpness = 7;
    REQUIRE( SaveProfile( General( "Comp" ), comp ) );
    REQUIRE( LoadProfile( "Rust" )->gamescope.sharpness == 7 );
}

TEST_CASE( "SessionParentSettings / SessionParentKey give the parent's own value, not the default", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( "252490" );

    Settings comp{};
    comp.gamescope.sharpness = 5;
    REQUIRE( SaveProfile( General( "Comp" ), comp ) );
    Settings rust = comp;
    rust.gamescope.sharpness = 9;
    REQUIRE( SaveProfile( Game( "Rust", "252490", "Comp" ), rust ) );
    REQUIRE( SelectProfile( "Rust" ) );

    REQUIRE( SessionParentSettings() );
    REQUIRE( SessionParentSettings()->gamescope.sharpness == 5 );
    REQUIRE( SessionParentKey( "gamescope.sharpness" ).pParent );
    REQUIRE( SessionParentKey( "gamescope.sharpness" ).pParent->get<int>() == 5 );
    REQUIRE( SessionParentKey( "gamescope.sharpness" ).pDefault );
    REQUIRE_FALSE( SessionParentKey( "gamescope.not_there" ).pParent );

    // A general profile follows nothing.
    REQUIRE( SelectProfile( "Comp" ) );
    REQUIRE_FALSE( SessionParentSettings() );
    REQUIRE_FALSE( SessionParentKey( "gamescope.sharpness" ).pParent );
}

TEST_CASE( "GameEntry / SetGameAudioNode live in global.json's game entry, never in a profile", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( "77" );

    REQUIRE( GameEntry( "77" ).audio_node.empty() );
    SetGameAudioNode( "77", "eldenring.exe" );
    REQUIRE( GameEntry( "77" ).audio_node == "eldenring.exe" );
    FlushPendingWrites();

    const std::string sGlobal = ReadText( GlobalConfigPath() );
    REQUIRE( sGlobal.find( "eldenring.exe" ) != std::string::npos );
    REQUIRE( sGlobal.find( "\"77\"" ) != std::string::npos );

    // The session profile's file knows nothing of it.
    EnqueueRoutedWrite( Settings{} );
    FlushPendingWrites();
    REQUIRE( ReadText( ProfilePath( SessionProfile() ) ).find( "eldenring" ) == std::string::npos );

    // And it survives a fresh process.
    ResetSessionRoutingForTests();
    REQUIRE( GameEntry( "77" ).audio_node == "eldenring.exe" );
    REQUIRE( GameEntry( "78" ).audio_node.empty() );
}

TEST_CASE( "ChooseGameVolumeKey: app id first, else the launched command's basename, else nothing", "[config]" )
{
    using Opt = std::optional<std::string>;

    // An app id wins over a command; the command is ignored entirely.
    REQUIRE( ChooseGameVolumeKey( Opt( "252490" ), "/usr/bin/wine" ) == "252490" );
    REQUIRE( ChooseGameVolumeKey( Opt( "252490" ), "" ) == "252490" );
    // A manually-set, non-numeric id is an id like any other (sanitised: trimmed).
    REQUIRE( ChooseGameVolumeKey( Opt( "  my game " ), "foo" ) == "my game" );

    // No app id: the executable's basename, with or without a directory.
    REQUIRE( ChooseGameVolumeKey( std::nullopt, "/opt/games/hl2_linux" ) == "hl2_linux" );
    REQUIRE( ChooseGameVolumeKey( std::nullopt, "./game.x86_64" ) == "game.x86_64" );
    REQUIRE( ChooseGameVolumeKey( std::nullopt, "hl2_linux" ) == "hl2_linux" );

    // Neither: nothing to key a saved level on.
    REQUIRE( !ChooseGameVolumeKey( std::nullopt, "" ) );
    // A command that names no file ("dir/", "/"), or a name SanitizeAppId() refuses.
    REQUIRE( !ChooseGameVolumeKey( std::nullopt, "/opt/games/" ) );
    REQUIRE( !ChooseGameVolumeKey( std::nullopt, "/" ) );
    REQUIRE( !ChooseGameVolumeKey( std::nullopt, "bad\x01name" ) );
    REQUIRE( !ChooseGameVolumeKey( std::nullopt, "   " ) );
    // An id that does not survive sanitising falls through to the command.
    REQUIRE( ChooseGameVolumeKey( Opt( "a\\b" ), "/x/game" ) == "game" );
    REQUIRE( ChooseGameVolumeKey( Opt( "" ), "/x/game" ) == "game" );
    REQUIRE( !ChooseGameVolumeKey( Opt( "" ), "" ) );
}

// Saved game volume (2026-10-10): per GAME, in global.json's games.<key>.game_volume,
// NOT in a profile. A display fraction 0..1.5, absent = 1.0.
TEST_CASE( "game volume: per game, defaults to 1, clamps, round-trips and keeps games apart", "[config]" )
{
    TempConfigHome home;

    REQUIRE( GameEntry( "x" ).game_volume == 1.0f );
    REQUIRE( GetGameVolume( "x" ) == 1.0f );
    REQUIRE( !IsSettingsKey( "audio.game_volume" ) ); // not a profile key

    // Unity on an unknown game creates nothing: no empty row, no file content.
    SetGameVolume( "x", 1.0f );
    FlushPendingWrites();
    REQUIRE( ReadText( GlobalConfigPath() ).find( "\"x\"" ) == std::string::npos );

    // Two games sharing the same profile keep separate values; out-of-range
    // writes clamp.
    SetGameVolume( "252490", 0.35f );
    SetGameVolume( "hl2_linux", 9.0f );
    SetGameVolume( "gone", -3.0f );
    REQUIRE( GetGameVolume( "252490" ) == 0.35f );
    REQUIRE( GetGameVolume( "hl2_linux" ) == 1.5f );
    REQUIRE( GetGameVolume( "gone" ) == 0.0f );
    REQUIRE( GetGameVolume( "never" ) == 1.0f );
    FlushPendingWrites();

    // Survives a fresh process, and does not ride in any profile file.
    ResetSessionRoutingForTests();
    REQUIRE( std::fabs( GetGameVolume( "252490" ) - 0.35f ) < 1e-6f );
    REQUIRE( GetGameVolume( "hl2_linux" ) == 1.5f );
    REQUIRE( GetGameVolume( "gone" ) == 0.0f );
    REQUIRE( GameEntry( "252490" ).selected.empty() ); // a volume entry assigns no profile
    EnqueueRoutedWrite( Settings{} );
    FlushPendingWrites();
    REQUIRE( ReadText( ProfilePath( SessionProfile() ) ).find( "game_volume" ) == std::string::npos );

    // Back to unity: the row is dropped again (absent = 1.0) once nothing else
    // is in it, while the other games stay.
    SetGameVolume( "252490", 1.0f );
    FlushPendingWrites();
    const std::string sGlobal = ReadText( GlobalConfigPath() );
    REQUIRE( sGlobal.find( "\"252490\"" ) == std::string::npos );
    REQUIRE( sGlobal.find( "\"hl2_linux\"" ) != std::string::npos );

    // Load clamps a hand-edited value; a non-number reads as unity.
    WriteText( GlobalConfigPath(), R"({
        "schema_version": 5,
        "profiles": { "last_general": "", "games": {
            "a": { "game_volume": 9.0 }, "b": { "game_volume": -2.0 },
            "c": { "game_volume": "loud" }, "d": { "selected": "", "audio_node": "n" } } }
    })" );
    ResetSessionRoutingForTests();
    REQUIRE( GetGameVolume( "a" ) == 1.5f );
    REQUIRE( GetGameVolume( "b" ) == 0.0f );
    REQUIRE( GetGameVolume( "c" ) == 1.0f );
    REQUIRE( GetGameVolume( "d" ) == 1.0f );
    REQUIRE( GameEntry( "d" ).audio_node == "n" );
}

// True Sens (2026-11-25): the global values (global.json top-level `true_sens`)
// and one game's values (games.<key>.true_sens). Outside every profile.
TEST_CASE( "true sens: global values and a game entry round-trip, clamp and stay apart", "[config]" )
{
    TempConfigHome home;

    // Defaults: nothing stored, nothing written.
    REQUIRE( GetTrueSensGlobal().dpi == 800 );
    REQUIRE( GetTrueSensGlobal().low_inches == 0.0f );
    REQUIRE( GetTrueSensGlobal().high_inches == 0.0f );
    REQUIRE( GetGameTrueSens( "g" ).IsDefault() );
    REQUIRE( GetGameTrueSens( "g" ).profile == "low" );
    FlushPendingWrites();
    REQUIRE( ReadText( GlobalConfigPath() ).find( "true_sens" ) == std::string::npos );

    // Defaults written for an unknown game create no row.
    SetGameTrueSens( "g", GameTrueSens{} );
    FlushPendingWrites();
    REQUIRE( ReadText( GlobalConfigPath() ).find( "\"g\"" ) == std::string::npos );

    TrueSensGlobal tg;
    tg.dpi = 1600;
    tg.low_inches = 12.5f;
    tg.high_inches = 3.25f;
    SetTrueSensGlobal( tg );
    GameTrueSens gt;
    gt.enabled = true;
    gt.counts_360 = 5000.0f;
    gt.profile = "high";
    gt.ingame_sens = 0.75f;
    gt.recorded_sens = 7.0f;
    SetGameTrueSens( "252490", gt );
    FlushPendingWrites();

    const std::string sGlobal = ReadText( GlobalConfigPath() );
    REQUIRE( sGlobal.find( "\"true_sens\"" ) != std::string::npos );
    REQUIRE( sGlobal.find( "\"low_inches\"" ) != std::string::npos );
    REQUIRE( sGlobal.find( "\"counts_360\"" ) != std::string::npos );

    // A fresh process reads it all back.
    ResetSessionRoutingForTests();
    REQUIRE( GetTrueSensGlobal().dpi == 1600 );
    REQUIRE( GetTrueSensGlobal().low_inches == 12.5f );
    REQUIRE( GetTrueSensGlobal().high_inches == 3.25f );
    const GameTrueSens back = GetGameTrueSens( "252490" );
    REQUIRE( back.enabled );
    REQUIRE( back.counts_360 == 5000.0f );
    REQUIRE( back.profile == "high" );
    REQUIRE( back.ingame_sens == 0.75f );
    REQUIRE( back.recorded_sens == 7.0f );
    REQUIRE( sGlobal.find( "\"recorded_sens\"" ) != std::string::npos );
    REQUIRE( GetGameTrueSens( "other" ).IsDefault() ); // games stay apart
    REQUIRE( GameEntry( "252490" ).selected.empty() ); // assigns no profile

    // An entry that only has True Sens values is written (above); one that goes
    // back to all defaults is dropped again, nothing else being in it.
    SetGameTrueSens( "252490", GameTrueSens{} );
    FlushPendingWrites();
    REQUIRE( ReadText( GlobalConfigPath() ).find( "\"252490\"" ) == std::string::npos );

    // The writers clamp.
    TrueSensGlobal wild;
    wild.dpi = 5;
    wild.low_inches = -4.0f;
    wild.high_inches = 1e9f;
    SetTrueSensGlobal( wild );
    REQUIRE( GetTrueSensGlobal().dpi == 100 );
    REQUIRE( GetTrueSensGlobal().low_inches == 0.0f );
    REQUIRE( GetTrueSensGlobal().high_inches == 1000.0f );
    GameTrueSens wildGame;
    wildGame.counts_360 = -1.0f;
    wildGame.ingame_sens = 1e12f;
    wildGame.profile = "medium";
    SetGameTrueSens( "w", wildGame );
    REQUIRE( GetGameTrueSens( "w" ).counts_360 == 0.0f );
    REQUIRE( GetGameTrueSens( "w" ).ingame_sens == 1000000.0f );
    REQUIRE( GetGameTrueSens( "w" ).profile == "low" );
}

TEST_CASE( "true sens: readers clamp a hand-edited file and an unknown profile string loads low", "[config]" )
{
    TempConfigHome home;
    WriteText( GlobalConfigPath(), R"({
        "schema_version": 5,
        "true_sens": { "dpi": 99999, "low_inches": -3.0, "high_inches": "far" },
        "profiles": { "last_general": "", "games": {
            "a": { "true_sens": { "enabled": true, "counts_360": 4000, "profile": "medium", "ingame_sens": -1 } },
            "b": { "true_sens": { "enabled": "yes", "counts_360": -50, "profile": "high" } },
            "c": { "true_sens": 7 } } }
    })" );
    ResetSessionRoutingForTests();
    REQUIRE( GetTrueSensGlobal().dpi == 32000 );
    REQUIRE( GetTrueSensGlobal().low_inches == 0.0f );
    REQUIRE( GetTrueSensGlobal().high_inches == 0.0f );
    REQUIRE( GetGameTrueSens( "a" ).enabled );
    REQUIRE( GetGameTrueSens( "a" ).counts_360 == 4000.0f );
    REQUIRE( GetGameTrueSens( "a" ).profile == "low" ); // unknown string -> default
    REQUIRE( GetGameTrueSens( "a" ).ingame_sens == 0.0f );
    REQUIRE( !GetGameTrueSens( "b" ).enabled );          // wrong type -> default
    REQUIRE( GetGameTrueSens( "b" ).counts_360 == 0.0f );
    REQUIRE( GetGameTrueSens( "b" ).profile == "high" );
    REQUIRE( GetGameTrueSens( "c" ).IsDefault() );
}

TEST_CASE( "true sens: recorded_sens absent is 0, an old entry reads as recorded at its typed value, defaults are not written", "[config]" )
{
    TempConfigHome home;
    WriteText( GlobalConfigPath(), R"({
        "schema_version": 5,
        "true_sens": { "dpi": 800, "low_inches": 12.5, "high_inches": 0 },
        "profiles": { "last_general": "", "games": {
            "old": { "true_sens": { "enabled": true, "counts_360": 8000, "profile": "low", "ingame_sens": 0.8 } },
            "norec": { "true_sens": { "enabled": true, "counts_360": 8000, "profile": "low" } },
            "nocounts": { "true_sens": { "enabled": true, "ingame_sens": 0.8 } },
            "new": { "true_sens": { "counts_360": 8000, "ingame_sens": 0.4, "recorded_sens": 0.8 } } } }
    })" );
    ResetSessionRoutingForTests();
    const TrueSensGlobal g = GetTrueSensGlobal();
    const GameTrueSens o = GetGameTrueSens( "old" );
    REQUIRE( o.recorded_sens == 0.8f );
    // same multiplier and best value as before the key existed: 8000 / (12.5 * 800) = 0.8, best 0.64.
    const double mOld = gamescope::truesens::Multiplier(
        gamescope::truesens::EffectiveCounts( o.counts_360, o.recorded_sens, o.ingame_sens ), g.low_inches, g.dpi );
    REQUIRE( std::fabs( mOld - 0.8 ) < 1e-6 );
    const auto best = gamescope::truesens::IngameSensForTarget( o.recorded_sens, o.counts_360, g.low_inches, g.dpi );
    REQUIRE( best.has_value() );
    REQUIRE( std::fabs( *best - 0.64 ) < 1e-6 );
    REQUIRE( GetGameTrueSens( "norec" ).recorded_sens == 0.0f );
    REQUIRE( GetGameTrueSens( "nocounts" ).recorded_sens == 0.0f );
    REQUIRE( GetGameTrueSens( "new" ).recorded_sens == 0.8f );
    REQUIRE( GetGameTrueSens( "new" ).ingame_sens == 0.4f );

    // not written when default (0): a game with only counts and a switch has no such key.
    GameTrueSens t;
    t.enabled = true;
    t.counts_360 = 5000.0f;
    SetGameTrueSens( "x", t );
    FlushPendingWrites();
    const std::string s = ReadText( GlobalConfigPath() );
    const size_t at = s.find( "\"x\"" );
    REQUIRE( at != std::string::npos );
    REQUIRE( s.find( "recorded_sens", at ) == std::string::npos );
}

TEST_CASE( "true sens: the shared unknown-game entry round-trips and is no game for profile assignment", "[config]" )
{
    TempConfigHome home;

    // No identified game in this process: the session key is the one shared entry.
    NoteLaunchCommand( "" );
    if ( !SessionAppId() )
    {
        const TrueSensKey k = SessionTrueSensKey();
        REQUIRE( k.shared );
        REQUIRE( k.key == kSharedTrueSensKey );
    }

    // The key can never be an app id or a program basename.
    REQUIRE( !SanitizeAppId( kSharedTrueSensKey ) );
    REQUIRE( ChooseGameVolumeKey( std::nullopt, std::string( kSharedTrueSensKey ) ) != std::string( kSharedTrueSensKey ) );

    GameTrueSens gt;
    gt.enabled = true;
    gt.counts_360 = 7000.0f;
    SetGameTrueSens( kSharedTrueSensKey, gt );
    FlushPendingWrites();
    ResetSessionRoutingForTests();
    REQUIRE( GetGameTrueSens( kSharedTrueSensKey ).enabled );
    REQUIRE( GetGameTrueSens( kSharedTrueSensKey ).counts_360 == 7000.0f );

    // It assigns no profile, and profile rename/delete leave it alone.
    REQUIRE( GameEntry( kSharedTrueSensKey ).selected.empty() );
    REQUIRE( SaveProfile( General( "P" ), Settings{} ) );
    REQUIRE( EditProfileMeta( "P", General( "Q" ) ).ok );
    REQUIRE( DeleteProfile( "Q" ).ok );
    REQUIRE( GetGameTrueSens( kSharedTrueSensKey ).counts_360 == 7000.0f );
}

TEST_CASE( "true sens: no profile file ever contains it", "[config]" )
{
    TempConfigHome home;

    TrueSensGlobal tg;
    tg.low_inches = 9.0f;
    SetTrueSensGlobal( tg );
    GameTrueSens gt;
    gt.enabled = true;
    gt.counts_360 = 4000.0f;
    SetGameTrueSens( "1234", gt );

    REQUIRE( SaveProfile( General( "P" ), Settings{} ) );
    EnqueueRoutedWrite( Settings{} );
    FlushPendingWrites();
    REQUIRE( ReadText( ProfilePath( "P" ) ).find( "true_sens" ) == std::string::npos );
    REQUIRE( ReadText( ProfilePath( SessionProfile() ) ).find( "true_sens" ) == std::string::npos );
    REQUIRE( ReadText( GlobalConfigPath() ).find( "true_sens" ) != std::string::npos );
}

TEST_CASE( "notification placement and panel geometry are global-only and never ride in a profile", "[config]" )
{
    TempConfigHome home;

    Settings s{};
    s.overlay.notification_placement = "bottom-left";
    s.overlay.panel_geometry[ "display" ] = PanelGeometry{ 120.0f, 80.0f, 500.0f, 360.0f };
    s.notifications.muted = true;
    REQUIRE( SaveProfile( General( "P" ), s ) );

    const std::string sFile = ReadText( ProfilePath( "P" ) );
    REQUIRE( sFile.find( "\"overlay\"" ) == std::string::npos );
    REQUIRE( sFile.find( "bottom-left" ) == std::string::npos );
    REQUIRE( sFile.find( "panel_geometry" ) == std::string::npos );
    REQUIRE( LoadProfile( "P" )->notifications.muted );
    REQUIRE( LoadProfile( "P" )->overlay.notification_placement == OverlaySettings{}.notification_placement );
}

// =============================================================================
//  Migration 2 -> 3 (fixture-driven, one test per row of the table in
//  superdoc/features/profiles.md)
// =============================================================================

namespace
{
    const char *kOldGlobal = R"({
  "schema_version": 2,
  "gamescope": { "filter": "FSR", "sharpness": 4 },
  "fps_display": { "enabled": true },
  "overlay": { "display_scale": 1.75, "accent_hue": 291.0 },
  "notifications": { "muted": true },
  "audio": { "manual_node_binary": "floorp" },
  "last_applied_profile": "Old",
  "active_profile": "",
  "auto_save_profile": false
})";

    std::string OldGame( const char *pszFilter, bool bOverride, const char *pszLastApplied, const char *pszAudio )
    {
        return std::string( R"({"schema_version": 2, "override_global": )" ) + ( bOverride ? "true" : "false" ) +
            R"(, "gamescope": {"filter": ")" + pszFilter + R"(", "sharpness": 4}, "fps_display": {"enabled": true}, "audio": {"manual_node_binary": ")" + pszAudio +
            R"("}, "last_applied_profile": ")" + pszLastApplied + R"("})";
    }

    std::filesystem::path GamePathOld( const TempConfigHome &home, const char *pszAppId )
    {
        return home.dir / "gamescope-ritz" / "games" / ( std::string( pszAppId ) + ".json" );
    }
}

TEST_CASE( "migration: an old global.json's sections become the Default profile, overlay stays, and the old file is schema 3", "[config]" )
{
    TempConfigHome home;
    WriteText( GlobalConfigPath(), kOldGlobal );

    // Any read triggers it.
    Settings g = LoadGlobal();
    REQUIRE( g.overlay.display_scale == 1.75f );
    REQUIRE( g.overlay.accent_hue == 291.0f );

    REQUIRE( ProfileExists( "Default" ) );
    std::optional<ProfileMeta> oMeta = LoadProfileMeta( "Default" );
    REQUIRE( oMeta->kind == ProfileKind::General );
    std::optional<Settings> oDefault = LoadProfile( "Default" );
    REQUIRE( oDefault->gamescope.filter == "FSR" );
    REQUIRE( oDefault->gamescope.sharpness == 4 );
    REQUIRE( oDefault->fps_display.enabled );
    REQUIRE( oDefault->notifications.muted );

    const std::string sGlobal = ReadText( GlobalConfigPath() );
    // schema 5 (2026-09-14's dark-floor per-effect split bumped this from 4;
    // 4 was 2026-09-08's vibrancy -> saturation rename, from 3).
    REQUIRE( sGlobal.find( "\"schema_version\": 5" ) != std::string::npos );
    REQUIRE( sGlobal.find( "\"last_general\": \"Default\"" ) != std::string::npos );
    REQUIRE( sGlobal.find( "active_profile" ) == std::string::npos );
    REQUIRE( sGlobal.find( "last_applied_profile" ) == std::string::npos );
    REQUIRE( sGlobal.find( "\"gamescope\"" ) == std::string::npos );

    // The session lands on it.
    REQUIRE( SessionProfile() == "Default" );
    REQUIRE( ResolvedSettings().gamescope.filter == "FSR" );
}

TEST_CASE( "migration: an existing profile with identical content is used instead of creating Default", "[config]" )
{
    TempConfigHome home;
    WriteText( GlobalConfigPath(), kOldGlobal );
    // The same sections, saved as a schema-2 profile the way v1 wrote them.
    Settings same{};
    same.gamescope.filter = "FSR";
    same.gamescope.sharpness = 4;
    same.fps_display.enabled = true;
    same.notifications.muted = true;
    WriteText( ProfilePath( "Mine" ), R"({"schema_version": 2, "name": "Mine", "gamescope": {"filter": "FSR", "sharpness": 4}, "fps_display": {"enabled": true}, "notifications": {"muted": true}, "last_applied_profile": ""})" );

    LoadGlobal();
    REQUIRE_FALSE( ProfileExists( "Default" ) );
    REQUIRE( SessionProfile() == "Mine" );
}

TEST_CASE( "migration: a profile named Default with different content is kept, and the old global becomes Default 2", "[config]" )
{
    TempConfigHome home;
    WriteText( GlobalConfigPath(), kOldGlobal );
    WriteText( ProfilePath( "Default" ), R"({"schema_version": 2, "name": "Default", "gamescope": {"filter": "NIS"}})" );

    LoadGlobal();
    REQUIRE( LoadProfile( "Default" )->gamescope.filter == "NIS" );
    REQUIRE( ProfileExists( "Default 2" ) );
    REQUIRE( LoadProfile( "Default 2" )->gamescope.filter == "FSR" );
    REQUIRE( SessionProfile() == "Default 2" );
}

TEST_CASE( "migration: active_profile becomes last_general when that profile exists", "[config]" )
{
    TempConfigHome home;
    std::string sGlobal = kOldGlobal;
    sGlobal.replace( sGlobal.find( "\"active_profile\": \"\"" ), std::string( "\"active_profile\": \"\"" ).size(), "\"active_profile\": \"Comp\"" );
    WriteText( GlobalConfigPath(), sGlobal );
    WriteText( ProfilePath( "Comp" ), R"({"schema_version": 2, "name": "Comp", "gamescope": {"filter": "NIS"}})" );

    LoadGlobal();
    REQUIRE( SessionProfile() == "Comp" );
    REQUIRE( ProfileExists( "Default" ) ); // the old values are still kept
}

TEST_CASE( "migration: a games/<AppId>.json becomes a game profile inheriting Default, stored as the diff, selected only if it was on", "[config]" )
{
    TempConfigHome home;
    WriteText( GlobalConfigPath(), kOldGlobal );
    WriteText( GamePathOld( home, "252490" ), OldGame( "NIS", true, "", "rust.exe" ) );
    WriteText( GamePathOld( home, "570" ), OldGame( "FSR", false, "", "" ) );
    const std::string sOldRust = ReadText( GamePathOld( home, "252490" ).string() );

    LoadGlobal();

    std::optional<ProfileMeta> oRust = LoadProfileMeta( "252490" );
    REQUIRE( oRust.has_value() );
    REQUIRE( oRust->kind == ProfileKind::Game );
    REQUIRE( oRust->app_id == "252490" );
    REQUIRE( oRust->inherits == "Default" );
    // Only the filter differs from Default (FSR/4/enabled) -> only it is stored.
    const std::string sRust = ReadText( ProfilePath( "252490" ) );
    REQUIRE( sRust.find( "\"filter\": \"NIS\"" ) != std::string::npos );
    REQUIRE( sRust.find( "\"sharpness\"" ) == std::string::npos );
    REQUIRE( sRust.find( "manual_node_binary" ) == std::string::npos );
    REQUIRE( LoadProfile( "252490" )->gamescope.sharpness == 4 );

    // Assignment and audio node.
    REQUIRE( GameEntry( "252490" ).selected == "252490" );
    REQUIRE( GameEntry( "252490" ).audio_node == "rust.exe" );
    // override_global: false -> the profile exists but is not selected.
    REQUIRE( ProfileExists( "570" ) );
    REQUIRE( GameEntry( "570" ).selected.empty() );

    // The old files are left exactly as they were.
    REQUIRE( ReadText( GamePathOld( home, "252490" ).string() ) == sOldRust );
    REQUIRE( std::filesystem::exists( GamePathOld( home, "570" ) ) );

    // A session for that game lands on its profile.
    ResetSessionRoutingForTests();
    ScopedSessionAppId scopedAppId( "252490" );
    REQUIRE( SessionProfile() == "252490" );
    REQUIRE( ResolvedSettings().gamescope.filter == "NIS" );
}

TEST_CASE( "migration: a game file's last_applied_profile becomes its parent when that profile exists", "[config]" )
{
    TempConfigHome home;
    WriteText( GlobalConfigPath(), kOldGlobal );
    WriteText( ProfilePath( "Comp" ), R"({"schema_version": 2, "name": "Comp", "gamescope": {"filter": "NIS", "sharpness": 4}})" );
    WriteText( GamePathOld( home, "1" ), OldGame( "NIS", true, "Comp", "" ) );
    WriteText( GamePathOld( home, "2" ), OldGame( "NIS", true, "Gone", "" ) );

    LoadGlobal();
    REQUIRE( LoadProfileMeta( "1" )->inherits == "Comp" );
    REQUIRE( LoadProfileMeta( "2" )->inherits == "Default" );
}

TEST_CASE( "migration: a game whose app id collides with an existing profile name gets 'Game <id>'", "[config]" )
{
    TempConfigHome home;
    WriteText( GlobalConfigPath(), kOldGlobal );
    WriteText( ProfilePath( "440" ), R"({"schema_version": 2, "name": "440", "gamescope": {"filter": "NIS"}})" );
    WriteText( GamePathOld( home, "440" ), OldGame( "PIXEL", true, "", "" ) );

    LoadGlobal();
    REQUIRE( LoadProfileMeta( "440" )->kind == ProfileKind::General );
    REQUIRE( LoadProfileMeta( "Game 440" )->kind == ProfileKind::Game );
    REQUIRE( GameEntry( "440" ).selected == "Game 440" );
}

TEST_CASE( "migration: an interrupted run (profiles written, global not) re-runs without duplicating anything", "[config]" )
{
    TempConfigHome home;
    WriteText( GlobalConfigPath(), kOldGlobal );
    WriteText( GamePathOld( home, "252490" ), OldGame( "NIS", true, "", "rust.exe" ) );
    LoadGlobal();
    const std::vector<std::string> vecFirst = Names( ListProfiles() );
    const std::string sGlobalFirst = ReadText( GlobalConfigPath() );

    // Put the schema-2 global back, as if the process died before step 4.
    WriteText( GlobalConfigPath(), kOldGlobal );
    ResetSessionRoutingForTests();
    LoadGlobal();

    REQUIRE( Names( ListProfiles() ) == vecFirst );
    REQUIRE( ReadText( GlobalConfigPath() ) == sGlobalFirst );
    REQUIRE( GameEntry( "252490" ).selected == "252490" );
}

TEST_CASE( "migration: a fresh install and a schema-3 config are left alone", "[config]" )
{
    TempConfigHome home;
    REQUIRE_FALSE( std::filesystem::exists( GlobalConfigPath() ) );
    LoadGlobal();
    REQUIRE_FALSE( std::filesystem::exists( GlobalConfigPath() ) ); // reading did not write

    WriteText( GlobalConfigPath(), R"({"schema_version": 3, "overlay": {"display_scale": 1.25}, "profiles": {"last_general": "X", "games": {}}})" );
    const auto tWritten = std::filesystem::last_write_time( GlobalConfigPath() );
    ResetSessionRoutingForTests();
    REQUIRE( LoadGlobal().overlay.display_scale == 1.25f );
    REQUIRE( std::filesystem::last_write_time( GlobalConfigPath() ) == tWritten );
    REQUIRE_FALSE( ProfileExists( "Default" ) );
}

// =============================================================================
//  Session resolution, routing and the CRUD the list needs
// =============================================================================

TEST_CASE( "SessionProfile: override, then this game's selection, then Default (last_general only without an app id)", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( "252490" );

    // Nothing on disk: Default is created from the struct defaults.
    REQUIRE( SessionProfile() == "Default" );
    REQUIRE( ProfileExists( "Default" ) );
    REQUIRE( ResolvedSettings().gamescope.filter == Settings{}.gamescope.filter );

    // last_general (a general profile selected anywhere) is NOT used for a game
    // that remembered nothing: it starts on Default.
    REQUIRE( SaveProfile( General( "Comp" ), Settings{} ) );
    REQUIRE( SelectProfile( "Comp" ) );
    ResetSessionRoutingForTests();
    setenv( "RITZ_GS_APPID", "570", 1 ); // a game never seen before
    REQUIRE( SessionProfile() == "Default" );

    // This game's own selection wins over last_general.
    REQUIRE( SaveProfile( Game( "Dota", "570", "Comp" ), Settings{} ) );
    REQUIRE( SelectProfile( "Dota" ) );
    ResetSessionRoutingForTests();
    setenv( "RITZ_GS_APPID", "570", 1 );
    REQUIRE( SessionProfile() == "Dota" );
    REQUIRE( SessionProfileParent() == std::optional<std::string>( "Comp" ) );
    // ... and did not change what another game starts on.
    ResetSessionRoutingForTests();
    setenv( "RITZ_GS_APPID", "999", 1 );
    REQUIRE( SessionProfile() == "Default" );

    // The override beats everything and persists nothing.
    ResetSessionRoutingForTests();
    setenv( "RITZ_GS_APPID", "570", 1 );
    SessionProfileResult r = UseSessionProfile( "Comp" );
    REQUIRE( r.ok );
    REQUIRE_FALSE( r.created );
    REQUIRE( SessionProfile() == "Comp" );
    REQUIRE( SessionProfileOverride() == std::optional<std::string>( "Comp" ) );
    REQUIRE( GameEntry( "570" ).selected == "Dota" );
    ResetSessionRoutingForTests();
    setenv( "RITZ_GS_APPID", "570", 1 );
    REQUIRE( SessionProfile() == "Dota" );
}

TEST_CASE( "SessionProfile: a new game ignores last_general and creates Default when missing", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( "252490" );
    REQUIRE( SaveProfile( General( "Other" ), Settings{} ) );
    REQUIRE( SelectProfile( "Other" ) ); // last_general = Other
    ResetSessionRoutingForTests();
    setenv( "RITZ_GS_APPID", "570", 1 ); // never seen; no Default file exists yet
    REQUIRE_FALSE( ProfileExists( "Default" ) );
    REQUIRE( SessionProfile() == "Default" );
    REQUIRE( ProfileExists( "Default" ) );

    // A remembered selection that was deleted falls back to Default, not last_general.
    REQUIRE( SaveProfile( General( "Gone" ), Settings{} ) );
    REQUIRE( SelectProfile( "Gone" ) ); // game 570 remembers Gone
    REQUIRE( DeleteProfile( "Gone" ).ok );
    ResetSessionRoutingForTests();
    setenv( "RITZ_GS_APPID", "570", 1 );
    REQUIRE( SessionProfile() == "Default" );
}

TEST_CASE( "SessionProfile: with no app id last_general still wins", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( nullptr );
    REQUIRE( SaveProfile( General( "Comp" ), Settings{} ) );
    REQUIRE( SelectProfile( "Comp" ) );
    ResetSessionRoutingForTests();
    REQUIRE( SessionProfile() == "Comp" );
}

TEST_CASE( "SelectProfile persists the assignment, clears the override and bumps the generation", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( "252490" );
    REQUIRE( SaveProfile( General( "Comp" ), Settings{} ) );
    REQUIRE( SaveProfile( General( "Casual" ), Settings{} ) );

    const uint64_t ulBefore = ConfigGeneration();
    REQUIRE_FALSE( SelectProfile( "Nope" ) );
    REQUIRE( ConfigGeneration() == ulBefore );

    UseSessionProfile( "Casual" );
    REQUIRE( SessionProfileOverride().has_value() );
    REQUIRE( SelectProfile( "Comp" ) );
    REQUIRE( ConfigGeneration() > ulBefore );
    REQUIRE_FALSE( SessionProfileOverride().has_value() );
    REQUIRE( SessionProfile() == "Comp" );

    const std::string sGlobal = ReadText( GlobalConfigPath() );
    REQUIRE( sGlobal.find( "\"last_general\": \"Comp\"" ) != std::string::npos );
    REQUIRE( sGlobal.find( "\"selected\": \"Comp\"" ) != std::string::npos );
}

TEST_CASE( "with no app id, a general profile is remembered and a game profile is session-only", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( nullptr );
    REQUIRE( SaveProfile( General( "Comp" ), Settings{} ) );
    REQUIRE( SaveProfile( Game( "Rust", "252490", "Comp" ), Settings{} ) );

    REQUIRE( SelectProfile( "Comp" ) );
    ResetSessionRoutingForTests();
    REQUIRE( SessionProfile() == "Comp" );

    REQUIRE( SelectProfile( "Rust" ) );
    REQUIRE( SessionProfile() == "Rust" );
    ResetSessionRoutingForTests();
    REQUIRE( SessionProfile() == "Comp" );
}

TEST_CASE( "EnqueueRoutedWrite writes the session profile and only it, as a diff for an inheriting game profile", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( "252490" );

    Settings comp{};
    comp.gamescope.filter = "FSR";
    REQUIRE( SaveProfile( General( "Comp" ), comp ) );
    REQUIRE( SaveProfile( Game( "Rust", "252490", "Comp" ), comp ) );
    REQUIRE( SelectProfile( "Rust" ) );
    const std::string sCompBefore = ReadText( ProfilePath( "Comp" ) );

    Settings edit = ResolvedSettings();
    edit.gamescope.sharpness = 11;
    edit.overlay.display_scale = 1.9f; // a stale panel copy of overlay must not leak anywhere
    EnqueueRoutedWrite( edit );
    FlushPendingWrites();

    const std::string sRust = ReadText( ProfilePath( "Rust" ) );
    REQUIRE( sRust.find( "\"sharpness\": 11" ) != std::string::npos );
    REQUIRE( sRust.find( "\"filter\"" ) == std::string::npos );
    REQUIRE( sRust.find( "\"overlay\"" ) == std::string::npos );
    REQUIRE( ReadText( ProfilePath( "Comp" ) ) == sCompBefore );
    REQUIRE( LoadGlobal().overlay.display_scale == OverlaySettings{}.display_scale );
    REQUIRE( LoadProfile( "Rust" )->gamescope.sharpness == 11 );
    REQUIRE( LoadProfile( "Rust" )->gamescope.filter == "FSR" );
}

TEST_CASE( "ResolvedSettings reflects a queued routed write before it is flushed", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( nullptr );

    Settings s = ResolvedSettings();
    s.gamescope.sharpness = 3;
    EnqueueRoutedWrite( s );
    REQUIRE( ResolvedSettings().gamescope.sharpness == 3 );
    FlushPendingWrites();
    REQUIRE( LoadProfile( SessionProfile() )->gamescope.sharpness == 3 );
}

TEST_CASE( "UseSessionProfile creates a missing profile empty, sanitized", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( "252490" );

    Settings comp{};
    comp.gamescope.filter = "FSR";
    REQUIRE( SaveProfile( General( "Comp" ), comp ) );
    REQUIRE( SelectProfile( "Comp" ) );

    SessionProfileResult r = UseSessionProfile( "../Tourney!" );
    REQUIRE( r.ok );
    REQUIRE( r.name == "Tourney" );
    REQUIRE( r.created );
    REQUIRE( LoadProfileMeta( "Tourney" )->kind == ProfileKind::General );
    // Empty: nothing from "Comp", nothing on disk but the version and the
    // metadata, so every setting is the compiled-in default.
    REQUIRE( LoadProfile( "Tourney" )->gamescope.filter == Settings{}.gamescope.filter );
    const std::string sFile = ReadText( ProfilePath( "Tourney" ) );
    REQUIRE( sFile.find( "gamescope" ) == std::string::npos ); // no sections at all
    REQUIRE( sFile.find( "filter" ) == std::string::npos );
    REQUIRE( SessionProfile() == "Tourney" );
    REQUIRE( GameEntry( "252490" ).selected == "Comp" ); // the assignment is untouched

    // Edits go into it.
    Settings edit = ResolvedSettings();
    edit.gamescope.sharpness = 2;
    EnqueueRoutedWrite( edit );
    FlushPendingWrites();
    REQUIRE( LoadProfile( "Tourney" )->gamescope.sharpness == 2 );
    REQUIRE( LoadProfile( "Comp" )->gamescope.sharpness == comp.gamescope.sharpness );

    REQUIRE_FALSE( UseSessionProfile( "!!!" ).ok );
    REQUIRE( SessionProfile() == "Tourney" );
}

TEST_CASE( "CreateProfile and CopyProfile enforce the two-level rule", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( "252490" );

    Settings live = ResolvedSettings();
    live.gamescope.sharpness = 8;
    EnqueueRoutedWrite( live );

    REQUIRE( CreateProfile( General( "Comp" ) ) );          // from the current resolved settings
    REQUIRE( LoadProfile( "Comp" )->gamescope.sharpness == 8 );
    REQUIRE_FALSE( CreateProfile( General( "Comp" ) ) );    // exists
    REQUIRE_FALSE( CreateProfile( General( "" ) ) );        // bad name
    ProfileMeta badGeneral = General( "X" );
    badGeneral.inherits = "Comp";
    REQUIRE_FALSE( CreateProfile( badGeneral ) );           // only a game profile inherits
    REQUIRE_FALSE( CreateProfile( Game( "NoApp", "" ) ) );  // needs an app id
    REQUIRE_FALSE( CreateProfile( Game( "R", "1", "Nope" ) ) ); // parent must exist
    REQUIRE( CreateProfile( Game( "Rust", "252490", "Comp" ) ) );
    REQUIRE_FALSE( CreateProfile( Game( "Rust2", "252490", "Rust" ) ) ); // no chains
    ProfileOp op = CreateProfile( Game( "Rust2", "252490", "Rust" ) );
    REQUIRE( op.error.find( "game profile" ) != std::string::npos );

    Settings explicitFrom{};
    explicitFrom.gamescope.filter = "NIS";
    REQUIRE( CreateProfile( General( "Casual" ), &explicitFrom ) );
    REQUIRE( LoadProfile( "Casual" )->gamescope.filter == "NIS" );

    // Copy takes the source's RESOLVED values.
    REQUIRE( CopyProfile( "Rust", General( "RustAsGeneral" ) ) );
    REQUIRE( LoadProfile( "RustAsGeneral" )->gamescope.sharpness == 8 );
    REQUIRE( ReadText( ProfilePath( "RustAsGeneral" ) ).find( "\"sharpness\": 8" ) != std::string::npos );
    REQUIRE_FALSE( CopyProfile( "Nope", General( "Y" ) ) );
}

TEST_CASE( "EditProfileMeta renames with every pointer following, and refuses to make a parent a game profile", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( "252490" );

    Settings comp{};
    comp.gamescope.filter = "FSR";
    REQUIRE( SaveProfile( General( "Comp" ), comp ) );
    Settings rust = comp;
    rust.gamescope.sharpness = 9;
    REQUIRE( SaveProfile( Game( "Rust", "252490", "Comp" ), rust ) );
    REQUIRE( SelectProfile( "Comp" ) );
    REQUIRE( SelectProfile( "Rust" ) );

    // A parent cannot become a game profile while it has children.
    ProfileOp op = EditProfileMeta( "Comp", Game( "Comp", "1" ) );
    REQUIRE_FALSE( op );
    REQUIRE( op.error.find( "inherited by 1 game profile" ) != std::string::npos );

    // Rename the parent: the child, the pointers and the session follow.
    REQUIRE( EditProfileMeta( "Comp", General( "Competitive" ) ) );
    REQUIRE_FALSE( ProfileExists( "Comp" ) );
    REQUIRE( LoadProfileMeta( "Rust" )->inherits == "Competitive" );
    REQUIRE( LoadProfile( "Rust" )->gamescope.filter == "FSR" );
    REQUIRE( ReadText( GlobalConfigPath() ).find( "\"last_general\": \"Competitive\"" ) != std::string::npos );
    REQUIRE( SessionProfileParent() == std::optional<std::string>( "Competitive" ) );

    // Rename the session profile itself.
    ProfileMeta renamed = Game( "Rust Ranked", "252490", "Competitive" );
    renamed.game_name = "Rust";
    REQUIRE( EditProfileMeta( "Rust", renamed ) );
    REQUIRE( SessionProfile() == "Rust Ranked" );
    REQUIRE( GameEntry( "252490" ).selected == "Rust Ranked" );
    REQUIRE( LoadProfileMeta( "Rust Ranked" )->game_name == "Rust" );
    REQUIRE_FALSE( EditProfileMeta( "Rust Ranked", General( "Competitive" ) ) ); // over an existing one
}

TEST_CASE( "EditProfileMeta keeps the resolved values when the parent changes or the kind changes", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( "252490" );

    Settings comp{};
    comp.gamescope.filter = "FSR";
    comp.gamescope.sharpness = 5;
    REQUIRE( SaveProfile( General( "Comp" ), comp ) );
    Settings casual{};
    casual.gamescope.filter = "NIS";
    casual.gamescope.sharpness = 5;
    REQUIRE( SaveProfile( General( "Casual" ), casual ) );
    Settings rust = comp;
    rust.gamescope.sharpness = 9;
    REQUIRE( SaveProfile( Game( "Rust", "252490", "Comp" ), rust ) );

    // Switch parent: what the user saw stays; the diff is re-expressed.
    REQUIRE( EditProfileMeta( "Rust", Game( "Rust", "252490", "Casual" ) ) );
    REQUIRE( LoadProfile( "Rust" )->gamescope.filter == "FSR" );
    REQUIRE( LoadProfile( "Rust" )->gamescope.sharpness == 9 );
    REQUIRE( ReadText( ProfilePath( "Rust" ) ).find( "\"filter\": \"FSR\"" ) != std::string::npos );

    // Become general: everything baked, game keys gone.
    REQUIRE( EditProfileMeta( "Rust", General( "Rust" ) ) );
    REQUIRE( LoadProfileMeta( "Rust" )->kind == ProfileKind::General );
    REQUIRE( LoadProfileMeta( "Rust" )->inherits.empty() );
    REQUIRE( LoadProfile( "Rust" )->gamescope.sharpness == 9 );
    REQUIRE( ReadText( ProfilePath( "Rust" ) ).find( "app_id" ) == std::string::npos );

    // And back to a game profile (no children, so allowed).
    REQUIRE( EditProfileMeta( "Rust", Game( "Rust", "252490", "Comp" ) ) );
    REQUIRE( LoadProfileMeta( "Rust" )->inherits == "Comp" );
    REQUIRE( LoadProfile( "Rust" )->gamescope.sharpness == 9 );
}

TEST_CASE( "DeleteProfile bakes its children, clears every pointer, and refuses to leave profiles/", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( "252490" );

    Settings comp{};
    comp.gamescope.filter = "FSR";
    comp.gamescope.sharpness = 5;
    REQUIRE( SaveProfile( General( "Comp" ), comp ) );
    Settings rust = comp;
    rust.gamescope.sharpness = 9;
    REQUIRE( SaveProfile( Game( "Rust", "252490", "Comp" ), rust ) );
    REQUIRE( SelectProfile( "Comp" ) );
    REQUIRE( SelectProfile( "Rust" ) );

    REQUIRE_FALSE( DeleteProfile( "../global" ) );
    REQUIRE_FALSE( DeleteProfile( ".." ) );
    REQUIRE( std::filesystem::exists( GlobalConfigPath() ) );

    REQUIRE( DeleteProfile( "Comp" ) );
    REQUIRE_FALSE( ProfileExists( "Comp" ) );
    // The child stands alone with the values it had.
    REQUIRE( LoadProfileMeta( "Rust" )->inherits.empty() );
    REQUIRE( LoadProfile( "Rust" )->gamescope.filter == "FSR" );
    REQUIRE( LoadProfile( "Rust" )->gamescope.sharpness == 9 );
    REQUIRE( ReadText( ProfilePath( "Rust" ) ).find( "\"filter\": \"FSR\"" ) != std::string::npos );
    REQUIRE( ReadText( GlobalConfigPath() ).find( "\"last_general\": \"\"" ) != std::string::npos );
    REQUIRE( SessionProfile() == "Rust" );
    REQUIRE_FALSE( SessionProfileParent().has_value() );

    // Deleting the session profile: the session falls through and Default
    // is created.
    const uint64_t ulBefore = ConfigGeneration();
    REQUIRE( DeleteProfile( "Rust" ) );
    REQUIRE( ConfigGeneration() > ulBefore );
    REQUIRE( GameEntry( "252490" ).selected.empty() );
    REQUIRE( SessionProfile() == "Default" );
    REQUIRE( DeleteProfile( "Rust" ) ); // already gone is fine
}

TEST_CASE( "OverriddenKeys and ResetKeyToInherited track the session profile's own keys", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( "252490" );

    Settings comp{};
    comp.reshade.saturation.strength = 1.0f;
    REQUIRE( SaveProfile( General( "Comp" ), comp ) );
    REQUIRE( SaveProfile( Game( "Rust", "252490", "Comp" ), comp ) );

    // A general profile has no overrides by definition.
    REQUIRE( SelectProfile( "Comp" ) );
    REQUIRE( OverriddenKeys().empty() );
    REQUIRE_FALSE( ResetKeyToInherited( "gamescope.filter" ) );

    REQUIRE( SelectProfile( "Rust" ) );
    REQUIRE( OverriddenKeys().empty() );
    Settings edit = ResolvedSettings();
    edit.reshade.saturation.strength = 2.0f;
    edit.fps_display.enabled = !edit.fps_display.enabled;
    EnqueueRoutedWrite( edit );
    REQUIRE( OverriddenKeys() == std::set<std::string>{ "fps_display.enabled", "reshade.saturation.strength" } );

    const uint64_t ulBefore = ConfigGeneration();
    REQUIRE( ResetKeyToInherited( "reshade.saturation.strength" ) );
    REQUIRE( ConfigGeneration() > ulBefore );
    REQUIRE( OverriddenKeys() == std::set<std::string>{ "fps_display.enabled" } );
    REQUIRE( ResolvedSettings().reshade.saturation.strength == 1.0f );
    REQUIRE( ResolvedSettings().fps_display.enabled == edit.fps_display.enabled );
    FlushPendingWrites();
    REQUIRE( LoadProfile( "Rust" )->reshade.saturation.strength == 1.0f );
    REQUIRE( ReadText( ProfilePath( "Rust" ) ).find( "saturation" ) == std::string::npos );
    REQUIRE_FALSE( ResetKeyToInherited( "reshade.saturation.strength" ) ); // not overridden any more
    REQUIRE_FALSE( ResetKeyToInherited( "nonsense.key" ) );

    // Survives a fresh process: read from the file, not the mirror.
    ResetSessionRoutingForTests();
    setenv( "RITZ_GS_APPID", "252490", 1 );
    REQUIRE( OverriddenKeys() == std::set<std::string>{ "fps_display.enabled" } );
}

TEST_CASE( "NoteFocusedWindowTitle fills a game profile's display name once, and SessionGameName falls back to the app id", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( "252490" );
    REQUIRE( SaveProfile( Game( "252490", "252490" ), Settings{} ) );
    REQUIRE( SaveProfile( Game( "Other", "570" ), Settings{} ) );

    REQUIRE( SessionGameName() == "252490" );
    NoteFocusedWindowTitle( "Rust" );
    REQUIRE( SessionGameName() == "Rust" );
    FlushPendingWrites();
    REQUIRE( LoadProfileMeta( "252490" )->game_name == "Rust" );
    REQUIRE( LoadProfileMeta( "Other" )->game_name.empty() );

    // Only the first title is stored; later titles (a loading screen, a
    // level name) do not keep rewriting the file.
    NoteFocusedWindowTitle( "Rust - Loading" );
    FlushPendingWrites();
    REQUIRE( LoadProfileMeta( "252490" )->game_name == "Rust" );
}

TEST_CASE( "DebugDumpEffective names the session profile, its parent and the launch option", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( "252490" );
    REQUIRE( SaveProfile( General( "Comp" ), Settings{} ) );
    REQUIRE( SaveProfile( Game( "Rust", "252490", "Comp" ), Settings{} ) );
    REQUIRE( SelectProfile( "Rust" ) );

    std::string sDump = DebugDumpEffective();
    REQUIRE( sDump.find( "\"session_profile\": \"Rust\"" ) != std::string::npos );
    REQUIRE( sDump.find( "\"inherits\": \"Comp\"" ) != std::string::npos );
    REQUIRE( sDump.find( "\"source\": \"selected by this game\"" ) != std::string::npos );
    REQUIRE( sDump.find( "\"launch_option\": null" ) != std::string::npos );

    UseSessionProfile( "Comp" );
    sDump = DebugDumpEffective();
    REQUIRE( sDump.find( "\"session_profile\": \"Comp\"" ) != std::string::npos );
    REQUIRE( sDump.find( "\"launch_option\": \"Comp\"" ) != std::string::npos );
    REQUIRE( sDump.find( "\"source\": \"session override\"" ) != std::string::npos );
}

TEST_CASE( "queued writes to the same path coalesce, last wins", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( nullptr );

    // A burst, like a slider drag. Whatever the worker batches, the file
    // must end up holding the LAST value -- and Flush must not wait out the
    // quiet period.
    for ( int i = 0; i < 25; i++ )
    {
        Settings s{};
        s.gamescope.sharpness = i;
        EnqueueRoutedWrite( s );
    }
    FlushPendingWrites();
    REQUIRE( LoadProfile( SessionProfile() )->gamescope.sharpness == 24 );

    // Two different paths in one burst both land.
    Settings g{};
    g.overlay.display_scale = 1.3f;
    g.gamescope.filter = "FSR";
    EnqueueGlobalWrite( g );
    EnqueueProfileWrite( General( "P" ), g );
    FlushPendingWrites();
    REQUIRE( LoadGlobal().overlay.display_scale == 1.3f );
    REQUIRE( LoadProfile( "P" )->gamescope.filter == "FSR" );
}

TEST_CASE( "system.clipboard_sync and the crosshair ride in a profile like every other per-layer field", "[config]" )
{
    TempConfigHome home;

    Settings s{};
    REQUIRE( s.system.clipboard_sync ); // default on
    s.system.clipboard_sync = false;
    s.crosshair = NonDefaultCrosshair();
    REQUIRE( SaveSections( s ) );
    REQUIRE_FALSE( LoadSections().system.clipboard_sync );
    RequireCrosshairEquals( LoadSections().crosshair, NonDefaultCrosshair() );

    // And through an inheriting game profile.
    REQUIRE( SaveProfile( General( "Comp" ), s ) );
    Settings child = s;
    child.crosshair.hide_mode = "focus";
    REQUIRE( SaveProfile( Game( "Aim", "1", "Comp" ), child ) );
    REQUIRE_FALSE( LoadProfile( "Aim" )->system.clipboard_sync );
    REQUIRE( LoadProfile( "Aim" )->crosshair.hide_mode == "focus" );
    REQUIRE( LoadProfile( "Aim" )->crosshair.line_length == 12 );
}

TEST_CASE( "system.caps_lock round-trips, defaults to normal and ignores unknown values", "[config]" )
{
    TempConfigHome home;

    Settings s{};
    REQUIRE( s.system.caps_lock == "normal" );
    for ( const char *pszValue : { "sync", "disabled", "normal" } )
    {
        s.system.caps_lock = pszValue;
        REQUIRE( SaveSections( s ) );
        REQUIRE( LoadSections().system.caps_lock == pszValue );
    }
    s.system.caps_lock = "nonsense";
    REQUIRE( SaveSections( s ) );
    REQUIRE( LoadSections().system.caps_lock == "normal" );

    // And through an inheriting game profile.
    s.system.caps_lock = "disabled";
    REQUIRE( SaveProfile( General( "Comp" ), s ) );
    REQUIRE( SaveProfile( Game( "Aim", "1", "Comp" ), s ) );
    REQUIRE( LoadProfile( "Aim" )->system.caps_lock == "disabled" );
}

TEST_CASE( "gamescope.nested_width/height/refresh_hz round-trip and default to as-launched", "[config]" )
{
    TempConfigHome home;

    Settings s{};
    REQUIRE( s.gamescope.nested_width == 0 );
    REQUIRE( s.gamescope.nested_height == 0 );
    REQUIRE( s.gamescope.nested_refresh_hz == 0 );

    s.gamescope.nested_width = 1280;
    s.gamescope.nested_height = 720;
    s.gamescope.nested_refresh_hz = 144;
    REQUIRE( SaveSections( s ) );

    Settings loaded = LoadSections();
    REQUIRE( loaded.gamescope.nested_width == 1280 );
    REQUIRE( loaded.gamescope.nested_height == 720 );
    REQUIRE( loaded.gamescope.nested_refresh_hz == 144 );
}

TEST_CASE( "gamescope.force_windows_fullscreen round-trips and defaults to off", "[config]" )
{
    // Requests-2026-09-08 item 3: Quick toggles' "Force maximize nested
    // window" (--force-windows-fullscreen). This is the config-layer half
    // only -- SaveSections()/LoadSections() round-tripping the field, the
    // same shape as the nested_width/height/refresh_hz test above. The
    // CLI-wins-over-config precedence (main.cpp's
    // apply_ritz_config_to_startup_state() seeding
    // g_bForceWindowsFullscreenStartup before either getopt parse runs, an
    // explicit --force-windows-fullscreen still forcing the ctx flag true
    // unconditionally) is enforced by process-startup code ordering in
    // main.cpp/steamcompmgr.cpp, not by anything Settings/ConfigManager
    // know about -- there is no argv or CLI concept at this layer, the same
    // reason -w/-h/-r's own precedence over nested_width/height/refresh_hz
    // has no equivalent case here either.
    TempConfigHome home;

    Settings s{};
    REQUIRE_FALSE( s.gamescope.force_windows_fullscreen );

    s.gamescope.force_windows_fullscreen = true;
    REQUIRE( SaveSections( s ) );

    Settings loaded = LoadSections();
    REQUIRE( loaded.gamescope.force_windows_fullscreen );
}

TEST_CASE( "gamescope.low_latency_wakeup round-trips and defaults to on", "[config]" )
{
    // 2026-10-04: Display > General's "Low-latency wake-up". Additive (schema stays 5):
    // a file written before the key existed must load as ON, the default.
    TempConfigHome home;

    Settings s{};
    REQUIRE( s.gamescope.low_latency_wakeup );

    // Absent key -> true (a schema-5 file from before the setting existed).
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "gamescope": { "tearing_enabled": true }
    })";
    {
        Settings old = LoadSections();
        REQUIRE( old.gamescope.tearing_enabled );
        REQUIRE( old.gamescope.low_latency_wakeup );
    }

    s.gamescope.low_latency_wakeup = false;
    REQUIRE( SaveSections( s ) );
    REQUIRE_FALSE( LoadSections().gamescope.low_latency_wakeup );

    s.gamescope.low_latency_wakeup = true;
    REQUIRE( SaveSections( s ) );
    REQUIRE( LoadSections().gamescope.low_latency_wakeup );
}

TEST_CASE( "gamescope.low_latency_output round-trips and defaults to on", "[config]" )
{
    // 2026-12-22: Display > General's "Low-latency output". Additive: a missing or
    // wrong-typed key loads as ON, the default.
    TempConfigHome home;

    Settings s{};
    REQUIRE( s.gamescope.low_latency_output );

    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    for ( const char *pszBlock : { R"({ "tearing_enabled": true })",
                                   R"({ "tearing_enabled": true, "low_latency_output": "no" })" } )
    {
        std::ofstream( ProfilePath( "T" ) ) << R"({ "schema_version": 5, "name": "T", "kind": "general",
            "gamescope": )" << pszBlock << " }";
        Settings old = LoadSections();
        REQUIRE( old.gamescope.tearing_enabled );
        REQUIRE( old.gamescope.low_latency_output );
    }

    s.gamescope.low_latency_output = false;
    REQUIRE( SaveSections( s ) );
    REQUIRE_FALSE( LoadSections().gamescope.low_latency_output );

    s.gamescope.low_latency_output = true;
    REQUIRE( SaveSections( s ) );
    REQUIRE( LoadSections().gamescope.low_latency_output );
}

TEST_CASE( "Ultra low latency holds features off and changes none of their stored values", "[config]" )
{
    TempConfigHome home;

    // Everything it holds off is on, and both low-latency switches are off.
    Settings s{};
    REQUIRE_FALSE( s.gamescope.ultra_low_latency );
    s.gamescope.low_latency_wakeup = s.gamescope.low_latency_output = false;
    s.gamescope.filter = "FSR";
    s.reshade.vibrancy.enabled = s.fps_display.enabled = s.crosshair.enabled = s.zoom.enabled = true;
    s.framegen.enabled = s.motion_blur.enabled = true;

    // Off: nothing is held off.
    Settings held = s;
    HoldOffForUltra( held );
    CHECK( SettingsToSectionsJson( held ) == SettingsToSectionsJson( s ) );

    // On: what is drawn over the game is off, the two switches are on, the rest stays.
    s.gamescope.ultra_low_latency = true;
    held = s;
    HoldOffForUltra( held );
    CHECK_FALSE( held.reshade.enabled );
    CHECK_FALSE( held.fps_display.enabled );
    CHECK_FALSE( held.crosshair.enabled );
    CHECK_FALSE( held.framegen.enabled );
    CHECK_FALSE( held.motion_blur.enabled );
    CHECK( held.gamescope.low_latency_wakeup );
    CHECK( held.gamescope.low_latency_output );
    CHECK( held.gamescope.filter == "LINEAR" );   // so does NIS; a filter without a pass of its own stays
    CHECK( s.gamescope.filter == "FSR" );
    for ( const auto &[ e, eUltra ] : { std::pair{ GamescopeUpscaleFilter::FSR, GamescopeUpscaleFilter::LINEAR }, { GamescopeUpscaleFilter::NIS, GamescopeUpscaleFilter::LINEAR },
              { GamescopeUpscaleFilter::LINEAR, GamescopeUpscaleFilter::LINEAR }, { GamescopeUpscaleFilter::NEAREST, GamescopeUpscaleFilter::NEAREST }, { GamescopeUpscaleFilter::PIXEL, GamescopeUpscaleFilter::PIXEL } } )
    {
        CHECK( UpscaleFilterInForce( e, true ) == eUltra );
        CHECK( UpscaleFilterInForce( e, false ) == e );
    }
    CHECK( held.zoom.enabled );
    CHECK( held.reshade.vibrancy.enabled );   // only the page's main switch

    // A file without the key, or with a wrong type: off.
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    for ( const char *pszBlock : { R"({ "tearing_enabled": true })", R"({ "tearing_enabled": true, "ultra_low_latency": 1 })" } )
    {
        std::ofstream( ProfilePath( "T" ) ) << R"({ "schema_version": 5, "name": "T", "kind": "general", "gamescope": )" << pszBlock << " }";
        CHECK_FALSE( LoadSections().gamescope.ultra_low_latency );
    }

    // Saved with it on and read again: every value of its own is still there, and only that key differs.
    REQUIRE( SaveSections( s ) );
    Settings back = LoadSections();
    CHECK( back.gamescope.ultra_low_latency );
    back.gamescope.ultra_low_latency = s.gamescope.ultra_low_latency = false;
    CHECK( SettingsToSectionsJson( back ) == SettingsToSectionsJson( s ) );
}

// ---- requests-2026-09-06 item 1: select loads, and edits land in the selection ----

TEST_CASE( "select B then a routed write: B's file changes and A's does not; ResolvedSettings follows the selection", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( "730" );

    Settings a{};
    a.gamescope.sharpness = 2;
    a.crosshair.line_length = 12;
    Settings b{};
    b.gamescope.sharpness = 8;
    b.crosshair.line_length = 30;
    REQUIRE( SaveProfile( General( "A" ), a ) );
    REQUIRE( SaveProfile( General( "B" ), b ) );
    REQUIRE( SelectProfile( "A" ) );
    REQUIRE( ResolvedSettings().gamescope.sharpness == 2 );
    REQUIRE( ResolvedSettings().crosshair.line_length == 12 );

    // Select B: the resolved values are B's at once, before any write.
    REQUIRE( SelectProfile( "B" ) );
    REQUIRE( SessionProfile() == "B" );
    REQUIRE( ResolvedSettings().gamescope.sharpness == 8 );
    REQUIRE( ResolvedSettings().crosshair.line_length == 30 );

    // A panel reloads (as every EnsureConfigLoaded() does on the bump) and
    // edits one value: B's file changes, A's does not.
    const std::string sABefore = ReadText( ProfilePath( "A" ) );
    static Settings panel; // a panel's file-static copy, the caller identity
    panel = ResolvedSettings();
    panel.crosshair.line_length = 40;
    EnqueueRoutedWrite( panel );
    FlushPendingWrites();
    REQUIRE( ReadText( ProfilePath( "A" ) ) == sABefore );
    REQUIRE( ReadText( ProfilePath( "B" ) ).find( "\"line_length\": 40" ) != std::string::npos );
    REQUIRE( LoadProfile( "B" )->gamescope.sharpness == 8 );
    REQUIRE( LoadProfile( "A" )->crosshair.line_length == 12 );

    // Back to A: A's values, with B's edit kept in B.
    REQUIRE( SelectProfile( "A" ) );
    REQUIRE( ResolvedSettings().gamescope.sharpness == 2 );
    REQUIRE( ResolvedSettings().crosshair.line_length == 12 );
    REQUIRE( LoadProfile( "B" )->crosshair.line_length == 40 );
}

TEST_CASE( "a routed write from one panel never undoes another panel's edit (per-section merge)", "[config]" )
{
    // The 2026-09-06 root cause: every panel writes its WHOLE Settings, and
    // its copy of the other sections is only as fresh as its last generation
    // reload. Measured headless: the Display area set sharpness, the
    // Crosshair area then changed a gap, and the crosshair write put
    // sharpness back. The funnel now merges per section.
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( "730" );

    Settings base{};
    base.gamescope.sharpness = 5;
    base.crosshair.line_gap = 3;
    REQUIRE( SaveProfile( General( "A" ), base ) );
    REQUIRE( SelectProfile( "A" ) );

    // Two panels load at the same generation -- two file-static copies.
    static Settings display;
    static Settings crosshair;
    display = ResolvedSettings();
    crosshair = ResolvedSettings();

    // Display edits sharpness; the crosshair panel's copy still says 5.
    display.gamescope.sharpness = 10;
    EnqueueRoutedWrite( display );
    REQUIRE( ResolvedSettings().gamescope.sharpness == 10 );

    // Crosshair edits its own section and writes its (stale) whole struct.
    crosshair.crosshair.line_gap = 4;
    EnqueueRoutedWrite( crosshair );
    FlushPendingWrites();
    REQUIRE( ResolvedSettings().gamescope.sharpness == 10 );  // kept
    REQUIRE( ResolvedSettings().crosshair.line_gap == 4 );    // taken
    REQUIRE( LoadProfile( "A" )->gamescope.sharpness == 10 );
    REQUIRE( LoadProfile( "A" )->crosshair.line_gap == 4 );

    // Display's next edit (its copy of crosshair is stale too) keeps the gap.
    display.gamescope.sharpness = 12;
    EnqueueRoutedWrite( display );
    FlushPendingWrites();
    REQUIRE( LoadProfile( "A" )->gamescope.sharpness == 12 );
    REQUIRE( LoadProfile( "A" )->crosshair.line_gap == 4 );

    // Reverting to a value a panel loaded with is still that panel's edit.
    display.gamescope.sharpness = 5;
    EnqueueRoutedWrite( display );
    FlushPendingWrites();
    REQUIRE( LoadProfile( "A" )->gamescope.sharpness == 5 );
    REQUIRE( LoadProfile( "A" )->crosshair.line_gap == 4 );

    // A panel that loaded BETWEEN two edits of another panel, writing for
    // the first time, does not resurrect the older value either.
    static Settings hud;
    display.gamescope.sharpness = 7;
    EnqueueRoutedWrite( display );
    hud = ResolvedSettings();          // sees 7
    display.gamescope.sharpness = 9;
    EnqueueRoutedWrite( display );
    hud.fps_display.font_size = 30.0f;
    EnqueueRoutedWrite( hud );
    FlushPendingWrites();
    REQUIRE( LoadProfile( "A" )->gamescope.sharpness == 9 );
    REQUIRE( LoadProfile( "A" )->fps_display.font_size == 30.0f );

    // And the same through an inheriting game profile: the diff is taken
    // from the merged result, so only the two edited keys are stored.
    REQUIRE( SaveProfile( Game( "CS2", "730", "A" ), *LoadProfile( "A" ) ) );
    REQUIRE( SelectProfile( "CS2" ) );
    display = ResolvedSettings();
    crosshair = ResolvedSettings();
    display.gamescope.sharpness = 11;
    EnqueueRoutedWrite( display );
    crosshair.crosshair.line_gap = 6;
    EnqueueRoutedWrite( crosshair );
    FlushPendingWrites();
    const std::string sCs2 = ReadText( ProfilePath( "CS2" ) );
    REQUIRE( sCs2.find( "\"sharpness\": 11" ) != std::string::npos );
    REQUIRE( sCs2.find( "\"line_gap\": 6" ) != std::string::npos );
    REQUIRE( sCs2.find( "\"line_length\"" ) == std::string::npos );
    REQUIRE( LoadProfile( "CS2" )->gamescope.sharpness == 11 );
    REQUIRE( LoadProfile( "CS2" )->crosshair.line_gap == 6 );
    REQUIRE( LoadProfile( "A" )->gamescope.sharpness == 9 );
}

// 2026-12-15: Input (s_Settings) and Display (s_CachedSettings) both write the
// `gamescope` section from their own long-lived copy. "Only in fullscreen" set
// in Input was put back to off by the next Display edit (a per-section merge
// takes the whole stale section once it differs from its base).
TEST_CASE( "two panels sharing one section never undo each other's edits (per-leaf merge)", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( nullptr );

    static Settings input;
    static Settings display;
    input = ResolvedSettings();
    display = ResolvedSettings();

    // Input: the switch on. Display (stale for it): VRR and a limit.
    input.gamescope.force_grab_fullscreen_only = true;
    EnqueueRoutedWrite( input );
    FlushPendingWrites();
    REQUIRE( LoadProfile( SessionProfile() )->gamescope.force_grab_fullscreen_only );

    display.gamescope.sharpness = 11;
    display.gamescope.fps_limit = 75;
    EnqueueRoutedWrite( display );
    FlushPendingWrites();
    REQUIRE( LoadProfile( SessionProfile() )->gamescope.force_grab_fullscreen_only );
    REQUIRE( LoadProfile( SessionProfile() )->gamescope.sharpness == 11 );
    REQUIRE( ResolvedSettings().gamescope.force_grab_fullscreen_only );
    REQUIRE( ResolvedSettings().gamescope.fps_limit == 75 );

    // The reverse: an Input edit (its copy has the old sharpness) keeps Display's.
    input.gamescope.force_grab_cursor = true;
    EnqueueRoutedWrite( input );
    FlushPendingWrites();
    REQUIRE( LoadProfile( SessionProfile() )->gamescope.force_grab_cursor );
    REQUIRE( LoadProfile( SessionProfile() )->gamescope.sharpness == 11 );
    REQUIRE( ResolvedSettings().gamescope.fps_limit == 75 );

    // Deliberate reverts are still edits.
    input.gamescope.force_grab_fullscreen_only = false;
    EnqueueRoutedWrite( input );
    display.gamescope.sharpness = 5;
    EnqueueRoutedWrite( display );
    FlushPendingWrites();
    REQUIRE_FALSE( LoadProfile( SessionProfile() )->gamescope.force_grab_fullscreen_only );
    REQUIRE( LoadProfile( SessionProfile() )->gamescope.sharpness == 5 );
    REQUIRE( LoadProfile( SessionProfile() )->gamescope.force_grab_cursor );
}

TEST_CASE( "two panels sharing the audio section never undo each other's edits", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( nullptr );

    static Settings mixer;
    static Settings effects;
    mixer = ResolvedSettings();
    effects = ResolvedSettings();
    mixer.audio.capture = !mixer.audio.capture;
    EnqueueRoutedWrite( mixer );
    effects.audio.dynamics.ratio = 5.0f;
    EnqueueRoutedWrite( effects );
    FlushPendingWrites();
    REQUIRE( LoadProfile( SessionProfile() )->audio.capture == mixer.audio.capture );
    REQUIRE( LoadProfile( SessionProfile() )->audio.dynamics.ratio == 5.0f );
}

TEST_CASE( "a first edit is kept even when its new value was handed out earlier in the generation", "[config]" )
{
    for ( bool bInherit : { false, true } )
    {
        CAPTURE( bInherit );
        TempConfigHome home;
        ScopedSessionAppId scopedAppId( "730" );
        Settings comp{};
        REQUIRE( SaveProfile( General( "Comp" ), comp ) );
        if ( bInherit )
            REQUIRE( SaveProfile( Game( "CS2", "730", "Comp" ), comp ) );
        REQUIRE( SelectProfile( bInherit ? "CS2" : "Comp" ) );

        static Settings a;
        static Settings b;
        static Settings stale;
        stale = ResolvedSettings(); // loaded with the switch off
        a = ResolvedSettings();
        a.gamescope.force_grab_fullscreen_only = true;
        EnqueueRoutedWrite( a );
        b = ResolvedSettings();     // loaded after: the switch is on, and a hands-out of "on" exists
        REQUIRE( b.gamescope.force_grab_fullscreen_only );

        // b has no base yet; its value (off) was handed out in this generation.
        b.gamescope.force_grab_fullscreen_only = false;
        EnqueueRoutedWrite( b );
        FlushPendingWrites();
        REQUIRE_FALSE( LoadProfile( SessionProfile() )->gamescope.force_grab_fullscreen_only );
        REQUIRE_FALSE( ResolvedSettings().gamescope.force_grab_fullscreen_only );

        // And a stale copy (also off, nothing edited in the section) still cannot win.
        b.gamescope.force_grab_fullscreen_only = true;
        EnqueueRoutedWrite( b );
        stale.crosshair.line_gap = 9;
        EnqueueRoutedWrite( stale );
        FlushPendingWrites();
        REQUIRE( ResolvedSettings().gamescope.force_grab_fullscreen_only );
        REQUIRE( ResolvedSettings().crosshair.line_gap == 9 );

        if ( bInherit )
        {
            // Only what differs from the parent is stored.
            const std::string sFile = ReadText( ProfilePath( "CS2" ) );
            REQUIRE( sFile.find( "force_grab_fullscreen_only" ) != std::string::npos );
            REQUIRE( sFile.find( "\"line_gap\": 9" ) != std::string::npos );
            REQUIRE( sFile.find( "\"sharpness\"" ) == std::string::npos );
            REQUIRE( sFile.find( "\"filter\"" ) == std::string::npos );
        }
    }
}

TEST_CASE( "a panel's loaded copy keeps its reference however many states are handed out after it", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( nullptr );

    static Settings b;
    static Settings a;
    b = ResolvedSettings(); // loads early, writes late
    a = ResolvedSettings();
    for ( int i = 1; i <= 150; i++ ) // well over the snapshot cap, each a distinct state
    {
        a.gamescope.sharpness = i % 20 + 1;
        a.gamescope.fps_limit = i;
        EnqueueRoutedWrite( a );
        ( void )ResolvedSettings();
    }
    b.crosshair.line_gap = 9; // B's first edit, in another section
    b.gamescope.force_grab_cursor = true; // and in the shared one
    EnqueueRoutedWrite( b );
    FlushPendingWrites();
    const Settings got = *LoadProfile( SessionProfile() );
    REQUIRE( got.gamescope.fps_limit == 150 );
    REQUIRE( got.gamescope.sharpness == 150 % 20 + 1 );
    REQUIRE( got.gamescope.force_grab_cursor );
    REQUIRE( got.crosshair.line_gap == 9 );
}

TEST_CASE( "after Input then Display edits the export carries the switch and an import applies it", "[config]" )
{
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( nullptr );
    namespace pe = gamescope::config::profile_export;
    Settings base{};
    REQUIRE( SaveProfile( General( "Src" ), base ) );
    REQUIRE( SaveProfile( General( "Dst" ), base ) );
    REQUIRE( SelectProfile( "Src" ) );

    static Settings input;
    static Settings display;
    input = ResolvedSettings();
    display = ResolvedSettings();
    input.gamescope.force_grab_fullscreen_only = true;
    EnqueueRoutedWrite( input );
    display.gamescope.sharpness = 12;
    EnqueueRoutedWrite( display );
    FlushPendingWrites();

    pe::GroupSet all;
    for ( const pe::ExportGroup &g : pe::Groups() )
        all.insert( g.id );
    pe::ExportResult ex = pe::ExportSettings( "Src", all, true );
    REQUIRE( ex.ok );
    pe::ParsedExport parsed = pe::ParseExport( ex.text );
    REQUIRE( parsed.valid );
    REQUIRE( pe::ApplyImport( parsed, "Dst", false, all ).success );
    REQUIRE( LoadProfile( "Dst" )->gamescope.force_grab_fullscreen_only );
    REQUIRE( LoadProfile( "Dst" )->gamescope.sharpness == 12 );
}

TEST_CASE( "a routed write from a caller that never resolved settings first clobbers sections it never "
           "touched -- the documented ceiling, and why loading first (Cfg()) avoids it", "[config]" )
{
    // 2026-09-06, PanelDisplay's Upscaling/Frame-limiter/Resolution setters:
    // each used to write straight into its own file-static Settings without
    // ever calling EnsureConfigLoaded()/ResolvedSettings() first, reachable
    // as the very first edit of a session (before any other area of that
    // panel had drawn). The struct default-constructs every OTHER section,
    // and the funnel (EnqueueRoutedWrite, see s_CallerBase/s_HandedOut
    // above) cannot tell "never loaded" from "deliberately reset to this" --
    // measured live as crosshair defaults and `filter: LINEAR` landing in a
    // game profile from a single sharpness edit. PanelDisplay's fix is to
    // always call Cfg() (EnsureConfigLoaded() -> ResolvedSettings()) before
    // mutating; this pins the failure mode that made that necessary and
    // confirms the fix's shape (resolve, then mutate one field, then write)
    // closes it. See superdoc/features/profiles.md's routed-write-merge
    // ceiling paragraph.
    TempConfigHome home;
    ScopedSessionAppId scopedAppId( "730" );

    Settings general{};
    general.gamescope.filter = "FSR";
    general.gamescope.sharpness = 4;
    general.crosshair.line_length = 30;
    REQUIRE( SaveProfile( General( "A" ), general ) );
    REQUIRE( SelectProfile( "A" ) );
    REQUIRE( CreateProfile( Game( "CS2", "730", "A" ) ) ); // from ResolvedSettings() == A's values: an empty diff
    REQUIRE( SelectProfile( "CS2" ) );
    REQUIRE( LoadProfile( "CS2" )->crosshair.line_length == 30 );  // inherited from A to start

    // THE CEILING: a caller struct that is default-constructed and never
    // passed through ResolvedSettings() -- exactly a setter that skips
    // EnsureConfigLoaded(). Only sharpness is a deliberate edit; every other
    // field is a struct default the caller never read.
    Settings neverLoaded{};
    neverLoaded.gamescope.sharpness = 10;
    EnqueueRoutedWrite( neverLoaded );
    FlushPendingWrites();
    REQUIRE( LoadProfile( "CS2" )->gamescope.sharpness == 10 );      // the deliberate edit
    REQUIRE( LoadProfile( "CS2" )->crosshair.line_length == 6 );     // clobbered: struct default, was 30
    REQUIRE( LoadProfile( "CS2" )->gamescope.filter == "LINEAR" );   // clobbered: struct default, was FSR

    // Start CS2 over as a clean diff-free child for the fixed half below.
    REQUIRE( DeleteProfile( "CS2" ) );
    REQUIRE( SelectProfile( "A" ) ); // the deleted game profile no longer is the game's selection; Default would win now
    REQUIRE( CreateProfile( Game( "CS2", "730", "A" ) ) );
    REQUIRE( SelectProfile( "CS2" ) );

    // THE FIX'S SHAPE: a caller that resolves settings FIRST -- exactly what
    // PanelDisplay's Cfg()/EnsureConfigLoaded() now guarantees before any
    // setter mutates -- edits one field and touches nothing else.
    Settings loadedFirst = ResolvedSettings();
    loadedFirst.gamescope.sharpness = 10;
    EnqueueRoutedWrite( loadedFirst );
    FlushPendingWrites();
    REQUIRE( LoadProfile( "CS2" )->gamescope.sharpness == 10 );
    REQUIRE( LoadProfile( "CS2" )->crosshair.line_length == 30 );  // untouched, still inherited from A
    REQUIRE( LoadProfile( "CS2" )->gamescope.filter == "FSR" );    // untouched, still inherited from A
}

TEST_CASE( "the live-apply hook fires synchronously on a generation bump, which is why a setter must "
           "write config before it applies live", "[config]" )
{
    // 2026-09-06, the ordering hazard behind pointer-regression.sh's
    // `unlocked-resync` failure (bisected to a6c413d). PanelDisplay's
    // EnsureConfigLoaded() reloads AND re-pushes the resolved settings into
    // the live globals on every generation change, and the live-apply hook
    // below does the same on the bump itself. Both are synchronous, so a
    // setter that assigned its live global and only THEN called Cfg() had
    // that assignment overwritten by the still-PRE-edit snapshot one line
    // later: saved and displayed correctly, no live effect until the same
    // edit was made twice. PanelDisplay's ApplyEdit() now forces
    // config-then-live at every call site.
    //
    // The panel itself is not linkable here (steamcompmgr globals, X11, the
    // backend), so what this pins is the ConfigManager-side contract the
    // rule rests on -- a bump applies the RESOLVED settings, synchronously,
    // over whatever the live state currently holds -- plus the consequence
    // for each of the two orders, modelled with a stand-in live variable.
    TempConfigHome home;

    Settings base{};
    base.gamescope.scaler = "AUTO";
    REQUIRE( SaveProfile( General( "A" ), base ) );
    REQUIRE( SelectProfile( "A" ) );

    // Stands in for g_wantedUpscaleScaler + PushCachedSettingsToLiveState().
    static std::string sLive;
    static int nApplies;
    sLive = ResolvedSettings().gamescope.scaler;
    nApplies = 0;
    SetLiveApplyHook( []( const Settings &s ) { sLive = s.gamescope.scaler; nApplies++; } );

    // The contract: synchronous, and with the freshly resolved values.
    Settings edited = ResolvedSettings();
    edited.gamescope.scaler = "FIT";
    REQUIRE( SaveProfile( General( "A" ), edited ) );
    const int nBefore = nApplies;
    BumpConfigGeneration();
    REQUIRE( nApplies == nBefore + 1 );      // fired, and before this line ran
    REQUIRE( sLive == "FIT" );

    // WRONG ORDER: live first, then the config read that follows a bump.
    // The pre-edit snapshot wins and the live assignment is lost.
    REQUIRE( SelectProfile( "A" ) );          // bump; live == "FIT"
    sLive = "STRETCH";                        // the setter's live assignment
    BumpConfigGeneration();                   // stands in for the reload+re-push Cfg() does
    REQUIRE( sLive == "FIT" );                // clobbered -- the regression

    // RIGHT ORDER: config first, live second. The reload happens under the
    // config write, so the live assignment is the last word.
    Settings cfg = ResolvedSettings();
    cfg.gamescope.scaler = "STRETCH";
    EnqueueRoutedWrite( cfg );
    BumpConfigGeneration();                   // any reload/re-push lands here...
    sLive = "STRETCH";                        // ...and the live apply comes after it
    REQUIRE( sLive == "STRETCH" );

    SetLiveApplyHook( nullptr );
}

// Motion search reach (2026-11-19). Four additive keys under "framegen": defaults are the library's,
// an absent key loads the default, the values clamp on load to the library's full ranges.
TEST_CASE( "framegen: motion search reach keys default, round-trip and clamp on load", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );

    REQUIRE( Settings{}.framegen.search_radius == 2 );
    REQUIRE( Settings{}.framegen.search_radius_top == 6 );
    REQUIRE( Settings{}.framegen.pyramid_min_side == 48 );
    REQUIRE( Settings{}.framegen.search_penalty == 0.5f );

    // Absent keys load the defaults.
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "quality": "performance" }
    })";
    Settings l = LoadSections();
    REQUIRE( l.framegen.search_radius == 2 );
    REQUIRE( l.framegen.search_radius_top == 6 );
    REQUIRE( l.framegen.pyramid_min_side == 48 );
    REQUIRE( l.framegen.search_penalty == 0.5f );

    // Round trip of non-default values (penalty above the overlay's 4: the JSON may hold the full range).
    Settings s{};
    s.framegen.search_radius = 12;
    s.framegen.search_radius_top = 9;
    s.framegen.pyramid_min_side = 16;
    s.framegen.search_penalty = 1.25f;
    REQUIRE( SaveSections( s ) );
    l = LoadSections();
    REQUIRE( l.framegen.search_radius == 12 );
    REQUIRE( l.framegen.search_radius_top == 9 );
    REQUIRE( l.framegen.pyramid_min_side == 16 );
    REQUIRE_THAT( l.framegen.search_penalty, Catch::Matchers::WithinAbs( 1.25, 1e-6 ) );
    s.framegen.search_penalty = 200.0f;
    REQUIRE( SaveSections( s ) );
    REQUIRE_THAT( LoadSections().framegen.search_penalty, Catch::Matchers::WithinAbs( 200.0, 1e-6 ) );

    // Clamp on load, low side and high side.
    s.framegen.search_radius = 0;
    s.framegen.search_radius_top = 13;
    s.framegen.pyramid_min_side = 8;
    s.framegen.search_penalty = -1.0f;
    REQUIRE( SaveSections( s ) );
    l = LoadSections();
    REQUIRE( l.framegen.search_radius == 1 );
    REQUIRE( l.framegen.search_radius_top == 12 );
    REQUIRE( l.framegen.pyramid_min_side == 16 );
    REQUIRE( l.framegen.search_penalty == 0.0f );
    s.framegen.pyramid_min_side = 1000;
    s.framegen.search_penalty = 300.0f;
    REQUIRE( SaveSections( s ) );
    l = LoadSections();
    REQUIRE( l.framegen.pyramid_min_side == 256 );
    REQUIRE( l.framegen.search_penalty == 255.0f );

}

// A reach value of the wrong type keeps the default.
TEST_CASE( "framegen: motion search reach keys of the wrong type keep the default", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "search_radius": "wide", "search_penalty": null, "pyramid_min_side": 64 }
    })";
    const Settings l = LoadSections();
    REQUIRE( l.framegen.search_radius == 2 );
    REQUIRE( l.framegen.search_penalty == 0.5f );
    REQUIRE( l.framegen.pyramid_min_side == 64 );

    REQUIRE( IsSettingsKey( "framegen.search_radius" ) );
    REQUIRE( IsSettingsKey( "framegen.search_radius_top" ) );
    REQUIRE( IsSettingsKey( "framegen.pyramid_min_side" ) );
    REQUIRE( IsSettingsKey( "framegen.search_penalty" ) );
}

// Motion version 3 (2026-11-19): "v3" is a fourth motion_version (framegen and motion_blur) plus four additive float
// keys under "framegen": the library's defaults when absent, a round trip, a clamp to its ranges on load.
TEST_CASE( "framegen: motion_version v3 and the four V3 keys default, round-trip and clamp on load", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );

    REQUIRE( Settings{}.framegen.v3_smear == 0.35f );
    REQUIRE( Settings{}.framegen.v3_occl_soft == 1.0f );
    REQUIRE( Settings{}.framegen.v3_unsure == 1.0f );
    REQUIRE( Settings{}.framegen.v3_scene_cut == 0.0f );
    REQUIRE( !Settings{}.framegen.v3_colour_window );
    REQUIRE( !Settings{}.framegen.v3_detail_split );

    // Absent keys load the defaults.
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "quality": "performance" }
    })";
    Settings l = LoadSections();
    REQUIRE( l.framegen.v3_smear == 0.35f );
    REQUIRE( l.framegen.v3_occl_soft == 1.0f );
    REQUIRE( l.framegen.v3_unsure == 1.0f );
    REQUIRE( l.framegen.v3_scene_cut == 0.0f );
    REQUIRE( !l.framegen.v3_colour_window );
    REQUIRE( !l.framegen.v3_detail_split );

    // Round trip: "v3" in both sections, and non-default values.
    Settings s{};
    s.framegen.motion_version = "v3";
    s.motion_blur.motion_version = "v3";
    s.framegen.v3_smear = 0.8f;
    s.framegen.v3_occl_soft = 2.55f;
    s.framegen.v3_unsure = 0.25f;
    s.framegen.v3_scene_cut = 1.25f;
    s.framegen.v3_colour_window = true;
    s.framegen.v3_detail_split = true;
    REQUIRE( SaveSections( s ) );
    l = LoadSections();
    REQUIRE( l.framegen.v3_colour_window );
    REQUIRE( l.framegen.v3_detail_split );
    s.framegen.v3_detail_split = false;   // each switch independent of the other
    REQUIRE( SaveSections( s ) );
    l = LoadSections();
    REQUIRE( l.framegen.v3_colour_window );
    REQUIRE( !l.framegen.v3_detail_split );
    s.framegen.v3_detail_split = true;
    s.framegen.v3_colour_window = false;
    REQUIRE( SaveSections( s ) );
    l = LoadSections();
    REQUIRE( !l.framegen.v3_colour_window );
    REQUIRE( l.framegen.v3_detail_split );
    s.framegen.v3_detail_split = false;
    REQUIRE( SaveSections( s ) );
    l = LoadSections();
    REQUIRE( !l.framegen.v3_colour_window );
    REQUIRE( !l.framegen.v3_detail_split );
    REQUIRE( l.framegen.motion_version == "v3" );
    REQUIRE( l.motion_blur.motion_version == "v3" );
    REQUIRE_THAT( l.framegen.v3_smear, Catch::Matchers::WithinAbs( 0.8, 1e-6 ) );
    REQUIRE_THAT( l.framegen.v3_occl_soft, Catch::Matchers::WithinAbs( 2.55, 1e-6 ) );
    REQUIRE_THAT( l.framegen.v3_unsure, Catch::Matchers::WithinAbs( 0.25, 1e-6 ) );
    REQUIRE( l.framegen.v3_scene_cut == 1.25f );

    // Clamp on load, low side and high side.
    s.framegen.v3_smear = -1.0f;
    s.framegen.v3_occl_soft = 0.0f;
    s.framegen.v3_unsure = 0.1f;
    s.framegen.v3_scene_cut = -3.0f;
    REQUIRE( SaveSections( s ) );
    l = LoadSections();
    REQUIRE( l.framegen.v3_smear == 0.0f );
    REQUIRE( l.framegen.v3_occl_soft == 0.25f );
    REQUIRE( l.framegen.v3_unsure == 0.25f );
    REQUIRE( l.framegen.v3_scene_cut == 0.0f );
    s.framegen.v3_smear = 7.0f;
    s.framegen.v3_occl_soft = 9.0f;
    s.framegen.v3_unsure = 100.0f;
    s.framegen.v3_scene_cut = 5.0f;
    REQUIRE( SaveSections( s ) );
    l = LoadSections();
    REQUIRE( l.framegen.v3_smear == 1.0f );
    REQUIRE( l.framegen.v3_occl_soft == 4.0f );
    REQUIRE( l.framegen.v3_unsure == 4.0f );
    REQUIRE( l.framegen.v3_scene_cut == 4.0f );

    REQUIRE( IsSettingsKey( "framegen.v3_smear" ) );
    REQUIRE( IsSettingsKey( "framegen.v3_occl_soft" ) );
    REQUIRE( IsSettingsKey( "framegen.v3_unsure" ) );
    REQUIRE( IsSettingsKey( "framegen.v3_scene_cut" ) );
    REQUIRE( IsSettingsKey( "framegen.v3_colour_window" ) );
    REQUIRE( IsSettingsKey( "framegen.v3_detail_split" ) );
}

// v3_scene_cut: the default became 0 (Never) on 2026-11-19; a stored 0.45 (the old default) loads as 0, other values stay.
// Each file gets a fresh TempConfigHome: LoadSections() carries values forward.
static float LoadSceneCut( const char *pszJsonValue )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    std::ofstream( ProfilePath( "T" ) ) << "{ \"schema_version\": 5, \"name\": \"T\", \"kind\": \"general\","
        " \"framegen\": { \"v3_scene_cut\": " << pszJsonValue << " } }";
    return LoadSections().framegen.v3_scene_cut;
}

TEST_CASE( "framegen: a stored v3_scene_cut of 0.45 loads as 0, other values stay", "[config]" )
{
    REQUIRE( LoadSceneCut( "0.45" ) == 0.0f );
    REQUIRE( LoadSceneCut( "0.45000000000000001" ) == 0.0f );
    REQUIRE( LoadSceneCut( "0.40" ) == 0.40f );
    REQUIRE( LoadSceneCut( "0.50" ) == 0.50f );
    REQUIRE( LoadSceneCut( "0" ) == 0.0f );
    REQUIRE( LoadSceneCut( "1.25" ) == 1.25f );
}

// A V3 value of the wrong type keeps the default (fresh TempConfigHome: LoadSections() carries values forward).
TEST_CASE( "framegen: V3 keys of the wrong type keep the default", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "v3_smear": "lots", "v3_occl_soft": null, "v3_unsure": true, "v3_scene_cut": 1.5 }
    })";
    const Settings l = LoadSections();
    REQUIRE( l.framegen.v3_smear == 0.35f );
    REQUIRE( l.framegen.v3_occl_soft == 1.0f );
    REQUIRE( l.framegen.v3_unsure == 1.0f );
    REQUIRE( l.framegen.v3_scene_cut == 1.5f );
}

// The Motion guard (2026-11-20): "off" | "guard" | "v2_motion", string enum. Each "file X loads as Y" check has its own
// TEST_CASE with a fresh TempConfigHome (LoadSections() carries values forward).
TEST_CASE( "framegen: the V3 guard defaults to off and round-trips its three values", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    REQUIRE( Settings{}.framegen.v3_guard == "off" );
    for ( const char *psz : { "guard", "v2_motion", "off" } )
    {
        Settings s{};
        s.framegen.v3_guard = psz;
        REQUIRE( SaveSections( s ) );
        const Settings l = LoadSections();
        REQUIRE( l.framegen.v3_guard == psz );
    }
}

TEST_CASE( "framegen: an absent V3 guard key loads off", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "quality": "performance" }
    })";
    REQUIRE( LoadSections().framegen.v3_guard == "off" );
}

TEST_CASE( "framegen: an unknown V3 guard string loads off", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "v3_guard": "strong" }
    })";
    REQUIRE( LoadSections().framegen.v3_guard == "off" );
}

TEST_CASE( "framegen: a wrong-typed V3 guard loads off", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "v3_guard": 2 }
    })";
    REQUIRE( LoadSections().framegen.v3_guard == "off" );
}

// The guard is no Expert row (2026-11-23): its STORED value acts with Expert settings off and on. A stored "off" (every save
// since 2026-11-20 wrote one) stays off; a stored "guard" / "v2_motion" is neither reset nor changed by FrameGenEffective().
TEST_CASE( "framegen: the stored V3 guard acts with expert settings off", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "motion_version": "v3", "v3_guard": "off" }
    })";
    FrameGenSettings f = LoadSections().framegen;
    REQUIRE( f.v3_guard == "off" );
    REQUIRE( !f.expert );
    REQUIRE( FrameGenEffective( f ).v3_guard == "off" );
    for ( const char *psz : { "guard", "v2_motion", "off" } )
    {
        f.v3_guard = psz;
        f.expert = false;
        REQUIRE( FrameGenEffective( f ).v3_guard == psz );
        f.expert = true;
        REQUIRE( FrameGenEffective( f ).v3_guard == psz );
    }
}

TEST_CASE( "framegen: the V3 guard is a settings key", "[config]" )
{
    REQUIRE( IsSettingsKey( "framegen.v3_guard" ) );
}

// The two V3 switches of the wrong type keep the default (fresh TempConfigHome: LoadSections() carries values forward).
TEST_CASE( "framegen: V3 switches of the wrong type keep the default", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "v3_colour_window": "yes", "v3_detail_split": 1 }
    })";
    const Settings l = LoadSections();
    REQUIRE( !l.framegen.v3_colour_window );
    REQUIRE( !l.framegen.v3_detail_split );
}

// Expert settings (2026-11-20): `framegen.expert` is the switch over the 13 tuning values. Each "file X loads as Y" check has
// its own TEST_CASE with a fresh TempConfigHome (LoadSections() carries values forward).
namespace
{
    // Writes a general profile whose framegen object is `sFrameGen` and loads it. The caller owns the TempConfigHome.
    FrameGenSettings LoadFrameGenFrom( const std::string &sFrameGen )
    {
        std::filesystem::create_directories( ConfigRoot() + "/profiles" );
        std::ofstream( ProfilePath( "T" ) )
            << R"({ "schema_version": 5, "name": "T", "kind": "general", "framegen": )" << sFrameGen << " }";
        return LoadSections().framegen;
    }
}

TEST_CASE( "framegen: expert defaults to false and round-trips both ways", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    REQUIRE( !Settings{}.framegen.expert );
    for ( const bool b : { true, false } )
    {
        Settings s{};
        s.framegen.expert = b;
        s.framegen.v3_smear = 0.6f;   // changed, so the load rule cannot be what makes it true
        REQUIRE( SaveSections( s ) );
        const Settings l = LoadSections();
        REQUIRE( l.framegen.expert == b );
        REQUIRE( l.framegen.v3_smear == 0.6f );
    }
    REQUIRE( IsSettingsKey( "framegen.expert" ) );
}

// Debug options (2026-11-23): `framegen.debug` is the master switch over the two test views.
TEST_CASE( "framegen: debug options default to false and round-trip", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    const FrameGenSettings d;
    REQUIRE( ( !d.debug && !d.debug_only_generated && !d.debug_stats ) );
    for ( const bool b : { true, false } )
    {
        Settings s{};
        s.framegen.debug = b;
        s.framegen.debug_only_generated = b;
        s.framegen.debug_stats = !b;
        REQUIRE( SaveSections( s ) );
        const Settings l = LoadSections();
        REQUIRE( l.framegen.debug == b );
        REQUIRE( l.framegen.debug_only_generated == b );
        REQUIRE( l.framegen.debug_stats == !b );
    }
    REQUIRE( IsSettingsKey( "framegen.debug" ) );
    REQUIRE( IsSettingsKey( "framegen.debug_only_generated" ) );
    REQUIRE( IsSettingsKey( "framegen.debug_stats" ) );
}

// "Extra pictures (Legacy)" (2026-12-27): off for everybody, a profile from before included.
TEST_CASE( "framegen: extra_pictures is off by default and without its key, round-trips and is inherited", "[config]" )
{
    TempConfigHome home;
    REQUIRE_FALSE( FrameGenSettings{}.extra_pictures );
    REQUIRE_FALSE( LoadFrameGenFrom( R"({ "enabled": true, "pause_at_refresh": false, "priority": "low_latency" })" ).extra_pictures );
    REQUIRE_FALSE( LoadFrameGenFrom( R"({ "extra_pictures": "yes" })" ).extra_pictures );
    REQUIRE( LoadFrameGenFrom( R"({ "extra_pictures": true })" ).extra_pictures );
    REQUIRE( IsSettingsKey( "framegen.extra_pictures" ) );
    for ( const bool b : { true, false } )
    {
        Settings s{};
        s.framegen.extra_pictures = b;
        REQUIRE( SaveSections( s ) );
        REQUIRE( LoadSections().framegen.extra_pictures == b );
        REQUIRE( FrameGenEffective( s.framegen ).extra_pictures == b );   // Expert settings and Debug options leave it alone
    }

    // A game profile follows its parent until it has its own, and again once that is the parent's.
    Settings parent{};
    parent.framegen.extra_pictures = true;
    REQUIRE( SaveProfile( General( "Comp" ), parent ) );
    REQUIRE( SaveProfile( Game( "Rust", "252490", "Comp" ), parent ) );
    REQUIRE( ReadText( ProfilePath( "Rust" ) ).find( "extra_pictures" ) == std::string::npos );
    REQUIRE( LoadProfile( "Rust" )->framegen.extra_pictures );
    REQUIRE( SaveProfile( General( "Comp" ), Settings{} ) );
    REQUIRE_FALSE( LoadProfile( "Rust" )->framegen.extra_pictures );
    REQUIRE( SaveProfile( Game( "Rust", "252490", "Comp" ), parent ) );
    REQUIRE( LoadProfile( "Rust" )->framegen.extra_pictures );
}

TEST_CASE( "framegen: wrong-typed debug keys load false", "[config]" )
{
    TempConfigHome home;
    const FrameGenSettings f = LoadFrameGenFrom( R"({ "debug": "yes", "debug_only_generated": 1, "debug_stats": "on" })" );
    REQUIRE( ( !f.debug && !f.debug_only_generated && !f.debug_stats ) );
}

TEST_CASE( "framegen: the effective settings read the debug children as off while the master switch is off", "[config]" )
{
    FrameGenSettings f;
    f.debug = false;
    f.debug_only_generated = true;
    f.debug_stats = true;
    FrameGenSettings e = FrameGenEffective( f );
    REQUIRE( ( !e.debug_only_generated && !e.debug_stats ) );
    REQUIRE( ( f.debug_only_generated && f.debug_stats ) );   // stored values untouched
    f.debug = true;
    e = FrameGenEffective( f );
    REQUIRE( ( e.debug_only_generated && e.debug_stats ) );
    // Expert settings do not interfere either way.
    f.expert = true;
    f.v3_smear = 0.6f;
    e = FrameGenEffective( f );
    REQUIRE( ( e.debug_only_generated && e.debug_stats && e.v3_smear == 0.6f ) );
    f.debug = false;
    e = FrameGenEffective( f );
    REQUIRE( ( !e.debug_only_generated && !e.debug_stats && e.v3_smear == 0.6f ) );
}

TEST_CASE( "framegen: ui_protection whole_screen_v2 round-trips and an unknown value keeps the default", "[config]" )
{
    {
        TempConfigHome home;
        std::filesystem::create_directories( ConfigRoot() + "/profiles" );
        Settings s{};
        s.framegen.ui_protection = "whole_screen_v2";
        REQUIRE( SaveSections( s ) );
        REQUIRE( LoadSections().framegen.ui_protection == "whole_screen_v2" );
    }
    TempConfigHome home2;
    REQUIRE( LoadFrameGenFrom( R"({ "ui_protection": "whole_screen_v3" })" ).ui_protection == FrameGenSettings{}.ui_protection );
}

TEST_CASE( "framegen: a wrong-typed expert loads false", "[config]" )
{
    TempConfigHome home;
    REQUIRE( !LoadFrameGenFrom( R"({ "expert": "yes", "v3_smear": 0.6 })" ).expert );
}

TEST_CASE( "framegen: an absent expert key with all defaults loads false", "[config]" )
{
    TempConfigHome home;
    REQUIRE( !LoadFrameGenFrom( R"({ "quality": "performance", "v3_smear": 0.35, "search_radius": 2, "v3_guard": "guard" })" ).expert );
}

TEST_CASE( "framegen: an absent expert key with a changed float loads false and keeps the value", "[config]" )
{
    TempConfigHome home;
    const FrameGenSettings f = LoadFrameGenFrom( R"({ "v3_smear": 0.6 })" );
    REQUIRE( !f.expert );
    REQUIRE( std::lround( f.v3_smear * 100.0f ) == 60 );   // stored
    REQUIRE( std::lround( FrameGenEffective( f ).v3_smear * 100.0f ) == std::lround( FrameGenSettings{}.v3_smear * 100.0f ) );
}

TEST_CASE( "framegen: an absent expert key with a changed Learned value loads false and keeps the value", "[config]" )
{
    TempConfigHome home;
    const FrameGenSettings f = LoadFrameGenFrom( R"({ "learned_zero_test": false })" );
    REQUIRE( !f.expert );
    REQUIRE( !f.learned_zero_test );   // stored
    REQUIRE( FrameGenEffective( f ).learned_zero_test == FrameGenSettings{}.learned_zero_test );
}

TEST_CASE( "framegen: an explicit expert true loads true", "[config]" )
{
    TempConfigHome home;
    const FrameGenSettings f = LoadFrameGenFrom( R"({ "expert": true, "v3_smear": 0.6 })" );
    REQUIRE( f.expert );
    REQUIRE( std::lround( FrameGenEffective( f ).v3_smear * 100.0f ) == 60 );
}

TEST_CASE( "framegen: an explicit expert false stays false with changed values", "[config]" )
{
    TempConfigHome home;
    const FrameGenSettings f = LoadFrameGenFrom( R"({ "expert": false, "v3_smear": 0.6, "search_radius": 3, "learned_static_guard": true })" );
    REQUIRE( !f.expert );
    REQUIRE( f.v3_smear == 0.6f );   // stored, not in force
    REQUIRE( f.search_radius == 3 );
}

TEST_CASE( "framegen: an absent expert key with the legacy scene cut 0.45 loads false", "[config]" )
{
    TempConfigHome home;
    const FrameGenSettings f = LoadFrameGenFrom( R"({ "v3_scene_cut": 0.45 })" );
    REQUIRE( f.v3_scene_cut == 0.0f );   // the legacy scene-cut rule still runs
    REQUIRE( !f.expert );
}

TEST_CASE( "framegen: FrameGenEffective with expert off puts the 13 tuning values at their defaults", "[config]" )
{
    FrameGenSettings in;
    in.expert = false;
    in.learned_zero_test = false;
    in.learned_static_guard = true;
    in.v3_smear = 0.9f;
    in.v3_occl_soft = 2.0f;
    in.v3_unsure = 3.0f;
    in.v3_scene_cut = 1.5f;
    in.v3_colour_window = true;
    in.v3_detail_split = true;
    in.v3_guard = "v2_motion";   // not a tuning value since 2026-11-23: it passes through untouched
    in.search_radius = 9;
    in.search_radius_top = 11;
    in.pyramid_min_side = 16;
    in.search_penalty = 2.0f;
    // Everything else non-default too, to see it pass through.
    in.enabled = true;
    in.mode = "fixed";
    in.multiplier = 4;
    in.motion_version = "v3";
    in.quality = "performance";
    in.safety = "high";
    in.ui_box_height = 5.0f;

    const FrameGenSettings out = FrameGenEffective( in );
    const FrameGenSettings d;
    REQUIRE( out.learned_zero_test == d.learned_zero_test );
    REQUIRE( out.learned_static_guard == d.learned_static_guard );
    REQUIRE( out.v3_smear == d.v3_smear );
    REQUIRE( out.v3_occl_soft == d.v3_occl_soft );
    REQUIRE( out.v3_unsure == d.v3_unsure );
    REQUIRE( out.v3_scene_cut == d.v3_scene_cut );
    REQUIRE( out.v3_colour_window == d.v3_colour_window );
    REQUIRE( out.v3_detail_split == d.v3_detail_split );
    REQUIRE( out.v3_guard == "v2_motion" );
    REQUIRE( out.search_radius == d.search_radius );
    REQUIRE( out.search_radius_top == d.search_radius_top );
    REQUIRE( out.pyramid_min_side == d.pyramid_min_side );
    REQUIRE( out.search_penalty == d.search_penalty );
    // Every other field is unchanged.
    REQUIRE( !out.expert );
    REQUIRE( out.enabled );
    REQUIRE( out.mode == "fixed" );
    REQUIRE( out.multiplier == 4 );
    REQUIRE( out.motion_version == "v3" );
    REQUIRE( out.quality == "performance" );
    REQUIRE( out.safety == "high" );
    REQUIRE( out.ui_box_height == 5.0f );
    // The input is not modified.
    REQUIRE( in.v3_smear == 0.9f );
    REQUIRE( in.v3_guard == "v2_motion" );
    REQUIRE( in.search_radius == 9 );
}

TEST_CASE( "framegen: FrameGenEffective with expert on returns the settings unchanged", "[config]" )
{
    FrameGenSettings in;
    in.expert = true;
    in.v3_smear = 0.9f;
    in.v3_guard = "off";
    in.search_radius = 9;
    in.search_penalty = 2.0f;
    in.motion_version = "v3";
    const FrameGenSettings out = FrameGenEffective( in );
    REQUIRE( out.expert );
    REQUIRE( out.v3_smear == 0.9f );
    REQUIRE( out.v3_guard == "off" );
    REQUIRE( out.search_radius == 9 );
    REQUIRE( out.search_penalty == 2.0f );
    REQUIRE( out.motion_version == "v3" );
    REQUIRE( in.v3_smear == 0.9f );
}

// V3 Hybrid (2026-11-23): "v3_hybrid" is a fifth framegen.motion_version and framegen.v3_hybrid_variant ("fluidity" | "consistency";
// fifteen strings "a" .. "ar4_c" until 2026-11-24) picks the learned blend. Motion blur's own list is unchanged: it rejects
// "v3_hybrid" like any unknown string.
TEST_CASE( "framegen: v3_hybrid and each variant round-trip; the variant defaults to fluidity", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    REQUIRE( Settings{}.framegen.v3_hybrid_variant == "fluidity" );
    for ( const char *psz : { "consistency", "fluidity" } )
    {
        Settings s{};
        s.framegen.motion_version = "v3_hybrid";
        s.framegen.v3_hybrid_variant = psz;
        REQUIRE( SaveSections( s ) );
        const Settings l = LoadSections();
        REQUIRE( l.framegen.motion_version == "v3_hybrid" );
        REQUIRE( l.framegen.v3_hybrid_variant == psz );
    }
    REQUIRE( IsSettingsKey( "framegen.v3_hybrid_variant" ) );
}

TEST_CASE( "framegen: an old file with v3 and no variant key loads v3 and fluidity", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "motion_version": "v3", "v3_guard": "guard" }
    })";
    const Settings l = LoadSections();
    REQUIRE( l.framegen.motion_version == "v3" );
    REQUIRE( l.framegen.v3_hybrid_variant == "fluidity" );
}

TEST_CASE( "framegen: a wrong-typed variant loads fluidity", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "motion_version": "v3_hybrid", "v3_hybrid_variant": 2 }
    })";
    const Settings l = LoadSections();
    REQUIRE( l.framegen.motion_version == "v3_hybrid" );
    REQUIRE( l.framegen.v3_hybrid_variant == "fluidity" );
}

// 2026-11-24: the fifteen variants became two. A stored a_c is Fluidity, ar4_c is Consistency, every other old or unknown
// string is the default Fluidity; after the load the value in memory is the NEW string, so the next save writes it.
TEST_CASE( "framegen: old stored variants load as Fluidity / Consistency and the next save writes the new string", "[config]" )
{
    const struct { const char *pszStored; const char *pszLoaded; } kCases[] = {
        { "a_c", "fluidity" }, { "ar4_c", "consistency" }, { "a", "fluidity" }, { "b", "fluidity" }, { "ar3_b", "fluidity" },
        { "ar2_b", "fluidity" }, { "", "fluidity" }, { "garbage", "fluidity" }, { "fluidity", "fluidity" }, { "consistency", "consistency" } };
    for ( const auto &k : kCases )
    {
        TempConfigHome home;
        std::filesystem::create_directories( ConfigRoot() + "/profiles" );
        std::ofstream( ProfilePath( "T" ) ) << "{ \"schema_version\": 5, \"name\": \"T\", \"kind\": \"general\", "
            "\"framegen\": { \"motion_version\": \"v3_hybrid\", \"v3_hybrid_variant\": \"" << k.pszStored << "\" } }";
        const Settings l = LoadSections();
        REQUIRE( l.framegen.v3_hybrid_variant == k.pszLoaded );
        REQUIRE( SaveSections( l ) );
        std::ifstream in( ProfilePath( "T" ) );
        const std::string sFile( ( std::istreambuf_iterator<char>( in ) ), std::istreambuf_iterator<char>() );
        REQUIRE( sFile.find( std::string( "\"v3_hybrid_variant\": \"" ) + k.pszLoaded + "\"" ) != std::string::npos );
        REQUIRE( LoadSections().framegen.v3_hybrid_variant == k.pszLoaded );
    }
}

TEST_CASE( "motion_blur: motion_version v3_hybrid is rejected like any unknown string", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "motion_blur": { "motion_version": "v3_hybrid" }
    })";
    REQUIRE( LoadSections().motion_blur.motion_version == "v1" );
}

// The variant is not a tuning value: Expert settings off does not reset it, and V3 Hybrid is not reset either.
TEST_CASE( "framegen: the hybrid variant is in force with expert settings off", "[config]" )
{
    FrameGenSettings f;
    f.motion_version = "v3_hybrid";
    f.v3_hybrid_variant = "consistency";
    f.expert = false;
    REQUIRE( FrameGenEffective( f ).motion_version == "v3_hybrid" );
    REQUIRE( FrameGenEffective( f ).v3_hybrid_variant == "consistency" );
}

// V3.5 (2026-11-25): "v3_5" and "v3_5_hybrid" are two more framegen.motion_version strings (the variant is the existing v3_hybrid_variant);
// Motion blur's own list does not get them; an older file with v3 / v3_hybrid is unchanged.
TEST_CASE( "framegen: v3_5 and v3_5_hybrid round-trip with the variant", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    for ( const char *pszMotion : { "v3_5", "v3_5_hybrid" } )
        for ( const char *pszVariant : { "fluidity", "consistency" } )
        {
            Settings s{};
            s.framegen.motion_version = pszMotion;
            s.framegen.v3_hybrid_variant = pszVariant;
            REQUIRE( SaveSections( s ) );
            const Settings l = LoadSections();
            REQUIRE( l.framegen.motion_version == pszMotion );
            REQUIRE( l.framegen.v3_hybrid_variant == pszVariant );
            REQUIRE( FrameGenEffective( l.framegen ).motion_version == pszMotion );
        }
}

TEST_CASE( "motion_blur: motion_version v3_5 and v3_5_hybrid are rejected like any unknown string", "[config]" )
{
    for ( const char *psz : { "v3_5", "v3_5_hybrid" } )
    {
        TempConfigHome home;
        std::filesystem::create_directories( ConfigRoot() + "/profiles" );
        std::ofstream( ProfilePath( "T" ) ) << "{ \"schema_version\": 5, \"name\": \"T\", \"kind\": \"general\", "
            "\"motion_blur\": { \"motion_version\": \"" << psz << "\" } }";
        REQUIRE( LoadSections().motion_blur.motion_version == "v1" );
    }
}

TEST_CASE( "framegen: an unknown motion_version string next to V3.5 keeps the default; v3 and v3_hybrid load unchanged", "[config]" )
{
    for ( const char *psz : { "v3", "v3_hybrid" } )
    {
        TempConfigHome home;
        std::filesystem::create_directories( ConfigRoot() + "/profiles" );
        std::ofstream( ProfilePath( "T" ) ) << "{ \"schema_version\": 5, \"name\": \"T\", \"kind\": \"general\", "
            "\"framegen\": { \"motion_version\": \"" << psz << "\" } }";
        REQUIRE( LoadSections().framegen.motion_version == psz );
    }
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    std::ofstream( ProfilePath( "T" ) ) << R"({ "schema_version": 5, "name": "T", "kind": "general",
        "framegen": { "motion_version": "v3_6" } })";
    REQUIRE( LoadSections().framegen.motion_version == "v1" );
}

// V4 (2026-12-22): "v4" and "v4_hybrid", two more framegen.motion_version strings (the variant is v3_hybrid_variant).
TEST_CASE( "framegen: v4 and v4_hybrid round-trip with the variant", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    for ( const char *pszMotion : { "v4", "v4_hybrid" } )
        for ( const char *pszVariant : { "fluidity", "consistency" } )
        {
            Settings s{};
            s.framegen.motion_version = pszMotion;
            s.framegen.v3_hybrid_variant = pszVariant;
            REQUIRE( SaveSections( s ) );
            const Settings l = LoadSections();
            REQUIRE( l.framegen.motion_version == pszMotion );
            REQUIRE( l.framegen.v3_hybrid_variant == pszVariant );
            REQUIRE( FrameGenEffective( l.framegen ).motion_version == pszMotion );
        }
}

TEST_CASE( "motion_blur: motion_version v4 and v4_hybrid are rejected like any unknown string", "[config]" )
{
    for ( const char *psz : { "v4", "v4_hybrid" } )
    {
        TempConfigHome home;
        std::filesystem::create_directories( ConfigRoot() + "/profiles" );
        std::ofstream( ProfilePath( "T" ) ) << "{ \"schema_version\": 5, \"name\": \"T\", \"kind\": \"general\", "
            "\"motion_blur\": { \"motion_version\": \"" << psz << "\" } }";
        REQUIRE( LoadSections().motion_blur.motion_version == "v1" );
    }
}

// V4's advanced edge detection (2026-12-28): a key of its own, and the test builds' motion versions load as V4 with it.
TEST_CASE( "framegen: v4_edge_detection round-trips, and the test builds' versions map onto it", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    REQUIRE( FrameGenSettings{}.v4_edge_detection == "off" );
    REQUIRE( LoadFrameGenFrom( R"({ "v4_edge_detection": "best" })" ).v4_edge_detection == "off" );
    for ( const char *pszEdges : { "off", "performance", "quality" } )
    {
        Settings s{};
        s.framegen.motion_version = "v4_hybrid";
        s.framegen.v4_edge_detection = pszEdges;
        REQUIRE( SaveSections( s ) );
        REQUIRE( LoadSections().framegen.v4_edge_detection == pszEdges );
    }
    const std::array<std::array<const char *, 3>, 8> kMap = { { { "v4e", "v4", "performance" }, { "v4e_h", "v4", "performance" },
        { "v4e_m", "v4", "performance" }, { "v4e_eh", "v4", "quality" }, { "v4e_hybrid", "v4_hybrid", "performance" },
        { "v4e_hybrid_h", "v4_hybrid", "performance" }, { "v4e_hybrid_m", "v4_hybrid", "performance" }, { "v4e_hybrid_eh", "v4_hybrid", "quality" } } };
    for ( const auto &[ pszStored, pszMotion, pszEdges ] : kMap )
    {
        ResetSessionRoutingForTests();
        const FrameGenSettings f = LoadFrameGenFrom( std::string( R"({ "motion_version": ")" ) + pszStored + "\" }" );
        INFO( pszStored );
        REQUIRE( f.motion_version == pszMotion );
        REQUIRE( f.v4_edge_detection == pszEdges );
    }
}

TEST_CASE( "framegen: v4_quality_unlock is off by default and round-trips beside the stored edge detection", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    REQUIRE_FALSE( FrameGenSettings{}.v4_quality_unlock );
    REQUIRE_FALSE( LoadFrameGenFrom( R"({ "v4_quality_unlock": "yes" })" ).v4_quality_unlock );
    REQUIRE( LoadFrameGenFrom( R"({ "v4_quality_unlock": true })" ).v4_quality_unlock );
    REQUIRE( IsSettingsKey( "framegen.v4_quality_unlock" ) );
    for ( bool b : { true, false } )
    {
        Settings s{};
        s.framegen.motion_version = "v4";
        s.framegen.v4_edge_detection = "quality";   // stays stored, whatever plain V4 runs
        s.framegen.v4_quality_unlock = b;
        REQUIRE( SaveSections( s ) );
        REQUIRE( LoadSections().framegen.v4_quality_unlock == b );
        REQUIRE( LoadSections().framegen.v4_edge_detection == "quality" );
    }
}

TEST_CASE( "framegen: a stored quality_plus loads as quality, also through inheritance and import", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    REQUIRE( LoadFrameGenFrom( R"({ "v4_edge_detection": "quality_plus" })" ).v4_edge_detection == "quality" );
    // What an import goes through (profile_export::ApplyImport).
    REQUIRE( SettingsFromSectionsJson( nlohmann::json::parse( R"({ "framegen": { "v4_edge_detection": "quality_plus" } })" ) ).framegen.v4_edge_detection == "quality" );

    const auto Write = []( const char *pszName, const char *pszKind, const char *pszSections )
    {
        std::ofstream( ProfilePath( pszName ) ) << "{ \"schema_version\": 5, \"name\": \"" << pszName << "\", " << pszKind << pszSections << " }" << std::flush;
    };
    Write( "Plus", R"("kind": "general")", R"(, "framegen": { "motion_version": "v4_hybrid", "v4_edge_detection": "quality_plus" })" );
    Write( "Off", R"("kind": "general")", R"(, "framegen": { "motion_version": "v4_hybrid", "v4_edge_detection": "off" })" );
    Write( "Inherits", R"("kind": "game", "app_id": "1", "game_name": "a", "inherits": "Plus")", "" );
    Write( "Own", R"("kind": "game", "app_id": "2", "game_name": "b", "inherits": "Off")", R"(, "framegen": { "v4_edge_detection": "quality_plus" })" );
    ResetSessionRoutingForTests();
    for ( const char *pszProfile : { "Plus", "Inherits", "Own" } )
    {
        INFO( pszProfile );
        REQUIRE( LoadProfile( pszProfile )->framegen.v4_edge_detection == "quality" );
    }
}

TEST_CASE( "framegen: game profiles under a test build's parent keep what they showed", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    const auto Child = []( const char *pszName, const char *pszSections )
    {
        std::ofstream( ProfilePath( pszName ) ) << "{ \"schema_version\": 5, \"name\": \"" << pszName << "\", \"kind\": \"game\", \"app_id\": \"" << pszName
            << "\", \"game_name\": \"" << pszName << "\", \"inherits\": \"P\"" << pszSections << " }" << std::flush;
    };
    std::ofstream( ProfilePath( "P" ) ) << R"({ "schema_version": 5, "name": "P", "kind": "general",
        "framegen": { "motion_version": "v4e_eh" } })" << std::flush;
    Child( "Inherits", "" );
    Child( "Plain", R"(, "framegen": { "motion_version": "v4_hybrid" })" );   // plain V4 Hybrid in the test build
    Child( "Own", R"(, "framegen": { "motion_version": "v4e_h" })" );
    ResetSessionRoutingForTests();

    const auto Shows = []( const char *pszProfile, const char *pszMotion, const char *pszEdges )
    {
        const Settings s = *LoadProfile( pszProfile );
        return s.framegen.motion_version == pszMotion && s.framegen.v4_edge_detection == pszEdges;
    };
    const auto Check = [ & ]
    {
        REQUIRE( Shows( "P", "v4", "quality" ) );
        REQUIRE( Shows( "Inherits", "v4", "quality" ) );
        REQUIRE( Shows( "Plain", "v4_hybrid", "off" ) );
        REQUIRE( Shows( "Own", "v4", "performance" ) );
    };
    Check();
    // The parent is saved by this build (V4 and the key): nobody below it changes.
    REQUIRE( SaveProfile( *LoadProfileMeta( "P" ), *LoadProfile( "P" ) ) );
    ResetSessionRoutingForTests();
    Check();
}

TEST_CASE( "framegen: Mouse warp's three keys default off / 100 / 90, round-trip and clamp", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    REQUIRE( !FrameGenSettings{}.mouse_warp );
    REQUIRE( FrameGenSettings{}.mouse_catch_up == 100 );
    REQUIRE( FrameGenSettings{}.mouse_fov == 90 );
    REQUIRE( LoadFrameGenFrom( R"({ })" ).mouse_catch_up == 100 );
    REQUIRE( LoadFrameGenFrom( R"({ "mouse_catch_up": "x", "mouse_warp": 1 })" ).mouse_catch_up == 100 );
    REQUIRE( LoadFrameGenFrom( R"({ "mouse_catch_up": -5, "mouse_fov": 1 })" ).mouse_catch_up == 0 );
    REQUIRE( LoadFrameGenFrom( R"({ "mouse_catch_up": 500, "mouse_fov": 500 })" ).mouse_fov == 150 );
    Settings s{};
    s.framegen.mouse_warp = true;
    s.framegen.mouse_catch_up = 35;
    s.framegen.mouse_fov = 106;
    REQUIRE( SaveSections( s ) );
    const Settings l = LoadSections();
    REQUIRE( l.framegen.mouse_warp );
    REQUIRE( l.framegen.mouse_catch_up == 35 );
    REQUIRE( l.framegen.mouse_fov == 106 );
    // Not Expert values: they act with Expert settings off.
    REQUIRE( FrameGenEffective( l.framegen ).mouse_catch_up == 35 );
    for ( const char *psz : { "framegen.mouse_warp", "framegen.mouse_catch_up", "framegen.mouse_fov", "framegen.mouse_dynamic" } )
        REQUIRE( IsSettingsKey( psz ) );
}

TEST_CASE( "framegen: mouse_dynamic defaults to off, round-trips and rejects unknown values", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    REQUIRE( FrameGenSettings{}.mouse_dynamic == "off" );
    // Before any SaveSections(): the hand-written profile is the one loaded only then.
    REQUIRE( LoadFrameGenFrom( R"({ "mouse_dynamic": "both" })" ).mouse_dynamic == "off" );
    REQUIRE( LoadFrameGenFrom( R"({ "mouse_dynamic": 2 })" ).mouse_dynamic == "off" );
    for ( const char *psz : { "off", "catch_up", "whole" } )
    {
        Settings s{};
        s.framegen.mouse_dynamic = psz;
        REQUIRE( SaveSections( s ) );
        REQUIRE( LoadSections().framegen.mouse_dynamic == psz );
    }
}

// Debug view (2026-11-23): the four stored strings, an unknown one loads "off", and the master switch gates it.
TEST_CASE( "framegen: debug_view defaults to off and round-trips its four values", "[config]" )
{
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    REQUIRE( FrameGenSettings{}.debug_view == "off" );
    for ( const char *psz : { "off", "ui_highlight", "ui_removed", "motion", "held" } )
    {
        Settings s{};
        s.framegen.debug_view = psz;
        REQUIRE( SaveSections( s ) );
        REQUIRE( LoadSections().framegen.debug_view == psz );
    }
    REQUIRE( IsSettingsKey( "framegen.debug_view" ) );
}

TEST_CASE( "framegen: an unknown or wrong-typed debug_view loads off", "[config]" )
{
    TempConfigHome home;
    REQUIRE( LoadFrameGenFrom( R"({ "debug_view": "sparkles" })" ).debug_view == "off" );
    REQUIRE( LoadFrameGenFrom( R"({ "debug_view": 2 })" ).debug_view == "off" );
    REQUIRE( LoadFrameGenFrom( R"({ })" ).debug_view == "off" );
    REQUIRE( LoadFrameGenFrom( R"({ "debug_view": "motion" })" ).debug_view == "motion" );
}

TEST_CASE( "framegen: the effective debug_view is off while the master switch is off", "[config]" )
{
    FrameGenSettings f;
    f.debug_view = "ui_removed";
    f.debug = false;
    REQUIRE( FrameGenEffective( f ).debug_view == "off" );
    REQUIRE( f.debug_view == "ui_removed" );   // the stored value is kept
    f.debug = true;
    REQUIRE( FrameGenEffective( f ).debug_view == "ui_removed" );
}

// =========================================================================
//  overlay.outside_margin / window_opacity defaults (2026-11-25)
// =========================================================================
TEST_CASE( "overlay.outside_margin: default 7.5, stored value, clamp, wrong type", "[config]" )
{
    REQUIRE( OverlaySettings{}.outside_margin == 7.5f );
    REQUIRE( OverlaySettings{}.window_opacity == 0.95f );

    auto loadWith = []( const std::string &sOverlay ) -> Settings
    {
        TempConfigHome home;
        const std::filesystem::path pathGlobal = home.dir / "gamescope-ritz" / "global.json";
        std::filesystem::create_directories( pathGlobal.parent_path() );
        {
            std::ofstream f( pathGlobal );
            f << "{\"version\":1,\"overlay\":{" << sOverlay << "}}";
        }
        return LoadGlobal();
    };

    REQUIRE( loadWith( "" ).overlay.outside_margin == 7.5f );
    REQUIRE( loadWith( "" ).overlay.window_opacity == 0.95f );
    REQUIRE( loadWith( "\"outside_margin\": 12" ).overlay.outside_margin == 12.0f );
    REQUIRE( loadWith( "\"outside_margin\": -3" ).overlay.outside_margin == 0.0f );
    REQUIRE( loadWith( "\"outside_margin\": 99" ).overlay.outside_margin == 25.0f );
    REQUIRE( loadWith( "\"outside_margin\": \"wide\"" ).overlay.outside_margin == 7.5f );
    REQUIRE( loadWith( "\"outside_margin\": null" ).overlay.outside_margin == 7.5f );
    // A stored window_opacity (even 1.0) is kept: no migration.
    REQUIRE( loadWith( "\"window_opacity\": 1.0" ).overlay.window_opacity == 1.0f );
}

TEST_CASE( "overlay.outside_margin round-trips through SaveGlobal/LoadGlobal", "[config]" )
{
    TempConfigHome home;
    Settings s;
    s.overlay.outside_margin = 18.5f;
    REQUIRE( SaveGlobal( s ) );
    REQUIRE( LoadGlobal().overlay.outside_margin == 18.5f );
}

TEST_CASE( "gamescope.nested_sync_window round-trips, defaults to off, absent key is off", "[config]" )
{
    // 2026-11-25: Display > Resolution's "Sync with window size". Additive.
    TempConfigHome home;

    Settings s{};
    REQUIRE_FALSE( s.gamescope.nested_sync_window );

    s.gamescope.nested_sync_window = true;
    REQUIRE( SaveSections( s ) );
    REQUIRE( LoadSections().gamescope.nested_sync_window );

    s.gamescope.nested_sync_window = false;
    REQUIRE( SaveSections( s ) );
    REQUIRE_FALSE( LoadSections().gamescope.nested_sync_window );

    // A file written before the key existed loads as off.
    std::filesystem::create_directories( ConfigRoot() + "/profiles" );
    std::ofstream( ProfilePath( "T" ) ) << R"({
        "schema_version": 5, "name": "T", "kind": "general",
        "gamescope": { "nested_width": 1280, "nested_height": 720 }
    })";
    REQUIRE_FALSE( LoadSections().gamescope.nested_sync_window );
}

// The Friends list and its `friends` keybind action were removed 2026-11-27.
// A global.json that still names it must load without trouble, and the six
// actions that remain keep their chords. The stale entry is carried along
// by the config layer until the Keybinds module next persists its own map
// (which only ever writes the actions this build knows).
TEST_CASE( "a global.json still carrying the removed friends keybind loads and keeps the other six",
           "[config][keybinds]" )
{
    namespace kb = gamescope::keybinds;
    TempConfigHome home;
    std::filesystem::create_directories( ConfigRoot() );
    std::ofstream( GlobalConfigPath() ) << R"({
        "overlay": { "keybinds": {
            "friends": "Ctrl+Shift+Tab",
            "shell": "F9",
            "shell_alt": "Ctrl+Shift+K",
            "launcher": "LCtrl+LAlt",
            "mixer": "Ctrl+Shift+Z",
            "zoom": "MMB",
            "autoclicker": "Mouse5"
        } }
    })";

    Settings loaded = LoadGlobal();
    REQUIRE( loaded.overlay.keybinds.size() == 7 );
    kb::ApplyFromConfig( loaded.overlay );

    CHECK( kb::ChordTextFor( kb::Action::Shell )       == "F9" );
    CHECK( kb::ChordTextFor( kb::Action::ShellAlt )    == "Ctrl+Shift+K" );
    CHECK( kb::ChordTextFor( kb::Action::Launcher )    == "LCtrl+LAlt" );
    CHECK( kb::ChordTextFor( kb::Action::Mixer )       == "Ctrl+Shift+Z" );
    CHECK( kb::ChordTextFor( kb::Action::Zoom )        == "MMB" );
    CHECK( kb::ChordTextFor( kb::Action::Autoclicker ) == "Mouse5" );
    CHECK_FALSE( kb::ActionFromId( "friends" ).has_value() );
    REQUIRE( (size_t)kb::Action::Count == 7 );

    // Put the process-wide chords back on their defaults for later tests.
    kb::ApplyFromConfig( Settings{}.overlay );
}

TEST_CASE( "gamescope.force_grab_fullscreen_only round-trips and defaults to off", "[config]" )
{
    // input.general's "Only in fullscreen" (2026-12-15, ForceGrab.h).
    TempConfigHome home;

    Settings s{};
    REQUIRE_FALSE( s.gamescope.force_grab_fullscreen_only );

    s.gamescope.force_grab_fullscreen_only = true;
    REQUIRE( SaveSections( s ) );

    Settings loaded = LoadSections();
    REQUIRE( loaded.gamescope.force_grab_fullscreen_only );
}
