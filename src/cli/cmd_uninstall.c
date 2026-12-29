/* `NewInstall UNINSTALL <package> [FORCE] [PRETEND]`. */
#include <exec/types.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "../lib/niapi.h"
#include "../lib/manifest_io.h"
#include <exec/memory.h>
#include <dos/dosextens.h>
#include "nilog.h"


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

static BOOL Starts(STRPTR s, char *with)
{
	while (*with) if (*s++ != *with++) return FALSE;
	return TRUE;
}

static BOOL Same(STRPTR a, STRPTR b)
{
	return !NameGreater(a, b) && !NameGreater(b, a);
}

static VOID ListLeftovers(STRPTR package)
{
	char pkgName[NI_MAX_NAME];
	char newest[NI_MAX_PATH], path[NI_MAX_PATH], line[300], back[300];
	BPTR lock, fh;
	struct FileInfoBlock *fib;
	ULONG plen = 0, i;

	MI_ShortName(pkgName, package, NI_ARCHIVE_NAME_MAX);
	while (pkgName[plen]) plen++;
	newest[0] = back[0] = '\0';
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

	{ ULONG k = 0; STRPTR p; /* its full name */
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
		/* a file that was there before is there again: no surprise */
		if (Starts((STRPTR)line, "ENTRY TYPE=REPLACED")) {
			for (i = 0; (back[i] = pathStart[i]); i++) ;
			continue;
		}
		if (Starts((STRPTR)line, "ENTRY TYPE=ASSIGN") || Same(pathStart, (STRPTR)back)) continue;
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

/* Uninstalls and logs it; the library is open.  FALSE: nothing was done. */
BOOL UninstallPackage(STRPTR pkgName, ULONG flags, struct NIUninstallReport *report)
{
	BOOL ok;

	{
		char tag[80]; ULONG i = 0; STRPTR p;
		for (p = (STRPTR)"un-"; *p && i < sizeof(tag) - 1;) tag[i++] = *p++;
		for (p = pkgName; *p && i < sizeof(tag) - 1;) tag[i++] = *p++;
		tag[i] = '\0';
		NILogOpen((STRPTR)tag);
	}
	NILogPrintf(flags & NIUF_DRYRUN ? (STRPTR)"Pretend-uninstalling %s...\n" : (STRPTR)"Uninstalling %s...\n",
		(ULONG)pkgName);

	ok = NI_UninstallPackage(pkgName, flags, report) != 0;
	if (!ok) {
		NILogPrintf("Failed: no such package, or an unrecoverable error.\n");
	} else {
		NILogPrintf("Removed: %lu  Kept (still in use): %lu  Errors: %lu\n",
			(ULONG)report->FilesRemoved, (ULONG)report->FilesKept, (ULONG)report->Errors);
		if (report->Errors)
			ListLeftovers(pkgName);
		if (report->FilesModified)
			/* The record is archived either way, so FORCE has to be given
			 * on this same run to remove modified files too. */
			NILogPrintf("Modified since install, left behind (untracked): %lu\n",
				(ULONG)report->FilesModified);
	}

	if (NILogPath())
		NILogPrintf("Log: %s\n", (ULONG)NILogPath());
	NILogClose();
	return ok;
}

void CmdUninstall(STRPTR pkgName, ULONG flags)
{
	struct NIUninstallReport report;

	UninstallPackage(pkgName, flags, &report);
}
