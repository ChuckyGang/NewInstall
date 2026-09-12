/* answerfile.c - see answerfile.h. */
#include <exec/types.h>
#include <dos/dos.h>
#include <proto/dos.h>

#include "answerfile.h"

static BOOL  s_requested = FALSE;
static char  s_reqPath[256];   /* explicit CREATEANSWER path, or empty */
static BPTR  s_fh = 0;
static char  s_path[256];
static ULONG s_seq = 0;

VOID AF_RequestCreate(STRPTR outPath)
{
	ULONG i = 0;
	s_requested = TRUE;
	s_reqPath[0] = '\0';
	if (outPath)
		for (i = 0; outPath[i] && i < sizeof(s_reqPath) - 1; i++) s_reqPath[i] = outPath[i];
	s_reqPath[i] = '\0';
}

BOOL AF_IsRequested(VOID) { return s_requested; }
STRPTR AF_Path(VOID) { return s_fh ? (STRPTR)s_path : (STRPTR)0; }

/* leaf of a path (after last '/' or ':') */
static STRPTR LeafOf(STRPTR path)
{
	STRPTR leaf = path, p;
	for (p = path; *p; p++)
		if (*p == '/' || *p == ':') leaf = p + 1;
	return leaf;
}

VOID AF_Begin(STRPTR scriptPath, STRPTR pkgName)
{
	ULONG k = 0;
	STRPTR p;

	s_fh = 0; s_seq = 0;
	if (!s_requested)
		return;

	if (s_reqPath[0]) {
		for (p = s_reqPath; *p && k < sizeof(s_path) - 1; p++) s_path[k++] = *p;
		s_path[k] = '\0';
		s_fh = Open((STRPTR)s_path, MODE_NEWFILE);
	} else {
		/* default: <scriptdir>/<scriptleaf>.answers */
		STRPTR leaf = LeafOf(scriptPath);
		for (p = scriptPath; p < leaf && k < sizeof(s_path) - 1; p++) s_path[k++] = *p;
		for (p = leaf; *p && k < sizeof(s_path) - 9; p++) s_path[k++] = *p;
		for (p = (STRPTR)".answers"; *p && k < sizeof(s_path) - 1; p++) s_path[k++] = *p;
		s_path[k] = '\0';
		s_fh = Open((STRPTR)s_path, MODE_NEWFILE);
		if (!s_fh) {
			/* read-only media (CD/share): fall back to RAM: */
			k = 0;
			for (p = (STRPTR)"RAM:"; *p; p++) s_path[k++] = *p;
			for (p = pkgName; *p && k < sizeof(s_path) - 9; p++) s_path[k++] = *p;
			for (p = (STRPTR)".answers"; *p; p++) s_path[k++] = *p;
			s_path[k] = '\0';
			s_fh = Open((STRPTR)s_path, MODE_NEWFILE);
		}
	}
	if (s_fh) {
		FPuts(s_fh, (STRPTR)"; NewInstall answer file\n; script: ");
		FPuts(s_fh, scriptPath);
		FPuts(s_fh, (STRPTR)"\n; answers are consumed in order on replay; prompts are comments\n\n");
		Flush(s_fh);
	}
}

/* first line of prompt, for the trailing comment (bounded) */
static VOID PutPromptComment(STRPTR prompt)
{
	char c[80];
	ULONG i = 0;
	STRPTR p = prompt;
	if (!prompt || !prompt[0]) return;
	for (; *p && *p != '\n' && i < sizeof(c) - 1; p++) c[i++] = *p;
	c[i] = '\0';
	FPuts(s_fh, (STRPTR)"   ; ");
	FPuts(s_fh, (STRPTR)c);
}

VOID AF_Record(STRPTR type, STRPTR prompt, STRPTR value)
{
	char num[12];
	ULONG n = 0, v;
	if (!s_fh)
		return;
	s_seq++;
	v = s_seq;
	{ char tmp[12]; ULONG t = 0; do { tmp[t++] = (char)('0' + v % 10); v /= 10; } while (v);
	  while (t) num[n++] = tmp[--t]; num[n] = '\0'; }
	FPuts(s_fh, (STRPTR)"ANSWER ");
	FPuts(s_fh, (STRPTR)num);
	FPuts(s_fh, (STRPTR)" ");
	FPuts(s_fh, type);
	FPuts(s_fh, (STRPTR)" \"");
	FPuts(s_fh, value ? value : (STRPTR)"");
	FPuts(s_fh, (STRPTR)"\"");
	PutPromptComment(prompt);
	FPuts(s_fh, (STRPTR)"\n");
	Flush(s_fh);
}

VOID AF_End(VOID)
{
	if (s_fh) { Close(s_fh); s_fh = 0; }
}
