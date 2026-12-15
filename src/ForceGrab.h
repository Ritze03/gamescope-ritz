// "Only in fullscreen" for input.general's Force grab cursor / keyboard
// (superdoc/features/input-general.md). Dependency-free so tests/ can pin it.
#pragma once

namespace gamescope
{
	// What actually gets grabbed: the configured grab, unless "only in
	// fullscreen" is on and the outer window is not fullscreen. Embedded
	// backends have no outer window and report "fullscreen" always.
	inline bool EffectiveForceGrab( bool bWanted, bool bOnlyFullscreen, bool bOuterFullscreen )
	{
		return bWanted && ( !bOnlyFullscreen || bOuterFullscreen );
	}
}

// Called by the nested backends (any thread) whenever the HOST reports the
// outer window's fullscreen state. Cheap; the re-apply happens later on the
// steamcompmgr thread. Defined in steamcompmgr.cpp.
void steamcompmgr_set_outer_window_fullscreen( bool bFullscreen );
