/* `NewInstall VERIFY [REBUILDINDEX]` -- integrity check. */
#include <exec/types.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "../lib/niapi.h"

extern struct Library *NewInstallBase;

void CmdVerify(BOOL rebuildIndex)
{
	APTR iter;
	STRPTR name;
	ULONG count = 0;

	NewInstallBase = OpenLibrary((STRPTR)NEWINSTALL_LIBNAME, 0);
	if (!NewInstallBase) {
		Printf("Cannot open %s\n", (ULONG)(STRPTR)NEWINSTALL_LIBNAME);
		return;
	}

	iter = NI_OpenPackageList();
	if (iter) {
		while ((name = NI_NextPackageName(iter)) != NULL) {
			struct NIPackageInfo info;
			if (NI_GetPackageInfo(name, &info) && info.Tracking == NI_TRACKING_PARTIAL)
				Printf("  [PARTIAL TRACKING] %s: %s\n", (ULONG)name, (ULONG)(STRPTR)info.Notes);
			count++;
		}
		NI_ClosePackageList(iter);
	}
	Printf("%lu package(s) found.\n", (ULONG)count);

	{
		APTR incIter = NI_OpenIncompleteList();
		struct NIIncompleteInfo inc;
		ULONG incCount = 0;

		if (incIter) {
			while (NI_NextIncomplete(incIter, &inc)) {
				Printf("  [INSTALL INTERRUPTED] %s: %s (%lu item(s) recorded)\n",
					(ULONG)(STRPTR)inc.Name,
					(ULONG)(STRPTR)(inc.Status == NI_INCOMPLETE_ABORTED ? "aborted" : "never completed"),
					(ULONG)inc.EntryCount);
				incCount++;
			}
			NI_CloseIncompleteList(incIter);
		}
		if (incCount)
			Printf("%lu incomplete install(s) found -- see docs/MANIFEST-FORMAT.md.\n", (ULONG)incCount);
	}

	if (rebuildIndex) {
		Printf("Rebuilding index...\n");
		if (NI_RebuildIndex())
			Printf("Done.\n");
		else
			Printf("Failed to rebuild index/files.idx.\n");
	}

	CloseLibrary(NewInstallBase);
	NewInstallBase = NULL;
}
