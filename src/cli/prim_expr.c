/* comparison (=, <>, <, >, <=, >=), arithmetic (+, -, multiply, divide),
 * AND/OR/XOR/NOT, BITAND/BITOR/BITXOR/BITNOT, shiftleft/shiftright, IN --
 * see eval.c's PrimTable.
 *
 * Confirmed against the real, public Installer.guide (Installer43_3,
 * ESCOM AG 1995-96) "Functions" nodes (f_comparison/f_basicmath/
 * f_logical/f_bit/f_bitshift/f_bittest), not guessed -- and found via a
 * survey of ~155 real-world Install scripts to be used constantly
 * (mostly as if/while/until conditions), so their absence before this
 * meant most real scripts' control flow silently misbehaved: an
 * unregistered primitive call prints "Unknown primitive" and evaluates
 * to "" (FALSE), so e.g. `(if (< $execversion 37) (abort ...))` always
 * took the wrong branch.
 *
 * All results are formatted back through this interpreter's "everything
 * is a string" value model (see eval.h) -- comparisons/logical ops
 * return "1"/"0" and look at the number in their arguments,
 * arithmetic/bitwise ops return a decimal string via FormatNumber.
 */
#include <exec/types.h>

#include "eval.h"

static LONG ParseNum(STRPTR s)
{
	BOOL neg = FALSE;
	LONG v = 0;
	if (*s == '-') { neg = TRUE; s++; }
	while (*s >= '0' && *s <= '9')
		v = v * 10 + (*s++ - '0');
	return neg ? -v : v;
}

static BOOL LooksNumeric(STRPTR s)
{
	if (*s == '-')
		s++;
	if (!*s || (*s == '0' && s[1]))         /* "05" is a text, not 5 */
		return FALSE;
	while (*s) {
		if (*s < '0' || *s > '9')
			return FALSE;
		s++;
	}
	return TRUE;
}

/* <0/0/>0 like strcmp, but numeric-aware: if both operands look like
 * plain (optionally-signed) integers, compares numerically so "9" < "10"
 * correctly instead of lexicographically -- otherwise falls back to
 * exact byte comparison (correct for `=`/`<>` on non-numeric strings;
 * `<`/`>`/`<=`/`>=` on non-numeric operands aren't a case real scripts
 * are expected to hit, but this degrades reasonably rather than
 * crashing). */
static LONG CompareValues(STRPTR a, STRPTR b)
{
	if (a == (STRPTR)NI_Unset) a = (STRPTR)"0";
	if (b == (STRPTR)NI_Unset) b = (STRPTR)"0";
	if (LooksNumeric(a) && LooksNumeric(b)) {
		LONG na = ParseNum(a), nb = ParseNum(b);
		return na < nb ? -1 : na > nb;
	}
	while (*a && *a == *b) { a++; b++; }
	return (LONG)(UBYTE)*a - (LONG)(UBYTE)*b;
}

static STRPTR EvalArg(struct EvalCtx *ctx, struct SExpr *call, UWORD idx)
{
	return (idx < call->nchild) ? Eval(ctx, call->u.children[idx]) : (STRPTR)"";
}

STRPTR PrimEq(struct EvalCtx *ctx, struct SExpr *call)
{ return (STRPTR)(CompareValues(EvalArg(ctx, call, 1), EvalArg(ctx, call, 2)) == 0 ? "1" : "0"); }

STRPTR PrimNe(struct EvalCtx *ctx, struct SExpr *call)
{ return (STRPTR)(CompareValues(EvalArg(ctx, call, 1), EvalArg(ctx, call, 2)) != 0 ? "1" : "0"); }

STRPTR PrimLt(struct EvalCtx *ctx, struct SExpr *call)
{ return (STRPTR)(CompareValues(EvalArg(ctx, call, 1), EvalArg(ctx, call, 2)) < 0 ? "1" : "0"); }

STRPTR PrimGt(struct EvalCtx *ctx, struct SExpr *call)
{ return (STRPTR)(CompareValues(EvalArg(ctx, call, 1), EvalArg(ctx, call, 2)) > 0 ? "1" : "0"); }

STRPTR PrimLe(struct EvalCtx *ctx, struct SExpr *call)
{ return (STRPTR)(CompareValues(EvalArg(ctx, call, 1), EvalArg(ctx, call, 2)) <= 0 ? "1" : "0"); }

STRPTR PrimGe(struct EvalCtx *ctx, struct SExpr *call)
{ return (STRPTR)(CompareValues(EvalArg(ctx, call, 1), EvalArg(ctx, call, 2)) >= 0 ? "1" : "0"); }

/* (+ <expression> ...) -- sum of all arguments (variadic per the guide). */
STRPTR PrimAdd(struct EvalCtx *ctx, struct SExpr *call)
{
	LONG sum = 0;
	UWORD i;
	for (i = 1; i < call->nchild; i++)
		sum += ParseNum(Eval(ctx, call->u.children[i]));
	return FormatNumber(ctx->arena, sum);
}

/* (- <expr1> <expr2>) -- first minus second, exactly 2 args per the guide. */
STRPTR PrimSub(struct EvalCtx *ctx, struct SExpr *call)
{
	return FormatNumber(ctx->arena, ParseNum(EvalArg(ctx, call, 1)) - ParseNum(EvalArg(ctx, call, 2)));
}

/* (* <expression> ...) -- product of all arguments (variadic per the guide). */
STRPTR PrimMul(struct EvalCtx *ctx, struct SExpr *call)
{
	LONG prod = (call->nchild > 1) ? 1 : 0;
	UWORD i;
	for (i = 1; i < call->nchild; i++)
		prod *= ParseNum(Eval(ctx, call->u.children[i]));
	return FormatNumber(ctx->arena, prod);
}

/* (/ <expr1> <expr2>) -- first divided by second, exactly 2 args per the
 * guide. Divide-by-zero returns 0 rather than trapping -- the real
 * hardware would also fault on a raw DIVS, but a script bug shouldn't be
 * able to crash the whole install over one bad expression. */
STRPTR PrimDiv(struct EvalCtx *ctx, struct SExpr *call)
{
	LONG a = ParseNum(EvalArg(ctx, call, 1));
	LONG b = ParseNum(EvalArg(ctx, call, 2));
	if (!b)
		RaiseError(ctx, NI_ERR_PARAM, 0, (STRPTR)"The script divides by zero", NULL);
	return FormatNumber(ctx->arena, b ? a / b : 0);
}

/* AND/OR/XOR and BITAND/BITOR/BITXOR are all VARIADIC in real
 * Installer, even though the guide's own syntax lines show only two
 * operands -- caught live via AHI's `(bitor #default #system #prefs
 * #audio #userdoc)` (5 args): the old exactly-2-args implementation
 * silently dropped everything past the second, so the askoptions
 * default mask pre-checked ONLY "System files" instead of all four
 * parts (visible directly in the checkbox window). Fold left across
 * every argument instead; the 2-arg case is unchanged. */
/* The logical functions look at the number: a text counts as 0 here, while
 * `if' takes any text for true. */
static BOOL IsNonZero(STRPTR s) { return ParseNum(s) != 0; }

STRPTR PrimAnd(struct EvalCtx *ctx, struct SExpr *call)
{
	UWORD i;
	if (call->nchild < 2)
		return (STRPTR)"0";
	for (i = 1; i < call->nchild; i++)
		if (!IsNonZero(Eval(ctx, call->u.children[i])))
			return (STRPTR)"0";
	return (STRPTR)"1";
}

STRPTR PrimOr(struct EvalCtx *ctx, struct SExpr *call)
{
	UWORD i;
	for (i = 1; i < call->nchild; i++)
		if (IsNonZero(Eval(ctx, call->u.children[i])))
			return (STRPTR)"1";
	return (STRPTR)"0";
}

STRPTR PrimXor(struct EvalCtx *ctx, struct SExpr *call)
{
	UWORD i;
	BOOL acc = FALSE;
	for (i = 1; i < call->nchild; i++)
		acc = (acc != IsNonZero(Eval(ctx, call->u.children[i])));
	return (STRPTR)(acc ? "1" : "0");
}

/* (NOT <expression>) -- single arg per the guide. */
STRPTR PrimNot(struct EvalCtx *ctx, struct SExpr *call)
{ return (STRPTR)(!IsNonZero(EvalArg(ctx, call, 1)) ? "1" : "0"); }

STRPTR PrimBitand(struct EvalCtx *ctx, struct SExpr *call)
{
	LONG acc;
	UWORD i;
	if (call->nchild < 2)
		return (STRPTR)"0";
	acc = ParseNum(Eval(ctx, call->u.children[1]));
	for (i = 2; i < call->nchild; i++)
		acc &= ParseNum(Eval(ctx, call->u.children[i]));
	return FormatNumber(ctx->arena, acc);
}

STRPTR PrimBitor(struct EvalCtx *ctx, struct SExpr *call)
{
	LONG acc = 0;
	UWORD i;
	for (i = 1; i < call->nchild; i++)
		acc |= ParseNum(Eval(ctx, call->u.children[i]));
	return FormatNumber(ctx->arena, acc);
}

STRPTR PrimBitxor(struct EvalCtx *ctx, struct SExpr *call)
{
	LONG acc = 0;
	UWORD i;
	for (i = 1; i < call->nchild; i++)
		acc ^= ParseNum(Eval(ctx, call->u.children[i]));
	return FormatNumber(ctx->arena, acc);
}

/* (BITNOT <expression>) -- single arg per the guide. */
STRPTR PrimBitnot(struct EvalCtx *ctx, struct SExpr *call)
{ return FormatNumber(ctx->arena, ~ParseNum(EvalArg(ctx, call, 1))); }

STRPTR PrimShiftleft(struct EvalCtx *ctx, struct SExpr *call)
{
	ULONG v = (ULONG)ParseNum(EvalArg(ctx, call, 1));
	LONG amount = ParseNum(EvalArg(ctx, call, 2));
	return FormatNumber(ctx->arena, (LONG)(v << amount));
}

STRPTR PrimShiftright(struct EvalCtx *ctx, struct SExpr *call)
{
	ULONG v = (ULONG)ParseNum(EvalArg(ctx, call, 1));
	LONG amount = ParseNum(EvalArg(ctx, call, 2));
	return FormatNumber(ctx->arena, (LONG)(v >> amount));
}

/* (IN <expression> <bit number-1> ...) -- 0 if none of the given bit
 * numbers (0=LSB) is set in <expression>'s value, else a mask of the
 * bits that were set (per the guide -- not just a boolean). */
STRPTR PrimIn(struct EvalCtx *ctx, struct SExpr *call)
{
	ULONG val, mask = 0;
	UWORD i;

	if (call->nchild < 2)
		return (STRPTR)"0";
	val = (ULONG)ParseNum(Eval(ctx, call->u.children[1]));

	for (i = 2; i < call->nchild; i++) {
		LONG bitnum = ParseNum(Eval(ctx, call->u.children[i]));
		if (bitnum >= 0 && bitnum < 32 && (val & (1UL << bitnum)))
			mask |= (1UL << bitnum);
	}
	return FormatNumber(ctx->arena, (LONG)mask);
}
