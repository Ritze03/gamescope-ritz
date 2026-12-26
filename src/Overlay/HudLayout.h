// HudLayout.h -- where the HUD goes and how Strip and Panel are laid out.
//
// Pure arithmetic: no ImGui, no config, no clock. Text is measured through the
// caller's `Metrics` (vector or pixel font), so tests/test_hud_layout.cpp runs the
// very same code over all nine positions, every style and every font.
//
// THE RULE (superdoc/features/hud-styles.md): the BOX is the outermost thing drawn
// (the plate, or the ink plus its outline when there is no plate). On an edge the box
// is exactly the margin away from it; on a centred axis its centre is the screen's
// centre, an odd leftover pixel going right / below. Everything inside hugs the
// anchored side. The box is computed from pinned (widest) texts, never from the
// value on screen, so a changing number cannot move anything.
#pragma once

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

namespace gamescope::hudlayout
{
	// ---- placement -----------------------------------------------------------
	// nSide: 0 = left / top, 1 = centre, 2 = right / bottom (FpsDisplay.cpp's
	// ParsePlacement numbering). Always inside the screen when the box fits.
	inline float PlaceAxis( int nSide, float flScreen, float flSize, float flMargin )
	{
		const float fl = nSide == 0 ? flMargin
			: nSide == 1 ? std::floor( ( flScreen - flSize ) * 0.5f )
			: flScreen - flMargin - flSize;
		return std::clamp( fl, 0.0f, std::max( 0.0f, flScreen - flSize ) );
	}

	inline constexpr int kMarginMax  = 128;
	inline constexpr int kMarginStep = 4;

	struct Spot
	{
		int nVert = 0, nHoriz = 2;
		int nMarginX = 0, nMarginY = 0;
	};

	// The menu's large picture of the HUD: it can be dragged only while the row that sets its place
	// is the selected one, else a press on the picture shows the game.
	inline bool Draggable( bool bEnabled, std::string_view sSelected ) { return bEnabled && sSelected.starts_with( "hud.anchor" ); }

	// One axis of a dragged box: the side by which third of its travel it is in (of
	// its travel, not of the screen, so a very wide box can still reach every side),
	// the margin from the distance to that side. Centred keeps the old margin.
	inline void DragAxis( float flPos, float flSize, float flScreen, int &nSide, int &nMargin )
	{
		const float flTravel = flScreen - flSize;
		const float t = flTravel > 0.0f ? flPos / flTravel : 0.5f;
		nSide = t < 1.0f / 3.0f ? 0 : t > 2.0f / 3.0f ? 2 : 1;
		if ( nSide == 1 )
			return;
		const float flGap = nSide == 0 ? flPos : flTravel - flPos;
		nMargin = std::clamp( (int)std::lround( flGap / kMarginStep ) * kMarginStep, 0, kMarginMax );
	}

	// ---- content -------------------------------------------------------------
	enum class Role : unsigned char { Number, Value, Unit, Label };

	// One value: what is drawn, the widest it can get, and its unit. `bSpaced` puts a
	// small gap before the unit ("6.9 ms", but "34%").
	struct Field
	{
		std::string text, pinned, unit;
		bool bSpaced = false;
		bool On() const { return !pinned.empty(); }
	};

	// One subject: a label with up to three values. `load` is the panel's first value
	// column, `amount` its second, `power` a panel row of its own.
	struct Subject
	{
		std::string label;
		Field load, amount, power;
		bool bNoLabelInStrip = false;
	};

	struct Content
	{
		Field fps;      // unit = "FPS"
		Field low;      // unit empty; its label is lowLabel
		std::string lowLabel;
		bool bGraph = false;
		std::vector<Subject> subjects;
	};

	// ---- result --------------------------------------------------------------
	struct Run { float x = 0, y = 0; Role eRole = Role::Value; std::string text; };   // pen position
	struct Rect { float x0 = 0, y0 = 0, x1 = 0, y1 = 0; float W() const { return x1 - x0; } float H() const { return y1 - y0; } };

	struct Ink { float l = 0, t = 0, r = 0, b = 0; };   // relative to the pen

	struct Layout
	{
		float w = 0, h = 0;         // the box
		std::vector<Run> runs;      // relative to the box's top-left corner
		Rect graph;                 // zero-sized: none
	};

	// Spacing, all from the number's own size and whole pixels.
	struct Spacing
	{
		float group, label, field, unit, row, block, padX, padY, graphH, graphMinW;
		static Spacing For( float flSize )
		{
			auto R = [flSize]( float f, float flMin ) { return std::max( flMin, std::round( flSize * f ) ); };
			return { R( 0.90f, 6 ), R( 0.36f, 3 ), R( 0.42f, 3 ), R( 0.14f, 1 ), R( 0.46f, 4 ), R( 0.62f, 5 ),
			         R( 0.60f, 5 ), R( 0.50f, 4 ), R( 1.70f, 14 ), R( 7.0f, 60 ) };
		}
	};

	// Collects runs and the box their PINNED texts cover.
	template <typename Metrics>
	class Builder
	{
	public:
		explicit Builder( const Metrics &m ) : m_m( m ) {}

		// Cap height and baseline of a role, from a 1: flat at the bottom, where a 0
		// dips below the line at some sizes and would lift that text by a pixel.
		float CapH( Role e ) const { const Ink i = m_m.InkOf( e, "1" ); return i.b - i.t; }

		// `text` with its pen at x, sitting on the baseline y. `pinned` is what the box
		// must have room for, right-bound to the same end when bRight.
		void Put( float x, float flBaseline, Role e, const std::string &text, const std::string &pinned, float flPinnedX )
		{
			const float y = flBaseline - m_m.InkOf( e, "1" ).b;
			out.runs.push_back( Run{ x, y, e, text } );
			const Ink i = m_m.InkOf( e, pinned );
			Cover( flPinnedX + i.l, y + i.t, flPinnedX + i.r, y + i.b );
		}
		void Cover( float x0, float y0, float x1, float y1 )
		{
			box.x0 = std::min( box.x0, x0 ); box.y0 = std::min( box.y0, y0 );
			box.x1 = std::max( box.x1, x1 ); box.y1 = std::max( box.y1, y1 );
		}

		float Width( Role e, const Field &f, const Spacing &s ) const
		{
			if ( !f.On() )
				return 0.0f;
			return std::ceil( m_m.Advance( e, f.pinned ) )
				+ ( f.unit.empty() ? 0.0f : ( f.bSpaced ? s.unit : 0.0f ) + std::ceil( m_m.Advance( Role::Unit, f.unit ) ) );
		}
		float LabelWidth( const std::string &s ) const { return s.empty() ? 0.0f : std::ceil( m_m.Advance( Role::Label, s ) ); }

		// A field in the cell starting at x, Width() wide. The number and its unit stay
		// together; the room a short number leaves is before them, or after them when
		// bLeft. The box always gets the full cell.
		void PutField( float x, float flBaseline, Role e, const Field &f, const Spacing &s, bool bLeft = false )
		{
			const float flSlack = std::ceil( m_m.Advance( e, f.pinned ) ) - std::ceil( m_m.Advance( e, f.text ) );
			Put( bLeft ? x : x + flSlack, flBaseline, e, f.text, f.pinned, x );
			if ( !f.unit.empty() )
			{
				const float xu = x + std::ceil( m_m.Advance( e, f.pinned ) ) + ( f.bSpaced ? s.unit : 0.0f );
				Put( bLeft ? xu - flSlack : xu, flBaseline, Role::Unit, f.unit, f.unit, xu );
			}
		}
		void PutLabel( float x, float flBaseline, const std::string &s ) { Put( x, flBaseline, Role::Label, s, s, x ); }

		// Moves everything so the box starts at (pad, pad) and closes it.
		Layout Finish( float flPadX, float flPadY )
		{
			if ( box.x1 < box.x0 )
				return Layout{};
			// Outward to whole pixels, so the box is whole and no ink leaves it.
			const float x0 = std::floor( box.x0 ), y0 = std::floor( box.y0 );
			for ( Run &r : out.runs )
			{
				r.x += flPadX - x0;
				r.y += flPadY - y0;
			}
			if ( out.graph.W() > 0.0f )
				out.graph = { out.graph.x0 + flPadX - x0, out.graph.y0 + flPadY - y0, out.graph.x1 + flPadX - x0, out.graph.y1 + flPadY - y0 };
			out.w = std::ceil( box.x1 ) - x0 + 2.0f * flPadX;
			out.h = std::ceil( box.y1 ) - y0 + 2.0f * flPadY;
			return std::move( out );
		}

		Layout out;
		Rect box{ 1e9f, 1e9f, -1e9f, -1e9f };

	private:
		const Metrics &m_m;
	};

	// One line: every subject after the other. A short number leaves its room after
	// itself, so it stays next to its label; only the last one of a right-anchored
	// strip leaves it before, to touch the edge. `flPadX/Y`: the plate's padding, or
	// the outline's reach without a plate.
	template <typename Metrics>
	inline Layout LayOutStrip( const Metrics &m, const Content &c, float flSize, int nHoriz, float flPadX, float flPadY )
	{
		const Spacing s = Spacing::For( flSize );
		Builder<Metrics> b( m );
		const float flBase = b.CapH( Role::Number );
		float x = 0.0f;
		bool bFirst = true;
		auto NextGroup = [&]{ if ( !bFirst ) x += s.group; bFirst = false; };
		const Field *pLast = c.low.On() ? &c.low : c.fps.On() ? &c.fps : nullptr;
		for ( const Subject &sub : c.subjects )
			for ( const Field *f : { &sub.load, &sub.amount, &sub.power } )
				if ( f->On() )
					pLast = f;
		auto Left = [&]( const Field &f ) { return !( nHoriz == 2 && &f == pLast ); };

		if ( c.fps.On() )
		{
			NextGroup();
			b.PutField( x, flBase, Role::Number, c.fps, s, Left( c.fps ) );
			x += b.Width( Role::Number, c.fps, s );
		}
		if ( c.low.On() )
		{
			NextGroup();
			b.PutLabel( x, flBase, c.lowLabel );
			x += b.LabelWidth( c.lowLabel ) + s.label;
			b.PutField( x, flBase, Role::Value, c.low, s, Left( c.low ) );
			x += b.Width( Role::Value, c.low, s );
		}
		for ( const Subject &sub : c.subjects )
		{
			if ( !sub.load.On() && !sub.amount.On() && !sub.power.On() )
				continue;
			NextGroup();
			if ( !sub.bNoLabelInStrip )
			{
				b.PutLabel( x, flBase, sub.label );
				x += b.LabelWidth( sub.label ) + s.label;
			}
			bool bFirstField = true;
			for ( const Field *f : { &sub.load, &sub.amount, &sub.power } )
			{
				if ( !f->On() )
					continue;
				if ( !bFirstField )
					x += s.field;
				bFirstField = false;
				b.PutField( x, flBase, Role::Value, *f, s, Left( *f ) );
				x += b.Width( Role::Value, *f, s );
			}
		}
		return b.Finish( flPadX, flPadY );
	}

	// The panel: number and 1% low, the graph, then one row per subject with its
	// values in two right-bound columns.
	template <typename Metrics>
	inline Layout LayOutPanel( const Metrics &m, const Content &c, float flSize, int nHoriz, float flPadX, float flPadY )
	{
		const Spacing s = Spacing::For( flSize );
		Builder<Metrics> b( m );

		struct Row { std::string label; const Field *pLoad, *pAmount; };
		std::vector<Row> rows;
		const bool bLowInHead = c.low.On() && c.fps.On();
		if ( c.low.On() && !bLowInHead )
			rows.push_back( { c.lowLabel, nullptr, &c.low } );
		for ( const Subject &sub : c.subjects )
		{
			if ( sub.load.On() || sub.amount.On() )
				rows.push_back( { sub.label, sub.load.On() ? &sub.load : nullptr, sub.amount.On() ? &sub.amount : nullptr } );
			if ( sub.power.On() )
				rows.push_back( { "POWER", nullptr, &sub.power } );
		}

		// Two columns for the rows that have a load; a row with one value (memory) may
		// use the whole width, so its length does not push the columns apart.
		float flLabelW = 0, flLoadW = 0, flAmountW = 0, flWideW = 0;
		for ( const Row &r : rows )
		{
			flLabelW = std::max( flLabelW, b.LabelWidth( r.label ) );
			if ( r.pLoad )   flLoadW   = std::max( flLoadW,   b.Width( Role::Value, *r.pLoad, s ) );
			if ( r.pAmount )
			{
				float &fl = r.pLoad ? flAmountW : flWideW;
				fl = std::max( fl, b.Width( Role::Value, *r.pAmount, s ) );
			}
		}
		const float flColGap = flLoadW > 0 && flAmountW > 0 ? s.group : 0.0f;
		const float flRowsW = rows.empty() ? 0.0f : flLabelW + s.group + std::max( flLoadW + flColGap + flAmountW, flWideW );
		const float flFpsW = b.Width( Role::Number, c.fps, s );
		const float flLowW = bLowInHead ? b.LabelWidth( c.lowLabel ) + s.label + b.Width( Role::Value, c.low, s ) : 0.0f;
		const float flHeadGap = bLowInHead ? s.group : 0.0f;
		const float flW = std::max( { flRowsW, flFpsW + flHeadGap + flLowW, c.bGraph ? s.graphMinW : 0.0f } );

		float y = 0.0f;
		bool bAny = false;
		auto Block = [&]( float flGap ){ if ( bAny ) y += flGap; bAny = true; };

		if ( c.fps.On() )
		{
			Block( 0 );
			const float flBase = y + b.CapH( Role::Number );
			float xFps = 0.0f, xLow = flW - flLowW;              // left: number left, low right
			if ( nHoriz == 2 ) { xFps = flW - flFpsW; xLow = 0.0f; }
			if ( nHoriz == 1 )
			{
				xFps = std::floor( ( flW - flFpsW - flHeadGap - flLowW ) * 0.5f );
				xLow = xFps + flFpsW + flHeadGap;
			}
			b.PutField( xFps, flBase, Role::Number, c.fps, s, nHoriz != 2 );
			if ( bLowInHead )
			{
				b.PutLabel( xLow, flBase, c.lowLabel );
				b.PutField( xLow + b.LabelWidth( c.lowLabel ) + s.label, flBase, Role::Value, c.low, s, nHoriz != 0 );
			}
			y = flBase;
		}
		if ( c.bGraph )
		{
			Block( s.block );
			b.out.graph = { 0.0f, y, flW, y + s.graphH };
			b.Cover( 0.0f, y, flW, y + s.graphH );
			y += s.graphH;
		}
		bool bFirstRow = true;
		for ( const Row &r : rows )
		{
			Block( bFirstRow ? s.block : s.row );
			bFirstRow = false;
			y += b.CapH( Role::Value );
			b.PutLabel( 0.0f, y, r.label );
			if ( r.pAmount )
				b.PutField( flW - b.Width( Role::Value, *r.pAmount, s ), y, Role::Value, *r.pAmount, s );
			if ( r.pLoad )
				b.PutField( flW - flAmountW - flColGap - b.Width( Role::Value, *r.pLoad, s ), y, Role::Value, *r.pLoad, s );
		}
		return b.Finish( flPadX, flPadY );
	}

	// ---- the frame time graph ------------------------------------------------
	// The graph's full height, in ms: about twice the usual frame time, from a short
	// list and with room before it changes, so the scale holds still.
	inline float GraphCeiling( float flMedianMs, float flCurrent )
	{
		static constexpr float kSteps[] = { 2, 3, 4, 6, 8, 12, 16, 24, 33, 50, 66, 100, 133, 200, 266, 400 };
		if ( flMedianMs <= 0.0f )
			return flCurrent > 0.0f ? flCurrent : 33.0f;
		if ( flCurrent > 0.0f && flMedianMs < flCurrent * 0.70f && flMedianMs > flCurrent * 0.35f )
			return flCurrent;
		for ( float fl : kSteps )
			if ( fl >= flMedianMs * 1.6f )
				return fl;
		return kSteps[ std::size( kSteps ) - 1 ];
	}
}
