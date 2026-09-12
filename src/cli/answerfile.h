/* answerfile.h - record / (later) replay of interactive answers.
 *
 * `installer <script|dir> CREATEANSWER [<outfile>]` runs the install
 * normally but captures the answer to every ask* call, in the order the
 * script asks them, into a plain-text answer file.  Replaying that file
 * (a later feature) drives a fully unattended install - the basis of a
 * deploy system.  The prompt text is written only as a human comment; the
 * match on replay is positional (Nth ask), with the type as a sanity check.
 */
#ifndef ANSWERFILE_H
#define ANSWERFILE_H

#include <exec/types.h>

/* Called from dispatch() when CREATEANSWER is on the command line.  outPath
 * may be NULL (derive a default next to the script, else RAM:). */
VOID AF_RequestCreate(STRPTR outPath);
BOOL AF_IsRequested(VOID);

/* Open the answer file for a run (no-op unless AF_RequestCreate was called).
 * scriptPath/pkgName are used to derive the default path. */
VOID AF_Begin(STRPTR scriptPath, STRPTR pkgName);
/* Record one answer (no-op unless open).  type = the ask primitive name. */
VOID AF_Record(STRPTR type, STRPTR prompt, STRPTR value);
VOID AF_End(VOID);
STRPTR AF_Path(VOID);   /* path of the open answer file, or NULL */

#endif
