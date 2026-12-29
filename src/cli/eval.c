/* Tree-walking evaluator. Primitive dispatch is a linear {name,handler}
 * table (under 50 primitives total even once every phase's primitives
 * are in, so linear search is fine -- no need for hashing). Handlers
 * live in prim_fs.c/prim_control.c; this file only owns the table, the
 * core Eval() switch, and the small shared helpers (FindKeywordArg,
 * IsTruthy) those handlers use.
 */
#include <exec/types.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "eval.h"
#include "../lib/niapi.h"
#include "nilog.h"
#include "answerfile.h"
#include "ui.h"

/* prim_fs.c */
extern STRPTR PrimMakedir(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimCopyfiles(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimCopylib(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimRename(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimDelete(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimTextfile(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimDelopts(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimProtect(struct EvalCtx *ctx, struct SExpr *call);

/* prim_control.c */
extern STRPTR PrimComplete(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimExit(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimAbort(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimMessage(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimSet(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimIf(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimWhile(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimUntil(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimForeach(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimOnerror(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimTrap(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimWorking(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimWelcome(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimDebug(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimTranscript(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimSymbolset(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimUser(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimV44Noop(struct EvalCtx *ctx, struct SExpr *call);

/* prim_query.c */
extern STRPTR PrimCat(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimTackon(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimFileonly(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimPathonly(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimExpandpath(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimExists(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimEarlier(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimGetsize(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimGetdiskspace(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimGetsum(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimGetversion(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimGetassign(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimMakeassign(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimGetenv(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimSelect(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimDatabase(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimStrlen(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimSubstr(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimPatmatch(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimSymbolval(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimGetdevice(struct EvalCtx *ctx, struct SExpr *call);

/* prim_ask.c */
extern STRPTR PrimAskfile(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimAskdir(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimAskstring(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimAsknumber(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimAskchoice(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimAskoptions(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimAskbool(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimAskdisk(struct EvalCtx *ctx, struct SExpr *call);

/* prim_escape.c */
extern STRPTR PrimExecute(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimRun(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimRexx(struct EvalCtx *ctx, struct SExpr *call);

/* prim_tooltype.c / prim_startup.c */
extern STRPTR PrimTooltype(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimIconinfo(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimStartup(struct EvalCtx *ctx, struct SExpr *call);

/* prim_expr.c -- comparison/arithmetic/logical/bitwise operators,
 * confirmed via docs/../Installer.guide (the real public Commodore/
 * ESCOM documentation) and a survey of ~155 real-world Install scripts:
 * these are used constantly (mostly inside if/while/until conditions)
 * and were entirely missing before, meaning most real scripts' control
 * flow silently misbehaved (every unrecognized primitive call prints
 * "Unknown primitive" and evaluates to "", i.e. FALSE). */
extern STRPTR PrimEq(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimNe(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimLt(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimGt(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimLe(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimGe(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimAdd(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimSub(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimMul(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimDiv(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimAnd(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimOr(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimXor(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimNot(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimBitand(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimBitor(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimBitxor(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimBitnot(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimShiftleft(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimShiftright(struct EvalCtx *ctx, struct SExpr *call);
extern STRPTR PrimIn(struct EvalCtx *ctx, struct SExpr *call);

/* prim_control.c -- user-defined procedures */
extern STRPTR PrimProcedure(struct EvalCtx *ctx, struct SExpr *call);

static struct PrimDef PrimTable[] = {
	{ (STRPTR)"makedir",      PrimMakedir },
	{ (STRPTR)"copyfiles",    PrimCopyfiles },
	{ (STRPTR)"copylib",      PrimCopylib },
	{ (STRPTR)"rename",       PrimRename },
	{ (STRPTR)"delete",       PrimDelete },
	{ (STRPTR)"textfile",     PrimTextfile },
	{ (STRPTR)"complete",     PrimComplete },
	{ (STRPTR)"delopts",      PrimDelopts },
	{ (STRPTR)"exit",         PrimExit },
	{ (STRPTR)"abort",        PrimAbort },
	{ (STRPTR)"message",      PrimMessage },
	{ (STRPTR)"set",          PrimSet },
	{ (STRPTR)"if",           PrimIf },
	{ (STRPTR)"while",        PrimWhile },
	{ (STRPTR)"until",        PrimUntil },
	{ (STRPTR)"foreach",      PrimForeach },
	{ (STRPTR)"onerror",      PrimOnerror },
	{ (STRPTR)"trap",         PrimTrap },
	{ (STRPTR)"working",      PrimWorking },
	{ (STRPTR)"welcome",      PrimWelcome },
	{ (STRPTR)"debug",        PrimDebug },
	{ (STRPTR)"transcript",   PrimTranscript },
	{ (STRPTR)"cat",          PrimCat },
	{ (STRPTR)"tackon",       PrimTackon },
	{ (STRPTR)"fileonly",     PrimFileonly },
	{ (STRPTR)"pathonly",     PrimPathonly },
	{ (STRPTR)"expandpath",   PrimExpandpath },
	{ (STRPTR)"exists",       PrimExists },
	{ (STRPTR)"earlier",      PrimEarlier },
	{ (STRPTR)"getsize",      PrimGetsize },
	{ (STRPTR)"getdiskspace", PrimGetdiskspace },
	{ (STRPTR)"getsum",       PrimGetsum },
	{ (STRPTR)"getversion",   PrimGetversion },
	{ (STRPTR)"getassign",    PrimGetassign },
	{ (STRPTR)"makeassign",   PrimMakeassign },
	{ (STRPTR)"getenv",       PrimGetenv },
	{ (STRPTR)"select",       PrimSelect },
	{ (STRPTR)"database",     PrimDatabase },
	{ (STRPTR)"strlen",       PrimStrlen },
	{ (STRPTR)"substr",       PrimSubstr },
	{ (STRPTR)"patmatch",     PrimPatmatch },
	{ (STRPTR)"symbolset",    PrimSymbolset },
	{ (STRPTR)"symbolval",    PrimSymbolval },
	{ (STRPTR)"getdevice",    PrimGetdevice },
	{ (STRPTR)"protect",      PrimProtect },
	{ (STRPTR)"user",         PrimUser },
	/* Installer V44 cosmetic no-ops -- see PrimV44Noop's comment. */
	{ (STRPTR)"showmedia",    PrimV44Noop },
	{ (STRPTR)"closemedia",   PrimV44Noop },
	{ (STRPTR)"effect",       PrimV44Noop },
	{ (STRPTR)"trace",        PrimV44Noop },
	{ (STRPTR)"retrace",      PrimV44Noop },
	{ (STRPTR)"askfile",      PrimAskfile },
	{ (STRPTR)"askdir",       PrimAskdir },
	{ (STRPTR)"askstring",    PrimAskstring },
	{ (STRPTR)"asknumber",    PrimAsknumber },
	{ (STRPTR)"askchoice",    PrimAskchoice },
	{ (STRPTR)"askoptions",   PrimAskoptions },
	{ (STRPTR)"askbool",      PrimAskbool },
	{ (STRPTR)"askdisk",      PrimAskdisk },
	{ (STRPTR)"execute",      PrimExecute },
	{ (STRPTR)"run",          PrimRun },
	{ (STRPTR)"rexx",         PrimRexx },
	{ (STRPTR)"tooltype",     PrimTooltype },
	{ (STRPTR)"iconinfo",     PrimIconinfo },
	{ (STRPTR)"startup",      PrimStartup },
	{ (STRPTR)"=",            PrimEq },
	{ (STRPTR)"<>",           PrimNe },
	{ (STRPTR)"<",            PrimLt },
	{ (STRPTR)">",            PrimGt },
	{ (STRPTR)"<=",           PrimLe },
	{ (STRPTR)">=",           PrimGe },
	{ (STRPTR)"+",            PrimAdd },
	{ (STRPTR)"-",            PrimSub },
	{ (STRPTR)"*",            PrimMul },
	{ (STRPTR)"/",            PrimDiv },
	{ (STRPTR)"AND",          PrimAnd },
	{ (STRPTR)"OR",           PrimOr },
	{ (STRPTR)"XOR",          PrimXor },
	{ (STRPTR)"NOT",          PrimNot },
	{ (STRPTR)"BITAND",       PrimBitand },
	{ (STRPTR)"BITOR",        PrimBitor },
	{ (STRPTR)"BITXOR",       PrimBitxor },
	{ (STRPTR)"BITNOT",       PrimBitnot },
	{ (STRPTR)"shiftleft",    PrimShiftleft },
	{ (STRPTR)"shiftright",   PrimShiftright },
	{ (STRPTR)"IN",           PrimIn },
	{ (STRPTR)"procedure",    PrimProcedure },
	{ NULL, NULL }
};

/* Case-insensitive: real Installer scripts write these operator/logical
 * keywords in both cases (confirmed via corpus survey -- e.g. `AND` and
 * `and`, `BITAND` and `bitand`, `IN` and `in` all appear in real
 * scripts). Used for statements, procedures and the parameters inside
 * a statement (codesets.library's installer ends with `(QUIET)'). */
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

STRPTR FormatNumber(struct Arena *arena, LONG val)
{
	char tmp[12];
	char *out = ArenaAlloc(arena, 12);
	ULONG uval;
	ULONG i = 0, n = 0;
	BOOL neg = val < 0;

	if (!out)
		return (STRPTR)"";

	uval = neg ? (ULONG)(-val) : (ULONG)val;
	if (uval == 0) {
		out[0] = '0';
		out[1] = '\0';
		return out;
	}
	while (uval) {
		tmp[i++] = (char)('0' + (uval % 10));
		uval /= 10;
	}
	if (neg)
		out[n++] = '-';
	while (i)
		out[n++] = tmp[--i];
	out[n] = '\0';
	return out;
}

STRPTR FormatHex8(struct Arena *arena, ULONG val)
{
	static const char digits[] = "0123456789abcdef";
	char *out = ArenaAlloc(arena, 9);
	LONG i;

	if (!out)
		return (STRPTR)"";
	for (i = 7; i >= 0; i--) {
		out[i] = digits[val & 0xF];
		val >>= 4;
	}
	out[8] = '\0';
	return out;
}

/* ---- a text that grows ----------------------------------------------- */

struct Text {
	struct Arena *arena;
	char *p;
	ULONG len, size;
	BOOL full;              /* no memory: the rest is lost */
	char first[256];
};

static VOID TextInit(struct Text *t, struct Arena *arena)
{
	t->arena = arena; t->p = t->first; t->len = 0; t->size = sizeof(t->first); t->full = FALSE;
}

static VOID TextPut(struct Text *t, char c)
{
	if (t->len + 1 >= t->size) {
		char *more = t->full ? NULL : ArenaAlloc(t->arena, t->size * 4);
		if (!more) { t->full = TRUE; return; }
		CopyMem(t->p, more, t->len);
		t->p = more;
		t->size *= 4;
	}
	t->p[t->len++] = c;
}

static STRPTR TextEnd(struct Text *t)
{
	char *out = t->p;
	t->p[t->len] = '\0';
	if (t->p == t->first) {
		out = ArenaAlloc(t->arena, t->len + 1);
		if (!out) return (STRPTR)"";
		CopyMem(t->first, out, t->len + 1);
	}
	return (STRPTR)out;
}

static LONG TextNumber(STRPTR s)
{
	LONG v = 0;
	BOOL neg = *s == '-';
	if (neg) s++;
	while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
	return neg ? -v : v;
}

STRPTR JoinArgs(struct EvalCtx *ctx, struct SExpr *call, UWORD first)
{
	struct Text t;
	UWORD i;
	TextInit(&t, ctx->arena);
	for (i = first; i < call->nchild; i++) {
		struct SExpr *c = call->u.children[i];
		STRPTR s;
		if (c->type == SX_LIST && c->nchild >= 1 && c->u.children[0]->type == SX_SYMBOL) {
			STRPTR w = c->u.children[0]->u.text;
			if ((c->nchild == 1 && (StrEqCI(w, (STRPTR)"all") || StrEqCI(w, (STRPTR)"quiet"))) ||
			    StrEqCI(w, (STRPTR)"help"))
				continue;
		}
		for (s = Eval(ctx, c); *s; s++) TextPut(&t, *s);
	}
	return TextEnd(&t);
}

static STRPTR EvalBlock(struct EvalCtx *ctx, struct SExpr *block)
{
	STRPTR result = (STRPTR)"";
	UWORD i;
	for (i = 0; i < block->nchild && !ctx->done; i++)
		result = Eval(ctx, block->u.children[i]);
	return result;
}

/* Splits a `(procedure name [#arg1 #arg2 ...] body1 body2 ...)` definition
 * back into its #arg-VARREF run (ending at the first non-VARREF child,
 * which starts the body) and binds argCall's own arguments
 * (argCall->u.children[1..]) to those #arg names positionally -- V42.7
 * semantics confirmed via Installer.guide's "User-Defined Procedures"
 * node: an omitted trailing argument leaves that variable at whatever
 * value it already had, rather than resetting it. Returns the last body
 * statement's result (also per the guide: "the value of the last
 * statement executed"). */
static STRPTR CallProcedure(struct EvalCtx *ctx, struct SExpr *def, struct SExpr *argCall)
{
	UWORD bodyStart = 2;
	UWORD nargs = argCall->nchild > 0 ? argCall->nchild - 1 : 0;
	UWORD i;
	STRPTR result = (STRPTR)"";

	/* the parameters are written with or without '#' */
	while (bodyStart < def->nchild && (def->u.children[bodyStart]->type == SX_VARREF ||
	       def->u.children[bodyStart]->type == SX_SYMBOL))
		bodyStart++;

	for (i = 2; i < bodyStart; i++) {
		UWORD argIdx = i - 2;
		if (argIdx < nargs)
			EnvSet(ctx->env, def->u.children[i]->u.text, Eval(ctx, argCall->u.children[1 + argIdx]));
	}

	for (i = bodyStart; i < def->nchild && !ctx->done; i++)
		result = Eval(ctx, def->u.children[i]);
	return result;
}

/* Real Installer's "string substitution" mechanism (confirmed against
 * the actual public Installer.guide's "Data Types" node): if a
 * statement's own first element is a string literal rather than a
 * primitive name, the whole thing is a sprintf/RawDoFmt-style format
 * operation -- `("copying %s" name)` becomes "copying <name's value>".
 * Handles what RawDoFmt() does with `%s`, `%ld` and `%lx`; anything else
 * (including the common case of ZERO %-directives at all, e.g. a plain
 * string just wrapped in its own parens for grouping/quoting, which
 * turned out to be a common real-world idiom) is copied through
 * unchanged. Found necessary the hard way: even the no-substitution
 * case silently evaluated to "" before this, breaking every
 * `(exists ("some:path"))`-style call in real scripts.
 *
 * Also triggered when the head is a bare #/@ variable reference, not
 * just a literal string -- same idiom, one level removed: ClassAct2Demo's
 * own `(run (#addassign))` wraps a VARREF in parens purely for grouping,
 * with zero %-directives, expecting the variable's own value straight
 * through. Previously only literal SX_STRING heads were recognized, so
 * `EvalCall` fell through to its `type != SX_SYMBOL` catch-all and
 * silently returned "" -- `run("")`, a complete no-op, for a real
 * script's actual "add this assign to LIBS:" command line. */
static STRPTR EvalStringSubst(struct EvalCtx *ctx, struct SExpr *call)
{
	struct Text t;
	STRPTR p;
	UWORD argIdx = 1;

	TextInit(&t, ctx->arena);
	for (p = Eval(ctx, call->u.children[0]); *p; p++) {
		STRPTR q = p + 1, val;
		BOOL left = FALSE, zero = FALSE;
		LONG width = 0, limit = -1, len = 0;

		if (*p != '%') { TextPut(&t, *p); continue; }
		if (*q == '%') { TextPut(&t, '%'); p = q; continue; }
		/* like RawDoFmt(): %[-][0][width][.limit][l]type */
		if (*q == '-') { left = TRUE; q++; }
		if (*q == '0') { zero = TRUE; q++; }
		while (*q >= '0' && *q <= '9') width = width * 10 + (*q++ - '0');
		if (*q == '.') for (q++, limit = 0; *q >= '0' && *q <= '9'; ) limit = limit * 10 + (*q++ - '0');
		if (*q == 'l') q++;
		if (*q != 's' && *q != 'd' && *q != 'u' && *q != 'x' && *q != 'X') {
			TextPut(&t, '%');       /* not a format: as it is */
			continue;
		}
		val = argIdx < call->nchild ? Eval(ctx, call->u.children[argIdx++]) : (STRPTR)"";
		if (*q == 'x' || *q == 'X') {
			val = FormatHex8(ctx->arena, (ULONG)TextNumber(val));
			while (*val == '0' && val[1]) val++;
		}
		while (val[len] && (limit < 0 || len < limit)) len++;
		if (width > 200) width = 200;
		if (!left) for (width -= len; width > 0; width--) TextPut(&t, zero && *q != 's' ? '0' : ' ');
		else width -= len;
		while (len-- > 0) {
			TextPut(&t, *q == 'x' || *q == 'X' ? (*val >= 'a' && *val <= 'z' ? *val - 32 : *val) : *val);
			val++;
		}
		for (; width > 0; width--) TextPut(&t, ' ');
		p = q;
	}
	return TextEnd(&t);
}

BOOL Pretending(struct EvalCtx *ctx, struct SExpr *call)
{
	if (!ctx->pretend || FindFlag(call, (STRPTR)"safe"))
		return FALSE;
	NILogOnly("[pretend] (%s ...) not done\n", (ULONG)call->u.children[0]->u.text);
	return TRUE;
}

VOID AbortByUser(struct EvalCtx *ctx)
{
	ctx->done = TRUE;
	ctx->success = FALSE;
	ctx->failed = TRUE;
}

VOID RaiseError(struct EvalCtx *ctx, LONG type, LONG dosErr, STRPTR text, STRPTR name)
{
	char buf[NI_MAX_PATH + 240], reason[84];
	ULONG n = 0;
	STRPTR p;

	if (ctx->done)
		return;
	if (type == NI_ERR_DOS)
		EnvSet(ctx->env, (STRPTR)"@ioerr", FormatNumber(ctx->arena, dosErr));
	ctx->done = TRUE;
	ctx->success = FALSE;

	for (p = text; *p && n < 140; ) buf[n++] = *p++;
	if (name) {
		buf[n++] = ' '; buf[n++] = '"';
		for (p = name; *p && n < NI_MAX_PATH + 140; ) buf[n++] = *p++;
		buf[n++] = '"';
	}
	buf[n] = '\0';
	if (ctx->trapDepth) {
		ctx->error = type;
		NILogOnly("[trapped] %s\n", (ULONG)(STRPTR)buf);
		return;
	}
	ctx->failed = TRUE;
	if (type == NI_ERR_DOS && dosErr && Fault(dosErr, (STRPTR)"", (STRPTR)reason, sizeof(reason))) {
		for (p = (STRPTR)"\n\nDOS Error Type: "; *p; ) buf[n++] = *p++;
		for (p = (STRPTR)reason; *p == ':' || *p == ' '; ) p++;
		while (*p && n < sizeof(buf) - 1) buf[n++] = *p++;
		buf[n] = '\0';
	}
	NILogPrintf("Install aborted: %s\n", (ULONG)(STRPTR)buf);
	UI_CopyEnd();
	if (UI_IsOpen())
		UI_Notice((STRPTR)"Sorry... an Error Has Occurred!", (STRPTR)buf);
}

/* The page for (confirm) of the statements that have no page of their own:
 * copying and startup have. */
static LONG ConfirmStatement(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR prompt;
	LONG r;
	if (!UI_IsOpen() || !ConfirmWanted(ctx, call))
		return UI_OK;
	prompt = FindKeywordArg(ctx, call, (STRPTR)"prompt");
	if (!prompt || !*prompt)
		return UI_OK;
	r = UI_Confirm(prompt, FindKeywordArg(ctx, call, (STRPTR)"help"), (STRPTR)"Proceed");
	NILogOnly("[confirm] %s -> %s\n", (ULONG)prompt,
		(ULONG)(STRPTR)(r == UI_ABORT ? "Abort" : r == UI_SKIP ? "Skip" : "Proceed"));
	return r;
}

/* Statements that change the system.  The copy statements and startup look at
 * Pretending() themselves, after their confirmation page. */
static BOOL ChangesSystem(struct SExpr *call, STRPTR name, BOOL *own)
{
	static STRPTR names[] = {
		(STRPTR)"copyfiles", (STRPTR)"copylib", (STRPTR)"startup",
		(STRPTR)"makedir", (STRPTR)"rename", (STRPTR)"delete", (STRPTR)"textfile",
		(STRPTR)"tooltype", (STRPTR)"makeassign", (STRPTR)"protect",
		(STRPTR)"run", (STRPTR)"execute", (STRPTR)"rexx", NULL };
	UWORD i;
	for (i = 0; names[i]; i++)
		if (StrEqCI(names[i], name)) {
			*own = i < 3;
			/* (protect <file>) only asks */
			return !(StrEqCI(name, (STRPTR)"protect") && call->nchild < 3);
		}
	return FALSE;
}

/* ---- parameters in unusual places -------------------------------------- */

static BOOL InWords(STRPTR *words, STRPTR name)
{
	for (; *words; words++)
		if (StrEqCI(*words, name)) return TRUE;
	return FALSE;
}

/* (infos), (dest ...) and so on: only of use inside a statement */
static BOOL IsParameter(struct SExpr *e)
{
	static STRPTR words[] = {
		(STRPTR)"all", (STRPTR)"append", (STRPTR)"assigns", (STRPTR)"choices", (STRPTR)"command",
		(STRPTR)"confirm", (STRPTR)"default", (STRPTR)"delopts", (STRPTR)"dest", (STRPTR)"disk",
		(STRPTR)"files", (STRPTR)"fonts", (STRPTR)"help", (STRPTR)"include", (STRPTR)"infos",
		(STRPTR)"newname", (STRPTR)"newpath", (STRPTR)"nogauge", (STRPTR)"noposition", (STRPTR)"noreq",
		(STRPTR)"optional", (STRPTR)"override", (STRPTR)"pattern", (STRPTR)"prompt", (STRPTR)"quiet",
		(STRPTR)"range", (STRPTR)"resident", (STRPTR)"safe", (STRPTR)"setdefaulttool",
		(STRPTR)"setposition", (STRPTR)"setstack", (STRPTR)"settooltype", (STRPTR)"source", NULL };
	return e->type == SX_LIST && e->nchild > 0 && e->u.children[0]->type == SX_SYMBOL &&
		InWords(words, e->u.children[0]->u.text);
}

static BOOL IsIf(struct SExpr *e)
{
	return e->type == SX_LIST && e->nchild > 2 && e->u.children[0]->type == SX_SYMBOL &&
		StrEqCI(e->u.children[0]->u.text, (STRPTR)"if");
}

static BOOL IsBlock(struct SExpr *e)
{
	return e->type == SX_LIST && e->nchild > 0 && e->u.children[0]->type == SX_LIST;
}

/* A parameter, or an (if ...) or a block that gives some. */
static BOOL GivesParameters(struct SExpr *e)
{
	UWORD i;
	if (IsParameter(e)) return TRUE;
	if (IsIf(e) || IsBlock(e))
		for (i = IsIf(e) ? 2 : 0; i < e->nchild; i++)
			if (GivesParameters(e->u.children[i])) return TRUE;
	return FALSE;
}

/* Is e something that has to be sorted out first? */
static BOOL IsNested(struct SExpr *e)
{
	UWORD i;
	if (!IsParameter(e)) return GivesParameters(e);
	for (i = 1; i < e->nchild; i++)
		if (GivesParameters(e->u.children[i])) return TRUE;
	return FALSE;
}

struct ParamList { struct ParamList *next; struct SExpr *e; };

static VOID AddParam(struct EvalCtx *ctx, struct ParamList ***end, struct SExpr *e, UWORD *n)
{
	struct ParamList *p = ArenaAlloc(ctx->arena, sizeof(struct ParamList));
	if (!p) return;
	p->next = NULL;
	p->e = e;
	**end = p;
	*end = &p->next;
	(*n)++;
}

static struct SExpr *NewList(struct EvalCtx *ctx, struct ParamList *l, UWORD n)
{
	struct SExpr *e = ArenaAlloc(ctx->arena, sizeof(struct SExpr));
	struct SExpr **c = ArenaAlloc(ctx->arena, sizeof(struct SExpr *) * (n + 1));
	if (!e || !c) return NULL;
	e->type = SX_LIST;
	e->nchild = n;
	e->u.children = c;
	for (; l; l = l->next) *c++ = l->e;
	return e;
}

static VOID Flatten(struct EvalCtx *ctx, struct SExpr *e, struct ParamList ***end, UWORD *n)
{
	UWORD i;
	if (!IsNested(e)) {
		AddParam(ctx, end, e, n);
	} else if (IsIf(e)) {
		i = IsTruthy(Eval(ctx, e->u.children[1])) ? 2 : 3;
		if (i < e->nchild) Flatten(ctx, e->u.children[i], end, n);
	} else if (IsBlock(e)) {
		for (i = 0; i < e->nchild; i++) Flatten(ctx, e->u.children[i], end, n);
	} else {
		/* (source "x" (dest "y")): two parameters */
		struct ParamList *own = NULL, **ownEnd = &own;
		struct SExpr *rest;
		UWORD nown = 0;
		for (i = 0; i < e->nchild; i++) {
			if (i && GivesParameters(e->u.children[i])) Flatten(ctx, e->u.children[i], end, n);
			else AddParam(ctx, &ownEnd, e->u.children[i], &nown);
		}
		rest = NewList(ctx, own, nown);
		if (rest) AddParam(ctx, end, rest, n);
	}
}

/* The original finds the parameters of a statement wherever they are written:
 * (copyfiles ... (if x (infos))), in a block, or inside another parameter
 * (measured).  Returns the statement with all of them side by side. */
static struct SExpr *SortParameters(struct EvalCtx *ctx, struct SExpr *call)
{
	static STRPTR statements[] = {
		(STRPTR)"copyfiles", (STRPTR)"copylib", (STRPTR)"makedir", (STRPTR)"delete", (STRPTR)"rename",
		(STRPTR)"textfile", (STRPTR)"tooltype", (STRPTR)"startup", (STRPTR)"makeassign", (STRPTR)"protect",
		(STRPTR)"run", (STRPTR)"execute", (STRPTR)"rexx",
		(STRPTR)"askbool", (STRPTR)"askchoice", (STRPTR)"askoptions", (STRPTR)"asknumber",
		(STRPTR)"askstring", (STRPTR)"askdir", (STRPTR)"askfile", (STRPTR)"askdisk", NULL };
	struct ParamList *l = NULL, **end = &l;
	struct SExpr *sorted;
	UWORD i, n = 0;

	for (i = 1; i < call->nchild && !IsNested(call->u.children[i]); i++) ;
	if (i >= call->nchild || !InWords(statements, call->u.children[0]->u.text))
		return call;
	AddParam(ctx, &end, call->u.children[0], &n);
	for (i = 1; i < call->nchild; i++)
		Flatten(ctx, call->u.children[i], &end, &n);
	sorted = NewList(ctx, l, n);
	return sorted ? sorted : call;
}

static STRPTR EvalCall(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR name;
	ULONG i;

	/* an error or abort happened: nothing is done any more */
	if (call->nchild == 0 || ctx->done)
		return (STRPTR)"";

	/* Real Installer's "block" mechanism (confirmed against the actual
	 * public Installer.guide's "Data Types" node): a statement whose own
	 * first element is itself a parenthesized list, rather than a
	 * primitive-name symbol, is a sequence of statements to run in
	 * order, returning the last one's result -- e.g.
	 * `(if cond ((s1)(s2)(s3)))`. This is what gives if/procedure bodies
	 * more than one statement; found to be very common in real-world
	 * procedure bodies via corpus survey. */
	if (call->u.children[0]->type == SX_LIST)
		return EvalBlock(ctx, call);

	if (call->u.children[0]->type == SX_STRING ||
	    call->u.children[0]->type == SX_VARREF ||
	    call->u.children[0]->type == SX_VAR)
		return EvalStringSubst(ctx, call);

	if (call->u.children[0]->type != SX_SYMBOL)
		return (STRPTR)"";

	name = call->u.children[0]->u.text;
	call = SortParameters(ctx, call);
	if (ctx->done)
		return (STRPTR)"";

	for (i = 0; PrimTable[i].name; i++) {
		if (StrEqCI(PrimTable[i].name, name)) {
			STRPTR r;
			BOOL own = FALSE;
			if (ChangesSystem(call, name, &own)) {
				if (!own) {
					LONG c = ConfirmStatement(ctx, call);
					if (c == UI_ABORT) AbortByUser(ctx);
					if (c == UI_ABORT || c == UI_SKIP) return (STRPTR)"0";
				}
				if (!own && Pretending(ctx, call)) {
					/* what success looks like: run & co. return 0,
					 * makedir and the rest are rarely looked at */
					return (name[0] == 'r' || name[0] == 'R' || name[0] == 'e' || name[0] == 'E') &&
					       !StrEqCI(name, (STRPTR)"rename") ? (STRPTR)"0" : (STRPTR)"1";
				}
				if (!ctx->pretend) ctx->touched = TRUE;
			}
			r = PrimTable[i].handler(ctx, call);
			if (!ctx->done && !UI_Poll()) {       /* Esc while working */
				NILogOnly("[Esc] installation aborted by the user\n");
				AbortByUser(ctx);
			}
			/* transcript: what every question was answered with */
			if ((name[0] == 'a' || name[0] == 'A') && (name[1] == 's' || name[1] == 'S') &&
			    (name[2] == 'k' || name[2] == 'K')) {
				STRPTR prompt = FindKeywordArg(ctx, call, (STRPTR)"prompt");
				NILogOnly("[%s] %s -> \"%s\"\n", (ULONG)name,
					(ULONG)(STRPTR)(prompt ? prompt : (STRPTR)""), (ULONG)r);
				AF_Record(name, prompt, r);   /* CREATEANSWER capture */
			}
			return r;
		}
	}

	for (i = 0; i < ctx->nprocs; i++) {
		if (StrEqCI(ctx->procs[i].name, name))
			return CallProcedure(ctx, ctx->procs[i].def, call);
	}

	/* A bare (sigil-less) VARIABLE in head position is the same string-
	 * substitution idiom as a literal or #/@ head, one level removed:
	 * ModePro's `(set path_modepro_prompt (path_modepro_prompt path_commodities))`
	 * formats a translated "%s" template held in a plain variable.  Only
	 * reached when no primitive or procedure has that name. */
	if (EnvHas(ctx->env, name))
		return EvalStringSubst(ctx, call);

	if (!IsParameter(call))
		NILogPrintf("Unknown primitive: %s\n", (ULONG)name);
	return (STRPTR)"";
}

STRPTR Eval(struct EvalCtx *ctx, struct SExpr *expr)
{
	if (!expr)
		return (STRPTR)"";

	switch (expr->type) {
	case SX_STRING:
		return expr->u.text;
	case SX_SYMBOL:
	case SX_VARREF:
		/* Every bare word is a variable ('#' and '@' are part of its
		 * name). One that was never set is empty in a text and 0 in a
		 * comparison; TRUE and FALSE are 1 and 0. */
		if (EnvHas(ctx->env, expr->u.text))
			return EnvGet(ctx->env, expr->u.text);
		if (StrEqCI(expr->u.text, (STRPTR)"TRUE"))
			return (STRPTR)"1";
		if (StrEqCI(expr->u.text, (STRPTR)"FALSE"))
			return (STRPTR)"0";
		return (STRPTR)NI_Unset;
	case SX_VAR: {
		/* $name, this interpreter's own way to read a variable */
		char hash[128];
		ULONG n = 0;
		STRPTR p = expr->u.text;
		if (EnvHas(ctx->env, p))
			return EnvGet(ctx->env, p);
		hash[n++] = '#';
		while (*p && n < sizeof(hash) - 1) hash[n++] = *p++;
		hash[n] = '\0';
		return EnvGet(ctx->env, (STRPTR)hash);
	}
	case SX_NUMBER:
		return FormatNumber(ctx->arena, expr->u.number);
	case SX_LIST:
		return EvalCall(ctx, expr);
	default:
		return (STRPTR)"";
	}
}

/* The number 0 and an empty string are false, any other text is true. */
BOOL IsTruthy(STRPTR s)
{
	return s[0] && !(s[0] == '0' && !s[1]);
}

/* Per the real, public Installer.guide: a keyword parameter like
 * `prompt'/`help' commonly takes MULTIPLE arguments to concatenate,
 * e.g. MUI's own `(prompt #copying #srcname "...")' -- three separate
 * pieces, not one `(cat ...)'-wrapped string. Previously this only ever
 * evaluated `child->u.children[1]', the keyword's FIRST argument,
 * silently dropping every piece after it -- found live via a real MUI
 * install showing a copylib confirm dialog reading just "Copying" with
 * no filename at all (should read "Copying <srcname>..."). This is the
 * SAME underlying bug independently patched ad-hoc for `command'
 * (prim_startup.c), `message', and `exit' (prim_control.c) before this
 * -- fixing it once here, in the single shared helper every primitive's
 * keyword-argument lookup goes through, covers all of them at once
 * (copyfiles/copylib/askbool/askdir/askchoice/makedir/delete/etc')
 * instead of requiring a separate ad-hoc fix per primitive. Callers
 * that only ever see a single argument (the overwhelming majority --
 * `source'/`dest'/`default' etc） are unaffected: concatenating one
 * piece is identical to returning it directly. */
STRPTR FindKeywordArg(struct EvalCtx *ctx, struct SExpr *call, STRPTR keyword)
{
	UWORD i;
	for (i = 1; i < call->nchild; i++) {
		struct SExpr *child = call->u.children[i];
		if (child->type == SX_LIST && child->nchild >= 2 &&
			child->u.children[0]->type == SX_SYMBOL &&
			StrEqCI(child->u.children[0]->u.text, keyword)) {
			return child->nchild == 2 ? Eval(ctx, child->u.children[1]) : JoinArgs(ctx, child, 1);
		}
	}
	return NULL;
}

BOOL FindFlag(struct SExpr *call, STRPTR keyword)
{
	UWORD i;
	for (i = 1; i < call->nchild; i++) {
		struct SExpr *child = call->u.children[i];
		if (child->type == SX_LIST && child->nchild >= 1 &&
			child->u.children[0]->type == SX_SYMBOL &&
			StrEqCI(child->u.children[0]->u.text, keyword))
			return TRUE;
	}
	return FALSE;
}

BOOL ConfirmWanted(struct EvalCtx *ctx, struct SExpr *call)
{
	UWORD i;
	for (i = 1; i < call->nchild; i++) {
		struct SExpr *child = call->u.children[i];
		char need = '2';
		if (child->type != SX_LIST || child->nchild < 1 ||
		    child->u.children[0]->type != SX_SYMBOL ||
		    !StrEqCI(child->u.children[0]->u.text, (STRPTR)"confirm"))
			continue;
		if (child->nchild > 1) {
			struct SExpr *arg = child->u.children[1];
			STRPTR s = arg->type == SX_SYMBOL ? arg->u.text : Eval(ctx, arg);
			/* a symbol is the level's name, or else a variable */
			if (arg->type == SX_SYMBOL && *s != 'n' && *s != 'N' && *s != 'a' && *s != 'A' &&
			    *s != 'e' && *s != 'E')
				s = Eval(ctx, arg);
			/* a Novice is never asked, not even with (confirm "novice") */
			if (*s == 'n' || *s == 'N' || *s == '0' || *s == 'a' || *s == 'A' || *s == '1')
				need = '1';
		}
		return EnvGet(ctx->env, (STRPTR)"@user-level")[0] >= need;
	}
	return FALSE;
}
