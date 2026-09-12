/* ShowRadioChoiceWindow -- shared radio-choice popup for askbool and
 * askchoice (task #11 of the GUI-polish backlog, the last item),
 * replacing the current button-per-choice EasyRequestArgs popup with
 * something closer to real Installer's own persistent
 * radio-buttons-plus-Proceed-row window.
 *
 * Same shape as askoptions_window.c (task #10): word-wrapped manual
 * prompt paint + repaint-on-refresh (askdir_window.c's pattern),
 * CHECKBOX_KIND gadgets per choice (task #8's proven pattern, not
 * MX_KIND, which never rendered its labels) -- except here exactly one
 * checkbox is ever checked at a time, mutual exclusivity enforced
 * manually in the event loop (userlevel_window.c's pattern, task #8).
 */
#include <exec/types.h>
#include <dos/dos.h>
#include <intuition/intuition.h>
#include <intuition/intuitionbase.h>
#include <intuition/screens.h>
#include <libraries/gadtools.h>
#include <graphics/gfxbase.h>
#include <utility/tagitem.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/gadtools.h>
#include <proto/graphics.h>

#include "eval.h"
#include "radiochoice_window.h"

/* See askdir_window.c's own comment -- memset/memcpy are provided by
 * support/gcc8_c_support.c (linked into every CLI executable), but that
 * header lives outside src/'s include path. */
extern void *memset(void *dest, int val, unsigned long len);

#define RADIOCHOICE_MAX 20
#define RADIOCHOICE_GADGET_BASE 10 /* gadget IDs RADIOCHOICE_GADGET_BASE..+count-1 are the checkboxes */
#define RADIOCHOICE_PROCEED 1
#define RADIOCHOICE_ABORT 2
#define RADIOCHOICE_HELP 3

enum RadioChoiceResult ShowRadioChoiceWindow(STRPTR prompt, STRPTR helpText,
	STRPTR *labels, UWORD count, LONG defaultIndex, LONG *outIndex)
{
	struct IntuitionBase *IntuitionBase;
	struct Library *GadToolsBase;
	struct GfxBase *GfxBase;
	struct Screen *scr = NULL;
	APTR vi = NULL;
	struct Gadget *glist = NULL, *gctx, *prev;
	struct Gadget *cbGad[RADIOCHOICE_MAX];
	struct Window *win = NULL;
	struct NewGadget ng;
	enum RadioChoiceResult result = RADIOCHOICE_SETUP_FAILED;
	UWORD fontH, borL, borT, borR, borB, winW, innerW, pad, rowH;
	UWORD promptLines, promptH, cbH, winH;
	UWORD promptLeft, promptTop, promptLineH;
	char wrapped[1024];
	UWORD i;
	STRPTR p;
	LONG selected;

	if (count == 0)
		return RADIOCHOICE_SETUP_FAILED;
	if (count > RADIOCHOICE_MAX)
		count = RADIOCHOICE_MAX;

	selected = defaultIndex;
	if (selected < 0 || selected >= (LONG)count)
		selected = 0;

	WordWrap(prompt && prompt[0] ? prompt : (STRPTR)"Please choose:", wrapped, sizeof(wrapped));

	IntuitionBase = (struct IntuitionBase *)OpenLibrary((STRPTR)"intuition.library", 37);
	GadToolsBase = OpenLibrary((STRPTR)"gadtools.library", 37);
	GfxBase = (struct GfxBase *)OpenLibrary((STRPTR)"graphics.library", 37);
	if (!IntuitionBase || !GadToolsBase || !GfxBase)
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
	winW = 480; /* wide enough for WordWrap()'s fixed 60-column wrap point, see askdir_window.c's own fix */
	innerW = winW - borL - borR;
	pad = 3;
	rowH = fontH + 4;

	{
		UWORD lines = 1;
		for (p = wrapped; *p; p++)
			if (*p == '\n') lines++;
		/* Cap to what fits above the gadgets, NOT a fixed 6: a taller
		 * prompt used to keep only 6 rows of layout height while every
		 * line was still drawn, so the text ran down over the choice
		 * checkboxes (only the last choice stayed visible). */
		{
			UWORD maxLines = (UWORD)((scr->Height - borT - borB) / rowH);
			if (maxLines > (UWORD)(count + 5)) maxLines -= (UWORD)(count + 5);
			else maxLines = 1;
			if (lines > maxLines) lines = maxLines;
		}
		promptLines = lines;
	}
	promptH = (UWORD)(promptLines * rowH + pad);
	cbH = (UWORD)(count * rowH + pad);
	winH = (UWORD)(borT + pad + promptH + pad + cbH + pad + rowH + pad + borB);

	promptLeft = (UWORD)(borL + pad);
	promptTop = (UWORD)(borT + pad);
	promptLineH = rowH;

	gctx = CreateContext(&glist);
	if (!gctx)
		goto cleanup;

	memset(&ng, 0, sizeof(ng));
	ng.ng_VisualInfo = vi;
	ng.ng_TextAttr = scr->Font;
	prev = NULL;

	for (i = 0; i < count; i++) {
		struct TagItem cb[] = { { GTCB_Checked, 0 }, { TAG_DONE, 0 } };

		ng.ng_LeftEdge = (WORD)(borL + pad);
		ng.ng_TopEdge = (WORD)(borT + pad + promptH + pad + i * rowH);
		ng.ng_Width = innerW - pad * 2;
		ng.ng_Height = rowH;
		ng.ng_GadgetText = labels[i];
		ng.ng_GadgetID = (UWORD)(RADIOCHOICE_GADGET_BASE + i);
		ng.ng_Flags = PLACETEXT_RIGHT;
		cb[0].ti_Data = (ULONG)((LONG)i == selected);

		cbGad[i] = CreateGadgetA(CHECKBOX_KIND, prev ? prev : gctx, &ng, cb);
		if (!cbGad[i])
			goto cleanup;
		prev = cbGad[i];
	}

	{
		UWORD third = (UWORD)((innerW - pad * 4) / 3);
		WORD rowY = (WORD)(borT + pad + promptH + pad + cbH + pad);
		struct TagItem bt[] = { { TAG_DONE, 0 } };

		ng.ng_TopEdge = rowY; ng.ng_Height = rowH; ng.ng_Width = third; ng.ng_Flags = PLACETEXT_IN;
		ng.ng_LeftEdge = (WORD)(borL + pad);
		ng.ng_GadgetText = (STRPTR)"Proceed"; ng.ng_GadgetID = RADIOCHOICE_PROCEED;
		prev = CreateGadgetA(BUTTON_KIND, prev ? prev : gctx, &ng, bt);
		if (!prev) goto cleanup;

		ng.ng_LeftEdge = (WORD)(borL + pad + (third + pad));
		ng.ng_GadgetText = (STRPTR)"Abort Install"; ng.ng_GadgetID = RADIOCHOICE_ABORT;
		prev = CreateGadgetA(BUTTON_KIND, prev, &ng, bt);
		if (!prev) goto cleanup;

		ng.ng_LeftEdge = (WORD)(borL + pad + (third + pad) * 2);
		ng.ng_GadgetText = (STRPTR)"Help..."; ng.ng_GadgetID = RADIOCHOICE_HELP;
		prev = CreateGadgetA(BUTTON_KIND, prev, &ng, bt);
		if (!prev) goto cleanup;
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
		STRPTR q = wrapped;
		UWORD y = promptTop + fontH;
		UWORD drawn = 0;
		SetAPen(win->RPort, 1);
		while (*q && drawn < promptLines) {
			STRPTR lineStart = q;
			LONG len = 0;
			while (*q && *q != '\n') { q++; len++; }
			Move(win->RPort, promptLeft, y);
			Text(win->RPort, (CONST_STRPTR)lineStart, len);
			if (*q == '\n') q++;
			y += promptLineH;
			drawn++;
		}
	}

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
					result = RADIOCHOICE_ABORTED;
					running = FALSE;
					break;
				case IDCMP_REFRESHWINDOW: {
					STRPTR q = wrapped;
					UWORD y = promptTop + fontH;
					UWORD drawn = 0;
					GT_BeginRefresh(win);
					GT_EndRefresh(win, TRUE);
					SetAPen(win->RPort, 1);
					while (*q && drawn < promptLines) {
						STRPTR lineStart = q;
						LONG len = 0;
						while (*q && *q != '\n') { q++; len++; }
						Move(win->RPort, promptLeft, y);
						Text(win->RPort, (CONST_STRPTR)lineStart, len);
						if (*q == '\n') q++;
						y += promptLineH;
						drawn++;
					}
					break;
				}
				case IDCMP_GADGETUP:
					if (gad->GadgetID >= RADIOCHOICE_GADGET_BASE &&
					    gad->GadgetID < RADIOCHOICE_GADGET_BASE + count) {
						/* Force mutual exclusivity: whichever was
						 * clicked becomes checked (even if the click
						 * itself just toggled it OFF -- a radio group
						 * must always have exactly one selection), the
						 * others become unchecked. */
						struct TagItem on[]  = { { GTCB_Checked, TRUE  }, { TAG_DONE, 0 } };
						struct TagItem off[] = { { GTCB_Checked, FALSE }, { TAG_DONE, 0 } };
						selected = gad->GadgetID - RADIOCHOICE_GADGET_BASE;
						for (i = 0; i < count; i++)
							GT_SetGadgetAttrsA(cbGad[i], win, NULL, (LONG)i == selected ? on : off);
					} else if (gad->GadgetID == RADIOCHOICE_PROCEED) {
						*outIndex = selected;
						result = RADIOCHOICE_OK;
						running = FALSE;
					} else if (gad->GadgetID == RADIOCHOICE_ABORT) {
						result = RADIOCHOICE_ABORTED;
						running = FALSE;
					} else if (gad->GadgetID == RADIOCHOICE_HELP) {
						/* Reuses the same plain "Continue"-only
						 * EasyRequestArgs popup used elsewhere in this
						 * codebase (ShowPromptAlert/ShowHelpPopup). */
						struct EasyStruct es;
						char helpWrapped[1024];
						WordWrap(helpText && helpText[0] ? helpText : (STRPTR)"No help available", helpWrapped, sizeof(helpWrapped));
						es.es_StructSize = sizeof(struct EasyStruct);
						es.es_Flags = 0;
						es.es_Title = (STRPTR)"NewInstall";
						es.es_TextFormat = (STRPTR)helpWrapped;
						es.es_GadgetFormat = (STRPTR)"Continue";
						EasyRequestArgs(NULL, &es, NULL, NULL);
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
	if (GfxBase)      CloseLibrary((struct Library *)GfxBase);
	if (GadToolsBase) CloseLibrary(GadToolsBase);
	if (IntuitionBase)CloseLibrary((struct Library *)IntuitionBase);
	return result;
}
