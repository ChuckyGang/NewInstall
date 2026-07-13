/* Recursive-descent parser over lexer.h's token stream, producing the
 * ast.h tree. All nodes and copied text come from the caller-supplied
 * arena -- nothing here is individually freed.
 */
#include <exec/types.h>

#include "parser.h"

/* Both raised substantially (24/128 -> 512/512) after a real script
 * (RTGMaster's Install_RTGMaster) silently broke: its whole
 * copy-files-to-destination procedure is one `(procedure name stmt1
 * stmt2 ...)` list with 100+ direct statement children (procedure
 * bodies don't need the extra-paren "block" wrapping if/then-else
 * does, so they're just one big flat child list) -- far more than the
 * original "generous enough" 24 assumed. The silent-drop-past-the-cap
 * behavior below made this look exactly like the script finishing
 * successfully early (a truncated procedure just runs fewer
 * statements, no error), which is genuinely dangerous for an install
 * tool -- now also sets p->error so runscript.c's existing "script has
 * a syntax error" warning fires instead of silently under-running.
 *
 * IMPORTANT: `temp[MAX_LIST_CHILDREN]` in ParseList used to be a plain
 * C-stack local (512 pointers = 2048 bytes) -- harmless-looking until
 * you notice ParseList and ParseExpr are MUTUALLY RECURSIVE for nested
 * parens, so every level of s-expression nesting cost another 2048
 * bytes of real C stack. A real MUI install script's version-detection
 * logic is ~18 levels of `(if cond then (if cond2 then2 (if ...)))`,
 * each one an independent ParseList call -- confirmed live via a
 * CPU Address Error crash (68000 exception vector 3) landing squarely
 * inside ParseProgram (between two temporary checkpoint prints
 * bracketing exactly that call), the classic signature of a stack
 * overflow scribbling into adjacent memory and producing a misaligned
 * access. Even this project's dedicated 64KB worker stack
 * (NI_WORKER_STACKSIZE, main.c) isn't safe against O(nesting-depth) x
 * 2KB once you add whatever the call chain above ParseProgram already
 * used. Fixed by moving `temp[]` off the C stack into the arena (see
 * ParseList/ParseProgram below) -- now each recursion level costs only
 * a few bytes of real stack (locals + return address), regardless of
 * MAX_LIST_CHILDREN's size. */
#define MAX_LIST_CHILDREN 512
#define MAX_PROGRAM_STATEMENTS 512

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
	/* Arena-allocated, not a C-stack local -- see this file's top
	 * comment on MAX_LIST_CHILDREN: ParseList/ParseExpr recurse for
	 * every level of paren nesting, so a stack-resident array here
	 * multiplies by nesting depth. This costs some arena memory per
	 * recursion level (never individually freed, same as every other
	 * arena allocation), which is a trivial tradeoff against a real
	 * stack overflow. */
	struct SExpr **temp = ArenaAlloc(p->arena, sizeof(struct SExpr *) * MAX_LIST_CHILDREN);
	struct SExpr *node;
	UWORD n = 0, i;

	if (!temp)
		return NULL;

	Advance(p); /* consume '(' */

	while (p->current.type != TOK_RPAREN && p->current.type != TOK_EOF && !p->error) {
		struct SExpr *child = ParseExpr(p);
		if (!child)
			break;
		if (n < MAX_LIST_CHILDREN) {
			temp[n++] = child;
		} else {
			/* Past the (already generous) cap -- flag loudly rather
			 * than silently truncate. A silently-truncated procedure
			 * body just runs fewer statements with no error, which
			 * looks exactly like a script finishing successfully
			 * early -- confirmed the hard way against a real script. */
			p->error = TRUE;
			break;
		}
	}

	if (p->current.type != TOK_RPAREN) {
		p->error = TRUE;
		return NULL;
	}
	Advance(p); /* consume ')' */

	node = ArenaAlloc(p->arena, sizeof(struct SExpr));
	if (!node)
		return NULL;
	node->type = SX_LIST;
	node->nchild = n;
	node->u.children = ArenaAlloc(p->arena, sizeof(struct SExpr *) * (n ? n : 1));
	for (i = 0; i < n; i++)
		node->u.children[i] = temp[i];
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
	/* Arena-allocated for the same reason as ParseList's temp -- see
	 * this file's top comment. Only one ParseProgram call ever exists
	 * (it's not recursive), so this one specifically wasn't a stack
	 * risk by itself, but keeping both scratch buffers in the same
	 * place avoids a footgun if that ever changes. */
	struct SExpr **temp = ArenaAlloc(p->arena, sizeof(struct SExpr *) * MAX_PROGRAM_STATEMENTS);
	struct SExpr **result;
	UWORD n = 0, i;

	if (!temp) {
		*countOut = 0;
		return NULL;
	}

	Advance(p); /* prime the first token */

	while (p->current.type != TOK_EOF && !p->error) {
		struct SExpr *stmt = ParseExpr(p);
		if (!stmt)
			break;
		if (n < MAX_PROGRAM_STATEMENTS) {
			temp[n++] = stmt;
		} else {
			p->error = TRUE; /* see ParseList's comment on the same tradeoff */
			break;
		}
	}

	*countOut = n;
	result = ArenaAlloc(p->arena, sizeof(struct SExpr *) * (n ? n : 1));
	for (i = 0; i < n; i++)
		result[i] = temp[i];
	return result;
}
