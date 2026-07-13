#ifndef ASKDIR_WINDOW_H
#define ASKDIR_WINDOW_H

#include <exec/types.h>
#include "eval.h"

/* ASKDIR_SETUP_FAILED means the window genuinely couldn't be created
 * (missing intuition/gadtools/graphics library, screen lock failure,
 * gadget creation failure) -- distinct from ASKDIR_ABORTED (the user
 * clicked Abort Install or the window's own close gadget), which is a
 * normal, successful outcome of running the window at all. Explicit
 * tri-state return rather than NULL+ctx->done inference, so a future
 * bug in askdir_window.c can't silently and permanently fall back to
 * the old ASL requester with no diagnostic -- see PrimAskdir
 * (prim_ask.c) for how each case is handled. */
enum AskDirResult { ASKDIR_OK, ASKDIR_ABORTED, ASKDIR_SETUP_FAILED };

/* Real custom drawer-browser window matching real Installer 4.33's own
 * askdir dialog: a directory listview, a "Selected Drawer" string
 * gadget, and Proceed/Parent Drawer/Show Drives/Make New Drawer/Abort
 * Install/Help buttons -- task #7 of the GUI-polish backlog, replacing
 * the previous prompt-alert-then-ASL-requester flow. *outPath is
 * arena-allocated (ctx->arena) and only valid when the return value is
 * ASKDIR_OK. helpText may be NULL (shows "No help available" if the
 * user clicks Help). defaultPath may be NULL (falls back to SYS:, or
 * to defaultPath itself if VolumeExists() confirms its volume is
 * actually mounted). */
enum AskDirResult AskDirWindow(struct EvalCtx *ctx, STRPTR prompt, STRPTR helpText,
	STRPTR defaultPath, STRPTR *outPath);

#endif /* ASKDIR_WINDOW_H */
