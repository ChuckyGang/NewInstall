/* `NewInstall INFO <package>` -- full manifest dump. */
#include <exec/types.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "../lib/niapi.h"
#include "nilog.h"

extern struct Library *NewInstallBase;

void CmdInfo(STRPTR pkgName)
{
	struct NIPackageInfo info;
	APTR iter;
	struct NIFileEntry entry;

	NewInstallBase = OpenLibrary((STRPTR)NEWINSTALL_LIBNAME, 0);
	if (!NewInstallBase) {
		NILogPrintf("Cannot open %s\n", (ULONG)(STRPTR)NEWINSTALL_LIBNAME);
		return;
	}

	if (!NI_GetPackageInfo(pkgName, &info)) {
		NILogPrintf("No such package: %s\n", (ULONG)pkgName);
		CloseLibrary(NewInstallBase);
		NewInstallBase = NULL;
		return;
	}

	NILogPrintf("Package:   %s\n", (ULONG)(STRPTR)info.Name);
	NILogPrintf("Version:   %s\n", (ULONG)(STRPTR)info.Version);
	NILogPrintf("Installed: %s\n", (ULONG)(STRPTR)info.Installed);
	NILogPrintf("From:      %s\n", (ULONG)(STRPTR)info.InstalledFrom);
	NILogPrintf("Script:    %s\n", (ULONG)(STRPTR)info.Script);
	NILogPrintf("Tracking:  %s\n", (ULONG)(STRPTR)(info.Tracking == NI_TRACKING_PARTIAL ? "PARTIAL" : "complete"));
	if (info.Notes[0])
		NILogPrintf("Notes:     %s\n", (ULONG)(STRPTR)info.Notes);
	NILogPrintf("Entries:   %lu\n\n", (ULONG)info.EntryCount);

	iter = NI_OpenPackageFiles(pkgName);
	if (iter) {
		while (NI_NextPackageFile(iter, &entry)) {
			switch (entry.Type) {
			case NI_ENTRY_DIR:
				NILogPrintf("  DIR    %s\n", (ULONG)(STRPTR)entry.Path);
				break;
			case NI_ENTRY_FILE:
				NILogPrintf("  FILE   %s%s (refcount %ld)\n",
					(ULONG)(STRPTR)entry.Path,
					(ULONG)(STRPTR)((entry.Flags & NIF_SHARED) ? " [shared]" : ""),
					(LONG)NI_GetFileRefCount(entry.Path));
				break;
			case NI_ENTRY_ASSIGN:
				NILogPrintf("  ASSIGN %s -> %s\n", (ULONG)(STRPTR)entry.Name, (ULONG)(STRPTR)entry.Path);
				break;
			case NI_ENTRY_TOOLTYPE:
				NILogPrintf("  TOOLTYPE %s\n", (ULONG)(STRPTR)entry.Path);
				NILogPrintf("    before: %s\n", (ULONG)(STRPTR)entry.Before);
				NILogPrintf("    after:  %s\n", (ULONG)(STRPTR)entry.After);
				break;
			case NI_ENTRY_STARTUP:
				NILogPrintf("  STARTUP marker=%s diffid=%ld\n", (ULONG)(STRPTR)entry.Name, (LONG)entry.Size);
				break;
			default:
				break;
			}
		}
		NI_ClosePackageFiles(iter);
	}

	CloseLibrary(NewInstallBase);
	NewInstallBase = NULL;
}
