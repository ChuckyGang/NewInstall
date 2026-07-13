#ifndef ASKOPTIONS_WINDOW_H
#define ASKOPTIONS_WINDOW_H

#include <exec/types.h>

/* Same tri-state convention as AskDirResult/UserLevelResult, for the
 * same reason: explicit result rather than inferring "did it work"
 * from a side effect. */
enum AskOptionsResult { ASKOPTIONS_OK, ASKOPTIONS_ABORTED, ASKOPTIONS_SETUP_FAILED };

/* Real checkbox popup for askoptions (task #10 of the GUI-polish
 * backlog), replacing the previous console/ReadConsoleLine-based
 * "type the numbers to check" prompt -- confirmed live to silently
 * fail (keep the default, no visible interaction at all) when launched
 * from Workbench (no interactive console attached). labels/count are
 * the ALREADY-EVALUATED, non-empty choice strings (PrimAskoptions does
 * the Eval()'ing and V42.6 empty-label-hides-but-keeps-its-bit
 * filtering before calling this -- this window has no ctx/SExpr
 * dependency at all, matching askdir_window.c's own separation).
 * defaultMask/outMask are the real bitmask (bit N = choice N, matching
 * the ORIGINAL choice index, not the visible position). */
enum AskOptionsResult ShowAskOptionsWindow(STRPTR prompt, STRPTR helpText,
	STRPTR *labels, UWORD *bitIndex, UWORD count, ULONG defaultMask, ULONG *outMask);

#endif /* ASKOPTIONS_WINDOW_H */
