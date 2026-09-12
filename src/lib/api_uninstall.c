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
#include "nisession.h"

/* Bound on entries-per-package for the reverse-walk buffer. Was 128
 * (traded down from Phase 1-3's original 512 to keep the worst-case
 * buffer a more 68000-friendly ~55KB instead of ~225KB) -- found badly
 * insufficient via a real RTGMaster uninstall once copyfiles' `(all)`
 * flag actually worked: that one script's DevDocs/Includes/Demos/
 * Goodies/rtgc2p trees alone need ~180-200 manifest entries, so the
 * silent `count < NI_MAX_UNINSTALL_ENTRIES` cap below quietly stopped
 * reading the manifest partway through -- everything recorded after
 * that point was never even looked at, let alone deleted, with no error
 * reported (a real uninstall showed "Removed: 126 Errors: 2" while
 * leaving most of Goodies and part of Demos behind on disk). This is
 * the exact same category of bug parser.c's MAX_LIST_CHILDREN/
 * MAX_PROGRAM_STATEMENTS caps had (see its own comment) -- restored
 * back to 512 (now ~225KB, worth it for correctness) plus a loud
 * warning below if even that isn't enough, rather than silently doing
 * a partial job again. */
#define NI_MAX_UNINSTALL_ENTRIES 512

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
 * This runs in the CALLING PROCESS's context (an LVO call, not a
 * separate task), so FindTask(NULL) here is the same process the CLI
 * side's own helper would see. */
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
 * PrimGetsum use at install time -- duplicated rather than shared across
 * the library/CLI boundary (no LVO call exists for it, and it's five
 * lines). Returns 0 (and *ok = FALSE) if path can't be opened, so a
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

/* Shared by NI_UninstallPackageImpl (a normal, already-committed
 * package) and NI_RollbackAbortedInstallImpl (a script that hit
 * `abort` mid-install, rolling back everything tracked so far instead
 * of leaving it in place) -- the actual "walk entries backwards,
 * revert each" logic is identical either way, only WHERE the entries
 * came from differs (a committed .manifest vs. a not-yet-committed
 * .manifest.partial). Reverse order (LIFO): entries were recorded in
 * execution order, so walking backwards undoes dependent operations
 * (e.g. a file inside a directory) before the thing they depended on
 * (the directory itself), which is what lets DeleteFile() on a DIR
 * entry succeed -- see docs/MANIFEST-FORMAT.md. */
static VOID RevertEntriesInReverse(struct NIFileEntry *entries, LONG count, STRPTR pkgName, ULONG flags,
	ULONG *removedOut, ULONG *keptOut, ULONG *errorsOut, ULONG *modifiedOut)
{
	ULONG removed = 0, kept = 0, errors = 0, modified = 0;
	LONG i, delErr = 0;
	APTR savedWindowPtr;

	SuppressVolumeRequests(&savedWindowPtr);

	for (i = count - 1; i >= 0; i--) {
		struct NIFileEntry *e = &entries[i];

		switch (e->Type) {
		case NI_ENTRY_ASSIGN:
			if (!(flags & NIUF_DRYRUN))
				AssignLock(e->Name, 0);
			break;

		case NI_ENTRY_FILE:
			if ((e->Flags & NIF_SHARED) && II_IsReferenced(e->Path, pkgName)) {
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
				if (!(flags & NIUF_FORCE) && !(e->Checksum == 0 && e->Size == 0)) {
					BOOL sumOk;
					ULONG onDisk = ComputeChecksum(e->Path, &sumOk);
					mismatch = sumOk && (onDisk != e->Checksum);
				}
				if (mismatch) {
					modified++;
				} else if (flags & (NIUF_DRYRUN | NIUF_KEEPFILES)) {
					removed++;
				} else if (DeleteFile(e->Path)) {
					removed++;
				} else if (!PathExists(e->Path)) {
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
			} else if (DeleteFile(e->Path)) {
				removed++;
			} else if ((delErr = IoErr()), !PathExists(e->Path)) {
				removed++;              /* already gone, see above */
			} else if (delErr == ERROR_DIRECTORY_NOT_EMPTY) {
				/* Still holds things that are not ours: a system
				 * drawer the script copied into (SYS:Prefs, WBStartup)
				 * or another package's files.  Leaving it is the
				 * right outcome, not an error - report it as kept. */
				kept++;
			} else {
				errors++;
			}
			break;

		case NI_ENTRY_TOOLTYPE:
			if (flags & NIUF_DRYRUN) {
				removed++;
			} else if (RevertTooltype(e->Path, e->Before)) {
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
				LONG k;
				for (k = i + 1; k < count; k++) {
					if (entries[k].Type == NI_ENTRY_STARTUP && StrEq(entries[k].Name, e->Name)) {
						supersededByLater = TRUE;
						break;
					}
				}
				if (supersededByLater || SD_RevertDiff(pkgName, e->Size)) { /* Size reused as DIFFID, see niapi.h */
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

	RestoreVolumeRequests(savedWindowPtr);

	*removedOut = removed;
	*keptOut = kept;
	*errorsOut = errors;
	*modifiedOut = modified;
}

LONG NI_UninstallPackageImpl(STRPTR pkgName, ULONG flags, struct NIUninstallReport *reportOut)
{
	struct NIFileEntry *entries;
	BPTR fh;
	ULONG count = 0;
	ULONG removed, kept, errors, modified;
	BOOL aborted = FALSE;

	if (!pkgName)
		return FALSE;

	entries = AllocMem(sizeof(struct NIFileEntry) * NI_MAX_UNINSTALL_ENTRIES, MEMF_CLEAR);
	if (!entries)
		return FALSE;

	fh = MI_OpenEntries(pkgName);
	if (!fh) {
		/* Not a committed package -- maybe the record of an ABORTED
		 * install ("<pkg>.manifest.aborted": the script hit `abort`
		 * and the user chose to keep what was installed so far).  Its
		 * entries are still in place, and LIST flags it as
		 * [INSTALL INTERRUPTED] until it is dealt with; this is how. */
		fh = MI_OpenAbortedEntries(pkgName);
		if (!fh) {
			FreeMem(entries, sizeof(struct NIFileEntry) * NI_MAX_UNINSTALL_ENTRIES);
			return FALSE;
		}
		aborted = TRUE;
	}
	while (count < NI_MAX_UNINSTALL_ENTRIES && MI_ReadNextEntry(fh, &entries[count]))
		count++;
	if (count >= NI_MAX_UNINSTALL_ENTRIES) {
		/* Still more to read past the cap -- rather than silently
		 * repeat the exact bug this cap was just raised to fix, say
		 * so loudly: whatever's beyond this point won't be touched. */
		struct NIFileEntry extra;
		if (MI_ReadNextEntry(fh, &extra))
			Printf("Warning: %s has more than %ld tracked items -- some may not be uninstalled.\n",
				(ULONG)pkgName, (ULONG)NI_MAX_UNINSTALL_ENTRIES);
	}
	Close(fh);

	RevertEntriesInReverse(entries, (LONG)count, pkgName, flags, &removed, &kept, &errors, &modified);

	FreeMem(entries, sizeof(struct NIFileEntry) * NI_MAX_UNINSTALL_ENTRIES);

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

/* Shared by NI_RollbackAbortedInstallImpl (an in-progress session that
 * just hit `abort`) and NI_RollbackIncompleteByNameImpl (an ORPHANED
 * .manifest.partial found at the next NewInstall launch after a crash
 * or killed process -- no live session exists at all in that case,
 * just a package name read back via NI_OpenIncompleteList). Reverts
 * everything tracked so far via the same LIFO logic as a normal
 * uninstall, then discards the .manifest.partial entirely -- unlike a
 * normal uninstall's ArchiveManifest, there's no "this used to be
 * installed" record worth keeping once it's been fully rolled back. */
static VOID RollbackPartialByName(STRPTR pkgName)
{
	struct NIFileEntry *entries;
	BPTR fh;
	ULONG count = 0;
	ULONG removed, kept, errors, modified;
	char partialPath[NI_MAX_PATH];

	entries = AllocMem(sizeof(struct NIFileEntry) * NI_MAX_UNINSTALL_ENTRIES, MEMF_CLEAR);
	if (entries) {
		fh = MI_OpenPartialEntries(pkgName);
		if (fh) {
			while (count < NI_MAX_UNINSTALL_ENTRIES && MI_ReadNextEntry(fh, &entries[count]))
				count++;
			Close(fh);

			RevertEntriesInReverse(entries, (LONG)count, pkgName, 0, &removed, &kept, &errors, &modified);
		}
		FreeMem(entries, sizeof(struct NIFileEntry) * NI_MAX_UNINSTALL_ENTRIES);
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
VOID NI_RollbackAbortedInstallImpl(APTR session)
{
	struct NISession *sess = (struct NISession *)session;

	if (!sess)
		return;

	/* sess->fh is still open for WRITING (append), positioned at
	 * end-of-file after everything recorded this session -- close it
	 * before RollbackPartialByName reopens the same physical file fresh
	 * for reading, same as MI_OpenEntries does for a committed
	 * .manifest. */
	Close(sess->fh);

	RollbackPartialByName(sess->pkgName);

	FreeMem(sess, sizeof(struct NISession));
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
VOID NI_RollbackIncompleteByNameImpl(STRPTR pkgName)
{
	if (!pkgName)
		return;
	RollbackPartialByName(pkgName);
}
