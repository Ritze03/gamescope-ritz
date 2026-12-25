// The "Cursor" tab -- see PanelCursor.h for what this is. Every row below
// persists to global.json and is read every draw by Overlay/CursorArt.cpp's
// CursorArt_Draw() via GetCursorAppearance(), so moving a control here
// changes the overlay's pointer immediately -- see PanelCursor.h's
// GetCursorAppearance() comment for the wiring.
//
// Modelled directly on PanelDisplay.cpp's General area (a small, global-
// only settings group with no live gamescope state behind it) and on
// PanelConfig.cpp's Appearance area for the "process-level, global.json
// only" load/save shape -- `overlay.*` fields are never routed through
// config::EnqueueRoutedWrite()/ResolveEffective(SessionAppId()) the way a
// per-game-eligible field would be; see ConfigSchema.h's OverlaySettings
// comment for why (a per-game config file never even carries an `overlay`
// object -- ConfigManager.cpp's SettingsToJson(), bIncludeOverlay). So this
// file always reads via config::LoadGlobal() and always writes via
// config::EnqueueGlobalWrite(), exactly like PanelConfig.cpp's
// EnsureGeneralSettingsLoaded()/QueueGeneralSave() do for accent_hue and
// its neighbours -- copied rather than shared because that pair is static
// to PanelConfig.cpp's own translation unit, not exported. Both write the
// SAME `overlay` object from their own copies; EnqueueGlobalWrite() merges
// per field (2026-09-07), so a write from here carries only the cursor
// fields this tab changed and never puts an Appearance edit back -- which
// one write from here used to do to nine of them (settings-audit
// 2026-09-07). Every row declares its `overlay.*` key so the audit can
// check that landing.
//
// The outline colour's "follow accent / custom" shape is copied from
// FpsDisplay.cpp's RegisterModuleColor() (system.hud's per-module
// colour overrides): a Composite(Color) bound to a packed 0xRRGGBB int that
// reads/writes CursorAppearance's current colour, with a `custom` Param
// that flips config::OverlaySettings::cursor_outline_color between
// std::nullopt (follow) and a captured explicit value. See that function's
// own comment for why the band declares no Default() of its own -- only
// `custom`'s -- and why: a captured default would go stale the moment the
// accent hue moves.
#include "PanelCursor.h"

#include <cstdint>
#include <cstdio>

#include "Config/ConfigManager.h"
#include "Config/ThemeDefaults.h"
#include "CursorArt.h"
#include "steamcompmgr.hpp"

namespace gamescope
{
	namespace
	{
		// This tab's own copy, reloaded on every config generation bump --
		// the shape every other panel uses. The old "loaded once per
		// process, nothing can make it stale" claim was false: the
		// Appearance area and the notification placement write the same
		// `overlay` object, so this copy IS stale the moment either of
		// them saves. The per-field merge in config::EnqueueGlobalWrite()
		// makes that staleness harmless on the write side; the reload
		// keeps the copy honest for the read side too, and matches the
		// merge's bookkeeping (cleared on every bump). LoadGlobal() serves
		// the in-process mirror, so this is cheap.
		bool s_bConfigLoaded = false;
		uint64_t s_ulLoadedGeneration = 0;
		config::Settings s_Settings;

		void EnsureConfigLoaded()
		{
			const uint64_t ulGeneration = config::ConfigGeneration();
			if ( s_bConfigLoaded && ulGeneration == s_ulLoadedGeneration )
				return;
			s_Settings = config::LoadGlobal();
			s_ulLoadedGeneration = ulGeneration;
			s_bConfigLoaded = true;
		}

		void QueueSave()
		{
			config::EnqueueGlobalWrite( s_Settings );

			// Every field this tab owns feeds the game-side fallback-cursor
			// decision too (steamcompmgr.cpp's SetDefaultCursorImage(), gated
			// by cursor_everywhere) -- the toggle itself, and the scale/
			// outline/colour it draws with once it's on. Safe from any
			// thread, including the console thread `overlay_e2_set` runs on:
			// this only flips an atomic flag, never touches a MouseCursor
			// directly. See steamcompmgr.hpp's own comment on this function.
			steamcompmgr_notify_cursor_appearance_changed();
		}

		void StoreFloat( float config::OverlaySettings::*pField, float flValue )
		{
			EnsureConfigLoaded();
			if ( ui::IsResetting() )
				config::ResetThemeValue( s_Settings.overlay, pField );
			else
				config::SetThemeValue( s_Settings.overlay, pField, flValue );
			QueueSave();
		}

		// Packs an ImU32-ish 0xAARRGGBB/accent value down to 0xRRGGBB, the
		// on-disk shape every colour field here uses (matches FpsDisplay.cpp's
		// own PackColorRgb(), copied rather than shared for the same reason
		// noted in the file comment above -- it is static there too).
		int PackRgb( uint32_t uArgbOrRgb )
		{
			return (int)( uArgbOrRgb & 0xFFFFFFu );
		}
	}

	CursorAppearance GetCursorAppearance()
	{
		EnsureConfigLoaded();
		const auto &o = s_Settings.overlay;

		CursorAppearance a;
		a.flScale = config::ThemeValue( o, &config::OverlaySettings::cursor_scale );
		a.flOutlineWidth = config::ThemeValue( o, &config::OverlaySettings::cursor_outline_width );
		a.bOutlineFollowsAccent = !o.cursor_outline_color.has_value();
		a.uOutlineRgb = o.cursor_outline_color.has_value()
			? (uint32_t)*o.cursor_outline_color
			: gamescope::overlay::CursorArt_AccentRgb();
		a.uInlayRgb = (uint32_t)o.cursor_inlay_color;
		// The master switch off = the system's or the game's cursor wherever there is one.
		a.bEnabled = o.cursor_enabled;
		a.bEverywhere = o.cursor_enabled && o.cursor_everywhere;
		a.bOverrideGame = o.cursor_enabled && o.cursor_override_game;
		return a;
	}

	namespace overlay
	{
		const PointerShape &CursorArt_CurrentShape()
		{
			EnsureConfigLoaded();
			return PointerShapeById( config::ThemeCursorShape( s_Settings.overlay ) );
		}
	}

	void PanelCursor_SetShape( const char *pszId )
	{
		EnsureConfigLoaded();
		config::SetCursorShape( s_Settings.overlay, pszId );
		QueueSave();
	}

	void PanelCursor_RegisterArea( ui::Registry &reg )
	{
		ui::Area &a = reg.Add( "setup.cursor", "Cursor", ui::Section::Setup );
		a.Picture( ui::PictureKind::Cursor, true );
		a.Keywords( "cursor pointer mouse arrow shape size outline colour color design" );
		a.Summary( []{
			EnsureConfigLoaded();
			const config::OverlaySettings &o = s_Settings.overlay;
			return std::string( !o.cursor_enabled ? "Off, it still shows where there is no other"
				: o.cursor_everywhere ? "In this menu and in the game" : "In this menu, not in the game" );
		} );
		// overlay.* is always global.json, whatever profile is being edited.

		a.MainSwitch( "cursor.enabled" );
		a.Card( "Shape", { "cursor.style", "cursor.scale", "cursor.outline_width" } );
		a.Card( "Colours", { "cursor.outline_color", "cursor.inlay_color" } );
		a.Card( "Scope", { "cursor.everywhere", "cursor.override_game" } );

		a.Group( "Shape" );

		a.Switch( "cursor.enabled", "Custom cursor",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return s_Settings.overlay.cursor_enabled; },
				[]( bool b ) { EnsureConfigLoaded(); s_Settings.overlay.cursor_enabled = b; QueueSave(); } ) )
			.Brief( "Gamescope-Ritz's own cursor" )
			.Short( "Off: you see the cursor of the system or the game. Where there would be none, this "
			        "one is still drawn, so you never lose the pointer." )
			.Help( "Draws Gamescope-Ritz's own cursor. Off: you see the cursor of the system or of the "
			       "game. Where there would be no cursor at all, this one is still drawn, so you never "
			       "lose the pointer." )
			.Key( "overlay.cursor_enabled" )
			.Default( config::OverlaySettings{}.cursor_enabled )
			.Keywords( "cursor custom own system game pointer enable on off switch" );

		// One option per entry of the shape table (CursorShapes.cpp), in its order.
		static const std::vector<ui::Option> s_StyleOptions = []{
			std::vector<ui::Option> v;
			for ( const overlay::PointerShape &shape : overlay::PointerShapes() )
				v.push_back( { (int)v.size(), shape.pszLabel } );
			return v;
		}();
		a.Choice( "cursor.style", "Style",
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return overlay::PointerShapeIndex( config::ThemeCursorShape( s_Settings.overlay ) ); },
				[]( int n )
				{
					const auto shapes = overlay::PointerShapes();
					if ( n < 0 || n >= (int)shapes.size() )
						return;
					EnsureConfigLoaded();
					if ( ui::IsResetting() )
						config::ResetCursorShape( s_Settings.overlay );
					else
						config::SetCursorShape( s_Settings.overlay, shapes[ (size_t)n ].pszId );
					QueueSave();
				} ),
			s_StyleOptions.data(), s_StyleOptions.size() )
			.Brief( "The shape of the pointer" )
			.Short( "Default is the classic triangle, Pointy a slimmer, sharper arrow, Soft one with "
			        "round corners." )
			.Help( "The pointer's shape. Default is the classic triangle, Pointy a slimmer, sharper "
			       "arrow, Soft one with round corners. Every shape uses the outline and inlay colours below." )
			.Key( "overlay.cursor_style" )
			.Default( overlay::PointerShapeIndex( config::kThemeCursorShape ) )
			.Keywords( "cursor style pointer arrow pointy shape" );

		a.Slider( "cursor.scale", "Size",
			ui::AnyBind::Of<float>(
				[]{ EnsureConfigLoaded(); return config::ThemeValue( s_Settings.overlay, &config::OverlaySettings::cursor_scale ); },
				[]( float f ) { StoreFloat( &config::OverlaySettings::cursor_scale, f ); } ) )
			.Brief( "In this menu" )
			.Short( "Larger is easier to find on a busy screen." )
			.Help( "How big the pointer is while the overlay is open. Turn it up if it's easy to "
			       "lose track of on a bright or busy screen, or down if it feels oversized." )
			.Key( "overlay.cursor_scale" )
			.Range( 0.5f, 3.0f )
			.Step( 0.1f )
			.Unit( "x" )
			.Default( config::ThemeDefault( &config::OverlaySettings::cursor_scale ) )
			.Keywords( "size scale big small pointer" );

		a.Slider( "cursor.outline_width", "Outline thickness",
			ui::AnyBind::Of<float>(
				[]{ EnsureConfigLoaded(); return config::ThemeValue( s_Settings.overlay, &config::OverlaySettings::cursor_outline_width ); },
				[]( float f ) { StoreFloat( &config::OverlaySettings::cursor_outline_width, f ); } ) )
			.Brief( "Thicker is easier to see" )
			.Short( "Thicker is easier to see over a bright game." )
			.Help( "How thick the outline around the pointer is. A heavier outline stays visible "
			       "over bright or busy game content; a thinner one is less distracting." )
			.Key( "overlay.cursor_outline_width" )
			.Range( 1.0f, 6.0f )
			.Step( 0.5f )
			.Unit( "px" )
			.Default( config::ThemeDefault( &config::OverlaySettings::cursor_outline_width ) )
			.Keywords( "outline thickness stroke border width" );

		a.Group( "Colours" );

		a.Composite( "cursor.outline_color", "Outline colour", ui::CompositeKind::Color,
			ui::AnyBind::Of<int>(
				[]
				{
					EnsureConfigLoaded();
					return s_Settings.overlay.cursor_outline_color.has_value()
						? *s_Settings.overlay.cursor_outline_color
						: PackRgb( gamescope::overlay::CursorArt_AccentRgb() );
				},
				[]( int nPacked )
				{
					EnsureConfigLoaded();
					if ( ui::IsResetting() )
						s_Settings.overlay.cursor_outline_color.reset();   // back to following the accent
					else
						s_Settings.overlay.cursor_outline_color = nPacked & 0xFFFFFF;
					QueueSave();
				} ) )
			.DefaultFrom( []{ return ui::Value{ (int)PackRgb( gamescope::overlay::CursorArt_AccentRgb() ) }; } )
			.Brief( "Follows the accent colour by default" )
			.Short( "Follows the accent colour until you set your own." )
			.Help( "Colour of the pointer's outline. Off follows the overlay's own accent colour "
			       "automatically; on locks it to the colour you pick below." )
			// The band and its `custom` switch share ONE key: the switch
			// writes null (follow the accent) or the captured colour into
			// the same field the band edits. Declared on both so a reader
			// of the two rows -- the settings audit included -- knows a
			// null from the switch is the switch's own write, not a stale
			// copy putting the band's colour back.
			.Key( "overlay.cursor_outline_color" )
			.Keywords( "outline colour color accent tint" )
			.Param( "custom", "Custom colour",
				ui::AnyBind::Of<bool>(
					[]{ EnsureConfigLoaded(); return s_Settings.overlay.cursor_outline_color.has_value(); },
					[]( bool bCustom )
					{
						EnsureConfigLoaded();
						config::OverlaySettings &o = s_Settings.overlay;
						if ( bCustom == o.cursor_outline_color.has_value() )
							return;
						if ( !bCustom )   // the colour is kept for the next time
							o.cursor_outline_color_own = o.cursor_outline_color;
						o.cursor_outline_color = bCustom
							? std::optional<int>( o.cursor_outline_color_own.value_or( PackRgb( gamescope::overlay::CursorArt_AccentRgb() ) ) )
							: std::nullopt;
						QueueSave();
					} ) )
				.Key( "overlay.cursor_outline_color" )
				.Default( false )
				.Short( "Off: follows the accent colour. On: your own colour, picked below. It is kept "
				        "while this is off." )
				.Help( "Off matches the overlay's own accent colour, so the outline follows it "
				       "automatically. On locks it to the colour above." );

		a.Composite( "cursor.inlay_color", "Inlay colour", ui::CompositeKind::Color,
			ui::AnyBind::Of<int>(
				[]{ EnsureConfigLoaded(); return s_Settings.overlay.cursor_inlay_color; },
				[]( int nPacked )
				{
					EnsureConfigLoaded();
					s_Settings.overlay.cursor_inlay_color = nPacked & 0xFFFFFF;
					QueueSave();
				} ) )
			.Brief( "The fill inside the outline" )
			.Help( "Colour of the solid fill inside the pointer's outline." )
			.Key( "overlay.cursor_inlay_color" )
			.Default( config::OverlaySettings{}.cursor_inlay_color )
			.Keywords( "inlay fill colour color inside" );

		a.Group( "Scope" );
		auto CustomOn = []{ EnsureConfigLoaded(); return s_Settings.overlay.cursor_enabled; };

		a.Switch( "cursor.everywhere", "Use everywhere",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return s_Settings.overlay.cursor_everywhere; },
				[]( bool b ) { EnsureConfigLoaded(); s_Settings.overlay.cursor_everywhere = b; QueueSave(); } ) )
			.Picture( ui::PictureKind::Live )
			.Brief( "In the game too" )
			.Short( "Also the game's normal pointer, with this menu closed. A game that sets its own "
			        "cursor still shows that one." )
			.Help( "Off (default): this pointer is only ever drawn by the settings overlay itself "
			       "-- while it's closed you see whatever cursor the game or your desktop shows, "
			       "untouched. On: it also becomes the game's default pointer, overlay open or "
			       "closed, so the look you designed above follows you outside the overlay too. A "
			       "game that sets its own cursor (an RTS's unit-select arrow, say) still shows "
			       "that -- this only replaces what's shown in its absence." )
			.Key( "overlay.cursor_everywhere" )
			.Default( config::OverlaySettings{}.cursor_everywhere )
			.Keywords( "everywhere game system default fallback override always" )
			.DisabledUnless( CustomOn, "Works once Custom cursor is on" );

		a.Switch( "cursor.override_game", "Override game cursor",
			ui::AnyBind::Of<bool>(
				[]{ EnsureConfigLoaded(); return s_Settings.overlay.cursor_override_game; },
				[]( bool b ) { EnsureConfigLoaded(); s_Settings.overlay.cursor_override_game = b; QueueSave(); } ) )
			.Picture( ui::PictureKind::Live )
			.Brief( "Also instead of the game's pointers" )
			.Short( "Replaces the game's own cursors too, also those that tell you something, like a "
			        "resize arrow. No effect while a game holds the mouse." )
			.Help( "Off (default): a cursor the game draws through the system -- a menu pointer, an "
			       "RTS unit-select arrow, anything a window sets for itself -- is always shown "
			       "untouched, same as \"Use everywhere\" above. On: this pointer replaces THAT too, "
			       "so it looks the same everywhere the game lets the system draw a cursor at all. "
			       "It also hides any cursor the game uses to communicate something (a unit-select "
			       "arrow, a resize handle), so turn it on only if you'd rather have one consistent "
			       "pointer than the game's own. It changes nothing while a game has the pointer "
			       "locked and is drawing its own crosshair straight into the frame -- there is no "
			       "cursor layer at all then, in any first-person game during actual gameplay, and "
			       "nothing a compositor can do reaches that." )
			.Key( "overlay.cursor_override_game" )
			.Default( config::OverlaySettings{}.cursor_override_game )
			.Keywords( "override game system live compositing replace crosshair lock" )
			.DisabledUnless( CustomOn, "Works once Custom cursor is on" );
	}
}
