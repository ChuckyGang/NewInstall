#ifndef USERLEVEL_WINDOW_H
#define USERLEVEL_WINDOW_H

#include <exec/types.h>

/* Same tri-state convention as askdir_window.h's AskDirResult, for the
 * same reason: explicit result rather than inferring "did it work" from
 * a side effect, so a future bug here can't silently mask itself. */
enum UserLevelResult { USERLEVEL_OK, USERLEVEL_ABORTED, USERLEVEL_SETUP_FAILED };

/* Real Installer's own "Set Installation Mode" screen -- Novice/
 * Intermediate/Expert radio choice + Proceed/Abort Install, shown once
 * at the very start of every real install (task #8 of the GUI-polish
 * backlog). defaultLevel is 0/1/2 (Novice/Average/Expert), pre-selected
 * in the radio group; *outLevel receives the user's choice (0/1/2) on
 * USERLEVEL_OK. */
enum UserLevelResult ShowUserLevelWindow(LONG defaultLevel, LONG *outLevel);

#endif /* USERLEVEL_WINDOW_H */
