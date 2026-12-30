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
 *   - No in-string $var interpolation (see lexer.c's top comment).
 *   - What delete removes is not kept, so uninstalling cannot bring it back.
 *     A file that is overwritten is (NI_SaveReplaced).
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
#include "../lib/filecopy.h"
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
	if (!created && FullName(path, full, sizeof(full)))
		created = UI_MadeDrawer((STRPTR)full);
	if (created) {
		NI_DrawerMade(ctx->session, path);
	} else {
		if (FullName(path, full, sizeof(full))) {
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

/* (optional ...), (delopts ...) and (noposition) of the current statement.
 * The words may be written with or without quotes. */
#define OPT_NOFAIL     1
#define OPT_OKNODELETE 2
#define OPT_FORCE      4
#define OPT_ASKUSER    8
#define OPT_NOPOSITION 16

static ULONG ReadOptions(struct EvalCtx *ctx, struct SExpr *call)
{
	static STRPTR words[] = { (STRPTR)"nofail", (STRPTR)"oknodelete", (STRPTR)"force", (STRPTR)"askuser" };
	ULONG opts = FindFlag(call, (STRPTR)"nofail") ? OPT_NOFAIL : 0;
	UWORD pass, i, j, k;

	for (pass = 0; pass < 2; pass++)
		for (i = 1; i < call->nchild; i++) {
			struct SExpr *c = call->u.children[i];
			if (c->type != SX_LIST || c->nchild < 1 || c->u.children[0]->type != SX_SYMBOL ||
			    !StrEqCI(c->u.children[0]->u.text, pass ? (STRPTR)"delopts" : (STRPTR)"optional"))
				continue;
			for (j = 1; j < c->nchild; j++) {
				struct SExpr *w = c->u.children[j];
				STRPTR t = w->type == SX_SYMBOL ? w->u.text : Eval(ctx, w);
				for (k = 0; k < 4; k++)
					if (StrEqCI(t, words[k])) {
						if (pass) opts &= ~(1UL << k); else opts |= 1UL << k;
					}
			}
		}
	if (FindFlag(call, (STRPTR)"noposition")) opts |= OPT_NOPOSITION;
	return opts;
}

static BOOL IsProtectedErr(LONG err)
{
	return err == ERROR_DELETE_PROTECTED || err == ERROR_WRITE_PROTECTED;
}

/* path is protected: may it be replaced or deleted all the same? */
static BOOL MayUnprotect(struct EvalCtx *ctx, ULONG opts, STRPTR path, STRPTR question)
{
	if ((opts & OPT_ASKUSER) && UI_IsOpen() && EnvGet(ctx->env, (STRPTR)"@user-level")[0] != '0') {
		char text[NI_MAX_PATH + 80];
		ULONG n = 0;
		STRPTR p;
		BOOL yes;
		text[n++] = '"';
		for (p = path; *p && n < NI_MAX_PATH; ) text[n++] = *p++;
		for (p = (STRPTR)"\" is protected.\n\n"; *p; ) text[n++] = *p++;
		for (p = question; *p && n < sizeof(text) - 1; ) text[n++] = *p++;
		text[n] = '\0';
		yes = UI_YesNo((STRPTR)"Please note...", (STRPTR)text);
		NILogOnly("[protected] %s -> %s\n", (ULONG)path, (ULONG)(STRPTR)(yes ? "Yes" : "No"));
		return yes;
	}
	return (opts & OPT_FORCE) != 0;
}

/* Copies one file as Installer 43.3 does: contents, protection bits (without
 * the archive bit), comment and date.  Returns 0 or the DOS error.  *record is
 * FALSE if the new file must not be recorded, see NI_SaveReplaced(). */
static LONG CopyFileReal(struct EvalCtx *ctx, STRPTR src, STRPTR dst, ULONG opts,
	ULONG *sizeOut, ULONG *checksumOut, BOOL *record)
{
	BPTR in, out;
	UBYTE *buf;
	LONG n, err = 0;
	ULONG total = 0, sum = 0;
	APTR savedWindowPtr;

	*record = TRUE;
	SuppressVolumeRequests(&savedWindowPtr);

	in = Open(src, MODE_OLDFILE);
	if (!in) {
		err = IoErr();
		RestoreVolumeRequests(savedWindowPtr);
		return err ? err : ERROR_OBJECT_NOT_FOUND;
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

	if (NI_SaveReplaced(ctx->session, dst) == NI_REPLACE_FAILED) {
		NILogPrintf("No copy could be kept of the old %s: it stays when this is uninstalled.\n", (ULONG)dst);
		*record = FALSE;
	}
	out = Open(dst, MODE_NEWFILE);
	if (!out && IsProtectedErr(err = IoErr()) &&
	    MayUnprotect(ctx, opts, dst, (STRPTR)"Replace it?") && SetProtection(dst, 0))
		out = Open(dst, MODE_NEWFILE);
	if (!out) {
		if (!err) err = IoErr();
		Close(in);
		RestoreVolumeRequests(savedWindowPtr);
		return err ? err : ERROR_OBJECT_NOT_FOUND;
	}
	err = 0;

	buf = AllocMem(COPY_BUF_SIZE, MEMF_ANY);
	if (!buf) {
		Close(in);
		Close(out);
		RestoreVolumeRequests(savedWindowPtr);
		return ERROR_NO_FREE_STORE;
	}

	while ((n = Read(in, buf, COPY_BUF_SIZE)) > 0) {
		LONG i;
		/* (noposition): the X and Y in an icon become NO_ICON_POSITION */
		if (total == 0 && (opts & OPT_NOPOSITION) && n >= 78 && buf[0] == 0xE3 && buf[1] == 0x10)
			for (i = 58; i < 66; i++) buf[i] = (i & 3) == 2 ? 0x80 : 0;
		if (Write(out, buf, n) != n) {
			err = IoErr();
			break;
		}
		total += (ULONG)n;
		for (i = 0; i < n; i++)
			sum = ((sum << 1) | (sum >> 31)) ^ buf[i]; /* simple rotating checksum, not a real CRC */
		if (!UI_CopyTick((ULONG)n)) {
			err = ERROR_BREAK;
			break;
		}
	}
	if (n < 0) {
		err = IoErr();
		if (!err) err = ERROR_SEEK_ERROR;
	}

	FreeMem(buf, COPY_BUF_SIZE);
	Close(in);
	if (!Close(out) && !err) err = IoErr();
	if (err)
		DeleteFile(dst);           /* half a file, and not on record */
	else
		FC_CopyAttributes(src, dst, FALSE);
	RestoreVolumeRequests(savedWindowPtr);

	*sizeOut = total;
	*checksumOut = sum;
	return err;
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

/* Creates the drawer, and the ones it is in, as far as they are missing. */
static BOOL MakeDrawers(struct EvalCtx *ctx, STRPTR path)
{
	char part[NI_MAX_PATH];
	ULONG i, start = 0;
	BPTR lock;

	for (i = 0; path[i] && i < sizeof(part) - 1; i++) {
		if (path[i] == ':') start = i + 1;
		if (path[i] == '/' && i > start) {
			part[i] = '\0';
			lock = CreateDirNoReq((STRPTR)part);
			if (lock) {
				UnLock(lock);
				RecordDir(ctx, (STRPTR)part, TRUE);
			}
		}
		part[i] = path[i];
	}
	part[i] = '\0';
	lock = CreateDirNoReq((STRPTR)part);
	if (lock) UnLock(lock);
	RecordDir(ctx, (STRPTR)part, lock != 0);
	return lock != 0;
}

/* 0: not there, 1: a file, 2: a drawer; IoErr() says why it is 0 */
static UBYTE KindOf(STRPTR path)
{
	struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, NULL);
	APTR saved;
	BPTR lock;
	UBYTE kind = 0;
	LONG err;
	if (!fib) return 0;
	SuppressVolumeRequests(&saved);
	lock = Lock(path, ACCESS_READ);
	err = IoErr();
	if (lock) {
		if (Examine(lock, fib)) kind = fib->fib_DirEntryType > 0 ? 2 : 1;
		UnLock(lock);
	}
	RestoreVolumeRequests(saved);
	FreeDosObject(DOS_FIB, fib);
	SetIoErr(err);
	return kind;
}

STRPTR PrimMakedir(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR path;
	char *norm;

	if (call->nchild < 2)
		return (STRPTR)"0";
	norm = ArenaAlloc(ctx->arena, NI_MAX_PATH);
	if (!norm)
		return (STRPTR)"0";
	StripTrailingSlash(norm, Eval(ctx, call->u.children[1]), NI_MAX_PATH);
	path = (STRPTR)norm;

	if (!MakeDrawers(ctx, path)) {
		UBYTE kind = KindOf(path);
		if (kind != 2) {
			RaiseError(ctx, NI_ERR_DOS, kind ? ERROR_OBJECT_EXISTS : IoErr(), (STRPTR)"Can't make the drawer", path);
			return (STRPTR)"0";
		}
	}
	if (FindFlag(call, (STRPTR)"infos"))
		MaybeCreateDrawerIcon(ctx, path);
	return (STRPTR)"1";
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

	for (p = leaf; *p && *p != ':'; p++) ;
	if (!*p)                        /* (newname "S:x") is a full path */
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
/* A copy that could not be done ends the installation (or is trapped) unless
 * the statement allows it. */
static VOID CopyFailed(struct EvalCtx *ctx, ULONG opts, LONG err, STRPTR what)
{
	NILogOnly("copy failed: %s (DOS error %ld)\n", (ULONG)what, err);
	if (ctx->done)
		return;
	if (!UI_Poll()) {                  /* stopped by the user, not a failure */
		NILogPrintf("Install aborted by the user.\n");
		AbortByUser(ctx);
		return;
	}
	if ((opts & OPT_NOFAIL) || ((opts & OPT_OKNODELETE) && IsProtectedErr(err)))
		return;
	RaiseError(ctx, NI_ERR_DOS, err, (STRPTR)"Can't copy", what);
}

/* One file, with its record.  shared: always, not only in LIBS: etc. */
static BOOL CopyOne(struct EvalCtx *ctx, STRPTR src, STRPTR dst, ULONG opts, BOOL shared)
{
	ULONG size, checksum;
	BOOL record;
	LONG err = CopyFileReal(ctx, src, dst, opts, &size, &checksum, &record);
	if (err) {
		CopyFailed(ctx, opts, err, IsProtectedErr(err) ? dst : src);
		return FALSE;
	}
	if (record)
		NI_RecordFile(ctx->session, dst, shared || IsSharedLocation(dst) ? NIF_SHARED : NIF_PRIVATE, size, checksum);
	return TRUE;
}

static VOID JoinPath(char *out, STRPTR dir, STRPTR name, STRPTR ext)
{
	ULONG pos = 0;
	STRPTR p;
	for (p = name; *p && *p != ':'; p++) ;
	if (*p) dir = (STRPTR)"";       /* a full path, like AddPart() */
	while (*dir && pos < NI_MAX_PATH - 1) out[pos++] = *dir++;
	if (pos > 0 && out[pos - 1] != ':' && out[pos - 1] != '/' && pos < NI_MAX_PATH - 1) out[pos++] = '/';
	while (*name && pos < NI_MAX_PATH - 1) out[pos++] = *name++;
	while (*ext && pos < NI_MAX_PATH - 1) out[pos++] = *ext++;
	out[pos] = '\0';
}

/* The entries shown on the last copyfiles confirmation page, and whether they
 * were left checked there. */
#define PICK_MAX 128
static char  pickName[PICK_MAX][108];
static UBYTE pickOn[PICK_MAX];
static UWORD pickCount;
static BOOL  pickFiles;     /* the page had the files only, so no drawer is copied */

static BOOL Deselected(STRPTR name)
{
	UWORD i;
	for (i = 0; i < pickCount; i++)
		if (!pickOn[i] && StrEqCI((STRPTR)pickName[i], name))
			return TRUE;
	return FALSE;
}

static VOID CopyAllFiles(struct EvalCtx *ctx, STRPTR srcDir, STRPTR destDir, ULONG opts, BOOL wantInfos, BOOL top);

/* Copies srcPath's own icon along, if it has one.  Only these icons lose their
 * position with (noposition), not those that are copied as files (measured). */
static VOID MaybeCopySidecarIcon(struct EvalCtx *ctx, STRPTR srcPath, STRPTR dstPath, ULONG opts)
{
	char srcInfo[NI_MAX_PATH], dstInfo[NI_MAX_PATH];
	JoinPath(srcInfo, (STRPTR)"", srcPath, (STRPTR)".info");
	JoinPath(dstInfo, (STRPTR)"", dstPath, (STRPTR)".info");
	if (KindOf((STRPTR)srcInfo) == 1)
		CopyOne(ctx, (STRPTR)srcInfo, (STRPTR)dstInfo, opts, FALSE);
}

/* One entry of a source drawer: a file, or a drawer with all that is in it. */
static VOID CopyEntry(struct EvalCtx *ctx, STRPTR srcDir, STRPTR destDir, STRPTR name, BOOL isDir,
	ULONG opts, BOOL icon, BOOL font)
{
	char srcPath[NI_MAX_PATH], dstPath[NI_MAX_PATH];

	JoinPath(srcPath, srcDir, name, (STRPTR)"");
	JoinPath(dstPath, destDir, FilePart(name), (STRPTR)"");
	if (isDir)
		CopyAllFiles(ctx, (STRPTR)srcPath, (STRPTR)dstPath, opts & ~OPT_NOPOSITION, FALSE, FALSE);
	else if (!CopyOne(ctx, (STRPTR)srcPath, (STRPTR)dstPath, opts & ~OPT_NOPOSITION, FALSE))
		return;
	if (icon && !ctx->done)
		MaybeCopySidecarIcon(ctx, (STRPTR)srcPath, (STRPTR)dstPath, opts);
	if (font && isDir && !ctx->done) {     /* the drawer topaz needs topaz.font */
		JoinPath(srcPath, srcDir, name, (STRPTR)".font");
		JoinPath(dstPath, destDir, FilePart(name), (STRPTR)".font");
		if (KindOf((STRPTR)srcPath) == 1)
			CopyOne(ctx, (STRPTR)srcPath, (STRPTR)dstPath, opts, FALSE);
	}
}

static VOID MakeDest(struct EvalCtx *ctx, STRPTR destDir, BOOL wantInfos)
{
	char dir[NI_MAX_PATH];
	BPTR lock;
	StripTrailingSlash(dir, destDir, sizeof(dir));
	lock = CreateDirNoReq((STRPTR)dir);
	if (lock) UnLock(lock);
	if (wantInfos) MaybeCreateDrawerIcon(ctx, (STRPTR)dir);
	RecordDir(ctx, (STRPTR)dir, lock != 0);
}

/* Everything in srcDir, or with a pattern what matches it. */
static VOID CopyMatching(struct EvalCtx *ctx, STRPTR srcDir, STRPTR destDir, STRPTR pattern,
	BOOL filesOnly, BOOL fonts, ULONG opts, BOOL wantInfos, BOOL top)
{
	struct FileInfoBlock *fib;
	char pat[160];
	BPTR lock;
	BOOL made = FALSE;

	if (pattern && ParsePatternNoCase(pattern, (UBYTE *)pat, sizeof(pat)) < 0) {
		RaiseError(ctx, NI_ERR_PARAM, 0, (STRPTR)"This is not a pattern:", pattern);
		return;
	}
	fib = AllocDosObject(DOS_FIB, NULL);
	lock = fib ? Lock(srcDir, ACCESS_READ) : 0;
	if (!lock) {
		CopyFailed(ctx, opts, IoErr(), srcDir);
	} else {
		if (!pattern) { MakeDest(ctx, destDir, wantInfos); made = TRUE; }
		if (Examine(lock, fib))
			while (!ctx->done && ExNext(lock, fib)) {
				BOOL isDir = fib->fib_DirEntryType > 0;
				STRPTR name = (STRPTR)fib->fib_FileName;
				if (top && (Deselected(name) || (pickFiles && isDir))) continue;
				if (pattern && ((filesOnly && isDir) || !MatchPatternNoCase((STRPTR)pat, name))) continue;
				if (!made) { MakeDest(ctx, destDir, wantInfos); made = TRUE; }
				/* without a pattern the icons are copied anyway */
				CopyEntry(ctx, srcDir, destDir, name, isDir, opts, pattern && wantInfos, pattern && fonts);
			}
		UnLock(lock);
	}
	if (fib) FreeDosObject(DOS_FIB, fib);
}

static VOID CopyAllFiles(struct EvalCtx *ctx, STRPTR srcDir, STRPTR destDir, ULONG opts, BOOL wantInfos, BOOL top)
{
	CopyMatching(ctx, srcDir, destDir, NULL, FALSE, FALSE, opts, wantInfos, top);
}

/* The names in (choices <name> <name> ...), or NULL. */
static STRPTR *ReadChoices(struct EvalCtx *ctx, struct SExpr *call, UWORD *count)
{
	UWORD i, j, n = 0;
	for (i = 1; i < call->nchild; i++) {
		struct SExpr *c = call->u.children[i];
		STRPTR *names;
		if (c->type != SX_LIST || c->nchild < 2 || c->u.children[0]->type != SX_SYMBOL ||
		    !StrEqCI(c->u.children[0]->u.text, (STRPTR)"choices"))
			continue;
		names = ArenaAlloc(ctx->arena, sizeof(STRPTR) * c->nchild);
		if (!names) return NULL;
		for (j = 1; j < c->nchild; j++) {
			STRPTR name = Eval(ctx, c->u.children[j]);
			if (*name) names[n++] = name;
		}
		*count = n;
		return names;
	}
	return NULL;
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
		STRPTR *choice;
		UWORD i, nchoice = 0;
		if (!path)
			return TRUE;
		AddStr(path, 0, NI_MAX_PATH, *dest);
		if ((choice = ReadChoices(ctx, call, &nchoice)) != NULL && nchoice <= PICK_MAX) {
			for (i = 0; i < nchoice; i++) {
				AddStr(pickName[i], 0, sizeof(pickName[0]), choice[i]);
				names[i] = (STRPTR)pickName[i];
				pickOn[i] = TRUE;
			}
			pickCount = nchoice;
			r = UI_ConfirmCopy(prompt, help, names, pickOn, pickCount, path, NI_MAX_PATH);
		} else if (FindFlag(call, (STRPTR)"all") || FindKeywordArg(ctx, call, (STRPTR)"pattern")) {
			ScanSource(src, FindFlag(call, (STRPTR)"all") ? NULL : FindKeywordArg(ctx, call, (STRPTR)"pattern"),
				FindFlag(call, (STRPTR)"files"), TRUE);
			pickFiles = FindFlag(call, (STRPTR)"files");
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
		AbortByUser(ctx);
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

/* TRUE if the disk of path is not in any drive.  Asks nothing. */
static BOOL DiskMissing(STRPTR path)
{
	LONG err;
	if (KindOf(path)) return FALSE;
	err = IoErr();
	return err == ERROR_DEVICE_NOT_MOUNTED || err == ERROR_NO_DISK;
}

/* The disk to copy from is not there: ask for it, and go on by itself as soon
 * as it is, also when it is no floppy or an assign was made.  After Cancel the
 * copy fails as usual.  Only for the source: a volume to copy to that is not
 * there may be an optional one (MUI:), see SuppressVolumeRequests(). */
static VOID AskForSourceDisk(STRPTR src)
{
	struct Library *IntuitionBase;
	struct EasyStruct es;
	struct Window *req;
	char text[NI_MAX_PATH + 40];
	ULONG n, i;
	LONG answer;

	if (!DiskMissing(src)) return;
	NILogOnly("[disk] asking for the disk of %s\n", (ULONG)src);
	IntuitionBase = OpenLibrary((STRPTR)"intuition.library", 37);
	if (!IntuitionBase) return;

	n = AddStr(text, 0, sizeof(text), (STRPTR)"Please insert volume\n");
	for (i = 0; src[i] && src[i] != ':' && n < NI_MAX_PATH; i++) {
		if (src[i] == '%') text[n++] = '%';     /* it is a format */
		text[n++] = src[i];
	}
	text[n] = '\0';
	AddStr(text, n, sizeof(text), (STRPTR)"\nin any drive");
	es.es_StructSize = sizeof(struct EasyStruct);
	es.es_Flags = 0;
	es.es_Title = (STRPTR)"System Request";
	es.es_TextFormat = (STRPTR)text;
	es.es_GadgetFormat = (STRPTR)"Retry|Cancel";
	req = BuildEasyRequestArgs(NULL, &es, 0, NULL);
	if (req && req != (struct Window *)1) {
		do {
			Delay(TICKS_PER_SECOND / 2);
			answer = SysReqHandler(req, NULL, FALSE);
		} while (answer != 0 && DiskMissing(src));
		FreeSysRequest(req);
	}
	CloseLibrary(IntuitionBase);
}

STRPTR PrimCopyfiles(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR src = FindKeywordArg(ctx, call, (STRPTR)"source");
	STRPTR destDir = FindKeywordArg(ctx, call, (STRPTR)"dest");
	STRPTR newname = FindKeywordArg(ctx, call, (STRPTR)"newname");
	STRPTR pattern = FindKeywordArg(ctx, call, (STRPTR)"pattern");
	BOOL wantInfos = FindFlag(call, (STRPTR)"infos"), fonts = FindFlag(call, (STRPTR)"fonts");
	BOOL all = FindFlag(call, (STRPTR)"all"), files = FindFlag(call, (STRPTR)"files");
	STRPTR *choice, dst;
	UWORD nchoice = 0, i;
	ULONG opts;
	UBYTE kind;

	if (!src || !destDir) {
		RaiseError(ctx, NI_ERR_SCRIPT, 0, (STRPTR)"copyfiles without a source or dest", NULL);
		return (STRPTR)"";
	}
	opts = ReadOptions(ctx, call);
	if (!VolumeExists(destDir)) {
		CopyFailed(ctx, opts, ERROR_DEVICE_NOT_MOUNTED, destDir);
		return (STRPTR)"";
	}
	pickCount = 0;
	pickFiles = FALSE;
	if (!ctx->pretend) AskForSourceDisk(src);
	if (!ConfirmCopyOp(ctx, call, FALSE, src, newname, &destDir))
		return destDir;
	if (Pretending(ctx, call))
		return destDir;
	kind = KindOf(src);
	if (!kind) {
		CopyFailed(ctx, opts, IoErr(), src);
		return (STRPTR)"";
	}
	choice = ReadChoices(ctx, call, &nchoice);
	if (kind == 2 && !all && !pattern && !choice) {
		RaiseError(ctx, NI_ERR_SCRIPT, 0, (STRPTR)"The script does not say what to copy from", src);
		return (STRPTR)"";
	}
	MaybeNoteNoSubfolder(ctx, destDir);

	if (kind == 2 && choice) {
		if (UI_IsOpen()) {
			ULONG total = 0;
			for (i = 0; i < nchoice; i++) {
				char path[NI_MAX_PATH];
				JoinPath(path, src, choice[i], (STRPTR)"");
				total += KindOf((STRPTR)path) == 2 ? ScanSource((STRPTR)path, NULL, FALSE, FALSE) : FileSize((STRPTR)path);
			}
			UI_CopyBegin(total);
		}
		for (i = 0; i < nchoice && !ctx->done; i++) {
			char path[NI_MAX_PATH];
			if (Deselected(choice[i])) continue;
			JoinPath(path, src, choice[i], (STRPTR)"");
			kind = KindOf((STRPTR)path);
			if (!kind) {
				CopyFailed(ctx, opts, IoErr(), (STRPTR)path);
				continue;
			}
			if (i == 0 || pickCount) MakeDest(ctx, destDir, wantInfos);
			CopyEntry(ctx, src, destDir, choice[i], kind == 2, opts, wantInfos, fonts);
		}
		UI_CopyEnd();
	} else if (kind == 2) {
		if (all) pattern = NULL;
		if (UI_IsOpen()) UI_CopyBegin(ScanSource(src, pattern, files && (pickFiles || !all), FALSE));
		CopyMatching(ctx, src, destDir, pattern, files, fonts, opts, wantInfos, TRUE);
		UI_CopyEnd();
	} else {
		dst = ResolveDestPath(ctx, destDir, src, newname, wantInfos);
		UI_CopyBegin(FileSize(src));
		if (CopyOne(ctx, src, dst, opts & ~OPT_NOPOSITION, FALSE) && wantInfos)
			MaybeCopySidecarIcon(ctx, src, dst, opts);
		UI_CopyEnd();
	}
	return ctx->done ? (STRPTR)"" : destDir;
}

STRPTR PrimCopylib(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR src = FindKeywordArg(ctx, call, (STRPTR)"source");
	STRPTR destDir = FindKeywordArg(ctx, call, (STRPTR)"dest");
	STRPTR newname = FindKeywordArg(ctx, call, (STRPTR)"newname");
	STRPTR dst;
	ULONG opts;
	LONG dstVer, srcVer;
	BOOL hasVersion = FALSE;

	if (!src || !destDir) {
		RaiseError(ctx, NI_ERR_SCRIPT, 0, (STRPTR)"copylib without a source or dest", NULL);
		return (STRPTR)"";
	}
	opts = ReadOptions(ctx, call);
	if (!VolumeExists(destDir)) {
		CopyFailed(ctx, opts, ERROR_DEVICE_NOT_MOUNTED, destDir);
		return (STRPTR)"";
	}
	if (!ctx->pretend) AskForSourceDisk(src);
	/* the same version is there already: nothing to ask, nothing to do */
	srcVer = FindFileVersion(src, &hasVersion);
	dst = ArenaAlloc(ctx->arena, NI_MAX_PATH);
	if (dst) {
		JoinPath((char *)dst, destDir, newname ? newname : FilePart(src), (STRPTR)"");
		dstVer = GetFileVersionFromDisk(dst);
		if (dstVer != 0 && dstVer == srcVer)
			return (STRPTR)"";
	}
	/* measured: what has no version is not copied, and that is no error */
	if (!hasVersion && KindOf(src)) {
		NILogOnly("[copylib] %s has no version, not copied\n", (ULONG)src);
		return (STRPTR)"";
	}
	pickCount = 0;
	if (!ConfirmCopyOp(ctx, call, TRUE, src, newname, &destDir))
		return (STRPTR)"";
	if (Pretending(ctx, call))
		return (STRPTR)"";
	/* a missing library is an error, even with "nofail" */
	if (!KindOf(src)) {
		CopyFailed(ctx, 0, IoErr(), src);
		return (STRPTR)"";
	}
	MaybeNoteNoSubfolder(ctx, destDir);
	dst = ResolveDestPath(ctx, destDir, src, newname, FALSE);

	/* Real Installer.guide: "Copies one file using version checking;
	 * i.e., it only overwrites an existing file if the new file has a
	 * higher version/revision number." Someone who saw both versions on
	 * the confirmation page and went ahead gets the older one, though. A
	 * skip isn't a failure -- the existing file is untouched, so nothing
	 * is recorded for it (this package didn't install it). */
	dstVer = GetFileVersionFromDisk(dst);
	if (!copyAsked && dstVer != 0 && dstVer >= srcVer)
		return (STRPTR)"";

	/* Always shared: a library is inherently a candidate for other
	 * packages to depend on too, regardless of destination heuristics. */
	UI_CopyBegin(FileSize(src));
	if (CopyOne(ctx, src, dst, opts, TRUE) && FindFlag(call, (STRPTR)"infos"))
		MaybeCopySidecarIcon(ctx, src, dst, opts);
	UI_CopyEnd();
	return (STRPTR)"";
}

/* (rename <old> <new> (disk)) -- -1 if it was done, else 0; never an error. */
STRPTR PrimRename(struct EvalCtx *ctx, struct SExpr *call)
{
	char *oldPath = ArenaAlloc(ctx->arena, NI_MAX_PATH), *newPath = ArenaAlloc(ctx->arena, NI_MAX_PATH);
	APTR saved;
	BOOL ok;

	if (call->nchild < 3 || !oldPath || !newPath)
		return (STRPTR)"0";
	StripTrailingSlash(oldPath, Eval(ctx, call->u.children[1]), NI_MAX_PATH);
	StripTrailingSlash(newPath, Eval(ctx, call->u.children[2]), NI_MAX_PATH);
	if (ctx->done)
		return (STRPTR)"0";

	SuppressVolumeRequests(&saved);
	if (FindFlag(call, (STRPTR)"disk"))
		ok = Relabel((STRPTR)oldPath, (STRPTR)newPath) != 0;
	else {
		ok = Rename((STRPTR)oldPath, (STRPTR)newPath) != 0;
		if (ok) NI_RecordRename(ctx->session, (STRPTR)oldPath, (STRPTR)newPath);
	}
	RestoreVolumeRequests(saved);
	NILogOnly("[rename] %s -> %s%s\n", (ULONG)(STRPTR)oldPath, (ULONG)(STRPTR)newPath,
		(ULONG)(STRPTR)(ok ? "" : ": failed"));
	return ok ? (STRPTR)"-1" : (STRPTR)"0";
}

struct NameList {
	struct NameList *next;
	BOOL isDir;
	char name[1];
};

static struct NameList *AddName(struct EvalCtx *ctx, struct NameList *list, STRPTR name, BOOL isDir)
{
	struct NameList *e;
	ULONG n = 0;
	while (name[n]) n++;
	e = ArenaAlloc(ctx->arena, sizeof(struct NameList) + n);
	if (!e) return list;
	CopyMem(name, e->name, n + 1);
	e->isDir = isDir;
	e->next = list;
	return e;
}

static VOID DeleteOne(struct EvalCtx *ctx, STRPTR path, ULONG opts)
{
	struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, NULL);
	BPTR lock = fib ? Lock(path, ACCESS_READ) : 0;
	LONG bits = 0;
	if (lock) {
		if (Examine(lock, fib)) bits = fib->fib_Protection;
		UnLock(lock);
		/* "a write protected file is considered delete protected as well" */
		if (!(bits & (FIBF_WRITE | FIBF_DELETE)) ||
		    (MayUnprotect(ctx, opts, path, (STRPTR)"Delete it?") && SetProtection(path, 0)))
			NILogOnly("[delete] %s%s\n", (ULONG)path, (ULONG)(STRPTR)(DeleteFile(path) ? "" : ": failed"));
	}
	if (fib) FreeDosObject(DOS_FIB, fib);
}

static VOID DeleteTree(struct EvalCtx *ctx, STRPTR dir, ULONG opts)
{
	struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, NULL);
	struct NameList *list = NULL;
	BPTR lock = fib ? Lock(dir, ACCESS_READ) : 0;
	if (lock) {
		if (Examine(lock, fib))
			while (ExNext(lock, fib))
				list = AddName(ctx, list, (STRPTR)fib->fib_FileName, fib->fib_DirEntryType > 0);
		UnLock(lock);
	}
	if (fib) FreeDosObject(DOS_FIB, fib);
	for (; list; list = list->next) {
		char path[NI_MAX_PATH];
		JoinPath(path, dir, (STRPTR)list->name, (STRPTR)"");
		if (list->isDir) DeleteTree(ctx, (STRPTR)path, opts);
		else DeleteOne(ctx, (STRPTR)path, opts);
	}
	if (!IsBareAssignRoot(dir)) DeleteOne(ctx, dir, opts);
}

/* (delete <file or pattern> (all) (infos) (optional ...)) -- nothing to
 * delete, or something protected, is never an error. */
STRPTR PrimDelete(struct EvalCtx *ctx, struct SExpr *call)
{
	char *path = ArenaAlloc(ctx->arena, NI_MAX_PATH);
	char pat[NI_MAX_PATH * 2 + 2];
	struct NameList *list = NULL;
	BOOL all = FindFlag(call, (STRPTR)"all"), infos = FindFlag(call, (STRPTR)"infos");
	ULONG opts;
	APTR saved;
	UBYTE kind;

	if (call->nchild < 2 || !path)
		return (STRPTR)"";
	StripTrailingSlash(path, Eval(ctx, call->u.children[1]), NI_MAX_PATH);
	if (!path[0] || ctx->done)
		return (STRPTR)"";
	opts = ReadOptions(ctx, call);

	SuppressVolumeRequests(&saved);
	kind = KindOf((STRPTR)path);
	if (kind) {
		list = AddName(ctx, NULL, (STRPTR)path, kind == 2);
	} else if (ParsePatternNoCase((STRPTR)path, (UBYTE *)pat, sizeof(pat)) == 1) {
		/* all names first: the drawer must not change while it is read */
		struct AnchorPath *ap = AllocMem(sizeof(struct AnchorPath) + NI_MAX_PATH, MEMF_CLEAR);
		if (ap) {
			LONG err;
			ap->ap_Strlen = NI_MAX_PATH;
			for (err = MatchFirst((STRPTR)path, ap); !err; err = MatchNext(ap))
				list = AddName(ctx, list, (STRPTR)ap->ap_Buf, ap->ap_Info.fib_DirEntryType > 0);
			MatchEnd(ap);
			FreeMem(ap, sizeof(struct AnchorPath) + NI_MAX_PATH);
		}
	} else if (infos)
		list = AddName(ctx, NULL, (STRPTR)path, FALSE);
	for (; list; list = list->next) {
		if (all && list->isDir) DeleteTree(ctx, (STRPTR)list->name, opts);
		else DeleteOne(ctx, (STRPTR)list->name, opts);
		if (infos) {
			char icon[NI_MAX_PATH];
			JoinPath(icon, (STRPTR)"", (STRPTR)list->name, (STRPTR)".info");
			DeleteOne(ctx, (STRPTR)icon, opts);
		}
	}
	RestoreVolumeRequests(saved);
	return (STRPTR)"";
}

struct TextOut { BPTR fh; ULONG size, checksum; BOOL ok; };

static VOID WriteText(struct TextOut *t, STRPTR s, LONG len)
{
	LONG i;
	if (Write(t->fh, s, len) != len) t->ok = FALSE;
	t->size += (ULONG)len;
	for (i = 0; i < len; i++)
		t->checksum = ((t->checksum << 1) | (t->checksum >> 31)) ^ (UBYTE)s[i];
}

/* (textfile (dest <file>) (append <string>...) (include <file>) ...) -- the
 * strings and files are written in the order they are given; a file that is
 * not there is left out. */
STRPTR PrimTextfile(struct EvalCtx *ctx, struct SExpr *call)
{
	STRPTR dst = FindKeywordArg(ctx, call, (STRPTR)"dest");
	struct TextOut t;
	APTR saved;
	UWORD i, j;
	LONG replaced, err;

	if (!dst) {
		RaiseError(ctx, NI_ERR_SCRIPT, 0, (STRPTR)"textfile without a dest", NULL);
		return (STRPTR)"";
	}
	if (ctx->done)
		return (STRPTR)"";
	SuppressVolumeRequests(&saved);
	replaced = NI_SaveReplaced(ctx->session, dst);
	/* the old file may be one of the parts of the new one, so it is first
	 * written under another name */
	{
		char temp[NI_MAX_PATH];
		BOOL there = KindOf(dst) == 1;
		JoinPath(temp, (STRPTR)"", dst, (STRPTR)"");
		if (there) {
			*(char *)PathPart((STRPTR)temp) = '\0';
			AddPart((STRPTR)temp, (STRPTR)"NewInstall.tmp", sizeof(temp));
		}
		t.fh = Open((STRPTR)temp, MODE_NEWFILE);
		if (!t.fh) {
			err = IoErr();
			RestoreVolumeRequests(saved);
			RaiseError(ctx, NI_ERR_DOS, err, (STRPTR)"Can't write", dst);
			return (STRPTR)"";
		}
		t.size = t.checksum = 0;
		t.ok = TRUE;
		for (i = 1; i < call->nchild; i++) {
			struct SExpr *c = call->u.children[i];
			BOOL include;
			if (c->type != SX_LIST || c->nchild < 2 || c->u.children[0]->type != SX_SYMBOL) continue;
			include = StrEqCI(c->u.children[0]->u.text, (STRPTR)"include");
			if (!include && !StrEqCI(c->u.children[0]->u.text, (STRPTR)"append")) continue;
			for (j = 1; j < c->nchild; j++) {
				STRPTR s = Eval(ctx, c->u.children[j]);
				if (include) {
					BPTR in = Open(s, MODE_OLDFILE);
					char buf[256];
					LONG n;
					if (!in) continue;
					while ((n = Read(in, buf, sizeof(buf))) > 0) WriteText(&t, (STRPTR)buf, n);
					Close(in);
				} else {
					LONG n = 0;
					while (s[n]) n++;
					if (n) WriteText(&t, s, n);
				}
			}
		}
		err = t.ok ? 0 : IoErr();
		Close(t.fh);
		if (t.ok && there) {
			if (!DeleteFile(dst)) {
				err = IoErr();
				t.ok = FALSE;
			} else if (!Rename((STRPTR)temp, dst)) {
				err = IoErr();
				t.ok = FALSE;
			}
		}
		if (!t.ok) DeleteFile((STRPTR)temp);
	}
	RestoreVolumeRequests(saved);
	if (!t.ok) {
		RaiseError(ctx, NI_ERR_DOS, err, (STRPTR)"Can't write", dst);
		return (STRPTR)"";
	}
	if (replaced != NI_REPLACE_FAILED)
		NI_RecordFile(ctx->session, dst, IsSharedLocation(dst) ? NIF_SHARED : NIF_PRIVATE, t.size, t.checksum);
	return (STRPTR)"";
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
 * constants). Setting returns -1 on success (as Installer
 * 43.3 does; the guide says 1), 0 on failure. `(safe)`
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
			return (STRPTR)(ok ? "-1" : "0");
		}
	}
}
