#include <exec/types.h>
#include <exec/memory.h>
#include <proto/exec.h>

#include "arena.h"

#define ARENA_CHUNK_DATA_SIZE 4096

VOID ArenaInit(struct Arena *a)
{
	a->head = NULL;
}

static struct ArenaChunk *NewChunk(ULONG dataSize)
{
	struct ArenaChunk *c = AllocMem(sizeof(struct ArenaChunk) + dataSize, MEMF_ANY);
	if (!c)
		return NULL;
	c->next = NULL;
	c->cur = (UBYTE *)(c + 1);
	c->end = c->cur + dataSize;
	return c;
}

APTR ArenaAlloc(struct Arena *a, ULONG size)
{
	/* 2-byte align every allocation -- SExpr pointers/APTRs stored
	 * inside arena-allocated arrays need this on 68000. */
	size = (size + 1) & ~1UL;

	if (a->head && (ULONG)(a->head->end - a->head->cur) >= size) {
		APTR p = a->head->cur;
		a->head->cur += size;
		return p;
	}

	{
		/* Oversized single allocation gets its own dedicated chunk
		 * (still linked for cleanup) rather than failing; otherwise a
		 * normal fixed-size chunk, becoming the new head so future
		 * small allocations keep bump-allocating from it. */
		ULONG chunkSize = size > ARENA_CHUNK_DATA_SIZE ? size : ARENA_CHUNK_DATA_SIZE;
		struct ArenaChunk *c = NewChunk(chunkSize);
		if (!c)
			return NULL;
		c->next = a->head;
		a->head = c;
		{
			APTR p = c->cur;
			c->cur += size;
			return p;
		}
	}
}

VOID ArenaFree(struct Arena *a)
{
	struct ArenaChunk *c = a->head;
	while (c) {
		struct ArenaChunk *next = c->next;
		ULONG dataSize = (ULONG)(c->end - (UBYTE *)(c + 1));
		FreeMem(c, sizeof(struct ArenaChunk) + dataSize);
		c = next;
	}
	a->head = NULL;
}
