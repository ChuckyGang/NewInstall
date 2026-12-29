/* S:User-Startup marker-block diffing -- see docs/MANIFEST-FORMAT.md
 * and startup_diff.h.
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "startup_diff.h"
#include "manifest_io.h"

#define SD_LINE_MAX 256
#define SD_MARKER_LINE_MAX 80

static BOOL StrEq(STRPTR a, STRPTR b)
{
	while (*a && *a == *b) { a++; b++; }
	return *a == *b;
}

static BOOL StartsWith(STRPTR s, STRPTR prefix)
{
	while (*prefix) {
		if (*s++ != *prefix++)
			return FALSE;
	}
	return TRUE;
}

static VOID BuildBeginLine(char *out, ULONG outSize, STRPTR marker)
{
	ULONG i = 0;
	STRPTR p;
	for (p = (STRPTR)";BEGIN "; *p && i < outSize - 1;) out[i++] = *p++;
	for (p = marker; *p && i < outSize - 1;) out[i++] = *p++;
	out[i] = '\0';
}

static VOID BuildEndLine(char *out, ULONG outSize, STRPTR marker)
{
	ULONG i = 0;
	STRPTR p;
	for (p = (STRPTR)";END "; *p && i < outSize - 1;) out[i++] = *p++;
	for (p = marker; *p && i < outSize - 1;) out[i++] = *p++;
	out[i] = '\0';
}

static VOID BuildSidecarPath(char *out, ULONG outSize, STRPTR pkgName)
{
	ULONG i = 0;
	STRPTR p;
	for (p = (STRPTR)NI_STARTUP_DIR; *p && i < outSize - 1;) out[i++] = *p++;
	if (i < outSize - 1) out[i++] = '/';
	for (p = pkgName; *p && i < outSize - 1;) out[i++] = *p++;
	for (p = (STRPTR)".startupdiff"; *p && i < outSize - 1;) out[i++] = *p++;
	out[i] = '\0';
}

static BOOL PutBlock(BPTR fh, STRPTR beginLine, STRPTR lines, STRPTR endLine)
{
	return !FPuts(fh, beginLine) && !FPuts(fh, (STRPTR)"\n") && !FPuts(fh, lines) &&
	       !FPuts(fh, endLine) && !FPuts(fh, (STRPTR)"\n");
}

/* Rewrites S:User-Startup via a temp file + Delete()+Rename() (same
 * AmigaDOS Rename()-doesn't-overwrite workaround as manifest_io.c/
 * index_io.c). If newBlockLines is non-NULL, a block matching
 * beginLine/endLine gets its content replaced with it (or the block is
 * appended at EOF if not found); if newBlockLines is NULL, a matching
 * block is removed outright and NOT replaced (used by SD_RevertDiff).
 * Returns FALSE if newBlockLines was NULL and no matching block was
 * found (nothing to revert). */
static BOOL RewriteStartupSequence(STRPTR beginLine, STRPTR endLine, STRPTR newBlockLines)
{
	BPTR inFh, outFh;
	char line[SD_LINE_MAX];
	BOOL inBlock = FALSE, foundBlock = FALSE, lineStart = TRUE, ok = TRUE;

	inFh = Open((STRPTR)NI_STARTUP_TARGET, MODE_OLDFILE);
	outFh = Open((STRPTR)(NI_STARTUP_TARGET ".new"), MODE_NEWFILE);
	if (!outFh) {
		if (inFh) Close(inFh);
		return FALSE;
	}

	if (inFh) {
		/* what is not ours is copied as it is, also lines that are longer
		 * than the buffer */
		while (FGets(inFh, line, sizeof(line) - 1)) {
			BOOL starts = lineStart, begin, end;
			ULONG n = 0;
			while (line[n]) n++;
			lineStart = n && line[n - 1] == '\n';
			if (lineStart) line[n - 1] = '\0';
			begin = starts && lineStart && StrEq(line, beginLine);
			end = starts && StrEq(line, endLine);
			if (lineStart) line[n - 1] = '\n';

			if (!inBlock && begin) {
				inBlock = TRUE;
				foundBlock = TRUE;
				if (newBlockLines) ok = PutBlock(outFh, beginLine, newBlockLines, endLine) && ok;
				continue;
			}
			if (inBlock) {
				if (end) inBlock = FALSE;
				continue; /* skip all old lines within the block, markers included */
			}
			if (FPuts(outFh, line)) ok = FALSE;
		}
		Close(inFh);
	}

	if (newBlockLines && !foundBlock) {
		if (!lineStart && FPuts(outFh, (STRPTR)"\n")) ok = FALSE;
		ok = PutBlock(outFh, beginLine, newBlockLines, endLine) && ok;
	}

	if (!Close(outFh)) ok = FALSE;

	/* a full disk must not cost the user their startup file */
	if (!ok) {
		DeleteFile((STRPTR)(NI_STARTUP_TARGET ".new"));
		return FALSE;
	}

	if (!newBlockLines && !foundBlock) {
		DeleteFile((STRPTR)(NI_STARTUP_TARGET ".new"));
		return FALSE;
	}

	DeleteFile((STRPTR)NI_STARTUP_TARGET);
	return Rename((STRPTR)(NI_STARTUP_TARGET ".new"), (STRPTR)NI_STARTUP_TARGET) != 0;
}

BOOL SD_ApplyBlock(STRPTR marker, STRPTR commandText)
{
	char beginLine[SD_MARKER_LINE_MAX], endLine[SD_MARKER_LINE_MAX];

	BuildBeginLine(beginLine, sizeof(beginLine), marker);
	BuildEndLine(endLine, sizeof(endLine), marker);

	return RewriteStartupSequence(beginLine, endLine, commandText);
}

LONG SD_RecordDiff(STRPTR pkgName, STRPTR marker, STRPTR commandText)
{
	char sidecarPath[NI_MAX_PATH];
	char line[SD_LINE_MAX];
	char num[12];
	BPTR fh;
	ULONG nextId = 1;

	if (!MI_EnsureRoot())
		return 0;

	BuildSidecarPath(sidecarPath, sizeof(sidecarPath), pkgName);

	fh = Open((STRPTR)sidecarPath, MODE_OLDFILE);
	if (fh) {
		while (MI_ReadLine(fh, line, sizeof(line))) {
			if (StartsWith(line, (STRPTR)"DIFFID="))
				nextId++;
		}
		Close(fh);
	}

	fh = Open((STRPTR)sidecarPath, MODE_READWRITE);
	if (!fh)
		return 0;
	Seek(fh, 0, OFFSET_END);

	MI_FormatDec(nextId, num);
	FPuts(fh, (STRPTR)"DIFFID="); FPuts(fh, num); FPuts(fh, (STRPTR)"\n");
	FPuts(fh, (STRPTR)"MARKER="); FPuts(fh, marker); FPuts(fh, (STRPTR)"\n");
	FPuts(fh, (STRPTR)"FILE="); FPuts(fh, (STRPTR)NI_STARTUP_TARGET); FPuts(fh, (STRPTR)"\n");
	FPuts(fh, (STRPTR)"BLOCK\n");
	FPuts(fh, commandText);
	FPuts(fh, (STRPTR)"ENDBLOCK\n");
	Flush(fh);
	Close(fh);

	return (LONG)nextId;
}

/* Delete the <pkg>.startupdiff sidecar once every block in it has been
 * reverted (each revert blanks its own MARKER= line first).  Without this
 * the sidecars piled up in S:NewInstall/startup forever after uninstall. */
/* Remove one DIFFID=<n>..ENDBLOCK record from the sidecar so a later
 * SD_ForgetIfEmpty knows when the file is spent. */
static VOID SD_DropRecord(STRPTR pkgName, ULONG diffId)
{
	char sidecarPath[NI_MAX_PATH], newPath[NI_MAX_PATH], line[SD_LINE_MAX];
	BPTR inFh, outFh;
	BOOL skipping = FALSE;
	ULONG i;

	BuildSidecarPath(sidecarPath, sizeof(sidecarPath), pkgName);
	for (i = 0; sidecarPath[i] && i < sizeof(newPath) - 5; i++) newPath[i] = sidecarPath[i];
	newPath[i] = '\0';
	for (i = 0; i < 4; i++) { ULONG n = 0; while (newPath[n]) n++; newPath[n] = ".new"[i]; newPath[n+1] = '\0'; }

	inFh = Open((STRPTR)sidecarPath, MODE_OLDFILE);
	if (!inFh) return;
	outFh = Open((STRPTR)newPath, MODE_NEWFILE);
	if (!outFh) { Close(inFh); return; }
	while (MI_ReadLine(inFh, line, sizeof(line))) {
		char tok[16];
		if (MI_GetToken(line, (STRPTR)"DIFFID", tok, sizeof(tok))) {
			ULONG val = 0; STRPTR q = tok;
			while (*q >= '0' && *q <= '9') val = val * 10 + (ULONG)(*q++ - '0');
			skipping = (val == diffId);
		}
		if (!skipping) { FPuts(outFh, line); FPuts(outFh, (STRPTR)"\n"); }
		if (skipping && StartsWith(line, (STRPTR)"ENDBLOCK")) skipping = FALSE;
	}
	Close(inFh); Close(outFh);
	DeleteFile((STRPTR)sidecarPath);
	Rename((STRPTR)newPath, (STRPTR)sidecarPath);
}

static VOID SD_ForgetIfEmpty(STRPTR pkgName)
{
	char sidecarPath[NI_MAX_PATH], line[SD_LINE_MAX];
	BPTR fh;
	BOOL anyLeft = FALSE;
	BuildSidecarPath(sidecarPath, sizeof(sidecarPath), pkgName);
	fh = Open((STRPTR)sidecarPath, MODE_OLDFILE);
	if (!fh)
		return;
	while (MI_ReadLine(fh, line, sizeof(line))) {
		if (StartsWith(line, (STRPTR)"DIFFID=")) { anyLeft = TRUE; break; }
	}
	Close(fh);
	if (!anyLeft)
		DeleteFile((STRPTR)sidecarPath);
}

BOOL SD_RevertDiff(STRPTR pkgName, ULONG diffId)
{
	char sidecarPath[NI_MAX_PATH];
	char line[SD_LINE_MAX];
	char marker[SD_MARKER_LINE_MAX];
	char beginLine[SD_MARKER_LINE_MAX], endLine[SD_MARKER_LINE_MAX];
	BPTR fh;
	BOOL matching = FALSE;

	BuildSidecarPath(sidecarPath, sizeof(sidecarPath), pkgName);

	fh = Open((STRPTR)sidecarPath, MODE_OLDFILE);
	if (!fh)
		return FALSE;

	marker[0] = '\0';
	{
		BOOL found = FALSE;
		while (MI_ReadLine(fh, line, sizeof(line))) {
			char tok[16];
			if (MI_GetToken(line, (STRPTR)"DIFFID", tok, sizeof(tok))) {
				ULONG val = 0;
				STRPTR q = tok;
				while (*q >= '0' && *q <= '9')
					val = val * 10 + (ULONG)(*q++ - '0');
				matching = (val == diffId);
			} else if (matching && StartsWith(line, (STRPTR)"MARKER=")) {
				/* value may be empty ("MARKER="); an unnamed block still
				 * has to be revertible - do not treat empty as "no record" */
				ULONG n;        /* it may have spaces in it: "MUI ASL" */
				for (n = 0; line[n + 7] && n < sizeof(marker) - 1; n++) marker[n] = line[n + 7];
				marker[n] = '\0';
				found = TRUE;
				break;
			}
		}
		Close(fh);
		if (!found)
			return FALSE;
	}

	BuildBeginLine(beginLine, sizeof(beginLine), marker);
	BuildEndLine(endLine, sizeof(endLine), marker);
	RewriteStartupSequence(beginLine, endLine, NULL);  /* gone already: fine */
	SD_DropRecord(pkgName, diffId);
	SD_ForgetIfEmpty(pkgName);
	return TRUE;
}
