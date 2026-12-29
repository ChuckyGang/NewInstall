#ifndef EVAL_H
#define EVAL_H

#include <exec/types.h>

#include "ast.h"
#include "env.h"
#include "arena.h"

#define NI_MAX_PROCEDURES 64

struct EvalCtx {
	APTR session;        /* from NI_BeginInstall -- see runscript.c */
	struct NIEnv *env;
	struct Arena *arena;  /* also used for runtime scratch strings, e.g. number->string */
	BOOL done;    /* TRUE once complete/exit/abort has run */
	BOOL success; /* meaningful once done == TRUE: commit vs abort the session */

	/* Errors, see RaiseError().  An error sets done, so that everything stops;
	 * inside (trap ...) it also sets error, and PrimTrap goes on from there.
	 * Without a trap, and after an abort, failed is set: runscript.c then runs
	 * the (onerror ...) statements and ends the installation. */
	LONG error;        /* NI_ERR_*, only while a trap is being left */
	BOOL failed;
	struct SExpr *onError; /* the last (onerror ...) statement, or NULL */
	UWORD trapDepth;   /* > 0 while evaluating a (trap ...) body */

	/* User-defined procedures (found via real-world corpus survey to be
	 * heavily used -- "procedure"/named-call is a real, documented
	 * Installer feature, not a from-scratch addition). def is the whole
	 * original `(procedure name #arg1 #arg2 ... body1 body2 ...)` list
	 * node -- see prim_control.c's PrimProcedure (registers, evaluated
	 * when the definition statement itself runs) and EvalCall's
	 * call-by-name dispatch fallback (splits def's children back into
	 * the #arg-VARREF run vs body statements at call time). */
	struct { STRPTR name; struct SExpr *def; } procs[NI_MAX_PROCEDURES];
	UWORD nprocs;

	/* Most recent raw askdir()/askfile() result -- lets copyfiles/copylib
	 * (prim_fs.c) notice and flag when a destination is exactly that
	 * user-chosen directory itself, with no subfolder of its own
	 * (tackon'd onto it), a real point of confusion for anyone running a
	 * real install: found via a real script (DiskSalv4's own Install)
	 * that copies its program straight into whatever directory askdir
	 * returned, with zero indication that no new "DiskSalv4"-style
	 * subdirectory would be created. NULL until the first askdir/askfile
	 * call. */
	STRPTR lastAskDirResult;

	/* The destination MaybeNoteNoSubfolder (prim_fs.c) has ALREADY
	 * shown its one-time "files land directly here" popup for. A real
	 * install (YAM) copies dozens of files into that same picked
	 * directory, and the note was firing a blocking Continue popup on
	 * every single one -- unusable. Show it once per destination
	 * instead. NULL until the first note is shown. */
	STRPTR notedNoSubfolderDest;

	/* Set by PrimExit (see prim_control.c) for runscript.c to act on
	 * after the eval loop ends. Real Installer.guide's "cs_exit" node:
	 * "(exit <string> <string> ... (quiet)) ... If strings are
	 * provided, they are displayed. The 'done with installation'
	 * message is then displayed... If (quiet) is specified, the final
	 * report display is skipped." Previously PrimExit ignored its
	 * arguments entirely -- a real script's own completion text (e.g.
	 * ToolManager's `(exit #text_complete (quiet))`) never showed,
	 * replaced by this interpreter's generic "<pkgname> installed."
	 * line regardless. */
	STRPTR exitMessage; /* NULL if exit was never called with any string args */
	BOOL exitQuiet;

	/* Incremented/decremented around PrimForeach's body evaluation (see
	 * prim_control.c) -- >0 means the statement currently executing is
	 * inside a `foreach` loop body, however many levels deep. Used by
	 * ConfirmCopyOp (prim_fs.c) to suppress a `(confirm)`-gated
	 * copyfiles/copylib popup per iteration: confirmed live against real
	 * Installer 4.33 that a script's own `(confirm "expert")` on a
	 * per-file copy called from inside a `foreach` (e.g. MUI's
	 * `P_COPYDIR`, one `P_COPYFILE`/`copylib` call per matched file)
	 * does NOT prompt per file even in Expert mode, while the exact same
	 * confirm expression on a directly-called, non-looped copy (e.g. the
	 * main engine/docs) DOES prompt -- real Installer's own script-
	 * counting/nesting behavior, not a user-level distinction (the
	 * script never touches `@user-level` itself). Empirically matched
	 * rather than fully understood from the guide text alone, which
	 * doesn't document this nuance explicitly. */
	ULONG foreachDepth;

	/* The startup screens (user level, installation options).  A script
	 * with a (welcome) statement gets them when that is reached, any other
	 * before its first statement -- see StartupScreens(), runscript.c. */
	BOOL welcomePending;
	LONG defLevel, minLevel;

	/* "Pretend to Install": statements that change something are only
	 * logged, unless they carry (safe). */
	BOOL pretend;
	BOOL touched;      /* something may have been changed */
};

typedef STRPTR (*PrimHandler)(struct EvalCtx *ctx, struct SExpr *call);

struct PrimDef {
	STRPTR name;
	PrimHandler handler;
};

/* Evaluates one expression, returning its string value ("" for
 * statements with no meaningful value, e.g. makedir). Never returns
 * NULL -- every primitive handler in prim_fs.c/prim_control.c follows
 * the same convention, callers can always print/compare the result
 * directly. */
STRPTR Eval(struct EvalCtx *ctx, struct SExpr *expr);

/* TRUE for the string "TRUE" (case-sensitive, matching this
 * interpreter's convention -- see prim_control.c's PrimIf) or a nonzero
 * decimal number string. Everything else, including "FALSE" and "", is
 * FALSE. */
BOOL IsTruthy(STRPTR s);

/* The values of the arguments from the first one on, put together: a text of
 * any length.  Flags in brackets, (all) or (quiet), and (help ...) are left
 * out; "" if there is nothing. */
STRPTR JoinArgs(struct EvalCtx *ctx, struct SExpr *call, UWORD first);

/* Looks up a `(keyword value)` sublist among call's arguments (skipping
 * index 0, the primitive name itself), evaluates and returns its value.
 * Returns NULL if keyword isn't present -- distinct from "" (present but
 * evaluates empty). Shared by prim_fs.c's copyfiles/copylib. */
STRPTR FindKeywordArg(struct EvalCtx *ctx, struct SExpr *call, STRPTR keyword);

/* Like FindKeywordArg, but for value-less flag keywords -- `(resident)`,
 * `(safe)`, `(confirm)`, `(infos)`, `(all)`, `(quiet)`, `(noreq)`, etc.
 * are all a single-element sublist (just the keyword symbol, no value),
 * which FindKeywordArg can never match (it requires nchild >= 2). Just
 * TRUE/FALSE for whether the flag is present at all. */
BOOL FindFlag(struct SExpr *call, STRPTR keyword);
/* Does the statement's (confirm <user-level>) apply at the current user level?
 * Without a level it means expert, as the guide says. */
BOOL ConfirmWanted(struct EvalCtx *ctx, struct SExpr *call);

/* Shows the startup screens; FALSE if the user aborted (ctx->done is set). */
BOOL StartupScreens(struct EvalCtx *ctx, STRPTR welcome);

/* What (trap ...) returns, see the guide.  Installer 43.3 traps all of them,
 * whatever the flags of the statement say. */
#define NI_ERR_SCRIPT 3
#define NI_ERR_DOS    4
#define NI_ERR_PARAM  5
/* An error that ends the installation, unless it is trapped.  dosErr is an
 * IoErr() code for NI_ERR_DOS, which also goes to @ioerr. */
VOID RaiseError(struct EvalCtx *ctx, LONG type, LONG dosErr, STRPTR text, STRPTR name);

/* TRUE (and logged) if this call must not change anything now. */
BOOL Pretending(struct EvalCtx *ctx, struct SExpr *call);

/* What a dialog's Abort does. */
VOID AbortByUser(struct EvalCtx *ctx);

/* Arena-allocated decimal/8-digit-hex string formatting, shared by
 * prim_query.c's getsize/getdiskspace/getsum and anywhere else a
 * primitive needs to turn a number back into this interpreter's
 * string-only value representation. */
STRPTR FormatNumber(struct Arena *arena, LONG val);
VOID WordWrap(STRPTR src, char *out, ULONG outSize);
STRPTR FormatHex8(struct Arena *arena, ULONG val);

/* Checks whether path's own "volume:"/"assign:"/"device:" prefix is
 * currently mounted, WITHOUT ever calling Lock() on it (walks the
 * in-memory DosList via LockDosList/FindDosEntry instead, which can
 * never trigger AmigaDOS's "Please insert volume X" requester).
 * Special-cases the standard set of assigns every properly booted
 * system has before any installer runs (SYS:, RAM:, LIBS:, C:, S:,
 * DEVS:, FONTS:, L:, ENV:, ENVARC:, T:) -- found needed live via TWO
 * separate false-negative bugs (SYS: isn't a literal DosList entry at
 * all; LIBS: -- a genuine real assign -- still came back not-found via
 * FindDosEntry for reasons never fully pinned down). Shared (not
 * duplicated) specifically because that hardcoded list is hard-won
 * knowledge that must not drift between copies -- see prim_ask.c's
 * implementation for the full history. A path with no colon at all is
 * treated as "fine, nothing to validate". */
BOOL VolumeExists(STRPTR path);

#endif /* EVAL_H */
