#ifndef LIBBASE_H
#define LIBBASE_H

#include <exec/types.h>
#include <exec/libraries.h>
#include <exec/execbase.h>
#include <dos/dos.h>

/* Fixed positive-offset size passed to exec's InitTable (see
 * support/liblib_a_support.s, L_InitTable's LIB_Size field) -- assembly
 * can't compute sizeof(struct NewInstallBase), so this is a manually
 * maintained upper bound, self-checked at every build via the
 * _Static_assert below. Bump both together if the struct grows. */
#define NI_LIBBASE_SIZE 64

struct NewInstallBase {
	struct Library lib;
	struct ExecBase *SysBase;
	BPTR             segList;
};

_Static_assert(sizeof(struct NewInstallBase) <= NI_LIBBASE_SIZE,
	"struct NewInstallBase grew past NI_LIBBASE_SIZE -- update both "
	"libbase.h's NI_LIBBASE_SIZE and support/liblib_a_support.s's "
	"L_InitTable size field");

#endif /* LIBBASE_H */
