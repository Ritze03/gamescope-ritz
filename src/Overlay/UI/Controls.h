// Controls.h -- the small parts several places use, and the dialogs with the controls they are made of.
// The rows of the menu draw through ShellState.h.
#pragma once

#include "Icons.h"
#include "Kit.h"
#include "Registry.h"
#include "Tokens.h"

#include <functional>
#include <string>
#include <vector>

namespace gamescope::ui
{
	// ---- marks -----------------------------------------------------------------------------------
	namespace glyph
	{

		constexpr ImU32 kWarnDotColor = IM_COL32( 250, 204, 21, 255 );
		void WarnDot( ImVec2 vCenterPx, float flDiameterPx );

		// Draws an area's or a rail group's icon (Icons.h) centred on the point. colHeart: the filled
		// part of an area that is switched on; 0 is like the rest.
		void RailIcon( const Icon &icon, ImVec2 vCenterPx, float flBoxPx, ImU32 col, ImU32 colHeart = 0 );
	}

	// ---- dialogs (Dialog.cpp) ----------------------------------------------------------------------
	// One at a time, drawn over the menu on a dark layer. Esc and Cancel close it, Enter takes it.
	// A body draws top down through its ModalBodyCtx; its height is what it used in the last frame.
	struct ModalBodyCtx
	{
		ImRect rcBody;
		float  flCursorY = 0.0f;     // the next row's top, px
		float  flMaxBodyPx = 0.0f;   // the most the body may take on this screen
	};
	// One line of a dialog. Its control stands at the right edge.
	struct RowCtx { ImRect rc; };
	RowCtx ModalNextRow( ModalBodyCtx &ctx );
	ImRect ModalNextBlock( ModalBodyCtx &ctx, float flHeightPx );

	// 0: the normal 440. Never wider than the menu.
	float ModalWidthPx( float flSlabWidthPx, float flWantedBase );
	// A dialog with lists and text to read (ModalSpec::bLarge): most of the menu, nearly all of a small one.
	ImVec2 LargeModalPx( ImVec2 vSlabPx );
	// ... and how much smaller than the rest of the menu it is drawn where a small screen with a large UI
	// scale has no room for its boxes; 1 everywhere else.
	float LargeModalScale( ImVec2 vSlabPx );
	// A click beside something that opened by itself or by a click: it closes. Never the click that opened it,
	// nor the second one of a double click. Everything that floats asks this one.
	bool ClickBeside( const ImRect &rc, double flOpenedAt );

	// Two boxes side by side with a caption over each. flFirstColBase 0: both the same width.
	struct ModalPaneRowLayout
	{
		ImRect rcTitle[ 2 ];
		ImRect rcBox[ 2 ];
		int    nPanes  = 0;
		float  flBottom = 0.0f;
	};
	ModalPaneRowLayout LayOutModalPaneRow( const ImRect &rcBody, float flTopPx, int nPanes, float flFirstColBase, float flBoxHeightPx );
	// ... and draws them. Boxes get lower than asked for when the screen has no room.
	ModalPaneRowLayout ModalPaneRow( ModalBodyCtx &ctx, const char *const *ppszTitles, int nPanes, float flFirstColBase, float flBoxHeightBase );

	// What scrolls inside such a box.
	struct ModalPane
	{
		bool   bOpen    = false;
		ImRect rcInner;
		float  flOriginY = 0.0f;
		float  flCursorY = 0.0f;   // the next row's top, px
	};
	ModalPane ModalPaneBegin( const ImRect &rcBox, const char *pszId );
	ImRect ModalPaneNextRow( ModalPane &pane, float flHeightBase = 0.0f );
	void ModalPaneReveal( ModalPane &pane, const ImRect &rcRow );
	void ModalPaneEnd( ModalPane &pane );

	struct ModalSpec
	{
		std::string sTitle;
		std::string sPrimaryLabel;              // "Create" / "Copy" / "Save" / "Delete"
		bool        bPrimaryDanger = false;
		std::function<void( ModalBodyCtx & )> fnBody;   // still called while it fades out
		std::function<void()> fnPrimary;
		std::function<bool()> fnValidate;       // false keeps it open; the body says why
		std::function<void()> fnCancel;
		float flMinBodyRows = 0.0f;             // the first frame's height
		float flWidthBase = 0.0f;
		bool  bLarge = false;                   // LargeModalPx(); the body has all of flMaxBodyPx
		bool bCloseOnBackdrop = false;          // only a dialog that holds no typing
		std::function<bool()> fnPrimaryEnabled;
	};
	void OpenModal( ModalSpec spec );
	void DrawModal( const ImRect &rcSlab );
	void CloseModal();
	bool IsModalOpen();

	namespace controls
	{
		// Runs fn when the button is up, for what must not happen in the middle of a drag (the UI scale).
		void DeferToRelease( std::function<void()> fn );
		// Once per frame, before anything is drawn: is something being dragged, and if not, do what
		// was put off.
		void PublishDragStateAndFlush();
		void Flush();   // the menu is gone: do it now

		// ---- controls of the dialogs ----
		bool Switch( const RowCtx &row, const char *pszId, bool *pbValue );
		// True once per edit: Enter, or it was left.
		bool Text( const RowCtx &row, const char *pszId, std::string *psValue, bool *pbEditing, const char *pszPlaceholder = nullptr, const char *pszError = nullptr );
		bool TextMultiline( const ImRect &rc, const char *pszId, std::string *psValue, bool bReadOnly = false, const char *pszPlaceholder = nullptr, bool bError = false );
		char *TextBufferResize( std::string &s, int nLen );
		bool Segmented( const ImRect &rcGroup, const char *pszId, int *pnValue, const Option *pOptions, size_t nOptions );
		bool Button( const ImRect &rc, const char *pszId, const char *pszText );
		float ButtonWidthPx( const char *pszText );

		enum class CheckState : unsigned char { Off, On, Mixed };
		CheckState CheckNext( CheckState e );
		CheckState CheckAggregate( size_t nOn, size_t nTotal );
		bool CheckboxAt( const ImRect &rc, const char *pszId, CheckState *peState, const char *pszLabel = nullptr, bool bDisabled = false, bool bKeyFocus = false, const char *pszNote = nullptr );

		struct ListBoxItem
		{
			const char *pszLabel     = nullptr;
			const char *pszTag       = nullptr;  // a badge behind the name, "Game"
			const char *pszSecondary = nullptr;  // at the right edge, only where there is room
		};
		enum class ListBoxNav : unsigned char { Up, Down, Home, End };
		int ListBoxStep( int nSelected, int nCount, ListBoxNav eNav );
		// nExclusive: a line that is never chosen together with others. Never leaves nothing chosen.
		void ListBoxMultiClick( std::vector<bool> &sel, int nClicked, bool bCtrl, int nExclusive = -1, bool bShift = false, int *pnAnchor = nullptr );
		// True when the choice changed. The arrows work while the pointer is over it.
		bool ListBox( const ImRect &rcBody, const char *pszId, int *pnSelected, const ListBoxItem *pItems, size_t nItems, std::vector<bool> *pMulti = nullptr, int nExclusive = -1 );

		// ---- clipboard ----
		using ClipboardReadFn  = std::string ( * )();
		using ClipboardWriteFn = void ( * )( std::string );
		void SetClipboardHooks( ClipboardReadFn fnRead, ClipboardWriteFn fnWrite );
		std::string ClipboardRead();
		void        ClipboardWrite( std::string sText );
		void InstallImGuiClipboard();   // ImGui's own fields use the hooks as well
	}
}
