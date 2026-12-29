/* index/files.idx rebuild + query -- see docs/MANIFEST-FORMAT.md. */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "manifest_io.h"
#include "index_io.h"

/* A line of the index has to fit the readers' buffer; when a file has more
 * owners than fit, the first ones are enough to know that it is in use. */
#define II_OWNERS_SIZE 200
#define II_LINE_SIZE   (NI_MAX_PATH + II_OWNERS_SIZE + 64)
#define II_BUCKETS     128

struct IIEntry {
	struct IIEntry *next;
	ULONG allocSize;
	ULONG refcount;
	char  owners[II_OWNERS_SIZE];
	char  path[1];
};

/* Case-insensitive, matching AmigaDOS's own established convention for
 * volume/file/device/path names (Lock()/Open() on MI_PackagePath()
 * already resolve case-insensitively -- the filesystem itself doesn't
 * care). This file's own StrEq previously didn't, and was used both for
 * PATH tokens and for the "exclude this package itself" check in
 * II_IsReferenced -- found via a real uninstall where the package name
 * was typed in a different case than the committed manifest's own
 * PACKAGE= field (e.g. "install_rtgmaster" vs "Install_RTGMaster"): the
 * exclusion check failed to recognize them as the same package, so
 * every one of that package's own SHARED files looked like it was
 * "still referenced by another package" and got incorrectly kept
 * instead of removed. */
static BOOL StrEq(STRPTR a, STRPTR b)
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

static BOOL EndsWith(STRPTR s, STRPTR suffix)
{
	ULONG slen = 0, suflen = 0;
	STRPTR p;
	for (p = s; *p; p++) slen++;
	for (p = suffix; *p; p++) suflen++;
	if (suflen > slen)
		return FALSE;
	return StrEq(s + (slen - suflen), suffix);
}

static ULONG DecToUlong(STRPTR s)
{
	ULONG v = 0;
	while (*s >= '0' && *s <= '9')
		v = v * 10 + (ULONG)(*s++ - '0');
	return v;
}

/* NULL only when there is no memory left. */
static struct IIEntry *FindOrAdd(struct IIEntry **table, STRPTR path)
{
	struct IIEntry *e;
	ULONG hash = 0, len = 0;
	STRPTR p;

	for (p = path; *p; p++, len++)
		hash = hash * 31 + (ULONG)((*p >= 'a' && *p <= 'z') ? *p - 32 : *p);
	table += hash % II_BUCKETS;
	for (e = *table; e; e = e->next)
		if (StrEq(e->path, path))
			return e;
	e = AllocMem(sizeof(struct IIEntry) + len, MEMF_ANY);
	if (!e)
		return NULL;
	e->allocSize = sizeof(struct IIEntry) + len;
	e->refcount = 0;
	e->owners[0] = '\0';
	for (len = 0; path[len]; len++) e->path[len] = path[len];
	e->path[len] = '\0';
	e->next = *table;
	*table = e;
	return e;
}

static VOID AppendOwner(struct IIEntry *e, STRPTR pkgName)
{
	ULONG len = 0, n = 0;
	while (e->owners[len]) len++;
	while (pkgName[n]) n++;
	if (len + n + 2 > II_OWNERS_SIZE)
		return;
	if (len) e->owners[len++] = ',';
	for (n = 0; pkgName[n]; n++) e->owners[len++] = pkgName[n];
	e->owners[len] = '\0';
}

static BOOL ScanManifestIntoIndex(STRPTR pkgName, struct IIEntry **table)
{
	BPTR fh = MI_OpenEntries(pkgName);
	struct NIFileEntry ent;
	BOOL ok = TRUE;

	if (!fh)
		return TRUE;

	while (MI_ReadNextEntry(fh, &ent)) {
		if (ent.Type == NI_ENTRY_FILE && (ent.Flags & NIF_SHARED)) {
			struct IIEntry *e = FindOrAdd(table, ent.Path);
			if (!e) { ok = FALSE; break; }
			e->refcount++;
			AppendOwner(e, pkgName);
		}
	}

	Close(fh);
	return ok;
}

BOOL II_Rebuild(VOID)
{
	struct IIEntry **table, *e, *nx;
	struct FileInfoBlock *fib;
	ULONG i;
	BPTR dirLock;
	BPTR idxFh;
	BOOL ok = FALSE, complete = TRUE;

	if (!MI_EnsureRoot())
		return FALSE;

	table = AllocMem(sizeof(struct IIEntry *) * II_BUCKETS, MEMF_CLEAR);
	if (!table)
		return FALSE;

	fib = AllocMem(sizeof(struct FileInfoBlock), MEMF_CLEAR);
	if (!fib) {
		FreeMem(table, sizeof(struct IIEntry *) * II_BUCKETS);
		return FALSE;
	}

	dirLock = Lock((STRPTR)NI_PACKAGES_DIR, ACCESS_READ);
	if (dirLock) {
		if (Examine(dirLock, fib)) {
			while (ExNext(dirLock, fib)) {
				if (EndsWith(fib->fib_FileName, (STRPTR)".manifest")) {
					char pkgName[NI_MAX_NAME];
					ULONG nameLen = 0;
					STRPTR p;
					for (p = fib->fib_FileName; *p; p++) nameLen++;
					nameLen -= 9; /* strip ".manifest" */
					if (nameLen >= NI_MAX_NAME)
						nameLen = NI_MAX_NAME - 1;
					{
						ULONG i;
						for (i = 0; i < nameLen; i++)
							pkgName[i] = fib->fib_FileName[i];
						pkgName[nameLen] = '\0';
					}
					if (!ScanManifestIntoIndex(pkgName, table)) complete = FALSE;
				}
			}
		}
		UnLock(dirLock);
	}

	/* An index that misses files would let them be deleted while they are
	 * still needed; rather keep the old one. */
	idxFh = complete ? Open((STRPTR)(NI_INDEX_DIR "/files.idx.new"), MODE_NEWFILE) : 0;
	if (idxFh) {
		for (i = 0; i < II_BUCKETS; i++)
			for (e = table[i]; e; e = e->next) {
				char num[12];
				MI_FormatDec(e->refcount, num);
				FPuts(idxFh, (STRPTR)"PATH=\"");
				FPuts(idxFh, e->path);
				FPuts(idxFh, (STRPTR)"\" REFCOUNT=");
				FPuts(idxFh, num);
				FPuts(idxFh, (STRPTR)" OWNERS=");
				FPuts(idxFh, e->owners);
				FPuts(idxFh, (STRPTR)"\n");
			}
		Close(idxFh);
		/* Rename() does not replace a file that exists. */
		DeleteFile((STRPTR)NI_INDEX_FILE);
		ok = Rename((STRPTR)(NI_INDEX_DIR "/files.idx.new"), (STRPTR)NI_INDEX_FILE) != 0;
	}

	for (i = 0; i < II_BUCKETS; i++)
		for (e = table[i]; e; e = nx) { nx = e->next; FreeMem(e, e->allocSize); }
	FreeMem(table, sizeof(struct IIEntry *) * II_BUCKETS);
	FreeMem(fib, sizeof(struct FileInfoBlock));
	return ok;
}

static STRPTR Owners(STRPTR line)
{
	static const char key[] = "\" REFCOUNT=";
	STRPTR p, found = NULL;
	ULONG i;
	for (p = line; *p && !found; p++) {
		for (i = 0; key[i] && p[i] == key[i]; i++) ;
		if (!key[i]) found = p + i;
	}
	if (!found) return NULL;
	for (p = found; *p && *p != '='; p++) ;
	return *p ? p + 1 : NULL;
}

LONG II_GetRefCount(STRPTR path)
{
	BPTR fh;
	char line[II_LINE_SIZE];
	char tok[NI_MAX_PATH];
	LONG result = 0;

	fh = Open((STRPTR)NI_INDEX_FILE, MODE_OLDFILE);
	if (!fh)
		return 0;

	while (MI_ReadLine(fh, line, sizeof(line))) {
		if (MI_GetToken(line, (STRPTR)"PATH", tok, sizeof(tok)) && StrEq(tok, path)) {
			char cnt[16];
			if (MI_GetToken(line, (STRPTR)"REFCOUNT", cnt, sizeof(cnt)))
				result = (LONG)DecToUlong(cnt);
			break;
		}
	}

	Close(fh);
	return result;
}

BOOL II_IsReferenced(STRPTR path, STRPTR excludingPkg)
{
	BPTR fh;
	char line[II_LINE_SIZE];
	char tok[NI_MAX_PATH];
	BOOL result = FALSE;

	fh = Open((STRPTR)NI_INDEX_FILE, MODE_OLDFILE);
	if (!fh)
		return FALSE;

	while (MI_ReadLine(fh, line, sizeof(line))) {
		if (MI_GetToken(line, (STRPTR)"PATH", tok, sizeof(tok)) && StrEq(tok, path)) {
			/* the rest of the line: names may have spaces in them */
			STRPTR p = Owners(line);
			if (p) {
				while (*p) {
					char name[NI_MAX_NAME];
					ULONG i = 0;
					while (*p && *p != ',' && i < sizeof(name) - 1)
						name[i++] = *p++;
					name[i] = '\0';
					if (*p == ',')
						p++;
					if (name[0] && (!excludingPkg || !StrEq(name, excludingPkg))) {
						result = TRUE;
						break;
					}
				}
			}
			break;
		}
	}

	Close(fh);
	return result;
}
