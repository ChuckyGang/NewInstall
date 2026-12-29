#ifndef ENV_H
#define ENV_H

#include <exec/types.h>

/* Script-local variable environment: a small growable array of
 * {name,value} pairs (a few dozen vars per script at most -- linear
 * lookup is fine, no need for a hash table). Every value is a plain
 * string, matching this interpreter's "everything is a string" value
 * model (see eval.h). */

/* 256, not the previous 64: "generous enough that no real script
 * should hit it" was wrong -- a real, heavily-localized MUI install
 * script uses 60+ distinct variable names from its English locale
 * block alone (30+ #-prefixed message strings) plus setup globals and
 * procedure params, silently exceeding 64. EnvSet() drops anything past
 * the cap with no error at all, so a script's `(set cd_name "Demos")`
 * call past that point does nothing -- later reads of `cd_name` then
 * fall back to Eval()'s bareword-symbol behavior (an unset symbol
 * self-evaluates to its own literal text), so `(P_PREPARE cd_name)`
 * silently became `(P_PREPARE "cd_name")` instead. Confirmed live via a
 * diagnostic log showing exactly `exists("cd_name")=0` (the LITERAL
 * variable name, not "Demos") for all six "other drawers" -- explaining
 * why Demos/Icons/Presets/Rexx/Goodies/Patterns were all silently
 * skipped (Demos never asked, no Demos drawer created) while
 * MUI/Libs/Locale/Images/Docs (passed as literal strings directly, not
 * through this indirection) worked fine.
 *
 * struct NIEnv is now arena-allocated (see runscript.c), not a C-stack
 * local -- deliberately, since a 256-entry table here is 256 x (64+2048)
 * = ~528KB, which would otherwise multiply this project's own recent
 * stack-overflow bug (see parser.c) right back in.
 *
 * NI_ENV_VALUE_MAX bumped 256 -> 2048 (matching PrimCat's own earlier
 * fix, see prim_query.c): found live via a real ToolManager install --
 * its `#text_welcome` var is a `(cat ...)` of 6 pieces, ~293 bytes, and
 * EnvSet's StrCpyBounded silently truncated it to 256 with no error,
 * cutting the popup off mid-word ("You have cho[osen...]"). Same
 * silent-truncation shape as the NI_ENV_MAX fix above, just the
 * per-VALUE cap instead of the variable-COUNT cap -- any script's own
 * multi-paragraph message/help text stored in a variable (not passed
 * straight through `cat` into a primitive argument) was at risk. */
#define NI_ENV_MAX 256
#define NI_ENV_NAME_MAX 64
#define NI_ENV_VALUE_MAX 2048

struct NIEnvEntry {
	char name[NI_ENV_NAME_MAX];
	char value[NI_ENV_VALUE_MAX];
	BOOL unset;     /* was given the value of an unset variable */
};

struct NIEnv {
	struct NIEnvEntry entries[NI_ENV_MAX];
	ULONG count;
};

VOID EnvInit(struct NIEnv *env);

/* Creates the variable if it doesn't exist yet, otherwise overwrites it.
 * Silently does nothing if NI_ENV_MAX is already full (generous enough
 * that no real script should hit it). */
VOID EnvSet(struct NIEnv *env, STRPTR name, STRPTR value);

/* The value of a variable that was never set: reads as "", but is told
 * apart by its address, because it compares as the number 0 and not as an
 * empty string. */
extern char NI_Unset[];

/* Returns NI_Unset (never NULL) for an unset variable, so callers can use
 * the result directly without a NULL check. */
STRPTR EnvGet(struct NIEnv *env, STRPTR name);

/* Distinguishes "never set" from "set to an empty string". */
BOOL EnvHas(struct NIEnv *env, STRPTR name);

#endif /* ENV_H */
