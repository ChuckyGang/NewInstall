/* NI_RecordDir / NI_RecordFile / NI_RecordAssign / NI_RecordTooltypeEdit
 * / NI_RecordStartupDiff -- append one ENTRY line to the session's open
 * manifest, per docs/MANIFEST-FORMAT.md.
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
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

/* Uninstalling runs in another drawer: a path without a volume or assign gets
 * the current one put in front. */
static STRPTR FullName(STRPTR path, char *out)
{
	char dir[NI_MAX_PATH];
	ULONG n;
	BPTR lock;
	BOOL ok;

	n = (ULONG)(PathPart(path) - path);
	if (n >= sizeof(dir)) return path;
	CopyMem(path, dir, n);
	/* "/x" is x in the parent drawer: PathPart() leaves out that slash */
	if (n == 0 && *path == '/') dir[n++] = '/';
	dir[n] = '\0';
	lock = Lock((STRPTR)dir, ACCESS_READ);
	if (!lock) return path;
	ok = NameFromLock(lock, (STRPTR)out, NI_MAX_PATH) && AddPart((STRPTR)out, FilePart(path), NI_MAX_PATH);
	UnLock(lock);
	return ok ? (STRPTR)out : path;
}

static STRPTR Absolute(STRPTR path, char *out)
{
	STRPTR p;
	for (p = path; *p; p++) if (*p == ':') return path;
	return FullName(path, out);
}

BOOL NI_RecordDir(APTR session, STRPTR path)
{
	char full[NI_MAX_PATH];
	struct NISession *sess = (struct NISession *)session;
	char line[NI_LINE_SIZE];
	ULONG pos = 0;
	ULONG i;

	if (!sess || !path)
		return FALSE;
	path = Absolute(path, full);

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

static struct NIKnownFile *FindKnown(struct NISession *sess, STRPTR path)
{
	struct NIKnownFile *k = sess->known ? *KnownBucket(sess, path) : NULL;
	while (k && !StrEqCI((STRPTR)k->path, path)) k = k->next;
	return k;
}

static BOOL IsKnown(struct NISession *sess, STRPTR path)
{
	return FindKnown(sess, path) != NULL;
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
	k->own = FALSE;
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
	char fullOld[NI_MAX_PATH], fullNew[NI_MAX_PATH];
	if (!sess || !oldPath || !newPath)
		return FALSE;
	oldPath = Absolute(oldPath, fullOld);
	newPath = Absolute(newPath, fullNew);
	/* whoever overwrites it later has to know whose it is */
	if (IsKnown(sess, oldPath)) AddKnown(sess, newPath);
	return RecordPair(sess, (STRPTR)"RENAME", newPath, oldPath);
}

static BOOL KeepCopy(struct NISession *sess, STRPTR path, char *backup)
{
	char num[12];
	ULONG pos;
	BPTR dir = CreateDir((STRPTR)NI_BACKUP_DIR);
	if (dir) UnLock(dir);
	do {
		pos = 0;
		AppendStr(backup, &pos, 64, (STRPTR)NI_BACKUP_DIR "/");
		MI_FormatDec(++sess->backupNumber, num);
		AppendStr(backup, &pos, 64, num);
		backup[pos] = '\0';
	} while (FileExists((STRPTR)backup));
	return FC_CopyFile(path, (STRPTR)backup);
}

LONG NI_SaveReplaced(APTR session, STRPTR path)
{
	struct NISession *sess = (struct NISession *)session;
	char backup[64], full[NI_MAX_PATH];

	if (!sess || !path || !FileExists(path))
		return NI_REPLACE_NONE;
	path = Absolute(path, full);
	if (!sess->knownRead) ReadKnown(sess);
	if (IsKnown(sess, path))
		return NI_REPLACE_NONE;
	if (!KeepCopy(sess, path, backup))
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
	char num[12], full[NI_MAX_PATH];
	ULONG pos = 0;

	if (!sess || !path)
		return FALSE;
	path = Absolute(path, full);
	AddKnown(sess, path);
	{
		struct NIKnownFile *k = FindKnown(sess, path);
		if (k) k->own = TRUE;
	}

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

/* ---- files that commands change --------------------------------------- */

#define WATCH_MAX_SIZE 524288UL

static BOOL StartsWithCI(STRPTR s, const char *upper)
{
	for (; *upper; s++, upper++)
		if (((*s >= 'a' && *s <= 'z') ? *s - 32 : *s) != *upper) return FALSE;
	return TRUE;
}

/* 0: nothing there, 1: a file, 2: a drawer or a device */
static UWORD KindAndSize(STRPTR path, ULONG *size)
{
	struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, NULL);
	BPTR lock = fib ? Lock(path, ACCESS_READ) : 0;
	UWORD kind = fib ? 0 : 2;
	if (lock) {
		kind = 2;
		if (Examine(lock, fib) && fib->fib_DirEntryType < 0) {
			kind = 1;
			*size = (ULONG)fib->fib_Size;
		}
		UnLock(lock);
	}
	if (fib) FreeDosObject(DOS_FIB, fib);
	return kind;
}

static VOID Watch(struct NISession *sess, STRPTR path)
{
	struct NIWatched *w;
	struct NIKnownFile *k = FindKnown(sess, path);
	char full[NI_MAX_PATH];
	STRPTR named;
	ULONG size = 0, pos = 0;
	UWORD kind;

	if (k && k->own) return;
	/* S:User-Startup and SYS:S/User-Startup are one file, and an assign the
	 * script has made is gone when this is put on record */
	named = path;
	path = FullName(path, full);
	for (w = sess->watched; w; w = w->next)
		if (StrEqCI((STRPTR)w->path, path)) return;
	kind = KindAndSize(path, &size);
	if (kind == 2 || size > WATCH_MAX_SIZE) return;
	w = AllocMem(sizeof(struct NIWatched), MEMF_CLEAR);
	if (!w) return;
	AppendStr(w->path, &pos, sizeof(w->path), path);
	pos = 0;
	AppendStr(w->named, &pos, sizeof(w->named), named);
	if (kind == 1 && (!KeepCopy(sess, path, w->backup) || !FC_Checksum(path, &w->size, &w->sum))) {
		FreeMem(w, sizeof(struct NIWatched));
		return;
	}
	w->next = sess->watched;
	sess->watched = w;
}

/* The start of the system, and every file that is named in the command. */
static VOID WatchCommand(struct NISession *sess, STRPTR cmd)
{
	struct Process *me = (struct Process *)FindTask(NULL);
	APTR window = me->pr_WindowPtr;
	char word[NI_MAX_PATH];
	BOOL first = TRUE;

	me->pr_WindowPtr = (APTR)-1L;
	Watch(sess, (STRPTR)"S:Startup-Sequence");
	Watch(sess, (STRPTR)"S:User-Startup");
	while (*cmd) {
		ULONG n = 0;
		BOOL quoted, colon = FALSE;
		while (*cmd == ' ' || *cmd == '\t' || *cmd == '\n' || *cmd == '>' || *cmd == '<' || *cmd == '=') cmd++;
		quoted = *cmd == '"';
		if (quoted) cmd++;
		while (*cmd && (quoted ? *cmd != '"' : *cmd != ' ' && *cmd != '\t' && *cmd != '\n' && *cmd != '>' && *cmd != '=')) {
			if (*cmd == ':') colon = TRUE;
			if (n < sizeof(word) - 1) word[n++] = *cmd;
			cmd++;
		}
		if (quoted && *cmd) cmd++;
		word[n] = '\0';
		if (n && colon && !first && word[n - 1] != ':' && word[n - 1] != '/' &&
		    !StartsWithCI((STRPTR)word, "T:") && !StartsWithCI((STRPTR)word, "RAM:") &&
		    !StartsWithCI((STRPTR)word, "ENV:") && !StartsWithCI((STRPTR)word, "NIL:"))
			Watch(sess, (STRPTR)word);
		if (n) first = FALSE;
	}
	me->pr_WindowPtr = window;
}

/* What was changed counts as replaced: it is put back when the package is
 * uninstalled, provided that the file still is as we left it. */
static VOID RecordWatched(struct NISession *sess)
{
	struct NIWatched *w;
	char startup[NI_MAX_PATH];
	STRPTR userStartup = FullName((STRPTR)"S:User-Startup", startup);
	for (w = sess->watched; w; w = w->next) {
		ULONG size = 0, sum = 0;
		UWORD kind = KindAndSize((STRPTR)w->path, &size);
		struct NIKnownFile *k = FindKnown(sess, (STRPTR)w->path);
		if (!k || !k->own) k = FindKnown(sess, (STRPTR)w->named);
		BOOL changed = kind == 1 && FC_Checksum((STRPTR)w->path, &size, &sum) &&
			(!w->backup[0] || size != w->size || sum != w->sum);
		if (k && k->own) changed = FALSE;       /* on record in the usual way */
		else if (sess->startupEdited && StrEqCI((STRPTR)w->path, userStartup)) changed = FALSE;
		else if (kind == 0 && w->backup[0]) changed = TRUE;
		if (!changed) {
			if (w->backup[0]) { SetProtection((STRPTR)w->backup, 0); DeleteFile((STRPTR)w->backup); }
			continue;
		}
		if (w->backup[0]) RecordPair(sess, (STRPTR)"REPLACED", (STRPTR)w->path, (STRPTR)w->backup);
		if (kind == 1) NI_RecordFile(sess, (STRPTR)w->path, NIF_PRIVATE, size, sum);
	}
}

VOID NI_MarkIncompleteTracking(APTR session, STRPTR reason)
{
	struct NISession *sess = (struct NISession *)session;

	if (!sess)
		return;

	sess->commandsRun = TRUE;
	if (reason) WatchCommand(sess, reason);
	MI_AppendNote(sess->fh, reason ? reason : (STRPTR)"execute/run/rexx used");
}

/* ---- what commands left in our drawers ------------------------------- */

VOID NI_DrawerMade(APTR session, STRPTR path)
{
	struct NISession *sess = (struct NISession *)session;
	struct NIKnownFile *k;
	char full[NI_MAX_PATH];
	ULONG len = 0;
	if (!sess || !path) return;
	path = Absolute(path, full);
	while (path[len]) len++;
	k = AllocMem(sizeof(struct NIKnownFile) + len, MEMF_ANY);
	if (!k) return;
	k->allocSize = sizeof(struct NIKnownFile) + len;
	CopyMem(path, k->path, len + 1);
	k->next = sess->made;
	sess->made = k;
}

struct Seen { struct Seen *next; ULONG allocSize; char path[1]; };
struct Prefix { char name[36]; char full[NI_MAX_PATH]; };
struct Strays {
	struct NISession *sess;
	struct Seen *seen[NI_KNOWN_BUCKETS];
	struct Prefix prefix;           /* the last assign or volume looked up */
	BOOL ok;
};

/* "SYS:x/y" and "System:x/y" are the same file: with the volume's name. */
static VOID FullPath(struct Strays *s, STRPTR path, char *out)
{
	ULONG n = 0, pos = 0;
	STRPTR rest;
	char dev[36];
	while (path[n] && path[n] != ':') n++;
	rest = path[n] ? path + n + 1 : path;
	if (!path[n]) n = 0; else n++;
	if (n >= sizeof(dev)) n = 0;
	CopyMem(path, dev, n);
	dev[n] = '\0';
	if (!s->prefix.full[0] || !StrEqCI((STRPTR)dev, (STRPTR)s->prefix.name)) {
		BPTR lock = Lock((STRPTR)dev, ACCESS_READ);
		CopyMem(dev, s->prefix.name, n + 1);
		if (!lock || !NameFromLock(lock, (STRPTR)s->prefix.full, NI_MAX_PATH))
			CopyMem(dev, s->prefix.full, n + 1);
		if (lock) UnLock(lock);
	}
	AppendStr(out, &pos, NI_MAX_PATH, (STRPTR)s->prefix.full);
	if (pos && out[pos - 1] != ':' && out[pos - 1] != '/') AppendStr(out, &pos, NI_MAX_PATH, (STRPTR)"/");
	AppendStr(out, &pos, NI_MAX_PATH, rest);
	while (pos && out[pos - 1] == '/') pos--;
	out[pos] = '\0';
}

/* TRUE if path (a full one) was not in the table yet. */
static BOOL See(struct Strays *s, STRPTR path)
{
	ULONG hash = 0, len = 0;
	STRPTR p;
	struct Seen *e;
	for (p = path; *p; p++, len++)
		hash = hash * 31 + (ULONG)((*p >= 'a' && *p <= 'z') ? *p - 32 : *p);
	hash %= NI_KNOWN_BUCKETS;
	for (e = s->seen[hash]; e; e = e->next)
		if (StrEqCI((STRPTR)e->path, path)) return FALSE;
	e = AllocMem(sizeof(struct Seen) + len, MEMF_ANY);
	if (!e) { s->ok = FALSE; return FALSE; }
	e->allocSize = sizeof(struct Seen) + len;
	CopyMem(path, e->path, len + 1);
	e->next = s->seen[hash];
	s->seen[hash] = e;
	return TRUE;
}

static VOID ScanMade(struct Strays *s, STRPTR dir, UWORD depth)
{
	struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, NULL);
	char *path = AllocMem(NI_MAX_PATH, MEMF_ANY);
	BPTR lock = fib && path && depth < 20 ? Lock(dir, ACCESS_READ) : 0;

	if (lock && Examine(lock, fib) && fib->fib_DirEntryType > 0)
		while (s->ok && ExNext(lock, fib)) {
			BOOL isDir = fib->fib_DirEntryType > 0;
			ULONG pos = 0;
			BOOL fresh;
			AppendStr(path, &pos, NI_MAX_PATH, dir);
			if (pos && path[pos - 1] != ':') AppendStr(path, &pos, NI_MAX_PATH, (STRPTR)"/");
			AppendStr(path, &pos, NI_MAX_PATH, (STRPTR)fib->fib_FileName);
			path[pos] = '\0';
			fresh = See(s, (STRPTR)path);
			if (!s->ok) break;
			if (isDir) {
				/* the drawer first: it is deleted after what is in it */
				if (fresh) NI_RecordDir(s->sess, (STRPTR)path);
				ScanMade(s, (STRPTR)path, (UWORD)(depth + 1));
			} else if (fresh) {
				ULONG size = 0, sum = 0;
				if (FC_Checksum((STRPTR)path, &size, &sum))
					NI_RecordFile(s->sess, (STRPTR)path, NIF_PRIVATE, size, sum);
			}
		}
	if (lock) UnLock(lock);
	if (path) FreeMem(path, NI_MAX_PATH);
	if (fib) FreeDosObject(DOS_FIB, fib);
}

VOID NI_RecordStrays(struct NISession *sess)
{
	struct Process *me = (struct Process *)FindTask(NULL);
	APTR window = me->pr_WindowPtr;
	struct Strays *s;
	struct NIKnownFile *k;
	char full[NI_MAX_PATH];
	ULONG i;

	if (!sess->commandsRun) return;
	me->pr_WindowPtr = (APTR)-1L;
	RecordWatched(sess);
	s = sess->made ? AllocMem(sizeof(struct Strays), MEMF_CLEAR) : NULL;
	if (!s) {
		me->pr_WindowPtr = window;
		return;
	}
	s->sess = sess;
	s->ok = TRUE;
	for (k = sess->made; k; k = k->next) { FullPath(s, (STRPTR)k->path, full); See(s, (STRPTR)full); }
	for (i = 0; sess->known && i < NI_KNOWN_BUCKETS; i++)
		for (k = sess->known[i]; k; k = k->next) { FullPath(s, (STRPTR)k->path, full); See(s, (STRPTR)full); }
	for (k = sess->made; k && s->ok; k = k->next) {
		FullPath(s, (STRPTR)k->path, full);
		ScanMade(s, (STRPTR)full, 0);
	}
	for (i = 0; i < NI_KNOWN_BUCKETS; i++)
		while (s->seen[i]) {
			struct Seen *e = s->seen[i];
			s->seen[i] = e->next;
			FreeMem(e, e->allocSize);
		}
	FreeMem(s, sizeof(struct Strays));
	me->pr_WindowPtr = window;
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

	sess->startupEdited = TRUE;
	MI_AppendEntry(sess->fh, line);
	return diffId;
}
