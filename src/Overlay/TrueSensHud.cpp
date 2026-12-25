// True Sens: the lasting hint at the top of the screen while a recording runs (D16), and the
// picture pair under it (D25): the left half a frozen crop of the middle of the game picture, the
// right half a live view of the same part built by the composite (FrameInfo_t::zoom, placed).
// Drawn by FpsDisplay.cpp into the HUD layer's background draw list (the layer is drawn
// over the game, under the Shell, and frame generation does not touch it), only while
// TrueSens_RecordingActive() (armed or recording). The text itself is the pure gamescope::truesens::HintLines().
// superdoc/features/true-sens.md, "Recording hint".
//
// Runs on the compositor thread inside the HUD's ImGui frame (its own context, which carries
// the whole font set of Fonts.h).

#include "TrueSens.h"

#include "Fonts.h"
#include "Palette.h"

#include "log.hpp"
#include "steamcompmgr.hpp"
#include "steamcompmgr_shared.hpp"
#include "rendervulkan.hpp"
#include "Zoom.h"
#include "SettingsOverlay.h"
#include "UI/Shell.h"

#include "imgui.h"
#include "imgui_internal.h"   // RegisterUserTexture / ImTextureDataQueueUpload (the box preview's precedent)

#include <algorithm>
#include <cfloat>
#include <string>

namespace gamescope
{
	// ---- the reference picture ---------------------------------------------------
	// One texture for the whole process, created by the first picture and reused by every later
	// one (a new picture is a sub-rectangle upload): nothing grows with the number of recordings.
	// Everything here runs on the compositor thread: the capture callback is called by paint_all.
	namespace
	{
		constexpr int kTexSide = 768; // fits a 1440p crop 1:1; a larger crop is reduced by a whole factor

		struct Reference
		{
			ImTextureData tex;
			ImGuiContext *pCtx = nullptr;   // the context the texture is registered in
			bool bShow = false;             // a picture is held and is drawn
			bool bPendingUpload = false;    // new pixels wait for the HUD context to queue them
			int nW = 0, nH = 0;             // the picture's size inside the texture
			uint64_t ulSeq = 0;             // the request a capture must answer to be accepted
			uint64_t ulGeneration = 0;
			// Which part of the game picture the frozen half shows, as fractions of the CAPTURED
			// picture: the live half asks the composite for exactly this part of its base texture.
			float flCenterFracX = 0.5f, flCenterFracY = 0.5f, flHeightFrac = (float)truesens::kReferenceHeightFraction;
			bool bFailureLogged = false;    // the "live view cannot be built" line, once per recording
		};

		// The live half: DrawHud decides each paint whether the pair is shown and leaves the rectangle
		// here for TrueSens_FillLiveRequest(), called later in the same paint_all(). Consumed (pending
		// reset) by the filler, so a paint where DrawHud did not run requests nothing.
		struct LiveRequest
		{
			bool bPending = false;
			truesens::PairRect pair;
			int nOutW = 0, nOutH = 0;
		};

		LiveRequest &Live()
		{
			static LiveRequest l;
			return l;
		}

		Reference &Ref()
		{
			static Reference r;
			return r;
		}

		void Deliver( uint64_t ulSeq, const uint8_t *pPixels, uint32_t uWidth, uint32_t uHeight, uint32_t uPitch,
		              uint64_t ulCaptureNs, const char *pszFailure )
		{
			Reference &r = Ref();
			if ( ulSeq != r.ulSeq || !TrueSens_RecordingActive() )
				return; // an answer to an older request, or the recording is already over
			if ( !pPixels )
			{
				TrueSens_LogScope().infof( "no reference picture: %s", pszFailure ? pszFailure : "unknown reason" );
				return;
			}
			const truesens::CropRect crop = truesens::ReferenceCrop( (int)uWidth, (int)uHeight );
			if ( !crop.ok )
			{
				TrueSens_LogScope().infof( "no reference picture: the captured picture is too small (%ux%u)", uWidth, uHeight );
				return;
			}
			const int f = truesens::ReferenceDownscale( crop.w, crop.h, kTexSide );
			const int nW = crop.w / f, nH = crop.h / f;
			r.flCenterFracX = ( (float)crop.x + (float)crop.w * 0.5f ) / (float)uWidth;
			r.flCenterFracY = ( (float)crop.y + (float)crop.h * 0.5f ) / (float)uHeight;
			r.flHeightFrac = (float)crop.h / (float)uHeight;

			if ( r.tex.Pixels == nullptr )
				r.tex.Create( ImTextureFormat_RGBA32, kTexSide, kTexSide );
			const int nPitch = r.tex.GetPitch();
			for ( int y = 0; y < nH; y++ )
			{
				uint8_t *pDst = (uint8_t *)r.tex.Pixels + (size_t)y * nPitch;
				for ( int x = 0; x < nW; x++ )
				{
					// Box average of f x f source pixels (B8G8R8A8 in memory, alpha unused).
					uint32_t uB = 0, uG = 0, uR = 0;
					for ( int sy = 0; sy < f; sy++ )
					{
						const uint8_t *pSrc = pPixels + (size_t)( crop.y + y * f + sy ) * uPitch + (size_t)( crop.x + x * f ) * 4;
						for ( int sx = 0; sx < f; sx++, pSrc += 4 )
						{
							uB += pSrc[ 0 ];
							uG += pSrc[ 1 ];
							uR += pSrc[ 2 ];
						}
					}
					const uint32_t uN = (uint32_t)( f * f );
					uint8_t ucR = (uint8_t)( uR / uN ), ucG = (uint8_t)( uG / uN ), ucB = (uint8_t)( uB / uN );
					// The HUD layer's inverted colour mode reads G == 0 as its own marker: never send it.
					if ( ucG == 0 && ( ucR || ucB ) )
						ucG = 1;
					uint8_t *pOut = pDst + (size_t)x * 4;
					pOut[ 0 ] = ucR;
					pOut[ 1 ] = ucG;
					pOut[ 2 ] = ucB;
					pOut[ 3 ] = 255;
				}
			}
			// One extra column and row that repeat the edge, so the filter at the picture's
			// edge never blends in the unused rest of the texture (the picture is sampled edge to
			// edge, so it lines up texel for texel with the live half).
			if ( nW < kTexSide )
				for ( int y = 0; y < nH; y++ )
				{
					uint8_t *pRow = (uint8_t *)r.tex.Pixels + (size_t)y * nPitch;
					memcpy( pRow + (size_t)nW * 4, pRow + (size_t)( nW - 1 ) * 4, 4 );
				}
			if ( nH < kTexSide )
				memcpy( (uint8_t *)r.tex.Pixels + (size_t)nH * nPitch, (uint8_t *)r.tex.Pixels + (size_t)( nH - 1 ) * nPitch,
				        (size_t)std::min( nW + 1, kTexSide ) * 4 );
			r.nW = nW;
			r.nH = nH;
			r.bPendingUpload = true;
			r.bShow = true;
			r.ulGeneration++;
			force_repaint(); // an idle client would not paint again by itself: the picture must reach the screen
			TrueSens_LogScope().infof( "reference picture: %dx%d (crop %dx%d at %d,%d of %ux%u, reduced x%d), capture took %.2f ms", nW, nH,
				crop.w, crop.h, crop.x, crop.y, uWidth, uHeight, f, (double)ulCaptureNs / 1e6 );
		}
	}

	void TrueSens_ReferenceClear()
	{
		Reference &r = Ref();
		r.ulSeq++; // a capture still on its way is no longer wanted
		if ( r.bShow )
			r.ulGeneration++;
		r.bShow = false;
		r.bPendingUpload = false;
		r.bFailureLogged = false;
		Live().bPending = false;
		g_nPlacedZoomFailure.store( 0, std::memory_order_relaxed ); // the next recording starts optimistic
	}

	// Taking the picture at the first click: clears the held picture but keeps the failure state the armed
	// phase already learned (sticky from arming through the recording; only arming/cancel/finish reset it).
	static void ReferenceClearKeepFailure()
	{
		const int nFailure = g_nPlacedZoomFailure.load( std::memory_order_relaxed );
		const bool bLogged = Ref().bFailureLogged;
		TrueSens_ReferenceClear();
		g_nPlacedZoomFailure.store( nFailure, std::memory_order_relaxed );
		Ref().bFailureLogged = bLogged;
	}

	void TrueSens_ReferenceRequest()
	{
		ReferenceClearKeepFailure();
		const uint64_t ulSeq = Ref().ulSeq;
		GamescopeScreenshotInfo info;
		info.eScreenshotType = GAMESCOPE_CONTROL_SCREENSHOT_TYPE_BASE_PLANE_ONLY; // the game alone: no Shell, no HUD
		info.pfnMemory = [ ulSeq ]( const uint8_t *pPixels, uint32_t uWidth, uint32_t uHeight, uint32_t uPitch,
		                             uint64_t ulCaptureNs, const char *pszFailure )
		{
			Deliver( ulSeq, pPixels, uWidth, uHeight, uPitch, ulCaptureNs, pszFailure );
		};
		CScreenshotManager::Get().TakeScreenshot( std::move( info ) );
	}

	uint64_t TrueSens_ReferenceGeneration()
	{
		return Ref().ulGeneration;
	}

	float TrueSens_DrawHud( ImDrawList *pDrawList, float flWidth, float flHeight, float flYOffset )
	{
		if ( !pDrawList || !TrueSens_RecordingActive() )
			return 0.0f;

		// The Shell (slab, rail, sheet) is open: draw nothing and ask for no live half. The Shell is a
		// translucent slab over this layer, so the plate and the pair would ghost through it, and a
		// click goes to the Shell, not to the recording. The recording and the held picture are
		// untouched; the next paint after the Shell is gone draws them again. The Launcher alone does
		// not hide them. Both reads are atomics, safe on the compositor thread.
		if ( SettingsOverlay_IsCapturingInput() && !ui::shell::LauncherOnlyActive() )
		{
			Live().bPending = false;
			return 0.0f;
		}

		const truesens::Phase phase = TrueSens_RecordingPhase();
		const truesens::HintText hint = truesens::HintLines( TrueSens_RecordingTarget(), phase );
		if ( hint.title.empty() )
			return 0.0f;

		palette::EnsureThemeLoaded(); // the HUD may run before the Shell ever has

		// One plate: what is recorded, what to do now, the three steps, and below them the pair (the
		// starting point beside the middle of the picture now) with a caption each.
		ImFont *pStrong = fonts::Get( fonts::Style::Section );
		ImFont *pText = fonts::Get( fonts::Style::Label );
		auto Width = []( ImFont *p, float flSize, const char *psz ) { return p->CalcTextSizeA( flSize, FLT_MAX, 0.0f, psz ).x; };

		// The same on every output (scale 1 = 1080p); never wider than the output.
		float s = std::clamp( flHeight / 1080.0f, 0.75f, 4.0f );
		constexpr float kPadX = 14.0f, kStepGap = 20.0f, kBadge = 20.0f, kBadgeGap = 7.0f;
		float flStepsW = kStepGap * 2.0f;
		for ( const char *psz : truesens::kRecordingSteps )
			flStepsW += kBadge + kBadgeGap + Width( pText, 13.0f, psz );
		float flInner = std::max( { flStepsW, Width( pStrong, 13.0f, hint.title.c_str() ), Width( pText, 16.5f, hint.action.c_str() ) } );
		if ( ( flInner + 2.0f * kPadX ) * s > flWidth * 0.9f )
			s = flWidth * 0.9f / ( flInner + 2.0f * kPadX );

		// Everything is placed first: the plate goes behind all of it.
		const float flTop = flHeight * 0.025f + flYOffset;
		const float flTitleY = flTop + 12.0f * s, flActionY = flTitleY + 19.0f * s, flStepsY = flActionY + 32.0f * s;
		const float flPairY = flStepsY + ( kBadge + 10.0f ) * s;

		// What the pair shows (truesens::LookFor). The live half is drawn by the COMPOSITE under this
		// layer, so the plate leaves a hole there.
		Live().bPending = false;
		Reference &r = Ref();
		const int nFailure = g_nPlacedZoomFailure.load( std::memory_order_relaxed );
		const truesens::PairLook look = truesens::LookFor( phase, r.bShow && r.nW > 0 && r.nH > 0, nFailure != 0 || Zoom_IsActive() );
		// ReferencePair() keeps 8 units between what is above it and the pair, and clear of the centre.
		const truesens::PairRect pr = look == truesens::PairLook::Nothing ? truesens::PairRect{}
			: truesens::ReferencePair( (int)flWidth, (int)flHeight, flPairY - 8.0f * s, s );
		const bool bPair = pr.ok && look != truesens::PairLook::FrozenAlone;
		const bool bShowFrozen = pr.ok && look != truesens::PairLook::LiveOnly;
		const float S = (float)pr.side;
		const float flCx = flWidth * 0.5f;
		if ( pr.ok )
			flInner = std::max( flInner, S * ( bPair ? 2.0f : 1.0f ) / s );

		const ImVec2 p0( flCx - ( flInner * 0.5f + kPadX ) * s, flTop );
		const ImVec2 p1( flCx + ( flInner * 0.5f + kPadX ) * s, pr.ok ? pr.y + S + ( 6.0f + 18.0f + 9.0f ) * s : flPairY );
		if ( p0.x < 0.0f || p1.y > flHeight )
			return 0.0f;

		const ImVec2 q0( bPair ? (float)pr.x : (float)truesens::ReferenceSingleX( (int)flWidth, pr.side ), (float)pr.y );
		const ImVec2 q1( q0.x + S, q0.y + S );

		// The plate, drawn in the four parts around the hole of the live half.
		constexpr ImU32 kPlate = IM_COL32( 8, 12, 18, 224 );
		const float flRound = 8.0f * s;   // the outer corners of the pair
		auto Plate = [ & ]( ImVec2 a, ImVec2 b )
		{
			if ( b.x <= a.x || b.y <= a.y )
				return;
			pDrawList->PushClipRect( a, b );
			pDrawList->AddRectFilled( p0, p1, kPlate, 14.0f * s );
			pDrawList->PopClipRect();
		};
		if ( bPair )
		{
			const float flHoleX1 = q1.x + S;
			Plate( p0, ImVec2( p1.x, q0.y ) );
			Plate( ImVec2( p0.x, q0.y ), ImVec2( q1.x, q1.y ) );
			Plate( ImVec2( flHoleX1, q0.y ), ImVec2( p1.x, q1.y ) );
			Plate( ImVec2( p0.x, q1.y ), p1 );
		}
		else
			Plate( p0, p1 );
		pDrawList->AddRect( p0, p1, palette::Text( 0.14f ), 14.0f * s, 0, std::max( 1.0f, s ) );

		auto Centred = [ & ]( ImFont *pFont, float flSize, float flX, float flY, ImU32 uCol, const char *psz )
		{
			pDrawList->AddText( pFont, flSize, ImVec2( floorf( flX - Width( pFont, flSize, psz ) * 0.5f ), floorf( flY ) ), uCol, psz );
		};
		Centred( pStrong, 13.0f * s, flCx, flTitleY + 2.0f * s, palette::kAccentText, hint.title.c_str() );
		Centred( pText, 16.5f * s, flCx, flActionY + 2.0f * s, palette::Text( 1.0f ), hint.action.c_str() );

		// The steps: done ones ticked, the current one filled.
		const int nStep = phase == truesens::Phase::Armed ? 0 : phase == truesens::Phase::Recording ? 1 : 2;
		float x = flCx - flStepsW * 0.5f * s;
		for ( int i = 0; i < 3; i++ )
		{
			const float flR = kBadge * 0.5f * s;
			const ImVec2 c( x + flR, flStepsY + flR );
			if ( i < nStep )
			{
				pDrawList->AddCircle( c, flR - 0.75f * s, palette::Accent( 1.0f ), 0, 1.5f * s );
				const ImVec2 tick[] = { { c.x - 4.0f * s, c.y }, { c.x - 1.0f * s, c.y + 3.0f * s }, { c.x + 4.0f * s, c.y - 3.0f * s } };
				pDrawList->AddPolyline( tick, 3, palette::Accent( 1.0f ), 0, 1.8f * s );
			}
			else
			{
				pDrawList->AddCircleFilled( c, flR, i == nStep ? palette::Accent( 1.0f ) : palette::Text( 0.12f ) );
				const char sz[] = { char( '1' + i ), 0 };
				Centred( pStrong, 12.0f * s, c.x, c.y - 7.0f * s, i == nStep ? IM_COL32( 8, 12, 18, 255 ) : palette::Text( 1.0f ), sz );
			}
			x += ( kBadge + kBadgeGap ) * s;
			pDrawList->AddText( pText, 13.0f * s, ImVec2( floorf( x ), floorf( c.y - 7.5f * s ) ), palette::Text( i == nStep ? 1.0f : 0.72f ), truesens::kRecordingSteps[ i ] );
			x += Width( pText, 13.0f * s, truesens::kRecordingSteps[ i ] ) + kStepGap * s;
		}

		if ( !pr.ok )
			return p1.y;

		if ( nFailure != 0 && phase == truesens::Phase::Recording && !r.bFailureLogged )
		{
			r.bFailureLogged = true;
			TrueSens_LogScope().infof( "live view not built (%s): showing the frozen picture alone",
				nFailure == 2 ? "no free layer slot" : "no usable base picture (HDR, YCbCr or none) or no texture" );
		}

		const ImDrawFlags nLeftCorners = bPair ? ImDrawFlags_RoundCornersLeft : ImDrawFlags_RoundCornersAll;
		if ( bPair )
		{
			// The live half is a plain square of the composite under this layer: the plate covers its
			// outer corners. Clipped to the corner, so only the arc is a soft edge.
			const float flX = q1.x + S;
			for ( const float flSign : { -1.0f, 1.0f } )   // top, bottom
			{
				const float flY = flSign < 0.0f ? q0.y : q1.y;
				pDrawList->PushClipRect( ImVec2( flX - flRound, ImMin( flY, flY - flSign * flRound ) ),
				                         ImVec2( flX, ImMax( flY, flY - flSign * flRound ) ) );
				// The filler wants the points clockwise, so the top corner runs the other way round.
				const ImVec2 vC( flX - flRound, flY - flSign * flRound );
				pDrawList->PathLineTo( ImVec2( flX + 2.0f, flY + flSign * 2.0f ) );
				if ( flSign > 0.0f )
				{
					pDrawList->PathLineTo( ImVec2( vC.x, flY + 2.0f ) );
					pDrawList->PathArcTo( vC, flRound, IM_PI * 0.5f, 0.0f );
					pDrawList->PathLineTo( ImVec2( flX + 2.0f, vC.y ) );
				}
				else
				{
					pDrawList->PathLineTo( ImVec2( flX + 2.0f, vC.y ) );
					pDrawList->PathArcTo( vC, flRound, 0.0f, -IM_PI * 0.5f );
					pDrawList->PathLineTo( ImVec2( vC.x, flY - 2.0f ) );
				}
				pDrawList->PathFillConcave( kPlate );
				pDrawList->PopClipRect();
			}
		}
		if ( bShowFrozen )
		{
			ImGuiContext *pCtx = ImGui::GetCurrentContext();
			if ( r.pCtx != pCtx )
			{
				ImGui::RegisterUserTexture( &r.tex );
				r.pCtx = pCtx;
			}
			if ( r.bPendingUpload )
			{
				r.tex.UseColors = true;
				ImTextureDataQueueUpload( &r.tex, 0, 0, std::min( r.nW + 1, kTexSide ), std::min( r.nH + 1, kTexSide ) );
				r.bPendingUpload = false;
			}
			// Edge to edge when the texture has room for the repeated edge texel; else half a texel in.
			const float flIn = ( r.nW < kTexSide && r.nH < kTexSide ) ? 0.0f : 0.5f;
			const ImVec2 uv0( flIn / kTexSide, flIn / kTexSide );
			const ImVec2 uv1( ( r.nW - flIn ) / kTexSide, ( r.nH - flIn ) / kTexSide );
			pDrawList->AddImageRounded( r.tex.GetTexRef(), q0, q1, uv0, uv1, IM_COL32_WHITE, flRound, nLeftCorners );
		}
		else
		{
			pDrawList->AddRectFilled( q0, q1, palette::Text( 0.05f ), flRound, nLeftCorners );
			Centred( pText, S * 0.052f, q0.x + S * 0.5f, q0.y + S * 0.47f, palette::Text( 0.62f ), "Appears with your first click" );
		}

		// The spot the player aimed at, on each picture: white on a dark edge, so any picture reads.
		const float u = S / 270.0f;
		for ( int nHalf = bShowFrozen ? 0 : 1; nHalf < ( bPair ? 2 : 1 ); nHalf++ )
		{
			const ImVec2 c( q0.x + S * ( 0.5f + (float)nHalf ), q0.y + S * 0.5f );
			for ( const auto &[ uCol, w ] : { std::pair{ IM_COL32( 0, 0, 0, 166 ), 3.5f * u }, { IM_COL32_WHITE, 1.5f * u } } )
			{
				pDrawList->AddCircle( c, 9.0f * u, uCol, 0, w );
				pDrawList->AddCircleFilled( c, w * 0.9f, uCol );
			}
		}

		const float flCaptionY = q1.y + 8.0f * s;
		Centred( pText, 13.0f * s, q0.x + S * 0.5f, flCaptionY, palette::Text( 0.72f ), "Starting point" );
		if ( bPair )
		{
			pDrawList->AddRectFilled( ImVec2( q1.x - u, q0.y ), ImVec2( q1.x + u, q1.y ), IM_COL32( 8, 12, 18, 230 ) );
			std::string sNow = "Now";
			if ( phase == truesens::Phase::Recording )
				sNow += ", " + truesens::FormatFixed( truesens::CmFromInches( truesens::InchesFromCounts(
					TrueSens_RecordingNet(), TrueSens_GetDpi() ) ), 1 ) + " cm moved";
			Centred( pText, 13.0f * s, q1.x + S * 0.5f, flCaptionY, palette::Text( 0.72f ), sNow.c_str() );
			Live().bPending = true;
			Live().pair = pr;
			Live().nOutW = (int)flWidth;
			Live().nOutH = (int)flHeight;
		}
		return p1.y;
	}

	void TrueSens_FillLiveRequest( FrameInfo_t *pFrameInfo )
	{
		LiveRequest &l = Live();
		if ( !l.bPending )
			return;
		l.bPending = false;
		const Reference &r = Ref();
		// The slot is the user's Zoom's when it is active; the two cannot meet (a recording refuses
		// Zoom and Zoom spoils it), so this is only a guard.
		if ( !l.pair.ok || pFrameInfo->zoom.bActive )
			return;
		FrameInfo_t::Zoom_t &z = pFrameInfo->zoom;
		z = FrameInfo_t::Zoom_t{};
		z.bActive = true;
		z.bPlaced = true;
		z.flPlaceX = (float)( l.pair.x + l.pair.side );
		z.flPlaceY = (float)l.pair.y;
		z.flPlaceW = (float)l.pair.side;
		z.flPlaceH = (float)l.pair.side;
		// Source part: the frozen crop's own when held; before it arrives, the crop it will have
		// (same helper on the output size, which the base-plane capture has), so nothing shifts.
		z.flSrcCenterX = r.flCenterFracX;
		z.flSrcCenterY = r.flCenterFracY;
		z.flSrcHeightFrac = r.flHeightFrac;
		if ( !r.bShow )
		{
			const truesens::CropRect crop = truesens::ReferenceCrop( l.nOutW, l.nOutH );
			if ( crop.ok )
			{
				z.flSrcCenterX = ( (float)crop.x + (float)crop.w * 0.5f ) / (float)l.nOutW;
				z.flSrcCenterY = ( (float)crop.y + (float)crop.h * 0.5f ) / (float)l.nOutH;
				z.flSrcHeightFrac = (float)crop.h / (float)l.nOutH;
			}
			else
			{
				z.flSrcCenterX = z.flSrcCenterY = 0.5f;
				z.flSrcHeightFrac = (float)truesens::kReferenceHeightFraction;
			}
		}
		z.flAlpha = 1.0f;
		z.flSharpen = 0.0f;
		// The projection samples the base layer, so the base must be IN the composite (as for Zoom).
		pFrameInfo->bNeedsDestinationBlend = true;
	}
}
