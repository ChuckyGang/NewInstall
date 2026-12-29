/* startup -- see eval.c's PrimTable.
 *
 * `(startup "MarkerName" (command "text"))` -- inserts or updates
 * (idempotent re-run) a marker-delimited block in S:User-Startup:
 * ";BEGIN MarkerName" / command text / ";END MarkerName". Performs the
 * actual file rewrite here rather than delegating to the library:
 * duplicates a small amount of line-reading/block-rewrite logic that
 * also lives in src/lib/startup_diff.c (used there for the REVERSE
 * operation, at uninstall time), rather than exposing this one-shot,
 * CLI-only operation as another LVO call. The library's
 * NI_RecordStartupDiff only records the edit (writes the
 * startup/<pkg>.startupdiff sidecar + manifest ENTRY, for later revert
 * by NI_UninstallPackage) -- it does not touch S:User-Startup itself.
 *
 * Per the real, public Installer.guide's "s_startup" node: "(startup...)
 * This command edits the S:User-Startup file, which is executed by the
 * user's Startup-Sequence (Installer will modify the user's
 * Startup-Sequence if needed, although in a friendly way)." Previously
 * this hardcoded S:Startup-Sequence itself as the edit target -- flagged
 * live as wrong (real installers never touch Startup-Sequence directly;
 * User-Startup exists specifically so they don't have to). Fixed to
 * target User-Startup, plus EnsureUserStartupIsSourced() below for the
 * "modify Startup-Sequence if needed" half: on any standard AmigaOS
 * 2.0+ install this is already a no-op (a stock Startup-Sequence already
 * sources User-Startup near the end), so this only matters for a
 * stripped-down/nonstandard boot setup.
 */
#include <exec/types.h>
#include <dos/dos.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include <intuition/intuition.h>
#include <proto/intuition.h>

#include "eval.h"
#include "../lib/niapi.h"
#include "ui.h"

#define STARTUP_TARGET "S:User-Startup"
#define BOOT_STARTUP_SEQUENCE "S:Startup-Sequence"
#define SU_LINE_MAX 256
#define SU_MARKER_LINE_MAX 80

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

static BOOL StrEq(STRPTR a, STRPTR b)
{
	while (*a && *a == *b) { a++; b++; }
	return *a == *b;
}

static BOOL ReadLine(BPTR fh, char *buf, ULONG bufSize)
{
	STRPTR r = FGets(fh, buf, bufSize);
	ULONG len;

	if (!r)
		return FALSE;
	len = 0;
	while (buf[len])
		len++;
	while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r'))
		buf[--len] = '\0';
	return TRUE;
}

static VOID BuildBeginLine(char *out, ULONG outSize, STRPTR marker)
{
	ULONG i = 0;
	STRPTR p;
	for (p = (STRPTR)";BEGIN "; *p && i < outSize - 1;) out[i++] = *p++;
	for (p = marker; *p && i < outSize - 1;) out[i++] = *p++;
	out[i] = '\0';
}

static VOID BuildEndLine(char *out, ULONG outSize, STRPTR marker)
{
	ULONG i = 0;
	STRPTR p;
	for (p = (STRPTR)";END "; *p && i < outSize - 1;) out[i++] = *p++;
	for (p = marker; *p && i < outSize - 1;) out[i++] = *p++;
	out[i] = '\0';
}

static BOOL ContainsCI(STRPTR s, STRPTR needle)
{
	for (; *s; s++) {
		STRPTR a = s, b = needle;
		while (*a && *b) {
			char ca = (*a >= 'a' && *a <= 'z') ? (char)(*a - 32) : *a;
			char cb = (*b >= 'a' && *b <= 'z') ? (char)(*b - 32) : *b;
			if (ca != cb)
				break;
			a++; b++;
		}
		if (!*b)
			return TRUE;
	}
	return FALSE;
}

/* Real Installer.guide's s_startup node: "(Installer will modify the
 * user's Startup-Sequence if needed, although in a friendly way)" --
 * the other half of targeting User-Startup instead of Startup-Sequence
 * directly (see this file's top comment): make sure Startup-Sequence
 * actually calls User-Startup at all, since that's the only way the
 * (startup) block we just wrote will ever run. A no-op on any standard
 * AmigaOS 2.0+ boot disk (already ships this near the end of a stock
 * Startup-Sequence) -- only appends anything on a nonstandard/stripped
 * boot setup that never had the hook to begin with. */
static VOID EnsureUserStartupIsSourced(VOID)
{
	BPTR fh;
	char line[SU_LINE_MAX];
	BOOL found = FALSE;

	fh = Open((STRPTR)BOOT_STARTUP_SEQUENCE, MODE_OLDFILE);
	if (fh) {
		while (ReadLine(fh, line, sizeof(line))) {
			if (ContainsCI((STRPTR)line, (STRPTR)"user-startup")) {
				found = TRUE;
				break;
			}
		}
		Close(fh);
	}
	if (found)
		return;

	fh = Open((STRPTR)BOOT_STARTUP_SEQUENCE, MODE_READWRITE);
	if (!fh)
		return;
	Seek(fh, 0, OFFSET_END);
	FPuts(fh, (STRPTR)"IF EXISTS S:User-Startup\n");
	FPuts(fh, (STRPTR)"  EXECUTE S:User-Startup\n");
	FPuts(fh, (STRPTR)"ENDIF\n");
	Close(fh);
}

static BOOL PutBlock(BPTR fh, STRPTR beginLine, STRPTR lines, STRPTR endLine)
{
	return !FPuts(fh, beginLine) && !FPuts(fh, (STRPTR)"\n") && !FPuts(fh, lines) &&
	       !FPuts(fh, endLine) && !FPuts(fh, (STRPTR)"\n");
}

/* noinline: at -O2 this got inlined into PrimStartup and the register
 * allocator reused PrimStartup's own `marker` register (a2) for this
 * function's `inBlock` BOOL partway through the loop below, corrupting
 * `marker` for the NI_RecordStartupDiff() call and `return marker`
 * after this function returns (confirmed via disassembly -- a2 held
 * inBlock's 0/1 value, not the marker pointer, by the time it was
 * pushed as NI_RecordStartupDiff's 2nd argument). Keeping this a real
 * call boundary avoids that register-lifetime collision. */
static BOOL __attribute__((noinline)) ApplyStartupBlock(STRPTR marker, STRPTR commandText)
{
	BPTR inFh, outFh;
	char line[SU_LINE_MAX];
	char beginLine[SU_MARKER_LINE_MAX], endLine[SU_MARKER_LINE_MAX];
	BOOL inBlock = FALSE, foundBlock = FALSE, lineStart = TRUE, ok = TRUE;

	BuildBeginLine(beginLine, sizeof(beginLine), marker);
	BuildEndLine(endLine, sizeof(endLine), marker);

	inFh = Open((STRPTR)STARTUP_TARGET, MODE_OLDFILE);
	outFh = Open((STRPTR)(STARTUP_TARGET ".new"), MODE_NEWFILE);
	if (!outFh) {
		if (inFh) Close(inFh);
		return FALSE;
	}

	if (inFh) {
		/* what is not ours is copied as it is, also lines that are longer
		 * than the buffer */
		while (FGets(inFh, line, sizeof(line) - 1)) {
			BOOL starts = lineStart, begin, end;
			ULONG n = 0;
			while (line[n]) n++;
			lineStart = n && line[n - 1] == '\n';
			if (lineStart) line[n - 1] = '\0';
			begin = starts && lineStart && StrEq(line, beginLine);
			end = starts && StrEq(line, endLine);
			if (lineStart) line[n - 1] = '\n';

			if (!inBlock && begin) {
				inBlock = TRUE;
				foundBlock = TRUE;
				ok = PutBlock(outFh, beginLine, commandText, endLine) && ok;
				continue;
			}
			if (inBlock) {
				if (end) inBlock = FALSE;
				continue; /* skip all old lines within the block, markers included */
			}
			if (FPuts(outFh, line)) ok = FALSE;
		}
		Close(inFh);
	}

	if (!foundBlock) {
		if (!lineStart && FPuts(outFh, (STRPTR)"\n")) ok = FALSE;
		ok = PutBlock(outFh, beginLine, commandText, endLine) && ok;
	}

	/* a full disk must not cost the user their startup file */
	if (!Close(outFh)) ok = FALSE;
	if (!ok) {
		DeleteFile((STRPTR)(STARTUP_TARGET ".new"));
		return FALSE;
	}

	/* AmigaDOS's Rename() fails outright if the destination already
	 * exists (see index_io.c's II_Rebuild() for how that was found) --
	 * DeleteFile() failing just means there was no prior startup-
	 * sequence, fine (a from-scratch install with none yet). */
	DeleteFile((STRPTR)STARTUP_TARGET);
	return Rename((STRPTR)(STARTUP_TARGET ".new"), (STRPTR)STARTUP_TARGET) != 0;
}

/* Per the real, public Installer.guide's "s_startup" node: "the `prompt'
 * and `help' parameters for the `startup' statement are only used by
 * the confirmation display to edit `User-Startup'." Found live: a real
 * AmiSSL script's own `(startup @app-name (prompt #str-add-assign)
 * (help @startup-help) (command #startup-command))` was silently
 * applying the User-Startup edit with NO confirmation at all -- this
 * interpreter never read `prompt'/`help' here, previously applying the
 * change unconditionally. The guide says it is shown to
 * Average and Expert users, but Installer 43.3 shows it to Experts only,
 * with or without `(confirm ...)'. Reuses the
 * Proceed/Skip This Part/Abort shape real Installer itself uses for
 * this exact confirmation. */
static LONG ShowStartupConfirm(STRPTR prompt)
{
	struct Library *IntuitionBase = OpenLibrary((STRPTR)"intuition.library", 37);
	struct EasyStruct es;
	char wrapped[1024];
	LONG gadget;

	if (!IntuitionBase)
		return 1; /* fail-open to Proceed (gadget 1, see below) -- a missing intuition.library shouldn't block a real install */

	WordWrap(prompt, wrapped, sizeof(wrapped));

	es.es_StructSize = sizeof(struct EasyStruct);
	es.es_Flags = 0;
	es.es_Title = (STRPTR)"NewInstall";
	es.es_TextFormat = (STRPTR)wrapped;
	es.es_GadgetFormat = (STRPTR)"Proceed|Skip This Part|Abort";

	/* EasyRequestArgs numbers the LAST gadget 0 and every other gadget
	 * left-to-right starting at 1 (confirmed empirically live -- see
	 * askbool's own comment in prim_ask.c) -- so with "Proceed|Skip
	 * This Part|Abort", 0 == Abort, 1 == Proceed, 2 == Skip This Part. */
	gadget = EasyRequestArgs(NULL, &es, NULL, NULL);
	CloseLibrary(IntuitionBase);
	return gadget;
}

/* Per the real, public Installer.guide's "s_startup" node: "The
 * `command' parameter is used to declare AmigaDOS command lines which
 * will be executed" -- `command' is a REPEATABLE parameter, one
 * occurrence per line, not a single one-shot keyword. Previously this
 * used FindKeywordArg, which only ever returns the FIRST match and only
 * evaluates ITS first argument -- confirmed broken live via a real MUI
 * install script that builds its entire multi-line startup block (16
 * lines: `if exists ...` / `assign MUI: ...` / nested `if exists
 * MUI:Libs` / etc) out of a dozen separate `(command "piece1" "piece2"
 * ...)` entries, each itself concatenating 2-3 string pieces (path
 * interpolation, e.g. `(command "   assign MUI: \"" destination
 * "\"\n")`). The old code would have silently used only the very first
 * entry's first piece ("if exists \"", with the actual destination path
 * never even substituted in) as the WHOLE startup block. Fixed to walk
 * every `(command ...)` occurrence in call order, concatenating each
 * occurrence's own arguments into one line (matching AmiSSL/
 * ClassAct2Demo's existing single-`(command #var)`-with-one-arg usage
 * too, which still works identically as the degenerate case). */
STRPTR PrimStartup(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR marker;
	char cmdBuf[2048]; /* MUI's own startup block alone is ~400+ bytes -- the previous 256 wasn't enough even for a single-command script's cat-built text (see PrimCat's own matching fix) */
	ULONG pos = 0;
	UWORD i;
	BOOL foundAny = FALSE;

	if (call->nchild < 2 || call->u.children[1]->type == SX_LIST) {
		ctx->lastFailed = TRUE;
		return (STRPTR)"";
	}
	marker = Eval(ctx, call->u.children[1]);

	for (i = 1; i < call->nchild; i++) {
		struct SExpr *child = call->u.children[i];
		ULONG lineStart = pos;
		UWORD j;

		if (child->type != SX_LIST || child->nchild < 1 ||
		    child->u.children[0]->type != SX_SYMBOL ||
		    !StrEqCI(child->u.children[0]->u.text, (STRPTR)"command"))
			continue;

		for (j = 1; j < child->nchild; j++) {
			STRPTR s = Eval(ctx, child->u.children[j]);
			while (*s && pos < sizeof(cmdBuf) - 2)
				cmdBuf[pos++] = *s++;
		}
		/* Ensure a trailing newline after each command line so the
		 * next one (or the ;END marker) doesn't get glued onto it. */
		if (pos > lineStart && cmdBuf[pos - 1] != '\n')
			cmdBuf[pos++] = '\n';
		foundAny = TRUE;
	}
	cmdBuf[pos] = '\0';

	if (!foundAny) {
		ctx->lastFailed = TRUE;
		return (STRPTR)"";
	}

	{
		STRPTR prompt = FindKeywordArg(ctx, call, (STRPTR)"prompt");
		if (prompt && EnvGet(ctx->env, (STRPTR)"@user-level")[0] == '2') {
			/* UI_ABORT/OK/SKIP are 0/1/2, like the requester's gadgets */
			LONG gadget = UI_IsOpen()
				? UI_Confirm(prompt, FindKeywordArg(ctx, call, (STRPTR)"help"), (STRPTR)"Proceed")
				: ShowStartupConfirm(prompt);
			if (gadget == 0) {
				/* Abort: same rollback-prompt path as an explicit
				 * (abort) or a dialog's own Abort gadget -- see
				 * runscript.c's abort branch. */
				ctx->done = TRUE;
				ctx->success = FALSE;
				return marker;
			}
			if (gadget == 2) {
				/* Skip This Part: leave User-Startup untouched, let
				 * the rest of the script keep running. */
				ctx->lastFailed = FALSE;
				return marker;
			}
		}
	}

	if (Pretending(ctx, call)) {
		ctx->lastFailed = FALSE;
		return marker;
	}

	EnsureUserStartupIsSourced();

	if (!ApplyStartupBlock(marker, (STRPTR)cmdBuf)) {
		ctx->lastFailed = TRUE;
		return (STRPTR)"";
	}
	ctx->lastFailed = FALSE;

	NI_RecordStartupDiff(ctx->session, marker, (STRPTR)cmdBuf);
	return marker;
}
