// Unit tests for MouseLog.h: the pure part of `ritz_mouse_log`
// (superdoc/features/mouse-motion-log.md): the three line formats and the argument parsing.
#include <catch2/catch_test_macros.hpp>

#include <string>

#include "MouseLog.h"

TEST_CASE( "mouse log: the three line formats are exact", "[mouse_log]" )
{
	char sz[ 256 ];
	mouselog::FormatMotion( sz, sizeof( sz ), 123456789012ull, 3.0, -1.0, 3.0, -1.0, true, false, 123456789ull );
	CHECK( std::string( sz ) == "m 123456789012 3.000000 -1.000000 3.000000 -1.000000 1 0 123456789\n" );
	mouselog::FormatFrame( sz, sizeof( sz ), 123456999999ull, 4711ull, 123456900000ull );
	CHECK( std::string( sz ) == "f 123456999999 4711 123456900000\n" );
	mouselog::FormatPaint( sz, sizeof( sz ), 123457000000ull, 4711ull, 123457100000ull );
	CHECK( std::string( sz ) == "p 123457000000 4711 123457100000\n" );
}

TEST_CASE( "mouse log: the seconds argument", "[mouse_log]" )
{
	CHECK( mouselog::ParseSeconds( "", false ).seconds == 60 );
	CHECK( mouselog::ParseSeconds( "", false ).ok );
	CHECK( mouselog::ParseSeconds( "0", true ).seconds == 0 );
	CHECK( mouselog::ParseSeconds( "1", true ).seconds == 1 );
	CHECK( mouselog::ParseSeconds( "3600", true ).seconds == 3600 );
	CHECK( !mouselog::ParseSeconds( "3601", true ).ok );
	CHECK( !mouselog::ParseSeconds( "-5", true ).ok );
	CHECK( !mouselog::ParseSeconds( "abc", true ).ok );
	CHECK( !mouselog::ParseSeconds( "", true ).ok );
	CHECK( !mouselog::ParseSeconds( "99999999", true ).ok );
}
