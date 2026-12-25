// The layout rule of the menu (src/Overlay/UI/Frame.h, superdoc/ui/STYLING-GUIDE.md "Layout") and two
// rules of the registry the menu leans on.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "Overlay/UI/AutoScale.h"
#include "Overlay/UI/Frame.h"
#include "Overlay/UI/Registry.h"

using namespace gamescope;
using Catch::Matchers::WithinAbs;

namespace
{
	ui::Frame At( float w, float h, float flUser = 1.0f, float flMargin = 5.0f, ui::SideHost eHost = ui::SideHost::Always, bool bSelected = false )
	{
		return ui::Frame::For( w, h, ui::AutoScaleFor( (unsigned)w, (unsigned)h ) * flUser, flUser, flMargin, eHost, bSelected );
	}
}

TEST_CASE( "layout: the window and its columns on the sizes the design names", "[overlay_shell]" )
{
	struct { float w, h, win, winH, list, side, pane; bool bCompact; } k[] = {
		{ 1280.0f,  720.0f, 1088.0f,  612.0f,  540.0f, 320.0f, 180.0f, true },
		{ 1920.0f, 1080.0f, 1632.0f,  918.0f,  852.0f, 480.0f, 270.0f, false },
		{ 2560.0f, 1440.0f, 1741.0f,  979.0f,  929.0f, 512.0f, 288.0f, false },
		{ 3440.0f, 1440.0f, 1960.0f,  979.0f, 1100.0f, 560.0f, 315.0f, false },
		{ 3840.0f, 2160.0f, 1865.0f, 1049.0f, 1017.0f, 548.0f, 308.0f, false } };
	for ( const auto &r : k )
	{
		const ui::Frame f = At( r.w, r.h, 1.0f, 7.5f );   // the margin the table was made with
		INFO( r.w << "x" << r.h );
		REQUIRE_THAT( f.w, WithinAbs( r.win, 1.5f ) );
		REQUIRE_THAT( f.h, WithinAbs( r.winH, 1.5f ) );
		REQUIRE_THAT( f.list, WithinAbs( r.list, 1.5f ) );
		REQUIRE_THAT( f.side, WithinAbs( r.side, 1.5f ) );
		REQUIRE_THAT( f.pane, WithinAbs( r.pane, 1.5f ) );
		REQUIRE( f.bCompact == r.bCompact );
	}
}

TEST_CASE( "layout: the UI scale changes the inside, never the window", "[overlay_shell]" )
{
	const float flAuto = ui::AutoScaleFor( 1920, 1080 );
	const float w = At( 1920.0f, 1080.0f ).w * flAuto, h = At( 1920.0f, 1080.0f ).h * flAuto;
	for ( float flUser : { 0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 2.0f } )
	{
		const ui::Frame f = At( 1920.0f, 1080.0f, flUser );
		INFO( flUser );
		REQUIRE_THAT( f.w * flAuto * flUser, WithinAbs( w, 1.0f ) );
		REQUIRE_THAT( f.h * flAuto * flUser, WithinAbs( h, 1.0f ) );
	}
}

TEST_CASE( "layout: everything fits at every size, scale, margin and place of the right column", "[overlay_shell]" )
{
	const struct { float x, y; } sizes[] = { { 640, 480 }, { 1280, 720 }, { 1920, 1080 }, { 3440, 1440 }, { 3840, 2160 }, { 1080, 1920 } };
	for ( const auto &s : sizes )
		for ( float flUser : { 0.5f, 1.0f, 2.0f } )
			for ( float flMargin : { 0.0f, 5.0f, 25.0f } )
				for ( int nHost = 0; nHost < 3; nHost++ )
					for ( bool bSel : { false, true } )
					{
						const ui::Frame f = At( s.x, s.y, flUser, flMargin, (ui::SideHost)nHost, bSel );
						INFO( s.x << "x" << s.y << " scale " << flUser << " margin " << flMargin << " host " << nHost << " selected " << bSel );
						REQUIRE( f.w > 0.0f );
						REQUIRE( f.x >= 0.0f );
						REQUIRE( f.y >= 0.0f );
						REQUIRE( f.list > 0.0f );
						if ( f.bSide )
						{
							REQUIRE( f.side > 0.0f );
							REQUIRE( f.SideX() + f.side <= f.w + 0.5f );
							REQUIRE( f.pane <= f.SideH() + 0.5f );
						}
						if ( nHost == 2 )
							REQUIRE_FALSE( f.bSide );
					}
}

TEST_CASE( "an area is found by id, and an unknown id is not", "[overlay_shell]" )
{
	ui::Registry reg;
	ui::LawRecorder rec;
	reg.Add( "display.gamescope", "Gamescope", ui::Section::Display );

	const ui::Area *pArea = reg.FindArea( "display.gamescope" );
	REQUIRE( pArea != nullptr );
	REQUIRE( pArea->Id() == "display.gamescope" );
	REQUIRE( pArea->EntryCount() == 0 );

	REQUIRE( reg.FindArea( "nope" ) == nullptr );
}

TEST_CASE( "the shown-row set is fixed between snapshots", "[overlay_shell]" )
{
	// A click on a row changes a ShownWhen predicate in the middle of the draw
	// pass; the pass keeps indexing with the counts it took before the click.
	bool bOn = true, bPlain = true;
	ui::Registry reg;
	ui::Area &area = reg.Add( "t", "T", ui::Section::Display );
	area.Switch( "t.a", "A", ui::Bind( &bPlain ) );
	area.Switch( "t.b", "B", ui::Bind( &bPlain ) ).ShownWhen( [ & ] { return bOn; } );
	area.Switch( "t.c", "C", ui::Bind( &bPlain ) ).ShownWhen( [ & ] { return bOn; } );
	area.Switch( "t.d", "D", ui::Bind( &bPlain ) );
	reg.SnapshotShown();
	REQUIRE( area.EntryCount() == 4 );

	SECTION( "a flip mid-pass changes nothing until the next snapshot" )
	{
		bOn = false;
		REQUIRE( area.EntryCount() == 4 );
		for ( size_t i = 0; i < area.EntryCount(); ++i )
			REQUIRE( area.EntryAt( i ).Id() == std::string( "t." ) + char( 'a' + i ) );
		REQUIRE( area.GroupOf( 3 ) == 0 );
		// b and c are hidden for lookups at once.
		REQUIRE( reg.FindEntry( "t.b" ) == nullptr );
		REQUIRE( reg.FindEntry( "t.d" ) != nullptr );

		reg.SnapshotShown();
		REQUIRE( area.EntryCount() == 2 );
		REQUIRE( area.EntryAt( 0 ).Id() == "t.a" );
		REQUIRE( area.EntryAt( 1 ).Id() == "t.d" );

		bOn = true;
		REQUIRE( area.EntryCount() == 2 );
		reg.SnapshotShown();
		REQUIRE( area.EntryCount() == 4 );
	}
	SECTION( "an index past the end is the inert sink, never out of range" )
	{
		bOn = false;
		reg.SnapshotShown();
		REQUIRE( area.EntryCount() == 2 );
		const ui::Entry &past = area.EntryAt( 2 );        // the stale 3rd of 4
		REQUIRE( past.Id().empty() );
		REQUIRE( area.EntryAt( 1000 ).Id().empty() );
		( void )area.GroupOf( 1000 );
	}
	SECTION( "an area without ShownWhen is unaffected" )
	{
		ui::Area &plain = reg.Add( "p", "P", ui::Section::Display );
		plain.Switch( "p.a", "A", ui::Bind( &bPlain ) );
		reg.SnapshotShown();
		REQUIRE( plain.EntryCount() == 1 );
		REQUIRE( plain.EntryAt( 0 ).Id() == "p.a" );
		REQUIRE( plain.EntryAt( 5 ).Id().empty() );
	}
}
