/* ShowAskOptionsWindow -- real checkbox popup for askoptions (task #10
 * of the GUI-polish backlog), replacing the previous console/
 * ReadConsoleLine-based "type the numbers to check, space-separated"
 * prompt -- confirmed live (MUI's readme-file checkboxes) to silently
 * keep the default with zero visible interaction when launched from
 * Workbench (no interactive console attached at all).
 *
 * Single self-contained function, same shape as userlevel_window.c
 * (task #8) -- library bases stay local, no separate helper functions
 * need to share them. Reuses askdir_window.c's manual prompt-paint +
 * repaint-on-IDCMP_REFRESHWINDOW approach (task #7) since the prompt
 * here is genuinely multi-line/word-wrapped too, unlike task #8's
 * short fixed heading. Checkbox labels are real CHECKBOX_KIND gadgets
 * (the pattern already proven correct in task #8, after MX_KIND's
 * per-item labels were confirmed live to never render at all).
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
#include "askoptions_window.h"

/* See askdir_window.c's own comment -- memset/memcpy are provided by
 * support/gcc8_c_support.c (linked into every CLI executable), but that
 * header lives outside src/'s include path. */
extern void *memset(void *dest, int val, unsigned long len);

#define ASKOPTIONS_MAX 20
#define ASKOPTIONS_GADGET_BASE 10 /* gadget IDs ASKOPTIONS_GADGET_BASE..+count-1 are the checkboxes */
#define ASKOPTIONS_PROCEED 1
#define ASKOPTIONS_ABORT 2
#define ASKOPTIONS_HELP 3

enum AskOptionsResult ShowAskOptionsWindow(STRPTR prompt, STRPTR helpText,
	STRPTR *labels, UWORD *bitIndex, UWORD count, ULONG defaultMask, ULONG *outMask)
{
	struct IntuitionBase *IntuitionBase;
	struct Library *GadToolsBase;
	struct GfxBase *GfxBase;
	struct Screen *scr = NULL;
	APTR vi = NULL;
	struct Gadget *glist = NULL, *gctx, *prev;
	struct Gadget *cbGad[ASKOPTIONS_MAX];
	struct Window *win = NULL;
	struct NewGadget ng;
	enum AskOptionsResult result = ASKOPTIONS_SETUP_FAILED;
	UWORD fontH, borL, borT, borR, borB, winW, innerW, pad, rowH;
	UWORD promptLines, promptH, cbH, winH;
	UWORD promptLeft, promptTop, promptLineH;
	char wrapped[1024];
	UWORD i;
	STRPTR p;

	if (count > ASKOPTIONS_MAX)
		count = ASKOPTIONS_MAX;

	WordWrap(prompt && prompt[0] ? prompt : (STRPTR)"Select any of the following:", wrapped, sizeof(wrapped));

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
	cbH = (UWORD)((count ? count : 1) * rowH + pad);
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
		ng.ng_GadgetID = (UWORD)(ASKOPTIONS_GADGET_BASE + i);
		ng.ng_Flags = PLACETEXT_RIGHT;
		cb[0].ti_Data = (ULONG)((defaultMask & (1UL << bitIndex[i])) != 0);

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
		ng.ng_GadgetText = (STRPTR)"Proceed"; ng.ng_GadgetID = ASKOPTIONS_PROCEED;
		prev = CreateGadgetA(BUTTON_KIND, prev ? prev : gctx, &ng, bt);
		if (!prev) goto cleanup;

		ng.ng_LeftEdge = (WORD)(borL + pad + (third + pad));
		ng.ng_GadgetText = (STRPTR)"Abort Install"; ng.ng_GadgetID = ASKOPTIONS_ABORT;
		prev = CreateGadgetA(BUTTON_KIND, prev, &ng, bt);
		if (!prev) goto cleanup;

		ng.ng_LeftEdge = (WORD)(borL + pad + (third + pad) * 2);
		ng.ng_GadgetText = (STRPTR)"Help..."; ng.ng_GadgetID = ASKOPTIONS_HELP;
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
					result = ASKOPTIONS_ABORTED;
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
					if (gad->GadgetID == ASKOPTIONS_PROCEED) {
						ULONG mask = defaultMask;
						for (i = 0; i < count; i++) {
							LONG checked = 0;
							struct TagItem gt[] = { { GTCB_Checked, (ULONG)&checked }, { TAG_DONE, 0 } };
							GT_GetGadgetAttrsA(cbGad[i], win, NULL, gt);
							if (checked)
								mask |= (1UL << bitIndex[i]);
							else
								mask &= ~(1UL << bitIndex[i]);
						}
						*outMask = mask;
						result = ASKOPTIONS_OK;
						running = FALSE;
					} else if (gad->GadgetID == ASKOPTIONS_ABORT) {
						result = ASKOPTIONS_ABORTED;
						running = FALSE;
					} else if (gad->GadgetID == ASKOPTIONS_HELP) {
						/* Reuses the same plain "Continue"-only
						 * EasyRequestArgs popup ShowPromptAlert/
						 * ShowHelpPopup already use elsewhere in this
						 * codebase. */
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
