#ifndef AST_H
#define AST_H

#include <exec/types.h>

/* The Installer language is `(primitive arg1 arg2 ...)` s-expressions,
 * not general dotted-pair Lisp, so array-of-children nodes are simpler
 * and denser on 68000 than two-pointer cons cells.
 *
 * All values in this from-scratch interpreter are strings (see eval.h) --
 * SX_NUMBER exists at the AST level (literal digits parsed as such) but
 * Eval() converts it to its decimal string form immediately, same as
 * every other node type. This mirrors how the real Installer language
 * treats TRUE/FALSE and numbers as values indistinguishable from
 * strings, and keeps the evaluator free of a tagged-value union.
 */
typedef enum {
	SX_LIST,    /* (a b c ...) -- u.children[0..nchild-1] */
	SX_SYMBOL,  /* bareword: primitive name, keyword name, or a bare
	             * constant like TRUE/FALSE/ALL -- u.text */
	SX_STRING,  /* "..." literal -- u.text */
	SX_NUMBER,  /* digits -- u.number */
	SX_VAR,     /* $name -- value substitution, u.text = name */
	SX_VARREF   /* #name -- "the variable named X" (set's target
	             * argument), u.text = name */
} SExprType;

struct SExpr {
	UBYTE type;   /* SExprType */
	UWORD nchild; /* SX_LIST only */
	union {
		struct SExpr **children; /* SX_LIST */
		char *text;               /* SX_SYMBOL / SX_STRING / SX_VAR / SX_VARREF */
		LONG number;               /* SX_NUMBER */
	} u;
};

#endif /* AST_H */
