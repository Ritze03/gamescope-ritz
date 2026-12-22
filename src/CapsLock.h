// "Caps Lock behavior" (system.caps_lock) -- the parts with no compositor in
// them, so tests/test_caps_lock.cpp can reach them. wlserver.cpp applies them.
// See superdoc/features/caps-lock.md.
#pragma once

#include <optional>
#include <string>
#include <string_view>

#include <xkbcommon/xkbcommon.h>

namespace gamescope
{
	// The order is the dropdown's order.
	enum class CapsLockMode { Normal, Sync, Disabled };

	// The config strings; anything else is Normal.
	CapsLockMode ParseCapsLockMode( std::string_view sValue );

	// obHost: what the host desktop last reported, or nothing where there is no
	// host to report (embedded, headless, OpenVR) -- Sync is Normal there.
	// True when the key itself must not be able to lock anything.
	bool CapsLockNeedsNoLockKeymap( CapsLockMode eMode, std::optional<bool> obHost );

	// Whether Caps Lock is on inside gamescope after a mode change or a host
	// report, given whether it is on now. Key presses are the keymap's job.
	bool CapsLockLocked( CapsLockMode eMode, std::optional<bool> obHost, bool bCurrent );

	// Keymap text with every Lock action on the Lock modifier taken out.
	// Keycodes, keysyms, types, levels and the modifier map are untouched.
	std::string StripCapsLockActions( std::string_view sKeymap );

	// pKeymap compiled again from the stripped text; nullptr if that fails.
	xkb_keymap *CreateNoCapsLockKeymap( xkb_context *pContext, xkb_keymap *pKeymap );
}
