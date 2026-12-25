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
#include "Overlay/UI/ShellState.h"
#include "Overlay/UI/Tokens.h"

#include <functional>
#include <string>
#include <utility>

// palette::g_LiveTheme used to be defined HERE, because its real definition
// lived in Chrome.cpp -- the legacy overlay's 1600 lines of dock/window/drag
// machinery -- and linking that in so Palette.cpp could read one float would
// have dragged the entire old UI into a test binary. P5 deleted that file and
// moved the storage to Palette.cpp, which this harness already links, so the
// stub is gone and the test now shares the product's own definition.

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
TEST_CASE( "palette: sRGB survives a round trip through OKLCH", "[overlay_atoms]" )
{
	// SPEC §4.4's Colour override edits L, C and H, but the config format it
	// is bound to is a packed sRGB integer -- so every edit converts out and
	// back. If ImU32ToOklch() and OklchToImU32() ever stop being inverses, a
	// colour would drift a little further every time the control was touched,
	// which is the kind of bug that only surfaces weeks later as "my colour
	// keeps changing on its own".
	//
	// The tolerance is 8-bit quantisation, not an approximation allowance:
	// one step per channel is the finest the packed format can express.
	const ImU32 kCases[] = {
		IM_COL32( 0x36, 0xBD, 0xDD, 255 ),   // the accent family at hue 218
		IM_COL32( 0x6E, 0xD2, 0x74, 255 ),   // SPEC §4.4's own worked example
		IM_COL32( 0xFF, 0x00, 0x00, 255 ),
		IM_COL32( 0x80, 0x80, 0x80, 255 ),
		IM_COL32( 0x12, 0x34, 0x56, 255 ),
	};

	for ( ImU32 col : kCases )
	{
		float flL = 0.0f, flC = 0.0f, flH = 0.0f;
		gamescope::palette::ImU32ToOklch( col, &flL, &flC, &flH );
		const ImU32 back = gamescope::palette::OklchToImU32( flL, flC, flH );

		INFO( "L " << flL << " C " << flC << " H " << flH );
		for ( int nShift : { IM_COL32_R_SHIFT, IM_COL32_G_SHIFT, IM_COL32_B_SHIFT } )
		{
			const int a = (int)( ( col  >> nShift ) & 0xFF );
			const int b = (int)( ( back >> nShift ) & 0xFF );
			REQUIRE( ( a - b <= 1 && b - a <= 1 ) );
		}
	}
}

TEST_CASE( "palette: a neutral grey has no meaningful chroma", "[overlay_atoms]" )
{
	// Guards the inverse's hue branch: atan2 of two near-zero components is
	// numerically unstable, and a grey that came back with a large chroma
	// would make the Colour composite's C rail jump the moment someone
	// picked a neutral.
	float flL = 0.0f, flC = 0.0f, flH = 0.0f;
	gamescope::palette::ImU32ToOklch( IM_COL32( 0x80, 0x80, 0x80, 255 ), &flL, &flC, &flH );

	REQUIRE( flC < 0.01f );
	REQUIRE( flL > 0.4f );
	REQUIRE( flL < 0.7f );
}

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

	// Replicates DrawDropdownPopup()'s own file-local minimum content width
	// -- the same "replicate the internal geometry to compute a click
	// target" approach ModalPrimaryButtonRect() above already uses for
	// DrawModal()'s footer.
	float InheritPopupMinWidth()
	{
		float flW = ui::Px( 180.0f );
		for ( const ui::Option &o : kInheritOptions )
			flW = std::max( flW, ui::MeasureText( ui::TypeRole::Value, o.pszLabel ).x + ui::Px( ui::tok::kXL ) * 2.0f );
		return flW;
	}
}

// =========================================================================
//  Export / Import dialog parts (2026-11): wide modal, backdrop, disabled
//  primary, panes, three-state checkbox, multi-line text, clipboard, and the
//  second list strip.
// =========================================================================

#include <functional>

namespace
{
	// A click is move, press, release.
	void ClickAt( Headless &h, const ImVec2 &v, const std::function<void()> &fnDraw )
	{
		h.MoveMouse( v );
		h.BeginFrame(); fnDraw(); h.EndFrame();
		h.MouseButton( true );
		h.BeginFrame(); fnDraw(); h.EndFrame();
		h.MouseButton( false );
		h.BeginFrame(); fnDraw(); h.EndFrame();
	}

	std::string g_sFakeClipboard;
	std::string FakeClipRead() { return g_sFakeClipboard; }
	void FakeClipWrite( std::string s ) { g_sFakeClipboard = std::move( s ); }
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
	int   s_nChoice = 0;
}
void gamescope::ui::shell::RegisterAll( Registry &reg )
{
	Area &a = reg.Add( "t.page", "Page", Section::Display );
	a.Switch( "t.sw", "Switch", Bind( &s_bSwitch ) ).Default( false ).Help( "h" );
	a.Slider( "t.sl", "Slider", Bind( &s_flSlider ) ).Range( 0.0f, 100.0f ).Step( 1.0f ).Default( 0.0f ).Unit( "%" ).Help( "h" ).SeenInGame();
	static const Option kOpts[] = { { 0, "One" }, { 1, "Two" }, { 2, "Three" } };
	a.Choice( "t.ch", "Choice", Bind( &s_nChoice ), kOpts, 3 ).Default( 0 ).Help( "h" );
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
	REQUIRE( shell::ValueText( sw ) == "On" );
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
