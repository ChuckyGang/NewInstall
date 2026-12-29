#include <exec/types.h>

#include "arena.h"
#include "env.h"

char NI_Unset[1] = { 0 };

/* Variable names are compared case-insensitively: real Installer scripts
 * mix cases freely - DeliTracker II keys its whole language block on
 * `(= @LANGUAGE "english")` while the interpreter pre-sets `@language`,
 * and with a case-sensitive lookup every one of its translated strings
 * stayed unset (its abort message came out as the bare symbol name). */
static BOOL StrEq(STRPTR a, STRPTR b)
{
	while (*a && *b) {
		char x = *a, y = *b;
		if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
		if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
		if (x != y)
			return FALSE;
		a++; b++;
	}
	return *a == *b;
}

static struct NIEnvEntry **Bucket(struct NIEnv *env, STRPTR name)
{
	ULONG hash = 0;
	for (; *name; name++)
		hash = hash * 31 + (ULONG)((*name >= 'A' && *name <= 'Z') ? *name + 32 : *name);
	return env->table + hash % NI_ENV_BUCKETS;
}

static struct NIEnvEntry *Find(struct NIEnv *env, STRPTR name)
{
	struct NIEnvEntry *e;
	for (e = *Bucket(env, name); e && !StrEq((STRPTR)e->name, name); e = e->next) ;
	return e;
}

static ULONG Copy(char *dst, STRPTR src)
{
	ULONG n = 0;
	while ((dst[n] = src[n]) != '\0') n++;
	return n;
}

VOID EnvInit(struct NIEnv *env, struct Arena *arena)
{
	ULONG i;
	for (i = 0; i < NI_ENV_BUCKETS; i++) env->table[i] = NULL;
	env->arena = arena;
}

VOID EnvSet(struct NIEnv *env, STRPTR name, STRPTR value)
{
	struct NIEnvEntry *e = Find(env, name), **bucket;
	ULONG len = 0;

	if (!e) {
		if (value == (STRPTR)NI_Unset) return;
		while (name[len]) len++;
		e = ArenaAlloc(env->arena, sizeof(struct NIEnvEntry) + len);
		if (!e) return;
		Copy(e->name, name);
		e->room = 0;
		bucket = Bucket(env, name);
		e->next = *bucket;
		*bucket = e;
	}
	for (len = 0; value[len]; len++) ;
	if (len >= e->room) {
		/* The old text stays in the arena, as somebody may still be
		 * reading it; twice the size keeps that waste small. */
		ULONG room = e->room ? 2 * (len + 1) : len + 1;
		STRPTR text = ArenaAlloc(env->arena, room);
		if (!text) {
			if (!e->room) { e->value = (STRPTR)NI_Unset; e->unset = TRUE; }
			return;
		}
		e->value = text;
		e->room = room;
	}
	Copy(e->value, value);
	e->unset = value == (STRPTR)NI_Unset;
}

STRPTR EnvGet(struct NIEnv *env, STRPTR name)
{
	struct NIEnvEntry *e = Find(env, name);
	return e && !e->unset ? e->value : (STRPTR)NI_Unset;
}

BOOL EnvHas(struct NIEnv *env, STRPTR name)
{
	struct NIEnvEntry *e = Find(env, name);
	return e && !e->unset;
}
