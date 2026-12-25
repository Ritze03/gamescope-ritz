// PaneViews.h -- the pictures of the menu's right column that live in files of their own
// (Pane.h says how one is written; kViews in Pane.cpp says which kind is drawn by which).
#pragma once

#include "Pane.h"

namespace gamescope::overlay
{
	// PaneGame.cpp: the running game, or something drawn into it
	void View_Split( Pane &p );       // before and after the Shaders effects
	void View_ScreenSplit( Pane &p ); // the game with "Preview (split screen)"
	void View_Hud( Pane &p );
	void View_Crosshair( Pane &p );
	void View_CrosshairHide( Pane &p );
	void View_Zoom( Pane &p );
	void View_Aim( Pane &p );
	void View_UiBox( Pane &p );
	void View_Pixels( Pane &p );
	void PaneGame_MenuOpened();       // the divider goes back to the middle

	// PaneMenu.cpp: this menu, the screen and the pointer
	void View_Screen( Pane &p );
	void View_Pointer( Pane &p );
	void View_Menu( Pane &p );
	void View_Window( Pane &p );
}
