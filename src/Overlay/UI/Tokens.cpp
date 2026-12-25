#include "Tokens.h"

#include <atomic>

namespace gamescope::ui
{
	namespace
	{
		// The kit's single copy of display_scale. Seeded from
		// palette::g_LiveTheme by the shell once per frame (P2); defaults to
		// 1.0 so every pure consumer -- and every unit test -- has a sane value
		// without the overlay ever having started.
		float s_flScale = 1.0f;
	}

	void SetScale( float flScale )
	{
		// ConfigSchema.h pins display_scale to 0.5..2.0 and AutoScaleFor() gives
		// 1..2 on top of it; clamping here rather than trusting the caller keeps
		// a corrupt config out of the geometry instead of turning it into a
		// zero-height row.
		s_flScale = std::clamp( flScale, 0.5f, 4.0f );
	}

	float Scale() { return s_flScale; }

	namespace { bool s_bCompact = false; }
	void SetCompact( bool bCompact ) { s_bCompact = bCompact; }
	bool Compact() { return s_bCompact; }

	const TypeSpec &Type( TypeRole eRole )
	{
		// Nothing is smaller than 12.5 px at 1080p.
		static constexpr TypeSpec kTable[ (int)TypeRole::Count ] = {
			/* Label         */ { Family::Sans, 400, 15.5f, 14.0f,  0.0f },
			/* Value         */ { Family::Sans, 500, 15.5f, 14.0f,  0.0f, true },
			/* SideLabel     */ { Family::Sans, 400, 14.5f, 13.5f,  0.0f },
			/* SideValue     */ { Family::Sans, 500, 14.5f, 13.5f,  0.0f, true },
			/* Fact          */ { Family::Sans, 400, 15.5f, 14.0f,  0.0f, true },
			/* Tag           */ { Family::Sans, 400, 13.0f, 13.0f,  0.0f, true },
			/* Brief         */ { Family::Sans, 400, 13.0f, 12.5f,  0.0f },
			/* Body          */ { Family::Sans, 400, 15.0f, 13.5f,  0.0f },
			/* Meta          */ { Family::Sans, 400, 13.0f, 12.5f,  0.0f },
			/* Code          */ { Family::Mono, 500, 13.5f, 12.5f,  0.0f },
			/* Key           */ { Family::Mono, 400, 12.5f, 12.5f,  0.0f },
			/* Control       */ { Family::Sans, 400, 13.5f, 13.5f,  0.0f },
			/* ControlStrong */ { Family::Sans, 500, 13.5f, 13.5f,  0.0f },
			/* Chip          */ { Family::Sans, 400, 13.0f, 13.0f,  0.0f },
			/* Group         */ { Family::Sans, 500, 17.0f, 15.0f, -0.012f },
			/* RailGroup     */ { Family::Sans, 500, 16.0f, 14.0f,  0.0f },
			/* Area          */ { Family::Sans, 400, 15.0f, 13.5f,  0.0f },
			/* AreaOpen      */ { Family::Sans, 500, 15.0f, 13.5f,  0.0f },
			/* Sentence      */ { Family::Sans, 400, 15.0f, 13.0f,  0.0f },
			/* Bar           */ { Family::Sans, 400, 14.5f, 13.5f,  0.0f },
			/* BarStrong     */ { Family::Sans, 500, 14.5f, 13.5f,  0.0f, true },
			/* Name          */ { Family::Sans, 600, 19.0f, 16.5f, -0.022f },
			/* Display       */ { Family::Sans, 500, 28.0f, 23.0f, -0.024f },
			/* Setting       */ { Family::Sans, 500, 20.0f, 18.0f, -0.016f },
			/* Hero          */ { Family::Sans, 500, 22.0f, 20.0f, -0.020f, true },
			/* HeroWord      */ { Family::Sans, 500, 17.0f, 15.0f, -0.020f },
			/* Dialog        */ { Family::Sans, 500, 21.0f, 21.0f, -0.016f },
			/* Query         */ { Family::Sans, 400, 23.0f, 23.0f, -0.015f },
			/* Number        */ { Family::Sans, 500, 72.0f, 52.0f, -0.040f, true },
			/* NumberSmall   */ { Family::Sans, 500, 52.0f, 40.0f, -0.040f, true },
			/* Title         */ { Family::Sans, 500, 14.0f, 13.5f,  0.0f },
			/* Section       */ { Family::Sans, 500, 13.0f, 12.5f,  0.0f },
		};
		return kTable[ (int)eRole ];
	}

	namespace
	{
		std::atomic<Animations> s_eAnimations{ Animations::Full };   // written by the console thread too
	}

	void       SetAnimations( Animations e ) { s_eAnimations.store( e, std::memory_order_relaxed ); }
	Animations GetAnimations() { return s_eAnimations.load( std::memory_order_relaxed ); }

	const char *AnimationsId( Animations e )
	{
		return e == Animations::Off ? "off" : e == Animations::Reduced ? "reduced" : "full";
	}

	Animations AnimationsFromId( std::string_view s )
	{
		return s == "off" ? Animations::Off : s == "reduced" ? Animations::Reduced : Animations::Full;
	}

	float MotionDuration( float flSeconds, Motion eMotion )
	{
		switch ( GetAnimations() )
		{
			case Animations::Off:     return 0.0f;
			case Animations::Reduced: return eMotion == Motion::Fade ? std::min( flSeconds, tok::kDurState ) : 0.0f;
			default:                  return flSeconds;
		}
	}

	float Approach( float flCurrent, float flTarget, float flDurationSeconds, float flDeltaTime, Motion eMotion )
	{
		flDurationSeconds = MotionDuration( flDurationSeconds, eMotion );
		if ( flDurationSeconds <= 0.0f || flDeltaTime <= 0.0f )
			return flTarget;

		// Advance the 0..1 progress by dt/duration and ease it. Framed as a
		// per-frame exponential approach so it is stable at any frame rate --
		// a fixed per-frame lerp constant (the usual mistake) makes a 240 Hz
		// overlay animate four times faster than a 60 Hz one.
		const float t = std::clamp( flDeltaTime / flDurationSeconds, 0.0f, 1.0f );
		return flCurrent + ( flTarget - flCurrent ) * Ease( t );
	}
}
