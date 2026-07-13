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

APTR NI_BeginInstallImpl(STRPTR pkgName, STRPTR pkgVersion, STRPTR scriptPath)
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
	{
		ULONG i = 0;
		STRPTR p;
		for (p = pkgName; *p && i < NI_MAX_NAME - 1;) sess->pkgName[i++] = *p++;
		sess->pkgName[i] = '\0';
	}

	return sess;
}

BOOL NI_CommitInstallImpl(APTR session)
{
	struct NISession *sess = (struct NISession *)session;
	BOOL ok;

	if (!sess)
		return FALSE;

	ok = MI_FinishAndCommit(sess->fh, sess->pkgName);
	if (ok)
		II_Rebuild();

	FreeMem(sess, sizeof(struct NISession));
	return ok;
}

VOID NI_AbortInstallImpl(APTR session)
{
	struct NISession *sess = (struct NISession *)session;

	if (!sess)
		return;

	MI_FinishAndAbort(sess->fh, sess->pkgName);
	FreeMem(sess, sizeof(struct NISession));
}
