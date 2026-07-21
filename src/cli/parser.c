/* Recursive-descent parser over lexer.h's token stream, producing the
 * ast.h tree. All nodes and copied text come from the caller-supplied
 * arena -- nothing here is individually freed.
 */
#include <exec/types.h>

#include "parser.h"

/* Child collection strategy -- third iteration, both predecessors
 * failed against real scripts, so the history matters:
 *
 * 1. `struct SExpr *temp[N]` as a C-STACK local: ParseList/ParseExpr
 *    are mutually recursive per nesting level, so a real MUI script's
 *    ~18-deep if-nesting overflowed the 64KB worker stack (confirmed
 *    live via a 68000 Address Error landing inside ParseProgram).
 * 2. The same fixed 2048-byte temp moved into the ARENA: fixed the
 *    stack overflow but silently changed its lifetime from
 *    per-recursion-level (freed on return) to per-list-call (arena
 *    never frees) -- parsing AHI's 79KB/3400-list script then consumed
 *    7.7MB of arena and OOM'd the whole install ("script has a syntax
 *    error" + "Cannot allocate environment", both really allocation
 *    failures). Measured on the host harness, not guessed.
 * 3. Now: children accumulate as an arena LINKED LIST (one small node
 *    per child), copied into an exact-size array once the list closes.
 *    ~12 bytes of arena per child, a few bytes of stack per recursion
 *    level -- safe on both axes, and no arbitrary child-count cap at
 *    all (the old caps only existed to size the fixed temp; their
 *    silent-truncation danger is documented in git history). */

struct ChildNode {
	struct ChildNode *next;
	struct SExpr *expr;
};

static char *CopyText(struct Arena *arena, STRPTR src)
{
	ULONG len = 0, i;
	char *dst;
	STRPTR p;
	for (p = src; *p; p++) len++;
	dst = ArenaAlloc(arena, len + 1);
	if (!dst)
		return (char *)"";
	for (i = 0; i <= len; i++)
		dst[i] = src[i];
	return dst;
}

VOID ParserInit(struct Parser *p, STRPTR src, struct Arena *arena)
{
	LexInit(&p->lexer, src);
	p->arena = arena;
	p->error = FALSE;
}

static VOID Advance(struct Parser *p)
{
	if (!LexNext(&p->lexer, &p->current))
		p->error = TRUE;
}

static struct SExpr *ParseExpr(struct Parser *p);

static struct SExpr *ParseList(struct Parser *p)
{
	struct ChildNode *head = NULL, *tail = NULL, *cn;
	struct SExpr *node;
	ULONG n = 0;
	UWORD i;

	Advance(p); /* consume '(' */

	while (p->current.type != TOK_RPAREN && p->current.type != TOK_EOF && !p->error) {
		struct SExpr *child = ParseExpr(p);
		if (!child)
			break;
		cn = ArenaAlloc(p->arena, sizeof(struct ChildNode));
		if (!cn) {
			p->error = TRUE;
			return NULL;
		}
		cn->next = NULL;
		cn->expr = child;
		if (tail)
			tail->next = cn;
		else
			head = cn;
		tail = cn;
		n++;
	}

	if (p->current.type != TOK_RPAREN || n > 0xFFFF) {
		p->error = TRUE;
		return NULL;
	}
	Advance(p); /* consume ')' */

	node = ArenaAlloc(p->arena, sizeof(struct SExpr));
	if (!node)
		return NULL;
	node->type = SX_LIST;
	node->nchild = (UWORD)n;
	node->u.children = ArenaAlloc(p->arena, sizeof(struct SExpr *) * (n ? n : 1));
	if (!node->u.children) {
		p->error = TRUE;
		return NULL;
	}
	for (i = 0, cn = head; cn; cn = cn->next, i++)
		node->u.children[i] = cn->expr;
	return node;
}

static struct SExpr *ParseExpr(struct Parser *p)
{
	struct SExpr *node;

	switch (p->current.type) {
	case TOK_LPAREN:
		return ParseList(p);

	case TOK_STRING:
		node = ArenaAlloc(p->arena, sizeof(struct SExpr));
		if (!node) return NULL;
		node->type = SX_STRING;
		node->u.text = CopyText(p->arena, p->current.text);
		Advance(p);
		return node;

	case TOK_NUMBER:
		node = ArenaAlloc(p->arena, sizeof(struct SExpr));
		if (!node) return NULL;
		node->type = SX_NUMBER;
		node->u.number = p->current.number;
		Advance(p);
		return node;

	case TOK_SYMBOL:
		node = ArenaAlloc(p->arena, sizeof(struct SExpr));
		if (!node) return NULL;
		node->type = SX_SYMBOL;
		node->u.text = CopyText(p->arena, p->current.text);
		Advance(p);
		return node;

	case TOK_VAR:
		node = ArenaAlloc(p->arena, sizeof(struct SExpr));
		if (!node) return NULL;
		node->type = SX_VAR;
		node->u.text = CopyText(p->arena, p->current.text);
		Advance(p);
		return node;

	case TOK_VARREF:
		node = ArenaAlloc(p->arena, sizeof(struct SExpr));
		if (!node) return NULL;
		node->type = SX_VARREF;
		node->u.text = CopyText(p->arena, p->current.text);
		Advance(p);
		return node;

	default:
		p->error = TRUE;
		return NULL;
	}
}

struct SExpr **ParseProgram(struct Parser *p, UWORD *countOut)
{
	/* Same linked-list collection as ParseList -- see this file's top
	 * comment. */
	struct ChildNode *head = NULL, *tail = NULL, *cn;
	struct SExpr **result;
	ULONG n = 0;
	UWORD i;

	Advance(p); /* prime the first token */

	while (p->current.type != TOK_EOF && !p->error) {
		struct SExpr *stmt = ParseExpr(p);
		if (!stmt)
			break;
		cn = ArenaAlloc(p->arena, sizeof(struct ChildNode));
		if (!cn) {
			p->error = TRUE;
			break;
		}
		cn->next = NULL;
		cn->expr = stmt;
		if (tail)
			tail->next = cn;
		else
			head = cn;
		tail = cn;
		n++;
	}

	if (n > 0xFFFF) {
		p->error = TRUE;
		n = 0xFFFF;
	}
	*countOut = (UWORD)n;
	result = ArenaAlloc(p->arena, sizeof(struct SExpr *) * (n ? n : 1));
	if (!result) {
		*countOut = 0;
		return NULL;
	}
	for (i = 0, cn = head; cn && i < (UWORD)n; cn = cn->next, i++)
		result[i] = cn->expr;
	return result;
}
