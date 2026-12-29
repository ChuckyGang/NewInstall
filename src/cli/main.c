/* NewInstall -- CLI dispatch.
 *
 * Phase 1: LIST/INFO/UNINSTALL/VERIFY subcommands, all querying/mutating
 * the hand-written test manifests under test/manifests/ once copied to
 * SYS:Prefs/NewInstall/packages/ on the booted system. Script-running
 * (running an actual Installer-language .install file) arrives in
 * Phase 2+. Argument parsing here is a simple whitespace tokenizer, not
 * yet ReadArgs()-based (that polish is Phase 5, matching DiskPart's CLI
 * convention).
 */
#include <exec/types.h>
#include <exec/execbase.h>
#include <exec/tasks.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/dostags.h>
#include <workbench/startup.h>
#include <workbench/icon.h>
#include <utility/tagitem.h>
#include <intuition/intuition.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/icon.h>
#include <proto/intuition.h>

#include "../lib/niapi.h"
#include "../version.h"
#include "nilog.h"
#include "answerfile.h"
#include "runscript.h"

struct ExecBase *SysBase;
struct DosLibrary *DOSBase;

/* Set by _start() in support/gcc8_c_support.c before main() runs, when
 * launched from Workbench (NULL on CLI launch or Bartman debug launcher). */
struct WBStartup *WBStartupMsg;

extern void CmdList(void);
extern void CmdInfo(STRPTR pkgName);
extern void CmdUninstall(STRPTR pkgName, ULONG flags);
extern void CmdVerify(BOOL rebuildIndex);
extern BOOL CmdManage(VOID);

/* Printed at the very start of every run, so that it is always clear which
 * build is running. */
static void PrintBuildStamp(void)
{
	NILogPrintf("%s - built %s\n", (ULONG)(STRPTR)NEWINSTALL_VERTITLE, (ULONG)(STRPTR)NewInstall_BuildStamp);
	Flush(Output());
}

/* About and how to use it: for `?' and for anything we do not understand.
 * PrintBuildStamp() already printed the name and version. */
static void printUsage(void)
{
	NILogPrintf("A free replacement for the original Installer, that can uninstall too.\n");
	NILogPrintf("https://github.com/ChuckyGang/NewInstall\n\n");
	NILogPrintf("Usage:\n");
	NILogPrintf("  Installer                      window with the installed software\n");
	NILogPrintf("  Installer ?                    this text\n");
	NILogPrintf("  Installer [SCRIPT] <script or drawer> [APPNAME <name>] [LANGUAGE <language>]\n");
	NILogPrintf("            [MINUSER <level>] [DEFUSER <level>] [LOGFILE <file>]\n");
	NILogPrintf("            [NOPRETEND] [NOPRINT] [NOLOG]\n");
	NILogPrintf("  Installer LIST\n");
	NILogPrintf("  Installer INFO <package>\n");
	NILogPrintf("  Installer UNINSTALL <package> [FORCE] [PRETEND]\n");
	NILogPrintf("  Installer VERIFY [REBUILDINDEX]\n");
	NILogPrintf("  Installer CREATEANSWER <script or drawer> [<file>]\n");
	NILogPrintf("  Installer VERSION\n");
	NILogPrintf("Names with spaces go in quotes: \"MUI 5.0\"\n");
}

static void WrongArgument(STRPTR what)
{
	NILogPrintf("Wrong argument: %s\n\n", (ULONG)what);
	printUsage();
}

static BOOL IsArgSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

/* Whitespace-delimited word extraction: advances *cursor past the word
 * (and any trailing whitespace) and copies it (truncated to fit) into
 * buf. Returns FALSE (buf untouched) once *cursor is exhausted.
 *
 * Must treat '\r'/'\n' as whitespace too, not just space/tab: GetArgStr()
 * on a real CLI/Shell process includes the command line's trailing
 * linefeed verbatim. Running "Installer" with no further arguments at
 * all otherwise gave an args string of just "\n" -- skipping only
 * space/tab left that newline looking like a genuine one-character
 * "word", which fell through dispatch()'s unrecognized-keyword case
 * straight into RunScript("\n"), printing a confusing empty-looking
 * "Cannot find script: " instead of the intended usage banner (found
 * via real hardware/Amiberry testing, not caught by fs-uae runs since
 * those always passed an explicit script path). */
/* Quoted words (`"MUI 3.8"`) are supported specifically because a real
 * package name can legitimately contain a space -- APPNAME tooltips
 * commonly look like "MUI 3.8", "ToolManager 3.1" (see runscript.c's
 * own APPNAME-preferred pkgName logic) -- found needed live via a real
 * user trying to `UNINSTALL` exactly such a package and having no way
 * to name it as a single argument at all otherwise (the previous
 * whitespace-only tokenizer would split it into two words, "MUI" and
 * "3.8", neither matching the actual stored package name). A closing
 * quote is optional at end-of-string (matches most real Shell/CLI
 * quoting behavior); an unterminated quote just consumes to the end of
 * input rather than erroring. */
static BOOL NextWord(STRPTR *cursor, char *buf, ULONG bufSize)
{
	STRPTR p = *cursor;
	ULONG i = 0;

	while (IsArgSpace(*p))
		p++;
	if (!*p) {
		*cursor = p;
		return FALSE;
	}

	if (*p == '"') {
		p++;
		while (*p && *p != '"' && i < bufSize - 1)
			buf[i++] = *p++;
		buf[i] = '\0';
		if (*p == '"')
			p++;
	} else {
		while (*p && !IsArgSpace(*p) && i < bufSize - 1)
			buf[i++] = *p++;
		buf[i] = '\0';
	}

	while (IsArgSpace(*p))
		p++;
	*cursor = p;

	return TRUE;
}

static BOOL WordEqCI(STRPTR a, STRPTR b);

/* Keywords that take a value: KEYWORD=value is the same as KEYWORD value. */
static BOOL TakesValue(STRPTR word)
{
	static const char *keys[] = { "SCRIPT", "APPNAME", "LANGUAGE", "MINUSER", "DEFUSER",
		"USERLEVEL", "LOGFILE", 0 };
	const char **k;
	for (k = keys; *k; k++)
		if (WordEqCI(word, (STRPTR)*k)) return TRUE;
	return FALSE;
}

/* The next word, where a keyword may end at a '=' as well. */
static BOOL NextKey(STRPTR *cursor, char *buf, ULONG bufSize)
{
	STRPTR p = *cursor;
	char key[12];
	ULONG i = 0;

	while (IsArgSpace(*p)) p++;
	while (p[i] && p[i] != '=' && i < sizeof(key) - 1) { key[i] = p[i]; i++; }
	key[i] = '\0';
	if (p[i] == '=' && TakesValue((STRPTR)key)) {
		for (i = 0; key[i] && i < bufSize - 1; i++) buf[i] = key[i];
		buf[i] = '\0';
		*cursor = p + i + 1;
		return TRUE;
	}
	return NextWord(cursor, buf, bufSize);
}

static BOOL WordEqCI(STRPTR a, STRPTR b)
{
	while (*a && *b) {
		char ca = (*a >= 'a' && *a <= 'z') ? (char)(*a - 32) : *a;
		char cb = (*b >= 'a' && *b <= 'z') ? (char)(*b - 32) : *b;
		if (ca != cb)
			return FALSE;
		a++; b++;
	}
	return *a == *b;
}

/* Per the user's own explicit direction: if NewInstall stopped (crashed,
 * was killed, lost power) mid-script, the user should always get a
 * chance to roll it back, not have to remember `LIST`/`VERIFY` exist and
 * that a stray `.manifest.partial` even means anything. That kind of
 * stop can't show a dialog itself (the process is just dead), so the
 * next best thing -- the next NewInstall launch -- checks for it.
 * Scoped to a launch without arguments (Shell or icon), before the list of installed
 * software is shown. Only NI_INCOMPLETE_PARTIAL entries are offered here (a
 * genuinely still-open, crash-interrupted install) -- an already-
 * NI_INCOMPLETE_ABORTED entry means the user was already asked and
 * explicitly chose not to roll back (or predates this feature), so
 * re-nagging about it every bare launch would just be noise. */
static void CheckIncompleteInstalls(void)
{
	APTR incIter;
	struct NIIncompleteInfo inc;
	struct Library *IntuitionBase;

	IntuitionBase = OpenLibrary((STRPTR)"intuition.library", 37);

	incIter = NI_OpenIncompleteList();
	if (incIter) {
		while (NI_NextIncomplete(incIter, &inc)) {
			BOOL rollback = FALSE;

			if (inc.Status != NI_INCOMPLETE_PARTIAL || inc.Running)
				continue;

			if (IntuitionBase) {
				struct EasyStruct es;
				char promptBuf[300];
				ULONG pos = 0;
				STRPTR p;
				for (p = (STRPTR)"NewInstall found an incomplete install of '"; *p && pos < sizeof(promptBuf) - 1; pos++) promptBuf[pos] = *p++;
				for (p = inc.Name; *p && pos < sizeof(promptBuf) - 1; pos++) promptBuf[pos] = *p++;
				for (p = (STRPTR)"'\n(likely left over from a crash or interrupted run).\n\nRoll it back now?"; *p && pos < sizeof(promptBuf) - 1; pos++) promptBuf[pos] = *p++;
				promptBuf[pos] = '\0';

				es.es_StructSize = sizeof(struct EasyStruct);
				es.es_Flags = 0;
				es.es_Title = (STRPTR)"NewInstall";
				es.es_TextFormat = (STRPTR)promptBuf;
				es.es_GadgetFormat = (STRPTR)"Yes|No";
				rollback = EasyRequestArgs(NULL, &es, NULL, NULL) != 0;
			} else {
				NILogPrintf("Incomplete install found: %s (%lu item(s) recorded) -- intuition.library unavailable, skipping.\n",
					(ULONG)(STRPTR)inc.Name, (ULONG)inc.EntryCount);
			}

			if (rollback) {
				NI_RollbackIncompleteByName(inc.Name);
				NILogPrintf("%s: rolled back.\n", (ULONG)(STRPTR)inc.Name);
			}
		}
		NI_CloseIncompleteList(incIter);
	}

	if (IntuitionBase)
		CloseLibrary(IntuitionBase);
}


static BOOL NameHasDot(STRPTR n)
{
	while (*n) if (*n++ == '.') return TRUE;
	return FALSE;
}

static BOOL NameHasCI(STRPTR hay, STRPTR needle)
{
	STRPTR h;
	for (h = hay; *h; h++) {
		STRPTR a = h, b = needle;
		while (*a && *b) {
			char x = *a, y = *b;
			if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
			if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
			if (x != y) break;
			a++; b++;
		}
		if (!*b) return TRUE;
	}
	return FALSE;
}

/* Directory argument -> the archive's install script.  Real scripts have no
 * filename extension and carry no header, but their first real content is
 * always an Installer expression, so: keep extensionless, non-executable,
 * non-uninstaller files whose head LOOKS like an Installer script; discard
 * the rest and try the next.  See the conversation for the corpus survey. */
static BOOL LooksLikeInstallerScript(STRPTR path)
{
	static char buf[2048];
	BPTR fh;
	LONG n, i;
	BOOL sawOpen = FALSE, sawPrim = FALSE;
	static const char *prims[] = {
		"(welcome", "(copyfiles", "(copylib", "(makedir", "(makeassign",
		"(startup", "(complete", "(exit", "(procedure", "(askdir", "(askbool",
		"(askchoice", "(askoptions", "(askstring", "(asknumber", "(askfile",
		"(database", "(foreach", "(tackon", "(getassign", "(set ", "(if ", 0
	};

	fh = Open(path, MODE_OLDFILE);
	if (!fh) return FALSE;
	n = Read(fh, buf, (LONG)sizeof(buf) - 1);
	Close(fh);
	if (n <= 0) return FALSE;
	buf[n] = '\0';

	i = 0;
	while (i < n) {
		while (i < n && (buf[i] == ' ' || buf[i] == '\t' || buf[i] == '\n' || buf[i] == '\r')) i++;
		if (i < n && buf[i] == ';') { while (i < n && buf[i] != '\n') i++; continue; }
		break;
	}
	if (i < n && buf[i] == '(') sawOpen = TRUE;
	if (!sawOpen) return FALSE;

	{
		const char **pp;
		for (pp = prims; *pp && !sawPrim; pp++)
			if (NameHasCI((STRPTR)buf, (STRPTR)*pp)) sawPrim = TRUE;
	}
	return sawPrim;
}

static UWORD ScriptNameScore(STRPTR name)
{
	if (NameHasCI(name, (STRPTR)"install")) {
		char c = name[0];
		if (c >= 'a' && c <= 'z') c = (char)(c - 32);
		return (UWORD)(c == 'I' ? 3 : 2);
	}
	if (NameHasCI(name, (STRPTR)"setup")) return 1;
	return 0;
}

static BOOL FindInstallScriptInDir(STRPTR dirPath, char *out, ULONG outSize)
{
	BPTR lock;
	struct FileInfoBlock *fib;
	char best[NI_MAX_PATH];
	UWORD bestScore = 0;
	ULONG bestLen = 0;
	BOOL found = FALSE;

	lock = Lock(dirPath, ACCESS_READ);
	if (!lock) return FALSE;
	fib = AllocMem(sizeof(struct FileInfoBlock), MEMF_CLEAR);
	if (!fib) { UnLock(lock); return FALSE; }

	if (Examine(lock, fib) && fib->fib_DirEntryType > 0) {
		while (ExNext(lock, fib)) {
			STRPTR name = (STRPTR)fib->fib_FileName;
			char cand[NI_MAX_PATH];
			ULONG nameLen = 0;
			UWORD score;
			BPTR cfh;
			LONG first = 0;

			if (fib->fib_DirEntryType > 0)          continue;
			if (NameHasDot(name))                   continue;
			if (NameHasCI(name, (STRPTR)"uninstall") ||
			    NameHasCI(name, (STRPTR)"deinstall") ||
			    NameHasCI(name, (STRPTR)"remove"))  continue;

			{ ULONG k = 0; STRPTR p;
			  for (p = dirPath; *p && k < sizeof(cand) - 2; p++) cand[k++] = *p;
			  if (k && cand[k-1] != '/' && cand[k-1] != ':') cand[k++] = '/';
			  for (p = name; *p && k < sizeof(cand) - 1; p++) { cand[k++] = *p; nameLen++; }
			  cand[k] = '\0'; }

			cfh = Open((STRPTR)cand, MODE_OLDFILE);
			if (cfh) {
				if (Read(cfh, (APTR)&first, 4) == 4 && first == 0x000003F3L) { Close(cfh); continue; }
				Close(cfh);
			}
			if (!LooksLikeInstallerScript((STRPTR)cand)) continue;

			score = ScriptNameScore(name);
			if (!found || score > bestScore || (score == bestScore && nameLen < bestLen)) {
				ULONG k;
				for (k = 0; cand[k] && k < sizeof(best) - 1; k++) best[k] = cand[k];
				best[k] = '\0';
				bestScore = score; bestLen = nameLen; found = TRUE;
			}
		}
	}

	FreeMem(fib, sizeof(struct FileInfoBlock));
	UnLock(lock);

	if (found) {
		ULONG k;
		for (k = 0; best[k] && k < outSize - 1; k++) out[k] = best[k];
		out[k] = '\0';
	}
	return found;
}

static BOOL PathIsDir(STRPTR path)
{
	BPTR lock;
	struct FileInfoBlock *fib;
	BOOL isDir = FALSE;
	lock = Lock(path, ACCESS_READ);
	if (!lock) return FALSE;
	fib = AllocMem(sizeof(struct FileInfoBlock), MEMF_CLEAR);
	if (fib) {
		if (Examine(lock, fib) && fib->fib_DirEntryType > 0) isDir = TRUE;
		FreeMem(fib, sizeof(struct FileInfoBlock));
	}
	UnLock(lock);
	return isDir;
}

static void dispatch(STRPTR args)
{
	char word[NI_MAX_PATH]; /* NI_MAX_PATH, not NI_MAX_NAME: the fallback case is a script path */
	STRPTR cursor = args;

	PrintBuildStamp();

	if (!NextKey(&cursor, word, sizeof(word))) {
		BOOL shown;
		CheckIncompleteInstalls();
		NILogConsole(FALSE);            /* the window says it all */
		shown = CmdManage();
		NILogConsole(TRUE);
		if (!shown) printUsage();
		return;
	}

	if (WordEqCI(word, (STRPTR)"?")) {
		printUsage();
		return;
	}

	if (WordEqCI(word, (STRPTR)"VERSION")) {
		;       /* printed already */
	} else if (WordEqCI(word, (STRPTR)"LIST")) {
		CmdList();
	} else if (WordEqCI(word, (STRPTR)"INFO")) {
		char pkg[NI_MAX_NAME];
		if (NextWord(&cursor, pkg, sizeof(pkg)))
			CmdInfo(pkg);
		else
			printUsage();
	} else if (WordEqCI(word, (STRPTR)"UNINSTALL")) {
		char pkg[NI_MAX_NAME];
		if (NextWord(&cursor, pkg, sizeof(pkg))) {
			char opt[16];
			ULONG flags = 0;
			while (NextWord(&cursor, opt, sizeof(opt))) {
				if (WordEqCI(opt, (STRPTR)"FORCE"))
					flags |= NIUF_FORCE;
				else if (WordEqCI(opt, (STRPTR)"PRETEND"))
					flags |= NIUF_DRYRUN;
				else {
					/* UNINSTALL MUI 5.0 without the quotes, for example:
					 * better nothing than the wrong package */
					WrongArgument((STRPTR)opt);
					return;
				}
			}
			CmdUninstall(pkg, flags);
		} else {
			printUsage();
		}
	} else if (WordEqCI(word, (STRPTR)"CREATEANSWER") || WordEqCI(word, (STRPTR)"RECORD")) {
		char sp[NI_MAX_PATH], ap[NI_MAX_PATH];
		if (!NextWord(&cursor, sp, sizeof(sp))) { printUsage(); return; }
		if (NextWord(&cursor, ap, sizeof(ap))) AF_RequestCreate((STRPTR)ap);
		else                                   AF_RequestCreate((STRPTR)0);
		{ ULONG k; for (k = 0; sp[k] && k < sizeof(word) - 1; k++) word[k] = sp[k]; word[k] = '\0'; }
		if (PathIsDir(word)) {
			char found[NI_MAX_PATH];
			if (FindInstallScriptInDir(word, found, sizeof(found))) {
				ULONG k;
				NILogPrintf("Using install script: %s\n", (ULONG)(STRPTR)found);
				for (k = 0; found[k] && k < sizeof(word) - 1; k++) word[k] = found[k];
				word[k] = '\0';
			} else {
				NILogPrintf("No install script found in %s\n", (ULONG)(STRPTR)word);
				return;
			}
		}
		RunScript(word, NULL, NULL, NULL);
	} else if (WordEqCI(word, (STRPTR)"VERIFY")) {
		char opt[16];
		BOOL rebuild = NextWord(&cursor, opt, sizeof(opt)) && WordEqCI(opt, (STRPTR)"REBUILDINDEX");
		CmdVerify(rebuild);
	} else {
		/* Not a known subcommand keyword -- matches real Installer's
		 * convention of "first arg is a script path", drop-in for
		 * C:Installer. */
		/* Real Installer command line, so anything that shells out to
		 * C:Installer keeps working:
		 *   Installer [SCRIPT] <file> [APPNAME <name>] [LANGUAGE <lang>]
		 *             [DEFUSER <level>] [MINUSER <level>] [LOGFILE <f>] [NOLOG] [NOPRETEND]
		 * APPNAME matters: the MCC installers build their file names from
		 * @app-name, which only the icon's tooltype used to set. */
		{
			char appName[NI_MAX_NAME], language[32], userLevel[16], w[NI_MAX_PATH];
			appName[0] = language[0] = userLevel[0] = '\0';
			if (WordEqCI(word, (STRPTR)"SCRIPT") && !NextWord(&cursor, word, sizeof(word))) {
				printUsage();
				return;
			}
			{
				BPTR lock = Lock((STRPTR)word, ACCESS_READ);
				if (!lock) {
					NILogPrintf("Cannot find script: %s\n\n", (ULONG)(STRPTR)word);
					printUsage();
					return;
				}
				UnLock(lock);
			}
			if (PathIsDir(word)) {
				char found[NI_MAX_PATH];
				if (FindInstallScriptInDir(word, found, sizeof(found))) {
					ULONG k;
					NILogPrintf("Using install script: %s\n", (ULONG)(STRPTR)found);
					for (k = 0; found[k] && k < sizeof(word) - 1; k++) word[k] = found[k];
					word[k] = '\0';
				} else {
					NILogPrintf("No install script found in %s\n", (ULONG)(STRPTR)word);
					return;
				}
			}
			while (NextKey(&cursor, w, sizeof(w))) {
				if (WordEqCI(w, (STRPTR)"APPNAME"))
					NextWord(&cursor, appName, sizeof(appName));
				else if (WordEqCI(w, (STRPTR)"LANGUAGE"))
					NextWord(&cursor, language, sizeof(language));
				else if (WordEqCI(w, (STRPTR)"DEFUSER") || WordEqCI(w, (STRPTR)"USERLEVEL"))
					NextWord(&cursor, userLevel, sizeof(userLevel));
				else if (WordEqCI(w, (STRPTR)"MINUSER")) {
					char min[16];
					if (NextWord(&cursor, min, sizeof(min)))
						runOptions.minLevel = ParseUserLevel((STRPTR)min);
				}
				else if (WordEqCI(w, (STRPTR)"NOPRETEND")) runOptions.noPretend = TRUE;
				else if (WordEqCI(w, (STRPTR)"NOPRINT"))   runOptions.noPrint = TRUE;
				else if (WordEqCI(w, (STRPTR)"NOLOG"))     runOptions.noLog = TRUE;
				else if (WordEqCI(w, (STRPTR)"LOGFILE"))
					NextWord(&cursor, w, sizeof(w));        /* we always log, see nilog.h */
				else if (WordEqCI(w, (STRPTR)"CREATEANSWER") || WordEqCI(w, (STRPTR)"RECORD")) {
					char ap[NI_MAX_PATH];
					if (NextWord(&cursor, ap, sizeof(ap))) AF_RequestCreate((STRPTR)ap);
					else                                   AF_RequestCreate((STRPTR)0);
				}
				else {
					WrongArgument((STRPTR)w);
					return;
				}
			}
			RunScript(word, appName[0] ? appName : NULL, language[0] ? language : NULL,
				userLevel[0] ? userLevel : NULL);
		}
	}
}

/* AmigaDOS's default process stack is only 4000 bytes (NP_StackSize's
 * documented default) -- fine for Phase 1-3's primitives, but Phase 4's
 * tooltype/startup primitives carry large local buffers (icon.library
 * tooltype arrays, S:startup-sequence line buffers) on top of the
 * interpreter's own recursive Eval() depth, and blew through it: on a
 * real boot this surfaced as an intermittent crash/hang (error #8000000x
 * varying by build, or a silent lockup -- classic stack-smashing
 * symptoms, not a deterministic logic bug). Rather than depend on
 * whatever stack size happened to launch us (a CLI's default, or a
 * Workbench icon's STACK= tooltype, neither under this program's
 * control), do the real work in a freshly created process with an
 * explicit, generous stack -- the standard AmigaOS answer to "this
 * program needs more stack than it can assume it was given". */
#define NI_WORKER_STACKSIZE 65536

static STRPTR g_workerArgs;
static struct Task *g_parentTask;
static ULONG g_workerDoneSig;

/* Real Installer's most common real-world invocation isn't `Installer
 * <script>` from a Shell -- it's double-clicking a script's OWN icon
 * whose Default Tool is set to "C:Installer". For that launch shape,
 * Workbench passes the double-clicked icon via WBStartupMsg's argument
 * list, NOT as a normal CLI argument string (GetArgStr() is empty/
 * meaningless here) -- sm_ArgList[0] describes the tool itself
 * (C:Installer's own location), sm_ArgList[1] is the actual project
 * icon that was double-clicked alongside it (the script to run).
 *
 * A Workbench-launched process also has no console/Output() by default
 * (NILogPrintf() to it silently goes nowhere), so this opens one explicitly --
 * otherwise a real double-click "worked" internally but still looked
 * exactly like doing nothing, which is what was actually reported. */
static STRPTR Unquoted(STRPTR s, char *buf, ULONG size)
{
	ULONG i = 0;
	if (!s) return NULL;
	if (*s == '"') s++;
	while (*s && *s != '"' && i < size - 1) buf[i++] = *s++;
	buf[i] = '\0';
	return (STRPTR)buf;
}

/* PRETEND=FALSE, LOG=FALSE: the choice is not offered */
static BOOL ToolTypeFalse(struct Library *IconBase, struct DiskObject *o, STRPTR name)
{
	STRPTR v = FindToolType((STRPTR *)o->do_ToolTypes, name);
	return v && WordEqCI(v, (STRPTR)"FALSE");
}

static void RunFromWorkbench(struct WBStartup *wb)
{
	char path[NI_MAX_PATH];
	BPTR con, conIn = 0;
	struct MsgPort *savedConsole = NULL;
	BOOL haveScript = FALSE, manage = FALSE;
	struct Process *me = (struct Process *)FindTask(NULL);
	APTR savedWindowPtr = me->pr_WindowPtr;

	/* Workbench sets a freshly double-clicked process's pr_WindowPtr to
	 * -1 by convention, specifically to suppress unexpected AmigaDOS
	 * "please insert volume X" requesters during an unattended launch --
	 * but intuition.library's EasyRequestArgs() (askbool, prim_ask.c)
	 * honors that same flag and silently auto-answers/fails instead of
	 * ever showing its dialog. Found via a real script (DiskSalv4's
	 * Install) whose first real statement is `(if (askbool ...) ...)`:
	 * launched from a Shell it prompted fine, but double-clicked from
	 * Workbench the whole script ran to completion in an instant with
	 * no dialog ever appearing -- askbool silently returned FALSE, so
	 * every actual copy step got skipped. A real installer needs
	 * interactive dialogs to work when double-clicked too, so this
	 * clears the suppression before running the script (restored after,
	 * though this process exits right after anyway). */
	me->pr_WindowPtr = NULL;

	/* Everything is shown in the installation window (ui.c).  The console
	 * is for commands a script runs, and for NewInstall itself only when
	 * that window can't be opened: /AUTO keeps it closed until something is
	 * written, /WAIT leaves it readable afterwards until it is closed. */
	NILogConsole(FALSE);
	runOptions.fromIcon = TRUE;
	con = Open((STRPTR)"CON:20/20/600/150/NewInstall/AUTO/CLOSE/WAIT", MODE_NEWFILE);
	if (con) {
		SelectOutput(con);
		/* Input is a handle of its own on the same console: a command that
		 * gets one handle for both freezes the machine as soon as it returns
		 * a failure code (MuLib's TestCPU). */
		savedConsole = SetConsoleTask(((struct FileHandle *)BADDR(con))->fh_Type);
		conIn = Open((STRPTR)"*", MODE_OLDFILE);
		SelectInput(conIn);             /* none: commands get NIL: */
	}

	PrintBuildStamp();

	if (wb->sm_NumArgs >= 2 &&
	    NameFromLock(wb->sm_ArgList[1].wa_Lock, path, sizeof(path)) &&
	    AddPart((STRPTR)path, (STRPTR)wb->sm_ArgList[1].wa_Name, sizeof(path)))
		haveScript = TRUE;

	if (haveScript) {
		STRPTR appName = NULL, language = NULL, userLevel = NULL;
		struct Library *IconBase = OpenLibrary((STRPTR)"icon.library", 37);

		/* Real Installer's "Standard Invocation": normally the
		 * double-clicked Project icon has the SAME NAME as the script
		 * to run, so `path` above is already correct as-is. But a
		 * script can also be launched via a SEPARATE per-language
		 * icon (e.g. an "english" icon whose Default Tool is Installer)
		 * carrying a SCRIPT= tooltype naming the real script file --
		 * found live via a real ToolManager archive shipping exactly
		 * that (icon "english", tooltypes APPNAME=ToolManager 3.1 /
		 * LANGUAGE=english / SCRIPT=Install_ToolManager / ...). Without
		 * this, `path` (="english") gets handed to RunScript() as if
		 * IT were the script, which fails outright ("Cannot find
		 * script") since "english" is only ever the icon's own name,
		 * not a real file on disk in this archive. APPNAME/LANGUAGE/
		 * DEFUSER-or-MINUSER tooltypes are read the same way, to seed
		 * @app-name/@language/@user-level per the guide's "Standard
		 * Invocation" node -- see runscript.c. */
		if (IconBase) {
			struct DiskObject *diskObj = GetDiskObject((STRPTR)path);
			if (diskObj) {
				STRPTR script = FindToolType((STRPTR *)diskObj->do_ToolTypes, (STRPTR)"SCRIPT");
				STRPTR defUser = FindToolType((STRPTR *)diskObj->do_ToolTypes, (STRPTR)"DEFUSER");
				STRPTR minUser = FindToolType((STRPTR *)diskObj->do_ToolTypes, (STRPTR)"MINUSER");

				/* our own "Installed Software" icon */
				manage = FindToolType((STRPTR *)diskObj->do_ToolTypes, (STRPTR)"INSTALLED") != NULL;
				appName = FindToolType((STRPTR *)diskObj->do_ToolTypes, (STRPTR)"APPNAME");
				language = FindToolType((STRPTR *)diskObj->do_ToolTypes, (STRPTR)"LANGUAGE");
				userLevel = defUser;
				runOptions.minLevel = ParseUserLevel(minUser);
				runOptions.noPretend = ToolTypeFalse(IconBase, diskObj, (STRPTR)"PRETEND");
				runOptions.noPrint = FindToolType((STRPTR *)diskObj->do_ToolTypes, (STRPTR)"NOPRINT") != NULL;
				runOptions.noLog = ToolTypeFalse(IconBase, diskObj, (STRPTR)"LOG");

				if (script) {
					/* wa_Lock is ALREADY a lock on the directory
					 * containing the double-clicked icon (that's
					 * exactly what the haveScript check above resolves
					 * `path` against, with no ParentDir() involved) --
					 * calling ParentDir() on it here (previous version
					 * of this fix) walked one directory level too high,
					 * resolving SCRIPT= against the icon's PARENT
					 * directory instead of its own (confirmed live:
					 * produced ".../ToolManager/Install_ToolManager"
					 * instead of ".../ToolManager/Install/
					 * Install_ToolManager"). */
					char dir[NI_MAX_PATH];
					if (NameFromLock(wb->sm_ArgList[1].wa_Lock, dir, sizeof(dir)) &&
					    AddPart((STRPTR)dir, script, sizeof(dir))) {
						ULONG i;
						for (i = 0; dir[i] && i < sizeof(path) - 1; i++)
							path[i] = dir[i];
						path[i] = '\0';
					}
				}
				/* appName/language/userLevel above point into
				 * diskObj's own tooltype strings -- must copy them
				 * out before FreeDiskObject() invalidates that
				 * memory, since RunScript() below reads them after. */
				{
					static char appNameBuf[128], languageBuf[64], userLevelBuf[16];
					STRPTR p; ULONG i;
					/* some icons have APPNAME="Name" */
					appName = Unquoted(appName, appNameBuf, sizeof(appNameBuf));
					language = Unquoted(language, languageBuf, sizeof(languageBuf));
					if (userLevel) { for (p = userLevel, i = 0; *p && i < sizeof(userLevelBuf) - 1; i++) userLevelBuf[i] = *p++; userLevelBuf[i] = '\0'; userLevel = (STRPTR)userLevelBuf; }
				}
				FreeDiskObject(diskObj);
			}
			CloseLibrary(IconBase);
		}

		if (!manage)
			RunScript((STRPTR)path, appName, language, userLevel);
	} else
		manage = TRUE;

	if (manage) CheckIncompleteInstalls();
	if (manage && !CmdManage()) {
		NILogConsole(TRUE);
		PrintBuildStamp();
	}

	if (con) {
		SelectInput(0);
		SelectOutput(0);
		SetConsoleTask(savedConsole);
		if (conIn) Close(conIn);
		Close(con);
	}

	me->pr_WindowPtr = savedWindowPtr;
}

static void RunWork(STRPTR args)
{
	if (WBStartupMsg) {
		RunFromWorkbench(WBStartupMsg);
	} else {
		dispatch(args);
	}
}

/* The drawers in which commands are looked for.  A command that a script runs
 * inherits them from us, and rx for example is in SYS:Rexxc: without this only
 * C: would be searched.  A program started from Workbench has no such list, so
 * it gets a copy of Workbench's own. */
struct PathNode { BPTR next; BPTR lock; };

static BPTR CopyWorkbenchPath(void)
{
	BPTR first = 0, *end = &first, node;
	struct Process *wb;
	struct CommandLineInterface *cli;

	Forbid();
	wb = (struct Process *)FindTask((STRPTR)"Workbench");
	cli = wb && wb->pr_Task.tc_Node.ln_Type == NT_PROCESS ? BADDR(wb->pr_CLI) : NULL;
	node = cli ? cli->cli_CommandDir : 0;
	Permit();
	while (node) {
		struct PathNode *from = BADDR(node), *to = AllocVec(sizeof(struct PathNode), MEMF_PUBLIC | MEMF_CLEAR);
		if (!to) break;
		to->lock = DupLock(from->lock);
		if (to->lock) {
			*end = MKBADDR(to);
			end = &to->next;
		} else
			FreeVec(to);
		node = from->next;
	}
	return first;
}

static ULONG g_commandStack;    /* longwords */

static void WorkerEntry(void)
{
	struct CommandLineInterface *cli = BADDR(((struct Process *)FindTask(NULL))->pr_CLI);
	if (cli && (ULONG)cli->cli_DefaultStack < g_commandStack)
		cli->cli_DefaultStack = (LONG)g_commandStack;
	RunWork(g_workerArgs);
	Signal(g_parentTask, g_workerDoneSig);
}

int main(void)
{
	STRPTR args;
	LONG sigBit;
	struct Process *worker;

	SysBase = *(struct ExecBase **)4UL;

	DOSBase = (struct DosLibrary *)OpenLibrary((STRPTR)"dos.library", 37);
	if (!DOSBase)
		return RETURN_FAIL;

	/* Bartman's F5 debug launch boots a minimal disk that skips the real
	 * Startup-Sequence, so SetPatch never runs there otherwise -- see
	 * BartTemp's src/main.c for the same unconditional call. No-op if
	 * already applied by a real boot (make test-boot). */
	{
		struct TagItem setPatchTags[] = { { TAG_DONE, 0 } };
		SystemTagList("SetPatch QUIET", setPatchTags);
	}

	/* GetArgStr() reflects THIS (real CLI) process's own argument
	 * string -- must be captured here, not from inside the worker
	 * process, which has no CLI structure of its own (NP_Cli defaults
	 * FALSE) and so no argument string to read. */
	args = WBStartupMsg ? (STRPTR)"" : GetArgStr();

	/* The Shell queues the argument line in Input() for ReadArgs() to
	 * read.  We take GetArgStr() instead, so unless it is drained here the
	 * first console read of the run - an askstring prompt, or a command a
	 * script (run)s - gets the command line back as its input (AmiTCP's
	 * host-name prompt answered itself with the script path).  The worker
	 * shares this Input() handle.  WaitForChar() keeps this from blocking
	 * when nothing is queued (started by something other than a Shell). */
	if (!WBStartupMsg && Input() && IsInteractive(Input()) && WaitForChar(Input(), 20000)) {
		char eat[512];
		FGets(Input(), eat, sizeof(eat));
	}

	g_parentTask = FindTask(NULL);
	sigBit = AllocSignal(-1);
	g_workerDoneSig = (sigBit >= 0) ? (1UL << sigBit) : SIGBREAKF_CTRL_C;
	g_workerArgs = args;
	{
		struct CommandLineInterface *cli = BADDR(((struct Process *)g_parentTask)->pr_CLI);
		g_commandStack = cli ? (ULONG)cli->cli_DefaultStack : 0;
		if (g_commandStack < 2048) g_commandStack = 2048;
	}

	{
		ULONG wbPath = WBStartupMsg ? (ULONG)CopyWorkbenchPath() : 0;
		struct TagItem tags[] = {
			{ NP_Entry,       (ULONG)WorkerEntry },
			{ NP_StackSize,   NI_WORKER_STACKSIZE },
			{ NP_Name,        (ULONG)(STRPTR)"NewInstall" },
			{ NP_Input,       (ULONG)Input() },
			{ NP_Output,      (ULONG)Output() },
			{ NP_CloseInput,  FALSE },
			{ NP_CloseOutput, FALSE },
			{ NP_Cli,         TRUE },
			{ WBStartupMsg ? NP_Path : TAG_IGNORE, wbPath },
			{ TAG_DONE, 0 }
		};
		worker = CreateNewProcTagList(tags);
	}

	if (worker) {
		Wait(g_workerDoneSig);
	} else {
		/* Couldn't create the worker process (out of memory) -- fall
		 * back to running inline on our own stack rather than doing
		 * nothing; Phase 4 primitives may fail on a tight stack, but
		 * everything else still works. */
		RunWork(args);
	}

	if (sigBit >= 0)
		FreeSignal(sigBit);

	CloseLibrary((struct Library *)DOSBase);
	return RETURN_OK;
}
