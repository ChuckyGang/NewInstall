#ifndef ENV_H
#define ENV_H

#include <exec/types.h>

/* The variables of a script.  Every value is a text (see eval.h) of any
 * length, and there may be any number of them: a localized MUI script has
 * more than a hundred. */
struct Arena;

struct NIEnvEntry {
	struct NIEnvEntry *next;
	STRPTR value;
	ULONG  room;    /* for the value */
	BOOL   unset;   /* was given the value of an unset variable */
	char   name[1];
};

#define NI_ENV_BUCKETS 64

struct NIEnv {
	struct NIEnvEntry *table[NI_ENV_BUCKETS];
	struct Arena *arena;
};

VOID EnvInit(struct NIEnv *env, struct Arena *arena);

/* Creates the variable if it doesn't exist yet, otherwise overwrites it. */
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
