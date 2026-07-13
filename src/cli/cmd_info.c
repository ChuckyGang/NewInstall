/* `NewInstall INFO <package>` -- full manifest dump. */
#include <exec/types.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "../lib/niapi.h"

extern struct Library *NewInstallBase;

void CmdInfo(STRPTR pkgName)
{
	struct NIPackageInfo info;
	APTR iter;
	struct NIFileEntry entry;

	NewInstallBase = OpenLibrary((STRPTR)NEWINSTALL_LIBNAME, 0);
	if (!NewInstallBase) {
		Printf("Cannot open %s\n", (ULONG)(STRPTR)NEWINSTALL_LIBNAME);
		return;
	}

	if (!NI_GetPackageInfo(pkgName, &info)) {
		Printf("No such package: %s\n", (ULONG)pkgName);
		CloseLibrary(NewInstallBase);
		NewInstallBase = NULL;
		return;
	}

	Printf("Package:   %s\n", (ULONG)(STRPTR)info.Name);
	Printf("Version:   %s\n", (ULONG)(STRPTR)info.Version);
	Printf("Installed: %s\n", (ULONG)(STRPTR)info.Installed);
	Printf("From:      %s\n", (ULONG)(STRPTR)info.InstalledFrom);
	Printf("Script:    %s\n", (ULONG)(STRPTR)info.Script);
	Printf("Tracking:  %s\n", (ULONG)(STRPTR)(info.Tracking == NI_TRACKING_PARTIAL ? "PARTIAL" : "complete"));
	if (info.Notes[0])
		Printf("Notes:     %s\n", (ULONG)(STRPTR)info.Notes);
	Printf("Entries:   %lu\n\n", (ULONG)info.EntryCount);

	iter = NI_OpenPackageFiles(pkgName);
	if (iter) {
		while (NI_NextPackageFile(iter, &entry)) {
			switch (entry.Type) {
			case NI_ENTRY_DIR:
				Printf("  DIR    %s\n", (ULONG)(STRPTR)entry.Path);
				break;
			case NI_ENTRY_FILE:
				Printf("  FILE   %s%s (refcount %ld)\n",
					(ULONG)(STRPTR)entry.Path,
					(ULONG)(STRPTR)((entry.Flags & NIF_SHARED) ? " [shared]" : ""),
					(LONG)NI_GetFileRefCount(entry.Path));
				break;
			case NI_ENTRY_ASSIGN:
				Printf("  ASSIGN %s -> %s\n", (ULONG)(STRPTR)entry.Name, (ULONG)(STRPTR)entry.Path);
				break;
			case NI_ENTRY_TOOLTYPE:
				Printf("  TOOLTYPE %s\n", (ULONG)(STRPTR)entry.Path);
				Printf("    before: %s\n", (ULONG)(STRPTR)entry.Before);
				Printf("    after:  %s\n", (ULONG)(STRPTR)entry.After);
				break;
			case NI_ENTRY_STARTUP:
				Printf("  STARTUP marker=%s diffid=%ld\n", (ULONG)(STRPTR)entry.Name, (LONG)entry.Size);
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
