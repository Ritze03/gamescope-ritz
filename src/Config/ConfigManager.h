#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json_fwd.hpp>

#include "ConfigSchema.h"

// Load/save/resolve for gamescope-ritz's config directory
// (~/.config/gamescope-ritz, or $XDG_CONFIG_HOME/gamescope-ritz when set):
// global.json (overlay appearance + the profile pointers) and
// profiles/<Name>.json (everything else). Profiles v2, 2026-09-06 -- see
// superdoc/features/profiles.md and superdoc/planning/profiles-concept.md.
//
// The model in one sentence: a profile is the settings file being edited;
// each game remembers which one it selected; `--profile` picks one for the
// session. A GAME profile may inherit from one GENERAL profile, storing only
// the values that differ (ConfigManager.cpp's SparseDiff/DeepMerge).
//
// Threading: everything here is safe to call from any single thread, but
// per-frame reads on the steamcompmgr thread should read an already-resolved
// Settings struct the caller owns (every panel's EnsureConfigLoaded() does),
// not call ResolvedSettings() every frame -- the Load*/Resolve* functions do
// blocking file I/O. The Enqueue*Write functions exist so writes never happen
// inline on that thread either.

namespace gamescope::config
{
    // ---- paths -----------------------------------------------------------------
    // Re-read $XDG_CONFIG_HOME on every call (cheap, never per-frame) so
    // behaviour stays correct under a temporary XDG_CONFIG_HOME in tests.
    std::string ConfigRoot();
    std::string GlobalConfigPath();
    std::string ProfilesDir();
    std::string ProfilePath( std::string_view svSanitizedName );
    // Schema-2 leftover: games/<AppId>.json. Read by the 2 -> 3 migration
    // only, never by anything else; the files are left on disk untouched.
    std::string GamesDir();

    // Profile names come from user input and become a path component
    // directly. Strips everything outside [A-Za-z0-9 _-], trims surrounding
    // spaces, and rejects a name that ends up empty. A name can never escape
    // the profiles directory as a result: the allowlist contains no path
    // separator or '.' at all.
    std::optional<std::string> SanitizeProfileName( std::string_view svName );

    // ---- global.json -------------------------------------------------------------
    // global.json carries `overlay` and the `profiles` pointers, nothing
    // else. LoadGlobal() returns a Settings whose `overlay` is this
    // process's mirror of the file -- what it last queued or wrote, else
    // the file as first read (2026-09-07; it used to re-read the file,
    // which handed out a copy already behind a queued write) -- and whose
    // other sections are the struct defaults; callers that need the
    // running settings want ResolvedSettings() below. Missing file ->
    // defaults; malformed JSON or a schema newer than this build -> logs
    // loudly and falls back to defaults, never blocks startup. Cheap once
    // loaded, but still not a per-frame call: panels cache it and reload
    // on ConfigGeneration().
    Settings LoadGlobal();
    // Writes `settings.overlay` (only) plus the current pointers.
    bool SaveGlobal( const Settings &settings );

    // ---- profile files -----------------------------------------------------------
    // Resolved read: a general or standalone profile as stored; an
    // inheriting game profile deep-merged onto its parent, then parsed.
    // std::nullopt if the file is missing or unreadable (already logged).
    std::optional<Settings> LoadProfile( std::string_view svSanitizedName );
    std::optional<ProfileMeta> LoadProfileMeta( std::string_view svSanitizedName );
    bool ProfileExists( std::string_view svSanitizedName );

    // Synchronous atomic write (temp + fsync + rename). For an inheriting
    // game profile only the keys whose JSON value differs from the resolved
    // parent are stored. Not for the steamcompmgr thread -- use
    // EnqueueProfileWrite / EnqueueRoutedWrite there.
    bool SaveProfile( const ProfileMeta &meta, const Settings &settings );

    // Every profile on disk, sorted by name. Blocking directory I/O: callers
    // cache and refresh on an explicit user action, never per frame.
    std::vector<ProfileMeta> ListProfiles();

    // ---- session ------------------------------------------------------------------
    // The app id this session belongs to, resolved once (AppId.h's order)
    // and cached for the life of the process.
    const std::optional<std::string> &SessionAppId();

    // The profile this session is editing:
    //   1. the session override (`--profile` / GS_RITZ_PROFILE / ritz_profile),
    //   2. games[<app id>].selected,
    //   3. last_general -- only when no app id is known,
    //   4. "Default" -- created from the struct defaults if nothing exists.
    // Cached; every function below that can change the answer refreshes it.
    const std::string &SessionProfile();
    // The `--profile`-style override in force, if any.
    const std::optional<std::string> &SessionProfileOverride();
    // The session profile's parent (inherits), or nullopt.
    std::optional<std::string> SessionProfileParent();

    // The resolved settings of the session profile: the in-process mirror
    // of the last write to it if this process wrote it, else a disk read.
    // `overlay` is filled from global.json's mirror so the struct is whole.
    Settings ResolvedSettings();
    // The same values to look at, never to edit and write back: no copy per call, rebuilt only
    // after something was written. For what draws every frame. steamcompmgr thread; the
    // reference stays valid. LiveSettingsSeq() changes whenever LiveSettings() may have.
    const Settings &LiveSettings();
    uint64_t LiveSettingsSeq();

    // "Ultra low latency" (display.ultra_low_latency): while it is on, what is drawn on or over the
    // game (Shaders with the own ReShade file, HUD, crosshair, Frame generation, Motion blur) acts
    // as off, FSR and NIS as Linear and both low-latency switches as on. Never stored: this changes a copy.
    void HoldOffForUltra( Settings &s );
    // LiveSettings() with it applied: what is in force.
    const Settings &LiveInForce();
    inline bool UltraLowLatency() { return LiveSettings().gamescope.ultra_low_latency; }

    // The framegen settings the interpolator is handed: `f` itself while `f.expert` is on, else a copy whose 15 expert
    // values (learned_*, v3_*, search_*, pyramid_min_side) are the defaults. The one place that rule lives; stored values
    // are never changed. Also: while `f.debug` is off, debug_only_generated, debug_stats and debug_view ("off") read as off. superdoc/features/frame-generation-settings.md.
    FrameGenSettings FrameGenEffective( const FrameGenSettings &f );

    // Selecting a profile in the list: loads it AND remembers the choice --
    // games[<app id>].selected when a game is identified, and last_general
    // whenever the profile is general. Clears any session override, bumps
    // ConfigGeneration() so every panel reloads. With no app id a GAME
    // profile can only be selected for the session (there is no game to
    // remember it for). False if no such profile.
    bool SelectProfile( std::string_view svSanitizedName );

    // `--profile <name>` / GS_RITZ_PROFILE / the `ritz_profile` ConCommand:
    // selects a profile for THIS SESSION ONLY -- the assignment on disk is
    // untouched, the next flagless launch is back on it. Any profile, even
    // another game's. A name that does not exist is CREATED as an EMPTY
    // general profile -- no settings at all, so every key is at its
    // compiled-in default (`created` says so, for the caller's toast). The
    // raw name is sanitized; `ok` is false only when it sanitizes to nothing.
    struct SessionProfileResult
    {
        bool ok = false;
        std::string name;
        bool created = false;
    };
    SessionProfileResult UseSessionProfile( std::string_view svRawName );

    // Persists `settings` (minus `overlay`) into the session profile -- the
    // single funnel every panel's edits go through. Queued on the
    // background writer; for an inheriting game profile the sparse diff is
    // computed here, against a cached copy of the parent.
    //
    // MERGED PER SECTION, not written whole (2026-09-06): only the sections
    // the caller changed are taken from `settings`; every other section
    // keeps the mirror's current value. A panel's copy of the other
    // sections is only as fresh as its last generation reload, so writing
    // it whole undid every other panel's edits since (the "edit, switch
    // profile, switch back -- nothing changed" report). `settings` must be
    // the caller's own persistent copy (every panel's file-static struct):
    // its address identifies the caller between generation bumps, and a
    // section that differs from what this caller last wrote -- or, on its
    // first write, from every state ResolvedSettings() handed out -- is the
    // caller's edit. ConfigManager.cpp's CallerEditMerge has the details;
    // EnqueueGlobalWrite below applies the same judgement per field of
    // `overlay`.
    void EnqueueRoutedWrite( const Settings &settings );

    // Bumped by everything here that changes which profile is authoritative
    // or what it resolves to (select, create-as-session, edit, delete, reset
    // to inherited) -- never by an ordinary slider edit. Every panel's
    // EnsureConfigLoaded() compares it against the generation it last
    // loaded at and reloads via ResolvedSettings() when they differ.
    uint64_t ConfigGeneration();
    void BumpConfigGeneration();

    // Settings <-> the per-layer sections exactly as a profile file nests them
    // (no schema_version, no metadata). Pure, no file is touched; the settings
    // export/import (ProfileExport) uses them. FromJson reads leniently, as a
    // profile load does: a missing or wrongly typed value becomes the default.
    nlohmann::json SettingsToSectionsJson( const Settings &s );
    Settings SettingsFromSectionsJson( const nlohmann::json &jSections );

    // The live half of a generation bump (2026-09-06). Panels reload
    // lazily -- the first time they draw after the bump -- and the Display
    // area is the one whose values live in compositor globals (filter,
    // scaler, sharpness, VRR/HDR/tearing, force-grab, colour) rather than
    // in something read per frame; until that area draws, a selected
    // profile's picture would stay the old one, and its own first load
    // does not push at all. main.cpp installs its startup apply here, and
    // every bump calls it with the freshly resolved settings, so a select
    // reaches the screen on the spot whatever area is open. Not called for
    // the startup `--profile` bump (installed after the startup apply).
    void SetLiveApplyHook( std::function<void( const Settings & )> fn );

    // ---- CRUD for the Profiles list ------------------------------------------------
    // Every operation is synchronous and returns why it refused, so the UI
    // can say it. The rules (superdoc/planning/profiles-concept.md, v2):
    //   - only a game profile may inherit, and only from a general profile;
    //   - a general profile with children cannot become a game profile;
    //   - rename follows every pointer (assignments, children's `inherits`,
    //     the session override);
    //   - deleting a parent bakes its children (resolved values written,
    //     `inherits` cleared) rather than orphaning them.
    struct ProfileOp
    {
        bool ok = true;
        std::string error;
        explicit operator bool() const { return ok; }
    };

    // Creates `meta` with `from`'s values, or the current ResolvedSettings()
    // when `from` is null. Does not select it.
    ProfileOp CreateProfile( const ProfileMeta &meta, const Settings *pFrom = nullptr );
    // A copy of `svSource`'s RESOLVED values under `meta`.
    ProfileOp CopyProfile( std::string_view svSource, const ProfileMeta &meta );
    // Rename / kind / app id / game name / inherits, in one call. The
    // profile's RESOLVED values are preserved: switching parents re-diffs
    // them against the new parent; becoming general bakes them in.
    ProfileOp EditProfileMeta( std::string_view svOldName, const ProfileMeta &meta );
    ProfileOp DeleteProfile( std::string_view svSanitizedName );

    // ---- inheritance markers -----------------------------------------------------
    // The dotted keys ("reshade.vibrancy.strength", "fps_display.enabled")
    // the session profile stores itself, i.e. OVERRIDES its parent for.
    // Empty for a general or standalone profile. Cached on the write
    // sequence, so it is free to call every frame.
    //
    // ponytail: diff-based, so a value the user sets EQUAL to the parent's
    // is stored as nothing and reads as inherited (it will follow the parent
    // later). The alternative -- per-key "explicitly set" plumbing through
    // every panel -- was not worth it for this ceiling.
    const std::set<std::string> &OverriddenKeys();
    // The session profile's parent with everything resolved, or null without one. Cached; valid
    // until the next change of a profile.
    const Settings *SessionParentSettings();
    // One stored value of it, and what a new profile would store there; null pointers for a key or
    // a parent that is not there.
    struct ParentKey { const nlohmann::json *pParent = nullptr, *pDefault = nullptr; };
    ParentKey SessionParentKey( std::string_view svDottedKey );
    // The value under "a.b.c" in the sections, null if there is none.
    const nlohmann::json *FindDottedKey( const nlohmann::json &jSections, std::string_view svDottedKey );
    // The keys that hold one setting together with this one, itself included.
    std::vector<std::string> KeysStoredWith( std::string_view svDottedKey );
    // Whether a dotted key names a value a profile file can hold -- the
    // Overlay's inheritance markers ask before marking a row, so a row whose
    // registry id merely looks like a key ("audio.stream") shows nothing.
    bool IsSettingsKey( std::string_view svDottedKey );
    // Drops one overridden key from the session profile's file so the value
    // follows the parent again. False if the profile does not inherit or the
    // key was not overridden. Synchronous; bumps ConfigGeneration().
    bool ResetKeyToInherited( std::string_view svDottedKey );

    // ---- the per-game entry ---------------------------------------------------------
    GameAssignment GameEntry( std::string_view svAppId );
    void SetGameAudioNode( std::string_view svAppId, std::string_view svBinary );

    // The saved Mixer "Game volume" (games.<key>.game_volume, display fraction 0..1.5,
    // absent = 1.0). <key> is ChooseGameVolumeKey() (AppId.h): the app id, else the
    // launched command's executable basename. NoteLaunchCommand() is told that
    // command once, from LaunchNestedChildren; SessionGameVolumeKey() is the key for
    // this session, nullopt when there is neither (then nothing is saved or restored).
    void NoteLaunchCommand( std::string_view svPrimaryArgv0 );
    std::optional<std::string> SessionGameVolumeKey();
    float GetGameVolume( std::string_view svKey );
    void SetGameVolume( std::string_view svKey, float flDisplayFraction );

    // ---- True Sens (superdoc/features/true-sens.md) -----------------------------------
    // The global values (global.json top-level `true_sens`: dpi, low_inches,
    // high_inches) and one game's values (games.<key>.true_sens). Compositor
    // thread only, like every ConfigManager mirror accessor. Writes are
    // clamped and go out through the coalesced background writer.
    //
    // The key of THIS session's entry: SessionGameVolumeKey() (app id, else the
    // launched program's basename), and when neither is known ONE shared entry
    // for every unidentified session, kSharedTrueSensKey. That key starts with
    // '/', which SanitizeAppId() and a basename both rule out, so no real app
    // id or program can collide with it, and every profile-assignment lookup
    // (which is by app id only) never sees it.
    inline constexpr std::string_view kSharedTrueSensKey = "/unknown-game";
    struct TrueSensKey
    {
        std::string key;
        bool shared = false; // the shared unknown-game entry
    };
    TrueSensKey SessionTrueSensKey();
    TrueSensGlobal GetTrueSensGlobal();
    void SetTrueSensGlobal( const TrueSensGlobal &t );
    GameTrueSens GetGameTrueSens( std::string_view svKey );
    void SetGameTrueSens( std::string_view svKey, const GameTrueSens &t );

    // ---- the game's display name -------------------------------------------------
    // "[Game] Rust" needs a name; the code knows the focused window's title
    // (steamcompmgr) and the app id, nothing more. The first title seen for
    // this session's app id is written into any game profile bound to it
    // that has no game_name yet, so the list can show it while the game is
    // not running. SessionGameName() is that title, else the app id, else "".
    void NoteFocusedWindowTitle( std::string_view svTitle );
    std::string SessionGameName();

    // ---- global.json writes ----------------------------------------------------------
    // Queued atomic writes (see EnqueueRoutedWrite). Coalesced: a write for
    // a path that already has one pending replaces it, and the worker waits
    // for kWriteCoalesceMs of quiet (capped at kWriteCoalesceMaxMs) before
    // taking a batch, so a slider drag costs one write per file per pause.
    // FlushPendingWrites() skips the quiet period.
    //
    // MERGED PER FIELD of `overlay` (2026-09-07), the same judgement
    // EnqueueRoutedWrite applies per section: a field is taken from
    // `settings.overlay` only when this caller changed it, else the
    // mirror's current value stays. Several panels write this one section
    // (Appearance, Cursor, the notification placement), each from its own
    // copy, and assigning the copy whole let one Cursor write put nine
    // Appearance/Profiles fields back (settings-audit 2026-09-07). Same
    // contract as the routed write: pass the caller's own persistent
    // struct (its address is the caller), reload it on a generation bump.
    void EnqueueGlobalWrite( const Settings &settings );
    void EnqueueProfileWrite( const ProfileMeta &meta, const Settings &settings );
    // Issue #35: writes `overlay` (only) to global.json -- merged per
    // field like EnqueueGlobalWrite, keyed by `overlay`'s address.
    void EnqueueOverlayWrite( const OverlaySettings &overlay );
    // Issue #35: patches one PanelGeometry entry onto the freshest known
    // `overlay` in memory and writes that, so Chrome.cpp never needs a copy
    // of every other overlay field just to save one panel's position.
    void EnqueueGeometryWrite( const std::string &sPanelKey, const PanelGeometry &geometry );
    // Blocks until every queued write is on disk. Shutdown and tests only.
    void FlushPendingWrites();

    // Test-only: forgets every cached piece of session state (app id,
    // override, session profile, mirrors, migration flag) as if this were a
    // fresh process. catch2 runs every [config] TEST_CASE in one process,
    // each against its own temporary config home.
    void ResetSessionRoutingForTests();

    // --ritz-dump-config: the session profile, its parent, the launch
    // option, which rule chose it, and the resolved settings, as JSON.
    std::string DebugDumpEffective();
}
