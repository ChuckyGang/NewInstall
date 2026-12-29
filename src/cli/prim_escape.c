/* execute/run/rexx -- see eval.c's PrimTable.
 *
 * These hand off to arbitrary AmigaDOS commands or ARexx programs, which
 * can do anything outside the primitive set this interpreter tracks --
 * that's the whole reason NI_MarkIncompleteTracking exists (see
 * src/lib/niapi.h and docs/MANIFEST-FORMAT.md). Called BEFORE shelling
 * out, on every call unconditionally, not just on failure: even a
 * "successful" execute/run/rexx may have touched files this interpreter
 * has no way to see.
 *
 * Phase 3 simplification: `run` (real Installer backgrounds it) executes
 * synchronously here too, same as `execute` -- this interpreter has no
 * visibility into what either one does regardless, so the only
 * difference is script timing, not tracking accuracy.
 */
#include <exec/types.h>
#include <dos/dos.h>
#include <dos/dostags.h>
#include <proto/dos.h>

#include "eval.h"
#include "runscript.h"
#include "../lib/niapi.h"
#include "nilog.h"

static BOOL StrEqCI(STRPTR a, STRPTR b)
{
	for (; *a && ((*a >= 'A' && *a <= 'Z') ? *a + 32 : *a) == ((*b >= 'A' && *b <= 'Z') ? *b + 32 : *b); a++, b++) ;
	return *a == *b;
}

/* Per the real, public Installer.guide's "s_run"/"s_execute" nodes:
 * both "return... the primary result of the program/script directly"
 * -- i.e. the child's actual numeric return code, which real scripts
 * depend on directly (ClassAct2Demo's own `(if (<> (run "...
 * CheckAssign...") 0) ...)`). The previous Execute()-based
 * implementation always returned "" regardless of what the child
 * actually returned, silently breaking that idiom (CheckAssign's result
 * was never actually checked -- the "add to LIBS:" branch could never
 * fire no matter what).
 *
 * Switched to SystemTagList(), which (unlike Execute(), a launch-
 * succeeded/failed BOOL) hands back the child's real exit code as its
 * own return value. Explicit SYS_Input on a freshly opened NIL: --
 * deliberately NOT this process's own Input() -- is what actually
 * fixes the hang this was found for: a shared/default input stream
 * risks the child either blocking on a read nobody will ever answer,
 * or (per this file's own earlier investigation, now superseded) the
 * OS trying to open a fresh interactive console when none is available
 * in a non-interactive launch context. NIL: always returns immediate
 * EOF on read, so a child that tries to read stdin gets an instant
 * empty result instead of blocking either way. SYS_Output stays this
 * process's own Output() so the child's messages still show up in the
 * same window/log the rest of the script writes to.
 *
 * nilIn is deliberately never Close()'d here: whether SystemTagList
 * takes ownership of a caller-supplied SYS_Input handle and closes it
 * itself isn't clearly documented for the synchronous (non-SYS_Asynch)
 * case -- risking a double-Close() (UB, can corrupt the DOS filehandle
 * table) is worse than leaking one NIL: handle per run/execute/rexx
 * call for the rest of this process's life. */
/* useExecuteDir: per the guide's "Pre-Defined Variables" node,
 * "@execute-dir -- If this variable is set to a valid path, then the
 * Installer will change directory to it whenever a `run' or `execute'
 * statement is performed." Documented for run/execute only, so rexx
 * passes FALSE. Implemented by temporarily re-pointing THIS process's
 * current directory around the call -- SystemTagList's child inherits
 * the caller's current dir by default -- and always restoring after. */
static STRPTR RunCommandLine(struct EvalCtx *ctx, STRPTR cmd, BOOL useExecuteDir)
{
	BPTR nilIn;
	LONG rc;
	struct TagItem tags[3];
	BPTR dirLock = 0, oldDir = 0;

	NI_MarkIncompleteTracking(ctx->session, cmd);

	if (useExecuteDir) {
		STRPTR xdir = EnvGet(ctx->env, (STRPTR)"@execute-dir");
		if (xdir && xdir[0]) {
			dirLock = Lock(xdir, ACCESS_READ);
			if (dirLock)
				oldDir = CurrentDir(dirLock);
		}
	}

	NILogOnly("[run] %s\n", (ULONG)cmd);
	/* Like the real Installer, an interactive console is handed on to the
	 * command so it can prompt (AmiTCP's setup runs its own `login`); only
	 * a non-interactive Input() (redirection) gets NIL:.  Never the same
	 * handle for input and output: that freezes the machine. */
	nilIn = 0;
	if (!Input() || Input() == Output() || !IsInteractive(Input()))
		nilIn = Open((STRPTR)"NIL:", MODE_OLDFILE);

	tags[0].ti_Tag = SYS_Input;  tags[0].ti_Data = nilIn ? (ULONG)nilIn : (ULONG)Input();
	tags[1].ti_Tag = SYS_Output; tags[1].ti_Data = (ULONG)Output();
	tags[2].ti_Tag = TAG_DONE;   tags[2].ti_Data = 0;

	/* From an icon the Shell's "failed returncode 10" would open a console
	 * window; the script looks at the code itself. */
	if (runOptions.fromIcon) {
		static char quiet[1100];
		STRPTR p = (STRPTR)"FailAt 2147483647\n", q = cmd;
		ULONG n = 0;
		while (*p) quiet[n++] = *p++;
		while (*q && n < sizeof(quiet) - 1) quiet[n++] = *q++;
		quiet[n] = '\0';
		rc = SystemTagList((STRPTR)quiet, tags);
	} else
		rc = SystemTagList(cmd, tags);

	/* Per the guide's "@ioerr" note: "Starting with Installer V42,
	 * this variable is also set by the run, execute, and rexx
	 * statements." */
	EnvSet(ctx->env, (STRPTR)"@ioerr", FormatNumber(ctx->arena, IoErr()));

	if (dirLock) {
		CurrentDir(oldDir);
		UnLock(dirLock);
	}

	return FormatNumber(ctx->arena, rc);
}

/* All arguments with a space between them (measured); start may be "". */
static STRPTR JoinArguments(struct EvalCtx *ctx, struct SExpr *call, STRPTR start)
{
	char *out = ArenaAlloc(ctx->arena, 1024);
	ULONG pos = 0;
	UWORD i;
	if (!out) return NULL;
	while (*start) out[pos++] = *start++;
	for (i = 1; i < call->nchild; i++) {
		struct SExpr *c = call->u.children[i];
		STRPTR s;
		/* (prompt ...) and the like are not part of the command */
		if (c->type == SX_LIST && c->nchild > 0 && c->u.children[0]->type == SX_SYMBOL) {
			static STRPTR words[] = { (STRPTR)"prompt", (STRPTR)"help", (STRPTR)"confirm", (STRPTR)"safe", NULL };
			UWORD k;
			for (k = 0; words[k] && !StrEqCI(words[k], c->u.children[0]->u.text); k++) ;
			if (words[k]) continue;
		}
		s = Eval(ctx, c);
		if (pos && out[pos - 1] != ' ' && pos < 1023) out[pos++] = ' ';
		while (*s && pos < 1023) out[pos++] = *s++;
	}
	out[pos] = '\0';
	return ctx->done ? NULL : (STRPTR)out;
}

/* A script needs no s bit: it is started with the Execute command. */
STRPTR PrimExecute(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR cmd = call->nchild > 1 ? JoinArguments(ctx, call, (STRPTR)"Execute ") : NULL;
	return cmd ? RunCommandLine(ctx, cmd, TRUE) : (STRPTR)"";
}

STRPTR PrimRun(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR cmd = call->nchild > 1 ? JoinArguments(ctx, call, (STRPTR)"") : NULL;
	return cmd ? RunCommandLine(ctx, cmd, TRUE) : (STRPTR)"";
}

STRPTR PrimRexx(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR script;
	char cmd[300];
	ULONG pos = 0;
	STRPTR p;

	if (call->nchild < 2) {
		return (STRPTR)"";
	}
	script = Eval(ctx, call->u.children[1]);

	/* Shells out via the standard "rx" ARexx wrapper command (present on
	 * any system with rexxsyslib.library + the rx CLI tool installed,
	 * which real Installer's rexx primitive also depends on) rather than
	 * building an ARexx message + port send by hand. */
	for (p = (STRPTR)"rx "; *p;)
		cmd[pos++] = *p++;
	for (p = script; *p && pos < sizeof(cmd) - 1;)
		cmd[pos++] = *p++;
	cmd[pos] = '\0';

	return RunCommandLine(ctx, (STRPTR)cmd, FALSE);
}
