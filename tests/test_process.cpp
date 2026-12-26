#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <stdlib.h>

#include <optional>
#include <string>

#include "Utils/Process.h"
#include "Overlay/SteamOverlay.h"

// Keep in sync with k_pszStashedOverlayPreload in Process.cpp.
static constexpr const char *k_pszStashedOverlayPreload = "GAMESCOPE_STEAM_OVERLAY_LD_PRELOAD";

static const char *k_pszOverlay = "/home/user/.local/share/Steam/ubuntu12_64/gameoverlayrenderer.so";

static std::string GetEnv( const char *pszName )
{
	const char *pszValue = getenv( pszName );
	REQUIRE( pszValue != nullptr );
	return pszValue;
}

TEST_CASE("RemoveSteamOverlayFromPreload", "[process]") {
	SECTION("does nothing when LD_PRELOAD is unset") {
		unsetenv( "LD_PRELOAD" );
		gamescope::Process::RemoveSteamOverlayFromPreload();
		REQUIRE( getenv( "LD_PRELOAD" ) == nullptr );
	}

	SECTION("unsets LD_PRELOAD when the overlay is the only entry") {
		setenv( "LD_PRELOAD", k_pszOverlay, 1 );
		gamescope::Process::RemoveSteamOverlayFromPreload();
		REQUIRE( getenv( "LD_PRELOAD" ) == nullptr );
	}

	SECTION("removes the overlay and keeps the other entries") {
		setenv( "LD_PRELOAD", ( std::string{ "libfirst.so:" } + k_pszOverlay + ":liblast.so" ).c_str(), 1 );
		gamescope::Process::RemoveSteamOverlayFromPreload();
		REQUIRE( GetEnv( "LD_PRELOAD" ) == "libfirst.so:liblast.so" );
	}

	SECTION("handles space-separated lists") {
		setenv( "LD_PRELOAD", ( std::string{ "libfirst.so " } + k_pszOverlay ).c_str(), 1 );
		gamescope::Process::RemoveSteamOverlayFromPreload();
		REQUIRE( GetEnv( "LD_PRELOAD" ) == "libfirst.so" );
	}

	SECTION("leaves the other entries alone when the overlay is absent") {
		setenv( "LD_PRELOAD", "libfirst.so:liblast.so", 1 );
		gamescope::Process::RemoveSteamOverlayFromPreload();
		REQUIRE( GetEnv( "LD_PRELOAD" ) == "libfirst.so:liblast.so" );
	}
}

TEST_CASE("RestoreSteamOverlayPreload", "[process]") {
	SECTION("reports when there is nothing stashed") {
		unsetenv( k_pszStashedOverlayPreload );
		setenv( "LD_PRELOAD", "libuntouched.so", 1 );
		REQUIRE( gamescope::Process::RestoreSteamOverlayPreload() == false );
		REQUIRE( GetEnv( "LD_PRELOAD" ) == "libuntouched.so" );
	}

	SECTION("puts the stashed preload back and consumes the stash") {
		setenv( k_pszStashedOverlayPreload, k_pszOverlay, 1 );
		unsetenv( "LD_PRELOAD" );
		REQUIRE( gamescope::Process::RestoreSteamOverlayPreload() == true );
		REQUIRE( GetEnv( "LD_PRELOAD" ) == k_pszOverlay );
		REQUIRE( getenv( k_pszStashedOverlayPreload ) == nullptr );
	}
}

// ---- The Steam overlay dummy-window route (superdoc/features/steam-overlay.md) ----

#include <filesystem>
#include <fstream>
#include <optional>

static const char *k_pszOverlay32 = "/home/user/.local/share/Steam/ubuntu12_32/gameoverlayrenderer.so";

TEST_CASE("Steam overlay dummy route: the game carries neither piece", "[process][steam-overlay]") {
	const std::string sBoth = std::string( "libfirst.so:" ) + k_pszOverlay32 + ":" + k_pszOverlay;

	SECTION("the overlay preload entries go, other entries stay") {
		auto env = gamescope::Process::ComputeGameOverlayEnv( sBoth );
		REQUIRE( env.oLdPreload.has_value() );
		REQUIRE( *env.oLdPreload == "libfirst.so" );
		REQUIRE( env.bVulkanLayer == false );
	}

	SECTION("LD_PRELOAD is unset when the overlay was the only entry") {
		auto env = gamescope::Process::ComputeGameOverlayEnv( std::string( k_pszOverlay ) );
		REQUIRE( !env.oLdPreload.has_value() );
	}

	SECTION("applying it unsets the enable var and sets the disable var") {
		setenv( "LD_PRELOAD", sBoth.c_str(), 1 );
		setenv( "ENABLE_VK_LAYER_VALVE_steam_overlay_1", "1", 1 );
		unsetenv( "DISABLE_VK_LAYER_VALVE_steam_overlay_1" );
		gamescope::Process::ApplySteamOverlayEnv( gamescope::Process::ComputeGameOverlayEnv( sBoth ) );
		REQUIRE( GetEnv( "LD_PRELOAD" ) == "libfirst.so" );
		REQUIRE( getenv( "ENABLE_VK_LAYER_VALVE_steam_overlay_1" ) == nullptr );
		REQUIRE( GetEnv( "DISABLE_VK_LAYER_VALVE_steam_overlay_1" ) == "1" );
		unsetenv( "DISABLE_VK_LAYER_VALVE_steam_overlay_1" );
		unsetenv( "LD_PRELOAD" );
	}
}

TEST_CASE("Steam overlay dummy route: the dummy window carries both", "[process][steam-overlay]") {
	const std::string sBoth = std::string( "libfirst.so:" ) + k_pszOverlay32 + ":" + k_pszOverlay;

	SECTION("both overlay entries come from the stash, nothing else") {
		auto env = gamescope::Process::ComputeDummyOverlayEnv( std::string( "libgame.so" ), sBoth, "" );
		REQUIRE( env.oLdPreload.has_value() );
		REQUIRE( *env.oLdPreload == std::string( k_pszOverlay32 ) + ":" + k_pszOverlay );
		REQUIRE( env.bVulkanLayer == true );
	}

	SECTION("without a stash the overlay entries already in LD_PRELOAD are used") {
		auto env = gamescope::Process::ComputeDummyOverlayEnv( sBoth, std::nullopt, "" );
		REQUIRE( *env.oLdPreload == std::string( k_pszOverlay32 ) + ":" + k_pszOverlay );
	}

	SECTION("with neither, the install lookup result is used") {
		auto env = gamescope::Process::ComputeDummyOverlayEnv( std::nullopt, std::nullopt, "/steam/steamrt64/gameoverlayrenderer.so" );
		REQUIRE( *env.oLdPreload == "/steam/steamrt64/gameoverlayrenderer.so" );
		REQUIRE( env.bVulkanLayer == true );
	}

	SECTION("with nothing at all it still starts, hosting nothing") {
		auto env = gamescope::Process::ComputeDummyOverlayEnv( std::nullopt, std::nullopt, "" );
		REQUIRE( !env.oLdPreload.has_value() );
		REQUIRE( env.bVulkanLayer == true );
	}

	SECTION("applying it sets the enable var and clears the disable var") {
		setenv( "DISABLE_VK_LAYER_VALVE_steam_overlay_1", "1", 1 );
		unsetenv( "ENABLE_VK_LAYER_VALVE_steam_overlay_1" );
		gamescope::Process::ApplySteamOverlayEnv( gamescope::Process::ComputeDummyOverlayEnv( std::nullopt, sBoth, "" ) );
		REQUIRE( GetEnv( "ENABLE_VK_LAYER_VALVE_steam_overlay_1" ) == "1" );
		REQUIRE( getenv( "DISABLE_VK_LAYER_VALVE_steam_overlay_1" ) == nullptr );
		REQUIRE( GetEnv( "LD_PRELOAD" ) == std::string( k_pszOverlay32 ) + ":" + k_pszOverlay );
		unsetenv( "ENABLE_VK_LAYER_VALVE_steam_overlay_1" );
		unsetenv( "LD_PRELOAD" );
	}
}

TEST_CASE("Steam overlay dummy route: the stash is consumed", "[process][steam-overlay]") {
	setenv( k_pszStashedOverlayPreload, k_pszOverlay, 1 );
	setenv( "LD_PRELOAD", "libuntouched.so", 1 );
	auto oStash = gamescope::Process::TakeStashedOverlayPreload();
	REQUIRE( oStash.has_value() );
	REQUIRE( *oStash == k_pszOverlay );
	REQUIRE( getenv( k_pszStashedOverlayPreload ) == nullptr );
	REQUIRE( GetEnv( "LD_PRELOAD" ) == "libuntouched.so" );
	REQUIRE( !gamescope::Process::TakeStashedOverlayPreload().has_value() );
	unsetenv( "LD_PRELOAD" );
}

TEST_CASE("Steam overlay dummy route: env override", "[process][steam-overlay]") {
	unsetenv( "GS_RITZ_STEAM_OVERLAY_DUMMY" );
	REQUIRE( !gamescope::Process::SteamOverlayDummyOverride().has_value() );
	setenv( "GS_RITZ_STEAM_OVERLAY_DUMMY", "", 1 );
	REQUIRE( !gamescope::Process::SteamOverlayDummyOverride().has_value() );
	setenv( "GS_RITZ_STEAM_OVERLAY_DUMMY", "1", 1 );
	REQUIRE( gamescope::Process::SteamOverlayDummyOverride() == std::optional<bool>( true ) );
	setenv( "GS_RITZ_STEAM_OVERLAY_DUMMY", "0", 1 );
	REQUIRE( gamescope::Process::SteamOverlayDummyOverride() == std::optional<bool>( false ) );
	unsetenv( "GS_RITZ_STEAM_OVERLAY_DUMMY" );
}

// The override matrix: env unset / 1 / 0 against the stored key off / on.
TEST_CASE("Steam overlay control: override beats the key", "[process][steam-overlay]") {
	using gamescope::steamoverlay::ResolveControl;
	REQUIRE( ResolveControl( std::nullopt, false ) == false );
	REQUIRE( ResolveControl( std::nullopt, true ) == true );
	REQUIRE( ResolveControl( true, false ) == true );
	REQUIRE( ResolveControl( true, true ) == true );
	REQUIRE( ResolveControl( false, false ) == false );
	REQUIRE( ResolveControl( false, true ) == false );
}

// Control Off leaves the game exactly as it was: the route is not active, so the game's
// environment comes from the non-dummy path (the existing cases above pin it), and the
// helper never runs whatever "Enable" says.
TEST_CASE("Steam overlay control: the helper runs only with control at launch AND enabled", "[process][steam-overlay]") {
	using gamescope::steamoverlay::HelperShouldRun;
	REQUIRE( HelperShouldRun( false, false ) == false );
	REQUIRE( HelperShouldRun( false, true ) == false );
	REQUIRE( HelperShouldRun( true, false ) == false );
	REQUIRE( HelperShouldRun( true, true ) == true );
}

TEST_CASE("Steam overlay dummy route: install lookup fallback", "[process][steam-overlay]") {
	std::string sTemplate = ( std::filesystem::temp_directory_path() / "gamescope-ritz-overlay-XXXXXX" ).string();
	REQUIRE( mkdtemp( sTemplate.data() ) != nullptr );
	const std::filesystem::path root = sTemplate;

	REQUIRE( gamescope::Process::FindSteamOverlayRenderer( { root.string() } ) == "" );

	SECTION("older clients keep it in ubuntu12_64") {
		std::filesystem::create_directories( root / "ubuntu12_64" );
		std::ofstream( root / "ubuntu12_64" / "gameoverlayrenderer.so" ) << "x";
		REQUIRE( gamescope::Process::FindSteamOverlayRenderer( { root.string() } ) == ( root / "ubuntu12_64" / "gameoverlayrenderer.so" ).string() );
	}

	SECTION("current clients keep it in steamrt64, which wins") {
		std::filesystem::create_directories( root / "ubuntu12_64" );
		std::filesystem::create_directories( root / "steamrt64" );
		std::ofstream( root / "ubuntu12_64" / "gameoverlayrenderer.so" ) << "x";
		std::ofstream( root / "steamrt64" / "gameoverlayrenderer.so" ) << "x";
		REQUIRE( gamescope::Process::FindSteamOverlayRenderer( { "/nonexistent-steam-root", root.string() } ) == ( root / "steamrt64" / "gameoverlayrenderer.so" ).string() );
	}

	std::filesystem::remove_all( root );
}

// ---------------------------------------------------------------------------
//  Force quit (Overlay/ForceQuit.h)
// ---------------------------------------------------------------------------
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include <algorithm>
#include <thread>
#include <chrono>
#include "Overlay/ForceQuit.h"

TEST_CASE("force quit hold gate: a tap does nothing, the whole hold fires once", "[process][forcequit]") {
	using gamescope::forcequit::HoldGate;
	using gamescope::forcequit::kHoldMs;

	HoldGate tap;
	tap.Press( 1000 );
	CHECK_FALSE( tap.Poll( 1000 + kHoldMs - 1 ) );
	tap.Release( 1000 + kHoldMs - 1 );
	CHECK_FALSE( tap.Poll( 1000 + kHoldMs + 500 ) );   // released early: never fires

	HoldGate hold;
	hold.Press( 5000 );
	hold.Press( 5900 );                                // key repeat must not restart the clock
	CHECK_FALSE( hold.Poll( 5000 + kHoldMs - 1 ) );
	CHECK( hold.Poll( 5000 + kHoldMs ) );
	CHECK_FALSE( hold.Poll( 5000 + kHoldMs + 10 ) );   // once per press
	hold.Release( 8900 );
	hold.Press( 9000 );
	CHECK( hold.Poll( 9000 + kHoldMs ) );              // and again on the next one
}

TEST_CASE("force quit message: silent at first, a line that fills until the action, back when let go", "[process][forcequit]") {
	using namespace gamescope::forcequit;
	CHECK( kQuietMs == 500 );
	CHECK( kFillMs == 3000 );

	HoldGate g;
	CHECK( g.At( 0 ).flShow == 0.0f );
	g.Press( 1000 );
	CHECK( g.At( 1000 + kQuietMs ).flShow == 0.0f );
	CHECK( g.At( 1000 + kQuietMs + kFadeMs ).flShow == 1.0f );
	for ( int i = 1; i < 10; i++ )   // evenly
		CHECK( g.At( 1000 + kQuietMs + i * 300 ).flFill == Catch::Approx( i * 0.1f ) );

	SECTION( "let go: it runs back, then leaves; a new press starts silent" )
	{
		g.Release( 1000 + kQuietMs + 1500 );
		const double t = 1000 + kQuietMs + 1500;
		CHECK( g.At( t ).flFill == Catch::Approx( 0.5f ) );
		CHECK( g.At( t + kBackMs / 2 ).flFill == Catch::Approx( 0.25f ) );
		CHECK( g.At( t + kBackMs ).flShow == 1.0f );
		CHECK( g.At( t + kBackMs + kFadeMs ).flShow == 0.0f );
		g.Press( t + kBackMs / 2 );   // no jump in the message that is leaving
		CHECK( g.At( t + kBackMs / 2 ).flFill == Catch::Approx( 0.25f ) );
		CHECK( g.At( t + kBackMs / 2 + kQuietMs ).flShow == 0.0f );
		CHECK_FALSE( g.Poll( t + kHoldMs - 1 ) );
	}
	SECTION( "a short press shows nothing at all" )
	{
		g.Release( 1000 + kQuietMs - 1 );
		for ( int i = 0; i < 1000; i += 50 )
			CHECK( g.At( 1000 + kQuietMs + i ).flShow == 0.0f );
	}
	SECTION( "full exactly when it happens, and it stays while the game quits" )
	{
		CHECK( g.At( 1000 + kHoldMs - 1 ).flFill < 1.0f );
		CHECK_FALSE( g.Poll( 1000 + kHoldMs - 1 ) );
		CHECK( g.At( 1000 + kHoldMs ).flFill == 1.0f );
		CHECK( g.Poll( 1000 + kHoldMs ) );
		g.Release( 1000 + kHoldMs + 10 );
		CHECK( g.At( 1000 + kHoldMs + 100 ).flFill == 1.0f );
		CHECK( g.At( 1000 + kHoldMs + 100 ).bFired );
		CHECK( g.At( 1000 + kHoldMs + kGraceMs + kFadeMs ).flShow == 0.0f );
	}
}

TEST_CASE("GetDescendantPids finds grandchildren, not the root", "[process][forcequit]") {
	// sh -> (sh -> sleep): two levels below the root, so a direct-children walk would miss one.
	const pid_t nRoot = fork();
	REQUIRE( nRoot >= 0 );
	if ( nRoot == 0 )
	{
		execl( "/bin/sh", "sh", "-c", "sh -c 'sleep 30; true' & wait", (char *)nullptr );
		_exit( 127 );
	}

	std::vector<pid_t> v;
	for ( int i = 0; i < 100 && v.size() < 2; i++ )
	{
		std::this_thread::sleep_for( std::chrono::milliseconds( 20 ) );
		v = gamescope::Process::GetDescendantPids( nRoot );
	}
	CHECK( v.size() >= 2 );
	CHECK( std::find( v.begin(), v.end(), nRoot ) == v.end() );

	for ( pid_t n : v ) kill( n, SIGKILL );
	kill( nRoot, SIGKILL );
	waitpid( nRoot, nullptr, 0 );
}
