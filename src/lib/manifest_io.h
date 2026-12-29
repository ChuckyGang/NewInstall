#ifndef MANIFEST_IO_H
#define MANIFEST_IO_H

#include <exec/types.h>
#include <dos/dos.h>

#include "niapi.h"

/* TEMPORARY (per user request, for easy debugging visibility while
 * real-world-testing against actual Aminet scripts): S:NewInstall
 * instead of the originally-planned SYS:Prefs/NewInstall. A properly
 * configurable root (e.g. honoring a real NEWINSTALL: assign, not just
 * a documented workaround) is a real future improvement, not done yet. */
#define NI_ROOT_PATH    "S:NewInstall"
#define NI_PACKAGES_DIR NI_ROOT_PATH "/packages"
#define NI_ARCHIVE_DIR  NI_ROOT_PATH "/archive"
#define NI_ARCHIVE_NAME_MAX 10  /* with "-yyyymmdd-hhmmss.old" it is 30 */
#define NI_INDEX_DIR    NI_ROOT_PATH "/index"
#define NI_STARTUP_DIR  NI_ROOT_PATH "/startup"
/* The longest line in a record: two paths and some words. */
#define NI_LINE_SIZE    (2 * NI_MAX_PATH + 100)
/* What was on the disk before a package replaced it.  Made when needed. */
#define NI_BACKUP_DIR   NI_ROOT_PATH "/backup"
#define NI_INDEX_FILE   NI_INDEX_DIR "/files.idx"

/* Creates NI_ROOT_PATH and its four subdirectories if missing; a no-op
 * (returns TRUE) if they already exist. */
BOOL MI_EnsureRoot(VOID);

/* out = NI_PACKAGES_DIR "/" pkgName suffix (e.g. suffix=".manifest" or
 * ".manifest.partial"), bounds-checked to NI_MAX_PATH. */
VOID MI_PackagePath(char *out, STRPTR pkgName, STRPTR suffix);

/* pkgName in at most max characters, see manifest_io.c.  out has NI_MAX_NAME. */
VOID MI_ShortName(char *out, STRPTR pkgName, ULONG max);
/* dir "/" pkgName (at most max characters) suffix.  out has NI_MAX_PATH. */
VOID MI_RecordPath(char *out, STRPTR dir, STRPTR pkgName, STRPTR suffix, ULONG max);
/* The package of a file in NI_PACKAGES_DIR.  out has NI_MAX_NAME. */
VOID MI_PackageName(char *out, STRPTR fileName, ULONG suffixLen);

/* ---- writing (used by api_register.c/api_record.c) ------------------ */

/* Creates packages/<pkgName>.manifest.partial and writes the header
 * block (PACKAGE/VERSION/INSTALLED/SCRIPT/TRACKING/NOTES + blank line).
 * Returns an open, write-positioned file handle, or 0 on failure. */
BPTR MI_CreatePartial(STRPTR pkgName, STRPTR pkgVersion, STRPTR scriptPath);

/* Appends "ENTRY " + fields + "\n" to fh and flushes. fields is written
 * verbatim (caller builds the TYPE=... PATH="..." ... token string). */
BOOL MI_AppendEntry(BPTR fh, STRPTR fields);

/* Appends "NOTE=<text>\n" to fh and flushes -- used by
 * NI_MarkIncompleteTracking. Detected by MI_ReadPackageInfo (any NOTE=
 * line found while scanning the entries section flips Tracking to
 * PARTIAL and accumulates into out->Notes), since the header's
 * TRACKING= field was already written at MI_CreatePartial time and this
 * is an append-only format -- see docs/MANIFEST-FORMAT.md. */
BOOL MI_AppendNote(BPTR fh, STRPTR text);

/* Writes "END\n", closes fh, renames <pkgName>.manifest.partial ->
 * <pkgName>.manifest (atomic AmigaDOS Rename()). */
BOOL MI_FinishAndCommit(BPTR fh, STRPTR pkgName);

/* Closes fh, renames <pkgName>.manifest.partial -> .aborted (kept, not
 * deleted). */
VOID MI_FinishAndAbort(BPTR fh, STRPTR pkgName);

/* ---- reading (used by api_query.c/api_uninstall.c) ------------------- */

/* Opens packages/<pkgName>.manifest, parses the header block into *out.
 * out->EntryCount is filled by counting ENTRY lines (the file is scanned
 * twice: once for the count, once positioned for the caller to read
 * entries -- simpler than tracking counts incrementally, and manifests
 * are small). Returns FALSE if the package doesn't exist or the manifest
 * doesn't parse. */
BOOL MI_ReadPackageInfo(STRPTR pkgName, struct NIPackageInfo *out);

/* Opens packages/<pkgName>.manifest and positions past the header block,
 * ready for MI_ReadNextEntry calls. Returns 0 on failure. */
BPTR MI_OpenEntries(STRPTR pkgName);

/* Same as MI_OpenEntries, but for packages/<pkgName>.manifest.partial --
 * a session that was ABORTED mid-install (never committed) instead of a
 * normal, already-installed package. Used by NI_RollbackAbortedInstall
 * to walk and revert everything tracked so far when the user chooses to
 * roll back an aborted install, reusing the exact same entry format
 * (MI_ReadNextEntry already tolerates a truncated .partial with no
 * trailing "END" line). */
BPTR MI_OpenPartialEntries(STRPTR pkgName);
/* Same for "<pkg>.manifest.aborted" -- the record kept when a script hit
 * `abort` and the user declined the immediate rollback; its entries are
 * still in place on disk, so UNINSTALL can revert them later. */
BPTR MI_OpenAbortedEntries(STRPTR pkgName);

/* Reads and parses the next "ENTRY ..." line into *out. Returns FALSE at
 * "END" or EOF (a truncated .partial file with no END line is treated
 * the same as EOF, not an error -- see docs/MANIFEST-FORMAT.md). */
BOOL MI_ReadNextEntry(BPTR fh, struct NIFileEntry *out);

/* ---- low-level helpers, also used by index_io.c ---------------------- */

/* Like fgets(): reads one line (any trailing CR/LF stripped) into buf.
 * Returns FALSE at EOF. */
BOOL MI_ReadLine(BPTR fh, char *buf, ULONG bufSize);

/* Finds "KEY=value" or `KEY="quoted value"` in line (whitespace-
 * separated tokens, matching DiskPart's script.c token conventions).
 * Copies the unquoted value into out (truncated to fit outSize) and
 * returns TRUE, or returns FALSE (out left untouched) if key isn't
 * present in line. */
BOOL MI_GetToken(STRPTR line, STRPTR key, char *out, ULONG outSize);

/* Decimal/8-digit-hex formatting, exposed so api_record.c can build
 * ENTRY field strings (SIZE=.../CHECKSUM=...) without its own copy of
 * these conversions. Returns the number of digits written (MI_FormatDec
 * only; MI_FormatHex8 always writes exactly 8). */
ULONG MI_FormatDec(ULONG val, char *out);
VOID  MI_FormatHex8(ULONG val, char *out);

/* "YYYYMMDD-HHMMSS", filename-safe current timestamp (>= 16 byte out
 * buffer), used for archive/<pkg>-<timestamp>.manifest names. */
VOID MI_FormatFileStamp(char *out);

#endif /* MANIFEST_IO_H */
