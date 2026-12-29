/* Pure query/function forms -- cat/tackon/fileonly/pathonly/exists/
 * earlier/getsize/getdiskspace/getsum/getversion/getassign/getenv, plus
 * makeassign (the one mutating primitive in this file, since it shares
 * so much else with getassign). See eval.c's PrimTable.
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/execbase.h>
#include <exec/libraries.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <graphics/gfxbase.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "eval.h"
#include "hunkscan.h"
#include "../lib/niapi.h"

extern struct ExecBase *SysBase;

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

static LONG ParseNum(STRPTR s)
{
	BOOL neg = FALSE;
	LONG v = 0;
	if (*s == '-') { neg = TRUE; s++; }
	while (*s >= '0' && *s <= '9')
		v = v * 10 + (*s++ - '0');
	return neg ? -v : v;
}

/* 2048, not the previous 256: real scripts' help/welcome text is
 * routinely built via `cat`-ing many multi-sentence string literals
 * together (e.g. ToolManager's own #text_welcome, ~10 pieces, several
 * hundred characters total) -- 256 silently truncated mid-word,
 * confirmed live ("You have cho" cut off from "...choosen english as
 * your default language."). ArenaAlloc grows in >=4096-byte chunks
 * regardless (see arena.c), so this costs nothing extra in the common
 * case. */
STRPTR PrimCat(struct EvalCtx *ctx, struct SExpr *call)
{
	return JoinArgs(ctx, call, 1);
}

/* Per the real, public Installer.guide's "f_strlen" node: "(strlen
 * <string>) Returns the length of the given string." */
STRPTR PrimStrlen(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR s;
	LONG n = 0;

	if (call->nchild < 2)
		return (STRPTR)"0";
	s = Eval(ctx, call->u.children[1]);
	while (*s) { n++; s++; }
	return FormatNumber(ctx->arena, n);
}

/* Per the real, public Installer.guide's "f_substr" node: "(substr
 * <string> <start> [<count>]) Returns a substring of string, beginning
 * with the character at offset start (offset begins with 0 for the
 * first character) and including count characters. If count is
 * omitted, the rest of the string (to its end) is returned." Confirmed
 * against MUI's own real usage, both forms: `(substr co_name (-
 * (strlen co_name) 5))` (no count -- "last 5 chars") and `(substr
 * co_name 0 (- (strlen co_name) 5))` (explicit count -- "everything
 * except the last 5 chars"), used together to strip a trailing
 * ".info" for icon-vs-file existence checks. Out-of-range start/count
 * clamp rather than read out of bounds. */
STRPTR PrimSubstr(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR s;
	LONG start, count, len = 0;
	STRPTR p;
	char *out;
	LONG i;

	if (call->nchild < 3)
		return (STRPTR)"";
	s = Eval(ctx, call->u.children[1]);
	start = ParseNum(Eval(ctx, call->u.children[2]));

	for (p = s; *p; p++) len++;
	if (start < 0) start = 0;
	if (start > len) start = len;

	count = (call->nchild >= 4) ? ParseNum(Eval(ctx, call->u.children[3])) : (len - start);
	if (count < 0) count = 0;
	if (start + count > len) count = len - start;

	out = ArenaAlloc(ctx->arena, (ULONG)count + 1);
	if (!out)
		return (STRPTR)"";
	for (i = 0; i < count; i++)
		out[i] = s[start + i];
	out[count] = '\0';
	return (STRPTR)out;
}

/* Not in the public 43.3 Installer.guide's documented primitive set (a
 * later/third-party addition some real scripts assume anyway -- e.g.
 * RTGMaster's own `(expandpath @icon)`), but with an obvious real-world
 * meaning matching its name: resolve a path (which may use an assign or
 * relative component) to its canonical full pathname, the same thing
 * Lock()+NameFromLock() gives any AmigaDOS program. Best-effort: if the
 * path doesn't (yet) exist, Lock() fails and the input is returned
 * unchanged rather than erroring -- matching this codebase's existing
 * graceful-degradation style for lookups elsewhere. Previously entirely
 * unregistered, printing a real user-visible "Unknown primitive:
 * expandpath" line on every install that calls it. */
STRPTR PrimExpandpath(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR path;
	BPTR lock;
	char *buf;

	if (call->nchild < 2)
		return (STRPTR)"";
	path = Eval(ctx, call->u.children[1]);

	lock = Lock(path, ACCESS_READ);
	if (!lock)
		return path;

	buf = ArenaAlloc(ctx->arena, NI_MAX_PATH);
	if (!buf || !NameFromLock(lock, buf, NI_MAX_PATH)) {
		UnLock(lock);
		return path;
	}
	UnLock(lock);
	return (STRPTR)buf;
}

STRPTR PrimTackon(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR a, b, p;
	char *buf;
	ULONG cap = 2, pos = 0;

	if (call->nchild < 3)
		return (STRPTR)"";
	a = Eval(ctx, call->u.children[1]);
	b = Eval(ctx, call->u.children[2]);

	for (p = a; *p; p++) cap++;
	for (p = b; *p; p++) cap++;

	buf = ArenaAlloc(ctx->arena, cap);
	if (!buf)
		return (STRPTR)"";

	for (p = a; *p; p++) buf[pos++] = *p;
	if (pos > 0 && buf[pos - 1] != '/' && buf[pos - 1] != ':')
		buf[pos++] = '/';
	for (p = b; *p; p++) buf[pos++] = *p;
	buf[pos] = '\0';
	return buf;
}

STRPTR PrimFileonly(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR path;
	if (call->nchild < 2)
		return (STRPTR)"";
	path = Eval(ctx, call->u.children[1]);
	return FilePart(path); /* points into the same (arena-owned) string, no copy needed */
}

STRPTR PrimPathonly(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR path, lastSep = NULL, p;
	char *buf;
	ULONG len, i;

	if (call->nchild < 2)
		return (STRPTR)"";
	path = Eval(ctx, call->u.children[1]);

	for (p = path; *p; p++) {
		if (*p == '/' || *p == ':')
			lastSep = p;
	}
	if (!lastSep)
		return (STRPTR)"";

	len = (ULONG)(lastSep - path) + (*lastSep == ':' ? 1 : 0);   /* "SYS:" but "SYS:a" */
	buf = ArenaAlloc(ctx->arena, len + 1);
	if (!buf)
		return (STRPTR)"";
	for (i = 0; i < len; i++)
		buf[i] = path[i];
	buf[len] = '\0';
	return buf;
}

/* Real Installer.guide: "Returns 0 if <filename> does not exist, 1 if a
 * file, and 2 if a directory." NOT a boolean -- found via a real
 * script's own `(if (< (exists (tackon dir "sub")) 2) (makedir ...))`
 * idiom (RTGMaster uses this exact pattern 5 times: only create the
 * subdirectory if it isn't already one). Simple boolean use like
 * `(if (exists x) ...)` still worked by coincidence with the old
 * TRUE/FALSE strings, but the numeric idiom didn't -- ParseNum("TRUE")
 * and ParseNum("FALSE") both parse as 0, so `(< 0 2)` was always true
 * regardless of whether the directory already existed (harmless here
 * only because makedir is itself idempotent). */
/* (noreq): per the guide, suppresses AmigaDOS's "please insert volume
 * X" requester for a name that isn't currently mounted -- confirmed
 * needed live via AmiSSL's own `(exists "Work:" (noreq))` (checking for
 * an optional, often-absent Work: partition) popping exactly that
 * dialog. Same underlying mechanism as RunFromWorkbench's opposite fix
 * in main.c: AmigaDOS's insert-volume requester is gated by the calling
 * process's pr_WindowPtr, so setting it to -1 around the Lock() call
 * suppresses it (Lock() just fails cleanly instead), restored
 * immediately after regardless of the result. */
STRPTR PrimExists(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR path;
	BPTR lock;
	LONG result = 0;
	BOOL noreq = FindFlag(call, (STRPTR)"noreq");
	struct Process *me = NULL;
	APTR savedWindowPtr = NULL;

	if (call->nchild < 2)
		return (STRPTR)"0";
	path = Eval(ctx, call->u.children[1]);

	if (noreq) {
		me = (struct Process *)FindTask(NULL);
		savedWindowPtr = me->pr_WindowPtr;
		me->pr_WindowPtr = (APTR)-1L;
	}

	lock = Lock(path, ACCESS_READ);
	if (lock) {
		struct FileInfoBlock *fib = AllocMem(sizeof(struct FileInfoBlock), MEMF_CLEAR);
		if (fib) {
			if (Examine(lock, fib))
				result = (fib->fib_DirEntryType > 0) ? 2 : 1;
			FreeMem(fib, sizeof(struct FileInfoBlock));
		}
		UnLock(lock);
	}

	if (noreq)
		me->pr_WindowPtr = savedWindowPtr;

	return FormatNumber(ctx->arena, result);
}

static VOID ParseVersion(STRPTR s, LONG *major, LONG *minor)
{
	*major = 0;
	*minor = 0;
	while (*s >= '0' && *s <= '9')
		*major = *major * 10 + (*s++ - '0');
	if (*s == '.') {
		s++;
		while (*s >= '0' && *s <= '9')
			*minor = *minor * 10 + (*s++ - '0');
	}
}

STRPTR PrimEarlier(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR v1, v2;
	LONG maj1, min1, maj2, min2;

	if (call->nchild < 3)
		return (STRPTR)"0";
	v1 = Eval(ctx, call->u.children[1]);
	v2 = Eval(ctx, call->u.children[2]);

	ParseVersion(v1, &maj1, &min1);
	ParseVersion(v2, &maj2, &min2);

	return (maj1 < maj2 || (maj1 == maj2 && min1 < min2)) ? (STRPTR)"1" : (STRPTR)"0";
}

STRPTR PrimGetsize(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR path;
	BPTR lock;
	struct FileInfoBlock *fib;
	STRPTR result;

	if (call->nchild < 2)
		return (STRPTR)"0";
	path = Eval(ctx, call->u.children[1]);

	lock = Lock(path, ACCESS_READ);
	if (!lock)
		return (STRPTR)"-1";

	fib = AllocMem(sizeof(struct FileInfoBlock), MEMF_CLEAR);
	if (!fib) {
		UnLock(lock);
		return (STRPTR)"0";
	}
	Examine(lock, fib);
	UnLock(lock);

	result = FormatNumber(ctx->arena, fib->fib_Size);
	FreeMem(fib, sizeof(struct FileInfoBlock));
	return result;
}

STRPTR PrimGetdiskspace(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR path;
	BPTR lock;
	struct InfoData *id;
	STRPTR result;
	LONG freeBytes;
	struct Process *me = (struct Process *)FindTask(NULL);
	APTR saved = me->pr_WindowPtr;

	if (call->nchild < 2)
		return (STRPTR)"0";
	path = Eval(ctx, call->u.children[1]);

	me->pr_WindowPtr = (APTR)-1L;   /* no "Please insert volume" */
	lock = Lock(path, ACCESS_READ);
	me->pr_WindowPtr = saved;
	if (!lock)
		return (STRPTR)"0";

	id = AllocMem(sizeof(struct InfoData), MEMF_CLEAR);
	if (!id) {
		UnLock(lock);
		return (STRPTR)"0";
	}
	Info(lock, id);
	UnLock(lock);

	freeBytes = (id->id_NumBlocks - id->id_NumBlocksUsed) * id->id_BytesPerBlock;
	result = FormatNumber(ctx->arena, freeBytes);
	FreeMem(id, sizeof(struct InfoData));
	return result;
}

/* The sum of all longwords, the last one filled up with zeros (measured). */
STRPTR PrimGetsum(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR path;
	BPTR fh;
	UBYTE *buf;
	LONG n = 0, i;
	ULONG sum = 0, at = 0;

	if (call->nchild < 2)
		return (STRPTR)"0";
	path = Eval(ctx, call->u.children[1]);

	fh = Open(path, MODE_OLDFILE);
	if (!fh) {
		RaiseError(ctx, NI_ERR_DOS, IoErr(), (STRPTR)"Can't read", path);
		return (STRPTR)"0";
	}
	buf = AllocMem(4096, MEMF_ANY);
	if (buf) {
		while ((n = Read(fh, buf, 4096)) > 0)
			for (i = 0; i < n; i++, at++)
				sum += (ULONG)buf[i] << (24 - 8 * (at & 3));
		FreeMem(buf, 4096);
	}
	Close(fh);
	return FormatNumber(ctx->arena, (LONG)sum);
}

/* Per the real, public Installer.guide's "f_getversion" node:
 *   (getversion <filename> (resident))
 * "returned as a 32 bit value, where the high order 16 bit word is the
 * version and the low order word is the revision" -- real scripts rely
 * on this being a genuine packed INTEGER, dividing/subtracting it
 * (`(set ver (/ vernum 65536)) (set rev (- vernum (* ver 65536)))`), not
 * a formatted "x.y" string (an earlier version of this function
 * returned exactly that, extracted from the $VER: cookie as text --
 * found broken via a real script that fed the result straight into
 * that exact divide/subtract idiom).
 *
 * "If filename is not provided, then the version of the OS is returned
 * instead" -- exec.library's own version/revision (this project's
 * previous implementation didn't handle this case at all, returning ""
 * unconditionally -- found via a real script's very first version
 * check, `(/ (getversion) 65536)`, silently evaluating to 0).
 *
 * (resident): "the function attempts to return version of library or
 * device in memory" -- walks exec's library and device lists directly,
 * matching by the filename's own leafname (FilePart()) against each
 * node's name, rather than opening a file at all.
 *
 * Without (resident): tries HunkScanVersion() first (see hunkscan.h --
 * finds and validates an embedded RomTag structure directly, without a
 * full relocator), and only falls back to scanning for a "$VER: name
 * version.revision" text cookie if that comes up empty. Needed because
 * not every real library carries a $VER: cookie at all -- confirmed via
 * real Aminet libraries (rtgmaster.library, rtg/rtgCGX.library) that
 * have neither a $VER: cookie nor any readable text whatsoever; their
 * only version info lives in the RomTag. */
STRPTR PrimGetversion(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR path;
	BOOL resident = FindFlag(call, (STRPTR)"resident");
	LONG packed = 0;

	if (call->nchild < 2) {
		packed = ((LONG)SysBase->LibNode.lib_Version << 16) | SysBase->LibNode.lib_Revision;
		return FormatNumber(ctx->arena, packed);
	}
	path = Eval(ctx, call->u.children[1]);

	if (resident) {
		STRPTR leaf = FilePart(path);
		struct Library *lib;

		Forbid();
		for (lib = (struct Library *)SysBase->LibList.lh_Head; lib->lib_Node.ln_Succ && !packed;
		     lib = (struct Library *)lib->lib_Node.ln_Succ) {
			if (lib->lib_Node.ln_Name && StrEqCI((STRPTR)lib->lib_Node.ln_Name, leaf))
				packed = ((LONG)lib->lib_Version << 16) | lib->lib_Revision;
		}
		for (lib = (struct Library *)SysBase->DeviceList.lh_Head; lib->lib_Node.ln_Succ && !packed;
		     lib = (struct Library *)lib->lib_Node.ln_Succ) {
			if (lib->lib_Node.ln_Name && StrEqCI((STRPTR)lib->lib_Node.ln_Name, leaf))
				packed = ((LONG)lib->lib_Version << 16) | lib->lib_Revision;
		}
		Permit();
		return FormatNumber(ctx->arena, packed);
	}

	return FormatNumber(ctx->arena, GetFileVersionFromDisk(path));
}

/* Per the real, public Installer.guide's "f_getassign" node: "The
 * default is for logical assignments only" -- and critically, this must
 * never touch a name that isn't already a known device/volume/assign,
 * because doing so (e.g. `Lock("AmiSSL:")` when nothing has ever
 * assigned or mounted "AmiSSL:") makes AmigaDOS treat it as an
 * unrecognized volume name and pop up a real "Please insert volume
 * AmiSSL in any drive" requester -- confirmed live via AmiSSL's own
 * `(getassign "AmiSSL")` call on a fresh system. Fixed by walking the
 * in-memory DOS list (LockDosList/FindDosEntry) instead of Lock()'ing
 * "name:" directly -- this can never trigger a disk-insert requester
 * since it never touches media, only the resident DosList. */
STRPTR PrimGetassign(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR name, opts;
	ULONG flags = LDF_ASSIGNS;
	struct DosList *dl;
	char *buf = (STRPTR)"";
	BOOL found = FALSE;

	if (call->nchild < 2)
		return (STRPTR)"";
	name = Eval(ctx, call->u.children[1]);

	/* Case-insensitive: real scripts write this opts string in either
	 * case (ClassAct2Demo's own `(getassign "CLASSACT" "A")`, uppercase,
	 * confirmed via corpus survey) -- the guide's own examples are
	 * lowercase but never say the check is case-sensitive. */
	opts = call->nchild >= 3 ? Eval(ctx, call->u.children[2]) : (STRPTR)"";
	if (*opts) {
		STRPTR p;
		flags = 0;
		for (p = opts; *p; p++) {
			char c = (*p >= 'A' && *p <= 'Z') ? (char)(*p + 32) : *p;
			if (c == 'v') flags |= LDF_VOLUMES;
			else if (c == 'a') flags |= LDF_ASSIGNS;
			else if (c == 'd') flags |= LDF_DEVICES;
		}
	}

	dl = LockDosList(flags | LDF_READ);
	{
		struct DosList *entry = FindDosEntry(dl, name, flags);
		found = entry && ((entry->dol_Type == DLT_VOLUME && entry->dol_Task) ||
			(entry->dol_Type == DLT_DEVICE && entry->dol_misc.dol_handler.dol_Startup > 64));
		if (entry && !found && entry->dol_Type != DLT_VOLUME && entry->dol_Lock) {
			char *tmp = ArenaAlloc(ctx->arena, NI_MAX_PATH);
			if (tmp && NameFromLock(entry->dol_Lock, (STRPTR)tmp, NI_MAX_PATH))
				buf = tmp;
		}
	}
	UnLockDosList(flags | LDF_READ);

	/* a device: the volume in it; a volume: itself */
	if (!*buf && found) {
		struct Process *me = (struct Process *)FindTask(NULL);
		APTR saved = me->pr_WindowPtr;
		char dev[NI_MAX_NAME + 1];
		ULONG n = 0;
		BPTR lock;
		while (*name && *name != ':' && n < NI_MAX_NAME - 1) dev[n++] = *name++;
		dev[n++] = ':';
		dev[n] = '\0';
		me->pr_WindowPtr = (APTR)-1L;
		lock = Lock((STRPTR)dev, ACCESS_READ);
		me->pr_WindowPtr = saved;
		if (lock) {
			char *tmp = ArenaAlloc(ctx->arena, NI_MAX_PATH);
			if (tmp && NameFromLock(lock, (STRPTR)tmp, NI_MAX_PATH)) buf = tmp;
			UnLock(lock);
		}
	}
	return (STRPTR)buf;
}

/* (makeassign <name> [<path>] (safe)) -- without a path it is removed. */
STRPTR PrimMakeassign(struct EvalCtx *ctx, struct SExpr *call)
{
	char *name = ArenaAlloc(ctx->arena, NI_MAX_NAME);
	STRPTR s, path = NULL;
	APTR saved;
	struct Process *me = (struct Process *)FindTask(NULL);
	BPTR lock;
	ULONG n = 0;
	LONG err = 0;

	if (call->nchild < 2 || !name)
		return (STRPTR)"0";
	/* "ENV" is right, "ENV:" is a common mistake */
	for (s = Eval(ctx, call->u.children[1]); *s && *s != ':' && n < NI_MAX_NAME - 1; ) name[n++] = *s++;
	name[n] = '\0';
	if (call->nchild > 2) {
		struct SExpr *c = call->u.children[2];
		if (!(c->type == SX_LIST && c->nchild == 1 && c->u.children[0]->type == SX_SYMBOL &&
		      StrEqCI(c->u.children[0]->u.text, (STRPTR)"safe")))
			path = Eval(ctx, c);
	}
	if (ctx->done)
		return (STRPTR)"0";
	if (!path) {
		AssignLock((STRPTR)name, 0);
		return (STRPTR)"-1";
	}
	saved = me->pr_WindowPtr;
	me->pr_WindowPtr = (APTR)-1L;
	lock = Lock(path, ACCESS_READ);
	if (!lock) {
		err = IoErr();
	} else if (!AssignLock((STRPTR)name, lock)) {   /* else the lock is not ours any more */
		err = IoErr();
		UnLock(lock);
	}
	me->pr_WindowPtr = saved;
	if (err) {
		RaiseError(ctx, NI_ERR_DOS, err, (STRPTR)"Can't make an assign to", path);
		return path;
	}
	NI_RecordAssign(ctx->session, (STRPTR)name, path);
	return (STRPTR)"-1";
}

/* Real Installer.guide's "f_getenv" node: "(getenv <name>) Returns the
 * contents of the given ENV: variable" -- <name> is documented as the
 * BARE variable name (AmiSSL's own real usage: `(getenv "Language")`,
 * no prefix). Found live via ToolManager's own P_LanguageChoices: its
 * `#local_LC_envname` format string ("ENV:TM_language%ld") is reused
 * for BOTH a real textfile destination PATH (which genuinely needs the
 * "ENV:" prefix to resolve) AND as this primitive's own argument --
 * i.e. the script calls `(getenv "ENV:TM_language0")`, WITH the prefix
 * included. Passing that straight to GetVar() doesn't resolve
 * correctly (GetVar's own ENV:-fallback path construction doesn't
 * expect the name it's given to already start with "ENV:" too),
 * silently returning empty -- confirmed live: a language-choice
 * checkbox's own label rendered as literally nothing (not even
 * garbled) after its "\x1b[2p" escape-sequence prefix, and the
 * subsequent copy step tried to open "/Help/ToolManager.guide" instead
 * of "/Help/english/ToolManager.guide" (DOS error 205, object not
 * found) -- the language NAME argument was empty throughout. Real
 * Installer evidently tolerates a script including the prefix anyway;
 * matching that by stripping one leading "ENV:" (case-insensitive)
 * before the lookup, same as a bare `(getenv "Language")` call already
 * worked. */
STRPTR PrimGetenv(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR name;
	char *buf;

	if (call->nchild < 2)
		return (STRPTR)"";
	name = Eval(ctx, call->u.children[1]);

	if (name[0] && (name[0] == 'E' || name[0] == 'e') &&
	    name[1] && (name[1] == 'N' || name[1] == 'n') &&
	    name[2] && (name[2] == 'V' || name[2] == 'v') &&
	    name[3] == ':')
		name += 4;

	buf = ArenaAlloc(ctx->arena, 256);
	if (!buf)
		return (STRPTR)"";
	if (GetVar(name, (STRPTR)buf, 256, 0) < 0)
		buf[0] = '\0';
	return buf;
}

/* Per Installer.guide's f_select node: "(select <n> <item1> <item2>
 * ...) Returns the value of the Nth item." Confirmed 0-indexed against
 * AmiSSL's own real-world usage: `(select #detectedSystem "os3" "os4"
 * "mos" ...)` where #detectedSystem is set to 0 for the first choice
 * ("os3"). A number without an item is a script error (measured). */
STRPTR PrimSelect(struct EvalCtx *ctx, struct SExpr *call)
{
	LONG n;
	UWORD idx;

	if (call->nchild < 2)
		return (STRPTR)"";
	n = ParseNum(Eval(ctx, call->u.children[1]));
	if (n < 0 || n + 2 >= (LONG)call->nchild) {
		RaiseError(ctx, NI_ERR_SCRIPT, 0, (STRPTR)"The script selects an item that does not exist", NULL);
		return (STRPTR)"";
	}
	idx = 2 + (UWORD)n;
	return Eval(ctx, call->u.children[idx]);
}

/* Per Installer.guide's f_database node: "(database <feature>
 * [<checkvalue>]) Returns information about the Amiga that the
 * Installer is running on." NOT a persistent key/value store (a
 * plausible misreading of the name) -- a pure hardware-info query.
 * "vblank" is SysBase->VBlankFrequency; "chiprev" needs graphics.library
 * (ChipRevBits0's AA/HR bits distinguish AGA/ECS/plain
 * Agnus -- see graphics/gfxbase.h), opened and closed locally like
 * every other one-shot library use in this file. "cpu"/"fpu" come from
 * SysBase->AttnFlags (no library needed). Unrecognized <feature>
 * returns "unknown" per the guide; with <checkvalue> given, returns a
 * "1"/"0" exact-match boolean instead (this codebase's boolean
 * convention -- see prim_expr.c's comparison operators). */
STRPTR PrimDatabase(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR feature, checkval = NULL;
	STRPTR result = (STRPTR)"unknown";

	if (call->nchild < 2)
		return (STRPTR)"unknown";
	feature = Eval(ctx, call->u.children[1]);
	if (call->nchild >= 3)
		checkval = Eval(ctx, call->u.children[2]);

	if (StrEqCI(feature, (STRPTR)"cpu")) {
		if (SysBase->AttnFlags & AFF_68060) result = (STRPTR)"68060";
		else if (SysBase->AttnFlags & AFF_68040) result = (STRPTR)"68040";
		else if (SysBase->AttnFlags & AFF_68030) result = (STRPTR)"68030";
		else if (SysBase->AttnFlags & AFF_68020) result = (STRPTR)"68020";
		else if (SysBase->AttnFlags & AFF_68010) result = (STRPTR)"68010";
		else result = (STRPTR)"68000";
	} else if (StrEqCI(feature, (STRPTR)"fpu")) {
		if (SysBase->AttnFlags & AFF_FPU40) result = (STRPTR)"FPU40";
		else if (SysBase->AttnFlags & AFF_68882) result = (STRPTR)"68882";
		else if (SysBase->AttnFlags & AFF_68881) result = (STRPTR)"68881";
		else result = (STRPTR)"NOFPU";
	} else if (StrEqCI(feature, (STRPTR)"total-mem")) {
		result = FormatNumber(ctx->arena, AvailMem(MEMF_ANY));
	} else if (StrEqCI(feature, (STRPTR)"graphics-mem")) {
		result = FormatNumber(ctx->arena, AvailMem(MEMF_CHIP));
	} else if (StrEqCI(feature, (STRPTR)"vblank") || StrEqCI(feature, (STRPTR)"chiprev")) {
		struct GfxBase *gb = (struct GfxBase *)OpenLibrary((STRPTR)"graphics.library", 0);
		if (gb) {
			if (StrEqCI(feature, (STRPTR)"vblank")) {
				result = FormatNumber(ctx->arena, SysBase->VBlankFrequency);
			} else {
				UBYTE rev = gb->ChipRevBits0;
				if (rev & (GFXF_AA_ALICE | GFXF_AA_LISA))
					result = (STRPTR)"AA";
				else if (rev & (GFXF_HR_AGNUS | GFXF_HR_DENISE))
					result = (STRPTR)"ECS";
				else
					result = (STRPTR)"AGNUS";
			}
			CloseLibrary((struct Library *)gb);
		}
	}

	if (checkval)
		return StrEqCI(result, checkval) ? (STRPTR)"1" : (STRPTR)"0";
	return result;
}

/* (patmatch <pattern> <string>) -- per the guide's "f_patmatch" node:
 * TRUE/FALSE, AmigaDOS pattern semantics. Uses the NoCase variants --
 * AmigaDOS filename matching is case-insensitive, and the corpus'
 * dominant idiom is CPU-string checks like PFS3's own `(patmatch
 * "68000|68010" #cputext)` where case must not matter. A pattern with
 * no wildcards at all still works (ParsePatternNoCase returns 0, and
 * the parsed buffer then matches literally). */
STRPTR PrimPatmatch(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR pat, str, p;
	char *wrapped, *parsed;
	ULONG plen = 0, i;

	if (call->nchild < 3)
		return (STRPTR)"0";
	pat = Eval(ctx, call->u.children[1]);
	str = Eval(ctx, call->u.children[2]);

	for (p = pat; *p; p++)
		plen++;

	/* Wrap the whole pattern in parentheses before parsing: AmigaDOS
	 * alternation is only valid INSIDE parens -- a bare top-level
	 * "68020|68030" (PFS3's real CPU check; AHI and MakeCD do the same)
	 * parses with the '|' as a literal character and can then never
	 * match. Real Installer's patmatch clearly accepts the bare form
	 * (these shipped scripts depend on it), and "(<pattern>)" is
	 * semantically identical to "<pattern>" for every already-valid
	 * pattern, so wrapping unconditionally is safe. Caught live via
	 * PFS3 installing "PFS3ds" (no CPU suffix) on a 68020. */
	wrapped = ArenaAlloc(ctx->arena, plen + 3);
	parsed = ArenaAlloc(ctx->arena, (plen + 2) * 2 + 2);
	if (!wrapped || !parsed)
		return (STRPTR)"0";
	wrapped[0] = '(';
	for (i = 0; i < plen; i++)
		wrapped[1 + i] = pat[i];
	wrapped[1 + plen] = ')';
	wrapped[2 + plen] = '\0';

	if (ParsePatternNoCase((STRPTR)wrapped, (STRPTR)parsed, (plen + 2) * 2 + 2) < 0)
		return (STRPTR)"0";
	return MatchPatternNoCase((STRPTR)parsed, str) ? (STRPTR)"1" : (STRPTR)"0";
}

/* (symbolval <symbolname>) -- V42.9, per the guide's "f_symbolval"
 * node: evaluate the name expression, read the variable it names. */
STRPTR PrimSymbolval(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR name;

	if (call->nchild < 2)
		return (STRPTR)"";
	name = Eval(ctx, call->u.children[1]);
	return EnvGet(ctx->env, name);
}

/* (getdevice <path>) -- per the guide's "f_getdevice" node: "returns
 * the name of the device upon which <path> resides. For example,
 * `c:mount' as a path might return `WB_2.x'." -- i.e. despite the
 * name, the documented example is the VOLUME name, so that's what this
 * returns (via the lock's fl_Volume DosList node). pr_WindowPtr is
 * parked at -1 around the Lock() so a nonexistent volume-ish path can
 * never pop an insert-volume requester (same mechanism as exists/
 * getassign -- see PrimExists above). */
STRPTR PrimGetdevice(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR path;
	STRPTR result = (STRPTR)"";
	BPTR lock;
	struct Process *me;
	APTR savedWindowPtr;

	if (call->nchild < 2)
		return (STRPTR)"";
	path = Eval(ctx, call->u.children[1]);

	me = (struct Process *)FindTask(NULL);
	savedWindowPtr = me->pr_WindowPtr;
	me->pr_WindowPtr = (APTR)-1L;

	lock = Lock(path, ACCESS_READ);
	if (lock) {
		struct FileLock *fl = (struct FileLock *)BADDR(lock);
		UBYTE *bname = NULL;

		/* Real Installer returns the DEVICE name ("DH0", "RAM"), not the
		 * volume label ("Workbench3.1", "Ram Disk"): DeliTracker II tests
		 * `(= "RAM" (getdevice "T:"))`.  The device node is the DLT_DEVICE
		 * DosList entry served by the same handler port as the lock. */
		if (fl && fl->fl_Task) {
			struct DosList *dl = LockDosList(LDF_DEVICES | LDF_READ);
			while ((dl = NextDosEntry(dl, LDF_DEVICES)) != NULL) {
				if (dl->dol_Task == fl->fl_Task) {
					bname = (UBYTE *)BADDR(dl->dol_Name);
					break;
				}
			}
			UnLockDosList(LDF_DEVICES | LDF_READ);
		}
		/* fallback: the volume name (what this used to return) */
		if (!bname && fl && fl->fl_Volume) {
			struct DeviceList *vol = (struct DeviceList *)BADDR(fl->fl_Volume);
			bname = (UBYTE *)BADDR(vol->dl_Name);
		}
		if (bname) {
			char *out = ArenaAlloc(ctx->arena, (ULONG)bname[0] + 1);
			if (out) {
				ULONG i;
				for (i = 0; i < bname[0]; i++)
					out[i] = bname[1 + i];
				out[i] = '\0';
				result = (STRPTR)out;
			}
		}
		UnLock(lock);
	}

	me->pr_WindowPtr = savedWindowPtr;
	return result;
}
