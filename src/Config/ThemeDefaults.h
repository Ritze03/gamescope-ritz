// A theme's own defaults, and the rules for a config file that several builds share
// (2026-12-24, superdoc/ui/THEME-API.md). Pure: no ImGui, no disk.
//
// THE PROBLEM. ConfigManager writes every overlay value on every save, so whoever
// has saved once has the compiled defaults in the file, and a theme that changed a
// default would never be seen with it. So a stored value that equals the compiled
// default counts as NOT CHOSEN and reads as the theme's default. The file is left
// alone. A value the user sets by hand is remembered in `overlay.chosen` and stands,
// also when it equals the compiled default. The row's reset forgets it again.
//
// THE RULE FOR EVERY BRANCH. The same file is opened by builds that do not know each
// other's keys. So no key changes its meaning, no key gets a value an older build
// would misread, and a new key must be derivable when it is missing: ConfigManager
// writes only the keys it knows, so an older build DROPS a new key with its next
// save. A dropped `chosen` means a value equal to the compiled default is "not
// chosen" again; a dropped `ui_scale` is derived from `display_scale` again.
#pragma once

#include "ConfigSchema.h"

#include <algorithm>
#include <string>

namespace gamescope::config
{
	struct ThemeFloat
	{
		const char *pszKey;                    // the JSON key below `overlay`
		float OverlaySettings::*pField;
		float flTheme;                         // <- a theme edits this column
	};

	// The last column is what this build shows; the compiled default stays 0.95 and 7.5.
	inline constexpr ThemeFloat kThemeFloats[] = {
		{ "window_opacity",        &OverlaySettings::window_opacity,        0.94f  },
		{ "outside_margin",        &OverlaySettings::outside_margin,        5.0f   },
		{ "background_blur",       &OverlaySettings::background_blur,       1.0f   },
		{ "background_darkening",  &OverlaySettings::background_darkening,  0.8f   },
		{ "opacity_notifications", &OverlaySettings::opacity_notifications, 0.9f   },
		{ "accent_hue",            &OverlaySettings::accent_hue,            218.0f },
		{ "cursor_scale",          &OverlaySettings::cursor_scale,          0.8f   },
		{ "cursor_outline_width",  &OverlaySettings::cursor_outline_width,  2.0f   },
	};
	inline constexpr const char *kThemeCursorShape = "default";   // an id from CursorShapes.cpp's table

	inline const OverlaySettings &CompiledOverlay()
	{
		static const OverlaySettings s_Defaults;
		return s_Defaults;
	}

	inline const ThemeFloat *FindThemeFloat( float OverlaySettings::*pField )
	{
		for ( const ThemeFloat &t : kThemeFloats )
			if ( t.pField == pField )
				return &t;
		return nullptr;
	}

	inline bool IsChosen( const OverlaySettings &o, const char *pszKey )
	{
		return std::find( o.chosen.begin(), o.chosen.end(), pszKey ) != o.chosen.end();
	}

	inline void SetChosen( OverlaySettings &o, const char *pszKey, bool bChosen )
	{
		std::erase( o.chosen, pszKey );
		if ( bChosen )
			o.chosen.emplace_back( pszKey );
	}

	// What a row declares as its Default().
	inline float ThemeDefault( float OverlaySettings::*pField )
	{
		const ThemeFloat *p = FindThemeFloat( pField );
		return p ? p->flTheme : CompiledOverlay().*pField;
	}

	// What every reader uses instead of the field itself.
	inline float ThemeValue( const OverlaySettings &o, float OverlaySettings::*pField )
	{
		const ThemeFloat *p = FindThemeFloat( pField );
		const bool bUntouched = p && o.*pField == CompiledOverlay().*pField && !IsChosen( o, p->pszKey );
		return bUntouched ? p->flTheme : o.*pField;
	}

	inline void SetThemeValue( OverlaySettings &o, float OverlaySettings::*pField, float flValue )
	{
		o.*pField = flValue;
		if ( const ThemeFloat *p = FindThemeFloat( pField ) )
			SetChosen( o, p->pszKey, true );
	}

	inline void ResetThemeValue( OverlaySettings &o, float OverlaySettings::*pField )
	{
		o.*pField = CompiledOverlay().*pField;
		if ( const ThemeFloat *p = FindThemeFloat( pField ) )
			SetChosen( o, p->pszKey, false );
	}

	// ---- the pointer's shape: two keys, one answer --------------------------
	inline std::string ThemeCursorShape( const OverlaySettings &o )
	{
		if ( !o.cursor_shape.empty() )
			return o.cursor_shape;
		return o.cursor_style == "default" && !IsChosen( o, "cursor_style" ) ? kThemeCursorShape : o.cursor_style;
	}

	inline void SetCursorShape( OverlaySettings &o, const std::string &sId )
	{
		const bool bOld = sId == "default" || sId == "pointy";
		if ( bOld )
			o.cursor_style = sId;
		o.cursor_shape = bOld ? "" : sId;
		SetChosen( o, "cursor_style", true );
	}

	inline void ResetCursorShape( OverlaySettings &o )
	{
		o.cursor_style = "default";
		o.cursor_shape.clear();
		SetChosen( o, "cursor_style", false );
	}
}
