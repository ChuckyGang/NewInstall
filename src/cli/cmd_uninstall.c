/* `NewInstall UNINSTALL <package> [FORCE] [PRETEND]`. */
#include <exec/types.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "../lib/niapi.h"
#include "../lib/manifest_io.h"
#include <exec/memory.h>
#include <dos/dosextens.h>
#include "nilog.h"

extern struct Library *NewInstallBase;

/* After an uninstall that reported errors: find the manifest that was just
 * archived and say which of its entries are still on disk, so the log tells
 * WHAT was left behind rather than just a count. */
static BOOL NameGreater(STRPTR a, STRPTR b)
{
	for (;; a++, b++) {
		char x = *a, y = *b;
		if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
		if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
		if (x != y) return x > y;
		if (!x) return FALSE;
	}
}

static VOID ListLeftovers(STRPTR pkgName)
{
	char newest[NI_MAX_PATH], path[NI_MAX_PATH], line[300];
	BPTR lock, fh;
	struct FileInfoBlock *fib;
	ULONG plen = 0, i;

	while (pkgName[plen]) plen++;
	newest[0] = '\0';
	lock = Lock((STRPTR)NI_ARCHIVE_DIR, ACCESS_READ);
	if (!lock) return;
	fib = AllocMem(sizeof(struct FileInfoBlock), MEMF_CLEAR);
	if (fib && Examine(lock, fib)) {
		while (ExNext(lock, fib)) {
			STRPTR n = (STRPTR)fib->fib_FileName;
			BOOL match = TRUE;
			for (i = 0; i < plen; i++) {
				char a = n[i], b = pkgName[i];
				if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
				if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
				if (a != b) { match = FALSE; break; }
			}
			if (!match || n[plen] != '-') continue;
			/* names carry a sortable yyyymmdd-hhmmss stamp: keep the greatest */
			if (!newest[0] || NameGreater(n, (STRPTR)newest)) {
				for (i = 0; n[i] && i < sizeof(newest) - 1; i++) newest[i] = n[i];
				newest[i] = '\0';
			}
		}
	}
	if (fib) FreeMem(fib, sizeof(struct FileInfoBlock));
	UnLock(lock);
	if (!newest[0]) return;

	{ ULONG k = 0; STRPTR p;
	  for (p = (STRPTR)NI_ARCHIVE_DIR; *p && k < sizeof(path) - 2;) path[k++] = *p++;
	  path[k++] = '/';
	  for (p = (STRPTR)newest; *p && k < sizeof(path) - 1;) path[k++] = *p++;
	  path[k] = '\0'; }
	fh = Open((STRPTR)path, MODE_OLDFILE);
	if (!fh) return;
	while (FGets(fh, (STRPTR)line, sizeof(line))) {
		STRPTR q = (STRPTR)line, pathStart, pathEnd;
		if (line[0] != 'E' || line[1] != 'N' || line[2] != 'T') continue;
		pathStart = NULL;
		for (; *q; q++)
			if (q[0] == 'P' && q[1] == 'A' && q[2] == 'T' && q[3] == 'H' && q[4] == '=' && q[5] == '"') { pathStart = q + 6; break; }
		if (!pathStart) continue;
		for (pathEnd = pathStart; *pathEnd && *pathEnd != '"'; pathEnd++) ;
		*pathEnd = '\0';
		{
			struct Process *me = (struct Process *)FindTask(NULL);
			APTR savedWin = me->pr_WindowPtr;
			BPTR l;
			me->pr_WindowPtr = (APTR)-1L;
			l = Lock(pathStart, ACCESS_READ);
			me->pr_WindowPtr = savedWin;
			if (l) { UnLock(l); NILogPrintf("  still present: %s\n", (ULONG)pathStart); }
		}
	}
	Close(fh);
}

void CmdUninstall(STRPTR pkgName, ULONG flags)
{
	struct NIUninstallReport report;
	LONG ok;

	NewInstallBase = OpenLibrary((STRPTR)NEWINSTALL_LIBNAME, 0);
	if (!NewInstallBase) {
		NILogPrintf("Cannot open %s\n", (ULONG)(STRPTR)NEWINSTALL_LIBNAME);
		return;
	}

	{
		char tag[80]; ULONG i = 0; STRPTR p;
		for (p = (STRPTR)"uninstall-"; *p && i < sizeof(tag) - 1;) tag[i++] = *p++;
		for (p = pkgName; *p && i < sizeof(tag) - 1;) tag[i++] = *p++;
		tag[i] = '\0';
		NILogOpen((STRPTR)tag);
	}
	NILogPrintf(flags & NIUF_DRYRUN ? (STRPTR)"Pretend-uninstalling %s...\n" : (STRPTR)"Uninstalling %s...\n",
		(ULONG)pkgName);

	ok = NI_UninstallPackage(pkgName, flags, &report);
	if (!ok) {
		NILogPrintf("Failed: no such package, or an unrecoverable error.\n");
	} else {
		NILogPrintf("Removed: %lu  Kept (still in use): %lu  Errors: %lu\n",
			(ULONG)report.FilesRemoved, (ULONG)report.FilesKept, (ULONG)report.Errors);
		if (report.Errors)
			ListLeftovers(pkgName);
		if (report.FilesModified)
			/* Note: the package's manifest is archived either way (see
			 * api_uninstall.c) -- there's no "run UNINSTALL FORCE
			 * afterward" recovery once this message has already been
			 * printed, since the package is no longer tracked past this
			 * point. FORCE only has an effect when given on THIS same
			 * run (include it upfront to remove modified files too). */
			NILogPrintf("Modified since install, left behind (untracked): %lu\n",
				(ULONG)report.FilesModified);
	}

	if (NILogPath())
		NILogPrintf("Log: %s\n", (ULONG)NILogPath());
	NILogClose();
	CloseLibrary(NewInstallBase);
	NewInstallBase = NULL;
}
