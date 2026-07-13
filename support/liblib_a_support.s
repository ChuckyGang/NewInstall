/* newinstall.library romtag + AUTOINIT tables + entry trampolines.
 *
 * Standard exec library skeleton (RKM "Building a Library", exec/resident.h
 * + exec/libraries.h field layout): a Resident tag scanned for by exec's
 * loader when the library file is LoadSeg()'d, an InitTable that lets
 * exec's MakeLibrary() build the library base + jump table automatically
 * from L_FuncTable (no hand-written JMP instructions needed -- AUTOINIT
 * does that for us).
 *
 * Every address in L_FuncTable (and L_InitTable's init function) is called
 * directly by exec with arguments in specific registers (a6=library base,
 * d0/a0=whatever that slot's own convention is) -- this is the standard
 * AmigaOS library calling convention, and it is NOT the same as this GCC
 * target's own C calling convention, which is plain stack-based (confirmed
 * empirically) and does not support binding parameters to specific
 * registers the way some other Amiga cross-compilers do. So each entry
 * point here is a tiny trampoline: read the incoming registers, push them
 * on the stack in normal left-to-right C parameter order, jsr into a
 * plain *Impl C function in src/lib/libinit.c, clean up, rts (the C
 * return value is already in d0, which is also where exec expects it).
 *
 * L_FuncTable's order fixes every LVO offset. Never reorder; only ever
 * append. See src/lib/niapi.h for the matching rule on the caller side.
 */

	.section .text
	.balign 2

RTC_MATCHWORD = 0x4afc
RTF_AUTOINIT  = 0x80
NT_LIBRARY    = 9

	/* A library file's very first instruction MUST be this: some part of
	 * the AmigaDOS load path (confirmed via a real crash under fs-uae --
	 * "Illegal instruction: 4afc" at the exact load address of this file,
	 * i.e. offset 0) actually EXECUTES starting at offset 0 of a freshly
	 * LoadSeg()'d file before/while identifying what it is. Without this,
	 * that falls straight into RTC_MATCHWORD itself -- 0x4AFC is the
	 * 68000 ILLEGAL instruction opcode, chosen deliberately by Commodore
	 * for exactly this reason, and it traps immediately. `moveq #-1,d0 /
	 * rts` is the standard, universal defensive prologue every hand-
	 * written Amiga library/device uses ahead of its Resident tag (e.g.
	 * jbilander/SimpleDevice's device.c, built with this same Bartman
	 * toolchain, names the equivalent of this function `_start` and
	 * pins it first via __attribute__((no_reorder))). Naming it _start
	 * also gives the linker a real entry symbol -- silences the
	 * "cannot find entry symbol _start" warning elf2hunk builds used to
	 * emit for this library.
	 */
	.globl  _start
_start:
	moveq   #-1,d0
	rts

	/* Must be global: the Makefile's --undefined=RomTag linker flag is
	 * what stops --gc-sections from discarding this whole section (exec
	 * finds the Resident tag by scanning loaded memory for the raw
	 * RTC_MATCHWORD bytes, not through any code reference, so without
	 * this the linker sees the section as unreachable dead code). A
	 * local (non-.globl) symbol isn't visible to --undefined at all.
	 *
	 * RomTag MUST label the matchword itself, not the byte after it:
	 * rt_MatchTag has to equal the runtime address of rt_MatchWord (the
	 * struct's own first field), because that's what the scanner
	 * compares it against to validate a candidate match. Verified
	 * against a real working library's own bytes (baseline/Libs/
	 * commodities.library: matchword immediately followed by a
	 * rt_MatchTag whose relocated value equals the matchword's own
	 * offset) -- an earlier version of this file had RomTag: placed
	 * AFTER the .word, making rt_MatchTag point 2 bytes past the
	 * matchword; every candidate check failed silently and
	 * InitResident() was never reached (confirmed via LibDebug tracing
	 * showing L_InitImpl never ran, despite the file loading and
	 * scanning without a crash). */
	.globl  RomTag
RomTag:
	.word   RTC_MATCHWORD
	.long   RomTag              /* rt_MatchTag: pointer to self */
	.long   EndCode              /* rt_EndSkip */
	.byte   RTF_AUTOINIT         /* rt_Flags */
	.byte   1                    /* rt_Version (library version number) */
	.byte   NT_LIBRARY           /* rt_Type */
	.byte   0                    /* rt_Pri */
	.long   LibName              /* rt_Name */
	.long   LibIdString          /* rt_IdString */
	.long   L_InitTable          /* rt_Init -- AUTOINIT: points at InitTable */

	/* Global: src/lib/libinit.c references these directly for
	 * lib_Node.ln_Name/lib_IdString (see comment there). */
	.globl  LibName
LibName:
	.asciz  "newinstall.library"
	.balign 2

	.globl  LibIdString
LibIdString:
	.ascii  "newinstall.library 0.1 (2026-07-12)"
	.byte   13, 10, 0
	.balign 2

	.globl  L_InitTable
L_InitTable:
	.long   64                  /* LIB_Size -- must match src/lib/libbase.h's NI_LIBBASE_SIZE (build-checked there via _Static_assert) */
	.long   L_FuncTable
	.long   0                    /* LIB_DataTable: unused */
	.long   L_Init

L_FuncTable:
	.long   L_Open
	.long   L_Close
	.long   L_Expunge
	.long   L_Reserved
	.long   NI_GetLibraryVersion
	.long   NI_BeginInstall
	.long   NI_CommitInstall
	.long   NI_AbortInstall
	.long   NI_RecordDir
	.long   NI_RecordFile
	.long   NI_RecordAssign
	.long   NI_MarkIncompleteTracking
	.long   NI_RecordTooltypeEdit
	.long   NI_RecordStartupDiff
	.long   NI_OpenPackageList
	.long   NI_NextPackageName
	.long   NI_ClosePackageList
	.long   NI_GetPackageInfo
	.long   NI_OpenPackageFiles
	.long   NI_NextPackageFile
	.long   NI_ClosePackageFiles
	.long   NI_GetFileRefCount
	.long   NI_IsFileReferenced
	.long   NI_RebuildIndex
	.long   NI_UninstallPackage
	.long   NI_OpenIncompleteList
	.long   NI_NextIncomplete
	.long   NI_CloseIncompleteList
	.long   NI_RollbackAbortedInstall
	.long   NI_RollbackIncompleteByName
	.long   -1

	.extern L_InitImpl
	.extern L_OpenImpl
	.extern L_CloseImpl
	.extern L_ExpungeImpl
	.extern NI_GetLibraryVersionImpl
	.extern NI_BeginInstallImpl
	.extern NI_CommitInstallImpl
	.extern NI_AbortInstallImpl
	.extern NI_RecordDirImpl
	.extern NI_RecordFileImpl
	.extern NI_RecordAssignImpl
	.extern NI_MarkIncompleteTrackingImpl
	.extern NI_RecordTooltypeEditImpl
	.extern NI_RecordStartupDiffImpl
	.extern NI_OpenPackageListImpl
	.extern NI_NextPackageNameImpl
	.extern NI_ClosePackageListImpl
	.extern NI_GetPackageInfoImpl
	.extern NI_OpenPackageFilesImpl
	.extern NI_NextPackageFileImpl
	.extern NI_ClosePackageFilesImpl
	.extern NI_GetFileRefCountImpl
	.extern NI_IsFileReferencedImpl
	.extern NI_RebuildIndexImpl
	.extern NI_UninstallPackageImpl
	.extern NI_OpenIncompleteListImpl
	.extern NI_NextIncompleteImpl
	.extern NI_CloseIncompleteListImpl
	.extern NI_RollbackAbortedInstallImpl
	.extern NI_RollbackIncompleteByNameImpl

/* Called by MakeLibrary (via InitResident) with d0=freshly allocated
 * library base, a0=segList, a6=SysBase. Must return the (possibly
 * modified) base pointer in d0, or NULL to abort the open. */
L_Init:
	move.l  a6,-(sp)             /* sysBase (3rd param) */
	move.l  a0,-(sp)             /* seglist (2nd param) */
	move.l  d0,-(sp)             /* base    (1st param) */
	jsr     L_InitImpl
	add.l   #12,sp
	rts

/* Called directly by exec's OpenLibrary() with a6=library base, d0=version. */
L_Open:
	move.l  d0,-(sp)             /* version (2nd param) */
	move.l  a6,-(sp)             /* base    (1st param) */
	jsr     L_OpenImpl
	add.l   #8,sp
	rts

/* Called directly by exec's CloseLibrary() with a6=library base. */
L_Close:
	move.l  a6,-(sp)
	jsr     L_CloseImpl
	add.l   #4,sp
	rts

/* Called directly by exec's RemLibrary()/expunge path with a6=library base. */
L_Expunge:
	move.l  a6,-(sp)
	jsr     L_ExpungeImpl
	add.l   #4,sp
	rts

/* Reserved (LVO -24): always returns 0, no C implementation needed. */
L_Reserved:
	moveq   #0,d0
	rts

/* NewInstall's own API, LVO -30 (first custom slot): a6=library base.
 *
 * Register convention (documented in full in src/lib/niapi.h): pointer
 * args in a0/a1/a2 left-to-right, scalar args in d0/d1/d2 left-to-right
 * (independent sequences -- e.g. NI_RecordFile takes (ptr,ptr,scalar,
 * scalar,scalar) as (a0,a1,d0,d1,d2)). Each trampoline pushes them onto
 * the stack in normal C left-to-right order (first param ends up at
 * 4(sp), closest to the return address -- confirmed empirically in
 * Phase 0, see support/liblib_a_support.s's git history/comments above)
 * before jsr-ing into the plain-C *Impl function.
 */
NI_GetLibraryVersion:
	move.l  a6,-(sp)
	jsr     NI_GetLibraryVersionImpl
	add.l   #4,sp
	rts

NI_BeginInstall:                     /* (a0=pkgName, a1=pkgVersion, a2=scriptPath) */
	move.l  a2,-(sp)
	move.l  a1,-(sp)
	move.l  a0,-(sp)
	jsr     NI_BeginInstallImpl
	add.l   #12,sp
	rts

NI_CommitInstall:                    /* (a0=session) */
	move.l  a0,-(sp)
	jsr     NI_CommitInstallImpl
	add.l   #4,sp
	rts

NI_AbortInstall:                     /* (a0=session) */
	move.l  a0,-(sp)
	jsr     NI_AbortInstallImpl
	add.l   #4,sp
	rts

NI_RecordDir:                        /* (a0=session, a1=path) */
	move.l  a1,-(sp)
	move.l  a0,-(sp)
	jsr     NI_RecordDirImpl
	add.l   #8,sp
	rts

NI_RecordFile:                       /* (a0=session, a1=path, d0=flags, d1=size, d2=checksum) */
	move.l  d2,-(sp)
	move.l  d1,-(sp)
	move.l  d0,-(sp)
	move.l  a1,-(sp)
	move.l  a0,-(sp)
	jsr     NI_RecordFileImpl
	add.l   #20,sp
	rts

NI_RecordAssign:                     /* (a0=session, a1=name, a2=path) */
	move.l  a2,-(sp)
	move.l  a1,-(sp)
	move.l  a0,-(sp)
	jsr     NI_RecordAssignImpl
	add.l   #12,sp
	rts

NI_MarkIncompleteTracking:           /* (a0=session, a1=reason) */
	move.l  a1,-(sp)
	move.l  a0,-(sp)
	jsr     NI_MarkIncompleteTrackingImpl
	add.l   #8,sp
	rts

NI_RecordTooltypeEdit:               /* (a0=session, a1=iconPath, a2=beforeTags, d0=afterTags -- see niapi.h's EXCEPTION note) */
	move.l  d0,-(sp)
	move.l  a2,-(sp)
	move.l  a1,-(sp)
	move.l  a0,-(sp)
	jsr     NI_RecordTooltypeEditImpl
	add.l   #16,sp
	rts

NI_RecordStartupDiff:                /* (a0=session, a1=marker, a2=blockText) */
	move.l  a2,-(sp)
	move.l  a1,-(sp)
	move.l  a0,-(sp)
	jsr     NI_RecordStartupDiffImpl
	add.l   #12,sp
	rts

NI_OpenPackageList:                  /* () */
	jsr     NI_OpenPackageListImpl
	rts

NI_NextPackageName:                  /* (a0=iter) */
	move.l  a0,-(sp)
	jsr     NI_NextPackageNameImpl
	add.l   #4,sp
	rts

NI_ClosePackageList:                 /* (a0=iter) */
	move.l  a0,-(sp)
	jsr     NI_ClosePackageListImpl
	add.l   #4,sp
	rts

NI_GetPackageInfo:                   /* (a0=pkgName, a1=out) */
	move.l  a1,-(sp)
	move.l  a0,-(sp)
	jsr     NI_GetPackageInfoImpl
	add.l   #8,sp
	rts

NI_OpenPackageFiles:                 /* (a0=pkgName) */
	move.l  a0,-(sp)
	jsr     NI_OpenPackageFilesImpl
	add.l   #4,sp
	rts

NI_NextPackageFile:                  /* (a0=iter, a1=out) */
	move.l  a1,-(sp)
	move.l  a0,-(sp)
	jsr     NI_NextPackageFileImpl
	add.l   #8,sp
	rts

NI_ClosePackageFiles:                /* (a0=iter) */
	move.l  a0,-(sp)
	jsr     NI_ClosePackageFilesImpl
	add.l   #4,sp
	rts

NI_GetFileRefCount:                  /* (a0=path) */
	move.l  a0,-(sp)
	jsr     NI_GetFileRefCountImpl
	add.l   #4,sp
	rts

NI_IsFileReferenced:                 /* (a0=path, a1=excludingPkg) */
	move.l  a1,-(sp)
	move.l  a0,-(sp)
	jsr     NI_IsFileReferencedImpl
	add.l   #8,sp
	rts

NI_RebuildIndex:                     /* () */
	jsr     NI_RebuildIndexImpl
	rts

NI_UninstallPackage:                 /* (a0=pkgName, d0=flags, a1=reportOut) */
	move.l  a1,-(sp)
	move.l  d0,-(sp)
	move.l  a0,-(sp)
	jsr     NI_UninstallPackageImpl
	add.l   #12,sp
	rts

NI_OpenIncompleteList:                /* () */
	jsr     NI_OpenIncompleteListImpl
	rts

NI_NextIncomplete:                    /* (a0=iter, a1=out) */
	move.l  a1,-(sp)
	move.l  a0,-(sp)
	jsr     NI_NextIncompleteImpl
	add.l   #8,sp
	rts

NI_CloseIncompleteList:               /* (a0=iter) */
	move.l  a0,-(sp)
	jsr     NI_CloseIncompleteListImpl
	add.l   #4,sp
	rts

NI_RollbackAbortedInstall:            /* (a0=session) */
	move.l  a0,-(sp)
	jsr     NI_RollbackAbortedInstallImpl
	add.l   #4,sp
	rts

NI_RollbackIncompleteByName:           /* (a0=pkgName) */
	move.l  a0,-(sp)
	jsr     NI_RollbackIncompleteByNameImpl
	add.l   #4,sp
	rts

EndCode:
