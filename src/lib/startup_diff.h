#ifndef STARTUP_DIFF_H
#define STARTUP_DIFF_H

#include <exec/types.h>

/* Per the real, public Installer.guide's "s_startup" node: "(startup
 * <appname> <parameters>) This command edits the S:User-Startup file...
 * Installer will modify the user's Startup-Sequence if needed" -- i.e.
 * User-Startup, sourced BY Startup-Sequence, is the actual edit target,
 * never Startup-Sequence itself. Previously hardcoded to
 * "S:startup-sequence" directly -- flagged live as wrong (real installers
 * don't touch it), and risked deeper boot-sequence damage than editing
 * the file specifically designed to be a safe, re-runnable drop-in point. */
#define NI_STARTUP_TARGET "S:User-Startup"

/* Inserts or updates (idempotent re-run) a marker-delimited block in
 * S:User-Startup: ";BEGIN marker" / commandText / ";END marker".
 * If a block with this marker already exists, its content is replaced
 * in place; otherwise the new block is appended at the end of the file. */
BOOL SD_ApplyBlock(STRPTR marker, STRPTR commandText);

/* Appends one BLOCK record to startup/<pkgName>.startupdiff (a package
 * can make more than one startup edit, each gets its own DIFFID -- see
 * docs/MANIFEST-FORMAT.md). Returns the new diffId (1-based), or 0 on
 * failure. */
LONG SD_RecordDiff(STRPTR pkgName, STRPTR marker, STRPTR commandText);

/* Looks up diffId in startup/<pkgName>.startupdiff for its marker, then
 * removes that marker's block from S:User-Startup -- located by the
 * ";BEGIN marker"/";END marker" text, not stored line numbers (other
 * packages may have inserted/removed blocks since). Returns FALSE if the
 * sidecar, the diffId, or the matching block in S:User-Startup isn't
 * found (reported to the caller, not guessed at). */
BOOL SD_RevertDiff(STRPTR pkgName, ULONG diffId);

#endif /* STARTUP_DIFF_H */
