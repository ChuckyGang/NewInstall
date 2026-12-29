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
	BOOL  own;           /* recorded by this session */
	char  path[1];
};

/* A file that a command may change: the copy made of it, "" if there was no
 * such file. */
struct NIWatched {
	struct NIWatched *next;
	ULONG size, sum;
	char  backup[64];
	char  path[NI_MAX_PATH];        /* with the volume's name */
	char  named[NI_MAX_PATH];       /* as the script wrote it */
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
	struct NIKnownFile *made;       /* drawers this installation has made */
	BOOL  commandsRun;
	struct NIWatched *watched;
	BOOL  startupEdited;            /* S:User-Startup has our own lines */
};

VOID NI_FreeSession(struct NISession *sess);

/* Records what is in the drawers made and is not on record yet. */
VOID NI_RecordStrays(struct NISession *sess);

#endif /* NISESSION_H */
