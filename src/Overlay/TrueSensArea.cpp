// The True Sens settings area (id `system.true_sens`, INPUT group, after Null
// binds) -- see TrueSens.h for the core it drives and
// superdoc/features/true-sens.md ("The area") for the rows and the wording
// decisions. No pixel, colour or ImGui call lives here: every row is declared
// through ui::Area, the shell draws it.
//
// Everything here runs on the compositor thread (the Shell's draw thread), the
// thread TrueSens_*() expects; `overlay_e2_set/get` reach the getters and
// setters from the console thread like every other area's bindings do.
#include "TrueSens.h"

#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

#include "SettingsOverlay.h"
#include "UI/Registry.h"

namespace gamescope
{
	namespace
	{
		using truesens::Target;

		// What the calculator's text field last refused, shown beside the field
		// until a valid entry replaces it. A file-static string of this area: the
		// field is a Text row (D17), and Entry::Validate() is stored by the
		// registry but never consulted by the shell, so the setter has to do the
		// rejecting and this is where its message lives.
		std::string s_sIngameError;
		// TrueSens_IngameGeneration() when the error was raised: the stored value
		// changed since (a recording replaced it, a valid entry set it) means the
		// warning is stale and is not shown, so it never sits beside a valid field.
		uint64_t s_ulIngameErrorGen = 0;

		constexpr const char *kBadIngame = "Enter a number above 0";

		// ---- the calculator's text field (D17) --------------------------------

		// "0.35" and "0,35" are the same number (the player types in their own
		// locale). The whole string must be a positive, finite number; anything
		// else is nullopt. The upper bound only keeps a typo like 1e30 out of a
		// float.
		std::optional<double> ParseIngame( const std::string &sIn )
		{
			std::string s;
			for ( char c : sIn )
			{
				if ( c == ' ' || c == '\t' )
					continue;
				s += ( c == ',' ) ? '.' : c;
			}
			if ( s.empty() )
				return std::nullopt;
			char *pEnd = nullptr;
			const double d = std::strtod( s.c_str(), &pEnd );
			if ( pEnd == s.c_str() || *pEnd != '\0' )
				return std::nullopt;
			if ( !truesens::IsPositive( d ) || d > 1.0e6 )
				return std::nullopt;
			return d;
		}

		std::string ValidateIngame( const std::string &s )
		{
			// An empty field means "unset" and is allowed (it clears the value).
			if ( s.empty() )
				return {};
			return ParseIngame( s ) ? std::string() : std::string( kBadIngame );
		}

		std::string IngameText()
		{
			const float fl = TrueSens_GetIngameSens();
			if ( !( fl > 0.0f ) )
				return {};
			return truesens::FormatTrimmed( fl );
		}

		void SetIngameText( const std::string &s )
		{
			if ( s.empty() )
			{
				TrueSens_SetIngameSens( 0.0f );
				s_sIngameError.clear();
				return;
			}
			const std::optional<double> d = ParseIngame( s );
			if ( !d )
			{
				s_sIngameError = kBadIngame;
				s_ulIngameErrorGen = TrueSens_IngameGeneration();
				return; // the stored value is unchanged
			}
			s_sIngameError.clear();
			TrueSens_SetIngameSens( (float)*d );
		}

		std::string IngameStatus()
		{
			return s_ulIngameErrorGen == TrueSens_IngameGeneration() ? s_sIngameError : std::string();
		}

		// ---- read-only lines -----------------------------------------------------

		truesens::Standing Now()
		{
			truesens::Standing s;
			s.bRecording = TrueSens_RecordingActive();
			s.bHigh = TrueSens_GetUseHigh();
			s.bEnabled = TrueSens_GetEnabled();
			s.dInches = s.bHigh ? TrueSens_HighInches() : TrueSens_LowInches();
			s.dCounts = truesens::EffectiveCounts( TrueSens_GameCounts360(), TrueSens_GetRecordedSens(), TrueSens_GetIngameSens() );
			s.nDpi = TrueSens_GetDpi();
			return s;
		}

		// This game's own hand distance for one turn, without True Sens.
		double GameInches()
		{
			const truesens::Standing s = Now();
			return truesens::InchesFromCounts( s.dCounts, s.nDpi );
		}

		std::string TimesText( double d ) { return truesens::FormatFixed( d, 2 ) + " \xC3\x97"; }

		// The calculator: the value to set in the game, and below it what True Sens does with the rest.
		ui::Fact BestLine()
		{
			const truesens::Standing s = Now();
			const std::optional<double> d = TrueSens_CalcIngameSens();
			std::string sNote;
			if ( d )
				sNote = s.Same() ? "The game is set to it, nothing more to do"
					: "Set this in the game. If it won't go exactly, pick a little lower, not higher. "
					  "Then type that value into \"In-game sensitivity\" above.";
			else if ( s.Next() == Target::Game )
				sNote = "Record this game first";
			else if ( s.Next() != Target::Idle )
				sNote = std::string( "Record your " ) + s.Name() + " first";
			else
				sNote = "Enter the in-game sensitivity above first";
			return { "Best in-game value", truesens::FormatThreeDigits( d.value_or( 0.0 ) ), sNote };
		}

		ui::Fact RestLine()
		{
			const truesens::Standing s = Now();
			if ( !s.Complete() )
				return {};
			return { "True Sens corrects the rest", TimesText( s.Mult() ),
				s.Same() ? "Nothing left to correct" : s.bEnabled ? "Also works if you leave the game as it is" : "Once it is on" };
		}

		// "None" / "Low, waiting for the first click" / "Low, 3120 counts so far": always a
		// value, so the row (and the Shell around it) never changes shape (D23).
		std::string RecordingLine()
		{
			return truesens::RecordingStatusText( TrueSens_RecordingTarget(), TrueSens_RecordingPhase(), TrueSens_RecordingNet() );
		}

		// ---- the actions ---------------------------------------------------------

		// D6, D24: Record ARMS a recording and closes the settings window so the player
		// can aim in the game; the two left clicks do the rest and the window opens again
		// by itself. A refusal (Zoom active, a recording already running) leaves the
		// window open; the core has already put its reason in LastOutcome(), which the
		// "Last recording" row below shows.
		void Record( Target t )
		{
			if ( TrueSens_StartRecording( t ).ok )
				SettingsOverlay_SetVisible( false );
		}

		const auto kNotRecording = []{ return !TrueSens_RecordingActive(); };
		const auto kRecording = []{ return TrueSens_RecordingActive(); };

		constexpr const char *kRunningReason = "A recording is running. Stop recording cancels it.";

		constexpr const char *kRecordHelp =
			"Closes the settings. Aim at a spot you can find again and left click, turn exactly once "
			"around (360\xC2\xB0) to the same spot and left click again. The settings open again with "
			"the result. Both clicks are kept from the game, and they only count while the game holds "
			"the mouse (the cursor is hidden). Stop recording cancels and stores nothing.";
	}

	void TrueSens_RegisterArea( ui::Registry &reg )
	{
		ui::Area &a = reg.Add( "system.true_sens", "True Sens", ui::Section::System );
		a.Picture( ui::PictureKind::TrueSens, true );
		a.MainSwitch( "true_sens.enabled" );
		a.Columns( 2 );

		a.Keywords( "true sens sensitivity mouse dpi 360 cm per 360 edpi calibrate calibration "
		            "same feel every game multiplier calculator record low high" );
		a.Summary( []{ return Now().Line(); } );
		// Two steps: your own sensitivity once, every game once. The Recording card is only there while
		// one waits or runs, or when the last one failed.
		a.Card( "Recording", { "true_sens.recording", "true_sens.stop", "true_sens.outcome" } ).Wide();
		a.Card( "Your sensitivity", { "true_sens.low", "true_sens.high", "true_sens.dpi" } ).Caption( "Once, for all games" );
		a.Card( "This game", { "true_sens.shared", "true_sens.profile", "true_sens.ingame", "true_sens.game_value", "true_sens.calc" }, 1 )
			.Caption( "Once for every game" );
		// Where the values live: outside every profile, per game (or the shared
		// entry when no game is identified).
		a.Badge( []{ return TrueSens_SessionKeyShared() ? std::string( "shared" ) : std::string( "per game" ); } );

		// ---- this game -------------------------------------------------------------------
		a.Group( "Current game" );

		a.Facts( "true_sens.shared", "Game", []{ return std::string( "not identified, shared" ); } )
			.Help( "No game was identified for this session, so these values are shared by all sessions "
			       "without an identified game." )
			.ShownWhen( []{ return TrueSens_SessionKeyShared(); } )
			.Keywords( "unknown game shared" );

		a.Switch( "true_sens.enabled", "True Sens",
		          ui::AnyBind::Of<bool>( []{ return TrueSens_GetEnabled(); },
		                                 []( bool b ) { TrueSens_SetEnabled( b ); } ) )
			.Short( "A full turn takes the same hand movement as in your recording. Needs this game "
			        "and Low or High recorded. Works while the cursor is hidden." )
			.Help( "Gives this game your own mouse feel. While the cursor is hidden, mouse movement is "
			       "scaled so a full turn takes the same hand distance as your recorded sensitivity. "
			       "Needs a recorded game sensitivity and a recorded Low or High." )
			.Default( false )
			.DisabledUnless( kNotRecording, kRunningReason )
			.Keywords( "true sens enable on off multiplier this game" );

		static const ui::Option kLowHigh[] = { { 0, "Low" }, { 1, "High" } };
		a.Choice( "true_sens.profile", "Use my",
		          ui::AnyBind::Of<int>( []{ return TrueSens_GetUseHigh() ? 1 : 0; },
		                                []( int n ) { TrueSens_SetUseHigh( n == 1 ); } ),
		          kLowHigh, std::size( kLowHigh ) )
			.Brief( "The feel this game gets" )
			.Help( "Which of your two recorded sensitivities this game uses." )
			.Default( 0 )
			.DisabledUnless( kNotRecording, kRunningReason )
			.Keywords( "low high true sensitivity choose" );

		a.Group( "Game setup" );

		a.Text( "true_sens.ingame", "In-game sensitivity",
		        ui::AnyBind::Of<std::string>( []{ return IngameText(); },
		                                      []( std::string s ) { SetIngameText( s ); } ) )
			.Brief( "The value in the game's own menu" )
			.Short( "The game's own value. Enter it before you record. If you change it later, enter "
			        "the new one, no new recording needed." )
			.Help( "What the game's sensitivity is set to right now. Enter it before you record. If you "
			       "change it in the game later, enter the new value here; no new recording is needed. "
			       "Numbers with a dot or a comma both work." )
			.Validate( ValidateIngame )
			.DisabledUnless( kNotRecording, kRunningReason )
			.StatusWhen( []{ return IngameStatus(); } )
			.Keywords( "in-game sensitivity value number calculator" );

		// The owner's advice (D8), a part of the field it is about.
		a.Note( "true_sens.tip", "Tip",
		        []{ return std::string( "A low in-game sensitivity is usually the most reliable." ); } )
			.PartOf( "true_sens.ingame" )
			.Lines( 2 )
			.Help( "Advice for using True Sens: set a low sensitivity in the game itself, then let True Sens "
			       "scale it to your recorded feel. Read-only." );

		a.Action( "true_sens.record_game", "Record this game", "Record", []{ Record( Target::Game ); } )
			.Picture( ui::PictureKind::RecordSteps )
			.Brief( "Measures one full turn in this game" )
			.Short( "The menu closes. Left click on a spot, turn around once to the same spot, left "
			        "click again. The menu comes back with the result." )
			.Help( kRecordHelp )
			.DisabledUnless( kNotRecording, kRunningReason )
			.Keywords( "record game sensitivity calibrate turn 360 counts" )
			.PartOf( "true_sens.game_value" )
			.OnRow()
			.VerbText( []{ return std::string( TrueSens_GameCounts360() > 0.0 ? "Record again" : "Record" ); } )
			.NextStepWhen( []{ return Now().Next() == Target::Game; } );

		a.Facts( "true_sens.game_value", "One full turn", []{ return truesens::FormatCm( GameInches() ); } )
			.Picture( ui::PictureKind::RecordSteps )
			.Brief( "Your hand movement here" )
			.Short( "How far your hand moves for one full turn here, without True Sens. The menu "
			        "closes, and comes back with the result." )
			.Help( "The mouse movement one full turn takes in this game at its current in-game "
			       "sensitivity, as you recorded it. Read-only." )
			.DisabledUnless( kNotRecording, kRunningReason );

		a.Facts( "true_sens.calc", "Best in-game value", []{ return BestLine().sValue; } )
			.Style( ui::RowStyle::Ways )
			.Live( "best", []{ return BestLine(); } )
			.Live( "rest", []{ return RestLine(); } )
			.Brief( "Set the game to this if you can" )
			.Short( "1. Set this value in the game. If it cannot be set exactly, a little lower is "
			        "better than higher. 2. Type that value into \"In-game sensitivity\" on this "
			        "page. True Sens corrects what is left. No new recording needed." )
			.Help( "Set the game to this value, or the nearest one it allows, and enter what you set above; "
			       "True Sens then only corrects the rest. Or leave the game as it is and True Sens "
			       "corrects all of it. Read-only." )
			.DisabledUnless( kNotRecording, kRunningReason )
			.Keywords( "calculator best set ingame value result" );

		a.Facts( "true_sens.multiplier", "Multiplier", []{ return TimesText( Now().Mult() ); } )
			.PartOf( "true_sens.calc" )
			.ShownWhen( []{ return Now().Complete(); } )
			.Brief( "How much the mouse is scaled" )
			.Short( "How much your mouse is scaled in this game." )
			.Help( "How much this game's mouse movement is scaled right now. Off while True Sens is off "
			       "for this game. Read-only." )
			.DisabledUnless( kNotRecording, kRunningReason );

		// ---- true sensitivity (global): right ----------------------------------------
		a.Group( "True sensitivity" );

		a.Stepper( "true_sens.dpi", "Mouse DPI",
		           ui::AnyBind::Of<int>( []{ return TrueSens_GetDpi(); },
		                                 []( int n ) { TrueSens_SetDpi( n ); } ) )
			.Range( (float)truesens::kMinDpi, (float)truesens::kMaxDpi ).Step( 50.0f )
			.Short( "What your mouse is set to. Low and High are kept as hand movement, so a new DPI "
			        "needs no new recording." )
			.Help( "The DPI set on your mouse. Your recorded Low and High are kept as a hand distance, so "
			       "changing this later needs no new recording." )
			.Default( truesens::kDefaultDpi )
			.DisabledUnless( kNotRecording, kRunningReason )
			.Keywords( "dpi mouse counts per inch cpi" );

		a.Facts( "true_sens.low", "Low", []{ return truesens::FormatCm( TrueSens_LowInches() ); } )
			.Picture( ui::PictureKind::RecordSteps )
			.Brief( "Your slow aim" )
			.Short( "Your slow aim: how far your hand moves for one full turn. The menu closes, and "
			        "comes back with the result. Records this game too." )
			.Help( "Your recorded Low sensitivity: the hand distance of one full turn. Read-only." )
			.DisabledUnless( kNotRecording, kRunningReason );

		a.Action( "true_sens.record_low", "Record Low", "Record", []{ Record( Target::Low ); } )
			.Picture( ui::PictureKind::RecordSteps )
			.Brief( "Measures the slow one" )
			.Short( "The menu closes. Left click on a spot, turn around once to the same spot, left "
			        "click again. Records this game too." )
			.Help( ( std::string( "Records your Low sensitivity, and this game's value with it. " ) + kRecordHelp ).c_str() )
			.DisabledUnless( kNotRecording, kRunningReason )
			.Keywords( "record low true sensitivity calibrate turn 360" )
			.PartOf( "true_sens.low" )
			.OnRow()
			.VerbText( []{ return std::string( TrueSens_LowInches() > 0.0 ? "Record again" : "Record" ); } )
			.NextStepWhen( []{ return Now().Next() == Target::Low; } );

		a.Facts( "true_sens.high", "High", []{ return truesens::FormatCm( TrueSens_HighInches() ); } )
			.Picture( ui::PictureKind::RecordSteps )
			.Brief( "Your fast aim" )
			.Short( "Your fast aim: how far your hand moves for one full turn. The menu closes, and "
			        "comes back with the result. Records this game too." )
			.Help( "Your recorded High sensitivity: the hand distance of one full turn. Read-only." )
			.DisabledUnless( kNotRecording, kRunningReason );

		a.Action( "true_sens.record_high", "Record High", "Record", []{ Record( Target::High ); } )
			.Picture( ui::PictureKind::RecordSteps )
			.Brief( "Measures the fast one" )
			.Short( "The menu closes. Left click on a spot, turn around once to the same spot, left "
			        "click again. Records this game too." )
			.Help( ( std::string( "Records your High sensitivity, and this game's value with it. " ) + kRecordHelp ).c_str() )
			.DisabledUnless( kNotRecording, kRunningReason )
			.Keywords( "record high true sensitivity calibrate turn 360" )
			.PartOf( "true_sens.high" )
			.OnRow()
			.VerbText( []{ return std::string( TrueSens_HighInches() > 0.0 ? "Record again" : "Record" ); } )
			.NextStepWhen( []{ return Now().Next() == Target::High; } );

		// ---- recording -------------------------------------------------------------
		a.Group( "Recording" );

		a.Action( "true_sens.stop", "Stop recording", "Stop", []{ TrueSens_StopRecording(); } )
			.Brief( "Stores nothing" )
			.Short( "Cancels the recording and stores nothing." )
			.Help( "Cancels the recording that is waiting for its first click or running, and stores "
			       "nothing. The recording ends and stores its result by itself with the second left click." )
			
			.Keywords( "stop recording cancel finish" )
			.ShownWhen( kRecording );

		a.Facts( "true_sens.recording", "Recording", []{ return RecordingLine(); } )
			.Brief( "What is measured right now" )
			.Short( "Which recording waits or runs, and how far the mouse has moved." )
			.Help( "None, or which recording is waiting for its first click, or how far the mouse has "
			       "moved sideways so far. Read-only." )
			.ShownWhen( kRecording );

		// Only after a recording that failed or was refused: why nothing was stored and what to do. A stored
		// one shows in the values themselves and as a message over the menu.
		a.Note( "true_sens.outcome", "Last recording", []{ return TrueSens_LastOutcome(); } )
			.Lines( 3 )
			.Tone( []{ return ui::NoteTone::Warn; } )
			.ShownWhen( []{ return TrueSens_LastOutcomeWarns() && !TrueSens_RecordingActive(); } )
			.Help( "What the last recording stored, or why nothing was stored, and what to do about it. "
			       "Read-only." );
	}
}
