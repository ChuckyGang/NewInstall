/* Hand-written LVO call stubs for newinstall.library's public API.
 *
 * There's no .fd/.sfd file for this library, so GCC can't auto-generate
 * the usual proto/*.h inline call stubs the way it does for stock NDK
 * libraries (dos.library, exec.library, etc). Each function in
 * src/lib/niapi.h gets one stub here, in the SAME ORDER as
 * support/liblib_a_support.s's L_FuncTable -- that order fixes each
 * function's LVO offset. Never reorder; only ever append.
 *
 * Pattern per stub: read the caller's C-convention stack arguments into
 * the registers niapi.h documents (a0/a1/a2 for pointers, d0/d1/d2 for
 * scalars, both left-to-right) BEFORE touching the stack again -- that
 * keeps the stack-argument offsets simple (4(sp), 8(sp), ... exactly as
 * the C caller pushed them). Only after that do we push a6 to save it,
 * load NewInstallBase (a plain struct Library* global, set by main.c
 * after OpenLibrary()) into a6, jsr the LVO, and restore a6.
 *
 * CALLEE-SAVED REGISTERS: this target's ABI (confirmed via this
 * project's own compiled output -- GCC spills/reloads a2/d2 around
 * calls whose callee it can't see into, trusting the standard
 * convention that a2-a6/d2-d7 survive a call unless it knows otherwise)
 * treats a2 and d2 as callee-saved, same as every other Amiga C
 * compiler (SAS/C, VBCC, etc). Any stub needing a2 or d2 as scratch for
 * a 3rd pointer/scalar argument (NI_BeginInstall, NI_RecordFile,
 * NI_RecordAssign, NI_RecordTooltypeEdit, NI_RecordStartupDiff) MUST
 * save the caller's original value first and restore it before rts --
 * silently clobbering it is a real, live bug: a caller relying on the
 * ABI to keep something else live in a2/d2 across the call gets it
 * corrupted with no warning. This was the actual root cause of the
 * "NI_RecordFile corrupts a local buffer" bug found during real-archive
 * testing (see project memory) -- that fix at the time only reordered
 * call sites to dodge it rather than fixing the stub itself. Found
 * again, this time root-caused, via a live AmiSSL install crashing
 * (illegal instruction) right after NI_RecordStartupDiff's call in
 * PrimStartup.
 *
 * NewInstallBase is read via plain absolute addressing (`movea.l
 * NewInstallBase,a6`), not PC-relative: confirmed safe empirically, this
 * is a cross-section reference (code in .text reading data in .bss), the
 * same shape GCC's own codegen uses constantly (e.g. every OpenLibrary()
 * base pointer read in main.c). Don't "fix" this to PC-relative
 * addressing -- (d16,PC) is a 16-bit displacement on this -m68000
 * target, and elf2hunk doesn't support R_68K_PC16 relocations at all
 * (confirmed empirically during Phase 0 bring-up).
 */

	.section .text
	.balign 2

	.globl  NI_GetLibraryVersion
	.globl  NI_BeginInstall
	.globl  NI_CommitInstall
	.globl  NI_AbortInstall
	.globl  NI_RecordDir
	.globl  NI_RecordFile
	.globl  NI_RecordAssign
	.globl  NI_MarkIncompleteTracking
	.globl  NI_RecordTooltypeEdit
	.globl  NI_RecordStartupDiff
	.globl  NI_OpenPackageList
	.globl  NI_NextPackageName
	.globl  NI_ClosePackageList
	.globl  NI_GetPackageInfo
	.globl  NI_OpenPackageFiles
	.globl  NI_NextPackageFile
	.globl  NI_ClosePackageFiles
	.globl  NI_GetFileRefCount
	.globl  NI_IsFileReferenced
	.globl  NI_RebuildIndex
	.globl  NI_UninstallPackage
	.globl  NI_OpenIncompleteList
	.globl  NI_NextIncomplete
	.globl  NI_CloseIncompleteList
	.globl  NI_RollbackAbortedInstall
	.globl  NI_RollbackIncompleteByName

NI_GetLibraryVersion:                /* LVO -30, () */
	movem.l d1/a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -30(a6)
	movem.l (sp)+,d1/a6
	rts

NI_BeginInstall:                     /* LVO -36, (pkgName, pkgVersion, scriptPath) */
	move.l  a2,-(sp)             /* a2 is callee-saved per this target's ABI -- must preserve the caller's value, not just clobber it as scratch (see niapi_stubs.s header comment update) */
	movea.l 8(sp),a0
	movea.l 12(sp),a1
	movea.l 16(sp),a2
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -36(a6)
	move.l  (sp)+,a6
	move.l  (sp)+,a2
	rts

NI_CommitInstall:                    /* LVO -42, (session) */
	movea.l 4(sp),a0
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -42(a6)
	move.l  (sp)+,a6
	rts

NI_AbortInstall:                     /* LVO -48, (session) */
	movea.l 4(sp),a0
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -48(a6)
	move.l  (sp)+,a6
	rts

NI_RecordDir:                        /* LVO -54, (session, path) */
	movea.l 4(sp),a0
	movea.l 8(sp),a1
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -54(a6)
	move.l  (sp)+,a6
	rts

NI_RecordFile:                       /* LVO -60, (session, path, flags, size, checksum) */
	move.l  d2,-(sp)             /* d2 is callee-saved -- see NI_BeginInstall's comment above */
	movea.l 8(sp),a0
	movea.l 12(sp),a1
	move.l  16(sp),d0
	move.l  20(sp),d1
	move.l  24(sp),d2
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -60(a6)
	move.l  (sp)+,a6
	move.l  (sp)+,d2
	rts

NI_RecordAssign:                     /* LVO -66, (session, name, path) */
	move.l  a2,-(sp)             /* a2 is callee-saved -- see NI_BeginInstall's comment above */
	movea.l 8(sp),a0
	movea.l 12(sp),a1
	movea.l 16(sp),a2
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -66(a6)
	move.l  (sp)+,a6
	move.l  (sp)+,a2
	rts

NI_MarkIncompleteTracking:           /* LVO -72, (session, reason) */
	movea.l 4(sp),a0
	movea.l 8(sp),a1
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -72(a6)
	move.l  (sp)+,a6
	rts

NI_RecordTooltypeEdit:               /* LVO -78, (session, iconPath, beforeTags, afterTags -- afterTags rides in d0, see niapi.h's EXCEPTION note) */
	move.l  a2,-(sp)             /* a2 is callee-saved -- see NI_BeginInstall's comment above */
	movea.l 8(sp),a0
	movea.l 12(sp),a1
	movea.l 16(sp),a2
	move.l  20(sp),d0
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -78(a6)
	move.l  (sp)+,a6
	move.l  (sp)+,a2
	rts

NI_RecordStartupDiff:                /* LVO -84, (session, marker, blockText) */
	move.l  a2,-(sp)             /* a2 is callee-saved -- see NI_BeginInstall's comment above */
	movea.l 8(sp),a0
	movea.l 12(sp),a1
	movea.l 16(sp),a2
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -84(a6)
	move.l  (sp)+,a6
	move.l  (sp)+,a2
	rts

NI_OpenPackageList:                  /* LVO -90, () */
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -90(a6)
	move.l  (sp)+,a6
	rts

NI_NextPackageName:                  /* LVO -96, (iter) */
	movea.l 4(sp),a0
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -96(a6)
	move.l  (sp)+,a6
	rts

NI_ClosePackageList:                 /* LVO -102, (iter) */
	movea.l 4(sp),a0
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -102(a6)
	move.l  (sp)+,a6
	rts

NI_GetPackageInfo:                   /* LVO -108, (pkgName, out) */
	movea.l 4(sp),a0
	movea.l 8(sp),a1
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -108(a6)
	move.l  (sp)+,a6
	rts

NI_OpenPackageFiles:                 /* LVO -114, (pkgName) */
	movea.l 4(sp),a0
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -114(a6)
	move.l  (sp)+,a6
	rts

NI_NextPackageFile:                  /* LVO -120, (iter, out) */
	movea.l 4(sp),a0
	movea.l 8(sp),a1
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -120(a6)
	move.l  (sp)+,a6
	rts

NI_ClosePackageFiles:                /* LVO -126, (iter) */
	movea.l 4(sp),a0
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -126(a6)
	move.l  (sp)+,a6
	rts

NI_GetFileRefCount:                  /* LVO -132, (path) */
	movea.l 4(sp),a0
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -132(a6)
	move.l  (sp)+,a6
	rts

NI_IsFileReferenced:                 /* LVO -138, (path, excludingPkg) */
	movea.l 4(sp),a0
	movea.l 8(sp),a1
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -138(a6)
	move.l  (sp)+,a6
	rts

NI_RebuildIndex:                     /* LVO -144, () */
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -144(a6)
	move.l  (sp)+,a6
	rts

NI_UninstallPackage:                 /* LVO -150, (pkgName, flags, reportOut) */
	movea.l 4(sp),a0
	move.l  8(sp),d0
	movea.l 12(sp),a1
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -150(a6)
	move.l  (sp)+,a6
	rts

NI_OpenIncompleteList:               /* LVO -156, () */
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -156(a6)
	move.l  (sp)+,a6
	rts

NI_NextIncomplete:                   /* LVO -162, (iter, out) */
	movea.l 4(sp),a0
	movea.l 8(sp),a1
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -162(a6)
	move.l  (sp)+,a6
	rts

NI_CloseIncompleteList:              /* LVO -168, (iter) */
	movea.l 4(sp),a0
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -168(a6)
	move.l  (sp)+,a6
	rts

NI_RollbackAbortedInstall:           /* LVO -174, (session) */
	movea.l 4(sp),a0
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -174(a6)
	move.l  (sp)+,a6
	rts

NI_RollbackIncompleteByName:         /* LVO -180, (pkgName) */
	movea.l 4(sp),a0
	move.l  a6,-(sp)
	movea.l NewInstallBase,a6
	jsr     -180(a6)
	move.l  (sp)+,a6
	rts
