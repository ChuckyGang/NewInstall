/* ui.h -- the installation window.
 *
 * One window that stays open for the whole installation and shows every
 * question, message and progress display, laid out like the original
 * Installer's: same size, same button places, same wording on the buttons.
 *
 * UI_Open() may fail (no intuition, no public screen, screen too small, a
 * test environment without a GUI).  UI_IsOpen() is then FALSE and callers use
 * their own fallback (EasyRequest or console). */
#ifndef UI_H
#define UI_H

#include <exec/types.h>
#include "env.h"

/* What a page was left with.  UI_FAILED: it could not be shown. */
#define UI_FAILED (-1)
#define UI_ABORT  0
#define UI_OK     1
#define UI_SKIP   2

/* title = the script's path, as given. */
BOOL UI_Open(STRPTR title);
VOID UI_SetApp(STRPTR name);
VOID UI_Close(VOID);
BOOL UI_IsOpen(VOID);
/* For @abort-button; may be NULL. */
VOID UI_SetEnv(struct NIEnv *env);
VOID UI_SetPercent(LONG pct);

/* Startup screens.  welcome may be NULL (standard text).  Levels 0..2, those
 * below minLevel are not offered. */
LONG UI_AskLevel(STRPTR welcome, LONG minLevel, LONG *level);
enum { UI_LOG_PRINTER, UI_LOG_FILE, UI_LOG_NONE };
LONG UI_AskOptions(BOOL allowPretend, BOOL allowPrinter,
	LONG *pretend, LONG *logTo);

/* help may be NULL: the Help button is then left out (UI_Message) or shows a
 * standard sentence (all others). */
LONG UI_Message(STRPTR text, STRPTR help);
LONG UI_Confirm(STRPTR text, STRPTR help, STRPTR proceedLabel);
LONG UI_AskBool(STRPTR prompt, STRPTR help, STRPTR yes, STRPTR no, BOOL *result);
/* multi: *value is a bit mask (bit = position in labels); else an index.
 * An empty label is a hidden choice; *value must not name one. */
LONG UI_AskChoice(STRPTR prompt, STRPTR help, STRPTR *labels, UWORD n, BOOL multi, LONG *value);
/* rangeText (may be NULL) is shown under the string gadget. */
LONG UI_AskString(STRPTR prompt, STRPTR help, STRPTR rangeText, char *buf, UWORD bufSize);
LONG UI_AskDir(STRPTR prompt, STRPTR help, char *path, UWORD pathSize);
LONG UI_AskFile(STRPTR prompt, STRPTR help, char *path, UWORD pathSize);
LONG UI_AskDisk(STRPTR prompt, STRPTR help, BOOL wrongDisk);
/* selected: one byte per name, changed by the user's (un)checking. */
LONG UI_ConfirmCopy(STRPTR prompt, STRPTR help, STRPTR *names, UBYTE *selected, UWORD n,
	char *dest, UWORD destSize);

/* The list of installed software: names[] are "name<TAB>date", *picked is the
 * selected one, before and after.  Returns UI_INFO, UI_REMOVE or UI_ABORT. */
#define UI_INFO   3
#define UI_REMOVE 4
LONG UI_PickPackage(STRPTR prompt, STRPTR *names, UWORD n, LONG *picked);
/* A longer text, page by page. */
VOID UI_ShowText(STRPTR heading, STRPTR text);
/* A text without buttons, while something is going on. */
VOID UI_Wait(STRPTR text);
/* Was this drawer made with "Make New Drawer..."? */
BOOL UI_MadeDrawer(STRPTR fullName);

/* Text with one centred Proceed button. */
VOID UI_Final(STRPTR text);
VOID UI_Working(STRPTR text);

/* Requesters inside the window. */
BOOL UI_YesNo(STRPTR heading, STRPTR text);
VOID UI_Notice(STRPTR heading, STRPTR text);

/* Copy progress.  UI_CopyTick() and UI_Poll() return FALSE once the user has
 * asked for, and confirmed, an abort. */
VOID UI_CopyBegin(ULONG totalBytes);
VOID UI_CopyFile(STRPTR name, STRPTR drawer, ULONG size);
BOOL UI_CopyTick(ULONG bytes);
VOID UI_CopyEnd(VOID);
BOOL UI_Poll(VOID);

#endif
