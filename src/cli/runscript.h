#ifndef RUNSCRIPT_H
#define RUNSCRIPT_H

#include <exec/types.h>

/* Runs an Installer-language script: opens newinstall.library, reads
 * scriptPath whole into memory, parses it, evaluates each top-level
 * statement in order (stopping early if complete/exit/abort is reached),
 * then commits or aborts the NI_BeginInstall session depending on how it
 * ended. pkgName is currently derived from the script's filename (see
 * runscript.c) -- a real PACKAGE-NAME-declaring primitive/convention is
 * a later-phase concern.
 *
 * appName/language/userLevel: optional overrides (any/all may be NULL)
 * for @app-name/@language/@user-level, sourced from a launching Project
 * icon's APPNAME/LANGUAGE/DEFUSER-or-MINUSER ToolTypes -- see the real,
 * public Installer.guide's "Standard Invocation" node. NULL means "no
 * override, use this interpreter's own default" (see runscript.c: an
 * auto-detected locale/"english" for language, "0"/NOVICE for
 * userLevel, "" for appName -- matching a plain CLI-argument launch,
 * which has no icon to read ToolTypes from at all). */
struct RunOptions {
	LONG minLevel;       /* MINUSER, 0..2 */
	BOOL noPretend, noPrint, noLog;
	BOOL fromIcon;       /* the window is titled with the script name alone */
};
extern struct RunOptions runOptions;

/* "NOVICE"/"AVERAGE"/"EXPERT" -> 0..2 (anything else: 0) */
LONG ParseUserLevel(STRPTR s);

VOID RunScript(STRPTR scriptPath, STRPTR appName, STRPTR language, STRPTR userLevel);

#endif /* RUNSCRIPT_H */
