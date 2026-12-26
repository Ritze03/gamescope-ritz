// The drawing kit of the overlay: text by role, soft shadows, animated numbers, smooth scrolling and
// edges that fade. No state of the shell, no registry: Controls, Shell, Pane and the pictures use it.
#pragma once

#include "Colors.h"
#include "Tokens.h"

#include "imgui.h"
#include "imgui_internal.h"   // ImRect

#include <cmath>
#include <string>
#include <vector>

namespace gamescope::ui
{
	enum class TextAlign : unsigned char { Left, Right, Center };

	ImFont *FontOf( TypeRole eRole );
	float   FontSizeOf( TypeRole eRole );   // screen px, ImGui's font size

	// One line of text. Roles with even digits (values) draw digits of one width, so a changing number
	// does not tremble; roles with tracking are set tighter. Measure and draw agree.
	ImVec2 MeasureText( TypeRole eRole, const char *pszText, const char *pszEnd = nullptr );
	// Vertically centred in rcClip; text that is too wide ends in "...".
	void   DrawText( const ImRect &rcClip, TypeRole eRole, ImU32 col, const char *pszText,
	                 TextAlign eAlign = TextAlign::Left );

	namespace kit
	{
		ImDrawList *Dl();   // the current window's

		// Dear ImGui's boxes for its programmers (red frames, "conflicting ID") never belong on a player's screen.
		void HideImGuiMessages( ImGuiIO &io );
		// Everything that can be clicked or pointed at is put on the page by this. While the check is on
		// (overlay_e2_ids, tests), two things of one id in one frame are noted, wherever the pointer is.
		// bLive: a press on it does something now.
		bool AddItem( const ImRect &rc, ImGuiID id, const char *pszName, bool bLive = true );
		inline bool                     s_bCheckIds = false;
		inline std::vector<std::string> s_IdConflicts;   // "name at x,y", each once

		// ... and with it what stands where, for whatever wants to press it as a player does.
		struct Item
		{
			std::string sOf, sName;   // the row it belongs to, "side/hud.enabled", and what it is there
			ImRect rc;
			bool bLive = false, bSeen = false;   // bSeen: its middle is not scrolled out of sight
		};
		void NoteItem( const ImRect &rc, const char *pszName, bool bLive, bool bSeen );   // done by AddItem()
		std::vector<Item> Items();        // of the last whole frame; from any thread
		// Whose controls are being drawn, until it goes out of scope.
		struct Of
		{
			explicit Of( std::string s );
			~Of();
			Of( const Of & ) = delete;
			std::string sBefore;
		};

		inline ImRect Inset( const ImRect &rc, float flX, float flY ) { return ImRect( rc.Min.x + flX, rc.Min.y + flY, rc.Max.x - flX, rc.Max.y - flY ); }
		inline ImRect CentreIn( const ImRect &rc, float flW, float flH )
		{
			const ImVec2 c = rc.GetCenter();
			const ImVec2 a( ImFloor( c.x - flW * 0.5f + 0.5f ), ImFloor( c.y - flH * 0.5f + 0.5f ) );
			return ImRect( a, ImVec2( a.x + flW, a.y + flH ) );
		}

		// ---- Text ---------------------------------------------------------
		// flSize overrides the role's size (screen px, ImGui's font size), e.g. a name that shrinks to fit.
		// pos: the left end of the baseline, which comes to stand on a whole pixel.
		void  Text( ImDrawList *pDl, ImVec2 pos, TypeRole eRole, float flSize, ImU32 col, const char *pszText, const char *pszEnd = nullptr );
		float TextWidth( TypeRole eRole, float flSize, const char *pszText, const char *pszEnd = nullptr );
		// The same for a style that is no role (the pictures): weight, tracking and even digits of `t`.
		void  Text( ImDrawList *pDl, ImVec2 pos, const TypeSpec &t, float flSize, ImU32 col, const char *pszText, const char *pszEnd = nullptr );
		float TextWidth( const TypeSpec &t, float flSize, const char *pszText, const char *pszEnd = nullptr );
		float Baseline( float cy, float flSize );   // of a line whose box is centred at cy
		const char *WrapAt( TypeRole eRole, const char *p, const char *pszEnd, float flWidth );   // where the line that starts at p ends
		// Wrapped prose with the design's line height (base units). Returns the height in screen px;
		// col 0 only measures. nMaxLines > 0 cuts at a word and reports it.
		float Prose( const ImVec2 &pos, float flWidth, TypeRole eRole, float flLineH, ImU32 col,
		             const char *pszText, int nMaxLines = 0, bool *pbCut = nullptr, ImVec2 *pvEnd = nullptr );

		// ---- Shapes ---------------------------------------------------------
		ImU32 Mix( ImU32 a, ImU32 b, float t );
		inline ImU32 Fade( ImU32 col, float flAlpha ) { return Dim( col, flAlpha ); }
		void Rim( const ImRect &rc, float flRound, ImU32 col );                     // 1 px just inside
		void Ring( const ImRect &rc, float flRound, ImU32 col, float flWidth );     // just inside, any width
		void Line( ImVec2 a, ImVec2 b, ImU32 col, float flWidth );
		// A blurred shadow around rc, nothing below it: the window is see-through.
		void Shadow( ImDrawList *pDl, const ImRect &rc, float flRound, float flDown, float flBlur, float flAlpha );
		// What floats: shadow, solid ground, rim.
		void Floating( ImDrawList *pDl, const ImRect &rc, float flRound, ImU32 colGround, float flDown, float flBlur, float flAlpha );

		// Small glyphs on the icon stroke (1.5 base). flTurn: degrees, clockwise.
		void ChevronRight( ImVec2 c, ImU32 col, float flW = 4.5f, float flH = 9.0f );
		void ChevronDown( ImVec2 c, ImU32 col, float flTurn = 0.0f );   // 8 x 4 (10 x 6 with its stroke)
		void Cross( ImVec2 c, ImU32 col, float flSize = 10.0f );
		void Plus( ImVec2 c, ImU32 col );
		void Minus( ImVec2 c, ImU32 col );
		void Loupe( ImVec2 c, ImU32 col );
		void ArrowBack( ImVec2 c, ImU32 col );   // the mark: a way back to the default
		void ArrowUp( ImVec2 c, ImU32 col );     // ... comes from the parent profile
		void Mouse( ImVec2 c, ImU32 col );       // a mouse with its right button filled
		void Radio( ImVec2 c, float flDiameter, bool bOn );   // base units
		void Keycap( const ImRect &rc, const char *pszText, bool bHover );
		float KeycapWidth( const char *pszText );  // px

		// ---- Motion ---------------------------------------------------------
		// A number that glides to its target: from where it is, over flSeconds, ease-out cubic. The
		// first call for a key starts at flFirst (default: at the target). Honours Animations.
		float Glide( ImGuiID id, float flTarget, float flSeconds, Motion eMotion = Motion::Move );
		float GlideFrom( ImGuiID id, float flFirst, float flTarget, float flSeconds, Motion eMotion = Motion::Move );
		void  SetGlide( ImGuiID id, float flValue );      // jump there
		inline float Hover( ImGuiID id, bool bOn ) { return Glide( id ^ 0x5bd1e995u, bOn ? 1.0f : 0.0f, tok::kDurState, Motion::Fade ); }
		bool  Moving();         // something glided this frame: draw another one
		void  NoteMoving();
		void  BeginFrame();     // once per frame, before anything draws
		void  Forget();         // the menu is gone

		// ---- Moving by less than a pixel --------------------------------------
		// At rest everything stands on whole pixels. So lay a thing out where it ENDS, on whole pixels as
		// ever, and slide what was drawn by what is still missing: everything drawn while the Slide lives
		// moves by v, fractions included, text too, and the last step ends on the pixel without a hop.
		// Clip rectangles pushed meanwhile move along and get a soft edge (all but what the clip
		// around the Slide cuts off); bClip: also with v = 0, for one that grows. Slides can be nested.
		// What the pointer meets stays where it ends. The finished frame has to go through ApplyFades().
		struct Slide
		{
			explicit Slide( ImVec2 v, bool bClip = false, ImDrawList *pDl = nullptr );   // px; the current window's list
			~Slide() { End(); }
			Slide( const Slide & ) = delete;
			void End();
		private:
			ImDrawList *m_pDl = nullptr;
			ImVec2 m_v;
			ImVec4 m_rcOuter;
			int    m_nVtx = 0, m_nCmd = 0;
			size_t m_nEdge = 0;
		};
		// A filled rectangle. In a Slide its straight edges are soft, else they are cut to whole pixels as
		// ImGui does. flFree 0..1: how far they may stand between two pixels, for one that grows by itself.
		// Rounded ones are always exact.
		void  Box( ImDrawList *pDl, ImVec2 a, ImVec2 b, ImU32 col, float flRound = 0.0f, ImDrawFlags nFlags = 0, float flFree = 0.0f );
		void  Grad( ImDrawList *pDl, ImVec2 a, ImVec2 b, ImU32 tl, ImU32 tr, ImU32 br, ImU32 bl );
		inline float  Whole( float fl ) { return ImCeil( fl - 0.5f ); }   // the pixel edge such a cut falls on
		inline ImVec2 Whole( ImVec2 v ) { return ImVec2( Whole( v.x ), Whole( v.y ) ); }
		// For flFree: 1 while the number glides, down to 0 as it arrives.
		float GlideFree( ImGuiID id );

		// ---- The card at the pointer ------------------------------------------
		// Says what the thing under the pointer is. Call it every frame while the pointer is there;
		// it comes after flDelay seconds. DrawTip() once, after everything else.
		void Tip( const char *pszTitle, const char *pszText = "", float flDelay = 0.22f );
		void DrawTip( ImDrawList *pDl );

		// ---- Scrolling --------------------------------------------------------
		// One goal, one position. The wheel and keys move the goal, every frame covers half of what is
		// left in 45 ms.
		struct Scroll
		{
			float flPos = 0.0f, flGoal = 0.0f;   // screen px
			float flView = 0.0f, flContent = 0.0f;

			float Max() const { return ImMax( 0.0f, flContent - flView ); }
			// Draw the content at Pos(), in a Slide of Rest(): crisp while it stands, smooth while it moves.
			float  Pos() const { return std::round( flPos ); }
			ImVec2 Rest() const { return ImVec2( 0.0f, flPos != flGoal ? Pos() - flPos : 0.0f ); }
			void  Jump( float fl ) { flPos = flGoal = ImClamp( fl, 0.0f, Max() ); }
			void  To( float fl ) { flGoal = ImClamp( fl, 0.0f, Max() ); }
			// Brings [y0, y1] (px from the content's top) into view; if it is taller than the room, y0 stays.
			void  Reveal( float y0, float y1, float flMargin );
			void  Step( float flViewPx, float flContentPx, bool bWheel );   // once per frame
		};
		// The bar beside it, in px of its track. The thumb never gets shorter than flMin.
		struct Thumb { float y = 0.0f, h = 0.0f; };
		Thumb ThumbAt( const Scroll &s, float flAt, float flTrack, float flMin );
		float ThumbTo( const Scroll &s, const Thumb &t, float flTrack );   // where a thumb at t.y puts the content
		float ScrollTowards( float flPos, float flGoal, float flDeltaTime );   // the rule, for tests

		// Everything in the current window's draw list from here on fades out towards its edges:
		// flTop px below rc's top, flBottom px above its bottom. Call at the end of the window's drawing;
		// it is applied to the finished frame.
		void FadeEdges( const ImRect &rc, float flTop, float flBottom );
		// ... and to a whole draw list: everything drawn since nFirstVtx gets this much of its alpha.
		// Rounds the upper corners of everything that was clipped to rc (a picture knows only rectangles).
		void RoundTop( const ImRect &rc, float flRound );   // px
		void FadeVertices( ImDrawList *pDl, int nFirstVtx, float flAlpha, float flGrey = 0.0f );   // flGrey 1: no colour left
		void ApplyFades( ImDrawData *pData );
	}
}
