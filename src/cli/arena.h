#ifndef ARENA_H
#define ARENA_H

#include <exec/types.h>

/* Bump-pointer allocator: the AST (and small runtime scratch strings,
 * e.g. number-to-string conversions during Eval()) all come from here,
 * freed in one shot at script-run exit via ArenaFree() -- avoids per-
 * node FreeMem bookkeeping entirely, appropriate for a 512KB-1MB 68000
 * target and a script that's gone in well under a second either way.
 * Grows by linking additional fixed-size chunks as needed. */

struct ArenaChunk {
	struct ArenaChunk *next;
	UBYTE *cur;
	UBYTE *end;
};

struct Arena {
	struct ArenaChunk *head;
};

VOID ArenaInit(struct Arena *a);
APTR ArenaAlloc(struct Arena *a, ULONG size);
VOID ArenaFree(struct Arena *a);

#endif /* ARENA_H */
