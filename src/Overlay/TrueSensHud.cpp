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
#include "UI/Colors.h"
#include "UI/Kit.h"
#include "UI/Shell.h"
#include "UI/Tokens.h"

#include "imgui.h"
#include "imgui_internal.h"   // RegisterUserTexture / ImTextureDataQueueUpload (the box preview's precedent)

#include <algorithm>
#include <cmath>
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

		// What stands below the text (truesens::LookFor decides): the pair, the frozen picture alone, nothing.
		Live().bPending = false;
		Reference &r = Ref();
		const truesens::Phase phase = TrueSens_RecordingPhase();
		const int nFailure = g_nPlacedZoomFailure.load( std::memory_order_relaxed );
		const truesens::PairLook look = truesens::LookFor( phase, r.bShow && r.nW > 0 && r.nH > 0, nFailure != 0 || Zoom_IsActive() );
		const bool bPair = look == truesens::PairLook::Pair || look == truesens::PairLook::LiveOnly;
		const bool bShowFrozen = look == truesens::PairLook::Pair || look == truesens::PairLook::FrozenAlone;

		const truesens::HintText hint = truesens::HintLines( TrueSens_RecordingTarget(), phase, bPair );
		if ( hint.title.empty() )
			return 0.0f;

		palette::EnsureThemeLoaded(); // the HUD may run before the Shell ever has

		using ui::kit::Text;
		using ui::kit::TextWidth;
		using ui::Family;
		using ui::Role;
		using ui::Col;
		constexpr ui::TypeSpec kTitle{ Family::Sans, 500, 13.0f, 13.0f, 0.0f }, kAction{ Family::Sans, 400, 16.5f, 16.5f, 0.0f },
			kStep{ Family::Sans, 400, 13.0f, 13.0f, 0.0f }, kNumber{ Family::Sans, 500, 12.0f, 12.0f, 0.0f };
		static constexpr const char *kSteps[ 3 ] = { "Aim, left click", "Turn around once", "Left click again" };
		constexpr float kPadX = 14.0f, kPadY = 12.0f, kPairY = 93.0f;   // kPairY: from the plate's top to the pictures

		// Everything is written for 1080 lines. A narrow window shrinks the whole plate.
		float z = std::clamp( flHeight / 1080.0f, 0.75f, 4.0f ), flActionW = 0.0f, flStepsW = 0.0f, flStepW[ 3 ] = {}, flInner = 0.0f;
		const auto PxOf = [ & ]( const ui::TypeSpec &t ) { return fonts::RasterSize( t.flSize * z * ui::kEmToFont ); };
		for ( int nTry = 0; nTry < 2; nTry++ )
		{
			flActionW = TextWidth( kAction, PxOf( kAction ), hint.action.c_str() );
			flStepsW = 40.0f * z;
			for ( int i = 0; i < 3; i++ )
				flStepsW += 27.0f * z + ( flStepW[ i ] = TextWidth( kStep, PxOf( kStep ), kSteps[ i ] ) );
			flInner = std::max( flActionW, flStepsW );
			const float flMax = flWidth * 0.94f - 2.0f * kPadX * z;
			if ( flInner <= flMax || flMax <= 0.0f )
				break;
			z *= flMax / flInner;
		}

		const float flTop = std::round( flHeight * 0.025f + flYOffset ), flCx = std::round( flWidth * 0.5f ), flEdge = std::max( 1.0f, z );
		truesens::PairRect pr;
		if ( look != truesens::PairLook::Nothing )
			pr = truesens::ReferencePair( (int)flWidth, (int)flHeight, flTop + ( kPairY - 8.0f ) * z, z );   // that one adds its own gap of 8
		const float S = pr.ok ? (float)pr.side : 0.0f, flPics = pr.ok ? ( bPair ? 2.0f : 1.0f ) * S : 0.0f;
		const float flHalfW = std::round( std::max( flInner, flPics ) * 0.5f + kPadX * z );
		const float flBottom = std::round( pr.ok ? (float)pr.y + S + 35.0f * z : flTop + ( kPairY + 2.0f ) * z );
		const ImVec2 p0( flCx - flHalfW, flTop ), p1( flCx + flHalfW, flBottom );
		if ( p1.y > flHeight )
			return 0.0f;
		const float flLeft = bPair ? (float)pr.x : (float)truesens::ReferenceSingleX( (int)flWidth, pr.side ), flPicY = (float)pr.y;
		// The live half is drawn by the COMPOSITE under this layer, so the plate has a hole there.
		const bool bHole = pr.ok && bPair;
		const ImVec2 h0( flLeft + S, flPicY ), h1( flLeft + 2.0f * S, flPicY + S );

		// The composite blends in linear light: the exponent gives .88 of the design its look (HudStyles.cpp).
		const ImU32 uPlate = IM_COL32( 8, 12, 18, (int)( ( 1.0f - std::pow( 1.0f - 0.88f, 2.2f ) ) * 255.0f + 0.5f ) );
		const float flRound = 14.0f * z;
		if ( !bHole )
			pDrawList->AddRectFilled( p0, p1, uPlate, flRound );
		else
		{
			const ImDrawListFlags nFlags = pDrawList->Flags;
			pDrawList->AddRectFilled( p0, ImVec2( p1.x, h0.y ), uPlate, flRound, ImDrawFlags_RoundCornersTop );
			pDrawList->AddRectFilled( ImVec2( p0.x, h1.y ), p1, uPlate, flRound, ImDrawFlags_RoundCornersBottom );
			pDrawList->Flags &= ~ImDrawListFlags_AntiAliasedFill;   // whole pixels, no seams
			pDrawList->AddRectFilled( ImVec2( p0.x, h0.y ), ImVec2( h0.x, h1.y ), uPlate );
			pDrawList->AddRectFilled( ImVec2( h1.x, h0.y ), ImVec2( p1.x, h1.y ), uPlate );
			pDrawList->Flags = nFlags;
		}
		pDrawList->AddRect( p0, p1, Col( Role::Rim ), flRound, 0, flEdge );

		// Text of a line that is `h` units high and starts `y` units below the plate's top.
		const auto Line = [ & ]( float x, float flY, float h, const ui::TypeSpec &t, ImU32 col, const char *psz )
		{
			const float flPx = PxOf( t );
			Text( pDrawList, ImVec2( x, std::round( flY + ( h * z - flPx ) * 0.5f ) ), t, flPx, col, psz );
		};
		const auto Centred = [ & ]( float x, float flY, float h, const ui::TypeSpec &t, ImU32 col, const char *psz )
		{
			Line( std::round( x - TextWidth( t, PxOf( t ), psz ) * 0.5f ), flY, h, t, col, psz );
		};
		const ImU32 c1 = Col( Role::OnPane ), c2 = Col( Role::OnPane2 );
		Centred( flCx, flTop + kPadY * z, 18.0f, kTitle, ui::Accent( 1.0f ), hint.title.c_str() );
		Centred( flCx, flTop + 31.0f * z, 23.0f, kAction, c1, hint.action.c_str() );

		// The three steps: done ones ticked, the current one filled.
		const int nNow = phase == truesens::Phase::Armed ? 0 : 1;
		float x = flCx - flStepsW * 0.5f;
		for ( int i = 0; i < 3; i++ )
		{
			const float flY = flTop + 63.0f * z;
			const ImVec2 c( x + 10.0f * z, flY + 10.0f * z );
			if ( i < nNow )
			{
				pDrawList->AddCircle( c, 9.25f * z, ui::Accent( 1.0f ), 0, 1.5f * z );
				const ImVec2 aTick[] = { { c.x - 4.0f * z, c.y }, { c.x - 1.0f * z, c.y + 3.0f * z }, { c.x + 4.0f * z, c.y - 3.0f * z } };
				pDrawList->AddPolyline( aTick, 3, ui::Accent( 1.0f ), 0, 1.8f * z );
			}
			else
			{
				pDrawList->AddCircleFilled( c, 10.0f * z, i == nNow ? ui::Accent( 1.0f ) : palette::White( 0.12f ) );
				const char sz[ 2 ] = { (char)( '1' + i ), 0 };
				Centred( c.x, flY, 20.0f, kNumber, i == nNow ? Col( Role::Ink ) : c1, sz );
			}
			Line( x + 27.0f * z, flY, 20.0f, kStep, i == nNow ? c1 : c2, kSteps[ i ] );
			x += 47.0f * z + flStepW[ i ];
		}
		if ( !pr.ok )
			return p1.y;

		if ( nFailure != 0 && phase == truesens::Phase::Recording && !r.bFailureLogged )
		{
			r.bFailureLogged = true;
			TrueSens_LogScope().infof( "live view not built (%s): showing the frozen picture alone",
				nFailure == 2 ? "no free layer slot" : "no usable base picture (HDR, YCbCr or none) or no texture" );
		}

		// The pictures, 2x: the starting point, frozen, and the middle of the game now.
		const ImVec2 q0( flLeft, flPicY ), q1( flLeft + S, flPicY + S );
		const float flPicRound = 8.0f * z;
		const ImDrawFlags nLeftCorners = bPair ? ImDrawFlags_RoundCornersLeft : ImDrawFlags_RoundCornersAll;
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
			pDrawList->AddImageRounded( r.tex.GetTexRef(), q0, q1, uv0, uv1, IM_COL32_WHITE, flPicRound, nLeftCorners );
		}
		else
		{
			pDrawList->AddRectFilled( q0, q1, palette::White( 0.05f ), flPicRound, nLeftCorners );
			Centred( ( q0.x + q1.x ) * 0.5f, flPicY + S * 0.5f - 10.0f * z, 20.0f, kStep, palette::White( 0.62f ), "Appears with your first click" );
		}
		if ( bPair )
		{
			// The round corners of the live half are drawn over it, in the plate's colour.
			for ( const float flSide : { -1.0f, 1.0f } )
			{
				const ImVec2 vCorner( h1.x, flSide < 0.0f ? h0.y : h1.y ), c( vCorner.x - flPicRound, vCorner.y - flSide * flPicRound );
				pDrawList->PathLineTo( vCorner );
				if ( flSide < 0.0f )
					pDrawList->PathArcTo( c, flPicRound, 0.0f, -IM_PI * 0.5f );
				else
					pDrawList->PathArcTo( c, flPicRound, IM_PI * 0.5f, 0.0f );
				pDrawList->PathFillConcave( uPlate );
			}
			pDrawList->AddRectFilled( ImVec2( h0.x - flEdge, h0.y ), ImVec2( h0.x + flEdge, h1.y ), IM_COL32( 8, 12, 18, 250 ) );
		}

		// The spot the player aimed at: a ring and a dot, white with a dark edge, so any picture reads.
		for ( int nHalf = bShowFrozen ? 0 : 1; nHalf < ( bPair ? 2 : 1 ); nHalf++ )
		{
			const ImVec2 c( flLeft + S * ( 0.5f + (float)nHalf ), flPicY + S * 0.5f );
			for ( const auto &[ col, w ] : { std::pair{ IM_COL32( 0, 0, 0, 166 ), 3.5f }, std::pair{ IM_COL32_WHITE, 1.5f } } )
			{
				pDrawList->AddCircle( c, 9.0f * z, col, 0, w * z );
				pDrawList->AddCircleFilled( c, w * 0.9f * z, col );
			}
		}

		const float flCapY = flPicY + S + 6.0f * z;
		Centred( flLeft + S * 0.5f, flCapY, 20.0f, kStep, c2, "Starting point" );
		if ( bPair )
		{
			std::string sNow = "Now";
			if ( phase != truesens::Phase::Armed )
				sNow += ", " + truesens::FormatFixed( truesens::CmFromInches( TrueSens_RecordingNet() / std::max( 1, TrueSens_GetDpi() ) ), 1 ) + " cm moved";
			Centred( flLeft + S * 1.5f, flCapY, 20.0f, kStep, c2, sNow.c_str() );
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
