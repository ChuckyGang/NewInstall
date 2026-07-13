/* ShowUserLevelWindow -- real Installer's own "Set Installation Mode"
 * screen: Novice/Intermediate/Expert radio choice + Proceed/Abort
 * Install, shown once at the very start of every real install. Task #8
 * of the GUI-polish backlog -- this interpreter previously had NO way
 * to pick anything other than whatever a launching icon's DEFUSER
 * tooltype set (or Novice, with no icon at all); @user-level was set
 * silently, never interactively, unlike real Installer.
 *
 * Much simpler than askdir_window.c's window (task #7): a single
 * self-contained function, no separate helper functions needing shared
 * library-base visibility, no manual RastPort drawing (so no
 * WFLG_SIMPLE_REFRESH repaint-on-refresh concern either -- everything
 * here is a GadTools-managed gadget). See askdir_window.c's own
 * comments for the toolchain/library-base gotchas already solved once;
 * same conventions reused here.
 */
#include <exec/types.h>
#include <dos/dos.h>
#include <intuition/intuition.h>
#include <intuition/intuitionbase.h>
#include <intuition/screens.h>
#include <libraries/gadtools.h>
#include <utility/tagitem.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/gadtools.h>

#include "userlevel_window.h"

/* See askdir_window.c's own comment -- memset/memcpy are provided by
 * support/gcc8_c_support.c (linked into every CLI executable), but that
 * header lives outside src/'s include path. */
extern void *memset(void *dest, int val, unsigned long len);

enum { ULV_NOVICE = 1, ULV_AVERAGE, ULV_EXPERT, ULV_PROCEED, ULV_ABORT };

enum UserLevelResult ShowUserLevelWindow(LONG defaultLevel, LONG *outLevel)
{
	struct IntuitionBase *IntuitionBase;
	struct Library *GadToolsBase;
	struct Screen *scr = NULL;
	APTR vi = NULL;
	struct Gadget *glist = NULL, *gctx, *prev;
	/* MX_KIND (the "real" multi-way radio gadget) was tried first and
	 * abandoned: confirmed live (fresh rebuild + reboot, ruling out a
	 * stale binary) that its per-item GTMX_Labels text never rendered
	 * at all -- just the bare circles -- and DiskPart, this project's
	 * only working GadTools reference, never uses MX_KIND anywhere to
	 * cross-check against (only CHECKBOX_KIND, which DOES render its
	 * ng_GadgetText correctly there). Rather than keep guessing at
	 * MX_KIND's undocumented requirements with no working example to
	 * compare against, three separate CHECKBOX_KIND gadgets with manual
	 * mutual-exclusivity (enforced in the event loop below) reuses a
	 * pattern already proven correct in this exact toolchain. */
	struct Gadget *novGad = NULL, *avgGad = NULL, *expGad = NULL;
	struct Window *win = NULL;
	struct NewGadget ng;
	enum UserLevelResult result = USERLEVEL_SETUP_FAILED;
	UWORD fontH, borL, borT, borR, borB, winW, innerW, pad, rowH;
	UWORD headingH, cbH, winH;
	LONG selectedLevel = defaultLevel;

	if (selectedLevel < 0 || selectedLevel > 2)
		selectedLevel = 0;

	IntuitionBase = (struct IntuitionBase *)OpenLibrary((STRPTR)"intuition.library", 37);
	GadToolsBase = OpenLibrary((STRPTR)"gadtools.library", 37);
	if (!IntuitionBase || !GadToolsBase)
		goto cleanup;

	scr = LockPubScreen(NULL);
	if (!scr)
		goto cleanup;
	vi = GetVisualInfoA(scr, NULL);
	if (!vi)
		goto cleanup;

	fontH = scr->Font->ta_YSize;
	borL = scr->WBorLeft;
	borT = (UWORD)(scr->WBorTop + fontH + 1);
	borR = scr->WBorRight;
	borB = scr->WBorBottom;
	winW = 400; /* short fixed labels, no WordWrap()'d prompt text here -- unlike askdir_window.c, doesn't need the wider 480 */
	innerW = winW - borL - borR;
	pad = 3;
	rowH = fontH + 4;
	headingH = rowH;
	cbH = (UWORD)(rowH * 3 + pad * 2);
	winH = (UWORD)(borT + pad + headingH + pad + cbH + pad + rowH + pad + borB);

	gctx = CreateContext(&glist);
	if (!gctx)
		goto cleanup;

	{
		memset(&ng, 0, sizeof(ng));
		ng.ng_VisualInfo = vi;
		ng.ng_TextAttr = scr->Font;

		/* Heading */
		ng.ng_LeftEdge = (WORD)(borL + pad);
		ng.ng_TopEdge = (WORD)(borT + pad);
		ng.ng_Width = innerW - pad * 2;
		ng.ng_Height = headingH;
		ng.ng_GadgetText = (STRPTR)"Set Installation Mode";
		ng.ng_GadgetID = 0;
		ng.ng_Flags = PLACETEXT_IN;
		{
			struct TagItem tt[] = { { GTTX_Text, (ULONG)(STRPTR)"" }, { GTTX_Border, TRUE }, { TAG_DONE, 0 } };
			prev = CreateGadgetA(TEXT_KIND, gctx, &ng, tt);
			if (!prev) goto cleanup;
		}

		/* Novice/Intermediate/Expert radio group -- three CHECKBOX_KIND
		 * gadgets, mutual exclusivity enforced manually in the event
		 * loop (GadTools has no built-in linkage between separate
		 * checkbox gadgets). */
		{
			struct TagItem cb[] = { { GTCB_Checked, 0 }, { TAG_DONE, 0 } };
			WORD row = 0;

			ng.ng_LeftEdge = (WORD)(borL + pad);
			ng.ng_Width = innerW - pad * 2;
			ng.ng_Height = rowH;
			ng.ng_Flags = PLACETEXT_RIGHT;

			ng.ng_TopEdge = (WORD)(borT + pad + headingH + pad + pad + row * rowH);
			ng.ng_GadgetText = (STRPTR)"Novice User - All Actions Automatic";
			ng.ng_GadgetID = ULV_NOVICE;
			cb[0].ti_Data = (ULONG)(selectedLevel == 0);
			novGad = CreateGadgetA(CHECKBOX_KIND, prev, &ng, cb);
			if (!novGad) goto cleanup;
			prev = novGad; row++;

			ng.ng_TopEdge = (WORD)(borT + pad + headingH + pad + pad + row * rowH);
			ng.ng_GadgetText = (STRPTR)"Intermediate User - Limited Manual Control";
			ng.ng_GadgetID = ULV_AVERAGE;
			cb[0].ti_Data = (ULONG)(selectedLevel == 1);
			avgGad = CreateGadgetA(CHECKBOX_KIND, prev, &ng, cb);
			if (!avgGad) goto cleanup;
			prev = avgGad; row++;

			ng.ng_TopEdge = (WORD)(borT + pad + headingH + pad + pad + row * rowH);
			ng.ng_GadgetText = (STRPTR)"Expert User - Must Confirm All Actions";
			ng.ng_GadgetID = ULV_EXPERT;
			cb[0].ti_Data = (ULONG)(selectedLevel == 2);
			expGad = CreateGadgetA(CHECKBOX_KIND, prev, &ng, cb);
			if (!expGad) goto cleanup;
			prev = expGad;
		}

		/* Proceed | Abort Install */
		{
			UWORD half = (UWORD)((innerW - pad * 3) / 2);
			WORD rowY = (WORD)(borT + pad + headingH + pad + cbH + pad);
			struct TagItem bt[] = { { TAG_DONE, 0 } };

			ng.ng_TopEdge = rowY; ng.ng_Height = rowH; ng.ng_Width = half; ng.ng_Flags = PLACETEXT_IN;
			ng.ng_LeftEdge = (WORD)(borL + pad);
			ng.ng_GadgetText = (STRPTR)"Proceed"; ng.ng_GadgetID = ULV_PROCEED;
			prev = CreateGadgetA(BUTTON_KIND, prev, &ng, bt);
			if (!prev) goto cleanup;

			ng.ng_LeftEdge = (WORD)(borL + pad + half + pad);
			ng.ng_GadgetText = (STRPTR)"Abort Install"; ng.ng_GadgetID = ULV_ABORT;
			prev = CreateGadgetA(BUTTON_KIND, prev, &ng, bt);
			if (!prev) goto cleanup;
		}
	}

	{
		struct TagItem wt[] = {
			{ WA_Left,      (ULONG)((scr->Width  - winW) / 2) },
			{ WA_Top,       (ULONG)((scr->Height - winH) / 2) },
			{ WA_Width,     winW }, { WA_Height, winH },
			{ WA_Title,     (ULONG)(STRPTR)"NewInstall" },
			{ WA_Gadgets,   (ULONG)glist },
			{ WA_PubScreen, (ULONG)scr },
			{ WA_IDCMP,     IDCMP_CLOSEWINDOW | IDCMP_GADGETUP | IDCMP_REFRESHWINDOW },
			{ WA_Flags,     WFLG_DRAGBAR | WFLG_DEPTHGADGET | WFLG_CLOSEGADGET | WFLG_ACTIVATE | WFLG_SIMPLE_REFRESH },
			{ TAG_DONE, 0 }
		};
		win = OpenWindowTagList(NULL, wt);
	}
	if (!win)
		goto cleanup;

	GT_RefreshWindow(win, NULL);

	{
		BOOL running = TRUE;
		while (running) {
			struct IntuiMessage *imsg;
			WaitPort(win->UserPort);
			while ((imsg = GT_GetIMsg(win->UserPort)) != NULL) {
				ULONG iclass = imsg->Class;
				struct Gadget *gad = (struct Gadget *)imsg->IAddress;
				GT_ReplyIMsg(imsg);

				switch (iclass) {
				case IDCMP_CLOSEWINDOW:
					result = USERLEVEL_ABORTED;
					running = FALSE;
					break;
				case IDCMP_REFRESHWINDOW:
					GT_BeginRefresh(win);
					GT_EndRefresh(win, TRUE);
					break;
				case IDCMP_GADGETUP:
					switch (gad->GadgetID) {
					case ULV_NOVICE:
					case ULV_AVERAGE:
					case ULV_EXPERT: {
						/* Force mutual exclusivity: whichever was
						 * clicked becomes checked (even if the click
						 * itself just toggled it OFF -- a radio group
						 * must always have exactly one selection), the
						 * other two become unchecked. */
						struct TagItem on[]  = { { GTCB_Checked, TRUE  }, { TAG_DONE, 0 } };
						struct TagItem off[] = { { GTCB_Checked, FALSE }, { TAG_DONE, 0 } };
						selectedLevel = (gad->GadgetID == ULV_NOVICE) ? 0 : (gad->GadgetID == ULV_AVERAGE) ? 1 : 2;
						GT_SetGadgetAttrsA(novGad, win, NULL, selectedLevel == 0 ? on : off);
						GT_SetGadgetAttrsA(avgGad, win, NULL, selectedLevel == 1 ? on : off);
						GT_SetGadgetAttrsA(expGad, win, NULL, selectedLevel == 2 ? on : off);
						break;
					}
					case ULV_PROCEED:
						*outLevel = selectedLevel;
						result = USERLEVEL_OK;
						running = FALSE;
						break;
					case ULV_ABORT:
						result = USERLEVEL_ABORTED;
						running = FALSE;
						break;
					default:
						break;
					}
					break;
				default:
					break;
				}
			}
		}
	}

cleanup:
	if (win)   { RemoveGList(win, glist, -1); CloseWindow(win); }
	if (glist)        FreeGadgets(glist);
	if (vi)           FreeVisualInfo(vi);
	if (scr)          UnlockPubScreen(NULL, scr);
	if (GadToolsBase) CloseLibrary(GadToolsBase);
	if (IntuitionBase)CloseLibrary((struct Library *)IntuitionBase);
	return result;
}
