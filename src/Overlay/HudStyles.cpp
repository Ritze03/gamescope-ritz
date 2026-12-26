// See HudStyles.h.
#include "HudStyles.h"

#include "FpsDisplay.h"
#include "Fonts.h"
#include "HudLayout.h"
#include "Palette.h"

#include <array>
#include <cfloat>
#include <cmath>
#include <map>
#include <tuple>

#include "imgui.h"

extern uint64_t get_time_in_nanos();

namespace gamescope::hudstyle
{
	using hudlayout::Role;
	using hudsensors::Source;

	Style FromString( const std::string &s ) { return s == "strip" ? Style::Strip : s == "panel" ? Style::Panel : Style::Number; }
	const char *ToString( int n ) { return n == 1 ? "strip" : n == 2 ? "panel" : "number"; }

	uint32_t WantedSources( const config::FpsDisplaySettings &cfg )
	{
		const auto &m = cfg.modules;
		const std::pair<bool, Source> kPairs[] = {
			{ m.low, Source::Low }, { m.frametime, Source::FrameTime }, { m.cpu_load, Source::CpuLoad }, { m.cpu_temp, Source::CpuTemp },
			{ m.gpu_load, Source::GpuLoad }, { m.gpu_temp, Source::GpuTemp }, { m.gpu_power, Source::GpuPower },
			{ m.vram, Source::Vram }, { m.ram, Source::Ram } };
		uint32_t u = 0;
		for ( const auto &[bOn, eSource] : kPairs )
			if ( bOn && hudsensors::Available( eSource ) )
				u |= hudsensors::Bit( eSource );
		return u;
	}

	Values SampleValues( std::string sFps, std::string sPinned, ImU32 color )
	{
		Values v;
		v.sFps = std::move( sFps );
		v.sFpsPinned = std::move( sPinned );
		v.numberColor = v.accentColor = color;
		v.bSample = true;
		constexpr float kSample[] = { 34, 61, 97, 72, 285, 4.2f, 11.4f, 98, 6.9f };   // Source order
		static_assert( std::size( kSample ) == (size_t)Source::Count );
		for ( size_t i = 0; i < std::size( kSample ); i++ )
			v.sensors.v[i] = kSample[i];
		v.sensors.flVramTotalGiB = 24.0f;
		v.sensors.flRamTotalGiB = 31.3f;
		return v;
	}

	// ---- ink ---------------------------------------------------------------------
	// Where a text's visible pixels are, relative to its pen: not the advance box
	// CalcTextSizeA() gives, which has room above and below every digit.
	struct InkExtent { float left, top, right, bottom; };

	// What counts: the text's own pixels from nFill on and, with an outline, everything that is
	// drawn, from kEdgeFloorDrawn on (FpsDisplay.h says what the floors are).
	struct InkRule { int nFill = 1; float flOutline = 0.0f; };

	// One glyph, from its bitmap in the font atlas. Kept: the outline's ring takes a while.
	static fpsmath::InkBox GlyphInk( ImFont *pFont, const ImFontBaked *pBaked, const ImFontGlyph *pGlyph, const InkRule &rule )
	{
		using Key = std::tuple<const void *, float, ImWchar, int, float>;
		static std::map<Key, fpsmath::InkBox> s_Cache;
		// By the font's data, not its ImFont: that one is made anew with every UI scale.
		const Key key{ pFont->Sources.Size > 0 ? pFont->Sources[0]->FontData : pFont, pBaked->Size, (ImWchar)pGlyph->Codepoint, rule.nFill, rule.flOutline };
		if ( const auto it = s_Cache.find( key ); it != s_Cache.end() )
			return it->second;

		fpsmath::InkBox box;
		ImTextureData *pTex = pFont->OwnerAtlas ? pFont->OwnerAtlas->TexData : nullptr;
		if ( !pTex || !pTex->Pixels )
			return box;
		// The rect in the atlas from the UVs, which lie on texel edges.
		const int x0 = (int)std::lround( pGlyph->U0 * (float)pTex->Width ), x1 = (int)std::lround( pGlyph->U1 * (float)pTex->Width ),
		          y0 = (int)std::lround( pGlyph->V0 * (float)pTex->Height ), y1 = (int)std::lround( pGlyph->V1 * (float)pTex->Height );
		if ( x0 < 0 || y0 < 0 || x1 <= x0 || y1 <= y0 || x1 > pTex->Width || y1 > pTex->Height )
			return box;
		const int nBpp = pTex->BytesPerPixel;
		const uint8_t *pAlpha = (const uint8_t *)pTex->GetPixelsAt( x0, y0 ) + ( nBpp == 4 ? 3 : 0 );
		box = fpsmath::ScanInk( pAlpha, x1 - x0, y1 - y0, pTex->Width * nBpp, nBpp, rule.nFill );
		if ( rule.flOutline > 0.0f )
			box = fpsmath::Union( box, fpsmath::ScanOutline( pAlpha, x1 - x0, y1 - y0, pTex->Width * nBpp, nBpp, fpsmath::OutlineStamps( rule.flOutline ), fpsmath::kEdgeFloorDrawn ) );
		if ( s_Cache.size() > 8192 )     // a preview draws many sizes
			s_Cache.clear();
		s_Cache.emplace( key, box );
		return box;
	}

	static InkExtent MeasureInkExtent( ImFont *pFont, float flFontSize, const char *text, const InkRule &rule )
	{
		ImFontBaked *pBaked = pFont->GetFontBaked( flFontSize );
		const float k = pBaked->Size > 0.0f ? flFontSize / pBaked->Size : 1.0f;
		InkExtent ext{ FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX };
		float flPenX = 0.0f;
		for ( const char *p = text; *p; )
		{
			ImFontGlyph *pGlyph = pBaked->FindGlyph( (ImWchar)hudpixel::DecodeUtf8( p ) );   // bakes it on demand
			if ( !pGlyph )
				continue;
			if ( pGlyph->Visible )
			{
				const fpsmath::InkBox box = GlyphInk( pFont, pBaked, pGlyph, rule );
				// Without a readable bitmap: the glyph's own box.
				const float x0 = pGlyph->X0 + ( box.bAny ? (float)box.x0 : 0.0f ), x1 = box.bAny ? pGlyph->X0 + (float)box.x1 : pGlyph->X1,
				            y0 = pGlyph->Y0 + ( box.bAny ? (float)box.y0 : 0.0f ), y1 = box.bAny ? pGlyph->Y0 + (float)box.y1 : pGlyph->Y1;
				ext = { std::min( ext.left, flPenX + x0 * k ), std::min( ext.top, y0 * k ), std::max( ext.right, flPenX + x1 * k ), std::max( ext.bottom, y1 * k ) };
			}
			flPenX += pGlyph->AdvanceX * k;
		}
		return ext.left <= ext.right ? ext : InkExtent{};
	}

	// ---- drawing -------------------------------------------------------------------
	// Pixel font draw (hud-pixel-font.md): every lit font pixel is a scale x
	// scale square on whole screen pixels (AddRectFilled without rounding is not
	// anti-aliased). The black outline is each lit pixel's square grown by the
	// outline width, all drawn first and fully opaque, so overlaps cannot
	// darken; the fills (no two overlap) go on top with the text colour.
	// Opacity is the text colour's own alpha, as in the vector path.
	static void DrawPixelText( ImDrawList *pDrawList, ImVec2 pos, const hudpixel::Step &step, const char *text, ImU32 color, int nOutline )
	{
		const hudpixel::Face &face = hudpixel::kFaces[step.face];
		const float x0 = std::round( pos.x );
		const float y0 = std::round( pos.y );
		const float flAdv = (float)hudpixel::Advance( step );
		const float flScale = (float)step.scale;
		const float flOut = (float)nOutline;

		for ( int nPass = nOutline > 0 ? 0 : 1; nPass < 2; nPass++ )
		{
			const char *p = text;
			for ( int nCell = 0; *p; nCell++ )
			{
				const char *const *rows = hudpixel::GlyphRows( step.face, hudpixel::DecodeUtf8( p ) );
				if ( !rows )
					continue; // no glyph: a blank cell
				for ( int r = 0; r < face.h; r++ )
					for ( int c = 0; c < face.w; c++ )
					{
						if ( rows[r][c] != '#' )
							continue;
						const float px = x0 + (float)nCell * flAdv + (float)c * flScale;
						const float py = y0 + (float)r * flScale;
						if ( nPass == 0 )
							pDrawList->AddRectFilled( ImVec2( px - flOut, py - flOut ), ImVec2( px + flScale + flOut, py + flScale + flOut ), IM_COL32( 0, 0, 0, 255 ) );
						else
							pDrawList->AddRectFilled( ImVec2( px, py ), ImVec2( px + flScale, py + flScale ), color );
					}
			}
		}
	}

	static void DrawTextOutlined( ImDrawList *pDrawList, ImFont *pFont, float flFontSize, ImVec2 textPos, const char *text, ImU32 color, float flOutline )
	{
		// ---- outline --------------------------------------------------
		// The digits stamped again in black, offset onto a set of rings
		// around the real text position; the fill then covers the middle,
		// leaving a solid black stroke of flOutline px. This is
		// the technique injected overlays (RTSS, MangoHud) use, because it
		// reads over any background instead of only over a darker one. It
		// replaced the old single-offset drop shadow on 2026-09-03.
		//
		// Why rings rather than the four axis-aligned offsets this started
		// with: four offsets only look solid while the radius is about a
		// pixel. Past that they read as a cross with open diagonals. So
		// the ring spacing is capped at 1px (concentric rings out to the
		// radius) and each ring's stamps are spaced at most ~0.75px apart
		// along it, which is what keeps a 4px outline continuous instead
		// of dotted. A 1px outline still costs only its single 8-stamp
		// ring, so the small end stays as cheap and as crisp as before.
		//
		// Bug (2026-09-04): the outline read visibly offset up-left of the
		// digits, worse at a bigger font AND a bigger outline. Root cause is
		// NOT this ring's own geometry -- the stamp angles are a full,
		// evenly-spaced sweep (i in [0, nStamps) over the full 2*pi), so
		// their float positions are provably symmetric around textPos
		// (confirmed both analytically -- an n-point evenly spaced ring
		// always sums to its centre -- and empirically, rendering the real
		// embedded Geist Mono SemiBold font at this module's actual min/max
		// settings and diffing the outline's ink bbox against the fill's:
		// exactly `radius` px on all four sides, every time).
		//
		// The real cause is downstream, in ImFont::RenderText() itself
		// (imgui_draw.cpp's "Align to be pixel perfect": `x =
		// IM_TRUNC(x); y = IM_TRUNC(y);`). Every AddText() call -- each of
		// these stamps, and the plain fill draw below -- independently
		// floors its OWN position to a whole pixel before rendering.
		// Flooring does not distribute over adding a fractional offset:
		// floor(textPos + r) generally != floor(textPos) + r for a
		// non-integer r, so a stamp offset by, say, +2.6px can floor to a
		// *different* pixel than textPos's own floor plus 2.6 would
		// suggest -- while a stamp offset by -2.6px floors the other way.
		// That is a real, per-stamp, direction-dependent rounding bias
		// (candidate 1's "wrong rounding, biasing toward negative x/y"),
		// and it is exactly why a bigger outline radius (more, farther-
		// flung stamps, more chances for one to floor the "wrong" way) and
		// a bigger font (the same sub-pixel misalignment is a larger
		// fraction of a thinner stroke, and more visible on more glyph
		// pixels) both make it read as more offset -- even though the
		// ideal, unrounded stamp cloud was centred the whole time.
		//
		// Fix: round each stamp's *offset* from textPos to a whole pixel
		// before adding it. That makes every stamp's own IM_TRUNC an exact
		// no-op relative to textPos's (floor(a + integer) == floor(a) +
		// integer, always) -- so every stamp lands on precisely the same
		// pixel grid as the fill, by construction, for any textPos,
		// font size or radius, rather than by the luck of where textPos's
		// fractional part happened to land.
		// Bug (2026-09-04, part 2): rounding each stamp's offset to a whole
		// pixel (above) is exactly what makes outline 1 and outline 4 land
		// flush -- but below radius 0.5 every one of the 8 stamps on the
		// only ring rounds to (0, 0), lands on textPos itself, and is
		// painted over by the fill. So anything under outline_strength 0.5
		// drew nothing, where a sub-pixel outline used to draw a faint
		// one -- the slider's 0.25 step makes that a reachable, live
		// setting.
		//
		// The geometry that fixed the lean must not regress, so keep it:
		// a sub-pixel radius is not a smaller solid ring (there is no such
		// thing on a whole-pixel grid), it is a physically faint 1px ring.
		// Below radius 1, stamp the SAME whole-pixel radius-1 ring the
		// solid path would use at outline_strength 1, and carry the
		// fractional radius as the ring's alpha instead of its size. At
		// radius 1.0 that alpha is exactly 255 -- bit-for-bit the solid
		// path's own colour -- so the transition across 1.0px has no
		// visible jump, and outline_strength 1 and 4 take the untouched
		// `else` geometry and are byte-for-byte unchanged.
		//
		// This can't be misread as glyph fill under Inverted mode's
		// luma selector (alphamode.h's alpha_mode_invert): the outline is
		// always drawn in pure black onto this layer, and blending black
		// at ANY alpha only ever pulls the destination's RGB (and so its
		// luma) toward zero, never up -- so a faint outline cannot cross
		// smoothstep(0.25, 0.80, layerLuma) into invert-select territory
		// regardless of how low its alpha goes. No Inverted-mode special
		// case needed.
		if ( flOutline > 0.0f )
		{
			const bool bSubPixel = flOutline < 1.0f;
			const ImU32 outlineColor = bSubPixel
				? IM_COL32( 0, 0, 0, (int)std::round( std::clamp( flOutline, 0.0f, 1.0f ) * 255.0f ) )
				: IM_COL32( 0, 0, 0, 255 );

			for ( const fpsmath::Stamp &s : fpsmath::OutlineStamps( flOutline ) )
				pDrawList->AddText( pFont, flFontSize, ImVec2( textPos.x + (float)s.x, textPos.y + (float)s.y ), outlineColor, text );
		}

		pDrawList->AddText( pFont, flFontSize, textPos, color, text );
	}

	// ---- metrics ---------------------------------------------------------------
	namespace
	{
		std::string Upper( std::string s )
		{
			for ( char &c : s )
				if ( c >= 'a' && c <= 'z' )
					c -= 32;
			return s;
		}

		// Text sizes and measuring for one configuration, in the current ImGui
		// context. The settings page's preview runs in another context than the HUD,
		// so each keeps its own.
		struct Metrics
		{
			bool bPixel = false;
			std::array<ImFont *, 4> fonts{};
			std::array<float, 4> sizes{};
			std::array<hudpixel::Step, 4> steps{};
			InkRule rule;            // what is measured for the box
			int nReach = 0;          // the same for the pixel fonts
			int nBaseFloor = 0;      // for the cap height and the baseline, always without the outline

			bool operator==( const Metrics &o ) const
			{
				return bPixel == o.bPixel && fonts == o.fonts && sizes == o.sizes && nReach == o.nReach && nBaseFloor == o.nBaseFloor && rule.nFill == o.rule.nFill && rule.flOutline == o.rule.flOutline;
			}

			float Advance( Role e, const std::string &s ) const
			{
				if ( bPixel )   // with the gap after the last glyph, like a font's own advance
					return (float)( hudpixel::CountCells( s.c_str() ) * hudpixel::Advance( steps[(int)e] ) );
				return fonts[(int)e]->CalcTextSizeA( sizes[(int)e], FLT_MAX, 0.0f, s.c_str() ).x;
			}

			// The ink of `s` with every digit replaced by each of 0..9 in turn, so the
			// answer does not depend on the value shown.
			hudlayout::Ink InkOf( Role e, const std::string &s ) const
			{
				const bool bBaseline = s == "1";   // Builder's reference for cap height and baseline: exactly a 1
				if ( bPixel )
				{
					const float r = bBaseline ? 0.0f : (float)nReach;
					return { -r, -r, (float)hudpixel::LineWidth( hudpixel::CountCells( s.c_str() ), steps[(int)e] ) + r, (float)steps[(int)e].height + r };
				}
				const auto key = std::make_pair( (int)e, s );
				if ( const auto it = m_Cache.find( key ); it != m_Cache.end() )
					return it->second;
				hudlayout::Ink ink{ FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX };
				const bool bDigits = !bBaseline && s.find_first_of( "0123456789" ) != std::string::npos;
				for ( char c = '0'; c <= ( bDigits ? '9' : '0' ); c++ )
				{
					std::string t = s;
					if ( bDigits )
						for ( char &ch : t )
							if ( ch >= '0' && ch <= '9' )
								ch = c;
					const InkExtent x = MeasureInkExtent( fonts[(int)e], sizes[(int)e], t.c_str(), bBaseline ? InkRule{ nBaseFloor } : rule );
					ink.l = std::min( ink.l, std::round( x.left ) );
					ink.t = std::min( ink.t, std::round( x.top ) );
					ink.r = std::max( ink.r, std::round( x.right ) );
					ink.b = std::max( ink.b, std::round( x.bottom ) );
				}
				m_Cache.emplace( key, ink );
				return ink;
			}

			mutable std::map<std::pair<int, std::string>, hudlayout::Ink> m_Cache;
		};

		Metrics MakeMetrics( const config::FpsDisplaySettings &cfg, bool bInverted )
		{
			Metrics m;
			const bool b3x5 = cfg.font == "3x5";
			m.bPixel = b3x5 || cfg.font == "5x7";
			// A plate is the outermost thing itself; without one the outline is.
			const float flOutline = std::clamp( cfg.outline_strength, 0.0f, 4.0f );
			const bool bPlate = !bInverted && cfg.background > 0.0f;
			m.rule = { bPlate ? fpsmath::InkCoverageFloor( bInverted, false ) : fpsmath::EdgeFloor( bInverted ), bPlate ? 0.0f : flOutline };
			m.nReach = bPlate ? 0 : (int)std::lround( flOutline );
			m.nBaseFloor = fpsmath::InkCoverageFloor( bInverted, flOutline > 0.0f );
			if ( m.bPixel )
			{
				// Whole scales only. The small text is about half the number; the 3x5
				// face is hard to read at 1x, so it only goes there with the number.
				const int nScale = std::clamp( b3x5 ? cfg.font_scale_3x5 : cfg.font_scale_5x7, 1, 4 );
				const int nSmall = b3x5 ? std::min( nScale, 2 ) : ( nScale + 1 ) / 2;
				for ( int i = 0; i < 4; i++ )
				{
					m.steps[i] = hudpixel::MakeStep( b3x5 ? 0 : 1, i == (int)Role::Number ? nScale : nSmall );
					m.sizes[i] = (float)m.steps[i].height;
				}
				return m;
			}
			using gamescope::fonts::Style;
			m.fonts = { fonts::Get( Style::Hero ), fonts::Get( Style::Value ), fonts::Get( Style::Value ), fonts::Get( Style::Value ) };
			const float fl = cfg.font_size;
			m.sizes = { fl, std::max( 9.0f, std::round( fl * 0.72f ) ), std::max( 8.0f, std::round( fl * 0.56f ) ), std::max( 8.0f, std::round( fl * 0.56f ) ) };
			return m;
		}

		// The metrics (and their cache) for the current context, renewed when a
		// setting changes.
		const Metrics &GetMetrics( const config::FpsDisplaySettings &cfg, bool bInverted )
		{
			static std::map<ImGuiContext *, Metrics> s_All;
			Metrics now = MakeMetrics( cfg, bInverted );
			Metrics &m = s_All[ImGui::GetCurrentContext()];
			if ( !( m == now ) )
				m = std::move( now );
			return m;
		}

		std::string Num( const char *pszFmt, float fl )
		{
			char sz[24];
			snprintf( sz, sizeof( sz ), pszFmt, fl );
			return sz;
		}

		// ---- content -----------------------------------------------------------
		hudlayout::Content BuildContent( const config::FpsDisplaySettings &cfg, const Values &v, Style eStyle )
		{
			using hudlayout::Field;
			const bool bPanel = eStyle == Style::Panel;
			const auto &mod = cfg.modules;
			const uint32_t uShown = v.bSample ? ~0u : WantedSources( cfg );
			auto Get = [&]( bool bOn, Source e ) -> std::optional<float>
			{
				return bOn && ( uShown & hudsensors::Bit( e ) ) ? v.sensors[e] : std::nullopt;
			};
			auto Whole = [&]( bool bOn, Source e, const char *pszPinned, const char *pszUnit, bool bSpaced ) -> Field
			{
				const auto o = Get( bOn, e );
				if ( !o )
					return {};
				const std::string s = Num( "%.0f", std::clamp( *o, 0.0f, 99999.0f ) );
				std::string sPinned = pszPinned;
				if ( s.size() > sPinned.size() )
					sPinned.assign( s.size(), '0' );
				return { s, sPinned, pszUnit, bSpaced };
			};
			auto Memory = [&]( bool bOn, Source e, float flTotal ) -> Field
			{
				const auto o = Get( bOn, e );
				if ( !o )
					return {};
				const std::string sTotal = bPanel && flTotal > 0.0f ? " / " + Num( "%.0f", flTotal ) + " GB" : "GB";
				return { Num( "%.1f", *o ), flTotal >= 100.0f ? "000.0" : "00.0", sTotal, !bPanel || flTotal <= 0.0f };
			};

			hudlayout::Content c;
			if ( mod.fps )
				c.fps = { v.sFps, v.sFpsPinned, "FPS", true };
			// The two values from the game's own frames are missing whenever it has
			// delivered none for a while: a dash then, so the box keeps its size.
			if ( mod.low )
			{
				const auto o = v.sensors[Source::Low];
				const int n = (int)std::lround( std::clamp( o.value_or( 0.0f ), 0.0f, 99999.0f ) );
				c.low = { o ? std::to_string( n ) : "-", std::string( (size_t)fpsmath::PinnedDigitCount( n ), '0' ), "", false };
				c.lowLabel = "LOW";
			}
			c.bGraph = bPanel && mod.frametime_graph;

			hudlayout::Subject frame{ .label = "FRAME", .bNoLabelInStrip = true };
			if ( mod.frametime )
			{
				const auto o = v.sensors[Source::FrameTime];
				frame.amount = { o ? Num( *o < 99.95f ? "%.1f" : "%.0f", std::min( *o, 9999.0f ) ) : "-", "00.0", "ms", true };
			}
			c.subjects.push_back( frame );
			c.subjects.push_back( { .label = "CPU",
				.load = Whole( mod.cpu_load, Source::CpuLoad, "000", "%", false ),
				.amount = Whole( mod.cpu_temp, Source::CpuTemp, "00", bPanel ? "\xC2\xB0" "C" : "\xC2\xB0", false ) } );
			c.subjects.push_back( { .label = "GPU",
				.load = Whole( mod.gpu_load, Source::GpuLoad, "000", "%", false ),
				.amount = Whole( mod.gpu_temp, Source::GpuTemp, "00", bPanel ? "\xC2\xB0" "C" : "\xC2\xB0", false ),
				.power = Whole( mod.gpu_power, Source::GpuPower, "000", "W", true ) } );
			c.subjects.push_back( { .label = "VRAM", .amount = Memory( mod.vram, Source::Vram, v.sensors.flVramTotalGiB ) } );
			c.subjects.push_back( { .label = "RAM",  .amount = Memory( mod.ram, Source::Ram, v.sensors.flRamTotalGiB ) } );
			return c;
		}

		// ---- the graph -----------------------------------------------------------
		constexpr uint64_t kGraphNs = 5'000'000'000ull;
		constexpr uint64_t kGraphStepNs = 100'000'000ull;   // renewed at most this often

		// ponytail: one cached width; the preview and the HUD have the same size, so
		// they share it. Two widths at once would only recompute more often.
		const std::vector<float> &GraphNow( int nCols, bool bSample )
		{
			static std::vector<float> s_Cols;
			static uint64_t s_ulTick = ~0ull;
			static bool s_bSample = false;
			const uint64_t ulNow = get_time_in_nanos();
			const uint64_t ulTick = bSample ? 0 : ulNow / kGraphStepNs;
			if ( (int)s_Cols.size() == nCols && s_ulTick == ulTick && s_bSample == bSample )
				return s_Cols;
			s_ulTick = ulTick;
			s_bSample = bSample;
			if ( bSample )
			{
				s_Cols.assign( (size_t)nCols, 0.0f );
				uint32_t u = 7;
				for ( int i = 0; i < nCols; i++ )
				{
					u = u * 1664525u + 1013904223u;
					s_Cols[(size_t)i] = 6.9f + 1.6f * (float)( u >> 24 ) / 255.0f + 0.7f * std::sin( (float)i * 0.09f );
				}
				s_Cols[(size_t)( nCols * 62 / 100 )] = 15.5f;
				return s_Cols;
			}
			const uint64_t ulSlice = kGraphNs / (uint64_t)nCols;
			s_Cols = hudsensors::GraphColumns( hudsensors::FramesSince( ulNow - std::min( ulNow, kGraphNs + ulSlice ) ), ulTick * kGraphStepNs, ulSlice, nCols );
			return s_Cols;
		}

		void DrawGraph( ImDrawList *pDrawList, const hudlayout::Rect &rc, const std::vector<float> &cols, float flPitch, ImU32 colBody, ImU32 colTop, ImU32 colSpike )
		{
			static std::vector<float> sorted;   // reused: this runs every paint
			sorted.clear();
			for ( float fl : cols )
				if ( fl > 0.0f )
					sorted.push_back( fl );
			float flMedian = 0.0f;
			if ( !sorted.empty() )
			{
				std::nth_element( sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end() );
				flMedian = sorted[sorted.size() / 2];
			}
			static float s_flCeiling = 0.0f;
			s_flCeiling = hudlayout::GraphCeiling( flMedian, s_flCeiling );

			const float flLine = std::max( 1.0f, flPitch );
			const float flH = rc.y1 - rc.y0;
			auto IsSpike = [flMedian]( float fl ) { return fl > flMedian * 1.75f && fl - flMedian > 4.0f; };   // the lag spike rule
			float yPrev = -1.0f;
			for ( size_t i = 0; i < cols.size(); i++ )
			{
				if ( cols[i] <= 0.0f )
				{
					yPrev = -1.0f;
					continue;
				}
				const float x = rc.x0 + (float)i * flPitch;
				const float y = rc.y1 - std::max( flLine, std::round( flH * std::min( cols[i] / s_flCeiling, 1.0f ) ) );
				if ( IsSpike( cols[i] ) )
				{
					pDrawList->AddRectFilled( ImVec2( x, y ), ImVec2( x + flPitch, rc.y1 ), colSpike );
					yPrev = -1.0f;
					continue;
				}
				// The line reaches back to the previous bar's height, so it stays one line.
				const float yTop = yPrev >= 0.0f ? std::min( y, yPrev + flLine ) : y;
				const float yEnd = yPrev >= 0.0f ? std::max( y + flLine, yPrev ) : y + flLine;
				if ( rc.y1 > yEnd )
					pDrawList->AddRectFilled( ImVec2( x, yEnd ), ImVec2( x + flPitch, rc.y1 ), colBody );
				pDrawList->AddRectFilled( ImVec2( x, yTop ), ImVec2( x + flPitch, yEnd ), colTop );
				yPrev = y;
			}
		}
	}

	// ---- Hud ---------------------------------------------------------------------
	struct Hud::Impl
	{
		const Metrics &m;
		hudlayout::Layout layout;
		std::array<ImU32, 4> colors{};
		ImU32 colPlate = 0, colPlateEdge = 0, colGraphBody = 0, colGraphTop = 0, colSpike = 0;
		float flOutline = 0.0f, flRound = 0.0f, flPitch = 1.0f;
		bool bSample = false;
	};

	Hud::Hud( const config::FpsDisplaySettings &cfg, const Values &v, int nHoriz )
	{
		const bool bInverted = cfg.color_mode == "inverted";
		m_p = new Impl{ GetMetrics( cfg, bInverted ) };
		Impl &p = *m_p;
		p.bSample = v.bSample;
		const Style eStyle = FromString( cfg.style );
		const float flSize = p.m.sizes[(int)Role::Number];

		// The outline reaches at least one whole pixel once it is on; the pixel fonts round it.
		p.flOutline = std::clamp( cfg.outline_strength, 0.0f, 4.0f );
		const float flReach = p.m.bPixel ? std::round( p.flOutline ) : p.flOutline > 0.0f ? std::max( p.flOutline, 1.0f ) : 0.0f;

		// No plate behind inverted text: it would darken what the text is sampled over.
		const float flPlate = bInverted ? 0.0f : std::clamp( cfg.background, 0.0f, 1.0f );
		const hudlayout::Spacing s = hudlayout::Spacing::For( flSize );
		const float flPadX = flPlate > 0.0f ? std::max( s.padX, flReach + 1.0f ) : 0.0f;
		const float flPadY = flPlate > 0.0f ? std::max( s.padY, flReach + 1.0f ) : 0.0f;

		hudlayout::Content c = BuildContent( cfg, v, eStyle );
		if ( p.m.bPixel )   // capitals only
			for ( hudlayout::Subject &sub : c.subjects )
				for ( hudlayout::Field *f : { &sub.load, &sub.amount, &sub.power } )
					f->unit = Upper( f->unit );
		p.layout = eStyle == Style::Panel
			? hudlayout::LayOutPanel( p.m, c, flSize, nHoriz, flPadX, flPadY )
			: hudlayout::LayOutStrip( p.m, c, flSize, nHoriz, flPadX, flPadY );

		if ( bInverted )
		{
			// The marker colour alphamode.h replaces by the inverted sample.
			p.colors.fill( v.numberColor );
			p.colGraphTop = p.colSpike = v.numberColor;
			p.colGraphBody = ( v.numberColor & ~IM_COL32_A_MASK ) | ( 0x40u << IM_COL32_A_SHIFT );   // a marker's alpha is how much of the inverted colour shows
		}
		else
		{
			const float flA = std::clamp( cfg.text_opacity, 0.0f, 1.0f );
			// Dimmer labels are a darker colour, not a see-through one: over a bright
			// picture a see-through label all but disappears.
			const ImU32 label = IM_COL32( 0xB9, 0xC2, 0xCC, (int)std::lround( 255.0f * flA ) );
			p.colors = { v.numberColor, palette::Text( flA ), label, label };
			p.colGraphBody = palette::Text( 0.26f * flA );
			p.colGraphTop = palette::Text( 0.80f * flA );
			p.colSpike = v.accentColor;
		}
		if ( flPlate > 0.0f )
		{
			// The composite blends in linear light, where half-covering white still looks
			// 73 % bright. Converted so that the setting is how dark it LOOKS.
			const float flAlpha = v.bEncodedBlend ? flPlate : 1.0f - std::pow( 1.0f - flPlate, 2.2f );
			p.colPlate = ( palette::kSurfaceRgb & ~IM_COL32_A_MASK ) | ( (ImU32)std::lround( flAlpha * 255.0f ) << IM_COL32_A_SHIFT );
			p.colPlateEdge = palette::White( 0.10f * std::min( 1.0f, flPlate * 1.6f ) );
		}
		p.flRound = p.m.bPixel ? 0.0f : std::round( flSize * 0.30f );
		p.flPitch = std::max( 1.0f, std::round( flSize / 14.0f ) );
	}
	Hud::~Hud() { delete m_p; }

	ImVec2 Hud::Size() const { return ImVec2( m_p->layout.w, m_p->layout.h ); }

	void Hud::Draw( ImDrawList *pDrawList, ImVec2 origin ) const
	{
		const Impl &p = *m_p;
		if ( p.layout.w <= 0.0f )
			return;
		origin = ImVec2( std::floor( origin.x ), std::floor( origin.y ) );
		if ( p.colPlate )
		{
			const ImVec2 end( origin.x + p.layout.w, origin.y + p.layout.h );
			pDrawList->AddRectFilled( origin, end, p.colPlate, p.flRound );
			pDrawList->AddRect( ImVec2( origin.x, origin.y ), end, p.colPlateEdge, p.flRound );
		}
		const hudlayout::Rect &g = p.layout.graph;
		if ( g.W() > 0.0f )
		{
			// Whole columns, right-aligned: the newest frame is at the right edge.
			const int nCols = std::max( 1, (int)( g.W() / p.flPitch ) );
			const float x1 = origin.x + g.x1, x0 = x1 - (float)nCols * p.flPitch;
			DrawGraph( pDrawList, hudlayout::Rect{ x0, origin.y + g.y0, x1, origin.y + g.y1 }, GraphNow( nCols, p.bSample ), p.flPitch,
				p.colGraphBody, p.colGraphTop, p.colSpike );
		}
		for ( const hudlayout::Run &r : p.layout.runs )
		{
			const int i = (int)r.eRole;
			const ImVec2 pos( origin.x + r.x, origin.y + r.y );
			if ( p.m.bPixel )
				DrawPixelText( pDrawList, pos, p.m.steps[i], r.text.c_str(), p.colors[i], (int)std::lround( p.flOutline ) );
			else
				DrawTextOutlined( pDrawList, p.m.fonts[i], p.m.sizes[i], pos, r.text.c_str(), p.colors[i], p.flOutline );
		}
	}

	// ---- Number ------------------------------------------------------------------
	static hudpixel::Step PixelStep( const config::FpsDisplaySettings &cfg )
	{
		return cfg.font == "3x5" ? hudpixel::MakeStep( 0, std::clamp( cfg.font_scale_3x5, 1, 4 ) ) : hudpixel::MakeStep( 1, std::clamp( cfg.font_scale_5x7, 1, 4 ) );
	}

	NumberBox LayOutNumber( const config::FpsDisplaySettings &cfg, const char *pszText, const char *pszPinned, int nHoriz )
	{
		const float flOutline = std::clamp( cfg.outline_strength, 0.0f, 4.0f );
		float flField, flText;        // the room of the widest number, and this one
		InkExtent in{};               // how far the ink stays inside that room at each side
		if ( cfg.font == "3x5" || cfg.font == "5x7" )
		{
			const hudpixel::Step step = PixelStep( cfg );
			const float r = -std::round( flOutline );
			flField = (float)hudpixel::LineWidth( hudpixel::CountCells( pszPinned ), step );
			flText = (float)hudpixel::LineWidth( hudpixel::CountCells( pszText ), step );
			in = { r, r, r, (float)step.height - r };
		}
		else
		{
			ImFont *pFont = fonts::Get( fonts::Style::Hero );
			const auto Advance = [ & ]( const char *psz ) { return std::round( pFont->CalcTextSizeA( cfg.font_size, FLT_MAX, 0.0f, psz ).x ); };
			flField = Advance( pszPinned );
			flText = Advance( pszText );
			const InkRule rule{ fpsmath::EdgeFloor( cfg.color_mode == "inverted" ), flOutline };
			in = { FLT_MAX, FLT_MAX, FLT_MAX, -FLT_MAX };
			for ( char sz[2] = { '0', 0 }; sz[0] <= '9'; sz[0]++ )
			{
				const InkExtent x = MeasureInkExtent( pFont, cfg.font_size, sz, rule );
				in.left = std::min( in.left, std::round( x.left ) );
				in.top = std::min( in.top, std::round( x.top ) );
				in.right = std::min( in.right, Advance( sz ) - std::round( x.right ) );
				in.bottom = std::max( in.bottom, std::round( x.bottom ) );
			}
		}
		const float flGap = flField - flText;
		NumberBox b;
		b.size = ImVec2( flField - in.left - in.right, in.bottom - in.top );
		b.pen = ImVec2( ( nHoriz == 0 ? 0.0f : nHoriz == 1 ? std::floor( flGap * 0.5f ) : flGap ) - in.left, -in.top );
		return b;
	}

	void DrawNumber( ImDrawList *pDrawList, ImVec2 origin, const config::FpsDisplaySettings &cfg, const NumberBox &box, const char *pszText, ImU32 color )
	{
		const float flOutline = std::clamp( cfg.outline_strength, 0.0f, 4.0f );
		const ImVec2 pos( std::floor( origin.x ) + box.pen.x, std::floor( origin.y ) + box.pen.y );
		if ( cfg.font == "3x5" || cfg.font == "5x7" )
			DrawPixelText( pDrawList, pos, PixelStep( cfg ), pszText, color, (int)std::lround( flOutline ) );
		else
			DrawTextOutlined( pDrawList, fonts::Get( fonts::Style::Hero ), cfg.font_size, pos, pszText, color, flOutline );
	}

	void WarmGlyphs( const config::FpsDisplaySettings &cfg, ImDrawList *pDrawList )
	{
		Values v = SampleValues( "0123456789 > -", "0", IM_COL32_WHITE );
		config::FpsDisplaySettings all = cfg;
		all.modules = { true, true, true, true, true, true, true, true, true, true, true };
		all.style = "panel";
		Hud( all, v, 0 ).Draw( pDrawList, ImVec2( 0, 0 ) );
		const Metrics &m = GetMetrics( cfg, false );
		if ( !m.bPixel )
			pDrawList->AddText( m.fonts[(int)Role::Value], m.sizes[(int)Role::Value], ImVec2( 0, 0 ), IM_COL32_WHITE, "0123456789.-" );
	}
}
