// Toast notification system -- stylish, self-dismissing on-screen messages
// the rest of the codebase can fire (a config profile applied, an override
// toggled, ...) via Notifications::Show(). See superdoc/planning/DECISIONS.md
// #25 for the design split this follows: *placement* (where toasts anchor on
// screen) is a global-only preference, *muting* is per-game, using the config
// system's existing two-level (global vs. per-game full-snapshot) layering --
// see Config/ConfigManager.h's header comment and DECISIONS.md #19.
//
// Lifetime note (same subtlety FpsDisplay.h calls out, and for the same
// reason): toasts must keep rendering every composited frame while the
// settings panel is closed -- a toast confirming a change made *inside* the
// settings panel would be pointless if it vanished the instant the panel
// that triggered it closes. So this follows FpsDisplay.cpp's established
// pattern exactly: its own fully independent ImGui context, offscreen
// texture, general-queue submission and timeline semaphore, and its own
// Layer_t pushed into paint_all()'s frame -- above the FPS HUD but, since
// the 2026-09-03 reorder, below the settings overlay/Shell (see
// steamcompmgr.hpp's g_zposNotifications) -- not a second, competing shape.
#pragma once

#include <string>

class CVulkanCmdBuffer;
struct FrameInfo_t;

namespace gamescope::ui { class Area; }

namespace gamescope::Notifications
{
	enum class Kind
	{
		Info,
		Ok,      // renamed from the more obvious "Success" -- X11/X.h #defines Success to 0, and this header is pulled in after Xlib.h in steamcompmgr.cpp/rendervulkan.cpp
		Warning,
		Error,
	};

	// Live-tunable scale/opacity for the toast stack (window-chrome overhaul's
	// General tab, Config/ConfigSchema.h's OverlaySettings::notification_scale /
	// opacity_notifications). Same live-push shape as Palette.h's g_LiveTheme:
	// process-level and global.json-only (ApplyProfile() never touches
	// `overlay`, so a per-game override or applied profile never changes
	// these), seeded once from global.json by this file's own
	// EnsureConfigLoaded(), then written straight into by
	// PanelConfig.cpp's DrawGeneralTab() on every slider edit -- that bypass
	// is what makes the change visible the very next frame instead of
	// waiting on a config-generation bump that General-tab edits never
	// trigger. This file is the only reader.
	struct LiveTheme
	{
		float flScale = 1.0f;   // OverlaySettings::notification_scale
		float flOpacity = 0.9f; // OverlaySettings::opacity_notifications
	};
	extern LiveTheme g_LiveTheme;

	// Queues one toast for display. This is the "clean internal API...the
	// rest of the codebase can call" the task brief asks for -- e.g.
	// PanelConfig.cpp calls this when a profile is applied or an override is
	// toggled. Callable from anywhere on the steamcompmgr thread (the only
	// thread any real call site runs on today; this file keeps no lock of
	// its own, same single-thread assumption as FpsDisplay.cpp/PanelConfig.cpp).
	//
	// A no-op (nothing queued, no toast ever appears) when the current
	// session's notifications are muted -- config::NotificationSettings::muted,
	// resolved the normal per-game-override-else-global way every other
	// per-game-eligible setting is (Config/ConfigManager.h's ResolveEffective).
	// Overlong text is truncated with an ellipsis, and the queue is capped
	// (oldest dropped first) so a burst of Show() calls can never fill the
	// screen -- see Notifications.cpp's kMaxTextLen/kMaxQueued.
	void Show( std::string sText, Kind kind = Kind::Info, float flDurationSec = 4.0f );

	// Called once per paint_all(), on the steamcompmgr thread, same contract
	// as FpsDisplay_AddLayer() (see FpsDisplay.h): reads gamescope-ritz's
	// notification config (loaded lazily, refreshed on config generation
	// bump) and, when at least one toast is pending, draws the current stack
	// into its own offscreen texture and appends a Layer_t for it to
	// *pFrameInfo. A no-op when nothing is queued.
	void AddLayer( FrameInfo_t *pFrameInfo );

	// requests-2026-09-05 item 6: pays this feature's every one-time cost
	// at LAUNCH instead of on the first toast mid-game. Idempotent; a no-op
	// until the output size is known (g_nOutputWidth/Height != 0). Same
	// thread contract as AddLayer(). Called by SettingsOverlay_AddLayer()
	// on its first sized frame, before the startup announcement is armed.
	//
	// What it does, in order: loads the config (the two JSON reads
	// EnsureConfigLoaded() would otherwise do on the first toast's frame),
	// creates the ImGui context + Vulkan pipeline (EnsureImguiInit()),
	// allocates the offscreen texture (EnsureTexture()), then runs hidden
	// frames that draw the whole baked glyph range at the toast font size
	// and submit -- which forces the font-atlas texture create/upload and
	// its blocking vkQueueWaitIdle (see Fonts.h's WarmGlyphs()) and the
	// vertex/index buffer allocations to happen now. It never pushes a
	// Layer_t: nothing it draws is ever composited, and an extra layer
	// would force full composition every frame and defeat direct scanout.
	void WarmUp();

	// Called right after vulkan_composite()/vulkan_screenshot() obtain their
	// compute-queue command buffer, before recording any dispatches that
	// might sample the notification texture -- same cross-queue
	// synchronization role as FpsDisplay_WaitForRender(), against this
	// feature's own timeline semaphore. A no-op if nothing was rendered this
	// frame.
	void WaitForRender( CVulkanCmdBuffer *pComputeCmdBuffer );

	// Same contract as FpsDisplay_CommitReads() -- call once the compute
	// submission is on the queue. No-op when nothing is pending.
	void CommitReads();

	// P3 part B: the same three settings as E2 registrations, added into an
	// area the caller owns (Appearance hosts them). Declared here, and
	// implemented in Notifications.cpp, because the state they bind to --
	// s_GlobalOverlay, s_Settings, PersistPlacement(), PersistMuted() -- is
	// file-static there and must stay that way; a second file reaching it
	// would be a second writer of notification_placement.
	//
	// The nine placements are ONE Choice rather than the 3x3 grid
	// the deleted legacy panel drew. Not a preference: ui::Kind::Composite is
	// declared in the taxonomy but the shell does not render one yet, so an
	// Anchor here would be a control that registers correctly and draws
	// nothing -- precisely issues #25 and #68. One nine-option Choice is
	// still ONE setting with ONE value, which is what issue #27 was
	// actually about when it replaced two independent segmented controls
	// with the grid. The grid returns when Composite lands.
	//
	// THE CALLER OPENS THE GROUP. Since 2026-08-24 the "Notifications" group
	// is opened by PanelConfig.cpp, which puts overlay.notification_scale in
	// it first (that field is bound and persisted like every other Appearance
	// row, so binding it here would make a second writer of global.json's
	// overlay object). This function adds its rows into whatever group is
	// already open and must not push one of its own.
	void RegisterRows( ui::Area &area );

	// For the menu's picture of the screen (PaneMenu.cpp): where a message of one line stands, in
	// output pixels, at this size of messages; 0..2 = top/left, middle, bottom/right.
	struct Outline { float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f; int nVert = 0, nHoriz = 2; };
	Outline MessageOutline( float flScreenW, float flScreenH, float flScale );
	void SetPlacement( int nVert, int nHoriz );
}
