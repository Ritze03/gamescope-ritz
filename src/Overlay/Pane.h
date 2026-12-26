// Pane.h -- the picture on top of the menu's right column: one function per picture kind.
//
// A picture kind (ui::PictureKind, declared with .Picture() on a row or an area) is drawn by one
// function `void View_Something( Pane &p )`. It gets the room (p.w x p.h), how far the picture has
// appeared (p.p), the selected row (p.sSel) and the drawing functions below, and draws the picture
// from the settings as they are now. How to add one: superdoc/ui/THEME-API.md, "Pictures".
//
// Coordinates are base units from the pane's top left, sizes of text are the design's CSS pixels.
// Colours: ui::Col() roles (OnPane.. for text) and White()/Black() for strengths. A picture never
// changes a setting outside a click or a drag on it.
#pragma once

#include "UI/Colors.h"
#include "UI/Kit.h"
#include "UI/Registry.h"
#include "PictureMath.h"

#include <string>
#include <vector>

namespace gamescope::overlay
{
	class Pane
	{
	public:
		using Align = ui::TextAlign;

		float w = 0.0f, h = 0.0f;   // the pane, base units (480 x 270 on a full HD screen)
		float p = 1.0f;             // 0..1, linear, while the picture appears (0.42 s); 1 without animations
		std::string sSel;           // the selected row or part, "" = none
		float flAlpha = 1.0f;       // everything drawn is multiplied with it

		// ---- time ---------------------------------------------------------
		// Milliseconds, and the next frame is asked for: call it only from a picture that moves by
		// itself. It stands still unless Animations is Full.
		double Now() const;
		// The part of the appearing between a and b, eased. 0 before a, 1 after b.
		float Seg( float a, float b ) const { return ui::Ease( ( p - a ) / ( b - a ) ); }
		// A number that glides to its target (0.24 s): for what follows a setting.
		float Glide( const char *pszName, float flTo ) const;

		// ---- shapes ---------------------------------------------------------
		void Rect( float x, float y, float rw, float rh, ImU32 col, float flRound = 0.0f ) const;
		void Box( float x, float y, float rw, float rh, ImU32 col, float flWidth = 1.0f, float flRound = 0.0f ) const;
		void DashBox( float x, float y, float rw, float rh, ImU32 col, float flWidth = 1.5f, float flDash = 6.0f, float flGap = 4.0f ) const;
		void Line( float x0, float y0, float x1, float y1, ImU32 col, float flWidth = 1.0f, float flDash = 0.0f, float flGap = 0.0f ) const;
		void Poly( const std::vector<ImVec2> &pts, ImU32 col, float flWidth = 1.5f, bool bClosed = false ) const;
		void Fill( const std::vector<ImVec2> &pts, ImU32 col ) const;   // convex or not
		void Disc( float x, float y, float r, ImU32 col ) const;
		void Ring( float x, float y, float r, ImU32 col, float flWidth = 1.5f ) const;
		void Grad( float x, float y, float rw, float rh, ImU32 a, ImU32 b, bool bSideways = false ) const;
		void Clip( float x, float y, float rw, float rh ) const;
		void Unclip() const { ui::kit::Dl()->PopClipRect(); }

		// ---- text -----------------------------------------------------------
		struct Style
		{
			float s = 13.0f;             // CSS px
			ImU32 c = 0;                 // 0: OnPane2 (Text), OnPane (Label)
			Align a = Align::Left;
			bool  bBold = false;
			bool  bEven = false;         // digits of one width: for numbers
			bool  bMono = false;
			bool  bName = false;         // the face of the program's name
			float k = 0.0f;              // letter spacing, CSS px
			float bg = 0.66f;            // Label: how dark its plate is
		};
		// y is the base line, as in the mock-up.
		void  Text( float x, float y, const std::string &s, const Style &o ) const;
		void  Text( float x, float y, const std::string &s ) const { Text( x, y, s, Style{} ); }
		float TextW( const std::string &s, const Style &o ) const;
		float TextW( const std::string &s ) const { return TextW( s, Style{} ); }
		// 22 high with a plate, y is its top. Returns its width.
		float Label( float x, float y, const std::string &s, const Style &o ) const;
		float Label( float x, float y, const std::string &s ) const { return Label( x, y, s, Style{} ); }
		// A measure as in a technical drawing: a line with two end ticks and its number.
		enum class At : char { Middle, Below, Before, After };
		void  Measure( float x0, float y0, float x1, float y1, const std::string &s, ImU32 col = 0, At eAt = At::Middle, float flWidth = 1.75f ) const;

		// ---- the pointer ----------------------------------------------------
		bool Over( float x, float y, float rw, float rh ) const;
		float mx = -1e4f, my = -1e4f;    // the pointer, or far away

		// "What is this?": names a part of the picture. The smallest part under the pointer wins, its
		// card comes after flDelay seconds; in a plain drawing the rest of the picture steps back.
		void Tip( float x, float y, float rw, float rh, const std::string &sTitle, const std::string &sText = "", float flDelay = 0.0f );
		// The "?" goes to a corner without texts, labels and named parts. For anything else that
		// must not be hidden:
		void Keep( float x, float y, float rw, float rh ) const { m_Taken.push_back( { x, y, rw, rh } ); }

		// An area to click.
		bool Click( const char *pszId, float x, float y, float rw, float rh, bool *pbHover = nullptr );
		// An area to drag: while it is held, dx and dy are the way since the press and v is what
		// flValue was then, so the new value is v + dx * something.
		struct Drag { bool bHover = false, bHeld = false; float dx = 0.0f, dy = 0.0f, v = 0.0f; explicit operator bool() const { return bHeld; } };
		Drag Grab( const char *pszId, float x, float y, float rw, float rh, float flValue = 0.0f );

		// ---- the running game (LiveView.h) ----------------------------------
		// Where the camera stands: cx, cy = the point of the game picture (0..1) in the middle of
		// the pane, z = how wide the whole game picture would be, in base units.
		struct Cam { float cx = 0.5f, cy = 0.5f, z = 0.0f, sy = 1.0f; };   // sy: stretched in height
		Cam  Cover() const;                          // fills the pane
		Cam  Whole() const;                          // all of it, with bars
		Cam  Fit( Cam c ) const;                     // never shows anything beside the game
		Cam  Pixels( int *pnTimes = nullptr ) const; // the middle, every game pixel n x n screen pixels
		// Draws it between x0 and x1; false: there is no picture (HDR, no frame yet) and the pane
		// says why. bEffects: with the Shaders effects that are on.
		bool Game( const Cam &c, bool bEffects = true, float x0 = 0.0f, float x1 = 1e6f );
		// The same picture from the same camera, but only the part of it in this rectangle.
		bool GamePart( const Cam &c, float x, float y, float rw, float rh, float flRound = 0.0f, bool bEffects = true, ImU32 colTint = IM_COL32_WHITE );
		// The camera with which the whole game picture stands exactly there.
		Cam  In( float x, float y, float rw, float rh ) const;
		bool GameReady( std::string *psWhy = nullptr ) const;
		bool GameLive() const;                       // false: its last picture, the game gives none now
		static bool GameHdr();                       // the Shaders effects do not run on it: before and after are the same
		ImVec2 GameSize() const;                     // game pixels
		ImVec2 AtPixel( const Cam &c, float x, float y ) const;   // game pixel -> pane

		// Screen px of a point, for what draws itself (the HUD, the crosshair, today's pictures).
		ImVec2 Px( float x, float y ) const { return ImVec2( m_rc.Min.x + ui::Px( x ), m_rc.Min.y + ui::Px( y ) ); }

		// ---- for the shell ----------------------------------------------------
		// Draws the pane into rc. Returns true while the picture is held down and is the game
		// itself: then the menu gets out of the way.
		static bool Draw( ui::PictureKind eKind, const ImRect &rc, const std::string &sSelected, bool bInput = true );
		// The picture shows what the game shows, so pressing it to see the game makes sense.
		static bool IsGame( ui::PictureKind eKind );

	private:
		struct Part { float x, y, w, h; std::string sTitle, sText; float flDelay; };
		ImU32 A( ImU32 col ) const { return flAlpha >= 1.0f ? col : ui::Dim( col, std::max( 0.0f, flAlpha ) ); }
		void  DrawTips( bool bPlain, int &nCorner, double &flBusy );

		ImRect m_rc;
		// While something glides or runs, what moves may stand between two pixels; what stands stays crisp.
		mutable float m_flFree = 0.0f;          // kit::GlideFree()
		std::vector<ImVec2> *m_pWas = nullptr;  // where the rectangles and lines of text were in the last frame
		mutable size_t m_nWas = 0;
		float FreeAt( ImVec2 a, ImVec2 b = {} ) const;
		bool   m_bInput = true;
		std::vector<Part> m_Parts;
		mutable std::vector<pictures::Box> m_Taken;
	};
}
