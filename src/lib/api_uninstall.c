/* NI_UninstallPackage -- walk a package's manifest in reverse (LIFO),
 * refcount-gated delete, archive the manifest. See
 * docs/MANIFEST-FORMAT.md and src/lib/niapi.h.
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <workbench/workbench.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/icon.h>

#include "niapi.h"
#include "manifest_io.h"
#include "index_io.h"
#include "startup_diff.h"
#include "filecopy.h"
#include "nisession.h"

/* One recorded item, as small as it can be: a package may have any number of
 * them (MUI 5.0 has 637), so there is no table with a fixed size. */
struct Item {
	struct Item *next;
	ULONG allocSize;
	ULONG type, flags, size, checksum;
	STRPTR path, name, before, from;
	char text[4];
};

#define DIR_KEPT 0x80000000UL    /* in flags: was not empty yet */

#define REVERT_TOOLTYPE_BUF_SIZE 128
#define REVERT_TOOLTYPE_MAX_ENTRIES 16

/* Restores an icon's tooltypes to beforeJoined (this package's own
 * BEFORE snapshot, ";"-joined -- see prim_tooltype.c). Same swap-the-
 * array-pointer-then-restore-it technique prim_tooltype.c uses: build a
 * NEW STRPTR array (our own memory) pointing at strings split out of a
 * single buffer, point diskObj->do_ToolTypes at it just long enough for
 * PutDiskObject() to serialize it (that call only reads the array, it
 * doesn't take ownership), then restore the ORIGINAL pointer before
 * FreeDiskObject() so icon.library frees exactly what it itself
 * allocated. */
static BOOL RevertTooltype(STRPTR iconPath, STRPTR beforeJoined)
{
	struct Library *IconBase;
	struct DiskObject *diskObj;
	STRPTR *newArray;
	STRPTR origArray;
	char *buf;
	BOOL ok;

	IconBase = OpenLibrary((STRPTR)"icon.library", 37);
	if (!IconBase)
		return FALSE;

	diskObj = GetDiskObject(iconPath);
	if (!diskObj) {
		CloseLibrary(IconBase);
		return FALSE;
	}
	origArray = (STRPTR)diskObj->do_ToolTypes;

	buf = AllocMem(REVERT_TOOLTYPE_BUF_SIZE, MEMF_CLEAR);
	newArray = AllocMem(sizeof(STRPTR) * (REVERT_TOOLTYPE_MAX_ENTRIES + 1), MEMF_CLEAR);
	if (!buf || !newArray) {
		if (buf) FreeMem(buf, REVERT_TOOLTYPE_BUF_SIZE);
		if (newArray) FreeMem(newArray, sizeof(STRPTR) * (REVERT_TOOLTYPE_MAX_ENTRIES + 1));
		FreeDiskObject(diskObj);
		CloseLibrary(IconBase);
		return FALSE;
	}

	{
		ULONG count = 0, i = 0;
		STRPTR src = beforeJoined;
		if (beforeJoined && beforeJoined[0]) {
			newArray[count++] = &buf[0];
			for (; *src && i < REVERT_TOOLTYPE_BUF_SIZE - 1; src++) {
				if (*src == ';') {
					buf[i++] = '\0';
					if (count < REVERT_TOOLTYPE_MAX_ENTRIES)
						newArray[count++] = &buf[i];
				} else {
					buf[i++] = *src;
				}
			}
			buf[i] = '\0';
		}
		newArray[count] = NULL;
	}

	diskObj->do_ToolTypes = (STRPTR *)newArray;
	ok = PutDiskObject(iconPath, diskObj) != 0;
	diskObj->do_ToolTypes = (STRPTR *)origArray; /* restore before Free -- see comment above */

	FreeMem(buf, REVERT_TOOLTYPE_BUF_SIZE);
	FreeMem(newArray, sizeof(STRPTR) * (REVERT_TOOLTYPE_MAX_ENTRIES + 1));
	FreeDiskObject(diskObj);
	CloseLibrary(IconBase);
	return ok;
}

static BOOL StrEq(STRPTR a, STRPTR b)
{
	while (*a && *a == *b) { a++; b++; }
	return *a == *b;
}

/* Same suppression the CLI side already uses around CopyFileReal/
 * CreateDirNoReq (prim_fs.c) -- found needed here too, live: a package
 * whose destination volume (e.g. RTGMaster's own "Work:" default, on a
 * system with no Work: mounted) genuinely got files "copied" into a
 * nonexistent location (copy failures aside, some entries still got
 * recorded) meant every single DeleteFile() during uninstall/rollback
 * popped its own "Please insert volume Work: in any drive" requester --
 * one per file, with no way to bulk-dismiss. RevertEntriesInReverse
 * previously called DeleteFile()/AssignLock() completely unprotected.
 */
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

#define NI_CHECKSUM_BUF_SIZE 4096

/* Same rotating checksum prim_fs.c's CopyFileReal/prim_query.c's
 * PrimGetsum use at install time -- a copy, it is five lines. Returns 0 (and *ok = FALSE) if path can't be opened, so a
 * missing file reads as "can't verify" rather than a false checksum
 * match. */
static ULONG ComputeChecksum(STRPTR path, BOOL *ok)
{
	BPTR fh;
	UBYTE *buf;
	ULONG sum = 0;
	LONG n;

	*ok = FALSE;
	fh = Open(path, MODE_OLDFILE);
	if (!fh)
		return 0;

	buf = AllocMem(NI_CHECKSUM_BUF_SIZE, MEMF_ANY);
	if (!buf) {
		Close(fh);
		return 0;
	}

	while ((n = Read(fh, buf, NI_CHECKSUM_BUF_SIZE)) > 0) {
		LONG i;
		for (i = 0; i < n; i++)
			sum = ((sum << 1) | (sum >> 31)) ^ buf[i];
	}

	FreeMem(buf, NI_CHECKSUM_BUF_SIZE);
	Close(fh);
	*ok = (n == 0);
	return sum;
}

/* Move packages/<pkg><suffix> to archive/<pkg>-<stamp><suffix>.  suffix is
 * ".manifest" for a committed package, ".manifest.aborted" for the record
 * of an aborted install that UNINSTALL has just reverted. */
static BOOL ArchiveManifestSuffix(STRPTR pkgName, STRPTR suffix)
{
	char src[NI_MAX_PATH];
	char dst[NI_MAX_PATH];
	char stamp[16];
	ULONG i;
	STRPTR p;

	MI_PackagePath(src, pkgName, suffix);

	MI_FormatFileStamp(stamp);
	i = 0;
	for (p = (STRPTR)NI_ARCHIVE_DIR; *p && i < NI_MAX_PATH - 1;) dst[i++] = *p++;
	if (i < NI_MAX_PATH - 1) dst[i++] = '/';
	for (p = pkgName; *p && i < NI_MAX_PATH - 1;) dst[i++] = *p++;
	if (i < NI_MAX_PATH - 1) dst[i++] = '-';
	for (p = stamp; *p && i < NI_MAX_PATH - 1;) dst[i++] = *p++;
	for (p = suffix; *p && i < NI_MAX_PATH - 1;) dst[i++] = *p++;
	dst[i] = '\0';

	/* AmigaDOS's Rename() fails outright if the destination already
	 * exists (see index_io.c's II_Rebuild() for how that was found) --
	 * a per-second timestamp makes an exact collision unlikely in
	 * practice, but a stuck/unset system clock (e.g. this fs-uae test
	 * baseline defaults to 1-Jan-1978) makes it real for two uninstalls
	 * run back-to-back within the same wall-clock second. DeleteFile()
	 * failing just means no prior collision, fine. */
	DeleteFile(dst);
	return Rename(src, dst) != 0;
}

static BOOL ArchiveManifest(STRPTR pkgName)
{
	return ArchiveManifestSuffix(pkgName, (STRPTR)".manifest");
}

/* TRUE if path currently exists (any kind).  Callers have volume
 * requesters suppressed already, so an unmounted volume just says no. */
static BOOL PathExists(STRPTR path)
{
	BPTR l = Lock(path, ACCESS_READ);
	if (!l)
		return FALSE;
	UnLock(l);
	return TRUE;
}

/* TRUE if path is there and is a drawer (wantDir) or a file (!wantDir);
 * with onlyEmpty the drawer has to be empty too. */
static BOOL IsKind(STRPTR path, BOOL wantDir, BOOL onlyEmpty)
{
	struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, NULL);
	BPTR lock;
	BOOL yes = FALSE;

	if (!fib) return FALSE;
	lock = Lock(path, ACCESS_READ);
	if (lock) {
		if (Examine(lock, fib)) {
			yes = (fib->fib_DirEntryType > 0) == (wantDir != FALSE);
			if (yes && onlyEmpty)
				yes = !ExNext(lock, fib) && IoErr() == ERROR_NO_MORE_ENTRIES;
		}
		UnLock(lock);
	}
	FreeDosObject(DOS_FIB, fib);
	return yes;
}

struct AssignName {
	struct AssignName *next;
	BOOL single;            /* one directory only */
	char name[34];          /* room for a ':' */
};

/* The system does not work without these, wherever they point. */
static BOOL IsSystemAssign(STRPTR name)
{
	static const char names[] = "SYS\0C\0L\0S\0LIBS\0DEVS\0FONTS\0T\0ENV\0ENVARC\0";
	const char *n = names;
	while (*n) {
		STRPTR a = name;
		const char *b = n;
		while (*a && *b && ((*a >= 'a' && *a <= 'z') ? *a - 32 : *a) == *b) { a++; b++; }
		if (!*a && !*b) return TRUE;
		while (*n) n++;
		n++;
	}
	return FALSE;
}

/* An assign to a drawer keeps the drawer from being deleted.  Takes the
 * drawer out of all assigns; the other directories of an assign stay.  Only
 * for an empty drawer that the package has made: nothing can be using it. */
static VOID RemoveAssignsTo(STRPTR path)
{
	struct AssignName *list = NULL, *a;
	struct DosList *dl;
	BPTR dir, lock;

	/* the names first: no file system may be called while the list of
	 * devices is locked */
	dl = LockDosList(LDF_ASSIGNS | LDF_READ);
	while ((dl = NextDosEntry(dl, LDF_ASSIGNS)) != NULL) {
		UBYTE *b = (UBYTE *)BADDR(dl->dol_Name);
		ULONG i;
		if (dl->dol_Type != DLT_DIRECTORY || !b || b[0] > 32) continue;
		a = AllocMem(sizeof(struct AssignName), MEMF_ANY);
		if (!a) break;
		for (i = 0; i < b[0]; i++) a->name[i] = (char)b[i + 1];
		a->name[i] = '\0';
		a->single = dl->dol_misc.dol_assign.dol_List == NULL;
		a->next = list;
		list = a;
	}
	UnLockDosList(LDF_ASSIGNS | LDF_READ);

	dir = Lock(path, ACCESS_READ);
	while ((a = list) != NULL) {
		list = a->next;
		if (dir && !a->single) {
			RemAssignList((STRPTR)a->name, dir);
		} else if (dir && !IsSystemAssign((STRPTR)a->name)) {
			ULONG i = 0;
			while (a->name[i]) i++;
			a->name[i] = ':'; a->name[i + 1] = '\0';
			lock = Lock((STRPTR)a->name, ACCESS_READ);
			a->name[i] = '\0';
			if (lock) {
				BOOL same = SameLock(lock, dir) == LOCK_SAME;
				UnLock(lock);
				if (same) AssignLock((STRPTR)a->name, 0);
			}
		}
		FreeMem(a, sizeof(struct AssignName));
	}
	if (dir) UnLock(dir);
}

/* Deletes a drawer, and then its icon: without the drawer it is of no use.
 * Scripts often copy the icon with a command, so it is not in the record. */
static BOOL DeleteDrawer(STRPTR path)
{
	char icon[NI_MAX_PATH + 6];
	ULONG i, k;

	if (!DeleteFile(path)) {
		LONG err = IoErr();
		if (!IsKind(path, TRUE, TRUE)) {
			SetIoErr(err);
			return FALSE;
		}
		RemoveAssignsTo(path);
		if (!DeleteFile(path)) return FALSE;
	}
	for (i = 0; path[i] && i < NI_MAX_PATH; i++) icon[i] = path[i];
	if (i && icon[i - 1] == '/') i--;
	for (k = 0; k < 6; k++) icon[i + k] = ".info"[k];
	if (IsKind((STRPTR)icon, FALSE, FALSE)) DeleteFile((STRPTR)icon);
	return TRUE;
}

static BOOL IsIcon(STRPTR path)
{
	static const char ext[] = ".INFO";
	ULONG n = 0, i;
	while (path[n]) n++;
	if (n < 5) return FALSE;
	for (i = 0; i < 5; i++) {
		char c = path[n - 5 + i];
		if (((c >= 'a' && c <= 'z') ? c - 32 : c) != ext[i]) return FALSE;
	}
	return TRUE;
}

/* Our own file may be protected; that is meant for others. */
static BOOL DeleteOurs(STRPTR path)
{
	LONG err;
	if (DeleteFile(path)) return TRUE;
	err = IoErr();
	if (err != ERROR_DELETE_PROTECTED && err != ERROR_WRITE_PROTECTED) return FALSE;
	return SetProtection(path, 0) && DeleteFile(path);
}

static VOID FreeItems(struct Item *it)
{
	struct Item *nx;
	for (; it; it = nx) { nx = it->next; FreeMem(it, it->allocSize); }
}

/* Reads all entries, the LAST one first in the list.  FALSE if there is not
 * enough memory for all of them: a part of them must not be uninstalled, as
 * the record is put away afterwards. */
static BOOL ReadItems(BPTR fh, struct Item **list)
{
	struct NIFileEntry e;
	*list = NULL;
	while (MI_ReadNextEntry(fh, &e)) {
		STRPTR from[4], p;
		struct Item *it;
		ULONG size = sizeof(struct Item), i;
		char *out;

		from[0] = (STRPTR)e.Path; from[1] = (STRPTR)e.Name; from[2] = (STRPTR)e.Before; from[3] = (STRPTR)e.From;
		for (i = 0; i < 4; i++) for (p = from[i]; *p; p++) size++;
		it = AllocMem(size, MEMF_ANY);
		if (!it) { FreeItems(*list); *list = NULL; return FALSE; }
		it->allocSize = size;
		it->type = e.Type; it->flags = e.Flags;
		it->size = e.Size; it->checksum = e.Checksum;
		out = it->text;
		for (i = 0; i < 4; i++) {
			STRPTR start = (STRPTR)out;
			for (p = from[i]; *p; ) *out++ = *p++;
			*out++ = '\0';
			if (i == 0) it->path = start; else if (i == 1) it->name = start;
			else if (i == 2) it->before = start; else it->from = start;
		}
		it->next = *list;
		*list = it;
	}
	return TRUE;
}

static BOOL SameName(STRPTR a, STRPTR b)
{
	for (;; a++, b++) {
		char x = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
		char y = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
		if (x != y) return FALSE;
		if (!x) return TRUE;
	}
}

/* The files the Amiga boots with are never deleted, whatever the record says,
 * unless the old one is there to be put back. */
static BOOL IsBootFile(struct Item *list, struct Item *file)
{
	static STRPTR names[] = { (STRPTR)"S:Startup-Sequence", (STRPTR)"S:User-Startup", NULL };
	BPTR lock, other;
	BOOL boot = FALSE;
	UWORD i;
	for (i = 0; names[i]; i++) {
		if (!SameName(FilePart(file->path), FilePart(names[i]))) continue;
		lock = Lock(file->path, ACCESS_READ);
		other = Lock(names[i], ACCESS_READ);
		boot = lock && other && SameLock(lock, other) == LOCK_SAME;
		if (other) UnLock(other);
		if (lock) UnLock(lock);
		break;
	}
	for (; boot && list; list = list->next)
		if (list->type == NI_ENTRY_REPLACED && StrEq(list->path, file->path) && PathExists(list->from))
			boot = FALSE;
	return boot;
}

/* Undoes what is in the list, which has the last recorded item first: things
 * are undone in the opposite order, a file before the drawer it is in. */
static VOID RevertItems(struct Item *list, STRPTR pkgName, ULONG flags,
	ULONG *removedOut, ULONG *keptOut, ULONG *errorsOut, ULONG *modifiedOut)
{
	ULONG removed = 0, kept = 0, errors = 0, modified = 0;
	LONG delErr = 0;
	struct Item *e;
	APTR savedWindowPtr;

	SuppressVolumeRequests(&savedWindowPtr);

	for (e = list; e; e = e->next) {
		switch (e->type) {
		case NI_ENTRY_ASSIGN:
			if (!(flags & NIUF_DRYRUN))
				AssignLock(e->name, 0);
			break;

		case NI_ENTRY_FILE:
			if ((e->flags & NIF_SHARED) && II_IsReferenced(e->path, pkgName)) {
				kept++;
				break;
			}
			{
				/* Checksum==0 && Size==0 means "never tracked" (e.g.
				 * PrimRename's NI_RecordFile call, see prim_fs.c) --
				 * nothing to compare against, so always eligible for
				 * deletion. Otherwise, unless NIUF_FORCE, skip deleting
				 * a file whose on-disk content no longer matches what
				 * was installed: someone edited or replaced it since,
				 * and silently deleting it would be a surprise (e.g.
				 * a config file). Computed even under NIUF_DRYRUN so a
				 * PRETEND run's report is an accurate preview. */
				BOOL mismatch = FALSE;
				/* Workbench writes an icon again when its position is
				 * snapshotted: that is no reason to keep it. */
				if (!(flags & NIUF_FORCE) && !(e->checksum == 0 && e->size == 0) && !IsIcon(e->path)) {
					BOOL sumOk;
					ULONG onDisk = ComputeChecksum(e->path, &sumOk);
					mismatch = sumOk && (onDisk != e->checksum);
				}
				if (IsBootFile(list, e)) mismatch = TRUE;
				if (mismatch) {
					modified++;
				} else if (flags & (NIUF_DRYRUN | NIUF_KEEPFILES)) {
					removed++;
				} else if (DeleteOurs(e->path)) {
					removed++;
				} else if (!PathExists(e->path)) {
					/* Already gone: the script itself renamed or
					 * deleted it later on (rename/delete leave the
					 * original ENTRY in place, see prim_fs.c), or the
					 * user removed it.  Nothing left to undo. */
					removed++;
				} else {
					errors++;
				}
			}
			break;

		case NI_ENTRY_DIR:
			if (flags & (NIUF_DRYRUN | NIUF_KEEPFILES)) {
				removed++;
			} else if (DeleteDrawer(e->path)) {
				removed++;
			} else if ((delErr = IoErr()), !PathExists(e->path)) {
				removed++;              /* already gone, see above */
			} else if (delErr == ERROR_DIRECTORY_NOT_EMPTY) {
				/* Still holds things that are not ours: a system
				 * drawer the script copied into (SYS:Prefs, WBStartup)
				 * or another package's files.  Leaving it is the
				 * right outcome, not an error - report it as kept. */
				kept++;
				e->flags |= DIR_KEPT;
			} else {
				errors++;
			}
			break;

		case NI_ENTRY_RENAME:
		case NI_ENTRY_REPLACED: {
			/* Put back what was there under this name before, unless
			 * something is there still, or again. */
			BOOL rename = e->type == NI_ENTRY_RENAME;
			STRPTR now = rename ? e->path : e->from, was = rename ? e->from : e->path;
			if ((flags & (NIUF_DRYRUN | NIUF_KEEPFILES)) || PathExists(was) || !PathExists(now))
				break;
			if (!(rename ? Rename(now, was) != 0 : FC_MoveFile(now, was)))
				errors++;
			break;
		}

		case NI_ENTRY_TOOLTYPE:
			if (flags & NIUF_DRYRUN) {
				removed++;
			} else if (RevertTooltype(e->path, e->before)) {
				removed++;
			} else {
				errors++;
			}
			break;

		case NI_ENTRY_STARTUP:
			if (flags & NIUF_DRYRUN) {
				removed++;
			} else {
				/* If the same marker was re-applied later in this
				 * package's own install run (idempotent re-run, e.g.
				 * an upgrade re-running `startup` on an unchanged
				 * marker), both recordings point at the SAME physical
				 * block -- the later entry (processed first, since we
				 * walk in reverse) already removed it. Reverting the
				 * older one too would just fail to find a block that's
				 * legitimately already gone, a false error rather than
				 * a real one. */
				BOOL supersededByLater = FALSE;
				struct Item *k;
				for (k = list; k != e; k = k->next) {
					if (k->type == NI_ENTRY_STARTUP && StrEq(k->name, e->name)) {
						supersededByLater = TRUE;
						break;
					}
				}
				if (supersededByLater || SD_RevertDiff(pkgName, e->size)) { /* Size reused as DIFFID, see niapi.h */
					removed++;
				} else {
					errors++;
				}
			}
			break;

		default:
			break;
		}
	}

	/* A drawer can be on record after what is in it: a command made it, and
	 * the script copied into it before that was noticed. */
	for (e = list; e; e = e->next)
		if (e->type == NI_ENTRY_DIR && (e->flags & DIR_KEPT) && DeleteDrawer(e->path)) {
			kept--;
			removed++;
		}

	RestoreVolumeRequests(savedWindowPtr);

	*removedOut = removed;
	*keptOut = kept;
	*errorsOut = errors;
	*modifiedOut = modified;
}

LONG NI_UninstallPackage(STRPTR pkgName, ULONG flags, struct NIUninstallReport *reportOut)
{
	struct Item *items;
	BPTR fh;
	ULONG removed, kept, errors, modified;
	BOOL ok, aborted = FALSE;

	if (!pkgName)
		return FALSE;

	fh = MI_OpenEntries(pkgName);
	if (!fh) {
		/* Not a committed package -- maybe the record of an ABORTED
		 * install ("<pkg>.manifest.aborted": the script hit `abort`
		 * and the user chose to keep what was installed so far).  Its
		 * entries are still in place, and LIST flags it as
		 * [INSTALL INTERRUPTED] until it is dealt with; this is how. */
		fh = MI_OpenAbortedEntries(pkgName);
		if (!fh)
			return FALSE;
		aborted = TRUE;
	}
	ok = ReadItems(fh, &items);
	Close(fh);
	if (!ok)
		return FALSE;

	RevertItems(items, pkgName, flags, &removed, &kept, &errors, &modified);
	FreeItems(items);

	if (!(flags & NIUF_DRYRUN)) {
		if (aborted)
			ArchiveManifestSuffix(pkgName, (STRPTR)".manifest.aborted");
		else
			ArchiveManifest(pkgName);
		II_Rebuild();
	}

	if (reportOut) {
		reportOut->FilesRemoved = removed;
		reportOut->FilesKept = kept;
		reportOut->Errors = errors;
		reportOut->FilesModified = modified;
	}

	return TRUE;
}

/* Shared by NI_RollbackAbortedInstall (an in-progress session that
 * just hit `abort`) and NI_RollbackIncompleteByName (an ORPHANED
 * .manifest.partial found at the next NewInstall launch after a crash
 * or killed process -- no live session exists at all in that case,
 * just a package name read back via NI_OpenIncompleteList). Reverts
 * everything tracked so far via the same LIFO logic as a normal
 * uninstall, then discards the .manifest.partial entirely -- unlike a
 * normal uninstall's ArchiveManifest, there's no "this used to be
 * installed" record worth keeping once it's been fully rolled back. */
static VOID RollbackPartialByName(STRPTR pkgName)
{
	struct Item *items;
	BPTR fh;
	ULONG removed, kept, errors, modified;
	BOOL ok;
	char partialPath[NI_MAX_PATH];

	fh = MI_OpenPartialEntries(pkgName);
	if (fh) {
		ok = ReadItems(fh, &items);
		Close(fh);
		if (!ok)
			return;         /* the record stays, for another try */
		RevertItems(items, pkgName, 0, &removed, &kept, &errors, &modified);
		FreeItems(items);
	}

	/* Nothing worth archiving -- a fully rolled-back attempt leaves no
	 * "this used to be here" record to keep, unlike a real uninstall. */
	MI_PackagePath(partialPath, pkgName, (STRPTR)".manifest.partial");
	DeleteFile((STRPTR)partialPath);
}

/* Rolls back a session that hit `abort` mid-install (never reached
 * NI_CommitInstall). Takes ownership of and frees `session` either
 * way -- the caller (runscript.c) must not touch it again after this
 * call, same as NI_AbortInstall's own contract. */
VOID NI_RollbackAbortedInstall(APTR session)
{
	struct NISession *sess = (struct NISession *)session;

	if (!sess)
		return;

	/* sess->fh is still open for WRITING (append), positioned at
	 * end-of-file after everything recorded this session -- close it
	 * before RollbackPartialByName reopens the same physical file fresh
	 * for reading, same as MI_OpenEntries does for a committed
	 * .manifest. */
	NI_RecordStrays(sess);
	Close(sess->fh);

	RollbackPartialByName(sess->pkgName);

	NI_FreeSession(sess);
}

/* Same rollback, but for an ORPHANED .manifest.partial with no live
 * session at all -- the crash/killed-process case: a previous
 * NewInstall run never reached NI_CommitInstall/NI_AbortInstall before
 * the process itself died, so nothing ever ran the abort path above.
 * Surfaced via NI_OpenIncompleteList/NI_NextIncomplete (Status ==
 * NI_INCOMPLETE_PARTIAL) at the START of the NEXT NewInstall launch --
 * per the user's own explicit direction, a leftover partial install
 * should always get a chance at rollback, not silently sit there
 * forever until someone remembers to run UNINSTALL by hand. */
VOID NI_RollbackIncompleteByName(STRPTR pkgName)
{
	if (!pkgName)
		return;
	RollbackPartialByName(pkgName);
}
