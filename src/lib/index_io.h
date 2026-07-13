#ifndef INDEX_IO_H
#define INDEX_IO_H

#include <exec/types.h>

/* Rebuilds index/files.idx wholesale by scanning every packages/*.manifest
 * (never .partial/.aborted) for SHARED=YES FILE entries and counting
 * references. Write .new then Rename() over the old file -- see
 * docs/MANIFEST-FORMAT.md's crash-safety principle. Called at the end of
 * NI_CommitInstall and NI_UninstallPackage, and by `NewInstall VERIFY
 * REBUILDINDEX`. */
BOOL II_Rebuild(VOID);

/* Reads index/files.idx. Returns 0 if path isn't a SHARED entry in any
 * committed manifest (including genuinely-untracked paths) or the index
 * doesn't exist yet (II_Rebuild hasn't run). */
LONG II_GetRefCount(STRPTR path);

/* TRUE if some package OTHER than excludingPkg (may be NULL) still
 * references path, per the current index. */
BOOL II_IsReferenced(STRPTR path, STRPTR excludingPkg);

#endif /* INDEX_IO_H */
