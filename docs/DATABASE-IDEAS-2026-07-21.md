# Package-database performance/storage ideas (overnight design pass, 2026-07-21)

Status: PROPOSAL ONLY — nothing here is implemented. Written for
discussion; numbers below are reasoned from the code paths, not
benchmarked on hardware yet.

## What the "database" is today

- `packages/<pkg>.manifest` — plain text, one per package, appended
  line-by-line during install with an immediate flush per `NI_Record*`
  call (crash safety: a reset mid-install leaves a readable `.partial`).
- `index/files.idx` — refcounts for SHARED files. Rebuilt WHOLESALE on
  every `NI_CommitInstall` and `NI_UninstallPackage`: directory scan of
  `packages/`, then every manifest is opened and fully parsed
  (`index_io.c`, `II_MAX_ENTRIES` 512 in-memory table).
- `archive/<pkg>-<timestamp>.manifest` — uninstalled packages' manifests,
  kept forever by design.
- `NewInstall LIST` — directory scan + `MI_ReadPackageInfo` (open, parse
  header) on every manifest, every time.

## Where the time actually goes

On Amiga-class storage the dominant cost is Open()/Lock() latency and
seeks, not bytes parsed. Two hot spots scale with the number of
installed packages N, not with the package being handled:

1. **Index rebuild on commit/uninstall** — N file opens + full parses to
   incorporate ONE package's changes. At N=50 packages on a mechanical
   drive this is easily seconds of pure seek noise at the end of every
   install.
2. **LIST** — N opens per invocation just to print a table.

Manifest append-with-flush during install is NOT a hot spot worth
touching: it's one small Write+flush per recorded operation, and it IS
the crash-safety story. Leave it alone.

## Proposals, cheapest first

### P1. Incremental files.idx maintenance (the real win)

On commit: read files.idx (one open), merge in the new package's
SHARED entries (increment/append), atomic-rename `.new` over old.
On uninstall: same, decrementing. Cost becomes O(index size + this
package), i.e. ONE manifest parse instead of N.

Crash-safety stays intact because files.idx remains what it already is
— a rebuildable cache with atomic replacement. The wholesale rebuild
code doesn't go away: it stays as the repair path (`VERIFY
REBUILDINDEX`) and as the fallback whenever the incremental merge finds
anything inconsistent (missing idx, refcount would go negative, owner
already/never present). Drift risk is bounded by the same "stale until
next rebuild" contract the format doc already promises.

### P2. packages.idx — a LIST header cache (same pattern, new file)

One line per committed package: name, version, installed date,
tracking state, installed-from. Maintained exactly like files.idx
(incremental + atomic rename + rebuildable from manifests; VERIFY
REBUILDINDEX regenerates both). LIST then reads ONE file; INFO still
reads the real manifest. Also makes the bare-launch incomplete-install
check cheaper (it currently dir-scans for `.partial`).

### P3. Archive growth valve (storage, explicitly not urgent)

`archive/` grows forever by design (never hard-delete ethos — keep).
If it ever matters: a user-run `NewInstall TIDY` that keeps the last K
archived manifests per package and prints exactly what it would remove
before touching anything. Opt-in command only, never automatic.

## Considered and recommended AGAINST

- **Binary index/manifest format** — saves little (files are KBs; the
  cost is opens, not bytes) and destroys the hand-inspectable plain-text
  property that the whole tooling family (DiskPart MountLists etc.)
  deliberately keeps. Not worth it.
- **Buffering manifest writes during install** — undoes the
  crash-safety flush-per-entry contract to optimize a path that is
  already I/O-dominated by the actual file copying. No.
- **One monolithic database file for everything** — single point of
  corruption, loses per-package atomic rename semantics, gains nothing
  the two small caches don't.

## Suggested order

P1 alone removes the biggest per-install cost. P2 is small and shares
P1's merge/rename plumbing. P3 only if archive size ever actually
bothers anyone. All three are `newinstall.library` changes (reboot
needed to test, per the standing rule).
