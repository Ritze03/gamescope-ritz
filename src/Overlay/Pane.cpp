#include "Pane.h"

#include "Config/ConfigManager.h"
#include "Fonts.h"
#include "LiveView.h"
#include "Palette.h"
#include "gamescope_shared.h"
#include "PaneViews.h"
#include "Pictures.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <utility>

extern std::atomic<GamescopeAppTextureColorspace> g_eLastBaseLayerColorspace;   // rendervulkan.cpp

namespace gamescope::overlay
{
	using namespace gamescope::ui;
	using ui::PictureKind;

	// PaneInput.cpp, PaneOther.cpp
	void View_Keyboard( Pane &p );
	void View_Autoclicker( Pane &p );
	void View_NullBinds( Pane &p );
	void View_RecordSteps( Pane &p );
	void View_TrueSens( Pane &p );
	void View_AudioCurve( Pane &p );
	void View_Envelope( Pane &p );
	void View_HdrCurve( Pane &p );
	void View_Gamut( Pane &p );
	void View_Ramp( Pane &p );
	void View_About( Pane &p );
	void View_ColorPicker( Pane &p );

	// About frames and time: PaneFrames.cpp, PaneTiming.cpp, PaneDelay.cpp.
	void View_Strip( Pane &p );
	void View_Cost( Pane &p );
	void View_DebugViews( Pane &p );
	void View_MouseTurn( Pane &p );
	void View_Shutter( Pane &p );
	void View_Timing( Pane &p );
	void View_Rate( Pane &p );
	void View_Pace( Pane &p );
	void View_NumberTrace( Pane &p );

	namespace
	{
		// ---- the pictures ---------------------------------------------------
		void View_Live( Pane &p )
		{
			// The learned kind has nothing to look at but its price.
			if ( p.sSel == "framegen.expert" && config::LiveSettings().framegen.motion_version == "learned" )
				return View_Cost( p );
			p.Game( p.Cover() );
		}

		struct View
		{
			PictureKind eKind;
			void     ( *fn )( Pane & );
			bool        bPlain;                  // a drawing on its own ground, not on the game
			bool     ( *fnGame )() = nullptr;    // it is the game itself (now): press it to see it
		};
		bool Yes() { return true; }

		// THE TABLE: one line per kind. A kind without a line shows the game.
		constexpr View kViews[] = {
			{ PictureKind::Live,               View_Live,                                 false, Yes },
			{ PictureKind::LiveCompare,        View_Split,                                false, Yes },
			{ PictureKind::SharpCompare,       View_Split,                                false, Yes },
			{ PictureKind::AdaptiveBrightness, View_Split,                                false, Yes },
			{ PictureKind::UiBox,              View_UiBox,                                false },
			{ PictureKind::Hud,                View_Hud,                                  false, [] { return config::LiveSettings().fps_display.enabled; } },
			{ PictureKind::Crosshair,          View_Crosshair,                            false, [] { return config::LiveSettings().crosshair.enabled; } },
			{ PictureKind::Zoom,               View_Zoom,                                 false },
			{ PictureKind::Cursor,             View_Pointer,                              true },
			{ PictureKind::FrameGen,           View_Strip,                                true },
			{ PictureKind::FrameTiming,        View_Timing,                               true },
			{ PictureKind::MotionBlur,         View_Shutter,                              false },
			{ PictureKind::Scaling,            View_Screen,                               true },
			{ PictureKind::AudioCurve,         View_AudioCurve,                           true },
			{ PictureKind::HdrCurve,           View_HdrCurve,                             true },
			{ PictureKind::NullBinds,          View_NullBinds,                            true },
			{ PictureKind::Autoclicker,        View_Autoclicker,                          true },
			{ PictureKind::TrueSens,           View_TrueSens,                             true },
			{ PictureKind::ToastPlacement,     View_Window,                               true },
			{ PictureKind::SplitPreview,       View_ScreenSplit,                          false, Yes },
			{ PictureKind::CrosshairHide,      View_CrosshairHide,                        true },
			{ PictureKind::Aim,                View_Aim,                                  true },
			{ PictureKind::Pixels,             View_Pixels,                               true },
			{ PictureKind::Menu,               View_Menu,                                 true },
			{ PictureKind::Window,             View_Window,                               true },
			{ PictureKind::Cost,               View_Cost,                                 true },
			{ PictureKind::MouseTurn,          View_MouseTurn,                            false },
			{ PictureKind::DebugViews,         View_DebugViews,                           false },
			{ PictureKind::NumberTrace,        View_NumberTrace,                          true },
			{ PictureKind::Rate,               View_Rate,                                 true },
			{ PictureKind::Pace,               View_Pace,                                 true },
			{ PictureKind::Keyboard,           View_Keyboard,                             true },
			{ PictureKind::RecordSteps,        View_RecordSteps,                          true },
			{ PictureKind::Envelope,           View_Envelope,                             true },
			{ PictureKind::Gamut,              View_Gamut,                                true },
			{ PictureKind::Ramp,               View_Ramp,                                 true },
			{ PictureKind::About,              View_About,                                true },
			{ PictureKind::ColorPicker,        View_ColorPicker,                          true },
		};
		const View &ViewOf( PictureKind eKind )
		{
			for ( const View &v : kViews )
				if ( v.eKind == eKind )
					return v;
			return kViews[ 0 ];
		}

		// Text of a picture: the design's CSS size and one of the bundled faces.
		TypeSpec Spec( const Pane::Style &o )
		{
			return { o.bMono ? Family::Mono : Family::Sans, o.bName ? 600 : o.bBold ? 500 : 400, o.s, o.s, o.s > 0.0f ? o.k / o.s : 0.0f, o.bEven };
		}
		float FontPx( const Pane::Style &o ) { return fonts::RasterSize( ui::Px( o.s * kEmToFont ) ); }

		// Since when each kind is on screen; one that was gone for a frame appears again.
		struct { double flAt = 0.0; int nSeen = -9; int nCorner = 0; double flBusy = 0.0; std::vector<ImVec2> was; } s_Shown[ (int)PictureKind::Count ];
	}

	bool Pane::IsGame( PictureKind eKind ) { const View &v = ViewOf( eKind ); return v.fnGame && v.fnGame(); }

	double Pane::Now() const
	{
		if ( GetAnimations() != Animations::Full )
			return 1e6;
		kit::NoteMoving();
		m_flFree = 1.0f;
		return ImGui::GetTime() * 1000.0;
	}
	float Pane::Glide( const char *pszName, float flTo ) const
	{
		const ImGuiID id = ImGui::GetID( pszName );
		const float fl = kit::Glide( id, flTo, tok::kDurSurface );
		m_flFree = std::max( m_flFree, kit::GlideFree( id ) );
		return fl;
	}
	float Pane::FreeAt( ImVec2 a, ImVec2 b ) const
	{
		if ( !m_pWas )
			return 0.0f;
		const size_t n = std::exchange( m_nWas, m_nWas + 2 );
		if ( m_pWas->size() < n + 2 )
			m_pWas->resize( n + 2 );
		const ImVec2 a0 = std::exchange( ( *m_pWas )[ n ], a ), b0 = std::exchange( ( *m_pWas )[ n + 1 ], b );
		return a0.x != a.x || a0.y != a.y || b0.x != b.x || b0.y != b.y ? m_flFree : 0.0f;
	}

	// ---- shapes ---------------------------------------------------------------
	void Pane::Rect( float x, float y, float rw, float rh, ImU32 col, float flRound ) const
	{
		const ImVec2 a = Px( x, y ), b = Px( x + rw, y + rh );
		const float flFree = FreeAt( a, b );
		if ( rw > 0.0f && rh > 0.0f )
			kit::Box( kit::Dl(), a, b, A( col ), ui::Px( flRound ), 0, flFree );
	}
	void Pane::Box( float x, float y, float rw, float rh, ImU32 col, float flWidth, float flRound ) const
	{
		ImDrawList *pDl = kit::Dl();
		pDl->PathRect( Px( x, y ), Px( x + rw, y + rh ), ui::Px( flRound ) );
		pDl->PathStroke( A( col ), ImDrawFlags_Closed, ui::Px( flWidth ) );
	}
	void Pane::DashBox( float x, float y, float rw, float rh, ImU32 col, float flWidth, float flDash, float flGap ) const
	{
		Line( x, y, x + rw, y, col, flWidth, flDash, flGap );
		Line( x + rw, y, x + rw, y + rh, col, flWidth, flDash, flGap );
		Line( x + rw, y + rh, x, y + rh, col, flWidth, flDash, flGap );
		Line( x, y + rh, x, y, col, flWidth, flDash, flGap );
	}
	void Pane::Line( float x0, float y0, float x1, float y1, ImU32 col, float flWidth, float flDash, float flGap ) const
	{
		const float flLen = std::hypot( x1 - x0, y1 - y0 );
		if ( flLen <= 0.0f )
			return;
		if ( flDash <= 0.0f )
			return kit::Line( Px( x0, y0 ), Px( x1, y1 ), A( col ), ui::Px( flWidth ) );
		const float dx = ( x1 - x0 ) / flLen, dy = ( y1 - y0 ) / flLen, flStep = flDash + ( flGap > 0.0f ? flGap : flDash );
		for ( float f = 0.0f; f < flLen; f += flStep )
		{
			const float e = std::min( flLen, f + flDash );
			kit::Line( Px( x0 + dx * f, y0 + dy * f ), Px( x0 + dx * e, y0 + dy * e ), A( col ), ui::Px( flWidth ) );
		}
	}
	void Pane::Poly( const std::vector<ImVec2> &pts, ImU32 col, float flWidth, bool bClosed ) const
	{
		ImDrawList *pDl = kit::Dl();
		for ( const ImVec2 &v : pts )
			pDl->PathLineTo( Px( v.x, v.y ) );
		pDl->PathStroke( A( col ), bClosed ? ImDrawFlags_Closed : 0, ui::Px( flWidth ) );
	}
	void Pane::Fill( const std::vector<ImVec2> &pts, ImU32 col ) const
	{
		// ImGui fills a shape with a dent only when its corners go round clockwise.
		float flArea = 0.0f;
		for ( size_t i = 0; i < pts.size(); i++ )
		{
			const ImVec2 &a = pts[ i ], &b = pts[ ( i + 1 ) % pts.size() ];
			flArea += a.x * b.y - b.x * a.y;
		}
		ImDrawList *pDl = kit::Dl();
		for ( size_t i = 0; i < pts.size(); i++ )
		{
			const ImVec2 &v = pts[ flArea >= 0.0f ? i : pts.size() - 1 - i ];
			pDl->PathLineTo( Px( v.x, v.y ) );
		}
		pDl->PathFillConcave( A( col ) );
	}
	void Pane::Disc( float x, float y, float r, ImU32 col ) const { kit::Dl()->AddCircleFilled( Px( x, y ), ui::Px( r ), A( col ) ); }
	void Pane::Ring( float x, float y, float r, ImU32 col, float flWidth ) const { kit::Dl()->AddCircle( Px( x, y ), ui::Px( r ), A( col ), 0, ui::Px( flWidth ) ); }
	void Pane::Grad( float x, float y, float rw, float rh, ImU32 a, ImU32 b, bool bSideways ) const
	{
		a = A( a );
		b = A( b );
		kit::Grad( kit::Dl(), Px( x, y ), Px( x + rw, y + rh ), a, bSideways ? b : a, b, bSideways ? a : b );
	}
	void Pane::Clip( float x, float y, float rw, float rh ) const { kit::Dl()->PushClipRect( Px( x, y ), Px( x + rw, y + rh ), true ); }

	// ---- text -------------------------------------------------------------------
	float Pane::TextW( const std::string &s, const Style &o ) const { return kit::TextWidth( Spec( o ), FontPx( o ), s.c_str() ) / Scale(); }
	void Pane::Text( float x, float y, const std::string &s, const Style &o ) const
	{
		const float flSize = FontPx( o );
		const float flX = o.a == Align::Left ? x : x - TextW( s, o ) * ( o.a == Align::Center ? 0.5f : 1.0f );
		Keep( flX, y - o.s, TextW( s, o ), o.s * 1.3f );
		const ImVec2 v = Px( flX, y );
		const float flFree = FreeAt( v );
		const kit::Slide slide( ImVec2( ( v.x - std::round( v.x ) ) * flFree, ( v.y - std::round( v.y ) ) * flFree ) );
		kit::Text( kit::Dl(), v, Spec( o ), flSize, A( o.c ? o.c : Col( Role::OnPane2 ) ), s.c_str() );
	}
	float Pane::Label( float x, float y, const std::string &s, const Style &o_ ) const
	{
		Style o = o_;
		if ( o.s == 13.0f )
			o.s = 12.5f;
		o.c = o.c ? o.c : Col( Role::OnPane );
		o.a = Align::Left;
		const float flW = TextW( s, o ) + 14.0f, x0 = o_.a == Align::Right ? x - flW : o_.a == Align::Center ? x - flW * 0.5f : x;
		Keep( x0, y, flW, 22.0f );
		Rect( x0, y, flW, 22.0f, palette::Black( o.bg ), 5.0f );
		Text( x0 + 7.0f, y + 15.5f, s, o );
		return flW;
	}
	void Pane::Measure( float x0, float y0, float x1, float y1, const std::string &s, ImU32 col, At eAt, float flWidth ) const
	{
		const bool bUp = x0 == x1;
		col = col ? col : Col( Role::OnPane );
		for ( int i = 0; i < 2; i++ )       // first its dark halo
		{
			const ImU32 c = i ? col : palette::Black( 0.70f );
			const float t = i ? flWidth : 4.5f, k = i ? 4.0f : 5.0f;
			Line( x0, y0, x1, y1, c, t );
			if ( bUp )
			{
				Line( x0 - k, y0, x0 + k, y0, c, t );
				Line( x0 - k, y1, x0 + k, y1, c, t );
			}
			else
			{
				Line( x0, y0 - k, x0, y0 + k, c, t );
				Line( x1, y1 - k, x1, y1 + k, c, t );
			}
		}
		if ( s.empty() )
			return;
		const float cx = ( x0 + x1 ) * 0.5f, cy = ( y0 + y1 ) * 0.5f;
		if ( bUp )
			Label( eAt == At::Before ? x0 - 9.0f : x0 + 9.0f, cy - 11.0f, s, { .a = eAt == At::Before ? Align::Right : Align::Left, .bEven = true } );
		else if ( eAt == At::Before )
			Label( x0 - 9.0f, y0 - 11.0f, s, { .a = Align::Right, .bEven = true } );
		else if ( eAt == At::After )
			Label( x1 + 9.0f, y0 - 11.0f, s, { .bEven = true } );
		else
			Label( cx, eAt == At::Below ? y0 + 9.0f : y0 - 31.0f, s, { .a = Align::Center, .bEven = true } );
	}

	// ---- the pointer --------------------------------------------------------------
	bool Pane::Over( float x, float y, float rw, float rh ) const { return mx >= x && mx < x + rw && my >= y && my < y + rh; }

	void Pane::Tip( float x, float y, float rw, float rh, const std::string &sTitle, const std::string &sText, float flDelay )
	{
		if ( rw < 0.0f ) { x += rw; rw = -rw; }
		if ( rh < 0.0f ) { y += rh; rh = -rh; }
		m_Parts.push_back( { x, y, rw, rh, sTitle, sText, flDelay } );
		Keep( x, y, rw, rh );
	}

	namespace
	{
		bool Item( const Pane &p, const char *pszId, float x, float y, float rw, float rh, bool bInput, bool *pbHover, bool *pbHeld )
		{
			const ImRect rc( p.Px( x, y ), p.Px( x + rw, y + rh ) );
			const ImGuiID id = ImGui::GetID( pszId );
			*pbHover = *pbHeld = false;
			if ( !bInput || !kit::AddItem( rc, id, pszId ) )
				return false;
			return ImGui::ButtonBehavior( rc, id, pbHover, pbHeld, ImGuiButtonFlags_PressedOnClick | ImGuiButtonFlags_AllowOverlap );
		}
	}

	bool Pane::Click( const char *pszId, float x, float y, float rw, float rh, bool *pbHover )
	{
		bool bHover, bHeld;
		const bool bPressed = Item( *this, pszId, x, y, rw, rh, m_bInput, &bHover, &bHeld );
		if ( pbHover )
			*pbHover = bHover;
		return bPressed;
	}

	Pane::Drag Pane::Grab( const char *pszId, float x, float y, float rw, float rh, float flValue )
	{
		static float s_flAtPress = 0.0f;     // one thing is dragged at a time
		static ImVec2 s_vPress;
		Drag d;
		if ( Item( *this, pszId, x, y, rw, rh, m_bInput, &d.bHover, &d.bHeld ) )
		{
			s_flAtPress = flValue;
			s_vPress = ImGui::GetIO().MousePos;
		}
		if ( d.bHeld )
		{
			const ImVec2 m = ImGui::GetIO().MousePos;
			d.dx = ( m.x - s_vPress.x ) / Scale();
			d.dy = ( m.y - s_vPress.y ) / Scale();
			d.v = s_flAtPress;
			SetPointerDragActive( true );
		}
		return d;
	}

	// The part under the pointer, its card, and the "?" that says there is one.
	void Pane::DrawTips( bool bPlain, int &nCorner, double &flBusy )
	{
		static Part  s_Shown;
		static float s_flShown = 0.0f;
		const bool bInside = m_bInput && Over( 0.0f, 0.0f, w, h ) && !ImGui::IsAnyItemActive();
		if ( m_Parts.empty() )
		{
			s_flShown = 0.0f;
			return;
		}
		// The "?" stays while its corner is free. It leaves one that is taken for longer than a glide
		// takes, but never during a drag nor from under the pointer. flBusy: since when, 0 = it is free.
		pictures::Box at = pictures::HelpAt( nCorner, w, h );
		const int nFree = pictures::HelpCorner( nCorner, w, h, m_Taken );
		const double flNow = ImGui::GetTime();
		if ( nFree == nCorner || ImGui::IsAnyItemActive() || Over( at.x - 7.0f, at.y - 7.0f, at.w + 14.0f, at.h + 14.0f ) )
			flBusy = 0.0;
		else if ( flBusy == 0.0 )
			flBusy = flNow;
		if ( flBusy < 0.0 || ( flBusy > 0.0 && flNow - flBusy > 0.3 ) )
		{
			nCorner = nFree;
			flBusy = 0.0;
			at = pictures::HelpAt( nCorner, w, h );
		}
		else if ( flBusy > 0.0 )
			kit::NoteMoving();
		Tip( at.x - 1.0f, at.y - 1.0f, 28.0f, 28.0f, "What is this?", "Point at a line, a block or a colour: each part says what it means." );
		const Part *pAt = nullptr;
		for ( const Part &q : m_Parts )
		{
			const float ex = std::max( 4.0f, ( 12.0f - q.w ) * 0.5f ), ey = std::max( 4.0f, ( 12.0f - q.h ) * 0.5f );
			if ( bInside && Over( q.x - ex, q.y - ey, q.w + 2.0f * ex, q.h + 2.0f * ey ) && ( !pAt || q.w * q.h < pAt->w * pAt->h ) )
				pAt = &q;
		}
		if ( pAt )
			s_Shown = *pAt;
		const float flDur = MotionDuration( 0.12f, Motion::Fade ), flStep = flDur > 0.0f ? ImGui::GetIO().DeltaTime / flDur : 1.0f;
		s_flShown = std::clamp( s_flShown + ( pAt ? flStep : -flStep ), 0.0f, 1.0f );
		if ( s_flShown > 0.0f && s_flShown < 1.0f )
			kit::NoteMoving();

		const Part &c = s_Shown;
		const bool bHelp = s_flShown > 0.0f && c.sTitle == "What is this?";
		flAlpha = 1.0f;
		if ( s_flShown > 0.0f && bPlain )
		{
			const float e = c.w < 6.0f || c.h < 6.0f ? 5.0f : 3.0f;
			const float x0 = std::max( 1.0f, c.x - e ), y0 = std::max( 1.0f, c.y - e ), x1 = std::min( w - 1.0f, c.x + c.w + e ), y1 = std::min( h - 1.0f, c.y + c.h + e );
			flAlpha = s_flShown;
			const ImU32 col = WithAlpha( Col( Role::PaneGround ), 0.52f );
			Rect( 0.0f, 0.0f, w, y0, col );
			Rect( 0.0f, y1, w, h - y1, col );
			Rect( 0.0f, y0, x0, y1 - y0, col );
			Rect( x1, y0, w - x1, y1 - y0, col );
			Box( x0, y0, x1 - x0, y1 - y0, Accent( 1.0f ), 1.5f, 5.0f );
			flAlpha = 1.0f;
		}
		const float x = at.x + at.w * 0.5f, y = at.y + at.h * 0.5f;
		Disc( x, y, 10.0f, bHelp ? Accent( 1.0f ) : bInside ? Col( Role::OnPane ) : WithAlpha( Col( Role::PaneGround ), 0.72f ) );
		if ( !bHelp && !bInside )
			Ring( x, y, 9.4f, palette::White( 0.34f ), 1.2f );
		Text( x, y + 4.6f, "?", { .c = bHelp || bInside ? Col( Role::Ink ) : Col( Role::OnPane ), .a = Align::Center, .bBold = true } );
		if ( pAt )
			kit::Tip( pAt->sTitle.c_str(), pAt->sText.c_str(), pAt->flDelay );
	}

	// ---- the running game ------------------------------------------------------------
	namespace
	{
		// Large enough for the pane it is asked for, never more than it gets drawn.
		const LivePicture &Whole_( float w, float h ) { return LiveView_GetWhole( ImVec2( ui::Px( w ), ui::Px( h ) ) ); }
		float Aspect( const LivePicture &g ) { return g.nGameHeight > 0 ? (float)g.nGameWidth / (float)g.nGameHeight : 16.0f / 9.0f; }
	}
	bool Pane::GameReady( std::string *psWhy ) const
	{
		const LivePicture &g = Whole_( w, h );
		if ( psWhy )
			*psWhy = g.Has() || g.eStatus == LiveStatus::Starting ? "" : g.pszReason;
		return g.Has();
	}
	bool Pane::GameLive() const { return Whole_( w, h ).eStatus != LiveStatus::Still; }
	bool Pane::GameHdr() { return ColorspaceIsHDR( g_eLastBaseLayerColorspace.load( std::memory_order_relaxed ) ); }
	ImVec2 Pane::GameSize() const { const LivePicture &g = Whole_( w, h ); return ImVec2( (float)std::max( 1, g.nGameWidth ), (float)std::max( 1, g.nGameHeight ) ); }
	Pane::Cam Pane::Cover() const { return Fit( { 0.5f, 0.5f, std::max( w, h * Aspect( Whole_( w, h ) ) ) } ); }
	Pane::Cam Pane::Whole() const { return { 0.5f, 0.5f, std::min( w, h * Aspect( Whole_( w, h ) ) ) }; }
	Pane::Cam Pane::In( float x, float y, float rw, float rh ) const
	{
		return { ( w * 0.5f - x ) / rw, ( h * 0.5f - y ) / rh, rw, rh / rw * Aspect( Whole_( w, h ) ) };
	}
	Pane::Cam Pane::Fit( Cam c ) const
	{
		const float a = Aspect( Whole_( w, h ) );
		c.z = std::max( c.z, std::max( w, h * a ) );
		const float hx = std::min( 0.5f, w / c.z * 0.5f ), hy = std::min( 0.5f, h * a / c.z * 0.5f );
		c.cx = std::clamp( c.cx, hx, 1.0f - hx );
		c.cy = std::clamp( c.cy, hy, 1.0f - hy );
		return c;
	}
	Pane::Cam Pane::Pixels( int *pnTimes ) const
	{
		// As small as possible with the pane still full of the one-to-one copy (LiveView.h: 640 x 400).
		const int n = std::max( { 2, (int)std::ceil( ui::Px( w ) / 640.0f ), (int)std::ceil( ui::Px( h ) / 400.0f ) } );
		if ( pnTimes )
			*pnTimes = n;
		return Fit( { 0.5f, 0.5f, GameSize().x * (float)n / Scale() } );
	}
	ImVec2 Pane::AtPixel( const Cam &c, float x, float y ) const
	{
		const ImVec2 v = GameSize();
		return ImVec2( w * 0.5f + ( x / v.x - c.cx ) * c.z, h * 0.5f + ( y / v.y - c.cy ) * c.z * v.y / v.x );
	}
	bool Pane::Game( const Cam &c, bool bEffects, float x0, float x1 )
	{
		std::string sWhy;
		if ( !GameReady( &sWhy ) )
		{
			if ( sWhy.empty() )
				return false;     // the first one is on its way and fades in
			Text( w * 0.5f, h * 0.5f - 2.0f, sWhy, { .s = 14.0f, .c = Col( Role::OnPane ), .a = Align::Center, .bBold = true } );
			Text( w * 0.5f, h * 0.5f + 20.0f, "Hold V to see the game", { .a = Align::Center } );
			return false;
		}
		x0 = std::clamp( x0, 0.0f, w );
		x1 = std::clamp( x1, 0.0f, w );
		return GamePart( c, x0, 0.0f, x1 - x0, h, 0.0f, bEffects );
	}
	bool Pane::GamePart( const Cam &c, float x, float y, float rw, float rh, float flRound, bool bEffects, ImU32 colTint )
	{
		const LivePicture &all = Whole_( w, h );
		if ( !all.Has() || rw <= 0.0f || rh <= 0.0f )
			return false;
		const float a = Aspect( all ), gw = (float)all.nGameWidth, gh = (float)all.nGameHeight, zy = c.z / a * c.sy;
		// The part of rw x rh the game reaches, and what of the game that is, 0..1.
		const float gx0 = std::max( 0.0f, c.cx + ( x - w * 0.5f ) / c.z ), gx1 = std::min( 1.0f, c.cx + ( x + rw - w * 0.5f ) / c.z ),
		            gy0 = std::max( 0.0f, c.cy + ( y - h * 0.5f ) / zy ), gy1 = std::min( 1.0f, c.cy + ( y + rh - h * 0.5f ) / zy );
		if ( gx1 <= gx0 || gy1 <= gy0 )
			return false;
		// Closer than the whole game: a sharp copy of what the pane sees, one for each picture.
		const float flPx = ui::Px( c.z ) / gw, vw = std::min( 1.0f, w / c.z ) * gw, vh = std::min( 1.0f, h / zy ) * gh;
		const LivePicture *pPic = &all;
		if ( vw < gw * 0.85f )
		{
			char szId[ 24 ];
			snprintf( szId, sizeof( szId ), "pane%08x", ImGui::GetID( "live" ) );
			const LivePicture &part = LiveView_GetRegion( szId, ImVec2( c.cx, c.cy ), ImVec2( std::ceil( vw ) + 2.0f, std::ceil( vh ) + 2.0f ),
				flPx < 1.0f ? ImVec2( vw * flPx, vh * flPx * c.sy ) : ImVec2( 0.0f, 0.0f ) );
			// One paint old: while the view moves it may miss an edge, the whole game does not.
			const float e = 1.5f;
			if ( part.Has() && part.rcGame.Min.x <= gx0 * gw + e && part.rcGame.Min.y <= gy0 * gh + e && part.rcGame.Max.x >= gx1 * gw - e && part.rcGame.Max.y >= gy1 * gh - e )
				pPic = &part;
		}
		const ImVec2 uv0 = pPic->Uv( ImVec2( gx0 * gw, gy0 * gh ) ), uv1 = pPic->Uv( ImVec2( gx1 * gw, gy1 * gh ) );
		const ImU32 nAlpha = (ImU32)( (float)( colTint >> 24 ) * std::min( 1.0f, all.flShown / 0.16f ) ), col = ( colTint & 0x00ffffffu ) | ( nAlpha << 24 );
		if ( all.flShown < 0.16f )
			kit::NoteMoving();
		// Close enough to count them, the game's pixels are hard squares.
		const ImGuiPlatformIO &io = ImGui::GetPlatformIO();
		const bool bHard = pPic != &all && flPx > 1.9f && io.DrawCallback_SetSamplerNearest;
		if ( bHard )
			kit::Dl()->AddCallback( io.DrawCallback_SetSamplerNearest, nullptr );
		kit::Dl()->AddImageRounded( bEffects ? pPic->texAfter : pPic->texBefore,
			Px( w * 0.5f + ( gx0 - c.cx ) * c.z, h * 0.5f + ( gy0 - c.cy ) * zy ), Px( w * 0.5f + ( gx1 - c.cx ) * c.z, h * 0.5f + ( gy1 - c.cy ) * zy ),
			uv0, uv1, A( col ), ui::Px( flRound ) );
		if ( bHard )
			kit::Dl()->AddCallback( io.DrawCallback_SetSamplerLinear, nullptr );
		return true;
	}

	// ---- the frame around a picture -----------------------------------------------------
	bool Pane::Draw( PictureKind eKind, const ImRect &rc, const std::string &sSelected, bool bInput )
	{
		const View &v = ViewOf( eKind );
		const double flNow = ImGui::GetTime();
		auto &shown = s_Shown[ (int)v.eKind ];
		if ( ImGui::GetFrameCount() - shown.nSeen > 1 )
		{
			shown.flAt = flNow;
			shown.nCorner = 0;
			shown.flBusy = -1.0;      // finds its corner at once
		}
		shown.nSeen = ImGui::GetFrameCount();
		Pane c;
		c.m_rc = rc;
		c.m_bInput = bInput;
		c.w = rc.GetWidth() / Scale();
		c.h = rc.GetHeight() / Scale();
		c.sSel = sSelected;
		const Animations eAnim = GetAnimations();
		const float flDur = eAnim == Animations::Full ? 0.42f : eAnim == Animations::Reduced ? tok::kDurState : 0.0f;
		c.p = flDur > 0.0f ? std::clamp( (float)( flNow - shown.flAt ) / flDur, 0.0f, 1.0f ) : 1.0f;
		c.m_flFree = std::min( 1.0f, 4.0f * ( 1.0f - c.p ) );
		c.m_pWas = &shown.was;
		if ( c.p < 1.0f )
			kit::NoteMoving();
		const ImVec2 m = ImGui::GetIO().MousePos;
		if ( bInput && rc.Contains( m ) )
		{
			c.mx = ( m.x - rc.Min.x ) / Scale();
			c.my = ( m.y - rc.Min.y ) / Scale();
		}

		ImGui::PushID( "pane" );
		ImGui::PushID( (int)v.eKind );
		ImGui::PushClipRect( rc.Min, rc.Max, true );
		c.Rect( 0.0f, 0.0f, c.w, c.h, WithAlpha( Col( Role::PaneGround ), 1.0f ) );
		// The whole picture as one area; what it holds comes after it and takes the pointer first.
		bool bHover = false, bHeld = false;
		const bool bGame = v.fnGame && v.fnGame();
		if ( bGame )
			Item( c, "all", 0.0f, 0.0f, c.w, c.h, bInput, &bHover, &bHeld );
		v.fn( c );
		c.DrawTips( v.bPlain, shown.nCorner, shown.flBusy );
		ImGui::PopClipRect();
		ImGui::PopID();
		ImGui::PopID();
		return bGame && bHeld;
	}
}
