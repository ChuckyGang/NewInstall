/* Library lifecycle (Open/Close/Expunge/Reserved) and AUTOINIT entry
 * point, called by exec's InitResident()/MakeLibrary() -- see
 * support/liblib_a_support.s for the Resident tag, L_InitTable, and the
 * asm trampolines that call the *Impl functions below.
 *
 * Every function exec/MakeLibrary calls directly (L_Init, and every
 * L_FuncTable entry) is invoked with arguments in specific registers
 * (a6=library base, d0/a0=whatever that slot's convention is), not via
 * this target's normal C calling convention, which is plain stack-based
 * (confirmed empirically -- this GCC also doesn't accept the
 * register-parameter-binding extension on function parameters, only on
 * local variables). So the raw entry points live in
 * support/liblib_a_support.s as tiny asm trampolines that push the
 * incoming registers onto the stack and jsr into the plain-C *Impl
 * functions below.
 */
#include <exec/types.h>
#include <exec/execbase.h>
#include <exec/libraries.h>
#include <exec/memory.h>
#include <exec/nodes.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "libbase.h"
#include "niapi.h"

/* Reuse support/liblib_a_support.s's LibName/LibIdString (the Resident
 * tag's rt_Name/rt_IdString) rather than declaring new C string literals
 * here: MakeLibrary()/InitResident() do NOT copy rt_Name/rt_IdString into
 * the library base's own lib_Node.ln_Name/lib_IdString fields (confirmed
 * against a real working example, alexalkis/library's alkislibrary.asm,
 * which populates these explicitly via a DataTable) -- without ln_Name
 * set, OpenLibrary()'s name-based lookup can't find this library even
 * after it registers successfully. Referencing the existing asm labels
 * (instead of new C constants, which would land in .rodata, a second
 * hunk) keeps the library single-hunk. */
extern char LibName[];
extern char LibIdString[];

/* Global (not per-base-instance): proto/dos.h's/proto/exec.h's inline
 * call macros expect a plain global variable named exactly SysBase/
 * DOSBase in scope (EXEC_BASE_NAME/DOS_BASE_NAME, see inline/exec.h and
 * inline/dos.h). Every manifest_io.c/index_io.c/api_*.c function needs
 * dos.library, and none of them are handed the library base pointer (the
 * asm trampolines in support/liblib_a_support.s only push it for
 * L_Init/L_Open/L_Close/L_Expunge, which need it to compute the negative-
 * offset free region) -- so these live here as file-scope globals set
 * once at library init, not as struct NewInstallBase fields. */
struct ExecBase *SysBase;
struct DosLibrary *DOSBase;

struct NewInstallBase *L_InitImpl(struct NewInstallBase *base, BPTR seglist, struct ExecBase *sysBase)
{
	SysBase = sysBase;
	base->SysBase = sysBase;
	base->segList = seglist;

	DOSBase = (struct DosLibrary *)OpenLibrary((STRPTR)"dos.library", 37);
	if (!DOSBase)
		return NULL; /* AUTOINIT: a NULL return here aborts the whole open, frees everything */

	base->lib.lib_Node.ln_Type = NT_LIBRARY;
	base->lib.lib_Node.ln_Name = LibName;
	base->lib.lib_Version = 1;
	base->lib.lib_Revision = 0;
	base->lib.lib_IdString = LibIdString;

	return base;
}

struct Library *L_OpenImpl(struct NewInstallBase *base, ULONG version)
{
	(void)version;
	base->lib.lib_OpenCnt++;
	base->lib.lib_Flags &= ~LIBF_DELEXP;
	return (struct Library *)base;
}

BPTR L_ExpungeImpl(struct NewInstallBase *base);

BPTR L_CloseImpl(struct NewInstallBase *base)
{
	if (base->lib.lib_OpenCnt)
		base->lib.lib_OpenCnt--;

	if (base->lib.lib_OpenCnt == 0 && (base->lib.lib_Flags & LIBF_DELEXP))
		return L_ExpungeImpl(base);

	return 0;
}

BPTR L_ExpungeImpl(struct NewInstallBase *base)
{
	struct ExecBase *SysBase = base->SysBase;
	BPTR seglist;
	ULONG negSize, posSize;

	if (base->lib.lib_OpenCnt) {
		base->lib.lib_Flags |= LIBF_DELEXP;
		return 0;
	}

	seglist = base->segList;
	negSize = base->lib.lib_NegSize;
	posSize = base->lib.lib_PosSize;

	if (DOSBase) {
		CloseLibrary((struct Library *)DOSBase);
		DOSBase = NULL;
	}

	Remove((struct Node *)base);
	FreeMem((UBYTE *)base - negSize, negSize + posSize);

	return seglist;
}

ULONG NI_GetLibraryVersionImpl(struct NewInstallBase *base)
{
	return base->lib.lib_Version;
}
