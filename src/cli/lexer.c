/* Tokenizer for the Installer-language subset this interpreter handles:
 * parens, "string" literals (\" and \n escapes), $var references, #var
 * references (the "which variable" argument to set/etc), decimal
 * numbers, bareword symbols, and ';' line comments. No in-string $var
 * interpolation (a real Installer feature) -- deferred, see prim_fs.c's
 * top comment for the running list of Phase 2 simplifications.
 */
#include <exec/types.h>

#include "lexer.h"

static BOOL IsSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
static BOOL IsDigit(char c) { return c >= '0' && c <= '9'; }
static BOOL IsIdentChar(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}
static BOOL IsSymbolChar(char c)
{
	return !IsSpace(c) && c != '(' && c != ')' && c != '"' && c != ';' && c != 0;
}

VOID LexInit(struct Lexer *lx, STRPTR src)
{
	lx->src = src;
}

static VOID SkipTrivia(struct Lexer *lx)
{
	for (;;) {
		while (IsSpace(*lx->src))
			lx->src++;
		if (*lx->src == ';') {
			while (*lx->src && *lx->src != '\n')
				lx->src++;
			continue;
		}
		break;
	}
}

BOOL LexNext(struct Lexer *lx, struct Token *out)
{
	SkipTrivia(lx);

	if (!*lx->src) {
		out->type = TOK_EOF;
		return TRUE;
	}

	if (*lx->src == '(') {
		lx->src++;
		out->type = TOK_LPAREN;
		return TRUE;
	}
	if (*lx->src == ')') {
		lx->src++;
		out->type = TOK_RPAREN;
		return TRUE;
	}

	if (*lx->src == '"') {
		ULONG i = 0;
		lx->src++;
		while (*lx->src && *lx->src != '"') {
			char c = *lx->src++;
			if (c == '\\' && *lx->src) {
				char e = *lx->src++;
				if (e == 'n') c = '\n';
				else if (e == 't') c = '\t';
				else c = e; /* \" \\ and anything else: literal */
			}
			if (i < TOK_TEXT_MAX - 1)
				out->text[i++] = c;
		}
		if (*lx->src != '"') {
			out->type = TOK_ERROR;
			return FALSE;
		}
		lx->src++;
		out->text[i] = '\0';
		out->type = TOK_STRING;
		return TRUE;
	}

	if (*lx->src == '$' || *lx->src == '#') {
		UBYTE type = (*lx->src == '$') ? TOK_VAR : TOK_VARREF;
		ULONG i = 0;
		lx->src++;
		/* Must use the same permissive character set as a bareword
		 * symbol (IsSymbolChar), not the restrictive IsIdentChar (which
		 * excludes '-') -- real scripts routinely name variables with
		 * hyphens (#which-disk, #docs-install-help, RTGMaster's own
		 * exec-version works fine as a bareword since THAT path already
		 * used IsSymbolChar). With IsIdentChar, "#docs-install" split
		 * into a VARREF("docs") token immediately followed by a
		 * separate bareword SYMBOL("-install") token -- meaning EVERY
		 * "#docs-whatever" variable silently collapsed onto the exact
		 * same underlying variable "docs", and (set #docs-install (cat
		 * ...)) actually assigned "docs" the literal text "-install"
		 * (the stray leftover symbol, evaluated as an unset bareword)
		 * instead of ever running the intended `cat` expression at all.
		 * Found via a real DiskSalv4 dialog showing "-where" as its
		 * prompt text -- the LAST of several #docs-* set statements
		 * (#docs-where) had overwritten the shared "docs" variable's
		 * value that every earlier #docs-* reference also read from. */
		while (IsSymbolChar(*lx->src)) {
			if (i < TOK_TEXT_MAX - 1)
				out->text[i++] = *lx->src;
			lx->src++;
		}
		out->text[i] = '\0';
		out->type = type;
		return TRUE;
	}

	if (IsDigit(*lx->src) || (*lx->src == '-' && IsDigit(lx->src[1]))) {
		BOOL neg = FALSE;
		LONG n = 0;
		if (*lx->src == '-') { neg = TRUE; lx->src++; }
		while (IsDigit(*lx->src)) {
			n = n * 10 + (*lx->src - '0');
			lx->src++;
		}
		out->number = neg ? -n : n;
		out->type = TOK_NUMBER;
		return TRUE;
	}

	{
		ULONG i = 0;
		while (IsSymbolChar(*lx->src)) {
			if (i < TOK_TEXT_MAX - 1)
				out->text[i++] = *lx->src;
			lx->src++;
		}
		if (i == 0) {
			/* Stray character LexNext doesn't otherwise recognize. */
			lx->src++;
			out->type = TOK_ERROR;
			return FALSE;
		}
		out->text[i] = '\0';
		out->type = TOK_SYMBOL;
		return TRUE;
	}
}
