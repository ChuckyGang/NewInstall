/* `NewInstall LIST` -- what is installed, and where it came from. */
#include <exec/types.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "../lib/niapi.h"
#include "nilog.h"

void CmdList(void)
{
	APTR iter;
	STRPTR name;
	ULONG count = 0;

	iter = NI_OpenPackageList();
	if (iter) {
		/* name, date and script: what is needed to install it all again */
		NILogPrintf("%-24s %-10s %s\n", (ULONG)(STRPTR)"NAME",
			(ULONG)(STRPTR)"INSTALLED", (ULONG)(STRPTR)"INSTALLED FROM");

		while ((name = NI_NextPackageName(iter)) != NULL) {
			struct NIPackageInfo info;
			if (NI_GetPackageInfo(name, &info)) {
				info.Installed[10] = '\0';
				NILogPrintf("%-24s %-10s %s\n", (ULONG)(STRPTR)info.Name,
					(ULONG)(STRPTR)info.Installed, (ULONG)(STRPTR)info.Script);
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
}
