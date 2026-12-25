#include "KeyboardLayout.h"

#include <iterator>

namespace gamescope
{
	namespace
	{
		constexpr const char *kKeys[] = {
			"TLDE", "AE01", "AE02", "AE03", "AE04", "AE05", "AE06", "AE07", "AE08", "AE09", "AE10", "AE11", "AE12",
			"AD01", "AD02", "AD03", "AD04", "AD05", "AD06", "AD07", "AD08", "AD09", "AD10", "AD11", "AD12",
			"AC01", "AC02", "AC03", "AC04", "AC05", "AC06", "AC07", "AC08", "AC09", "AC10", "AC11", "BKSL",
			"LSGT", "AB01", "AB02", "AB03", "AB04", "AB05", "AB06", "AB07", "AB08", "AB09", "AB10",
		};

		// xkb has no text for a dead key: its accent alone.
		constexpr struct { xkb_keysym_t uSym; const char *pszText; } kDead[] = {
			{ XKB_KEY_dead_grave, "`" }, { XKB_KEY_dead_acute, "´" }, { XKB_KEY_dead_circumflex, "^" },
			{ XKB_KEY_dead_tilde, "~" }, { XKB_KEY_dead_diaeresis, "¨" }, { XKB_KEY_dead_cedilla, "¸" },
			{ XKB_KEY_dead_caron, "ˇ" }, { XKB_KEY_dead_abovering, "°" }, { XKB_KEY_dead_ogonek, "˛" },
			{ XKB_KEY_dead_doubleacute, "˝" }, { XKB_KEY_dead_macron, "¯" }, { XKB_KEY_dead_breve, "˘" },
			{ XKB_KEY_dead_abovedot, "˙" },
		};

		std::string Label( xkb_keysym_t uSym, bool bNumberRow )
		{
			for ( const auto &d : kDead )
				if ( d.uSym == uSym )
					return d.pszText;
			char sz[ 64 ] = {};
			// The number row keeps its case: a French "é" is not an "É" on the key.
			if ( xkb_keysym_to_utf8( bNumberRow ? uSym : xkb_keysym_to_upper( uSym ), sz, sizeof( sz ) ) > 1 )
				return sz;
			return {};
		}
	}

	KeyboardShape ParseKeyboardShape( std::string_view s )
	{
		return s == "ansi" ? KeyboardShape::Ansi : s == "iso" ? KeyboardShape::Iso : KeyboardShape::Auto;
	}

	bool KeyboardIsIso( KeyboardShape eShape, const char *pszLayouts )
	{
		if ( eShape != KeyboardShape::Auto )
			return eShape == KeyboardShape::Iso;
		std::string_view sv = pszLayouts && *pszLayouts ? pszLayouts : "us";
		sv = sv.substr( 0, sv.find_first_of( ",(" ) );
		for ( const char *psz : { "", "us", "pl", "kr", "cn", "th", "il" } )
			if ( sv == psz )
				return false;
		return true;
	}

	const KeyboardKey *KeyboardLayoutData::Find( std::string_view svName ) const
	{
		for ( const KeyboardKey &k : vecKeys )
			if ( svName == k.pszName )
				return &k;
		return nullptr;
	}

	KeyboardLayoutData ReadKeyboardLayout( xkb_keymap *pKeymap, xkb_layout_index_t uGroup )
	{
		KeyboardLayoutData d;
		if ( !pKeymap )
			return d;
		if ( const char *psz = xkb_keymap_layout_get_name( pKeymap, uGroup ) )
			d.sName = psz;
		d.vecKeys.reserve( std::size( kKeys ) );
		for ( const char *pszKey : kKeys )
		{
			KeyboardKey k{ pszKey, {}, XKB_KEY_NoSymbol };
			const xkb_keycode_t uCode = xkb_keymap_key_by_name( pKeymap, pszKey );
			const xkb_layout_index_t uLayouts = uCode != XKB_KEYCODE_INVALID ? xkb_keymap_num_layouts_for_key( pKeymap, uCode ) : 0;
			const xkb_keysym_t *pSyms = nullptr;
			if ( uLayouts && xkb_keymap_key_get_syms_by_level( pKeymap, uCode, uGroup % uLayouts, 0, &pSyms ) > 0 )
			{
				k.uSym = pSyms[ 0 ];
				k.sLabel = Label( k.uSym, pszKey[ 0 ] == 'A' && pszKey[ 1 ] == 'E' );
			}
			d.vecKeys.push_back( std::move( k ) );
		}
		return d;
	}
}
