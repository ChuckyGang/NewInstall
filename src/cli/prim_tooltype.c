/* tooltype and iconinfo -- see eval.c's PrimTable.
 *
 * An icon that was on the disk before is kept as it was (NI_SaveReplaced), so
 * that uninstalling can put it back.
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
#include "nilog.h"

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

/* Does the tooltype tt ("KEY=value", or just "KEY") have this name? */
static BOOL KeyMatches(STRPTR tt, STRPTR key)
{
	ULONG n = ToolTypeKeyLen(tt), i;
	for (i = 0; i < n; i++) {
		char a = (tt[i] >= 'a' && tt[i] <= 'z') ? tt[i] - 32 : tt[i];
		char b = (key[i] >= 'a' && key[i] <= 'z') ? key[i] - 32 : key[i];
		if (a != b) return FALSE;
	}
	return !key[n];
}

/* "KEY=value" in the arena, the name in capitals; "KEY" if value is empty. */
static STRPTR MakeToolType(struct Arena *arena, STRPTR key, STRPTR value)
{
	ULONG n = 0;
	STRPTR p;
	char *out;
	for (p = key; *p; p++) n++;
	for (p = value; *p; p++) n++;
	out = ArenaAlloc(arena, n + 2);
	if (!out) return NULL;
	for (n = 0; *key; key++) out[n++] = (*key >= 'a' && *key <= 'z') ? *key - 32 : *key;
	if (*value) out[n++] = '=';
	while (*value) out[n++] = *value++;
	out[n] = '\0';
	return (STRPTR)out;
}

static LONG Number(STRPTR s)
{
	LONG v = 0;
	BOOL neg = *s == '-';
	if (neg) s++;
	while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
	return neg ? -v : v;
}

/* (tooltype (dest <icon>) (settooltype <name> [<value>]) (setdefaulttool <s>)
 * (setstack <n>) (setposition <x> <y>) (noposition)).  Without a value the
 * tooltype is removed.  An icon that is not there is not an error. */
STRPTR PrimTooltype(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR dest = FindKeywordArg(ctx, call, (STRPTR)"dest");
	STRPTR defTool = FindKeywordArg(ctx, call, (STRPTR)"setdefaulttool");
	STRPTR stack = FindKeywordArg(ctx, call, (STRPTR)"setstack");
	struct Library *IconBase;
	struct DiskObject *icon;
	STRPTR *old, *list, oldTool;
	char path[NI_MAX_PATH];
	ULONG count = 0, room = 1, i, j;
	LONG replaced;
	BOOL ok = FALSE;

	if (!dest || ctx->done)
		return (STRPTR)"";
	IconBase = OpenLibrary((STRPTR)"icon.library", 37);
	if (!IconBase)
		return (STRPTR)"";
	/* some scripts give the name with .info */
	for (i = 0; dest[i] && i < sizeof(path) - 6; i++) path[i] = dest[i];
	path[i] = '\0';
	if (i > 5) {
		static const char ext[] = ".INFO";
		for (j = 0; j < 5; j++) {
			char c = path[i - 5 + j];
			if (((c >= 'a' && c <= 'z') ? c - 32 : c) != ext[j]) break;
		}
		if (j == 5) path[i -= 5] = '\0';
	}
	icon = GetDiskObject((STRPTR)path);
	if (!icon) {
		CloseLibrary(IconBase);
		NILogOnly("[tooltype] %s has no icon\n", (ULONG)dest);
		return (STRPTR)"";
	}
	old = (STRPTR *)icon->do_ToolTypes;
	while (old && old[count]) count++;
	room += count + call->nchild;
	list = ArenaAlloc(ctx->arena, room * sizeof(STRPTR));
	if (list) {
		for (i = 0; i < count; i++) list[i] = old[i];
		for (i = 1; i < call->nchild; i++) {
			struct SExpr *c = call->u.children[i];
			STRPTR key, value;
			BOOL put = FALSE;
			if (c->type != SX_LIST || c->nchild < 2 || c->u.children[0]->type != SX_SYMBOL) continue;
			if (StrEqCI(c->u.children[0]->u.text, (STRPTR)"setposition") && c->nchild > 2) {
				icon->do_CurrentX = Number(Eval(ctx, c->u.children[1]));
				icon->do_CurrentY = Number(Eval(ctx, c->u.children[2]));
			}
			if (!StrEqCI(c->u.children[0]->u.text, (STRPTR)"settooltype")) continue;
			key = Eval(ctx, c->u.children[1]);
			value = c->nchild > 2 ? MakeToolType(ctx->arena, key, Eval(ctx, c->u.children[2])) : NULL;
			for (j = 0; j < count; ) {
				if (!KeyMatches(list[j], key)) { j++; continue; }
				if (value && !put) { list[j++] = value; put = TRUE; continue; }
				count--;
				CopyMem(&list[j + 1], &list[j], (count - j) * sizeof(STRPTR));
			}
			if (value && !put) list[count++] = value;
		}
		list[count] = NULL;
		if (FindFlag(call, (STRPTR)"noposition"))
			icon->do_CurrentX = icon->do_CurrentY = NO_ICON_POSITION;
		if (stack) icon->do_StackSize = Number(stack);
		oldTool = (STRPTR)icon->do_DefaultTool;
		if (defTool) icon->do_DefaultTool = defTool;
		icon->do_ToolTypes = (STRPTR *)list;

		path[sizeof(path) - 6] = '\0';
		{
			char file[NI_MAX_PATH];
			for (i = 0; path[i]; i++) file[i] = path[i];
			for (j = 0; j < 6; j++) file[i + j] = ".info"[j];
			replaced = NI_SaveReplaced(ctx->session, (STRPTR)file);
			ok = PutDiskObject((STRPTR)path, icon) != 0;
			if (ok && replaced == NI_REPLACE_SAVED)
				NI_RecordFile(ctx->session, (STRPTR)file, NIF_PRIVATE, 0, 0);
		}
		/* icon.library frees what it has allocated itself */
		icon->do_ToolTypes = (STRPTR *)old;
		icon->do_DefaultTool = oldTool;
	}
	FreeDiskObject(icon);
	CloseLibrary(IconBase);
	if (!ok)
		NILogPrintf("The icon of %s could not be changed.\n", (ULONG)dest);
	return (STRPTR)"";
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
 * Returns the type of the icon, 0 if there is none (measured). */
static VOID SetNamed(struct EvalCtx *ctx, struct SExpr *name, STRPTR value)
{
	char *copy;
	ULONG n = 0;
	while (value[n]) n++;
	copy = ArenaAlloc(ctx->arena, n + 1);
	if (!copy) return;
	CopyMem(value, copy, n + 1);
	EnvSet(ctx->env, Eval(ctx, name), (STRPTR)copy);
}

STRPTR PrimIconinfo(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR dest = FindKeywordArg(ctx, call, (STRPTR)"dest");
	struct Library *IconBase;
	struct DiskObject *icon;
	LONG type = 0;
	UWORD i;

	if (!dest)
		return (STRPTR)"0";
	IconBase = OpenLibrary((STRPTR)"icon.library", 37);
	if (!IconBase)
		return (STRPTR)"0";
	icon = GetDiskObject(dest);
	if (icon) {
		type = icon->do_Type;
		for (i = 1; i < call->nchild; i++) {
			struct SExpr *c = call->u.children[i];
			STRPTR word;
			if (c->type != SX_LIST || c->nchild < 2 || c->u.children[0]->type != SX_SYMBOL) continue;
			word = c->u.children[0]->u.text;
			if (StrEqCI(word, (STRPTR)"getdefaulttool")) {
				SetNamed(ctx, c->u.children[1], icon->do_DefaultTool ? (STRPTR)icon->do_DefaultTool : (STRPTR)"");
			} else if (StrEqCI(word, (STRPTR)"getstack")) {
				SetNamed(ctx, c->u.children[1], FormatNumber(ctx->arena, icon->do_StackSize));
			} else if (StrEqCI(word, (STRPTR)"getposition") && c->nchild > 2) {
				SetNamed(ctx, c->u.children[1], FormatNumber(ctx->arena, icon->do_CurrentX));
				SetNamed(ctx, c->u.children[2], FormatNumber(ctx->arena, icon->do_CurrentY));
			} else if (StrEqCI(word, (STRPTR)"gettooltype") && c->nchild > 2) {
				STRPTR v = icon->do_ToolTypes ?
					(STRPTR)FindToolType((CONST_STRPTR *)icon->do_ToolTypes, Eval(ctx, c->u.children[1])) : NULL;
				SetNamed(ctx, c->u.children[2], v ? v : (STRPTR)"");
			}
		}
		FreeDiskObject(icon);
	}
	CloseLibrary(IconBase);
	return FormatNumber(ctx->arena, type);
}
