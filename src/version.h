#ifndef VERSION_H
#define VERSION_H

#define NEWINSTALL_VERSION  "V0.1"
#define NEWINSTALL_VERTITLE "NewInstall " NEWINSTALL_VERSION

/* Defined in build.c, recompiled on every build (see Makefile FORCE rule). */
extern const char NewInstall_BuildStamp[];

#endif /* VERSION_H */
