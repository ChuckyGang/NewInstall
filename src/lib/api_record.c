/* NI_RecordDir / NI_RecordFile / NI_RecordAssign / NI_RecordTooltypeEdit
 * / NI_RecordStartupDiff -- append one ENTRY line to the session's open
 * manifest, per docs/MANIFEST-FORMAT.md.
 */
#include <exec/types.h>
#include <dos/dos.h>

#include "niapi.h"
#include "manifest_io.h"
#include "nisession.h"
#include "startup_diff.h"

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

BOOL NI_RecordDirImpl(APTR session, STRPTR path)
{
	struct NISession *sess = (struct NISession *)session;
	char line[256];
	ULONG pos = 0;
	ULONG i;

	if (!sess || !path)
		return FALSE;

	/* The same directory (e.g. a shared LIBS: subdirectory several
	 * copylib calls in one script all land in) recorded more than once
	 * is harmless at install time, but NI_UninstallPackageImpl's LIFO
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

BOOL NI_RecordFileImpl(APTR session, STRPTR path, ULONG flags, ULONG size, ULONG checksum)
{
	struct NISession *sess = (struct NISession *)session;
	char line[256];
	char num[12];
	ULONG pos = 0;

	if (!sess || !path)
		return FALSE;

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

VOID NI_MarkIncompleteTrackingImpl(APTR session, STRPTR reason)
{
	struct NISession *sess = (struct NISession *)session;

	if (!sess)
		return;

	MI_AppendNote(sess->fh, reason ? reason : (STRPTR)"execute/run/rexx used");
}

BOOL NI_RecordAssignImpl(APTR session, STRPTR name, STRPTR path)
{
	struct NISession *sess = (struct NISession *)session;
	char line[256];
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

BOOL NI_RecordTooltypeEditImpl(APTR session, STRPTR iconPath, STRPTR beforeTags, STRPTR afterTags)
{
	struct NISession *sess = (struct NISession *)session;
	char line[600];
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

LONG NI_RecordStartupDiffImpl(APTR session, STRPTR marker, STRPTR blockText)
{
	struct NISession *sess = (struct NISession *)session;
	LONG diffId;
	char line[256];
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
