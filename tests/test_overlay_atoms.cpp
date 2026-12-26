// A headless harness for the E2 control atoms.
//
// ImGui is perfectly happy to run without a renderer: create a context, give
// it a display size and a delta time, run NewFrame/Begin/.../End/Render, and
// every layout, hit-test and behaviour path executes with nothing on screen.
// That is enough to exercise the atoms for real -- ItemAdd(), ButtonBehavior()
// and SliderBehavior() all run -- so the geometry contract can be checked
// against what ImGui actually registered rather than against what the kit
// believes it asked for.
//
// WHAT THIS FILE IS FOR, specifically. The bug class shipping issue #23 found
// is "the thing you see is not the thing you can hit". Controls.cpp removes it
// structurally (one ImRect per atom, and the slider's handle is drawn from the
// rect SliderBehavior itself returned). These tests check the observable half
// of that from outside: for every atom, the rect ImGui registered for
// hit-testing is exactly the rect the row's allocator handed out, at every
// display_scale -- which is the property that was silently false before.
//
// NOTE ON "INPUT". Mouse positions and clicks below go into ImGuiIO's own
// event queue inside this process. Nothing is injected into the desktop, no
// window is created, and no compositor is involved.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "imgui.h"
#include "imgui_internal.h"

#include "Overlay/Fonts.h"
#include "Overlay/Palette.h"
#include "Overlay/UI/Colors.h"
#include "Overlay/UI/Controls.h"
#include "Overlay/UI/Peek.h"
#include "Overlay/UI/Shell.h"
#include "Overlay/UI/ShellState.h"
#include "Overlay/HudPreview.h"
#include "Overlay/PaneFx.h"
#include "Overlay/LiveView.h"
#include "Overlay/Pane.h"
#include "Keybinds.h"
#include "Config/ConfigManager.h"
#include "Overlay/UI/Tokens.h"

#include <functional>
#include <set>
#include <sstream>
#include <string>
#include <unordered_set>
#include <utility>

// palette::g_LiveTheme used to be defined HERE, because its real definition
// lived in Chrome.cpp -- the legacy overlay's 1600 lines of dock/window/drag
// machinery -- and linking that in so Palette.cpp could read one float would
// have dragged the entire old UI into a test binary. P5 deleted that file and
// moved the storage to Palette.cpp, which this harness already links, so the
// stub is gone and the test now shares the product's own definition.

void force_repaint( void ) {}   // steamcompmgr.cpp, not linked here

using namespace gamescope;
using Catch::Matchers::WithinAbs;

namespace
{
	// One ImGui context for the whole file, torn down at exit. Creating and
	// destroying a context per test would rebuild the font atlas each time for
	// no benefit.
	class Headless
	{
	public:
		static Headless &Get()
		{
			static Headless s_Instance;
			return s_Instance;
		}

		void BeginFrame()
		{
			ImGuiIO &io = ImGui::GetIO();
			io.DisplaySize = ImVec2( 1920.0f, 1080.0f );
			io.DeltaTime   = 1.0f / 60.0f;

			ImGui::NewFrame();
			ImGui::SetNextWindowPos( ImVec2( 0.0f, 0.0f ) );
			ImGui::SetNextWindowSize( io.DisplaySize );
			ImGui::Begin( "harness", nullptr,
				ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar |
				ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
				ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground );
		}

		void EndFrame()
		{
			ImGui::End();
			ImGui::Render();
		}

		void MoveMouse( const ImVec2 &pos )  { ImGui::GetIO().AddMousePosEvent( pos.x, pos.y ); }
		void MouseButton( bool bDown )       { ImGui::GetIO().AddMouseButtonEvent( 0, bDown ); }

	private:
		Headless()
		{
			IMGUI_CHECKVERSION();
			m_pCtx = ImGui::CreateContext();
			ImGuiIO &io = ImGui::GetIO();
			io.IniFilename = nullptr;
			io.LogFilename = nullptr;
			io.DisplaySize = ImVec2( 1920.0f, 1080.0f );
			io.DeltaTime   = 1.0f / 60.0f;

			// The null-backend contract in ImGui 1.92's dynamic font system:
			// claiming RendererHasTextures tells ImGui to queue texture
			// updates for a backend to consume instead of demanding a legacy
			// pre-built atlas. Nothing consumes them here, which is exactly
			// what "headless" means -- glyphs are still rasterised and
			// measured, they are simply never uploaded anywhere.
			io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

			// The overlay's real font set, loaded from the same embedded Geist
			// faces the shipping binary uses, so text measurement in the atoms
			// is the measurement the product does.
			fonts::Load( 1.0f );
			palette::UpdateAccentFamily();

			// One warm-up frame: ImGui needs a completed frame before window
			// geometry and hover state settle.
			BeginFrame();
			EndFrame();
		}

		~Headless()
		{
			ImGui::DestroyContext( m_pCtx );
		}

		ImGuiContext *m_pCtx = nullptr;
	};

	struct ScopedScale
	{
		explicit ScopedScale( float fl ) { ui::SetScale( fl ); }
		~ScopedScale() { ui::SetScale( 1.0f ); }
	};
}

// =========================================================================
//  OKLCH round trip -- the Colour override composite's binding
// =========================================================================
// requests-2026-09-07 item 9/C: "Transparency/Opacity at 1.0 should actually
// be opaque (not transparent at all)." Shell.cpp used to build the slab's and
// the Inspector's own drawn colour with Dim( Col( Role::Surface/
// SurfaceInspector ), WindowOpacity() ) -- Dim() SCALES whatever alpha the
// role already carries, and Role::Surface's own literal is baked at 88%
// alpha (its designed glass look, Colors.h's own comment: "slab base
// rgba(9,10,12,.88)"). So window_opacity=1.0 produced 0.88*255 (~224), not
// 255 -- "no transparency" was still see-through. WithAlpha() replaces this:
// it sets the FINAL alpha outright, ignoring whatever the role's own alpha
// was, which is what makes 1.0 exactly opaque and 0.4 sit strictly between
// fully opaque and fully transparent.
TEST_CASE( "colors: WithAlpha sets the final alpha, not a scale of it",
           "[overlay_atoms]" )
{
	using gamescope::ui::Col;
	using gamescope::ui::Role;
	using gamescope::ui::WithAlpha;

	// Role::Surface's own literal is alpha 224 (0.88 of 255) -- see
	// TintedNeutral( kSurfaceL, kSurfaceC, 0.88f ) in Colors.cpp. WithAlpha
	// must override that, not scale it.
	const ImU32 colBase = Col( Role::Surface );
	const unsigned nBaseAlpha = ( colBase >> IM_COL32_A_SHIFT ) & 0xFF;
	REQUIRE( nBaseAlpha != 255 );   // sanity: the base literal is NOT opaque

	// window_opacity's slider range is 0.3..1.0 (PanelConfig.cpp) -- 1.0 is
	// the "no transparency at all" end the user's report is about.
	const ImU32 colOpaque = WithAlpha( colBase, 1.0f );
	REQUIRE( ( ( colOpaque >> IM_COL32_A_SHIFT ) & 0xFF ) == 255 );
	// RGB is untouched -- WithAlpha only ever replaces the alpha channel.
	REQUIRE( ( colOpaque & ~( 0xFFu << IM_COL32_A_SHIFT ) ) ==
	         ( colBase   & ~( 0xFFu << IM_COL32_A_SHIFT ) ) );

	// A mid slider value sits strictly between fully transparent and fully
	// opaque, on the SLIDER's own scale (0..255), not on Role::Surface's own
	// 88% -- the exact distinction Dim() got wrong.
	const ImU32 colMid = WithAlpha( colBase, 0.4f );
	const unsigned nMidAlpha = ( colMid >> IM_COL32_A_SHIFT ) & 0xFF;
	REQUIRE( nMidAlpha > 0 );
	REQUIRE( nMidAlpha < 255 );
	REQUIRE_THAT( (float)nMidAlpha, WithinAbs( 0.4f * 255.0f, 1.0f ) );

	// Out-of-range input clamps rather than wrapping the alpha byte.
	REQUIRE( ( ( WithAlpha( colBase, 2.0f )  >> IM_COL32_A_SHIFT ) & 0xFF ) == 255 );
	REQUIRE( ( ( WithAlpha( colBase, -1.0f ) >> IM_COL32_A_SHIFT ) & 0xFF ) == 0 );
}

// The same fix, exercised through the actual reader Shell.cpp uses --
// palette::WindowOpacity() -- rather than a raw float, so a future change to
// how window_opacity is stored/clamped is still caught here.
TEST_CASE( "colors: window_opacity 1.0 renders the slab fully opaque",
           "[overlay_atoms]" )
{
	using gamescope::ui::Col;
	using gamescope::ui::Role;
	using gamescope::ui::WithAlpha;

	const float flSaved = gamescope::palette::g_LiveTheme.flWindowOpacity;

	gamescope::palette::g_LiveTheme.flWindowOpacity = 1.0f;
	const ImU32 colAt1 = WithAlpha( Col( Role::Surface ), gamescope::palette::WindowOpacity() );
	REQUIRE( ( ( colAt1 >> IM_COL32_A_SHIFT ) & 0xFF ) == 255 );

	gamescope::palette::g_LiveTheme.flWindowOpacity = 0.4f;
	const ImU32 colAt04 = WithAlpha( Col( Role::Surface ), gamescope::palette::WindowOpacity() );
	const unsigned nAlpha04 = ( colAt04 >> IM_COL32_A_SHIFT ) & 0xFF;
	REQUIRE( nAlpha04 > 0 );
	REQUIRE( nAlpha04 < 255 );

	gamescope::palette::g_LiveTheme.flWindowOpacity = flSaved;
}

// =========================================================================
//  ListBox -- the interactive half. The pure nav/scroll/layout arithmetic
//  is tested without a context in test_overlay_ui.cpp; this is the click
//  and keyboard-through-ImGui's-own-queue half that needs one.
// =========================================================================
namespace
{
	// The sketch's own four lines, verbatim.
	constexpr ui::controls::ListBoxItem kProfileItems[] = {
		{ "Rust",     "[Game]", nullptr },
		{ "Profile1", nullptr,  nullptr },
		{ "Comp",     nullptr,  nullptr },
		{ "Casual",   nullptr,  "inherits Comp" },
	};
}

// =========================================================================
//  Dropdown -- the click-driven half. DropdownPopupRect()'s pure geometry
//  and the IsDropdownPopupOpen()/CloseDropdownPopup() bookkeeping are
//  tested without a context in test_overlay_ui.cpp; this is open/commit/
//  cancel through a live frame, the same split ListBox and Modal already
//  use above.
// =========================================================================
namespace
{
	// profiles.inherits' own option set (PanelConfig.cpp), small enough to
	// reuse verbatim.
	constexpr ui::Option kInheritOptions[] = {
		{ 0, "None" }, { 1, "Casual" }, { 2, "Comp" }, { 3, "Profile1" },
	};

}

// =========================================================================
//  Export / Import dialog parts (2026-11): wide modal, backdrop, disabled
//  primary, panes, three-state checkbox, multi-line text, clipboard, and the
//  second list strip.
// =========================================================================

#include <functional>

namespace
{
}

TEST_CASE( "registry: a list's second-strip verbs are counted and tagged", "[overlay_atoms]" )
{
	ui::Registry reg;
	ui::Area &a = reg.Add( "test.list", "List", ui::Section::System );
	int nSel = 0;
	ui::Entry &e = a.Composite( "test.list.profiles", "Profiles", ui::CompositeKind::List,
	                            ui::AnyBind::Of<int>( &nSel ) );
	REQUIRE( e.ListStripCount() == 1 );
	e.ListAction( "Create", [] {} );
	REQUIRE( e.ListStripCount() == 1 );
	e.ListActionRow2( "Export", [] {} );
	e.ListActionRow2( "Import", [] {} );
	REQUIRE( e.ListStripCount() == 2 );
	REQUIRE( e.ListActionAt( 0 ).nRow == 0 );
	REQUIRE( e.ListActionAt( 1 ).nRow == 1 );
	REQUIRE( e.ListActionAt( 2 ).nRow == 1 );
}

// ---- the controls of the menu, pressed ---------------------------------------------------------------
// The areas of the tests: Shell.cpp, with the real ones, is not linked here.
namespace
{
	bool  s_bSwitch = false;
	float s_flSlider = 0.0f;
	int   s_nChoice = 0, s_nColor = 0;
	float s_flOpacity = 1.0f, s_flStored = 2.0f, s_flShown = 7.0f;
	bool s_bLocked = false, s_bLaunch = false;
	std::string s_sText;
	struct All { bool bSw = false, bDead = false, bGate = false; float fl = 0.0f; int nStep = 10, nSeg = 0, nDrop = 0, nDropWrites = 0, nGone = 0, nDead = 0; } s_all;
	struct Side { bool bMain = true, bFx1 = false, bFx2 = false, bKeep1 = false, bKeep2 = false, bKeep3 = false, bLevel = false, bParent = false, bChild = false, bNo = false;
		float fl1 = 0.5f, fl2 = 0.5f, fl3 = 0.5f, flChild = 5.0f; int nHow = 0, nCount = 4; } s_side;
	std::vector<ui::ContentLine> s_LogLines;
	uint64_t s_ulLogVersion = 1, s_ulLogFirst = 1;
	std::string s_sLogFilter;
	struct List { bool bShown = false; int nNow = 0, nWrites = 0; std::vector<gamescope::ui::ListItem> lines; } s_list;
}
void gamescope::ui::shell::RegisterAll( Registry &reg )
{
	Area &a = reg.Add( "t.page", "Page", Section::Display );
	a.Switch( "t.sw", "Switch", Bind( &s_bSwitch ) ).Default( false ).Help( "h" );
	a.Slider( "t.sl", "Slider", Bind( &s_flSlider ) ).Range( 0.0f, 100.0f ).Step( 1.0f ).Default( 0.0f ).Unit( "%" ).Help( "h" ).SeenInGame();
	static const Option kOpts[] = { { 0, "One" }, { 1, "Two" }, { 2, "Three" } };
	a.Choice( "t.ch", "Choice", Bind( &s_nChoice ), kOpts, 3 ).Default( 0 ).Help( "h" );

	// One of every control, and two that cannot be changed.
	Area &b = reg.Add( "t.all", "All", Section::Display );
	b.Columns( 2 );
	b.Group( "Left" );
	b.GroupColumn( 0 );
	b.Switch( "a.sw", "Switch", Bind( &s_all.bSw ) ).Default( false ).Help( "h" ).Brief( "What it does" );
	b.Slider( "a.sl", "Slider", Bind( &s_all.fl ) ).Range( 0.0f, 10.0f ).Step( 0.5f ).Default( 0.0f ).Help( "h" );
	b.Stepper( "a.st", "Stepper", Bind( &s_all.nStep ) ).Range( 10.0f, 100.0f ).Step( 5.0f ).Default( 10.0f ).Help( "h" );
	b.Group( "Right" );
	b.GroupColumn( 1 );
	b.Card( "Right", { "a.seg" }, 1 );   // the others of its group join it
	b.Choice( "a.seg", "Segments", Bind( &s_all.nSeg ), kOpts, 3 ).Default( 0 ).Help( "h" );
	static const Option kMany[] = { { 0, "Zero" }, { 1, "One" }, { 2, "Two" }, { 3, "Three" }, { 4, "Four" }, { 5, "Five" }, { 6, "Six" } };
	b.Choice( "a.dd", "Dropdown", AnyBind::Of<int>( []{ return s_all.nDrop; }, []( int n ) { s_all.nDrop = n; s_all.nDropWrites++; } ), kMany, 7 ).Default( 0 ).Help( "h" );
	b.Action( "a.go", "Action", "Go", []{ s_all.nGone++; } ).Help( "h" );
	b.Switch( "a.dead", "Dead switch", Bind( &s_all.bDead ) ).Default( false ).Help( "h" ).DisabledUnless( []{ return false; }, "Not now" );
	b.Stepper( "a.deadst", "Dead stepper", Bind( &s_all.nDead ) ).Range( 0.0f, 9.0f ).Step( 1.0f ).Default( 0.0f ).Help( "h" ).DisabledUnless( []{ return false; }, "Not now" );

	Area &fo = reg.Add( "t.fold", "Fold", Section::Display );
	fo.Group( "Up" );
	for ( const char *p : { "t.up0", "t.up1", "t.up2", "t.up3" } )
		fo.Switch( p, "Up", Bind( &s_bSwitch ) ).Default( false ).Help( "h" );
	fo.Group( "More" );
	for ( const char *p : { "t.in0", "t.in1", "t.in2", "t.in3" } )
		fo.Switch( p, "In", Bind( &s_bSwitch ) ).Default( false ).Help( "h" );
	fo.Card( "Up", { "t.up0" } );
	fo.Card( "More", { "t.in0" } ).Folds();
	// Two rows that are hidden behind one switch: both lead to it from the search.
	Area &ga = reg.Add( "t.gate", "Gate", Section::Display );
	ga.Switch( "t.gate.on", "Gate", Bind( &s_all.bGate ) ).Default( false ).Help( "h" );
	ga.Slider( "t.gate.a", "Wobble one", Bind( &s_all.fl ) ).Range( 0.0f, 10.0f ).Default( 0.0f ).Help( "h" ).ShownWhen( []{ return s_all.bGate; } ).LeadsTo( "t.gate.on" );
	ga.Slider( "t.gate.b", "Wobble two", Bind( &s_all.fl ) ).Range( 0.0f, 10.0f ).Default( 0.0f ).Help( "h" ).ShownWhen( []{ return s_all.bGate; } ).LeadsTo( "t.gate.on" );
	Area &c = reg.Add( "t.color", "Colour", Section::Display );
	c.Slider( "c.op", "Opacity", Bind( &s_flOpacity ) ).Range( 0.0f, 1.0f ).Step( 0.05f ).Default( 1.0f ).Help( "h" ).PartOf( "c.col" );
	c.Composite( "c.col", "Colour", CompositeKind::Color, Bind( &s_nColor ) ).Default( 0 ).Help( "h" ).Alpha( "c.op" );

	reg.Add( "t.shows", "Shows", Section::Display ).Slider( "s.shows", "Shows", Bind( &s_flStored ) ).Range( 0.0f, 10.0f ).Step( 1.0f )
		.Default( 2.0f ).Help( "h" ).Shows( []{ return Value{ s_flShown }; } );

	Area &k = reg.Add( "t.keys", "Keys", Section::Display );
	static std::string s_sKeys;
	k.Text( "k.open", "Open", Bind( &s_sKeys ) ).Chord( "launcher" ).Help( "h" );
	k.Text( "k.text", "Text", Bind( &s_sText ) ).Help( "h" );
	k.Switch( "k.locked", "Locked", Bind( &s_bLocked ) ).Default( false ).Help( "h" ).Key( "k.locked" )
		.LockedByLaunchOption( []{ return s_bLaunch; }, "--it" );
	static int s_nLevel = 0;
	k.Choice( "k.level", "Level", Bind( &s_nLevel ), kMany, 7 ).Default( 0 ).Help( "h" ).PartOf( "k.locked" ).OnRow();

	// What the right column has to change: switches with a number of their own (the effects of Shaders),
	// two that exclude each other, settings under a switch, a level beside a switch, a page's own switch.
	Area &m = reg.Add( "t.side", "Side", Section::Display );
	m.Switch( "s.main", "Main", Bind( &s_side.bMain ) ).Default( true ).Help( "h" );
	m.MainSwitch( "s.main" );
	const auto Fx = [ & ]( const char *pszId, bool *pb, bool *pbOther ) -> Entry &
	{
		return m.Switch( pszId, pszId, AnyBind::Of<bool>( [ = ] { return *pb; }, [ = ]( bool b ) { *pb = b; if ( b && pbOther ) *pbOther = false; } ) ).Default( false ).Help( "h" );
	};
	const auto Under = [ & ]( Entry &e, float *pfl, bool *pb )
	{
		e.Param( "strength", "Strength", AnyBind::Of<float>( pfl ) ).Range( 0.0f, 1.0f ).Step( 0.05f ).Default( 0.5f ).Help( "h" ).OnRow();
		e.Param( "keep", "Keep", AnyBind::Of<bool>( pb ) ).Default( false ).Help( "h" );
		e.Param( "count", "Count", AnyBind::Of<int>( &s_side.nCount ) ).Range( 0.0f, 9.0f ).Step( 1.0f ).Default( 4 ).Help( "h" );
	};
	Under( Fx( "s.fx1", &s_side.bFx1, &s_side.bFx2 ), &s_side.fl1, &s_side.bKeep1 );
	Under( Fx( "s.fx2", &s_side.bFx2, &s_side.bFx1 ), &s_side.fl2, &s_side.bKeep2 );
	Fx( "s.level", &s_side.bLevel, nullptr );
	m.Choice( "s.level.how", "How", Bind( &s_side.nHow ), kMany, 7 ).Default( 0 ).Help( "h" ).PartOf( "s.level" ).OnRow();
	Fx( "s.parent", &s_side.bParent, nullptr );
	m.Switch( "s.child", "Child", Bind( &s_side.bChild ) ).Default( false ).Help( "h" ).PartOf( "s.parent" ).DisabledUnless( []{ return s_side.bParent; }, "Needs its parent" );
	m.Slider( "s.childsl", "Child slider", Bind( &s_side.flChild ) ).Range( 0.0f, 10.0f ).Step( 1.0f ).Default( 5.0f ).Help( "h" ).PartOf( "s.parent" );
	Under( Fx( "s.no", &s_side.bNo, nullptr ).DisabledUnless( []{ return false; }, "Not now" ), &s_side.fl3, &s_side.bKeep3 );

	// A page of lines that keep coming, like the Log.
	Area &lg = reg.Add( "t.log", "Log", Section::System );
	lg.Text( "t.log.filter", "Filter", Bind( &s_sLogFilter ) ).Help( "h" );
	lg.Action( "t.log.copy", "Copy all lines", "Copy all", []{} ).Help( "h" );
	lg.Content( Area::LiveContent{ .fnLines = []() -> const std::vector<ContentLine> & { return s_LogLines; }, .fnVersion = []{ return s_ulLogVersion; },
		.fnHas = []( uint64_t ul ) { return ul >= s_ulLogFirst; } } );
	lg.FollowsTail( []{ return true; } );
	lg.RowsInInspector();
	// The list the top bar opens; only for its own test.
	reg.Add( "t.profiles", "Profiles", Section::Setup ).AvailableWhen( []{ return s_list.bShown; } ).Composite( "profiles.list", "Profiles", CompositeKind::List,
		AnyBind::Of<int>( []{ return s_list.nNow; }, []( int n ) { s_list.nNow = n; s_list.nWrites++; } ) ).Items( []{ return s_list.lines; } ).ShownWhen( []{ return s_list.bShown; } );

	// Pages for the left column, under the ids it knows.
	for ( const char *psz : { "display.general", "display.resolution", "display.upscaling", "image.framegen", "image.motionblur", "system.hud", "system.crosshair", "system.zoom" } )
	{
		static bool s_b = false;
		reg.Add( psz, psz, Section::Display ).Switch( ( std::string( psz ) + ".x" ).c_str(), "X", Bind( &s_b ) ).Help( "h" );
	}
}

// What the page and the left column draw besides themselves; none of it is tested here.
int g_nOutputRefresh = 60000;
namespace gamescope
{
	std::string PanelChangelog_Version() { return "0"; }
	void ui::shell::OpenPalette() {}
	void ui::shell::CloseShell() {}
	bool SettingsOverlay_IsShellKeyboardNavEnabled() { return true; }
	bool panefx::Begin( ImDrawList *, Fx ) { return false; }
	void panefx::End( ImDrawList * ) {}
	namespace overlay
	{
		const LivePicture &LiveView_Get( LiveSource, float, float ) { static LivePicture s; return s; }
		float  DelayCard( ui::CardPicture, ImVec2, float, bool, std::string * ) { return 0.0f; }
		float  DelayHeader( const ImRect &, bool, bool ) { return 0.0f; }
		float  DelaySavingLine( const std::string &, ImVec2, float, bool ) { return 0.0f; }
		bool   Pane::Draw( ui::PictureKind, const ImRect &, const std::string &, bool ) { return false; }
		bool   Pane::IsGame( ui::PictureKind ) { return false; }
		bool   Pane::GameHdr() { return false; }
		ImVec2 HudPreview_At( ImDrawList *, ImVec2, float, int, float, bool ) { return ImVec2( 1, 1 ); }
	}
}
namespace
{
	using namespace gamescope::ui;
	const ImRect kSlab( 0.0f, 0.0f, 1200.0f, 900.0f );

	// Frames with one thing drawn in each; input goes in between them, one event per frame.
	struct Session
	{
		std::function<void()> draw;
		explicit Session( std::function<void()> fn ) : draw( std::move( fn ) )
		{
			Headless::Get();
			shell::Reg();
			shell::s_bInput = true;
			ImGui::ClearActiveID();
			To( ImVec2( 5.0f, 890.0f ) );
		}
		void Frame( int n = 1 )
		{
			while ( n-- > 0 )
			{
				Headless::Get().BeginFrame();
				kit::BeginFrame();
				controls::PublishDragStateAndFlush();
				draw();
				Headless::Get().EndFrame();
			}
		}
		void To( ImVec2 v )      { Headless::Get().MoveMouse( v ); Frame( 2 ); }
		void Down( int n = 0 )   { ImGui::GetIO().AddMouseButtonEvent( n, true ); Frame(); }
		void Up( int n = 0 )     { ImGui::GetIO().AddMouseButtonEvent( n, false ); Frame( 2 ); }
		void Click( ImVec2 v )   { To( v ); Down(); Up(); }
		void Key( ImGuiKey k )   { ImGui::GetIO().AddKeyEvent( k, true ); Frame(); ImGui::GetIO().AddKeyEvent( k, false ); Frame(); }
	};
}

TEST_CASE( "controls: a switch is drawn where it is pressed, and a dead one is not pressed", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	const ImRect rc = shell::SwitchRect( 500.0f, 200.0f, false );
	REQUIRE( rc.Max.x == 500.0f );
	bool bOn = false, bDead = false;
	Session t( [ & ] { if ( shell::SwitchAt( "sw", rc, bOn, false, bDead ) ) bOn = !bOn; } );
	t.Click( rc.GetCenter() );
	REQUIRE( bOn );
	t.Click( ImVec2( rc.Min.x - 3.0f, rc.GetCenter().y ) );
	REQUIRE( bOn );
	bDead = true;
	t.Click( rc.GetCenter() );
	REQUIRE( bOn );
	bDead = false;
	shell::s_bInput = false;   // something lies over it
	t.Click( rc.GetCenter() );
	REQUIRE( bOn );
	shell::s_bInput = true;
}

TEST_CASE( "text: pairs of letters are kerned, and digits that change have one width", "[overlay_atoms]" )
{
	float flLine = 0.0f, flOnes = 0.0f, flNines = 0.0f;
	std::string sFirst;
	Session t( [ & ]
	{
		const auto Of = []( TypeRole e, const char *psz ) { return kit::TextWidth( e, FontSizeOf( e ), psz ); };
		static const char kText[] = "waits 16 ms";
		flLine  = Of( TypeRole::Sentence, "Fixed refresh \xC2\xB7 no tearing" );
		flOnes  = Of( TypeRole::Value, "11111" );
		flNines = Of( TypeRole::Value, "98989" );
		sFirst.assign( kText, kit::WrapAt( TypeRole::Sentence, kText, kText + sizeof( kText ) - 1, Of( TypeRole::Sentence, "waits 16 m" ) ) );
	} );
	t.Frame();
	REQUIRE_THAT( flLine, Catch::Matchers::WithinAbs( 168.8f, 0.6f ) );   // 174 without the face's pairs
	REQUIRE_THAT( flOnes, Catch::Matchers::WithinAbs( flNines, 0.01f ) );
	REQUIRE( sFirst == "waits" );   // never "16" without its unit
}

TEST_CASE( "controls: a slider follows the button, and the right one clears the menu", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	const shell::Ref r = shell::FindRef( "t.sl" );
	REQUIRE( (bool)r );
	const ImRect rc( 100.0f, 100.0f, 316.0f, 128.0f );   // 200 px between the two ends
	Session t( [ & ] { peek::BeginFrame(); shell::SliderFor( r, rc, shell::At{}, false, false ); } );
	t.To( ImVec2( 108.0f + 100.0f, 114.0f ) );
	t.Down();
	REQUIRE_THAT( s_flSlider, WithinAbs( 50.0f, 1.0f ) );
	REQUIRE( ui::IsPointerDragActive() );
	t.To( ImVec2( 108.0f + 160.0f, 114.0f ) );
	REQUIRE_THAT( s_flSlider, WithinAbs( 80.0f, 1.0f ) );
	REQUIRE( peek::Amount() == 0.0f );
	t.Up();
	REQUIRE_FALSE( ui::IsPointerDragActive() );

	t.To( ImVec2( 108.0f + 40.0f, 114.0f ) );
	t.Down( 1 );
	t.Frame( 30 );
	REQUIRE_THAT( s_flSlider, WithinAbs( 20.0f, 1.0f ) );
	REQUIRE( peek::Amount() == 1.0f );
	t.Up( 1 );
	t.Frame( 30 );
	REQUIRE( peek::Amount() == 0.0f );
	peek::Reset();
}

TEST_CASE( "controls: what is put off waits for the end of the drag and runs once", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	const shell::Ref r = shell::FindRef( "t.sl" );
	int nRuns = 0;
	Session t( [ & ] { shell::SliderFor( r, ImRect( 100.0f, 100.0f, 316.0f, 128.0f ), shell::At{}, false, false ); } );
	t.To( ImVec2( 200.0f, 114.0f ) );
	t.Down();
	controls::DeferToRelease( [ & ] { nRuns++; } );
	t.Frame( 5 );
	REQUIRE( nRuns == 0 );
	t.Up();
	t.Frame( 3 );
	REQUIRE( nRuns == 1 );
}

TEST_CASE( "controls: segments choose, and the chosen one again changes nothing", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	const Option opts[] = { { 4, "One" }, { 5, "Two" }, { 6, "Three" } };
	int n = 4, nChanges = 0;
	const ImRect rc( 100.0f, 100.0f, 400.0f, 130.0f );
	Session t( [ & ] { nChanges += controls::Segmented( rc, "seg", &n, opts, 3 ); } );
	t.Click( ImVec2( 390.0f, 115.0f ) );
	REQUIRE( n == 6 );
	REQUIRE( nChanges == 1 );
	t.Click( ImVec2( 390.0f, 115.0f ) );
	REQUIRE( nChanges == 1 );
	t.Click( ImVec2( 110.0f, 115.0f ) );
	REQUIRE( n == 4 );
}

TEST_CASE( "menu: a value as text, its mark and the way back to the default", "[overlay_atoms]" )
{
	Headless::Get();
	s_flSlider = 0.0f; s_nChoice = 2; s_bSwitch = true;
	const shell::Ref sl = shell::FindRef( "t.sl" ), ch = shell::FindRef( "t.ch" ), sw = shell::FindRef( "t.sw" );
	const Area &page = *shell::Reg().FindArea( "t.page" );
	REQUIRE( shell::ValueText( sl ) == "0 %" );
	REQUIRE( shell::ValueText( ch ) == "Three" );
	REQUIRE( shell::DefaultText( ch ) == "One" );
	REQUIRE( shell::ValueText( sw ) == "on" );
	REQUIRE( shell::MarkOf( sl ) == shell::Mark::Nothing );
	REQUIRE( shell::MarkOf( ch ) == shell::Mark::Own );
	REQUIRE( shell::ChangedOn( page ).size() == 2 );
	shell::ResetRow( ch );
	REQUIRE( s_nChoice == 0 );
	shell::ResetRow( sw );
	REQUIRE_FALSE( s_bSwitch );
	REQUIRE( shell::ChangedOn( page ).empty() );
	shell::GoTo( "t.ch" );
	REQUIRE( shell::SelectedEntry() == ch.pE );
	REQUIRE( shell::ListStops( page ).size() == 3 );
	shell::Select( nullptr );
}

TEST_CASE( "dialog: Esc cancels, Enter and the button take it, each once", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	int nTaken = 0, nLeft = 0;
	bool bOk = true;
	Session t( [ & ] { DrawModal( kSlab ); } );
	const auto Open = [ & ]( bool bBackdrop = false )
	{
		ModalSpec s;
		s.sTitle = "Title";
		s.sPrimaryLabel = "Create";
		s.fnPrimary = [ & ] { nTaken++; };
		s.fnCancel = [ & ] { nLeft++; };
		s.fnPrimaryEnabled = [ & ] { return bOk; };
		s.bCloseOnBackdrop = bBackdrop;
		OpenModal( s );
		t.Frame( 20 );
	};
	Open();
	t.Key( ImGuiKey_Escape );
	REQUIRE_FALSE( IsModalOpen() );
	REQUIRE( ( nLeft == 1 && nTaken == 0 ) );
	t.Frame( 20 );
	Open();
	t.Key( ImGuiKey_Enter );
	REQUIRE_FALSE( IsModalOpen() );
	REQUIRE( ( nLeft == 1 && nTaken == 1 ) );
	t.Frame( 20 );

	// A dead button takes nothing, by Enter neither.
	bOk = false;
	Open();
	t.Key( ImGuiKey_Enter );
	REQUIRE( IsModalOpen() );
	bOk = true;
	// The one at the bottom right: 440 wide, centred; a body without content is 30 high.
	const ImVec2 vPrimary( 600.0f + 220.0f - 24.0f - 10.0f, 450.0f + ( 60.0f + 30.0f + 68.0f ) * 0.5f - 20.0f - 15.0f );
	t.Click( vPrimary );
	REQUIRE_FALSE( IsModalOpen() );
	REQUIRE( nTaken == 2 );
	t.Click( vPrimary );   // while it fades out
	REQUIRE( nTaken == 2 );
	t.Frame( 20 );

	// Beside it: only where the dialog says so.
	Open();
	t.Click( ImVec2( 10.0f, 10.0f ) );
	REQUIRE( IsModalOpen() );
	t.Key( ImGuiKey_Escape );
	t.Frame( 20 );
	Open( true );
	t.Click( ImVec2( 10.0f, 10.0f ) );
	REQUIRE_FALSE( IsModalOpen() );
	t.Frame( 20 );
}

TEST_CASE( "what opens by a click is not closed by it, nor by the second half of a double click", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	const ImVec2 vAway( 10.0f, 10.0f );
	const ImRect rcButton( 40.0f, 40.0f, 120.0f, 70.0f );   // far away from everything that opens
	const auto Check = [ & ]( std::function<void()> fnOpen, std::function<void()> fnDraw, std::function<bool()> fnIsOpen )
	{
		for ( const Animations e : { Animations::Full, Animations::Off } )
		{
			SetAnimations( e );
			Session t( [ & ]
			{
				const bool bUnder = shell::s_bInput;
				shell::s_bInput = !fnIsOpen();
				if ( shell::ButtonAt( "open", rcButton, "Open" ) )
					fnOpen();
				shell::s_bInput = bUnder;
				fnDraw();
			} );
			t.Click( rcButton.GetCenter() );
			REQUIRE( fnIsOpen() );
			t.Down();
			t.Up();
			REQUIRE( fnIsOpen() );
			t.Frame( 30 );
			t.Click( vAway );
			REQUIRE_FALSE( fnIsOpen() );
			t.Frame( 30 );
		}
		SetAnimations( Animations::Full );
	};
	Check( []
	{
		ModalSpec s;
		s.sTitle = "Title";
		s.bCloseOnBackdrop = true;
		OpenModal( s );
	}, [] { DrawModal( kSlab ); }, IsModalOpen );

	const shell::Ref ch = shell::FindRef( "t.ch" );
	Check( [ & ] { shell::OpenDrop( ch, shell::Where::List ); },
		[ & ] { shell::Control( ch, 700.0f, 400.0f, shell::At{ .flRoom = 100.0f }, false ); shell::DrawDrop(); }, shell::DropOpen );

	const auto Search = [ & ]( bool bLauncher )
	{
		shell::s_View.f = Frame::For( 1600.0f, 900.0f, 1.0f, 1.0f, 5.0f, SideHost::Always, false );
		shell::s_View.o = ImVec2( shell::s_View.f.x, shell::s_View.f.y );
		shell::DrawPaletteWindow( bLauncher, Build( shell::Reg(), "" ) );
	};
	for ( const bool bLauncher : { false, true } )
		Check( [] { shell::s_bPaletteOpen = true; }, [ & ] { Search( bLauncher ); }, [] { return shell::s_bPaletteOpen; } );
}

TEST_CASE( "dialog: the key that opened it does not confirm it", "[overlay_atoms]" )
{
	int nTaken = 0;
	bool bOnce = false;
	Session t( [ & ]
	{
		if ( !bOnce && ImGui::IsKeyPressed( ImGuiKey_Enter, false ) )
		{
			bOnce = true;
			ModalSpec s;
			s.fnPrimary = [ & ] { nTaken++; };
			OpenModal( s );
		}
		DrawModal( kSlab );
	} );
	t.Key( ImGuiKey_Enter );
	REQUIRE( ( bOnce && nTaken == 0 && IsModalOpen() ) );
	t.Key( ImGuiKey_Enter );
	REQUIRE( nTaken == 1 );
	t.Frame( 20 );
}

TEST_CASE( "dialog: a refused one stays open, and one can open the next", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Session t( [ & ] { DrawModal( kSlab ); } );
	bool bValid = false;
	ModalSpec s;
	s.sTitle = "First";
	s.fnValidate = [ & ] { return bValid; };
	s.fnPrimary = [ & ] { ModalSpec n; n.sTitle = "Second"; OpenModal( n ); };
	OpenModal( s );
	t.Frame( 20 );
	t.Key( ImGuiKey_Enter );
	REQUIRE( IsModalOpen() );
	bValid = true;
	t.Key( ImGuiKey_Enter );
	REQUIRE( IsModalOpen() );   // the second
	t.Key( ImGuiKey_Escape );
	REQUIRE_FALSE( IsModalOpen() );
	t.Frame( 20 );
}

TEST_CASE( "dialog: widths, and two boxes with a gap", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	REQUIRE( ModalWidthPx( 1632.0f, 0.0f ) == 440.0f );
	REQUIRE( ModalWidthPx( 1632.0f, 900.0f ) == 900.0f );
	REQUIRE( ModalWidthPx( 700.0f, 900.0f ) == 684.0f );
	// Export and Import: a good part of the menu, nearly all of a small one, never more than it.
	for ( const ImVec2 v : { ImVec2( 1216, 684 ), ImVec2( 1824, 1026 ), ImVec2( 2432, 1368 ), ImVec2( 640, 360 ) } )
	{
		const ImVec2 m = LargeModalPx( v );
		REQUIRE( ( m.x <= v.x - 16.0f && m.y <= v.y - 16.0f ) );
		REQUIRE( ( m.x >= std::min( v.x * 0.6f, 1500.0f ) && m.y >= std::min( v.y * 0.7f, 1100.0f ) ) );
	}
	REQUIRE( LargeModalPx( ImVec2( 1216, 684 ) ).y == 660.0f );
	REQUIRE( LargeModalPx( ImVec2( 3840, 2160 ) ).x == 1500.0f );
	// Smaller type only where the boxes would run into each other: 1280x720 with UI scale 200 %.
	REQUIRE( LargeModalScale( ImVec2( 1152, 648 ) ) == 1.0f );
	SetScale( 2.0f );
	REQUIRE( LargeModalScale( ImVec2( 1728, 972 ) ) == 1.0f );
	const float flSmall = LargeModalScale( ImVec2( 1152, 648 ) );
	REQUIRE( ( flSmall > 0.65f && flSmall < 0.7f ) );
	{
		float flBody = 0.0f;
		float flRow = 0.0f, flBox = 0.0f, flName = 0.0f;
		Session t( [ & ] { DrawModal( ImRect( 64.0f, 36.0f, 1216.0f, 684.0f ) ); } );
		SetScale( 2.0f );
		ModalSpec s;
		s.bLarge = true;
		s.fnBody = [ & ]( ModalBodyCtx &ctx ) {
			flBody = ctx.flMaxBodyPx / Scale();
			// Import's widest row (Paste JSON | From profile, then Paste) in one of two boxes.
			flRow = MeasureText( TypeRole::Control, "Paste JSON" ).x + MeasureText( TypeRole::Control, "From profile" ).x + controls::ButtonWidthPx( "Paste" ) + Px( 6.0f + 2.0f * 22.0f + 2.0f * 12.0f );
			flBox = LayOutModalPaneRow( ctx.rcBody, 0.0f, 2, 0.0f, 100.0f ).rcBox[ 0 ].GetWidth();
			flName = MeasureText( TypeRole::Control, "Name" ).x + Px( 210.0f + 2.0f * 16.0f );
		};
		OpenModal( s );
		t.Frame( 20 );
		REQUIRE( Scale() == 2.0f );   // the rest of the menu keeps its own
		REQUIRE( ( flRow > 0.0f && flRow + 8.0f < flBox && flName + 8.0f < flBox ) );
		REQUIRE( flBody > 320.0f );   // two lines above, and two rows of boxes that show a few lines each
		CloseModal();
		t.Frame( 60 );
	}
	SetScale( 1.0f );
	const ModalPaneRowLayout l = LayOutModalPaneRow( ImRect( 0.0f, 0.0f, 816.0f, 0.0f ), 10.0f, 2, 0.0f, 200.0f );
	REQUIRE( l.rcBox[ 0 ].GetWidth() == 400.0f );
	REQUIRE( l.rcBox[ 1 ].Min.x == 416.0f );
	REQUIRE( l.rcBox[ 1 ].Max.x == 816.0f );
	REQUIRE( l.rcTitle[ 0 ].Max.y == l.rcBox[ 0 ].Min.y );
	REQUIRE( l.flBottom > l.rcBox[ 0 ].Max.y );
}

TEST_CASE( "dialog: a list takes the line that was pressed; arrows only under the pointer", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	const controls::ListBoxItem items[] = { { "A" }, { "B", "[Game]", "inherits A" }, { "C" } };
	int nSel = 0, nChanges = 0;
	Session t( [ & ] { nChanges += controls::ListBox( ImRect( 100.0f, 100.0f, 400.0f, 300.0f ), "l", &nSel, items, 3 ); } );
	t.Click( ImVec2( 200.0f, 106.0f + 32.0f * 1.5f ) );
	REQUIRE( ( nSel == 1 && nChanges == 1 ) );
	t.Key( ImGuiKey_DownArrow );
	REQUIRE( nSel == 2 );
	t.Key( ImGuiKey_DownArrow );
	REQUIRE( nSel == 2 );
	t.To( ImVec2( 600.0f, 600.0f ) );
	t.Key( ImGuiKey_UpArrow );
	REQUIRE( nSel == 2 );
}

TEST_CASE( "dialog: a checkbox by click and by Space, never a dead one", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	using enum controls::CheckState;
	controls::CheckState e = Mixed;
	bool bDead = false, bFocus = false;
	const ImRect rc( 100.0f, 100.0f, 400.0f, 130.0f );
	Session t( [ & ] { controls::CheckboxAt( rc, "c", &e, "Label", bDead, bFocus ); } );
	t.Click( rc.GetCenter() );
	REQUIRE( e == On );
	t.Click( rc.GetCenter() );
	REQUIRE( e == Off );
	bFocus = true;
	t.Key( ImGuiKey_Space );
	REQUIRE( e == On );
	bDead = true;
	t.Key( ImGuiKey_Space );
	t.Click( rc.GetCenter() );
	REQUIRE( e == On );
}

TEST_CASE( "dialog: the big text field pastes far more than 256 bytes", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	static std::string s_sClip;
	s_sClip.assign( 5000, 'x' );
	s_sClip += "\n{ \"a\": 1 }";
	controls::SetClipboardHooks( [] { return s_sClip; }, []( std::string s ) { s_sClip = std::move( s ); } );
	controls::InstallImGuiClipboard();
	std::string sText;
	const ImRect rc( 100.0f, 100.0f, 500.0f, 400.0f );
	Session t( [ & ] { controls::TextMultiline( rc, "ml", &sText ); } );
	t.Click( rc.GetCenter() );
	ImGui::GetIO().AddKeyEvent( ImGuiMod_Ctrl, true );
	t.Key( ImGuiKey_V );
	ImGui::GetIO().AddKeyEvent( ImGuiMod_Ctrl, false );
	t.Frame( 2 );
	REQUIRE( sText == s_sClip );
	ImGui::ClearActiveID();
	controls::SetClipboardHooks( nullptr, nullptr );
}

TEST_CASE( "controls: pointing at one is not using it, pressing it is, and it selects its row", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	shell::GoTo( "t.all" );
	s_all = {};
	const shell::Ref r = shell::FindRef( "a.sl" );
	Session t( [ & ] { shell::SliderFor( r, ImRect( 100.0f, 100.0f, 316.0f, 128.0f ), shell::At{}, false, false ); } );
	t.To( ImVec2( 200.0f, 114.0f ) );
	t.Frame( 10 );
	REQUIRE( ImGui::GetActiveID() == 0 );
	REQUIRE( shell::SelectedEntry() == nullptr );
	REQUIRE( s_all.fl == 0.0f );
	t.Down();
	REQUIRE( ImGui::GetActiveID() != 0 );
	REQUIRE( shell::SelectedEntry() == r.pE );
	// Only the press selects: something else that is selected while it is held stays selected.
	shell::Select( shell::FindRef( "a.sw" ).pE );
	t.To( ImVec2( 260.0f, 114.0f ) );
	REQUIRE( shell::SelectedEntry()->Id() == "a.sw" );
	t.Up();
	shell::Select( nullptr );
}

TEST_CASE( "controls: a dead one takes no click, no Space and no Enter", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	s_all = {};
	const shell::Ref sw = shell::FindRef( "a.dead" ), st = shell::FindRef( "a.deadst" ), sl = shell::FindRef( "a.sl" ), dd = shell::FindRef( "a.dd" ), seg = shell::FindRef( "a.seg" );
	bool bGo = false;
	Session t( [ & ]
	{
		shell::Control( sw, 400.0f, 100.0f, shell::At{}, true );
		shell::Control( st, 400.0f, 150.0f, shell::At{}, true );
		shell::SliderFor( sl, ImRect( 200.0f, 186.0f, 400.0f, 214.0f ), shell::At{}, true, false );
		shell::Control( dd, 400.0f, 250.0f, shell::At{}, true );
		shell::Segments( seg, ImRect( 100.0f, 285.0f, 400.0f, 315.0f ), shell::At{}, true, true );
		bGo |= shell::ButtonAt( "b", ImRect( 340.0f, 335.0f, 400.0f, 365.0f ), "Go", shell::Look::Plain, true );
	} );
	for ( float y = 100.0f; y <= 350.0f; y += 50.0f )
		for ( float x : { 250.0f, 350.0f, 370.0f, 390.0f } )
			t.Click( ImVec2( x, y ) );
	REQUIRE_FALSE( s_all.bDead );
	REQUIRE( ( s_all.nDead == 0 && s_all.fl == 0.0f && s_all.nDropWrites == 0 && s_all.nSeg == 0 ) );
	REQUIRE_FALSE( bGo );
	REQUIRE_FALSE( shell::DropOpen() );
	REQUIRE( shell::s_sEditing.empty() );
	REQUIRE_FALSE( shell::Activate( sw, shell::Where::List ) );   // Space and Enter
	REQUIRE_FALSE( shell::Activate( st, shell::Where::List ) );
	REQUIRE_FALSE( s_all.bDead );
	REQUIRE( shell::s_sEditing.empty() );
}

TEST_CASE( "controls: recording new keys ends with a click anywhere else, or with its row", "[overlay_atoms]" )
{
	namespace kb = gamescope::keybinds;
	const ScopedScale scale( 1.0f );
	Headless::Get();
	kb::ClearGestureState();
	kb::TakeCaptureResult();
	bool bRow = true, bCovered = false;
	shell::At at;
	at.flRoom = 380.0f;
	Session t( [ & ] {
		shell::WatchRecording( bCovered );
		if ( bRow )
			shell::Control( shell::FindRef( "k.open" ), 400.0f, 100.0f, at, false );
	} );
	const auto Mouse = []( bool b ) { std::unordered_set<xkb_keysym_t> held; if ( b ) held.insert( XKB_KEY_Pointer_Button1 ); kb::ProcessKey( XKB_KEY_Pointer_Button1, b, held ); };
	const ImVec2 vKeys( 392.0f, 100.0f );
	t.Click( vKeys );
	REQUIRE( kb::CaptureActive() );

	// Elsewhere, and so fast that the button is already recorded when the menu sees the click.
	t.To( ImVec2( 900.0f, 50.0f ) );
	Mouse( true );
	Mouse( false );
	t.Down();
	t.Up();
	REQUIRE( kb::TakeCaptureResult().eStatus == kb::CaptureStatus::Cancelled );

	// On the row beside the keys it is meant.
	t.Click( vKeys );
	t.To( ImVec2( 60.0f, 100.0f ) );
	Mouse( true );
	t.Down();
	Mouse( false );
	t.Up();
	REQUIRE( kb::TakeCaptureResult().sChord == "LMB" );

	// The page changes, or a dialog or the search opens.
	t.Click( vKeys );
	bRow = false;
	t.Frame( 4 );
	REQUIRE_FALSE( kb::CaptureActive() );
	bRow = true;
	t.Click( vKeys );
	REQUIRE( kb::CaptureActive() );
	bCovered = true;
	t.Frame();
	REQUIRE_FALSE( kb::CaptureActive() );
	kb::TakeCaptureResult();
}

TEST_CASE( "controls: a long text survives being edited", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	s_sText = std::string( 600, 'a' );
	const shell::Ref r = shell::FindRef( "k.text" );
	Session t( [ & ] { shell::Control( r, 400.0f, 100.0f, shell::At{}, false ); } );
	shell::s_sEditing = shell::WhereId( "k.text", shell::Where::List );
	t.Frame( 4 );
	t.Key( ImGuiKey_End );
	ImGui::GetIO().AddInputCharacter( 'b' );
	t.Frame( 2 );
	t.Key( ImGuiKey_Enter );
	REQUIRE( shell::s_sEditing.empty() );
	REQUIRE( s_sText == std::string( 600, 'a' ) + "b" );
}

TEST_CASE( "controls: what a launch option holds is not reset", "[overlay_atoms]" )
{
	Headless::Get();
	int nDropped = 0;
	shell::Reg().Inheritance( []{ return std::string( "Parent" ); }, []( const std::string & ) { return InheritState::Overridden; },
		[ & ]( const std::string & ) { nDropped++; return true; } );
	const shell::Ref r = shell::FindRef( "k.locked" );
	s_bLocked = true;
	s_bLaunch = true;
	const ScopedScale scale( 1.0f );
	Session t( [ & ] { shell::MarkAt( *r.pE, r, 100.0f, 100.0f, true ); } );
	t.Click( ImVec2( 111.0f, 100.0f ) );
	shell::ResetRow( r );
	REQUIRE( ( nDropped == 0 && s_bLocked ) );
	s_bLaunch = false;
	t.Click( ImVec2( 111.0f, 100.0f ) );
	REQUIRE( nDropped == 1 );
	shell::Reg().Inheritance( nullptr, nullptr, nullptr );
}

TEST_CASE( "controls: a game's profile names its parent's real value", "[overlay_atoms]" )
{
	Headless::Get();
	InheritState eState = InheritState::Overridden;
	ParentRaw raw;
	shell::Reg().Inheritance( []{ return std::string( "Parent" ); }, [ & ]( const std::string & ) { return eState; },
		[]( const std::string & ) { return true; }, [ & ]( const std::string & ) { return raw; } );
	const shell::Ref slider = shell::FindRef( "t.sl" );
	raw = { 42, 0 };
	REQUIRE( shell::WasText( slider ) == "42 %" );
	raw = { 0, 0 };
	REQUIRE( shell::WasText( slider ) == shell::DefaultText( slider ) );
	raw = { std::string( "?" ), 0 };
	REQUIRE( shell::WasText( slider ).empty() );   // not known: say nothing rather than a wrong value
	bool bParent = false;
	raw = { 42, 0 };
	REQUIRE( shell::RowWasText( *slider.pE, &bParent ) == "42 %" );
	REQUIRE( bParent );
	raw = { slider.Bind().Get(), 0 };    // the same as the parent's: nobody changed it
	REQUIRE( shell::Reg().KeyStateFor( *slider.pE ) == InheritState::Inherited );
	raw = { 42, 0 };
	eState = InheritState::Plain;                  // not a profile's key: the default counts
	REQUIRE( shell::RowWasText( *slider.pE, &bParent ) == shell::DefaultText( slider ) );
	REQUIRE_FALSE( bParent );
	shell::Reg().Inheritance( nullptr, nullptr, nullptr );
}

TEST_CASE( "page: a value on a row belongs to its row, and what reads like the default is it", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	const shell::Ref level = shell::FindRef( "k.level" );
	REQUIRE( level );
	shell::Select( nullptr );
	Session t( [ & ] { shell::Control( level, 400.0f, 100.0f, shell::At{}, false ); shell::DrawDrop(); } );
	t.Click( ImVec2( 380.0f, 100.0f ) );
	REQUIRE( shell::DropOpen() );
	REQUIRE( shell::s_sSelectedEntry == "k.locked" );
	shell::CloseDrop();
	t.Frame( 20 );
	shell::Select( nullptr );

	const shell::Ref slider = shell::FindRef( "c.op" );
	s_flOpacity = 0.9995f;   // "1.00", as the default
	REQUIRE( shell::MarkOf( slider ) == shell::Mark::Nothing );
	s_flOpacity = 0.95f;
	REQUIRE( shell::MarkOf( slider ) == shell::Mark::Own );
	s_flOpacity = 1.0f;
}

TEST_CASE( "changes: stored values in the menu's words, every change once", "[overlay_atoms]" )
{
	Headless::Get();
	const auto Raw = []( bool bSw, float fl ) { return [ = ]( const std::string &s ) -> ParentRaw
	{
		if ( s == "a.sw" ) return { Value{ bSw }, Value{ false } };
		if ( s == "a.sl" ) return { Value{ fl }, shell::FindRef( "a.sl" ).Default() };
		return {};
	}; };
	std::set<std::string> keys{ "a.sw", "a.sl", "gone.key" };
	const auto out = shell::StoredChanges( keys, Raw( false, 1.0f ), Raw( true, 1.0f ) );
	REQUIRE( out.size() == 1 );   // what reads the same is no change
	REQUIRE( ( out[ 0 ].sWas == "off" && out[ 0 ].sNow == "on" ) );
	REQUIRE( out[ 0 ].sName == shell::FindRef( "a.sw" ).Title() );
	REQUIRE( keys == std::set<std::string>{ "gone.key" } );   // left to the caller
}

TEST_CASE( "colours: what lies on the game looks as dark there as it was drawn", "[overlay_atoms]" )
{
	// Over white, blended in linear light: the same as the plain blend of the coded values.
	const auto Seen = []( float c, float a ) { return std::pow( std::pow( c, 2.2f ) * a + 1.0f - a, 1.0f / 2.2f ); };
	REQUIRE_THAT( Seen( 0.0f, OverGame( 0.5f ) ), WithinAbs( 0.5f, 1e-3f ) );
	const float a = (float)( OverGame( IM_COL32( 51, 51, 51, 204 ) ) >> IM_COL32_A_SHIFT ) / 255.0f;
	REQUIRE_THAT( Seen( 0.2f, a ), WithinAbs( 0.2f * 0.8f + 0.2f, 0.006f ) );
	REQUIRE( OverGame( IM_COL32( 20, 30, 40, 0 ) ) >> IM_COL32_A_SHIFT == 0 );
	REQUIRE( OverGame( IM_COL32( 20, 30, 40, 255 ) ) >> IM_COL32_A_SHIFT == 255 );
}

TEST_CASE( "keys: pages go round, Shift steps small, Ctrl+D goes back to the parent", "[overlay_atoms]" )
{
	Headless::Get();
	s_all = {};
	Session t( [] { shell::RunKeyboard(); } );
	const auto With = [ & ]( ImGuiKey mod, ImGuiKey k )
	{
		ImGui::GetIO().AddKeyEvent( mod, true );
		t.Key( k );
		ImGui::GetIO().AddKeyEvent( mod, false );
		t.Frame();
	};
	const auto areas = shell::Reg().RailAreas();
	REQUIRE( areas.size() > 2 );
	shell::SetSelectedArea( areas.front()->Id() );
	With( ImGuiMod_Ctrl, ImGuiKey_LeftArrow );
	REQUIRE( shell::s_sSelectedArea == areas.back()->Id() );
	With( ImGuiMod_Ctrl, ImGuiKey_RightArrow );
	REQUIRE( shell::s_sSelectedArea == areas.front()->Id() );

	shell::SetSelectedArea( "t.all" );
	shell::s_eFocusRegion = shell::Region::Sheet;
	s_all.nStep = 20;
	shell::Select( shell::FindRef( "a.st" ).pE );
	t.Key( ImGuiKey_RightArrow );
	REQUIRE( s_all.nStep == 25 );
	With( ImGuiMod_Shift, ImGuiKey_RightArrow );
	REQUIRE( s_all.nStep == 26 );
	s_all.fl = 1.0f;
	shell::Select( shell::FindRef( "a.sl" ).pE );
	With( ImGuiMod_Shift, ImGuiKey_LeftArrow );
	REQUIRE_THAT( s_all.fl, WithinAbs( 0.9f, 1e-5f ) );

	// In a game's profile the key is dropped, as by the mark; the default is not written.
	std::string sDropped;
	shell::Reg().Inheritance( []{ return std::string( "Parent" ); }, []( const std::string & ) { return InheritState::Overridden; },
		[ & ]( const std::string &s ) { sDropped = s; return true; } );
	With( ImGuiMod_Ctrl, ImGuiKey_D );
	REQUIRE( sDropped == shell::FindRef( "a.sl" ).Key() );
	REQUIRE( s_all.fl > 0.5f );
	shell::Reg().Inheritance( nullptr, nullptr, nullptr );
	With( ImGuiMod_Ctrl, ImGuiKey_D );
	REQUIRE( s_all.fl == 0.0f );
	shell::Select( nullptr );
}

TEST_CASE( "a stored value becomes the row's value", "[overlay_atoms]" )
{
	const std::vector<Option> versions = { { 0, "V1" }, { 3, "V3" }, { 4, "V3 Hybrid" }, { 5, "V3.5" }, { 6, "V3.5 Hybrid" } };
	const std::vector<Option> hide = { { 0, "Fade out" }, { 1, "Focus" } };
	const auto Of = []( Kind k, const std::vector<Option> &o, Value def, Value parent, Value rawDef ) { return ValueFromRaw( k, o, def, { parent, rawDef } ); };
	const auto S = []( const char *psz ) { return Value{ std::string( psz ) }; };
	REQUIRE( Of( Kind::Choice, versions, 0, S( "v3" ), S( "v1" ) ) == Value{ 3 } );
	REQUIRE( Of( Kind::Choice, versions, 0, S( "v3_5_hybrid" ), S( "v1" ) ) == Value{ 6 } );
	REQUIRE( Of( Kind::Choice, hide, 1, S( "fade" ), S( "focus" ) ) == Value{ 0 } );
	REQUIRE_FALSE( Of( Kind::Choice, hide, 1, S( "f" ), S( "focus" ) ).has_value() );
	REQUIRE_FALSE( Of( Kind::Choice, hide, 1, 7, 0 ).has_value() );
	REQUIRE( Of( Kind::Switch, {}, false, 72, 0 ) == Value{ true } );             // "no limit" is 0
	REQUIRE( Of( Kind::Switch, {}, false, 0xFF0000, Value{} ) == Value{ true } ); // "follows the accent" is null
	REQUIRE( Of( Kind::Switch, {}, true, false, true ) == Value{ false } );
	REQUIRE( Of( Kind::Slider, {}, 1.0f, 1.35f, 1.0f ) == Value{ 1.35f } );
	REQUIRE_FALSE( Of( Kind::Slider, {}, 90, 4, 2 ).has_value() );                // another unit
}

TEST_CASE( "controls: a slider that goes grey while it is dragged lets go of the pointer", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	bool bDead = false;
	Session t( [ & ] { shell::SliderAt( "s", ImRect( 100, 100, 300, 128 ), 0.5f, bDead ); } );
	t.To( ImVec2( 200.0f, 114.0f ) );
	t.Down();
	REQUIRE( ImGui::GetActiveID() != 0 );
	bDead = true;
	t.Frame();
	REQUIRE( ImGui::GetActiveID() == 0 );
	t.Up();
}

TEST_CASE( "controls: a stepper goes one step per click and more while it is held", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	s_all = {};
	const shell::Ref r = shell::FindRef( "a.st" );
	Session t( [ & ] { shell::Control( r, 400.0f, 100.0f, shell::At{}, false ); } );
	t.Click( ImVec2( 392.0f, 100.0f ) );   // plus
	REQUIRE( s_all.nStep == 15 );
	t.Down();
	t.Frame( 20 );
	REQUIRE( s_all.nStep == 20 );          // not yet
	t.Frame( 60 );
	const int n = s_all.nStep;
	REQUIRE( n > 30 );
	t.Up();
	t.Frame( 60 );
	REQUIRE( s_all.nStep <= n + 5 );       // it ends with the button
	// Plus while a number is being typed goes from that number.
	const int nStep = 5;
	t.Click( ImVec2( 397.0f - 70.0f, 100.0f ) );
	REQUIRE_FALSE( shell::s_sEditing.empty() );
	t.Frame( 2 );
	ImGui::GetIO().AddInputCharacter( '4' );
	ImGui::GetIO().AddInputCharacter( '0' );
	t.Frame( 2 );
	t.Click( ImVec2( 392.0f, 100.0f ) );
	REQUIRE( s_all.nStep == 40 + nStep );
	s_all.nStep = 100;
	t.Click( ImVec2( 392.0f, 100.0f ) );
	REQUIRE( s_all.nStep == 100 );
}

TEST_CASE( "controls: all of a number is shown while it is typed", "[overlay_atoms]" )
{
	Headless::Get();
	for ( const float flScale : { 0.5f, 1.0f, 2.0f } )
	{
		const ScopedScale scale( flScale );
		INFO( "UI scale " << flScale );
		std::string s = "240", sOut;
		bool bRight = true, bOpen = true;
		float flWide = 54.0f;
		int nIn = 0;
		Session t( [ & ]
		{
			if ( !bOpen )
				return;
			const ImRect rc( 400.0f - Px( flWide ), 100.0f, 400.0f, 100.0f + Px( 26.0f ) );
			const int n0 = kit::Dl()->VtxBuffer.Size;
			std::string sNew = s;
			bool bDone = false;
			if ( shell::EditAt( "n", rc, &sNew, &bDone, TypeRole::Value, bRight ) )
				sOut = sNew;
			bOpen = !bDone;
			// Whole letters of the text inside the box; the cursor is thinner than any.
			nIn = 0;
			const ImVector<ImDrawVert> &v = kit::Dl()->VtxBuffer;
			for ( int i = n0; i + 3 < v.Size; i++ )
				if ( v[ i ].col == Col( Role::TextPrimary ) && v[ i + 2 ].col == v[ i ].col && v[ i ].uv.x < v[ i + 1 ].uv.x && v[ i ].pos.y == v[ i + 1 ].pos.y &&
				     v[ i + 1 ].pos.x == v[ i + 2 ].pos.x && v[ i + 2 ].pos.x - v[ i ].pos.x > Px( 2.0f ) && v[ i ].pos.x >= rc.Min.x && v[ i + 2 ].pos.x <= rc.Max.x )
					nIn++;
		} );
		const auto Type = [ & ]( const char *psz )
		{
			for ( int n = 1; *psz; psz++, n++ )
			{
				INFO( "letter " << n );
				ImGui::GetIO().AddInputCharacter( (unsigned)*psz );
				t.Frame();
				CHECK( nIn >= n - 1 );   // the new one may take a frame to come in
				t.Frame();
				CHECK( nIn == n );
			}
		};
		const auto Open = [ & ]{ bOpen = shell::s_bEditNew = true; t.Frame( 3 ); };
		Open();
		CHECK( nIn == 3 );
		Type( "1444" );
		t.Key( ImGuiKey_Backspace );
		t.Frame();
		CHECK( nIn == 3 );
		t.Key( ImGuiKey_Home );
		CHECK( nIn == 3 );
		// Pasted, more than fits: its end is shown. Shortened again: all of it.
		for ( int i = 0; i < 12; i++ )
			ImGui::GetIO().AddInputCharacter( '8' );
		t.Frame( 2 );
		for ( int i = 0; i < 12; i++ )
			t.Key( ImGuiKey_Backspace );
		t.Frame();
		CHECK( nIn == 3 );
		t.Key( ImGuiKey_Enter );
		CHECK( sOut == "144" );
		// A field of text beside it.
		bRight = false;
		flWide = 210.0f;
		Open();
		Type( "Imported" );
		t.Key( ImGuiKey_Enter );
		CHECK( sOut == "Imported" );
	}
}

TEST_CASE( "controls: a typed number is read, kept inside its range, never put on the steps", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	s_all = {};
	const shell::Ref st = shell::FindRef( "a.st" ), sl = shell::FindRef( "a.sl" );
	Session t( [ & ]
	{
		shell::NumberAt( st, 400.0f, 100.0f, TypeRole::Value, shell::At{}, false );
		shell::NumberAt( sl, 400.0f, 200.0f, TypeRole::Value, shell::At{}, false );
	} );
	const auto Type = [ & ]( float y, const char *psz, ImGuiKey eEnd )
	{
		t.Click( ImVec2( 397.0f, y ) );
		REQUIRE_FALSE( shell::s_sEditing.empty() );
		t.Frame( 2 );
		for ( const char *p = psz; *p; p++ )
			ImGui::GetIO().AddInputCharacter( (unsigned)*p );
		t.Frame( 2 );
		t.Key( eEnd );
		t.Frame( 2 );
		REQUIRE( shell::s_sEditing.empty() );
	};
	Type( 100.0f, "37", ImGuiKey_Enter );
	REQUIRE( s_all.nStep == 37 );
	Type( 100.0f, "9999", ImGuiKey_Enter );
	REQUIRE( s_all.nStep == 100 );
	Type( 100.0f, "-5", ImGuiKey_Enter );
	REQUIRE( s_all.nStep == 10 );
	Type( 100.0f, "abc", ImGuiKey_Enter );
	REQUIRE( s_all.nStep == 10 );
	Type( 100.0f, "50", ImGuiKey_Escape );
	REQUIRE( s_all.nStep == 10 );
	Type( 200.0f, "3,3", ImGuiKey_Enter );
	REQUIRE_THAT( s_all.fl, WithinAbs( 3.3f, 1e-4f ) );
	// Left with the mouse: taken.
	t.Click( ImVec2( 397.0f, 100.0f ) );
	t.Frame( 2 );
	ImGui::GetIO().AddInputCharacter( '4' );
	ImGui::GetIO().AddInputCharacter( '2' );
	t.Frame( 3 );
	t.Click( ImVec2( 900.0f, 700.0f ) );
	REQUIRE( s_all.nStep == 42 );
	// Left for another number, drawn before or after it, and with Tab: taken, and the other one is typed next.
	const auto Leave = [ & ]( float y, const char *psz, float yTo )
	{
		if ( shell::s_sEditing.empty() )
			t.Click( ImVec2( 397.0f, y ) );
		t.Frame( 2 );
		for ( const char *p = psz; *p; p++ )
			ImGui::GetIO().AddInputCharacter( (unsigned)*p );
		t.Frame( 2 );
		yTo > 0.0f ? t.Click( ImVec2( 397.0f, yTo ) ) : t.Key( ImGuiKey_Tab );
		t.Frame( 3 );
	};
	Leave( 200.0f, "2.5", 100.0f );
	REQUIRE_THAT( s_all.fl, WithinAbs( 2.5f, 1e-4f ) );
	REQUIRE_FALSE( shell::s_sEditing.empty() );
	Leave( 100.0f, "55", 200.0f );
	REQUIRE( s_all.nStep == 55 );
	Leave( 200.0f, "4.5", -1.0f );
	REQUIRE_THAT( s_all.fl, WithinAbs( 4.5f, 1e-4f ) );
	REQUIRE( shell::s_sEditing.empty() );
	shell::Select( nullptr );
}

TEST_CASE( "a row that shows something else than it stores is not marked as changed by it", "[overlay_atoms]" )
{
	const shell::Ref r = shell::FindRef( "s.shows" );
	s_flStored = 2.0f;
	s_flShown = 7.0f;
	REQUIRE( shell::ShownText( r ) == "7" );
	REQUIRE( shell::PaletteValueText( "s.shows" ) == "7" );
	REQUIRE( shell::ValueText( r ) == "2" );
	REQUIRE( shell::MarkOf( r ) == shell::Mark::Nothing );
	REQUIRE( shell::ChangedOn( *shell::Reg().FindArea( "t.shows" ) ).empty() );
	s_flStored = 3.0f;
	s_flShown = 2.0f;   // looks like the default and is not
	REQUIRE( shell::MarkOf( r ) == shell::Mark::Own );
	REQUIRE( shell::ChangedOn( *shell::Reg().FindArea( "t.shows" ) ).size() == 1 );
	shell::ResetRow( r );   // what would be reset does not stand there
	REQUIRE( s_flStored == 3.0f );
	s_flShown = 3.0f;
	shell::ResetRow( r );
	REQUIRE( s_flStored == 2.0f );
}

TEST_CASE( "colour code: typed or pasted in every form, and the menu goes on afterwards", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	const Entry &e = *shell::Reg().FindEntry( "c.col" );
	int nPressed = 0;
	const ImRect rcOther( 700.0f, 600.0f, 800.0f, 630.0f );
	Session t( [ & ]
	{
		float y = 100.0f;
		shell::DrawPicker( e, 100.0f, &y, 460.0f, false );
		if ( shell::ButtonAt( "other", rcOther, "Other" ) )
			nPressed++;
	} );
	t.Frame( 2 );
	const ImVec2 vCode( 560.0f - shell::ButtonWidth( "Copy" ) - 8.0f - 50.0f, 115.0f );   // no kind above it here
	const auto Type = [ & ]( const char *psz )
	{
		t.Click( vCode );
		REQUIRE_FALSE( shell::s_sEditing.empty() );
		t.Frame( 3 );
		REQUIRE_FALSE( shell::s_sEditing.empty() );
		for ( const char *p = psz; *p; p++ )
			ImGui::GetIO().AddInputCharacter( (unsigned)*p );
		t.Frame( 2 );
	};
	const auto Enter = [ & ]( const char *psz ) { Type( psz ); t.Key( ImGuiKey_Enter ); t.Frame( 2 ); REQUIRE( shell::s_sEditing.empty() ); };
	Enter( "#ff8800" );   REQUIRE( s_nColor == 0xFF8800 );
	Enter( "00Aa11" );    REQUIRE( s_nColor == 0x00AA11 );
	Enter( "#f80" );      REQUIRE( s_nColor == 0xFF8800 );
	Enter( "123" );       REQUIRE( s_nColor == 0x112233 );
	REQUIRE( s_flOpacity == 1.0f );
	Enter( "#44556680" ); REQUIRE( s_nColor == 0x445566 );
	REQUIRE_THAT( s_flOpacity, Catch::Matchers::WithinAbs( 128.0f / 255.0f, 0.001f ) );
	Enter( "hello" );     REQUIRE( s_nColor == 0x445566 );
	Enter( "12345" );     REQUIRE( s_nColor == 0x445566 );
	Type( "#abcdef" );
	t.Key( ImGuiKey_Escape );
	t.Frame( 2 );
	REQUIRE( ( shell::s_sEditing.empty() && s_nColor == 0x445566 ) );

	// A click elsewhere takes the code over, and the next one presses what is there.
	Type( "#010203" );
	t.Click( ImVec2( 900.0f, 800.0f ) );
	REQUIRE( ( shell::s_sEditing.empty() && s_nColor == 0x010203 ) );
	t.Click( rcOther.GetCenter() );
	REQUIRE( nPressed == 1 );

	// Pasted over what is selected.
	ImGuiPlatformIO &pio = ImGui::GetPlatformIO();
	const auto fnRead = pio.Platform_GetClipboardTextFn;
	const auto fnWrite = pio.Platform_SetClipboardTextFn;
	controls::SetClipboardHooks( [] { return std::string( " #A1B2C3 " ); }, []( std::string ) {} );
	controls::InstallImGuiClipboard();
	Type( "" );
	ImGui::GetIO().AddKeyEvent( ImGuiMod_Ctrl, true );
	t.Key( ImGuiKey_V );
	ImGui::GetIO().AddKeyEvent( ImGuiMod_Ctrl, false );
	t.Key( ImGuiKey_Enter );
	controls::SetClipboardHooks( nullptr, nullptr );
	pio.Platform_GetClipboardTextFn = fnRead;
	pio.Platform_SetClipboardTextFn = fnWrite;
	REQUIRE( s_nColor == 0xA1B2C3 );
}

TEST_CASE( "dropdown: opens, writes once, and Esc or a press beside it changes nothing", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	s_all = {};
	const shell::Ref r = shell::FindRef( "a.dd" );
	shell::CloseDrop();   // nothing is open
	REQUIRE_FALSE( shell::DropOpen() );
	REQUIRE_FALSE( shell::DropKeyboard() );
	ImVec2 v( 400.0f, 100.0f );
	Session t( [ & ]
	{
		shell::DropKeyboard();
		shell::Control( r, v.x, v.y, shell::At{}, false );
		shell::DrawDrop();
	} );
	const auto Open = [ & ]
	{
		t.Click( ImVec2( v.x - 20.0f, v.y ) );
		t.Frame( 20 );
		REQUIRE( shell::DropOpen() );
	};
	const auto Line = [ & ]( int n ) { return ImVec2( v.x - 60.0f, v.y + 15.0f + 5.0f + 5.0f + 32.0f * ( (float)n + 0.5f ) ); };
	Open();
	t.Click( Line( 3 ) );
	REQUIRE_FALSE( shell::DropOpen() );
	REQUIRE( ( s_all.nDrop == 3 && s_all.nDropWrites == 1 ) );
	t.Click( Line( 5 ) );   // while it rolls up
	REQUIRE( s_all.nDropWrites == 1 );
	t.Frame( 20 );
	Open();
	t.Click( ImVec2( 900.0f, 700.0f ) );
	REQUIRE_FALSE( shell::DropOpen() );
	t.Frame( 20 );
	Open();
	t.Key( ImGuiKey_Escape );
	REQUIRE_FALSE( shell::DropOpen() );
	REQUIRE( ( s_all.nDrop == 3 && s_all.nDropWrites == 1 ) );
	t.Frame( 20 );
	Open();
	t.Key( ImGuiKey_DownArrow );   // the one after the one it has
	t.Key( ImGuiKey_Enter );
	REQUIRE( ( s_all.nDrop == 4 && s_all.nDropWrites == 2 ) );
	t.Frame( 20 );
	// No room below: it opens upwards.
	v = ImVec2( 400.0f, 1050.0f );
	t.Frame();
	Open();
	t.Click( ImVec2( v.x - 60.0f, v.y - 15.0f - 5.0f - 5.0f - 32.0f * 0.5f ) );
	REQUIRE( s_all.nDrop == 6 );
	t.Frame( 20 );
	// No room to the left of it: it stays on the screen.
	v = ImVec2( 100.0f, 100.0f );
	t.Frame();
	Open();
	t.Click( ImVec2( 20.0f, Line( 1 ).y ) );
	REQUIRE( s_all.nDrop == 1 );
	t.Frame( 20 );
	// Its button is gone: so is the list.
	Open();
	t.draw = [] { shell::DropKeyboard(); shell::DrawDrop(); };
	t.Frame( 5 );
	REQUIRE_FALSE( shell::DropOpen() );
	t.Frame( 20 );
	shell::Select( nullptr );
}

TEST_CASE( "controls: options stand side by side only where they fit", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	const shell::Ref seg = shell::FindRef( "a.seg" ), dd = shell::FindRef( "a.dd" );
	REQUIRE( shell::IsSegmented( seg, 800.0f ) );
	REQUIRE_FALSE( shell::IsSegmented( seg, 150.0f ) );
	REQUIRE_FALSE( shell::IsSegmented( dd, 5000.0f ) );   // seven
}

namespace
{
	// The page as the menu draws it, at the top left of the screen.
	void PageAt( float w = 1920.0f, float h = 1080.0f )
	{
		shell::s_View.f = Frame::For( w, h, 1.0f, 1.0f, 5.0f, SideHost::Always, false );
		shell::s_View.o = ImVec2( 0.0f, 0.0f );
	}
	// Presses down along x until fn is true; where that was, or -1.
	float PressDown( Session &t, float x, float y0, float y1, const std::function<bool()> &fn )
	{
		for ( float y = y0; y < y1; y += 11.0f )
		{
			t.Click( ImVec2( x, y ) );
			if ( fn() )
				return y;
		}
		return -1.0f;
	}
}

TEST_CASE( "page: the control on a row gets the click, once, and the row is selected with it", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	PageAt();
	const Frame &f = shell::s_View.f;
	s_all = {};
	shell::GoTo( "t.all" );
	Session t( [ & ] { shell::DrawList( *shell::SelectedArea() ); shell::DrawDrop(); } );
	t.Frame( 60 );
	const float x = shell::s_View.X( f.rail + f.ColumnW() - f.px - 20.0f ), y0 = shell::s_View.Y( f.top + f.head ), y1 = shell::s_View.Y( f.h );
	const float y = PressDown( t, x, y0, y1, [] { return s_all.bSw; } );
	REQUIRE( y > 0.0f );
	REQUIRE( shell::SelectedEntry()->Id() == "a.sw" );
	t.Click( ImVec2( x, y ) );
	REQUIRE_FALSE( s_all.bSw );
	// The row beside its control: only selects.
	shell::Select( nullptr );
	t.Click( ImVec2( shell::s_View.X( f.rail + 40.0f ), y ) );
	REQUIRE( shell::SelectedEntry()->Id() == "a.sw" );
	REQUIRE_FALSE( s_all.bSw );
	// A row that cannot be changed can still be read about.
	const float x2 = shell::s_View.X( f.rail + f.list - f.ColumnW() + 40.0f );
	REQUIRE( PressDown( t, x2, y0, y1, [] { return shell::SelectedEntry() && shell::SelectedEntry()->Id() == "a.dead"; } ) > 0.0f );
	REQUIRE_FALSE( s_all.bDead );
	shell::Select( nullptr );
}

TEST_CASE( "page: ImGui's stacks are as before after every control, whatever happens to it", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	PageAt();
	const Frame &f = shell::s_View.f;
	s_all = {};
	shell::GoTo( "t.all" );
	Session t( [ & ]
	{
		ImGuiContext &g = *GImGui;
		const int a = g.StyleVarStack.Size, b = g.ColorStack.Size, c = g.CurrentWindow->IDStack.Size, d = g.FontStack.Size, e = g.CurrentWindow->DrawList->_ClipRectStack.Size;
		shell::DropKeyboard();
		shell::DrawRail();
		shell::DrawHeader( *shell::SelectedArea() );
		shell::DrawList( *shell::SelectedArea() );
		shell::DrawDrop();
		REQUIRE( g.StyleVarStack.Size == a );
		REQUIRE( g.ColorStack.Size == b );
		REQUIRE( g.CurrentWindow->IDStack.Size == c );
		REQUIRE( g.FontStack.Size == d );
		REQUIRE( g.CurrentWindow->DrawList->_ClipRectStack.Size == e );
	} );
	for ( float x : { f.rail + f.ColumnW() - f.px - 20.0f, f.rail + f.ColumnW() - 150.0f, f.rail + f.list - 40.0f } )
		PressDown( t, shell::s_View.X( x ), 60.0f, 700.0f, [] { return false; } );
	shell::s_sEditing.clear();
	shell::CloseDrop();
	t.Frame( 20 );
	shell::Select( nullptr );
}

TEST_CASE( "page: a card somebody opens comes into view, one that grows by itself does not", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	PageAt();
	Frame &f = shell::s_View.f;
	f.bTwo = false;
	shell::GoTo( "t.fold" );
	Session t( [ & ] { shell::DrawList( *shell::SelectedArea() ); } );
	f.view = 230.0f;   // the names fit, what is in the second card does not
	const Area &a = *shell::SelectedArea();
	const CardView c = a.Cards()[ 1 ];
	REQUIRE( c.sName == "More" );
	REQUIRE_FALSE( shell::FoldOpen( a, c ) );
	shell::s_sSelectedFold = "More";
	shell::s_bKeyNav = true;
	t.Frame( 60 );
	const float y = shell::s_ySel0;
	shell::ToggleFold( a, c );
	t.Frame( 60 );
	REQUIRE( shell::s_ySel0 == y );
	shell::ToggleFold( a, c );
	t.Frame( 60 );
	shell::ToggleFold( a, c );
	shell::s_bKeyAct = true;
	t.Frame( 90 );
	REQUIRE( shell::s_ySel0 < y - 40.0f );
	REQUIRE( shell::s_ySel0 >= shell::s_View.Y( f.top + f.head ) );
	shell::s_Folds.clear();
	shell::s_bKeyNav = false;
	shell::Select( nullptr );
	PageAt();
}

TEST_CASE( "no two things on a page, in the search or in a dialog share an id", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	PageAt();
	kit::s_bCheckIds = true;
	kit::s_IdConflicts.clear();
	std::set<std::string> words{ "" };
	{
		Session t( [ & ] { shell::DrawHeader( *shell::SelectedArea() ); shell::DrawList( *shell::SelectedArea() ); shell::DrawDrop(); } );
		for ( size_t i = 0; i < shell::Reg().AreaCount(); i++ )
		{
			const Area &a = shell::Reg().AreaAt( i );
			for ( size_t n = 0; n < a.EntryCount(); n++ )
			{
				std::istringstream is( a.EntryAt( n ).Title() );
				for ( std::string w; is >> w; )
					words.insert( w );
				shell::GoTo( a.EntryAt( n ).Id() );
				t.Frame( 2 );
			}
		}
		words.insert( "wobble" );
	}
	shell::Reg().SnapshotShown();
	size_t nMost = 0;
	{
		std::vector<PaletteItem> items;
		Session t( [ & ] { shell::DrawPaletteWindow( false, items ); shell::DrawDrop(); } );
		shell::s_bPaletteOpen = true;
		for ( const std::string &w : words )
		{
			shell::s_sPaletteQuery = w;
			items = Build( shell::Reg(), w );
			nMost = std::max( nMost, w == "wobble" ? items.size() : 0 );
			for ( shell::s_nPaletteSel = 0; shell::s_nPaletteSel < (int)items.size(); shell::s_nPaletteSel += 8 )
				t.Frame( 30 );
		}
		shell::s_bPaletteOpen = false;
		shell::s_sPaletteQuery.clear();
		t.Frame( 60 );
	}
	REQUIRE( nMost == 2 );   // the two hidden ones are there
	{
		Session t( [ & ] { DrawModal( kSlab ); } );
		ModalSpec m;
		m.sTitle = "Name";
		std::string sText;
		bool bEditing = false;
		m.fnBody = [ & ]( ModalBodyCtx &ctx ) { controls::Text( ModalNextRow( ctx ), "name", &sText, &bEditing ); };
		OpenModal( m );
		t.Frame( 20 );
		CloseModal();
		t.Frame( 30 );
	}
	REQUIRE( kit::s_IdConflicts == std::vector<std::string>{} );
	// The check itself finds one.
	{
		Session t( [ & ] { shell::Press( "same", ImRect( 100, 100, 200, 200 ) ); shell::Press( "same", ImRect( 300, 100, 400, 200 ) ); } );
		t.Frame( 2 );
	}
	REQUIRE( kit::s_IdConflicts.size() == 1 );
	kit::s_IdConflicts.clear();
	kit::s_bCheckIds = false;
	shell::s_OpenGroups.clear();
	shell::s_Folds.clear();
	shell::Select( nullptr );
	PageAt();
}

TEST_CASE( "page: a group's column is the one it was given", "[overlay_atoms]" )
{
	Headless::Get();
	const std::vector<CardView> cards = shell::Reg().FindArea( "t.all" )->Cards();
	REQUIRE( cards.size() == 2 );
	// The declared one first; the rest of the group is in it, not in a second card of that name.
	REQUIRE( ( cards[ 0 ].sName == "Right" && cards[ 0 ].nColumn == 1 && cards[ 0 ].rows.size() == 5 ) );
	REQUIRE( ( cards[ 1 ].sName == "Left" && cards[ 1 ].nColumn == 0 ) );
}

TEST_CASE( "left column: a category opens and closes, also while it still moves; pages open", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	PageAt();
	const Frame &f = shell::s_View.f;
	shell::GoTo( "t.all" );
	shell::s_OpenGroups.clear();
	Session t( [ & ] { shell::DrawRail(); } );
	t.Frame( 30 );
	const float x = shell::s_View.X( 100.0f );
	const auto Cat = [ & ]( int n ) { return ImVec2( x, shell::s_View.Y( f.top + f.group * ( (float)n + 0.5f ) ) ); };
	t.Click( Cat( 0 ) );
	REQUIRE( shell::GroupOpen( RailGroup::Display ) );
	t.Click( Cat( 0 ) );   // a few frames later: back again
	REQUIRE_FALSE( shell::GroupOpen( RailGroup::Display ) );
	t.Frame( 30 );
	t.Click( Cat( 1 ) );   // the second one stands where it did
	REQUIRE( shell::GroupOpen( RailGroup::Motion ) );
	t.Frame( 30 );
	t.Click( ImVec2( x, shell::s_View.Y( f.top + 2.0f * f.group + 1.5f * f.area ) ) );
	REQUIRE( shell::SelectedArea()->Id() == "image.motionblur" );
	shell::s_OpenGroups.clear();
}

TEST_CASE( "left column: one open category at a time is a setting", "[overlay_atoms]" )
{
	Headless::Get();
	auto g = gamescope::config::LoadGlobal();
	const bool bWas = g.overlay.rail_one_open;
	for ( bool bOne : { true, false } )
	{
		g.overlay.rail_one_open = bOne;
		gamescope::config::EnqueueGlobalWrite( g );
		REQUIRE( gamescope::config::LiveSettings().overlay.rail_one_open == bOne );
		shell::s_OpenGroups.clear();
		shell::ToggleGroup( RailGroup::Display );
		shell::ToggleGroup( RailGroup::Motion );
		REQUIRE( shell::GroupOpen( RailGroup::Motion ) );
		REQUIRE( shell::GroupOpen( RailGroup::Display ) == !bOne );
		// The page's own category opens with it.
		shell::GoTo( "system.zoom" );
		REQUIRE( shell::GroupOpen( RailGroup::Overlay ) );
	}
	g.overlay.rail_one_open = bWas;
	gamescope::config::EnqueueGlobalWrite( g );
	shell::s_OpenGroups.clear();
}

TEST_CASE( "left column: the open page is scrolled into view", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	PageAt();
	shell::s_View.f.h = shell::s_View.f.top + 160.0f;   // four categories do not fit
	shell::s_OpenGroups.clear();
	shell::GoTo( "t.all" );
	Session t( [ & ] { shell::DrawRail(); } );
	shell::GoTo( "system.zoom" );
	t.Frame( 90 );
	// From below, the page above it is there to be opened.
	for ( float y = shell::s_View.f.h - 4.0f; y > shell::s_View.f.top && shell::SelectedArea()->Id() == "system.zoom"; y -= 11.0f )
		t.Click( ImVec2( shell::s_View.X( 100.0f ), shell::s_View.Y( y ) ) );
	REQUIRE( shell::SelectedArea()->Id() == "system.crosshair" );
	shell::s_OpenGroups.clear();
	PageAt();
}

TEST_CASE( "motion: what turns round while it moves goes on from where it is", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	float flTarget = 0.0f, fl = 0.0f;
	Session t( [ & ] { fl = kit::Glide( ImGui::GetID( "g" ), flTarget, 0.18f ); } );
	t.Frame( 2 );
	flTarget = 100.0f;
	t.Frame( 4 );
	const float flHalf = fl;
	REQUIRE( ( flHalf > 5.0f && flHalf < 95.0f ) );
	flTarget = 0.0f;
	t.Frame();

	REQUIRE( ( fl > flHalf && fl < flHalf + 20.0f ) );   // where it is by now, no jump to either end
	t.Frame( 4 );
	REQUIRE( ( fl < flHalf && fl > 0.0f ) );
	t.Frame( 30 );
	REQUIRE( fl == 0.0f );
}

TEST_CASE( "scrolling: just far enough, never past the end, and the wheel is not pulled back", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	kit::Scroll s;
	bool bOver = true;
	float flContent = 1000.0f;
	Session t( [ & ] { s.Step( 200.0f, flContent, bOver ); } );
	s.Reveal( 40.0f, 80.0f, 10.0f );
	REQUIRE( s.flGoal == 0.0f );           // visible already
	s.Reveal( 300.0f, 340.0f, 10.0f );
	REQUIRE( s.flGoal == 150.0f );         // its end at the lower edge
	s.Reveal( 100.0f, 140.0f, 10.0f );
	REQUIRE( s.flGoal == 90.0f );
	s.Reveal( 960.0f, 1000.0f, 10.0f );
	REQUIRE( s.flGoal == 800.0f );
	s.Reveal( 100.0f, 700.0f, 0.0f );      // higher than the room: its start
	REQUIRE( s.flGoal == 100.0f );
	t.Frame( 60 );
	REQUIRE( s.flPos == 100.0f );
	ImGui::GetIO().AddMouseWheelEvent( 0.0f, -2.0f );
	t.Frame( 60 );
	REQUIRE( s.flPos == 280.0f );          // and stays there
	bOver = false;
	ImGui::GetIO().AddMouseWheelEvent( 0.0f, -2.0f );
	t.Frame( 60 );
	REQUIRE( s.flPos == 280.0f );
	flContent = 150.0f;                    // everything fits
	t.Frame( 60 );
	REQUIRE( s.flPos == 0.0f );
}

TEST_CASE( "dialog: Enter in its field takes the text and the dialog", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	int nTaken = 0;
	std::string sText;
	bool bEditing = false;
	ImRect rcRow;
	Session t( [ & ] { DrawModal( kSlab ); } );
	ModalSpec s;
	s.sTitle = "Name";
	s.fnBody = [ & ]( ModalBodyCtx &ctx ) { const RowCtx row = ModalNextRow( ctx ); rcRow = row.rc; controls::Text( row, "name", &sText, &bEditing ); };
	s.fnPrimary = [ & ] { nTaken++; };
	OpenModal( s );
	t.Frame( 20 );
	t.Click( ImVec2( rcRow.Max.x - 30.0f, rcRow.GetCenter().y ) );
	t.Frame( 2 );
	ImGui::GetIO().AddInputCharacter( 'h' );
	ImGui::GetIO().AddInputCharacter( 'i' );
	t.Frame( 3 );
	t.Key( ImGuiKey_Enter );
	REQUIRE( sText == "hi" );
	REQUIRE( ( nTaken == 1 && !IsModalOpen() ) );
	t.Frame( 20 );
}

TEST_CASE( "dialog: a box scrolls its own content and leaves ImGui as it was", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	ImRect rcBox, rcFirst;
	Session t( [ & ]
	{
		const int nBegin = GImGui->CurrentWindowStack.Size;
		DrawModal( kSlab );
		REQUIRE( GImGui->CurrentWindowStack.Size == nBegin );
	} );
	ModalSpec s;
	s.sTitle = "Boxes";
	s.flWidthBase = 860.0f;
	s.fnBody = [ & ]( ModalBodyCtx &ctx )
	{
		const char *const titles[] = { "One", "Two" };
		const ModalPaneRowLayout l = ModalPaneRow( ctx, titles, 2, 0.0f, 200.0f );
		rcBox = l.rcBox[ 0 ];
		for ( int n = 0; n < 2; n++ )
		{
			ModalPane p = ModalPaneBegin( l.rcBox[ n ], n ? "two" : "one" );
			for ( int i = 0; i < 30; i++ )
				if ( const ImRect rc = ModalPaneNextRow( p ); n == 0 && i == 0 )
					rcFirst = rc;
			ModalPaneEnd( p );
		}
	};
	OpenModal( s );
	t.Frame( 30 );
	const float y = rcFirst.Min.y;
	REQUIRE( rcBox.Contains( rcFirst.GetCenter() ) );
	t.To( ImVec2( rcBox.Max.x + 100.0f, rcBox.GetCenter().y ) );
	ImGui::GetIO().AddMouseWheelEvent( 0.0f, -2.0f );
	t.Frame( 40 );
	REQUIRE( rcFirst.Min.y == y );   // that was the other box
	t.To( rcBox.GetCenter() );
	ImGui::GetIO().AddMouseWheelEvent( 0.0f, -2.0f );
	t.Frame( 40 );
	REQUIRE( rcFirst.Min.y < y - 100.0f );
	CloseModal();
	t.Frame( 20 );
}

// The right column changes a setting exactly as its row does: every row of every page, off and on, up and down.
TEST_CASE( "overlay: the right column does what the row does", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	bool bMain = true;
	const auto Clean = [ & ] { s_all = {}; s_side = {}; s_side.bMain = bMain; s_bSwitch = s_bLocked = false; s_flSlider = 0.0f; s_nChoice = 0; };
	const auto All = []
	{
		std::string s;
		for ( size_t a = 0; a < shell::Reg().AreaCount(); a++ )
			for ( size_t i = 0; i < shell::Reg().AreaAt( a ).EntryCount(); i++ )
			{
				const Entry &e = shell::Reg().AreaAt( a ).EntryAt( i );
				if ( e.Binding().IsBound() )
					s += e.Id() + "=" + ValueToString( e.Binding().Get() ) + " ";
				for ( size_t p = 0; p < e.ParamCount(); p++ )
					s += e.ParamAt( p ).Id() + "=" + ValueToString( e.ParamAt( p ).Binding().Get() ) + " ";
			}
		return s;
	};
	Clean();
	PageAt();
	kit::s_bCheckIds = true;
	Session t( []
	{
		shell::s_bInput = !shell::DropOpen();
		shell::DrawList( *shell::SelectedArea() );
		shell::DrawSide( *shell::SelectedArea() );
		shell::s_bInput = true;
		shell::DrawDrop();
	} );
	const auto Find = []( char cWhere, const std::string &sId, const std::string &sName )
	{
		std::vector<kit::Item> out;
		for ( const kit::Item &i : kit::Items() )
			if ( i.sOf == cWhere + sId && i.sName == sName )
				out.push_back( i );
		return out;
	};
	// Sets the page up, presses one control there, and says what is stored then: "" if it is not there.
	const auto After = [ & ]( const std::string &sSel, const std::function<void()> &fnFrom, char cWhere, const shell::Ref &r, const std::string &sName, size_t n, float flAt, bool *pbLive )
	{
		Clean();
		fnFrom();
		shell::Select( shell::FindRef( sSel ).pE );
		t.To( ImVec2( 5.0f, 1070.0f ) );
		t.Frame( 40 );
		const std::vector<kit::Item> v = Find( cWhere, r.Id(), sName );
		if ( v.size() <= n )
			return std::string();
		*pbLive = v[ n ].bLive;
		t.Click( ImVec2( v[ n ].rc.Min.x + v[ n ].rc.GetWidth() * flAt, v[ n ].rc.GetCenter().y ) );
		if ( sName == "drop" && shell::DropOpen() )
		{
			t.Frame( 40 );
			const std::vector<kit::Item> l = Find( 'd', r.Id(), "pick" );
			REQUIRE( l.size() == r.Options().size() );
			t.Click( l[ flAt < 0.4f ? 0 : 2 ].rc.GetCenter() );   // the first or the third
			t.Frame( 40 );
		}
		return All();
	};
	int nDone = 0, nLocked = 0;
	for ( const char *pszArea : { "t.page", "t.all", "t.side", "t.side/off", "t.keys", "t.color", "t.fold" } )
	{
		bMain = !strchr( pszArea, '/' );
		pszArea = bMain ? pszArea : "t.side";
		const Area &area = *shell::Reg().FindArea( pszArea );
		shell::GoTo( pszArea );
		for ( size_t i = 0; i < area.EntryCount(); i++ )
		{
			const Entry &e = area.EntryAt( i );
			std::vector<shell::Ref> refs = { &e };
			if ( const Parameter *p = shell::Lead( e ) )
				refs.push_back( p );
			for ( const shell::Ref &r : shell::SideRows( e ) )
				refs.push_back( r );
			if ( e.IsPart() )
				continue;   // with its parent
			for ( const shell::Ref &r : refs )
				for ( const bool bParentOn : { false, true } )
				{
					if ( &e == r.pE && bParentOn )
						continue;
					const auto Parent = [ & ]( bool b ) { if ( e.GetKind() == Kind::Switch && !( r.pE == &e ) ) e.Binding().Set( Value{ b } ); };
					INFO( pszArea << " " << r.Id() << ( bParentOn ? ", parent on" : ", parent off" ) );
					const auto Try = [ & ]( const std::function<void()> &fnFrom, const char *pszName, size_t n, float flAt )
					{
						Clean();
						fnFrom();
						const bool bLocked = !r.Reason().empty();
						const std::string sBefore = All();
						bool bLive = false;
						const std::string sSide = After( e.Id(), fnFrom, 's', r, pszName, n, flAt, &bLive );
						if ( sSide.empty() )
							return false;
						INFO( pszName << " " << n << " from " << sBefore );
						CHECK( bLive == !bLocked );
						CHECK( ( sSide != sBefore ) == !bLocked );
						( bLocked ? nLocked : nDone )++;
						const std::string sRow = After( e.Id(), fnFrom, 'l', r, pszName, n, flAt, &bLive );
						if ( !sRow.empty() && r.GetKind() != Kind::Slider )
							CHECK( sRow == sSide );
						return true;
					};
					switch ( r.GetKind() )
					{
						case Kind::Switch:
							for ( const bool b : { false, true } )
								CHECK( Try( [ & ] { Parent( bParentOn ); r.Bind().Set( Value{ b } ); }, "sw", 0, 0.5f ) );
							break;
						case Kind::Slider:
							for ( const float fl : { 0.1f, 0.9f } )
							{
								const bool bThere = Try( [ & ] { Parent( bParentOn ); r.Bind().Set( Value{ ( r.Lo() + r.Hi() ) * 0.5f } ); }, "slider", 0, fl );
								CHECK( bThere == ( !r.pP || r.pP != shell::Lead( e ) || ( bParentOn && r.Reason().empty() ) ) );   // the number of a switch that is off, or locked, has no slider there
							}
							break;
						case Kind::Stepper:
							for ( const char *psz : { "+", "-" } )
								if ( r.pE != &e )
									CHECK( Try( [ & ] { Parent( bParentOn ); r.Bind().Set( Value{ (int)( r.Lo() + r.Hi() ) / 2 } ); }, psz, 0, 0.5f ) );
							break;
						case Kind::Choice:
							for ( size_t n = 0; n < r.Options().size(); n++ )
								if ( r.pE == &e )
								{
									const int nFrom = r.Options()[ n ? 0 : 1 ].nValue;
									CHECK( ( Try( [ & ] { r.Bind().Set( Value{ nFrom } ); }, "o", n, 0.5f ) || Try( [ & ] { r.Bind().Set( Value{ nFrom } ); }, "opt", n, 0.5f ) ) );
								}
							break;
						default: break;
					}
					if ( r.GetKind() == Kind::Choice && r.pE != &e )
						for ( const float fl : { 0.3f, 0.5f } )
							CHECK( Try( [ & ] { Parent( bParentOn ); r.Bind().Set( Value{ r.Options()[ 1 ].nValue } ); }, "drop", 0, fl ) );
				}
		}
	}
	bMain = true;
	Clean();
	kit::s_bCheckIds = false;
	shell::Select( nullptr );
	CHECK( nDone > 60 );
	CHECK( nLocked > 4 );
}

// The bar beside what scrolls (page, Log, search) is held, not only looked at.
TEST_CASE( "scroll bar: thumb and place are the same thing", "[overlay_atoms]" )
{
	kit::Scroll s;
	s.flView = 500.0f;
	s.flContent = 1000.0f;
	kit::Thumb t = kit::ThumbAt( s, 0.0f, 400.0f, 32.0f );
	REQUIRE( ( t.y == 0.0f && t.h == 200.0f ) );
	t = kit::ThumbAt( s, 500.0f, 400.0f, 32.0f );
	REQUIRE( t.y + t.h == 400.0f );
	s.flContent = 300000.0f;   // 10000 lines: it stays long enough to catch, and still reaches both ends
	for ( float at : { 0.0f, 1234.0f, 150000.0f, s.Max() } )
	{
		t = kit::ThumbAt( s, at, 400.0f, 32.0f );
		REQUIRE( t.h == 32.0f );
		REQUIRE_THAT( kit::ThumbTo( s, t, 400.0f ), WithinAbs( at, 0.5f ) );
	}
	t.y = 1e6f;
	REQUIRE( kit::ThumbTo( s, t, 400.0f ) == s.Max() );
	s.flContent = 100.0f;   // everything fits
	t = kit::ThumbAt( s, 0.0f, 400.0f, 32.0f );
	REQUIRE( ( t.h == 400.0f && t.y == 0.0f && kit::ThumbTo( s, t, 400.0f ) == 0.0f ) );
}

TEST_CASE( "scroll bar: dragged from where it was caught, paged beside the thumb", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	kit::Scroll s;
	const ImRect rcBar( 500.0f, 100.0f, 504.0f, 500.0f ), rcHit( 494.0f, 100.0f, 508.0f, 500.0f );
	bool bInput = true;
	Session t( [ & ] { shell::s_bInput = bInput; s.Step( 400.0f, 1600.0f, false ); shell::ScrollBar( s, rcBar, rcHit ); shell::s_bInput = true; } );
	t.To( ImVec2( 495.0f, 150.0f ) );   // beside the drawn bar: 5 px are enough to catch it. The thumb is 100 long.
	t.Down();
	REQUIRE( s.flPos == 0.0f );
	t.To( ImVec2( 900.0f, 250.0f ) );   // far beside it: still held
	REQUIRE_THAT( s.flPos, WithinAbs( 400.0f, 1.0f ) );
	bInput = false;                     // something opens over it: still held
	t.To( ImVec2( 900.0f, 2000.0f ) );
	REQUIRE( s.flPos == s.Max() );
	bInput = true;
	t.To( ImVec2( 900.0f, 150.0f ) );
	REQUIRE_THAT( s.flPos, WithinAbs( 0.0f, 1.0f ) );
	t.Up();
	t.To( ImVec2( 502.0f, 400.0f ) );
	REQUIRE_THAT( s.flPos, WithinAbs( 0.0f, 1.0f ) );
	t.Down();                           // the track: one page ...
	t.Frame( 15 );
	REQUIRE_THAT( s.flGoal, WithinAbs( 360.0f, 1.0f ) );
	t.Frame( 120 );                     // ... held: more, until the thumb is there, and no further
	const kit::Thumb th = kit::ThumbAt( s, s.flGoal, 400.0f, 32.0f );
	REQUIRE( ( th.y <= 300.0f && th.y + th.h > 300.0f ) );
	const float fl = s.flGoal;
	t.Frame( 60 );
	REQUIRE( s.flGoal == fl );
	t.Up();
}

// The Log's list, by mouse and keys: superdoc/features/log.md.
TEST_CASE( "log: select, drag with scrolling, copy, and follow new lines", "[overlay_atoms][log_selection]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	const auto Add = []( int n )
	{
		for ( ; n > 0; n-- )
		{
			ContentLine l;
			l.ulSeq = s_LogLines.empty() ? 1 : s_LogLines.back().ulSeq + 1;
			l.sText = "line " + std::to_string( l.ulSeq );
			s_LogLines.push_back( l );
		}
		s_ulLogVersion++;
	};
	s_LogLines.clear();
	s_ulLogFirst = 1;
	Add( 12000 );
	static std::string s_sCopied;
	controls::SetClipboardHooks( []{ return s_sCopied; }, []( std::string s ) { s_sCopied = std::move( s ); } );
	shell::s_View = shell::View{ Frame::For( 1920.0f, 1080.0f, 1.0f, 1.0f, 2.5f, SideHost::Always, false ), ImVec2( 48.0f, 27.0f ) };
	shell::SetSelectedArea( "t.log" );
	shell::Select( nullptr );
	Session t( [] { shell::RunKeyboard(); shell::DrawList( *shell::SelectedArea() ); } );
	const auto Mods = [ & ]( bool bCtrl, bool bShift )
	{
		ImGui::GetIO().AddKeyEvent( ImGuiMod_Ctrl, bCtrl );
		ImGui::GetIO().AddKeyEvent( ImGuiMod_Shift, bShift );
		t.Frame();
	};
	LogSelection &sel = shell::s_LogSel;
	t.Frame( 60 );   // the page has come in

	const Frame &f = shell::s_View.f;
	const float x = shell::s_View.X( f.rail + 300.0f ), y1 = shell::s_View.Y( f.top + f.head + f.view ) - 45.0f;
	const float hR = f.bCompact ? 26.0f : 29.0f;

	// It opens at its end, and new lines glide in.
	t.Click( ImVec2( x, y1 ) );
	REQUIRE( sel.sel.size() == 1 );
	REQUIRE( sel.sel[ 0 ] >= 11998 );
	const uint64_t ulLast = sel.sel[ 0 ], ulBelow = 12000 - ulLast;
	t.Click( ImVec2( x, y1 - 10.0f * hR ) );
	REQUIRE( sel.sel == LogSelection::Seqs{ ulLast - 10 } );
	Mods( false, true );
	t.Click( ImVec2( x, y1 - 6.0f * hR ) );
	REQUIRE( ( sel.sel.size() == 5 && sel.sel.front() == ulLast - 10 ) );
	Mods( true, false );
	t.Click( ImVec2( x, y1 - 8.0f * hR ) );
	REQUIRE( ( sel.sel.size() == 4 && !sel.Has( ulLast - 8 ) ) );
	t.Key( ImGuiKey_C );
	REQUIRE( std::count( s_sCopied.begin(), s_sCopied.end(), '\n' ) == 4 );
	REQUIRE( s_sCopied.find( "line " + std::to_string( ulLast - 10 ) + "\n" ) != std::string::npos );

	// New lines come and old ones go: the selection stays on its lines, and these stay where they are.
	Mods( false, false );
	Add( 500 );
	s_LogLines.erase( s_LogLines.begin(), s_LogLines.begin() + 500 );
	s_ulLogFirst = s_LogLines.front().ulSeq;
	t.Frame( 30 );
	REQUIRE( ( sel.sel.size() == 4 && sel.Has( ulLast - 10 ) ) );
	t.Click( ImVec2( x, y1 - 10.0f * hR ) );
	REQUIRE( sel.sel == LogSelection::Seqs{ ulLast - 10 } );

	// Drag up and out of the list: it scrolls while the pointer stands still, and back again.
	t.To( ImVec2( x, y1 - 10.0f * hR ) );
	t.Down();
	t.To( ImVec2( x, 60.0f ) );
	t.Frame( 60 );
	const size_t nUp = sel.sel.size();
	REQUIRE( nUp > 40 );
	REQUIRE( sel.sel.back() == ulLast - 10 );
	t.Frame( 60 );
	REQUIRE( sel.sel.size() > nUp );
	t.To( ImVec2( x, 1079.0f ) );
	t.Frame( 1500 );
	REQUIRE( ( sel.sel.front() == ulLast - 10 && sel.sel.back() == s_LogLines.back().ulSeq ) );
	t.Up();

	// Esc clears, and then it follows again. A wheel up stops that, the very end starts it.
	t.Key( ImGuiKey_Escape );
	REQUIRE_FALSE( sel.Any() );
	const auto Last = [ & ]
	{
		t.Click( ImVec2( x, y1 ) );
		const uint64_t ul = sel.Any() ? sel.sel[ 0 ] : 0;
		t.Key( ImGuiKey_Escape );
		return ul;
	};
	Add( 3000 );
	t.Frame( 40 );
	REQUIRE( Last() + ulBelow == s_LogLines.back().ulSeq );
	ImGui::GetIO().AddMouseWheelEvent( 0.0f, 3.0f );
	t.Frame( 40 );
	const uint64_t ulStay = Last();
	Add( 100 );
	t.Frame( 40 );
	REQUIRE( Last() == ulStay );
	t.Key( ImGuiKey_End );
	Add( 100 );
	t.Frame( 60 );
	REQUIRE( Last() + ulBelow == s_LogLines.back().ulSeq );

	// Ctrl+A and a big copy. In the field both belong to the field.
	Mods( true, false );
	t.Key( ImGuiKey_A );
	REQUIRE( sel.sel.size() == s_LogLines.size() );
	t.Key( ImGuiKey_C );
	REQUIRE( (size_t)std::count( s_sCopied.begin(), s_sCopied.end(), '\n' ) == s_LogLines.size() );
	Mods( false, false );
	t.Key( ImGuiKey_Escape );
	t.Click( ImVec2( x, y1 - 100.0f * hR ) );   // somewhere above the list: nothing
	shell::s_sEditing = shell::WhereId( "t.log.filter", shell::Where::List );
	Mods( true, false );
	t.Key( ImGuiKey_A );
	REQUIRE_FALSE( sel.Any() );
	Mods( false, false );
	shell::s_sEditing.clear();
	ImGui::ClearActiveID();
	t.Frame( 3 );

	// Shift and the keys.
	Mods( false, true );
	t.Key( ImGuiKey_UpArrow );
	REQUIRE( sel.sel.size() == 1 );
	t.Key( ImGuiKey_UpArrow );
	t.Key( ImGuiKey_UpArrow );
	REQUIRE( sel.sel.size() == 3 );
	t.Key( ImGuiKey_DownArrow );
	REQUIRE( sel.sel.size() == 2 );
	t.Key( ImGuiKey_Home );
	REQUIRE( sel.sel.front() == s_LogLines.front().ulSeq );
	Mods( false, false );
	controls::SetClipboardHooks( nullptr, nullptr );
	shell::s_LogSel.Clear();
	shell::Select( nullptr );
}

TEST_CASE( "top bar: the right button on the profile opens the Profiles page's list", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	auto &[ bShown, nNow, nWrites, lines ] = s_list;
	bShown = true;
	nNow = 1;
	nWrites = 0;
	lines.clear();
	for ( int i = 0; i < 40; i++ )
		lines.push_back( { "Profile " + std::to_string( i ), i & 1 ? "[Game]" : "", i & 1 ? "inherits a profile with a very long name, much too long to be read in one line" : "" } );
	const auto viewWas = shell::s_View;
	shell::s_View.f = Frame::For( 1200.0f, 900.0f, 1.0f, 1.0f, 0.0f, SideHost::Always, false );
	shell::s_View.o = ImVec2( 0.0f, 0.0f );
	const std::string sArea = shell::s_sSelectedArea, sRow = shell::s_sSelectedEntry;

	Session t( [ & ]
	{
		shell::DropKeyboard();
		shell::s_bInput = !shell::DropOpen();
		shell::DrawTopBar();
		shell::DrawDrop();
		shell::s_bInput = true;
	} );
	const auto Find = []( const char *psz ) { std::vector<ImRect> out; for ( const kit::Item &i : kit::Items() ) if ( i.sName.ends_with( psz ) && i.bSeen ) out.push_back( i.rc ); return out; };
	const bool bIdsWere = std::exchange( kit::s_bCheckIds, true );   // then it says what stands where
	t.Frame( 2 );
	const std::vector<ImRect> button = Find( "profile" );
	REQUIRE( button.size() == 1 );
	const auto Open = [ & ] { t.To( button[ 0 ].GetCenter() ); t.Down( 1 ); t.Up( 1 ); };
	Open();
	REQUIRE( shell::DropOpen() );
	t.Frame( 60 );
	const std::vector<ImRect> rows = Find( "pick" );
	REQUIRE( rows.size() > 10 );
	REQUIRE( rows.size() < 40 );                                // it scrolls
	REQUIRE( rows[ 0 ].Min.y >= button[ 0 ].Max.y );
	REQUIRE( std::fabs( rows[ 0 ].Max.x - button[ 0 ].Max.x ) < 8.0f );
	REQUIRE( rows.back().GetCenter().y < ImGui::GetIO().DisplaySize.y );

	// The right button again, and one beside it, close it; Esc closes only the list.
	Open();
	REQUIRE_FALSE( shell::DropOpen() );
	Open();
	t.Key( ImGuiKey_Escape );
	REQUIRE_FALSE( shell::DropOpen() );
	REQUIRE( nWrites == 0 );

	// The one that is chosen, then the next but one by keyboard.
	Open();
	t.Key( ImGuiKey_DownArrow );
	t.Key( ImGuiKey_UpArrow );
	t.Key( ImGuiKey_DownArrow );
	t.Key( ImGuiKey_Enter );
	REQUIRE( nWrites == 1 );
	REQUIRE( nNow == 2 );
	Open();
	t.Frame( 60 );
	t.Click( Find( "pick" )[ 5 ].GetCenter() );
	REQUIRE( nWrites == 2 );
	REQUIRE( nNow == 5 );

	// A profile is gone while the list is open: no pick by a wrong number.
	Open();
	REQUIRE( shell::DropOpen() );
	lines.erase( lines.begin() );
	t.Key( ImGuiKey_DownArrow );
	REQUIRE_FALSE( shell::DropOpen() );
	REQUIRE( nWrites == 2 );
	REQUIRE( ( shell::s_sSelectedArea == sArea && shell::s_sSelectedEntry == sRow ) );   // the page stays
	t.Frame( 60 );
	kit::s_bCheckIds = bIdsWere;
	shell::s_View = viewWas;
	bShown = false;
}

TEST_CASE( "kit: what slides moves by less than a pixel, and what stands is drawn as ever", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	struct Drawn { std::vector<ImDrawVert> v, seen; std::vector<ImVec4> clips; };
	const auto Draw = []( const std::function<void()> &fn, bool bFades = false )
	{
		Drawn out;
		Headless::Get().BeginFrame();
		kit::BeginFrame();
		ImDrawList *pDl = kit::Dl();
		const int n = pDl->VtxBuffer.Size;
		fn();
		Headless::Get().EndFrame();
		if ( bFades )
			kit::ApplyFades( ImGui::GetDrawData() );
		out.v.assign( pDl->VtxBuffer.Data + n, pDl->VtxBuffer.Data + pDl->VtxBuffer.Size );
		for ( const ImDrawCmd &c : pDl->CmdBuffer )
			if ( c.ElemCount )
			{
				out.clips.push_back( c.ClipRect );
				for ( unsigned i = 0; i < c.ElemCount; i++ )
					out.seen.push_back( pDl->VtxBuffer[ (int)( c.VtxOffset + pDl->IdxBuffer[ (int)( c.IdxOffset + i ) ] ) ] );
			}
		return out;
	};
	const auto Things = [ & ]
	{
		kit::Box( kit::Dl(), ImVec2( 100.0f, 100.0f ), ImVec2( 200.0f, 120.0f ), IM_COL32_WHITE );
		DrawText( ImRect( 100.0f, 130.0f, 300.0f, 150.0f ), TypeRole::Label, IM_COL32_WHITE, "Text" );
		ImGui::PushClipRect( ImVec2( 100.0f, 200.0f ), ImVec2( 200.0f, 220.0f ), true );
		kit::Box( kit::Dl(), ImVec2( 0.0f, 0.0f ), ImVec2( 400.0f, 400.0f ), IM_COL32_WHITE );
		ImGui::PopClipRect();
	};

	// At rest nothing is different, whether something could slide or not.
	const Drawn a = Draw( Things ), b = Draw( [ & ] { const kit::Slide s( ImVec2( 0.0f, 0.0f ) ); Things(); }, true );
	REQUIRE( a.v.size() == b.v.size() );
	REQUIRE( memcmp( a.v.data(), b.v.data(), a.v.size() * sizeof( ImDrawVert ) ) == 0 );
	REQUIRE( a.clips.size() == b.clips.size() );

	// Moving: the rectangle's edge lies between two pixels and is half there on both sides of it.
	const Drawn c = Draw( [ & ] { const kit::Slide s( ImVec2( 0.0f, 0.25f ) ); kit::Box( kit::Dl(), ImVec2( 100.0f, 100.4f ), ImVec2( 200.0f, 120.0f ), IM_COL32_WHITE ); } );
	float lo = 1e9f, hi = -1e9f;
	for ( const ImDrawVert &v : c.v )
		if ( v.pos.y < 110.0f )
			( v.col >> 24 ? hi : lo ) = v.pos.y;
	REQUIRE( std::fabs( ( lo + hi ) * 0.5f - 100.25f ) < 0.01f );   // 100, its pixel at rest, and what it slid
	REQUIRE( std::fabs( hi - lo - 1.0f ) < 0.01f );

	// Slides add up, and a clip rectangle comes along with a soft edge; what cuts it from outside stays.
	const Drawn d = Draw( [ & ]
	{
		ImGui::PushClipRect( ImVec2( 0.0f, 0.0f ), ImVec2( 400.0f, 210.0f ), true );
		{
			const kit::Slide s( ImVec2( 0.0f, 0.25f ) );
			const kit::Slide t( ImVec2( 0.0f, 0.5f ) );
			Things();
		}
		ImGui::PopClipRect();
	}, true );
	const ImVec4 &clip = d.clips.back();
	REQUIRE( ( clip.y == 200.0f && clip.w == 210.0f ) );
	float flTop = 1e9f, flFull = 1e9f;
	for ( const ImDrawVert &v : d.seen )
		if ( v.pos.y > 190.0f )
		{
			flTop = std::min( flTop, v.pos.y );
			if ( v.col >> 24 == 255 )
				flFull = std::min( flFull, v.pos.y );
		}
	REQUIRE( std::fabs( flTop - 200.25f ) < 0.01f );
	REQUIRE( std::fabs( flFull - 201.25f ) < 0.01f );

	// Scrolling ends where the content stands on whole pixels, without a last hop.
	kit::Scroll s;
	s.flPos = 0.0f;
	Session t( [ & ] { s.Step( 200.0f, 1000.0f, false ); } );
	s.flContent = 1000.0f; s.flView = 200.0f;
	s.To( 90.4f );
	float flLast = 0.0f, flHop = 0.0f;
	for ( int i = 0; i < 200; i++ )
	{
		t.Frame();
		const float fl = s.Pos() - s.Rest().y;
		flHop = flLast > 89.5f ? std::max( flHop, std::fabs( fl - flLast ) ) : 0.0f;
		flLast = fl;
	}
	REQUIRE( flLast == 90.0f );
	REQUIRE( s.Rest().y == 0.0f );
	REQUIRE( flHop < 0.2f );
}

TEST_CASE( "pages: back and forward walk them like a browser's", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	PageAt();
	shell::s_View.f.bTwo = false;
	shell::s_View.f.view = 150.0f;
	const std::vector<RailGroup> groups = shell::s_OpenGroups;
	Session t( [] { shell::RunKeyboard(); shell::DrawList( *shell::SelectedArea() ); } );
	const auto Walk = [ & ]( int n ) { t.Down( n ); t.Up( n ); };
	const auto At = [] { return shell::s_sSelectedArea; };
	for ( int i = 0; i < 60; i++ )   // whatever was open before: the list is full of these
		shell::GoTo( i & 1 ? "t.page" : "t.gate" );

	// Any way to a page is a step; the row and the place on the page come back.
	shell::GoTo( "a.go" );
	t.Frame( 60 );
	const float flAt = shell::s_flListAt;
	REQUIRE( flAt > 10.0f );
	REQUIRE( shell::s_sSelectedEntry == "a.go" );
	shell::GoTo( "a.sw" );   // the same page: no step
	shell::GoTo( "a.go" );
	t.Frame( 60 );
	shell::GoTo( "t.color" );
	t.Frame( 2 );
	shell::GoTo( "t.page" );
	t.Frame( 2 );
	Walk( shell::kMouseBack );
	REQUIRE( At() == "t.color" );
	Walk( shell::kMouseBack );
	REQUIRE( At() == "t.all" );
	REQUIRE( shell::s_sSelectedEntry == "a.go" );
	REQUIRE( std::fabs( shell::s_flListAt - flAt ) < 1.0f );
	Walk( shell::kMouseForward );
	REQUIRE( At() == "t.color" );
	REQUIRE( shell::s_sSelectedEntry.empty() );

	// The keys do the same, and never touch the selected row's value.
	ImGui::GetIO().AddKeyEvent( ImGuiMod_Alt, true );
	t.Key( ImGuiKey_LeftArrow );
	REQUIRE( At() == "t.all" );
	t.Key( ImGuiKey_RightArrow );
	REQUIRE( At() == "t.color" );
	ImGui::GetIO().AddKeyEvent( ImGuiMod_Alt, false );
	t.Frame( 2 );

	// Another page from here: what lay ahead is gone.
	shell::GoTo( "t.gate" );
	t.Frame( 2 );
	Walk( shell::kMouseForward );
	REQUIRE( At() == "t.gate" );
	Walk( shell::kMouseBack );
	REQUIRE( At() == "t.color" );

	// The list ends: as many steps as it keeps, then nothing happens.
	int n = 0;
	while ( shell::WalkPages( -1 ) )
		n++;
	REQUIRE( n > 40 );
	REQUIRE( n < 50 );
	const std::string sFirst = At();
	Walk( shell::kMouseBack );
	REQUIRE( At() == sFirst );

	// A dialog: the buttons do nothing.
	ModalSpec m;
	m.sTitle = "Sure?";
	OpenModal( m );
	Walk( shell::kMouseForward );
	REQUIRE( At() == sFirst );
	CloseModal();

	shell::GoTo( "t.page" );
	shell::s_OpenGroups = groups;
	PageAt();
	t.Frame( 2 );
}

TEST_CASE( "slide: a letter shows nothing of its neighbour in the atlas", "[overlay_atoms]" )
{
	const ScopedScale scale( 1.0f );
	Headless::Get();
	for ( const TypeRole e : { TypeRole::Body, TypeRole::Label, TypeRole::Meta, TypeRole::Key, TypeRole::Control } )
	{
		std::vector<ImVec2> uv[ 2 ];
		ImVec2 texel;
		Session t( [ & ]
		{
			for ( int n = 0; n < 2; n++ )
			{
				ImDrawList *pDl = kit::Dl();
				const int nFrom = pDl->VtxBuffer.Size;
				{
					const kit::Slide slide( ImVec2( 0.0f, n ? 0.25f : 0.0f ) );
					DrawText( ImRect( 100, 100, 900, 130 ), e, IM_COL32_WHITE, "from /game/assets" );
				}
				uv[ n ].clear();
				for ( int i = nFrom; i < pDl->VtxBuffer.Size; i++ )
					uv[ n ].push_back( pDl->VtxBuffer[ i ].uv );
			}
			texel = ImGui::GetIO().Fonts->TexUvScale;
		} );
		t.Frame( 3 );
		REQUIRE( uv[ 0 ].size() == uv[ 1 ].size() );
		REQUIRE( uv[ 0 ].size() > 40 );
		for ( size_t i = 0; i < uv[ 0 ].size(); i++ )
		{
			REQUIRE( std::fabs( uv[ 0 ][ i ].x - uv[ 1 ][ i ].x ) <= 0.51f * texel.x );
			REQUIRE( std::fabs( uv[ 0 ][ i ].y - uv[ 1 ][ i ].y ) <= 0.51f * texel.y );
		}
	}
}

TEST_CASE( "fonts: after a new scale no strip of an old letter stands beside a new one", "[overlay_atoms]" )
{
	Headless::Get();
	ImFontAtlas *pAtlas = ImGui::GetIO().Fonts;
	const auto Dirty = [ & ]( float flSize )
	{
		int n = 0;
		ImFont *pFont = ui::FontOf( TypeRole::Chip );
		for ( ImWchar c = 0x21; c < 0x7f; c++ )
		{
			const ImFontGlyph *g = pFont->GetFontBaked( flSize )->FindGlyph( c );
			const ImTextureData *t = pAtlas->TexData;   // it may have grown
			const int x = (int)std::lround( g->U1 * (float)t->Width ), y0 = (int)std::lround( g->V0 * (float)t->Height ), y1 = (int)std::lround( g->V1 * (float)t->Height );
			for ( int y = y0; y <= y1 && x < t->Width; y++ )
				n += t->Pixels[ ( y * t->Width + x ) * t->BytesPerPixel + t->BytesPerPixel - 1 ] != 0;
		}
		return n;
	};
	for ( const float fl : { 14.0f, 21.0f, 33.0f } )
		Dirty( fl );
	fonts::Load( 1.31f );
	const int nDirty = Dirty( 17.0f );
	fonts::Load( 1.0f );
	REQUIRE( nDirty == 0 );
}
