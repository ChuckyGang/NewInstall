/* See hunkscan.h for the approach and its deliberate limitations. */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "hunkscan.h"

#define GETVERSION_BUF_SIZE 65536

#define HUNK_HEADER  0x3F3
#define HUNK_CODE    0x3E9
#define HUNK_DATA    0x3EA
#define HUNK_BSS     0x3EB
#define HUNK_RELOC32 0x3EC
#define HUNK_RELOC16 0x3ED
#define HUNK_RELOC8  0x3EE
#define HUNK_EXT     0x3EF
#define HUNK_SYMBOL  0x3F0
#define HUNK_DEBUG   0x3F1
#define HUNK_END     0x3F2

/* All hunk-file fields are big-endian longwords -- matches this
 * project's own m68k build target natively, no byte-swapping needed.
 * *pos is left > size (a simple overflow sentinel) on a short read, so
 * callers just need to check `pos > size` after any of these. */
static ULONG ReadLong(UBYTE *buf, LONG size, LONG *pos)
{
	ULONG v;
	if (*pos < 0 || *pos + 4 > size) {
		*pos = size + 1;
		return 0;
	}
	v = ((ULONG)buf[*pos] << 24) | ((ULONG)buf[*pos + 1] << 16) |
	    ((ULONG)buf[*pos + 2] << 8) | buf[*pos + 3];
	*pos += 4;
	return v;
}

/* hunk/hunkSize: the CODE or DATA hunk's own raw bytes (already sliced
 * out of the file buffer). hoff: candidate offset of a 0x4AFC matchword
 * within it (already known to be word-aligned and to leave room for the
 * full 26-byte Resident structure). Validates via the self-reference
 * check described in hunkscan.h, then reads rt_Version directly and
 * attempts to also read a version.revision pair out of rt_IdString
 * (best-effort; a missing/unreachable id string just leaves revision
 * at 0, still better than no version info at all). */
static BOOL TryRomTagAt(UBYTE *hunk, LONG hunkSize, LONG hoff, LONG *verOut)
{
	ULONG matchTag, idStringOff;
	UBYTE version;
	LONG rev = 0;

	matchTag = ((ULONG)hunk[hoff + 2] << 24) | ((ULONG)hunk[hoff + 3] << 16) |
	           ((ULONG)hunk[hoff + 4] << 8) | hunk[hoff + 5];
	if (matchTag != (ULONG)hoff)
		return FALSE;

	version = hunk[hoff + 11];

	idStringOff = ((ULONG)hunk[hoff + 18] << 24) | ((ULONG)hunk[hoff + 19] << 16) |
	              ((ULONG)hunk[hoff + 20] << 8) | hunk[hoff + 21];

	if (idStringOff > 0 && (LONG)idStringOff < hunkSize) {
		char idbuf[128];
		LONG i, n = 0;
		for (i = (LONG)idStringOff; i < hunkSize && n < (LONG)sizeof(idbuf) - 1; i++, n++) {
			if (hunk[i] < 0x20)
				break; /* stop at first control char -- end of the printable string */
			idbuf[n] = (char)hunk[i];
		}
		idbuf[n] = '\0';

		/* Find the first digit run (the version), an optional '.',
		 * then a second digit run (the revision) -- matches the
		 * "name version.revision (date)" shape a RomTag's IdString
		 * conventionally carries, same as a $VER: cookie's tail. */
		for (i = 0; idbuf[i]; i++) {
			if (idbuf[i] >= '0' && idbuf[i] <= '9') {
				while (idbuf[i] >= '0' && idbuf[i] <= '9')
					i++;
				if (idbuf[i] == '.') {
					i++;
					while (idbuf[i] >= '0' && idbuf[i] <= '9') {
						rev = rev * 10 + (idbuf[i] - '0');
						i++;
					}
				}
				break;
			}
		}
	}

	*verOut = ((LONG)version << 16) | (rev & 0xFFFF);
	return TRUE;
}

LONG HunkScanVersion(UBYTE *buf, LONG size, BOOL *found)
{
	LONG pos = 0;
	ULONG id = ReadLong(buf, size, &pos);

	if (id != HUNK_HEADER)
		return 0;

	/* Resident library name table: (namelen-in-longwords, name bytes)
	 * pairs, terminated by a 0 longword. Almost always empty (just the
	 * terminator) for ordinary compiled output. */
	for (;;) {
		ULONG nlen = ReadLong(buf, size, &pos);
		if (pos > size)
			return 0;
		if (nlen == 0)
			break;
		pos += (LONG)nlen * 4;
	}

	{
		ULONG firstHunk, lastHunk, numHunks, h;
		ReadLong(buf, size, &pos); /* table size -- not needed, hunks are walked directly below */
		firstHunk = ReadLong(buf, size, &pos);
		lastHunk = ReadLong(buf, size, &pos);
		if (pos > size || lastHunk < firstHunk)
			return 0;
		numHunks = lastHunk - firstHunk + 1;
		if (numHunks > 256) /* implausible -- bail rather than loop absurdly */
			return 0;
		for (h = 0; h < numHunks; h++)
			ReadLong(buf, size, &pos); /* per-hunk size table -- sizes come from each hunk's own header instead */
		if (pos > size)
			return 0;
	}

	while (pos < size) {
		ULONG rawType = ReadLong(buf, size, &pos) & 0x3FFFFFFF; /* mask off memory-type advisory bits */

		if (pos > size)
			break;

		if (rawType == HUNK_CODE || rawType == HUNK_DATA) {
			ULONG lwSize = ReadLong(buf, size, &pos);
			LONG hunkStart = pos;
			LONG hunkBytes = (LONG)lwSize * 4;
			LONG hoff;

			if (pos > size || hunkStart + hunkBytes > size)
				break;

			for (hoff = 0; hoff + 26 <= hunkBytes; hoff += 2) {
				if (buf[hunkStart + hoff] == 0x4A && buf[hunkStart + hoff + 1] == 0xFC) {
					LONG verval;
					if (TryRomTagAt(&buf[hunkStart], hunkBytes, hoff, &verval)) {
						*found = TRUE;
						return verval;
					}
				}
			}

			pos = hunkStart + hunkBytes;
		} else if (rawType == HUNK_BSS) {
			ReadLong(buf, size, &pos); /* size in longwords, no data follows */
		} else if (rawType == HUNK_RELOC32 || rawType == HUNK_RELOC16 || rawType == HUNK_RELOC8) {
			for (;;) {
				ULONG count = ReadLong(buf, size, &pos);
				if (pos > size || count == 0)
					break;
				ReadLong(buf, size, &pos); /* target hunk index */
				{
					ULONG k;
					for (k = 0; k < count; k++)
						ReadLong(buf, size, &pos);
				}
				if (pos > size)
					break;
			}
		} else if (rawType == HUNK_SYMBOL) {
			for (;;) {
				ULONG nlen = ReadLong(buf, size, &pos);
				if (pos > size || nlen == 0)
					break;
				pos += (LONG)nlen * 4;
				ReadLong(buf, size, &pos); /* value */
				if (pos > size)
					break;
			}
		} else if (rawType == HUNK_DEBUG) {
			ULONG dsize = ReadLong(buf, size, &pos);
			pos += (LONG)dsize * 4;
		} else if (rawType == HUNK_END) {
			/* nothing to skip */
		} else {
			/* HUNK_EXT (relinkable object files) or anything else
			 * unrecognized -- stop rather than risk misinterpreting
			 * the rest of the file as something it isn't. */
			break;
		}

		if (pos > size)
			break;
	}

	return 0;
}

/* "$VER: name 1.2": exactly one space, a name, and then the first word that
 * starts with a digit has to be <digits>.<digits> (measured). */
static LONG FindVersionText(UBYTE *buf, LONG n)
{
	UBYTE *p = buf, *end = buf + n;
	for (; p + 6 <= end; p++) {
		UBYTE *q;
		LONG ver = 0, rev = 0;
		if (p[0] != '$' || p[1] != 'V' || p[2] != 'E' || p[3] != 'R' || p[4] != ':' || p[5] != ' ')
			continue;
		q = p + 6;
		do {
			while (q < end && *q > ' ') q++;        /* the name, or a word */
			if (q >= end || *q != ' ') break;
			while (q < end && *q == ' ') q++;
		} while (q < end && *q > ' ' && (*q < '0' || *q > '9'));
		if (q >= end || *q < '0' || *q > '9') continue;
		while (q < end && *q >= '0' && *q <= '9') ver = ver * 10 + (*q++ - '0');
		if (q + 1 >= end || *q != '.' || q[1] < '0' || q[1] > '9') continue;
		for (q++; q < end && *q >= '0' && *q <= '9'; ) rev = rev * 10 + (*q++ - '0');
		return (ver << 16) | (rev & 0xFFFF);
	}
	return 0;
}

/* A file too big for the memory: goes on after the first n bytes. */
static LONG SearchRest(STRPTR path, UBYTE *buf, ULONG size, LONG n)
{
	BPTR fh = Open(path, MODE_OLDFILE);
	LONG v = 0;
	const LONG keep = 256;          /* the text may cross the border */
	if (!fh) return 0;
	if (n > keep) {
		Seek(fh, n - keep, OFFSET_BEGINNING);
		while (!v && (n = Read(fh, buf, size - 1)) > keep) {
			v = FindVersionText(buf, n);
			Seek(fh, -keep, OFFSET_CURRENT);
		}
	}
	Close(fh);
	return v;
}

LONG GetFileVersionFromDisk(STRPTR path)
{
	BOOL found;
	return FindFileVersion(path, &found);
}

LONG FindFileVersion(STRPTR path, BOOL *found)
{
	BPTR fh;
	UBYTE *buf;
	LONG n, hunkVer, packed;
	ULONG size;

	*found = FALSE;
	fh = Open(path, MODE_OLDFILE);
	if (!fh)
		return 0;

	/* all of the file: the version may be anywhere in it */
	Seek(fh, 0, OFFSET_END);
	n = Seek(fh, 0, OFFSET_BEGINNING);
	size = n > 0 ? (ULONG)n + 1 : GETVERSION_BUF_SIZE;
	buf = AllocMem(size, MEMF_ANY);
	if (!buf) buf = AllocMem(size = GETVERSION_BUF_SIZE, MEMF_ANY);
	if (!buf) {
		Close(fh);
		return 0;
	}
	n = Read(fh, buf, size - 1);
	Close(fh);
	if (n <= 0) {
		FreeMem(buf, size);
		return 0;
	}
	buf[n] = '\0';

	hunkVer = HunkScanVersion(buf, n, found);

	packed = FindVersionText(buf, n);
	if (!packed && (ULONG)n == size - 1) packed = SearchRest(path, buf, size, n);
	/* the RomTag's text can be in another hunk, and then the revision is not
	 * known: the $VER text of the same version has it */
	if (hunkVer && (packed >> 16) != (hunkVer >> 16)) packed = hunkVer;
	if (packed) *found = TRUE;

	FreeMem(buf, size);
	return packed;
}
