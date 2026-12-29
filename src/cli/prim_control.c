/* complete/exit/abort/message/set/if/while/until/foreach/trap/onerror/
 * working -- see eval.c's PrimTable.
 *
 * Phase 2 simplification, still true: `exit` and `complete` are treated
 * identically (both commit the session) -- real Installer scripts use
 * `exit` for "stop early but keep what's done" and `complete` for "done
 * successfully", which land in the same place here.
 *
 * trap/onerror here are a simplified, honestly-documented, from-scratch
 * interpretation, not a byte-perfect port of real Installer's semantics
 * (which are deep enough that guessing them from memory without a spec
 * to check against risked doing more harm than good -- see EvalCtx's
 * lastFailed/onErrorExpr fields in eval.h for exactly what's modeled).
 *
 * while/until/foreach accept any number of body statements (see
 * EvalSequence below) -- found the hard way, via a test script whose
 * loop-exit `(set ...)` was silently never reached because the first
 * cut of these only evaluated a single body expression, looping until
 * the MAX_LOOP_ITERATIONS safety guard cut it off. `if`'s then/else
 * CAN now hold more than one statement too: real Installer's own
 * "block" mechanism (confirmed against the actual public
 * Installer.guide) is wrapping the statements in one more set of
 * parens -- `(if cond ((s1)(s2)(s3)))` -- which eval.c's EvalCall
 * recognizes generically (a statement whose own first element is
 * itself a list runs every child as a sequence), so PrimIf below
 * needed no changes at all once that was added.
 *
 * PrimProcedure (user-defined procedures, `(procedure name [#arg...]
 * body...)` + call-by-name) is also here -- see eval.c's EvalCall for
 * the call-site dispatch and argument binding.
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dosasl.h>
#include <intuition/intuition.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>

#include "eval.h"
#include "../lib/niapi.h"
#include "nilog.h"
#include "ui.h"

/* Generous but finite loop bound for while/until/foreach -- a script
 * bug (or a condition that can never become false) hangs the interpreter
 * without this rather than just running long. */
#define MAX_LOOP_ITERATIONS 10000

/* (complete <number 0-100>) -- per the real, public Installer.guide
 * ("s_complete" node): "informs the user how complete the installation
 * is. The number... will be printed in the title bar." A PROGRESS
 * INDICATOR, not a terminator -- confirmed against the real spec after
 * a real-world script (RTGMaster's) recorded a completely empty
 * manifest despite running "successfully": this previously set
 * ctx->done, so the FIRST (complete N) progress call anywhere in a
 * script (scripts call it many times, at increasing percentages) ended
 * the entire script right there, before any of the real work after it
 * ever ran. `exit` is the real "stop the script now" statement (see
 * PrimExit) -- reaching end-of-file with no explicit exit/abort is also
 * a normal, successful completion (see runscript.c). */
STRPTR PrimComplete(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR pct = (call->nchild >= 2) ? Eval(ctx, call->u.children[1]) : (STRPTR)"";
	if (pct[0])   /* a bare (complete) has nothing to report */
		NILogPrintf("%s%% complete\n", (ULONG)pct);
	if (pct[0] >= '0' && pct[0] <= '9') {
		LONG n = 0;
		STRPTR p;
		for (p = pct; *p >= '0' && *p <= '9' && n < 100; p++) n = n * 10 + (*p - '0');
		UI_SetPercent(n > 100 ? 100 : n);
	}
	Flush(Output());
	return (STRPTR)"";
}

/* (delopts <opt> ...) -- V43 Installer: drops options previously enabled
 * with (options ...) - "fail", "nofail", "oknodelete", "force", "askuser".
 * This interpreter never carries such global option state (each copy
 * primitive decides per call), so there is nothing to delete; accepted so
 * DOpus 4.16's `(delopts "AskUser" "OkNoDelete" "Force")` runs clean. */
STRPTR PrimDelopts(struct EvalCtx *ctx, struct SExpr *call)
{
	(void)ctx; (void)call;
	return (STRPTR)"";
}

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

/* Per the real, public Installer.guide's "cs_exit" node: "(exit
 * <string> <string> ... (quiet)) ... If strings are provided, they are
 * displayed. The 'done with installation' message is then displayed...
 * If (quiet) is specified, the final report display is skipped."
 * Previously ignored every argument outright, so a real script's own
 * completion text (e.g. ToolManager's `(exit #text_complete (quiet))`)
 * never showed at all -- runscript.c's generic "<pkgname> installed."
 * line ran unconditionally regardless of what exit said. Stashes the
 * built message + quiet flag on ctx for runscript.c to act on after the
 * eval loop ends (this primitive itself has no access to pkgName or the
 * final report logic). Skips over the `(quiet)` flag's own list when
 * building the message (it's a control flag, not text to display) --
 * every other argument (string literal, #/@ variable, or a
 * string-substitution call like AmiSSL's own `(#str-success ...)`) is
 * Eval()'d and concatenated. */
STRPTR PrimExit(struct EvalCtx *ctx, struct SExpr *call)
{
	char *buf = ArenaAlloc(ctx->arena, 1024);
	ULONG pos = 0;
	UWORD i;
	BOOL any = FALSE;

	if (buf) {
		for (i = 1; i < call->nchild; i++) {
			struct SExpr *child = call->u.children[i];
			STRPTR s;
			if (child->type == SX_LIST && child->nchild == 1 &&
			    child->u.children[0]->type == SX_SYMBOL &&
			    StrEqCI(child->u.children[0]->u.text, (STRPTR)"quiet"))
				continue; /* the (quiet) flag itself, not message text */
			s = Eval(ctx, child);
			while (*s && pos < 1023)
				buf[pos++] = *s++;
			any = TRUE;
		}
		buf[pos] = '\0';
	}

	ctx->exitMessage = (buf && any) ? (STRPTR)buf : NULL;
	ctx->exitQuiet = FindFlag(call, (STRPTR)"quiet");

	ctx->done = TRUE;
	ctx->success = TRUE;
	return (STRPTR)"";
}

/* Per the guide's "cs_abort" node: "(abort <string> <string> ...)" --
 * multiple message arguments to concatenate, same as exit/message.
 * Previously only children[1] (the first line) printed, silently
 * dropping the rest -- found live via Miami's own
 * `(abort "Before you can install Miami you first need to\n"
 * "download and unpack..." ...)`, which showed only its first line. */
STRPTR PrimAbort(struct EvalCtx *ctx, struct SExpr *call)
{
	char *buf = ArenaAlloc(ctx->arena, 2048);
	ULONG pos = 0;
	UWORD i;
	STRPTR msg;

	for (i = 1; buf && i < call->nchild; i++) {
		STRPTR s = Eval(ctx, call->u.children[i]);
		while (*s && pos < 2047)
			buf[pos++] = *s++;
	}
	if (buf)
		buf[pos] = '\0';
	msg = (buf && pos) ? (STRPTR)buf : (STRPTR)"aborted";

	NILogPrintf("Install aborted: %s\n", (ULONG)msg);
	if (buf && pos)
		UI_Notice((STRPTR)"Sorry... an Error Has Occurred!", msg);
	ctx->done = TRUE;
	ctx->success = FALSE;
	return (STRPTR)"";
}

/* Per the real, public Installer.guide's "s_message" node: "(message
 * <string> <string> ... <parameters>) This statement displays a message
 * to the user in a window, along with Proceed, Abort and optional Help
 * buttons." Found live comparing ClassAct2Demo side-by-side against
 * real Installer: this previously just Printf'd the text into the
 * running transcript and returned immediately with no pause at all --
 * so a script's own informational messages (e.g. ClassAct's
 * "#caprefs-message" explaining CAPrefs before installing it) scrolled
 * past unread rather than actually stopping for acknowledgement, unlike
 * real Installer's own popup. The guide also documents a novice-level
 * suppression ("not printed at user level 0 unless `all' is
 * specified") -- skipped here, same as `startup's own confirm dialog
 * (see prim_startup.c's ShowStartupConfirm comment): this interpreter
 * deliberately has no auto-skip-by-user-level behavior anywhere, so
 * this always shows the popup rather than replicating level-gating
 * done nowhere else in this codebase.
 *
 * `(message <string> <string> ... <parameters>)` takes MULTIPLE string
 * arguments to concatenate, same as `exit` (see PrimExit's own comment
 * -- already fixed correctly there) -- previously this only ever
 * evaluated `children[1]`, the FIRST argument, silently dropping
 * everything after it. Found live via a real MUI install script:
 * `(message #intro_0 "\n\n" #intro_1 "\n\n" #intro_2)` showed only
 * `#intro_0` (title/copyright, 3 lines) with its actual welcome
 * paragraphs (`#intro_1`/`#intro_2`) simply gone, no error. Fixed to
 * walk every argument and concatenate, skipping the `(all)` flag's own
 * keyword-list (not text to display) the same way PrimExit skips
 * `(quiet)`. */
STRPTR PrimMessage(struct EvalCtx *ctx, struct SExpr *call)
{
	char *buf = ArenaAlloc(ctx->arena, 2048);
	ULONG pos = 0;
	UWORD i;
	STRPTR msg;
	struct Library *IntuitionBase;

	for (i = 1; buf && i < call->nchild; i++) {
		struct SExpr *child = call->u.children[i];
		STRPTR s;
		if (child->type == SX_LIST && child->nchild == 1 &&
		    child->u.children[0]->type == SX_SYMBOL &&
		    StrEqCI(child->u.children[0]->u.text, (STRPTR)"all"))
			continue; /* the (all) flag itself, not message text */
		if (child->type == SX_LIST && child->nchild >= 1 &&
		    child->u.children[0]->type == SX_SYMBOL &&
		    StrEqCI(child->u.children[0]->u.text, (STRPTR)"help"))
			continue; /* goes behind the Help button */
		s = Eval(ctx, child);
		while (*s && pos < 2047)
			buf[pos++] = *s++;
	}
	if (buf)
		buf[pos] = '\0';
	msg = buf ? (STRPTR)buf : (STRPTR)"";

	if (UI_IsOpen()) {
		NILogPrintf("%s\n", (ULONG)msg);
		if (UI_Message(msg, FindKeywordArg(ctx, call, (STRPTR)"help")) == UI_ABORT)
			AbortByUser(ctx);
		return msg;
	}

	IntuitionBase = OpenLibrary((STRPTR)"intuition.library", 37);

	NILogPrintf("%s\n", (ULONG)msg);
	Flush(Output()); /* so progress survives a crash later in the script, not just a clean exit */

	if (IntuitionBase) {
		struct EasyStruct es;
		char wrapped[1024];
		LONG gadget;

		WordWrap(msg, wrapped, sizeof(wrapped));

		es.es_StructSize = sizeof(struct EasyStruct);
		es.es_Flags = 0;
		es.es_Title = (STRPTR)"NewInstall";
		es.es_TextFormat = (STRPTR)wrapped;
		es.es_GadgetFormat = (STRPTR)"Proceed|Abort";

		/* EasyRequestArgs numbers gadgets from the RIGHT, starting at 0
		 * -- so with "Proceed|Abort", 0 == Abort, 1 == Proceed. */
		gadget = EasyRequestArgs(NULL, &es, NULL, NULL);
		CloseLibrary(IntuitionBase);

		if (gadget == 0) {
			ctx->done = TRUE;
			ctx->success = FALSE;
		}
	}

	return msg;
}

/* Real Installer has no `#`/`$` sigil for variable names at all --
 * confirmed against the actual public Installer.guide, which shows
 * `(set #x 5)` right alongside `(set <integer-var> (+ <string-var>))`,
 * and real scripts `set` and later read back plain bareword names like
 * `exec-version` with no prefix. `#`/`@` are just ordinary characters
 * some authors include in their OWN variable names (the guide's own
 * style advice: "select a prefix like `#'... to avoid collisions"), not
 * syntax. So the target here can be a plain SX_SYMBOL (the overwhelming
 * real-world case) or SX_VARREF (this project's lexer still tokenizes a
 * leading `#` as VARREF, harmlessly -- both name the same kind of
 * variable, see eval.c's Eval() SX_SYMBOL/SX_VARREF case). */
/* Per the guide's "s_set" node: `(set <varname> <value> [<varname2>
 * <value2> ...])` -- MULTIPLE name/value pairs in one call, returning
 * the value of the LAST assignment. The single-pair form is just the
 * degenerate case. Real scripts use the multi-pair form routinely
 * (AHI, DeluxePaint V, AmiTCP, DiskSalv4's MakeBoot -- confirmed via
 * corpus survey); the previous implementation silently dropped every
 * pair after the first. */
STRPTR PrimSet(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR value = (STRPTR)"";
	UWORD i;

	for (i = 1; i + 1 < call->nchild; i += 2) {
		if (call->u.children[i]->type != SX_SYMBOL && call->u.children[i]->type != SX_VARREF)
			break;
		value = Eval(ctx, call->u.children[i + 1]);
		EnvSet(ctx->env, call->u.children[i]->u.text, value);
	}
	return value;
}

/* The lexer strips the leading `#' off a `#var' token, so a variable
 * named dynamically -- via symbolset/symbolval's evaluated name string,
 * e.g. `(symbolset "#lang0" ...)` -- must be normalized the same way,
 * or the stored name ("#lang0") and a later literal `#lang0` read
 * (looked up as "lang0") would silently never match. `@' names are NOT
 * stripped (the lexer keeps those intact in bareword symbols). */
static STRPTR NormSymName(STRPTR s)
{
	return (*s == '#') ? s + 1 : s;
}

/* (symbolset <symbolname> <value> [...]) -- V42.9, per the guide's
 * "s_symbolset" node: like `set', but each NAME is itself an evaluated
 * expression (dynamic variable names, e.g. building "#lang0"/"#lang1"
 * in a loop). Returns the last assignment's value. */
STRPTR PrimSymbolset(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR value = (STRPTR)"";
	UWORD i;

	for (i = 1; i + 1 < call->nchild; i += 2) {
		STRPTR name = Eval(ctx, call->u.children[i]);
		value = Eval(ctx, call->u.children[i + 1]);
		if (*name)
			EnvSet(ctx->env, NormSymName(name), value);
	}
	return value;
}

/* (user <user-level>) -- per the guide's "ds_user" node: change the
 * user level of the current installation (a debugging statement, but
 * real shipped scripts use it too -- PFS3's own `(user 1)`/`(user
 * #tmp)`, SimpleFTP's `(user 2)`; 31 corpus scripts total). Accepts
 * the numeric 0/1/2 form or the novice/average/expert words; returns
 * the (new) current level. */
STRPTR PrimUser(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR arg;
	LONG level = -1;

	if (call->nchild < 2)
		return EnvGet(ctx->env, (STRPTR)"@user-level");

	arg = Eval(ctx, call->u.children[1]);
	if (arg[0] >= '0' && arg[0] <= '2' && !arg[1])
		level = arg[0] - '0';
	else if ((arg[0] == 'n' || arg[0] == 'N'))
		level = 0;
	else if ((arg[0] == 'a' || arg[0] == 'A'))
		level = 1;
	else if ((arg[0] == 'e' || arg[0] == 'E'))
		level = 2;

	if (level >= 0)
		EnvSet(ctx->env, (STRPTR)"@user-level", FormatNumber(ctx->arena, level));
	return EnvGet(ctx->env, (STRPTR)"@user-level");
}

/* Installer V44 (OS3.5/3.9-era) cosmetic primitives -- showmedia/
 * closemedia (picture/sound panes in the install window), effect
 * (startup-screen gradient), trace/retrace (script debugging).
 * Registered as deliberate silent no-ops: they only affect
 * presentation, and the alternative -- "Unknown primitive" printed
 * once per call -- turns e.g. a BoingBag install (which calls effect/
 * showmedia dozens of times) into noise that buries real warnings.
 * NOT stubbed: V44 primitives whose RESULT scripts branch on
 * (querydisplay, openwbobject) -- a wrong "" there would silently
 * change install behavior, so those still report themselves loudly. */
STRPTR PrimV44Noop(struct EvalCtx *ctx, struct SExpr *call)
{
	(void)ctx; (void)call;
	return (STRPTR)"";
}

STRPTR PrimIf(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR cond;

	if (call->nchild < 3)
		return (STRPTR)"";

	cond = Eval(ctx, call->u.children[1]);
	if (IsTruthy(cond))
		return Eval(ctx, call->u.children[2]);
	if (call->nchild >= 4)
		return Eval(ctx, call->u.children[3]);
	return (STRPTR)"";
}

/* while/until/foreach take an arbitrary number of body statements
 * (everything from startIdx to the end of the call), evaluated in order
 * -- unlike if's then/else, there's no second branch position to
 * disambiguate against, so this is unambiguous. Returns the last
 * statement's value, or "" for an empty body. */
static STRPTR EvalSequence(struct EvalCtx *ctx, struct SExpr *call, UWORD startIdx)
{
	STRPTR result = (STRPTR)"";
	UWORD i;
	for (i = startIdx; i < call->nchild && !ctx->done; i++)
		result = Eval(ctx, call->u.children[i]);
	return result;
}

STRPTR PrimWhile(struct EvalCtx *ctx, struct SExpr *call)
{
	ULONG guard = 0;

	if (call->nchild < 3)
		return (STRPTR)"";

	while (!ctx->done && IsTruthy(Eval(ctx, call->u.children[1]))) {
		EvalSequence(ctx, call, 2);
		if (++guard > MAX_LOOP_ITERATIONS) {
			NILogPrintf("while: exceeded %ld iterations, stopping\n", (LONG)MAX_LOOP_ITERATIONS);
			break;
		}
	}
	return (STRPTR)"";
}

STRPTR PrimUntil(struct EvalCtx *ctx, struct SExpr *call)
{
	ULONG guard = 0;

	if (call->nchild < 3)
		return (STRPTR)"";

	while (!ctx->done && !IsTruthy(Eval(ctx, call->u.children[1]))) {
		EvalSequence(ctx, call, 2);
		if (++guard > MAX_LOOP_ITERATIONS) {
			NILogPrintf("until: exceeded %ld iterations, stopping\n", (LONG)MAX_LOOP_ITERATIONS);
			break;
		}
	}
	return (STRPTR)"";
}

/* Per the real, public Installer.guide's "cs_foreach" node: "(foreach
 * <drawer name> <pattern> <statement>) For each file or directory
 * matching the pattern located in the given drawer, <statement> will
 * be executed. The special variables @each-name and @each-type will
 * contain the filename and the DOS object type... Negative values...
 * are for files, positive values represent directories."
 *
 * Previously completely misimplemented: treated the first argument as
 * a SCRIPT-CHOSEN VARIABLE NAME (reading its raw token text, never
 * evaluating it) to bind each match's FULL PATH to, and matched the
 * pattern alone with no drawer prefix at all -- meaning `(foreach
 * #sourcedir "#?" (if (< @each-type 0) ...))` (P_COPYDIR's real,
 * universal idiom, used by MUI, RTGMaster, and others) silently
 * clobbered #sourcedir's own value on the first iteration, scanned the
 * CURRENT DIRECTORY instead of the intended one (dropping #sourcedir's
 * actual value entirely), and left @each-type permanently unset (reads
 * back as "" -> ParseNum 0 -> `(< 0 0)` always false), so the loop body
 * NEVER ran for any real script using this standard pattern. Found via
 * a real MUI install: `Libs.info` (a plain file copy) got created but
 * the whole `Libs` directory (copied via `P_COPYDIR`, hence `foreach`)
 * never did -- muimaster.library and friends were never copied at all.
 *
 * Fixed to match the real spec: evaluate the drawer expression, build
 * "drawer/pattern" for MatchFirst/MatchNext (AmigaDOS's own ExAll-style
 * anchor-path scan already understands a full path+pattern), and set
 * the FIXED @each-name/@each-type variables (from ap_Info, the
 * FileInfoBlock MatchFirst/MatchNext fills in) every iteration. */
STRPTR PrimForeach(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR drawer, pattern, p;
	struct AnchorPath *ap;
	LONG err;
	ULONG guard = 0;
	char patBuf[NI_MAX_PATH];
	ULONG pos;

	if (call->nchild < 4)
		return (STRPTR)"";

	drawer = Eval(ctx, call->u.children[1]);
	pattern = Eval(ctx, call->u.children[2]);

	pos = 0;
	for (p = drawer; *p && pos < sizeof(patBuf) - 1; pos++) patBuf[pos] = *p++;
	if (pos > 0 && patBuf[pos - 1] != '/' && patBuf[pos - 1] != ':' && pos < sizeof(patBuf) - 1)
		patBuf[pos++] = '/';
	for (p = pattern; *p && pos < sizeof(patBuf) - 1; pos++) patBuf[pos] = *p++;
	patBuf[pos] = '\0';

	ap = AllocMem(sizeof(struct AnchorPath) + NI_MAX_PATH, MEMF_CLEAR);
	if (!ap)
		return (STRPTR)"";
	ap->ap_Strlen = NI_MAX_PATH; /* reserve space in ap_Buf for the full matched path */

	err = MatchFirst((STRPTR)patBuf, ap);
	ctx->foreachDepth++;
	while (err == 0 && !ctx->done) {
		EnvSet(ctx->env, (STRPTR)"@each-name", (STRPTR)ap->ap_Info.fib_FileName);
		EnvSet(ctx->env, (STRPTR)"@each-type", FormatNumber(ctx->arena, ap->ap_Info.fib_DirEntryType));
		EvalSequence(ctx, call, 3);
		if (++guard > MAX_LOOP_ITERATIONS) {
			NILogPrintf("foreach: exceeded %ld iterations, stopping\n", (LONG)MAX_LOOP_ITERATIONS);
			break;
		}
		err = MatchNext(ap);
	}
	ctx->foreachDepth--;
	MatchEnd(ap);
	FreeMem(ap, sizeof(struct AnchorPath) + NI_MAX_PATH);

	return (STRPTR)"";
}

STRPTR PrimOnerror(struct EvalCtx *ctx, struct SExpr *call)
{
	if (call->nchild < 2)
		return (STRPTR)"";
	ctx->onErrorExpr = call->u.children[1]; /* stored unevaluated, run later by PrimTrap on failure */
	return (STRPTR)"";
}

STRPTR PrimTrap(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR result;

	if (call->nchild < 2)
		return (STRPTR)"";

	ctx->lastFailed = FALSE;
	ctx->trapDepth++;
	result = Eval(ctx, call->u.children[1]);
	ctx->trapDepth--;
	if (ctx->lastFailed) {
		ctx->lastFailed = FALSE; /* swallow the failure at this scope */
		if (ctx->onErrorExpr)
			Eval(ctx, ctx->onErrorExpr);
	}
	return result;
}

/* (welcome <string> ...) -- per the guide's "s_welcome" node: the startup
 * screens wait until this is reached, so a script can run code before them,
 * and its text goes on whichever of them comes first.  A later (welcome)
 * has nothing left to show. */
STRPTR PrimWelcome(struct EvalCtx *ctx, struct SExpr *call)
{
	char *buf = ArenaAlloc(ctx->arena, 2048);
	ULONG pos = 0;
	UWORD i;

	if (!buf)
		return (STRPTR)"";
	for (i = 1; i < call->nchild; i++) {
		STRPTR s = Eval(ctx, call->u.children[i]);
		while (*s && pos < 2047)
			buf[pos++] = *s++;
	}
	buf[pos] = '\0';
	if (pos) {
		NILogPrintf("%s\n", (ULONG)buf);
		Flush(Output());
	}
	if (ctx->welcomePending) {
		ctx->welcomePending = FALSE;
		StartupScreens(ctx, (STRPTR)buf);
	}
	return (STRPTR)"";
}

STRPTR PrimWorking(struct EvalCtx *ctx, struct SExpr *call)
{
	char *buf = ArenaAlloc(ctx->arena, 1024);
	ULONG pos = 0;
	UWORD i;

	if (!buf)
		return (STRPTR)"";
	for (i = 1; i < call->nchild; i++) {
		STRPTR s = Eval(ctx, call->u.children[i]);
		while (*s && pos < 1023)
			buf[pos++] = *s++;
	}
	buf[pos] = '\0';
	NILogPrintf("Working: %s\n", (ULONG)buf);
	Flush(Output());
	UI_Working((STRPTR)buf);
	return (STRPTR)buf;
}

/* Per the real, public Installer.guide's "ds_debug" node: "(debug
 * <anything> <anything> ...) When the Installer is run from a Shell,
 * debug will print the values of the parameters with a space between
 * each parameter... If the parameter is an uninitialized variable, then
 * debug will print <NIL> as its value." Previously entirely
 * unregistered -- every real script's `(debug ...)` diagnostic call
 * (ToolManager's own script uses several) printed a spurious "Unknown
 * primitive: debug" line instead of anything useful. The <NIL> case
 * needs checking EnvHas() directly per-argument (bypassing the generic
 * bareword-symbol fallback in Eval(), which returns the token's own
 * literal text for an unset #/@ variable, not "<NIL>"). */
STRPTR PrimDebug(struct EvalCtx *ctx, struct SExpr *call)
{
	UWORD i;
	for (i = 1; i < call->nchild; i++) {
		struct SExpr *arg = call->u.children[i];
		STRPTR val;
		if ((arg->type == SX_VARREF || arg->type == SX_VAR) && !EnvHas(ctx->env, arg->u.text))
			val = (STRPTR)"<NIL>";
		else
			val = Eval(ctx, arg);
		if (i > 1)
			NILogOnly(" ");
		NILogOnly("%s", (ULONG)val);
	}
	NILogOnly("\n");
	return (STRPTR)"";
}

/* Per the real, public Installer.guide's "f_transcript" node:
 * "(transcript <string> <string> ...) Concatenates the strings,
 * appends a newline and then prints the resulting string to the
 * transcript file (if any)." Unlike `debug` (documented to print to
 * the Shell console specifically), this targets a LOGFILE this
 * interpreter doesn't implement at all -- "if any" means a genuine
 * silent no-op is the correct, honest behavior here, not falling back
 * to console output the way `debug` does. Previously entirely
 * unregistered, printing a real "Unknown primitive: transcript" line
 * on every call (MUI's own `P_COPYDIR` procedure calls it once per
 * invocation -- confirmed live, ~10 spurious lines during Libs/Locale
 * copying). Arguments are still Eval()'d for any side effects, matching
 * this interpreter's general "always evaluate" convention, just not
 * printed anywhere. */
STRPTR PrimTranscript(struct EvalCtx *ctx, struct SExpr *call)
{
	UWORD i;
	for (i = 1; i < call->nchild; i++)
		Eval(ctx, call->u.children[i]);
	return (STRPTR)"";
}

/* Registers the definition (name + a pointer to the whole `(procedure
 * ...)` node) for later call-by-name dispatch in eval.c's EvalCall --
 * does NOT evaluate the body now, only when actually called. Matches
 * real Installer's own requirement that a procedure be defined before
 * it's called (straightforward top-to-bottom script execution already
 * gives us that as long as registration happens here, at the point the
 * defining statement itself runs). Silently ignores a malformed
 * definition or a full registry (NI_MAX_PROCEDURES -- generous enough
 * that no real script should hit it). */
STRPTR PrimProcedure(struct EvalCtx *ctx, struct SExpr *call)
{
	if (call->nchild < 2 || call->u.children[1]->type != SX_SYMBOL)
		return (STRPTR)"";
	if (ctx->nprocs < NI_MAX_PROCEDURES) {
		ctx->procs[ctx->nprocs].name = call->u.children[1]->u.text;
		ctx->procs[ctx->nprocs].def = call;
		ctx->nprocs++;
	}
	return (STRPTR)"";
}
