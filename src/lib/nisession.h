#ifndef NISESSION_H
#define NISESSION_H

#include <exec/types.h>
#include <dos/dos.h>

#include "niapi.h"

/* Bound on distinct directories NI_RecordDirImpl dedups per session (see
 * its own comment) -- a real script rarely lands files in more than a
 * handful of distinct destination directories; the cap is a fallback,
 * not a hard limit (recording still happens past it, just without
 * dedup). */
#define NI_SESSION_MAX_DIRS 64

#define NI_KNOWN_BUCKETS 128
struct NIKnownFile {
	struct NIKnownFile *next;
	ULONG allocSize;
	char  path[1];
};

/* The opaque APTR NI_BeginInstall() hands back -- shared between
 * api_register.c (which owns its lifecycle) and api_record.c (which
 * appends through the open manifest file handle). */
struct NISession {
	BPTR fh;
	char pkgName[NI_MAX_NAME];
	char recordedDirs[NI_SESSION_MAX_DIRS][NI_MAX_PATH];
	ULONG recordedDirCount;
	/* files that came with a package, this one or an earlier one */
	struct NIKnownFile **known;
	BOOL  knownRead;     /* the earlier ones are in there too */
	ULONG backupNumber;
};

VOID NI_FreeSession(struct NISession *sess);

#endif /* NISESSION_H */
