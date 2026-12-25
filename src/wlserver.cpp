#include <xkbcommon/xkbcommon-keysyms.h>
#define _GNU_SOURCE 1

#include <assert.h>
#include <stdlib.h>
#include <cinttypes>
#include <unistd.h>
#include <pthread.h>
#include <string.h>
#include <poll.h>
#include <fcntl.h>
#include <xf86drm.h>
#include <sys/eventfd.h>

#include <linux/input-event-codes.h>

#include <X11/extensions/XTest.h>
#include <xkbcommon/xkbcommon.h>

#include "WaylandServer/WaylandResource.h"
#include "WaylandServer/WaylandProtocol.h"
#include "WaylandServer/LinuxDrmSyncobj.h"
#include "WaylandServer/Reshade.h"
#include "WaylandServer/GamescopeActionBinding.h"

#include "wlr_begin.hpp"
#include <wlr/backend.h>
#include <wlr/backend/headless.h>
#if HAVE_DRM
#include <wlr/backend/libinput.h>
#endif
#include <wlr/backend/multi.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_keyboard_group.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_touch.h>
#include <wlr/types/wlr_drm.h>
#include <wlr/util/log.h>
#include <wlr/xwayland/server.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/types/wlr_relative_pointer_v1.h>
#include <wlr/types/wlr_pointer_constraints_v1.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/util/region.h>
#include "wlr_end.hpp"

#include <thread>
#include <optional>
#include <mutex>

#include "Clipboard/ClipboardSync.h"
#include "ConfineClamp.h"

#include "gamescope-xwayland-protocol.h"
#include "gamescope-pipewire-protocol.h"
#include "gamescope-control-protocol.h"
#include "gamescope-private-protocol.h"
#include "gamescope-swapchain-protocol.h"
#include "presentation-time-protocol.h"

#include "wlserver.hpp"
#include "PointerMapping.h"
#include "hdmi.h"
#include "main.hpp"
#include "steamcompmgr.hpp"
#include "SettingsOverlay.h"
// D22: the launcher shortcut's POLICY lives in this file's hotkey table, so it
// needs the shell's one-line request API. Which chord means which action does
// not: that is Keybinds.h, below.
#include "Overlay/UI/Shell.h"
// 2026-09-08: this fork's own hotkeys, as editable data. wlserver_process_
// hotkeys() asks it which action a key event completed; the actions themselves
// are performed by wlserver_check_ritz_keybinds() below.
#include "Keybinds.h"
// The crosshair's right-click auto-hide watches BTN_RIGHT on the game path
// of wlserver_dispatch_mouse_button() -- see that function.
#include "Overlay/Crosshair.h"
#include "Overlay/Zoom.h"
#include "Overlay/Autoclicker.h"
#include "Overlay/ForceQuit.h"
#include "Overlay/NullBinds.h"
#include "Overlay/TrueSens.h"
#include "color_helpers.h"
#include "log.hpp"
#include "ime.hpp"
#include "xwayland_ctx.hpp"
#include "refresh_rate.h"
#include "InputEmulation.h"
#include "commit.h"
#include "Timeline.h"
#include "Utils/NonCopyable.h"

#if HAVE_PIPEWIRE
#include "pipewire.hpp"
#endif

#include "gpuvis_trace_utils.h"
#include "FrameGen/MouseEvents.h"
#include "MouseLog.h"

#include <algorithm>
#include <list>
#include <set>
#include <unordered_set>

static LogScope wl_log("wlserver");

using namespace std::literals;

extern gamescope::ConVar<bool> cv_drm_debug_disable_explicit_sync;

//#define GAMESCOPE_SWAPCHAIN_DEBUG

struct wlserver_t wlserver = {
	.touch_down_ids = {}
};

struct wlserver_content_override {
	gamescope_xwayland_server_t *server;
	struct wlr_surface *surface;
	uint32_t x11_window;
	struct wl_listener surface_destroy_listener;
	struct wl_resource *gamescope_swapchain;
};

std::mutex g_wlserver_xdg_shell_windows_lock;

static struct wl_list pending_surfaces = {0};

static std::atomic<bool> g_bShutdownWLServer{ false };

static void wlserver_x11_surface_info_set_wlr( struct wlserver_x11_surface_info *surf, struct wlr_surface *wlr_surf, bool override );
wlserver_wl_surface_info *get_wl_surface_info(struct wlr_surface *wlr_surf);

static void wlserver_update_cursor_constraint();
static void handle_pointer_constraint(struct wl_listener *listener, void *data);
static void wlserver_constrain_cursor( struct wlr_pointer_constraint_v1 *pNewConstraint );
static void wlserver_sync_constraint_to_mouse_focus();
struct wlr_surface *wlserver_surface_to_main_surface( struct wlr_surface *pSurface );
bool wlserver_process_hotkeys( wlr_keyboard *keyboard, uint32_t key, bool press );

extern std::atomic<bool> hasRepaint;

std::vector<ResListEntry_t>& gamescope_xwayland_server_t::retrieve_commits()
{
	static std::vector<ResListEntry_t> commits;
	commits.clear();
	commits.reserve(16);

	{
		std::lock_guard<std::mutex> lock( wayland_commit_lock );
		commits.swap(wayland_commit_queue);
	}
	return commits;
}

gamescope::ConVar<bool> cv_drm_debug_syncobj_force_wait_on_commit( "drm_debug_syncobj_force_wait_on_commit", false, "Force a wait on DRM sync objects before committing buffers" );

std::optional<ResListEntry_t> PrepareCommit( struct wlr_surface *surf, struct wlr_buffer *buf )
{
	auto wl_surf = get_wl_surface_info( surf );

	const auto& pFeedback = wlserver_surface_swapchain_feedback(surf);

	bool bExplicitSync = wl_surf->pSyncobjSurface && wl_surf->pSyncobjSurface->HasExplicitSync();

	std::shared_ptr<gamescope::CAcquireTimelinePoint> pAcquirePoint;
	std::shared_ptr<gamescope::CReleaseTimelinePoint> pReleasePoint;
	if ( bExplicitSync )
	{
		pAcquirePoint = wl_surf->pSyncobjSurface->ExtractAcquireTimelinePoint();
		pReleasePoint = wl_surf->pSyncobjSurface->ExtractReleaseTimelinePoint();

		if ( cv_drm_debug_syncobj_force_wait_on_commit )
		{
			if ( !pAcquirePoint->Wait() )
				wl_log.errorf( "drmSyncobjWait failed!" );
		}
	}

	auto oNewEntry = std::optional<ResListEntry_t> {
		std::in_place_t{},
		surf,
		buf,
		wlserver_surface_is_async(surf),
		wlserver_surface_is_fifo(surf),
		pFeedback,
		std::move(wl_surf->pending_presentation_feedbacks),
		wl_surf->present_id,
		wl_surf->desired_present_time,
		std::move( pAcquirePoint ),
		std::move( pReleasePoint )
	};
	wl_surf->present_id = std::nullopt;
	wl_surf->desired_present_time = 0;
	wl_surf->pending_presentation_feedbacks.clear();
	wl_surf->oCurrentPresentMode = std::nullopt;

	struct wlr_surface *pConstraintSurface = wlserver_surface_to_main_surface( surf );

	struct wlr_pointer_constraint_v1 *pConstraint = wlserver.GetCursorConstraint();
	if ( pConstraint && pConstraint->surface == pConstraintSurface )
		wlserver_update_cursor_constraint();

	return oNewEntry;
}

void gamescope_xwayland_server_t::wayland_commit(struct wlr_surface *surf, struct wlr_buffer *buf)
{
	std::optional<ResListEntry_t> oEntry = PrepareCommit( surf, buf );
	if ( !oEntry )
		return;

	{
		std::lock_guard<std::mutex> lock( wayland_commit_lock );
		wayland_commit_queue.emplace_back( std::move( *oEntry ) );
	}

	nudge_steamcompmgr();
}

struct PendingCommit_t
{
	struct wlr_surface *surf;
	struct wlr_buffer *buf;
};

std::list<PendingCommit_t> g_PendingCommits;

void wlserver_xdg_commit(struct wlr_surface *surf, struct wlr_buffer *buf)
{
	std::optional<ResListEntry_t> oEntry = PrepareCommit( surf, buf );
	if ( !oEntry )
		return;

	{
		std::lock_guard<std::mutex> lock( wlserver.xdg_commit_lock );
		wlserver.xdg_commit_queue.push_back( std::move( *oEntry ) );
	}

	nudge_steamcompmgr();
}

void xwayland_surface_commit(struct wlr_surface *wlr_surface) {
	wlr_surface->current.committed = 0;

	wlserver_x11_surface_info *wlserver_x11_surface_info = get_wl_surface_info(wlr_surface)->x11_surface;
	wlserver_xdg_surface_info *wlserver_xdg_surface_info = get_wl_surface_info(wlr_surface)->xdg_surface;

	if ( wlserver_xdg_surface_info )
	{
		if ( !wlserver_xdg_surface_info->bDoneConfigure )
		{
			if ( wlserver_xdg_surface_info->xdg_surface )
				wlr_xdg_surface_schedule_configure( wlserver_xdg_surface_info->xdg_surface );

			if ( wlserver_xdg_surface_info->layer_surface )
				wlr_layer_surface_v1_configure( wlserver_xdg_surface_info->layer_surface, g_nNestedWidth, g_nNestedHeight );

			wlserver_xdg_surface_info->bDoneConfigure = true;
		}
	}

	// Committing without buffer state is valid and commits the same buffer again.
	// Mutter and Weston have forward progress on the frame callback in this situation,
	// so let the commit go through. It will be duplication-eliminated later.

	VulkanWlrTexture_t *tex = (VulkanWlrTexture_t *) wlr_surface_get_texture( wlr_surface );
	if ( tex == NULL )
	{
		return;
	}

	struct wlr_buffer *buf = wlr_buffer_lock( tex->buf );

	gpuvis_trace_printf( "xwayland_surface_commit wlr_surface %p", wlr_surface );

	if (wlserver_x11_surface_info)
	{
		assert(wlserver_x11_surface_info->xwayland_server);
		wlserver_x11_surface_info->xwayland_server->wayland_commit( wlr_surface, buf );
	}
	else if (wlserver_xdg_surface_info)
	{
		wlserver_xdg_commit(wlr_surface, buf);
	}
	else
	{
		g_PendingCommits.push_back(PendingCommit_t{ wlr_surface, buf });
	}
}

void gamescope_xwayland_server_t::on_xwayland_ready(void *data)
{
	xwayland_ready = true;

	if (!xwayland_server->options.no_touch_pointer_emulation)
		wl_log.infof("Xwayland doesn't support -noTouchPointerEmulation, touch events might get duplicated");

	dpy = XOpenDisplay( get_nested_display_name() );
}

void gamescope_xwayland_server_t::xwayland_ready_callback(struct wl_listener *listener, void *data)
{
	gamescope_xwayland_server_t *server = wl_container_of( listener, server, xwayland_ready_listener );
	server->on_xwayland_ready(data);
}

static void bump_input_counter()
{
	inputCounter++;
	nudge_steamcompmgr();
}

// ============================================================================
// M2 / D22: this fork's own hotkeys -- now DATA, not three hand-written ifs.
// ============================================================================
// Everything that used to live here in two functions
// (wlserver_check_settings_overlay_toggle and wlserver_check_shell_shortcuts,
// ~290 lines of chord matching and gesture arming) is now
// src/Keybinds.cpp, because the chords are user-editable as of 2026-09-08:
// `overlay.keybinds` in global.json, edited from the settings shell's
// Keybinds area. See superdoc/features/keybinds.md, which also carries the
// full history of why the shell binding is a RELEASE-fired tap and why a
// modifier is acted on but never swallowed -- the reasoning that used to be
// written out here, moved with the code it explains rather than dropped.
//
// WHAT STAYED HERE, AND WHY. Keybinds.cpp answers exactly one question --
// "which action did this key event complete, and must the key be swallowed"
// -- and knows nothing about the overlay. The POLICY below (what "open the
// shell" means when the launcher is already up, and what the launcher combo
// does the second time it is pressed) is unchanged and stays in this file,
// where it always was: it is about the settings overlay's own state, not
// about keyboards.
//
// DETECTED HERE, inside wlserver_process_hotkeys(), rather than as a separate
// check in each of wlserver_handle_key()/wlserver_key(), because this is the
// one place that already tracks a reliable per-keyboard "which syms are
// currently held" set (wlserver.mapPressedHotkeyKeys) that works identically
// across every backend. A naive xkb_state_mod_name_is_active(
// keyboard->xkb_state, ...) check would NOT work uniformly here:
// wlserver.wlr.virtual_keyboard_device -- the device wlserver_key() (SDL,
// Wayland-nested, OpenVR, ime, InputEmulation) attributes every event to --
// is a *member* of wlserver.keyboard_group (grouped in wlserver_new_input()
// like any real keyboard), and wlr_keyboard_group forwards a member's own
// wlr_keyboard_notify_key()/notify_modifiers() on to the *group's* keyboard
// as a second, synchronous emission. The already-existing pressed-syms set is
// what lets this detect a chord without needing to trust any device's live
// modifier bits.
static bool wlserver_check_ritz_keybinds( xkb_keysym_t normalizedKeysym, bool press,
                                          const std::unordered_set<xkb_keysym_t> &setPressedKeySyms,
                                          bool *pbSwallowButtonForZoom = nullptr )
{
	using namespace gamescope::keybinds;

	// New keys being recorded reach nobody else, so nothing else draws the menu: show each of them,
	// and take the result, also over a game that stands still.
	const bool bRecording = CaptureActive();
	const KeyResult res = ProcessKey( normalizedKeysym, press, setPressedKeySyms );
	if ( bRecording )
		force_repaint();

	// A HELD action's chord came apart (Keybinds.h's ActionInfo::bHeld).
	// Reported on the release, before the fired check, because a release
	// never fires anything else that matters here.
	if ( res.bReleased && res.eReleased == Action::Zoom )
		gamescope::Zoom_OnChord( false );
	else if ( res.bReleased && res.eReleased == Action::Autoclicker )
		gamescope::Autoclicker_OnChord( false );
	else if ( res.bReleased && res.eReleased == Action::ForceQuit )
		gamescope::ForceQuit_OnChord( false );

	// "Keep the button from the game" (zoom.consume_button,
	// superdoc/features/zoom.md): true only for the PRESS that completes
	// the zoom's own chord, with the switch on. This is deliberately NOT
	// res.bConsume -- the engine itself never swallows a mouse button (a
	// button belongs to the game by default, per Keybinds.h's held-action
	// comment); this is a zoom-specific opt-in the caller
	// (wlserver_ritz_mouse_hotkey) asks for on top of that, only ever from
	// the mouse-button call site.
	if ( pbSwallowButtonForZoom )
		*pbSwallowButtonForZoom = press && res.bFired && res.eAction == Action::Zoom
			&& gamescope::Zoom_ConsumesButton();

	if ( !res.bFired )
		return res.bConsume;

	switch ( res.eAction )
	{
		case Action::Zoom:
			// The magnifier (Overlay/Zoom.cpp): hold or toggle is that
			// module's own setting, so the press is all it needs to know.
			gamescope::Zoom_OnChord( true );
			break;

		case Action::Autoclicker:
			// The click train (Overlay/Autoclicker.cpp): same shape as the
			// zoom above -- hold or toggle is that module's own setting, so
			// the press is all it needs to know.
			gamescope::Autoclicker_OnChord( true );
			break;

		case Action::ForceQuit:
			// Starts the 2 s hold (Overlay/ForceQuit.cpp); the release above cancels it.
			gamescope::ForceQuit_OnChord( true );
			break;

		case Action::Shell:
		case Action::ShellAlt:
			gamescope::SettingsOverlay_ToggleVisible();
			break;

		case Action::Launcher:
		{
			// D25: THIS BINDING DOES NOT OPEN THE SHELL.
			//
			// It used to call SetVisible(true) and then ask for the palette,
			// which meant the rail, the sheet and the inspector came up
			// underneath it every time -- the user asked for one setting and
			// got the whole settings surface, which is precisely what the
			// launcher was kept as a feature to avoid.
			//
			// The two situations are genuinely different and get different
			// answers:
			//
			//   * shell already open -- the palette over the shell, exactly
			//     as before. Nothing is being dragged in that the user did
			//     not already have on screen.
			//   * otherwise -- the LAUNCHER: the palette alone, over the
			//     game, and Esc goes straight back to the game.
			//
			// LauncherOnlyActive() is what tells the two apart, because
			// settings_overlay_visible is true in both cases -- the launcher
			// needs the overlay's layer and its input capture just as much as
			// the shell does. Without it, pressing the binding a second time
			// while the launcher was up would read as "the shell is open" and
			// summon the shell.
			const bool bLauncherOnly = gamescope::ui::shell::LauncherOnlyActive();

			// Issue #88: THE COMBO CLOSES what it opened, instead of only
			// ever being able to open. PaletteActive() is true exactly when
			// this combo (or PaletteJump promoting it) put the palette on
			// screen -- as the launcher, or over the shell -- so a second
			// gesture while that is still true is unambiguously "put it away
			// again", not "open something else".
			//
			// The two closing situations get different answers, mirroring the
			// two opening ones above:
			//
			//   * it was the LAUNCHER (nothing else was on screen) -- take
			//     the whole overlay down, the same hide path the shell
			//     binding's own tap uses.
			//   * it was the palette OVER a shell the user opened separately
			//     -- close only the palette. Hiding the overlay here would
			//     also blank a shell the combo never opened and has no
			//     business closing.
			if ( gamescope::ui::shell::PaletteActive() )
			{
				if ( bLauncherOnly )
				{
					// Item 2: this combo is the one route the user asked to
					// keep the query on -- the shell binding and Escape close
					// the launcher too, through different paths, and neither
					// of those asks for this.
					gamescope::ui::shell::RequestLauncherClosePreservingQuery();
					gamescope::SettingsOverlay_SetVisible( false );
				}
				else
					gamescope::ui::shell::RequestClosePalette();

				break;
			}

			const bool bShellOpen = gamescope::SettingsOverlay_IsCapturingInput() &&
			                        !bLauncherOnly;

			// Either way the overlay's layer has to be drawing and capturing:
			// the launcher is a search field, so it needs the keyboard, and it
			// is clickable, so it needs the pointer. SetVisible rather than
			// Toggle, because toggling would close the overlay in the very
			// common case where the shortcut is used while it is open.
			gamescope::SettingsOverlay_SetVisible( true );
			if ( bShellOpen )
				gamescope::ui::shell::RequestPalette();
			else
				gamescope::ui::shell::RequestLauncher();
			break;
		}

		case Action::Mixer:
			// Opens the Shell on the Mixer area (audio.mixer). A TOGGLE
			// on its own area --
			// pressing it again while the shell is open and already showing
			// Mixer closes the overlay, rather than re-selecting what is
			// already selected and leaving the user with no way back out on
			// the same key. If the shell is open on something else, RequestArea()
			// below just switches it to Mixer, since it is picked up on the
			// shell's next frame regardless of what is currently showing.
			//
			// There is no Steam/app-id gate: the Mixer area is always
			// available, so this key always does something.
			if ( gamescope::SettingsOverlay_IsCapturingInput() &&
			     !gamescope::ui::shell::LauncherOnlyActive() &&
			     gamescope::ui::shell::AreaActive( "audio.mixer" ) )
			{
				gamescope::SettingsOverlay_SetVisible( false );
			}
			else
			{
				gamescope::SettingsOverlay_SetVisible( true );
				gamescope::ui::shell::RequestArea( "audio.mixer" );
			}
			break;

		case Action::Count:
			break;
	}

	return res.bConsume;
}

// Issue #102: drop the whole held-key record, and any half-finished gesture
// built on it.
//
// wlserver.mapPressedHotkeyKeys is a *press ledger*: an entry goes in on a
// press and only ever comes out on that key's own release. That is exactly
// right while every press has a release, and it wedges permanently the first
// time one does not -- which is routine in a NESTED session, because the host
// compositor is free to take keyboard focus away mid-chord and deliver the
// release to somebody else. gamescope then believes a key is held that the
// user let go of minutes ago, for the rest of the process's life.
//
// A leaked MODIFIER does not merely add a phantom key: it silently rewrites
// every binding that reads the held-key set. A stale Control_L turns each
// later lone Right Shift tap into the Left Ctrl + Right Shift launcher combo
// (the two chords differ by exactly that one key, so a phantom Control_L
// turns one gesture into the other), so Right Shift stops opening the shell
// and starts toggling the launcher instead -- while the real Left Ctrl +
// Right Shift combo goes on working, because it was already what matched.
// Reproduced
// exactly that way: with one unreleased Left Ctrl in the ledger, three lone
// Right Shift taps drew 'L' (launcher) on every frame and never 'S' (shell).
//
// So the ledger needs a resync point, and keyboard focus is the only honest
// one: at the moment focus arrives the host tells us precisely which keys are
// down, and at the moment it leaves nothing we still hold can be trusted.
// Clearing here costs nothing in the normal case (a leave that delivered its
// releases has already emptied this) and repairs the leaked case completely.
//
// It clears ONLY the hotkey ledger -- not the seat's key state, and not the
// keyboard's own pressed-keycode array. Releases owed to the game are the
// backend's business (CWaylandInputThread::Wayland_Keyboard_Leave synthesizes
// them); this is the bookkeeping that decides what a hotkey means.
// Issue #102, part 2: force the ledger to agree with the keyboard's own idea
// of what is physically down, and drop whatever it cannot justify.
//
// The clear below is a resync at a FOCUS boundary -- it repairs the ledger at
// the one moment the outside world hands us new information. This is the other
// half: it repairs the ledger at every moment the ledger is USED, from
// information gamescope already has.
//
// wlr_keyboard::keycodes is level state, not an edge accumulation. wlroots
// maintains it for a real keyboard group; wlserver_key() maintains it by hand
// for the virtual device (immediately above its call to us); a nested Wayland
// enter replays the host's whole held-key list into it; and it is what
// wlr_seat_keyboard_notify_enter() hands to clients. So it is both a better
// source than the ledger and a LOUD one -- if it were ever wrong, every client
// would see the same stuck modifier, instead of only the hotkey layer silently
// resolving keystrokes to the wrong binding.
//
// Reconciling here is what makes "the ledger claims a modifier that nothing
// else believes in" unrepresentable, rather than something to be hunted one
// leak at a time.
//
// Only this keyboard's own entries are examined: the map is keyed by a raw
// wlr_keyboard *, and another keyboard's pointer must never be dereferenced
// here just because it appears as a key. Each keyboard repairs itself on its
// next event, which is the only moment its entries can matter anyway.
//
// uExemptKeycode is the keycode of the event being processed right now, and it
// is never pruned: wlserver_key() removes a release from keyboard->keycodes
// BEFORE calling us, so pruning it here would delete the very entry the
// release needs, and on a press it protects the entry just inserted.
static void wlserver_reconcile_pressed_hotkeys( wlr_keyboard *keyboard, xkb_keycode_t uExemptKeycode )
{
	if ( keyboard == nullptr )
		return;

	for ( auto it = wlserver.mapPressedHotkeyKeys.begin(); it != wlserver.mapPressedHotkeyKeys.end(); )
	{
		const auto &[ pKeyboard, uKeycode ] = it->first;

		if ( pKeyboard != keyboard || uKeycode == uExemptKeycode )
		{
			++it;
			continue;
		}

		bool bStillDown = false;
		for ( size_t i = 0; i < keyboard->num_keycodes && !bStillDown; i++ )
			bStillDown = ( xkb_keycode_t( keyboard->keycodes[ i ] ) + 8 == uKeycode );

		if ( bStillDown )
			++it;
		else
			it = wlserver.mapPressedHotkeyKeys.erase( it );
	}
}

void wlserver_clear_pressed_hotkeys()
{
	assert( wlserver_is_lock_held() );

	wlserver.mapPressedHotkeyKeys.clear();

	// A gesture that carries state across events (every tap binding, and any
	// armed rebind capture) is mid-flight by definition if focus moved while
	// it was armed, and none of them can be completed now: the release that
	// would finish them went somewhere else.
	gamescope::keybinds::ClearGestureState();

	// The held zoom chord is one of those gestures: its release may never
	// arrive here, so a hold-to-zoom must let go now rather than stay
	// zoomed until the next press. A no-op in toggle mode.
	gamescope::Zoom_OnChord( false );
}

// Mouse buttons as chord keys (2026-09-14, Keybinds.h's ButtonKeysym).
// Only the five named buttons, and only when the press is going TO THE GAME
// or a rebind capture is armed (the Shell is open then, so the button is on
// the overlay branch) -- a click inside the Shell must not zoom the game
// behind it. The held set handed to the engine is the keyboard ledger plus
// the buttons down, so `Shift+RMB` is a chord; the keyboard path's set
// carries no buttons, which is what keeps a Right Shift tap opening the
// shell while the player is aiming. The engine's swallow verdict is ignored:
// a mouse button is never taken from the game BY THE ENGINE.
//
// Return value (2026-09-14, zoom.consume_button): true when this press is
// the one that completed the zoom's chord and "Keep the button from the
// game" is on -- see wlserver_check_ritz_keybinds()'s own comment. Always
// false for a release; the caller (wlserver_dispatch_mouse_button) decides
// whether to swallow a release from its own s_setSwallowedButtons bookkeeping
// instead, since a release completes no chord for the engine to judge.
static std::unordered_set<xkb_keysym_t> s_setHeldButtonSyms;
static bool wlserver_ritz_mouse_hotkey( uint32_t uLinuxButton, bool bPressed )
{
	// THE AUTOCLICKER'S FEEDBACK-LOOP GUARD (2026-09-18,
	// Overlay/Autoclicker.h). Its worker calls wlserver_mousebutton(), which
	// reaches wlserver_dispatch_mouse_button() and so lands right here --
	// a synthetic click really does re-enter the keybind engine. With the
	// autoclicker's chord bound to LMB and its button set to Left, every
	// click it emits would re-fire (or, in toggle mode, cancel) the action
	// that is emitting them.
	//
	// Returning BEFORE s_setHeldButtonSyms is touched is the whole guard,
	// and it has to be before: leaving a synthetic press in the held set
	// would let it complete somebody else's chord on the next real key.
	// Chosen over calling a lower entry point because there is no lower
	// entry point to call -- the game-path notify is inline in
	// wlserver_dispatch_mouse_button() together with the forwarded-button
	// bookkeeping and the crosshair hook, so bypassing this function would
	// mean duplicating all three. Two lines here, or a second copy of that
	// branch that has to be kept in step forever.
	if ( gamescope::Autoclicker_IsInjecting() )
		return false;

	const xkb_keysym_t uSym = gamescope::keybinds::ButtonKeysym( uLinuxButton );
	if ( uSym == XKB_KEY_NoSymbol )
		return false;

	if ( bPressed )
		s_setHeldButtonSyms.insert( uSym );
	else
		s_setHeldButtonSyms.erase( uSym );

	std::unordered_set<xkb_keysym_t> setHeld = s_setHeldButtonSyms;
	for ( const auto &[ deviceKey, uKeySym ] : wlserver.mapPressedHotkeyKeys )
		setHeld.emplace( uKeySym );

	bool bSwallowForZoom = false;
	wlserver_check_ritz_keybinds( uSym, bPressed, setHeld, &bSwallowForZoom );
	return bSwallowForZoom;
}

// D22. A key event on THIS compositor's own keyboard, from a script.
//
// overlay_e2_key (Overlay/UI/Shell.cpp) deliberately stops short of here: it
// appends to the overlay's own input queue, which is what makes it incapable
// of reaching anything but the overlay. That is the right guarantee for
// testing the shell's own key handling, and it is exactly the wrong tool for
// testing a HOTKEY, because a hotkey is decided in
// wlserver_process_hotkeys() -- upstream of that queue. A binding "verified"
// with overlay_e2_key is not verified at all; it has never been through the
// code that would actually match it. That is how KEY_SLASH came to be
// missing from ImGuiKeyForKeycode while every test passed.
//
// So this exists, and its containment argument is one level out from
// overlay_e2_key's rather than absent. It calls wlserver_key(), the same
// entry point the SDL, nested-Wayland, OpenVR and InputEmulation backends
// call, against wlserver.wlr.virtual_keyboard_device -- THIS gamescope
// instance's own virtual keyboard, on its own seat. The furthest it can
// travel is this instance's focused surface (the nested game) or this
// instance's overlay. It has no route to the host compositor's seat, so it
// cannot land in the user's browser: that is a property of which seat the
// event is created on, not of care taken at the call site. It is the
// difference between this and ydotool, which drives the host seat and is
// still banned (AUTONOMOUS-DECISIONS.md D4).
//
// Codes are raw evdev KEY_* numbers, the same convention wlserver_key()
// takes. Numeric rather than named on purpose: the point of this command is
// to test what a REAL keycode does, so it must not go through a name table
// that could itself be the thing that is wrong.
static gamescope::ConCommand cc_wlserver_debug_key(
	"wlserver_debug_key",
	"Send a key event on gamescope's OWN virtual keyboard: wlserver_debug_key <evdev-code> <0|1> "
	"[<code> <0|1> ...]. 1 is press, 0 is release. Goes through wlserver_process_hotkeys(), so it "
	"is the only way to exercise a HOTKEY (Right Shift, Left Ctrl + Right Shift, Ctrl+Shift+O) from a "
	"script -- overlay_e2_key cannot, by design. Confined to this compositor's own seat: it can "
	"reach this instance's game or overlay and nothing on the host. Through gamescopectl the "
	"arguments must be ONE quoted argument: gamescopectl wlserver_debug_key \"97 1 97 0\".",
	[]( std::span<std::string_view> args )
	{
		if ( args.size() < 3 || ( args.size() - 1 ) % 2 != 0 )
		{
			console_log.errorf( "usage: wlserver_debug_key <evdev-code> <0|1> [<code> <0|1> ...]" );
			return;
		}

		// One lock for the whole sequence: a chord's modifier and its key
		// must not be able to interleave with real input from the seat.
		//
		// Conditional, because this command has two callers with opposite
		// lock states. gamescopectl arrives as a Wayland request
		// (gamescope_private_execute, below), which wlserver already
		// dispatches WITH the lock held -- taking it again there deadlocks
		// the compositor outright, which is exactly what an unconditional
		// wlserver_lock() here did on the first try. The script console can
		// reach a ConCommand without it.
		const bool bNeedLock = !wlserver_is_lock_held();
		if ( bNeedLock )
			wlserver_lock();
		for ( size_t i = 1; i + 1 < args.size(); i += 2 )
		{
			const std::string sCode( args[ i ] );
			const std::string sPress( args[ i + 1 ] );

			char *pszEnd = nullptr;
			const unsigned long ulCode = std::strtoul( sCode.c_str(), &pszEnd, 10 );
			if ( pszEnd == sCode.c_str() || ulCode > 0xffff )
			{
				console_log.errorf( "wlserver_debug_key: bad keycode \"%s\"", sCode.c_str() );
				break;
			}

			static uint32_t s_uDebugKeySequence = 0;
			wlserver_key( (uint32_t)ulCode, sPress != "0", ++s_uDebugKeySequence );
		}
		if ( bNeedLock )
			wlserver_unlock();
	} );

// The pointer half of wlserver_debug_key, and confined the same way: it
// enters at wlserver_mousemotion(), the exact function libinput's relative
// motion and the Wayland backend's locked-pointer motion both call, on THIS
// compositor's seat. It cannot move the host's pointer, which is what makes
// it the sanctioned alternative to ydotool for testing the grabbed-pointer
// path (AUTONOMOUS-DECISIONS.md D4).
//
// Added while chasing issue #100 (the overlay froze on plain mouse movement):
// nothing else could drive real motion through the capture gate in
// wlserver_mousemotion() without touching the user's own pointer, and
// overlay_e2_pointer deliberately bypasses wlserver entirely, so it could
// not see the defect at all.
static gamescope::ConCommand cc_wlserver_debug_mouse_motion(
	"wlserver_debug_mouse_motion",
	"Send relative pointer motion on gamescope's OWN seat: wlserver_debug_mouse_motion <dx> <dy> "
	"[count]. Enters at wlserver_mousemotion(), the same function a real grabbed pointer does, so "
	"it exercises the settings overlay's capture gate and the game's seat alike; it cannot reach "
	"the host's pointer. Through gamescopectl the arguments must be ONE quoted argument: "
	"gamescopectl wlserver_debug_mouse_motion \"5 0 20\".",
	[]( std::span<std::string_view> args )
	{
		if ( args.size() < 3 )
		{
			console_log.errorf( "usage: wlserver_debug_mouse_motion <dx> <dy> [count]" );
			return;
		}

		const std::optional<double> odX = gamescope::Parse<double>( args[ 1 ] );
		const std::optional<double> odY = gamescope::Parse<double>( args[ 2 ] );
		if ( !odX || !odY )
		{
			console_log.errorf( "wlserver_debug_mouse_motion: bad delta" );
			return;
		}

		uint32_t uCount = 1;
		if ( args.size() >= 4 )
			uCount = std::clamp( gamescope::Parse<uint32_t>( args[ 3 ] ).value_or( 1u ), 1u, 10000u );

		// Same conditional lock as wlserver_debug_key: gamescopectl already
		// dispatches this with the lock held, the script console does not.
		const bool bNeedLock = !wlserver_is_lock_held();
		if ( bNeedLock )
			wlserver_lock();
		for ( uint32_t i = 0; i < uCount; i++ )
			wlserver_mousemotion( *odX, *odY, get_time_in_milliseconds() );
		if ( bNeedLock )
			wlserver_unlock();
	} );

// The button half, completing the set with wlserver_debug_key and
// wlserver_debug_mouse_motion above and confined the same way: it enters at
// wlserver_mousebutton(), the exact function every real backend (SDL,
// Wayland, OpenVR, libinput, IME, input emulation) calls, so it reaches
// wlserver_dispatch_mouse_button() -- the single overlay-vs-game fork --
// and, on the game path, wlr_seat_pointer_notify_button() plus the
// crosshair's BTN_RIGHT auto-hide hook, exactly like a real click. It
// cannot touch the host's pointer.
//
// Added for the crosshair's right-click hide (superdoc/features/
// crosshair.md), whose animation could otherwise only be verified with
// OS-level input injection, which is banned here (AUTONOMOUS-DECISIONS.md
// D4).
static gamescope::ConCommand cc_wlserver_debug_mouse_button(
	"wlserver_debug_mouse_button",
	"Send a pointer button event on gamescope's OWN seat: wlserver_debug_mouse_button "
	"<evdev-button> <0|1> [<button> <0|1> ...]. 1 is press, 0 is release; 272 is BTN_LEFT, 273 "
	"BTN_RIGHT, 274 BTN_MIDDLE. Enters at wlserver_mousebutton(), the same function a real click "
	"does, so it exercises the settings overlay's capture gate, the game's seat and the "
	"crosshair's right-click hide alike; it cannot reach the host's pointer. Through gamescopectl "
	"the arguments must be ONE quoted argument: gamescopectl wlserver_debug_mouse_button \"273 1\" "
	"then gamescopectl wlserver_debug_mouse_button \"273 0\".",
	[]( std::span<std::string_view> args )
	{
		if ( args.size() < 3 || ( args.size() - 1 ) % 2 != 0 )
		{
			console_log.errorf( "usage: wlserver_debug_mouse_button <evdev-button> <0|1> [<button> <0|1> ...]" );
			return;
		}

		// Same conditional lock as wlserver_debug_key: gamescopectl already
		// dispatches this with the lock held, the script console does not.
		const bool bNeedLock = !wlserver_is_lock_held();
		if ( bNeedLock )
			wlserver_lock();
		for ( size_t i = 1; i + 1 < args.size(); i += 2 )
		{
			const std::optional<int> onButton = gamescope::Parse<int>( args[ i ] );
			if ( !onButton || *onButton < 0 || *onButton > 0xffff )
			{
				console_log.errorf( "wlserver_debug_mouse_button: bad button \"%.*s\"; usage: "
				                    "wlserver_debug_mouse_button <evdev-button> <0|1> [<button> <0|1> ...]",
				                    (int)args[ i ].size(), args[ i ].data() );
				break;
			}
			wlserver_mousebutton( *onButton, args[ i + 1 ] != "0", get_time_in_milliseconds() );
		}
		if ( bNeedLock )
			wlserver_unlock();
	} );

// The wheel half of the debug button command above, and confined the same
// way: it enters at wlserver_mousewheel(), the same function every real
// backend (SDL, Wayland, libinput, IME, input emulation) calls for a
// notch-scaled scroll, so it exercises the settings overlay's capture gate
// and the zoom's "Scroll to change zoom level" drop-the-event path alike; it
// cannot reach the host's pointer.
//
// Added for zoom.scroll_adjust (superdoc/features/zoom.md), whose headless
// proof otherwise had no way to drive a wheel notch at all. <delta> is in
// the same units wlserver_mousewheel()'s own callers already use -- one full
// notch is 1.0, and (matching Wayland's axis sign, negated for ImGui
// elsewhere) POSITIVE is scroll DOWN / zoom OUT, negative is scroll UP /
// zoom IN. Vertical only: nothing here needs a horizontal-scroll test.
static gamescope::ConCommand cc_wlserver_debug_mouse_wheel(
	"wlserver_debug_mouse_wheel",
	"Send vertical wheel notches on gamescope's OWN seat: wlserver_debug_mouse_wheel <delta> "
	"[<delta> ...]. One notch is 1.0; negative is scroll UP (zoom in with zoom.scroll_adjust on), "
	"positive is scroll DOWN (zoom out). Enters at wlserver_mousewheel(), the same function a real "
	"wheel notch does; it cannot reach the host's pointer. Through gamescopectl the arguments must "
	"be ONE quoted argument: gamescopectl wlserver_debug_mouse_wheel \"-1 -1\".",
	[]( std::span<std::string_view> args )
	{
		if ( args.size() < 2 )
		{
			console_log.errorf( "usage: wlserver_debug_mouse_wheel <delta> [<delta> ...]" );
			return;
		}

		// Same conditional lock as wlserver_debug_mouse_button: gamescopectl
		// already dispatches this with the lock held, the script console
		// does not.
		const bool bNeedLock = !wlserver_is_lock_held();
		if ( bNeedLock )
			wlserver_lock();
		for ( size_t i = 1; i < args.size(); i++ )
		{
			const std::optional<double> odDelta = gamescope::Parse<double>( args[ i ] );
			if ( !odDelta )
			{
				console_log.errorf( "wlserver_debug_mouse_wheel: bad delta \"%.*s\"",
				                    (int)args[ i ].size(), args[ i ].data() );
				break;
			}
			wlserver_mousewheel( 0.0, *odDelta, get_time_in_milliseconds() );
		}
		if ( bNeedLock )
			wlserver_unlock();
	} );

// Item 10 (superdoc/planning/requests-2026-09-05.md): drives the exact
// absolute-pointer path a real nested backend takes for a host pointer with
// force grab off -- SDLBackend.cpp's SDL_MOUSEMOTION case and
// WaylandBackend.cpp's pointer-motion handler both normalise their host
// event to 0..1 per axis and call wlserver_touchmotion() with touch_id 0
// and no connector (mouse motion isn't a touchscreen sample, so there's no
// orientation to correct). Entering there -- not some lower-level helper --
// means this command records the sample the same way
// (flLastAbsolutePointerX/Y, bAbsolutePointerCurrent, both set inside
// wlserver_touchmotion() itself) and runs it through the same
// wlserver_absolute_to_surface() mapping, so it can verify the item-10
// re-sync fix above (wlserver_resync_absolute_pointer()) without OS-level
// input injection (AUTONOMOUS-DECISIONS.md D4). Contrast with
// wlserver_debug_mouse_motion above, which is RELATIVE and marks this
// absolute sample stale rather than refreshing it.
static gamescope::ConCommand cc_wlserver_debug_absolute_motion(
	"wlserver_debug_absolute_motion",
	"Send an absolute pointer sample on gamescope's OWN seat: wlserver_debug_absolute_motion "
	"<x> <y>, normalised output coordinates 0.0-1.0 per axis. Enters at wlserver_touchmotion(), "
	"the same function a real host pointer sample takes with force grab off, so it exercises the "
	"same output->surface mapping and absolute-pointer re-sync path a real sample would; it "
	"cannot reach the host's pointer. Contrast with wlserver_debug_mouse_motion, which is "
	"RELATIVE and marks this absolute sample stale. Through gamescopectl the arguments must be "
	"ONE quoted argument: gamescopectl wlserver_debug_absolute_motion \"0.75 0.25\".",
	[]( std::span<std::string_view> args )
	{
		if ( args.size() < 3 )
		{
			console_log.errorf( "usage: wlserver_debug_absolute_motion <x> <y>" );
			return;
		}

		const std::optional<double> ox = gamescope::Parse<double>( args[ 1 ] );
		const std::optional<double> oy = gamescope::Parse<double>( args[ 2 ] );
		if ( !ox || !oy || *ox < 0.0 || *ox > 1.0 || *oy < 0.0 || *oy > 1.0 )
		{
			console_log.errorf( "wlserver_debug_absolute_motion: <x> <y> must be normalised 0.0-1.0; "
			                    "usage: wlserver_debug_absolute_motion <x> <y>" );
			return;
		}

		// Same conditional lock as the sibling debug commands above:
		// gamescopectl already dispatches this with the lock held, the
		// script console does not.
		const bool bNeedLock = !wlserver_is_lock_held();
		if ( bNeedLock )
			wlserver_lock();
		wlserver_touchmotion( *ox, *oy, 0, get_time_in_milliseconds() );
		if ( bNeedLock )
			wlserver_unlock();
	} );

// The read-out for scripts/pointer-regression.sh (2026-09-06, the CS2
// "mouse look drifts back to centre" report): one line, key=value, of the
// pointer state and the motion counters in wlserver_t. The invariants the
// script asserts are motions_locked == 0 always, and resyncs advancing by
// exactly one per real mapping change while unlocked and by zero while
// locked. Reads atomics and the constraint pointer only, so it needs no
// lock and cannot stall the input threads.
static gamescope::ConCommand cc_wlserver_pointer_stats(
	"wlserver_pointer_stats",
	"Print the pointer-motion counters and constraint state: constraint (none/locked/confined), "
	"whether the last input was an absolute host sample, the mapping in use, and how many "
	"wl_pointer.motion events went to the client in total / while locked (must be 0), how many "
	"zwp_relative_pointer_v1 events went out (one per movement, locked or not -- must never be "
	"lower than motions), how many absolute re-syncs were sent, and how many warps were "
	"suppressed by a lock.",
	[]( std::span<std::string_view> args )
	{
		const struct wlr_pointer_constraint_v1 *pConstraint = wlserver.mouse_constraint.load( std::memory_order_relaxed );
		const char *pszConstraint = "none";
		if ( pConstraint )
			pszConstraint = pConstraint->type == WLR_POINTER_CONSTRAINT_V1_LOCKED ? "locked" : "confined";

		console_log.infof( "wlserver_pointer_stats: constraint=%s abs_current=%d last_abs=(%.4f,%.4f) "
		                   "cursor=(%.1f,%.1f) mapping=(%.4f,%.4f,%.1f,%.1f) motions=%" PRIu64
		                   " motions_locked=%" PRIu64 " relatives=%" PRIu64 " resyncs=%" PRIu64 " warps_suppressed_locked=%" PRIu64,
			pszConstraint,
			wlserver.bAbsolutePointerCurrent ? 1 : 0,
			wlserver.flLastAbsolutePointerX, wlserver.flLastAbsolutePointerY,
			wlserver.mouse_surface_cursorx, wlserver.mouse_surface_cursory,
			focusedWindowScaleX, focusedWindowScaleY, focusedWindowOffsetX, focusedWindowOffsetY,
			wlserver.ulAbsoluteMotionsSent.load( std::memory_order_relaxed ),
			wlserver.ulAbsoluteMotionsSentLocked.load( std::memory_order_relaxed ),
			wlserver.ulRelativeMotionsSent.load( std::memory_order_relaxed ),
			wlserver.ulResyncsSent.load( std::memory_order_relaxed ),
			wlserver.ulWarpsSuppressedLocked.load( std::memory_order_relaxed ) );
	} );

// Which side (the focused game's wl_seat, or the settings overlay) actually
// received a given key/mouse-button's PRESS, keyed by raw linux keycode/
// button code. Consulted on RELEASE so a press-and-release pair always goes
// to the same destination even if overlay capture toggles in between --
// e.g. a key held down before the overlay opens must still have its release
// delivered to the GAME (not swallowed into the overlay just because
// capture is on by the time the user lets go), and symmetrically a key
// pressed while the overlay is open must have its release delivered to the
// OVERLAY even if the overlay has since closed (so ImGui doesn't retain a
// stuck "held" key/button -- SettingsOverlay.cpp's DrainInputQueue() also
// backstops this with io.ClearInputKeys()/ClearInputMouse() on the
// capturing->not-capturing edge, but routing releases correctly here is
// what keeps the GAME's side airtight, which that backstop can't do).
static std::unordered_set<uint32_t> s_setKeysForwardedToGame;
static std::unordered_set<uint32_t> s_setKeysForwardedToOverlay;
static std::unordered_set<uint32_t> s_setMouseButtonsForwardedToGame;
static std::unordered_set<uint32_t> s_setMouseButtonsForwardedToOverlay;
// A press the zoom's "Keep the button from the game" switch swallowed
// (zoom.consume_button, superdoc/features/zoom.md): never in
// s_setMouseButtonsForwardedToGame, so its matching release is tracked here
// instead and must not reach the seat either.
static std::unordered_set<uint32_t> s_setSwallowedButtons;

// Resolves one key PRESS into the text it actually produces on the
// keyboard's current layout, level and modifier state -- using the real,
// live xkb_state that lives on this keyboard device (either the DRM/
// libinput keyboard-group's, already advanced by wlroots itself, or the
// virtual device's, advanced by wlserver_key() -- see its comment). Correct
// for Shift/AltGr/dead keys and non-ASCII output (umlauts etc.) because
// it's the same mechanism the rest of the compositor uses, not a hand-
// rolled table.
//
// Returns empty for: no xkb_state (shouldn't happen post-wlserver_init(),
// but cheap to guard), no mapping at this level, and ASCII control
// characters -- Enter/Tab/Backspace/Escape/etc. already have their own
// ImGuiKey handling on the consumer side (SettingsOverlay.cpp) and must
// stay pure key events, never text.
static std::string wlserver_utf8_for_key_press( wlr_keyboard *keyboard, uint32_t uLinuxKeycode )
{
	if ( keyboard == nullptr || keyboard->xkb_state == nullptr )
		return {};

	xkb_keycode_t keycode = uLinuxKeycode + 8;
	char buf[16];
	int len = xkb_state_key_get_utf8( keyboard->xkb_state, keycode, buf, sizeof( buf ) );
	if ( len <= 0 )
		return {};

	if ( (unsigned char)buf[0] < 0x20 || (unsigned char)buf[0] == 0x7f )
		return {};

	return std::string( buf, (size_t)len );
}

// Routes one key transition to either the game or the overlay -- see the
// tracking-set comment above. Called after wlserver_process_hotkeys() has
// already had first refusal, so the toggle key itself and any other bound
// combo never reach here.
static void wlserver_dispatch_key( wlr_keyboard *keyboard, uint32_t uLinuxKeycode, bool bPressed, uint32_t uTimeMs )
{
	assert( keyboard != nullptr );

	if ( bPressed )
	{
		// SettingsOverlay_IsCapturingKeyboard(), not the plain
		// SettingsOverlay_IsCapturingInput() every other input path here
		// uses -- this is the one gate the keyboard-control toggle
		// (settings_overlay_capture_keyboard / ConfigSchema.h's
		// capture_all_keyboard_input) affects; mouse routing deliberately
		// keeps using SettingsOverlay_IsCapturingInput() unchanged, so that
		// toggle can never touch mouse capture. Whichever this evaluates to
		// AT PRESS TIME is what the matching RELEASE below looks up via the
		// tracking sets -- unaffected by the toggle (or overlay visibility)
		// changing again before the key is let go, same airtight-release
		// guarantee this function already gave M2.
		if ( gamescope::SettingsOverlay_IsCapturingKeyboard() )
		{
			s_setKeysForwardedToOverlay.insert( uLinuxKeycode );
			gamescope::SettingsOverlay_QueueKeyEvent( uLinuxKeycode, true, wlserver_utf8_for_key_press( keyboard, uLinuxKeycode ) );
		}
		else
		{
			s_setKeysForwardedToGame.insert( uLinuxKeycode );
			wlr_seat_set_keyboard( wlserver.wlr.seat, keyboard );
			wlr_seat_keyboard_notify_key( wlserver.wlr.seat, uTimeMs, uLinuxKeycode, bPressed );
		}
	}
	else
	{
		if ( s_setKeysForwardedToOverlay.erase( uLinuxKeycode ) )
		{
			gamescope::SettingsOverlay_QueueKeyEvent( uLinuxKeycode, false );
		}
		else if ( s_setKeysForwardedToGame.erase( uLinuxKeycode ) )
		{
			wlr_seat_set_keyboard( wlserver.wlr.seat, keyboard );
			wlr_seat_keyboard_notify_key( wlserver.wlr.seat, uTimeMs, uLinuxKeycode, bPressed );
		}
		// else: a release with no tracked matching press (e.g. the very
		// first event this process ever saw for this key) -- nothing to
		// release cleanly on either side, drop it.
	}
}

static bool wlserver_pointer_is_locked(); // defined with the motion code below

// Mouse-button analogue of wlserver_dispatch_key(). No hotkey layer sits in
// front of this one (mouse buttons aren't part of the toggle combo), so
// every caller can route straight through it.
static void wlserver_dispatch_mouse_button( uint32_t uLinuxButton, bool bPressed, uint32_t uTimeMs )
{
	if ( bPressed )
	{
		if ( gamescope::SettingsOverlay_IsCapturingInput() )
		{
			s_setMouseButtonsForwardedToOverlay.insert( uLinuxButton );
			gamescope::SettingsOverlay_QueueMouseButton( uLinuxButton, true );
			if ( gamescope::keybinds::CaptureActive() )
				wlserver_ritz_mouse_hotkey( uLinuxButton, true );
		}
		else
		{
			// The zoom's hotkey check runs BEFORE the seat is told about
			// the press (2026-09-14, zoom.consume_button): only that
			// ordering lets "Keep the button from the game" decide to
			// swallow the press before the game ever sees it. The return
			// value is true only for a press that completed the zoom's own
			// chord with the switch on -- see wlserver_check_ritz_keybinds()'s
			// comment.
			if ( wlserver_ritz_mouse_hotkey( uLinuxButton, true ) )
			{
				// Swallowed: never inserted into
				// s_setMouseButtonsForwardedToGame, so the release below
				// must look here instead. There is no ADS to hide the
				// crosshair for when the game never receives the click, so
				// Crosshair_NotifyRightButton is skipped on this path
				// entirely (not just delayed).
				s_setSwallowedButtons.insert( uLinuxButton );
				if ( log_binding.Enabled( LOG_DEBUG ) )
					log_binding.debugf( "zoom: button %u swallowed by zoom.consume_button (never reached the seat).", uLinuxButton );
			}
			else if ( gamescope::TrueSens_OnMousePress( uLinuxButton == BTN_LEFT, !wlserver.bCursorHasImage || wlserver_pointer_is_locked() ) )
			{
				// True Sens' recording clicks (the first and the second left
				// click of an armed or running recording, D24): kept from the
				// game like Zoom's swallow above, so no shot or weapon swap
				// moves the aim. The keybind check above ran first, so a chord
				// bound to the left button still sees the press; the release is
				// dropped by the same swallowed set, whatever the Shell did in
				// between (it opens right after the second click).
				s_setSwallowedButtons.insert( uLinuxButton );
			}
			else
			{
				// A button already held by another source (the autoclicker
				// plus the user's own click) collapses into the one press.
				// `Why:` wlroots counts presses per button (n_pressed in
				// wlr_seat_pointer.c) and only tells the client about the
				// release when the count is back at 0, but this set holds
				// one entry per button -- so two presses would need two
				// releases, and the second is dropped as unmatched below,
				// leaving the game's button held forever.
				if ( !s_setMouseButtonsForwardedToGame.insert( uLinuxButton ).second )
					return;
				wlr_seat_pointer_notify_button( wlserver.wlr.seat, uTimeMs, uLinuxButton, WL_POINTER_BUTTON_STATE_PRESSED );
				wlr_seat_pointer_notify_frame( wlserver.wlr.seat );

				// Crosshair auto-hide (superdoc/features/crosshair.md):
				// observe -- never consume or alter -- a right-click that is
				// going TO THE GAME. Placed on this branch only, so a click
				// the Shell or Launcher captured above, or the zoom
				// swallowed just above, is invisible to it, and after the
				// notify so nothing here can delay the game's own event.
				if ( uLinuxButton == BTN_RIGHT )
					gamescope::Crosshair_NotifyRightButton( true );
			}
		}
	}
	else
	{
		if ( s_setMouseButtonsForwardedToOverlay.erase( uLinuxButton ) )
		{
			gamescope::SettingsOverlay_QueueMouseButton( uLinuxButton, false );
			if ( s_setHeldButtonSyms.count( gamescope::keybinds::ButtonKeysym( uLinuxButton ) ) )
				wlserver_ritz_mouse_hotkey( uLinuxButton, false );
		}
		else if ( s_setSwallowedButtons.erase( uLinuxButton ) )
		{
			// The matching press never reached the game, so the release
			// must not either -- but the hotkey engine still needs to see
			// it: a held zoom's release is what ends the hold
			// (Keybinds.h's ActionInfo::bHeld). The return value is
			// ignored -- a release never completes a chord, so it can
			// never ask to be swallowed itself.
			wlserver_ritz_mouse_hotkey( uLinuxButton, false );
		}
		else if ( s_setMouseButtonsForwardedToGame.erase( uLinuxButton ) )
		{
			wlr_seat_pointer_notify_button( wlserver.wlr.seat, uTimeMs, uLinuxButton, WL_POINTER_BUTTON_STATE_RELEASED );
			wlr_seat_pointer_notify_frame( wlserver.wlr.seat );

			// The release is paired to the PRESS's destination by the
			// tracking set, so a right button pressed in the game and
			// released after the Shell opened still restores the crosshair.
			if ( uLinuxButton == BTN_RIGHT )
				gamescope::Crosshair_NotifyRightButton( false );
			wlserver_ritz_mouse_hotkey( uLinuxButton, false );
		}
		else
		{
			// Unmatched release: nothing to tell the seat (see
			// wlserver_dispatch_key()'s comment), but the hotkey engine
			// still gets it. `Why:` the press dedupe above can leave the
			// real release unmatched (the synthetic one consumed the set
			// entry), and its press already put the button into
			// s_setHeldButtonSyms. A no-op if the button isn't held.
			wlserver_ritz_mouse_hotkey( uLinuxButton, false );
		}
	}
}

static void wlserver_handle_modifiers(struct wl_listener *listener, void *data)
{
	struct wlr_keyboard *keyboard = &wlserver.keyboard_group->keyboard;

	wlr_seat_set_keyboard( wlserver.wlr.seat, keyboard );
	wlr_seat_keyboard_notify_modifiers( wlserver.wlr.seat, &keyboard->modifiers );

	bump_input_counter();
}

static void wlserver_handle_key(struct wl_listener *listener, void *data)
{
	struct wlr_keyboard *keyboard = &wlserver.keyboard_group->keyboard;
	struct wlr_keyboard_key_event *event = (struct wlr_keyboard_key_event *) data;

	// Null binds (Overlay/NullBinds.h): the OTHER physical-keyboard entry
	// point wlserver_key() does not cover -- the real hardware keyboard
	// group behind wlroots' OWN libinput backend (DRM/embedded mode, i.e.
	// gamescope owning the display directly with a real keyboard attached;
	// wlserver_new_input() groups every such device into
	// wlserver.keyboard_group and this listener fires on its events.key).
	// This path calls straight into wlserver_process_hotkeys()/
	// wlserver_dispatch_key() below and never through wlserver_key() at
	// all, so without this it would be a silent gap: null binds would work
	// nested (SDL/Wayland backend, LibInputHandler.cpp's own headless/VR
	// libinput context, InputEmulation.cpp) but do nothing for a real
	// keyboard in embedded mode. Safe to consume here even though it skips
	// this function's own xkb/hotkey/dispatch work for the real event: the
	// GROUP keyboard's xkb_state is already advanced by wlroots itself
	// before this listener ever runs (unlike the virtual keyboard device
	// wlserver_key() advances by hand), and every synthetic emit
	// NullBinds_OnKey() produces goes out through wlserver_key() on that
	// same virtual device regardless of which physical path saw the real
	// key -- one consistent synthetic-output path no matter which entry
	// point triggered it.
	if ( !gamescope::NullBinds_IsInjecting()
	  && !gamescope::SettingsOverlay_IsCapturingKeyboard()
	  && gamescope::NullBinds_OnKey( event->keycode, event->state == WL_KEYBOARD_KEY_STATE_PRESSED, event->time_msec ) )
		return;

	xkb_keycode_t keycode = event->keycode + 8;
	xkb_keysym_t keysym = xkb_state_key_get_one_sym(keyboard->xkb_state, keycode);

#if HAVE_SESSION
	if (wlserver.wlr.session && event->state == WL_KEYBOARD_KEY_STATE_PRESSED && keysym >= XKB_KEY_XF86Switch_VT_1 && keysym <= XKB_KEY_XF86Switch_VT_12) {
		unsigned vt = keysym - XKB_KEY_XF86Switch_VT_1 + 1;
		wlr_session_change_vt(wlserver.wlr.session, vt);
		return;
	}
#endif

	// TODO: Remove the below hack when Steam is shipping
	// `gamescope_action_binding_manager` in Steam Stable
	// as it can just use a keybind to grab these always.
	bool forbidden_key =
		keysym == XKB_KEY_XF86AudioLowerVolume ||
		keysym == XKB_KEY_XF86AudioRaiseVolume ||
		keysym == XKB_KEY_XF86PowerOff;
	if ( ( event->state == WL_KEYBOARD_KEY_STATE_PRESSED || event->state == WL_KEYBOARD_KEY_STATE_RELEASED ) && forbidden_key )
	{
		// Always send volume+/- to root server only, to avoid it reaching the game.
		struct wlr_surface *old_kb_surf = wlserver.kb_focus_surface;
		struct wlr_surface *new_kb_surf = steamcompmgr_get_server_input_surface( 0 );
		if ( new_kb_surf )
		{
			// This key skips hotkey processing, so drop any press we
			// recorded for it or the stale sym would wedge every binding.
			wlserver.mapPressedHotkeyKeys.erase( { keyboard, keycode } );

			wlserver_keyboardfocus( new_kb_surf, false );
			wlr_seat_set_keyboard( wlserver.wlr.seat, keyboard );
			wlr_seat_keyboard_notify_key( wlserver.wlr.seat, event->time_msec, event->keycode, event->state );
			wlserver_keyboardfocus( old_kb_surf, false );
			return;
		}
	}
	
	if ( !wlserver_process_hotkeys( keyboard, event->keycode, event->state == WL_KEYBOARD_KEY_STATE_PRESSED ) )
	{
		wlserver_dispatch_key( keyboard, event->keycode, event->state == WL_KEYBOARD_KEY_STATE_PRESSED, event->time_msec );
	}

	bump_input_counter();
}

// The one place a zwp_relative_pointer_v1.relative_motion leaves for the
// client. Sent alongside EVERY pointer movement, locked or not, exactly as
// upstream and every wlroots/Mutter/KWin host do -- see wlserver_mousemotion()
// for why the 2026-08-28 "relative only while locked" rule had to go.
static void wlserver_perform_rel_pointer_motion(double unaccel_dx, double unaccel_dy)
{
	assert( wlserver_is_lock_held() );

	wlserver.ulRelativeMotionsSent.fetch_add( 1, std::memory_order_relaxed );
	wlr_relative_pointer_manager_v1_send_relative_motion( wlserver.relative_pointer_manager, wlserver.wlr.seat, 0, unaccel_dx, unaccel_dy, unaccel_dx, unaccel_dy );
}

static void wlserver_handle_pointer_motion(struct wl_listener *listener, void *data)
{
	struct wlr_pointer_motion_event *event = (struct wlr_pointer_motion_event *) data;

	wlserver_mousemotion(event->unaccel_dx, event->unaccel_dy, event->time_msec, uint64_t( event->time_msec ) * 1000);
}

void wlserver_open_steam_menu( bool qam )
{
	gamescope_xwayland_server_t *server = wlserver_get_xwayland_server( 0 );
	if (!server)
		return;

	uint32_t keycode = qam ? XK_2 : XK_1;

	XTestFakeKeyEvent(server->get_xdisplay(), XKeysymToKeycode( server->get_xdisplay(), XK_Control_L ), True, CurrentTime);
	XTestFakeKeyEvent(server->get_xdisplay(), XKeysymToKeycode( server->get_xdisplay(), keycode ), True, CurrentTime);

	XTestFakeKeyEvent(server->get_xdisplay(), XKeysymToKeycode( server->get_xdisplay(), keycode ), False, CurrentTime);
	XTestFakeKeyEvent(server->get_xdisplay(), XKeysymToKeycode( server->get_xdisplay(), XK_Control_L ), False, CurrentTime);
}

static void wlserver_handle_pointer_button(struct wl_listener *listener, void *data)
{
	struct wlserver_pointer *pointer = wl_container_of( listener, pointer, button );
	struct wlr_pointer_button_event *event = (struct wlr_pointer_button_event *) data;

	// M2: this is the DRM/libinput raw-device path, which bypasses
	// wlserver_mousebutton() entirely -- route through the same
	// game-vs-overlay dispatch so it isn't a gap in capture on that backend.
	wlserver_dispatch_mouse_button( event->button, event->state == WL_POINTER_BUTTON_STATE_PRESSED, event->time_msec );
}

static void wlserver_handle_pointer_axis(struct wl_listener *listener, void *data)
{
	struct wlserver_pointer *pointer = wl_container_of( listener, pointer, axis );
	struct wlr_pointer_axis_event *event = (struct wlr_pointer_axis_event *) data;

	// M2: same rationale as wlserver_handle_pointer_button() above -- this
	// raw path bypasses wlserver_mousewheel(), so gate it here too. No
	// press/release pairing to track for a scroll tick, unlike buttons/keys.
	if ( gamescope::SettingsOverlay_IsCapturingInput() )
	{
		const double flX = event->orientation == WL_POINTER_AXIS_HORIZONTAL_SCROLL ? event->delta : 0.0;
		const double flY = event->orientation == WL_POINTER_AXIS_VERTICAL_SCROLL ? event->delta : 0.0;
		gamescope::SettingsOverlay_QueueMouseWheel( flX, flY );
		return;
	}

	// "Scroll to change zoom level" (zoom.scroll_adjust, superdoc/features/
	// zoom.md), on the GAME branch only -- same rule as wlserver_mousewheel()
	// below, and this raw libinput/DRM listener path bypasses that function
	// entirely (M2's comment above), so it is gated here too. Only the
	// vertical axis drives the level; either axis is dropped rather than
	// reaching the game, or a horizontal-scroll-bound action (e.g. a weapon
	// switch) would still fire while zoomed.
	if ( gamescope::Zoom_IsActive() && gamescope::Zoom_ScrollAdjustEnabled() )
	{
		if ( event->orientation == WL_POINTER_AXIS_VERTICAL_SCROLL )
		{
			// delta_discrete is in WLR_POINTER_AXIS_DISCRETE_STEP (120) units
			// per notch, same convention as the v120 API wlserver_mousewheel()'s
			// callers already divide by -- prefer it when a device reports it.
			// Falls back to the sign of the continuous delta for a device that
			// reports only that. Wayland's axis sign is positive = scroll
			// DOWN (SettingsOverlay_QueueMouseWheel negates it for ImGui's
			// up-positive convention), so scroll up (zoom in) is negative.
			const double flNotches = event->delta_discrete != 0
				? -(double)event->delta_discrete / (double)WLR_POINTER_AXIS_DISCRETE_STEP
				: ( event->delta != 0.0 ? ( event->delta > 0.0 ? -1.0 : 1.0 ) : 0.0 );
			if ( flNotches != 0.0 )
				gamescope::Zoom_OnScroll( flNotches );
		}
		return;
	}

	wlr_seat_pointer_notify_axis( wlserver.wlr.seat, event->time_msec, event->orientation, event->delta, event->delta_discrete, event->source, event->relative_direction );
}

static void wlserver_handle_pointer_frame(struct wl_listener *listener, void *data)
{
	wlr_seat_pointer_notify_frame( wlserver.wlr.seat );

	bump_input_counter();
}

static inline uint32_t TouchClickModeToLinuxButton( gamescope::TouchClickMode eTouchClickMode )
{
	switch ( eTouchClickMode )
	{
		default:
		case gamescope::TouchClickModes::Hover:
			return 0;
		case gamescope::TouchClickModes::Trackpad:
		case gamescope::TouchClickModes::Left:
			return BTN_LEFT;
		case gamescope::TouchClickModes::Right:
			return BTN_RIGHT;
		case gamescope::TouchClickModes::Middle:
			return BTN_MIDDLE;
	}
}

std::atomic<bool> g_bPendingTouchMovement = { false };

static void wlserver_touch_associate_connector(struct wlserver_touch *touch)
{
	if (touch->connector != nullptr) return;

	// Heuristic to associate a monitor to a touch input device:
	//  - if a touchscreen's bus is I²C, it can very likely be associated to an internal monitor.
	//  - if its bus is USB, it can be associated to an external monitor.
	// This isn't perfect, but we can't rely on the physical sizes reported by both devices,
	// because it's not uncommon for touchscreens to report wildly incorrect sizes.
	gamescope::IBackendConnector* connector = nullptr;
	struct libinput_device *lidev = wlr_libinput_get_device_handle(&touch->wlr->base);
	struct udev_device *dev = libinput_device_get_udev_device(lidev);
	auto *parent = dev;
	while (parent) {
		const char *subsystem = udev_device_get_subsystem(parent);
		if (subsystem) {
			if (strcmp( subsystem, "i2c" ) == 0) {
				connector = GetBackend()->GetConnector(gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL);
				break;
			} else if (strcmp( subsystem, "usb" ) == 0) {
				connector = GetBackend()->GetConnector(gamescope::GAMESCOPE_SCREEN_TYPE_EXTERNAL);
				break;
			}
		}
		parent = udev_device_get_parent(parent);
	}
	udev_device_unref(dev);
	if (connector != nullptr) {
		touch->connector = connector;
		wl_log.infof("associating connector %s (%s %s) with touch input device %s",
			connector->GetName(), connector->GetMake(), connector->GetModel(),
			libinput_device_get_name(lidev));
	}
}

static void wlserver_handle_touch_down(struct wl_listener *listener, void *data)
{
	struct wlserver_touch *touch = wl_container_of( listener, touch, down );
	struct wlr_touch_down_event *event = (struct wlr_touch_down_event *) data;

	wlserver_touch_associate_connector( touch );
	wlserver_touchdown( event->x, event->y, event->touch_id, event->time_msec, touch->connector );
}

static void wlserver_handle_touch_up(struct wl_listener *listener, void *data)
{
	struct wlserver_touch *touch = wl_container_of( listener, touch, up );
	struct wlr_touch_up_event *event = (struct wlr_touch_up_event *) data;

	wlserver_touchup( event->touch_id, event->time_msec );
}

static void wlserver_handle_touch_motion(struct wl_listener *listener, void *data)
{
	struct wlserver_touch *touch = wl_container_of( listener, touch, motion );
	struct wlr_touch_motion_event *event = (struct wlr_touch_motion_event *) data;

	wlserver_touch_associate_connector( touch );
	wlserver_touchmotion( event->x, event->y, event->touch_id, event->time_msec, false, touch->connector );
}

static void wlserver_handle_pointer_destroy(struct wl_listener *listener, void *data)
{
	struct wlserver_pointer *pointer = wl_container_of( listener, pointer, destroy );

	wl_list_remove( &pointer->motion.link );
	wl_list_remove( &pointer->button.link );
	wl_list_remove( &pointer->axis.link );
	wl_list_remove( &pointer->frame.link );
	wl_list_remove( &pointer->destroy.link );
	free( pointer );
}

static void wlserver_handle_touch_destroy(struct wl_listener *listener, void *data)
{
	struct wlserver_touch *touch = wl_container_of( listener, touch, destroy );

	wl_list_remove( &touch->down.link );
	wl_list_remove( &touch->up.link );
	wl_list_remove( &touch->motion.link );
	wl_list_remove( &touch->destroy.link );
	free( touch );
}

static void wlserver_new_input(struct wl_listener *listener, void *data)
{
	struct wlr_input_device *device = (struct wlr_input_device *) data;

	switch ( device->type )
	{
		case WLR_INPUT_DEVICE_KEYBOARD:
		{
			struct wlr_keyboard *keyboard = wlr_keyboard_from_input_device(device);
			wlr_keyboard_set_keymap(keyboard, wlserver.keyboard_group->keyboard.keymap);
			if (!wlr_keyboard_group_add_keyboard(wlserver.keyboard_group, keyboard)) {
				wl_log.errorf("failed to add physical keyboard %s", device->name);
				break;
			}
			// Sync the state of the modifiers and the state of the LEDs
			struct wlr_keyboard_modifiers mods = wlserver.keyboard_group->keyboard.modifiers;
			if (mods.depressed != keyboard->modifiers.depressed ||
				mods.latched != keyboard->modifiers.latched ||
				mods.locked != keyboard->modifiers.locked ||
				mods.group != keyboard->modifiers.group) {
				wlr_keyboard_notify_modifiers(keyboard,
					mods.depressed, mods.latched, mods.locked, mods.group);
			}
		}
		break;
		case WLR_INPUT_DEVICE_POINTER:
		{
			struct wlserver_pointer *pointer = (struct wlserver_pointer *) calloc( 1, sizeof( struct wlserver_pointer ) );

			pointer->wlr = wlr_pointer_from_input_device( device );

			pointer->motion.notify = wlserver_handle_pointer_motion;
			wl_signal_add( &pointer->wlr->events.motion, &pointer->motion );
			pointer->button.notify = wlserver_handle_pointer_button;
			wl_signal_add( &pointer->wlr->events.button, &pointer->button );
			pointer->axis.notify = wlserver_handle_pointer_axis;
			wl_signal_add( &pointer->wlr->events.axis, &pointer->axis);
			pointer->frame.notify = wlserver_handle_pointer_frame;
			wl_signal_add( &pointer->wlr->events.frame, &pointer->frame);
			pointer->destroy.notify = wlserver_handle_pointer_destroy;
			wl_signal_add( &device->events.destroy, &pointer->destroy);
		}
		break;
		case WLR_INPUT_DEVICE_TOUCH:
		{
			struct wlserver_touch *touch = (struct wlserver_touch *) calloc( 1, sizeof( struct wlserver_touch ) );

			touch->wlr = wlr_touch_from_input_device( device );

			touch->down.notify = wlserver_handle_touch_down;
			wl_signal_add( &touch->wlr->events.down, &touch->down );
			touch->up.notify = wlserver_handle_touch_up;
			wl_signal_add( &touch->wlr->events.up, &touch->up );
			touch->motion.notify = wlserver_handle_touch_motion;
			wl_signal_add( &touch->wlr->events.motion, &touch->motion );
			touch->destroy.notify = wlserver_handle_touch_destroy;
			wl_signal_add( &device->events.destroy, &touch->destroy);

			wlserver_touch_associate_connector( touch );
		}
		break;
		default:
			break;
	}
}

static struct wl_listener new_input_listener = { .notify = wlserver_new_input };

wlserver_wl_surface_info *get_wl_surface_info(struct wlr_surface *wlr_surf)
{
	if (!wlr_surf)
		return NULL;
	return reinterpret_cast<wlserver_wl_surface_info *>(wlr_surf->data);
}

static void handle_wl_surface_commit( struct wl_listener *l, void *data )
{
	wlserver_wl_surface_info *surf = wl_container_of( l, surf, commit );
	xwayland_surface_commit(surf->wlr);
}

static void wlserver_xdg_surface_info_finish( struct wlserver_xdg_surface_info *info )
{
	{
		std::unique_lock lock( g_wlserver_xdg_shell_windows_lock );
		std::erase_if( wlserver.xdg_wins,
			[=]( auto win ) { return win.get() == info->win; } );
	}
	wlserver.xdg_dirty = true;
	info->win = nullptr;

	info->xdg_surface = nullptr;
	info->main_surface = nullptr;
	info->layer_surface = nullptr;
	info->mapped = false;

	wl_list_remove( &info->map.link );
	wl_list_remove( &info->unmap.link );
	wl_list_remove( &info->destroy.link );
}

static void handle_wl_surface_destroy( struct wl_listener *l, void *data )
{
	wlserver_wl_surface_info *surf = wl_container_of( l, surf, destroy );
	if (surf->x11_surface)
	{
		wlserver_x11_surface_info *x11_surface = surf->x11_surface;

		wlserver_x11_surface_info_finish(x11_surface);
		// Re-init it so it can be destroyed for good on the x11 side.
		// This just clears it out from the main wl surface mainly.
		//
		// wl_list_remove leaves stuff in a weird state, so we need to call
		// this to re-init the list to avoid a crash.
		wlserver_x11_surface_info_init(x11_surface, x11_surface->xwayland_server, x11_surface->x11_id);
	}

	if ( surf->xdg_surface )
	{
		wlserver_xdg_surface_info_finish( surf->xdg_surface );
		surf->xdg_surface = nullptr;
	}

	if ( surf->wlr == wlserver.mouse_focus_surface )
		wlserver.mouse_focus_surface = nullptr;

	if ( surf->wlr == wlserver.kb_focus_surface )
		wlserver.kb_focus_surface = nullptr;

	wlserver.current_dropdown_surfaces.erase( surf->wlr );

	for (auto it = g_PendingCommits.begin(); it != g_PendingCommits.end();)
	{
		if (it->surf == surf->wlr)
		{
			// We owned the buffer lock, so unlock it here.
			wlr_buffer_unlock(it->buf);
			it = g_PendingCommits.erase(it);
		}
		else
		{
			it++;
		}
	}

	for (auto& feedback : surf->pending_presentation_feedbacks)
	{
		wp_presentation_feedback_send_discarded(feedback);
		wl_resource_destroy(feedback);
	}
	surf->pending_presentation_feedbacks.clear();

	if ( surf->pSyncobjSurface )
	{
		surf->pSyncobjSurface->Detach();
		assert( surf->pSyncobjSurface == nullptr );
	}

	surf->wlr->data = nullptr;

	for ( wl_resource *pSwapchain : surf->gamescope_swapchains )
	{
		wl_resource_set_user_data( pSwapchain, nullptr );
	}

	wl_list_remove( &surf->commit.link );
	wl_list_remove( &surf->destroy.link );

	delete surf;
}

static void wlserver_new_surface(struct wl_listener *l, void *data)
{
	struct wlr_surface *wlr_surf = (struct wlr_surface *)data;
	uint32_t id = wl_resource_get_id(wlr_surf->resource);

	wlserver_wl_surface_info *wl_surface_info = new wlserver_wl_surface_info;
	wl_surface_info->wlr = wlr_surf;

	wl_surface_info->destroy.notify = handle_wl_surface_destroy;
	wl_signal_add( &wlr_surf->events.destroy, &wl_surface_info->destroy );

	wl_surface_info->commit.notify = handle_wl_surface_commit;
	wl_signal_add( &wlr_surf->events.commit, &wl_surface_info->commit );

	wlr_surf->data = wl_surface_info;

	struct wlserver_x11_surface_info *s, *tmp;
	wl_list_for_each_safe(s, tmp, &pending_surfaces, pending_link)
	{
		if (s->wl_id == id && s->main_surface == nullptr)
		{
			wlserver_x11_surface_info_set_wlr( s, wlr_surf, false );
		}
	}
}

static struct wl_listener new_surface_listener = { .notify = wlserver_new_surface };

void gamescope_xwayland_server_t::destroy_content_override( struct wlserver_content_override *co )
{
#ifdef GAMESCOPE_SWAPCHAIN_DEBUG
	wl_log.infof( "destroy_content_override REAL: co: %p co->surface: %p co->x11_window: 0x%x co->gamescope_swapchain: %p", co, co->surface, co->x11_window, co->gamescope_swapchain );
#endif
	if ( co->surface )
	{
		wlserver_wl_surface_info *wl_surface_info = get_wl_surface_info( co->surface );
		if ( wl_surface_info )
			wl_surface_info->x11_surface = nullptr;
	}

	if ( co->gamescope_swapchain )
	{
		gamescope_swapchain_send_retired(co->gamescope_swapchain);
	}
	wl_list_remove( &co->surface_destroy_listener.link );
	content_overrides.erase( co->x11_window );
	free( co );
}
void gamescope_xwayland_server_t::destroy_content_override( struct wlserver_x11_surface_info *x11_surface, struct wlr_surface *surf )
{
#ifdef GAMESCOPE_SWAPCHAIN_DEBUG
	wl_log.infof( "destroy_content_override LOOKUP: x11_surface: %p x11_window: 0x%x surf: %p", x11_surface, x11_surface->x11_id, surf );
#endif
	auto iter = content_overrides.find( x11_surface->x11_id );
	if (iter == content_overrides.end())
		return;

	if ( x11_surface->override_surface == surf )
		x11_surface->override_surface = nullptr;

	struct wlserver_content_override *co = iter->second;

#ifdef GAMESCOPE_SWAPCHAIN_DEBUG
	wl_log.infof( "destroy_content_override LOOKUP FOUND: x11_surface: %p x11_window: 0x%x surf: %p co: %p co->surface: %p", x11_surface, x11_surface->x11_id, surf, co, co->surface );
#endif

	co->gamescope_swapchain = nullptr;
	if (co->surface == surf)
		destroy_content_override(iter->second);
}

void gamescope_xwayland_server_t::clear_content_override_swapchain( struct wl_resource *gamescope_swapchain_resource )
{
	for ( auto &iter : content_overrides )
	{
		if ( iter.second->gamescope_swapchain == gamescope_swapchain_resource )
		{
#ifdef GAMESCOPE_SWAPCHAIN_DEBUG
			wl_log.infof( "clear_content_override_swapchain swapchain: %p co: %p", gamescope_swapchain_resource, iter.second );
#endif
			iter.second->gamescope_swapchain = nullptr;
		}
	}
}

static void content_override_handle_surface_destroy( struct wl_listener *listener, void *data )
{
	struct wlserver_content_override *co = wl_container_of( listener, co, surface_destroy_listener );
	gamescope_xwayland_server_t *server = co->server;
	assert( server );
	server->destroy_content_override( co );
}

static void gamescope_swapchain_destroy_co( struct wl_resource *resource );

void gamescope_xwayland_server_t::handle_override_window_content( struct wl_client *client, struct wl_resource *gamescope_swapchain_resource, struct wlr_surface *surface, uint32_t x11_window )
{
	wlserver_x11_surface_info *x11_surface = lookup_x11_surface_info_from_xid( this, x11_window );
	// If we found an x11_surface, go back up to our parent.
	if ( x11_surface )
		x11_window = x11_surface->x11_id;

#ifdef GAMESCOPE_SWAPCHAIN_DEBUG
	wl_log.infof( "handle_override_window_content: (1) x11_window: 0x%x swapchain_resource: %p surface: %p", x11_window, gamescope_swapchain_resource, surface );
#endif

	if ( content_overrides.count( x11_window ) ) {
		if ( content_overrides[x11_window]->gamescope_swapchain == gamescope_swapchain_resource )
			return;
#ifdef GAMESCOPE_SWAPCHAIN_DEBUG
		wl_log.infof( "handle_override_window_content: (2) DESTROYING x11_window: 0x%x old_swapchain: %p new_swapchain: %p", x11_window, content_overrides[x11_window]->gamescope_swapchain, gamescope_swapchain_resource );
#endif
		destroy_content_override( content_overrides[ x11_window ] );
	}

	if ( gamescope_swapchain_resource )
	{
		gamescope_swapchain_destroy_co( gamescope_swapchain_resource );
	}

	struct wlserver_content_override *co = (struct wlserver_content_override *)calloc(1, sizeof(*co));
	co->server = this;
	co->surface = surface;
	co->x11_window = x11_window;
	co->gamescope_swapchain = gamescope_swapchain_resource;
	co->surface_destroy_listener.notify = content_override_handle_surface_destroy;
	wl_signal_add( &surface->events.destroy, &co->surface_destroy_listener );
	content_overrides[ x11_window ] = co;

#ifdef GAMESCOPE_SWAPCHAIN_DEBUG
	wl_log.infof( "handle_override_window_content: (3) x11_window: 0x%x swapchain_resource: %p surface: %p co: %p", x11_window, gamescope_swapchain_resource, surface, co );
#endif

	if ( x11_surface )
		wlserver_x11_surface_info_set_wlr( x11_surface, surface, true );

    if ( x11_surface )
    {
        for (auto it = g_PendingCommits.begin(); it != g_PendingCommits.end();)
        {
            if (it->surf == surface)
            {
                PendingCommit_t pending = *it;

                // Still have the buffer lock from before...
                assert(x11_surface);
                assert(x11_surface->xwayland_server);
                x11_surface->xwayland_server->wayland_commit( pending.surf, pending.buf );

                it = g_PendingCommits.erase(it);
            }
            else
            {
                it++;
            }
        }
    }
}

struct wl_client *gamescope_xwayland_server_t::get_client()
{
	if (!xwayland_server)
		return nullptr;

	return xwayland_server->client;
}

struct wlr_output *gamescope_xwayland_server_t::get_output()
{
	return output;
}

struct wlr_output_state *gamescope_xwayland_server_t::get_output_state()
{
	return output_state;
}





static void gamescope_xwayland_handle_override_window_content( struct wl_client *client, struct wl_resource *resource, struct wl_resource *surface_resource, uint32_t x11_window )
{
	// This should ideally use the surface's xwayland, but we don't know it.
	// We probably need to change our override_window_content protocol to add a
	// xwayland socket name.
	//
	// Right now, the surface -> xwayland association comes from the
	// handle_wl_id stuff from steamcompmgr.
	// However, this surface has no associated X window, and won't recieve
	// wl_id stuff as it's meant to replace another window's surface
	// which we can't do without knowing the x11_window's xwayland server
	// here for it to do that override logic in the first place.
	//
	// So... Just assume it comes from server 0 for now.
	gamescope_xwayland_server_t *server = wlserver_get_xwayland_server( 0 );
	assert( server );
	struct wlr_surface *surface = wlr_surface_from_resource( surface_resource );
	server->handle_override_window_content(client, nullptr, surface, x11_window);
}

static void gamescope_xwayland_handle_destroy( struct wl_client *client, struct wl_resource *resource )
{
	wl_resource_destroy( resource );
}

static const struct gamescope_xwayland_interface gamescope_xwayland_impl = {
	.destroy = gamescope_xwayland_handle_destroy,
	.override_window_content = gamescope_xwayland_handle_override_window_content,
};

static void gamescope_xwayland_bind( struct wl_client *client, void *data, uint32_t version, uint32_t id )
{
	struct wl_resource *resource = wl_resource_create( client, &gamescope_xwayland_interface, version, id );
	wl_resource_set_implementation( resource, &gamescope_xwayland_impl, NULL, NULL );
}

static void create_gamescope_xwayland( void )
{
	uint32_t version = 1;
	wl_global_create( wlserver.display, &gamescope_xwayland_interface, version, NULL, gamescope_xwayland_bind );
}









static void gamescope_swapchain_destroy_co( struct wl_resource *resource )
{
#ifdef GAMESCOPE_SWAPCHAIN_DEBUG
	wl_log.infof( "gamescope_swapchain_destroy_co swapchain: %p", resource );
#endif
	wlserver_wl_surface_info *wl_surface_info = (wlserver_wl_surface_info *)wl_resource_get_user_data( resource );
	if ( wl_surface_info )
	{
#ifdef GAMESCOPE_SWAPCHAIN_DEBUG
		wl_log.infof( "gamescope_swapchain_destroy_co swapchain: %p GOT WAYLAND SURFACE", resource );
#endif
		wlserver_x11_surface_info *x11_surface = wl_surface_info->x11_surface;
		if (x11_surface)
		{
#ifdef GAMESCOPE_SWAPCHAIN_DEBUG
			wl_log.infof( "gamescope_swapchain_destroy_co swapchain: %p GOT X11 SURFACE", resource );
#endif
			x11_surface->xwayland_server->destroy_content_override( x11_surface, wl_surface_info->wlr );
		}
	}
}

static void gamescope_swapchain_handle_resource_destroy( struct wl_resource *resource )
{
#ifdef GAMESCOPE_SWAPCHAIN_DEBUG
	wl_log.infof( "gamescope_swapchain_handle_resource_destroy swapchain: %p", resource );
#endif

	gamescope_xwayland_server_t *server = NULL;
	for (size_t i = 0; (server = wlserver_get_xwayland_server(i)); i++)
		server->clear_content_override_swapchain( resource );

	wlserver_wl_surface_info *wl_surface_info = (wlserver_wl_surface_info *)wl_resource_get_user_data( resource );
	if ( wl_surface_info )
	{
		gamescope_swapchain_destroy_co( resource );
		std::erase(wl_surface_info->gamescope_swapchains, resource);
	}
}

static void gamescope_swapchain_destroy( struct wl_client *client, struct wl_resource *resource )
{
	wl_resource_destroy( resource );
}

static void gamescope_swapchain_override_window_content( struct wl_client *client, struct wl_resource *resource, uint32_t server_id, uint32_t x11_window )
{
	wlserver_wl_surface_info *wl_surface_info = (wlserver_wl_surface_info *)wl_resource_get_user_data( resource );

	gamescope_xwayland_server_t *server = wlserver_get_xwayland_server( server_id );
	assert( server );
	server->handle_override_window_content(client, resource, wl_surface_info->wlr, x11_window);
}

static void gamescope_swapchain_swapchain_feedback( struct wl_client *client, struct wl_resource *resource,
	uint32_t image_count,
	uint32_t vk_format,
	uint32_t vk_colorspace,
	uint32_t vk_composite_alpha,
	uint32_t vk_pre_transform,
	uint32_t vk_clipped,
	const char *vk_engine_name)
{
	wlserver_wl_surface_info *wl_info = (wlserver_wl_surface_info *)wl_resource_get_user_data( resource );
	if ( wl_info )
	{
		wl_info->swapchain_feedback = std::make_unique<wlserver_vk_swapchain_feedback>(wlserver_vk_swapchain_feedback{
			.image_count = image_count,
			.vk_format = VkFormat(vk_format),
			.vk_colorspace = VkColorSpaceKHR(vk_colorspace),
			.vk_composite_alpha = VkCompositeAlphaFlagBitsKHR(vk_composite_alpha),
			.vk_pre_transform = VkSurfaceTransformFlagBitsKHR(vk_pre_transform),
			.vk_clipped = VkBool32(vk_clipped),
			.vk_engine_name = std::make_shared<std::string>(vk_engine_name),
			.hdr_metadata_blob = nullptr,
		});
	}
}

static void gamescope_swapchain_set_hdr_metadata( struct wl_client *client, struct wl_resource *resource,
	uint32_t display_primary_red_x,
	uint32_t display_primary_red_y,
	uint32_t display_primary_green_x,
	uint32_t display_primary_green_y,
	uint32_t display_primary_blue_x,
	uint32_t display_primary_blue_y,
	uint32_t white_point_x,
	uint32_t white_point_y,
	uint32_t max_display_mastering_luminance,
	uint32_t min_display_mastering_luminance,
	uint32_t max_cll,
	uint32_t max_fall)
{
	wlserver_wl_surface_info *wl_info = (wlserver_wl_surface_info *)wl_resource_get_user_data( resource );

	if ( wl_info )
	{
		if ( !wl_info->swapchain_feedback ) {
			wl_log.errorf("set_hdr_metadata with no swapchain_feedback.");
			return;
		}

		// Check validity of this metadata,
		// if it's garbage, just toss it...
		if (!max_cll || !max_fall || (!white_point_x && !white_point_y))
			return;

		hdr_output_metadata metadata = {};
		metadata.metadata_type = 0;

		hdr_metadata_infoframe& infoframe = metadata.hdmi_metadata_type1;
		infoframe.eotf = HDMI_EOTF_ST2084;
		infoframe.metadata_type = 0;
		infoframe.display_primaries[0].x = display_primary_red_x;
		infoframe.display_primaries[0].y = display_primary_red_y;
		infoframe.display_primaries[1].x = display_primary_green_x;
		infoframe.display_primaries[1].y = display_primary_green_y;
		infoframe.display_primaries[2].x = display_primary_blue_x;
		infoframe.display_primaries[2].y = display_primary_blue_y;
		infoframe.white_point.x = white_point_x;
		infoframe.white_point.y = white_point_y;
		infoframe.max_display_mastering_luminance = max_display_mastering_luminance;
		infoframe.min_display_mastering_luminance = min_display_mastering_luminance;
		infoframe.max_cll = max_cll;
		infoframe.max_fall = max_fall;

		wl_info->swapchain_feedback->hdr_metadata_blob = GetBackend()->CreateBackendBlob( metadata );
	}
}

static void gamescope_swapchain_set_present_time( struct wl_client *client, struct wl_resource *resource,
	uint32_t present_id,
	uint32_t desired_present_time_hi,
	uint32_t desired_present_time_lo)
{
	wlserver_wl_surface_info *wl_info = (wlserver_wl_surface_info *)wl_resource_get_user_data( resource );

	if ( wl_info )
	{
		wl_info->present_id = present_id;
		wl_info->desired_present_time = (uint64_t(desired_present_time_hi) << 32) | desired_present_time_lo;
	}
}

static void gamescope_swapchain_set_present_mode( struct wl_client *client, struct wl_resource *resource, uint32_t present_mode )
{
	wlserver_wl_surface_info *wl_info = (wlserver_wl_surface_info *)wl_resource_get_user_data( resource );

	if ( wl_info )
	{
		wl_info->oCurrentPresentMode = VkPresentModeKHR( present_mode );
	}
}

static const struct gamescope_swapchain_interface gamescope_swapchain_impl = {
	.destroy = gamescope_swapchain_destroy,
	.override_window_content = gamescope_swapchain_override_window_content,
	.swapchain_feedback = gamescope_swapchain_swapchain_feedback,
	.set_present_mode = gamescope_swapchain_set_present_mode,
	.set_hdr_metadata = gamescope_swapchain_set_hdr_metadata,
	.set_present_time = gamescope_swapchain_set_present_time,
};

static void gamescope_swapchain_factory_v2_destroy( struct wl_client *client, struct wl_resource *resource )
{
	wl_resource_destroy( resource );
}

static void gamescope_swapchain_factory_v2_create_swapchain( struct wl_client *client, struct wl_resource *resource, struct wl_resource *surface_resource, uint32_t id )
{
	struct wlr_surface *surface = wlr_surface_from_resource( surface_resource );

	wlserver_wl_surface_info *wl_surface_info = get_wl_surface_info(surface);

	struct wl_resource *gamescope_swapchain_resource
		= wl_resource_create( client, &gamescope_swapchain_interface, wl_resource_get_version( resource ), id );
	wl_resource_set_implementation( gamescope_swapchain_resource, &gamescope_swapchain_impl, wl_surface_info, gamescope_swapchain_handle_resource_destroy );

	if (wl_surface_info->gamescope_swapchains.size())
		wl_log.errorf("create_swapchain: Surface already had a gamescope_swapchain! Warning!");

	wl_surface_info->gamescope_swapchains.emplace_back( gamescope_swapchain_resource );
	// refresh_cycle is sent when the value changes, per surface: a swapchain made later on
	// the same surface (a resize) would never get it and the layer would assume 16.7 ms.
	// Make the next present send it again.
	wl_surface_info->last_refresh_cycle = 0;
}

static const struct gamescope_swapchain_factory_v2_interface gamescope_swapchain_factory_v2_impl = {
	.destroy = gamescope_swapchain_factory_v2_destroy,
	.create_swapchain = gamescope_swapchain_factory_v2_create_swapchain,
};

static void gamescope_swapchain_factory_v2_bind( struct wl_client *client, void *data, uint32_t version, uint32_t id )
{
	struct wl_resource *resource = wl_resource_create( client, &gamescope_swapchain_factory_v2_interface, version, id );
	wl_resource_set_implementation( resource, &gamescope_swapchain_factory_v2_impl, NULL, NULL );
}

static void create_gamescope_swapchain_factory_v2( void )
{
	uint32_t version = 1;
	wl_global_create( wlserver.display, &gamescope_swapchain_factory_v2_interface, version, NULL, gamescope_swapchain_factory_v2_bind );
}













#if HAVE_PIPEWIRE
static void gamescope_pipewire_handle_destroy( struct wl_client *client, struct wl_resource *resource )
{
	wl_resource_destroy( resource );
}

static const struct gamescope_pipewire_interface gamescope_pipewire_impl = {
	.destroy = gamescope_pipewire_handle_destroy,
};

static void gamescope_pipewire_bind( struct wl_client *client, void *data, uint32_t version, uint32_t id )
{
	struct wl_resource *resource = wl_resource_create( client, &gamescope_pipewire_interface, version, id );
	wl_resource_set_implementation( resource, &gamescope_pipewire_impl, NULL, NULL );

	gamescope_pipewire_send_stream_node( resource, get_pipewire_stream_node_id() );
}

static void create_gamescope_pipewire( void )
{
	uint32_t version = 1;
	wl_global_create( wlserver.display, &gamescope_pipewire_interface, version, NULL, gamescope_pipewire_bind );
}
#endif

//

static void gamescope_control_set_app_target_refresh_cycle( struct wl_client *client, struct wl_resource *resource, uint32_t fps, uint32_t flags )
{
	auto display_type = gamescope::GAMESCOPE_SCREEN_TYPE_EXTERNAL;
	if ( flags & GAMESCOPE_CONTROL_TARGET_REFRESH_CYCLE_FLAG_INTERNAL_DISPLAY )
		display_type = gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL;

	steamcompmgr_set_app_refresh_cycle_override(
		display_type,
		fps,
		!!( flags & GAMESCOPE_CONTROL_TARGET_REFRESH_CYCLE_FLAG_ALLOW_REFRESH_SWITCHING ),
		!( flags & GAMESCOPE_CONTROL_TARGET_REFRESH_CYCLE_FLAG_ONLY_CHANGE_REFRESH_RATE ) );
}

static void gamescope_control_take_screenshot( struct wl_client *client, struct wl_resource *resource, const char *path, uint32_t type, uint32_t flags )
{
	gamescope::CScreenshotManager::Get().TakeScreenshot( gamescope::GamescopeScreenshotInfo
	{
		.szScreenshotPath = path,
		.eScreenshotType  = (gamescope_control_screenshot_type)type,
		.uScreenshotFlags = flags,
		.bWaylandRequested = true,
	} );
}

void drm_sleep_screen( gamescope::GamescopeScreenType eType, bool bSleep );

static void gamescope_control_display_sleep( struct wl_client *client, struct wl_resource *resource, uint32_t display_type_flags, uint32_t flags )
{
	if ( flags & ( GAMESCOPE_CONTROL_DISPLAY_SLEEP_FLAGS_SLEEP | GAMESCOPE_CONTROL_DISPLAY_SLEEP_FLAGS_WAKE ) )
	{
		const bool sleep = !!( flags & GAMESCOPE_CONTROL_DISPLAY_SLEEP_FLAGS_SLEEP );
		if ( display_type_flags & GAMESCOPE_CONTROL_DISPLAY_TYPE_FLAGS_EXTERNAL_DISPLAY )
			drm_sleep_screen( gamescope::GAMESCOPE_SCREEN_TYPE_EXTERNAL, sleep );

		if ( display_type_flags & GAMESCOPE_CONTROL_DISPLAY_TYPE_FLAGS_INTERNAL_DISPLAY )
			drm_sleep_screen( gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL, sleep );
	}
}

extern gamescope::ConVar<bool> cv_overlay_unmultiplied_alpha;
extern std::atomic<std::shared_ptr<lut3d_t>> g_ColorMgmtLooks[EOTF_Count];

static gamescope::ConCommand cc_set_look("set_look", "Set a look for a specific EOTF. Eg. set_look mylook.cube (g22 only), set_look pq mylook.cube, set_look mylook_g22.cube mylook_pq.cube",
[]( std::span<std::string_view> args )
{
	if ( args.size() == 2 )
	{
		std::string arg1 = std::string{ args[1] };
		bool bRaisesBlackLevelFloor = false;
		g_ColorMgmtLooks[ EOTF_Gamma22 ] = LoadCubeLut( arg1.c_str(), bRaisesBlackLevelFloor );
		cv_overlay_unmultiplied_alpha = bRaisesBlackLevelFloor;
		g_ColorMgmt.pending.externalDirtyCtr++;
		hasRepaint = true;
	}
	else if ( args.size() == 3 )
	{
		std::string arg2 = std::string{ args[2] };

		bool bRaisesBlackLevelFloor = false;
		if ( args[1] == "g22" || args[1] == "G22")
		{
			g_ColorMgmtLooks[ EOTF_Gamma22 ] = LoadCubeLut( arg2.c_str(), bRaisesBlackLevelFloor );
		}
		else if ( args[1] == "pq" || args[1] == "PQ" )
		{
			g_ColorMgmtLooks[ EOTF_PQ ] = LoadCubeLut( arg2.c_str(), bRaisesBlackLevelFloor );
		}
		else
		{
			std::string arg1 = std::string{ args[1] };

			std::shared_ptr<lut3d_t> pG22LUT;
			std::shared_ptr<lut3d_t> pPQLUT;

			bool bDummy = false;
			pG22LUT = LoadCubeLut( arg1.c_str(), bRaisesBlackLevelFloor );
			pPQLUT = LoadCubeLut( arg2.c_str(), bDummy );

			g_ColorMgmtLooks[ EOTF_Gamma22 ] = pG22LUT;
			g_ColorMgmtLooks[ EOTF_PQ ] = pPQLUT;
		}
		cv_overlay_unmultiplied_alpha = bRaisesBlackLevelFloor;
		g_ColorMgmt.pending.externalDirtyCtr++;
		hasRepaint = true;
	}
	else
	{
		cv_overlay_unmultiplied_alpha = false;
		g_ColorMgmtLooks[ EOTF_Gamma22 ] = nullptr;
		g_ColorMgmtLooks[ EOTF_PQ ] = nullptr;
		g_ColorMgmt.pending.externalDirtyCtr++;
		hasRepaint = true;
	}
});

static void gamescope_control_set_look( struct wl_client *client, struct wl_resource *resource, int g22_fd, int pq_fd, uint32_t flags )
{
	std::shared_ptr<lut3d_t> pG22LUT;
	std::shared_ptr<lut3d_t> pPQLUT;
	bool bRaisesBlackLevelFloor = false;

	if ( g22_fd >= 0 )
	{
		// takes ownership of FD.
		FILE *pG22 = fdopen( g22_fd, "r" );
		if ( pG22 )
		{
			pG22LUT = LoadCubeLut( pG22, bRaisesBlackLevelFloor );
			fclose( pG22 );
		}
		else
		{
			wl_log.errorf_errno( "gamescope_control_set_look error opening g22 lut" );
			close( g22_fd );
		}
		g22_fd = -1;
	}

	if ( pq_fd >= 0 )
	{
		// takes ownership of FD.
		FILE *pPQ = fdopen( pq_fd, "r" );
		if ( pPQ )
		{
			bool bDummy = false;
			pPQLUT = LoadCubeLut( pPQ, bDummy );
			fclose( pPQ );
		}
		else
		{
			wl_log.errorf_errno( "gamescope_control_set_look error opening pq lut" );
			close( pq_fd );
		}
		pq_fd = -1;
	}

	cv_overlay_unmultiplied_alpha = bRaisesBlackLevelFloor;
	g_ColorMgmtLooks[ EOTF_Gamma22 ] = pG22LUT;
	g_ColorMgmtLooks[ EOTF_PQ ] = pPQLUT;
	g_ColorMgmt.pending.externalDirtyCtr++;
	hasRepaint = true;
}

static void gamescope_control_unset_look( struct wl_client *client, struct wl_resource *resource )
{
	cv_overlay_unmultiplied_alpha = false;
	g_ColorMgmtLooks[ EOTF_Gamma22 ] = nullptr;
	g_ColorMgmtLooks[ EOTF_PQ ] = nullptr;
	g_ColorMgmt.pending.externalDirtyCtr++;
	hasRepaint = true;
}

static void gamescope_control_handle_destroy( struct wl_client *client, struct wl_resource *resource )
{
	wl_resource_destroy( resource );
}

static void gamescope_control_request_app_performance_stats( struct wl_client *client, struct wl_resource *resource, uint32_t app_id )
{
	assert( wlserver_is_lock_held() );
	wlserver.app_perf_requests[ app_id ].push_back( resource );
}

void wlserver_app_presented( uint32_t app_id, uint64_t frametime_ns )
{
	assert( wlserver_is_lock_held() );

	auto it = wlserver.app_perf_requests.find( app_id );
	if ( it == wlserver.app_perf_requests.end() )
		return;

	// Fire the response to everyone that requested it
	for ( wl_resource *resource : it->second )
	{
		uint32_t frametime_hi = frametime_ns >> 32;
		uint32_t frametime_lo = frametime_ns & 0xffffffff;

		gamescope_control_send_app_performance_stats( resource, app_id, frametime_lo, frametime_hi );
	}

	// Event fired, clear the request until we get the next one
	wlserver.app_perf_requests.erase( it );
}

static const struct gamescope_control_interface gamescope_control_impl = {
	.destroy = gamescope_control_handle_destroy,
	.set_app_target_refresh_cycle = gamescope_control_set_app_target_refresh_cycle,
	.take_screenshot = gamescope_control_take_screenshot,
	.display_sleep = gamescope_control_display_sleep,
	.set_look = gamescope_control_set_look,
	.unset_look = gamescope_control_unset_look,
	.request_app_performance_stats = gamescope_control_request_app_performance_stats,
};

static uint32_t get_conn_display_info_flags()
{
	gamescope::IBackendConnector *pConn = GetBackend()->GetCurrentConnector();

	if ( !pConn )
		return 0;

	uint32_t flags = 0;
	if ( pConn->GetScreenType() == gamescope::GAMESCOPE_SCREEN_TYPE_INTERNAL )
		flags |= GAMESCOPE_CONTROL_DISPLAY_FLAG_INTERNAL_DISPLAY;
	if ( pConn->SupportsVRR() )
		flags |= GAMESCOPE_CONTROL_DISPLAY_FLAG_SUPPORTS_VRR;
	if ( pConn->GetHDRInfo().bExposeHDRSupport )
		flags |= GAMESCOPE_CONTROL_DISPLAY_FLAG_SUPPORTS_HDR;

	return flags;
}

void wlserver_send_gamescope_control( wl_resource *control )
{
	assert( wlserver_is_lock_held() );

	gamescope::IBackendConnector *pConn = GetBackend()->GetCurrentConnector();
	if ( !pConn )
		return;

	uint32_t flags = get_conn_display_info_flags();

	struct wl_array display_rates;
	wl_array_init(&display_rates);
	if ( pConn->GetValidDynamicRefreshRates().size() )
	{
		for ( uint32_t uRateHz : pConn->GetValidDynamicRefreshRates() )
		{
			uint32_t *ptr = (uint32_t *)wl_array_add( &display_rates, sizeof( uint32_t ) );
			*ptr = uRateHz;
		}
	}
	else if ( g_nOutputRefresh > 0 )
	{
		uint32_t *ptr = (uint32_t *)wl_array_add( &display_rates, sizeof(uint32_t) );
		*ptr = (uint32_t)gamescope::ConvertmHzToHz( g_nOutputRefresh );
	}
	gamescope_control_send_active_display_info( control, pConn->GetName(), pConn->GetMake(), pConn->GetModel(), flags, &display_rates );
	wl_array_release(&display_rates);
}

static void gamescope_control_bind( struct wl_client *client, void *data, uint32_t version, uint32_t id )
{
	struct wl_resource *resource = wl_resource_create( client, &gamescope_control_interface, version, id );
	wl_resource_set_implementation( resource, &gamescope_control_impl, NULL,
	[](struct wl_resource *resource)
	{
		std::erase_if(wlserver.gamescope_controls, [=](struct wl_resource *control) { return control == resource; });
		for ( auto &[ app_id, resources] : wlserver.app_perf_requests )
		{
			std::erase_if( resources, [=]( struct wl_resource *control ) { return control == resource; } );
		}
	});

	// Send feature support
	gamescope_control_send_feature_support( resource, GAMESCOPE_CONTROL_FEATURE_RESHADE_SHADERS, 1, 0 );
	gamescope_control_send_feature_support( resource, GAMESCOPE_CONTROL_FEATURE_DISPLAY_INFO, 1, 0 );
	gamescope_control_send_feature_support( resource, GAMESCOPE_CONTROL_FEATURE_PIXEL_FILTER, 1, 0 );
	gamescope_control_send_feature_support( resource, GAMESCOPE_CONTROL_FEATURE_REFRESH_CYCLE_ONLY_CHANGE_REFRESH_RATE, 1, 0 );
	gamescope_control_send_feature_support( resource, GAMESCOPE_CONTROL_FEATURE_MURA_CORRECTION, 1, 0 );
	gamescope_control_send_feature_support( resource, GAMESCOPE_CONTROL_FEATURE_LOOK, 1, 0 );
	gamescope_control_send_feature_support( resource, GAMESCOPE_CONTROL_FEATURE_PERF_QUERY, 1, 0 );
	gamescope_control_send_feature_support( resource, GAMESCOPE_CONTROL_FEATURE_DONE, 0, 0 );

	wlserver_send_gamescope_control( resource );

	wlserver.gamescope_controls.push_back(resource);
}

static void create_gamescope_control( void )
{
	uint32_t version = 6;
	wl_global_create( wlserver.display, &gamescope_control_interface, version, NULL, gamescope_control_bind );
}

////////////////////////
// gamescope_private
////////////////////////

static void gamescope_private_execute( struct wl_client *client, struct wl_resource *resource, const char *cvar_name, const char *value )
{
	std::vector<std::string_view> args;
	args.emplace_back( cvar_name );
	// `value` is one wire string but may itself carry more than one
	// space-separated argument (e.g. gamescopectl's "screenshot" command
	// wants a path AND a screenshot_type, since gamescopectl's own CLI
	// collapses everything after the command name into this single field --
	// see the `never-interrupt-the-users-session` memory note for the
	// quoted-single-argument form this requires). Split it the same way
	// ConCommand::CallWithArgString() (convar.h) already splits a typed
	// console/script command line, rather than inventing a second
	// mini-parser here.
	gamescope::Split( args, value, " " );
	if ( gamescope::ConCommand::Exec( std::span<std::string_view>{ args } ) )
		gamescope_private_send_command_executed( resource );
}

static void gamescope_private_handle_destroy( struct wl_client *client, struct wl_resource *resource )
{
	wl_resource_destroy( resource );
}

static const struct gamescope_private_interface gamescope_private_impl = {
	.destroy = gamescope_private_handle_destroy,
	.execute = gamescope_private_execute,
};

static void gamescope_private_bind( struct wl_client *client, void *data, uint32_t version, uint32_t id )
{
	struct wl_resource *resource = wl_resource_create( client, &gamescope_private_interface, version, id );
	console_log.m_LoggingListeners[(uintptr_t)resource] = [ resource ]( LogPriority ePriority, std::string_view psvScope, std::string_view psvText )
	{
		if ( !wlserver_is_lock_held() )
			return;
		
		// Can't send a length with string on Wayland api currently... :(
		std::string sText = std::string{ psvText };
		gamescope_private_send_log( resource, sText.c_str() );
	};
	wl_resource_set_implementation( resource, &gamescope_private_impl, NULL,
		[](struct wl_resource *resource)
	{
		console_log.m_LoggingListeners.erase( (uintptr_t)resource );
	});

}

static void create_gamescope_private( void )
{
	uint32_t version = 1;
	wl_global_create( wlserver.display, &gamescope_private_interface, version, NULL, gamescope_private_bind );
}

static void create_explicit_sync()
{
	new gamescope::WaylandServer::CLinuxDrmSyncobj( wlserver.display );
}

static void create_reshade()
{
	new gamescope::WaylandServer::CReshade( wlserver.display );
}


////////////////////////
// presentation-time
////////////////////////

static void presentation_time_destroy( struct wl_client *client, struct wl_resource *resource )
{
	wl_resource_destroy( resource );
}

static void presentation_time_feedback( struct wl_client *client, struct wl_resource *resource, struct wl_resource *surface_resource, uint32_t id )
{
	struct wlr_surface *surface = wlr_surface_from_resource( surface_resource );

	wlserver_wl_surface_info *wl_surface_info = get_wl_surface_info(surface);

	struct wl_resource *presentation_feedback_resource
		= wl_resource_create( client, &wp_presentation_feedback_interface, wl_resource_get_version( resource ), id );
	wl_resource_set_implementation( presentation_feedback_resource, NULL, wl_surface_info, NULL );

	wl_surface_info->pending_presentation_feedbacks.emplace_back(presentation_feedback_resource);
}

static const struct wp_presentation_interface presentation_time_impl = {
	.destroy = presentation_time_destroy,
	.feedback = presentation_time_feedback,
};

static void presentation_time_bind( struct wl_client *client, void *data, uint32_t version, uint32_t id )
{
	struct wl_resource *resource = wl_resource_create( client, &wp_presentation_interface, version, id );
	wl_resource_set_implementation( resource, &presentation_time_impl, NULL, NULL );

	wp_presentation_send_clock_id( resource, CLOCK_MONOTONIC );
}

static void create_presentation_time( void )
{
	uint32_t version = 1;
	wl_global_create( wlserver.display, &wp_presentation_interface, version, NULL, presentation_time_bind );
}

void wlserver_presentation_feedback_presented( struct wlr_surface *surface, std::vector<struct wl_resource*>& presentation_feedbacks, uint64_t last_refresh_nsec, uint64_t refresh_cycle )
{
	wlserver_wl_surface_info *wl_surface_info = get_wl_surface_info(surface);

	if ( !wl_surface_info )
		return;

	uint32_t flags = 0;

	// Don't know when we want to send this.
	// Not useful for an app to know.
	flags |= WP_PRESENTATION_FEEDBACK_KIND_VSYNC;

	// We set HW clock because it's based on the HW clock of the last page flip.
	flags |= WP_PRESENTATION_FEEDBACK_KIND_HW_CLOCK;

	// We don't set HW_COMPLETION because we actually kinda are using a timer here.
	// We want to signal this event at latest latch time, but with the info of the refresh
	// cadence we want to track.

	// Probably. Not delaying sending this to find out.
	// Not useful for an app to know.
	flags |= WP_PRESENTATION_FEEDBACK_KIND_ZERO_COPY;

	wl_surface_info->sequence++;

	for (auto& feedback : presentation_feedbacks)
	{
		timespec last_refresh_ts;
		last_refresh_ts.tv_sec = time_t(last_refresh_nsec / 1'000'000'000ul);
		last_refresh_ts.tv_nsec = long(last_refresh_nsec % 1'000'000'000ul);

		wp_presentation_feedback_send_presented(
			feedback,
			last_refresh_ts.tv_sec >> 32,
			last_refresh_ts.tv_sec & 0xffffffff,
			last_refresh_ts.tv_nsec,
			uint32_t(refresh_cycle),
			wl_surface_info->sequence >> 32,
			wl_surface_info->sequence & 0xffffffff,
			flags);
		wl_resource_destroy(feedback);
	}

	presentation_feedbacks.clear();
}

void wlserver_presentation_feedback_discard( struct wlr_surface *surface, std::vector<struct wl_resource*>& presentation_feedbacks )
{
	wlserver_wl_surface_info *wl_surface_info = get_wl_surface_info(surface);

	if ( !wl_surface_info )
		return;

	wl_surface_info->sequence++;

	for (auto& feedback : presentation_feedbacks)
	{
		wp_presentation_feedback_send_discarded(feedback);
	}
	presentation_feedbacks.clear();
}

///////////////////////


void wlserver_past_present_timing( struct wlr_surface *surface, uint32_t present_id, uint64_t desired_present_time, uint64_t actual_present_time, uint64_t earliest_present_time, uint64_t present_margin )
{
	wlserver_wl_surface_info *wl_info = get_wl_surface_info( surface );
	if ( !wl_info )
		return;

	for (auto& swapchain : wl_info->gamescope_swapchains) {
		gamescope_swapchain_send_past_present_timing(
			swapchain,
			present_id,
			desired_present_time >> 32,
			desired_present_time & 0xffffffff,
			actual_present_time >> 32,
			actual_present_time & 0xffffffff,
			earliest_present_time >> 32,
			earliest_present_time & 0xffffffff,
			present_margin >> 32,
			present_margin & 0xffffffff);
	}
}

void wlserver_refresh_cycle( struct wlr_surface *surface, uint64_t refresh_cycle )
{
	wlserver_wl_surface_info *wl_info = get_wl_surface_info( surface );
	if ( !wl_info )
		return;

	for (auto& swapchain : wl_info->gamescope_swapchains) {
		gamescope_swapchain_send_refresh_cycle(
			swapchain,
			refresh_cycle >> 32,
			refresh_cycle & 0xffffffff);
	}
}

///////////////////////

#if HAVE_SESSION
bool wlsession_active()
{
	return wlserver.wlr.session->active;
}

static void handle_session_active( struct wl_listener *listener, void *data )
{
	// Releases delivered while another VT owns input never reach us.
	if ( !wlserver.wlr.session->active )
		wlserver.mapPressedHotkeyKeys.clear();

	GetBackend()->DirtyState( wlserver.wlr.session->active, wlserver.wlr.session->active );
	wl_log.infof( "Session %s", wlserver.wlr.session->active ? "resumed" : "paused" );
}
#endif

static void handle_wlr_log(enum wlr_log_importance importance, const char *fmt, va_list args)
{
	enum LogPriority prio;
	switch (importance) {
	case WLR_ERROR:
		prio = LOG_ERROR;
		break;
	case WLR_INFO:
		prio = LOG_INFO;
		break;
	default:
		prio = LOG_DEBUG;
		break;
	}

	wl_log.vlogf(prio, fmt, args);
}

void wlserver_set_output_info( const wlserver_output_info *info )
{
	free(wlserver.output_info.description);
	wlserver.output_info.description = strdup(info->description);
	wlserver.output_info.phys_width = info->phys_width;
	wlserver.output_info.phys_height = info->phys_height;

	if (wlserver.wlr.xwayland_servers.empty())
		return;

	gamescope_xwayland_server_t *server = wlserver.wlr.xwayland_servers[0].get();
	server->update_output_info();
}

static bool filter_global(const struct wl_client *client, const struct wl_global *global, void *data)
{
	const struct wl_interface *iface = wl_global_get_interface(global);

	if ( cv_drm_debug_disable_explicit_sync && iface->name == "wp_linux_drm_syncobj_manager_v1"sv )
		return false;

	if (strcmp(iface->name, wl_output_interface.name) != 0)
		return true;

	struct wlr_output *output = (struct wlr_output *) wl_global_get_user_data(global);
	if (!output)
	{
		/* Can happen if the output has been destroyed, but the client hasn't
		 * received the wl_registry.global_remove event yet. */
		return false;
	}

	if (g_bShutdownWLServer)
		return false;

	/* We create one wl_output global per Xwayland server, to easily have
	 * per-server output configuration. Only expose the wl_output belonging to
	 * the server. */
	for (size_t i = 0; i < wlserver.wlr.xwayland_servers.size(); i++) {
		gamescope_xwayland_server_t *server = wlserver.wlr.xwayland_servers[i].get();
		if (server && server->get_client() == client)
			return server->get_output() == output;
	}

	if (wlserver.wlr.xwayland_servers.empty())
		return false;

	gamescope_xwayland_server_t *server = wlserver.wlr.xwayland_servers[0].get();
	/* If we aren't an xwayland server, then only expose the first wl_output
	 * that's associated with from server 0. */
	return server && server->get_output() == output;
}

bool wlsession_init( void ) {
	static bool s_bInitted = false;
	if ( s_bInitted )
		return true;

	wlr_log_init(WLR_DEBUG, handle_wlr_log);

	wlserver.display = wl_display_create();
	wlserver.event_loop = wl_display_get_event_loop( wlserver.display );
	wlserver.wlr.headless_backend = wlr_headless_backend_create( wlserver.event_loop );

	wl_display_set_global_filter(wlserver.display, filter_global, nullptr);

	const struct wlserver_output_info output_info = {
		.description = "Virtual gamescope output",
	};
	wlserver_set_output_info( &output_info );

#if HAVE_SESSION
	if ( !GetBackend()->IsSessionBased() )
	{
		s_bInitted = true;
		return true;
	}

	wlserver.wlr.session = wlr_session_create( wlserver.event_loop );
	if ( wlserver.wlr.session == nullptr )
	{
		wl_log.errorf( "Failed to create session" );
		return false;
	}

	wlserver.session_active.notify = handle_session_active;
	wl_signal_add( &wlserver.wlr.session->events.active, &wlserver.session_active );
#endif

	s_bInitted = true;

	return true;
}

#if HAVE_SESSION

static void kms_device_handle_change( struct wl_listener *listener, void *data )
{
	GetBackend()->DirtyState();
	wl_log.infof( "Got change event for KMS device" );

	nudge_steamcompmgr();
}

int wlsession_open_kms( const char *device_name ) {
	if ( device_name != nullptr )
	{
		wlserver.wlr.device = wlr_session_open_file( wlserver.wlr.session, device_name );
		if ( wlserver.wlr.device == nullptr )
			return -1;
	}
	else
	{
		ssize_t n = wlr_session_find_gpus( wlserver.wlr.session, 1, &wlserver.wlr.device );
		if ( n < 0 )
		{
			wl_log.errorf( "Failed to list GPUs" );
			return -1;
		}
		if ( n == 0 )
		{
			wl_log.errorf( "No GPU detected" );
			return -1;
		}
	}

	wlserver.wlr.device_change_listener.notify = kms_device_handle_change;
	wl_signal_add( &wlserver.wlr.device->events.change, &wlserver.wlr.device_change_listener );

	return wlserver.wlr.device->fd;
}

void wlsession_close_kms()
{
	if ( wlserver.wlr.device )
	{
		wl_list_remove( &wlserver.wlr.device_change_listener.link );
	}
	wlr_session_close_file( wlserver.wlr.session, wlserver.wlr.device );
	wlserver.wlr.device = nullptr;
}

#endif

gamescope_xwayland_server_t::gamescope_xwayland_server_t(wl_display *display, int nIndex)
{
	m_nIndex = nIndex;

	struct wlr_xwayland_server_options xwayland_options = {
		.lazy = false,
		.enable_wm = false,
		.no_touch_pointer_emulation = g_bNoTouchPointerEmulation,
		.force_xrandr_emulation = true,
	};
	xwayland_server = wlr_xwayland_server_create(display, &xwayland_options);
	wl_signal_add(&xwayland_server->events.ready, &xwayland_ready_listener);

	output = wlr_headless_add_output(wlserver.wlr.headless_backend, 1280, 720);
	output_state = new wlr_output_state;
	wlr_output_state_init(output_state);

	output->make = strdup("gamescope");  // freed by wlroots
	output->model = strdup("gamescope"); // freed by wlroots
	wlr_output_set_name(output, "gamescope");

	int refresh = g_nNestedRefresh;
	if (refresh == 0) {
		refresh = g_nOutputRefresh;
	}

	int width = g_nNestedWidth;
	int height = g_nNestedHeight;
	if ( g_nXWaylandCount > 1 && nIndex == 0 )
	{
		width = g_nOutputWidth;
		height = g_nOutputHeight;
	}

	wlr_output_state_set_enabled(output_state, true);
	wlr_output_state_set_custom_mode(output_state, width, height, refresh);
	if (!wlr_output_commit_state(output, output_state))
	{
		wl_log.errorf("Failed to commit headless output");
		abort();
	}

	update_output_info();

	wlr_output_create_global(output, wlserver.display);
}

gamescope_xwayland_server_t::~gamescope_xwayland_server_t()
{
	/* Clear content overrides */
	for (auto& co : content_overrides)
	{
		wl_list_remove( &co.second->surface_destroy_listener.link );
		free( co.second );
	}
	content_overrides.clear();

	wl_list_remove(&xwayland_ready_listener.link);

	wlr_xwayland_server_destroy(xwayland_server);
	xwayland_server = nullptr;

	wlr_output_destroy(output);
	delete output_state;	
}

void gamescope_xwayland_server_t::update_output_info()
{
	const auto *info = &wlserver.output_info;

	output->phys_width = info->phys_width;
	output->phys_height = info->phys_height;
	struct wl_resource *resource;
	wl_resource_for_each(resource, &output->resources) {
		wl_output_send_geometry(resource, 0, 0,
			output->phys_width, output->phys_height, output->subpixel,
			output->make, output->model, output->transform);
	}
	wlr_output_schedule_done(output);

	wlr_output_set_description(output, info->description);
}

static void xdg_surface_map(struct wl_listener *listener, void *data) {
	struct wlserver_xdg_surface_info* info =
		wl_container_of(listener, info, map);

	info->mapped = true;
	wlserver.xdg_dirty = true;
}

static void xdg_surface_unmap(struct wl_listener *listener, void *data) {
	struct wlserver_xdg_surface_info* info =
		wl_container_of(listener, info, unmap);

	info->mapped = false;
	wlserver.xdg_dirty = true;
}

static void waylandy_surface_destroy(struct wl_listener *listener, void *data) {
	struct wlserver_xdg_surface_info* info =
		wl_container_of(listener, info, destroy);

	wlserver_wl_surface_info *wlserver_surface = nullptr;

	if (info->main_surface) {
		if (wlserver.kb_focus_surface == info->main_surface)
			wlserver.kb_focus_surface = nullptr;
		if (wlserver.mouse_focus_surface == info->main_surface)
			wlserver.mouse_focus_surface = nullptr;
		wlserver_surface = get_wl_surface_info(info->main_surface);
	}

	wlserver_xdg_surface_info_finish( info );

	if (wlserver_surface)
		wlserver_surface->xdg_surface = nullptr;
}

void xdg_toplevel_new(struct wl_listener *listener, void *data)
{
}

uint32_t get_appid_from_pid( pid_t pid );

wlserver_xdg_surface_info* waylandy_type_surface_new(struct wl_client *client, struct wlr_surface *surface)
{
	wlserver_wl_surface_info *wlserver_surface = get_wl_surface_info(surface);
	if (!wlserver_surface)
	{
		wl_log.infof("No base surface info. (new)");
		return nullptr;
	}

	auto window = std::make_shared<steamcompmgr_win_t>();
	{
		std::unique_lock lock(g_wlserver_xdg_shell_windows_lock);
		wlserver.xdg_wins.emplace_back(window);
	}

	window->seq = ++g_lastWinSeq;
	window->type = steamcompmgr_win_type_t::XDG;
	if ( client )
	{
		pid_t nPid = 0;
		wl_client_get_credentials( client, &nPid, nullptr, nullptr );
		window->appID = get_appid_from_pid( nPid );
	}
	window->_window_types.emplace<steamcompmgr_xdg_win_t>();

	static uint32_t s_window_serial = 0;
	window->xdg().id = ++s_window_serial;

	wlserver_xdg_surface_info* xdg_surface_info = &window->xdg().surface;
	xdg_surface_info->main_surface = surface;
	xdg_surface_info->win = window.get();

	wlserver_surface->xdg_surface = xdg_surface_info;

	xdg_surface_info->map.notify = xdg_surface_map;
	wl_signal_add(&surface->events.map, &xdg_surface_info->map);
	xdg_surface_info->unmap.notify = xdg_surface_unmap;
	wl_signal_add(&surface->events.unmap, &xdg_surface_info->unmap);

	for (auto it = g_PendingCommits.begin(); it != g_PendingCommits.end();)
	{
		if (it->surf == surface)
		{
			PendingCommit_t pending = *it;

			wlserver_xdg_commit(pending.surf, pending.buf);

			it = g_PendingCommits.erase(it);
		}
		else
		{
			it++;
		}
	}

	return xdg_surface_info;
}

void xdg_surface_new(struct wl_listener *listener, void *data)
{
	struct wlr_xdg_surface *xdg_surface = (struct wlr_xdg_surface *)data;

	wlserver_xdg_surface_info *surface_info = waylandy_type_surface_new(xdg_surface->client->client, xdg_surface->surface);
	surface_info->destroy.notify = waylandy_surface_destroy;
	wl_signal_add(&xdg_surface->events.destroy, &surface_info->destroy);

	surface_info->xdg_surface = xdg_surface;
}


void layer_shell_surface_new(struct wl_listener *listener, void *data)
{
	struct wlr_layer_surface_v1 *layer_surface = (struct wlr_layer_surface_v1 *)data;

	wlserver_xdg_surface_info *surface_info = waylandy_type_surface_new(nullptr, layer_surface->surface);
	surface_info->destroy.notify = waylandy_surface_destroy;
	wl_signal_add(&layer_surface->events.destroy, &surface_info->destroy);

	surface_info->layer_surface = layer_surface;

	surface_info->win->isExternalOverlay = true;
}

#if HAVE_LIBEIS
static gamescope::CAsyncWaiter g_LibEisWaiter( "gamescope-eis" );
// TODO: Move me into some ownership of eg. wlserver.
static std::unique_ptr<gamescope::GamescopeInputServer> g_InputServer;
#endif


///////////////////////
// Clipboard sync
///////////////////////
//
// gamescope's own native Wayland clients (the ones connected to *our*
// compositor, as opposed to the games running under Xwayland) had no clipboard
// at all: wlr_data_device_manager_create() was called, but nothing listened for
// their copies and nothing ever handed them a selection to paste. Both
// directions are wired up here.
//
// See superdoc/features/clipboard-sync.md.

// A compositor-owned source, used to publish gamescope's clipboard to our
// clients. Text is captured by value because the source outlives the call.
struct wlserver_clipboard_source
{
	struct wlr_data_source base;
	std::string sText;
};

// What the seat is currently offering, as text. Written from a transfer
// worker as well as from the compositor thread, hence the mutex.
static std::mutex g_WlserverSelectionMutex;
static std::string g_sWlserverSelection;

static void wlserver_remember_selection( const std::string &sText )
{
	std::scoped_lock lock{ g_WlserverSelectionMutex };
	g_sWlserverSelection = sText;
}

static bool wlserver_selection_is( const std::string &sText )
{
	std::scoped_lock lock{ g_WlserverSelectionMutex };
	return g_sWlserverSelection == sText;
}

// `base` is the first member, so the downcast is a no-op. wl_container_of()
// cannot be used here: it deduces the container type from the variable being
// assigned, which C++ will not do.
static wlserver_clipboard_source *wlserver_clipboard_source_from_base( struct wlr_data_source *pSource )
{
	return reinterpret_cast<wlserver_clipboard_source *>( pSource );
}

static void wlserver_clipboard_source_send( struct wlr_data_source *pSource, const char *pMime, int32_t nFd )
{
	auto *pOurs = wlserver_clipboard_source_from_base( pSource );

	// A worker, not this thread: the reader is a client of ours which may take
	// arbitrarily long to drain the pipe, and this runs on the wlserver thread.
	std::thread( [ nFd, sText = pOurs->sText ]()
	{
		gamescope::WriteClipboardPipe( nFd, sText, gamescope::k_nClipboardTransferTimeoutMs );
	} ).detach();
}

static void wlserver_clipboard_source_destroy( struct wlr_data_source *pSource )
{
	delete wlserver_clipboard_source_from_base( pSource );
}

static const struct wlr_data_source_impl wlserver_clipboard_source_impl =
{
	.send    = wlserver_clipboard_source_send,
	.destroy = wlserver_clipboard_source_destroy,
};

void wlserver_set_selection( const std::shared_ptr<std::string>& szContents )
{
	if ( !szContents || !wlserver.wlr.seat )
		return;

	// Already what the seat is offering; replacing the source would just churn
	// (and, when the current owner is a client of ours, would steal their
	// selection to say the same thing).
	if ( wlserver_selection_is( *szContents ) )
		return;

	auto *pSource = new wlserver_clipboard_source{};
	wlr_data_source_init( &pSource->base, &wlserver_clipboard_source_impl );
	pSource->sText = *szContents;

	for ( const char *pMime : gamescope::k_pszClipboardMimes )
	{
		char **ppDst = (char **)wl_array_add( &pSource->base.mime_types, sizeof( char * ) );
		if ( ppDst )
			*ppDst = strdup( pMime );
	}

	wlserver_remember_selection( *szContents );
	wlr_seat_set_selection( wlserver.wlr.seat, &pSource->base, wl_display_next_serial( wlserver.display ) );
}

// One of our own clients pressed Ctrl+C. Accept it for the seat, then read it
// out so it can be broadcast to the Xwayland servers and the host.
static void wlserver_handle_request_set_selection( struct wl_listener *listener, void *data )
{
	auto *pEvent = (struct wlr_seat_request_set_selection_event *)data;

	wlr_seat_set_selection( wlserver.wlr.seat, pEvent->source, pEvent->serial );

	if ( !pEvent->source )
	{
		wlserver_remember_selection( std::string{} );
		return;
	}

	// Pick the best text mime the client actually offers.
	const char *pBest = nullptr;
	int nBestRank = 0;
	const wl_array &MimeTypes = pEvent->source->mime_types;
	char **ppMimes = (char **)MimeTypes.data;
	for ( size_t i = 0; i < MimeTypes.size / sizeof( char * ); i++ )
	{
		int nRank = gamescope::RankClipboardMime( ppMimes[ i ] );
		if ( nRank > nBestRank )
		{
			nBestRank = nRank;
			pBest = ppMimes[ i ];
		}
	}

	if ( !pBest )
		return;

	int nPipe[ 2 ];
	if ( pipe2( nPipe, O_CLOEXEC ) != 0 )
		return;

	wlr_data_source_send( pEvent->source, pBest, nPipe[ 1 ] );
	// wlr_data_source_send takes ownership of the write end.

	std::thread( [ nFd = nPipe[ 0 ] ]()
	{
		std::optional<std::string> osText = gamescope::ReadClipboardPipe( nFd, gamescope::k_nClipboardTransferTimeoutMs );
		if ( osText )
		{
			// Remember it so wlserver_set_selection() does not immediately
			// steal the selection back from the client to say the same thing.
			wlserver_remember_selection( *osText );
			gamescope_post_selection( std::move( *osText ) );
		}
	} ).detach();
}


// ---- "Caps Lock behavior" (CapsLock.h) --------------------------------------

static std::atomic<gamescope::CapsLockMode> s_eCapsLockMode{ gamescope::CapsLockMode::Normal };
static std::atomic<int> s_nHostCapsLock{ -1 }; // -1: nothing has reported one
static int s_nCapsLockEventFd = -1;

static std::optional<bool> wlserver_host_caps_lock()
{
	const int nHost = s_nHostCapsLock.load();
	return nHost < 0 ? std::nullopt : std::optional<bool>{ nHost != 0 };
}

static struct xkb_keymap *wlserver_wanted_keymap()
{
	if ( gamescope::CapsLockNeedsNoLockKeymap( s_eCapsLockMode.load(), wlserver_host_caps_lock() ) && wlserver.keymap_no_caps_lock )
		return wlserver.keymap_no_caps_lock;
	return wlserver.keymap_normal;
}

uint32_t wlserver_keyboard_layout_index( void )
{
	struct wlr_keyboard *pKeyboard = !GetBackend()->IsSessionBased() ? wlserver.wlr.virtual_keyboard_device
		: wlserver.keyboard_group ? &wlserver.keyboard_group->keyboard : nullptr;
	return pKeyboard ? std::atomic_ref<xkb_layout_index_t>( pKeyboard->modifiers.group ).load( std::memory_order_relaxed ) : 0;
}

// Brings the keyboards and the focused client in line with the mode.
static void wlserver_apply_caps_lock()
{
	assert( wlserver_is_lock_held() );

	// Before wlserver_init() or after teardown.
	if ( !wlserver.display || !wlserver.wlr.seat || !wlserver.keymap_normal )
		return;

	struct wlr_keyboard *pVirtual = wlserver.wlr.virtual_keyboard_device;
	struct wlr_keyboard *pGroup = &wlserver.keyboard_group->keyboard;
	// Whose state is the live one: real keyboards feed the group, everything
	// else goes through wlserver_key() and the virtual device.
	struct wlr_keyboard *pSource = GetBackend()->IsSessionBased() ? pGroup : pVirtual;

	const xkb_mod_mask_t uCaps = 1u << xkb_keymap_mod_get_index( wlserver.keymap_normal, XKB_MOD_NAME_CAPS );
	const uint32_t uOldLocked = pSource->modifiers.locked;
	const uint32_t uLayout = pSource->modifiers.group;
	const bool bCaps = gamescope::CapsLockLocked( s_eCapsLockMode.load(), wlserver_host_caps_lock(), uOldLocked & uCaps );
	const uint32_t uLocked = ( uOldLocked & ~uCaps ) | ( bCaps ? uCaps : 0 );

	// A new keymap starts a new xkb_state: wlroots presses the held keys into
	// it again, but Num Lock and the layout have to be put back below. The
	// group follows the virtual device (it is a member), this is the fallback.
	struct xkb_keymap *pKeymap = wlserver_wanted_keymap();
	if ( pVirtual->keymap != pKeymap )
		wlr_keyboard_set_keymap( pVirtual, pKeymap );
	if ( pGroup->keymap != pKeymap )
		wlr_keyboard_set_keymap( pGroup, pKeymap );

	// Through the virtual device, so that the group copies it to every member.
	wlr_keyboard_notify_modifiers( pVirtual, pSource->modifiers.depressed, pSource->modifiers.latched, uLocked, uLayout );
	if ( pSource == pGroup )
		wlr_keyboard_notify_modifiers( pGroup, pGroup->modifiers.depressed, pGroup->modifiers.latched, uLocked, uLayout );

	// Nothing above is certain to have reached the client, and Xwayland keeps
	// the locked modifiers it had until it is told otherwise.
	wlr_seat_set_keyboard( wlserver.wlr.seat, pSource );
	struct wlr_keyboard_modifiers mods = pSource->modifiers;
	// Keys held for the overlay never reached the client.
	if ( gamescope::SettingsOverlay_IsCapturingKeyboard() )
		mods.depressed = 0;
	wlr_seat_keyboard_notify_modifiers( wlserver.wlr.seat, &mods );
}

void wlserver_set_caps_lock_mode( gamescope::CapsLockMode eMode )
{
	if ( s_eCapsLockMode.exchange( eMode ) == eMode )
		return;
	if ( s_nCapsLockEventFd >= 0 )
		eventfd_write( s_nCapsLockEventFd, 1 );
}

void wlserver_set_host_caps_lock( bool bOn )
{
	if ( s_nHostCapsLock.exchange( bOn ) == int( bOn ) )
		return;
	if ( s_eCapsLockMode.load() != gamescope::CapsLockMode::Sync )
		return;
	wlserver_lock();
	wlserver_apply_caps_lock();
	wlserver_unlock();
}

bool wlserver_caps_lock_follows_host( void )
{
	return s_eCapsLockMode.load() == gamescope::CapsLockMode::Sync && s_nHostCapsLock.load() >= 0;
}

static int wlserver_handle_caps_lock_event( int fd, uint32_t mask, void *data )
{
	eventfd_t ulCount;
	eventfd_read( fd, &ulCount );
	wlserver_apply_caps_lock();
	return 0;
}

bool wlserver_init( void ) {
	assert( wlserver.display != nullptr );

	wl_list_init(&pending_surfaces);

	wlserver.wlr.multi_backend = wlr_multi_backend_create( wlserver.event_loop );
	wlr_multi_backend_add( wlserver.wlr.multi_backend, wlserver.wlr.headless_backend );

	assert( wlserver.event_loop && wlserver.wlr.multi_backend );

	wl_signal_add( &wlserver.wlr.multi_backend->events.new_input, &new_input_listener );

	if ( GetBackend()->IsSessionBased() )
	{
#if HAVE_DRM
		wlserver.wlr.libinput_backend = wlr_libinput_backend_create( wlserver.wlr.session );
		if ( wlserver.wlr.libinput_backend == NULL)
		{
			return false;
		}
		wlr_multi_backend_add( wlserver.wlr.multi_backend, wlserver.wlr.libinput_backend );
#endif
	}

	// Create a stub wlr_keyboard only used to set the keymap
	// We need to wait for the backend to be started before adding the device
	struct wlr_keyboard *kbd = (struct wlr_keyboard *) calloc(1, sizeof(*kbd));
	wlr_keyboard_init(kbd, nullptr, "virtual");
	wlserver.wlr.virtual_keyboard_device = kbd;

	// Create a keyboard group to keep all externally connected keyboards
	// in sync (one single layout and a shared state)
	struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct xkb_rule_names rules = { 0 };
	rules.rules = getenv("XKB_DEFAULT_RULES");
	rules.model = getenv("XKB_DEFAULT_MODEL");
	rules.layout = getenv("XKB_DEFAULT_LAYOUT");
	rules.variant = getenv("XKB_DEFAULT_VARIANT");
	rules.options = getenv("XKB_DEFAULT_OPTIONS");
	struct xkb_keymap *keymap = xkb_keymap_new_from_names(context, &rules, XKB_KEYMAP_COMPILE_NO_FLAGS);
	wlserver.keymap_normal = keymap;
	wlserver.keymap_no_caps_lock = gamescope::CreateNoCapsLockKeymap( context, keymap );
	if ( !wlserver.keymap_no_caps_lock )
		wl_log.errorf( "Couldn't build the keymap without Caps Lock, keeping the normal one" );
	keymap = wlserver_wanted_keymap();
	wlserver.keyboard_group = wlr_keyboard_group_create();
	struct wlr_keyboard *keyboard = &wlserver.keyboard_group->keyboard;
	wlr_keyboard_set_repeat_info(keyboard, 25, 600);
	wlr_keyboard_set_keymap(keyboard, keymap);
	wlserver.keyboard_group_modifiers.notify = wlserver_handle_modifiers;
	wl_signal_add(&keyboard->events.modifiers, &wlserver.keyboard_group_modifiers);
	wlserver.keyboard_group_key.notify = wlserver_handle_key;
	wl_signal_add(&keyboard->events.key, &wlserver.keyboard_group_key);

	// Give the virtual (non-DRM-backend) keyboard device the same keymap --
	// same xkb_keymap object, xkb_keymap_ref'd, so wlr_seat_set_keyboard()
	// (wlserver_dispatch_key()/wlserver_keyboardfocus()) never sees the
	// keymap "change" when the seat's active device switches between this
	// one and the group's. This is what gives wlserver_key()'s path (SDL,
	// nested Wayland, OpenVR, and LibInputHandler's direct evdev read under
	// any of those) a live xkb_state to translate keycodes with -- see
	// wlserver_key()'s own comment on why it must be kept advancing.
	wlr_keyboard_set_keymap(kbd, keymap);

	wlserver.wlr.renderer = vulkan_renderer_create();

	wlr_renderer_init_wl_display(wlserver.wlr.renderer, wlserver.display);

	wlserver.wlr.compositor = wlr_compositor_create(wlserver.display, 5, wlserver.wlr.renderer);

	wl_signal_add( &wlserver.wlr.compositor->events.new_surface, &new_surface_listener );

	create_ime_manager( &wlserver );

	create_reshade();

	new gamescope::WaylandServer::CGamescopeActionBindingProtocol( wlserver.display );

	create_gamescope_xwayland();

	create_gamescope_swapchain_factory_v2();

#if HAVE_PIPEWIRE
	create_gamescope_pipewire();
#endif

	create_gamescope_control();

	create_gamescope_private();

	create_presentation_time();

	// Have to make this old ancient thing for compat with older XWayland.
	// Someday, he will be purged.
	wlr_drm_create(wlserver.display, wlserver.wlr.renderer);

	if ( GetBackend()->SupportsExplicitSync() )
	{
		create_explicit_sync();
		wl_log.infof( "Using explicit sync when available" );
	}

	wlserver.relative_pointer_manager = wlr_relative_pointer_manager_v1_create(wlserver.display);
	if ( !wlserver.relative_pointer_manager )
	{
		wl_log.errorf( "Failed to create relative pointer manager" );
		return false;
	}
	wlserver.constraints = wlr_pointer_constraints_v1_create(wlserver.display);
	if ( !wlserver.constraints )
	{
		wl_log.errorf( "Failed to create pointer constraints" );
		return false;
	}
	wlserver.new_pointer_constraint.notify = handle_pointer_constraint;
	wl_signal_add(&wlserver.constraints->events.new_constraint, &wlserver.new_pointer_constraint);

	wlr_data_device_manager_create(wlserver.display);

	wlserver.xdg_shell = wlr_xdg_shell_create(wlserver.display, 3);
	if (!wlserver.xdg_shell)
	{
		wl_log.infof("Unable to create XDG shell interface");
		return false;
	}
	wlserver.new_xdg_surface.notify = xdg_surface_new;
	wlserver.new_xdg_toplevel.notify = xdg_toplevel_new;
	wl_signal_add(&wlserver.xdg_shell->events.new_surface, &wlserver.new_xdg_surface);
	wl_signal_add(&wlserver.xdg_shell->events.new_toplevel, &wlserver.new_xdg_toplevel);

	wlserver.layer_shell_v1 = wlr_layer_shell_v1_create(wlserver.display, 4);
	if (!wlserver.layer_shell_v1)
	{
		wl_log.infof("Unable to create layer shell interface");
		return false;
	}
	wlserver.new_layer_shell_surface.notify = layer_shell_surface_new;
	wl_signal_add(&wlserver.layer_shell_v1->events.new_surface, &wlserver.new_layer_shell_surface);

	int result = -1;
	int display_slot = 0;

	while ( result != 0 && display_slot < 128 )
	{
		sprintf( wlserver.wl_display_name, "gamescope-%d", display_slot );
		result = wl_display_add_socket( wlserver.display, wlserver.wl_display_name );
		display_slot++;
	}

	if ( result != 0 )
	{
		wl_log.errorf_errno("Unable to open wayland socket");
		wlr_backend_destroy( wlserver.wlr.multi_backend );
		return false;
	}

	wlserver.wlr.seat = wlr_seat_create(wlserver.display, "seat0");
	wlr_seat_set_capabilities( wlserver.wlr.seat, WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD | WL_SEAT_CAPABILITY_TOUCH );

	wlserver.request_set_selection.notify = wlserver_handle_request_set_selection;
	wl_signal_add( &wlserver.wlr.seat->events.request_set_selection, &wlserver.request_set_selection );

	wl_log.infof("Running compositor on wayland display '%s'", wlserver.wl_display_name);

	wlserver_lock();
	bool bBackendStarted = wlr_backend_start( wlserver.wlr.multi_backend );
	wlserver_unlock();

	if (!bBackendStarted)
	{
		wl_log.errorf("Failed to start backend");
		wlr_backend_destroy( wlserver.wlr.multi_backend );
		wl_display_destroy(wlserver.display);
		return false;
	}

	wl_signal_emit( &wlserver.wlr.multi_backend->events.new_input, kbd );

	s_nCapsLockEventFd = eventfd( 0, EFD_CLOEXEC | EFD_NONBLOCK );
	if ( s_nCapsLockEventFd >= 0 )
		wl_event_loop_add_fd( wlserver.event_loop, s_nCapsLockEventFd, WL_EVENT_READABLE, wlserver_handle_caps_lock_event, nullptr );
	// A host report that arrived before the keyboards existed is still to be
	// applied; in Normal there is nothing to do.
	if ( s_eCapsLockMode.load() != gamescope::CapsLockMode::Normal && s_nCapsLockEventFd >= 0 )
		eventfd_write( s_nCapsLockEventFd, 1 );

#if HAVE_LIBEIS
	{
		char szEISocket[ 64 ];
		snprintf( szEISocket, sizeof( szEISocket ), "%s-ei", wlserver.wl_display_name );

		std::unique_ptr<gamescope::GamescopeInputServer> pInputServer = std::make_unique<gamescope::GamescopeInputServer>();
		if ( pInputServer->Init( szEISocket ) )
		{
			g_InputServer = std::move( pInputServer );

			setenv( "LIBEI_SOCKET", szEISocket, 1 );
			g_LibEisWaiter.AddWaitable( g_InputServer.get() );
			wl_log.infof( "Successfully initialized libei for input emulation!" );
		}
		else
		{
			wl_log.errorf( "Initializing libei failed, XTEST will not be available!" );
		}
	}
#else
	wl_log.errorf( "Gamescope built without libei, XTEST will not be available!" );
#endif

	for (int i = 0; i < g_nXWaylandCount; i++)
	{
		auto server = std::make_unique<gamescope_xwayland_server_t>(wlserver.display, i);
		wlserver.wlr.xwayland_servers.emplace_back(std::move(server));
	}

	for (size_t i = 0; i < wlserver.wlr.xwayland_servers.size(); i++)
	{
		while (!wlserver.wlr.xwayland_servers[i]->is_xwayland_ready()) {
			wlserver_lock();
			wl_display_flush_clients(wlserver.display);
			int ret = wl_event_loop_dispatch(wlserver.event_loop, -1);
			wlserver_unlock();
			if (ret < 0) {
				wl_log.errorf("wl_event_loop_dispatch failed\n");
				return false;
			}
		}
	}

	return true;
}

pthread_mutex_t waylock = PTHREAD_MUTEX_INITIALIZER;

bool wlserver_is_lock_held(void)
{
	int err = pthread_mutex_trylock(&waylock);
	if (err == 0)
	{
		pthread_mutex_unlock(&waylock);
		return false;
	}
	return true;
}

void wlserver_lock(void)
{
	pthread_mutex_lock(&waylock);
}

void wlserver_unlock(bool flush)
{
    if (flush)
	    wl_display_flush_clients(wlserver.display);
	pthread_mutex_unlock(&waylock);
}

extern std::mutex g_SteamCompMgrXWaylandServerMutex;

static int g_wlserverNudgePipe[2] = {-1, -1};

void wlserver_run(void)
{
	pthread_setname_np( pthread_self(), "gamescope-wl" );

	if ( pipe2( g_wlserverNudgePipe, O_CLOEXEC | O_NONBLOCK ) != 0 )
	{
		wl_log.errorf_errno( "wlserver: pipe2 failed" );
		exit( 1 );
	}

	struct pollfd pollfds[2] = {
        {
            .fd = wl_event_loop_get_fd( wlserver.event_loop ),
            .events = POLLIN,
	    },
        {
			.fd = g_wlserverNudgePipe[ 0 ],
			.events = POLLIN,
        },
    };

	wlserver.bWaylandServerRunning = true;
	wlserver.bWaylandServerRunning.notify_all();

	while ( !g_bShutdownWLServer )
	{
		int ret = poll( pollfds, 2, -1 );

		if ( ret < 0 ) {
			if ( errno == EINTR || errno == EAGAIN )
				continue;
			wl_log.errorf_errno( "poll failed" );
			break;
		}

		if ( pollfds[ 0 ].revents & (POLLHUP | POLLERR) ) {
			wl_log.errorf( "socket %s", ( pollfds[ 0 ].revents & POLLERR ) ? "error" : "closed" );
			break;
		}

		if ( pollfds[ 0 ].revents & POLLIN ) {
			// We have wayland stuff to do, do it while locked
			wlserver_lock();

			wl_display_flush_clients(wlserver.display);
			int ret = wl_event_loop_dispatch(wlserver.event_loop, 0);
			if (ret < 0) {
				wlserver_unlock();
				break;
			}

			wlserver_unlock();
		}
	}

	wlserver.bWaylandServerRunning = false;
	wlserver.bWaylandServerRunning.notify_all();

	{
		std::unique_lock lock3(wlserver.xdg_commit_lock);
		wlserver.xdg_commit_queue.clear();
	}

	{
		std::unique_lock lock2(g_wlserver_xdg_shell_windows_lock);
		wlserver.xdg_wins.clear();
	}

#if HAVE_LIBEIS
	g_InputServer = nullptr;
#endif

	// Released when steamcompmgr closes.
	std::unique_lock<std::mutex> xwayland_server_guard(g_SteamCompMgrXWaylandServerMutex);
	// We need to shutdown Xwayland before disconnecting all clients, otherwise
	// wlroots will restart it automatically.
	// Stage markers: see steamcompmgr_exit()'s note (2026-09-05 teardown abort).
	wl_log.infof( "teardown: event loop left; stopping the Xwayland servers" );
	wlserver_lock();
	wlserver.wlr.xwayland_servers.clear();
	wl_log.infof( "teardown: Xwayland servers stopped; removing listeners" );

	wl_list_remove( &new_surface_listener.link );
	wl_list_remove( &new_input_listener.link );
	wl_list_remove( &wlserver.new_pointer_constraint.link );
	wl_list_remove( &wlserver.new_xdg_surface.link );
	wl_list_remove( &wlserver.new_xdg_toplevel.link );
	wl_list_remove( &wlserver.new_layer_shell_surface.link );
	wl_list_remove( &wlserver.request_set_selection.link );

#if HAVE_SESSION
	if ( wlserver.wlr.session )
		wl_list_remove( &wlserver.session_active.link );
#endif

	wl_log.infof( "teardown: destroying clients" );
	wl_display_destroy_clients(wlserver.display);
	wl_log.infof( "teardown: destroying the display (seat, outputs, backend)" );
	wl_display_destroy(wlserver.display);
    wlserver.display = NULL;
	wlserver_unlock(false);
	wl_log.infof( "teardown: wlserver_run done" );
}

void wlserver_shutdown()
{
    assert( wlserver_is_lock_held() );

	g_bShutdownWLServer = true;

    if (wlserver.display)
    {
        if ( write( g_wlserverNudgePipe[ 1 ], "\n", 1 ) < 0 )
            wl_log.errorf_errno( "wlserver_force_shutdown: write failed" );
    }
}

void wlserver_keyboardfocus( struct wlr_surface *surface, bool bConstrain )
{
	assert( wlserver_is_lock_held() );

	if (wlserver.kb_focus_surface != surface) {
		if ( wlserver.kb_focus_surface ) {
			auto wl_surf = get_wl_surface_info( wlserver.kb_focus_surface );
			if ( wl_surf && wl_surf->xdg_surface ) {
				auto old_xdg = wlr_xdg_surface_try_from_wlr_surface( wlserver.kb_focus_surface );
				if ( old_xdg && old_xdg->toplevel )
					wlr_xdg_toplevel_set_activated( old_xdg->toplevel, false );
			}
		}

		if ( surface ) {
			auto wl_surf = get_wl_surface_info( surface );
			if ( wl_surf && wl_surf->xdg_surface ) {
				auto new_xdg = wlr_xdg_surface_try_from_wlr_surface( surface );
				if ( new_xdg && new_xdg->toplevel )
					wlr_xdg_toplevel_set_activated( new_xdg->toplevel, true );
			}
		}
	}

	assert( wlserver.wlr.virtual_keyboard_device != nullptr );
	wlr_seat_set_keyboard( wlserver.wlr.seat, wlserver.wlr.virtual_keyboard_device );

	struct wlr_keyboard *keyboard = wlr_seat_get_keyboard( wlserver.wlr.seat );
	if ( keyboard == nullptr )
		wlr_seat_keyboard_notify_enter( wlserver.wlr.seat, surface, nullptr, 0, nullptr);
	else
		wlr_seat_keyboard_notify_enter( wlserver.wlr.seat, surface, keyboard->keycodes, keyboard->num_keycodes, &keyboard->modifiers);

	wlserver.kb_focus_surface = surface;

	if ( bConstrain )
	{
		struct wlr_pointer_constraint_v1 *constraint = wlr_pointer_constraints_v1_constraint_for_surface( wlserver.constraints, surface, wlserver.wlr.seat );
		wlserver_constrain_cursor( constraint );
	}
}

bool wlserver_process_hotkeys( wlr_keyboard *keyboard, uint32_t key, bool press )
{
	xkb_keycode_t keycode = key + 8;
	xkb_keysym_t normalizedKeysym = XKB_KEY_NoSymbol;

	// Issue #102: these two conditions used to `return false` on the spot,
	// which took the D22 check below out with them. They are rules about the
	// EXTERNAL BINDING TABLE ("a release that did not actually drop the sym
	// must not end a registered binding"), not about this fork's own two Ctrl
	// bindings -- and a tap is defined by its own key's release, so skipping
	// that release is precisely how the shell became unreachable. They are now
	// recorded here and enforced further down, after D22 has been consulted.
	bool bReleaseWithoutRecordedPress = false;
	bool bSymStillHeldElsewhere = false;

	// Remember the sym at press time so a release erases exactly what the press inserted.
	if ( press )
	{
		xkb_keysym_t keysym = xkb_state_key_get_one_sym( keyboard->xkb_state, keycode );
		normalizedKeysym = NormalizeKeysymForHotkey( keysym );
		wlserver.mapPressedHotkeyKeys[ { keyboard, keycode } ] = normalizedKeysym;
	}
	else
	{
		auto it = wlserver.mapPressedHotkeyKeys.find( { keyboard, keycode } );

		if ( it == wlserver.mapPressedHotkeyKeys.end() )
		{
			// A release we never saw the press for cannot end a *binding* --
			// but D22 still has to see it, so resolve the sym the same way a
			// press would rather than giving up here.
			bReleaseWithoutRecordedPress = true;
			normalizedKeysym = NormalizeKeysymForHotkey(
				xkb_state_key_get_one_sym( keyboard->xkb_state, keycode ) );
		}
		else
		{
			normalizedKeysym = it->second;
			wlserver.mapPressedHotkeyKeys.erase( it );
		}
	}

	// Issue #102: everything below reads the ledger as if it described reality,
	// so make it describe reality first. See the function's own comment.
	wlserver_reconcile_pressed_hotkeys( keyboard, keycode );

	if ( !press && !bReleaseWithoutRecordedPress )
	{
		// Two keycodes can resolve to the same sym, so only a release that actually drops the sym can end a binding.
		for ( const auto &[ deviceKey, uKeySym ] : wlserver.mapPressedHotkeyKeys )
		{
			if ( uKeySym == normalizedKeysym )
			{
				bSymStillHeldElsewhere = true;
				break;
			}
		}
	}

	std::unordered_set<xkb_keysym_t> setPressedKeySyms;
	for ( const auto &[ deviceKey, uKeySym ] : wlserver.mapPressedHotkeyKeys )
		setPressedKeySyms.emplace( uKeySym );

	// This fork's own bindings (src/Keybinds.cpp), checked before the
	// external-binding search below so they always win the combo regardless
	// of what a client might have registered.
	//
	// Issue #102: FIRST, and unconditionally -- ahead of the two guards
	// below. A tap binding is defined by its own key's RELEASE, and being
	// ordered after those guards is what let them decide, silently, that the
	// shell's own binding would not be offered this keystroke at all.
	//
	// The return value is "swallow this key": true only for a chord that
	// contains a real key (Ctrl+Shift+O), never for a modifier tap. See
	// Keybinds.cpp's engine comment for why a modifier is acted on but always
	// forwarded.
	if ( wlserver_check_ritz_keybinds( normalizedKeysym, press, setPressedKeySyms ) )
		return true;

	if ( bReleaseWithoutRecordedPress || bSymStillHeldElsewhere )
		return false;

	if ( log_binding.Enabled( LOG_DEBUG ) )
	{
		std::string sPressedKeySymsDebugName = ComputeDebugName( setPressedKeySyms );
		log_binding.debugf( "Looking for: [%s].", sPressedKeySymsDebugName.c_str() );
	}

	{
		using namespace gamescope::WaylandServer;

		std::span<CGamescopeActionBinding *> ppBindings = CGamescopeActionBinding::GetBindings();

		for ( CGamescopeActionBinding *pBinding : ppBindings )
		{
			if ( !pBinding->IsArmed() )
				continue;

			std::span<Keybind_t> pKeybinds = pBinding->GetKeyboardTriggers();
			for ( const Keybind_t &keybind : pKeybinds )
			{
				if ( !pBinding->IsArmed() )
					break;

				if ( setPressedKeySyms != keybind.setKeySyms )
					continue;

				if ( pBinding->Execute() )
					return true;
			}
		}
	}

	return false;
}

void wlserver_key( uint32_t key, bool press, uint32_t time )
{
	assert( wlserver_is_lock_held() );

	// Null binds (WASD SOCD cleaning, Overlay/NullBinds.h): checked before
	// anything else in this function, exactly as the header's hook contract
	// requires. The SettingsOverlay_IsCapturingKeyboard() guard is what
	// keeps typing "ad" into the palette/Shell from ever reaching this --
	// while the overlay owns the keyboard, A/D/W/S fall through to the
	// normal path below like any other key (NullBinds_Tick(), called once a
	// frame from steamcompmgr.cpp, is what reconciles the module across
	// that window -- see its own comment). Consumed means NullBinds_OnKey()
	// has already, from inside this same call and under this same held
	// lock, recursively called wlserver_key() for every synthetic key event
	// it produced -- nothing further to do with the real one.
	if ( !gamescope::NullBinds_IsInjecting()
	  && !gamescope::SettingsOverlay_IsCapturingKeyboard()
	  && gamescope::NullBinds_OnKey( key, press, time ) )
		return;

	wlr_keyboard *keyboard = wlserver.wlr.virtual_keyboard_device;

	// This is the one path (SDL, nested Wayland, OpenVR, and
	// LibInputHandler's direct evdev read under any of those) whose
	// keyboard device's xkb_state nothing else advances -- everywhere else
	// this function only ever calls wlr_seat_keyboard_notify_key(), which
	// updates the *seat's* forwarded-to-client state, never the device's
	// own (see the M2 comment above wlserver_dispatch_key()). Advance it
	// here, once per event, BEFORE hotkey/dispatch processing reads it, so
	// both see this key's own down/up transition already applied -- the
	// same as-of-this-event ordering the DRM/libinput group keyboard gets
	// for free (its xkb_state is advanced by wlroots' own keyboard-group
	// forwarding before wlserver_handle_key() ever runs). This is what
	// gives wlserver_dispatch_key() a real, layout-and-modifier-correct
	// xkb_state to translate keycodes into text with.
	//
	// Deliberately NOT done via wlr_keyboard_notify_key(): this device is a
	// *member* of wlserver.keyboard_group (wlserver_new_input() groups every
	// keyboard, including this one -- see wlserver_init()), and
	// wlr_keyboard_group's internal listener reacts to a member's
	// events.key by re-emitting the same transition on the *group's*
	// keyboard. That would re-enter wlserver_handle_key(), which calls
	// wlserver_process_hotkeys() a second time for this same key under the
	// group's wlr_keyboard pointer -- a different {keyboard, keycode}
	// identity than the one below, so mapPressedHotkeyKeys wouldn't
	// coalesce the two, and every hotkey (Ctrl+Shift+O included) would
	// toggle twice per press, i.e. visibly do nothing. So this replicates
	// only the pieces of wlr_keyboard_notify_key() that matter here --
	// xkb_state, the pressed-keycode set, and the serialized modifier bits
	// (both read back by wlserver_keyboardfocus()'s notify_enter so a
	// newly-focused surface doesn't see stuck modifiers) -- without its
	// events.key/events.modifiers emission.
	const struct wlr_keyboard_modifiers oldModifiers = keyboard->modifiers;
	xkb_keycode_t xkbKeycode = key + 8;
	if ( keyboard->xkb_state != nullptr )
	{
		xkb_state_update_key( keyboard->xkb_state, xkbKeycode,
			press ? XKB_KEY_DOWN : XKB_KEY_UP );

		keyboard->modifiers.depressed = xkb_state_serialize_mods( keyboard->xkb_state, XKB_STATE_MODS_DEPRESSED );
		keyboard->modifiers.latched = xkb_state_serialize_mods( keyboard->xkb_state, XKB_STATE_MODS_LATCHED );
		keyboard->modifiers.locked = xkb_state_serialize_mods( keyboard->xkb_state, XKB_STATE_MODS_LOCKED );
		keyboard->modifiers.group = xkb_state_serialize_layout( keyboard->xkb_state, XKB_STATE_LAYOUT_EFFECTIVE );
	}

	if ( press )
	{
		bool bAlreadyDown = false;
		for ( size_t i = 0; i < keyboard->num_keycodes; i++ )
			bAlreadyDown = bAlreadyDown || keyboard->keycodes[ i ] == key;
		if ( !bAlreadyDown && keyboard->num_keycodes < WLR_KEYBOARD_KEYS_CAP )
			keyboard->keycodes[ keyboard->num_keycodes++ ] = key;
	}
	else
	{
		for ( size_t i = 0; i < keyboard->num_keycodes; i++ )
		{
			if ( keyboard->keycodes[ i ] == key )
			{
				keyboard->keycodes[ i ] = keyboard->keycodes[ keyboard->num_keycodes - 1 ];
				keyboard->num_keycodes--;
				break;
			}
		}
	}

	if ( !wlserver_process_hotkeys( keyboard, key, press ) )
	{
		wlserver_dispatch_key( keyboard, key, press, time );
	}

	// The client has to be told about Shift & co., after the key like
	// wlr_keyboard_notify_key() does: Xwayland 26.1 no longer works them out
	// from the keys itself, so without this Shift does nothing in a game.
	if ( memcmp( &oldModifiers, &keyboard->modifiers, sizeof( oldModifiers ) ) != 0 )
	{
		struct wlr_keyboard_modifiers mods = keyboard->modifiers;
		// Keys held for the overlay never reached the client.
		if ( gamescope::SettingsOverlay_IsCapturingKeyboard() )
			mods.depressed = 0;
		wlr_seat_set_keyboard( wlserver.wlr.seat, keyboard );
		wlr_seat_keyboard_notify_modifiers( wlserver.wlr.seat, &mods );
	}

	bump_input_counter();
}

struct wlr_surface *wlserver_surface_to_main_surface( struct wlr_surface *pSurface )
{
	if ( !pSurface )
		return nullptr;

	wlserver_wl_surface_info *pInfo = get_wl_surface_info( pSurface );
	if ( !pInfo )
		return nullptr;

	if ( pInfo->x11_surface )
	{
		wlr_surface *pMain = pInfo->x11_surface->main_surface.load();
		if ( pMain )
			pSurface = pMain;
	}

	return pSurface;
}

struct wlr_surface *wlserver_surface_to_override_surface( struct wlr_surface *pSurface )
{
	if ( !pSurface )
		return nullptr;

	wlserver_wl_surface_info *pInfo = get_wl_surface_info( pSurface );
	if ( !pInfo )
		return nullptr;

	if ( pInfo->x11_surface )
	{
		wlr_surface *pOverride = pInfo->x11_surface->override_surface.load();
		if ( pOverride )
			pSurface = pOverride;
	}

	return pSurface;
}

std::pair<int, int> wlserver_get_surface_extent( struct wlr_surface *pSurface )
{
	assert( wlserver_is_lock_held() );

	pSurface = wlserver_surface_to_override_surface( pSurface );

	if ( !pSurface )
		return std::make_pair( g_nNestedWidth, g_nNestedHeight );

	return std::make_pair( pSurface->current.width, pSurface->current.height );
}

bool ShouldDrawCursor();
void wlserver_oncursorevent()
{
	// Don't repaint if we would use a nested cursor.
	if ( !ShouldDrawCursor() )
		return;

	if ( !wlserver.bCursorHidden && wlserver.bCursorHasImage )
	{
		hasRepaint = true;
	}
}

static std::pair<int, int> wlserver_get_cursor_bounds()
{
	auto [nWidth, nHeight] = wlserver_get_surface_extent( wlserver.mouse_focus_surface );
	for ( auto iter : wlserver.current_dropdown_surfaces )
	{
		auto [nDropdownX, nDropdownY] = iter.second;
		auto [nDropdownWidth, nDropdownHeight] = wlserver_get_surface_extent( iter.first );

		nWidth = std::max( nWidth, nDropdownX + nDropdownWidth );
		nHeight = std::max( nHeight, nDropdownY + nDropdownHeight );
	}

	return std::make_pair( nWidth, nHeight );
}

static void wlserver_clampcursor()
{
	auto [nWidth, nHeight] = wlserver_get_cursor_bounds();
	wlserver.mouse_surface_cursorx = std::clamp( wlserver.mouse_surface_cursorx, 0.0, double( std::max( nWidth - 1, 0 ) ) );
	wlserver.mouse_surface_cursory = std::clamp( wlserver.mouse_surface_cursory, 0.0, double( std::max( nHeight - 1, 0 ) ) );
}

void wlserver_mousefocus( struct wlr_surface *wlrsurface, int x /* = 0 */, int y /* = 0 */ )
{
	assert( wlserver_is_lock_held() );

	if ( wlserver.mouse_focus_surface == wlrsurface )
	{
		wlserver_clampcursor();
	}
	else
	{
		wlserver.mouse_focus_surface = wlrsurface;

		auto [nWidth, nHeight] = wlserver_get_surface_extent( wlrsurface );

		if ( x < nWidth && y < nHeight )
		{
			wlserver.mouse_surface_cursorx = x;
			wlserver.mouse_surface_cursory = y;
		}
		else
		{
			wlserver.mouse_surface_cursorx = nWidth / 2.0;
			wlserver.mouse_surface_cursory = nHeight / 2.0;
		}
	}

	wlserver_sync_constraint_to_mouse_focus();

	wlserver_oncursorevent();
	wlr_seat_pointer_warp( wlserver.wlr.seat, wlserver.mouse_surface_cursorx, wlserver.mouse_surface_cursory );
	wlr_seat_pointer_notify_enter( wlserver.wlr.seat, wlrsurface, wlserver.mouse_surface_cursorx, wlserver.mouse_surface_cursory );
}

void wlserver_clear_dropdowns()
{
	wlserver.current_dropdown_surfaces.clear();
}

void wlserver_notify_dropdown( struct wlr_surface *wlrsurface, int nX, int nY )
{
	wlserver.current_dropdown_surfaces[wlrsurface] = std::make_pair( nX, nY );
}

void wlserver_mousehide()
{
	wlserver.ulLastMovedCursorTime = 0;
	if ( wlserver.bCursorHidden != true )
	{
		wlserver.bCursorHidden = true;
		hasRepaint = true;
	}
}

struct GamescopePointerConstraint
{
	struct wlr_pointer_constraint_v1 *pConstraint = nullptr;

	struct wl_listener set_region{};
	struct wl_listener destroy{};
};

static void wlserver_warp_to_constraint_hint()
{
	struct wlr_pointer_constraint_v1 *pConstraint = wlserver.GetCursorConstraint();
	
	if (pConstraint->current.cursor_hint.enabled)
	{
		double sx = pConstraint->current.cursor_hint.x;
		double sy = pConstraint->current.cursor_hint.y;

		if ( wlserver.mouse_surface_cursorx == sx && wlserver.mouse_surface_cursory == sy )
			return;

		wlserver.mouse_surface_cursorx = sx;
		wlserver.mouse_surface_cursory = sy;
		wlr_seat_pointer_warp( wlserver.wlr.seat, sx, sy );

		uint64_t ulNow = get_time_in_nanos();
		static uint32_t s_unSyntheticMoveCount = 0;

		// Add a heuristic for whether the cursor is continually moving, or if
		// this is just a simple warp to the saame place.
		bool bSynthetic = true;
		if ( wlserver.ulLastMovedCursorTime + 200'000'000 >= ulNow )
		{
			if ( s_unSyntheticMoveCount++ >= 3 )
			{
				bSynthetic = false;
			}
		}
		else
		{
			s_unSyntheticMoveCount = 0;
		}

		wlserver.ulLastMovedCursorTime = ulNow;

		if ( !bSynthetic )
			wlserver.bCursorHidden = !wlserver.bCursorHasImage;
	}
}

static void wlserver_update_cursor_constraint()
{
	struct wlr_pointer_constraint_v1 *pConstraint = wlserver.GetCursorConstraint();
	pixman_region32_t *pRegion = &pConstraint->region;

	if ( wlserver.mouse_constraint_requires_warp && pConstraint->surface )
	{
		wlserver.mouse_constraint_requires_warp = false;

		wlserver_warp_to_constraint_hint();

		if ( gamescope::MoveIntoRegion( pRegion, &wlserver.mouse_surface_cursorx, &wlserver.mouse_surface_cursory ) )
			wlr_seat_pointer_warp( wlserver.wlr.seat, wlserver.mouse_surface_cursorx, wlserver.mouse_surface_cursory );
	}

	// The region comes from the X window's own surface, which stays 0x0 when the game
	// only draws through our WSI layer's swapchain: no area is no limit, and
	// wlserver_clampcursor() keeps the pointer inside the swapchain's size.
	if ( pConstraint->type == WLR_POINTER_CONSTRAINT_V1_CONFINED && gamescope::RegionHasArea( pRegion ) )
		pixman_region32_copy(&wlserver.confine, pRegion);
	else
		pixman_region32_clear(&wlserver.confine);
}

static void wlserver_constrain_cursor( struct wlr_pointer_constraint_v1 *pNewConstraint )
{
	struct wlr_pointer_constraint_v1 *pOldConstraint = wlserver.GetCursorConstraint();

	if ( pOldConstraint == pNewConstraint )
		return;

	if ( pOldConstraint )
	{
		if ( !pNewConstraint )
			wlserver_warp_to_constraint_hint();

		wlr_pointer_constraint_v1_send_deactivated( pOldConstraint );
	}

	wlserver.SetMouseConstraint( pNewConstraint );
	wlserver.bMouseConstraintLocked.store( pNewConstraint && pNewConstraint->type == WLR_POINTER_CONSTRAINT_V1_LOCKED, std::memory_order_relaxed );

	if ( !pNewConstraint )
		return;

	wlserver.mouse_constraint_requires_warp = true;

	wlserver_update_cursor_constraint();

	wlr_pointer_constraint_v1_send_activated( pNewConstraint );
}

// The constraint is applied to the KEYBOARD focus surface (wlserver_keyboardfocus),
// but the pointer can be somewhere else: a mode-2 (STEAM_INPUT_FOCUS=2) window, the
// Steam overlay's dummy window, takes the pointer while the keyboard stays with the
// game. A lock left active then keeps the cursor hidden and the overlay's mouse
// relative-only. So while the pointer focus is another surface the constraint is
// released (deactivated, no warp to the game's hint), and re-applied once the pointer
// focus is the keyboard surface again. Does nothing when both are the same surface.
// superdoc/features/steam-overlay.md, "Input modes".
static void wlserver_sync_constraint_to_mouse_focus()
{
	struct wlr_pointer_constraint_v1 *pConstraint = wlserver.GetCursorConstraint();

	if ( pConstraint )
	{
		if ( !wlserver.mouse_focus_surface || pConstraint->surface == wlserver.mouse_focus_surface )
			return;

		wlserver.mouse_constraint_suspended = true;
		wlr_pointer_constraint_v1_send_deactivated( pConstraint );
		wlserver.SetMouseConstraint( nullptr );
		wlserver.bMouseConstraintLocked.store( false, std::memory_order_relaxed );
		pixman_region32_clear( &wlserver.confine );
		return;
	}

	if ( wlserver.mouse_constraint_suspended && wlserver.kb_focus_surface &&
	     wlserver.mouse_focus_surface == wlserver.kb_focus_surface )
	{
		wlserver.mouse_constraint_suspended = false;
		wlserver_constrain_cursor( wlr_pointer_constraints_v1_constraint_for_surface(
			wlserver.constraints, wlserver.kb_focus_surface, wlserver.wlr.seat ) );
	}
}

static void handle_pointer_constraint_set_region(struct wl_listener *listener, void *data)
{
	GamescopePointerConstraint *pGamescopeConstraint = wl_container_of(listener, pGamescopeConstraint, set_region);

	// If the region has been updated, we might need to warp again next commit.
	wlserver.mouse_constraint_requires_warp = true;
}

void handle_constraint_destroy(struct wl_listener *listener, void *data)
{
	GamescopePointerConstraint *pGamescopeConstraint = wl_container_of(listener, pGamescopeConstraint, destroy);

	wl_list_remove(&pGamescopeConstraint->set_region.link);
	wl_list_remove(&pGamescopeConstraint->destroy.link);

	struct wlr_pointer_constraint_v1 *pCurrentConstraint = wlserver.GetCursorConstraint();
	if ( pCurrentConstraint == pGamescopeConstraint->pConstraint )
	{
		wlserver_warp_to_constraint_hint();

		wlserver.SetMouseConstraint( nullptr );
		wlserver.bMouseConstraintLocked.store( false, std::memory_order_relaxed );
	}

	delete pGamescopeConstraint;
}

static void handle_pointer_constraint(struct wl_listener *listener, void *data)
{
	struct wlr_pointer_constraint_v1 *pConstraint = (struct wlr_pointer_constraint_v1 *) data;

	GamescopePointerConstraint *pGamescopeConstraint = new GamescopePointerConstraint;
	pGamescopeConstraint->pConstraint = pConstraint;

	pGamescopeConstraint->set_region.notify = handle_pointer_constraint_set_region;
	wl_signal_add(&pConstraint->events.set_region, &pGamescopeConstraint->set_region);

	pGamescopeConstraint->destroy.notify = handle_constraint_destroy;
	wl_signal_add(&pConstraint->events.destroy, &pGamescopeConstraint->destroy);

	if ( wlserver.kb_focus_surface && wlserver.kb_focus_surface == pConstraint->surface )
	{
		// Pointer focus on another surface (mode-2 overlay): stay released, re-applied
		// by wlserver_sync_constraint_to_mouse_focus() when the pointer comes back.
		if ( wlserver.mouse_focus_surface && wlserver.mouse_focus_surface != pConstraint->surface )
			wlserver.mouse_constraint_suspended = true;
		else
			wlserver_constrain_cursor(pConstraint);
	}
}

static bool wlserver_apply_constraint( double *dx, double *dy )
{
	struct wlr_pointer_constraint_v1 *pConstraint = wlserver.GetCursorConstraint();

	if ( pConstraint )
	{
		if ( pConstraint->type == WLR_POINTER_CONSTRAINT_V1_LOCKED )
			return false;

		// wlroots >= 0.19 leaves constraint->region empty until the first commit after a regionless confine
		if ( pixman_region32_empty( &wlserver.confine ) )
			return true;

		double sx = wlserver.mouse_surface_cursorx;
		double sy = wlserver.mouse_surface_cursory;

		// A position outside the region (a focus change or warp after the region was
		// applied) is brought back first: wlr_region_confine() would refuse every
		// movement from there. superdoc/features/cursor-pipeline-pointer-speed.md.
		gamescope::MoveIntoRegion( &wlserver.confine, &sx, &sy );

		double sx_confined, sy_confined;
		if ( !wlr_region_confine( &wlserver.confine, sx, sy, sx + *dx, sy + *dy, &sx_confined, &sy_confined ) )
			return false;

		// From the real position, which the caller adds these to.
		*dx = sx_confined - wlserver.mouse_surface_cursorx;
		*dy = sy_confined - wlserver.mouse_surface_cursory;

		if ( *dx == 0.0 && *dy == 0.0 )
			return false;
	}

	return true;
}

// Is the focused client's pointer LOCKED (zwp_locked_pointer_v1 -- what
// Xwayland asks for when a game hides its cursor and warps it, i.e. every
// first-person game in play)? A locked client reads relative motion only;
// wl_pointer.motion must not reach it at all. Both emitters below honour
// this: wlserver_mousemotion() via wlserver_apply_constraint(), and
// wlserver_mousewarp() directly (added 2026-09-06 -- the in-game "mouse
// drifts back to centre" report, superdoc/features/cursor-pipeline.md).
static bool wlserver_pointer_is_locked()
{
	assert( wlserver_is_lock_held() );
	const struct wlr_pointer_constraint_v1 *pConstraint = wlserver.GetCursorConstraint();
	return pConstraint && pConstraint->type == WLR_POINTER_CONSTRAINT_V1_LOCKED;
}

// The one place a wl_pointer.motion leaves for the client, so the
// regression counters (wlserver_pointer_stats) see every one of them --
// and, since 2026-09-27, the one place the Zoom's click remap needs to
// touch: both wlserver_mousemotion() and wlserver_mousewarp() funnel
// through here, so hooking this single site covers every real motion path
// without duplicating the remap at each caller.
static void wlserver_send_absolute_motion( uint32_t time )
{
	assert( wlserver_is_lock_held() );
	wlserver.ulAbsoluteMotionsSent.fetch_add( 1, std::memory_order_relaxed );
	const bool bLocked = wlserver_pointer_is_locked();
	if ( bLocked )
		wlserver.ulAbsoluteMotionsSentLocked.fetch_add( 1, std::memory_order_relaxed );

	// Zoom: "clicks land on what the projector shows" (superdoc/features/
	// zoom.md). While the cursor is genuinely visible and sits inside the
	// projector's shape, the GAME gets the point the projector is showing
	// under the drawn arrow instead of the arrow's own screen position --
	// centre + (p-centre)/liveFactor. Only this outgoing copy is touched:
	// wlserver.mouse_surface_cursorx/y (what the drawn cursor and every
	// relative-motion delta read) are never written back. "Visible" is
	// deliberately `bCursorHasImage && !locked`, not
	// `wlserver.bCursorHidden` -- that flag also covers gamescope's own
	// idle auto-hide and would wrongly suppress the remap over an
	// idle-but-visible menu cursor (the same distinction
	// wlserver_mousemotion()'s own `bCursorHidden` local already draws for
	// the "Match mouse speed" feature, just inlined here instead of named,
	// since this is the only place that needs it).
	double flGameX = wlserver.mouse_surface_cursorx;
	double flGameY = wlserver.mouse_surface_cursory;
	gamescope::Zoom_MapPointerForGame( flGameX, flGameY, wlserver.bCursorHasImage && !bLocked );

	wlr_seat_pointer_notify_motion( wlserver.wlr.seat, time, flGameX, flGameY );
	wlr_seat_pointer_notify_frame( wlserver.wlr.seat );
}

void wlserver_mousemotion( double dx, double dy, uint32_t time, uint64_t ulHwTimeUs )
{
	assert( wlserver_is_lock_held() );

	// ritz_mouse_log (superdoc/features/mouse-motion-log.md): the values as passed in, and the time of receipt.
	const double flInDx = dx, flInDy = dy;
	const uint64_t ulLogNs = mouselog::On() ? get_time_in_nanos() : 0;

	dx *= g_mouseSensitivity;
	dy *= g_mouseSensitivity;

	// M2: the relative/grabbed-pointer path (SDL relative mouse mode, real
	// libinput pointer motion via wlserver_handle_pointer_motion(), OpenVR,
	// etc). Windowed SDL mouse motion instead goes through
	// wlserver_touchmotion() below -- see that function's own gate.
	//
	// The zoom's "match mouse speed" scaling below must NOT apply here: this
	// branch feeds the settings overlay's own pointer (Shell/Launcher), not
	// the game, and the overlay's cursor is never hidden by the zoom's
	// hidden-cursor rule. Before 2026-09-25 the scale was applied above this
	// gate, so opening the overlay while zoomed with "Match mouse speed" on
	// left the UI's own mouse moving at the divided (slowed) speed -- the
	// user's report. See superdoc/features/zoom.md, "Match mouse speed".
	if ( gamescope::SettingsOverlay_IsCapturingInput() )
	{
		gamescope::SettingsOverlay_QueueMouseMotionDelta( dx, dy );
		return;
	}

	// "Only while the cursor is hidden" (zoom.mouse_scale_hidden_only,
	// 2026-09-25): hidden means either the game set an empty cursor image
	// (bCursorHasImage false -- a real FPS hides its own cursor this way)
	// OR the pointer is constraint-LOCKED (an FPS grabbing the mouse via
	// zwp_locked_pointer_v1, which almost always also hides the cursor, but
	// checking both covers a game that locks a frame or two before the
	// image update lands). Deliberately NOT wlserver.bCursorHidden: that
	// flag is also set by gamescope's own idle auto-hide
	// (wlserver_check_cursor_dirty/timeout), which would false-positive on
	// a menu with a visible-but-idle cursor and leave the mouse divided
	// there too.
	const bool bCursorHidden = !wlserver.bCursorHasImage || wlserver_pointer_is_locked();

	// True Sens (Overlay/TrueSens.h, superdoc/features/true-sens.md): scales the
	// delta by the game's multiplier (or, while a recording runs, sums it
	// unscaled). Only while the cursor is hidden -- the same signal as above, not
	// wlserver.bCursorHidden. It sits AFTER --mouse-sensitivity and the overlay
	// gate and BEFORE the Zoom scale, so the multiplier acts on what the game
	// would otherwise receive and Zoom's "match mouse speed" divides on top.
	const bool bTrueSensScaled = gamescope::TrueSens_OnMotion( dx, dy, bCursorHidden );

	const float flZoom = gamescope::Zoom_MouseScale( bCursorHidden );
	dx *= flZoom;
	dy *= flZoom;

	// The one whole-count carry, as the LAST step of the scaling chain: when True
	// Sens or Zoom scaled this event the delta leaves in whole counts and the
	// remainder is carried into the next one (a game that reads whole counts
	// would lose every fraction below 1). Untouched when neither scaled: the
	// host's own fractional deltas are not rounded.
	gamescope::TrueSens_CarryWholeCounts( dx, dy, bTrueSensScaled || flZoom != 1.0f );

	// Item 10: relative motion is now the freshest input, so the last absolute
	// sample no longer says where the host pointer is (a grab hides and pins
	// it). Nothing may replay it until the next absolute sample arrives.
	wlserver.bAbsolutePointerCurrent = false;

	// Relative motion goes out on EVERY movement, locked or not -- upstream
	// verbatim, restored 2026-09-06 after the 2026-08-28 "relative only while
	// LOCKED" rule (32b98bb) turned out to be the CS2 "mouse springs back to
	// centre" bug. The two channels are not a duplicate: Xwayland has two
	// pointer slaves, "xwayland-pointer" (absolute axes, fed by
	// wl_pointer.motion) and "xwayland-relative-pointer" (relative axes, fed by
	// this event), and when a frame carries BOTH it posts the raw deltas from
	// the relative slave and the sprite position through the relative slave
	// with NORAW -- one raw event per movement, never two. An absolute-only
	// movement instead goes through the ABSOLUTE slave, raw events included,
	// and the master "Virtual core pointer" takes on that slave's axis
	// classes. SDL3 (CS2) caches the master's classes at the first raw event
	// it sees and never refreshes them: a menu driven absolute-only made it
	// remember "absolute", so the match's relative deltas were differenced
	// (delta = this raw value minus the last) -- one jump the size of the
	// last menu position, nothing while moving steadily, a kick back on every
	// change of direction. Measured with tests/pointer_grab_client_x11.c:
	// 10 injections of dx=5 after 4 absolute samples reached SDL as one
	// xrel=-592. With relative motion on every movement the master never
	// leaves the relative slave and the same 10 injections arrive as 10 x
	// xrel=5. The 08-28 "2.0x" measurement added the sprite's travel to the
	// raw deltas of the same movement; nothing was delivered twice.
	// See superdoc/features/cursor-pipeline.md, "The device SDL3 remembers".
	if ( mouselog::On() )
		mouselog::LogMotion( ulLogNs, flInDx, flInDy, dx, dy, wlserver_pointer_is_locked(), wlserver.bCursorHasImage, ulHwTimeUs );
	// Mouse warp (FrameGen/MouseEvents.h): exactly the counts the game is sent, stamped on receipt here, on the
	// pacer's clock (CLOCK_MONOTONIC). Off: one relaxed load.
	if ( fgmouse::Get().Wanted() )
		fgmouse::Get().Push( get_time_in_nanos(), float( dx ), float( dy ) );
	wlserver_perform_rel_pointer_motion( dx, dy );

	if ( !wlserver_apply_constraint( &dx, &dy ) )
	{
		wlr_seat_pointer_notify_frame( wlserver.wlr.seat );
		return;
	}

	wlserver.ulLastMovedCursorTime = get_time_in_nanos();
	wlserver.bCursorHidden = !wlserver.bCursorHasImage;

	wlserver.mouse_surface_cursorx += dx;
	wlserver.mouse_surface_cursory += dy;

	wlserver_clampcursor();

	wlserver_oncursorevent();

	// Upstream verbatim in effect, and it must stay that way: this is what
	// actually moves the pointer for the focused client. Withholding it while
	// g_bForceRelativeMouse was set (4583d6f) froze pointer input outright --
	// force-grab describes gamescope's relationship with the HOST compositor,
	// not the client's input mode.
	wlserver_send_absolute_motion( time );
}

void wlserver_mousewarp( double x, double y, uint32_t time, bool bSynthetic )
{
	assert( wlserver_is_lock_held() );

	// Locked pointer => never an absolute event. wlserver_mousemotion() has
	// always dropped its wl_pointer.motion for a LOCKED constraint (via
	// wlserver_apply_constraint()); a warp is the same event with a
	// different origin -- a host absolute sample that arrived before the
	// host itself went relative, the re-sync after a mapping change, a
	// focus-change warp to centre -- and the client treats it the same way:
	// Xwayland moves the X sprite, the game reads the jump as real motion
	// and its own warp-to-centre no longer lands. Upstream only gates the
	// relative path; this is the missing half. The position is left where
	// the lock froze it, exactly as the relative path leaves it.
	if ( wlserver_pointer_is_locked() )
	{
		wlserver.ulWarpsSuppressedLocked.fetch_add( 1, std::memory_order_relaxed );
		return;
	}

	const double flPrevX = wlserver.mouse_surface_cursorx;
	const double flPrevY = wlserver.mouse_surface_cursory;

	wlserver.mouse_surface_cursorx = x;
	wlserver.mouse_surface_cursory = y;

	wlserver_clampcursor();

	wlserver.ulLastMovedCursorTime = get_time_in_nanos();
	if ( !bSynthetic )
		wlserver.bCursorHidden = !wlserver.bCursorHasImage;

	wlserver_oncursorevent();

	// A warp is a movement too, and the same rule as wlserver_mousemotion()
	// applies: an absolute event on its own moves Xwayland's master pointer
	// onto the absolute slave, and whichever slave posted first is what SDL3
	// remembers for the rest of the game. With force-grab off every host
	// sample arrives here, so a menu of these followed by a locked match is
	// exactly the CS2 sequence. The companion delta is the clamped travel,
	// so a client that integrates relative motion (Xwayland's warp emulator
	// does, for a hidden-cursor window) lands where the absolute event says.
	wlserver_perform_rel_pointer_motion( wlserver.mouse_surface_cursorx - flPrevX, wlserver.mouse_surface_cursory - flPrevY );
	wlserver_send_absolute_motion( time );
}

void wlserver_fake_mouse_pos( double x, double y )
{
	// Fake a pos for eg. hiding true cursor state from Steam.
	wlr_seat_pointer_notify_motion( wlserver.wlr.seat, 0, x, y );
	wlr_seat_pointer_notify_frame( wlserver.wlr.seat );
}

void wlserver_mousebutton( int button, bool press, uint32_t time )
{
	assert( wlserver_is_lock_held() );

	wlserver.bCursorHidden = !wlserver.bCursorHasImage;

	wlserver_oncursorevent();

	wlserver_dispatch_mouse_button( (uint32_t)button, press, time );
}

void wlserver_mousewheel( double flX, double flY, uint32_t time )
{
	assert( wlserver_is_lock_held() );

	if ( gamescope::SettingsOverlay_IsCapturingInput() )
	{
		gamescope::SettingsOverlay_QueueMouseWheel( flX, flY );
		return;
	}

	// "Scroll to change zoom level" (zoom.scroll_adjust, superdoc/features/
	// zoom.md), on the GAME branch only: while zoomed with the switch on,
	// the wheel drives the zoom factor instead of the game -- dropped
	// entirely (not just the vertical component) so a horizontal-scroll
	// binding cannot fire while zoomed either. flY here is already in
	// notches (every caller divides its raw units by 120 before calling
	// this), and positive is scroll DOWN -- same convention as
	// SettingsOverlay_QueueMouseWheel, which negates it for ImGui's
	// up-positive axis -- so scroll up (zoom in) is -flY.
	if ( gamescope::Zoom_IsActive() && gamescope::Zoom_ScrollAdjustEnabled() )
	{
		if ( flY != 0.0 )
			gamescope::Zoom_OnScroll( -flY );
		return;
	}

	wlr_seat_pointer_notify_axis( wlserver.wlr.seat, time, WL_POINTER_AXIS_HORIZONTAL_SCROLL, flX, flX * WLR_POINTER_AXIS_DISCRETE_STEP, WL_POINTER_AXIS_SOURCE_WHEEL, WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL );
	wlr_seat_pointer_notify_axis( wlserver.wlr.seat, time, WL_POINTER_AXIS_VERTICAL_SCROLL, flY, flY * WLR_POINTER_AXIS_DISCRETE_STEP, WL_POINTER_AXIS_SOURCE_WHEEL, WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL );
	wlr_seat_pointer_notify_frame( wlserver.wlr.seat );
}

void wlserver_send_frame_done( struct wlr_surface *surf, const struct timespec *when )
{
	assert( wlserver_is_lock_held() );

	wlr_surface_send_frame_done( surf, when );
}

bool wlserver_surface_is_async( struct wlr_surface *surf )
{
	assert( wlserver_is_lock_held() );

	auto wl_surf = get_wl_surface_info( surf );
	if ( !wl_surf )
		return false;

	// If we are using the Gamescope WSI layer, treat both immediate and mailbox as
	// "async", this is because we have a global tearing override for games.
	// When that is enabled we want anything not FIFO or explicitly vsynced to
	// have tearing.
	if ( wl_surf->oCurrentPresentMode )
	{
		return wl_surf->oCurrentPresentMode == VK_PRESENT_MODE_IMMEDIATE_KHR ||
			   wl_surf->oCurrentPresentMode == VK_PRESENT_MODE_MAILBOX_KHR;
	}

	return false;
}

bool wlserver_surface_is_fifo( struct wlr_surface *surf )
{
	assert( wlserver_is_lock_held() );

	auto wl_surf = get_wl_surface_info( surf );
	if ( !wl_surf )
		return false;

	if ( wl_surf->oCurrentPresentMode )
	{
		return wl_surf->oCurrentPresentMode == VK_PRESENT_MODE_FIFO_KHR;
	}

	return false;
}

static std::shared_ptr<wlserver_vk_swapchain_feedback> s_NullFeedback;

const std::shared_ptr<wlserver_vk_swapchain_feedback>& wlserver_surface_swapchain_feedback( struct wlr_surface *surf )
{
	assert( wlserver_is_lock_held() );

	auto wl_surf = get_wl_surface_info( surf );
	if ( !wl_surf )
		return s_NullFeedback;

	return wl_surf->swapchain_feedback;
}

/* Handle the orientation of the touch inputs */
static void apply_touchscreen_orientation(GamescopePanelOrientation orientation, double *x, double *y )
{
	double tx = 0;
	double ty = 0;

	switch ( orientation )
	{
		default:
		case GAMESCOPE_PANEL_ORIENTATION_AUTO:
		case GAMESCOPE_PANEL_ORIENTATION_0:
			tx = *x;
			ty = *y;
			break;
		case GAMESCOPE_PANEL_ORIENTATION_90:
			tx = 1.0 - *y;
			ty = *x;
			break;
		case GAMESCOPE_PANEL_ORIENTATION_180:
			tx = 1.0 - *x;
			ty = 1.0 - *y;
			break;
		case GAMESCOPE_PANEL_ORIENTATION_270:
			tx = *y;
			ty = 1.0 - *x;
			break;
	}

	*x = tx;
	*y = ty;
}

// The output -> surface mapping wlserver_touchmotion()/wlserver_touchdown()
// apply to every absolute sample: normalised output position (orientation
// already applied) -> output pixels -> the focused base layer's transform
// (focusedWindowScaleX/Y, focusedWindowOffsetX/Y, per axis so a stretched
// 4:3 mode maps X and Y differently) -> clamped to the surface's own bounds.
// The arithmetic is gamescope::OutputToSurface() (PointerMapping.h).
static void wlserver_absolute_to_surface( double x, double y, double *ptx, double *pty )
{
	const gamescope::AbsolutePointerMapping mapping = {
		.flScaleX = focusedWindowScaleX,
		.flScaleY = focusedWindowScaleY,
		.flOffsetX = focusedWindowOffsetX,
		.flOffsetY = focusedWindowOffsetY,
	};

	double tx, ty;
	gamescope::OutputToSurface( mapping, x * g_nOutputWidth, y * g_nOutputHeight, &tx, &ty );

	auto [nWidth, nHeight] = wlserver_get_cursor_bounds();
	*ptx = clamp( tx, 0.0, nWidth - 0.1 );
	*pty = clamp( ty, 0.0, nHeight - 0.1 );
}

// Requests 2026-09-05 item 10. update_touch_scaling() (steamcompmgr.cpp)
// calls this, lock held, when the base layer's transform changed: a runtime
// resolution change from the Display > Resolution area, a window resize, a
// fit override appearing or going. The host pointer did not move, but the
// game-space point under it did, and with force-grab off the client would
// keep the old game-space position until the next host motion -- that is
// the "wrong position" of the report. Replaying the last absolute sample
// through the new mapping puts the client's pointer back under the host's.
//
// Bails when: the last input was relative (the sample is stale -- after a
// grab the host decides where the pointer reappears and its first absolute
// sample re-syncs on its own); the overlay owns the pointer; the touch mode
// does not warp the cursor (Passthrough/Trackpad/Disabled -- those never
// derive the cursor from an absolute sample either); or nothing would move.
// The warp is synthetic: it must not unhide a hidden cursor.
void wlserver_resync_absolute_pointer()
{
	assert( wlserver_is_lock_held() );

	if ( !wlserver.bAbsolutePointerCurrent || !wlserver.mouse_focus_surface )
		return;

	// Locked => relative only; there is no absolute position to re-sync
	// (wlserver_mousewarp() refuses too -- this early-out keeps the stats
	// honest: a suppressed re-sync is not a sent one).
	if ( wlserver_pointer_is_locked() )
	{
		wlserver.ulWarpsSuppressedLocked.fetch_add( 1, std::memory_order_relaxed );
		return;
	}

	if ( gamescope::SettingsOverlay_IsCapturingInput() )
		return;

	const gamescope::TouchClickMode eMode = GetBackend()->GetTouchClickMode();
	if ( eMode == gamescope::TouchClickModes::Passthrough ||
		 eMode == gamescope::TouchClickModes::Disabled ||
		 eMode == gamescope::TouchClickModes::Trackpad )
		return;

	double tx, ty;
	wlserver_absolute_to_surface( wlserver.flLastAbsolutePointerX, wlserver.flLastAbsolutePointerY, &tx, &ty );

	if ( tx == wlserver.mouse_surface_cursorx && ty == wlserver.mouse_surface_cursory )
		return;

	wlserver.ulResyncsSent.fetch_add( 1, std::memory_order_relaxed );
	wl_log.debugf( "absolute pointer re-sync: host (%.4f, %.4f) -> surface (%.1f, %.1f)",
		wlserver.flLastAbsolutePointerX, wlserver.flLastAbsolutePointerY, tx, ty );
	wlserver_mousewarp( tx, ty, get_time_in_milliseconds(), true );
}

void wlserver_touchmotion( double x, double y, int touch_id, uint32_t time, bool bAlwaysWarpCursor, gamescope::IBackendConnector* connector )
{
	assert( wlserver_is_lock_held() );

	// M2: this is the path SDL's windowed (non-relative-grab) mouse motion
	// takes -- see wlserver_mousemotion()'s own comment for why that path
	// alone isn't enough to cover the SDL backend this project is tested
	// against. Real touchscreen input also arrives here; routing it to the
	// overlay too while capturing is deliberate (a touch is just another
	// pointer as far as the overlay is concerned).
	//
	// ponytail: unlike the game-focused path below, this doesn't apply
	// apply_touchscreen_orientation(), so a rotated panel's touch
	// coordinates would be off while the overlay is open. Out of scope for
	// M2 (no rotated-panel hardware in this milestone's test matrix);
	// upgrade path is applying the same orientation correction before
	// queuing.
	// Item 10: remember the sample (orientation applied) so a later mapping
	// change can replay it -- wlserver_resync_absolute_pointer(). Recorded
	// before the overlay gate below: the host pointer is where it is whether
	// or not the overlay is the one consuming it right now.
	{
		double flAbsX = x;
		double flAbsY = y;
		if ( connector )
			apply_touchscreen_orientation( connector->GetCurrentOrientation(), &flAbsX, &flAbsY );
		wlserver.flLastAbsolutePointerX = flAbsX;
		wlserver.flLastAbsolutePointerY = flAbsY;
		wlserver.bAbsolutePointerCurrent = true;
	}

	if ( gamescope::SettingsOverlay_IsCapturingInput() )
	{
		gamescope::SettingsOverlay_QueueMouseMotionAbsolute( x, y );
		bump_input_counter();
		return;
	}

	if ( wlserver.mouse_focus_surface != NULL )
	{
		double tx = wlserver.flLastAbsolutePointerX;
		double ty = wlserver.flLastAbsolutePointerY;

		wlserver_absolute_to_surface( tx, ty, &tx, &ty );

		double trackpad_dx, trackpad_dy;

		trackpad_dx = tx - wlserver.mouse_surface_cursorx;
		trackpad_dy = ty - wlserver.mouse_surface_cursory;

		gamescope::TouchClickMode eMode = GetBackend()->GetTouchClickMode();

		if ( eMode == gamescope::TouchClickModes::Passthrough )
		{
			wlr_seat_touch_notify_motion( wlserver.wlr.seat, time, touch_id, tx, ty );

			if ( bAlwaysWarpCursor )
				wlserver_mousewarp( tx, ty, time, false );
		}
		else if ( eMode == gamescope::TouchClickModes::Disabled )
		{
			return;
		}
		else if ( eMode == gamescope::TouchClickModes::Trackpad )
		{
			wlserver_mousemotion( trackpad_dx, trackpad_dy, time );
		}
		else
		{
			g_bPendingTouchMovement = true;

			wlserver_mousewarp( tx, ty, time, false );
		}
	}

	bump_input_counter();
}

void wlserver_touchdown( double x, double y, int touch_id, uint32_t time, gamescope::IBackendConnector* connector )
{
	assert( wlserver_is_lock_held() );

	if ( wlserver.mouse_focus_surface != NULL )
	{
		double tx = x;
		double ty = y;

		if ( connector )
		{
			apply_touchscreen_orientation(connector->GetCurrentOrientation(), &tx, &ty);
		}

		// Same mapping as wlserver_touchmotion(), minus its clamp: upstream
		// never clamped touch-down, and wlserver_mousewarp() clamps the
		// cursor itself, so the only difference would be the coordinates
		// wlr_seat_touch_notify_down() sees in Passthrough mode.
		{
			const gamescope::AbsolutePointerMapping mapping = {
				.flScaleX = focusedWindowScaleX,
				.flScaleY = focusedWindowScaleY,
				.flOffsetX = focusedWindowOffsetX,
				.flOffsetY = focusedWindowOffsetY,
			};
			gamescope::OutputToSurface( mapping, tx * g_nOutputWidth, ty * g_nOutputHeight, &tx, &ty );
		}

		gamescope::TouchClickMode eMode = GetBackend()->GetTouchClickMode();

		if ( eMode == gamescope::TouchClickModes::Passthrough )
		{
			wlr_seat_touch_notify_down( wlserver.wlr.seat, wlserver.mouse_focus_surface, time, touch_id,
										tx, ty );

			wlserver.touch_down_ids.insert( touch_id );
		}
		else if ( eMode == gamescope::TouchClickModes::Disabled )
		{
			return;
		}
		else
		{
			g_bPendingTouchMovement = true;

			if ( eMode != gamescope::TouchClickModes::Trackpad )
			{
				wlserver_mousewarp( tx, ty, time, false );
			}

			uint32_t button = TouchClickModeToLinuxButton( eMode );

			if ( button != 0 && eMode < WLSERVER_BUTTON_COUNT )
			{
				wlr_seat_pointer_notify_button( wlserver.wlr.seat, time, button, WL_POINTER_BUTTON_STATE_PRESSED );
				wlr_seat_pointer_notify_frame( wlserver.wlr.seat );

				wlserver.button_held[ eMode ] = true;
			}
		}
	}

	bump_input_counter();
}

void wlserver_touchup( int touch_id, uint32_t time )
{
	assert( wlserver_is_lock_held() );

	if ( wlserver.mouse_focus_surface != NULL )
	{
		bool bReleasedAny = false;
		for ( int i = 0; i < WLSERVER_BUTTON_COUNT; i++ )
		{
			if ( wlserver.button_held[ i ] == true )
			{
				uint32_t button = TouchClickModeToLinuxButton( (gamescope::TouchClickMode) i );

				if ( button != 0 )
				{
					wlr_seat_pointer_notify_button( wlserver.wlr.seat, time, button, WL_POINTER_BUTTON_STATE_RELEASED );
					bReleasedAny = true;
				}

				wlserver.button_held[ i ] = false;
			}
		}

		if ( bReleasedAny == true )
		{
			wlr_seat_pointer_notify_frame( wlserver.wlr.seat );
		}

		if ( wlserver.touch_down_ids.count( touch_id ) > 0 )
		{
			wlr_seat_touch_notify_up( wlserver.wlr.seat, time, touch_id );
			wlserver.touch_down_ids.erase( touch_id );
		}
	}

	bump_input_counter();
}

gamescope_xwayland_server_t *wlserver_get_xwayland_server( size_t index )
{
	if (index >= wlserver.wlr.xwayland_servers.size() )
		return NULL;
	return wlserver.wlr.xwayland_servers[index].get();
}

const char *wlserver_get_wl_display_name( void )
{
	return wlserver.wl_display_name;
}

static void wlserver_x11_surface_info_set_wlr( struct wlserver_x11_surface_info *surf, struct wlr_surface *wlr_surf, bool override )
{
	assert( wlserver_is_lock_held() );

	if (!override)
	{
		wl_list_remove( &surf->pending_link );
		wl_list_init( &surf->pending_link );
	}

	wlserver_wl_surface_info *wl_surf_info = get_wl_surface_info(wlr_surf);
	if (override)
	{
		if ( surf->override_surface )
		{
			wlserver_wl_surface_info *wl_info = get_wl_surface_info(surf->override_surface);
			if (wl_info)
				wl_info->x11_surface = nullptr;
		}

		surf->override_surface = wlr_surf;
	}
	else
	{
		if ( surf->main_surface )
		{
			wlserver_wl_surface_info *wl_info = get_wl_surface_info(surf->main_surface);
			if (wl_info)
				wl_info->x11_surface = nullptr;
		}

		surf->main_surface = wlr_surf;
	}
	wl_surf_info->x11_surface = surf;

	for (auto it = g_PendingCommits.begin(); it != g_PendingCommits.end();)
	{
		if (it->surf == wlr_surf)
		{
			PendingCommit_t pending = *it;

			// Still have the buffer lock from before...
			wlserver_x11_surface_info *wlserver_x11_surface_info = get_wl_surface_info(wlr_surf)->x11_surface;
			assert(wlserver_x11_surface_info);
			assert(wlserver_x11_surface_info->xwayland_server);
			wlserver_x11_surface_info->xwayland_server->wayland_commit( pending.surf, pending.buf );

			it = g_PendingCommits.erase(it);
		}
		else
		{
			it++;
		}
	}
}

void wlserver_x11_surface_info_init( struct wlserver_x11_surface_info *surf, gamescope_xwayland_server_t *server, uint32_t x11_id )
{
	surf->wl_id = 0;
	surf->x11_id = x11_id;
	surf->main_surface = nullptr;
	surf->override_surface = nullptr;
	surf->xwayland_server = server;
	wl_list_init( &surf->pending_link );
}

void gamescope_xwayland_server_t::set_wl_id( struct wlserver_x11_surface_info *surf, uint32_t id )
{
	if (surf->wl_id)
	{
		if (surf->main_surface)
		{
			struct wl_resource *old_resource = wl_client_get_object( xwayland_server->client, surf->wl_id );
			if (!old_resource)
			{
				wl_log.errorf("wlserver_x11_surface_info had bad wl_id? Oh no! %d", surf->wl_id);
				return;
			}
			wlr_surface *old_wlr_surf = wlr_surface_from_resource( old_resource );
			if (!old_wlr_surf)
			{
				wl_log.errorf("wlserver_x11_surface_info wl_id's was not a wlr_surf?! Oh no! %d", surf->wl_id);
				return;
			}

			wlserver_wl_surface_info *old_surface_info = get_wl_surface_info(old_wlr_surf);
			old_surface_info->x11_surface = nullptr;
		}
		else
		{
			wl_list_remove( &surf->pending_link );
			wl_list_init( &surf->pending_link );
		}
	}

	surf->wl_id = id;
	surf->main_surface = nullptr;
	surf->xwayland_server = this;

	wl_list_insert( &pending_surfaces, &surf->pending_link );

	struct wlr_surface *wlr_override_surf = nullptr;
	struct wlr_surface *wlr_surf = nullptr;
	if ( content_overrides.count( surf->x11_id ) )
	{
		wlr_override_surf = content_overrides[ surf->x11_id ]->surface;
	}

	struct wl_resource *resource = wl_client_get_object( xwayland_server->client, id );
	if ( resource != nullptr )
		wlr_surf = wlr_surface_from_resource( resource );

	if ( wlr_surf != nullptr )
		wlserver_x11_surface_info_set_wlr( surf, wlr_surf, false );

	if ( wlr_override_surf != nullptr )
		wlserver_x11_surface_info_set_wlr( surf, wlr_override_surf, true );
}

bool gamescope_xwayland_server_t::is_xwayland_ready() const
{
	return xwayland_ready;
}

_XDisplay *gamescope_xwayland_server_t::get_xdisplay()
{
	return dpy;
}

const char *gamescope_xwayland_server_t::get_nested_display_name() const
{
	return xwayland_server->display_name;
}

void wlserver_x11_surface_info_finish( struct wlserver_x11_surface_info *surf )
{
	assert( wlserver_is_lock_held() );

	if (surf->main_surface)
	{
		surf->xwayland_server->destroy_content_override( surf, surf->main_surface );

		wlserver_wl_surface_info *wl_info = get_wl_surface_info(surf->main_surface);
		if (wl_info)
			wl_info->x11_surface = nullptr;
	}

	if (surf->override_surface)
	{
		surf->xwayland_server->destroy_content_override( surf, surf->override_surface );

		wlserver_wl_surface_info *wl_info = get_wl_surface_info(surf->override_surface);
		if (wl_info)
			wl_info->x11_surface = nullptr;
	}

	surf->wl_id = 0;
	surf->main_surface = nullptr;
	surf->override_surface = nullptr;
	wl_list_remove( &surf->pending_link );
}

void wlserver_set_xwayland_server_mode( size_t idx, int w, int h, int nRefreshmHz )
{
	assert( wlserver_is_lock_held() );

	gamescope_xwayland_server_t *server = wlserver_get_xwayland_server( idx );
	if ( !server )
		return;

	struct wlr_output *output = server->get_output();
	struct wlr_output_state *output_state = server->get_output_state();
	wlr_output_state_set_custom_mode(output_state, w, h, nRefreshmHz );
	if (!wlr_output_commit_state(output, output_state))
	{
		wl_log.errorf("Failed to commit headless output");
		abort();
	}

	wl_log.infof("Updating mode for xwayland server #%zu: %dx%d@%d", idx, w, h, gamescope::ConvertmHzToHz( nRefreshmHz ) );
}

// Definitely not very efficient if we end up with
// a lot of Wayland windows in the future.
//
// Lots of atomic reference stuff will happen whenever
// this is called with a lot of windows.
// May want to change this down the line.
//
// Given we are only expecting like 1-2 xdg-shell
// windows for our current usecases (Waydroid, etc)
// I think this is reasonable for now.
std::vector<std::shared_ptr<steamcompmgr_win_t>> wlserver_get_xdg_shell_windows()
{
	std::unique_lock lock(g_wlserver_xdg_shell_windows_lock);
	return wlserver.xdg_wins;
}

bool wlserver_xdg_dirty()
{
	return wlserver.xdg_dirty.exchange(false);
}

std::vector<ResListEntry_t> wlserver_xdg_commit_queue()
{
	std::vector<ResListEntry_t> commits;
	{
		std::lock_guard<std::mutex> lock( wlserver.xdg_commit_lock );
		commits = std::move(wlserver.xdg_commit_queue);
	}
	return commits;
}

uint32_t wlserver_make_new_xwayland_server()
{
	assert( wlserver_is_lock_held() );

	auto& server = wlserver.wlr.xwayland_servers.emplace_back(std::make_unique<gamescope_xwayland_server_t>(wlserver.display, (int)wlserver.wlr.xwayland_servers.size()));

	while (!server->is_xwayland_ready()) {
		wl_display_flush_clients(wlserver.display);
		if (wl_event_loop_dispatch(wlserver.event_loop, -1) < 0) {
			wl_log.errorf("wl_event_loop_dispatch failed\n");
			return ~0u;
		}
	}

	return uint32_t(wlserver.wlr.xwayland_servers.size() - 1);
}

void wlserver_destroy_xwayland_server(gamescope_xwayland_server_t *server)
{
	assert( wlserver_is_lock_held() );

	std::erase_if(wlserver.wlr.xwayland_servers, [=](const auto& other) { return other.get() == server; });
}
