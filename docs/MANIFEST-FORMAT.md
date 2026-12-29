# NewInstall on-disk format

## Root

`S:NewInstall/` (auto-created on first
`NI_BeginInstall()` call if missing). TEMPORARY location, chosen for easy
visibility while real-world-testing against actual Aminet scripts --
originally `SYS:Prefs/NewInstall/`, and a properly configurable root
(a real `NEWINSTALL:` assign that is actually honored, not just a
path anyone could work around by hand) is a planned future improvement.

```
NewInstall/
  packages/<pkg>.manifest[.partial|.aborted]
  archive/<pkg>-<timestamp>.old
  index/files.idx
  startup/<pkg>.startupdiff
```

## Crash-safety principle

Manifests are the sole source of truth. `index/files.idx` is a rebuildable
cache: always regenerated wholesale (write `.new`, then `Rename()` over the
old file), never patched in place. This bounds any corruption to "stale
until the next Commit/Uninstall or an explicit `NewInstall VERIFY
REBUILDINDEX` rescan of `packages/*.manifest`."

Every `NI_Record*` call appends one line to the open `.partial` manifest
and flushes immediately, so a mid-install crash/reset leaves a
truncated-but-parseable file. `NI_BeginInstall` creates `<pkg>.manifest.partial`;
`NI_CommitInstall` renames it to `<pkg>.manifest` (atomic AmigaDOS
`Rename()`) and rebuilds the index; `NI_AbortInstall` renames it to
`<pkg>.manifest.aborted` instead of deleting it (forensic inspection).
`NewInstall LIST`/`VERIFY` surface any `.partial`/`.aborted` file found as
an interrupted or abandoned install.

## `packages/<pkg>.manifest`

Plain text. A `KEY=value` header block, a blank line, then one `ENTRY` line
per recorded operation **in execution order** (required for correct LIFO
uninstall — entries are walked in reverse), then a final `END` line.

```
PACKAGE=HelloApp
VERSION=1.2
INSTALLED=2026-07-12 14:03:11
SCRIPT=Amiga:Install/HelloApp/Install
INSTALLEDFROM=Amiga:Install/HelloApp/
TRACKING=COMPLETE
NOTES=

ENTRY TYPE=DIR PATH="SYS:HelloApp"
ENTRY TYPE=FILE PATH="SYS:HelloApp/HelloApp" SHARED=NO SIZE=10432 CHECKSUM=a1b2c3d4
ENTRY TYPE=FILE PATH="LIBS:hello.library" SHARED=YES VERSION=3 SIZE=4096 CHECKSUM=9f8e7d6c
ENTRY TYPE=ASSIGN NAME=HELLOAPP PATH="SYS:HelloApp"
ENTRY TYPE=TOOLTYPE PATH="SYS:HelloApp.info" BEFORE="X=1" AFTER="X=1;Y=2"
ENTRY TYPE=STARTUP MARKER=HelloApp DIFFID=1
ENTRY TYPE=RENAME PATH="C:Foo.old" FROM="C:Foo"
ENTRY TYPE=REPLACED PATH="S:Foo.prefs" FROM="S:NewInstall/backup/1"
END
```

Header fields:
- `PACKAGE` — name, matches the filename (without `.manifest`), unless it has more than 13 characters: file names are then shortened to 8 characters, `~` and a checksum, as FFS allows 30 characters in all.
- `VERSION` — free-form string from the install script.
- `INSTALLED` — `YYYY-MM-DD HH:MM:SS`, set at `NI_BeginInstall`.
- `SCRIPT` — full path (volume and drawers) of the install script that was
  run, so that the software can be found and installed again later.
- `INSTALLEDFROM` — the script's own containing directory (`pathonly`
  of `SCRIPT`), i.e. the source archive/drawer this package was
  installed FROM (not the script file itself). Shown by `NewInstall
  INFO` as `From:`.
- `TRACKING` — `COMPLETE` or `PARTIAL` (flipped to `PARTIAL` by
  `NI_MarkIncompleteTracking`, Phase 3, when a script uses
  `execute`/`run`/`rexx`).
- `NOTES` — free text, accumulates escape-hatch command lines (Phase 3) and
  any other diagnostic text; empty in the common case.

Undoing what was there before:

- `RENAME`: the script renamed `FROM` to `PATH`. Uninstalling renames it back,
  unless there is something called `FROM` again.
- `REPLACED`: `PATH` was on the disk before any recorded installation, and was
  overwritten. The old file is kept as `FROM` and is put back after the new one
  has been deleted.

Commands that a script runs (`run`, `execute`, `rexx`) are noted with `NOTE=`.
What they do is found afterwards, as far as possible:

- everything in a drawer that the installation has made is recorded;
- `S:Startup-Sequence`, `S:User-Startup` and each file named in the command are
  compared with how they were. A changed one gets a `REPLACED` and a `FILE`
  entry, so the old one comes back unless somebody has changed it since; a new
  one gets a `FILE` entry.

When a package is installed again, entries that only the old record has are
kept, in front of the new ones.

Entry types (`ENTRY TYPE=...`):
- `DIR PATH="..."` — a directory made by this installation, or one that
  another NewInstall record already lists. A directory that was simply there
  before is not recorded, so uninstalling never deletes it.
- `FILE PATH="..." SHARED=YES|NO [VERSION=n] SIZE=n CHECKSUM=n` — a file
  copied by `copyfiles`/`copylib`/`textfile`. `SHARED=YES` marks files that
  live in a commonly-shared location (`LIBS:`, `DEVS:`, `FONTS:`, etc.) and
  therefore need reference counting; `SHARED=NO` files are deleted
  unconditionally on uninstall (no other package can plausibly reference
  a path inside the package's own private directory). At uninstall time,
  unless `NIUF_FORCE` is given, a file whose on-disk checksum no longer
  matches `CHECKSUM=` (edited or replaced since install) is left in place
  rather than deleted — reported as "modified" in the uninstall summary.
  `CHECKSUM=0` with `SIZE=0` means "never tracked" (e.g. `rename`'s
  destination) and is always eligible for deletion.
- `ASSIGN NAME="..." PATH="..."` — an assign made by `makeassign`.
- `TOOLTYPE PATH="..." BEFORE="..." AFTER="..."` — a tooltype edit made by
  `tooltype`; `BEFORE`/`AFTER` are `;`-joined snapshots of the icon's full
  tooltype list, used to restore it verbatim on uninstall.
- `STARTUP MARKER="..." DIFFID=n` — a marker-block edit made by `startup`;
  `DIFFID` indexes into the package's `startup/<pkg>.startupdiff` sidecar
  (a package can make more than one `startup` edit, or re-apply the same
  marker more than once — re-applying the same marker within one script
  run updates the block in place rather than duplicating it, and only the
  most recent `DIFFID` for a given marker actually reverts anything on
  uninstall; earlier ones for the same marker are no-ops, not errors).

Values are `KEY=value` tokens separated by whitespace; a value containing
spaces or `=` must be double-quoted (`PATH="SYS:My App"`), matching
DiskPart's `script.c` token conventions. Parsing tolerates a truncated
final line (no `END`, or a partial `ENTRY` line) without failing — a
`.partial` file left by an interrupted install is still readable up to
its last complete line.

## `index/files.idx`

A rebuildable cache, one line per file path that appears as a `SHARED=YES`
`ENTRY` in any committed manifest:

```
PATH="LIBS:hello.library" REFCOUNT=2 OWNERS=HelloApp,GoodbyeApp
PATH="SYS:HelloApp/HelloApp" REFCOUNT=1 OWNERS=HelloApp
```

Rebuilt wholesale by scanning every `packages/*.manifest` (never
`.partial`/`.aborted`) whenever `NI_CommitInstall`/`NI_UninstallPackage`
run, or on demand via `NewInstall VERIFY REBUILDINDEX`. Non-shared
(`SHARED=NO`) files are not tracked in the index at all — their
reference count is always implicitly 1 (owned solely by the package that
created them).

## `archive/<pkg>-<timestamp>.old`

Where `NI_UninstallPackage` moves a package's manifest after processing it
— never hard-deleted, matching the hand-inspectable, low-tech-friendly
ethos used elsewhere in this user's Amiga tooling (e.g. DiskPart's
plain-text MountList output). `<timestamp>` is `YYYYMMDD-HHMMSS`.
