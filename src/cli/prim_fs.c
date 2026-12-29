/* makedir/copyfiles/copylib/rename/delete/textfile -- see eval.c's
 * PrimTable.
 *
 * This is the actual hook-in point the whole project exists for: each
 * mutating primitive performs its real AmigaDOS operation, THEN calls
 * the matching NI_Record* on ctx->session in the same function, so the
 * manifest always reflects exactly what really happened on disk.
 *
 * Known simplifications (revisit in later phases as real Aminet scripts
 * demand it):
 *   - rename/textfile's destination must still be an exact file path,
 *     not a directory. copyfiles/copylib now DO implement the real
 *     directory-dest behavior (see ResolveDestPath below) -- found
 *     necessary via a real script's `(copylib (source "libs/x.library")
 *     (dest "libs:"))`, which previously tried (and failed) to create a
 *     file literally named "libs:".
 *   - copylib now DOES implement real Installer's version-aware skip
 *     (only overwrites if the source's version is higher than the
 *     already-installed destination's) -- see GetFileVersionFromDisk.
 *   - delete doesn't try to retroactively remove a matching ENTRY this
 *     same session already recorded earlier -- it's meant for clearing
 *     out old/conflicting files this package didn't install, which have
 *     nothing to "own" for uninstall purposes, so nothing is recorded.
 *   - No in-string $var interpolation (see lexer.c's top comment).
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <workbench/workbench.h>
#include <intuition/intuition.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/icon.h>
#include <proto/intuition.h>

#include "eval.h"
#include "hunkscan.h"
#include "../lib/niapi.h"
#include "../lib/manifest_io.h"
#include "nilog.h"
#include "ui.h"

#define COPY_BUF_SIZE 4096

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

/* Flags the real-world confusion the user reported: a script's copyfiles/
 * copylib call whose `dest` is EXACTLY the raw directory the user just
 * picked via askdir/askfile (not a tackon'd-on subfolder of it) means
 * this software's files land loose in that directory, with no dedicated
 * subdirectory of their own -- something Aminet-era installers famously
 * never make clear one way or the other. Found via a real script
 * (DiskSalv4's own Install) that does exactly this with zero indication
 * either way. Runtime-detected (compare against the last askdir/askfile
 * result) rather than statically scanned, since real scripts build dest
 * paths dynamically (tackon, variables) in ways static text scanning
 * can't reliably follow. */
/* Was console-Printf only -- easy to miss/scroll past in a running
 * transcript, per the user's own explicit complaint: this is genuinely
 * important, easy-to-misread information ("In which disk or drawer
 * should DiskSalv 4 be installed?" reads like it'll make its own
 * subdirectory there, but DiskSalv4 places files directly into
 * whatever you pick) that deserves an actual popup, not just a line of
 * text. Kept the Printf too (transcript record), added a one-button
 * informational popup -- no Proceed/Skip/Abort choice here, since
 * there's no decision to make, just something the user should notice. */
static VOID MaybeNoteNoSubfolder(struct EvalCtx *ctx, STRPTR destDir)
{
	struct Library *IntuitionBase;
	char *remember;
	STRPTR s;
	ULONG i;

	if (!ctx->lastAskDirResult || !StrEqCI(ctx->lastAskDirResult, destDir))
		return;

	/* Only ONCE per destination: a real install copies many files into
	 * the same picked directory, and a blocking Continue popup on every
	 * one is unusable (found live via YAM). */
	if (ctx->notedNoSubfolderDest && StrEqCI(ctx->notedNoSubfolderDest, destDir))
		return;
	remember = ArenaAlloc(ctx->arena, NI_MAX_PATH);
	if (remember) {
		for (i = 0, s = destDir; *s && i < NI_MAX_PATH - 1; i++)
			remember[i] = *s++;
		remember[i] = '\0';
		ctx->notedNoSubfolderDest = (STRPTR)remember;
	}

	NILogPrintf("Note: this places files directly into %s -- no new subdirectory created.\n", (ULONG)destDir);

	if (UI_IsOpen()) {
		char text[NI_MAX_PATH + 100];
		ULONG n = 0;
		for (s = (STRPTR)"The files go directly into\n"; *s; ) text[n++] = *s++;
		for (s = destDir; *s && n < sizeof(text) - 60; ) text[n++] = *s++;
		for (s = (STRPTR)"\n\nNo new drawer is made for them there."; *s; ) text[n++] = *s++;
		text[n] = '\0';
		UI_Notice((STRPTR)"Please note...", (STRPTR)text);
		return;
	}

	IntuitionBase = OpenLibrary((STRPTR)"intuition.library", 37);
	if (IntuitionBase) {
		struct EasyStruct es;
		char promptBuf[300];
		char wrapped[1024];
		ULONG pos = 0;
		STRPTR p;

		for (p = (STRPTR)"Note: this places files directly into "; *p && pos < sizeof(promptBuf) - 1; pos++) promptBuf[pos] = *p++;
		for (p = destDir; *p && pos < sizeof(promptBuf) - 1; pos++) promptBuf[pos] = *p++;
		for (p = (STRPTR)" -- no new subdirectory will be created."; *p && pos < sizeof(promptBuf) - 1; pos++) promptBuf[pos] = *p++;
		promptBuf[pos] = '\0';

		WordWrap((STRPTR)promptBuf, wrapped, sizeof(wrapped));

		es.es_StructSize = sizeof(struct EasyStruct);
		es.es_Flags = 0;
		es.es_Title = (STRPTR)"NewInstall";
		es.es_TextFormat = (STRPTR)wrapped;
		es.es_GadgetFormat = (STRPTR)"Continue";
		EasyRequestArgs(NULL, &es, NULL, NULL);
		CloseLibrary(IntuitionBase);
	}
}

static BOOL StartsWithCI(STRPTR s, STRPTR prefix)
{
	while (*prefix) {
		char a = (*s >= 'a' && *s <= 'z') ? (char)(*s - 32) : *s;
		char b = (*prefix >= 'a' && *prefix <= 'z') ? (char)(*prefix - 32) : *prefix;
		if (!*s || a != b)
			return FALSE;
		s++; prefix++;
	}
	return TRUE;
}

/* A bare "NAME:" (volume or assign root, nothing after the colon) always
 * pre-exists on any real system -- LIBS:, C:, S:, SYS:, DEVS:, etc. --
 * and is never something a package "creates". Found via a real copylib
 * to (dest "LIBS:"): ResolveDestPath's NI_RecordDir now fires
 * unconditionally (see its own comment for why), which made every
 * package that ever copies a file straight into LIBS: appear to "own"
 * LIBS: itself; uninstall then tried DeleteFile("LIBS:"), which always
 * fails (non-empty, and it's a root anyway) and inflated the report's
 * Errors count for something that was never a real problem. */
static BOOL IsBareAssignRoot(STRPTR path)
{
	STRPTR p = path;
	if (!*p)
		return FALSE;
	while (*p)
		p++;
	return *(p - 1) == ':';
}

/* Drawers in the records of earlier installations, by their full names. */
struct KnownDir { struct KnownDir *next; char path[1]; };
static struct KnownDir *knownDirs;
static BOOL knownRead;

static BOOL FullName(STRPTR path, char *out, ULONG size)
{
	struct Process *me = (struct Process *)FindTask(NULL);
	APTR saved = me->pr_WindowPtr;
	BPTR lock;
	BOOL ok = FALSE;
	me->pr_WindowPtr = (APTR)-1L;
	lock = Lock(path, ACCESS_READ);
	if (lock) {
		ok = NameFromLock(lock, (STRPTR)out, size) != 0;
		UnLock(lock);
	}
	me->pr_WindowPtr = saved;
	return ok;
}

/* Reads the files themselves: the library's own calls leave out what an
 * aborted installation left behind. */
static VOID ReadKnownDirs(struct EvalCtx *ctx)
{
	static const char key[] = "ENTRY TYPE=DIR PATH=\"";
	struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, NULL);
	BPTR dir = Lock((STRPTR)NI_PACKAGES_DIR, ACCESS_READ), fh;
	char name[NI_MAX_PATH], line[NI_MAX_PATH + 40];

	knownRead = TRUE;
	if (fib && dir && Examine(dir, fib))
		while (ExNext(dir, fib)) {
			if (!NameFromLock(dir, (STRPTR)name, sizeof(name)) ||
			    !AddPart((STRPTR)name, (STRPTR)fib->fib_FileName, sizeof(name)) ||
			    !(fh = Open((STRPTR)name, MODE_OLDFILE)))
				continue;               /* the one being written now is locked */
			while (FGets(fh, (STRPTR)line, sizeof(line))) {
				ULONG i = 0, n;
				struct KnownDir *k;
				while (key[i] && line[i] == key[i]) i++;
				if (key[i]) continue;
				for (n = i; line[n] && line[n] != '"'; n++) ;
				line[n] = '\0';
				if (!FullName((STRPTR)line + i, name, sizeof(name))) continue;
				for (n = 0; name[n]; n++) ;
				k = ArenaAlloc(ctx->arena, sizeof(struct KnownDir) + n);
				if (!k) break;
				for (i = 0; i <= n; i++) k->path[i] = name[i];
				k->next = knownDirs;
				knownDirs = k;
			}
			Close(fh);
		}
	if (dir) UnLock(dir);
	if (fib) FreeDosObject(DOS_FIB, fib);
}

/* Uninstalling deletes the recorded drawers that are empty by then, so only
 * those are recorded that an installation made: this one, the user for it, or
 * an earlier one (installed again, or a drawer shared by two packages).  A
 * drawer that was simply there, such as an empty SYS:Classes/Images, is not
 * ours to delete. */
static VOID RecordDir(struct EvalCtx *ctx, STRPTR path, BOOL created)
{
	char full[NI_MAX_PATH];
	struct KnownDir *k;

	if (IsBareAssignRoot(path)) return;
	if (!created && FullName(path, full, sizeof(full))) {
		created = UI_MadeDrawer((STRPTR)full);
		if (!created) {
			if (!knownRead) ReadKnownDirs(ctx);
			for (k = knownDirs; k && !StrEqCI((STRPTR)k->path, (STRPTR)full); k = k->next) ;
			created = k != NULL;
		}
	}
	if (created) NI_RecordDir(ctx->session, path);
}

/* Files landing in one of these commonly-shared locations need
 * reference counting (NIF_SHARED); everything else is presumed private
 * to the package that installed it (NIF_PRIVATE) -- see
 * docs/MANIFEST-FORMAT.md. */
static BOOL IsSharedLocation(STRPTR path)
{
	static STRPTR prefixes[] = { (STRPTR)"LIBS:", (STRPTR)"DEVS:", (STRPTR)"FONTS:", (STRPTR)"L:", (STRPTR)"CLASSES:", NULL };
	ULONG i;
	for (i = 0; prefixes[i]; i++) {
		if (StartsWithCI(path, prefixes[i]))
			return TRUE;
	}
	return FALSE;
}

/* Same mechanism as PrimExists's `(noreq)` fix and main.c's
 * RunFromWorkbench (see their own comments): AmigaDOS's "please insert
 * volume X" requester for an unrecognized/unmounted destination name is
 * gated by the calling process's pr_WindowPtr, so setting it to -1
 * around a Lock()/CreateDir()/Open() call suppresses it (the call just
 * fails cleanly instead). Unlike `exists`, copyfiles/copylib have no
 * `(noreq)` flag to opt into this at all -- found live via a real
 * ToolManager install trying to copy optional MUI custom classes to
 * "MUI:Libs/mui" on a system with no MUI installed (MUI: not assigned):
 * CreateDir("MUI:Libs/mui") popped "Please insert volume System3.1 in
 * any drive". A destination-resolution step for an OPTIONAL,
 * script-declined-if-missing copy should never surprise-prompt for
 * physical media -- only things the script explicitly asks the user
 * about (askbool/askstring/etc) should ever show UI. */
static VOID SuppressVolumeRequests(APTR *saved)
{
	struct Process *me = (struct Process *)FindTask(NULL);
	*saved = me->pr_WindowPtr;
	me->pr_WindowPtr = (APTR)-1L;
}

static VOID RestoreVolumeRequests(APTR saved)
{
	struct Process *me = (struct Process *)FindTask(NULL);
	me->pr_WindowPtr = saved;
}

static BPTR CreateDirNoReq(STRPTR path)
{
	APTR saved;
	BPTR lock;
	SuppressVolumeRequests(&saved);
	lock = CreateDir(path);
	RestoreVolumeRequests(saved);
	return lock;
}

/* errOut: the real AmigaDOS error code (IoErr()) from whichever step
 * failed -- read IMMEDIATELY after the failing call, before any other
 * DOS operation can reset it. Added because "copyfiles failed: A -> B"
 * alone gave no way to tell WHY (protected file? disk full? object in
 * use?) -- found needed via a real AmiSSL re-install run reporting
 * "lots of copy failed" with no further clue, on a destination already
 * populated by an earlier run of the same script. */
static LONG lastCopyErr;

static BOOL CopyFileReal(STRPTR src, STRPTR dst, ULONG *sizeOut, ULONG *checksumOut, LONG *errOut)
{
	BPTR in, out;
	UBYTE *buf;
	LONG n;
	ULONG total = 0, sum = 0;
	BOOL ok = TRUE;
	APTR savedWindowPtr;

	*errOut = 0;
	SuppressVolumeRequests(&savedWindowPtr);

	in = Open(src, MODE_OLDFILE);
	if (!in) {
		lastCopyErr = *errOut = IoErr();
		RestoreVolumeRequests(savedWindowPtr);
		return FALSE;
	}
	if (UI_IsOpen()) {
		char drawer[NI_MAX_PATH];
		ULONG k;
		for (k = 0; dst[k] && k < sizeof(drawer) - 1; k++) drawer[k] = dst[k];
		drawer[k] = '\0';
		*(char *)PathPart((STRPTR)drawer) = '\0';
		Seek(in, 0, OFFSET_END);
		n = Seek(in, 0, OFFSET_BEGINNING);
		UI_CopyFile(FilePart(src), (STRPTR)drawer, n > 0 ? (ULONG)n : 0);
	}

	out = Open(dst, MODE_NEWFILE);
	if (!out) {
		lastCopyErr = *errOut = IoErr();
		Close(in);
		RestoreVolumeRequests(savedWindowPtr);
		return FALSE;
	}

	buf = AllocMem(COPY_BUF_SIZE, MEMF_ANY);
	if (!buf) {
		Close(in);
		Close(out);
		RestoreVolumeRequests(savedWindowPtr);
		return FALSE;
	}

	while ((n = Read(in, buf, COPY_BUF_SIZE)) > 0) {
		LONG i;
		if (Write(out, buf, n) != n) {
			*errOut = IoErr();
			ok = FALSE;
			break;
		}
		total += (ULONG)n;
		for (i = 0; i < n; i++)
			sum = ((sum << 1) | (sum >> 31)) ^ buf[i]; /* simple rotating checksum, not a real CRC */
		if (!UI_CopyTick((ULONG)n)) {
			*errOut = ERROR_BREAK;
			ok = FALSE;
			break;
		}
	}
	if (n < 0) {
		*errOut = IoErr();
		ok = FALSE;
	}

	FreeMem(buf, COPY_BUF_SIZE);
	Close(in);
	Close(out);
	if (*errOut == ERROR_BREAK)
		DeleteFile(dst);           /* half a file, and not on record */
	RestoreVolumeRequests(savedWindowPtr);
	lastCopyErr = *errOut;

	if (ok) {
		*sizeOut = total;
		*checksumOut = sum;
	}
	return ok;
}

/* Is there a "path.info"? */
static BOOL HasIcon(STRPTR path)
{
	char info[NI_MAX_PATH];
	ULONG pos = 0;
	STRPTR p;
	BPTR lock;
	for (p = path; *p && pos < NI_MAX_PATH - 6; ) info[pos++] = *p++;
	for (p = (STRPTR)".info"; *p; ) info[pos++] = *p++;
	info[pos] = '\0';
	lock = Lock((STRPTR)info, ACCESS_READ);
	if (lock) UnLock(lock);
	return lock != 0;
}

/* `(infos)` on makedir means "also give this new directory an icon" --
 * a plain directory with no matching .info file is invisible on
 * Workbench (found the hard way: a real install put files exactly
 * where asked, but the new drawer never showed up since nothing ever
 * implemented this flag). Uses icon.library's GetDefDiskObject(WBDRAWER)
 * to get a copy of the system's own default drawer icon template and
 * writes it out via PutDiskObject() -- the standard way any AmigaOS
 * program gives a newly created directory a normal-looking icon,
 * without needing to hand-author or bundle an icon file.
 *
 * PutDiskObject(path, ...) actually writes "path.info" (a FILE, sibling
 * to the directory itself, not something inside it) -- this now records
 * that as its own FILE entry, which the earlier version didn't. Found
 * via a real RTGMaster uninstall's last remaining error: several
 * `(infos)`-created icons (DevDocs.info, Includes.info, RtgMaster.info,
 * rtg.info, rtgc2p.info) were never tracked, so they were never removed
 * -- and worse, an orphaned child .info left its OWN parent directory
 * looking non-empty, blocking that directory's own DeleteFile() at
 * uninstall time (Tools/RtgMaster failed to delete because DevDocs.info
 * and Includes.info were still sitting in it).
 *
 * Checked against Installer 43.3: makedir and copyfiles with `(infos)`
 * give the drawer named by the script an icon if it has none, also when
 * the drawer itself was already there; an existing icon is never
 * replaced, drawers below it get none, and copylib never makes one. */
static VOID MaybeCreateDrawerIcon(struct EvalCtx *ctx, STRPTR path)
{
	struct Library *IconBase;
	struct DiskObject *diskObj;
	BOOL wrote = FALSE;

	if (IsBareAssignRoot(path) || HasIcon(path))
		return;
	IconBase = OpenLibrary((STRPTR)"icon.library", 37);
	if (!IconBase)
		return;

	diskObj = GetDefDiskObject(WBDRAWER);
	if (diskObj) {
		wrote = PutDiskObject(path, diskObj) != 0;
		FreeDiskObject(diskObj);
	}
	CloseLibrary(IconBase);

	/* NI_RecordFile (a call into newinstall.library) crashed the guest
	 * when made from inside the block above, while icon.library was
	 * still open and diskObj still alive -- confirmed via a bisected
	 * test (identical code minus this call ran clean; adding it back
	 * here, after both are released, is the fix). Root mechanism not
	 * fully pinned down (likely a register/base-pointer interaction
	 * between the two libraries' calling conventions), but releasing
	 * icon.library before making any other library call is correct
	 * regardless. */
	if (wrote) {
		char *infoPath = ArenaAlloc(ctx->arena, NI_MAX_PATH);
		if (infoPath) {
			ULONG pos = 0;
			STRPTR p;
			for (p = path; *p && pos < NI_MAX_PATH - 6; pos++)
				infoPath[pos] = *p++;
			for (p = (STRPTR)".info"; *p; pos++)
				infoPath[pos] = *p++;
			infoPath[pos] = '\0';
			NI_RecordFile(ctx->session, (STRPTR)infoPath, NIF_PRIVATE, 0, 0);
		}
	}
}

/* Copy src into dst dropping any trailing '/' -- real scripts
 * legitimately build directory paths WITH a trailing slash (AHI's own
 * `(set #pi_drvpath (tackon #devspath "AHI/"))`, caught live when its
 * driver drawers were never created), and real Installer accepts them,
 * but CreateDir() does not -- and recording the slashed form would
 * also break uninstall's DeleteFile() later. Deliberately a COPY, not
 * in-place: the evaluated path may point straight into the variable
 * table, and stripping there would corrupt the script's own variable
 * value (AHI reuses #pi_drvpath's trailing slash in a later `cat`). */
static VOID StripTrailingSlash(char *dst, STRPTR src, ULONG dstSize)
{
	ULONG len = 0;
	while (src[len] && len < dstSize - 1) {
		dst[len] = src[len];
		len++;
	}
	dst[len] = '\0';
	while (len > 0 && dst[len - 1] == '/')
		dst[--len] = '\0';
}

STRPTR PrimMakedir(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR path;
	char *norm;
	BPTR lock;

	if (call->nchild < 2)
		return (STRPTR)"";
	norm = ArenaAlloc(ctx->arena, NI_MAX_PATH);
	if (!norm)
		return (STRPTR)"";
	StripTrailingSlash(norm, Eval(ctx, call->u.children[1]), NI_MAX_PATH);
	path = (STRPTR)norm;

	lock = CreateDirNoReq(path);
	if (lock)
		UnLock(lock);
	/* CreateDir failing because the directory already exists is fine
	 * (idempotent re-run of a script); anything else just means the
	 * subsequent copyfiles into it will fail loudly on its own, which
	 * is where a real failure signal belongs -- makedir itself never
	 * marks lastFailed. */
	ctx->lastFailed = FALSE;

	if (FindFlag(call, (STRPTR)"infos"))
		MaybeCreateDrawerIcon(ctx, path);

	RecordDir(ctx, path, lock != 0);
	return path;
}

/* Real Installer's copyfiles/copylib always treat `dest` as a DIRECTORY
 * (auto-created if missing), never a full file path -- confirmed
 * against the real Installer.guide's own wording for both statements
 * ("name of destination directory, which is created if it doesn't
 * exist"). The actual destination FILENAME is `newname` if given, else
 * the source's own filename (FilePart()). Found broken via a real
 * script's `(copylib (source "libs/rtgmaster.library") (dest "libs:"))`
 * -- CopyFileReal's Open(dst, MODE_NEWFILE) was trying to create a file
 * literally named "libs:" (the LIBS: assign's own root), which always
 * fails. Allocates the resolved path from ctx->arena (not the stack --
 * the caller returns it as this primitive's own value). */
static STRPTR ResolveDestPath(struct EvalCtx *ctx, STRPTR destDir, STRPTR src, STRPTR newname, BOOL wantInfos)
{
	STRPTR leaf = newname ? newname : FilePart(src);
	char *out = ArenaAlloc(ctx->arena, NI_MAX_PATH);
	char normDir[NI_MAX_PATH];
	ULONG pos = 0;
	STRPTR p;
	BPTR lock;

	if (!out)
		return destDir;

	/* Same trailing-slash normalization as PrimMakedir (see
	 * StripTrailingSlash) -- a slashed dest here broke the auto-create
	 * AND recorded the slashed form for uninstall. */
	StripTrailingSlash(normDir, destDir, NI_MAX_PATH);
	destDir = (STRPTR)normDir;

	lock = CreateDirNoReq(destDir); /* harmless no-op (fails, ignored) if it already exists */
	if (lock)
		UnLock(lock);
	if (wantInfos)
		MaybeCreateDrawerIcon(ctx, destDir);
	RecordDir(ctx, destDir, lock != 0);

	for (p = destDir; *p && pos < NI_MAX_PATH - 1; p++)
		out[pos++] = *p;
	if (pos > 0 && out[pos - 1] != ':' && out[pos - 1] != '/' && pos < NI_MAX_PATH - 1)
		out[pos++] = '/';
	for (p = leaf; *p && pos < NI_MAX_PATH - 1; p++)
		out[pos++] = *p;
	out[pos] = '\0';
	return (STRPTR)out;
}

/* Real Installer.guide: "`all' - all files/directories in the source
 * directory should be copied" -- and, unless `(files)` is also given
 * (not yet implemented -- no real script in this project's corpus has
 * needed it), "the Installer will match and copy subdirectories" too,
 * i.e. this is a recursive directory copy, not a single-file one. Found
 * necessary via RTGMaster's own script, which uses this exact idiom
 * five times (DevDocs/Includes/Demos/Goodies/rtgc2p) -- before this,
 * `source` was always assumed to be a single file, so Open(src,
 * MODE_OLDFILE) on what's actually a directory just failed silently,
 * meaning none of those five ever got installed at all. `choices` and
 * `pattern` (the documented alternatives to `all` for partial-selection
 * copying) aren't implemented either, same reasoning. */
/* A copy that could not be done is an installation ERROR in the real
 * Installer: the script stops with the message unless the statement said
 * (nofail) / (optional "nofail"), or a (trap ...) around it catches the
 * failure.  Previously every such failure was only printed and the run
 * carried on to declare the package "installed" - RexxReqTools with its
 * library missing from the archive was reported as a success. */
static VOID CopyFailed(struct EvalCtx *ctx, STRPTR what)
{
	ctx->lastFailed = TRUE;
	if (ctx->done)
		return;
	if (!UI_Poll()) {                  /* stopped by the user, not a failure */
		NILogPrintf("Install aborted by the user.\n");
		AbortByUser(ctx);
		return;
	}
	if (ctx->copyNoFail || ctx->trapDepth > 0)
		return;
	NILogPrintf("Install aborted: %s\n", (ULONG)what);
	UI_CopyEnd();
	if (UI_IsOpen()) {
		char text[NI_MAX_PATH + 160], reason[84];
		ULONG n = 0;
		STRPTR p;
		for (p = (STRPTR)"Can't copy \""; *p; ) text[n++] = *p++;
		for (p = what; *p && n < NI_MAX_PATH; ) text[n++] = *p++;
		text[n++] = '"';
		if (lastCopyErr && Fault(lastCopyErr, (STRPTR)"", (STRPTR)reason, sizeof(reason))) {
			for (p = (STRPTR)"\n\nDOS Error Type: "; *p; ) text[n++] = *p++;
			for (p = (STRPTR)reason; *p == ':' || *p == ' '; ) p++;
			while (*p && n < sizeof(text) - 1) text[n++] = *p++;
		}
		text[n] = '\0';
		UI_Notice((STRPTR)"Sorry... an Error Has Occurred!", (STRPTR)text);
	}
	ctx->done = TRUE;
	ctx->success = FALSE;
}

/* (nofail) flag, or "nofail" inside an (optional ...) list */
static BOOL CopyIsNoFail(struct SExpr *call)
{
	struct SExpr *opt;
	UWORD i;
	if (FindFlag(call, (STRPTR)"nofail"))
		return TRUE;
	opt = NULL;
	for (i = 1; i < call->nchild; i++) {
		struct SExpr *c = call->u.children[i];
		if (c->type == SX_LIST && c->nchild >= 1 && c->u.children[0]->type == SX_SYMBOL) {
			STRPTR t = c->u.children[0]->u.text;
			if ((t[0] == 'o' || t[0] == 'O') && (t[1] == 'p' || t[1] == 'P') && (t[2] == 't' || t[2] == 'T')) {
				opt = c; break;
			}
		}
	}
	if (opt) {
		for (i = 1; i < opt->nchild; i++) {
			struct SExpr *a = opt->u.children[i];
			if (a->type == SX_STRING || a->type == SX_SYMBOL) {
				STRPTR t = a->u.text;
				if ((t[0] == 'n' || t[0] == 'N') && (t[1] == 'o' || t[1] == 'O') &&
				    (t[2] == 'f' || t[2] == 'F'))
					return TRUE;
			}
		}
	}
	return FALSE;
}

/* The entries shown on the last copyfiles confirmation page, and whether they
 * were left checked there. */
#define PICK_MAX 32
static char  pickName[PICK_MAX][108];
static UBYTE pickOn[PICK_MAX];
static UWORD pickCount;

static BOOL Deselected(STRPTR name)
{
	UWORD i;
	for (i = 0; i < pickCount; i++)
		if (!pickOn[i] && StrEqCI((STRPTR)pickName[i], name))
			return TRUE;
	return FALSE;
}

static VOID CopyAllFiles(struct EvalCtx *ctx, STRPTR srcDir, STRPTR destDir, BOOL wantInfos, BOOL top)
{
	BPTR srcLock;
	BPTR destLock;
	struct FileInfoBlock *fib;

	/* CreateDir() hands back a lock on the directory it just created --
	 * ResolveDestPath already knew to UnLock() it; this new function
	 * didn't, leaking one open lock per directory level for the rest of
	 * the process's life (harmless no-op, ignored, if it already
	 * existed -- CreateDir() then returns NULL, nothing to unlock). */
	destLock = CreateDirNoReq(destDir);
	if (destLock)
		UnLock(destLock);
	if (wantInfos && top)
		MaybeCreateDrawerIcon(ctx, destDir);
	RecordDir(ctx, destDir, destLock != 0);

	srcLock = Lock(srcDir, ACCESS_READ);
	if (!srcLock) {
		lastCopyErr = IoErr();
		NILogPrintf("copyfiles (all) failed: cannot open source directory %s\n", (ULONG)srcDir);
		CopyFailed(ctx, srcDir);
		return;
	}

	fib = AllocMem(sizeof(struct FileInfoBlock), MEMF_CLEAR);
	if (!fib) {
		UnLock(srcLock);
		return;
	}

	if (Examine(srcLock, fib)) {
		while (!ctx->done && ExNext(srcLock, fib)) {
			char srcPath[NI_MAX_PATH], dstPath[NI_MAX_PATH];
			ULONG pos;
			STRPTR p;

			if (top && Deselected(fib->fib_FileName))
				continue;

			pos = 0;
			for (p = srcDir; *p && pos < NI_MAX_PATH - 1;) srcPath[pos++] = *p++;
			if (pos > 0 && srcPath[pos - 1] != ':' && srcPath[pos - 1] != '/' && pos < NI_MAX_PATH - 1)
				srcPath[pos++] = '/';
			for (p = fib->fib_FileName; *p && pos < NI_MAX_PATH - 1;) srcPath[pos++] = *p++;
			srcPath[pos] = '\0';

			pos = 0;
			for (p = destDir; *p && pos < NI_MAX_PATH - 1;) dstPath[pos++] = *p++;
			if (pos > 0 && dstPath[pos - 1] != ':' && dstPath[pos - 1] != '/' && pos < NI_MAX_PATH - 1)
				dstPath[pos++] = '/';
			for (p = fib->fib_FileName; *p && pos < NI_MAX_PATH - 1;) dstPath[pos++] = *p++;
			dstPath[pos] = '\0';

			if (fib->fib_DirEntryType > 0) {
				CopyAllFiles(ctx, (STRPTR)srcPath, (STRPTR)dstPath, wantInfos, FALSE);
			} else {
				ULONG size, checksum;
				LONG err;
				if (CopyFileReal((STRPTR)srcPath, (STRPTR)dstPath, &size, &checksum, &err))
					NI_RecordFile(ctx->session, (STRPTR)dstPath,
						IsSharedLocation((STRPTR)dstPath) ? NIF_SHARED : NIF_PRIVATE, size, checksum);
				else
					/* Silent before this -- a real "(all)" copy that
					 * failed partway through (e.g. destination full,
					 * source file vanished) gave zero indication
					 * anything was wrong, looking identical to success. */
					{ NILogPrintf("copyfiles failed: %s -> %s (DOS error %ld)\n", (ULONG)(STRPTR)srcPath, (ULONG)(STRPTR)dstPath, err);
					  CopyFailed(ctx, (STRPTR)srcPath); }
			}
		}
	}

	FreeMem(fib, sizeof(struct FileInfoBlock));
	UnLock(srcLock);
}

/* Copies srcPath's own accompanying "name.info" sidecar to
 * dstPath+".info", if one exists -- best-effort, silently does nothing
 * if there isn't one. Matches real Installer's own `(infos)` meaning
 * for a single-file copy ("copy icons along with other files"), as
 * distinct from MaybeCreateDrawerIcon's "manufacture a fresh DEFAULT
 * icon", which only makes sense for a directory that doesn't already
 * have one of its own. */
static VOID MaybeCopySidecarIcon(struct EvalCtx *ctx, STRPTR srcPath, STRPTR dstPath)
{
	char srcInfo[NI_MAX_PATH], dstInfo[NI_MAX_PATH];
	ULONG pos;
	STRPTR p;
	ULONG size, checksum;
	BPTR probe;

	pos = 0;
	for (p = srcPath; *p && pos < NI_MAX_PATH - 6; pos++) srcInfo[pos] = *p++;
	for (p = (STRPTR)".info"; *p; pos++) srcInfo[pos] = *p++;
	srcInfo[pos] = '\0';

	/* Genuinely no sidecar icon to copy is a normal, silent no-op (most
	 * files don't have one) -- but if one DOES exist and the copy still
	 * fails, that's worth saying out loud rather than repeating the
	 * exact silent-failure pattern already fixed elsewhere in this file
	 * (found via a real DiskSalv4 install where the program file itself
	 * copied fine but its real, confirmed-present .info never showed up,
	 * with zero indication anything had gone wrong). */
	probe = Lock((STRPTR)srcInfo, ACCESS_READ);
	if (!probe)
		return;
	UnLock(probe);

	pos = 0;
	for (p = dstPath; *p && pos < NI_MAX_PATH - 6; pos++) dstInfo[pos] = *p++;
	for (p = (STRPTR)".info"; *p; pos++) dstInfo[pos] = *p++;
	dstInfo[pos] = '\0';

	{
		LONG err;
		if (CopyFileReal((STRPTR)srcInfo, (STRPTR)dstInfo, &size, &checksum, &err))
			NI_RecordFile(ctx->session, (STRPTR)dstInfo,
				IsSharedLocation((STRPTR)dstInfo) ? NIF_SHARED : NIF_PRIVATE, size, checksum);
		else
			NILogPrintf("copyfiles failed to copy icon: %s -> %s (DOS error %ld)\n", (ULONG)(STRPTR)srcInfo, (ULONG)(STRPTR)dstInfo, err);
	}
}

/* Real Installer.guide: "`pattern' - indicates that files/directories
 * from the source dir matching a pattern should be copied" (with
 * `files` restricting matches to files only, not subdirectories) --
 * `source` here is a DIRECTORY to search, not the file itself, matching
 * `all`'s directory-source handling but filtered by a real AmigaDOS
 * wildcard pattern (ParsePatternNoCase/MatchPatternNoCase -- the same
 * engine Lock()-based tools use) instead of copying everything. Found
 * necessary via a real script (DiskSalv4's own Install) using
 * `(copyfiles (source inputdir) (dest outputdir) (pattern "DiskSalv")
 * (files))` to pick its own program file out of its archive's top-level
 * directory -- previously this fell into the single-file branch and
 * tried (and failed) to open the whole source DIRECTORY as if it were
 * one file. A matched subdirectory is copied whole (via CopyAllFiles),
 * matching the guide's "by default...match and copy subdirectories". */
static VOID CopyPatternMatch(struct EvalCtx *ctx, STRPTR srcDir, STRPTR destDir, STRPTR pattern, BOOL filesOnly, BOOL wantInfos)
{
	BPTR srcLock, destLock;
	struct FileInfoBlock *fib;
	char patBuf[160];

	if (ParsePatternNoCase(pattern, (UBYTE *)patBuf, sizeof(patBuf)) < 0)
		return;

	destLock = CreateDirNoReq(destDir);
	if (destLock)
		UnLock(destLock);
	if (wantInfos)
		MaybeCreateDrawerIcon(ctx, destDir);
	RecordDir(ctx, destDir, destLock != 0);

	srcLock = Lock(srcDir, ACCESS_READ);
	if (!srcLock) {
		lastCopyErr = IoErr();
		NILogPrintf("copyfiles (pattern) failed: cannot open source directory %s\n", (ULONG)srcDir);
		CopyFailed(ctx, srcDir);
		return;
	}

	fib = AllocMem(sizeof(struct FileInfoBlock), MEMF_CLEAR);
	if (!fib) {
		UnLock(srcLock);
		return;
	}

	if (Examine(srcLock, fib)) {
		while (!ctx->done && ExNext(srcLock, fib)) {
			BOOL isDir = fib->fib_DirEntryType > 0;
			char srcPath[NI_MAX_PATH], dstPath[NI_MAX_PATH];
			ULONG pos;
			STRPTR p;

			if (filesOnly && isDir)
				continue;
			if (!MatchPatternNoCase((STRPTR)patBuf, fib->fib_FileName))
				continue;
			if (Deselected(fib->fib_FileName))
				continue;

			pos = 0;
			for (p = srcDir; *p && pos < NI_MAX_PATH - 1;) srcPath[pos++] = *p++;
			if (pos > 0 && srcPath[pos - 1] != ':' && srcPath[pos - 1] != '/' && pos < NI_MAX_PATH - 1)
				srcPath[pos++] = '/';
			for (p = fib->fib_FileName; *p && pos < NI_MAX_PATH - 1;) srcPath[pos++] = *p++;
			srcPath[pos] = '\0';

			pos = 0;
			for (p = destDir; *p && pos < NI_MAX_PATH - 1;) dstPath[pos++] = *p++;
			if (pos > 0 && dstPath[pos - 1] != ':' && dstPath[pos - 1] != '/' && pos < NI_MAX_PATH - 1)
				dstPath[pos++] = '/';
			for (p = fib->fib_FileName; *p && pos < NI_MAX_PATH - 1;) dstPath[pos++] = *p++;
			dstPath[pos] = '\0';

			if (isDir) {
				CopyAllFiles(ctx, (STRPTR)srcPath, (STRPTR)dstPath, wantInfos, FALSE);
				if (wantInfos)
					MaybeCopySidecarIcon(ctx, (STRPTR)srcPath, (STRPTR)dstPath);
			} else {
				ULONG size, checksum;
				LONG err;
				if (CopyFileReal((STRPTR)srcPath, (STRPTR)dstPath, &size, &checksum, &err)) {
					/* MaybeCopySidecarIcon still runs BEFORE NI_RecordFile
					 * here (harmless either order now, but no reason to
					 * change working code): the actual root cause behind
					 * the original "NI_RecordFile corrupts a stack buffer"
					 * bug this reordering was found for has since been
					 * fixed directly at the source -- see niapi_stubs.s's
					 * header comment (the CLI-side LVO call stubs were
					 * clobbering callee-saved a2/d2 without saving them). */
					if (wantInfos)
						MaybeCopySidecarIcon(ctx, (STRPTR)srcPath, (STRPTR)dstPath);
					NI_RecordFile(ctx->session, (STRPTR)dstPath,
						IsSharedLocation((STRPTR)dstPath) ? NIF_SHARED : NIF_PRIVATE, size, checksum);
				} else {
					/* Silent before this -- a real script's pattern-match
					 * copy that failed to actually place its file gave
					 * zero indication anything was wrong (found via a
					 * real DiskSalv4 run that reported no errors at all
					 * yet never actually copied the program). */
					{ NILogPrintf("copyfiles failed: %s -> %s (DOS error %ld)\n", (ULONG)(STRPTR)srcPath, (ULONG)(STRPTR)dstPath, err);
					  CopyFailed(ctx, (STRPTR)srcPath); }
				}
			}
		}
	}

	FreeMem(fib, sizeof(struct FileInfoBlock));
	UnLock(srcLock);
}

/* Per the real, public Installer.guide: `confirm' is documented on
 * copyfiles/copylib (and many other primitives) as "if this option is
 * present, user will be prompted to confirm the operation, otherwise
 * the modification proceeds silently." Found live via a real
 * ToolManager install: its `(copylib ... (confirm))' for
 * toolmanager.library and `(copyfiles ... (confirm))' for the
 * preferences editor both copied completely silently, while real
 * Installer (as Expert) showed a "Proceed with Copy / Skip This Part /
 * Abort Install" page for each. `(confirm)' alone means expert only,
 * `(confirm average)' includes Intermediate users (ConfirmWanted).
 * Returns TRUE to proceed with the copy, FALSE to skip it -- for an
 * Abort, ctx->done/ctx->success are set directly (same convention as
 * every other Abort gadget in this codebase), so the caller only needs
 * to bail out on FALSE, not distinguish Abort from Skip itself. */
static UBYTE UpperC(char c) { return (UBYTE)((c >= 'a' && c <= 'z') ? c - 32 : c); }

/* Total size of what (all)/(pattern) is going to copy, for the progress bar.
 * With list set, also notes the entries for the confirmation page. */
static ULONG ScanSource(STRPTR dir, STRPTR pattern, BOOL filesOnly, BOOL list)
{
	struct FileInfoBlock *fib = AllocMem(sizeof(struct FileInfoBlock), MEMF_CLEAR);
	APTR saved;
	BPTR lock;
	ULONG total = 0;
	char pat[160];

	if (!fib)
		return 0;
	if (pattern && ParsePatternNoCase(pattern, (UBYTE *)pat, sizeof(pat)) < 0)
		pattern = NULL;
	SuppressVolumeRequests(&saved);
	lock = Lock(dir, ACCESS_READ);
	if (lock) {
		if (Examine(lock, fib))
			while (ExNext(lock, fib)) {
				STRPTR name = fib->fib_FileName;
				BOOL isDir = fib->fib_DirEntryType > 0;
				if ((filesOnly && isDir) || (pattern && !MatchPatternNoCase((STRPTR)pat, name)))
					continue;
				if (list && pickCount < PICK_MAX) {
					UWORD at = pickCount++, k;
					/* keep them sorted */
					while (at > 0) {
						STRPTR a = (STRPTR)pickName[at - 1], b = name;
						while (*a && UpperC(*a) == UpperC(*b)) { a++; b++; }
						if (UpperC(*a) <= UpperC(*b)) break;
						CopyMem(pickName[at - 1], pickName[at], sizeof(pickName[0]));
						at--;
					}
					for (k = 0; name[k] && k < sizeof(pickName[0]) - 1; k++) pickName[at][k] = name[k];
					pickName[at][k] = '\0';
					pickOn[pickCount - 1] = TRUE;
				}
				if (!list && isDir) {
					char sub[NI_MAX_PATH];
					ULONG k;
					for (k = 0; dir[k] && k < sizeof(sub) - 1; k++) sub[k] = dir[k];
					sub[k] = '\0';
					if (AddPart((STRPTR)sub, name, sizeof(sub)))
						total += ScanSource((STRPTR)sub, NULL, FALSE, FALSE);
				} else if (!isDir)
					total += (ULONG)fib->fib_Size;
			}
		UnLock(lock);
	}
	RestoreVolumeRequests(saved);
	FreeMem(fib, sizeof(struct FileInfoBlock));
	return total;
}

static ULONG AddStr(char *out, ULONG pos, ULONG size, STRPTR s)
{
	while (*s && pos < size - 1) out[pos++] = *s++;
	out[pos] = '\0';
	return pos;
}

static ULONG AddVersion(struct EvalCtx *ctx, char *out, ULONG pos, ULONG size, LONG v)
{
	pos = AddStr(out, pos, size, FormatNumber(ctx->arena, (LONG)((ULONG)v >> 16)));
	pos = AddStr(out, pos, size, (STRPTR)".");
	return AddStr(out, pos, size, FormatNumber(ctx->arena, v & 0xFFFF));
}

/* The confirmation in the installation window; *dest is changed if the user
 * picked another drawer.  Returns like ConfirmCopyOp(). */
static BOOL ConfirmInWindow(struct EvalCtx *ctx, struct SExpr *call, STRPTR prompt, BOOL lib,
	STRPTR src, STRPTR newname, STRPTR *dest)
{
	STRPTR help = FindKeywordArg(ctx, call, (STRPTR)"help");
	LONG r;

	if (lib) {
		char *text = ArenaAlloc(ctx->arena, 1400);
		char inst[NI_MAX_PATH];
		ULONG n;
		LONG v;
		if (!text)
			return TRUE;
		n = AddStr(text, 0, 1000, prompt);
		n = AddStr(text, n, 1400, (STRPTR)"\n\nVersion to install: ");
		n = AddVersion(ctx, text, n, 1400, GetFileVersionFromDisk(src));
		AddStr(inst, 0, sizeof(inst), *dest);
		AddPart((STRPTR)inst, newname ? newname : FilePart(src), sizeof(inst));
		v = GetFileVersionFromDisk((STRPTR)inst);
		if (v) {
			n = AddStr(text, n, 1400, (STRPTR)"\nVersion currently installed: ");
			n = AddVersion(ctx, text, n, 1400, v);
		} else
			n = AddStr(text, n, 1400, (STRPTR)"\nThere is no currently installed version.");
		n = AddStr(text, n, 1400, (STRPTR)"\n\nDestination Drawer to Copy to:\n");
		AddStr(text, n, 1400, *dest);
		r = UI_Confirm((STRPTR)text, help, (STRPTR)"Proceed with Copy");
	} else {
		STRPTR names[PICK_MAX];
		UBYTE one = TRUE;
		char *path = ArenaAlloc(ctx->arena, NI_MAX_PATH);
		UWORD i;
		if (!path)
			return TRUE;
		AddStr(path, 0, NI_MAX_PATH, *dest);
		if (FindFlag(call, (STRPTR)"all") || FindKeywordArg(ctx, call, (STRPTR)"pattern")) {
			ScanSource(src, FindFlag(call, (STRPTR)"all") ? NULL : FindKeywordArg(ctx, call, (STRPTR)"pattern"),
				FindFlag(call, (STRPTR)"files"), TRUE);
			for (i = 0; i < pickCount; i++) names[i] = (STRPTR)pickName[i];
			r = UI_ConfirmCopy(prompt, help, names, pickOn, pickCount, path, NI_MAX_PATH);
		} else {
			names[0] = src;
			r = UI_ConfirmCopy(prompt, help, names, &one, 1, path, NI_MAX_PATH);
			if (r == UI_OK && !one)
				r = UI_SKIP;
		}
		if (r == UI_OK)
			*dest = (STRPTR)path;
	}
	NILogOnly("[confirm] %s -> %s\n", (ULONG)prompt,
		(ULONG)(STRPTR)(r == UI_ABORT ? "Abort" : r == UI_SKIP ? "Skip" : "Proceed"));
	if (r == UI_ABORT)
		AbortByUser(ctx);
	return r == UI_OK || r == UI_FAILED;
}

static BOOL SourceExists(STRPTR src)
{
	APTR saved;
	BPTR lock;
	SuppressVolumeRequests(&saved);
	lock = Lock(src, ACCESS_READ);
	if (lock) UnLock(lock);
	RestoreVolumeRequests(saved);
	return lock != 0;
}

static BOOL copyAsked;      /* the user said yes to this copy on a confirmation page */

static BOOL ConfirmCopyOp(struct EvalCtx *ctx, struct SExpr *call, BOOL lib,
	STRPTR src, STRPTR newname, STRPTR *dest)
{
	STRPTR prompt;
	struct Library *IntuitionBase;
	struct EasyStruct es;
	char wrapped[1024];
	LONG gadget;

	copyAsked = FALSE;
	if (!ConfirmWanted(ctx, call))
		return TRUE;
	/* Confirmed live against real Installer 4.33: a `(confirm)`-gated
	 * copy called from inside a `foreach` loop body (e.g. MUI's
	 * P_COPYDIR -> one P_COPYFILE/copylib call per matched file) does
	 * NOT prompt per iteration even in Expert mode, while the identical
	 * confirm expression on a directly-called, non-looped copy (the
	 * main engine/docs) DOES prompt -- see EvalCtx's foreachDepth
	 * comment (eval.h). Without this, a class-library directory with
	 * 40+ files produced 40+ near-identical "Copying X..." popups in a
	 * row, which real Installer simply never does. */
	if (ctx->foreachDepth > 0)
		return TRUE;
	prompt = FindKeywordArg(ctx, call, (STRPTR)"prompt");
	if (!prompt)
		return TRUE;
	/* nothing to ask about if it is not there: the copy reports that */
	if (UI_IsOpen() && !SourceExists(src))
		return TRUE;
	if (UI_IsOpen()) {
		copyAsked = ConfirmInWindow(ctx, call, prompt, lib, src, newname, dest);
		return copyAsked;
	}

	IntuitionBase = OpenLibrary((STRPTR)"intuition.library", 37);
	if (!IntuitionBase)
		return TRUE;

	WordWrap(prompt, wrapped, sizeof(wrapped));

	es.es_StructSize = sizeof(struct EasyStruct);
	es.es_Flags = 0;
	es.es_Title = (STRPTR)"NewInstall";
	es.es_TextFormat = (STRPTR)wrapped;
	es.es_GadgetFormat = (STRPTR)"Proceed|Skip This Part|Abort";

	/* EasyRequestArgs numbers the LAST gadget 0 and every other gadget
	 * left-to-right starting at 1 (confirmed empirically live -- see
	 * askbool's own comment in this file) -- so 0 == Abort, 1 ==
	 * Proceed, 2 == Skip This Part. */
	gadget = EasyRequestArgs(NULL, &es, NULL, NULL);
	CloseLibrary(IntuitionBase);

	if (gadget == 0) {
		ctx->done = TRUE;
		ctx->success = FALSE;
		return FALSE;
	}
	copyAsked = gadget == 1;
	return copyAsked;
}

static ULONG FileSize(STRPTR path)
{
	LONG n = 0;
	BPTR fh;
	APTR saved;
	if (!UI_IsOpen())
		return 0;
	SuppressVolumeRequests(&saved);
	fh = Open(path, MODE_OLDFILE);
	if (fh) {
		Seek(fh, 0, OFFSET_END);
		n = Seek(fh, 0, OFFSET_BEGINNING);
		Close(fh);
	}
	RestoreVolumeRequests(saved);
	return n > 0 ? (ULONG)n : 0;
}

STRPTR PrimCopyfiles(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR src = FindKeywordArg(ctx, call, (STRPTR)"source");
	STRPTR destDir = FindKeywordArg(ctx, call, (STRPTR)"dest");
	STRPTR newname = FindKeywordArg(ctx, call, (STRPTR)"newname");
	STRPTR pattern = FindKeywordArg(ctx, call, (STRPTR)"pattern");
	BOOL wantInfos = FindFlag(call, (STRPTR)"infos");
	STRPTR dst;
	ULONG size, checksum;

	if (!src || !destDir) {
		ctx->lastFailed = TRUE;
		return (STRPTR)"";
	}
	if (!VolumeExists(destDir)) {
		NILogPrintf("copyfiles failed: %s does not exist (volume not mounted)\n", (ULONG)destDir);
		ctx->copyNoFail = CopyIsNoFail(call);
		CopyFailed(ctx, destDir);
		return (STRPTR)"";
	}
	pickCount = 0;
	if (!ConfirmCopyOp(ctx, call, FALSE, src, newname, &destDir)) {
		ctx->lastFailed = FALSE;
		return destDir;
	}
	if (Pretending(ctx, call)) {
		ctx->lastFailed = FALSE;
		return destDir;
	}
	MaybeNoteNoSubfolder(ctx, destDir);
	ctx->copyNoFail = CopyIsNoFail(call);

	if (FindFlag(call, (STRPTR)"all")) {
		ctx->lastFailed = FALSE;
		if (UI_IsOpen()) UI_CopyBegin(ScanSource(src, NULL, FALSE, FALSE));
		CopyAllFiles(ctx, src, destDir, wantInfos, TRUE);
		UI_CopyEnd();
		return destDir;
	}

	if (pattern) {
		ctx->lastFailed = FALSE;
		if (UI_IsOpen()) UI_CopyBegin(ScanSource(src, pattern, FindFlag(call, (STRPTR)"files"), FALSE));
		CopyPatternMatch(ctx, src, destDir, pattern, FindFlag(call, (STRPTR)"files"), wantInfos);
		UI_CopyEnd();
		return destDir;
	}

	dst = ResolveDestPath(ctx, destDir, src, newname, wantInfos);

	{
		LONG err;
		BOOL copied;
		UI_CopyBegin(FileSize(src));
		copied = CopyFileReal(src, dst, &size, &checksum, &err);
		UI_CopyEnd();
		if (!copied) {
			NILogPrintf("copyfiles failed: %s -> %s (DOS error %ld)\n", (ULONG)src, (ULONG)dst, err);
			CopyFailed(ctx, src);
			return (STRPTR)"";
		}
	}

	/* `(infos)` on this single-file path previously only ever affected a
	 * freshly-created DEST DIRECTORY's own icon (ResolveDestPath's
	 * MaybeCreateDrawerIcon call) -- the source FILE's own sidecar
	 * ".info" was never copied at all here, unlike the (all)/(pattern)
	 * branches (CopyAllFiles/CopyPatternMatch), which already call
	 * MaybeCopySidecarIcon correctly. Found live via a real ToolManager
	 * install: `(copyfiles (source "/WBStartup/ToolManager") (dest
	 * "SYS:WBStartup") (infos) ...)` copied the starter binary but never
	 * its icon, which SYS:WBStartup's own auto-launch-at-boot scan
	 * requires to even recognize it as a startup item -- a real,
	 * user-visible breakage ("no icon"), not just cosmetic. */
	if (wantInfos)
		MaybeCopySidecarIcon(ctx, src, dst);

	ctx->lastFailed = FALSE;
	NI_RecordFile(ctx->session, dst, IsSharedLocation(dst) ? NIF_SHARED : NIF_PRIVATE, size, checksum);
	return dst;
}

STRPTR PrimCopylib(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR src = FindKeywordArg(ctx, call, (STRPTR)"source");
	STRPTR destDir = FindKeywordArg(ctx, call, (STRPTR)"dest");
	STRPTR newname = FindKeywordArg(ctx, call, (STRPTR)"newname");
	STRPTR dst;
	ULONG size, checksum;
	LONG dstVer;

	if (!src || !destDir) {
		ctx->lastFailed = TRUE;
		return (STRPTR)"";
	}
	if (!VolumeExists(destDir)) {
		NILogPrintf("copylib failed: %s does not exist (volume not mounted)\n", (ULONG)destDir);
		ctx->copyNoFail = CopyIsNoFail(call);
		CopyFailed(ctx, destDir);
		return (STRPTR)"";
	}
	/* the same version is there already: nothing to ask, nothing to do */
	dst = ArenaAlloc(ctx->arena, NI_MAX_PATH);
	if (dst) {
		AddStr((char *)dst, 0, NI_MAX_PATH, destDir);
		AddPart(dst, newname ? newname : FilePart(src), NI_MAX_PATH);
		dstVer = GetFileVersionFromDisk(dst);
		if (dstVer != 0 && dstVer == GetFileVersionFromDisk(src)) {
			ctx->lastFailed = FALSE;
			return dst;
		}
	}
	pickCount = 0;
	if (!ConfirmCopyOp(ctx, call, TRUE, src, newname, &destDir)) {
		ctx->lastFailed = FALSE;
		return destDir;
	}
	if (Pretending(ctx, call)) {
		ctx->lastFailed = FALSE;
		return destDir;
	}
	MaybeNoteNoSubfolder(ctx, destDir);
	ctx->copyNoFail = CopyIsNoFail(call);
	dst = ResolveDestPath(ctx, destDir, src, newname, FALSE);

	/* Real Installer.guide: "Copies one file using version checking;
	 * i.e., it only overwrites an existing file if the new file has a
	 * higher version/revision number." Someone who saw both versions on
	 * the confirmation page and went ahead gets the older one, though. A
	 * skip isn't a failure -- the existing file is untouched, so nothing
	 * is recorded for it (this package didn't install it). */
	dstVer = GetFileVersionFromDisk(dst);
	if (!copyAsked && dstVer != 0 && dstVer >= GetFileVersionFromDisk(src)) {
		ctx->lastFailed = FALSE;
		return dst;
	}

	{
		LONG err;
		BOOL copied;
		UI_CopyBegin(FileSize(src));
		copied = CopyFileReal(src, dst, &size, &checksum, &err);
		UI_CopyEnd();
		if (!copied) {
			NILogPrintf("copylib failed: %s -> %s (DOS error %ld)\n", (ULONG)src, (ULONG)dst, err);
			CopyFailed(ctx, src);
			return (STRPTR)"";
		}
	}

	if (FindFlag(call, (STRPTR)"infos"))
		MaybeCopySidecarIcon(ctx, src, dst);

	ctx->lastFailed = FALSE;
	/* Always shared: a library is inherently a candidate for other
	 * packages to depend on too, regardless of destination heuristics. */
	NI_RecordFile(ctx->session, dst, NIF_SHARED, size, checksum);
	return dst;
}

STRPTR PrimRename(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR oldPath = FindKeywordArg(ctx, call, (STRPTR)"oldname");
	STRPTR newPath = FindKeywordArg(ctx, call, (STRPTR)"newname");

	if (!oldPath || !newPath) {
		ctx->lastFailed = TRUE;
		return (STRPTR)"";
	}

	if (!Rename(oldPath, newPath)) {
		NILogPrintf("rename failed: %s -> %s\n", (ULONG)oldPath, (ULONG)newPath);
		ctx->lastFailed = TRUE;
		return (STRPTR)"";
	}
	ctx->lastFailed = FALSE;

	/* Recorded as a fresh entry at the new path -- this interpreter
	 * doesn't try to retroactively relabel a prior ENTRY at oldPath
	 * (which may well belong to an earlier, already-committed package
	 * anyway), see this file's top comment. */
	NI_RecordFile(ctx->session, newPath, IsSharedLocation(newPath) ? NIF_SHARED : NIF_PRIVATE, 0, 0);
	return newPath;
}

STRPTR PrimDelete(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR path;

	if (call->nchild < 2) {
		ctx->lastFailed = TRUE;
		return (STRPTR)"";
	}
	path = Eval(ctx, call->u.children[1]);

	if (!DeleteFile(path)) {
		ctx->lastFailed = TRUE;
		return (STRPTR)"";
	}
	ctx->lastFailed = FALSE;
	return path;
}

/* Per the real, public Installer.guide's "s_textfile" node, the
 * parameter that actually carries the content to write is `append'
 * ("a string to be appended to the new text file") -- there is NO
 * `data' parameter documented anywhere in the real spec at all. This
 * previously looked for `data' exclusively, which no real script
 * anywhere in this project's corpus ever passes -- both ClassAct2Demo's
 * own `(textfile (dest "ENVARC:ClassAct/ClassAct") (append ""))` and
 * ToolManager's own `(textfile (dest ...) (append @each-name) (safe))`
 * use the real `append' keyword, so `data' was always NULL and this
 * primitive silently failed (`ctx->lastFailed = TRUE', file never even
 * created) on every real-world call, unnoticed until ToolManager's own
 * language-choice ENV: variable roundtrip made the failure's effects
 * visible several steps downstream (a copy step trying to open
 * "/Help/ToolManager.guide" instead of "/Help/english/ToolManager.guide",
 * DOS error 205). `append' is optional per the spec (an omitted one
 * still creates an empty file, matching ClassAct2Demo's own `(append
 * "")` producing an empty marker file) -- only `dest' is truly
 * required. */
STRPTR PrimTextfile(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR dst = FindKeywordArg(ctx, call, (STRPTR)"dest");
	STRPTR data = FindKeywordArg(ctx, call, (STRPTR)"append");
	BPTR fh;
	ULONG size = 0, checksum = 0;
	STRPTR p;

	if (!dst) {
		ctx->lastFailed = TRUE;
		return (STRPTR)"";
	}
	if (!data)
		data = (STRPTR)"";

	fh = Open(dst, MODE_NEWFILE);
	if (!fh) {
		NILogPrintf("textfile failed: %s\n", (ULONG)dst);
		ctx->lastFailed = TRUE;
		return (STRPTR)"";
	}
	for (p = data; *p; p++)
		size++;
	Write(fh, data, size);
	Close(fh);

	for (p = data; *p; p++)
		checksum = ((checksum << 1) | (checksum >> 31)) ^ (UBYTE)*p;

	ctx->lastFailed = FALSE;
	NI_RecordFile(ctx->session, dst, IsSharedLocation(dst) ? NIF_SHARED : NIF_PRIVATE, size, checksum);
	return dst;
}

/* (protect <file> [<flags string>] [<decimal mask>] [(safe)]) -- per
 * the guide's "s_protect" node. One positional argument = GET: returns
 * the file's protection mask as a number (DOS convention: 1 in the
 * lower rwed bits means the flag is CLEARED/denied, 1 in hspa means
 * set), or -1 on failure. A second positional argument = SET: either a
 * numeric mask written verbatim, or a "+rgr -wgw +e -dgd"-style string
 * editing individual flags relative to the file's current mask ('g'/
 * 'o' switch the following rwed flags to the group/other bit sets,
 * where a 1 bit means GRANTED, per dos/dos.h's FIBF_GRP_ and FIBF_OTR_
 * constants). Setting returns 1 on success, 0 on failure. `(safe)`
 * relates to real
 * Installer's PRETEND mode, which this interpreter doesn't implement
 * (nothing is ever pretended), so it's accepted and ignored. */
STRPTR PrimProtect(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR file;
	struct SExpr *valExpr = NULL;
	UWORD i;
	APTR savedWindowPtr;

	if (call->nchild < 2) {
		ctx->lastFailed = TRUE;
		return (STRPTR)"-1";
	}
	file = Eval(ctx, call->u.children[1]);

	for (i = 2; i < call->nchild; i++) {
		struct SExpr *c = call->u.children[i];
		if (c->type == SX_LIST && c->nchild >= 1 &&
		    c->u.children[0]->type == SX_SYMBOL &&
		    StrEqCI(c->u.children[0]->u.text, (STRPTR)"safe"))
			continue;
		valExpr = c;
		break;
	}

	if (!valExpr) {
		/* GET form */
		BPTR lock;
		LONG prot = -1;
		SuppressVolumeRequests(&savedWindowPtr);
		lock = Lock(file, ACCESS_READ);
		if (lock) {
			struct FileInfoBlock *fib = AllocMem(sizeof(struct FileInfoBlock), MEMF_CLEAR);
			if (fib) {
				if (Examine(lock, fib))
					prot = (LONG)fib->fib_Protection;
				FreeMem(fib, sizeof(struct FileInfoBlock));
			}
			UnLock(lock);
		}
		RestoreVolumeRequests(savedWindowPtr);
		if (prot == -1)
			ctx->lastFailed = TRUE;
		return FormatNumber(ctx->arena, prot);
	}

	{
		STRPTR val = Eval(ctx, valExpr);
		LONG mask = 0;
		BOOL numeric;
		STRPTR p = val;

		if (*p == '-')
			p++;
		numeric = (*p != '\0');
		for (; *p; p++) {
			if (*p < '0' || *p > '9') {
				numeric = FALSE;
				break;
			}
		}

		if (numeric) {
			STRPTR q = val;
			BOOL neg = FALSE;
			if (*q == '-') { neg = TRUE; q++; }
			while (*q)
				mask = mask * 10 + (*q++ - '0');
			if (neg)
				mask = -mask;
		} else {
			/* String form: edit relative to the current mask. */
			BPTR lock;
			LONG op = 1;      /* 1 = '+', 0 = '-' */
			LONG who = 0;     /* 0 = owner, 1 = group, 2 = other */
			SuppressVolumeRequests(&savedWindowPtr);
			lock = Lock(file, ACCESS_READ);
			if (lock) {
				struct FileInfoBlock *fib = AllocMem(sizeof(struct FileInfoBlock), MEMF_CLEAR);
				if (fib) {
					if (Examine(lock, fib))
						mask = (LONG)fib->fib_Protection;
					FreeMem(fib, sizeof(struct FileInfoBlock));
				}
				UnLock(lock);
			}
			RestoreVolumeRequests(savedWindowPtr);

			for (p = val; *p; p++) {
				char c = *p;
				LONG bit = -1;
				if (c == '+') { op = 1; who = 0; continue; }
				if (c == '-') { op = 0; who = 0; continue; }
				if (c == 'g' || c == 'G') { who = 1; continue; }
				if (c == 'o' || c == 'O') { who = 2; continue; }
				if (c == ' ' || c == '\t') continue;

				if (c == 'h' || c == 'H') bit = 7; /* 'h' bit -- this NDK's dos.h has no name for bit 7 (the guide itself calls its meaning undefined) */
				else if (c == 's' || c == 'S') bit = FIBB_SCRIPT;
				else if (c == 'p' || c == 'P') bit = FIBB_PURE;
				else if (c == 'a' || c == 'A') bit = FIBB_ARCHIVE;
				if (bit >= 0) {
					/* hspa: set bit = flag on, owner only */
					if (op) mask |= (1L << bit); else mask &= ~(1L << bit);
					continue;
				}

				if (c == 'r' || c == 'R') bit = FIBB_READ;
				else if (c == 'w' || c == 'W') bit = FIBB_WRITE;
				else if (c == 'e' || c == 'E') bit = FIBB_EXECUTE;
				else if (c == 'd' || c == 'D') bit = FIBB_DELETE;
				if (bit < 0)
					continue;
				if (who == 1)
					bit = FIBB_GRP_DELETE + (bit - FIBB_DELETE);
				else if (who == 2)
					bit = FIBB_OTR_DELETE + (bit - FIBB_DELETE);
				/* owner rwed: set bit = DENIED; group/other: set = granted */
				if ((who == 0 && !op) || (who != 0 && op))
					mask |= (1L << bit);
				else
					mask &= ~(1L << bit);
			}
		}

		SuppressVolumeRequests(&savedWindowPtr);
		{
			BOOL ok = SetProtection(file, (ULONG)mask) ? TRUE : FALSE;
			RestoreVolumeRequests(savedWindowPtr);
			if (!ok)
				ctx->lastFailed = TRUE;
			return (STRPTR)(ok ? "1" : "0");
		}
	}
}
