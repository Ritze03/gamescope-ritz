// The Setup section's areas of the settings overlay -- Profiles and
// Appearance. See superdoc/features/profiles.md (Profiles v2; "The Profiles
// area" section is this file's UI) and superdoc/planning/profiles-concept.md.
//
// PROFILES AREA (2026-09-06, the user's own sketch): a list of every
// profile leading the sheet, four equal verbs under it (Create / Copy / Edit
// / Delete, each a modal), an Inherits dropdown for a game profile, the
// "Filter game profiles" switch, and one Status row at the bottom. There are
// NO load or save buttons anywhere: selecting a line IS loading it (and is
// the assignment this game remembers), and every edit is saved into it as it
// happens -- profiles-concept.md v2, decision 3.
//
// The decisions live in PanelConfig.h's pure helpers (labels, filter,
// validation, status text) so tests can hold them; this file draws and calls
// the config layer.
//
// Thread safety: drawn from SettingsOverlay_AddLayer() on the steamcompmgr
// thread, same as PanelDisplay.cpp/PanelShaders.cpp -- see PanelDisplay.cpp's
// file-level comment for the full argument. The CRUD calls are synchronous
// file writes from that thread, on purpose: a button press followed by a
// directory re-read is the 2026-09-05 "restart to see a new profile" lesson.
#include "PanelConfig.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <unordered_map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Clipboard/ClipboardSync.h"
#include "Config/ConfigManager.h"
#include "Config/ThemeDefaults.h"
#include "Config/ProfileExport.h"
#include "UI/AutoScale.h"
#include "UI/Registry.h"
#include "UI/Tokens.h"
#include "UI/Controls.h"   // controls::DeferToRelease(), the modals' atoms
#include "UI/Colors.h"
#include "Notifications.h"
#include "Palette.h"
#include "Fonts.h"
#include "../SettingsOverlay.h"
#include "steamcompmgr.hpp"   // force_repaint()

#include "imgui.h"

namespace gamescope
{
	namespace
	{
		// ---- Appearance: global.json's `overlay` ------------------------
		// Unlike the other panels, this keeps its own cached
		// config::Settings -- see EnsureGeneralSettingsLoaded()'s comment
		// for why these fields can't reuse the EnsureConfigLoaded()+
		// ResolvedSettings() pattern (overlay.* is global.json-only, never
		// routed into a profile).
		bool s_bGeneralSettingsLoaded = false;
		config::Settings s_GeneralSettings;

		// overlay.* is process-level/global.json-only (ConfigSchema.h's own
		// comment on OverlaySettings) -- deliberately config::LoadGlobal(),
		// never config::ResolvedSettings(): a profile never carries
		// `overlay`. Reloaded on every config generation bump like every
		// other panel (2026-09-07). The old "nothing outside this area can
		// make s_GeneralSettings stale" claim was false: the Cursor area
		// and the notification placement write the same `overlay` object
		// from their own copies, and this copy was written back whole --
		// one Cursor write undid nine of this area's fields, and this
		// area's next write undid the Cursor's (settings-audit 2026-09-07).
		// config::EnqueueGlobalWrite() now merges per field, so a stale
		// copy cannot clobber; the reload keeps the read side honest and
		// matches the merge's bookkeeping, which a bump clears.
		// LoadGlobal() serves the in-process mirror, so this is cheap.
		uint64_t s_ulGeneralLoadedGeneration = 0;
		void EnsureGeneralSettingsLoaded()
		{
			const uint64_t ulGeneration = config::ConfigGeneration();
			if ( s_bGeneralSettingsLoaded && ulGeneration == s_ulGeneralLoadedGeneration )
				return;
			s_GeneralSettings = config::LoadGlobal();
			s_ulGeneralLoadedGeneration = ulGeneration;
			s_bGeneralSettingsLoaded = true;
		}

		// Pushes the fields Widgets.cpp/Shell.cpp read live (display scale,
		// window transparency) into gamescope::palette::g_LiveTheme,
		// notification_scale/
		// opacity_notifications into gamescope::Notifications::g_LiveTheme
		// (Notifications.cpp's own consumer, wired the same way -- see that
		// file's Notifications.h comment), and background_blur/
		// background_darkening into gamescope::g_BackgroundLiveTheme
		// (SettingsOverlay.cpp's own consumer -- see SettingsOverlay.h's
		// comment) so every change is visible the very next frame -- the
		// task's own "must take effect live, not on restart" requirement.
		// Persisting the value here (below) still happens either way.
		void PushLiveTheme()
		{
			auto &live = gamescope::palette::g_LiveTheme;
			const auto &o = s_GeneralSettings.overlay;
			using O = config::OverlaySettings;
			live.flDisplayScale = ui::UserScale( o.ui_scale, o.display_scale, live.flAutoScale );
			live.flWindowOpacity = config::ThemeValue( o, &O::window_opacity );
			live.flOutsideMargin = config::ThemeValue( o, &O::outside_margin );

			// NOTE (2026-08-24, D27): this function no longer runs on every
			// tick of a UI-scale drag. `overlay.display_scale`'s setter now
			// defers its whole apply -- this push included -- to the frame
			// after the drag ends (see that setter), so the paragraph below
			// describes a one-frame bridge between the committed value and
			// the atlas re-bake, not a per-tick preview. The division is
			// still exactly right for that bridge, and is still needed for
			// every non-drag write (arrow keys, the reset chip,
			// `overlay_e2_set`, a config reload).
			//
			// Issue #54: FontGlobalScale folds on top of whatever this
			// context's atlas is *currently* baked at (Fonts.cpp's Load()'s
			// own comment on UpdateCurrentFontSize()), not on top of a fixed
			// 1.0x baseline -- so assigning o.display_scale here directly
			// only previews correctly the very first time a context is ever
			// scaled away from the compiled-in 1.0x default. On every later
			// drag the atlas is already baked at whatever the *previous*
			// release left it at (say 1.5x), so this same per-tick
			// assignment stacks the live drag value on top of that leftover
			// baked scale instead of replacing it: dragging from a 1.5x
			// atlas back down to 1.0x renders every implicit-size text call
			// (ImGui::Text()/Checkbox()/etc -- most of this UI; explicit-
			// size AddText() calls read DisplayScale() directly and are
			// unaffected) at a stuck 1.5x for the whole drag, then snaps to
			// the true 1.0x the instant DrawDisplayScaleSlider()'s
			// RebuildAll() re-bakes on release -- the reported "drastic
			// jump". Dividing out gamescope::fonts::BuiltScale() here keeps
			// the preview's implicit-size text tracking the live value the
			// same linear way Widgets.cpp/Chrome.cpp's DisplayScale()-driven
			// geometry already does (that path was already correct -- only
			// this text path was compounding), so RebuildAll()'s later
			// re-bake (and its own FontGlobalScale reset to 1.0, Fonts.cpp's
			// Load()) lands on the exact value the preview already showed:
			// no jump. BuiltScale() never returns 0, so this division is
			// always safe.
			//
			// GUARDED (P3b): every legacy caller of this function runs from
			// inside an ImGui frame, but `overlay.display_scale` is now a
			// registered row, and a registration's setter is also reachable
			// from `overlay_e2_set` -- which runs on the CONSOLE thread,
			// where there is no ImGui context at all. Unguarded, that is an
			// assert in ImGui::GetIO() and the compositor dies; it did.
			//
			// Skipping the write there is not a compromise: this line is
			// purely the live DRAG PREVIEW described above, and a console
			// write is not a drag. The value still reaches the UI, because
			// live.flDisplayScale below is what the kit reads, and
			// fonts::RebuildAll() re-bakes the atlas properly (it already
			// tolerates a null current context by design -- see Fonts.cpp).
			if ( ImGui::GetCurrentContext() != nullptr )
				ImGui::GetIO().FontGlobalScale = gamescope::palette::DisplayScale() / gamescope::fonts::BuiltScale();

			// Issue #37: hue-only accent picker. Regenerates every
			// kAccent*/Accent() token (Palette.h/.cpp) from the new hue --
			// must run after live.flAccentHue is set, same ordering as
			// Chrome.cpp's EnsureLiveThemeLoaded().
			live.flAccentHue = config::ThemeValue( o, &O::accent_hue );
			gamescope::palette::UpdateAccentFamily();

			auto &liveNotif = gamescope::Notifications::g_LiveTheme;
			ui::SetAnimations( ui::AnimationsFromId( o.animations ) );

			liveNotif.flScale = ui::UserScale( o.toast_scale, o.notification_scale, live.flAutoScale );
			liveNotif.flOpacity = config::ThemeValue( o, &O::opacity_notifications );

			auto &liveBackground = gamescope::g_BackgroundLiveTheme;
			liveBackground.flBlur = config::ThemeValue( o, &O::background_blur );
			liveBackground.flDarkening = config::ThemeValue( o, &O::background_darkening );
		}

		// overlay.* is process-level, never profile-routed (see
		// EnsureGeneralSettingsLoaded()'s comment) -- so this always writes
		// straight to global.json, unlike every other panel's QueueSave(),
		// which goes through config::EnqueueRoutedWrite() into the session
		// profile.
		void QueueGeneralSave()
		{
			PushLiveTheme();
			config::EnqueueGlobalWrite( s_GeneralSettings );
		}

		// Every theme-defaulted float of this area is written here: a value the
		// user sets is remembered as chosen, the row's reset forgets it again.
		void StoreOverlayFloat( float config::OverlaySettings::*pField, float flValue )
		{
			EnsureGeneralSettingsLoaded();
			if ( ui::IsResetting() )
				config::ResetThemeValue( s_GeneralSettings.overlay, pField );
			else
				config::SetThemeValue( s_GeneralSettings.overlay, pField, flValue );
		}

		// Everything a UI-scale change actually COSTS, in one place: the live
		// theme push (which reflows every rect in the overlay), the disk
		// write, and the font-atlas re-bake request.
		//
		// Split out of the setter so the drag can defer the WHOLE of it. An
		// earlier, smaller fix -- deferring only the re-bake -- would not have
		// helped: `palette::g_LiveTheme.flDisplayScale` is what every rect in
		// the kit multiplies by, so leaving that live still slides the track
		// out from under the pointer, which is the thing the user could not
		// aim at.
		//
		// #51's rule is untouched: this only REQUESTS the re-bake.
		// fonts::PumpRequestedRebuild() performs it at the top of the render
		// thread's next frame, so no atlas is ever swapped mid-frame, and this
		// call is safe from the console thread too.
		void ApplyDisplayScale()
		{
			QueueGeneralSave();
			gamescope::fonts::RequestRebuild( gamescope::palette::DisplayScale() );
		}

		// =================================================================
		//  Profiles
		// =================================================================
		// ---- the cached directory read ------------------------------------
		// ListProfiles() is blocking directory I/O, so it is read once per
		// change, never per frame: the config generation covers everything
		// the config layer does (select, CRUD, reset), s_nListDirty covers
		// what only this file knows about (the filter switch).
		struct ProfilesCache
		{
			bool                              bLoaded = false;
			uint64_t                          ulGeneration = 0;
			uint32_t                          nDirty = 0;
			std::vector<config::ProfileMeta>  all;
			std::vector<size_t>               visible;
			std::vector<ui::ListItem>         items;
			std::vector<std::string>          inheritNames;   // "None" + generals
		};
		// The Inherits dropdown's option labels. Refreshed ONLY inside
		// BuildProfilesArea(), never by EnsureProfilesLoaded(): an Entry's
		// Options keep pszLabel pointers into these strings, and a cache
		// refresh mid-frame (a setter's own re-read) would otherwise free
		// them under a Choice drawn later that same frame. The area rebuilds
		// on the same triggers the cache refreshes on, so the two cannot
		// drift for more than the frame in which the change happened.
		std::vector<std::string> s_InheritLabels;
		std::vector<ui::Option>  s_InheritOptions;
		ProfilesCache s_Profiles;
		uint32_t      s_nListDirty = 0;

		bool FilterOtherGames()
		{
			EnsureGeneralSettingsLoaded();
			return s_GeneralSettings.overlay.profiles_filter_other_games;
		}

		void EnsureProfilesLoaded()
		{
			const uint64_t ulGen = config::ConfigGeneration();
			if ( s_Profiles.bLoaded && s_Profiles.ulGeneration == ulGen && s_Profiles.nDirty == s_nListDirty )
				return;
			s_Profiles.bLoaded      = true;
			s_Profiles.ulGeneration = ulGen;
			s_Profiles.nDirty       = s_nListDirty;

			s_Profiles.all     = config::ListProfiles();
			s_Profiles.visible = panelconfig::VisibleProfiles( s_Profiles.all, FilterOtherGames(),
				config::SessionAppId(), config::SessionProfile() );

			const bool bOverride = config::SessionProfileOverride().has_value();
			s_Profiles.items.clear();
			for ( size_t i : s_Profiles.visible )
			{
				const config::ProfileMeta &m = s_Profiles.all[ i ];
				s_Profiles.items.push_back( ui::ListItem{ panelconfig::ListName( m ), panelconfig::ListTag( m ),
					panelconfig::ListSecondary( m, config::SessionProfile(), bOverride ) } );
			}

			s_Profiles.inheritNames = panelconfig::InheritOptionNames( s_Profiles.all );
		}

		// The session profile's metadata, from the cache; a profile the
		// directory read did not find (a race with an external delete) still
		// yields a usable general meta named after the session.
		config::ProfileMeta SessionMeta()
		{
			EnsureProfilesLoaded();
			for ( const config::ProfileMeta &m : s_Profiles.all )
				if ( m.name == config::SessionProfile() )
					return m;
			config::ProfileMeta m;
			m.name = config::SessionProfile();
			return m;
		}

		std::string SessionBadge()
		{
			return panelconfig::SessionBadge( SessionMeta(), config::SessionProfileOverride().has_value() );
		}

		// Rebuild input for the dynamic area: which rows exist (the
		// Inherits row only for a game profile) and what the dropdown offers
		// both follow the profile set, which the generation and the dirty
		// counter together track.
		uint64_t ProfilesHash()
		{
			return ( config::ConfigGeneration() + 1 ) * 1315423911ull ^ (uint64_t)s_nListDirty;
		}

		void Toast( const std::string &s, Notifications::Kind eKind = Notifications::Kind::Info )
		{
			Notifications::Show( s, eKind );
		}

		// Selecting a line: the one action the list has. Loads the profile
		// and remembers it for this game (config::SelectProfile), which is
		// why there is no Load button -- and clears a `--profile` override,
		// so selecting the override's own line turns it into the assignment.
		void SelectVisible( int nIndex )
		{
			EnsureProfilesLoaded();
			if ( nIndex < 0 || nIndex >= (int)s_Profiles.visible.size() )
				return;
			const std::string sName = s_Profiles.all[ s_Profiles.visible[ (size_t)nIndex ] ].name;
			if ( sName == config::SessionProfile() && !config::SessionProfileOverride() )
				return;
			if ( config::SelectProfile( sName ) )
			{
				Toast( "Now editing '" + sName + "'" );
				force_repaint();
			}
		}

		// ---- the modals -----------------------------------------------------
		// A modal body's rows are ordinary rows, so a LABEL is the same thing
		// a sheet row draws for itself via SplitLabelZone() -- one call, and
		// the modal gets the sheet's own label column.
		ui::RowCtx LabeledRow( ui::ModalBodyCtx &ctx, const char *pszLabel )
		{
			ui::RowCtx row = ui::ModalNextRow( ctx );
			ImRect rcLabel, rcValue;
			row.SplitLabelZone( 0.0f, &rcLabel, &rcValue );
			ui::DrawText( rcLabel, ui::TypeRole::Label, ui::Col( ui::Role::TextLabel ), pszLabel );
			return row;
		}

		// One line of prose in a modal body -- the Delete prompt, an error.
		void ModalLine( ui::ModalBodyCtx &ctx, const char *pszText, ui::Role eRole )
		{
			const ImRect rc = ui::ModalNextBlock( ctx, ui::Px( ui::tok::kControlH ) );
			ui::DrawText( rc, ui::TypeRole::Body, ui::Col( eRole ), pszText );
		}

		enum class FormKind { Create, Copy, Edit };

		// The Create / Copy / Edit form. One state, one body: the three
		// differ only in what they are prefilled with and which config call
		// the primary makes. Errors stay INLINE -- the modal stays open with
		// the typed fields intact (ModalSpec::fnValidate), never a toast.
		struct Form
		{
			FormKind    eKind = FormKind::Create;
			std::string sSubject;        // the profile Copy/Edit acts on
			bool        bGame = false;
			std::string sAppId, sName;
			std::string sAutoName;       // Create: the name last filled in from the GameID
			bool        bEditingAppId = false, bEditingName = false;
			std::string sNameError, sAppIdError, sOpError;
			std::string sCreatedName;    // set by fnValidate for fnPrimary
		};
		Form s_Form;

		float FormRows()
		{
			float fl = s_Form.bGame ? 3.0f : 2.0f;
			if ( !s_Form.sNameError.empty() ) fl += 1.0f;
			if ( !s_Form.sAppIdError.empty() ) fl += 1.0f;
			if ( !s_Form.sOpError.empty() ) fl += 1.0f;
			return fl;
		}

		void DrawFormBody( ui::ModalBodyCtx &ctx )
		{
			Form &f = s_Form;
			ui::controls::Switch( LabeledRow( ctx, "Game specific" ), "gamespecific", &f.bGame );
			// Create only: the name follows the GameID until the user types one
			// (never while the name field has the keyboard).
			if ( f.eKind == FormKind::Create && !f.bEditingName )
				if ( std::optional<std::string> o = panelconfig::CreateAutoName(
					     f.bGame, f.sAppId, f.sName, f.sAutoName, s_Profiles.all ) )
					f.sName = f.sAutoName = *o;
			if ( f.bGame )
			{
				ui::controls::Text( LabeledRow( ctx, "GameID" ), "gameid", &f.sAppId, &f.bEditingAppId,
				                    "app id", f.sAppIdError.empty() ? nullptr : f.sAppIdError.c_str() );
				if ( !f.sAppIdError.empty() )
					ModalLine( ctx, f.sAppIdError.c_str(), ui::Role::WarnText );
			}
			ui::controls::Text( LabeledRow( ctx, f.eKind == FormKind::Edit ? "Profile name" : "New profile name" ),
			                    "name", &f.sName, &f.bEditingName, "name",
			                    f.sNameError.empty() ? nullptr : f.sNameError.c_str() );
			if ( !f.sNameError.empty() )
				ModalLine( ctx, f.sNameError.c_str(), ui::Role::WarnText );
			if ( !f.sOpError.empty() )
				ModalLine( ctx, f.sOpError.c_str(), ui::Role::WarnText );
		}

		// The primary press: check the fields, then ask the config layer.
		// Either refusal is written into the form and keeps the modal open.
		bool FormValidate()
		{
			Form &f = s_Form;
			EnsureProfilesLoaded();
			const panelconfig::FormCheck check = panelconfig::CheckProfileForm(
				f.bGame, f.sAppId, f.sName, s_Profiles.all,
				f.eKind == FormKind::Edit ? f.sSubject : std::string() );
			f.sNameError  = check.sNameError;
			f.sAppIdError = check.sAppIdError;
			f.sOpError.clear();
			if ( !check.ok() )
				return false;

			const config::ProfileMeta session = SessionMeta();
			config::ProfileMeta meta;
			if ( f.eKind == FormKind::Edit )
			{
				for ( const config::ProfileMeta &m : s_Profiles.all )
					if ( m.name == f.sSubject )
						meta = m;
			}
			meta.name = check.sName;
			meta.kind = f.bGame ? config::ProfileKind::Game : config::ProfileKind::General;
			if ( f.bGame )
			{
				meta.app_id = check.sAppId;
				// The running game's title, when the id is the running game's.
				if ( config::SessionAppId() && *config::SessionAppId() == check.sAppId &&
				     config::SessionGameName() != check.sAppId )
					meta.game_name = config::SessionGameName();
				if ( f.eKind != FormKind::Edit )
				{
					// A new child of the general profile in play (Create), or
					// of what the source inherits (Copy of a game profile) /
					// the source itself (Copy of a general one).
					if ( f.eKind == FormKind::Create )
						meta.inherits = panelconfig::NewGameInherits( session );
					else
					{
						for ( const config::ProfileMeta &m : s_Profiles.all )
							if ( m.name == f.sSubject )
								meta.inherits = m.kind == config::ProfileKind::Game ? m.inherits : m.name;
					}
					if ( meta.inherits == meta.name )
						meta.inherits.clear();
				}
			}
			else
			{
				meta.app_id.clear();
				meta.game_name.clear();
				meta.inherits.clear();
			}

			config::ProfileOp op;
			switch ( f.eKind )
			{
				case FormKind::Create: op = config::CreateProfile( meta ); break;
				case FormKind::Copy:   op = config::CopyProfile( f.sSubject, meta ); break;
				case FormKind::Edit:   op = config::EditProfileMeta( f.sSubject, meta ); break;
			}
			if ( !op )
			{
				f.sOpError = op.error;
				return false;
			}
			f.sCreatedName = meta.name;
			return true;
		}

		void FormPrimary()
		{
			const Form f = s_Form;
			s_nListDirty++;
			switch ( f.eKind )
			{
				case FormKind::Create:
				case FormKind::Copy:
					// A new profile is selected straight away -- the user
					// made it to use it -- with the one toast that says so.
					config::SelectProfile( f.sCreatedName );
					Toast( ( f.eKind == FormKind::Create ? "Created '" : "Copied to '" ) + f.sCreatedName + "'" );
					break;
				case FormKind::Edit:
					Toast( "Saved '" + f.sCreatedName + "'" );
					break;
			}
			force_repaint();
		}

		void OpenForm( FormKind eKind )
		{
			if ( ui::IsModalOpen() )
				return;
			EnsureProfilesLoaded();
			const config::ProfileMeta session = SessionMeta();
			const std::optional<std::string> &oAppId = config::SessionAppId();

			s_Form = Form{};
			s_Form.eKind    = eKind;
			s_Form.sSubject = session.name;
			switch ( eKind )
			{
				case FormKind::Create:
					s_Form.bGame  = false;
					s_Form.sAppId = oAppId ? *oAppId : std::string();
					break;
				case FormKind::Copy:
					s_Form.bGame  = session.kind == config::ProfileKind::Game;
					s_Form.sAppId = !session.app_id.empty() ? session.app_id : ( oAppId ? *oAppId : std::string() );
					break;
				case FormKind::Edit:
					s_Form.bGame  = session.kind == config::ProfileKind::Game;
					s_Form.sAppId = !session.app_id.empty() ? session.app_id : ( oAppId ? *oAppId : std::string() );
					s_Form.sName  = session.name;
					break;
			}

			ui::ModalSpec spec;
			switch ( eKind )
			{
				case FormKind::Create: spec.sTitle = "Create profile";           spec.sPrimaryLabel = "Create"; break;
				case FormKind::Copy:   spec.sTitle = "Copy '" + session.name + "'"; spec.sPrimaryLabel = "Copy";   break;
				case FormKind::Edit:   spec.sTitle = "Edit '" + session.name + "'"; spec.sPrimaryLabel = "Save";   break;
			}
			spec.flMinBodyRows = FormRows();
			spec.fnBody     = DrawFormBody;
			spec.fnValidate = FormValidate;
			spec.fnPrimary  = FormPrimary;
			ui::OpenModal( std::move( spec ) );
		}

		// Delete: a question, the consequence for its children, and a
		// danger-tinted primary. The last profile's Delete verb is disabled
		// before this is ever reached (DeleteBlocker), so the modal never
		// has to refuse for that reason; a config-layer refusal is still
		// shown inline.
		std::string s_sDeleteError;

		void OpenDelete()
		{
			if ( ui::IsModalOpen() )
				return;
			EnsureProfilesLoaded();
			const config::ProfileMeta session = SessionMeta();
			const size_t nChildren = panelconfig::CountChildren( s_Profiles.all, session.name );
			s_sDeleteError.clear();

			ui::ModalSpec spec;
			spec.sTitle         = "Delete '" + session.name + "'?";
			spec.sPrimaryLabel  = "Delete";
			spec.bPrimaryDanger = true;
			spec.flMinBodyRows  = nChildren ? 2.0f : 1.0f;
			const std::string sChildren = panelconfig::DeleteChildrenLine( nChildren );
			spec.fnBody = [ sChildren ]( ui::ModalBodyCtx &ctx )
			{
				ModalLine( ctx, "Are you sure?", ui::Role::TextBody );
				if ( !sChildren.empty() )
					ModalLine( ctx, sChildren.c_str(), ui::Role::TextMeta );
				if ( !s_sDeleteError.empty() )
					ModalLine( ctx, s_sDeleteError.c_str(), ui::Role::WarnText );
			};
			const std::string sName = session.name;
			spec.fnValidate = [ sName ]
			{
				const config::ProfileOp op = config::DeleteProfile( sName );
				if ( !op )
				{
					s_sDeleteError = op.error;
					return false;
				}
				return true;
			};
			spec.fnPrimary = [ sName ]
			{
				s_nListDirty++;
				Toast( "Deleted '" + sName + "'" );
				force_repaint();
			};
			ui::OpenModal( std::move( spec ) );
		}

		std::string DeleteReason()
		{
			EnsureProfilesLoaded();
			return panelconfig::DeleteBlocker( s_Profiles.all.size() );
		}

		// =================================================================
		//  Export / Import (2026-11-07) -- settings as JSON TEXT through
		//  the clipboard, no files. superdoc/features/profile-export.md.
		//  Every decision is a panelconfig:: function (PanelConfig.h); this
		//  half draws the two dialogs and calls config::profile_export.
		// =================================================================
		namespace pe = config::profile_export;

		// Set by PanelConfig_RegisterAreas(); the registry outlives the shell.
		const ui::Registry *s_pRegistry = nullptr;

		const std::vector<panelconfig::TreeRow> &TreeRowList()
		{
			static const std::vector<panelconfig::TreeRow> s = panelconfig::TreeRows( pe::Groups() );
			return s;
		}

		// Config key -> the row's label, from the registry. A row's id is
		// usually its key; an explicit Key() is added too. Built per diff
		// recompute (a change, never per frame); a key nobody labels is
		// shown as the key.
		std::unordered_map<std::string, std::string> BuildLabelMap()
		{
			std::unordered_map<std::string, std::string> m;
			if ( !s_pRegistry )
				return m;
			for ( size_t a = 0; a < s_pRegistry->AreaCount(); ++a )
			{
				const ui::Area &area = s_pRegistry->AreaAt( a );
				for ( size_t i = 0; i < area.EntryCount(); ++i )
				{
					const ui::Entry &e = area.EntryAt( i );
					if ( !e.ConfigKey().empty() )
						m.emplace( e.ConfigKey(), e.Title() );
					m.emplace( e.Id(), e.Title() );
					for ( size_t j = 0; j < e.ParamCount(); ++j )
					{
						const ui::Parameter &p = e.ParamAt( j );
						if ( !p.ConfigKey().empty() )
							m.emplace( p.ConfigKey(), p.Title() );
						m.emplace( p.Id(), p.Title() );
					}
				}
			}
			return m;
		}

		bool ClipboardSyncOn()
		{
			return gamescope::g_bClipboardSyncEnabled.load( std::memory_order_relaxed );
		}

		// A 20-unit line of Meta text in a modal body (the notes under and
		// above the panes).
		void MetaLine( ui::ModalBodyCtx &ctx, const std::string &s, ui::Role eRole )
		{
			const ImRect rc = ui::ModalNextBlock( ctx, ui::Px( 20.0f ) );
			ui::DrawText( rc, ui::TypeRole::Meta, ui::Col( eRole ), s.c_str() );
		}

		// Both dialogs say it when the desktop clipboard cannot reach gamescope.
		void ClipboardOffNote( ui::ModalBodyCtx &ctx, bool bExport )
		{
			if ( ClipboardSyncOn() )
				return;
			if ( bExport )
			{
				MetaLine( ctx, "Clipboard sync is off, so this copy stays inside Gamescope-Ritz and the desktop", ui::Role::TextMeta );
				MetaLine( ctx, "will not see it. Turn it on in Settings > System > Clipboard sync.", ui::Role::TextMeta );
			}
			else
			{
				MetaLine( ctx, "Clipboard sync is off, so the desktop clipboard does not reach gamescope.", ui::Role::TextMeta );
				MetaLine( ctx, "Paste only sees text copied inside it. Turn it on in Settings > System > Clipboard sync.", ui::Role::TextMeta );
			}
		}

		float ClipboardNoteRows()
		{
			return ClipboardSyncOn() ? 0.0f : 40.0f / ui::tok::kRowH;
		}

		// How many Meta columns fit `flWidthPx` (Meta is monospaced, so the
		// wrap is exact).
		size_t MetaColumns( float flWidthPx )
		{
			const float flCh = ui::MeasureText( ui::TypeRole::Meta, "M" ).x;
			return flCh > 0.0f ? (size_t)std::max( 8.0f, flWidthPx / flCh ) : 40;
		}

		// The selection tree both dialogs draw into a pane box. Rows: a parent
		// (checkbox with Off/On/Mixed), its children indented under it, a
		// child's note muted under its label. `pUsable` null = all usable.
		// The keyboard cursor `nCursor` is the dialog's own (the overlay never
		// enables ImGui nav): Up/Down/Home/End step it, Space toggles the row
		// it is on; `bKeys` is false while a text field has the keyboard.
		// Returns true when a tick changed.
		bool DrawSelectionTree( const ImRect &rcBox, const char *pszId, pe::GroupSet &ticked,
		                        const pe::GroupSet *pUsable, int &nCursor, bool bKeys )
		{
			const pe::GroupSet *pU = pUsable;
			const auto &groups = pe::Groups();
			const auto &rows = TreeRowList();
			const std::vector<bool> enabled = panelconfig::TreeRowEnabled( groups, rows, pU );

			bool bScroll = false;
			if ( bKeys )
			{
				using Nav = ui::controls::ListBoxNav;
				bool bNav = true;
				Nav eNav = Nav::Down;
				if      ( ImGui::IsKeyPressed( ImGuiKey_DownArrow, true ) ) eNav = Nav::Down;
				else if ( ImGui::IsKeyPressed( ImGuiKey_UpArrow,   true ) ) eNav = Nav::Up;
				else if ( ImGui::IsKeyPressed( ImGuiKey_Home,      false ) ) eNav = Nav::Home;
				else if ( ImGui::IsKeyPressed( ImGuiKey_End,       false ) ) eNav = Nav::End;
				else bNav = false;
				if ( bNav )
				{
					const int nNext = panelconfig::TreeCursorStep( enabled, nCursor, eNav );
					if ( nNext != nCursor )
					{
						nCursor = nNext;
						bScroll = true;
					}
				}
			}

			bool bChanged = false;
			ui::ModalPane pane = ui::ModalPaneBegin( rcBox, pszId );
			if ( pane.bOpen )
			{
				for ( size_t i = 0; i < rows.size(); ++i )
				{
					const panelconfig::TreeRow &r = rows[ i ];
					const pe::ExportGroup *pGroup = r.bParent ? nullptr : &groups[ (size_t)r.nGroup ];
					const bool bNote = pGroup && !pGroup->note.empty();
					const float flBoxH = ui::tok::kControlH;
					const ImRect rcRow = ui::ModalPaneNextRow( pane, bNote ? flBoxH + 16.0f : flBoxH );
					ImRect rcHit( rcRow.Min.x, rcRow.Min.y, rcRow.Max.x, rcRow.Min.y + ui::Px( flBoxH ) );
					if ( !r.bParent )
						rcHit.Min.x += ui::Px( ui::tok::kXL );

					char szId[ 24 ];
					snprintf( szId, sizeof( szId ), "r%zu", i );
					const bool bKeyFocus = bKeys && nCursor == (int)i;
					bool bClicked = false;
					if ( r.bParent )
					{
						ui::controls::CheckState e = panelconfig::TreeParentState( groups, r.sParent, ticked, pU );
						bClicked = ui::controls::CheckboxAt( rcHit, szId, &e, r.sParent.c_str(), !enabled[ i ], bKeyFocus );
						if ( bClicked )
							panelconfig::TreeClickParent( groups, r.sParent, ticked, pU );
					}
					else
					{
						ui::controls::CheckState e = panelconfig::TreeChildState( ticked, pGroup->id );
						bClicked = ui::controls::CheckboxAt( rcHit, szId, &e, pGroup->label.c_str(), !enabled[ i ], bKeyFocus );
						if ( bClicked )
							panelconfig::TreeClickChild( ticked, pGroup->id, pU );
						if ( bNote )
						{
							const ImRect rcNote( rcHit.Min.x + ui::Px( ui::tok::kXS + 16.0f + ui::tok::kM ),
							                     rcHit.Max.y - ui::Px( 4.0f ), rcRow.Max.x - ui::Px( ui::tok::kS ),
							                     rcRow.Max.y );
							ui::DrawText( rcNote, ui::TypeRole::Meta, ui::Col( ui::Role::TextMeta ), pGroup->note.c_str() );
						}
					}
					if ( bClicked )
					{
						nCursor  = (int)i;
						bChanged = true;
					}
					if ( bScroll && nCursor == (int)i )
						ImGui::ScrollToBringRectIntoView( ImGui::GetCurrentWindow(), rcRow );
				}
			}
			ui::ModalPaneEnd( pane );
			return bChanged;
		}

		// ---- Export -------------------------------------------------------
		struct ExportState
		{
			config::ProfileMeta      meta;                       // the profile exported: the session's
			bool                     bOffersInherited = false;   // an inheriting game profile
			ui::controls::CheckState eResolved = ui::controls::CheckState::On;
			pe::GroupSet             ticked;
			int                      nCursor = -1;
			std::string              sPreview;
			bool                     bPreviewOk = true;
			bool                     bPreviewDirty = true;
			size_t                   nCopiedGroups = 0;
		};
		ExportState s_Export;

		bool ExportResolved()
		{
			return s_Export.eResolved == ui::controls::CheckState::On;
		}

		// The preview is recomputed on a change only: it reads the profile
		// from disk.
		void RefreshExportPreview()
		{
			ExportState &x = s_Export;
			if ( !x.bPreviewDirty )
				return;
			x.bPreviewDirty = false;
			const pe::ExportResult r = pe::ExportSettings( x.meta.name, x.ticked, ExportResolved() );
			x.bPreviewOk = r.ok;
			x.sPreview   = r.ok ? r.text : r.error;
		}

		float ExportBodyRows()
		{
			float fl = ( 22.0f + 360.0f + ui::tok::kM ) / ui::tok::kRowH + ClipboardNoteRows();
			if ( s_Export.bOffersInherited )
				fl += ( ui::tok::kRowH + 40.0f ) / ui::tok::kRowH;
			return fl;
		}

		void DrawExportBody( ui::ModalBodyCtx &ctx )
		{
			ExportState &x = s_Export;
			ClipboardOffNote( ctx, /* bExport */ true );

			const char *apszTitles[ 2 ] = { "What to export", "Preview" };
			const ui::ModalPaneRowLayout lay = ui::ModalPaneRow( ctx, apszTitles, 2, 400.0f, 360.0f );
			if ( DrawSelectionTree( lay.rcBox[ 0 ], "extree", x.ticked, nullptr, x.nCursor,
			                        !ImGui::IsAnyItemActive() ) )
				x.bPreviewDirty = true;

			if ( x.bOffersInherited )
			{
				const ui::RowCtx row = LabeledRow( ctx, "Include inherited values" );
				if ( ui::controls::Checkbox( row, "resolved", &x.eResolved ) )
					x.bPreviewDirty = true;
				const std::string sParent = x.meta.inherits;
				MetaLine( ctx, "Ticked: every value is written, so the file works without '" + sParent + "'.",
				          ui::Role::TextMeta );
				MetaLine( ctx, "Unticked: only what this profile changes from '" + sParent + "'.", ui::Role::TextMeta );
			}

			RefreshExportPreview();
			ui::controls::TextMultiline( lay.rcBox[ 1 ], "expreview", &x.sPreview, /* bReadOnly */ true,
			                             nullptr, !x.bPreviewOk );
		}

		// The press: copy, or refuse and stay open. The toast comes after the
		// dialog closes (fnPrimary).
		bool ExportValidate()
		{
			ExportState &x = s_Export;
			if ( !panelconfig::ExportPrimaryEnabled( x.ticked ) )
				return false;
			const pe::ExportResult r = pe::ExportSettings( x.meta.name, x.ticked, ExportResolved() );
			if ( !r.ok )
			{
				Toast( r.error.empty() ? std::string( "Could not export" ) : r.error, Notifications::Kind::Error );
				return false;
			}
			ui::controls::ClipboardWrite( r.text );
			x.nCopiedGroups = x.ticked.size();
			return true;
		}

		void OpenExport()
		{
			if ( ui::IsModalOpen() )
				return;
			EnsureProfilesLoaded();
			s_Export = ExportState{};
			s_Export.meta             = SessionMeta();
			s_Export.bOffersInherited = panelconfig::ExportOffersInherited( s_Export.meta );
			s_Export.ticked           = pe::DefaultTicks();

			ui::ModalSpec spec;
			spec.sTitle            = "Export '" + s_Export.meta.name + "'";
			spec.sPrimaryLabel     = "Copy to clipboard";
			spec.flWidthBase       = 900.0f;
			spec.bCloseOnBackdrop  = true;
			spec.flMinBodyRows     = ExportBodyRows();
			spec.fnBody            = DrawExportBody;
			spec.fnPrimaryEnabled  = []{ return panelconfig::ExportPrimaryEnabled( s_Export.ticked ); };
			spec.fnValidate        = ExportValidate;
			spec.fnPrimary         = []{ Toast( panelconfig::ExportToast( s_Export.nCopiedGroups ) ); force_repaint(); };
			ui::OpenModal( std::move( spec ) );
		}

		// ---- Import -------------------------------------------------------
		struct ImportDest
		{
			std::string       name;
			bool              bNew = false;
			pe::DiffResult    diff;
			std::vector<std::string> labels;
		};

		struct ImportState
		{
			// The source: pasted text, or the export of one profile. `sText` is
			// what is parsed; `sPaste` is only what the paste field holds.
			int                  nSource = 0;            // 0 = Paste JSON, 1 = From profile
			std::string          sPaste;
			std::string          sText;
			std::string          sSrcText;               // the picked profile's export
			std::string          sSrcError;
			int                  nSrc = -1;              // the list's cursor, -1 = none picked
			std::string          sSrcName;
			std::vector<ui::controls::ListBoxItem> srcItems;
			ImRect               rcSrcList;              // empty unless the list is shown

			pe::ParsedExport     parsed;
			bool                 bBlank = true;       // nothing (but whitespace) pasted yet
			pe::GroupSet         ticked, usable;
			int                  nCursor = -1;

			std::vector<config::ProfileMeta> existing;   // the destinations after "+ New profile"
			std::vector<std::string> destLabel, destTag, destSecondary;
			std::vector<ui::controls::ListBoxItem> destItems;
			int                  nDest = 0;              // the list's cursor; 0 = "+ New profile"
			std::vector<bool>    destSel;                // the selected rows; [0] alone = a new profile
			ImRect               rcDestList;
			std::string          sNewName;
			bool                 bEditingName = false;
			bool                 bNameTouched = false;

			std::vector<ImportDest>  dests;              // the Changes, one per selected row
			bool                     bDiffDirty = true;
			std::string              sError;             // the last refusal
			std::vector<pe::ApplyResult> results;
		};
		ImportState s_Import;

		bool ImportValid()          { return !s_Import.bBlank && s_Import.parsed.valid; }
		bool ImportIsNew()          { return !s_Import.destSel.empty() && s_Import.destSel[ 0 ]; }
		std::string ImportNameOf( int nIdx )
		{
			const ImportState &i = s_Import;
			return nIdx == 0 ? i.sNewName : i.existing[ (size_t)nIdx - 1 ].name;
		}
		// The selected rows, ascending.
		std::vector<int> ImportDestIdx()
		{
			std::vector<int> out;
			for ( size_t n = 0; n < s_Import.destSel.size(); ++n )
				if ( s_Import.destSel[ n ] )
					out.push_back( (int)n );
			return out;
		}
		pe::GroupSet ImportTicks()  { return panelconfig::TicksWithin( s_Import.ticked, s_Import.usable ); }
		std::string ImportNameError()
		{
			return panelconfig::ImportNameError( s_Import.sNewName, s_Import.existing );
		}
		bool ImportCanPress()
		{
			return panelconfig::ImportPrimaryEnabled( ImportValid(), ImportTicks(), ImportIsNew(),
			                                          ImportNameError().empty() );
		}

		// The source or its text changed: parse it, start the ticks and the new
		// name over.
		void ImportTextChanged()
		{
			ImportState &i = s_Import;
			i.bBlank = panelconfig::ImportTextBlank( i.sText );
			i.sError.clear();
			i.parsed = i.bBlank ? pe::ParsedExport{} : pe::ParseExport( i.sText );
			if ( ImportValid() )
			{
				i.usable = panelconfig::ImportUsable( i.parsed.groups_present );
				i.ticked = panelconfig::ImportInitialTicks( pe::Groups(), i.parsed.groups_present );
				if ( !i.bNameTouched )
					i.sNewName = panelconfig::ImportSuggestedName( i.parsed.profile, i.existing );
			}
			else
			{
				i.usable.clear();
				i.ticked.clear();
			}
			i.bDiffDirty = true;
		}

		// The mode or the picked profile changed: take the matching text.
		void ImportSourceChanged()
		{
			ImportState &i = s_Import;
			i.sText = i.nSource == 0 ? i.sPaste : i.sSrcText;
			ImportTextChanged();
		}

		// A profile was picked as the source: its export with every group and
		// the inherited values, in memory, through the same path as a paste.
		void ImportPickSource( int nIdx )
		{
			ImportState &i = s_Import;
			i.nSrc = nIdx;
			i.sSrcText.clear();
			i.sSrcError.clear();
			i.sSrcName.clear();
			if ( nIdx >= 0 && (size_t)nIdx < i.existing.size() )
			{
				i.sSrcName = i.existing[ (size_t)nIdx ].name;
				pe::GroupSet all;
				for ( const pe::ExportGroup &g : pe::Groups() )
					all.insert( g.id );
				const pe::ExportResult r = pe::ExportSettings( i.sSrcName, all, /* bResolved */ true );
				if ( r.ok )
					i.sSrcText = r.text;
				else
					i.sSrcError = r.error.empty() ? std::string( "Could not read the profile" ) : r.error;
			}
			ImportSourceChanged();
		}

		// The Changes lines, recomputed on a change only: DiffImport() reads
		// each destination profile from disk.
		void RefreshImportDiff()
		{
			ImportState &i = s_Import;
			if ( !i.bDiffDirty )
				return;
			i.bDiffDirty = false;
			i.dests.clear();
			const pe::GroupSet ticks = ImportTicks();
			if ( !ImportValid() || ticks.empty() )
				return;
			const auto labels = BuildLabelMap();
			for ( int nIdx : ImportDestIdx() )
			{
				ImportDest d;
				d.name = ImportNameOf( nIdx );
				d.bNew = nIdx == 0;
				d.diff = pe::DiffImport( i.parsed, d.bNew ? std::string() : d.name, ticks );
				for ( const pe::DiffRow &r : d.diff.rows )
					d.labels.push_back( panelconfig::DiffLabel( r.key, [ &labels ]( const std::string &sKey )
					{
						auto it = labels.find( sKey );
						return it == labels.end() ? std::string() : it->second;
					} ) );
				i.dests.push_back( std::move( d ) );
			}
		}

		// The Source pane (top left): a Multiselector (Paste JSON | From
		// profile), then the paste field and Paste button, or the profile list.
		// The message sits under both; every strip is sized to its content.
		void DrawSourceBox( const ImRect &rcBox )
		{
			ImportState &i = s_Import;
			const float flPad = ui::Px( ui::tok::kS );
			const float flXS  = ui::Px( ui::tok::kXS );
			const float flLineH = ui::Px( 18.0f );

			// The Multiselector, ALWAYS segmented: ui::controls::Choice would
			// downgrade to a dropdown when cramped, and a modal cannot host the
			// Shell's dropdown popup, so that form would be dead here.
			{
				const ui::Option opts[ 2 ] = { { 0, "Paste JSON" }, { 1, "From profile" } };
				const ImRect rcSeg( rcBox.Min.x + flPad, rcBox.Min.y + flXS,
				                    rcBox.Max.x - flPad, rcBox.Min.y + flXS + ui::Px( ui::tok::kControlH ) );
				int nMode = i.nSource;
				if ( ui::controls::Segmented( rcSeg, "srcmode", &nMode, opts, 2 ) && nMode != i.nSource )
				{
					i.nSource = nMode;
					ImportSourceChanged();
				}
			}
			const float flHeadH = ui::Px( ui::tok::kControlH ) + flXS * 2.0f;
			const float flTop   = rcBox.Min.y + flHeadH;

			// The message: nothing while blank, the parse error in orange when
			// invalid, what was recognised when valid.
			std::string sMsg;
			ui::Role eRole = ui::Role::TextMeta;
			if ( i.nSource == 1 && i.nSrc < 0 )
				sMsg = "Pick the profile to copy settings from";
			else if ( i.nSource == 1 && !i.sSrcError.empty() )
			{
				sMsg  = i.sSrcError;
				eRole = ui::Role::WarnText;
			}
			else if ( !i.bBlank && !i.parsed.valid )
			{
				sMsg  = i.parsed.error;
				eRole = ui::Role::WarnText;
			}
			else if ( ImportValid() )
			{
				if ( i.nSource == 1 )
					sMsg = panelconfig::ImportSourceMessage( i.sSrcName, i.parsed.groups_present.size() );
				else
					sMsg = "Export of '" + ( i.parsed.profile.empty() ? std::string( "?" ) : i.parsed.profile ) + "': " +
						std::to_string( i.parsed.groups_present.size() ) + ( i.parsed.groups_present.size() == 1 ? " group" : " groups" );
			}

			const bool  bPaste = i.nSource == 0;
			const float flChipW = ui::MeasureText( ui::TypeRole::Meta, "Paste" ).x + ui::Px( ui::tok::kVerbPadX ) * 2.0f;
			const float flTextW = rcBox.GetWidth() - flPad * 2.0f - ( bPaste ? flChipW + flPad : 0.0f );
			const std::vector<std::string> lines = panelconfig::WrapWords( sMsg, MetaColumns( flTextW ) );
			const size_t nLines = std::min<size_t>( lines.size(), 3 );
			// Strip height: the chip or the message lines, whichever is taller,
			// plus padding; none at all for an empty message without the chip.
			float flStripH = flLineH * (float)nLines;
			if ( bPaste )
				flStripH = std::max( flStripH, ui::Px( ui::tok::kControlH ) );
			if ( flStripH > 0.0f )
				flStripH += flXS * 2.0f;
			const ImRect rcMain( rcBox.Min.x, flTop, rcBox.Max.x, rcBox.Max.y - flStripH );
			const ImRect rcStrip( rcBox.Min.x, rcMain.Max.y, rcBox.Max.x, rcBox.Max.y );

			i.rcSrcList = ImRect();
			float flMsgRight = rcBox.Max.x - flPad;
			if ( bPaste )
			{
				const bool bChanged = ui::controls::TextMultiline( rcMain, "pastejson", &i.sPaste, false,
					"Paste the exported JSON here", !i.bBlank && !i.parsed.valid );
				const ImRect rcChip( rcStrip.Max.x - flPad - flChipW, rcStrip.Min.y + flXS,
				                     rcStrip.Max.x - flPad, rcStrip.Min.y + flXS + ui::Px( ui::tok::kControlH ) );
				const ui::controls::VerbSpec spec{ "Paste", ui::controls::Intent::Neutral, true };
				bool bPasted = false;
				if ( ui::controls::VerbStrip( rcChip, "pastebtn", &spec, 1 ) == 0 )
				{
					i.sPaste = ui::controls::ClipboardRead();
					bPasted = true;
				}
				if ( bChanged || bPasted )
					ImportSourceChanged();
				flMsgRight = rcChip.Min.x - flPad;
			}
			else
			{
				i.rcSrcList = rcMain;
				int nSel = i.nSrc;
				const ui::controls::ListBoxResult res = ui::controls::ListBox( rcMain, "srclist", &nSel,
					i.srcItems.data(), i.srcItems.size(), 10 );
				if ( res.bChanged && nSel != i.nSrc )
					ImportPickSource( nSel );
			}

			for ( size_t n = 0; n < nLines; ++n )
			{
				const float y = rcStrip.Min.y + flXS + flLineH * (float)n;
				ui::DrawText( ImRect( rcStrip.Min.x + flPad, y, flMsgRight, y + flLineH ),
				              ui::TypeRole::Meta, ui::Col( eRole ), lines[ n ].c_str() );
			}
		}

		// Destination (top right): the multi-select list, then a name field
		// when new, else a line saying where it imports.
		void DrawDestinationBox( const ImRect &rcBox )
		{
			ImportState &i = s_Import;
			const float flPad   = ui::Px( ui::tok::kS );
			const bool  bNew    = ImportIsNew();
			const std::string sErr = bNew ? ImportNameError() : std::string();
			const float flNoteH = ui::Px( 18.0f + ui::tok::kXS * 2.0f );
			// Below the list: the Name row (+ the error line only when there is
			// one), or one note line.
			const float flBelow = bNew ? ui::Px( ui::tok::kRowH ) + ( sErr.empty() ? 0.0f : flNoteH ) : flNoteH;
			const ImRect rcList( rcBox.Min.x, rcBox.Min.y, rcBox.Max.x, rcBox.Max.y - flBelow );
			i.rcDestList = rcList;

			int nSel = i.nDest;
			const ui::controls::ListBoxResult res = ui::controls::ListBox( rcList, "destlist", &nSel,
				i.destItems.data(), i.destItems.size(), 10, &i.destSel, /* nExclusive */ 0 );
			if ( res.bChanged || nSel != i.nDest )
			{
				i.nDest      = nSel;
				i.bDiffDirty = true;
				i.sError.clear();
			}

			const ImRect rcRow( rcBox.Min.x + flPad, rcList.Max.y, rcBox.Max.x - flPad, rcList.Max.y + ui::Px( ui::tok::kRowH ) );
			if ( bNew )
			{
				const ui::Lane lane = ui::Lane::ForColumn( rcRow.GetWidth() / std::max( ui::Scale(), 0.01f ) );
				const ui::RowCtx row = ui::RowCtx::ForRow( lane, rcRow.Min.x, rcRow.Min.y );
				ImRect rcLabel, rcValue;
				row.SplitLabelZone( 0.0f, &rcLabel, &rcValue );
				ui::DrawText( rcLabel, ui::TypeRole::Label, ui::Col( ui::Role::TextLabel ), "Name" );
				if ( ui::controls::Text( row, "newname", &i.sNewName, &i.bEditingName, "name" ) )
				{
					i.bNameTouched = true;
					i.bDiffDirty   = true;
					i.sError.clear();
				}
				if ( !sErr.empty() )
				{
					const ImRect rcNote( rcRow.Min.x, rcRow.Max.y, rcRow.Max.x, rcRow.Max.y + flNoteH );
					ui::DrawText( rcNote, ui::TypeRole::Meta, ui::Col( ui::Role::WarnText ), sErr.c_str() );
				}
			}
			else
			{
				std::vector<std::string> names;
				for ( int nIdx : ImportDestIdx() )
					names.push_back( ImportNameOf( nIdx ) );
				const ImRect rcNote( rcBox.Min.x + flPad, rcList.Max.y, rcBox.Max.x - flPad, rcBox.Max.y );
				ui::DrawText( rcNote, ui::TypeRole::Meta, ui::Col( ui::Role::TextMeta ),
				              panelconfig::ImportTargetLine( names ).c_str() );
			}
		}

		// Changes (bottom right): per destination a headline, the backup note,
		// skipped, then the lines. One destination reads as it always did.
		void DrawChangesBox( const ImRect &rcBox )
		{
			ImportState &i = s_Import;
			ui::ModalPane pane = ui::ModalPaneBegin( rcBox, "changes" );
			if ( pane.bOpen )
			{
				const float flPad = ui::Px( ui::tok::kS );
				const size_t nCols = MetaColumns( pane.rcInner.GetWidth() - flPad * 2.0f );
				auto Lines = [ & ]( const std::string &s, ui::Role eRole, const std::string &sIndent = {} )
				{
					for ( const std::string &sLine : panelconfig::WrapWords( s, nCols, sIndent ) )
					{
						ImRect rc = ui::ModalPaneNextRow( pane, 18.0f );
						rc.Min.x += flPad;
						rc.Max.x -= flPad;
						ui::DrawText( rc, ui::TypeRole::Meta, ui::Col( eRole ), sLine.c_str() );
					}
				};

				if ( !ImportValid() )
					Lines( "Nothing to show yet.", ui::Role::TextMeta );
				else if ( ImportTicks().empty() )
					Lines( "Tick a group to see what would change.", ui::Role::TextMeta );
				else
				{
					RefreshImportDiff();
					const bool bMany = i.dests.size() > 1;
					auto Unknown = [ & ]()
					{
						if ( i.parsed.unknown_count > 0 )
							Lines( panelconfig::UnknownLine( i.parsed.unknown_count ), ui::Role::WarnText );
					};
					if ( bMany )
					{
						if ( !i.sError.empty() )
							Lines( i.sError, ui::Role::WarnText );
						Unknown();
					}
					for ( size_t d = 0; d < i.dests.size(); ++d )
					{
						const ImportDest &dst = i.dests[ d ];
						if ( bMany && d > 0 )
							ui::ModalPaneNextRow( pane, 8.0f );
						Lines( panelconfig::ChangesSummary( dst.bNew, dst.name, dst.diff.count ),
						       ui::Role::TextPrimary );
						if ( !dst.bNew && dst.diff.count > 0 )
							Lines( panelconfig::ImportBackupNote( dst.name ), ui::Role::TextMeta );
						if ( !bMany && !i.sError.empty() )
							Lines( i.sError, ui::Role::WarnText );
						if ( !dst.diff.skipped_keys.empty() )
							Lines( panelconfig::UnreadableLine( dst.diff.skipped_keys.size() ), ui::Role::WarnText );
						if ( !bMany )
							Unknown();
						for ( size_t n = 0; n < dst.diff.rows.size(); ++n )
							Lines( panelconfig::DiffLine( dst.diff.rows[ n ], dst.labels[ n ] ), ui::Role::TextBody, "  " );
					}
				}
			}
			ui::ModalPaneEnd( pane );
		}

		void DrawImportBody( ui::ModalBodyCtx &ctx )
		{
			ImportState &i = s_Import;
			ClipboardOffNote( ctx, /* bExport */ false );

			const char *apszTop[ 2 ] = { "Source", "Destination" };
			const ui::ModalPaneRowLayout top = ui::ModalPaneRow( ctx, apszTop, 2, 400.0f, 250.0f );
			DrawSourceBox( top.rcBox[ 0 ] );
			DrawDestinationBox( top.rcBox[ 1 ] );

			const char *apszBottom[ 2 ] = { "What to import", "Changes" };
			const ui::ModalPaneRowLayout bot = ui::ModalPaneRow( ctx, apszBottom, 2, 400.0f, 270.0f );
			const ImVec2 vMouse = ImGui::GetIO().MousePos;
			const bool bKeys = !ImGui::IsAnyItemActive() && !i.rcDestList.Contains( vMouse ) &&
			                   !i.rcSrcList.Contains( vMouse );
			if ( DrawSelectionTree( bot.rcBox[ 0 ], "imtree", i.ticked, &i.usable, i.nCursor, bKeys ) )
			{
				i.bDiffDirty = true;
				i.sError.clear();
			}
			DrawChangesBox( bot.rcBox[ 1 ] );
		}

		// The press: the last gate before ApplyImport. Every destination is
		// checked first and nothing is written unless all pass; a refusal keeps
		// the dialog open with the reason inline and as a toast.
		bool ImportValidate()
		{
			ImportState &i = s_Import;
			i.sError.clear();
			i.results.clear();
			if ( !ImportCanPress() )
				return false;
			const std::vector<int> idx = ImportDestIdx();
			const pe::GroupSet ticks = ImportTicks();
			const panelconfig::MultiApplyOutcome out = panelconfig::ApplyToAll( idx.size(),
				[ & ]( size_t n )
				{
					return pe::CheckImport( i.parsed, ImportNameOf( idx[ n ] ), idx[ n ] == 0, ticks );
				},
				[ & ]( size_t n )
				{
					const pe::ApplyResult r = pe::ApplyImport( i.parsed, ImportNameOf( idx[ n ] ), idx[ n ] == 0, ticks );
					if ( !r.success )
						return r.error.empty() ? std::string( "Could not import" ) : r.error;
					i.results.push_back( r );
					return std::string();
				} );
			if ( !out.ok )
			{
				i.sError = panelconfig::ImportFailure( idx.size(), out.nWritten, ImportNameOf( idx[ out.nFailedAt ] ),
				                                       out.error );
				Toast( i.sError, Notifications::Kind::Error );
				i.bDiffDirty = true;
				if ( out.nWritten > 0 )
					s_nListDirty++;
				return false;
			}
			return true;
		}

		void ImportDone()
		{
			const ImportState &i = s_Import;
			// ApplyImport bumped the config generation when it wrote an existing
			// profile (so every panel reloads, and the live-apply hook pushes the
			// values when it is the session's); a new profile is only listed.
			if ( i.results.size() == 1 )
				Toast( panelconfig::ImportToast( i.results[ 0 ].destination, ImportIsNew(), i.results[ 0 ].applied,
				                                 i.results[ 0 ].skipped + i.results[ 0 ].unknown ) );
			else
			{
				int nApplied = 0, nSkipped = 0;
				for ( const pe::ApplyResult &r : i.results )
				{
					nApplied += r.applied;
					nSkipped += r.skipped + r.unknown;
				}
				Toast( panelconfig::ImportToastMulti( i.results.size(), nApplied, nSkipped ) );
			}
			s_nListDirty++;
			force_repaint();
		}

		void OpenImport()
		{
			if ( ui::IsModalOpen() )
				return;
			EnsureProfilesLoaded();
			s_Import = ImportState{};
			ImportState &i = s_Import;
			i.existing = s_Profiles.all;
			i.destLabel.push_back( "+ New profile" );
			i.destTag.push_back( {} );
			i.destSecondary.push_back( {} );
			for ( const config::ProfileMeta &m : i.existing )
			{
				i.destLabel.push_back( panelconfig::ListName( m ) );
				i.destTag.push_back( panelconfig::ListTag( m ) );
				i.destSecondary.push_back( panelconfig::ListSecondary( m, {}, false ) );
			}
			// Built after the strings are final: the items point into them.
			for ( size_t n = 0; n < i.destLabel.size(); ++n )
				i.destItems.push_back( ui::controls::ListBoxItem{
					i.destLabel[ n ].c_str(),
					i.destTag[ n ].empty() ? nullptr : i.destTag[ n ].c_str(),
					i.destSecondary[ n ].empty() ? nullptr : i.destSecondary[ n ].c_str() } );
			// The source list: the same labels, without "+ New profile".
			for ( size_t n = 1; n < i.destItems.size(); ++n )
				i.srcItems.push_back( i.destItems[ n ] );
			i.destSel.assign( i.destItems.size(), false );
			i.destSel[ 0 ] = true;
			i.sNewName = panelconfig::ImportSuggestedName( {}, i.existing );

			ui::ModalSpec spec;
			spec.sTitle           = "Import settings";
			spec.sPrimaryLabel    = "Import";
			spec.flWidthBase      = 900.0f;
			spec.bCloseOnBackdrop = true;
			spec.flMinBodyRows    = ( 22.0f * 2.0f + 250.0f + 270.0f + ui::tok::kM * 2.0f ) / ui::tok::kRowH + ClipboardNoteRows();
			spec.fnBody           = DrawImportBody;
			spec.fnPrimaryEnabled = ImportCanPress;
			spec.fnValidate       = ImportValidate;
			spec.fnPrimary        = ImportDone;
			ui::OpenModal( std::move( spec ) );
		}

		// ---- the Inherits dropdown --------------------------------------------
		void SetInherits( int nOption )
		{
			EnsureProfilesLoaded();
			config::ProfileMeta meta = SessionMeta();
			if ( meta.kind != config::ProfileKind::Game )
				return;
			if ( nOption < 0 || nOption >= (int)s_Profiles.inheritNames.size() )
				return;
			const std::string sParent = nOption == 0 ? std::string() : s_Profiles.inheritNames[ (size_t)nOption ];
			if ( sParent == meta.inherits )
				return;
			meta.inherits = sParent;
			const config::ProfileOp op = config::EditProfileMeta( meta.name, meta );
			if ( !op )
			{
				// The one Profiles control that is not a modal; the refusal
				// still has to be seen somewhere, and this row has no field
				// to sit beside.
				Toast( op.error, Notifications::Kind::Error );
				return;
			}
			s_nListDirty++;
			force_repaint();
		}

		// ---- the area ----------------------------------------------------------
		void BuildProfilesArea( ui::Area &a )
		{
			EnsureProfilesLoaded();
			const config::ProfileMeta session = SessionMeta();

			// See s_InheritLabels: the labels an Entry points at live here,
			// and only a rebuild -- which frees the old Entry first -- may
			// replace them.
			s_InheritLabels = s_Profiles.inheritNames;
			s_InheritOptions.clear();
			for ( size_t i = 0; i < s_InheritLabels.size(); ++i )
				s_InheritOptions.push_back( ui::Option{ (int)i, s_InheritLabels[ i ].c_str() } );

			a.Card( "Saved profiles", { "profiles.list", "profiles.inherits", "profiles.filter" } );
			a.Group( "Profiles" );

			a.Composite( "profiles.list", "Profiles", ui::CompositeKind::List,
				ui::AnyBind::Of<int>(
					[]{
						EnsureProfilesLoaded();
						return panelconfig::VisibleIndexOf( s_Profiles.all, s_Profiles.visible,
							config::SessionProfile() );
					},
					[]( int n ) { SelectVisible( n ); } ) )
				.Items( []{ EnsureProfilesLoaded(); return s_Profiles.items; } )
				.ListAction( "Create", []{ OpenForm( FormKind::Create ); } )
				.ListAction( "Copy",   []{ OpenForm( FormKind::Copy ); } )
				.ListAction( "Edit",   []{ OpenForm( FormKind::Edit ); } )
				.ListAction( "Delete", OpenDelete, /* bDanger */ true, DeleteReason )
				.ListActionRow2( "Export", OpenExport )
				.ListActionRow2( "Import", OpenImport )
				.Short( "Click a profile to use it. Every change is saved into it at once. Create, Copy, "
				        "Edit, Delete and Export act on the chosen one, Import adds pasted settings." )
				.Help( "Every saved profile. Selecting one loads it and makes it this game's profile -- "
				       "every change you make afterwards is saved straight into it. Game profiles are "
				       "marked [Game] and may inherit a general profile's values. Create, Copy, Edit, Delete "
				       "and Export act on the selected profile; Import adds pasted settings to a new or an "
				       "existing profile." )
				.Keywords( "profile profiles list select load save use apply restore per-game this game "
				           "override game general create copy edit delete rename inherit inherits export import share clipboard json" )
				.Live( "count", []{
					EnsureProfilesLoaded();
					return ui::Fact{ "profiles", std::to_string( s_Profiles.all.size() ) + " on disk, " +
						std::to_string( s_Profiles.visible.size() ) + " shown" };
				} )
				.Live( "file", []{
					return ui::Fact{ "file", config::ProfilePath( config::SessionProfile() ) };
				} )
				.Live( "dir", []{
					return ui::Fact{ "profiles directory", config::ProfilesDir() };
				} );

			// A general profile inherits nothing: the row is hidden, and the search leads to the list.
			const bool bGame = session.kind == config::ProfileKind::Game;
			a.Choice( "profiles.inherits", "Inherits",
				ui::AnyBind::Of<int>(
					[]{
						EnsureProfilesLoaded();
						return panelconfig::InheritIndex( s_Profiles.inheritNames, SessionMeta().inherits );
					},
					SetInherits ),
				s_InheritOptions.data(), s_InheritOptions.size() )
				// Dropdown, not segmented (2026-09-06, user feedback: "The
				// inheritance selector should be a dropdown. Not multiple
				// buttons."). The option set is every saved general
				// profile -- user-created and unbounded, not a fixed
				// handful of words -- exactly ui-design-guide.md's
				// Dropdown-vs-segmented rule for when to force this.
				.Dropdown()
				.Brief( "Where all other values come from" )
				.Short( "Only what you change here is stored, everything else follows this profile. None "
				        "keeps a full copy." )
				.Help( "The general profile this game profile takes its values from. Only what you "
				       "change here is stored in this profile; everything else follows the parent as "
				       "it changes. None makes it stand alone with a full copy of the values." )
				.ShownWhen( [ bGame ]{ return bGame; } )
				.LeadsTo( "profiles.list" )
				.Keywords( "inherits inherit parent base general profile" );

			a.Switch( "profiles.filter", "Filter game profiles",
				ui::AnyBind::Of<bool>(
					[]{ return FilterOtherGames(); },
					[]( bool b )
					{
						EnsureGeneralSettingsLoaded();
						s_GeneralSettings.overlay.profiles_filter_other_games = b;
						QueueGeneralSave();
						s_nListDirty++;
					} ) )
				.Brief( "Hides the profiles of other games" )
				.Short( "On: general profiles and this game's own. Off: every game's." )
				.Help( "On, the list shows only general profiles and this game's own. Off, it shows "
				       "every game's profiles too." )
				.Key( "overlay.profiles_filter_other_games" )
				.Default( config::OverlaySettings{}.profiles_filter_other_games )
				.Keywords( "filter game profiles show hide other games list" );
		}

		// ---- Appearance -------------------------------------------------
		// Every row here writes global.json unconditionally, which is why
		// this area's badge reads "global only" whatever profile the session
		// edits. That routing rule predates E2 (see
		// EnsureGeneralSettingsLoaded) and is unchanged.
		ui::AnyBind BindOverlayFloat( float config::OverlaySettings::*pField )
		{
			return ui::AnyBind::Of<float>(
				[ pField ]() -> float
				{
					EnsureGeneralSettingsLoaded();
					return config::ThemeValue( s_GeneralSettings.overlay, pField );
				},
				[ pField ]( float flValue )
				{
					StoreOverlayFloat( pField, flValue );
					QueueGeneralSave();
				} );
		}

		float UserScaleNow()
		{
			EnsureGeneralSettingsLoaded();
			return ui::UserScale( s_GeneralSettings.overlay.ui_scale, s_GeneralSettings.overlay.display_scale,
				palette::AutoScale() );
		}

		// A Choice whose value is stored as one of a few words (anything else reads as the default).
		constexpr const char *kCompactModeKeys[] = { "auto", "disabled", "enabled" };
		constexpr ui::Option kCompactModeOptions[] = { { 0, "Auto" }, { 1, "Disabled" }, { 2, "Enabled" } };
		constexpr const char *kColorPickerKeys[] = { "simple", "rgba", "hsva" };
		constexpr ui::Option kColorPickerOptions[] = {
			{ 0, "Simple", "One field, quick" }, { 1, "RGBA", "Red, green, blue" }, { 2, "HSVA", "Hue, saturation, brightness" } };

		ui::AnyBind TextChoiceBind( std::string config::OverlaySettings::*pField, const char *const ( &keys )[ 3 ] )
		{
			return ui::AnyBind::Of<int>(
				[ pField, &keys ]
				{
					EnsureGeneralSettingsLoaded();
					const auto Index = [ & ]( const std::string &s )
					{ return int( std::find( std::begin( keys ), std::end( keys ), s ) - std::begin( keys ) ); };
					const int n = Index( s_GeneralSettings.overlay.*pField );
					return n < 3 ? n : Index( config::OverlaySettings{}.*pField );
				},
				[ pField, &keys ]( int n )
				{
					EnsureGeneralSettingsLoaded();
					s_GeneralSettings.overlay.*pField = keys[ std::clamp( n, 0, 2 ) ];
					QueueGeneralSave();
				} );
		}

		void BuildAppearanceArea( ui::Area &a )
		{
			a.Card( "Theme", { "overlay.accent_hue", "overlay.display_scale", "overlay.outside_margin", "overlay.animations", "overlay.color_picker" } );
			a.Card( "Layout", { "overlay.compact_mode", "overlay.rail_one_open", "overlay.separator_lines" } );
			a.Card( "Window", { "overlay.window_opacity", "overlay.background_blur", "overlay.background_darkening" }, 1 );
			a.Card( "Notifications", { "overlay.startup_announce", "overlay.notification_scale", "overlay.opacity_notifications",
			                           "overlay.notification_placement", "notifications.muted", "notifications.test" }, 1 );

			a.Group( "Theme" );

			// SPEC §4.4's "Accent hue" composite: a 2-line band whose body is
			// the hue rail plus its eight preset swatches, and whose value
			// column reads a plain `218°`.
			//
			// This was issue #37's gradient control, which P3b had to
			// downgrade to a plain Slider because Kind::Composite rendered
			// nothing at the time -- the hue was still settable, but the
			// strip that shows WHICH hue, sampled from the real
			// OklchToImU32(), was gone. It is restored here, on the band, not
			// as a second bespoke widget: Controls.cpp's Rail() samples the
			// same accent math the legacy strip did, so the two cannot
			// disagree about what a hue looks like.
			a.Composite( "overlay.accent_hue", "Accent colour", ui::CompositeKind::Hue,
				ui::AnyBind::Of<float>(
					[]{ EnsureGeneralSettingsLoaded(); return config::ThemeValue( s_GeneralSettings.overlay, &config::OverlaySettings::accent_hue ); },
					[]( float flHue )
					{
						StoreOverlayFloat( &config::OverlaySettings::accent_hue, flHue );
						// QueueGeneralSave() pushes the live theme before it
						// enqueues the write, so every accent token is
						// recomputed on the same frame the rail moves --
						// which is what makes the band's own swatches, and
						// the rest of the overlay, follow the drag.
						QueueGeneralSave();
					} ) )
				.Picture( ui::PictureKind::Menu )
				.Brief( "For all that is on" )
				.Short( "Colours everything that is on. Any colour stays easy to read." )
				.Help( "Changes the overlay's accent colour -- sliders, toggles and highlights all "
				       "follow it. Pick any colour; it's always kept easy to read." )
				.Key( "overlay.accent_hue" )
				.Range( 0.0f, 360.0f )
				.Default( config::ThemeDefault( &config::OverlaySettings::accent_hue ) )
				.Unit( "deg" )
				.Keywords( "accent colour hue theme tint" );

			a.Slider( "overlay.display_scale", "UI scale",
				ui::AnyBind::Of<float>(
					[]{ EnsureGeneralSettingsLoaded(); return UserScaleNow(); },
					[]( float flScale )
					{
						EnsureGeneralSettingsLoaded();
						s_GeneralSettings.overlay.ui_scale = flScale;

						// The STORED value always moves immediately, so the
						// row's own readout tracks the pointer and the user
						// can see what they are about to get. Only the APPLY
						// waits.
						//
						// APPLY ON RELEASE (the user, 2026-08-24: "The UI
						// scale should update, when the slider is released.
						// Otherwise, it is almost impossible, to adjust.").
						// This is the one setting in the product whose value
						// decides the geometry of the control editing it, so
						// a live apply moves the track out from under the
						// pointer mid-drag.
						//
						// NO PREVIEW DURING THE DRAG, deliberately. A preview
						// is exactly what the user was complaining about --
						// and the preview path was also #54's whole bug
						// surface: FontGlobalScale multiplies on top of the
						// *baked* atlas scale rather than 1.0, so a naive
						// per-tick preview drifts, and the BuiltScale()
						// division that corrects it only has to be right
						// because the preview exists. Not previewing removes
						// the class instead of correcting it again.
						//
						// The value is read back from the settings struct
						// inside ApplyDisplayScale() rather than captured
						// here: a deferred callable that captured `flScale`
						// would apply whichever tick happened to queue it,
						// and the drag's LAST tick is the one that should
						// land.
						if ( ui::IsPointerDragActive() )
						{
							ui::controls::DeferToRelease( []{ ApplyDisplayScale(); } );
							return;
						}
						ApplyDisplayScale();
					} ) )
				.Picture( ui::PictureKind::Menu )
				.Brief( "Text and controls here" )
				.Short( "Text and controls in this menu, the window keeps its size. 1.00x already follows "
				        "the size of your screen." )
				.Help( "Makes the text and controls in this menu bigger or smaller. The window keeps its "
				       "size. Turn it up if things are hard to read, or down to fit more on screen. 1.00x "
				       "already follows the size of your screen." )
				.Key( "overlay.ui_scale" )
				.Range( 0.5f, 2.0f )
				.Step( 0.05f )       // 31 positions: 0.50x, 0.55x, ... 2.00x
				.Default( config::OverlaySettings{}.display_scale )
				.Unit( "x" )
				.Keywords( "scale ui size dpi zoom display_scale font atlas" );

			// Animations (2026-12-24): one switch over every animation of the
			// overlay, the toasts and the launch announcement.
			static constexpr ui::Option kAnimations[] = {
				{ (int)ui::Animations::Full,    "Full" },
				{ (int)ui::Animations::Reduced, "Reduced" },
				{ (int)ui::Animations::Off,     "Off" },
			};
			a.Choice( "overlay.animations", "Animations",
				ui::AnyBind::Of<int>(
					[]{ EnsureGeneralSettingsLoaded(); return (int)ui::AnimationsFromId( s_GeneralSettings.overlay.animations ); },
					[]( int n )
					{
						EnsureGeneralSettingsLoaded();
						s_GeneralSettings.overlay.animations = ui::AnimationsId( (ui::Animations)std::clamp( n, 0, 2 ) );
						QueueGeneralSave();
					} ),
				kAnimations, std::size( kAnimations ) )
				.Picture( ui::PictureKind::Live )
				.Brief( "How much this menu moves" )
				.Short( "Reduced keeps short fades, nothing slides or grows. Off switches at once." )
				.Help( "How much the overlay moves. Reduced keeps short fades and drops everything that "
				       "slides or grows; Off switches at once." )
				.Default( (int)ui::Animations::Full )
				.Keywords( "animation motion reduce fade slide speed accessibility" );

			// Outside margin (the user, 2026-11-25): the Shell slab's gap to the
			// surface edge. Sits with UI scale because both size the window.
			// It resizes the window this very row sits in, so it applies on
			// release exactly like UI scale: the stored value (and so the
			// readout) follows the pointer, the live push and the write wait
			// (the slab is centred, so a live apply moves the track under
			// the pointer).
			a.Slider( "overlay.outside_margin", "Outside margin",
				ui::AnyBind::Of<float>(
					[]{ EnsureGeneralSettingsLoaded(); return config::ThemeValue( s_GeneralSettings.overlay, &config::OverlaySettings::outside_margin ); },
					[]( float flMargin )
					{
						StoreOverlayFloat( &config::OverlaySettings::outside_margin, flMargin );
						if ( ui::IsPointerDragActive() )
						{
							ui::controls::DeferToRelease( []{ QueueGeneralSave(); } );
							return;
						}
						QueueGeneralSave();
					} ) )
				.Brief( "Around this window" )
				.Short( "The space around this window. 0 % fills the screen." )
				.Help( "How much space is left between the settings window and the edge of the "
				       "screen, on each side. 0% fills the screen." )
				.Range( 0.0f, 25.0f )
				.Step( 0.5f )        // 51 positions: 0%, 0.5%, ... 25%
				.Default( config::ThemeDefault( &config::OverlaySettings::outside_margin ) )
				.Unit( "%" )
				.Keywords( "margin border edge size window inset padding outside" );

			// Notification scale used to hang off this row as a Param. It is
			// now a row of its own in the Notifications group below (the
			// user, 2026-08-24) -- it sizes the toasts, not the overlay, so
			// it belongs with the other toast settings rather than under a
			// slider it does not affect. The CONFIG KEY IS UNCHANGED
			// (overlay.notification_scale); this is a grouping change only.

			a.Choice( "overlay.color_picker", "Colour picker", TextChoiceBind( &config::OverlaySettings::color_picker, kColorPickerKeys ),
				kColorPickerOptions, std::size( kColorPickerOptions ) )
				.Brief( "For every colour here" )
				.Short( "How you pick a colour, everywhere in this menu. The number of a colour can always be "
				        "typed or pasted." )
				.Help( "How you pick a colour, for every colour in this menu. HSVA has one slider each for "
				       "hue, saturation and brightness, RGBA for red, green and blue. Simple is one field "
				       "with all colours: point at the one you want. Opacity has a slider of its own in "
				       "both, where a colour can be see-through, and the number of a colour can always be "
				       "typed or pasted. The same choice stands above every colour picker." )
				.Default( 2 )
				.Keywords( "colour color picker simple rgba hsva rgb hue saturation field slider hex" )
			.Picture( ui::PictureKind::ColorPicker );

			a.Group( "Layout" );

			a.Choice( "overlay.compact_mode", "Compact mode", TextChoiceBind( &config::OverlaySettings::compact_mode, kCompactModeKeys ),
				kCompactModeOptions, std::size( kCompactModeOptions ) )
				.Brief( "Hides these texts" )
				.Short( "Auto hides the short explanations where room runs out. Disabled always shows them, "
				        "Enabled always hides them." )
				.Help( "The short explanations below the names. Auto: a column hides them by itself when it "
				       "runs out of room. Disabled: they always stay, and a long page scrolls. Enabled: they "
				       "are hidden everywhere, so more settings fit on the screen. Select a setting to read "
				       "about it on the right." )
				.Default( 0 )
				.Keywords( "compact dense short explanations texts hide small space" )
			.Picture( ui::PictureKind::Menu );

			a.Switch( "overlay.rail_one_open", "One open category at a time",
				ui::AnyBind::Of<bool>(
					[]{ EnsureGeneralSettingsLoaded(); return s_GeneralSettings.overlay.rail_one_open; },
					[]( bool b ) { EnsureGeneralSettingsLoaded(); s_GeneralSettings.overlay.rail_one_open = b; QueueGeneralSave(); } ) )
				.Brief( "In the left column" )
				.Short( "On: opening a category closes the other one. Off: categories stay open until you "
				        "close them." )
				.Help( "For the left column. On: opening a category closes the one that was open. Off: "
				       "categories stay open until you close them." )
				.Default( config::OverlaySettings{}.rail_one_open )
				.Keywords( "category categories accordion left column rail open close one" )
			.Picture( ui::PictureKind::Menu );

			a.Switch( "overlay.separator_lines", "Separator lines",
				ui::AnyBind::Of<bool>(
					[]{ EnsureGeneralSettingsLoaded(); return s_GeneralSettings.overlay.separator_lines; },
					[]( bool b ) { EnsureGeneralSettingsLoaded(); s_GeneralSettings.overlay.separator_lines = b; QueueGeneralSave(); } ) )
				.Brief( "Between the settings" )
				.Help( "Draws a thin line between the settings of a card. Off: only the space between them "
				       "separates them." )
				.Default( config::OverlaySettings{}.separator_lines )
				.Keywords( "separator lines divider line between settings card" )
			.Picture( ui::PictureKind::Menu );

			a.Group( "Backdrop" );

			a.Slider( "overlay.background_blur", "Backdrop blur",
				BindOverlayFloat( &config::OverlaySettings::background_blur ) )
				.Brief( "The game behind it" )
				.Short( "Higher makes the game behind this window harder to see." )
				.Help( "Blurs the game behind the overlay while it's open. Higher makes the game "
				       "harder to see." )
				.Range( 0.0f, 1.0f )
				.Step( 0.05f )       // 21 positions across a 0..1 amount
				.Default( config::ThemeDefault( &config::OverlaySettings::background_blur ) )
				.Keywords( "blur backdrop frost background compositor" );

			a.Slider( "overlay.background_darkening", "Backdrop darkening",
				BindOverlayFloat( &config::OverlaySettings::background_darkening ) )
				.Brief( "The game behind it" )
				.Short( "Higher makes the text easier to read." )
				.Help( "Dims the game behind the overlay while it's open. Turn it up to make the "
				       "overlay's text easier to read." )
				.Range( 0.0f, 1.0f )
				.Step( 0.05f )       // 21 positions
				.Default( config::ThemeDefault( &config::OverlaySettings::background_darkening ) )
				.Keywords( "darken dim backdrop veil contrast background" );

			a.Group( "Transparency" );

			// requests-2026-09-06.md item 2: the three sliders that used to
			// live here (Window focused/unfocused, Dock) wrote
			// OverlaySettings::opacity_windows_focused/unfocused/opacity_dock
			// -- fields Chrome.cpp's multi-window era read and P5's dock/
			// panel-window deletion left with no reader at all (see
			// ConfigSchema.h and Palette.h's own removal notes). Deleted
			// rather than left dormant, same as dock_scale before them. This
			// one slider replaces all three: it is wired to something that
			// actually draws now -- Shell.cpp's slab background and
			// Inspector fill, via palette::WindowOpacity().
			a.Slider( "overlay.window_opacity", "Window transparency",
				BindOverlayFloat( &config::OverlaySettings::window_opacity ) )
				.Brief( "How solid this window is" )
				.Short( "Lower shows more of the game behind this window." )
				.Help( "How see-through the settings window is. Lower it to see more of the game "
				       "behind it." )
				.Range( 0.3f, 1.0f )
				.Step( 0.05f )       // 15 positions; every alpha default is on the grid
				.Default( config::ThemeDefault( &config::OverlaySettings::window_opacity ) )
				.Keywords( "opacity transparency window alpha see-through backdrop" );

			a.Slider( "overlay.opacity_notifications", "Notification transparency",
				BindOverlayFloat( &config::OverlaySettings::opacity_notifications ) )
				.Picture( ui::PictureKind::ToastPlacement )
				.Brief( "How solid messages are" )
				.Help( "How see-through pop-up notifications are." )
				.Range( 0.3f, 1.0f )
				.Step( 0.05f )       // 15 positions; every alpha default is on the grid
				.Default( config::ThemeDefault( &config::OverlaySettings::opacity_notifications ) )
				.Keywords( "opacity transparency notification toast alpha" );

			// requests-2026-09-08: ConfigSchema.h's overlay.startup_announce_
			// enabled had a comment claiming this tab already surfaced it as
			// a checkbox, when nothing did -- the static cross-check found
			// it as a schema field with no UI row. It genuinely is a useful
			// per-user preference (whether the launch toast plays at all),
			// so it earns the row the old comment already promised, rather
			// than just deleting the false claim. Its own group, not folded
			// into Notifications below: it isn't part of the toast system
			// Notifications.cpp owns (no Show() call, its own bespoke
			// SettingsOverlay.cpp draw path -- see fps-display.md's sibling
			// docs and SettingsOverlay.cpp's DrawStartupAnnounce()), so
			// "Mute notifications" must not appear to also affect it.
			a.Group( "Startup" );

			a.Switch( "overlay.startup_announce", "Startup announcement",
				ui::AnyBind::Of<bool>(
					[]{ EnsureGeneralSettingsLoaded(); return s_GeneralSettings.overlay.startup_announce_enabled; },
					[]( bool b )
					{
						EnsureGeneralSettingsLoaded();
						s_GeneralSettings.overlay.startup_announce_enabled = b;
						QueueGeneralSave();
					} ) )
				.Picture( ui::PictureKind::Live )
				.Brief( "Shows how to open this menu" )
				.Short( "Shows for a moment how to open this menu. Counts from the next start, for all "
				        "games." )
				.Help( "Plays a brief animated toast naming Gamescope-Ritz, with the Ctrl+Shift+O hint, "
				       "when it starts. Takes effect the next time it starts, not this session -- always "
				       "global." )
				.Key( "overlay.startup_announce_enabled" )
				.Default( config::OverlaySettings{}.startup_announce_enabled )
				.Keywords( "startup announce announcement toast splash launch hint" );

			// The Notifications group. THIS FILE OPENS IT, and
			// Notifications::RegisterRows() below adds the rest of its rows
			// without opening a second one -- Area::Group() is a band marker,
			// not a lookup, so calling it twice with the same name would draw
			// two identically-titled headers.
			//
			// Split this way because the two halves genuinely have different
			// owners: notification_scale is one more global-json overlay
			// field, bound and persisted exactly like every other row in this
			// area (BindOverlayFloat + QueueGeneralSave, which is also what
			// pushes it live into Notifications::g_LiveTheme). Re-binding it
			// inside Notifications.cpp would have made a SECOND writer of
			// global.json's overlay object, against this panel's own cached
			// s_GeneralSettings -- the stale-cache clobber that
			// EnqueueGlobalWrite()'s per-field merge closed on 2026-09-07
			// (see EnsureGeneralSettingsLoaded()'s comment).
			a.Group( "Notifications" );

			a.Slider( "overlay.notification_scale", "Notification scale",
				ui::AnyBind::Of<float>(
					[]{ EnsureGeneralSettingsLoaded();
						return ui::UserScale( s_GeneralSettings.overlay.toast_scale,
							s_GeneralSettings.overlay.notification_scale, palette::AutoScale() ); },
					[]( float fl ) { EnsureGeneralSettingsLoaded(); s_GeneralSettings.overlay.toast_scale = fl; QueueGeneralSave(); } ) )
				.Key( "overlay.toast_scale" )
				.Picture( ui::PictureKind::ToastPlacement )
				.Brief( "Size of messages" )
				.Short( "Only the messages, not the rest of the menu." )
				.Help( "Makes pop-up notifications bigger or smaller, without changing the size of "
				       "the rest of the overlay." )
				.Range( 0.5f, 2.0f )
				.Step( 0.05f )       // 21 positions
				.Default( config::OverlaySettings{}.notification_scale )
				.Unit( "x" )
				.Keywords( "notification toast scale size" );

			// The rest of the group. Registered from Notifications.cpp
			// because everything it binds to is file-static there -- see
			// Notifications.h's RegisterRows() comment.
			gamescope::Notifications::RegisterRows( a );

		}
	}

	// The switch is gone (2026-12-25): a drag with the right button shows the game.
	bool PanelConfig_PeekEnabled() { return true; }

	const config::OverlaySettings &PanelConfig_Overlay()
	{
		EnsureGeneralSettingsLoaded();
		return s_GeneralSettings.overlay;
	}

	void PanelConfig_SettleScales()
	{
		EnsureGeneralSettingsLoaded();
		config::OverlaySettings &o = s_GeneralSettings.overlay;
		bool bSave = false;
		// 1.0 needs no write: it converts to 1.0 whatever the factor is.
		if ( !o.ui_scale && o.display_scale != 1.0f )
		{
			o.ui_scale = ui::ConvertStoredScale( o.display_scale, palette::AutoScale() );
			bSave = true;
		}
		if ( !o.toast_scale && o.notification_scale != 1.0f )
		{
			o.toast_scale = ui::ConvertStoredScale( o.notification_scale, palette::AutoScale() );
			bSave = true;
		}
		if ( bSave )
			QueueGeneralSave();
	}

	void PanelConfig_RegisterAreas( ui::Registry &reg )
	{
		s_pRegistry = &reg;   // the Import dialog labels its Changes lines from it

		// ---- the session, registry-wide ---------------------------------
		// Every area's badge is the session profile unless it declares its
		// own (Appearance below), and every row's inherited / overridden
		// marker is answered here -- the one place that knows profiles.
		reg.DefaultBadge( SessionBadge );
		reg.Inheritance(
			[]{
				const std::optional<std::string> oParent = config::SessionProfileParent();
				return oParent ? *oParent : std::string();
			},
			[]( const std::string &sKey )
			{
				if ( !config::SessionProfileParent() || !config::IsSettingsKey( sKey ) )
					return ui::InheritState::Plain;
				return config::OverriddenKeys().count( sKey )
					? ui::InheritState::Overridden : ui::InheritState::Inherited;
			},
			[]( const std::string &sKey )
			{
				const bool bOk = config::ResetKeyToInherited( sKey );
				if ( bOk )
					force_repaint();
				return bOk;
			} );

		// ---- Profiles ------------------------------------------------
		ui::Area &profiles = reg.Add( "setup.profiles", "Profiles", ui::Section::Setup );
		profiles.Picture( ui::PictureKind::Live, true );
		profiles.Keywords( "profile preset game general inherits create copy edit delete named config per-game" );
		profiles.Summary( []{ return SessionMeta().name + " is in use, every change is saved at once"; } );
		profiles.Rebuilds( ProfilesHash, BuildProfilesArea );

		// ---- Appearance ----------------------------------------------
		// Not dynamic -- its row set is fixed. Built once, here.
		ui::Area &appearance = reg.Add( "setup.appearance", "Appearance", ui::Section::Setup );
		appearance.Picture( ui::PictureKind::Window, true );
		appearance.Keywords( "appearance theme accent hue scale opacity backdrop blur notification" );
		appearance.Summary( []{
			EnsureGeneralSettingsLoaded();
			char sz[ 96 ];
			std::snprintf( sz, sizeof( sz ), "Hue %.0f, %.0f %% opaque", palette::g_LiveTheme.flAccentHue,
				config::ThemeValue( s_GeneralSettings.overlay, &config::OverlaySettings::window_opacity ) * 100.0f );
			return std::string( sz );
		} );
		// Always global, whatever profile the session edits -- the one
		// routing rule the session cannot express.
		appearance.Badge( []{ return std::string( "global only" ); } );
		BuildAppearanceArea( appearance );

		reg.Report( []( ui::Area &a )
		{
			a.Facts( "profiles.status", "Profile",
				[]{
					return panelconfig::StatusSummary( SessionMeta(), config::SessionGameName(),
						config::SessionAppId(), config::SessionProfileOverride() );
				} )
				.Brief( "Where changes are saved" )
				.Short( "Where every change is saved." )
				.Help( "Which profile every change is saved into right now, what it inherits, and "
				       "which game this session belongs to." )
				.Keywords( "status editing session inherits launch option game" )
				.Live( "summary", []{
					return ui::Fact{ "status", panelconfig::StatusLong( SessionMeta(), config::SessionGameName(),
						config::SessionAppId(), config::SessionProfileOverride() ) };
				} )
				.Live( "editing", []{
					return ui::Fact{ "editing", panelconfig::ListLabel( SessionMeta() ) + " (" + config::SessionProfile() + ".json)" };
				} )
				.Live( "inherits", []{
					const std::optional<std::string> oParent = config::SessionProfileParent();
					return ui::Fact{ "inherits", oParent ? *oParent : std::string( "nothing -- a standalone profile" ) };
				} )
				.Live( "launch", []{
					const std::optional<std::string> &oOverride = config::SessionProfileOverride();
					return ui::Fact{ "launch option", oOverride ? *oOverride + " (this session only)" : std::string( "none" ) };
				} )
				.Live( "game", []{
					return ui::Fact{ "game", panelconfig::GameStatusFact( config::SessionGameName(), config::SessionAppId() ) };
				} );
		} );

		reg.Report( []( ui::Area &a )
		{
			a.Facts( "overlay.appearance_routing_facts", "Menu layer",
				[]{
					return std::string( "global.json always" );
				} )
				.Brief( "Where these settings are saved" )
				.Help( "Shows where these appearance settings are saved." )
				.Keywords( "appearance diagnostics global routing" )
				.Live( "routing", []{
					return ui::Fact{ "written to",
						"global.json always -- overlay appearance is process-level, so a per-game "
						"override does not apply to it" };
				} );
		} );

		reg.Report( []( ui::Area &a )
		{
			a.Facts( "overlay.appearance_atlas_facts", "Font atlas",
				[]{
					char sz[ 48 ];
					std::snprintf( sz, sizeof( sz ), "%.2fx", gamescope::fonts::BuiltScale() );
					return std::string( sz );
				} )
				.Brief( "Size of the font picture" )
				.Short( "The size the font is prepared at." )
				.Help( "Shows the scale the overlay's font atlas is currently baked at." )
				.Keywords( "appearance diagnostics atlas font scale" )
				.Live( "atlas", []{
					char sz[ 48 ];
					std::snprintf( sz, sizeof( sz ), "%.2fx", gamescope::fonts::BuiltScale() );
					return ui::Fact{ "font atlas baked at", sz };
				} );
		} );

		reg.Report( []( ui::Area &a )
		{
			a.Facts( "overlay.appearance_root_facts", "Config location",
				[]{
					return config::ConfigRoot();
				} )
				.Brief( "The folder of the settings" )
				.Short( "The folder these settings are saved in." )
				.Help( "Shows the directory these appearance settings are read from and written to." )
				.Keywords( "appearance diagnostics config directory root path" )
				.Live( "root", []{
					return ui::Fact{ "config directory", config::ConfigRoot() };
				} );
		} );
	}
}
