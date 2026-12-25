// PicturesKit.h -- what the menu's pictures of the game share: how big it stands on the screen.
#pragma once

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <string>

#include "PictureMath.h"
#include "UI/Colors.h"
#include "UI/Tokens.h"

namespace gamescope::overlay::pic
{
	using namespace gamescope::ui;
	using namespace gamescope::pictures;

	inline std::string Fmt( const char *pszFormat, ... ) __attribute__(( format( printf, 1, 2 ) ));
	inline std::string Fmt( const char *pszFormat, ... )
	{
		char sz[ 192 ];
		va_list a;
		va_start( a, pszFormat );
		vsnprintf( sz, sizeof( sz ), pszFormat, a );
		va_end( a );
		return sz;
	}

	// The game on the screen: the size it draws at, output pixels per game pixel, and what of the
	// output it covers. With the scaler wished for, so a change shows at once.
	struct GameOnScreen
	{
		uint32_t uW = 1, uH = 1;
		float flScaleX = 1.0f, flScaleY = 1.0f, flOutW = 1.0f, flOutH = 1.0f;
		float Width() const { return (float)uW * flScaleX; }
		float Height() const { return (float)uH * flScaleY; }
	};
	GameOnScreen OnScreen();
}
