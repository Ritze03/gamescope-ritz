#include "CapsLock.h"

#include <cstdlib>
#include <regex>

namespace gamescope
{
	CapsLockMode ParseCapsLockMode( std::string_view sValue )
	{
		if ( sValue == "sync" )
			return CapsLockMode::Sync;
		if ( sValue == "disabled" )
			return CapsLockMode::Disabled;
		return CapsLockMode::Normal;
	}

	bool CapsLockNeedsNoLockKeymap( CapsLockMode eMode, std::optional<bool> obHost )
	{
		return eMode == CapsLockMode::Disabled || ( eMode == CapsLockMode::Sync && obHost.has_value() );
	}

	bool CapsLockLocked( CapsLockMode eMode, std::optional<bool> obHost, bool bCurrent )
	{
		switch ( eMode )
		{
			case CapsLockMode::Disabled: return false;
			case CapsLockMode::Sync:     return obHost.value_or( bCurrent );
			default:                     return bCurrent;
		}
	}

	std::string StripCapsLockActions( std::string_view sKeymap )
	{
		// An action is `LockMods(modifiers=Shift+Lock,affect=unlock)`, in an
		// `interpret` block or in a key's own `actions[...]`.
		static const std::regex s_Action( "(LockMods|LatchMods|SetMods)\\(([^)]*)\\)" );
		static const std::regex s_Lock( "((?:modifiers|mods)\\s*=\\s*)([A-Za-z0-9_+ ]+)" );

		std::string sOut;
		const char *pLast = sKeymap.data();
		const char *pEnd = sKeymap.data() + sKeymap.size();
		for ( std::cregex_iterator it( pLast, pEnd, s_Action ), end; it != end; ++it )
		{
			const std::string sArgs = ( *it )[ 2 ].str();
			std::smatch mods;
			if ( !std::regex_search( sArgs, mods, s_Lock ) )
				continue;

			std::string sKept;
			bool bHadLock = false;
			const std::string sList = mods[ 2 ].str() + "+";
			for ( size_t nStart = 0, nPlus; ( nPlus = sList.find( '+', nStart ) ) != std::string::npos; nStart = nPlus + 1 )
			{
				std::string sMod = sList.substr( nStart, nPlus - nStart );
				std::erase( sMod, ' ' );
				if ( sMod == "Lock" )
					bHadLock = true;
				else
					sKept += ( sKept.empty() ? "" : "+" ) + sMod;
			}
			if ( !bHadLock )
				continue;

			sOut.append( pLast, ( *it )[ 0 ].first );
			if ( sKept.empty() )
				sOut += "NoAction()";
			else
				sOut += ( *it )[ 1 ].str() + "(" + mods.prefix().str() + mods[ 1 ].str() + sKept + mods.suffix().str() + ")";
			pLast = ( *it )[ 0 ].second;
		}
		sOut.append( pLast, pEnd );
		return sOut;
	}

	xkb_keymap *CreateNoCapsLockKeymap( xkb_context *pContext, xkb_keymap *pKeymap )
	{
		char *pszText = xkb_keymap_get_as_string( pKeymap, XKB_KEYMAP_FORMAT_TEXT_V1 );
		if ( !pszText )
			return nullptr;
		const std::string sText = StripCapsLockActions( pszText );
		free( pszText );
		return xkb_keymap_new_from_string( pContext, sText.c_str(), XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS );
	}
}
