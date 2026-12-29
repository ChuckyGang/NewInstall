/* Copying files with their attributes, see filecopy.h. */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "filecopy.h"

#define FC_BUF_SIZE 4096

VOID FC_CopyAttributes(STRPTR src, STRPTR dst, BOOL keepArchive)
{
	struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, NULL);
	BPTR lock;
	if (!fib)
		return;
	lock = Lock(src, ACCESS_READ);
	if (lock) {
		BOOL ok = Examine(lock, fib) != 0;
		UnLock(lock);
		if (ok) {
			ULONG bits = (ULONG)fib->fib_Protection;
			if (!keepArchive) bits &= ~FIBF_ARCHIVE;
			SetComment(dst, (STRPTR)fib->fib_Comment);
			SetFileDate(dst, &fib->fib_Date);
			SetProtection(dst, bits);       /* last: it may forbid the others */
		}
	}
	FreeDosObject(DOS_FIB, fib);
}

BOOL FC_CopyFile(STRPTR src, STRPTR dst)
{
	UBYTE *buf = AllocMem(FC_BUF_SIZE, MEMF_ANY);
	BPTR in, out;
	LONG n = -1;

	if (!buf)
		return FALSE;
	in = Open(src, MODE_OLDFILE);
	if (in) {
		out = Open(dst, MODE_NEWFILE);
		if (out) {
			while ((n = Read(in, buf, FC_BUF_SIZE)) > 0)
				if (Write(out, buf, n) != n) { n = -1; break; }
			if (!Close(out)) n = -1;
			if (n < 0) DeleteFile(dst);
		}
		Close(in);
	}
	FreeMem(buf, FC_BUF_SIZE);
	if (n < 0)
		return FALSE;
	FC_CopyAttributes(src, dst, TRUE);
	return TRUE;
}

BOOL FC_MoveFile(STRPTR src, STRPTR dst)
{
	if (Rename(src, dst))
		return TRUE;
	if (!FC_CopyFile(src, dst))
		return FALSE;
	SetProtection(src, 0);
	DeleteFile(src);
	return TRUE;
}
