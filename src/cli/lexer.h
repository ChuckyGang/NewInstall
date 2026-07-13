#ifndef LEXER_H
#define LEXER_H

#include <exec/types.h>

typedef enum {
	TOK_LPAREN,
	TOK_RPAREN,
	TOK_STRING,
	TOK_NUMBER,
	TOK_SYMBOL,
	TOK_VAR,     /* $name */
	TOK_VARREF,  /* #name */
	TOK_EOF,
	TOK_ERROR
} TokenType;

#define TOK_TEXT_MAX 256

struct Token {
	UBYTE type; /* TokenType */
	char  text[TOK_TEXT_MAX]; /* string content / symbol / var name */
	LONG  number;
};

struct Lexer {
	STRPTR src; /* current position, NUL-terminated buffer */
};

VOID LexInit(struct Lexer *lx, STRPTR src);

/* Fills *out and advances past it. Returns FALSE only on a genuine
 * tokenizing error (e.g. an unterminated string literal) -- out->type
 * is set to TOK_ERROR in that case. Reaching the end of input is not an
 * error: LexNext keeps returning TRUE with out->type == TOK_EOF. */
BOOL LexNext(struct Lexer *lx, struct Token *out);

#endif /* LEXER_H */
