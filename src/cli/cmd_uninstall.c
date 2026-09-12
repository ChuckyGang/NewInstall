/* `NewInstall UNINSTALL <package> [FORCE] [PRETEND]`. */
#include <exec/types.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "../lib/niapi.h"
#include "nilog.h"

extern struct Library *NewInstallBase;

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
		NILogPrintf("Removed: %lu  Kept (still shared): %lu  Errors: %lu\n",
			(ULONG)report.FilesRemoved, (ULONG)report.FilesKept, (ULONG)report.Errors);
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
