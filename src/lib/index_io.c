/* index/files.idx rebuild + query -- see docs/MANIFEST-FORMAT.md. */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "manifest_io.h"
#include "index_io.h"

/* Fixed-size in-memory table while rebuilding -- plenty for a hobbyist
 * Amiga system's package count; revisit if that assumption ever breaks. */
#define II_MAX_ENTRIES 512
#define II_OWNERS_SIZE 256

struct IIEntry {
	char  path[NI_MAX_PATH];
	ULONG refcount;
	char  owners[II_OWNERS_SIZE];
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

static struct IIEntry *FindOrAdd(struct IIEntry *entries, ULONG *count, STRPTR path)
{
	ULONG i;
	for (i = 0; i < *count; i++) {
		if (StrEq(entries[i].path, path))
			return &entries[i];
	}
	if (*count >= II_MAX_ENTRIES)
		return NULL; /* table full -- silently stop tracking further new paths */

	{
		ULONG j = 0;
		STRPTR p;
		for (p = path; *p && j < NI_MAX_PATH - 1;) entries[*count].path[j++] = *p++;
		entries[*count].path[j] = '\0';
	}
	entries[*count].refcount = 0;
	entries[*count].owners[0] = '\0';
	return &entries[(*count)++];
}

static VOID AppendOwner(struct IIEntry *e, STRPTR pkgName)
{
	ULONG len = 0;
	STRPTR p;
	for (p = e->owners; *p; p++) len++;
	if (len > 0 && len < II_OWNERS_SIZE - 1)
		e->owners[len++] = ',';
	for (p = pkgName; *p && len < II_OWNERS_SIZE - 1; p++)
		e->owners[len++] = *p;
	e->owners[len] = '\0';
}

static VOID ScanManifestIntoIndex(STRPTR pkgName, struct IIEntry *entries, ULONG *count)
{
	BPTR fh = MI_OpenEntries(pkgName);
	struct NIFileEntry ent;

	if (!fh)
		return;

	while (MI_ReadNextEntry(fh, &ent)) {
		if (ent.Type == NI_ENTRY_FILE && (ent.Flags & NIF_SHARED)) {
			struct IIEntry *e = FindOrAdd(entries, count, ent.Path);
			if (e) {
				e->refcount++;
				AppendOwner(e, pkgName);
			}
		}
	}

	Close(fh);
}

BOOL II_Rebuild(VOID)
{
	struct IIEntry *entries;
	struct FileInfoBlock *fib;
	ULONG count = 0;
	BPTR dirLock;
	BPTR idxFh;
	BOOL ok = FALSE;

	if (!MI_EnsureRoot())
		return FALSE;

	entries = AllocMem(sizeof(struct IIEntry) * II_MAX_ENTRIES, MEMF_CLEAR);
	if (!entries)
		return FALSE;

	fib = AllocMem(sizeof(struct FileInfoBlock), MEMF_CLEAR);
	if (!fib) {
		FreeMem(entries, sizeof(struct IIEntry) * II_MAX_ENTRIES);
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
					ScanManifestIntoIndex(pkgName, entries, &count);
				}
			}
		}
		UnLock(dirLock);
	}

	idxFh = Open((STRPTR)(NI_INDEX_DIR "/files.idx.new"), MODE_NEWFILE);
	if (idxFh) {
		ULONG i;
		for (i = 0; i < count; i++) {
			if (entries[i].refcount > 0) {
				char num[12];
				MI_FormatDec(entries[i].refcount, num);
				FPuts(idxFh, (STRPTR)"PATH=\"");
				FPuts(idxFh, entries[i].path);
				FPuts(idxFh, (STRPTR)"\" REFCOUNT=");
				FPuts(idxFh, num);
				FPuts(idxFh, (STRPTR)" OWNERS=");
				FPuts(idxFh, entries[i].owners);
				FPuts(idxFh, (STRPTR)"\n");
			}
		}
		Close(idxFh);
		/* AmigaDOS's Rename() -- unlike POSIX rename() -- fails outright
		 * if the destination already exists rather than replacing it;
		 * confirmed the hard way (every rebuild after the first silently
		 * failed, leaving files.idx permanently stale). DeleteFile()
		 * failing here just means there's no prior index yet, fine. */
		DeleteFile((STRPTR)NI_INDEX_FILE);
		ok = Rename((STRPTR)(NI_INDEX_DIR "/files.idx.new"), (STRPTR)NI_INDEX_FILE) != 0;
	}

	FreeMem(fib, sizeof(struct FileInfoBlock));
	FreeMem(entries, sizeof(struct IIEntry) * II_MAX_ENTRIES);
	return ok;
}

LONG II_GetRefCount(STRPTR path)
{
	BPTR fh;
	char line[512];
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
	char line[512];
	char tok[NI_MAX_PATH];
	char owners[II_OWNERS_SIZE];
	BOOL result = FALSE;

	fh = Open((STRPTR)NI_INDEX_FILE, MODE_OLDFILE);
	if (!fh)
		return FALSE;

	while (MI_ReadLine(fh, line, sizeof(line))) {
		if (MI_GetToken(line, (STRPTR)"PATH", tok, sizeof(tok)) && StrEq(tok, path)) {
			if (MI_GetToken(line, (STRPTR)"OWNERS", owners, sizeof(owners))) {
				STRPTR p = owners;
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
