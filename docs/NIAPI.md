# newinstall.library API

`newinstall.library` is a normal AmigaOS shared library: `OpenLibrary("newinstall.library", 0)`,
call the functions below, `CloseLibrary()`. It's used the same way by this
project's own CLI (`src/cli/`) and by any other software (a GUI front-end,
a third-party installer) that wants to record what it does, list installed
packages, or uninstall cleanly. All tracking/manifest logic lives here —
callers never touch `SYS:Prefs/NewInstall/` directly.

The authoritative source is `src/lib/niapi.h` (every function is documented
there with its exact LVO offset and register assignment); this file is a
task-oriented tour of the same API. See `docs/MANIFEST-FORMAT.md` for the
on-disk shapes these calls read and write.

## No `.fd`/`.sfd` file

This isn't a stock NDK library, so there's no auto-generated `proto/`
header. If you're calling it from C with this project's own toolchain
(`m68k-amiga-elf-gcc`), use `src/cli/niapi_stubs.s` as-is (or copy it) —
it's a hand-written LVO call stub per function. If you're writing your own
caller from a different toolchain, the register convention is: `a6` =
library base (as always), pointer-shaped arguments in `a0`/`a1`/`a2`
left-to-right, scalar arguments in `d0`/`d1`/`d2` left-to-right (the two
sequences are independent — a `(ptr, scalar, ptr)` signature uses
`a0`, `d0`, `a1`). Return value in `d0`. The one exception
(`NI_RecordTooltypeEdit`, needing a 4th pointer) is called out at its
declaration.

## Recording an install: one session per script run

```c
APTR session = NI_BeginInstall("HelloApp", "1.2", "SYS:Install");
if (!session) { /* couldn't create the manifest -- bail */ }

/* ... do real work, call NI_RecordDir/NI_RecordFile/etc. as you go ... */

if (all_went_well)
    NI_CommitInstall(session);   /* atomically renames .partial -> .manifest */
else
    NI_AbortInstall(session);    /* renames .partial -> .aborted, kept for inspection */
```

Call the matching `NI_Record*` function immediately after each real disk
mutation, not batched at the end — every call appends one line to the
open manifest and flushes immediately, so a crash mid-script leaves a
truncated-but-parseable `.manifest.partial` rather than losing everything
recorded so far (`NewInstall LIST`/`VERIFY` surface it as an interrupted
install — see the "Incomplete installs" section below).

| Call | Records |
|---|---|
| `NI_RecordDir(session, path)` | a directory |
| `NI_RecordFile(session, path, flags, size, checksum)` | a copied file. `flags` is `NIF_SHARED` (needs refcounting, e.g. a `LIBS:` file another package might also install) or `NIF_PRIVATE` (deleted unconditionally on uninstall) |
| `NI_RecordAssign(session, name, path)` | an assign |
| `NI_RecordTooltypeEdit(session, iconPath, beforeTags, afterTags)` | an icon tooltype edit — `beforeTags`/`afterTags` are `;`-joined full snapshots of the tooltype list, used to restore it verbatim on uninstall |
| `NI_RecordStartupDiff(session, marker, blockText)` → diffId | a marker-delimited block edit to `S:startup-sequence`. This call only *records* the edit for later revert; the caller (e.g. `prim_startup.c`) performs the actual insert/update against the file itself |
| `NI_MarkIncompleteTracking(session, reason)` | flips the manifest's tracking to `PARTIAL` — call this before doing anything this library can't see (e.g. shelling out to an arbitrary command), so `LIST`/`INFO` can flag the package as not-fully-tracked |

## Querying installed packages

```c
APTR iter = NI_OpenPackageList();
STRPTR name;
while ((name = NI_NextPackageName(iter)) != NULL) {
    struct NIPackageInfo info;
    if (NI_GetPackageInfo(name, &info))
        /* info.Name/Version/Installed/Script/Tracking/EntryCount/Notes */ ;
}
NI_ClosePackageList(iter);
```

To walk one package's individual entries (`struct NIFileEntry`, tagged by
`NI_ENTRY_DIR`/`FILE`/`ASSIGN`/`TOOLTYPE`/`STARTUP`):

```c
APTR iter = NI_OpenPackageFiles("HelloApp");
struct NIFileEntry e;
while (NI_NextPackageFile(iter, &e)) { /* ... */ }
NI_ClosePackageFiles(iter);
```

`NI_GetFileRefCount(path)` / `NI_IsFileReferenced(path, excludingPkg)` answer
"how many/any other installed package(s) still reference this shared file"
— what `NI_UninstallPackage` itself uses to decide whether a `SHARED` file's
physical deletion is safe.

## Uninstalling

```c
struct NIUninstallReport report;
LONG ok = NI_UninstallPackage("HelloApp", 0, &report);
/* report.FilesRemoved / FilesKept / Errors / FilesModified */
```

Walks the package's `ENTRY` lines in **reverse** (undoes dependent things —
a file inside a directory, an assign into it — before the thing they
depended on), decrements shared-file refcounts, deletes a `FILE`/`DIR` only
once its refcount hits zero, reverts `TOOLTYPE`/`STARTUP` edits, then
archives the manifest to `archive/<pkg>-<timestamp>.manifest` (never
hard-deleted).

`flags` is a combination of:
- `NIUF_DRYRUN` — report what *would* happen, change nothing on disk.
- `NIUF_FORCE` — normally, a `FILE` entry whose on-disk checksum no
  longer matches what was recorded at install time (edited or replaced
  since) is left in place rather than deleted, and counted in
  `report.FilesModified` — this flag deletes it anyway. Note the
  manifest is archived either way once `NI_UninstallPackage` returns, so
  `FORCE` only has an effect when given on the *same* call; there's no
  "leave it, then retry with FORCE later" workflow once a non-`FORCE`
  uninstall has already completed.
- `NIUF_KEEPFILES` — archive the manifest as usual but don't delete any
  files (an explicit "just stop tracking this" operation).

## Incomplete installs

Distinct from `NI_TRACKING_PARTIAL` (a *committed* manifest that used the
`execute`/`run`/`rexx` escape hatch, so parts of what it did are simply
invisible to this library) — these are installs that never committed at
all: `packages/*.manifest.partial` (crashed or interrupted mid-script) and
`packages/*.aborted` (`NI_AbortInstall` ran to completion, or an explicit
`(abort)` in the script).

```c
APTR iter = NI_OpenIncompleteList();
struct NIIncompleteInfo inc;
while (NI_NextIncomplete(iter, &inc))
    /* inc.Name, inc.Status (NI_INCOMPLETE_PARTIAL|NI_INCOMPLETE_ABORTED),
     * inc.EntryCount (how much was recorded before the interruption) */ ;
NI_CloseIncompleteList(iter);
```

`NewInstall LIST` and `NewInstall VERIFY` both surface these.

## Maintenance

`NI_RebuildIndex()` wholesale-regenerates `index/files.idx` by rescanning
every `packages/*.manifest`. Called automatically after every
`NI_CommitInstall`/`NI_UninstallPackage`; the only reason to call it
yourself is recovering from something external tampering with the
`packages/` directory (what `NewInstall VERIFY REBUILDINDEX` does).

`NI_GetLibraryVersion()` returns the library's version number — the
simplest possible call, useful as a "did `OpenLibrary()` actually work"
smoke test (`NewInstall VERSION` uses exactly this).
