// The labels of the keyboard picture (src/KeyboardLayout.h), read from the system's xkb tables.
#include <catch2/catch_test_macros.hpp>

#include "KeyboardLayout.h"

using namespace gamescope;

namespace
{
	KeyboardLayoutData Read( const char *pszLayout, uint32_t uGroup = 0 )
	{
		xkb_context *pCtx = xkb_context_new( XKB_CONTEXT_NO_FLAGS );
		xkb_rule_names names{};
		names.layout = pszLayout;
		xkb_keymap *pKeymap = xkb_keymap_new_from_names( pCtx, &names, XKB_KEYMAP_COMPILE_NO_FLAGS );
		REQUIRE( pKeymap );
		KeyboardLayoutData d = ReadKeyboardLayout( pKeymap, uGroup );
		xkb_keymap_unref( pKeymap );
		xkb_context_unref( pCtx );
		return d;
	}
}

TEST_CASE( "keyboard layout: the labels follow the layout", "[keybinds]" )
{
	const KeyboardLayoutData us = Read( "us" ), de = Read( "de" ), fr = Read( "fr" );
	CHECK( us.sName == "English (US)" );
	CHECK( us.Find( "AD06" )->sLabel == "Y" );
	CHECK( us.Find( "AE11" )->sLabel == "-" );
	CHECK( de.sName == "German" );
	CHECK( de.Find( "AD06" )->sLabel == "Z" );
	CHECK( de.Find( "AD06" )->uSym == XKB_KEY_z );
	CHECK( de.Find( "AD11" )->sLabel == "Ü" );
	CHECK( de.Find( "AE12" )->sLabel == "´" );   // a dead key shows its accent
	CHECK( fr.Find( "AD01" )->sLabel == "A" );
	CHECK( fr.Find( "AE02" )->sLabel == "é" );   // the number row keeps its case
	// The active layout of several.
	const KeyboardLayoutData both = Read( "us,de", 1 );
	CHECK( both.sName == "German" );
	CHECK( both.Find( "AD06" )->sLabel == "Z" );
	CHECK( us.Find( "nope" ) == nullptr );
	CHECK( ReadKeyboardLayout( nullptr, 0 ).vecKeys.empty() );
}

TEST_CASE( "keyboard layout: the shape", "[keybinds]" )
{
	using enum KeyboardShape;
	CHECK_FALSE( KeyboardIsIso( Auto, nullptr ) );
	CHECK_FALSE( KeyboardIsIso( Auto, "" ) );
	CHECK_FALSE( KeyboardIsIso( Auto, "us,de" ) );
	CHECK( KeyboardIsIso( Auto, "de,us" ) );
	CHECK( KeyboardIsIso( Auto, "gb" ) );
	CHECK_FALSE( KeyboardIsIso( Ansi, "de" ) );
	CHECK( KeyboardIsIso( Iso, "us" ) );
	CHECK( ParseKeyboardShape( "iso" ) == Iso );
	CHECK( ParseKeyboardShape( "round" ) == Auto );
}
