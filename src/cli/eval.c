/* Tree-walking evaluator. Primitive dispatch is a linear {name,handler}
 * table (under 50 primitives total even once every phase's primitives
 * are in, so linear search is fine -- no need for hashing). Handlers
 * live in prim_fs.c/prim_control.c; this file only owns the table, the
 * core Eval() switch, and the small shared helpers (FindKeywordArg,
 * IsTruthy) those handlers use.
 */
#include <exec/types.h>
#include <proto/dos.h>

#include "eval.h"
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

static BOOL StrEq(STRPTR a, STRPTR b)
{
	while (*a && *a == *b) { a++; b++; }
	return *a == *b;
}

/* Case-insensitive: real Installer scripts write these operator/logical
 * keywords in both cases (confirmed via corpus survey -- e.g. `AND` and
 * `and`, `BITAND` and `bitand`, `IN` and `in` all appear in real
 * scripts). Used for primitive-name AND user-defined-procedure-name
 * dispatch in EvalCall below; FindKeywordArg's keyword matching is
 * unaffected (scripts consistently use lowercase there). */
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

	while (bodyStart < def->nchild && def->u.children[bodyStart]->type == SX_VARREF)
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
 * Handles the two documented conversions, `%s` and `%ld`; anything else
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
	STRPTR fmt = Eval(ctx, call->u.children[0]);
	char *out = ArenaAlloc(ctx->arena, 512);
	ULONG pos = 0;
	UWORD argIdx = 1;
	STRPTR p;

	if (!out)
		return (STRPTR)"";

	for (p = fmt; *p && pos < 511; p++) {
		STRPTR val, v;
		if (*p != '%' || !p[1]) {
			out[pos++] = *p;
			continue;
		}
		if (p[1] == 's') {
			val = (argIdx < call->nchild) ? Eval(ctx, call->u.children[argIdx++]) : (STRPTR)"";
			for (v = val; *v && pos < 511; v++) out[pos++] = *v;
			p += 1;
		} else if (p[1] == 'l' && p[2] == 'd') {
			val = (argIdx < call->nchild) ? Eval(ctx, call->u.children[argIdx++]) : (STRPTR)"";
			for (v = val; *v && pos < 511; v++) out[pos++] = *v;
			p += 2;
		} else {
			out[pos++] = *p; /* unrecognized %-sequence: copy the '%' literally */
		}
	}
	out[pos] = '\0';
	return out;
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

static STRPTR EvalCall(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR name;
	ULONG i;

	if (call->nchild == 0)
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

	for (i = 0; PrimTable[i].name; i++) {
		if (StrEqCI(PrimTable[i].name, name)) {
			STRPTR r;
			BOOL own = FALSE;
			if (ChangesSystem(call, name, &own)) {
				if (!own && Pretending(ctx, call)) {
					ctx->lastFailed = FALSE;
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
		/* Real Installer has no read-sigil at all (confirmed against
		 * the actual public Installer.guide -- see PrimSet's comment
		 * in prim_control.c): a bareword symbol IS a variable read if
		 * a variable by that exact name was ever `set`, and only
		 * falls back to being its own literal text (a self-evaluating
		 * constant, e.g. `ALL`/`TRUE`, or a name nothing ever set) if
		 * no such variable exists. This is what makes real scripts'
		 * `(if (< exec-version 37) ...)`-style bare reads work. */
		return EnvHas(ctx->env, expr->u.text) ? EnvGet(ctx->env, expr->u.text) : (STRPTR)expr->u.text;
	case SX_VAR:
		return EnvGet(ctx->env, expr->u.text);
	case SX_NUMBER:
		return FormatNumber(ctx->arena, expr->u.number);
	case SX_LIST:
		return EvalCall(ctx, expr);
	default:
		return (STRPTR)"";
	}
}

BOOL IsTruthy(STRPTR s)
{
	if (StrEq(s, (STRPTR)"TRUE"))
		return TRUE;
	/* Negative numbers are nonzero, i.e. TRUE -- the previous
	 * digits-only check silently made every "-1"-style value FALSE
	 * (e.g. foreach's @each-type is negative for files, and protect's
	 * documented get-failure result is -1). */
	if (s[0] == '-' && s[1] >= '1' && s[1] <= '9')
		return TRUE;
	if (s[0] >= '0' && s[0] <= '9') {
		while (*s) {
			if (*s != '0')
				return TRUE;
			s++;
		}
	}
	return FALSE;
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
			StrEq(child->u.children[0]->u.text, keyword)) {
			if (child->nchild == 2)
				return Eval(ctx, child->u.children[1]);
			{
				char *buf = ArenaAlloc(ctx->arena, 2048);
				ULONG pos = 0;
				UWORD j;
				if (!buf)
					return Eval(ctx, child->u.children[1]);
				for (j = 1; j < child->nchild; j++) {
					STRPTR s = Eval(ctx, child->u.children[j]);
					while (*s && pos < 2047)
						buf[pos++] = *s++;
				}
				buf[pos] = '\0';
				return (STRPTR)buf;
			}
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
			StrEq(child->u.children[0]->u.text, keyword))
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
		    !StrEq(child->u.children[0]->u.text, (STRPTR)"confirm"))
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
