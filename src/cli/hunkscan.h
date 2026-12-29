#ifndef HUNKSCAN_H
#define HUNKSCAN_H

#include <exec/types.h>

/* Scans a hunk-format executable/library's raw on-disk content for an
 * embedded AmigaOS RomTag (Resident) structure and extracts its
 * version/revision, packed the same way NewInstall's `getversion`
 * documents it (per the real Installer.guide: version<<16 | revision).
 * Returns 0 if no RomTag could be found and validated.
 *
 * Needed because not every real library embeds a plain-text "$VER:"
 * cookie (prim_query.c's PrimGetversion falls back to scanning for one,
 * but confirmed via real Aminet libraries -- e.g. rtgmaster.library,
 * rtg/rtgCGX.library -- that some have NEITHER a $VER: cookie NOR any
 * readable text at all; their only version info lives in the RomTag).
 *
 * The RomTag's pointer fields (rt_MatchTag, rt_Name, rt_IdString,
 * rt_Init) only become valid absolute addresses AFTER a real loader
 * applies HUNK_RELOC32 relocations -- meaningless as raw file offsets
 * in general. This deliberately does NOT implement a full relocator;
 * it exploits two things that hold for the overwhelming majority of
 * real single/simple-multi-hunk libraries linked the ordinary way:
 *   1. rt_Version (a plain UBYTE, not a pointer) is always directly
 *      readable from the raw file bytes, no relocation involved.
 *   2. Amiga linkers conventionally build each hunk assuming its own
 *      base address is 0 (relocation adjusts this at load time), so a
 *      same-hunk pointer's PRE-relocation stored value is simply the
 *      byte offset into that hunk -- including rt_MatchTag (which
 *      self-references the matchword) and rt_IdString (which usually
 *      points at a version string placed right after the RomTag in
 *      the same hunk). This lets rt_MatchTag work as a validation
 *      check (must equal its own offset) and rt_IdString as a real,
 *      readable string offset, without ever applying a HUNK_RELOC32
 *      relocation record. If a given file doesn't follow this (a
 *      nonstandard link base, or the tag genuinely isn't found), this
 *      just returns 0 and PrimGetversion falls back further. */
LONG HunkScanVersion(UBYTE *buf, LONG size, BOOL *found);

/* Full pipeline for "what version is this file on disk": opens path,
 * reads the file, tries HunkScanVersion() first, then falls back to
 * scanning for a "$VER: name version.revision" text cookie. Returns 0
 * if the file can't be opened or no version could be determined either
 * way. Shared by prim_query.c's `getversion` and prim_fs.c's `copylib`
 * (which needs to compare source vs. already-installed destination
 * versions to implement its documented "only overwrite if newer"
 * behavior) so this fairly substantial logic lives in exactly one
 * place. */
LONG GetFileVersionFromDisk(STRPTR path);

/* The same; *found is also set for a library whose version is 0. */
LONG FindFileVersion(STRPTR path, BOOL *found);

#endif /* HUNKSCAN_H */
