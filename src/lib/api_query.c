/* NI_OpenPackageList/NextPackageName/ClosePackageList,
 * NI_GetPackageInfo, NI_OpenPackageFiles/NextPackageFile/ClosePackageFiles,
 * NI_GetFileRefCount, NI_IsFileReferenced -- read-only queries against
 * committed state (packages/*.manifest, index/files.idx). No session
 * needed; each iterator here is its own small AllocMem'd handle.
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "niapi.h"
#include "manifest_io.h"
#include "index_io.h"

struct NIListIter {
	BPTR dirLock;
	struct FileInfoBlock *fib;
	char current[NI_MAX_NAME];
};

struct NIFileIter {
	BPTR fh;
};

static BOOL EndsWith(STRPTR s, STRPTR suffix)
{
	ULONG slen = 0, suflen = 0;
	STRPTR p;
	for (p = s; *p; p++) slen++;
	for (p = suffix; *p; p++) suflen++;
	if (suflen > slen)
		return FALSE;
	{
		STRPTR a = s + (slen - suflen), b = suffix;
		while (*a && *a == *b) { a++; b++; }
		return *a == *b;
	}
}

APTR NI_OpenPackageList(VOID)
{
	struct NIListIter *it;

	if (!MI_EnsureRoot())
		return NULL;

	it = AllocMem(sizeof(struct NIListIter), MEMF_CLEAR);
	if (!it)
		return NULL;

	it->dirLock = Lock((STRPTR)NI_PACKAGES_DIR, ACCESS_READ);
	if (!it->dirLock) {
		FreeMem(it, sizeof(struct NIListIter));
		return NULL;
	}

	it->fib = AllocMem(sizeof(struct FileInfoBlock), MEMF_CLEAR);
	if (!it->fib) {
		UnLock(it->dirLock);
		FreeMem(it, sizeof(struct NIListIter));
		return NULL;
	}

	Examine(it->dirLock, it->fib);
	return it;
}

STRPTR NI_NextPackageName(APTR iter)
{
	struct NIListIter *it = (struct NIListIter *)iter;

	if (!it)
		return NULL;

	while (ExNext(it->dirLock, it->fib)) {
		if (EndsWith(it->fib->fib_FileName, (STRPTR)".manifest")) {
			ULONG nameLen = 0, i;
			STRPTR p;
			for (p = it->fib->fib_FileName; *p; p++) nameLen++;
			nameLen -= 9; /* strip ".manifest" */
			if (nameLen >= NI_MAX_NAME)
				nameLen = NI_MAX_NAME - 1;
			for (i = 0; i < nameLen; i++)
				it->current[i] = it->fib->fib_FileName[i];
			it->current[nameLen] = '\0';
			return it->current;
		}
	}
	return NULL;
}

VOID NI_ClosePackageList(APTR iter)
{
	struct NIListIter *it = (struct NIListIter *)iter;

	if (!it)
		return;
	if (it->fib)
		FreeMem(it->fib, sizeof(struct FileInfoBlock));
	if (it->dirLock)
		UnLock(it->dirLock);
	FreeMem(it, sizeof(struct NIListIter));
}

BOOL NI_GetPackageInfo(STRPTR pkgName, struct NIPackageInfo *out)
{
	if (!pkgName || !out)
		return FALSE;
	return MI_ReadPackageInfo(pkgName, out);
}

APTR NI_OpenPackageFiles(STRPTR pkgName)
{
	struct NIFileIter *it;
	BPTR fh;

	if (!pkgName)
		return NULL;

	fh = MI_OpenEntries(pkgName);
	if (!fh)
		return NULL;

	it = AllocMem(sizeof(struct NIFileIter), MEMF_CLEAR);
	if (!it) {
		Close(fh);
		return NULL;
	}
	it->fh = fh;
	return it;
}

BOOL NI_NextPackageFile(APTR iter, struct NIFileEntry *out)
{
	struct NIFileIter *it = (struct NIFileIter *)iter;

	if (!it || !out)
		return FALSE;
	return MI_ReadNextEntry(it->fh, out);
}

VOID NI_ClosePackageFiles(APTR iter)
{
	struct NIFileIter *it = (struct NIFileIter *)iter;

	if (!it)
		return;
	Close(it->fh);
	FreeMem(it, sizeof(struct NIFileIter));
}

LONG NI_GetFileRefCount(STRPTR path)
{
	if (!path)
		return 0;
	return II_GetRefCount(path);
}

BOOL NI_IsFileReferenced(STRPTR path, STRPTR excludingPkg)
{
	if (!path)
		return FALSE;
	return II_IsReferenced(path, excludingPkg);
}

BOOL NI_RebuildIndex(VOID)
{
	return II_Rebuild();
}

APTR NI_OpenIncompleteList(VOID)
{
	/* Same directory-walk shape as NI_OpenPackageList -- reused as-is,
	 * just filtered for a different suffix in NextIncomplete below. */
	return NI_OpenPackageList();
}

BOOL NI_NextIncomplete(APTR iter, struct NIIncompleteInfo *out)
{
	struct NIListIter *it = (struct NIListIter *)iter;
	ULONG suffixLen;

	if (!it || !out)
		return FALSE;

	while (ExNext(it->dirLock, it->fib)) {
		BOOL isPartial = EndsWith(it->fib->fib_FileName, (STRPTR)".manifest.partial");
		/* MI_FinishAndAbort (manifest_io.c) renames to "<pkg>.manifest.aborted",
		 * the same "<pkg>.manifest.X" shape as .partial -- NOT bare
		 * "<pkg>.aborted". Found via a real leftover file whose displayed
		 * name showed up as "Install_RTGMaster.manifest" (only the 8-byte
		 * ".aborted" tail was stripped, leaving ".manifest" stuck on). */
		BOOL isAborted = !isPartial && EndsWith(it->fib->fib_FileName, (STRPTR)".manifest.aborted");

		if (!isPartial && !isAborted)
			continue;

		suffixLen = 17; /* strlen(".manifest.partial") == strlen(".manifest.aborted") == 17 */

		{
			ULONG nameLen = 0, i;
			STRPTR p;
			BPTR fh;

			for (p = it->fib->fib_FileName; *p; p++) nameLen++;
			nameLen -= suffixLen;
			if (nameLen >= NI_MAX_NAME)
				nameLen = NI_MAX_NAME - 1;
			for (i = 0; i < nameLen; i++)
				out->Name[i] = it->fib->fib_FileName[i];
			out->Name[nameLen] = '\0';
			out->Status = isPartial ? NI_INCOMPLETE_PARTIAL : NI_INCOMPLETE_ABORTED;

			/* Count ENTRY lines directly rather than reusing
			 * MI_ReadPackageInfo (which hardcodes the ".manifest"
			 * suffix and expects a well-formed header + END, neither
			 * guaranteed for a file that never committed). fib_FileName
			 * is bare (no directory), so build the full path the same
			 * way MI_PackagePath does -- the process's current
			 * directory isn't necessarily NI_PACKAGES_DIR. */
			out->EntryCount = 0;
			{
				char fullPath[NI_MAX_PATH];
				ULONG j = 0;
				STRPTR q;
				for (q = (STRPTR)NI_PACKAGES_DIR; *q && j < NI_MAX_PATH - 1;) fullPath[j++] = *q++;
				if (j < NI_MAX_PATH - 1) fullPath[j++] = '/';
				for (q = it->fib->fib_FileName; *q && j < NI_MAX_PATH - 1;) fullPath[j++] = *q++;
				fullPath[j] = '\0';
				fh = Open(fullPath, MODE_OLDFILE);
				/* the installation that writes it has it for itself */
				out->Running = !fh && IoErr() == ERROR_OBJECT_IN_USE;
			}
			if (fh) {
				char line[256];
				while (MI_ReadLine(fh, line, sizeof(line))) {
					if (line[0] == 'E' && line[1] == 'N' && line[2] == 'T' &&
						line[3] == 'R' && line[4] == 'Y' && line[5] == ' ')
						out->EntryCount++;
				}
				Close(fh);
			}
		}
		return TRUE;
	}
	return FALSE;
}

VOID NI_CloseIncompleteList(APTR iter)
{
	NI_ClosePackageList(iter);
}
