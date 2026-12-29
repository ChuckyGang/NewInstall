/* NI_BeginInstall / NI_CommitInstall / NI_AbortInstall -- session
 * lifecycle. See docs/MANIFEST-FORMAT.md and src/lib/niapi.h.
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "niapi.h"
#include "manifest_io.h"
#include "index_io.h"
#include "nisession.h"

VOID NI_FreeSession(struct NISession *sess)
{
	ULONG i;
	if (sess->known) {
		for (i = 0; i < NI_KNOWN_BUCKETS; i++) {
			struct NIKnownFile *k = sess->known[i], *next;
			for (; k; k = next) { next = k->next; FreeMem(k, k->allocSize); }
		}
		FreeMem(sess->known, sizeof(struct NIKnownFile *) * NI_KNOWN_BUCKETS);
	}
	while (sess->made) {
		struct NIKnownFile *k = sess->made;
		sess->made = k->next;
		FreeMem(k, k->allocSize);
	}
	while (sess->watched) {
		struct NIWatched *w = sess->watched;
		sess->watched = w->next;
		FreeMem(w, sizeof(struct NIWatched));
	}
	FreeMem(sess, sizeof(struct NISession));
}

APTR NI_BeginInstall(STRPTR pkgName, STRPTR pkgVersion, STRPTR scriptPath)
{
	struct NISession *sess;
	BPTR fh;

	if (!pkgName || !pkgName[0])
		return NULL;

	fh = MI_CreatePartial(pkgName, pkgVersion, scriptPath);
	if (!fh)
		return NULL;

	sess = AllocMem(sizeof(struct NISession), MEMF_CLEAR);
	if (!sess) {
		Close(fh);
		return NULL;
	}

	sess->fh = fh;
	DateStamp(&sess->started);
	{
		ULONG i = 0;
		STRPTR p;
		for (p = pkgName; *p && i < NI_MAX_NAME - 1;) sess->pkgName[i++] = *p++;
		sess->pkgName[i] = '\0';
	}

	return sess;
}

BOOL NI_CommitInstall(APTR session)
{
	struct NISession *sess = (struct NISession *)session;
	BOOL ok;

	if (!sess)
		return FALSE;

	NI_RecordStrays(sess);
	ok = MI_FinishAndCommit(sess->fh, sess->pkgName);
	if (ok)
		II_Rebuild();

	NI_FreeSession(sess);
	return ok;
}

VOID NI_AbortInstall(APTR session)
{
	struct NISession *sess = (struct NISession *)session;

	if (!sess)
		return;

	NI_RecordStrays(sess);
	MI_FinishAndAbort(sess->fh, sess->pkgName);
	NI_FreeSession(sess);
}
