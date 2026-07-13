#include <exec/types.h>

#include "env.h"

static BOOL StrEq(STRPTR a, STRPTR b)
{
	while (*a && *a == *b) { a++; b++; }
	return *a == *b;
}

static VOID StrCpyBounded(char *dst, STRPTR src, ULONG dstSize)
{
	ULONG i = 0;
	while (src[i] && i < dstSize - 1) {
		dst[i] = src[i];
		i++;
	}
	dst[i] = '\0';
}

VOID EnvInit(struct NIEnv *env)
{
	env->count = 0;
}

VOID EnvSet(struct NIEnv *env, STRPTR name, STRPTR value)
{
	ULONG i;
	for (i = 0; i < env->count; i++) {
		if (StrEq(env->entries[i].name, name)) {
			StrCpyBounded(env->entries[i].value, value, NI_ENV_VALUE_MAX);
			return;
		}
	}
	if (env->count >= NI_ENV_MAX)
		return;
	StrCpyBounded(env->entries[env->count].name, name, NI_ENV_NAME_MAX);
	StrCpyBounded(env->entries[env->count].value, value, NI_ENV_VALUE_MAX);
	env->count++;
}

STRPTR EnvGet(struct NIEnv *env, STRPTR name)
{
	ULONG i;
	for (i = 0; i < env->count; i++) {
		if (StrEq(env->entries[i].name, name))
			return env->entries[i].value;
	}
	return (STRPTR)"";
}

BOOL EnvHas(struct NIEnv *env, STRPTR name)
{
	ULONG i;
	for (i = 0; i < env->count; i++) {
		if (StrEq(env->entries[i].name, name))
			return TRUE;
	}
	return FALSE;
}
