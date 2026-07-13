#ifndef RADIOCHOICE_WINDOW_H
#define RADIOCHOICE_WINDOW_H

#include <exec/types.h>

/* Same tri-state convention as the other GadTools windows this
 * session (AskDirResult/UserLevelResult/AskOptionsResult). */
enum RadioChoiceResult { RADIOCHOICE_OK, RADIOCHOICE_ABORTED, RADIOCHOICE_SETUP_FAILED };

/* Shared radio-choice window for both askbool (2 choices: pos/neg) and
 * askchoice (N choices) -- task #11 of the GUI-polish backlog,
 * replacing the current button-per-choice EasyRequestArgs popup with
 * something closer to real Installer's own persistent
 * radio-buttons-plus-Proceed-row window. labels/count are the
 * ALREADY-EVALUATED, visible-only choice strings (callers do their own
 * Eval()'ing and V42.6 empty-label-hides-but-keeps-its-index filtering
 * before calling this, matching askoptions_window.c's own separation).
 * defaultIndex is the 0-based index into labels[] to pre-select
 * (clamped to [0, count-1] internally); *outIndex receives the user's
 * choice on RADIOCHOICE_OK. */
enum RadioChoiceResult ShowRadioChoiceWindow(STRPTR prompt, STRPTR helpText,
	STRPTR *labels, UWORD count, LONG defaultIndex, LONG *outIndex);

#endif /* RADIOCHOICE_WINDOW_H */
