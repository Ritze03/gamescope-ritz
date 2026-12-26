// M8 part 1 (issue #13) -- see Fonts.h for the API this implements and the
// per-Style rationale. This file owns the actual atlas build: five Geist
// weights (OFL-licensed, see Overlay/fonts/LICENSE-OFL.txt), embedded as C
// byte arrays at build time (Overlay/fonts/embed_font.py, wired in
// src/meson.build) rather than loaded from a filesystem path -- gamescope
// installs its scripts/looks assets to a share/ prefix at runtime
// (default_extras_install.sh), but a font that must always
// be present for basic UI legibility is worth compiling in rather than
// depending on an install-time copy step succeeding.
//
// System-font check (per the task brief): `fc-list | grep -i geist` on the
// machine this milestone was built on found no Geist install, so this
// bundles the fonts rather than trying to locate a system copy -- and even
// if this *build* machine had one, a user's machine might not, so runtime
// fontconfig discovery would still need this exact bundle-and-fall-back
// path to exist anyway. Skipping runtime system-font detection (which would
// mean linking/using fontconfig here) and just always using the bundled
// data is the simpler thing that's correct either way.
//
// Issue #53: swapped the bundled typeface from IBM Plex to Geist
// (https://github.com/vercel/geist-font, SIL OFL 1.1, same license family
// as Plex -- see Overlay/fonts/LICENSE-OFL.txt, which is now Geist's own
// OFL.txt copied verbatim). Geist ships static TTF instances for every
// weight this file needs (Regular/Medium Sans, Regular/Medium/SemiBold
// Mono) alongside its variable-font files, so no variable-to-static export
// step was needed -- ImGui's atlas builder (stb_truetype-based
// AddFontFromMemoryTTF()) takes a plain static TTF exactly like the IBM
// Plex files it replaces; nothing about the atlas/bake/rebuild machinery
// below changed, only which five files get embedded. Role-to-family
// mapping (which Style uses Sans vs Mono) is unchanged from the IBM Plex
// version: Sans for prose (Section/Label), Mono for every
// numeric/tabular/technical-looking readout and chrome label (Title,
// Value, Meta, Hero, Segment*, ScaleMark, DockHotkey) -- Geist offers the
// same Regular/Medium/SemiBold weight names IBM Plex did, so this is a
// like-for-like family swap at unchanged weights, not a redesign of which
// role gets which family. Baseline pixel sizes needed re-tuning against
// Geist's own metrics, since Geist is not visually the same size/weight as
// Plex was at identical pixel values -- see kSpecs below and
// superdoc/planning/ui-mockup-precise-spec.md's Typography table for the
// specific deltas and why.
//
// Issue #38: Load() is no longer idempotent-per-context-only -- it now takes
// an effective-scale parameter and can be called again later to re-bake a
// context's atlas at a new scale (RebuildAll() below does exactly that, from
// every context that has ever called it). This replaces the milestone-8
// "no runtime UI-scale/rebuild support" limitation the comment used to note
// here.
//
// Empirical correction to #38's own premise (the task brief explicitly asked
// for this to be checked at runtime, not assumed from the header): this
// ImGui version's font system is NOT the older "one fixed-size bake,
// FontGlobalScale just stretches the bitmap" model #38 was written against.
// It lazily bakes a fresh, fully crisp ImFontBaked per *exact* pixel size on
// first use of that size (ImFont::GetFontBaked()/ImFontAtlasBakedGetOrAdd(),
// imgui_draw.cpp) -- and both ImGuiIO::FontGlobalScale/style.FontScaleMain
// (imgui.cpp's UpdateCurrentFontSize(), which folds them into g.FontSize
// before g.Font->GetFontBaked(g.FontSize)) and every explicit-size draw call
// this codebase already makes (Notifications.cpp/Widgets.cpp's
// AddText(font, size, ...)/CalcTextSizeA(size, ...)) already go through that
// exact same size-keyed path. Confirmed by measurement, not just reading:
// FpsDisplay's own font_size slider already renders the HUD number crisp at
// several times its atlas AddFont() size with zero code here involved.
// So this rebuild is not fixing observed soft/blurry text -- there wasn't
// any to find. What it does do, and why it's still worth having: it keeps
// every Style's ImFont::LegacySize (the *default* size ImGui::PushFont()
// falls back to with no explicit size -- imgui.cpp's PushFont(), "font->
// LegacySize > 0.0f ? font->LegacySize : ...") matching the real effective
// scale, which is what ordinary ImGui::Text()/Checkbox()/etc. calls actually
// render at; without it those would stay pinned to the compiled-in baseline
// size regardless of display_scale. Given that's genuinely useful and #38
// asks for it explicitly (and un-widening the #24 clamp is a separate
// issue), this still implements a real, working rebuild -- just with an
// honest account of what problem it does and doesn't solve here.
//
// No manual texture create/destroy call to pair this with: this ImGui
// version's Vulkan backend (subprojects/imgui/backends/imgui_impl_vulkan.cpp)
// removed ImGui_ImplVulkan_CreateFontsTexture()/DestroyFontsTexture() in
// favour of ImGuiBackendFlags_RendererHasTextures -- each ImTextureData in
// ImDrawData::Textures carries its own Create/Update/Destroy status, and
// ImGui_ImplVulkan_RenderDrawData() walks that list and does the upload/
// teardown itself, deferring actual destruction until the backend's own
// ImageCount-frame-old check confirms nothing in flight still samples it
// (see that file's ImGui_ImplVulkan_UpdateTexture()/DestroyTexture()).
//
// But this doesn't mean "just call Clear() and re-add fonts" is safe, and
// that DID need an actual run to find, not just the header: ImFontAtlas::
// Clear() also calls the now-"[OBSOLETE]" ClearTexData(), which frees every
// existing ImTextureData's CPU pixel buffer outright -- fine for a context's
// very first build (nothing exists yet), but on a real rebuild of an
// already-rendered atlas it frees Pixels out from under a texture object
// that's still sitting in atlas->TexList with Status still ImTextureStatus_OK
// (nothing has told the backend to actually retire it), so the very next
// glyph the dynamic packer tries to rasterize into that texture calls
// ImTextureData::GetPixelsAt() on a NULL buffer and asserts/crashes -- this
// reliably reproduced the first time a rebuild was actually exercised
// against a warm context. See Load()'s own comment for the fix (ClearFonts()
// instead of Clear()) and why it's the actually-supported live-rebuild path.

#include "Fonts.h"

#include "imgui.h"
#include "imgui_internal.h" // GetRoundedFontSize() -- see Prepare() below

#include "Geist-Regular.h"
#include "Geist-Medium.h"
#include "Geist-SemiBold-Name.h"
#include "Geist-Regular-Digits.h"
#include "Geist-Medium-Digits.h"
#include "GeistMono-Regular.h"
#include "GeistMono-Medium.h"
#include "GeistMono-SemiBold.h"

#include <atomic>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>

namespace gamescope::fonts
{
	namespace
	{
		constexpr int kStyleCount = 11; // keep in sync with Style's enumerator count

		int IndexForStyle( Style style )
		{
			return (int)style;
		}

		struct FontFace
		{
			const unsigned char *pData;
			unsigned int uSize;
		};

		// One TTF per weight actually used (see Fonts.h's per-Style comment
		// for which role uses which). Several weights are baked more than
		// once at different pixel sizes (e.g. Mono SemiBold for both Title
		// and Hero, Mono Medium for Value/SegmentLabel) -- ImGui bakes a
		// separate ImFont per AddFont call regardless of shared source data,
		// so this is "5 files, 10 baked fonts": still just the spec's own
		// §2 "bake only the combinations actually used" set, not a general
		// arbitrary-size atlas.
		const FontFace kSansRegular   = { g_Font_Geist_Regular_Data,       g_Font_Geist_Regular_Size };
		const FontFace kSansMedium    = { g_Font_Geist_Medium_Data,        g_Font_Geist_Medium_Size };
		const FontFace kMonoRegular   = { g_Font_GeistMono_Regular_Data,   g_Font_GeistMono_Regular_Size };
		const FontFace kMonoMedium    = { g_Font_GeistMono_Medium_Data,    g_Font_GeistMono_Medium_Size };
		const FontFace kMonoSemiBold  = { g_Font_GeistMono_SemiBold_Data,  g_Font_GeistMono_SemiBold_Size };

		// Cut down to the letters of the program's name: nothing else is set in it.
		const FontFace kSansName      = { g_Font_Geist_SemiBold_Name_Data, g_Font_Geist_SemiBold_Name_Size };

		struct StyleSpec
		{
			Style style;
			const FontFace *pFace;
			float flSizePixels;
			const char *pszDebugName;
		};

		// superdoc/planning/ui-mockup-precise-spec.md §2's Typography table,
		// one row each -- see Fonts.h's Style comment for the same mapping.
		// Issue #23: every role except DockHotkey (dock-owned, explicitly
		// excluded -- "except the dock") raised ~20-25% above the spec's own
		// measured values, at the user's explicit request to depart from the
		// mockup baseline -- see superdoc/planning/ui-mockup-precise-spec.md's
		// §2 Typography table for a note pointing back here so a future pass
		// doesn't "fix" these back down to match the mockup pixels.
		const StyleSpec kSpecs[kStyleCount] = {
			{ Style::Title,         &kMonoSemiBold, 13.5f, "Geist Mono SemiBold 13.5px (Title)" },
			{ Style::Section,       &kSansMedium,   16.0f, "Geist Sans Medium 16px (Group name)" },
			{ Style::Label,         &kSansRegular,  14.0f, "Geist Sans Regular 14px (Param label)" },
			{ Style::Value,         &kMonoMedium,   16.0f, "Geist Mono Medium 16px (Value)" },
			{ Style::Meta,          &kMonoRegular,  13.0f, "Geist Mono Regular 13px (Meta)" },
			{ Style::Hero,          &kMonoSemiBold, 22.0f, "Geist Mono SemiBold 22px (Hero)" },
			{ Style::SegmentLabel,  &kMonoMedium,   14.0f, "Geist Mono Medium 14px (Segment inactive)" },
			{ Style::SegmentActive, &kMonoSemiBold, 14.0f, "Geist Mono SemiBold 14px (Segment active)" },
			{ Style::ScaleMark,     &kMonoRegular,  11.5f, "Geist Mono Regular 11.5px (Scale mark)" },
			{ Style::DockHotkey,    &kMonoMedium,    8.0f, "Geist Mono Medium 8px (Dock hotkey)" }, // dock-owned, unchanged
			{ Style::Name,          &kSansName,     19.0f * 1.3f, "Geist Sans SemiBold (Name)" },
		};

		struct FontSet
		{
			ImFont *fonts[kStyleCount] = {};
			// 0.0f is the sentinel for "never built" -- flScale is always a
			// real positive display_scale value (never 0) once Load() has
			// actually run for this context, so this can never collide with
			// a legitimate already-built scale.
			float flBuiltScale = 0.0f;

			// Issue #87: true only while the ONLY Load() this context has
			// ever run was SettingsOverlay.cpp's pre-Vulkan-init bootstrap
			// bake (Load(1.0f, /*bBootstrap=*/true)). Kept distinct from
			// flBuiltScale so the "already built at this exact scale" guard
			// below can't false-positive against that provisional bake: a
			// persisted display_scale of exactly 1.0 -- the bootstrap
			// bake's own value -- must still force one real rebuild once
			// the config has loaded, the same as every other scale already
			// did by simply differing from 1.0. Cleared by the first Load()
			// that runs with bBootstrap == false, i.e. the first real
			// rebuild; stays false for the rest of the process after that,
			// so this never re-suppresses a genuinely-redundant later
			// rebuild request (e.g. a runtime no-op scale change).
			bool bBootstrapOnly = false;

			// Issue #51: deferred-rebuild request for THIS context -- see
			// RebuildAll()/ApplyPendingRebuild() below for why this exists
			// and who is expected to consume it.
			bool bRebuildPending = false;
			float flPendingScale = 0.0f;
		};

		// Keyed by ImGuiContext*, not process-global: SettingsOverlay.cpp,
		// FpsDisplay.cpp and Notifications.cpp each own a separate ImGui
		// context (see FpsDisplay.h's file comment), and ImFont* pointers
		// are only valid against the ImFontAtlas of the context they were
		// baked into -- mixing them across contexts would sample the wrong
		// atlas texture. There are only ever up to three live contexts in
		// this process, so a small map is simple and cheap; this is not
		// meant to scale past that. Also doubles as RebuildAll()'s "every
		// context that has ever built an atlas" set -- see that function.
		std::unordered_map<ImGuiContext *, FontSet> g_FontSets;
	}

	// Quarters, so that a size that glides (a name that shrinks) does not bake every frame anew.
	float RasterSize( float flSizePx )
	{
		return ImClamp( std::round( flSizePx * 4.0f ) * 0.25f, 1.0f, IMGUI_FONT_SIZE_MAX );
	}

	void Prepare( ImFont *pFont, float flSizePx )
	{
		pFont->CurrentRasterizerDensity = flSizePx / ImGui::GetRoundedFontSize( flSizePx );
	}

	void Load( float flScale, bool bBootstrap )
	{
		ImGuiContext *pContext = ImGui::GetCurrentContext();
		if ( pContext == nullptr )
			return; // nothing to build into -- caller's EnsureImguiInit() didn't create a context

		ImGuiIO &io = ImGui::GetIO();

		// Issue #48: the atlas bake below (flSizePixels * flScale per Style)
		// is the *sole* scaling mechanism for this context's fonts. Two
		// other call sites (Chrome.cpp's EnsureLiveThemeLoaded(),
		// PanelConfig.cpp's PushLiveTheme()) also assign
		// ImGuiIO::FontGlobalScale = display_scale on this same context --
		// a second, pre-#38 scaling mechanism that, left alone, stacks on
		// top of this one: ImGui folds FontGlobalScale into the resolved
		// font size on every pushed-font draw (imgui.cpp's
		// UpdateCurrentFontSize(), which reads g.Font->LegacySize --
		// itself already flSizePixels * flScale from this bake -- then
		// multiplies by FontGlobalScale/FontScaleMain before
		// GetFontBaked()), so ImGui::Text()/TextDisabled() render at
		// roughly scale^2 while explicit-size AddText() calls (the title
		// bar; Notifications.cpp/Widgets.cpp scale their own literal pixel
		// size by DisplayScale() directly and never touch FontGlobalScale)
		// stay correct at scale^1 -- confirmed by pixel measurement: the
		// two paths visibly disagreed before this fix.
		//
		// The atlas bake is kept as the one true mechanism, not
		// FontGlobalScale: #38 rebuilds the atlas at the effective scale
		// specifically so glyphs are crisp at that size rather than
		// resampled from a fixed-size bake (see this file's top-of-file
		// comment); leaving FontGlobalScale live instead would silently
		// re-introduce that resampled softness at 2.0x and effectively
		// revert #38. Rather than edit those two other call sites directly
		// -- Chrome.cpp is another worker's active file for #49;
		// PanelConfig.cpp's write exists only to give the numeric value
		// itself a live per-tick preview while a drag is in progress, ahead
		// of the debounced-to-release RebuildAll() call that actually
		// re-bakes the atlas (see DrawDisplayScaleSlider()'s own comment)
		// -- Load() (the one place that actually knows the atlas's true
		// baked-in scale) unconditionally neutralizes FontGlobalScale back
		// to a no-op every time it runs, so the atlas bake is the only
		// mechanism left in effect once a context is at rest (its steady
		// state after a Load()/RebuildAll() call -- what every measurement
		// in #48's verification, and every other reader of a font's
		// resolved size, actually observes). At flScale == 1.0 this is a
		// true no-op both ways (1.0 * 1.0), so 1.0x rendering is unchanged.
		io.FontGlobalScale = 1.0f;

		// A letter picture that is full is replaced by a larger one, and the backend waits for the game's
		// frame then. The first one is made at launch, so it has room at once: the menu (the only one with
		// a bootstrap) uses many sizes. 4 and 1 MB.
		io.Fonts->TexMinWidth = io.Fonts->TexMinHeight = std::max( io.Fonts->TexMinHeight, bBootstrap ? 1024 : 512 );

		FontSet &set = g_FontSets[pContext];

		// Issue #87: the scale-equality guard below must not fire against
		// a still-provisional bootstrap bake -- see bBootstrapOnly's own
		// comment on FontSet. bBootstrap itself is never blocked by the
		// guard (SettingsOverlay.cpp's bootstrap call always runs first,
		// while flBuiltScale is still its 0.0f "never built" sentinel, so
		// this only ever widens which LATER call is allowed through).
		if ( set.flBuiltScale == flScale && !( set.bBootstrapOnly && !bBootstrap ) )
			return; // already built at this exact scale -- nothing to do (see RebuildAll())

		// Issue #38: safe to call this more than once per context now --
		// ClearFonts() releases the atlas's previously-built font/glyph
		// bookkeeping before every fresh AddFontFromMemoryTTF() pass below,
		// including the very first call for a context (ClearFonts() on an
		// already-empty atlas is a harmless no-op, so this doesn't need an
		// "is this the first build" branch).
		//
		// Deliberately ClearFonts(), NOT the full Clear(): this needed an
		// actual runtime check, not just reading the header (per the task
		// brief) -- Clear() additionally calls the now-"[OBSOLETE]"
		// ClearTexData(), which frees every existing ImTextureData's CPU
		// pixel buffer immediately (DestroyPixels()) without changing its
		// Status away from ImTextureStatus_OK. On a context that has
		// already rendered at least one frame (i.e. every real rebuild --
		// the very first Load() for a context never hits this), that
		// leaves atlas->TexData pointing at a texture whose Pixels is NULL
		// but whose Status still claims it's live and packable; the very
		// next glyph the dynamic atlas tries to rasterize into it calls
		// ImTextureData::GetPixelsAt(), which asserts Pixels != NULL and
		// crashes (confirmed empirically -- calling Clear() here reliably
		// reproduced exactly that crash the first time this was actually
		// exercised against a warm context, e.g. via the General tab's
		// Display-scale slider). ClearFonts() alone -- imgui.h's own
		// comment: "Clear input+output font data/glyphs. New fonts and
		// textures will be recreated afterwards." -- never touches
		// TexList/Pixels at all: the freed Style slots just become
		// reclaimable space the dynamic packer reuses (or grows into a
		// new ImTextureData for) as AddFontFromMemoryTTF()'s new fonts get
		// their glyphs baked on demand, with every existing ImTextureData
		// staying exactly as valid as it already was. This is the
		// supported live-rebuild path for this backend generation, not
		// Clear()'s.
		io.Fonts->ClearFonts();
		// The new letters are packed over the old ones from the first corner on, one empty texel
		// apart -- which is empty only if somebody empties it. Left alone, a strip of an old letter
		// stands beside a new one after every change of the scale or of the window's size.
		if ( ImTextureData *pTex = io.Fonts->TexData; pTex && pTex->Pixels )
		{
			std::memset( pTex->Pixels, 0, (size_t)pTex->GetSizeInBytes() );
			ImFontAtlasTextureBlockQueueUpload( io.Fonts, pTex, 0, 0, pTex->Width, pTex->Height );
		}

		ImFontConfig cfg;
		cfg.FontDataOwnedByAtlas = false; // the byte arrays are static const, compiled-in data -- never ask ImGui to free() them
		// Issue: overlay text rendered doubled -- every glyph carrying a
		// ghost of itself about a pixel to the side. The cause is here, not
		// anywhere in the compositor.
		//
		// ImFont::RenderText() already snaps the text ORIGIN to whole pixels
		// (imgui_draw.cpp, "Align to be pixel perfect"), so the first glyph
		// of every string lands exactly on the pixel grid. The per-glyph
		// ADVANCE is a different matter: ImGui only rounds it when the
		// source font asks, and ImFontConfig::PixelSnapH defaults to FALSE
		// (imgui_draw.cpp's ImFontAtlasBakedAddFontGlyph: `if
		// (src->PixelSnapH) advance_x = IM_ROUND(advance_x);`). Left false,
		// advances stay fractional, so x accumulates a fraction of a pixel
		// per character and every glyph AFTER the first is placed off the
		// grid. The atlas is sampled bilinearly, so an off-grid glyph is
		// resampled: a 1px stem lands half in one column and half in the
		// next, which is read as a bright stroke with a mid-grey ghost
		// beside it -- and it worsens along a string, exactly as reported.
		//
		// Why it survived so many rounds of investigation: nothing about it
		// is in the composite. Measured (nested-sway Wayland backend, 1:1,
		// 1920x1080), the settings-overlay layer reaches the composite ONCE
		// at scale 1.0/offset 0.0, BlitPushData_t feeds the shader
		// offsetPixelCenter() so sampling hits exact texel centres, and the
		// UI's own 1px rules come out as single columns end to end -- both
		// in the composited buffer and in what the host actually presents.
		// Rects were always crisp because ImGui draws them from the atlas's
		// white pixel, where filtering cannot matter; only glyphs sample
		// real texels, so only glyphs showed it. That is also why the
		// scaler filter, RCAS sharpness and the backdrop blur made no
		// difference to it.
		//
		// Snapping the advance is the fix for the cause rather than for the
		// look: it puts glyph quads back on the pixel grid the atlas was
		// rasterised for, which is what PixelSnapH exists to do. Measuring
		// and drawing stay consistent because CalcTextSizeA() reads the same
		// baked advances the draw uses (see Controls.cpp's DrawText()), so
		// the ellipsis/alignment arithmetic is unaffected.
		cfg.PixelSnapH = true;
		//
		// That is for what AddText() draws: the HUD's faces. The menu's own faces (kit::Text())
		// keep their fractions, else every line comes out 2 to 4 % too wide. Their glyphs are
		// rasterised four times as wide with a one-pixel box, so a glyph between two pixels gets
		// its true coverage and no ghost.
		const ImWchar *pGlyphRanges = io.Fonts->GetGlyphRangesDefault(); // Basic Latin + Latin-1 Supplement -- this UI is English-only, no reason to bake the rest of Unicode

		bool bOk = true;
		ImFont *builtFonts[kStyleCount] = {};

		for ( int i = 0; i < kStyleCount && bOk; i++ )
		{
			const StyleSpec &spec = kSpecs[i];
			ImFontConfig fontCfg = cfg;
#if defined( _MSC_VER )
			strncpy_s( fontCfg.Name, spec.pszDebugName, sizeof( fontCfg.Name ) - 1 );
#else
			std::strncpy( fontCfg.Name, spec.pszDebugName, sizeof( fontCfg.Name ) - 1 );
			fontCfg.Name[ sizeof( fontCfg.Name ) - 1 ] = '\0';
#endif
			switch ( spec.style )
			{
				case Style::Section: case Style::Label: case Style::Meta: case Style::SegmentLabel: case Style::Name:
					fontCfg.PixelSnapH = false;
					fontCfg.OversampleH = flScale >= 1.75f ? 2 : 4;
					break;
				default: break;
			}

			ImFont *pFont = io.Fonts->AddFontFromMemoryTTF(
				(void *)spec.pFace->pData, (int)spec.pFace->uSize,
				spec.flSizePixels * flScale, &fontCfg, pGlyphRanges );

			if ( pFont && ( spec.style == Style::Label || spec.style == Style::Section ) )
			{
				const bool bMedium = spec.style == Style::Section;
				fontCfg.MergeMode = true;
				io.Fonts->AddFontFromMemoryTTF( (void *)( bMedium ? g_Font_Geist_Medium_Digits_Data : g_Font_Geist_Regular_Digits_Data ),
					(int)( bMedium ? g_Font_Geist_Medium_Digits_Size : g_Font_Geist_Regular_Digits_Size ), spec.flSizePixels * flScale, &fontCfg );
			}

			if ( pFont == nullptr )
				bOk = false;
			else
				builtFonts[ IndexForStyle( spec.style ) ] = pFont;
		}

		if ( !bOk )
		{
			// Fallback (required by the task brief, not optional): wipe
			// whatever partial atlas state the failed attempt above left
			// behind and fall back cleanly to ImGui's own built-in default
			// font for every role, rather than rendering with a half-built
			// atlas or leaving any Style unresolved/null. ClearFonts(), not
			// Clear() -- same live-atlas reasoning as above; this fallback
			// path is just as reachable on a rebuild (a bad flScale is not
			// exclusive to first boot) as the main path is.
			io.Fonts->ClearFonts();
			ImFont *pDefault = io.Fonts->AddFontDefault();
			io.FontDefault = pDefault;
			for ( int i = 0; i < kStyleCount; i++ )
				set.fonts[i] = pDefault;
			set.flBuiltScale = flScale;
			set.bBootstrapOnly = bBootstrap; // issue #87 -- see FontSet's own comment
			return;
		}

		for ( int i = 0; i < kStyleCount; i++ )
			set.fonts[i] = builtFonts[i];
		set.flBuiltScale = flScale;
		set.bBootstrapOnly = bBootstrap; // issue #87 -- see FontSet's own comment

		// Style::Label (Geist Sans Regular, body text) becomes the atlas's
		// default -- every pre-existing ImGui::Text/Checkbox/SliderFloat/
		// etc. call that never explicitly pushes a Style picks this up for
		// free, matching the design guide's "Geist Sans for prose".
		io.FontDefault = set.fonts[ IndexForStyle( Style::Label ) ];
	}

	void RebuildAll( float flScale )
	{
		ImGuiContext *pPrevContext = ImGui::GetCurrentContext();

		// Issue #51: every real call site (Chrome.cpp's EnsureLiveThemeLoaded()
		// catch-up, PanelConfig.cpp's DrawDisplayScaleSlider() on slider
		// release) runs from *inside* pPrevContext's own active ImGui frame
		// -- i.e. after that context's ImGui::NewFrame() and before its
		// Render(), mid-way through a widget-drawing pass. Rebuilding
		// pPrevContext's atlas synchronously right here -- Load()'s
		// ClearFonts() deletes every ImFont/ImFontBaked/glyph-rect this
		// context has, including the ones already used by whatever this
		// same frame already drew before reaching this call (the dock/
		// title bar, earlier General-tab rows, ...) -- invalidates glyph
		// state those already-recorded draw commands still reference. This
		// is the classic ImGui dynamic-atlas rebuild trap: it reliably
		// reproduced as corrupted/"awful" text for whatever had already
		// drawn this frame, confirmed by reading imgui_draw.cpp's own
		// packer (ImFontAtlasPackAddRect can call
		// ImFontAtlasTextureMakeSpace(), whose own comment warns "may
		// recreate a new texture and therefore change atlas->TexData" --
		// exactly the kind of mid-frame texture-identity change that would
		// strand earlier-this-frame draw commands pointing at a texture
		// object that's about to stop being the one actually bound) --
		// see this file's top-of-file comment for the write-up.
		//
		// Every *other* context in g_FontSets is safe to rebuild
		// immediately, right here: RebuildAll() is only ever reached from
		// code that runs inside pPrevContext's own frame, and nothing
		// re-enters another context's NewFrame()/Render() bracket from
		// within that call stack (SettingsOverlay.cpp, FpsDisplay.cpp and
		// Notifications.cpp each drive their own frame independently, one
		// at a time) -- so any other context sitting in this map is
		// between its own frames right now, with nothing outstanding that
		// could reference glyph state Load() is about to invalidate.
		//
		// So: defer pPrevContext's own rebuild to the start of its NEXT
		// frame (ApplyPendingRebuild(), called once per frame before any
		// widget draws -- see SettingsOverlay.cpp's call site), and apply
		// every other context's rebuild immediately, same as before.
		for ( auto &kv : g_FontSets )
		{
			if ( kv.first == pPrevContext )
				continue; // handled below, uniformly with "never built an atlas yet" below

			ImGui::SetCurrentContext( kv.first );
			Load( flScale );
		}

		// pPrevContext itself may not be in g_FontSets yet (Chrome.cpp's
		// startup catch-up can run before this context's very first Load()
		// ever populated an entry) -- g_FontSets[pPrevContext] here
		// default-constructs one (flBuiltScale == 0.0f, "never built"),
		// which ApplyPendingRebuild() below then fills in on this
		// context's next frame, same as every other path into this map.
		if ( pPrevContext != nullptr )
		{
			FontSet &set = g_FontSets[ pPrevContext ];
			set.bRebuildPending = true;
			set.flPendingScale = flScale;
		}

		ImGui::SetCurrentContext( pPrevContext );
	}

	// See Fonts.h. A single float is enough state: rebuilds are idempotent
	// and only the LATEST requested scale matters, so a second request
	// arriving before the first is pumped correctly supersedes it.
	static std::atomic<float> g_flRequestedScale{ 0.0f };

	void RequestRebuild( float flScale )
	{
		if ( flScale > 0.0f )
			g_flRequestedScale.store( flScale, std::memory_order_relaxed );
	}

	void PumpRequestedRebuild()
	{
		const float flScale = g_flRequestedScale.exchange( 0.0f, std::memory_order_relaxed );
		if ( flScale > 0.0f )
			RebuildAll( flScale );
	}

	void ApplyPendingRebuild()
	{
		ImGuiContext *pContext = ImGui::GetCurrentContext();
		if ( pContext == nullptr )
			return;

		auto it = g_FontSets.find( pContext );
		if ( it == g_FontSets.end() || !it->second.bRebuildPending )
			return; // nothing pending for this context -- the common case, every frame but the one right after a rebuild request

		// Clear the flag before calling Load(), not after: Load() itself
		// only touches g_FontSets[pContext].flBuiltScale/fonts, so this
		// ordering doesn't matter for correctness here, but it keeps the
		// "pending" flag's lifetime obviously scoped to exactly one
		// ApplyPendingRebuild() call rather than however long Load() takes.
		it->second.bRebuildPending = false;
		Load( it->second.flPendingScale );
	}

	ImFont *Get( Style style )
	{
		ImGuiContext *pContext = ImGui::GetCurrentContext();
		if ( pContext != nullptr )
		{
			auto it = g_FontSets.find( pContext );
			if ( it != g_FontSets.end() )
			{
				ImFont *pFont = it->second.fonts[ IndexForStyle( style ) ];
				if ( pFont != nullptr )
					return pFont;
			}
		}

		// Defensive only (see Fonts.h): every real call site's context has
		// Load() called on it before any drawing happens, so this path is
		// not expected to be hit in practice.
		return ImGui::GetIO().FontDefault;
	}

	float BuiltScale()
	{
		ImGuiContext *pContext = ImGui::GetCurrentContext();
		if ( pContext == nullptr )
			return 1.0f;

		auto it = g_FontSets.find( pContext );
		if ( it == g_FontSets.end() || it->second.flBuiltScale <= 0.0f )
			return 1.0f; // never built yet (FontSet's own "never built" sentinel) -- nothing baked in to divide out

		return it->second.flBuiltScale;
	}

	// ---- the baked range, as something callable (D18) --------------------
	// Deliberately hand-rolled rather than routed through ImGui's own UTF-8
	// decoder: this must be callable with no ImGui context at all -- from a
	// unit test, and from the console thread, which is the one place
	// Fonts.cpp already had to learn not to touch the atlas (see
	// RequestRebuild).
	uint32_t FirstUnbakedCodepoint( const char *pszUtf8 )
	{
		if ( pszUtf8 == nullptr )
			return 0;

		for ( const unsigned char *p = (const unsigned char *)pszUtf8; *p; )
		{
			uint32_t cp   = 0;
			int      nLen = 0;

			if ( *p < 0x80 )                   { cp = *p;          nLen = 1; }
			else if ( ( *p & 0xE0 ) == 0xC0 )  { cp = *p & 0x1Fu;  nLen = 2; }
			else if ( ( *p & 0xF0 ) == 0xE0 )  { cp = *p & 0x0Fu;  nLen = 3; }
			else if ( ( *p & 0xF8 ) == 0xF0 )  { cp = *p & 0x07u;  nLen = 4; }
			else
				return 0xFFFDu;   // a stray continuation or 5-byte lead: malformed

			for ( int i = 1; i < nLen; i++ )
			{
				if ( ( p[ i ] & 0xC0 ) != 0x80 )
					return 0xFFFDu;   // truncated sequence -- reported, not skipped
				cp = ( cp << 6 ) | ( uint32_t )( p[ i ] & 0x3F );
			}

			// A tab or newline is not a glyph and never reaches the atlas;
			// everything else below kBakedFirst is a control character that
			// would draw as a box just as surely as U+25B8 does.
			const bool bWhitespace = ( cp == '\t' || cp == '\n' || cp == '\r' );
			if ( !bWhitespace && ( cp < kBakedFirst || cp > kBakedLast ) )
				return cp;

			p += nLen;
		}
		return 0;
	}

	// See Fonts.h. The string is built once: the range is a compile-time
	// constant, and this runs from a launch-time warm-up, not per frame.
	void WarmGlyphs( ImDrawList *pDrawList, ImFont *pFont, float flSizePx, float flWrapWidth )
	{
		if ( pDrawList == nullptr || pFont == nullptr || flSizePx <= 0.0f )
			return;

		static const std::string s_sRange = []
		{
			std::string s;
			s.reserve( ( kBakedLast - kBakedFirst + 1 ) * 2 + 3 );
			for ( uint32_t cp = kBakedFirst; cp <= kBakedLast; cp++ )
			{
				if ( cp < 0x80 )
				{
					s.push_back( (char)cp );
				}
				else
				{
					s.push_back( (char)( 0xC0 | ( cp >> 6 ) ) );
					s.push_back( (char)( 0x80 | ( cp & 0x3F ) ) );
				}
			}
			// U+2026 HORIZONTAL ELLIPSIS: outside the baked range on purpose
			// (Notifications.cpp's Show() appends it when truncating), so
			// drawing it here bakes the FALLBACK glyph every out-of-range
			// code point resolves to.
			s += "\xE2\x80\xA6";
			for ( char c = '\xB0'; c <= '\xB9'; c++ )   // kTabDigit and on
				s += { '\xEE', '\x80', c };
			return s;
		}();

		// Opaque on purpose: ImDrawList::AddText() returns early for a
		// colour with zero alpha and would bake nothing.
		Prepare( pFont, flSizePx );
		pDrawList->AddText( pFont, flSizePx, ImVec2( 0.0f, 0.0f ), IM_COL32_WHITE,
			s_sRange.c_str(), nullptr, flWrapWidth > 0.0f ? flWrapWidth : 0.0f );
	}
}
