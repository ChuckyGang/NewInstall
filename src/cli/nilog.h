/* nilog.h -- per-run transcript log.
 *
 * Every script run (and every UNINSTALL) writes a plain-text transcript to
 * S:NewInstall/logs/<package>-<yyyymmdd-hhmmss>.log: everything printed to
 * the console, plus the answer given to every ask* primitive and to the
 * abort/rollback requester.  A Workbench (icon) launch has no console at
 * all, so the log is the only record of what a real user saw and chose.
 * The directory is on the same disk as the package database, so it is
 * readable from the host side of an emulator after the fact.
 *
 * NILogPrintf() replaces Printf() throughout the CLI: it prints to the
 * console when there is one and mirrors the text into the open log. */
#ifndef NILOG_H
#define NILOG_H

#include <exec/types.h>

#define NI_LOG_DIR "S:NewInstall/logs"

/* Open the log for `tag` (package name / "uninstall-<pkg>").  Returns
 * FALSE (and logs nothing) if the directory cannot be created. */
BOOL NILogOpen(STRPTR tag);
VOID NILogClose(VOID);
/* Where the open log goes on to: a file is the default; NONE closes and
 * removes it, PRINTER replaces it by PRT:. */
VOID NILogNone(VOID);
VOID NILogPrinter(VOID);
/* FALSE keeps NILogPrintf() out of the console (a Workbench start, where the
 * installation window says it all); the log gets everything regardless. */
VOID NILogConsole(BOOL on);
BOOL NILogConsoleOn(VOID);
/* Console (if any) + log. */
VOID NILogPrintf(STRPTR fmt, ...);
/* Log only - answers, decisions, anything the console already showed
 * differently (e.g. inside a requester or a custom window). */
VOID NILogOnly(STRPTR fmt, ...);
/* Path of the current log, or NULL. */
STRPTR NILogPath(VOID);

#endif
