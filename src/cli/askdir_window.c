/* AskDirWindow -- the real custom drawer-browser window matching real
 * Installer 4.33's own askdir dialog: a directory listview, a "Selected
 * Drawer" string gadget, and Proceed/Parent Drawer/Show Drives/Make
 * New Drawer/Abort Install/Help buttons. See askdir_window.h for the
 * calling contract; PrimAskdir (prim_ask.c) is the only caller.
 *
 * First-ever Intuition window / IDCMP event loop / gadtools.library
 * usage in this project -- modeled directly on the sibling DiskPart
 * project's own working GadTools code (partview_dialogs.c's
 * partition_dialog, partview.c's LISTVIEW_KIND gadget + guilv.c/h's
 * double-click/redraw helpers), which uses the identical Bartman/
 * -nostdlib/-DNO_INLINE_STDARG toolchain. Per that constraint: never
 * call a vararg "...Tags(...)" convenience wrapper (disabled project-
 * wide) -- always build a struct TagItem[] array and call the plain/
 * "...A"/"...TagList" sibling instead.
 */
#include <exec/types.h>
#include <exec/lists.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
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
#include "askdir_window.h"
#include "../lib/niapi.h"

/* This -nostdlib toolchain provides memset/memcpy via
 * support/gcc8_c_support.c (linked into every CLI executable), but
 * that header lives outside src/'s include path -- a plain local
 * declaration is simpler than adding a new -I path for one prototype. */
extern void *memset(void *dest, int val, unsigned long len);

/* File-scope, not local to AskDirWindow: the inline gadtools/intuition/
 * graphics call stubs (proto/*.h) reference these base-pointer globals
 * by their exact lexical name at whatever scope is visible from the
 * CALLING function -- a local variable inside AskDirWindow() itself is
 * invisible to the separate helper functions below (ForceListRedraw,
 * RescanDirectory, RescanDrives, PaintPrompt, MakeNewDrawerDialog),
 * which would otherwise silently resolve to proto/*.h's own `extern`
 * declaration instead (never defined anywhere -- a link error, found
 * live: "undefined reference to GadToolsBase/IntuitionBase/GfxBase").
 * These ARE that extern declaration's one real definition (proto/*.h
 * already declares them `extern` with these exact names/types -- can't
 * be `static`, that conflicts with the external linkage the inline
 * stubs need), the only one anywhere in this project since no other
 * file uses gadtools.library/graphics.library or opens intuition.library
 * at file scope. Still opened/closed once per AskDirWindow() call,
 * matching this project's per-function-call library lifetime
 * convention -- just declared at file scope so every helper in this
 * one file can see them. */
struct IntuitionBase *IntuitionBase;
struct Library *GadToolsBase;
struct GfxBase *GfxBase;

#define ADIR_MAX_ENTRIES 200
#define ADIR_NAME_MAX 108 /* matches fib_FileName's own max length */

enum {
	ADIR_LISTVIEW = 1,
	ADIR_DRAWER,
	ADIR_PROCEED,
	ADIR_PARENT,
	ADIR_DRIVES,
	ADIR_MAKEDIR,
	ADIR_ABORT,
	ADIR_HELP
};

/* Same fixed 0.5s double-click window DiskPart's guilv.c uses,
 * deliberately not IEQUALIFIER_DOUBLECLICK/DoubleClick() (unreliable
 * on real hardware, and misreads two genuine single clicks as one on a
 * system set to a slow double-click speed). Ported verbatim rather
 * than shared cross-project -- this project has no dependency on
 * DiskPart's own source tree. */
#define ADIR_DBLCLICK_MAX_US 500000UL

static BOOL QuickDoubleClick(ULONG s_sec, ULONG s_mic, ULONG c_sec, ULONG c_mic)
{
	LONG d_sec = (LONG)(c_sec - s_sec);
	LONG d_mic = (LONG)c_mic - (LONG)s_mic;
	if (d_mic < 0) { d_mic += 1000000L; d_sec--; }
	if (d_sec != 0) return FALSE;
	return d_mic <= (LONG)ADIR_DBLCLICK_MAX_US;
}

/* Forces a GadTools ListView to fully re-render after its label list
 * changes -- a plain RefreshGList() is not sufficient (confirmed on
 * real KS3.1/3.2 hardware by DiskPart's own guilv.c, for a listview
 * using a custom GTLV_CallBack render hook; this listview uses plain
 * ln_Name text with no callback, but the detach/reattach mechanism
 * itself is generic GadTools behavior, not callback-specific). Saves
 * and restores GTLV_Top since detaching resets scroll position. */
static VOID ForceListRedraw(struct Gadget *gad, struct Window *win, struct List *list)
{
	ULONG top = 0;
	struct TagItem getTop[]  = { { GTLV_Top,    (ULONG)&top }, { TAG_DONE, 0 } };
	struct TagItem detach[]  = { { GTLV_Labels, ~0UL         }, { TAG_DONE, 0 } };
	struct TagItem reattach[]= { { GTLV_Labels, (ULONG)list  }, { TAG_DONE, 0 } };
	struct TagItem restore[] = { { GTLV_Top,    0            }, { TAG_DONE, 0 } };

	GT_GetGadgetAttrsA(gad, win, NULL, getTop);
	GT_SetGadgetAttrsA(gad, win, NULL, detach);
	GT_SetGadgetAttrsA(gad, win, NULL, reattach);
	restore[0].ti_Data = top;
	GT_SetGadgetAttrsA(gad, win, NULL, restore);
}

/* Same pr_WindowPtr=-1 suppression already used in prim_fs.c
 * (CopyFileReal/CreateDirNoReq) -- a directory walk or ParentDir()
 * lock on media that isn't currently present (stale defaultPath, an
 * ejected removable disk, a Show-Drives entry with no disk in the
 * drive) would otherwise pop AmigaDOS's own "please insert volume"
 * system requester on top of this custom window mid-flow. Duplicated
 * here (not shared) matching this project's existing convention for
 * this exact small helper pair. */
static VOID SuppressVolumeRequests(APTR *saved)
{
	struct Process *me = (struct Process *)FindTask(NULL);
	*saved = me->pr_WindowPtr;
	me->pr_WindowPtr = (APTR)-1L;
}

static VOID RestoreVolumeRequests(APTR saved)
{
	struct Process *me = (struct Process *)FindTask(NULL);
	me->pr_WindowPtr = saved;
}

static VOID TackOn(char *out, ULONG outSize, STRPTR a, STRPTR b)
{
	ULONG pos = 0;
	STRPTR p;
	for (p = a; *p && pos < outSize - 1; p++) out[pos++] = *p;
	if (pos > 0 && out[pos - 1] != '/' && out[pos - 1] != ':' && pos < outSize - 1)
		out[pos++] = '/';
	for (p = b; *p && pos < outSize - 1; p++) out[pos++] = *p;
	out[pos] = '\0';
}

static VOID ListInit(struct List *l)
{
	l->lh_Head = (struct Node *)&l->lh_Tail;
	l->lh_Tail = NULL;
	l->lh_TailPred = (struct Node *)&l->lh_Head;
}

/* All the mutable state for one AskDirWindow call -- a plain local
 * struct (not static/global), since a script could in principle nest
 * askdir calls (e.g. from within a procedure), and this keeps every
 * invocation fully independent. */
struct AskDirState {
	struct Node nodes[ADIR_MAX_ENTRIES];
	char rawNames[ADIR_MAX_ENTRIES][ADIR_NAME_MAX];  /* actual filename/volume name, used for navigation */
	char dispNames[ADIR_MAX_ENTRIES][ADIR_NAME_MAX]; /* "<DRW> name" or plain volume name, used as ln_Name */
	struct List list;
	UWORD count;

	char curPath[NI_MAX_PATH];
	BOOL showingDrives;

	struct Window *win;
	struct Gadget *listGad;
	struct Gadget *drawerGad;

	char promptWrapped[1024];
	UWORD promptLeft, promptTop, promptLineH;

	WORD dblSel;
	ULONG dblSec, dblMic;
};

/* Populates the listview with the subdirectories of st->curPath
 * ("<DRW> name" display, matching real Installer's own convention),
 * or -- if the drawer can't even be locked (nonexistent, media not
 * present) -- leaves the list empty rather than failing outright; the
 * user can still Parent Drawer/Show Drives/type a path manually. */
static VOID RescanDirectory(struct AskDirState *st)
{
	BPTR lock;
	struct FileInfoBlock *fib;
	APTR saved;

	st->count = 0;
	ListInit(&st->list);

	SuppressVolumeRequests(&saved);
	lock = Lock(st->curPath, ACCESS_READ);
	if (lock) {
		fib = AllocMem(sizeof(struct FileInfoBlock), MEMF_CLEAR);
		if (fib) {
			if (Examine(lock, fib)) {
				while (ExNext(lock, fib) && st->count < ADIR_MAX_ENTRIES) {
					if (fib->fib_DirEntryType > 0) {
						ULONG i = 0;
						STRPTR p;
						char *raw = st->rawNames[st->count];
						char *disp = st->dispNames[st->count];

						for (p = fib->fib_FileName; *p && i < ADIR_NAME_MAX - 1; i++)
							raw[i] = *p++;
						raw[i] = '\0';

						i = 0;
						for (p = (STRPTR)"<DRW> "; *p && i < ADIR_NAME_MAX - 1; i++)
							disp[i] = *p++;
						for (p = raw; *p && i < ADIR_NAME_MAX - 1; i++)
							disp[i] = *p++;
						disp[i] = '\0';

						st->nodes[st->count].ln_Name = disp;
						st->nodes[st->count].ln_Type = NT_USER;
						st->nodes[st->count].ln_Pri = 0;
						AddTail(&st->list, &st->nodes[st->count]);
						st->count++;
					}
				}
			}
			FreeMem(fib, sizeof(struct FileInfoBlock));
		}
		UnLock(lock);
	}
	RestoreVolumeRequests(saved);

	if (st->win && st->listGad)
		ForceListRedraw(st->listGad, st->win, &st->list);
	if (st->win && st->drawerGad) {
		struct TagItem t[] = { { GTST_String, (ULONG)st->curPath }, { TAG_DONE, 0 } };
		GT_SetGadgetAttrsA(st->drawerGad, st->win, NULL, t);
	}
}

/* Populates the listview with every mounted volume/device name
 * (Show Drives). BSTR/BADDR handling per real AmigaDOS DosList
 * convention (dol_Name is a BCPL string: a length byte followed by
 * that many characters, addressed via BADDR()). */
static VOID RescanDrives(struct AskDirState *st)
{
	struct DosList *dl;
	struct DosList *entry;
	ULONG flags = LDF_VOLUMES | LDF_DEVICES;

	st->count = 0;
	ListInit(&st->list);

	dl = LockDosList(flags | LDF_READ);
	entry = dl;
	while ((entry = NextDosEntry(entry, flags)) != NULL && st->count < ADIR_MAX_ENTRIES) {
		UBYTE *bstr = (UBYTE *)BADDR(entry->dol_Name);
		UBYTE len = bstr[0];
		ULONG i, j = 0;
		char *raw = st->rawNames[st->count];
		char *disp = st->dispNames[st->count];

		for (i = 0; i < len && j < ADIR_NAME_MAX - 2; i++, j++)
			raw[j] = bstr[1 + i];
		raw[j++] = ':';
		raw[j] = '\0';

		{
			STRPTR p;
			ULONG k = 0;
			for (p = raw; *p && k < ADIR_NAME_MAX - 1; k++)
				disp[k] = *p++;
			disp[k] = '\0';
		}

		st->nodes[st->count].ln_Name = disp;
		st->nodes[st->count].ln_Type = NT_USER;
		st->nodes[st->count].ln_Pri = 0;
		AddTail(&st->list, &st->nodes[st->count]);
		st->count++;
	}
	UnLockDosList(flags | LDF_READ);

	if (st->win && st->listGad)
		ForceListRedraw(st->listGad, st->win, &st->list);
}

/* The prompt is genuinely multi-line/word-wrapped -- unlike the other
 * gadgets (auto-refreshed by GadTools), this is drawn directly onto
 * the window's RastPort, so it must be repainted both at window-open
 * AND from the IDCMP_REFRESHWINDOW case: this window uses
 * WFLG_SIMPLE_REFRESH (matching DiskPart's own dialogs), under which
 * Intuition does NOT restore arbitrary manual drawing when the window
 * is uncovered -- only GT_BeginRefresh/GT_EndRefresh restores
 * GadTools-managed gadgets. DiskPart's own dialogs never hit this
 * because they draw nothing manually outside gadgets. */
static VOID PaintPrompt(struct AskDirState *st)
{
	STRPTR p = st->promptWrapped;
	UWORD y = st->promptTop + st->promptLineH;

	SetAPen(st->win->RPort, 1);
	while (*p) {
		STRPTR lineStart = p;
		LONG len = 0;
		while (*p && *p != '\n') { p++; len++; }
		Move(st->win->RPort, st->promptLeft, y);
		Text(st->win->RPort, (CONST_STRPTR)lineStart, len);
		if (*p == '\n') p++;
		y += st->promptLineH;
	}
}

static VOID ShowHelpPopup(STRPTR helpText)
{
	struct Library *IntuitionBase = OpenLibrary((STRPTR)"intuition.library", 37);
	struct EasyStruct es;
	char wrapped[1024];

	if (!IntuitionBase)
		return;

	WordWrap(helpText && helpText[0] ? helpText : (STRPTR)"No help available", wrapped, sizeof(wrapped));

	es.es_StructSize = sizeof(struct EasyStruct);
	es.es_Flags = 0;
	es.es_Title = (STRPTR)"NewInstall";
	es.es_TextFormat = (STRPTR)wrapped;
	es.es_GadgetFormat = (STRPTR)"Continue";
	EasyRequestArgs(NULL, &es, NULL, NULL);

	CloseLibrary(IntuitionBase);
}

static VOID ShowErrorPopup(STRPTR msg)
{
	struct Library *IntuitionBase = OpenLibrary((STRPTR)"intuition.library", 37);
	struct EasyStruct es;

	if (!IntuitionBase)
		return;

	es.es_StructSize = sizeof(struct EasyStruct);
	es.es_Flags = 0;
	es.es_Title = (STRPTR)"NewInstall";
	es.es_TextFormat = (STRPTR)msg;
	es.es_GadgetFormat = (STRPTR)"Continue";
	EasyRequestArgs(NULL, &es, NULL, NULL);

	CloseLibrary(IntuitionBase);
}

/* Small sub-window: one string gadget + OK/Cancel, same CreateContext/
 * OpenWindowTagList/event-loop/cleanup shape as AskDirWindow itself
 * just at a fraction of the scale. Returns TRUE (with newName filled)
 * on OK with a non-empty name, FALSE on Cancel/close/any setup
 * failure. */
static BOOL MakeNewDrawerDialog(struct Screen *scr, APTR vi, char *newName, ULONG newNameSize)
{
	struct Gadget *glist = NULL, *gctx, *strGad = NULL, *prev;
	struct Window *win = NULL;
	struct NewGadget ng;
	BOOL result = FALSE;
	UWORD fontH = scr->Font->ta_YSize;
	UWORD borL = scr->WBorLeft;
	UWORD borT = (UWORD)(scr->WBorTop + fontH + 1);
	UWORD borR = scr->WBorRight;
	UWORD borB = scr->WBorBottom;
	UWORD winW = 280;
	UWORD innerW = winW - borL - borR;
	UWORD pad = 3;
	UWORD rowH = fontH + 4;
	UWORD winH = (UWORD)(borT + pad + rowH + pad + rowH + pad + borB);
	char nameBuf[ADIR_NAME_MAX];

	nameBuf[0] = '\0';
	newName[0] = '\0';

	gctx = CreateContext(&glist);
	if (!gctx)
		return FALSE;

	memset(&ng, 0, sizeof(ng));
	ng.ng_VisualInfo = vi;
	ng.ng_TextAttr = scr->Font;
	ng.ng_LeftEdge = borL + pad;
	ng.ng_TopEdge = borT + pad;
	ng.ng_Width = innerW - pad * 2;
	ng.ng_Height = rowH;
	ng.ng_GadgetText = (STRPTR)"New drawer name:";
	ng.ng_GadgetID = 1;
	ng.ng_Flags = PLACETEXT_ABOVE;
	{
		struct TagItem st[] = { { GTST_String, (ULONG)nameBuf }, { GTST_MaxChars, ADIR_NAME_MAX - 1 }, { TAG_DONE, 0 } };
		strGad = CreateGadgetA(STRING_KIND, gctx, &ng, st);
		if (!strGad)
			goto cleanup;
		prev = strGad;
	}

	{
		UWORD half = (UWORD)((innerW - pad * 3) / 2);
		struct TagItem bt[] = { { TAG_DONE, 0 } };

		ng.ng_TopEdge = (WORD)(borT + pad + rowH + pad);
		ng.ng_Width = half;
		ng.ng_Height = rowH;
		ng.ng_Flags = PLACETEXT_IN;
		ng.ng_LeftEdge = borL + pad;
		ng.ng_GadgetText = (STRPTR)"OK";
		ng.ng_GadgetID = 2;
		prev = CreateGadgetA(BUTTON_KIND, prev, &ng, bt);
		if (!prev)
			goto cleanup;

		ng.ng_LeftEdge = (WORD)(borL + pad + half + pad);
		ng.ng_GadgetText = (STRPTR)"Cancel";
		ng.ng_GadgetID = 3;
		prev = CreateGadgetA(BUTTON_KIND, prev, &ng, bt);
		if (!prev)
			goto cleanup;
	}

	{
		struct TagItem wt[] = {
			{ WA_Left,      (ULONG)((scr->Width  - winW) / 2) },
			{ WA_Top,       (ULONG)((scr->Height - winH) / 2) },
			{ WA_Width,     winW }, { WA_Height, winH },
			{ WA_Title,     (ULONG)(STRPTR)"Make New Drawer" },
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
	ActivateGadget(strGad, win, NULL);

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
					running = FALSE;
					break;
				case IDCMP_REFRESHWINDOW:
					GT_BeginRefresh(win);
					GT_EndRefresh(win, TRUE);
					break;
				case IDCMP_GADGETUP:
					if (gad->GadgetID == 2) {
						STRPTR cur = NULL;
						struct TagItem gt[] = { { GTST_String, (ULONG)&cur }, { TAG_DONE, 0 } };
						GT_GetGadgetAttrsA(strGad, win, NULL, gt);
						if (cur && cur[0]) {
							ULONG i = 0;
							STRPTR p;
							for (p = cur; *p && i < newNameSize - 1; i++)
								newName[i] = *p++;
							newName[i] = '\0';
							result = TRUE;
						}
						running = FALSE;
					} else if (gad->GadgetID == 3) {
						running = FALSE;
					}
					break;
				default:
					break;
				}
			}
		}
	}

cleanup:
	if (win) { RemoveGList(win, glist, -1); CloseWindow(win); }
	if (glist) FreeGadgets(glist);
	return result;
}

enum AskDirResult AskDirWindow(struct EvalCtx *ctx, STRPTR prompt, STRPTR helpText,
	STRPTR defaultPath, STRPTR *outPath)
{
	struct AskDirState *st;
	struct Screen *scr = NULL;
	APTR vi = NULL;
	struct Gadget *glist = NULL, *gctx, *prev;
	struct Gadget *procGad = NULL, *parentGad = NULL, *drivesGad = NULL;
	struct Gadget *makedirGad = NULL, *abortGad = NULL, *helpGad = NULL;
	struct Window *win = NULL;
	struct NewGadget ng;
	enum AskDirResult result = ASKDIR_SETUP_FAILED;
	UWORD fontH, borL, borT, borR, borB, winW, innerW, pad, rowH;
	UWORD promptLines, promptH, listH, winH;
	STRPTR p;

	st = AllocMem(sizeof(struct AskDirState), MEMF_CLEAR);
	if (!st)
		return ASKDIR_SETUP_FAILED;

	if (defaultPath && defaultPath[0] && VolumeExists(defaultPath)) {
		ULONG i = 0;
		for (p = defaultPath; *p && i < sizeof(st->curPath) - 1; i++)
			st->curPath[i] = *p++;
		st->curPath[i] = '\0';
	} else {
		st->curPath[0] = 'S'; st->curPath[1] = 'Y'; st->curPath[2] = 'S'; st->curPath[3] = ':'; st->curPath[4] = '\0';
	}

	WordWrap(prompt && prompt[0] ? prompt : (STRPTR)"Please select a directory:", st->promptWrapped, sizeof(st->promptWrapped));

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
	/* Wide enough for WordWrap()'s fixed 60-column wrap point -- unlike
	 * EasyRequestArgs alerts (which auto-size their window to fit
	 * whatever text is wrapped to 60 columns), this window has a FIXED
	 * width for the listview/buttons below the prompt, so it must be at
	 * least as wide as those auto-sized alerts turn out to be. Found
	 * live: 400px cut off text mid-line ("...A directo") well before 60
	 * characters. */
	winW = 480;
	innerW = winW - borL - borR;
	pad = 3;
	rowH = fontH + 4;

	/* Count wrapped prompt lines (capped, so a pathological prompt can't
	 * blow the window off-screen -- WordWrap itself already bounds the
	 * total text length). */
	{
		UWORD lines = 1;
		for (p = st->promptWrapped; *p; p++)
			if (*p == '\n') lines++;
		if (lines > 6) lines = 6;
		promptLines = lines;
	}
	promptH = (UWORD)(promptLines * rowH + pad);
	listH = (UWORD)(rowH * 6);
	winH = (UWORD)(borT + pad + promptH + pad + listH + pad + rowH + pad + rowH + pad + rowH + pad + rowH + pad + borB);

	st->promptLeft = (UWORD)(borL + pad);
	st->promptTop = (UWORD)(borT + pad);
	st->promptLineH = rowH;

	gctx = CreateContext(&glist);
	if (!gctx)
		goto cleanup;

	memset(&ng, 0, sizeof(ng));
	ng.ng_VisualInfo = vi;
	ng.ng_TextAttr = scr->Font;

	/* Directory listview */
	ng.ng_LeftEdge = borL + pad;
	ng.ng_TopEdge = (WORD)(borT + pad + promptH + pad);
	ng.ng_Width = innerW - pad * 2;
	ng.ng_Height = listH;
	ng.ng_GadgetText = NULL;
	ng.ng_GadgetID = ADIR_LISTVIEW;
	ng.ng_Flags = 0;
	{
		/* No GTLV_ReadOnly -- that tag disables selection entirely,
		 * which would break both single-click-select and
		 * double-click-navigate. */
		struct TagItem lt[] = { { GTLV_Labels, (ULONG)&st->list }, { TAG_DONE, 0 } };
		st->listGad = CreateGadgetA(LISTVIEW_KIND, gctx, &ng, lt);
		if (!st->listGad)
			goto cleanup;
		prev = st->listGad;
	}

	/* "Selected Drawer" label (its own TEXT_KIND row) */
	ng.ng_LeftEdge = borL + pad;
	ng.ng_TopEdge = (WORD)(borT + pad + promptH + pad + listH + pad);
	ng.ng_Width = innerW - pad * 2;
	ng.ng_Height = rowH;
	ng.ng_GadgetText = (STRPTR)"Selected Drawer";
	ng.ng_GadgetID = 0;
	ng.ng_Flags = PLACETEXT_IN;
	{
		struct TagItem tt[] = { { GTTX_Text, (ULONG)(STRPTR)"" }, { GTTX_Border, TRUE }, { TAG_DONE, 0 } };
		prev = CreateGadgetA(TEXT_KIND, prev, &ng, tt);
		if (!prev)
			goto cleanup;
	}

	/* Selected Drawer string gadget, own row below the label */
	ng.ng_LeftEdge = borL + pad;
	ng.ng_TopEdge = (WORD)(borT + pad + promptH + pad + listH + pad + rowH + pad);
	ng.ng_Width = innerW - pad * 2;
	ng.ng_Height = rowH;
	ng.ng_GadgetText = NULL;
	ng.ng_GadgetID = ADIR_DRAWER;
	ng.ng_Flags = 0;
	{
		struct TagItem st_[] = { { GTST_String, (ULONG)st->curPath }, { GTST_MaxChars, NI_MAX_PATH - 1 }, { TAG_DONE, 0 } };
		st->drawerGad = CreateGadgetA(STRING_KIND, prev, &ng, st_);
		if (!st->drawerGad)
			goto cleanup;
		prev = st->drawerGad;
	}

	/* Button row 1: Proceed | Parent Drawer | Show Drives */
	{
		UWORD third = (UWORD)((innerW - pad * 4) / 3);
		WORD rowY = (WORD)(borT + pad + promptH + pad + listH + pad + rowH + pad + rowH + pad);
		struct TagItem bt[] = { { TAG_DONE, 0 } };

		ng.ng_TopEdge = rowY; ng.ng_Height = rowH; ng.ng_Width = third; ng.ng_Flags = PLACETEXT_IN;
		ng.ng_LeftEdge = (WORD)(borL + pad);
		ng.ng_GadgetText = (STRPTR)"Proceed"; ng.ng_GadgetID = ADIR_PROCEED;
		procGad = CreateGadgetA(BUTTON_KIND, prev, &ng, bt);
		if (!procGad) goto cleanup;
		prev = procGad;

		ng.ng_LeftEdge = (WORD)(borL + pad + (third + pad));
		ng.ng_GadgetText = (STRPTR)"Parent Drawer"; ng.ng_GadgetID = ADIR_PARENT;
		parentGad = CreateGadgetA(BUTTON_KIND, prev, &ng, bt);
		if (!parentGad) goto cleanup;
		prev = parentGad;

		ng.ng_LeftEdge = (WORD)(borL + pad + (third + pad) * 2);
		ng.ng_GadgetText = (STRPTR)"Show Drives"; ng.ng_GadgetID = ADIR_DRIVES;
		drivesGad = CreateGadgetA(BUTTON_KIND, prev, &ng, bt);
		if (!drivesGad) goto cleanup;
		prev = drivesGad;
	}

	/* Button row 2: Make New Drawer... | Abort Install */
	{
		UWORD half = (UWORD)((innerW - pad * 3) / 2);
		WORD rowY = (WORD)(borT + pad + promptH + pad + listH + pad + rowH + pad + rowH + pad + rowH + pad);
		struct TagItem bt[] = { { TAG_DONE, 0 } };

		ng.ng_TopEdge = rowY; ng.ng_Height = rowH; ng.ng_Width = half; ng.ng_Flags = PLACETEXT_IN;
		ng.ng_LeftEdge = (WORD)(borL + pad);
		ng.ng_GadgetText = (STRPTR)"Make New Drawer..."; ng.ng_GadgetID = ADIR_MAKEDIR;
		makedirGad = CreateGadgetA(BUTTON_KIND, prev, &ng, bt);
		if (!makedirGad) goto cleanup;
		prev = makedirGad;

		ng.ng_LeftEdge = (WORD)(borL + pad + half + pad);
		ng.ng_GadgetText = (STRPTR)"Abort Install"; ng.ng_GadgetID = ADIR_ABORT;
		abortGad = CreateGadgetA(BUTTON_KIND, prev, &ng, bt);
		if (!abortGad) goto cleanup;
		prev = abortGad;
	}

	/* Help... row */
	{
		WORD rowY = (WORD)(borT + pad + promptH + pad + listH + pad + rowH + pad + rowH + pad + rowH + pad + rowH + pad);
		struct TagItem bt[] = { { TAG_DONE, 0 } };

		ng.ng_TopEdge = rowY; ng.ng_Height = rowH; ng.ng_Width = innerW - pad * 2; ng.ng_Flags = PLACETEXT_IN;
		ng.ng_LeftEdge = (WORD)(borL + pad);
		ng.ng_GadgetText = (STRPTR)"Help..."; ng.ng_GadgetID = ADIR_HELP;
		helpGad = CreateGadgetA(BUTTON_KIND, prev, &ng, bt);
		if (!helpGad) goto cleanup;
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

	st->win = win;

	GT_RefreshWindow(win, NULL);
	PaintPrompt(st);
	RescanDirectory(st);
	ActivateGadget(st->drawerGad, win, NULL);

	{
		BOOL running = TRUE;
		while (running) {
			struct IntuiMessage *imsg;
			WaitPort(win->UserPort);
			while ((imsg = GT_GetIMsg(win->UserPort)) != NULL) {
				ULONG iclass = imsg->Class;
				UWORD code = imsg->Code;
				ULONG evSec = imsg->Seconds, evMic = imsg->Micros;
				struct Gadget *gad = (struct Gadget *)imsg->IAddress;
				GT_ReplyIMsg(imsg);

				switch (iclass) {
				case IDCMP_CLOSEWINDOW:
					ctx->done = TRUE;
					ctx->success = FALSE;
					result = ASKDIR_ABORTED;
					running = FALSE;
					break;

				case IDCMP_REFRESHWINDOW:
					GT_BeginRefresh(win);
					GT_EndRefresh(win, TRUE);
					PaintPrompt(st);
					break;

				case IDCMP_GADGETUP:
					switch (gad->GadgetID) {
					case ADIR_LISTVIEW: {
						WORD sel = (WORD)code;
						BOOL isDbl = (sel >= 0 && sel == st->dblSel &&
							QuickDoubleClick(st->dblSec, st->dblMic, evSec, evMic));
						st->dblSel = sel;
						st->dblSec = evSec;
						st->dblMic = evMic;
						if (isDbl && sel >= 0 && sel < (WORD)st->count) {
							if (st->showingDrives) {
								ULONG i = 0;
								for (p = st->rawNames[sel]; *p && i < sizeof(st->curPath) - 1; i++)
									st->curPath[i] = *p++;
								st->curPath[i] = '\0';
								st->showingDrives = FALSE;
							} else {
								char next[NI_MAX_PATH];
								TackOn(next, sizeof(next), st->curPath, st->rawNames[sel]);
								{
									ULONG i = 0;
									for (p = next; *p && i < sizeof(st->curPath) - 1; i++)
										st->curPath[i] = *p++;
									st->curPath[i] = '\0';
								}
							}
							RescanDirectory(st);
						}
						break;
					}
					case ADIR_PROCEED: {
						STRPTR cur = NULL;
						struct TagItem gt[] = { { GTST_String, (ULONG)&cur }, { TAG_DONE, 0 } };
						char *buf;
						GT_GetGadgetAttrsA(st->drawerGad, win, NULL, gt);
						buf = ArenaAlloc(ctx->arena, NI_MAX_PATH);
						if (buf) {
							ULONG i = 0;
							STRPTR s = cur ? cur : (STRPTR)st->curPath;
							for (; *s && i < NI_MAX_PATH - 1; i++)
								buf[i] = *s++;
							buf[i] = '\0';
							*outPath = buf;
							result = ASKDIR_OK;
						} else {
							result = ASKDIR_SETUP_FAILED;
						}
						running = FALSE;
						break;
					}
					case ADIR_PARENT: {
						BPTR lock, parent;
						APTR saved;
						SuppressVolumeRequests(&saved);
						lock = Lock(st->curPath, ACCESS_READ);
						if (lock) {
							parent = ParentDir(lock);
							UnLock(lock);
							if (parent) {
								char parentPath[NI_MAX_PATH];
								if (NameFromLock(parent, (STRPTR)parentPath, sizeof(parentPath))) {
									ULONG i = 0;
									for (p = (STRPTR)parentPath; *p && i < sizeof(st->curPath) - 1; i++)
										st->curPath[i] = *p++;
									st->curPath[i] = '\0';
								}
								UnLock(parent);
							}
						}
						RestoreVolumeRequests(saved);
						st->showingDrives = FALSE;
						RescanDirectory(st);
						break;
					}
					case ADIR_DRIVES:
						st->showingDrives = TRUE;
						RescanDrives(st);
						break;
					case ADIR_MAKEDIR: {
						char newName[ADIR_NAME_MAX];
						if (MakeNewDrawerDialog(scr, vi, newName, sizeof(newName))) {
							char newPath[NI_MAX_PATH];
							BPTR lock;
							APTR saved;
							TackOn(newPath, sizeof(newPath), st->curPath, newName);
							SuppressVolumeRequests(&saved);
							lock = CreateDir((STRPTR)newPath);
							RestoreVolumeRequests(saved);
							if (lock) {
								UnLock(lock);
								{
									ULONG i = 0;
									for (p = (STRPTR)newPath; *p && i < sizeof(st->curPath) - 1; i++)
										st->curPath[i] = *p++;
									st->curPath[i] = '\0';
								}
								st->showingDrives = FALSE;
								RescanDirectory(st);
							} else {
								ShowErrorPopup((STRPTR)"Could not create that drawer.");
							}
						}
						break;
					}
					case ADIR_ABORT:
						ctx->done = TRUE;
						ctx->success = FALSE;
						result = ASKDIR_ABORTED;
						running = FALSE;
						break;
					case ADIR_HELP:
						ShowHelpPopup(helpText);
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
	if (GfxBase)      { CloseLibrary(GfxBase); GfxBase = NULL; }
	if (GadToolsBase) { CloseLibrary(GadToolsBase); GadToolsBase = NULL; }
	if (IntuitionBase){ CloseLibrary(IntuitionBase); IntuitionBase = NULL; }
	FreeMem(st, sizeof(struct AskDirState));
	return result;
}
