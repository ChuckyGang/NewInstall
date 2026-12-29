#ifndef NIAPI_H
#define NIAPI_H

#include <exec/types.h>

/* The package database: records what is installed, lists it, uninstalls it.
 * All of that is in src/lib/, the rest of the program uses only the
 * functions below. */

/* -------------------------------------------------------------------
 * Data types shared by the query/record API. See docs/MANIFEST-FORMAT.md
 * for the on-disk shapes these mirror.
 * ------------------------------------------------------------------- */

#define NI_TRACKING_COMPLETE 0
#define NI_TRACKING_PARTIAL  1

#define NIF_SHARED  (1L << 0)  /* NI_RecordFile flags: needs refcounting */
#define NIF_PRIVATE (1L << 1)  /* NI_RecordFile flags: owned solely by this package */

#define NIUF_DRYRUN    (1L << 0)  /* NI_UninstallPackage flags: report only, change nothing */
#define NIUF_FORCE     (1L << 1)  /* NI_UninstallPackage flags: proceed past non-fatal errors */
#define NIUF_KEEPFILES (1L << 2)  /* NI_UninstallPackage flags: archive the manifest, don't delete files */

#define NI_ENTRY_DIR      0
#define NI_ENTRY_FILE     1
#define NI_ENTRY_ASSIGN   2
#define NI_ENTRY_TOOLTYPE 3
#define NI_ENTRY_STARTUP  4
#define NI_ENTRY_RENAME   5  /* From was renamed to Path; undone by renaming it back */
#define NI_ENTRY_REPLACED 6  /* Path was there already; From is the copy kept of it */

#define NI_MAX_NAME 64
/* 256, not the previous 108: 108 is fib_FileName's SINGLE-COMPONENT
 * limit (a real AmigaDOS constant), but this is used everywhere for
 * FULL accumulated paths (destination + "/Images/" + imageset + "/" +
 * filename, "Locale/Catalogs/portuguese/..." etc) -- a real conflation
 * of two different limits. Found while investigating a live MUI
 * install crash (AN_FreeTwice, "freeing memory already freed") that
 * first appeared during its much-deeper-than-usual Images/Locale
 * directory copying; not confirmed as the exact root cause, but 108 is
 * objectively wrong for this purpose regardless and a legitimate
 * truncation/overflow risk on its own. */
#define NI_MAX_PATH 256

struct NIPackageInfo {
	char  Name[NI_MAX_NAME];
	char  Version[32];
	char  Installed[24];   /* "YYYY-MM-DD HH:MM:SS" */
	char  Script[NI_MAX_PATH];
	ULONG Tracking;        /* NI_TRACKING_* -- PARTIAL if any NOTE= line is present, see NI_MarkIncompleteTracking */
	ULONG EntryCount;
	char  Notes[256];       /* accumulated NI_MarkIncompleteTracking reasons, "; "-separated; "" if none */
	char  InstalledFrom[NI_MAX_PATH]; /* the script's own containing directory (pathonly(scriptPath)) -- the source archive/drawer this package was installed from, not the script file itself. User's own idea: "keep a track of the path to FROM where it was installed." */
};

#define NI_MAX_TOOLTYPE 128

struct NIFileEntry {
	ULONG Type;             /* NI_ENTRY_* */
	char  Path[NI_MAX_PATH];
	char  Name[NI_MAX_NAME]; /* TYPE=ASSIGN: the assign name. Unused otherwise. */
	ULONG Flags;             /* NIF_* -- meaningful for TYPE=FILE only */
	ULONG Size;              /* TYPE=STARTUP: reused as the startupdiff DIFFID instead */
	ULONG Checksum;
	char  Before[NI_MAX_TOOLTYPE]; /* TYPE=TOOLTYPE: tooltypes before, ";"-joined. Unused otherwise. */
	char  From[NI_MAX_PATH]; /* TYPE=RENAME: the old name. TYPE=REPLACED: where the old file is kept. */
	char  After[NI_MAX_TOOLTYPE];  /* TYPE=TOOLTYPE: tooltypes after, ";"-joined. Unused otherwise. */
};

struct NIUninstallReport {
	ULONG FilesRemoved;
	ULONG FilesKept;     /* still referenced by another package (refcount > 0) */
	ULONG Errors;
	ULONG FilesModified; /* on-disk checksum no longer matches install-time record -- skipped
	                      * unless NIUF_FORCE (someone edited/replaced the file since install;
	                      * deleting it silently would be a surprise, e.g. for a config file) */
};

/* -------------------------------------------------------------------
 * Lifecycle -- one session per script run.
 * ------------------------------------------------------------------- */

/* (pkgName, pkgVersion, scriptPath) -> session (NULL on failure,
 * e.g. can't create SYS:Prefs/NewInstall/packages/<pkgName>.manifest.partial). */
APTR NI_BeginInstall(STRPTR pkgName, STRPTR pkgVersion, STRPTR scriptPath);

/* (session) -> success. Renames .partial -> .manifest, rebuilds
 * index/files.idx. session is invalid after this call either way. */
BOOL NI_CommitInstall(APTR session);

/* (session). Renames .partial -> .aborted (kept for forensic
 * inspection, not deleted). session is invalid after this call. */
VOID NI_AbortInstall(APTR session);

/* -------------------------------------------------------------------
 * Recording -- called by CLI primitives at the point of each disk
 * mutation, using the session from NI_BeginInstall. Each call appends
 * one ENTRY line and flushes immediately (crash-safety, see
 * docs/MANIFEST-FORMAT.md).
 * ------------------------------------------------------------------- */

/* (session, path) -> success. */
BOOL NI_RecordDir(APTR session, STRPTR path);

/* (session, path) -- this installation has made that drawer (also call
 * NI_RecordDir()).  What commands that the script runs, such as an unpacker,
 * leave in it is found and recorded at the end. */
VOID NI_DrawerMade(APTR session, STRPTR path);

/* (session, path, flags(NIF_*), size, checksum) -> success. */
BOOL NI_RecordFile(APTR session, STRPTR path, ULONG flags, ULONG size, ULONG checksum);

/* (session, oldPath, newPath) -> success.  A file or drawer was renamed. */
BOOL NI_RecordRename(APTR session, STRPTR oldPath, STRPTR newPath);

/* (session, path) -> NI_REPLACE_*.  To be called BEFORE an existing file is
 * overwritten.  A file that was on the disk before any recorded installation
 * is copied to NI_BACKUP_DIR and recorded, so that uninstalling can put it
 * back.  After NI_REPLACE_FAILED the new file must not be recorded: it would
 * be deleted some day without anything to put in its place. */
#define NI_REPLACE_NONE   0  /* not there, or it came with a package */
#define NI_REPLACE_SAVED  1
#define NI_REPLACE_FAILED 2
LONG NI_SaveReplaced(APTR session, STRPTR path);

/* (session, name, path) -> success. */
BOOL NI_RecordAssign(APTR session, STRPTR name, STRPTR path);

/* (session, reason). Appends a NOTE= line to the open manifest and
 * flips its TRACKING to PARTIAL (detected by MI_ReadPackageInfo scanning
 * for any NOTE= line, since the header's TRACKING= was already written
 * at NI_BeginInstall time and can't be retroactively edited in an
 * append-only file -- see docs/MANIFEST-FORMAT.md). Called by
 * prim_escape.c before shelling out via execute/run/rexx, since those
 * can do arbitrary filesystem work this interpreter has no way to see. */
VOID NI_MarkIncompleteTracking(APTR session, STRPTR reason);

/* (session, iconPath, beforeTags, afterTags) -> success.
 * Appends TYPE=TOOLTYPE PATH=iconPath BEFORE=beforeTags
 * AFTER=afterTags. beforeTags/afterTags are ";"-joined tooltype
 * snapshots (see prim_tooltype.c). */
BOOL NI_RecordTooltypeEdit(APTR session, STRPTR iconPath, STRPTR beforeTags, STRPTR afterTags);

/* (session, marker, blockText) -> diffId (0 on failure).
 * Writes startup/<pkg>.startupdiff (appending a new BLOCK if the package
 * already has one or more) and an ENTRY TYPE=STARTUP MARKER=marker
 * DIFFID=diffId line in the manifest. blockText is the marker-delimited
 * block as it should appear in S:startup-sequence, INCLUDING the
 * ";BEGIN marker"/";END marker" lines (prim_startup.c builds those) --
 * this call only records, prim_startup.c performs the actual insert/
 * update against S:startup-sequence itself. */
LONG NI_RecordStartupDiff(APTR session, STRPTR marker, STRPTR blockText);

/* -------------------------------------------------------------------
 * Query -- reads committed state (packages/*.manifest, index/files.idx),
 * no session needed.
 * ------------------------------------------------------------------- */

/* () -> iterator (NULL if packages/ doesn't exist or is empty). */
APTR NI_OpenPackageList(VOID);

/* (iter) -> next package name, or NULL when exhausted. Pointer is
 * valid only until the next NI_NextPackageName/NI_ClosePackageList call
 * on this iterator. */
STRPTR NI_NextPackageName(APTR iter);

/* (iter). */
VOID NI_ClosePackageList(APTR iter);

/* (pkgName, out) -> success (FALSE if no such package). */
BOOL NI_GetPackageInfo(STRPTR pkgName, struct NIPackageInfo *out);

/* (pkgName) -> iterator (NULL if no such package). */
APTR NI_OpenPackageFiles(STRPTR pkgName);

/* (iter, out) -> success (FALSE when exhausted). */
BOOL NI_NextPackageFile(APTR iter, struct NIFileEntry *out);

/* (iter). */
VOID NI_ClosePackageFiles(APTR iter);

/* (path) -> refcount (0 if the path isn't a SHARED entry in any
 * committed manifest -- includes genuinely-untracked paths). */
LONG NI_GetFileRefCount(STRPTR path);

/* (path, excludingPkg) -> TRUE if some package OTHER than
 * excludingPkg still references path. excludingPkg may be NULL. */
BOOL NI_IsFileReferenced(STRPTR path, STRPTR excludingPkg);

/* () -> success. Wholesale-rebuilds index/files.idx by scanning every
 * packages/*.manifest -- what `NewInstall VERIFY REBUILDINDEX` calls;
 * also invoked automatically after NI_CommitInstall/NI_UninstallPackage,
 * so this is only needed to recover from external tampering with the
 * packages/ directory. */
BOOL NI_RebuildIndex(VOID);

/* -------------------------------------------------------------------
 * Uninstall.
 * ------------------------------------------------------------------- */

/* (pkgName, flags(NIUF_*), reportOut) -> success. Walks the
 * package's ENTRY lines in reverse (LIFO), decrements index/files.idx
 * refcounts, physically deletes a FILE/DIR only when its refcount hits 0,
 * removes ASSIGNs, then archives the manifest to archive/<pkg>-
 * <timestamp>.manifest (never hard-deleted). reportOut may be NULL. */
LONG NI_UninstallPackage(STRPTR pkgName, ULONG flags, struct NIUninstallReport *reportOut);

/* -------------------------------------------------------------------
 * Incomplete installs -- packages/*.manifest.partial (crashed or reset
 * mid-script, see NI_BeginInstall) and packages/*.aborted (NI_AbortInstall
 * or an explicit (abort) primitive). Distinct from NI_TRACKING_PARTIAL
 * (a COMMITTED manifest containing a NOTE=, e.g. from an execute/run/rexx
 * escape hatch) -- these are installs that never committed at all. See
 * docs/MANIFEST-FORMAT.md's crash-safety principle.
 * ------------------------------------------------------------------- */

#define NI_INCOMPLETE_PARTIAL 0  /* .manifest.partial -- interrupted mid-script */
#define NI_INCOMPLETE_ABORTED 1  /* .aborted -- NI_AbortInstall ran to completion */

struct NIIncompleteInfo {
	char  Name[NI_MAX_NAME];
	ULONG Status;     /* NI_INCOMPLETE_* */
	ULONG EntryCount; /* ENTRY lines recorded before the interruption */
	BOOL  Running;    /* being installed right now by another NewInstall */
};

/* () -> iterator, or NULL. */
APTR NI_OpenIncompleteList(VOID);

/* (iter, out) -> TRUE and *out filled, or FALSE at end of list. */
BOOL NI_NextIncomplete(APTR iter, struct NIIncompleteInfo *out);

/* (iter). */
VOID NI_CloseIncompleteList(APTR iter);

/* (session). Rolls back everything tracked so far this session (LIFO
 * revert, same logic as NI_UninstallPackage) instead of just abandoning
 * it like NI_AbortInstall does -- used when a script hits `abort` (or a
 * dialog's own Abort option, see prim_ask.c) and the user chooses to
 * roll back rather than leave a partial install in place. Deletes
 * .manifest.partial outright afterward (nothing worth archiving once
 * fully rolled back, unlike a normal uninstall). session is invalid
 * after this call either way. */
VOID NI_RollbackAbortedInstall(APTR session);

/* (pkgName). Same rollback as NI_RollbackAbortedInstall, but for an
 * ORPHANED .manifest.partial found via NI_OpenIncompleteList (Status ==
 * NI_INCOMPLETE_PARTIAL) with no live session at all -- the crash/
 * killed-process case, where a previous run never reached
 * NI_CommitInstall or NI_AbortInstall before the process itself died.
 * Meant to be offered at the START of the next NewInstall launch, not
 * mid-script. A no-op if pkgName has no .manifest.partial. */
VOID NI_RollbackIncompleteByName(STRPTR pkgName);

#endif /* NIAPI_H */
