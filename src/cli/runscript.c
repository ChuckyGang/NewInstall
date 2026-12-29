#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <intuition/intuition.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>

#include "runscript.h"
#include "arena.h"
#include "parser.h"
#include "eval.h"
#include "env.h"
#include "ui.h"
#include "../lib/niapi.h"
#include "nilog.h"
#include "answerfile.h"
#include "../version.h"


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

static BOOL EndsWithCI(STRPTR s, STRPTR suffix)
{
	ULONG slen = 0, suflen = 0;
	STRPTR p;
	for (p = s; *p; p++) slen++;
	for (p = suffix; *p; p++) suflen++;
	if (suflen > slen)
		return FALSE;
	{
		STRPTR a = s + (slen - suflen), b = suffix;
		while (*a) {
			char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
			char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
			if (ca != cb)
				return FALSE;
			a++; b++;
		}
		return TRUE;
	}
}

/* Package name is derived from the script's own CONTAINING DIRECTORY,
 * not its filename (a real PACKAGE-declaring primitive/convention is a
 * later-phase concern). Real Aminet archives overwhelmingly ship a
 * generic script filename -- often literally just "Install", no
 * distinguishing name at all (found via DiskSalv4's own script) -- so
 * using the bare filename meant two different real archives that both
 * happen to ship an "Install" script (extremely common) collided under
 * the identical tracked package name "Install", making LIST/UNINSTALL
 * ambiguous between them. The archive's own containing directory
 * ("DiskSalv4", "RTGMaster") is always the actual descriptive,
 * human-meaningful name instead. Falls back to the old script-filename
 * behavior (stripping a trailing ".install") only if the script has no
 * real containing directory to speak of -- sitting directly at a bare
 * volume root (e.g. "SYS:Install"), where the "directory" would
 * otherwise just be the volume name itself ("SYS"), equally
 * meaningless. */
/* "Install", "Installer", "Installation", "Setup", "Scripts": directory names
 * real archives use for the folder that merely HOLDS the install script. */
static BOOL IsGenericDirName(STRPTR s, ULONG len)
{
	static const char *generic[] = { "install", "installer", "installation", "setup", "scripts", "s", NULL };
	ULONG g, i;
	for (g = 0; generic[g]; g++) {
		const char *w = generic[g];
		for (i = 0; i < len && w[i]; i++) {
			char a = s[i], b = w[i];
			if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
			if (a != b) break;
		}
		if (i == len && !w[i]) return TRUE;
	}
	return FALSE;
}

static VOID DerivePkgName(STRPTR scriptPath, char *out, ULONG outSize)
{
	STRPTR fileStart = scriptPath;
	STRPTR dirStart = NULL;
	char dirSepBefore = 0;
	STRPTR base;
	STRPTR p;
	ULONG len, i;

	for (p = scriptPath; *p; p++) {
		if (*p == '/' || *p == ':') {
			dirStart = fileStart;
			dirSepBefore = *p;
			fileStart = p + 1;
		}
	}

	if (dirStart && dirSepBefore == '/') {
		STRPTR dirEnd = fileStart - 1; /* the '/' right before fileStart */
		base = dirStart;
		len = (ULONG)(dirEnd - dirStart);

		/* A containing directory that is itself just "Install" (or
		 * similar) says nothing about the package - NewIcons ships
		 * ".../NewIconsV4/Install/Install_NewIcons", ToolManager
		 * ".../ToolManager/Install/Install_ToolManager".  Step up one
		 * level in that case, as long as the parent is a real directory
		 * and not the volume itself. */
		if (IsGenericDirName(base, len)) {
			STRPTR q, parentStart = NULL;
			char sepBefore = 0;
			for (q = scriptPath; q < dirStart - 1; q++) {
				if (*q == '/' || *q == ':') {
					parentStart = q + 1;
					sepBefore = *q;
				}
			}
			if (parentStart && parentStart < dirStart - 1 &&
			    (sepBefore == '/' || sepBefore == ':')) {
				/* parentStart .. dirStart-2 is the parent component; it
				 * is a directory (not the volume) when a separator
				 * precedes it OR it follows the volume's ':' */
				base = parentStart;
				len = (ULONG)((dirStart - 1) - parentStart);
			}
		}
	} else {
		base = fileStart;
		len = 0;
		for (p = base; *p; p++) len++;
		if (EndsWithCI(base, (STRPTR)".install"))
			len -= 8;
	}

	if (len >= outSize)
		len = outSize - 1;
	for (i = 0; i < len; i++)
		out[i] = base[i];
	out[len] = '\0';
}

struct RunOptions runOptions;

LONG ParseUserLevel(STRPTR s)
{
	if (s && StrEqCI(s, (STRPTR)"EXPERT")) return 2;
	if (s && (StrEqCI(s, (STRPTR)"AVERAGE") || StrEqCI(s, (STRPTR)"INTERMEDIATE"))) return 1;
	return 0;
}

/* Does the script have a (welcome ...) anywhere? */
static BOOL HasWelcome(struct SExpr *e)
{
	UWORD i;
	if (!e || e->type != SX_LIST || !e->nchild)
		return FALSE;
	if (e->u.children[0]->type == SX_SYMBOL && StrEqCI(e->u.children[0]->u.text, (STRPTR)"welcome"))
		return TRUE;
	for (i = 0; i < e->nchild; i++)
		if (HasWelcome(e->u.children[i]))
			return TRUE;
	return FALSE;
}

/* The two startup screens: always offered, whatever level the icon asks for.
 * Someone who picks Novice is not asked about pretending and logging. */
BOOL StartupScreens(struct EvalCtx *ctx, STRPTR welcome)
{
	LONG level = ctx->defLevel, pretend = 0, r;
	LONG logTo = runOptions.noLog ? UI_LOG_NONE : UI_LOG_FILE;

	if (!UI_IsOpen())
		return TRUE;
	r = UI_AskLevel(welcome, ctx->minLevel, &level);
	if (r == UI_OK && level > 0)
		r = UI_AskOptions(!runOptions.noPretend, !runOptions.noPrint, &pretend, &logTo);
	if (r == UI_ABORT) {
		NILogOnly("[startup screens] -> Abort\n");
		AbortByUser(ctx);
		return FALSE;
	}
	EnvSet(ctx->env, (STRPTR)"@user-level", FormatNumber(ctx->arena, level));
	EnvSet(ctx->env, (STRPTR)"@pretend", (STRPTR)(pretend ? "1" : "0"));
	ctx->pretend = pretend != 0;
	if (level == 0)
		;                       /* not asked: a log file, always */
	else if (logTo == UI_LOG_NONE)
		NILogNone();
	else if (logTo == UI_LOG_PRINTER)
		NILogPrinter();
	NILogOnly("[user level] -> %ld (0 novice, 1 average, 2 expert)%s\n", (ULONG)level,
		(ULONG)(STRPTR)(pretend ? ", pretending" : ""));
	return TRUE;
}

/* A problem before the script could even start. */
static VOID CannotRun(STRPTR what, STRPTR name)
{
	char text[NI_MAX_PATH + 60];
	ULONG n = 0;
	STRPTR p;
	NILogPrintf("%s: %s\n", (ULONG)what, (ULONG)name);
	for (p = what; *p && n < 50; ) text[n++] = *p++;
	text[n++] = '\n';
	for (p = name; *p && n < sizeof(text) - 1; ) text[n++] = *p++;
	text[n] = '\0';
	UI_Notice((STRPTR)"Sorry... an Error Has Occurred!", (STRPTR)text);
}

/* The closing report. */
static VOID FinalReport(struct EvalCtx *ctx)
{
	char text[2 * NI_MAX_PATH + 200], real[NI_MAX_PATH];
	STRPTR parts[8], p, dest = EnvGet(ctx->env, (STRPTR)"@default-dest");
	BPTR lock;
	UWORD i, k = 0;
	ULONG n = 0;

	if (dest && dest[0] && VolumeExists(dest) && (lock = Lock(dest, ACCESS_READ))) {
		if (NameFromLock(lock, (STRPTR)real, sizeof(real)))
			dest = (STRPTR)real;
		UnLock(lock);
	}
	if (ctx->pretend)
		parts[k++] = (STRPTR)"This was only pretending: nothing has been installed.";
	else {
		parts[k++] = (STRPTR)"Installation complete!\n";
		if (dest && dest[0]) {
			parts[k++] = EnvGet(ctx->env, (STRPTR)"@app-name");
			parts[k++] = (STRPTR)" can be found in your \"";
			parts[k++] = dest;
			parts[k++] = (STRPTR)"\" drawer (or partition).";
		}
	}
	p = NILogPath();
	if (p && !StrEqCI(p, (STRPTR)"PRT:")) {
		parts[k++] = (STRPTR)"\n(The installation log file is named \"";
		parts[k++] = p;
		parts[k++] = (STRPTR)"\".)";
	}
	for (i = 0; i < k; i++)
		for (p = parts[i]; *p && n < sizeof(text) - 1; ) text[n++] = *p++;
	text[n] = '\0';
	UI_Final((STRPTR)text);
}

VOID RunScript(STRPTR scriptPath, STRPTR appName, STRPTR language, STRPTR userLevel)
{
	BPTR lock;
	BPTR dirLock = 0, oldDir = 0;
	BOOL dirChanged = FALSE;
	struct FileInfoBlock *fib;
	BPTR fh;
	UBYTE *buf;
	LONG size;
	char pkgName[NI_MAX_NAME], fullPath[NI_MAX_PATH];
	struct Arena arena;
	struct Parser parser;
	struct SExpr **program;
	UWORD count, i;
	struct NIEnv *env; /* arena-allocated, not a C-stack local -- see env.h's NI_ENV_MAX comment */
	struct EvalCtx ctx;

	if (!UI_Open(runOptions.fromIcon ? FilePart(scriptPath) : scriptPath))
		NILogConsole(TRUE);     /* then the console has to do */

	lock = Lock(scriptPath, ACCESS_READ);
	if (!lock) {
		CannotRun((STRPTR)"Cannot find script", scriptPath);
		goto closeLib;
	}
	/* for the record: with the volume and all drawers, also when the script
	 * was given as "Install" in the current directory */
	if (!NameFromLock(lock, (STRPTR)fullPath, sizeof(fullPath))) fullPath[0] = '\0';

	/* Real Installer scripts commonly reference bundled files via paths
	 * relative to the archive's own directory -- e.g. RTGMaster's own
	 * `(copylib (source "libs/rtgmaster.library") (dest "libs:"))`.
	 * Found via testing a real script whose relative-path copylib
	 * silently failed (and read a bogus 0.0 "version currently
	 * installed" for the SOURCE file too) because the process's current
	 * directory was never pointed at the script's own directory.
	 * ParentDir()+CurrentDir() fixes this for both launch paths (CLI
	 * argument, main.c's WBStartup-derived path) since scriptPath is a
	 * full path either way. Restored at closeLib on every exit path. */
	fib = AllocMem(sizeof(struct FileInfoBlock), MEMF_CLEAR);
	if (!fib) {
		UnLock(lock);
		goto closeLib;
	}
	Examine(lock, fib);
	size = fib->fib_Size;
	FreeMem(fib, sizeof(struct FileInfoBlock));

	buf = AllocMem((ULONG)size + 1, MEMF_ANY);
	if (!buf) {
		UnLock(lock);
		goto closeLib;
	}

	/* Read the script BEFORE changing the current directory: a relative
	 * scriptPath with a directory part ("Install/Install" run from the
	 * archive's parent) would otherwise be looked up inside the script's
	 * own directory and fail to open.  The parent lock is taken first
	 * because the script lock is released right after Examine(). */
	dirLock = ParentDir(lock);
	UnLock(lock);
	fh = Open(scriptPath, MODE_OLDFILE);
	if (!fh) {
		if (dirLock) UnLock(dirLock);
		FreeMem(buf, (ULONG)size + 1);
		CannotRun((STRPTR)"Cannot open script", scriptPath);
		goto closeLib;
	}
	Read(fh, buf, size);
	buf[size] = '\0';
	Close(fh);

	if (dirLock) {
		oldDir = CurrentDir(dirLock);
		dirChanged = TRUE;
	}

	ArenaInit(&arena);
	ParserInit(&parser, (STRPTR)buf, &arena);
	program = ParseProgram(&parser, &count);

	FreeMem(buf, (ULONG)size + 1); /* fully tokenized into the arena by now, source no longer needed */

	if (parser.error) {
		NILogPrintf("Warning: script has a syntax error -- running what parsed before it.\n");
		UI_Notice((STRPTR)"Please note...",
			(STRPTR)"This script has a syntax error. Only the part before the error will be run.");
	}

	/* Prefer a launching icon's own APPNAME tooltype (real Installer.guide:
	 * "Name of the application being installed... This MUST be given")
	 * over the directory-derived heuristic below when available -- found
	 * live via a real ToolManager archive whose script sits at
	 * ".../ToolManager/Install/Install_ToolManager": the immediate
	 * containing directory is itself just "Install" (as generic/
	 * meaningless as the bare-script-filename case DerivePkgName was
	 * originally built to avoid for DiskSalv4), so LIST showed "Install"
	 * instead of "ToolManager". A CLI-argument launch has no icon at all
	 * (appName is NULL then), so falls through to the existing heuristic
	 * unchanged. */
	if (appName && appName[0]) {
		ULONG i;
		for (i = 0; appName[i] && i < sizeof(pkgName) - 1; i++)
			pkgName[i] = appName[i];
		pkgName[i] = '\0';
	} else {
		/* Derive from the directory's REAL on-disk name, not the path as
		 * typed: "installer amiga:install/delitracker_ii/..." otherwise
		 * registers the package as "delitracker_ii" while the icon launch
		 * of the same archive registers "DeliTracker_II". */
		char canon[NI_MAX_PATH];
		BOOL haveCanon = FALSE;
		if (dirLock && NameFromLock(dirLock, (STRPTR)canon, sizeof(canon))) {
			/* canonical directory + the script's own leaf name; a volume
			 * root comes back as "SYS:" (no '/' to add), and DerivePkgName
			 * then falls back to the file name as before */
			STRPTR leaf = FilePart(scriptPath);
			ULONG n = 0, k;
			while (canon[n]) n++;
			if (n > 0 && canon[n - 1] != ':' && n < sizeof(canon) - 1)
				canon[n++] = '/';
			for (k = 0; leaf[k] && n < sizeof(canon) - 1; k++)
				canon[n++] = leaf[k];
			canon[n] = '\0';
			haveCanon = TRUE;
		}
		DerivePkgName(haveCanon ? (STRPTR)canon : scriptPath, pkgName, sizeof(pkgName));
	}

	AF_Begin(scriptPath, (STRPTR)pkgName);
	if (AF_Path())
		NILogPrintf("Recording answers to: %s\n", (ULONG)AF_Path());
	if (NILogOpen(pkgName)) {
		NILogOnly("NewInstall %s transcript\nscript:  %s\npackage: %s\n\n",
			(ULONG)(STRPTR)NewInstall_BuildStamp, (ULONG)scriptPath, (ULONG)(STRPTR)pkgName);
	}

	env = ArenaAlloc(&arena, sizeof(struct NIEnv));
	if (!env) {
		NILogPrintf("Cannot allocate environment for %s\n", (ULONG)(STRPTR)pkgName);
		ArenaFree(&arena);
		goto closeLib;
	}
	EnvInit(env, &arena);
	ctx.env = env;
	ctx.arena = &arena;
	ctx.done = FALSE;
	ctx.success = FALSE;
	ctx.error = 0;
	ctx.failed = FALSE;
	ctx.onError = NULL;
	ctx.trapDepth = 0;
	ctx.nprocs = 0;
	ctx.lastAskDirResult = NULL;
	ctx.notedNoSubfolderDest = NULL;
	ctx.exitMessage = NULL;
	ctx.exitQuiet = FALSE;
	ctx.pretend = ctx.touched = FALSE;
	UI_SetEnv(env);

	/* @icon: per the real Installer.guide's "Pre-Defined Variables" node,
	 * "the full pathname of the icon used to start the Installer... on a
	 * Shell start [it] will contain the full path to the script" -- for
	 * both our launch paths (CLI argument, or main.c's WBStartup-derived
	 * path for a Workbench double-click) scriptPath already is exactly
	 * that. Real scripts depend on this early (e.g. RTGMaster's own
	 * `(expandpath @icon)`) -- found via testing a real script that
	 * otherwise ran to completion without doing anything, because @icon
	 * was silently read as its own literal text instead of a real path. */
	EnvSet(env, (STRPTR)"@icon", scriptPath);

	/* @app-name: per the real Installer.guide's "Standard Invocation"
	 * node, a launching Project icon's APPNAME tooltype ("This MUST be
	 * given" -- appears in the startup screen) -- see main.c's
	 * RunFromWorkbench. Plenty of real scripts set @app-name themselves
	 * instead (e.g. AmiSSL's own `(set @app-name "AmiSSL")`), which
	 * still works fine layered on top of this (a later `set` simply
	 * overwrites it) -- this only matters for scripts (like ToolManager's)
	 * that never set it themselves at all, relying entirely on the
	 * icon's tooltype the way real Installer does. No icon at all (a
	 * plain CLI-argument launch) leaves this "", same as before. */
	/* Default @app-name to the package name when no APPNAME tooltype/keyword
	   was given: an empty @app-name made (startup @app-name ...) write an
	   unnamed ";BEGIN "/";END " block that SD_RevertDiff then refused to
	   revert (empty marker), so AmiTCP's block survived every uninstall. */
	EnvSet(env, (STRPTR)"@app-name", (appName && appName[0]) ? appName : (STRPTR)pkgName);
	UI_SetApp((appName && appName[0]) ? appName : (STRPTR)pkgName);

	/* @language: per the real Installer.guide's "Standard Invocation"/
	 * "Pre-Defined Variables" nodes: a LANGUAGE tooltype "sets the
	 * variable @language", but "the current locale as set by the OS
	 * will automatically be used if no language has been specified...
	 * The default value for @language is the name of the current locale
	 * or 'english' if there isn't any available." Previously never set
	 * by this interpreter at all (every script had to do AmiSSL's own
	 * manual `(set @language (getenv "Language"))` dance to get a
	 * working value) -- found necessary via a real ToolManager icon
	 * whose LANGUAGE=english tooltype is the ONLY thing that tells its
	 * script `(if (<> @language "english") (execute @language (safe)))`
	 * not to try translating into a locale with no matching catalog. */
	if (language && language[0]) {
		EnvSet(env, (STRPTR)"@language", language);
	} else {
		char langBuf[64];
		langBuf[0] = '\0';
		/* an unset OR EMPTY Language variable both mean "english" - an
		 * empty @language matches no script's language block at all
		 * (DeliTracker II then aborted with its message variable unset) */
		if (GetVar((STRPTR)"Language", (STRPTR)langBuf, sizeof(langBuf), 0) < 0 || !langBuf[0])
			EnvSet(env, (STRPTR)"@language", (STRPTR)"english");
		else
			EnvSet(env, (STRPTR)"@language", (STRPTR)langBuf);
	}

	/* @user-level (0 novice, 1 average, 2 expert): the DEFUSER/MINUSER
	 * tooltype or argument until the startup screen has been answered.
	 * At novice level nothing is asked; scripts look at it as well. */
	ctx.defLevel = ParseUserLevel(userLevel);
	ctx.minLevel = runOptions.minLevel;
	if (ctx.defLevel < ctx.minLevel)
		ctx.defLevel = ctx.minLevel;
	EnvSet(env, (STRPTR)"@user-level",
		FormatNumber(&arena, UI_IsOpen() ? ctx.minLevel : ctx.defLevel));

	/* @installer-version: per the real Installer.guide's "Pre-Defined
	 * Variables" node, "An integer representing the current version of
	 * Installer. The value matches the one that getversion would return
	 * for Installer." Previously never set at all, reading back as ""
	 * -- ParseNum("") is 0, so ANY real script gating itself on a
	 * minimum Installer version (e.g. ToolManager's own
	 * `(if (>= @installer-version (+ 3 (* 43 65536))) ... (abort
	 * "Installer 43.3 or better required!"))`) would abort immediately,
	 * every time, regardless of what this interpreter actually
	 * supports. 45<<16 | 1 ("45.1") matches this SDK's own dostags.h
	 * header stamp ("Includes Release 45.1") as a real, citable modern
	 * Installer version comfortably clearing any real-world script's
	 * minimum-version gate. */
	EnvSet(env, (STRPTR)"@installer-version", FormatNumber(&arena, (45L << 16) | 1));

	/* @default-dest: per the real Installer.guide's "Pre-Defined
	 * Variables" node, "The Installer's suggested location for
	 * installing an application" -- a real, pre-populated value the
	 * script can read (typically to seed its own askdir's own `default`
	 * arg) and later overwrite once the user actually picks somewhere,
	 * NOT left unset. Previously never initialized at all, so a
	 * script's own `(default @default-dest)` (e.g. MUI's own askdir)
	 * read back as an unset variable -- and this interpreter's
	 * self-evaluating-bareword fallback for an unset symbol/varref (see
	 * eval.c's Eval()) made THAT literal text, "@default-dest", the
	 * askdir's own initial drawer path, not a sensible location.
	 * Measured: Work: if there is such a volume, or else the boot volume
	 * by its own name. */
	{
		static char boot[NI_MAX_NAME];
		struct Process *me = (struct Process *)FindTask(NULL);
		APTR window = me->pr_WindowPtr;
		BPTR lock;
		me->pr_WindowPtr = (APTR)-1L;
		lock = Lock((STRPTR)"Work:", ACCESS_READ);
		me->pr_WindowPtr = window;
		if (!lock) lock = Lock((STRPTR)"SYS:", ACCESS_READ);
		if (!lock || !NameFromLock(lock, (STRPTR)boot, sizeof(boot)))
			CopyMem("SYS:", boot, 5);
		if (lock) UnLock(lock);
		EnvSet(env, (STRPTR)"@default-dest", (STRPTR)boot);
	}

	/* Remaining pre-defined variables from the guide's "Pre-Defined
	 * Variables" node, previously never initialized at all -- an unset
	 * one reads back as its own literal text via the bareword fallback
	 * (a `(if @pretend ...)` check would see the TEXT "@pretend"), so
	 * every documented variable gets a real value even where the
	 * matching feature is inert in this interpreter:
	 * - @pretend: 1 once "Pretend to Install" was chosen.
	 * - @ioerr: last DOS error; kept up to date by run/execute/rexx
	 *   (see prim_escape.c) per the guide's V42 note.
	 * - @error-msg / @special-msg: trap/onerror error-text plumbing;
	 *   initialized empty (this interpreter's simplified trap model
	 *   doesn't currently populate @error-msg -- see prim_control.c's
	 *   top comment).
	 * - @execute-dir: honored by run/execute as the child's current
	 *   directory when set (see prim_escape.c).
	 * - @abort-button: replacement text for the Abort button.
	 * - @each-name/@each-type: foreach's loop variables, "" outside
	 *   any loop rather than self-evaluating literal text.
	 * - @askXXX-help/@copyXXX-help/...: the documented default help
	 *   texts scripts append to their own (help ...) strings -- e.g.
	 *   Miami, SASC and VBCC read these directly. */
	EnvSet(env, (STRPTR)"@pretend", (STRPTR)"0");
	EnvSet(env, (STRPTR)"@ioerr", (STRPTR)"0");
	EnvSet(env, (STRPTR)"@error-msg", (STRPTR)"");
	EnvSet(env, (STRPTR)"@special-msg", (STRPTR)"");
	EnvSet(env, (STRPTR)"@execute-dir", (STRPTR)"");
	EnvSet(env, (STRPTR)"@abort-button", (STRPTR)"");
	EnvSet(env, (STRPTR)"@each-name", (STRPTR)"");
	EnvSet(env, (STRPTR)"@each-type", (STRPTR)"");
	EnvSet(env, (STRPTR)"@askoptions-help", (STRPTR)"Select any combination of the choices, then proceed.");
	EnvSet(env, (STRPTR)"@askchoice-help", (STRPTR)"Select exactly one of the choices, then proceed.");
	EnvSet(env, (STRPTR)"@asknumber-help", (STRPTR)"Enter a number, then proceed.");
	EnvSet(env, (STRPTR)"@askstring-help", (STRPTR)"Enter a text answer, then proceed.");
	EnvSet(env, (STRPTR)"@askdisk-help", (STRPTR)"Insert the requested disk, then proceed.");
	EnvSet(env, (STRPTR)"@askfile-help", (STRPTR)"Select a file, then proceed.");
	EnvSet(env, (STRPTR)"@askdir-help", (STRPTR)"Select a drawer, then proceed.");
	EnvSet(env, (STRPTR)"@copylib-help", (STRPTR)"A library is copied only if it is newer than an existing one.");
	EnvSet(env, (STRPTR)"@copyfiles-help", (STRPTR)"The listed files will be copied to the destination drawer.");
	EnvSet(env, (STRPTR)"@makedir-help", (STRPTR)"A new drawer will be created.");
	EnvSet(env, (STRPTR)"@startup-help", (STRPTR)"Commands will be added to S:User-Startup so the software works after a reboot.");

	ctx.session = NI_BeginInstall((STRPTR)pkgName, (STRPTR)"",
		fullPath[0] ? (STRPTR)fullPath : scriptPath);
	if (!ctx.session) {
		NILogPrintf("Cannot begin install session for %s\n", (ULONG)(STRPTR)pkgName);
		ArenaFree(&arena);
		goto closeLib;
	}

	ctx.welcomePending = FALSE;
	for (i = 0; i < count && !ctx.welcomePending; i++)
		ctx.welcomePending = HasWelcome(program[i]);
	if (!ctx.welcomePending)
		StartupScreens(&ctx, NULL);

	if (!ctx.done)
		NILogPrintf("Installing %s...\n", (ULONG)(STRPTR)pkgName);
	for (i = 0; i < count && !ctx.done; i++)
		Eval(&ctx, program[i]);
	/* The clean-up statements of the script.  They cannot save it: whatever
	 * they do, the installation has failed. */
	if (ctx.failed && ctx.onError) {
		struct SExpr *h = ctx.onError;
		BOOL touched = ctx.touched;     /* a clean-up is nothing to take back */
		UWORD k;
		ctx.onError = NULL;
		ctx.done = FALSE;
		ctx.trapDepth = 0;
		for (k = 1; k < h->nchild && !ctx.done; k++)
			Eval(&ctx, h->u.children[k]);
		ctx.touched = touched;
		ctx.done = TRUE;
		ctx.success = FALSE;
	}

	/* Per the guide's "cs_exit" node: exit's own message strings "are
	 * displayed" regardless of (quiet) -- only the generic "done with
	 * installation" report below is what (quiet) skips. */
	if (ctx.exitMessage) {
		NILogPrintf("%s\n", (ULONG)ctx.exitMessage);
		Flush(Output());
		UI_Final(ctx.exitMessage);
	}

	if (ctx.success || !ctx.done) {
		/* Reaching EOF without an explicit complete/exit/abort still
		 * commits -- Phase 2 has no onerror/trap to make "ran off the
		 * end" a meaningful failure distinct from "ran off the end
		 * after complete", and either way what's on disk is real and
		 * should stay tracked. */
		if (ctx.pretend) {
			/* nothing was done, so there is nothing to keep on record */
			NI_RollbackAbortedInstall(ctx.session);
			NILogPrintf("%s: only pretended, nothing installed.\n", (ULONG)(STRPTR)pkgName);
			if (!ctx.exitQuiet)
				FinalReport(&ctx);
		} else if (NI_CommitInstall(ctx.session)) {
			if (!ctx.exitQuiet) {
				NILogPrintf("%s installed.\n", (ULONG)(STRPTR)pkgName);
				FinalReport(&ctx);
			}
		} else {
			NILogPrintf("Warning: %s ran, but the manifest failed to commit.\n", (ULONG)(STRPTR)pkgName);
			UI_Notice((STRPTR)"Please note...",
				(STRPTR)"The software was installed, but the record needed to uninstall it could not be saved.");
		}
	} else {
		/* Per the user's own explicit direction: an abort (whether from
		 * a script's own `(abort ...)` call or a dialog's Abort option,
		 * see prim_ask.c's askchoice) should offer to roll back
		 * everything tracked so far, not just abandon it in place --
		 * NI_AbortInstall alone left a real partial install (files,
		 * assigns, tooltype edits, startup-sequence blocks) sitting on
		 * disk with only a forensic .manifest.aborted record, no way to
		 * actually undo it short of a manual UNINSTALL-shaped cleanup.
		 * Same EasyRequestArgs Yes|No convention as askbool (rightmost
		 * gadget = 0 = "No"). */
		BOOL rollback = FALSE;
		struct Library *IntuitionBase = NULL;
		if (!ctx.touched)
			rollback = TRUE;        /* nothing to ask about yet */
		else if (UI_IsOpen())
			rollback = UI_YesNo((STRPTR)"The installation was aborted.",
				(STRPTR)"Do you want everything that was installed so far to be removed again?\n\n"
				"If you answer \"No\" it is kept, and NewInstall UNINSTALL can still remove it later.");
		else
			IntuitionBase = OpenLibrary((STRPTR)"intuition.library", 37);
		if (IntuitionBase) {
			struct EasyStruct es;
			char promptBuf[300];
			ULONG pos = 0;
			STRPTR p;
			for (p = (STRPTR)"Installation of "; *p && pos < sizeof(promptBuf) - 1; pos++) promptBuf[pos] = *p++;
			for (p = pkgName; *p && pos < sizeof(promptBuf) - 1; pos++) promptBuf[pos] = *p++;
			for (p = (STRPTR)" was aborted.\n\nRoll back everything installed so far?\n(\"No\" keeps it; NewInstall UNINSTALL can revert it later.)"; *p && pos < sizeof(promptBuf) - 1; pos++) promptBuf[pos] = *p++;
			promptBuf[pos] = '\0';

			es.es_StructSize = sizeof(struct EasyStruct);
			es.es_Flags = 0;
			es.es_Title = (STRPTR)"NewInstall";
			es.es_TextFormat = (STRPTR)promptBuf;
			es.es_GadgetFormat = (STRPTR)"Yes|No";
			rollback = EasyRequestArgs(NULL, &es, NULL, NULL) != 0;
			CloseLibrary(IntuitionBase);
		}
		if (ctx.touched)
			NILogOnly("[rollback requester] -> %s\n", (ULONG)(STRPTR)(rollback ? "Yes" : "No"));

		if (rollback) {
			NI_RollbackAbortedInstall(ctx.session);
			NILogPrintf(ctx.touched ? (STRPTR)"%s installation aborted -- rolled back.\n"
				: (STRPTR)"%s installation aborted.\n", (ULONG)(STRPTR)pkgName);
		} else {
			NI_AbortInstall(ctx.session);
			NILogPrintf("%s installation aborted -- kept what was installed so far (LIST flags it; UNINSTALL %s reverts it).\n",
				(ULONG)(STRPTR)pkgName, (ULONG)(STRPTR)pkgName);
		}
	}

	ArenaFree(&arena);

closeLib:
	UI_Close();
	AF_End();
	if (NILogPath())
		NILogPrintf("Log: %s\n", (ULONG)NILogPath());
	NILogClose();
	if (dirChanged)
		UnLock(CurrentDir(oldDir));
}
