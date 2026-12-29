/* Manifest file read/write -- see docs/MANIFEST-FORMAT.md for the exact
 * on-disk shape this implements. No allocation happens here: writing
 * works against a caller-supplied open BPTR, reading returns an open
 * BPTR the caller drives with MI_ReadNextEntry -- session/iterator state
 * (and the AllocMem behind it) belongs to api_register.c/api_query.c.
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/datetime.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "manifest_io.h"

/* ---- small local string helpers (no strcmp/sprintf in this -nostdlib
 * environment beyond what support/gcc8_c_support.c provides) --------- */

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

static ULONG UlongToDec(ULONG val, char *out)
{
	char tmp[12];
	ULONG i = 0, n = 0;
	if (val == 0) {
		out[0] = '0';
		out[1] = '\0';
		return 1;
	}
	while (val) {
		tmp[i++] = (char)('0' + (val % 10));
		val /= 10;
	}
	while (i)
		out[n++] = tmp[--i];
	out[n] = '\0';
	return n;
}

static VOID UlongToHex8(ULONG val, char *out)
{
	static const char digits[] = "0123456789abcdef";
	LONG i;
	for (i = 7; i >= 0; i--) {
		out[i] = digits[val & 0xF];
		val >>= 4;
	}
	out[8] = '\0';
}

static ULONG DecToUlong(STRPTR s)
{
	ULONG v = 0;
	while (*s >= '0' && *s <= '9')
		v = v * 10 + (ULONG)(*s++ - '0');
	return v;
}

static ULONG HexToUlong(STRPTR s)
{
	ULONG v = 0;
	while (*s) {
		char c = *s++;
		ULONG d;
		if (c >= '0' && c <= '9') d = (ULONG)(c - '0');
		else if (c >= 'a' && c <= 'f') d = (ULONG)(c - 'a' + 10);
		else if (c >= 'A' && c <= 'F') d = (ULONG)(c - 'A' + 10);
		else break;
		v = (v << 4) | d;
	}
	return v;
}

static VOID ComputeDateTime(ULONG *year, ULONG *month, ULONG *day, ULONG *hour, ULONG *min, ULONG *sec)
{
	struct DateStamp ds;
	ULONG days, mins;
	static const UWORD monthDays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

	DateStamp(&ds);
	days = (ULONG)ds.ds_Days;
	mins = (ULONG)ds.ds_Minute;
	*sec = (ULONG)ds.ds_Tick / TICKS_PER_SECOND;
	*hour = mins / 60;
	*min = mins % 60;

	*year = 1978;
	for (;;) {
		BOOL leap = (*year % 4 == 0 && (*year % 100 != 0 || *year % 400 == 0));
		ULONG diy = leap ? 366u : 365u;
		if (days < diy)
			break;
		days -= diy;
		(*year)++;
	}
	*month = 0;
	for (;;) {
		BOOL leap = (*year % 4 == 0 && (*year % 100 != 0 || *year % 400 == 0));
		ULONG dim = monthDays[*month];
		if (*month == 1 && leap)
			dim = 29;
		if (days < dim)
			break;
		days -= dim;
		(*month)++;
	}
	*day = days + 1;
	*month = *month + 1;
}

#define PAD2(v) (w = UlongToDec((v), n), w < 2 ? (out[0] = '0', out[1] = n[0], out += 2) : (out[0] = n[0], out[1] = n[1], out += 2))

/* "YYYY-MM-DD HH:MM:SS", for the manifest header's INSTALLED= field. */
static VOID FormatTimestamp(char *out /* >= 20 bytes */)
{
	ULONG year, month, day, hour, min, sec;
	char n[8];
	ULONG w;

	ComputeDateTime(&year, &month, &day, &hour, &min, &sec);

	w = UlongToDec(year, n); out[0] = n[0]; out[1] = n[1]; out[2] = n[2]; out[3] = n[3]; out += 4;
	*out++ = '-'; PAD2(month);
	*out++ = '-'; PAD2(day);
	*out++ = ' '; PAD2(hour);
	*out++ = ':'; PAD2(min);
	*out++ = ':'; PAD2(sec);
	*out = '\0';
}

/* "YYYYMMDD-HHMMSS", filename-safe (no ':' or spaces -- ':' is
 * AmigaDOS's device separator, not legal mid-filename), for archive/
 * <pkg>-<timestamp>.manifest names. */
VOID MI_FormatFileStamp(char *out /* >= 16 bytes */)
{
	ULONG year, month, day, hour, min, sec;
	char n[8];
	ULONG w;

	ComputeDateTime(&year, &month, &day, &hour, &min, &sec);

	w = UlongToDec(year, n); out[0] = n[0]; out[1] = n[1]; out[2] = n[2]; out[3] = n[3]; out += 4;
	PAD2(month);
	PAD2(day);
	*out++ = '-'; PAD2(hour);
	PAD2(min);
	PAD2(sec);
	*out = '\0';
}

#undef PAD2

static BOOL EnsureDir(STRPTR path)
{
	BPTR lock = CreateDir(path);
	if (lock) {
		UnLock(lock);
		return TRUE;
	}
	lock = Lock(path, ACCESS_READ);
	if (lock) {
		UnLock(lock);
		return TRUE; /* already existed */
	}
	return FALSE;
}

BOOL MI_EnsureRoot(VOID)
{
	return EnsureDir((STRPTR)NI_ROOT_PATH)
		&& EnsureDir((STRPTR)NI_PACKAGES_DIR)
		&& EnsureDir((STRPTR)NI_ARCHIVE_DIR)
		&& EnsureDir((STRPTR)NI_INDEX_DIR)
		&& EnsureDir((STRPTR)NI_STARTUP_DIR);
}

/* The Amiga's own file system cuts names off after 30 characters, and then
 * the ending is lost: the record of "CygnusEd Professional 4" could not be
 * found again.  A longer name than max becomes its beginning, a '~' and a
 * checksum of all of it. */
VOID MI_ShortName(char *out, STRPTR pkgName, ULONG max)
{
	static const char digits[] = "0123456789abcdef";
	ULONG len = 0, hash = 0, i;

	for (; pkgName[len] && len < NI_MAX_NAME - 1; len++) {
		UBYTE c = (UBYTE)pkgName[len];
		hash = hash * 31 + ((c >= 'A' && c <= 'Z') ? c + 32u : c);
	}
	if (len <= max) {
		for (i = 0; i < len; i++) out[i] = pkgName[i];
		out[len] = '\0';
		return;
	}
	hash ^= hash >> 16;
	for (i = 0; i < max - 5; i++) out[i] = pkgName[i];
	out[i++] = '~';
	out[i++] = digits[(hash >> 12) & 15];
	out[i++] = digits[(hash >> 8) & 15];
	out[i++] = digits[(hash >> 4) & 15];
	out[i++] = digits[hash & 15];
	out[i] = '\0';
}

static VOID JoinPath(char *out, STRPTR dir, STRPTR name, STRPTR suffix)
{
	ULONG i = 0;
	while (*dir && i < NI_MAX_PATH - 2) out[i++] = *dir++;
	out[i++] = '/';
	while (*name && i < NI_MAX_PATH - 1) out[i++] = *name++;
	while (*suffix && i < NI_MAX_PATH - 1) out[i++] = *suffix++;
	out[i] = '\0';
}

/* TRUE if this file is there under its whole name, not one that was cut off. */
static BOOL IsThere(STRPTR path)
{
	struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, NULL);
	BPTR lock = fib ? Lock(path, ACCESS_READ) : 0;
	BOOL yes = FALSE;
	if (lock) {
		if (Examine(lock, fib)) {
			STRPTR a = FilePart(path), b = (STRPTR)fib->fib_FileName;
			while (*a && *b) { a++; b++; }
			yes = !*a && !*b;
		}
		UnLock(lock);
	}
	if (fib) FreeDosObject(DOS_FIB, fib);
	return yes;
}

VOID MI_RecordPath(char *out, STRPTR dir, STRPTR pkgName, STRPTR suffix, ULONG max)
{
	char name[NI_MAX_NAME];
	ULONG len = 0;

	MI_ShortName(name, pkgName, max);
	while (pkgName[len]) len++;
	if (len > max) {
		/* one that was made before names were shortened */
		JoinPath(out, dir, pkgName, suffix);
		if (IsThere((STRPTR)out)) return;
	}
	JoinPath(out, dir, (STRPTR)name, suffix);
}

#define PACKAGE_NAME_MAX 13     /* and ".manifest.partial" is 30 */

VOID MI_PackagePath(char *out, STRPTR pkgName, STRPTR suffix)
{
	MI_RecordPath(out, (STRPTR)NI_PACKAGES_DIR, pkgName, suffix, PACKAGE_NAME_MAX);
}

/* The package that a file in packages/ belongs to: fileName without the
 * suffixLen last characters or, if that was shortened, what the record says. */
VOID MI_PackageName(char *out, STRPTR fileName, ULONG suffixLen)
{
	char path[NI_MAX_PATH], line[NI_LINE_SIZE], shortName[NI_MAX_NAME];
	ULONG len = 0, i;
	BPTR fh;

	while (fileName[len]) len++;
	len = len > suffixLen ? len - suffixLen : 0;
	if (len >= NI_MAX_NAME) len = NI_MAX_NAME - 1;
	for (i = 0; i < len; i++) out[i] = fileName[i];
	out[len] = '\0';
	if (len != PACKAGE_NAME_MAX || out[len - 5] != '~') return;

	JoinPath(path, (STRPTR)NI_PACKAGES_DIR, fileName, (STRPTR)"");
	fh = Open((STRPTR)path, MODE_OLDFILE);
	if (!fh) return;
	if (MI_ReadLine(fh, line, sizeof(line)) && StartsWith((STRPTR)line, (STRPTR)"PACKAGE=")) {
		line[8 + NI_MAX_NAME - 1] = '\0';
		MI_ShortName(shortName, (STRPTR)line + 8, PACKAGE_NAME_MAX);
		if (StrEq((STRPTR)shortName, (STRPTR)out))
			for (i = 0; (out[i] = line[8 + i]); i++) ;
	}
	Close(fh);
}

/* Same "keep everything up to and including the last separator"
 * semantics as PrimPathonly (prim_query.c's `(pathonly ...)`) -- kept
 * as its own small copy here rather than shared across the library/CLI
 * boundary, matching this project's own established convention (see
 * e.g. ComputeChecksum in api_uninstall.c). Returns "" (never NULL) if
 * scriptPath has no '/' or ':' at all. */
static VOID PathOnly(STRPTR scriptPath, char *out, ULONG outSize)
{
	STRPTR lastSep = NULL, p;
	ULONG len, i;

	out[0] = '\0';
	if (!scriptPath)
		return;
	for (p = scriptPath; *p; p++) {
		if (*p == '/' || *p == ':')
			lastSep = p;
	}
	if (!lastSep)
		return;

	len = (ULONG)(lastSep - scriptPath) + 1; /* include the separator itself */
	if (len > outSize - 1)
		len = outSize - 1;
	for (i = 0; i < len; i++)
		out[i] = scriptPath[i];
	out[len] = '\0';
}

BPTR MI_CreatePartial(STRPTR pkgName, STRPTR pkgVersion, STRPTR scriptPath)
{
	char path[NI_MAX_PATH];
	char stamp[24];
	char installedFrom[NI_MAX_PATH];
	BPTR fh;

	if (!MI_EnsureRoot())
		return 0;

	/* one with a long name from an earlier version would be found instead */
	MI_PackagePath(path, pkgName, (STRPTR)".manifest.partial");
	DeleteFile((STRPTR)path);
	MI_PackagePath(path, pkgName, (STRPTR)".manifest.partial");
	fh = Open(path, MODE_NEWFILE);
	if (!fh)
		return 0;

	FormatTimestamp(stamp);
	PathOnly(scriptPath, installedFrom, sizeof(installedFrom));

	FPuts(fh, (STRPTR)"PACKAGE="); FPuts(fh, pkgName); FPuts(fh, (STRPTR)"\n");
	FPuts(fh, (STRPTR)"VERSION="); FPuts(fh, pkgVersion ? pkgVersion : (STRPTR)""); FPuts(fh, (STRPTR)"\n");
	FPuts(fh, (STRPTR)"INSTALLED="); FPuts(fh, stamp); FPuts(fh, (STRPTR)"\n");
	FPuts(fh, (STRPTR)"SCRIPT="); FPuts(fh, scriptPath ? scriptPath : (STRPTR)""); FPuts(fh, (STRPTR)"\n");
	FPuts(fh, (STRPTR)"INSTALLEDFROM="); FPuts(fh, (STRPTR)installedFrom); FPuts(fh, (STRPTR)"\n");
	FPuts(fh, (STRPTR)"TRACKING=COMPLETE\n");
	FPuts(fh, (STRPTR)"NOTES=\n");
	FPuts(fh, (STRPTR)"\n");
	Flush(fh);

	return fh;
}

BOOL MI_AppendEntry(BPTR fh, STRPTR fields)
{
	LONG r;
	r = FPuts(fh, (STRPTR)"ENTRY ");
	if (r == 0) r = FPuts(fh, fields);
	if (r == 0) r = FPuts(fh, (STRPTR)"\n");
	Flush(fh);
	return r == 0; /* FPuts returns 0 on success, non-zero on error */
}

BOOL MI_AppendNote(BPTR fh, STRPTR text)
{
	LONG r;
	r = FPuts(fh, (STRPTR)"NOTE=");
	if (r == 0) r = FPuts(fh, text);
	if (r == 0) r = FPuts(fh, (STRPTR)"\n");
	Flush(fh);
	return r == 0;
}

/* ---- installing again ------------------------------------------------ */

/* What identifies an ENTRY line: its type and its path (or marker), that is
 * everything up to the second pair of quotes. */
struct Key {
	struct Key *next;
	ULONG allocSize;
	char  text[1];
};
#define KEY_BUCKETS 128

static char UpC(char c) { return (char)((c >= 'a' && c <= 'z') ? c - 32 : c); }

static ULONG KeyLength(STRPTR line)
{
	ULONG n = 0, quotes = 0;
	while (line[n] && quotes < 2) if (line[n++] == '"') quotes++;
	return n;
}

static struct Key **KeyBucket(struct Key **table, STRPTR line, ULONG len)
{
	ULONG hash = 0, i;
	for (i = 0; i < len; i++) hash = hash * 31 + (UBYTE)UpC(line[i]);
	return table + hash % KEY_BUCKETS;
}

static BOOL HasKey(struct Key **table, STRPTR line)
{
	ULONG len = KeyLength(line), i;
	struct Key *k;
	for (k = *KeyBucket(table, line, len); k; k = k->next) {
		for (i = 0; i < len && UpC(k->text[i]) == UpC(line[i]); i++) ;
		if (i == len && !k->text[i]) return TRUE;
	}
	return FALSE;
}

/* A package that is installed again leaves alone what is there in the same
 * version, so the new record does not have it.  Puts the entries that only
 * the old record has in front of the new ones: they are the older ones, and
 * are undone last.  FALSE: nothing was changed. */
static BOOL MergeOldRecord(STRPTR partial, STRPTR final, STRPTR merged)
{
	struct Key **table;
	char line[NI_LINE_SIZE];
	BPTR in, out = 0;
	BOOL ok = FALSE;
	ULONG i;

	in = Open(partial, MODE_OLDFILE);
	if (!in) return FALSE;
	table = AllocMem(sizeof(struct Key *) * KEY_BUCKETS, MEMF_CLEAR);
	if (table) {
		ok = TRUE;
		while (ok && FGets(in, (STRPTR)line, sizeof(line))) {
			ULONG len = KeyLength(line);
			struct Key *k, **bucket;
			if (!StartsWith(line, (STRPTR)"ENTRY ") || HasKey(table, line)) continue;
			k = AllocMem(sizeof(struct Key) + len, MEMF_ANY);
			if (!k) { ok = FALSE; break; }
			k->allocSize = sizeof(struct Key) + len;
			for (i = 0; i < len; i++) k->text[i] = line[i];
			k->text[len] = '\0';
			bucket = KeyBucket(table, line, len);
			k->next = *bucket;
			*bucket = k;
		}
		Close(in);                  /* from the start again */
		in = Open(partial, MODE_OLDFILE);
		if (!in) ok = FALSE;
		if (ok) ok = (out = Open(merged, MODE_NEWFILE)) != 0;
		if (ok) {
			BPTR old;
			while (FGets(in, (STRPTR)line, sizeof(line))) {     /* the header */
				if (FPuts(out, (STRPTR)line)) ok = FALSE;
				if (line[0] == '\n') break;
			}
			old = Open(final, MODE_OLDFILE);
			if (old) {
				while (FGets(old, (STRPTR)line, sizeof(line)))
					if (StartsWith(line, (STRPTR)"ENTRY ") && !HasKey(table, line) && FPuts(out, (STRPTR)line))
						ok = FALSE;
				Close(old);
			} else
				ok = FALSE;
			while (FGets(in, (STRPTR)line, sizeof(line)))
				if (FPuts(out, (STRPTR)line)) ok = FALSE;
			if (!Close(out)) ok = FALSE;
			if (!ok) DeleteFile(merged);
		}
		for (i = 0; i < KEY_BUCKETS; i++) {
			struct Key *k = table[i], *next;
			for (; k; k = next) { next = k->next; FreeMem(k, k->allocSize); }
		}
		FreeMem(table, sizeof(struct Key *) * KEY_BUCKETS);
	}
	if (in) Close(in);
	return ok;
}

BOOL MI_FinishAndCommit(BPTR fh, STRPTR pkgName)
{
	char partial[NI_MAX_PATH], final[NI_MAX_PATH], merged[NI_MAX_PATH];

	FPuts(fh, (STRPTR)"END\n");
	Close(fh);

	MI_PackagePath(partial, pkgName, (STRPTR)".manifest.partial");
	MI_PackagePath(final, pkgName, (STRPTR)".manifest");

	/* AmigaDOS's Rename() -- unlike POSIX rename() -- fails outright if
	 * the destination already exists rather than replacing it (confirmed
	 * the hard way against index_io.c's II_Rebuild(), see the comment
	 * there). Reinstalling over an existing package name would silently
	 * fail to commit without this. DeleteFile() failing just means there
	 * was no prior install of this name, fine; a real leftover-.partial
	 * detection/prompt for "already installed" is a Phase 5 UX concern,
	 * not a crash-safety one -- this is only about not silently losing
	 * the new manifest on a same-name reinstall. */
	MI_PackagePath(merged, pkgName, (STRPTR)".manifest.merged");
	if (MergeOldRecord(partial, final, merged)) {
		DeleteFile(final);
		if (Rename(merged, final)) {
			DeleteFile(partial);
			return TRUE;
		}
	}
	DeleteFile(final);
	return Rename(partial, final) != 0;
}

VOID MI_FinishAndAbort(BPTR fh, STRPTR pkgName)
{
	char partial[NI_MAX_PATH], aborted[NI_MAX_PATH];

	Close(fh);

	MI_PackagePath(partial, pkgName, (STRPTR)".manifest.partial");
	MI_PackagePath(aborted, pkgName, (STRPTR)".manifest.aborted");
	Rename(partial, aborted);
}

BOOL MI_ReadLine(BPTR fh, char *buf, ULONG bufSize)
{
	STRPTR r = FGets(fh, buf, bufSize);
	ULONG len;

	if (!r)
		return FALSE;

	len = 0;
	while (buf[len])
		len++;
	while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r'))
		buf[--len] = '\0';

	return TRUE;
}

BOOL MI_GetToken(STRPTR line, STRPTR key, char *out, ULONG outSize)
{
	STRPTR p = line;
	ULONG keyLen = 0;
	STRPTR k = key;
	while (*k) { keyLen++; k++; }

	while (*p) {
		while (*p == ' ')
			p++;
		if (!*p)
			break;

		{
			BOOL match = TRUE;
			ULONG i;
			for (i = 0; i < keyLen; i++) {
				if (p[i] != key[i]) { match = FALSE; break; }
			}
			if (match && p[keyLen] == '=') {
				STRPTR v = p + keyLen + 1;
				ULONG n = 0;
				if (*v == '"') {
					v++;
					while (*v && *v != '"' && n < outSize - 1)
						out[n++] = *v++;
				} else {
					while (*v && *v != ' ' && n < outSize - 1)
						out[n++] = *v++;
				}
				out[n] = '\0';
				return TRUE;
			}
		}

		if (*p == '"') {
			p++;
			while (*p && *p != '"')
				p++;
			if (*p == '"')
				p++;
		} else {
			while (*p && *p != ' ')
				p++;
		}
	}
	return FALSE;
}

BOOL MI_ReadPackageInfo(STRPTR pkgName, struct NIPackageInfo *out)
{
	char path[NI_MAX_PATH];
	char line[NI_LINE_SIZE];
	BPTR fh;
	BOOL sawPackage = FALSE;
	char tok[16];

	MI_PackagePath(path, pkgName, (STRPTR)".manifest");
	fh = Open(path, MODE_OLDFILE);
	if (!fh)
		return FALSE;

	{
		ULONG i = 0;
		STRPTR p;
		for (p = pkgName; *p && i < NI_MAX_NAME - 1;) out->Name[i++] = *p++;
		out->Name[i] = '\0';
	}
	out->Version[0] = '\0';
	out->Installed[0] = '\0';
	out->Script[0] = '\0';
	out->Tracking = NI_TRACKING_COMPLETE;
	out->EntryCount = 0;
	out->Notes[0] = '\0';
	out->InstalledFrom[0] = '\0';

	while (MI_ReadLine(fh, line, sizeof(line))) {
		if (!line[0])
			break; /* blank line ends the header block */

		if (StartsWith(line, (STRPTR)"PACKAGE=")) {
			sawPackage = TRUE;
		} else if (StartsWith(line, (STRPTR)"VERSION=")) {
			MI_GetToken(line, (STRPTR)"VERSION", out->Version, sizeof(out->Version));
		} else if (StartsWith(line, (STRPTR)"INSTALLED=")) {
			ULONG i = 0;
			STRPTR p = line + 10;
			while (*p && i < sizeof(out->Installed) - 1)
				out->Installed[i++] = *p++;
			out->Installed[i] = '\0';
		} else if (StartsWith(line, (STRPTR)"INSTALLEDFROM=")) {
			ULONG i = 0;
			STRPTR p = line + 14;
			while (*p && i < sizeof(out->InstalledFrom) - 1)
				out->InstalledFrom[i++] = *p++;
			out->InstalledFrom[i] = '\0';
		} else if (StartsWith(line, (STRPTR)"SCRIPT=")) {
			ULONG i = 0;
			STRPTR p = line + 7;
			while (*p && i < sizeof(out->Script) - 1)
				out->Script[i++] = *p++;
			out->Script[i] = '\0';
		} else if (StartsWith(line, (STRPTR)"TRACKING=")) {
			MI_GetToken(line, (STRPTR)"TRACKING", tok, sizeof(tok));
			out->Tracking = StrEq(tok, (STRPTR)"PARTIAL") ? NI_TRACKING_PARTIAL : NI_TRACKING_COMPLETE;
		}
	}

	while (MI_ReadLine(fh, line, sizeof(line))) {
		if (StartsWith(line, (STRPTR)"ENTRY ")) {
			out->EntryCount++;
		} else if (StartsWith(line, (STRPTR)"NOTE=")) {
			/* Append-only format: NI_MarkIncompleteTracking couldn't go
			 * back and rewrite the header's TRACKING= line, so any NOTE=
			 * line found here overrides it -- see docs/MANIFEST-FORMAT.md. */
			out->Tracking = NI_TRACKING_PARTIAL;
			{
				ULONG len = 0;
				STRPTR p;
				for (p = out->Notes; *p; p++) len++;
				if (len > 0 && len < sizeof(out->Notes) - 2) {
					out->Notes[len++] = ';';
					out->Notes[len++] = ' ';
				}
				for (p = line + 5; *p && len < sizeof(out->Notes) - 1; p++)
					out->Notes[len++] = *p;
				out->Notes[len] = '\0';
			}
		} else if (StrEq(line, (STRPTR)"END")) {
			break;
		}
	}

	Close(fh);
	return sawPackage;
}

BPTR MI_OpenEntries(STRPTR pkgName)
{
	char path[NI_MAX_PATH];
	char line[NI_LINE_SIZE];
	BPTR fh;

	MI_PackagePath(path, pkgName, (STRPTR)".manifest");
	fh = Open(path, MODE_OLDFILE);
	if (!fh)
		return 0;

	/* Skip the header block up to (and including) the blank line. */
	while (MI_ReadLine(fh, line, sizeof(line))) {
		if (!line[0])
			break;
	}

	return fh;
}

BPTR MI_OpenPartialEntries(STRPTR pkgName)
{
	char path[NI_MAX_PATH];
	char line[NI_LINE_SIZE];
	BPTR fh;

	MI_PackagePath(path, pkgName, (STRPTR)".manifest.partial");
	fh = Open(path, MODE_OLDFILE);
	if (!fh)
		return 0;

	while (MI_ReadLine(fh, line, sizeof(line))) {
		if (!line[0])
			break;
	}

	return fh;
}

BPTR MI_OpenAbortedEntries(STRPTR pkgName)
{
	char path[NI_MAX_PATH];
	char line[NI_LINE_SIZE];
	BPTR fh;

	MI_PackagePath(path, pkgName, (STRPTR)".manifest.aborted");
	fh = Open(path, MODE_OLDFILE);
	if (!fh)
		return 0;

	while (MI_ReadLine(fh, line, sizeof(line))) {
		if (!line[0])
			break;
	}

	return fh;
}

BOOL MI_ReadNextEntry(BPTR fh, struct NIFileEntry *out)
{
	char line[NI_LINE_SIZE];
	char tok[NI_MAX_PATH];

	for (;;) {
		if (!MI_ReadLine(fh, line, sizeof(line)))
			return FALSE; /* EOF -- a truncated .partial ends here too */

		if (StrEq(line, (STRPTR)"END"))
			return FALSE;

		if (!StartsWith(line, (STRPTR)"ENTRY "))
			continue;

		out->Type = 0;
		out->Path[0] = '\0';
		out->Name[0] = '\0';
		out->Flags = 0;
		out->Size = 0;
		out->Checksum = 0;
		out->Before[0] = '\0';
		out->After[0] = '\0';
		out->From[0] = '\0';

		if (!MI_GetToken(line, (STRPTR)"TYPE", tok, sizeof(tok)))
			continue;

		if (StrEq(tok, (STRPTR)"DIR")) out->Type = NI_ENTRY_DIR;
		else if (StrEq(tok, (STRPTR)"FILE")) out->Type = NI_ENTRY_FILE;
		else if (StrEq(tok, (STRPTR)"ASSIGN")) out->Type = NI_ENTRY_ASSIGN;
		else if (StrEq(tok, (STRPTR)"TOOLTYPE")) out->Type = NI_ENTRY_TOOLTYPE;
		else if (StrEq(tok, (STRPTR)"STARTUP")) out->Type = NI_ENTRY_STARTUP;
		else if (StrEq(tok, (STRPTR)"RENAME")) out->Type = NI_ENTRY_RENAME;
		else if (StrEq(tok, (STRPTR)"REPLACED")) out->Type = NI_ENTRY_REPLACED;
		else continue;

		MI_GetToken(line, (STRPTR)"PATH", out->Path, sizeof(out->Path));

		if (out->Type == NI_ENTRY_FILE) {
			char shared[8];
			if (MI_GetToken(line, (STRPTR)"SHARED", shared, sizeof(shared)) && StrEq(shared, (STRPTR)"YES"))
				out->Flags |= NIF_SHARED;
			else
				out->Flags |= NIF_PRIVATE;
			if (MI_GetToken(line, (STRPTR)"SIZE", tok, sizeof(tok)))
				out->Size = DecToUlong(tok);
			if (MI_GetToken(line, (STRPTR)"CHECKSUM", tok, sizeof(tok)))
				out->Checksum = HexToUlong(tok);
		} else if (out->Type == NI_ENTRY_ASSIGN) {
			MI_GetToken(line, (STRPTR)"NAME", out->Name, sizeof(out->Name));
		} else if (out->Type == NI_ENTRY_RENAME || out->Type == NI_ENTRY_REPLACED) {
			MI_GetToken(line, (STRPTR)"FROM", out->From, sizeof(out->From));
		} else if (out->Type == NI_ENTRY_TOOLTYPE) {
			MI_GetToken(line, (STRPTR)"BEFORE", out->Before, sizeof(out->Before));
			MI_GetToken(line, (STRPTR)"AFTER", out->After, sizeof(out->After));
		} else if (out->Type == NI_ENTRY_STARTUP) {
			MI_GetToken(line, (STRPTR)"MARKER", out->Name, sizeof(out->Name));
			if (MI_GetToken(line, (STRPTR)"DIFFID", tok, sizeof(tok)))
				out->Size = DecToUlong(tok); /* DIFFID reuses the Size field, see niapi.h */
		}

		return TRUE;
	}
}

/* Exposed for api_record.c to format ENTRY field strings without
 * duplicating the decimal/hex conversion helpers above. */
ULONG MI_FormatDec(ULONG val, char *out) { return UlongToDec(val, out); }
VOID  MI_FormatHex8(ULONG val, char *out) { UlongToHex8(val, out); }
