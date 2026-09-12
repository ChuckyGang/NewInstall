/* Build stamp for newinstall.library itself - force-recompiled on every
 * link (Makefile FORCE rule) so __DATE__/__TIME__ track the build.  Folded
 * into lib_IdString at InitLib so the CLI can print the LOADED library's
 * build date and confirm a fresh library actually took effect after reboot. */

const char NewInstallLib_BuildStamp[] = __DATE__ " " __TIME__;
