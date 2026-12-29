/* tooltype -- see eval.c's PrimTable.
 *
 * `(tooltype (dest "path") (settooltype "KEY=VALUE") (deltooltype "KEY") ...)`
 * -- any number of settooltype/deltooltype directives. Reads the icon via
 * icon.library's GetDiskObject(), snapshots the BEFORE state, builds a
 * new do_ToolTypes array (see the swap-then-restore technique documented
 * in src/lib/api_uninstall.c's RevertTooltype, which reverses this same
 * operation at uninstall time), writes it back via PutDiskObject(), and
 * records both snapshots via NI_RecordTooltypeEdit.
 *
 * Known simplification: settooltype's replacement is appended rather
 * than updated in place, so an icon's tooltype ORDER can change across a
 * `tooltype` call (values are all still correct, just not necessarily in
 * their original relative position) -- acceptable given real Workbench
 * icons don't rely on tooltype ordering for anything.
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <workbench/workbench.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/icon.h>

#include "eval.h"
#include "../lib/niapi.h"

#define MAX_TOOLTYPES 32

/* Keywords and names may be written in capitals too, (QUIET) for example. */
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

static ULONG ToolTypeKeyLen(STRPTR tt)
{
	ULONG n = 0;
	while (tt[n] && tt[n] != '=')
		n++;
	return n;
}

static BOOL KeyMatches(STRPTR tt, STRPTR value, ULONG valueKeyLen)
{
	ULONG ttKeyLen = ToolTypeKeyLen(tt);
	ULONG i;
	if (ttKeyLen != valueKeyLen)
		return FALSE;
	for (i = 0; i < ttKeyLen; i++) {
		if (tt[i] != value[i])
			return FALSE;
	}
	return TRUE;
}

static VOID AppendJoined(char *buf, ULONG *pos, ULONG bufSize, STRPTR s)
{
	if (*pos > 0 && *pos < bufSize - 1)
		buf[(*pos)++] = ';';
	while (*s && *pos < bufSize - 1)
		buf[(*pos)++] = *s++;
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

STRPTR PrimTooltype(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR dest = FindKeywordArg(ctx, call, (STRPTR)"dest");
	struct Library *IconBase;
	struct DiskObject *diskObj;
	STRPTR origArray;
	STRPTR *newArray;
	BOOL replaced[MAX_TOOLTYPES];
	char before[NI_MAX_TOOLTYPE], after[NI_MAX_TOOLTYPE];
	ULONG beforePos = 0, afterPos = 0;
	UWORD origCount = 0, newCount = 0, i, j;
	BOOL ok;

	if (!dest) {
		ctx->lastFailed = TRUE;
		return (STRPTR)"";
	}

	IconBase = OpenLibrary((STRPTR)"icon.library", 37);
	if (!IconBase) {
		ctx->lastFailed = TRUE;
		return (STRPTR)"";
	}

	diskObj = GetDiskObject(dest);
	if (!diskObj) {
		CloseLibrary(IconBase);
		ctx->lastFailed = TRUE;
		return (STRPTR)"";
	}
	origArray = (STRPTR)diskObj->do_ToolTypes;

	if (origArray) {
		STRPTR *orig = (STRPTR *)origArray;
		while (orig[origCount] && origCount < MAX_TOOLTYPES) {
			AppendJoined(before, &beforePos, sizeof(before), orig[origCount]);
			replaced[origCount] = FALSE;
			origCount++;
		}
	}
	before[beforePos] = '\0';

	newArray = AllocMem(sizeof(STRPTR) * (MAX_TOOLTYPES + 1), MEMF_CLEAR);
	if (!newArray) {
		FreeDiskObject(diskObj);
		CloseLibrary(IconBase);
		ctx->lastFailed = TRUE;
		return (STRPTR)"";
	}

	for (i = 1; i < call->nchild; i++) {
		struct SExpr *child = call->u.children[i];
		STRPTR kw, val;
		ULONG keyLen;

		if (child->type != SX_LIST || child->nchild < 2 || child->u.children[0]->type != SX_SYMBOL)
			continue;
		kw = child->u.children[0]->u.text;

		if (StrEqCI(kw, (STRPTR)"settooltype")) {
			val = Eval(ctx, child->u.children[1]);
			keyLen = ToolTypeKeyLen(val);
			for (j = 0; j < origCount; j++) {
				if (!replaced[j] && KeyMatches(((STRPTR *)origArray)[j], val, keyLen))
					replaced[j] = TRUE;
			}
			if (newCount < MAX_TOOLTYPES)
				newArray[newCount++] = CopyToArena(ctx->arena, val);
		} else if (StrEqCI(kw, (STRPTR)"deltooltype")) {
			val = Eval(ctx, child->u.children[1]);
			keyLen = ToolTypeKeyLen(val);
			for (j = 0; j < origCount; j++) {
				if (!replaced[j] && KeyMatches(((STRPTR *)origArray)[j], val, keyLen))
					replaced[j] = TRUE;
			}
		}
	}

	for (j = 0; j < origCount && newCount < MAX_TOOLTYPES; j++) {
		if (!replaced[j])
			newArray[newCount++] = ((STRPTR *)origArray)[j];
	}
	newArray[newCount] = NULL;

	for (i = 0; i < newCount; i++)
		AppendJoined(after, &afterPos, sizeof(after), newArray[i]);
	after[afterPos] = '\0';

	/* Real Installer.guide: "`noposition' - reset icon position to
	 * NOICONPOSITION." -- a copied icon otherwise keeps whatever X/Y its
	 * SOURCE had, which can land it overlapping something else in a
	 * differently-populated destination drawer; this tells Workbench to
	 * auto-arrange it instead. Found unimplemented via a real script's
	 * own `(tooltype (dest ...) (noposition))` (no actual tooltype
	 * edit, just this). */
	if (FindFlag(call, (STRPTR)"noposition")) {
		diskObj->do_CurrentX = NO_ICON_POSITION;
		diskObj->do_CurrentY = NO_ICON_POSITION;
	}

	diskObj->do_ToolTypes = (STRPTR *)newArray;
	ok = PutDiskObject(dest, diskObj) != 0;
	diskObj->do_ToolTypes = (STRPTR *)origArray; /* restore before Free -- see api_uninstall.c's RevertTooltype */

	FreeMem(newArray, sizeof(STRPTR) * (MAX_TOOLTYPES + 1));
	FreeDiskObject(diskObj);
	CloseLibrary(IconBase);

	if (!ok) {
		ctx->lastFailed = TRUE;
		return (STRPTR)"";
	}
	ctx->lastFailed = FALSE;

	NI_RecordTooltypeEdit(ctx->session, dest, before, after);
	return dest;
}

/* Per the real, public Installer.guide's "f_iconinfo" node (V42.12):
 * "(iconinfo <parameters>) ... Except for the result, this function
 * differs from other functions. The arguments for most parameters are
 * not values but names of symbols that will be set to those values by
 * the function." I.e. `(getdefaulttool "#deftool")` means: read the
 * icon's own default-tool string, and SET THE VARIABLE NAMED BY THAT
 * STRING (here "#deftool") to it -- an indirect/dynamic assignment,
 * not a normal argument read. `dest` names the icon (no ".info" needed,
 * matching every other icon-path primitive in this codebase).
 *
 * Only `dest`/`getdefaulttool` implemented -- the only parameters any
 * real script in this project's corpus actually uses (MUI's own
 * `CHECKOBSOMUI` procedure, checking whether an old MUI: prefs icon's
 * default tool still points at a real "MUI:MUI" before offering to
 * delete it). `gettooltype`/`getstack`/`getposition` are also
 * documented but unneeded so far -- same honest-simplification
 * approach as this file's own tooltype/settooltype handling. */
STRPTR PrimIconinfo(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR dest = FindKeywordArg(ctx, call, (STRPTR)"dest");
	STRPTR defToolSym = FindKeywordArg(ctx, call, (STRPTR)"getdefaulttool");
	struct Library *IconBase;
	struct DiskObject *diskObj;

	if (!dest) {
		ctx->lastFailed = TRUE;
		return (STRPTR)"";
	}

	IconBase = OpenLibrary((STRPTR)"icon.library", 37);
	if (!IconBase) {
		ctx->lastFailed = TRUE;
		return (STRPTR)"";
	}

	diskObj = GetDiskObject(dest);
	if (!diskObj) {
		CloseLibrary(IconBase);
		ctx->lastFailed = TRUE;
		return (STRPTR)"";
	}

	if (defToolSym) {
		STRPTR val = diskObj->do_DefaultTool ? diskObj->do_DefaultTool : (STRPTR)"";
		char *copy = ArenaAlloc(ctx->arena, NI_MAX_PATH);
		if (copy) {
			ULONG i;
			for (i = 0; val[i] && i < NI_MAX_PATH - 1; i++)
				copy[i] = val[i];
			copy[i] = '\0';
			/* Leading-'#' strip: the lexer strips '#' off `#var'
			 * tokens, so a dynamic assignment to the NAME string
			 * "#deftool" must store under "deftool" or a later
			 * literal `#deftool` read would never see it -- same
			 * normalization as symbolset/symbolval (see
			 * prim_control.c's NormSymName). */
			EnvSet(ctx->env, (*defToolSym == '#') ? defToolSym + 1 : defToolSym, (STRPTR)copy);
		}
	}

	FreeDiskObject(diskObj);
	CloseLibrary(IconBase);

	ctx->lastFailed = FALSE;
	return dest;
}
