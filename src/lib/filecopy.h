#ifndef FILECOPY_H
#define FILECOPY_H

#include <exec/types.h>

/* Gives dst the protection bits, the comment and the date of src.  The
 * archive bit is only kept on request: Installer 43.3 clears it in a copy. */
VOID FC_CopyAttributes(STRPTR src, STRPTR dst, BOOL keepArchive);

/* Copies a file with all its attributes; on failure dst does not exist. */
BOOL FC_CopyFile(STRPTR src, STRPTR dst);

/* Moves a file, also to another volume.  dst must not exist. */
/* Size and checksum as recorded for an installed file. */
BOOL FC_Checksum(STRPTR path, ULONG *size, ULONG *sum);
BOOL FC_MoveFile(STRPTR src, STRPTR dst);

#endif /* FILECOPY_H */
