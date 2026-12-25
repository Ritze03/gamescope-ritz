// The Steam Overlay area (id setup.steam_overlay) -- see PanelSteamOverlay.h and
// superdoc/features/steam-overlay.md.
#include "PanelSteamOverlay.h"

#include <string>

#include "SteamOverlay.h"
#include "UI/Registry.h"

namespace gamescope
{
	void PanelSteamOverlay_RegisterArea( ui::Registry &reg )
	{
		ui::Area &a = reg.Add( "setup.steam_overlay", "Steam Overlay", ui::Section::Setup );
		a.Picture( ui::PictureKind::Live, true );
		a.MainSwitch( "overlay.steam_overlay_control" );

		a.Keywords( "steam overlay dummy window shift tab lag notifications control enable" );
		a.Summary( []{ return std::string( SteamOverlay_Control() ? "A window of its own carries the Steam overlay" : "The Steam overlay stays inside the game" ); } );

		// Limitation note, always visible so it is read BEFORE control is turned on. The
		// user asked for the GUI text to say what does not work but NOT why. The why (owner's
		// words): gamescope hooks the game's Vulkan chain first and Steam's layer comes after
		// it, so the game concludes the Steam overlay is not reachable. Technically it is not
		// (for the game), but the overlay can still be shown (dummy window) and joining and
		// inviting friends works. See superdoc/features/steam-overlay.md "Known limits".
		a.Note( "steam_overlay.limits", "Good to know",
		        []{ return std::string( "With Steam overlay control on, in-game shops and links that should open "
		                                "in the Steam overlay do not work. Joining and inviting friends does." ); } )
			.FullWidth()
			.Lines( 2 )
			.Help( "With Steam overlay control on, things a game wants to open inside the Steam overlay, "
			       "such as in-game shops, store pages and links, do not work. The overlay can still be "
			       "shown, and joining and inviting friends works. Read-only." );

		// Global, never per profile: the config keys name the global.json fields
		// (overlay.*), so the per-profile dot and "Reset to inherited" leave the rows Plain.
		a.Switch( "overlay.steam_overlay_control", "Steam overlay control",
			ui::AnyBind::Of<bool>(
				[]{ return SteamOverlay_Control(); },
				[]( bool b ) { SteamOverlay_SetControl( b ); } ) )
			.Key( "overlay.steam_overlay_control" )
			.StatusWhen( []{ return SteamOverlay_Control() != SteamOverlay_ControlAtLaunch()
			                         ? std::string( "Restart to apply" ) : std::string(); } )
			.Brief( "Shows it in a window of its own" )
			.Short( "Shows Steam's overlay in a window of its own above the game. Shops and links "
			        "that open in the overlay do not work then. Counts from the next start." )
			.Help( "On: Gamescope-Ritz shows Steam's overlay in its own window above the game, "
			       "instead of Steam loading it into the game. Off keeps the usual behaviour, with "
			       "the overlay inside the game. Applies on the next launch. In-game shops and links "
			       "that open in the Steam overlay do not work while it is on." )
			.Default( false )
			.Keywords( "steam overlay control dummy window inside game lag restart shop store links in-game" );

		a.Switch( "overlay.steam_overlay_enabled", "Enable Steam Overlay",
			ui::AnyBind::Of<bool>(
				[]{ return SteamOverlay_Enabled(); },
				[]( bool b ) { SteamOverlay_SetEnabled( b ); } ) )
			.Key( "overlay.steam_overlay_enabled" )
			.ShownWhen( []{ return SteamOverlay_Control(); } )
			.Brief( "Off and on while the game runs" )
			.Help( "Turns the Steam overlay off and on while the game keeps running." )
			.Default( true )
			.Keywords( "steam overlay enable disable on off shift tab" );
	}
}
