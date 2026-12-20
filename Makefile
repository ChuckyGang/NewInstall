# NewInstall Makefile
# AmigaOS 3.1 (KS/WB 40.x) project using the Bartman/Abyss ELF toolchain
# (m68k-amiga-elf-gcc, VS Code "amiga-debug" extension), ELF + elf2hunk.
# Builds two products: out/newinstall.library (all package-tracking logic)
# and out/NewInstall (thin CLI client -- script interpreter + LIST/INFO/
# UNINSTALL/VERIFY, added in later phases).
#
# Override paths from the command line if needed, e.g.:
#   make BARTMAN=/path/to/bartman/bin/linux

BARTMAN ?= $(lastword $(sort $(wildcard $(HOME)/.vscode/extensions/bartmanabyss.amiga-debug-*/bin/linux)))

library = out/newinstall.library
program = out/NewInstall

CC       := $(BARTMAN)/opt/bin/m68k-amiga-elf-gcc
AS       := $(BARTMAN)/opt/bin/m68k-amiga-elf-as
OBJDUMP  := $(BARTMAN)/opt/bin/m68k-amiga-elf-objdump
ELF2HUNK := $(BARTMAN)/elf2hunk
SDKDIR   := $(BARTMAN)/opt/m68k-amiga-elf/sys-include

CCFLAGS = -g -MP -MMD -m68000 -O2 -nostdlib \
          -Wextra -Wno-unused-function -Wno-volatile-register-var \
          -Wno-int-conversion -Wno-incompatible-pointer-types \
          -DNO_INLINE_STDARG \
          -fomit-frame-pointer -fno-tree-loop-distribute-patterns -fno-builtin \
          -fno-exceptions -ffunction-sections -fdata-sections \
          -Isrc -I$(SDKDIR)

ASFLAGS = -mcpu=68000 -g --register-prefix-optional -I$(SDKDIR)

# Plain -nostdlib link, no custom linker script: elf2hunk just packages
# whatever hunks come out. --gc-sections is safe for the CLI (it has a
# real entry point, _start, everything unreachable from it is genuinely
# dead), but the library has no entry point at all -- its Resident tag
# (support/liblib_a_support.s) is found by exec scanning the loaded file
# for RTC_MATCHWORD, not by any code reference, so gc-sections would see
# it as unreachable and strip it. --undefined=RomTag forces the linker to
# treat it as a GC root and keep it.
PROGRAM_LDFLAGS = -Wl,--emit-relocs,--gc-sections,-Ttext=0,-Map=$(program).map
LIBRARY_LDFLAGS = -Wl,--emit-relocs,--gc-sections,--undefined=RomTag,-Ttext=0,-Map=$(library).map

$(shell mkdir -p obj/lib obj/cli out)

# --- library: out/newinstall.library ---------------------------------
# liblib_a_support.o listed first: its .text (the Resident tag) must land
# at the start of the linked binary, the conventional place exec's loader
# scan expects to find it quickly. lib_c_obj (compiled via the generic
# src/lib/%.c pattern rule below) and lib_support_obj (each with its own
# explicit rule, different source dirs/extensions) are kept separate so
# the pattern rule below doesn't misfire on the support objects.
lib_src_c     := $(wildcard src/lib/*.c)
lib_c_obj     := $(addprefix obj/lib/,$(patsubst src/lib/%.c,%.o,$(lib_src_c)))
lib_obj       := obj/lib/liblib_a_support.o $(lib_c_obj) obj/lib/liblib_c_support.o obj/lib/gcc8_a_support.o

# --- CLI: out/NewInstall -----------------------------------------------
# Same split: cli_c_obj via the generic pattern rule, cli_support_obj via
# explicit rules.
cli_src_c     := $(wildcard src/cli/*.c)
cli_c_obj     := $(addprefix obj/cli/,$(patsubst src/cli/%.c,%.o,$(cli_src_c)))
cli_support_obj := obj/cli/niapi_stubs.o obj/cli/build.o obj/cli/gcc8_c_support.o obj/cli/gcc8_a_support.o
cli_obj       := $(cli_c_obj) $(cli_support_obj)

# Kickstart ROM for the fs-uae test boots; override with make KICKSTART=...
KICKSTART ?= $(HOME)/amiga/roms/kick31.rom

.PHONY: all clean test-boot deploy

all: $(library) $(program)

# Full-OS integration test: boots the frozen WB3.1+SetPatch baseline
# (baseline/, copied from BartTemp -- see README.md) as DH0 under fs-uae,
# with this project directory mounted as a second volume (NewInstall:) so
# the freshly built out/NewInstall and out/newinstall.library are visible
# with no deploy step (User-Startup still Copy's the library into LIBS:,
# since OpenLibrary() doesn't search arbitrary mounts). Distinct from the
# F5 debug launch (.vscode/launch.json), which boots the bare Kickstart
# ROM and skips Workbench/SetPatch entirely.
# --- Amiberry test disk -----------------------------------------------------
# Config "Dev - Install.uae": DH0: = $(TESTDISK) (a fresh WB3.1 install),
# DH1: = out/, Amiga: = a share with Amiga software.  C:installer on the disk is this
# build's CLI (so archive icons launch it); the library goes to LIBS: and
# needs a reboot to be picked up (resident library).
TESTDISK ?= $(HOME)/Amiberry/HardDrives/WB31-Install

deploy: $(library) $(program)
	cp $(library) $(TESTDISK)/Libs/NewInstall.library
	cp $(program) $(TESTDISK)/C/installer
	@echo "deployed to $(TESTDISK) - reboot Amiberry if the library changed"

test-boot: $(library) $(program)
	fs-uae test/wb31-boot.fs-uae --kickstart_file="$(KICKSTART)" \
		--hard_drive_0="$(CURDIR)/baseline" --hard_drive_1="$(CURDIR)"

$(library): $(library).elf
	$(info Elf2Hunk $@)
	@$(ELF2HUNK) $(library).elf $(library)

$(library).elf: $(lib_obj)
	$(info Linking $@)
	@$(CC) $(CCFLAGS) $(LIBRARY_LDFLAGS) $(lib_obj) -o $@
	@$(OBJDUMP) --disassemble --no-show-raw-ins \
	    --visualize-jumps -S $@ >$(library).s

$(program): $(program).elf
	$(info Elf2Hunk $@)
	@$(ELF2HUNK) $(program).elf $(program)
	@cp $(program) $(program).exe

$(program).elf: $(cli_obj)
	$(info Linking $@)
	@$(CC) $(CCFLAGS) $(PROGRAM_LDFLAGS) $(cli_obj) -o $@
	@$(OBJDUMP) --disassemble --no-show-raw-ins \
	    --visualize-jumps -S $@ >$(program).s

clean:
	$(info Cleaning...)
	@find obj out -mindepth 1 -maxdepth 1 -type f -delete 2>/dev/null || true
	@find obj -mindepth 2 -type f -delete 2>/dev/null || true

-include $(lib_obj:.o=.d)
-include $(cli_obj:.o=.d)

$(lib_c_obj) : obj/lib/%.o : src/lib/%.c
	$(info Compiling $<)
	@$(CC) $(CCFLAGS) -c -o $@ $<

obj/lib/liblib_a_support.o : support/liblib_a_support.s
	$(info Assembling $<)
	@$(AS) $(ASFLAGS) --MD obj/lib/liblib_a_support.d -o $@ $<

obj/lib/liblib_c_support.o : support/liblib_c_support.c
	$(info Compiling $<)
	@$(CC) $(CCFLAGS) -c -o $@ $<

$(cli_c_obj) : obj/cli/%.o : src/cli/%.c
	$(info Compiling $<)
	@$(CC) $(CCFLAGS) -c -o $@ $<

obj/cli/niapi_stubs.o : src/cli/niapi_stubs.s
	$(info Assembling $<)
	@$(AS) $(ASFLAGS) --MD obj/cli/niapi_stubs.d -o $@ $<

# build.c/.o embed __DATE__/__TIME__ -- force-rebuild every invocation so
# the stamp matches the current build (same pattern as DiskPart's Makefile).
# libbuild.o embeds __DATE__/__TIME__ for newinstall.library; add FORCE as a
# prerequisite (no recipe) so the src/lib/%.c pattern rule still builds it but
# it is rebuilt on every link, same intent as build.o below.
obj/lib/libbuild.o: FORCE

obj/cli/build.o: src/build.c FORCE
	$(info Compiling $<)
	@$(CC) $(CCFLAGS) -c -o $@ $<
FORCE:

obj/cli/gcc8_c_support.o : support/gcc8_c_support.c
	$(info Compiling $<)
	@$(CC) $(CCFLAGS) -c -o $@ $<

obj/lib/gcc8_a_support.o : support/gcc8_a_support.s
	$(info Assembling $<)
	@$(AS) $(ASFLAGS) --MD obj/lib/gcc8_a_support.d -o $@ $<

obj/cli/gcc8_a_support.o : support/gcc8_a_support.s
	$(info Assembling $<)
	@$(AS) $(ASFLAGS) --MD obj/cli/gcc8_a_support.d -o $@ $<
