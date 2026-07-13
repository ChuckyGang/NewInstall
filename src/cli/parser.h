#ifndef PARSER_H
#define PARSER_H

#include <exec/types.h>

#include "ast.h"
#include "arena.h"
#include "lexer.h"

struct Parser {
	struct Lexer lexer;
	struct Token current;
	struct Arena *arena;
	BOOL error;
};

VOID ParserInit(struct Parser *p, STRPTR src, struct Arena *arena);

/* Parses the whole buffer as a sequence of top-level expressions
 * (statements -- almost always SX_LIST calls like (makedir ...)) until
 * EOF. *countOut is set to the number parsed. Returns an arena-allocated
 * array (possibly with fewer entries than were in the source if a parse
 * error truncated it -- p->error is set in that case; a truncated
 * .partial-equivalent situation doesn't apply to scripts the way it does
 * to manifests, so this just means "stop here" rather than tolerating
 * partial statements). */
struct SExpr **ParseProgram(struct Parser *p, UWORD *countOut);

#endif /* PARSER_H */
