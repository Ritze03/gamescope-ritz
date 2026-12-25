// What stands on the keys of the session's keyboard, for the keyboard picture of the Keybinds
// page. The labels come from the xkb keymap, so every layout works without a list of layouts here.
// superdoc/features/keybinds.md, "The keyboard picture".
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <xkbcommon/xkbcommon.h>

namespace gamescope
{
	enum class KeyboardShape { Auto, Ansi, Iso };

	KeyboardShape ParseKeyboardShape( std::string_view s ); // anything unknown: Auto

	// Nothing tells the shape of the keyboard itself: Auto takes the usual one for the first layout of
	// an XKB_DEFAULT_LAYOUT like "de,us" (nullptr or "" = "us", as xkb does).
	bool KeyboardIsIso( KeyboardShape eShape, const char *pszLayouts );

	struct KeyboardKey
	{
		const char  *pszName;   // xkb's name of the position: "TLDE", "AE01", "AD01", "LSGT", ...
		std::string  sLabel;    // what stands on it: "Q", "Ü", "´"
		xkb_keysym_t uSym;      // its first symbol, what a chord names (XKB_KEY_NoSymbol: nothing on it)
	};

	struct KeyboardLayoutData
	{
		std::string              sName;       // "German"
		std::vector<KeyboardKey> vecKeys;     // the keys whose label depends on the layout
		bool                     bIso = false;

		const KeyboardKey *Find( std::string_view svName ) const;
	};

	KeyboardLayoutData ReadKeyboardLayout( xkb_keymap *pKeymap, xkb_layout_index_t uGroup );

	// The session's own keyboard: the keymap the keybinds are matched with, its active layout and the
	// setting Keyboard shape. Compositor thread; built again only when one of them changes.
	const KeyboardLayoutData &CurrentKeyboardLayout(); // Overlay/PanelSystem.cpp
}
