/* Tokenizer for the Installer-language subset this interpreter handles:
 * parens, "string"/'string' literals (full documented escape set, see
 * Installer.guide's "Escape Characters" node), $hex and %binary integer
 * literals (guide's "Basic Elements" node), #var references (the "which
 * variable" argument to set/etc), decimal numbers, bareword symbols,
 * and ';' line comments.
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
static BOOL IsHexDigit(char c)
{
	return IsDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
static LONG HexVal(char c)
{
	if (IsDigit(c)) return c - '0';
	return ((c >= 'a') ? (c - 'a') : (c - 'A')) + 10;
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

	/* String literals: double- OR single-quoted (both documented in the
	 * guide's "Basic Elements" node: `"Hello"', `'Hello''). Escape set
	 * per the guide's "Escape Characters" node: \n \r \t \h (horizontal
	 * tab, V42.6) \v \b \f \" \' \\ plus \ooo octal and \xXX hex
	 * (V42.6). Anything else after a backslash stays the literal
	 * character with the backslash dropped (matching real Installer's
	 * observed leniency and this lexer's previous behavior). */
	if (*lx->src == '"' || *lx->src == '\'') {
		char quote = *lx->src;
		ULONG i = 0;
		lx->src++;
		while (*lx->src && *lx->src != quote) {
			char c = *lx->src++;
			if (c == '\\' && *lx->src) {
				char e = *lx->src++;
				if (e == 'n') c = '\n';
				else if (e == 'r') c = '\r';
				else if (e == 't' || e == 'h') c = '\t';
				else if (e == 'v') c = '\v';
				else if (e == 'b') c = '\b';
				else if (e == 'f') c = '\f';
				else if (e == 'x' && IsHexDigit(*lx->src)) {
					LONG v = 0, nd = 0;
					while (nd < 2 && IsHexDigit(*lx->src)) {
						v = v * 16 + HexVal(*lx->src);
						lx->src++;
						nd++;
					}
					c = (char)v;
				}
				else if (e >= '0' && e <= '7') {
					LONG v = e - '0', nd = 1;
					while (nd < 3 && *lx->src >= '0' && *lx->src <= '7') {
						v = v * 8 + (*lx->src - '0');
						lx->src++;
						nd++;
					}
					c = (char)v;
				}
				else c = e; /* \" \' \\ and anything else: literal */
			}
			if (i < TOK_TEXT_MAX - 1)
				out->text[i++] = c;
		}
		if (*lx->src != quote) {
			out->type = TOK_ERROR;
			return FALSE;
		}
		lx->src++;
		out->text[i] = '\0';
		out->type = TOK_STRING;
		return TRUE;
	}

	/* `$a000'/`$FB' hex and `%0010010'/`%11' binary integer literals,
	 * per the guide's "Basic Elements" node. Real Installer has no
	 * `$var' read syntax at all -- `$' is ONLY the hex prefix -- so a
	 * `$' followed by a pure run of hex digits is always a number. The
	 * old TOK_VAR fallback below is kept for a `$' followed by
	 * anything non-hex (this interpreter's own historical extension;
	 * no real corpus script uses it, confirmed via survey). `%'
	 * followed by a pure run of 0/1 is a binary literal; any other
	 * `%...' falls through to the bareword-symbol branch unchanged. */
	if (*lx->src == '$' && IsHexDigit(lx->src[1])) {
		STRPTR p = lx->src + 1;
		while (IsHexDigit(*p))
			p++;
		if (!IsSymbolChar(*p)) {
			LONG n = 0;
			lx->src++;
			while (IsHexDigit(*lx->src)) {
				n = n * 16 + HexVal(*lx->src);
				lx->src++;
			}
			out->number = n;
			out->type = TOK_NUMBER;
			return TRUE;
		}
	}
	if (*lx->src == '%' && (lx->src[1] == '0' || lx->src[1] == '1')) {
		STRPTR p = lx->src + 1;
		while (*p == '0' || *p == '1')
			p++;
		if (!IsSymbolChar(*p)) {
			LONG n = 0;
			lx->src++;
			while (*lx->src == '0' || *lx->src == '1') {
				n = n * 2 + (*lx->src - '0');
				lx->src++;
			}
			out->number = n;
			out->type = TOK_NUMBER;
			return TRUE;
		}
	}

	if (*lx->src == '$' || *lx->src == '#') {
		UBYTE type = (*lx->src == '$') ? TOK_VAR : TOK_VARREF;
		ULONG i = 0;
		if (*lx->src == '#')            /* part of the name: #x and x are two variables */
			out->text[i++] = '#';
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
