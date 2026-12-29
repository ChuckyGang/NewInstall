/* NI_RecordDir / NI_RecordFile / NI_RecordAssign / NI_RecordTooltypeEdit
 * / NI_RecordStartupDiff -- append one ENTRY line to the session's open
 * manifest, per docs/MANIFEST-FORMAT.md.
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "niapi.h"
#include "manifest_io.h"
#include "nisession.h"
#include "startup_diff.h"
#include "filecopy.h"

static VOID AppendStr(char *buf, ULONG *pos, ULONG bufSize, STRPTR s)
{
	while (*s && *pos < bufSize - 1)
		buf[(*pos)++] = *s++;
}

/* AmigaDOS path comparison is case-insensitive (see index_io.c's own
 * StrEq/its comment) -- the dedup check below must match that. */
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

BOOL NI_RecordDir(APTR session, STRPTR path)
{
	struct NISession *sess = (struct NISession *)session;
	char line[NI_LINE_SIZE];
	ULONG pos = 0;
	ULONG i;

	if (!sess || !path)
		return FALSE;

	/* The same directory (e.g. a shared LIBS: subdirectory several
	 * copylib calls in one script all land in) recorded more than once
	 * is harmless at install time, but NI_UninstallPackage's LIFO
	 * walk then attempts DeleteFile() on the same already-deleted path
	 * a second time, which fails and inflates the uninstall report's
	 * Errors count for something that isn't really an error -- found
	 * via a real RTGMaster uninstall reporting "Errors: 4" that traced
	 * back to exactly four such duplicate DIR entries (libs:rtg
	 * recorded once per copylib call into it -- four calls; libs:rtgc2p
	 * recorded once via copyfiles and again via an explicit makedir). */
	for (i = 0; i < sess->recordedDirCount; i++) {
		if (StrEqCI(sess->recordedDirs[i], path))
			return TRUE; /* already tracked this session -- nothing new to record */
	}
	if (sess->recordedDirCount < NI_SESSION_MAX_DIRS) {
		ULONG j = 0;
		STRPTR p;
		for (p = path; *p && j < NI_MAX_PATH - 1;) sess->recordedDirs[sess->recordedDirCount][j++] = *p++;
		sess->recordedDirs[sess->recordedDirCount][j] = '\0';
		sess->recordedDirCount++;
	}
	/* Table full: fall through and record anyway rather than silently
	 * dropping a genuinely new directory -- worst case is a rare
	 * duplicate ENTRY beyond the cap, exactly today's tolerated status
	 * quo for a directory this many-deep into one script. */

	AppendStr(line, &pos, sizeof(line), (STRPTR)"TYPE=DIR PATH=\"");
	AppendStr(line, &pos, sizeof(line), path);
	AppendStr(line, &pos, sizeof(line), (STRPTR)"\"");
	line[pos] = '\0';

	return MI_AppendEntry(sess->fh, line);
}

/* ---- which files came with a package --------------------------------- */

static struct NIKnownFile **KnownBucket(struct NISession *sess, STRPTR path)
{
	ULONG hash = 0;
	for (; *path; path++)
		hash = hash * 31 + (ULONG)((*path >= 'a' && *path <= 'z') ? *path - 32 : *path);
	return sess->known + hash % NI_KNOWN_BUCKETS;
}

static BOOL IsKnown(struct NISession *sess, STRPTR path)
{
	struct NIKnownFile *k;
	if (!sess->known) return FALSE;
	for (k = *KnownBucket(sess, path); k; k = k->next)
		if (StrEqCI((STRPTR)k->path, path)) return TRUE;
	return FALSE;
}

static VOID AddKnown(struct NISession *sess, STRPTR path)
{
	struct NIKnownFile *k, **bucket;
	ULONG len = 0, i;
	if (!sess->known)
		sess->known = AllocMem(sizeof(struct NIKnownFile *) * NI_KNOWN_BUCKETS, MEMF_CLEAR);
	if (!sess->known || IsKnown(sess, path)) return;
	while (path[len]) len++;
	k = AllocMem(sizeof(struct NIKnownFile) + len, MEMF_ANY);
	if (!k) return;
	k->allocSize = sizeof(struct NIKnownFile) + len;
	for (i = 0; i <= len; i++) k->path[i] = path[i];
	bucket = KnownBucket(sess, path);
	k->next = *bucket;
	*bucket = k;
}

static VOID ReadKnown(struct NISession *sess)
{
	APTR iter = NI_OpenPackageList();
	STRPTR name;
	struct NIIncompleteInfo inc;
	struct NIFileEntry *e = AllocMem(sizeof(struct NIFileEntry), MEMF_ANY);
	BPTR fh;

	sess->knownRead = TRUE;
	if (iter) {
		while (e && (name = NI_NextPackageName(iter)) != NULL)
			if ((fh = MI_OpenEntries(name)) != 0) {
				while (MI_ReadNextEntry(fh, e))
					if (e->Type == NI_ENTRY_FILE) AddKnown(sess, (STRPTR)e->Path);
				Close(fh);
			}
		NI_ClosePackageList(iter);
	}
	/* and what an aborted installation left there */
	iter = NI_OpenIncompleteList();
	if (iter) {
		while (e && NI_NextIncomplete(iter, &inc))
			if (inc.Status == NI_INCOMPLETE_ABORTED && (fh = MI_OpenAbortedEntries((STRPTR)inc.Name)) != 0) {
				while (MI_ReadNextEntry(fh, e))
					if (e->Type == NI_ENTRY_FILE) AddKnown(sess, (STRPTR)e->Path);
				Close(fh);
			}
		NI_CloseIncompleteList(iter);
	}
	if (e) FreeMem(e, sizeof(struct NIFileEntry));
}

static BOOL FileExists(STRPTR path)
{
	BPTR lock = Lock(path, ACCESS_READ);
	if (lock) UnLock(lock);
	return lock != 0;
}

static BOOL RecordPair(struct NISession *sess, STRPTR type, STRPTR path, STRPTR from)
{
	char line[NI_LINE_SIZE];
	ULONG pos = 0;
	AppendStr(line, &pos, sizeof(line), (STRPTR)"TYPE=");
	AppendStr(line, &pos, sizeof(line), type);
	AppendStr(line, &pos, sizeof(line), (STRPTR)" PATH=\"");
	AppendStr(line, &pos, sizeof(line), path);
	AppendStr(line, &pos, sizeof(line), (STRPTR)"\" FROM=\"");
	AppendStr(line, &pos, sizeof(line), from);
	AppendStr(line, &pos, sizeof(line), (STRPTR)"\"");
	line[pos] = '\0';
	return MI_AppendEntry(sess->fh, line);
}

BOOL NI_RecordRename(APTR session, STRPTR oldPath, STRPTR newPath)
{
	struct NISession *sess = (struct NISession *)session;
	if (!sess || !oldPath || !newPath)
		return FALSE;
	/* whoever overwrites it later has to know whose it is */
	if (IsKnown(sess, oldPath)) AddKnown(sess, newPath);
	return RecordPair(sess, (STRPTR)"RENAME", newPath, oldPath);
}

LONG NI_SaveReplaced(APTR session, STRPTR path)
{
	struct NISession *sess = (struct NISession *)session;
	char backup[64], num[12];
	ULONG pos;
	BPTR dir;

	if (!sess || !path || !FileExists(path))
		return NI_REPLACE_NONE;
	if (!sess->knownRead) ReadKnown(sess);
	if (IsKnown(sess, path))
		return NI_REPLACE_NONE;

	dir = CreateDir((STRPTR)NI_BACKUP_DIR);
	if (dir) UnLock(dir);
	do {
		pos = 0;
		AppendStr(backup, &pos, sizeof(backup), (STRPTR)NI_BACKUP_DIR "/");
		MI_FormatDec(++sess->backupNumber, num);
		AppendStr(backup, &pos, sizeof(backup), num);
		backup[pos] = '\0';
	} while (FileExists((STRPTR)backup));
	if (!FC_CopyFile(path, (STRPTR)backup))
		return NI_REPLACE_FAILED;
	if (!RecordPair(sess, (STRPTR)"REPLACED", path, (STRPTR)backup))
		return NI_REPLACE_FAILED;
	AddKnown(sess, path);           /* from now on it is ours */
	return NI_REPLACE_SAVED;
}

BOOL NI_RecordFile(APTR session, STRPTR path, ULONG flags, ULONG size, ULONG checksum)
{
	struct NISession *sess = (struct NISession *)session;
	char line[NI_LINE_SIZE];
	char num[12];
	ULONG pos = 0;

	if (!sess || !path)
		return FALSE;
	AddKnown(sess, path);

	AppendStr(line, &pos, sizeof(line), (STRPTR)"TYPE=FILE PATH=\"");
	AppendStr(line, &pos, sizeof(line), path);
	AppendStr(line, &pos, sizeof(line), (STRPTR)"\" SHARED=");
	AppendStr(line, &pos, sizeof(line), (flags & NIF_SHARED) ? (STRPTR) "YES" : (STRPTR) "NO");
	AppendStr(line, &pos, sizeof(line), (STRPTR)" SIZE=");
	MI_FormatDec(size, num);
	AppendStr(line, &pos, sizeof(line), num);
	AppendStr(line, &pos, sizeof(line), (STRPTR)" CHECKSUM=");
	MI_FormatHex8(checksum, num);
	AppendStr(line, &pos, sizeof(line), num);
	line[pos] = '\0';

	return MI_AppendEntry(sess->fh, line);
}

VOID NI_MarkIncompleteTracking(APTR session, STRPTR reason)
{
	struct NISession *sess = (struct NISession *)session;

	if (!sess)
		return;

	MI_AppendNote(sess->fh, reason ? reason : (STRPTR)"execute/run/rexx used");
}

BOOL NI_RecordAssign(APTR session, STRPTR name, STRPTR path)
{
	struct NISession *sess = (struct NISession *)session;
	char line[NI_LINE_SIZE];
	ULONG pos = 0;

	if (!sess || !name || !path)
		return FALSE;

	AppendStr(line, &pos, sizeof(line), (STRPTR)"TYPE=ASSIGN NAME=\"");
	AppendStr(line, &pos, sizeof(line), name);
	AppendStr(line, &pos, sizeof(line), (STRPTR)"\" PATH=\"");
	AppendStr(line, &pos, sizeof(line), path);
	AppendStr(line, &pos, sizeof(line), (STRPTR)"\"");
	line[pos] = '\0';

	return MI_AppendEntry(sess->fh, line);
}

BOOL NI_RecordTooltypeEdit(APTR session, STRPTR iconPath, STRPTR beforeTags, STRPTR afterTags)
{
	struct NISession *sess = (struct NISession *)session;
	char line[NI_LINE_SIZE];
	ULONG pos = 0;

	if (!sess || !iconPath)
		return FALSE;

	AppendStr(line, &pos, sizeof(line), (STRPTR)"TYPE=TOOLTYPE PATH=\"");
	AppendStr(line, &pos, sizeof(line), iconPath);
	AppendStr(line, &pos, sizeof(line), (STRPTR)"\" BEFORE=\"");
	AppendStr(line, &pos, sizeof(line), beforeTags ? beforeTags : (STRPTR)"");
	AppendStr(line, &pos, sizeof(line), (STRPTR)"\" AFTER=\"");
	AppendStr(line, &pos, sizeof(line), afterTags ? afterTags : (STRPTR)"");
	AppendStr(line, &pos, sizeof(line), (STRPTR)"\"");
	line[pos] = '\0';

	return MI_AppendEntry(sess->fh, line);
}

LONG NI_RecordStartupDiff(APTR session, STRPTR marker, STRPTR blockText)
{
	struct NISession *sess = (struct NISession *)session;
	LONG diffId;
	char line[NI_LINE_SIZE];
	char num[12];
	ULONG pos = 0;

	if (!sess || !marker)
		return 0;

	diffId = SD_RecordDiff(sess->pkgName, marker, blockText);
	if (diffId == 0)
		return 0;

	AppendStr(line, &pos, sizeof(line), (STRPTR)"TYPE=STARTUP MARKER=\"");
	AppendStr(line, &pos, sizeof(line), marker);
	AppendStr(line, &pos, sizeof(line), (STRPTR)"\" DIFFID=");
	MI_FormatDec((ULONG)diffId, num);
	AppendStr(line, &pos, sizeof(line), num);
	line[pos] = '\0';

	MI_AppendEntry(sess->fh, line);
	return diffId;
}
