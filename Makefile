# NewInstall Makefile
# AmigaOS 3.1 (KS/WB 40.x) project using the Bartman/Abyss ELF toolchain
# (m68k-amiga-elf-gcc, VS Code "amiga-debug" extension), ELF + elf2hunk.
# Builds one file, out/NewInstall, from src/cli (script interpreter, window,
# commands) and src/lib (the package database).
#
# Override paths from the command line if needed, e.g.:
#   make BARTMAN=/path/to/bartman/bin/linux

BARTMAN ?= $(lastword $(sort $(wildcard $(HOME)/.vscode/extensions/bartmanabyss.amiga-debug-*/bin/linux)))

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
# whatever hunks come out.
PROGRAM_LDFLAGS = -Wl,--emit-relocs,--gc-sections,-Ttext=0,-Map=$(program).map

$(shell mkdir -p obj/lib obj/cli out)

lib_src_c     := $(wildcard src/lib/*.c)
lib_c_obj     := $(addprefix obj/lib/,$(patsubst src/lib/%.c,%.o,$(lib_src_c)))
cli_src_c     := $(wildcard src/cli/*.c)
cli_c_obj     := $(addprefix obj/cli/,$(patsubst src/cli/%.c,%.o,$(cli_src_c)))
support_obj   := obj/cli/build.o obj/cli/gcc8_c_support.o obj/cli/gcc8_a_support.o
all_obj       := $(cli_c_obj) $(lib_c_obj) $(support_obj)

# Kickstart ROM for the fs-uae test boots; override with make KICKSTART=...
KICKSTART ?= $(HOME)/amiga/roms/kick31.rom

.PHONY: all clean test-boot deploy

all: $(program)

# Full-OS integration test: boots the frozen WB3.1+SetPatch baseline
# (baseline/, copied from BartTemp -- see README.md) as DH0 under fs-uae,
# with this project directory mounted as a second volume (NewInstall:) so
# the freshly built out/NewInstall is visible with no deploy step. Distinct from the
# F5 debug launch (.vscode/launch.json), which boots the bare Kickstart
# ROM and skips Workbench/SetPatch entirely.
# --- Amiberry test disk -----------------------------------------------------
# Config "Dev - Install.uae": DH0: = $(TESTDISK) (a fresh WB3.1 install),
# DH1: = out/, Amiga: = a share with Amiga software.  C:installer on the disk is this
# build (so archive icons launch it).
TESTDISK ?= $(HOME)/Amiberry/HardDrives/WB31-Install

deploy: $(program)
	cp $(program) $(TESTDISK)/C/installer
	@echo "deployed to $(TESTDISK)"

test-boot: $(program)
	fs-uae test/wb31-boot.fs-uae --kickstart_file="$(KICKSTART)" \
		--hard_drive_0="$(CURDIR)/baseline" --hard_drive_1="$(CURDIR)"

$(program): $(program).elf
	$(info Elf2Hunk $@)
	@$(ELF2HUNK) $(program).elf $(program)
	@cp $(program) $(program).exe

$(program).elf: $(all_obj)
	$(info Linking $@)
	@$(CC) $(CCFLAGS) $(PROGRAM_LDFLAGS) $(all_obj) -o $@
	@$(OBJDUMP) --disassemble --no-show-raw-ins \
	    --visualize-jumps -S $@ >$(program).s

clean:
	$(info Cleaning...)
	@find obj out -mindepth 1 -maxdepth 1 -type f -delete 2>/dev/null || true
	@find obj -mindepth 2 -type f -delete 2>/dev/null || true

-include $(all_obj:.o=.d)

$(lib_c_obj) : obj/lib/%.o : src/lib/%.c
	$(info Compiling $<)
	@$(CC) $(CCFLAGS) -c -o $@ $<

$(cli_c_obj) : obj/cli/%.o : src/cli/%.c
	$(info Compiling $<)
	@$(CC) $(CCFLAGS) -c -o $@ $<

# build.c/.o embed __DATE__/__TIME__ -- force-rebuild every invocation so
# the stamp matches the current build (same pattern as DiskPart's Makefile).
obj/cli/build.o: src/build.c FORCE
	$(info Compiling $<)
	@$(CC) $(CCFLAGS) -c -o $@ $<
FORCE:

obj/cli/gcc8_c_support.o : support/gcc8_c_support.c
	$(info Compiling $<)
	@$(CC) $(CCFLAGS) -c -o $@ $<

obj/cli/gcc8_a_support.o : support/gcc8_a_support.s
	$(info Assembling $<)
	@$(AS) $(ASFLAGS) --MD obj/cli/gcc8_a_support.d -o $@ $<
