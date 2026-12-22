// "Caps Lock behavior" (CapsLock.h), checked against the system's real
// xkeyboard-config layouts.
#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <string>

#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "CapsLock.h"

using namespace gamescope;

namespace
{
	struct Keyboard
	{
		xkb_context *pContext = xkb_context_new( XKB_CONTEXT_NO_FLAGS );
		xkb_keymap *pNormal = nullptr;
		xkb_keymap *pNoLock = nullptr;

		Keyboard( const char *pszLayout, const char *pszOptions )
		{
			const xkb_rule_names names{ "evdev", "pc105", pszLayout, "", pszOptions };
			pNormal = xkb_keymap_new_from_names( pContext, &names, XKB_KEYMAP_COMPILE_NO_FLAGS );
			REQUIRE( pNormal );
			pNoLock = CreateNoCapsLockKeymap( pContext, pNormal );
			REQUIRE( pNoLock );
		}
		~Keyboard()
		{
			xkb_keymap_unref( pNoLock );
			xkb_keymap_unref( pNormal );
			xkb_context_unref( pContext );
		}
	};

	struct State
	{
		xkb_state *p;
		explicit State( xkb_keymap *pKeymap ) : p( xkb_state_new( pKeymap ) ) {}
		~State() { xkb_state_unref( p ); }

		void Down( uint32_t uKey ) { xkb_state_update_key( p, uKey + 8, XKB_KEY_DOWN ); }
		void Up( uint32_t uKey ) { xkb_state_update_key( p, uKey + 8, XKB_KEY_UP ); }
		void Tap( uint32_t uKey ) { Down( uKey ); Up( uKey ); }
		xkb_keysym_t Sym( uint32_t uKey ) { return xkb_state_key_get_one_sym( p, uKey + 8 ); }
		std::string Text( uint32_t uKey )
		{
			char sz[ 16 ] = {};
			xkb_state_key_get_utf8( p, uKey + 8, sz, sizeof( sz ) );
			return sz;
		}
		bool Mod( const char *pszName, xkb_state_component eWhich = XKB_STATE_MODS_LOCKED )
		{
			return xkb_state_mod_name_is_active( p, pszName, eWhich ) > 0;
		}
	};
}

TEST_CASE( "caps lock: the stripped keymap never locks and keeps the key", "[caps_lock]" )
{
	for ( const char *pszLayout : { "us", "de", "fr" } )
		for ( const char *pszOptions : { "", "caps:escape", "ctrl:nocaps", "shift:both_capslock", "grp:caps_toggle",
		                                 "caps:swapescape", "lv3:caps_switch_capslock_with_ctrl" } )
		{
			INFO( pszLayout << " " << pszOptions );
			Keyboard kb( pszLayout, pszOptions );
			State normal( kb.pNormal );
			State nolock( kb.pNoLock );

			// Same symbols on every key and level.
			REQUIRE( xkb_keymap_max_keycode( kb.pNormal ) == xkb_keymap_max_keycode( kb.pNoLock ) );
			for ( xkb_keycode_t uCode = xkb_keymap_min_keycode( kb.pNormal ); uCode <= xkb_keymap_max_keycode( kb.pNormal ); uCode++ )
				for ( xkb_layout_index_t l = 0; l < xkb_keymap_num_layouts_for_key( kb.pNormal, uCode ); l++ )
					for ( xkb_level_index_t v = 0; v < xkb_keymap_num_levels_for_key( kb.pNormal, uCode, l ); v++ )
					{
						const xkb_keysym_t *pA = nullptr, *pB = nullptr;
						const int nA = xkb_keymap_key_get_syms_by_level( kb.pNormal, uCode, l, v, &pA );
						REQUIRE( nA == xkb_keymap_key_get_syms_by_level( kb.pNoLock, uCode, l, v, &pB ) );
						for ( int i = 0; i < nA; i++ )
							REQUIRE( pA[ i ] == pB[ i ] );
					}

			REQUIRE( nolock.Sym( KEY_CAPSLOCK ) == normal.Sym( KEY_CAPSLOCK ) );
			for ( uint32_t uKey : { KEY_CAPSLOCK, KEY_LEFTCTRL } )
			{
				nolock.Tap( uKey );
				REQUIRE_FALSE( nolock.Mod( XKB_MOD_NAME_CAPS, XKB_STATE_MODS_EFFECTIVE ) );
			}
			// Held Caps with Shift, then both Shifts.
			nolock.Down( KEY_LEFTSHIFT ); nolock.Tap( KEY_CAPSLOCK ); nolock.Up( KEY_LEFTSHIFT );
			nolock.Down( KEY_LEFTSHIFT ); nolock.Tap( KEY_RIGHTSHIFT ); nolock.Up( KEY_LEFTSHIFT );
			REQUIRE_FALSE( nolock.Mod( XKB_MOD_NAME_CAPS, XKB_STATE_MODS_EFFECTIVE ) );

			// grp:caps_toggle switches the layout group; a letter is all we check.
			REQUIRE( nolock.Text( KEY_D ) == "d" );
			nolock.Down( KEY_LEFTSHIFT );
			REQUIRE( nolock.Text( KEY_D ) == "D" );
			nolock.Up( KEY_LEFTSHIFT );

			nolock.Tap( KEY_NUMLOCK );
			REQUIRE( nolock.Mod( XKB_MOD_NAME_NUM ) );
		}
}

TEST_CASE( "caps lock: the normal keymap still locks, and remaps survive", "[caps_lock]" )
{
	Keyboard us( "us", "" );
	State normal( us.pNormal );
	normal.Tap( KEY_CAPSLOCK );
	REQUIRE( normal.Mod( XKB_MOD_NAME_CAPS ) );
	REQUIRE( normal.Text( KEY_D ) == "D" );
	State nolock( us.pNoLock );
	REQUIRE( nolock.Sym( KEY_CAPSLOCK ) == XKB_KEY_Caps_Lock );

	Keyboard both( "us", "shift:both_capslock" );
	State bothNormal( both.pNormal );
	bothNormal.Down( KEY_LEFTSHIFT ); bothNormal.Tap( KEY_RIGHTSHIFT ); bothNormal.Up( KEY_LEFTSHIFT );
	REQUIRE( bothNormal.Mod( XKB_MOD_NAME_CAPS ) );

	Keyboard escape( "us", "caps:escape" );
	REQUIRE( State( escape.pNoLock ).Sym( KEY_CAPSLOCK ) == XKB_KEY_Escape );
	Keyboard ctrl( "de", "ctrl:nocaps" );
	State ctrlState( ctrl.pNoLock );
	ctrlState.Down( KEY_CAPSLOCK );
	REQUIRE( ctrlState.Mod( XKB_MOD_NAME_CTRL, XKB_STATE_MODS_DEPRESSED ) );

	Keyboard de( "de", "" );
	State deState( de.pNoLock );
	deState.Down( KEY_RIGHTALT );
	REQUIRE( deState.Text( KEY_Q ) == "@" );
}

TEST_CASE( "caps lock: action rewriting", "[caps_lock]" )
{
	REQUIRE( StripCapsLockActions( "action= LockMods(modifiers=Lock);" ) == "action= NoAction();" );
	REQUIRE( StripCapsLockActions( "LockMods(modifiers=Lock,affect=unlock)" ) == "NoAction()" );
	REQUIRE( StripCapsLockActions( "SetMods(modifiers=Shift+Lock,clearLocks)" ) == "SetMods(modifiers=Shift,clearLocks)" );
	const std::string sOther = "[ SetMods(modifiers=LevelThree), LockMods(modifiers=NumLock) ] LockMods(modifiers=ScrollLock)";
	REQUIRE( StripCapsLockActions( sOther ) == sOther );
}

TEST_CASE( "caps lock: parsing and which state each mode wants", "[caps_lock]" )
{
	REQUIRE( ParseCapsLockMode( "normal" ) == CapsLockMode::Normal );
	REQUIRE( ParseCapsLockMode( "sync" ) == CapsLockMode::Sync );
	REQUIRE( ParseCapsLockMode( "disabled" ) == CapsLockMode::Disabled );
	REQUIRE( ParseCapsLockMode( "off" ) == CapsLockMode::Normal );

	const std::optional<bool> noHost, on{ true }, off{ false };
	REQUIRE_FALSE( CapsLockNeedsNoLockKeymap( CapsLockMode::Normal, on ) );
	REQUIRE_FALSE( CapsLockNeedsNoLockKeymap( CapsLockMode::Sync, noHost ) );
	REQUIRE( CapsLockNeedsNoLockKeymap( CapsLockMode::Sync, off ) );
	REQUIRE( CapsLockNeedsNoLockKeymap( CapsLockMode::Disabled, noHost ) );

	for ( bool bCurrent : { false, true } )
	{
		REQUIRE( CapsLockLocked( CapsLockMode::Normal, on, bCurrent ) == bCurrent );
		REQUIRE( CapsLockLocked( CapsLockMode::Sync, on, bCurrent ) );
		REQUIRE_FALSE( CapsLockLocked( CapsLockMode::Sync, off, bCurrent ) );
		REQUIRE( CapsLockLocked( CapsLockMode::Sync, noHost, bCurrent ) == bCurrent );
		REQUIRE_FALSE( CapsLockLocked( CapsLockMode::Disabled, on, bCurrent ) );
	}
}

// wlserver sets the synced bit with xkb_state_update_mask() on a state that
// wlserver_key() keeps feeding with xkb_state_update_key().
TEST_CASE( "caps lock: a synced lock survives key events and leaves modifiers alone", "[caps_lock]" )
{
	Keyboard us( "us", "" );
	State state( us.pNoLock );
	const xkb_mod_mask_t uCaps = 1u << xkb_keymap_mod_get_index( us.pNoLock, XKB_MOD_NAME_CAPS );
	const auto Lock = [&]( bool bOn )
	{
		xkb_state_update_mask( state.p, xkb_state_serialize_mods( state.p, XKB_STATE_MODS_DEPRESSED ), 0,
			( xkb_state_serialize_mods( state.p, XKB_STATE_MODS_LOCKED ) & ~uCaps ) | ( bOn ? uCaps : 0 ), 0, 0, 0 );
	};

	state.Tap( KEY_NUMLOCK );
	state.Down( KEY_LEFTSHIFT );
	Lock( true );
	state.Up( KEY_LEFTSHIFT );
	REQUIRE_FALSE( state.Mod( XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE ) );
	state.Tap( KEY_CAPSLOCK );
	REQUIRE( state.Text( KEY_D ) == "D" );
	REQUIRE( state.Mod( XKB_MOD_NAME_NUM ) );
	Lock( false );
	state.Tap( KEY_CAPSLOCK );
	REQUIRE( state.Text( KEY_D ) == "d" );
	REQUIRE( state.Mod( XKB_MOD_NAME_NUM ) );
}
