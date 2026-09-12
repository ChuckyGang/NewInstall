/* `NewInstall LIST` -- table of installed packages. */
#include <exec/types.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "../lib/niapi.h"
#include "nilog.h"

extern struct Library *NewInstallBase;

void CmdList(void)
{
	APTR iter;
	STRPTR name;
	ULONG count = 0;

	NewInstallBase = OpenLibrary((STRPTR)NEWINSTALL_LIBNAME, 0);
	if (!NewInstallBase) {
		NILogPrintf("Cannot open %s\n", (ULONG)(STRPTR)NEWINSTALL_LIBNAME);
		return;
	}

	iter = NI_OpenPackageList();
	if (iter) {
		NILogPrintf("%-20s %-10s %-20s %s\n",
			(ULONG)(STRPTR)"NAME", (ULONG)(STRPTR)"VERSION",
			(ULONG)(STRPTR)"INSTALLED", (ULONG)(STRPTR)"TRACKING");

		while ((name = NI_NextPackageName(iter)) != NULL) {
			struct NIPackageInfo info;
			if (NI_GetPackageInfo(name, &info)) {
				NILogPrintf("%-20s %-10s %-20s %s\n",
					(ULONG)(STRPTR)info.Name, (ULONG)(STRPTR)info.Version,
					(ULONG)(STRPTR)info.Installed,
					(ULONG)(STRPTR)(info.Tracking == NI_TRACKING_PARTIAL ? "PARTIAL" : "complete"));
				count++;
			}
		}
		NI_ClosePackageList(iter);
	}

	if (count == 0)
		NILogPrintf("No packages installed.\n");

	{
		APTR incIter = NI_OpenIncompleteList();
		struct NIIncompleteInfo inc;

		if (incIter) {
			while (NI_NextIncomplete(incIter, &inc))
				NILogPrintf("  [INSTALL INTERRUPTED] %s: %s (%lu item(s) recorded)\n",
					(ULONG)(STRPTR)inc.Name,
					(ULONG)(STRPTR)(inc.Status == NI_INCOMPLETE_ABORTED ? "aborted" : "never completed"),
					(ULONG)inc.EntryCount);
			NI_CloseIncompleteList(incIter);
		}
	}

	CloseLibrary(NewInstallBase);
	NewInstallBase = NULL;
}
