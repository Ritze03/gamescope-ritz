// "Ultra low latency" (Display > General, gamescope.ultra_low_latency): while it is on, everything
// Gamescope-Ritz draws on or over the game acts as off, FSR and NIS act as Linear and both low-latency
// switches act as on. No stored value changes, so off brings everything back: config::UltraLowLatency()
// is asked where a setting is handed to what does the work. superdoc/features/display-general.md
#pragma once

#include "Config/ConfigManager.h"
#include "UI/Registry.h"
#include "UI/Shell.h"

namespace gamescope
{
	// The line at the top of a page whose feature is held off, with the way to the switch. pszId: the
	// row's id; fnOn: the feature is switched on, which is also when its lamp may be lit.
	// pszInstead: the page goes on with something else, and this says with what (it has no lamp then).
	inline void HeldOffByUltra( ui::Area &a, const char *pszId, std::function<bool()> fnOn, const char *pszInstead = nullptr )
	{
		if ( !pszInstead )
			a.OnState( [ fnOn ]{ return fnOn() && !config::UltraLowLatency(); } );
		a.Card( "", { pszId } ).Wide();
		a.Group( "Ultra low latency" );
		a.Action( pszId, "Held off by Ultra low latency", "Open", []{ ui::shell::RequestArea( "display.ultra_low_latency" ); } )
			.ShownWhen( [ fnOn ]{ return fnOn() && config::UltraLowLatency(); } )
			.LeadsTo( "display.ultra_low_latency" )
			.HideFromPalette()
			.Brief( pszInstead ? pszInstead : "Your settings here are kept and can be changed" )
			.Short( ( std::string( "Ultra low latency is on, so " ) + ( pszInstead ? pszInstead : "this does not run" ) + ". Everything here is kept and works again as soon as you switch it off in Display > General." ).c_str() )
			.Help( ( std::string( "Ultra low latency is on, so " ) + ( pszInstead ? pszInstead : "this does not run" ) + " right now. Your settings on this page are kept and can be changed; they "
			       "work again as soon as you switch it off in Display > General." ).c_str() );
	}
}
