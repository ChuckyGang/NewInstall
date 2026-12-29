/* askfile/askdir/askstring/asknumber/askchoice/askoptions/askbool/
 * askdisk -- see eval.c's PrimTable.
 *
 * askfile/askdir use real asl.library file requesters (the standard,
 * single-call AllocAslRequestTags()/AslRequestTags() pattern -- no
 * custom window code needed). askbool uses intuition.library's
 * EasyRequestArgs(), the same call BartTemp's own src/main.c already
 * uses successfully.
 *
 * askstring/asknumber/askchoice/askoptions read real answers from the
 * process's own console (Input()/Output() -- either an inherited Shell
 * console, or the CON: window main.c opens for a Workbench launch) via
 * plain NILogPrintf()/FGets(), rather than a custom Intuition window with
 * gadgets (no stock ASL/EasyRequest primitive does free-form text/list
 * entry, and that's real, substantial GUI work for later). This is a
 * deliberate debug-now/prettify-later tradeoff: it makes real scripts'
 * real questions visible and answerable today, at much lower cost than
 * building custom gadgetry.
 *
 * askchoice's return value: the guide's "Functions" node describes it
 * as a bitmask, but real-world scripts (confirmed against RTGMaster's
 * own Install script) compare the result directly against plain
 * 0-based indices (`(if (= pick 1) ...)` for choice index 1) and
 * describe `default` as "the number of the default choice" -- so this
 * returns a plain index, matching actual script expectations over the
 * literal doc wording. askoptions (checkboxes, multiple can be true)
 * genuinely is a bitmask -- confirmed by real scripts using e.g.
 * `(default 63)` to mean "check all N boxes", which only makes sense as
 * bit-per-choice.
 */
#include <exec/types.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <intuition/intuition.h>
#include <libraries/asl.h>
#include <utility/tagitem.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/asl.h>

#include "eval.h"
#include "ui.h"
#include "../lib/niapi.h"
#include "nilog.h"

/* ASL's file requester is well known to leave the calling process's
 * current directory pointed at wherever the user last navigated in the
 * GUI browser, as a side effect of AslRequest() -- it doesn't restore it
 * itself. Found via a real script (RTGMaster) whose OWN subsequent
 * relative-path `source` lookups (`(copyfiles (source "demos") ...
 * (all))`, five separate calls) all silently failed after its one
 * `askdir` call, even though CurrentDir() was correctly pointed at the
 * script's own directory beforehand (runscript.c's ParentDir/CurrentDir
 * fix) and identical relative lookups worked fine earlier in the very
 * same script, before askdir ran. Saving/restoring the process's own
 * pr_CurrentDir around the requester call is the standard AmigaOS
 * defense against this. */
static BPTR SaveCurrentDir(VOID)
{
	struct Process *me = (struct Process *)FindTask(NULL);
	return DupLock(me->pr_CurrentDir);
}

static VOID RestoreCurrentDir(BPTR saved)
{
	if (saved)
		UnLock(CurrentDir(saved));
}

static LONG ParseNum(STRPTR s)
{
	BOOL neg = FALSE;
	LONG v = 0;
	if (*s == '-') { neg = TRUE; s++; }
	while (*s >= '0' && *s <= '9')
		v = v * 10 + (*s++ - '0');
	return neg ? -v : v;
}


static BOOL StrEqCI(STRPTR a, STRPTR b)
{
	for (;;) {
		char ca = (*a >= 'a' && *a <= 'z') ? (char)(*a - 32) : *a;
		char cb = (*b >= 'a' && *b <= 'z') ? (char)(*b - 32) : *b;
		if (ca != cb)
			return FALSE;
		if (!*a)
			return TRUE;
		a++; b++;
	}
}

/* Like FindKeywordArg, but returns the whole `(keyword val1 val2 ...)`
 * list node instead of auto-evaluating a single child -- needed for
 * `choices'/`range', which carry more than one value. */
static struct SExpr *FindKeywordList(struct SExpr *call, STRPTR keyword)
{
	UWORD i;
	for (i = 1; i < call->nchild; i++) {
		struct SExpr *child = call->u.children[i];
		if (child->type == SX_LIST && child->nchild >= 1 &&
			child->u.children[0]->type == SX_SYMBOL &&
			StrEqCI(child->u.children[0]->u.text, keyword))
			return child;
	}
	return NULL;
}

/* Returns FALSE when FGets() fails -- which, on a Workbench-launched
 * console window (see main.c's RunFromWorkbench), is what happens the
 * instant the user clicks the window's close gadget. Callers treat
 * FALSE as "the user wants out", aborting the whole install rather than
 * silently falling back to a default, which is what "no way to exit"
 * looked like before this. */
static VOID TrimEol(char *buf)
{
	ULONG len = 0;
	while (buf[len])
		len++;
	while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r'))
		buf[--len] = '\0';
}

static BOOL ReadConsoleLine(char *buf, ULONG bufSize)
{
	STRPTR r = FGets(Input(), buf, bufSize);

	if (!r) {
		buf[0] = '\0';
		return FALSE;
	}
	TrimEol(buf);
	return TRUE;
}

static STRPTR CopyToArena(struct Arena *arena, STRPTR s)
{
	ULONG len = 0, i;
	char *out;
	STRPTR p;
	for (p = s; *p; p++) len++;
	out = ArenaAlloc(arena, len + 1);
	if (!out)
		return (STRPTR)"";
	for (i = 0; i <= len; i++)
		out[i] = s[i];
	return out;
}

/* Real Intuition's EasyRequestArgs() does NOT auto-wrap es_TextFormat --
 * it sizes the alert window as wide as needed to fit the text on as few
 * lines as the caller's own embedded '\n' characters dictate, with NO
 * line breaking of its own. A long single-line prompt with zero
 * embedded newlines (found live via a real MUI install: `#destdir`,
 * "Please select a place for the MUI package. A drawer called 'MUI'
 * will be created here...", ~180 chars) makes a window wider than the
 * actual screen, pushing both the prompt's own tail AND the gadget's
 * label off the visible area -- genuinely stuck (no way to see OR click
 * the only gadget), not just ugly. Scripts whose long help/prompt text
 * already breaks into paragraphs via explicit "\n\n" (AmiSSL,
 * ClassAct2Demo, ToolManager) never hit this; only an unbroken
 * single-line prompt like this one does. Wraps at the last space before
 * column WRAP_COL, preserving the caller's own existing '\n' breaks as
 * hard resets; force-breaks mid-word only if a single word alone
 * exceeds WRAP_COL (no space to break at), to keep every line bounded
 * regardless of input. */
#define WRAP_COL 60

VOID WordWrap(STRPTR src, char *out, ULONG outSize)
{
	ULONG pos = 0, col = 0, lastSpace = 0;
	BOOL haveSpace = FALSE;
	STRPTR p;

	for (p = src; *p && pos < outSize - 1; p++) {
		if (*p == '\n') {
			out[pos++] = *p;
			col = 0;
			haveSpace = FALSE;
			continue;
		}
		if (*p == ' ') {
			lastSpace = pos;
			haveSpace = TRUE;
		}
		out[pos++] = *p;
		col++;
		if (col >= WRAP_COL) {
			if (haveSpace) {
				out[lastSpace] = '\n';
				col = pos - lastSpace - 1;
			} else if (pos < outSize - 1) {
				out[pos++] = '\n';
				col = 0;
			}
			haveSpace = FALSE;
		}
	}
	out[pos] = '\0';
}

/* The bare ASL file/dir requester has nowhere to show a real sentence --
 * ASLFR_TitleText is a single-line window titlebar, which either
 * truncates a real script's actual descriptive `prompt` (e.g. DiskSalv4's
 * own "In which disk or drawer should DiskSalv 4 be installed?") or, as
 * found via a real double-click test, just reads as a meaningless
 * fragment with no context at all. Real Installer's own askfile/askdir
 * windows have a dedicated text area for this; building the equivalent
 * custom Intuition window is real GUI work saved for later -- showing
 * the full prompt in its own plain OK-dismissed alert first, before the
 * file/dir browser opens, gets the user the same actual information
 * with much less code. */
static VOID ShowPromptAlert(STRPTR prompt)
{
	struct Library *IntuitionBase;
	struct EasyStruct es;
	char wrapped[1024];

	if (!prompt || !prompt[0])
		return;

	IntuitionBase = OpenLibrary((STRPTR)"intuition.library", 37);
	if (!IntuitionBase)
		return;

	WordWrap(prompt, wrapped, sizeof(wrapped));

	es.es_StructSize = sizeof(struct EasyStruct);
	es.es_Flags = 0;
	es.es_Title = (STRPTR)"NewInstall";
	es.es_TextFormat = (STRPTR)wrapped;
	es.es_GadgetFormat = (STRPTR)"Continue";

	EasyRequestArgs(NULL, &es, NULL, NULL);

	CloseLibrary(IntuitionBase);
}

/* Where a drawer or file page starts: the script's default, or SYS: when it
 * has none or that is on a volume that is not there. */
static char *StartPath(struct EvalCtx *ctx, STRPTR def)
{
	char *path = ArenaAlloc(ctx->arena, NI_MAX_PATH);
	ULONG i;
	if (!path)
		return NULL;
	if (!def || !def[0] || !VolumeExists(def))
		def = (STRPTR)"SYS:";
	for (i = 0; def[i] && i < NI_MAX_PATH - 1; i++)
		path[i] = def[i];
	path[i] = '\0';
	return path;
}

/* Without (newpath) a drawer that is not there becomes the nearest one above
 * it that is (measured). */
static VOID ToExisting(char *path)
{
	struct Process *me = (struct Process *)FindTask(NULL);
	APTR window = me->pr_WindowPtr;
	me->pr_WindowPtr = (APTR)-1L;
	for (;;) {
		BPTR lock = Lock((STRPTR)path, ACCESS_READ);
		char *part;
		if (lock) { UnLock(lock); break; }
		part = (char *)PathPart((STRPTR)path);
		if (!*part) break;              /* only the volume is left */
		*part = '\0';
	}
	me->pr_WindowPtr = window;
}

/* Novices are never asked anything: every question answers itself with the
 * script's own default. */
static BOOL IsNovice(struct EvalCtx *ctx)
{
	return EnvGet(ctx->env, (STRPTR)"@user-level")[0] == '0';
}

STRPTR PrimAskfile(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR prompt = FindKeywordArg(ctx, call, (STRPTR)"prompt");
	STRPTR def = FindKeywordArg(ctx, call, (STRPTR)"default");
	STRPTR result = def ? def : (STRPTR)"";
	struct Library *AslBase;
	APTR req;

	if (IsNovice(ctx))
		return result;

	if (UI_IsOpen()) {
		char *path = StartPath(ctx, def);
		if (!path)
			return result;
		if (UI_AskFile(prompt ? prompt : (STRPTR)"Please select a file", FindKeywordArg(ctx, call, (STRPTR)"help"),
				path, NI_MAX_PATH) == UI_ABORT) {
			AbortByUser(ctx);
			return result;
		}
		ctx->lastAskDirResult = (STRPTR)path;
		return (STRPTR)path;
	}

	ShowPromptAlert(prompt);

	AslBase = OpenLibrary((STRPTR)"asl.library", 37);
	if (!AslBase)
		return result;

	/* AllocAslRequestTags()/AslRequestTags() are vararg convenience
	 * wrappers that need vararg-to-taglist glue code this -nostdlib
	 * toolchain doesn't provide (confirmed empirically: link fails with
	 * undefined references) -- use the plain TagItem-array forms
	 * instead, same underlying calls. */
	{
		struct TagItem tags[2];
		tags[0].ti_Tag = ASLFR_TitleText;
		tags[0].ti_Data = (ULONG)(STRPTR)"Select file";
		tags[1].ti_Tag = TAG_DONE;
		req = AllocAslRequest(ASL_FileRequest, tags);
	}
	if (req) {
		struct TagItem doneTag;
		BPTR savedDir = SaveCurrentDir();
		doneTag.ti_Tag = TAG_DONE;
		doneTag.ti_Data = 0;
		if (AslRequest(req, &doneTag)) {
			struct FileRequester *fr = (struct FileRequester *)req;
			char *buf = ArenaAlloc(ctx->arena, NI_MAX_PATH);
			if (buf) {
				ULONG pos = 0;
				STRPTR p;
				for (p = fr->fr_Drawer; p && *p && pos < NI_MAX_PATH - 2; p++)
					buf[pos++] = *p;
				if (pos > 0 && buf[pos - 1] != '/' && buf[pos - 1] != ':')
					buf[pos++] = '/';
				for (p = fr->fr_File; p && *p && pos < NI_MAX_PATH - 1; p++)
					buf[pos++] = *p;
				buf[pos] = '\0';
				result = buf;
			}
		}
		RestoreCurrentDir(savedDir);
		FreeAslRequest(req);
	}

	CloseLibrary(AslBase);
	ctx->lastAskDirResult = result;
	return result;
}

/* Checks whether path's own "volume:"/"assign:"/"device:" prefix is
 * currently mounted, WITHOUT ever calling Lock() on it -- same
 * mechanism as PrimGetassign's own fix (prim_query.c): walks the
 * in-memory DosList directly (LockDosList/FindDosEntry), which can
 * never trigger AmigaDOS's "Please insert volume X" requester since it
 * never touches media. Found live via RTGMaster's own script defaulting
 * `askdir`'s destination to "Work:" on a system with no Work: mounted
 * at all -- passing that straight through as ASLFR_InitialDrawer made
 * the ASL requester itself try to Lock() it, popping exactly that
 * insert-volume requester real Installer avoids by falling back to
 * SYS: instead. A path with no colon at all (already relative/local)
 * is treated as "fine, nothing to validate". Declared in eval.h and
 * non-static: other files need this same check too, and its hardcoded
 * well-known-assigns list is hard-won
 * knowledge that must not risk drifting between two copies. */
BOOL VolumeExists(STRPTR path)
{
	char name[64];
	ULONG i = 0;
	struct DosList *dl;
	struct DosList *entry;
	BOOL found;
	ULONG ldFlags = LDF_VOLUMES | LDF_ASSIGNS | LDF_DEVICES;

	for (; path[i] && path[i] != ':' && i < sizeof(name) - 2; i++)
		name[i] = path[i];
	if (path[i] != ':')
		return TRUE;
	name[i++] = ':';
	name[i] = '\0';

	/* Standard AmigaDOS assigns every properly booted system has before
	 * any installer ever runs -- set up by Startup-Sequence itself
	 * (LIBS:/C:/S:/DEVS:/FONTS:/L:/ENV:/ENVARC:/T:/HELP:) or hardcoded
	 * into dos.library (SYS:, RAM:), never something a script needs to
	 * be warned about. Found needed live via THREE separate real, wrong
	 * "does not exist" failures: SYS: isn't a literal DosList entry at
	 * all (a hardcoded synonym for the boot volume -- FindDosEntry()
	 * can never find it), LIBS: -- a genuine real assign -- STILL came
	 * back not-found via FindDosEntry() for reasons not fully pinned
	 * down (case-sensitivity or multi-directory-assign related), and
	 * HELP: (found via ToolManager's own askdir call for its AmigaGuide
	 * docs, whose real default destination is "HELP:") silently fell
	 * back to SYS: instead -- causing the actual file copy to land at
	 * SYS:english/ToolManager.guide while the script's own hardcoded
	 * `(run "...MultiView HELP:" @language "/ToolManager.guide")`
	 * looked under HELP: instead, "Couldn't open ToolManager.guide".
	 * Rather than keep chasing FindDosEntry()'s exact behavior for every
	 * standard name one at a time, hardcode the whole well-known set --
	 * the risk of a false "exists" for one of these on a real, booted
	 * Amiga is essentially zero, while a false "doesn't exist" silently
	 * blocks a completely ordinary install. Only genuinely
	 * script/user-defined assigns (Work:, MUI:, etc) still go through
	 * the real DosList check below. */
	{
		static STRPTR wellKnown[] = {
			(STRPTR)"SYS:", (STRPTR)"RAM:", (STRPTR)"LIBS:", (STRPTR)"C:",
			(STRPTR)"S:", (STRPTR)"DEVS:", (STRPTR)"FONTS:", (STRPTR)"L:",
			(STRPTR)"ENV:", (STRPTR)"ENVARC:", (STRPTR)"T:", (STRPTR)"HELP:", NULL
		};
		UWORD w;
		for (w = 0; wellKnown[w]; w++) {
			if (StrEqCI(name, wellKnown[w]))
				return TRUE;
		}
	}

	/* FindDosEntry() matches against dol_Name, which is stored WITHOUT
	 * the trailing ':' ("DH0", not "DH0:") -- passing the colon meant
	 * this walk never matched ANY entry, ever. This is the real,
	 * finally-pinned-down reason the LIBS: lookup "came back not-found
	 * for reasons not fully pinned down" (see the wellKnown comment
	 * above) -- and it made every device/volume outside that hardcoded
	 * list (a real "DH0:Prefs" install destination, caught live during
	 * the AHI test) fail with a false "volume not mounted". The
	 * wellKnown fast-path above stays: SYS:/RAM: are genuinely not
	 * DosList entries. */
	name[i - 1] = '\0'; /* strip the ':' for FindDosEntry */
	dl = LockDosList(ldFlags | LDF_READ);
	entry = FindDosEntry(dl, (STRPTR)name, ldFlags);
	found = entry != NULL;
	UnLockDosList(ldFlags | LDF_READ);
	return found;
}

/* Fallback path: the original prompt-alert-then-ASL-requester
 * implementation, kept for when the installation window (ui.c) could not be
 * opened -- see PrimAskdir below. */
static STRPTR PrimAskdirASL(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR prompt = FindKeywordArg(ctx, call, (STRPTR)"prompt");
	STRPTR def = FindKeywordArg(ctx, call, (STRPTR)"default");
	STRPTR result = def ? def : (STRPTR)"";
	struct Library *AslBase;
	APTR req;

	ShowPromptAlert(prompt);

	AslBase = OpenLibrary((STRPTR)"asl.library", 37);
	if (!AslBase)
		return result;

	{
		/* Opens showing the script's own `default` path (e.g.
		 * ClassAct2Demo's "SYS:Classes") when one is given, falling back
		 * to plain SYS: when the script supplied none OR the default's
		 * own volume/assign isn't actually mounted on this system (see
		 * VolumeExists' own comment -- RTGMaster's own "Work:" default,
		 * found live) -- found live via a side-by-side comparison
		 * against real Installer, whose own dialog pre-fills "Selected
		 * Drawer" with the exact same `default` value. Previously this
		 * always hardcoded "SYS:" regardless of `default`, silently
		 * dropping a real, meaningful suggested path (not just a
		 * generic starting point). */
		struct TagItem tags[4];
		BOOL useDefault = def && def[0] && VolumeExists(def);
		tags[0].ti_Tag = ASLFR_TitleText;
		tags[0].ti_Data = (ULONG)(STRPTR)"Select directory";
		tags[1].ti_Tag = ASLFR_DrawersOnly;
		tags[1].ti_Data = TRUE;
		tags[2].ti_Tag = ASLFR_InitialDrawer;
		tags[2].ti_Data = (ULONG)(STRPTR)(useDefault ? def : (STRPTR)"SYS:");
		tags[3].ti_Tag = TAG_DONE;
		req = AllocAslRequest(ASL_FileRequest, tags);
	}
	if (req) {
		struct TagItem doneTag;
		BPTR savedDir = SaveCurrentDir();
		doneTag.ti_Tag = TAG_DONE;
		doneTag.ti_Data = 0;
		if (AslRequest(req, &doneTag)) {
			struct FileRequester *fr = (struct FileRequester *)req;
			if (fr->fr_Drawer) {
				char *buf = ArenaAlloc(ctx->arena, NI_MAX_PATH);
				if (buf) {
					ULONG i = 0;
					STRPTR p;
					for (p = fr->fr_Drawer; *p && i < NI_MAX_PATH - 1; i++)
						buf[i] = *p++;
					buf[i] = '\0';
					result = buf;
				}
			}
		}
		RestoreCurrentDir(savedDir);
		FreeAslRequest(req);
	}

	CloseLibrary(AslBase);
	ctx->lastAskDirResult = result;
	return result;
}

/* The page in the installation window, or the old prompt-then-ASL way when
 * there is no window. */
STRPTR PrimAskdir(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR prompt = FindKeywordArg(ctx, call, (STRPTR)"prompt");
	STRPTR help = FindKeywordArg(ctx, call, (STRPTR)"help");
	STRPTR def = FindKeywordArg(ctx, call, (STRPTR)"default");
	char *path;

	if (IsNovice(ctx))
		return def ? def : (STRPTR)"";

	if (!UI_IsOpen() || !(path = StartPath(ctx, def)))
		return PrimAskdirASL(ctx, call);
	if (!FindFlag(call, (STRPTR)"newpath")) ToExisting(path);

	if (UI_AskDir(prompt ? prompt : (STRPTR)"Please select a drawer", help, path, NI_MAX_PATH) == UI_ABORT) {
		AbortByUser(ctx);
		path = (char *)(def ? def : (STRPTR)"");
	}
	ctx->lastAskDirResult = (STRPTR)path;
	return (STRPTR)path;
}

/* Fallback path: the original button-per-choice EasyRequestArgs popup,
 * kept for when the installation window (ui.c) could not be opened. See PrimAskbool below. */
static STRPTR PrimAskboolEasy(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR prompt = FindKeywordArg(ctx, call, (STRPTR)"prompt");
	struct SExpr *choicesList = FindKeywordList(call, (STRPTR)"choices");
	struct Library *IntuitionBase = OpenLibrary((STRPTR)"intuition.library", 37);
	struct EasyStruct es;
	LONG gadget;
	STRPTR gadgetFormat = (STRPTR)"Yes|No";
	char gadgetWithAbort[1024];
	char wrapped[1024];

	if (!IntuitionBase)
		return (STRPTR)"0";

	/* Real Installer.guide: "`choices' - change the positive and
	 * negative text. The defaults are `Yes' and `No'." First element is
	 * the positive (yes-equivalent) label, second the negative --
	 * confirmed via a real script's own `(choices "Yes" "Skip This
	 * Part")`, previously silently ignored (every askbool showed a
	 * generic Yes/No regardless of what the script actually asked). */
	if (choicesList && choicesList->nchild >= 3) {
		STRPTR pos = Eval(ctx, choicesList->u.children[1]);
		STRPTR neg = Eval(ctx, choicesList->u.children[2]);
		char *buf = ArenaAlloc(ctx->arena, NI_MAX_TOOLTYPE);
		if (buf) {
			ULONG pos_ = 0;
			STRPTR p;
			for (p = pos; *p && pos_ < NI_MAX_TOOLTYPE - 2; pos_++) buf[pos_] = *p++;
			buf[pos_++] = '|';
			for (p = neg; *p && pos_ < NI_MAX_TOOLTYPE - 1; pos_++) buf[pos_] = *p++;
			buf[pos_] = '\0';
			gadgetFormat = (STRPTR)buf;
		}
	}

	WordWrap(prompt ? prompt : (STRPTR)"Continue?", wrapped, sizeof(wrapped));

	/* Append an Abort gadget so the user always has a way out of a
	 * popup, not just the two script-defined choices (per the user's
	 * explicit direction after comparing against real Installer's
	 * persistent Proceed/Abort/Help window). Abort ends up as the
	 * rightmost gadget in the string, which EasyRequestArgs numbers 0
	 * (it counts from the right) -- so gadget==0 is now unambiguously
	 * "Abort" regardless of what pos/neg labels the script chose. */
	{
		ULONG gp = 0;
		STRPTR p;
		for (p = gadgetFormat; *p && gp < sizeof(gadgetWithAbort) - 1; gp++) gadgetWithAbort[gp] = *p++;
		for (p = (STRPTR)"|Abort"; *p && gp < sizeof(gadgetWithAbort) - 1; gp++) gadgetWithAbort[gp] = *p++;
		gadgetWithAbort[gp] = '\0';
	}

	es.es_StructSize = sizeof(struct EasyStruct);
	es.es_Flags = 0;
	es.es_Title = (STRPTR)"NewInstall";
	es.es_TextFormat = (STRPTR)wrapped;
	es.es_GadgetFormat = (STRPTR)gadgetWithAbort;

	/* EasyRequestArgs' REAL numbering (confirmed empirically live,
	 * 2026-07-13, via a DiskSalv4 test that silently took the wrong
	 * branch): the LAST gadget in the string is always 0 (typically the
	 * negative/cancel choice), and every OTHER gadget is numbered
	 * left-to-right starting at 1 -- NOT "count from the right" as
	 * originally assumed here (and in askchoice/startup-confirm/
	 * copy-confirm, all fixed together with this). For "Yes|No|Abort":
	 * Abort=0, Yes=1, No=2. Confirmed directly: clicking the leftmost
	 * gadget of a 3-gadget "Yes|Skip This Part|Abort" layout returned 1,
	 * not 2. The old 2-gadget-only code (`gadget != 0` means yes)
	 * happened to still be correct by coincidence -- Yes is always
	 * gadget 1 regardless of how many gadgets follow it. */
	gadget = EasyRequestArgs(NULL, &es, NULL, NULL);

	CloseLibrary(IntuitionBase);

	if (gadget == 0) {
		ctx->done = TRUE;
		ctx->success = FALSE;
		return (STRPTR)"0";
	}
	return gadget == 1 ? (STRPTR)"1" : (STRPTR)"0";
}

/* The page in the installation window, or the old popup when there is no
 * window. V42.6: an empty label hides the choice but keeps its number. */
STRPTR PrimAskbool(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR prompt = FindKeywordArg(ctx, call, (STRPTR)"prompt");
	STRPTR help = FindKeywordArg(ctx, call, (STRPTR)"help");
	struct SExpr *choicesList = FindKeywordList(call, (STRPTR)"choices");
	STRPTR posLabel = (STRPTR)"Yes", negLabel = (STRPTR)"No";
	BOOL yes = TRUE;
	LONG r;

	if (IsNovice(ctx)) {
		STRPTR def = FindKeywordArg(ctx, call, (STRPTR)"default");
		return (STRPTR)(def && ParseNum(def) ? "1" : "0");
	}

	/* Real Installer.guide: "`choices' - change the positive and
	 * negative text. The defaults are `Yes' and `No'." First element is
	 * the positive (yes-equivalent) label, second the negative. */
	if (choicesList && choicesList->nchild >= 3) {
		posLabel = Eval(ctx, choicesList->u.children[1]);
		negLabel = Eval(ctx, choicesList->u.children[2]);
	}

	r = UI_AskBool(prompt ? prompt : (STRPTR)"Continue?", help, posLabel, negLabel, &yes);
	if (r == UI_FAILED)
		return PrimAskboolEasy(ctx, call);
	if (r == UI_ABORT) {
		AbortByUser(ctx);
		return (STRPTR)"0";
	}
	return yes ? (STRPTR)"1" : (STRPTR)"0";
}

/* Clicking the console window's close gadget (see main.c's
 * RunFromWorkbench) makes ReadConsoleLine fail -- treat that as the
 * user wanting out entirely, same as an explicit (abort), rather than
 * silently proceeding with a default. */
static VOID AbortViaClosedWindow(struct EvalCtx *ctx)
{
	ctx->done = TRUE;
	ctx->success = FALSE;
}

STRPTR PrimAskstring(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR prompt = FindKeywordArg(ctx, call, (STRPTR)"prompt");
	STRPTR def = FindKeywordArg(ctx, call, (STRPTR)"default");
	char buf[256];

	if (IsNovice(ctx))
		return def ? def : (STRPTR)"";

	if (UI_IsOpen()) {
		char *text = ArenaAlloc(ctx->arena, sizeof(buf));
		ULONG i = 0;
		if (!text)
			return def ? def : (STRPTR)"";
		if (def)
			for (; def[i] && i < sizeof(buf) - 1; i++) text[i] = def[i];
		text[i] = '\0';
		if (UI_AskString(prompt ? prompt : (STRPTR)"Enter a value:", FindKeywordArg(ctx, call, (STRPTR)"help"),
				NULL, text, sizeof(buf)) == UI_ABORT) {
			AbortByUser(ctx);
			return def ? def : (STRPTR)"";
		}
		return (STRPTR)text;
	}

	NILogPrintf("%s\n", (ULONG)(STRPTR)(prompt ? prompt : (STRPTR)"Enter a value:"));
	NILogPrintf("[%s]: ", (ULONG)(STRPTR)(def ? def : (STRPTR)""));
	Flush(Output());
	if (!ReadConsoleLine(buf, sizeof(buf))) {
		AbortViaClosedWindow(ctx);
		return def ? def : (STRPTR)"";
	}

	if (!buf[0])
		return def ? def : (STRPTR)"";
	return CopyToArena(ctx->arena, (STRPTR)buf);
}

STRPTR PrimAsknumber(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR prompt = FindKeywordArg(ctx, call, (STRPTR)"prompt");
	STRPTR defStr = FindKeywordArg(ctx, call, (STRPTR)"default");
	struct SExpr *rangeList = FindKeywordList(call, (STRPTR)"range");
	LONG def = defStr ? ParseNum(defStr) : 0;
	LONG lo = 0, hi = 0x7fffffff;
	char buf[32];
	LONG val;

	if (rangeList && rangeList->nchild >= 3) {
		lo = ParseNum(Eval(ctx, rangeList->u.children[1]));
		hi = ParseNum(Eval(ctx, rangeList->u.children[2]));
	} else if (def < 0) {
		/* Per the guide: a negative default with no explicit range
		 * extends the allowed range downward to include it. */
		lo = def;
	}

	if (IsNovice(ctx))
		return FormatNumber(ctx->arena, def < lo ? lo : def > hi ? hi : def);

	if (UI_IsOpen()) {
		STRPTR help = FindKeywordArg(ctx, call, (STRPTR)"help");
		char range[64];
		ULONG n = 0, k;
		BOOL haveRange = rangeList && rangeList->nchild >= 3;
		STRPTR s, parts[4];

		if (haveRange) {
			parts[0] = (STRPTR)"Valid range is ";
			parts[1] = FormatNumber(ctx->arena, lo);
			parts[2] = (STRPTR)" to ";
			parts[3] = FormatNumber(ctx->arena, hi);
			for (k = 0; k < 4; k++)
				for (s = parts[k]; *s && n < sizeof(range) - 1; ) range[n++] = *s++;
			range[n] = '\0';
		}
		s = FormatNumber(ctx->arena, def);
		for (k = 0; s[k]; k++) buf[k] = s[k];
		buf[k] = '\0';
		for (;;) {
			BOOL number;
			if (UI_AskString(prompt ? prompt : (STRPTR)"Enter a number:", help,
					haveRange ? (STRPTR)range : NULL, buf, 12) == UI_ABORT) {
				AbortByUser(ctx);
				return FormatNumber(ctx->arena, def);
			}
			s = (STRPTR)buf;
			if (*s == '-' || *s == '+') s++;
			for (number = *s != '\0'; *s; s++)
				if (*s < '0' || *s > '9') number = FALSE;
			val = ParseNum((STRPTR)buf);
			if (number && val >= lo && val <= hi)
				return FormatNumber(ctx->arena, val);
			UI_Notice((STRPTR)"Please try again...", !number ? (STRPTR)"That is not a number." :
				haveRange ? (STRPTR)range : (STRPTR)"That number can't be used here.");
		}
	}

	NILogPrintf("%s\n", (ULONG)(STRPTR)(prompt ? prompt : (STRPTR)"Enter a number:"));
	NILogPrintf("[%ld]: ", (ULONG)def);
	Flush(Output());
	if (!ReadConsoleLine(buf, sizeof(buf))) {
		AbortViaClosedWindow(ctx);
		return FormatNumber(ctx->arena, def);
	}

	val = buf[0] ? ParseNum((STRPTR)buf) : def;
	if (val < lo) val = lo;
	if (val > hi) val = hi;
	return FormatNumber(ctx->arena, val);
}

#define ASKCHOICE_MAX 32

/* Converted from a plain console type-a-number prompt to a real,
 * clickable EasyRequestArgs() dialog -- the same proven mechanism
 * askbool already uses successfully, just with N labeled gadgets
 * instead of 2. Not a byte-for-byte visual match for real Installer's
 * own askchoice window (per explicit user direction: doesn't need to
 * look identical, just needs to convey the same information), but a
 * real clickable choice beats typing a number blind.
 *
 * EasyRequestArgs numbers the LAST gadget 0 and every other gadget
 * left-to-right starting at 1 (see askbool's own comment for how this
 * was confirmed empirically live and corrected everywhere at once) --
 * since the gadget string is built left-to-right in the SAME order as
 * the script's own choice list, the mapping is simply `visiblePosition
 * = gadgetResult - 1`. V42.6's "an empty choice string is hidden but
 * keeps its index/bit number" is handled by tracking a separate
 * visible->real index map, since an empty label can't become a usable
 * gadget at all.
 *
 * No native "default" concept in EasyRequestArgs (no pre-focused
 * gadget) -- appended to the prompt text instead, so the information
 * is still conveyed even though the interaction differs slightly. */
/* Fallback path: the original button-per-choice EasyRequestArgs popup,
 * kept for when the installation window (ui.c) could not be opened. See PrimAskchoice below. */
static STRPTR PrimAskchoiceEasy(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR prompt = FindKeywordArg(ctx, call, (STRPTR)"prompt");
	STRPTR defStr = FindKeywordArg(ctx, call, (STRPTR)"default");
	struct SExpr *choicesList = FindKeywordList(call, (STRPTR)"choices");
	LONG def = defStr ? ParseNum(defStr) : 0;
	struct Library *IntuitionBase;
	struct EasyStruct es;
	char promptBuf[1024];
	char gadgetBuf[1024];
	char wrapped[1024];
	UWORD realIndex[ASKCHOICE_MAX];
	UWORD visibleCount = 0;
	ULONG gpos = 0;
	LONG gadget, picked;
	UWORD i;

	IntuitionBase = OpenLibrary((STRPTR)"intuition.library", 37);
	if (!IntuitionBase)
		return FormatNumber(ctx->arena, def);

	{
		ULONG ppos = 0;
		STRPTR s = prompt ? prompt : (STRPTR)"Choose one:";
		STRPTR p;
		for (p = s; *p && ppos < sizeof(promptBuf) - 1; ppos++) promptBuf[ppos] = *p++;
		promptBuf[ppos] = '\0';
	}

	if (choicesList) {
		for (i = 1; i < choicesList->nchild && visibleCount < ASKCHOICE_MAX; i++) {
			STRPTR label = Eval(ctx, choicesList->u.children[i]);
			if (!label[0]) /* V42.6: empty label hides the choice, keeps its index */
				continue;
			if (visibleCount > 0 && gpos < sizeof(gadgetBuf) - 1)
				gadgetBuf[gpos++] = '|';
			{
				STRPTR p;
				for (p = label; *p && gpos < sizeof(gadgetBuf) - 1; gpos++) gadgetBuf[gpos] = *p++;
			}
			/* No native "default" concept in EasyRequestArgs (no
			 * pre-focused gadget) -- append the default choice's own
			 * label to the prompt text instead, so that information is
			 * still conveyed even though the interaction differs. */
			if ((LONG)(i - 1) == def) {
				ULONG ppos = 0;
				STRPTR p;
				for (p = promptBuf; *p; ppos++) p++;
				for (p = (STRPTR)"\n\n(default: "; *p && ppos < sizeof(promptBuf) - 1; ppos++) promptBuf[ppos] = *p++;
				for (p = label; *p && ppos < sizeof(promptBuf) - 1; ppos++) promptBuf[ppos] = *p++;
				for (p = (STRPTR)")"; *p && ppos < sizeof(promptBuf) - 1; ppos++) promptBuf[ppos] = *p++;
				promptBuf[ppos] = '\0';
			}
			realIndex[visibleCount++] = (UWORD)(i - 1);
		}
	}
	if (visibleCount == 0) {
		CloseLibrary(IntuitionBase);
		return FormatNumber(ctx->arena, def);
	}

	/* Append an Abort gadget after all the script's own choices, same
	 * rationale as askbool's. It lands rightmost in the string, which
	 * EasyRequestArgs numbers 0 -- every OTHER gadget (the real choices)
	 * is numbered left-to-right starting at 1, NOT "counts from the
	 * right" as originally assumed here (see askbool's own comment for
	 * how this was confirmed empirically live and fixed everywhere at
	 * once). So for "Choice0|Choice1|...|ChoiceN-1|Abort": Abort=0,
	 * Choice0=1, Choice1=2, ..., ChoiceN-1=N. */
	{
		STRPTR p;
		if (gpos < sizeof(gadgetBuf) - 1) gadgetBuf[gpos++] = '|';
		for (p = (STRPTR)"Abort"; *p && gpos < sizeof(gadgetBuf) - 1; gpos++) gadgetBuf[gpos] = *p++;
	}
	gadgetBuf[gpos] = '\0';

	WordWrap((STRPTR)promptBuf, wrapped, sizeof(wrapped));

	es.es_StructSize = sizeof(struct EasyStruct);
	es.es_Flags = 0;
	es.es_Title = (STRPTR)"NewInstall";
	es.es_TextFormat = (STRPTR)wrapped;
	es.es_GadgetFormat = (STRPTR)gadgetBuf;

	gadget = EasyRequestArgs(NULL, &es, NULL, NULL);
	CloseLibrary(IntuitionBase);

	if (gadget == 0) {
		ctx->done = TRUE;
		ctx->success = FALSE;
		return FormatNumber(ctx->arena, def);
	}
	gadget--; /* gadget 1 == visible choice 0, gadget N == visible choice N-1 */

	if (gadget < 0 || gadget >= visibleCount)
		gadget = 0;
	picked = realIndex[gadget];

	return FormatNumber(ctx->arena, picked);
}

/* Per the user's own explicit direction (task #11, the last item of
 * the GUI-polish backlog): try the real radio-buttons-plus-Proceed-row
 * window first, falling back to the old button-per-choice popup only
 * if the window genuinely couldn't be set up. Same V42.6 empty-label
 * filtering as the fallback above (realIndex[] maps each VISIBLE radio
 * button back to its real choice index). */
STRPTR PrimAskchoice(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR prompt = FindKeywordArg(ctx, call, (STRPTR)"prompt");
	STRPTR help = FindKeywordArg(ctx, call, (STRPTR)"help");
	STRPTR defStr = FindKeywordArg(ctx, call, (STRPTR)"default");
	struct SExpr *choicesList = FindKeywordList(call, (STRPTR)"choices");
	LONG def = defStr ? ParseNum(defStr) : 0;
	STRPTR labels[ASKCHOICE_MAX];
	UWORD count = 0;
	LONG picked = -1;                  /* the default, else the first shown */
	LONG r;

	if (IsNovice(ctx))
		return FormatNumber(ctx->arena, def);

	if (choicesList)
		while (count < ASKCHOICE_MAX && count + 1 < choicesList->nchild) {
			labels[count] = Eval(ctx, choicesList->u.children[count + 1]);
			if (labels[count][0] && (picked < 0 || count == def))
				picked = count;
			count++;
		}

	if (picked < 0)
		return FormatNumber(ctx->arena, def);

	r = UI_AskChoice(prompt ? prompt : (STRPTR)"Please choose:", help, labels, count, FALSE, &picked);
	if (r == UI_FAILED)
		return PrimAskchoiceEasy(ctx, call);
	if (r == UI_ABORT) {
		AbortByUser(ctx);
		return FormatNumber(ctx->arena, def);
	}
	return FormatNumber(ctx->arena, picked);
}

/* Fallback path: the original console/ReadConsoleLine-based "type the
 * numbers to check" implementation, kept for when the installation
 * window (ui.c) could not be opened -- see PrimAskoptions below. */
static STRPTR PrimAskoptionsConsole(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR prompt = FindKeywordArg(ctx, call, (STRPTR)"prompt");
	STRPTR defStr = FindKeywordArg(ctx, call, (STRPTR)"default");
	struct SExpr *choicesList = FindKeywordList(call, (STRPTR)"choices");
	ULONG def = defStr ? (ULONG)ParseNum(defStr) : (ULONG)-1; /* guide: defaults to -1 = all checked */
	char buf[64];
	ULONG mask;
	UWORD i;

	NILogPrintf("%s\n", (ULONG)(STRPTR)(prompt ? prompt : (STRPTR)"Select any:"));
	if (choicesList) {
		for (i = 1; i < choicesList->nchild; i++) {
			STRPTR label = Eval(ctx, choicesList->u.children[i]);
			if (label[0])
				NILogPrintf("  %ld) [%s] %s\n", (ULONG)(i - 1),
					(ULONG)(STRPTR)((def & (1UL << (i - 1))) ? "x" : " "), (ULONG)(STRPTR)label);
		}
	}
	NILogPrintf("Type the numbers to check, space-separated (Enter = keep the [x]/[ ] shown above): ");
	Flush(Output());
	if (!ReadConsoleLine(buf, sizeof(buf))) {
		AbortViaClosedWindow(ctx);
		return FormatNumber(ctx->arena, (LONG)def);
	}

	if (!buf[0]) {
		mask = def;
	} else {
		STRPTR p = (STRPTR)buf;
		mask = 0;
		while (*p) {
			while (*p == ' ')
				p++;
			if (*p) {
				LONG n = ParseNum(p);
				if (n >= 0 && n < 32)
					mask |= (1UL << n);
				while (*p && *p != ' ')
					p++;
			}
		}
	}
	return FormatNumber(ctx->arena, (LONG)mask);
}

#define ASKOPTIONS_MAX 32

/* The page in the installation window, or the old console way when there is
 * no window. V42.6: an empty label hides the choice but keeps its bit. */
STRPTR PrimAskoptions(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR prompt = FindKeywordArg(ctx, call, (STRPTR)"prompt");
	STRPTR help = FindKeywordArg(ctx, call, (STRPTR)"help");
	STRPTR defStr = FindKeywordArg(ctx, call, (STRPTR)"default");
	struct SExpr *choicesList = FindKeywordList(call, (STRPTR)"choices");
	ULONG def = defStr ? (ULONG)ParseNum(defStr) : (ULONG)-1; /* guide: defaults to -1 = all checked */
	STRPTR labels[ASKOPTIONS_MAX];
	UWORD count = 0;
	ULONG visible = 0;
	LONG r, picked;

	if (IsNovice(ctx))
		return FormatNumber(ctx->arena, (LONG)def);

	if (choicesList)
		while (count < ASKOPTIONS_MAX && count + 1 < choicesList->nchild) {
			labels[count] = Eval(ctx, choicesList->u.children[count + 1]);
			if (labels[count][0])
				visible |= 1UL << count;
			count++;
		}

	if (!visible)
		return FormatNumber(ctx->arena, (LONG)def);

	picked = (LONG)(def & visible);
	r = UI_AskChoice(prompt ? prompt : (STRPTR)"Select any of the following:", help, labels, count, TRUE, &picked);
	if (r == UI_FAILED)
		return PrimAskoptionsConsole(ctx, call);
	if (r == UI_ABORT) {
		AbortByUser(ctx);
		return FormatNumber(ctx->arena, (LONG)def);
	}
	return FormatNumber(ctx->arena, picked);
}

STRPTR PrimAskdisk(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR prompt = FindKeywordArg(ctx, call, (STRPTR)"prompt");
	STRPTR volName = FindKeywordArg(ctx, call, (STRPTR)"dest");
	char volColon[NI_MAX_NAME];
	BPTR lock;
	ULONG i = 0;
	STRPTR p;

	(void)ctx;

	if (!volName)
		return (STRPTR)"0";

	for (p = volName; *p && i < sizeof(volColon) - 2; i++)
		volColon[i] = *p++;
	volColon[i++] = ':';
	volColon[i] = '\0';

	{
		struct Process *me = (struct Process *)FindTask(NULL);
		APTR saved = me->pr_WindowPtr;
		me->pr_WindowPtr = (APTR)-1L;
		lock = Lock((STRPTR)volColon, ACCESS_READ);
		me->pr_WindowPtr = saved;
	}
	if (lock) {
		UnLock(lock);
		return (STRPTR)"1";
	}

	if (UI_IsOpen()) {
		/* asks until the disk is there, or the user gives up */
		STRPTR help = FindKeywordArg(ctx, call, (STRPTR)"help");
		struct Process *me = (struct Process *)FindTask(NULL);
		APTR saved = me->pr_WindowPtr;
		BOOL wrong = FALSE;
		me->pr_WindowPtr = (APTR)-1L;
		do {
			if (UI_AskDisk(prompt ? prompt : (STRPTR)"Please insert the required disk.", help, wrong) == UI_ABORT) {
				AbortByUser(ctx);
				break;
			}
			lock = Lock((STRPTR)volColon, ACCESS_READ);
			wrong = TRUE;
		} while (!lock);
		me->pr_WindowPtr = saved;
		if (lock) {
			UnLock(lock);
			return (STRPTR)"1";
		}
		return (STRPTR)"0";
	}

	{
		struct Library *IntuitionBase = OpenLibrary((STRPTR)"intuition.library", 37);
		if (IntuitionBase) {
			struct EasyStruct es;
			char wrapped[1024];
			WordWrap(prompt ? prompt : (STRPTR)"Please insert the required disk, then click OK", wrapped, sizeof(wrapped));
			es.es_StructSize = sizeof(struct EasyStruct);
			es.es_Flags = 0;
			es.es_Title = (STRPTR)"NewInstall";
			es.es_TextFormat = (STRPTR)wrapped;
			es.es_GadgetFormat = (STRPTR)"OK";
			EasyRequestArgs(NULL, &es, NULL, NULL);
			CloseLibrary(IntuitionBase);
		}
	}

	lock = Lock((STRPTR)volColon, ACCESS_READ);
	if (lock) {
		UnLock(lock);
		return (STRPTR)"1";
	}
	return (STRPTR)"0";
}
