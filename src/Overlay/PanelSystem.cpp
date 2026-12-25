// The "System" tab -- see PanelSystem.h for what this is and why it exists.
//
// This file owns `system.general`: the clipboard sync switch and its status
// readout, and "Caps Lock behavior" (applied by wlserver.cpp).
//
// The runtime flag the clipboard switch flips,
// gamescope::g_bClipboardSyncEnabled, lives in Clipboard/ClipboardSync.h --
// not here -- because both nested backends (WaylandBackend.cpp,
// SDLBackend.cpp) need to read it and neither should have to include an
// Overlay file to do so. See that header's own comment on the flag.
//
// Phase B (requests-2026-09-05 item 5): the switch is PERSISTED as
// config::SystemSettings::clipboard_sync, a normal per-layer field (shared
// via global.json unless the game has separate settings on), routed through
// config::EnqueueRoutedWrite() like NotificationSettings::muted. The atomic
// is seeded from that field by EnsureConfigLoaded() below -- the same
// generation-checked loader Notifications.cpp uses -- so the value survives
// a restart. The one thing still outside this file is the *outbound* gate
// (a copy made inside gamescope reaching the host): steamcompmgr.cpp's
// gamescope_broadcast_clipboard(), hints->SetSelection(), which reads the
// same atomic.
#include "PanelSystem.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <string>
#include <utility>

#include "backend.h"
#include "CapsLock.h"
#include "Clipboard/ClipboardSync.h"
#include "Config/ConfigManager.h"
#include "KeyboardLayout.h"
#include "wlserver.hpp"

namespace gamescope
{
	namespace
	{
		// The protocol actually in use for host clipboard sync, or why
		// there isn't one. Same discriminator steamcompmgr.cpp's
		// gamescope_broadcast_clipboard() uses to decide whether a host
		// exists at all: GetCurrentConnector()->GetNestedHints() is
		// nullptr in embedded (DRM) mode, since there is no host
		// compositor to sync with -- CBaseBackendConnector's default
		// GetNestedHints() answers nullptr, and only the nested backends'
		// connectors (Wayland, SDL) override it.
		std::string ClipboardSyncStatus()
		{
			INestedHints *pHints = nullptr;
			if ( IBackendConnector *pConnector = GetBackend()->GetCurrentConnector() )
				pHints = pConnector->GetNestedHints();

			return pHints ? pHints->GetClipboardSyncStatus() : "inert: no host (embedded)";
		}

		// This panel's own cached Settings -- the same "cache locally, push
		// on every edit, reload when the config generation moves" shape
		// PanelDisplay/PanelShaders/Notifications use, and for the same
		// reason: ResolveEffective() is a disk read, and this getter runs
		// every frame the area is shown. A profile Use or a per-game toggle
		// (the only things that bump ConfigGeneration) reloads it, and the
		// reload re-seeds the atomic, so a profile that carries
		// system.clipboard_sync takes effect the next time this runs.
		bool s_bConfigLoaded = false;
		uint64_t s_ulLoadedGeneration = 0;
		config::Settings s_Settings;
		config::OverlaySettings s_Overlay;   // this file's own copy for EnqueueOverlayWrite()

		void EnsureConfigLoaded()
		{
			const uint64_t ulGeneration = config::ConfigGeneration();
			if ( s_bConfigLoaded && ulGeneration == s_ulLoadedGeneration )
				return;
			s_Settings = config::ResolvedSettings();
			s_Overlay = config::LoadGlobal().overlay;
			s_ulLoadedGeneration = ulGeneration;
			s_bConfigLoaded = true;
			g_bClipboardSyncEnabled.store( s_Settings.system.clipboard_sync, std::memory_order_relaxed );
			wlserver_set_caps_lock_mode( ParseCapsLockMode( s_Settings.system.caps_lock ) );
		}

		// In KeyboardShape's order.
		constexpr const char *kKeyboardShapeKeys[] = { "auto", "ansi", "iso" };
		const ui::Option kKeyboardShapeOptions[] = { { 0, "Auto" }, { 1, "ANSI" }, { 2, "ISO" } };

		// In CapsLockMode's order.
		constexpr const char *kCapsLockKeys[] = { "normal", "sync", "disabled" };
		const ui::Option kCapsLockOptions[] = {
			{ 0, "Normal" }, { 1, "Sync with system" }, { 2, "Disable state toggle" } };

		int CapsLockIndex()
		{
			EnsureConfigLoaded();
			return int( ParseCapsLockMode( s_Settings.system.caps_lock ) );
		}
	}

	const KeyboardLayoutData &CurrentKeyboardLayout()
	{
		static KeyboardLayoutData s_Data;
		static xkb_keymap *s_pKeymap = nullptr;
		static uint32_t s_uGroup = 0;

		EnsureConfigLoaded();
		// The keymap is made once at the start and never changes; the active layout is the only thing
		// read across threads, and a value that is one frame old does no harm.
		const uint32_t uGroup = wlserver_keyboard_layout_index();
		if ( s_pKeymap != wlserver.keymap_normal || s_uGroup != uGroup )
		{
			s_pKeymap = wlserver.keymap_normal;
			s_uGroup = uGroup;
			s_Data = ReadKeyboardLayout( s_pKeymap, s_uGroup );
		}
		s_Data.bIso = KeyboardIsIso( ParseKeyboardShape( s_Overlay.keyboard_shape ), std::getenv( "XKB_DEFAULT_LAYOUT" ) );
		return s_Data;
	}

	void PanelSystem_SeedFromConfig()
	{
		EnsureConfigLoaded();
	}

	void PanelSystem_RegisterArea( ui::Registry &reg )
	{
		// Registration is the earliest moment this file runs in a process
		// (Shell.cpp's RegisterAll(), the first time the registry is
		// built), so seed the runtime flag here too -- see
		// PanelSystem_SeedFromConfig()'s comment in the header for the
		// startup call that covers the time before the shell is first
		// opened.
		EnsureConfigLoaded();

		ui::Area &a = reg.Add( "system.general", "System", ui::Section::System );
		a.Picture( ui::PictureKind::Live, true );
		a.Keywords( "system clipboard copy paste sync host keyboard caps lock capslock" );
		a.Summary( []
			{
				// The usual sentence, or why the clipboard is not shared although it should be.
				if ( g_bClipboardSyncEnabled.load( std::memory_order_relaxed ) && ClipboardSyncStatus() == "none" )
					return std::string( "This desktop does not let the clipboard be shared" );
				return std::string( "Clipboard and keyboard" );
			} );

		a.Card( "", { "system.clipboard_sync", "system.caps_lock", "system.keyboard_shape" } );

		a.Group( "Clipboard" );

		a.Switch( "system.clipboard_sync", "Clipboard sync",
			ui::AnyBind::Of<bool>(
				[]
				{
					EnsureConfigLoaded();
					return s_Settings.system.clipboard_sync;
				},
				[]( bool b )
				{
					EnsureConfigLoaded();
					s_Settings.system.clipboard_sync = b;
					// Runtime flag first (the backends read it on their next
					// event), then the routed write so it survives a restart.
					g_bClipboardSyncEnabled.store( b, std::memory_order_relaxed );
					config::EnqueueRoutedWrite( s_Settings );
				} ) )
			.Brief( "Copy between game and desktop" )
			.Short( "Copy and paste between games and your desktop, both ways. Off: only between "
			        "games." )
			.Help( "Shares the clipboard between games running here and the rest of your desktop, "
			       "both ways. Off stops text crossing in either direction; copying and pasting "
			       "between games still works." )
			.Default( config::SystemSettings{}.clipboard_sync )
			.Keywords( "clipboard copy paste sync host" );

		a.Group( "Keyboard" );

		a.Choice( "system.caps_lock", "Caps Lock behavior",
			ui::AnyBind::Of<int>(
				[]{ return CapsLockIndex(); },
				[]( int n )
				{
					EnsureConfigLoaded();
					s_Settings.system.caps_lock = kCapsLockKeys[ std::clamp( n, 0, 2 ) ];
					wlserver_set_caps_lock_mode( ParseCapsLockMode( s_Settings.system.caps_lock ) );
					config::EnqueueRoutedWrite( s_Settings );
				} ),
			kCapsLockOptions, std::size( kCapsLockOptions ) )
			.Brief( "What the key does in games" )
			.Short( "Sync with system follows your desktop's Caps Lock. Disable state toggle: games "
			        "see the key, but capitals never turn on." )
			.Help( "Sync with system: always matches your desktop's Caps Lock. Disable state toggle: "
			       "games still see the key, so you can bind it, but it never turns on capital letters." )
			.Dropdown()
			.FromSettings( []( const config::Settings &s )
			{
				const auto it = std::find( std::begin( kCapsLockKeys ), std::end( kCapsLockKeys ), s.system.caps_lock );
				return ui::Value{ it == std::end( kCapsLockKeys ) ? 0 : (int)( it - std::begin( kCapsLockKeys ) ) };
			} )
			.Default( 0 )
			.Keywords( "caps lock capslock capital uppercase keyboard sync" );

		// Global like the keybinds it is shown with (global.json, overlay.keyboard_shape).
		a.Choice( "system.keyboard_shape", "Keyboard shape",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return int( ParseKeyboardShape( s_Overlay.keyboard_shape ) ); },
				[]( int n )
				{
					EnsureConfigLoaded();
					s_Overlay.keyboard_shape = kKeyboardShapeKeys[ std::clamp( n, 0, 2 ) ];
					config::EnqueueOverlayWrite( s_Overlay );
				} ),
			kKeyboardShapeOptions, std::size( kKeyboardShapeOptions ) )
			.Picture( ui::PictureKind::Keyboard )
			.Brief( "For the picture under Keybinds" )
			.Help( "The shape of the keyboard picture under Keybinds. What stands on the keys always "
			       "comes from the keyboard layout of your system. The shape of the keyboard itself is "
			       "not known to the system: Auto takes the usual one for your layout. ANSI has a flat "
			       "Enter key, ISO a tall one and one more key beside the left Shift." )
			.Key( "overlay.keyboard_shape" )
			.Default( 0 )
			.Keywords( "keyboard shape ansi iso layout enter key picture qwerty qwertz" );

		reg.Report( []( ui::Area &a )
		{
			a.Facts( "system.clipboard_status", "Clipboard",
				[]{
					const std::string s = ClipboardSyncStatus();
					return std::string( !g_bClipboardSyncEnabled.load( std::memory_order_relaxed ) ? "off"
						: s == "none" ? "not possible here" : s.starts_with( "inert" ) ? "no desktop" : "in sync" );
				} )
				.Live( "now", []{ return ui::Fact{ "shared through", ClipboardSyncStatus() }; } )
				.Brief( "Whether it works on this desktop" )
				.Short( "How the clipboard is shared, or why it is not." )
				.Help( "Which protocol clipboard sync with the host is actually using, or why it "
				       "isn't syncing at all. Read-only, nothing here can be changed." )
				.Keywords( "clipboard protocol status ext_data_control zwlr wl_data_device sdl" );
		} );
	}
}
