#include "Icons.h"

#include <cstring>

// One family: the 24 grid, one stroke, mitred corners, and exactly one filled part per icon, its
// heart. While what the icon stands for is switched on, the heart takes the accent.
// Why a filled part and not a dot beside the icon: the state is then part of the drawing and needs
// no room of its own, which the icon-only rail does not have.
namespace gamescope::ui
{
	namespace
	{
		template <size_t N> constexpr IconShape Many( IconOp e, const IconPt ( &a )[ N ] )
		{ IconShape s{ e, N }; for ( size_t i = 0; i < N; i++ ) s.pts[ i ] = a[ i ]; return s; }
		template <size_t N> constexpr IconShape Path  ( const IconPt ( &a )[ N ] ) { return Many( IconOp::Polyline, a ); }
		template <size_t N> constexpr IconShape Closed( const IconPt ( &a )[ N ] ) { return Many( IconOp::Loop, a ); }
		template <size_t N> constexpr IconShape Fill  ( const IconPt ( &a )[ N ] ) { return Many( IconOp::FillPoly, a ); }
		constexpr IconShape Disc( float x, float y, float r ) { return { IconOp::Disc, 1, r, { { x, y } } }; }
		constexpr IconShape Half( float x, float y, float r ) { return { IconOp::HalfDisc, 1, r, { { x, y } } }; }
		constexpr IconShape Drop( float x, float yTip, float yCentre, float r ) { return { IconOp::Teardrop, 2, r, { { x, yTip }, { x, yCentre } } }; }
		constexpr IconShape Heart( IconShape s ) { s.bHeart = true; return s; }
		constexpr IconShape Circ( float x, float y, float r ) { return { IconOp::Circle, 1, r, { { x, y } } }; }
		constexpr IconShape Bar( float x0, float y0, float x1, float y1 ) { return { IconOp::FillRect, 2, 0.0f, { { x0, y0 }, { x1, y1 } } }; }
		constexpr IconShape RoundRect( float x0, float y0, float x1, float y1, float r ) { return { IconOp::RoundRect, 2, r, { { x0, y0 }, { x1, y1 } } }; }

		constexpr Icon kGroupIcons[] = {   // in RailGroup order
		{ "railgroup.display", 2, {
			RoundRect( 3.0f, 4.0f, 21.0f, 16.0f, 2.0f ),
			Heart( Bar( 8.0f, 19.0f, 16.0f, 20.5f ) ) } },
		{ "railgroup.motion", 2, {
			Circ( 8.0f, 12.0f, 4.75f ),
			Heart( Disc( 16.6f, 12.0f, 4.4f ) ) } },
		{ "railgroup.overlay", 2, {
			RoundRect( 3.5f, 3.5f, 16.0f, 16.0f, 2.0f ),
			Heart( Bar( 10.5f, 10.5f, 20.5f, 20.5f ) ) } },
		{ "railgroup.input", 2, {
			RoundRect( 3.0f, 7.0f, 21.0f, 17.0f, 2.5f ),
			Heart( Bar( 8.0f, 12.75f, 16.0f, 14.25f ) ) } },
		{ "railgroup.audio", 3, {
			Heart( Bar( 3.5f, 9.25f, 7.0f, 14.75f ) ),
			Closed( { { 7.75f, 9.5f }, { 13.0f, 5.0f }, { 13.0f, 19.0f }, { 7.75f, 14.5f } } ),
			Path( { { 16.0f, 8.4f }, { 17.6f, 10.0f }, { 17.6f, 14.0f }, { 16.0f, 15.6f } } ) } },
		{ "railgroup.misc", 4, {
			RoundRect( 4.0f, 4.0f, 10.25f, 10.25f, 1.5f ),
			RoundRect( 13.75f, 4.0f, 20.0f, 10.25f, 1.5f ),
			RoundRect( 4.0f, 13.75f, 10.25f, 20.0f, 1.5f ),
			Heart( Bar( 13.25f, 13.25f, 20.5f, 20.5f ) ) } },
		{ "railgroup.settings", 2, {
			Closed( { { 12.0f, 3.0f }, { 19.8f, 7.5f }, { 19.8f, 16.5f }, { 12.0f, 21.0f }, { 4.2f, 16.5f }, { 4.2f, 7.5f } } ),
			Heart( Disc( 12.0f, 12.0f, 3.0f ) ) } },
		{ "railgroup.other", 2, {
			Heart( Fill( { { 3.0f, 5.0f }, { 9.6f, 5.0f }, { 11.8f, 8.0f }, { 3.0f, 8.0f } } ) ),
			Path( { { 3.75f, 8.0f }, { 3.75f, 18.75f }, { 20.25f, 18.75f }, { 20.25f, 8.75f }, { 11.0f, 8.75f } } ) } },
		};

		constexpr Icon kIcons[] = {
		{ "display.general", 4, {
			RoundRect( 3.0f, 4.0f, 21.0f, 10.5f, 3.25f ),
			Heart( Disc( 17.7f, 7.25f, 1.9f ) ),
			RoundRect( 3.0f, 13.5f, 21.0f, 20.0f, 3.25f ),
			Circ( 6.4f, 16.75f, 1.3f ) } },
		{ "display.resolution", 2, {
			RoundRect( 3.0f, 4.5f, 21.0f, 19.5f, 2.0f ),
			Heart( Bar( 7.5f, 8.75f, 16.5f, 15.25f ) ) } },
		{ "display.upscaling", 3, {
			Heart( Bar( 3.5f, 13.5f, 10.5f, 20.5f ) ),
			Path( { { 10.0f, 4.25f }, { 19.75f, 4.25f }, { 19.75f, 14.0f } } ),
			Path( { { 13.0f, 11.0f }, { 19.0f, 5.0f } } ) } },
		{ "display.frame_limiter", 2, {
			Circ( 12.0f, 12.0f, 8.5f ),
			Heart( Fill( { { 12.0f, 12.0f }, { 12.0f, 6.0f }, { 15.0f, 6.8f }, { 17.2f, 9.0f }, { 18.0f, 12.0f } } ) ) } },
		{ "display.hdr", 2, {
			Circ( 12.0f, 12.0f, 8.5f ),
			Heart( Half( 12.0f, 12.0f, 5.0f ) ) } },
		{ "image.shaders", 3, {
			Heart( Fill( { { 10.0f, 4.0f }, { 12.5f, 12.5f }, { 10.0f, 21.0f }, { 7.5f, 12.5f } } ) ),   // a large star from two convex kites
			Heart( Fill( { { 1.5f, 12.5f }, { 10.0f, 10.0f }, { 18.5f, 12.5f }, { 10.0f, 15.0f } } ) ),
			Closed( { { 18.5f, 2.5f }, { 19.6f, 5.4f }, { 22.5f, 6.5f }, { 19.6f, 7.6f }, { 18.5f, 10.5f }, { 17.4f, 7.6f }, { 14.5f, 6.5f }, { 17.4f, 5.4f } } ) } },
		{ "image.framegen", 3, {
			RoundRect( 3.0f, 6.5f, 7.5f, 17.5f, 1.0f ),
			Heart( Bar( 9.75f, 4.5f, 14.25f, 19.5f ) ),
			RoundRect( 16.5f, 6.5f, 21.0f, 17.5f, 1.0f ) } },
		{ "image.motionblur", 4, {
			Heart( Disc( 16.0f, 12.0f, 4.75f ) ),
			Path( { { 5.5f, 7.75f }, { 11.0f, 7.75f } } ),
			Path( { { 3.0f, 12.0f }, { 9.0f, 12.0f } } ),
			Path( { { 5.5f, 16.25f }, { 11.0f, 16.25f } } ) } },
		{ "system.hud", 2, {
			RoundRect( 3.0f, 4.5f, 21.0f, 19.5f, 2.0f ),
			Heart( Bar( 12.25f, 7.5f, 18.0f, 11.0f ) ) } },
		{ "system.crosshair", 5, {
			Path( { { 12.0f, 2.5f }, { 12.0f, 8.0f } } ),
			Path( { { 12.0f, 16.0f }, { 12.0f, 21.5f } } ),
			Path( { { 2.5f, 12.0f }, { 8.0f, 12.0f } } ),
			Path( { { 16.0f, 12.0f }, { 21.5f, 12.0f } } ),
			Heart( Disc( 12.0f, 12.0f, 1.9f ) ) } },
		{ "system.zoom", 3, {
			Circ( 10.5f, 10.5f, 6.75f ),
			Path( { { 15.4f, 15.4f }, { 20.75f, 20.75f } } ),
			Heart( Bar( 8.25f, 8.25f, 12.75f, 12.75f ) ) } },
		{ "setup.cursor", 2, {
			Path( { { 3.75f, 11.0f }, { 3.75f, 3.75f }, { 11.0f, 3.75f } } ),
			Heart( Fill( { { 7.5f, 7.5f }, { 20.5f, 12.6f }, { 12.6f, 20.5f } } ) ) } },
		{ "input.general", 3, {
			Heart( Bar( 3.0f, 11.5f, 10.0f, 18.5f ) ),
			RoundRect( 13.5f, 5.5f, 20.5f, 18.5f, 3.5f ),
			Path( { { 17.0f, 8.5f }, { 17.0f, 11.0f } } ) } },
		{ "system.autoclicker", 3, {
			RoundRect( 6.5f, 2.5f, 17.5f, 21.5f, 5.5f ),
			Heart( Fill( { { 12.0f, 9.25f }, { 7.25f, 9.25f }, { 7.25f, 8.0f }, { 7.9f, 5.6f }, { 9.6f, 3.9f }, { 12.0f, 3.25f } } ) ),
			Path( { { 7.25f, 10.0f }, { 16.75f, 10.0f } } ) } },
		{ "system.null_binds", 2, {
			RoundRect( 3.0f, 5.5f, 10.25f, 12.75f, 1.6f ),
			Heart( Bar( 13.0f, 11.0f, 21.0f, 19.0f ) ) } },
		{ "system.true_sens", 5, {
			RoundRect( 2.5f, 10.5f, 21.5f, 18.5f, 1.5f ),
			Path( { { 7.0f, 11.25f }, { 7.0f, 14.0f } } ),
			Path( { { 12.0f, 11.25f }, { 12.0f, 15.5f } } ),
			Path( { { 17.0f, 11.25f }, { 17.0f, 14.0f } } ),
			Heart( Fill( { { 8.75f, 3.5f }, { 15.25f, 3.5f }, { 12.0f, 7.6f } } ) ) } },
		{ "audio.mixer", 6, {
			Path( { { 7.0f, 3.0f }, { 7.0f, 6.5f } } ),
			RoundRect( 3.75f, 6.5f, 10.25f, 10.5f, 1.0f ),
			Path( { { 7.0f, 10.5f }, { 7.0f, 21.0f } } ),
			Path( { { 17.0f, 3.0f }, { 17.0f, 13.5f } } ),
			Heart( Bar( 13.25f, 13.5f, 20.75f, 18.0f ) ),
			Path( { { 17.0f, 18.0f }, { 17.0f, 21.0f } } ) } },
		{ "audio.effects", 3, {
			Path( { { 3.5f, 4.75f }, { 20.5f, 4.75f } } ),
			Path( { { 3.5f, 19.25f }, { 20.5f, 19.25f } } ),
			Heart( Fill( { { 4.0f, 12.0f }, { 9.0f, 8.0f }, { 15.0f, 8.0f }, { 20.0f, 12.0f }, { 15.0f, 16.0f }, { 9.0f, 16.0f } } ) ) } },
		{ "setup.steam_overlay", 2, {
			RoundRect( 3.0f, 4.5f, 21.0f, 19.5f, 2.0f ),
			Heart( Bar( 3.75f, 5.25f, 20.25f, 9.25f ) ) } },
		{ "setup.profiles", 3, {
			RoundRect( 3.5f, 7.5f, 16.5f, 20.5f, 1.5f ),
			Path( { { 7.5f, 4.25f }, { 20.0f, 4.25f }, { 20.0f, 16.5f } } ),
			Heart( Bar( 6.5f, 12.5f, 13.5f, 14.5f ) ) } },
		{ "system.general", 6, {
			RoundRect( 6.0f, 6.0f, 18.0f, 18.0f, 2.0f ),
			Heart( Bar( 9.5f, 9.5f, 14.5f, 14.5f ) ),
			Path( { { 9.5f, 2.5f }, { 9.5f, 5.25f } } ),
			Path( { { 14.5f, 2.5f }, { 14.5f, 5.25f } } ),
			Path( { { 9.5f, 18.75f }, { 9.5f, 21.5f } } ),
			Path( { { 14.5f, 18.75f }, { 14.5f, 21.5f } } ) } },
		{ "setup.appearance", 2, {
			Drop( 12.0f, 3.0f, 14.0f, 6.5f ),
			Heart( Half( 12.0f, 14.0f, 3.6f ) ) } },
		{ "setup.keybinds", 5, {
			RoundRect( 2.5f, 6.0f, 21.5f, 18.0f, 2.0f ),
			Heart( Bar( 7.5f, 13.5f, 16.5f, 15.0f ) ),
			Bar( 6.0f, 9.0f, 8.0f, 11.0f ),
			Bar( 11.0f, 9.0f, 13.0f, 11.0f ),
			Bar( 16.0f, 9.0f, 18.0f, 11.0f ) } },
		{ "system.diagnostics", 2, {
			Path( { { 2.5f, 12.5f }, { 7.0f, 12.5f }, { 9.5f, 5.5f }, { 13.5f, 19.0f }, { 15.7f, 12.5f }, { 18.0f, 12.5f } } ),
			Heart( Disc( 20.0f, 12.5f, 2.0f ) ) } },
		{ "system.delay_profiler", 5, {   // a stopwatch
			Circ( 12.0f, 13.5f, 7.5f ),
			Path( { { 9.5f, 2.75f }, { 14.5f, 2.75f } } ),
			Path( { { 12.0f, 2.75f }, { 12.0f, 6.0f } } ),
			Path( { { 12.0f, 13.5f }, { 15.0f, 10.0f } } ),
			Heart( Disc( 12.0f, 13.5f, 2.0f ) ) } },
		{ "system.log", 6, {
			Heart( Bar( 3.5f, 5.0f, 6.5f, 8.0f ) ),
			Path( { { 9.5f, 6.5f }, { 20.5f, 6.5f } } ),
			Path( { { 3.5f, 12.0f }, { 6.5f, 12.0f } } ),
			Path( { { 9.5f, 12.0f }, { 20.5f, 12.0f } } ),
			Path( { { 3.5f, 17.5f }, { 6.5f, 17.5f } } ),
			Path( { { 9.5f, 17.5f }, { 16.0f, 17.5f } } ) } },
		{ "system.changelog", 3, {
			Circ( 12.0f, 12.0f, 8.5f ),
			Bar( 11.0f, 6.8f, 13.0f, 8.8f ),
			Heart( Bar( 11.0f, 10.8f, 13.0f, 17.2f ) ) } },
		{ "image.lagbuffer", 4, {   // no menu entry while the feature is off
			Path( { { 3.0f, 17.0f }, { 8.0f, 17.0f } } ),
			Path( { { 8.0f, 17.0f }, { 11.0f, 4.5f }, { 14.0f, 17.0f } } ),
			Path( { { 14.0f, 17.0f }, { 21.0f, 17.0f } } ),
			Heart( Bar( 8.0f, 19.5f, 14.0f, 21.0f ) ) } },
		};
		constexpr size_t kIconN = sizeof( kIcons ) / sizeof( kIcons[ 0 ] );
	}

	const Icon *IconSet()   { return kIcons; }
	size_t      IconCount() { return kIconN; }

	const Icon *IconFor( const char *pszAreaId )
	{
		if ( !pszAreaId )
			return nullptr;
		for ( size_t i = 0; i < kIconN; ++i )
			if ( std::strcmp( kIcons[ i ].pszKey, pszAreaId ) == 0 )
				return &kIcons[ i ];
		return nullptr;
	}

	const Icon *IconForRailGroup( RailGroup eGroup )
	{
		switch ( eGroup )
		{
			case RailGroup::Display:  return &kGroupIcons[ 0 ];
			case RailGroup::Motion:   return &kGroupIcons[ 1 ];
			case RailGroup::Overlay:  return &kGroupIcons[ 2 ];
			case RailGroup::Input:    return &kGroupIcons[ 3 ];
			case RailGroup::Audio:    return &kGroupIcons[ 4 ];
			case RailGroup::Misc:     return &kGroupIcons[ 5 ];
			case RailGroup::Settings: return &kGroupIcons[ 6 ];
			case RailGroup::Other:    return &kGroupIcons[ 7 ];
			case RailGroup::Nothing:     return nullptr;
		}
		return nullptr;
	}
}
