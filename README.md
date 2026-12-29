# NewInstall

## Download

**[Latest build](https://github.com/ChuckyGang/NewInstall)** — including the executable and library. Click **Releases** on that page, then **Assets**, to see the downloadable files.

---

A from-scratch, script-compatible replacement for AmigaOS's classic
`Installer` (`C:Installer`). Existing Installer-language scripts (the
LISP-like `(copyfiles ...)`/`(copylib ...)`/etc. language bundled in most
Aminet-era software archives) run unmodified, but every file/dir/
tooltype-edit/assign/startup-sequence-change a script makes is recorded in
a persistent package database — so software can be listed and cleanly
uninstalled later, with shared files (e.g. a `.library` two packages both
depend on) only removed once the last package referencing them is gone.

Two build products:
- **`newinstall.library`** — all tracking/manifest/uninstall logic. A real
  AmigaOS shared library, so other software (a future GUI, third-party
  installers) can `OpenLibrary("newinstall.library", 0)` and use the same
  API this project's own CLI uses. See `src/lib/niapi.h`.
- **`NewInstall`** — the CLI: runs Installer-language scripts and (as
  later phases land) `LIST`/`INFO`/`UNINSTALL`/`VERIFY`. A thin client of
  the library — no tracking logic of its own.

Minimum target: AmigaOS/Kickstart 3.1, stock libraries only (exec, dos,
utility, intuition, icon, asl, gadtools — no third-party dependencies
like reqtools). Built with the Bartman/Abyss ELF toolchain
(`m68k-amiga-elf-gcc`, `-nostdlib`, ELF + elf2hunk), same as
[BartTemp](../BartTemp), the template this project was bootstrapped from.

> *"Vibecoded software might be argued with, but this is an experiment in what AI-assisted development can produce when given a clear goal and a demanding user."*

**Director:** John Hertell — john(at)hertell.nu
**Code:** Claude Code (Anthropic)

---

## Usage

```
NewInstall                                 window with the installed software
NewInstall ?                               about, and all arguments
NewInstall <script>                        run an Installer-language script
NewInstall LIST                            table of installed packages
NewInstall INFO <package>                  full manifest dump for one package
NewInstall UNINSTALL <package> [FORCE] [PRETEND]
                                          (also reverts + clears an aborted install's record)
NewInstall VERIFY [REBUILDINDEX]           flag interrupted installs, rebuild the file index
NewInstall VERSION
```

The icon `icons/Installed Software.info` opens a list of the software
NewInstall has installed, with an **Info...** and an **Uninstall...** button.
Copy it wherever you like; it needs NewInstall as `C:Installer`. NewInstall
started without a script, from Workbench or a Shell, shows the same list.

`<script>` is a real Installer-language script — the same LISP-like
`(copyfiles ...)`/`(copylib ...)`/`(tooltype ...)`/`(startup ...)`/etc.
language Aminet-era archives ship, interpreted from scratch by this
project's own parser (`src/cli/`), not adapted from any other Installer
implementation. See `docs/NIAPI.md` if you're calling the library
directly instead of going through the script language.

An installation runs in one window that is laid out like the one of the
original Installer: the same pages, buttons, questions and progress
display, in the screen's own font. The arguments and tooltypes of the
original work too (`APPNAME`, `MINUSER`, `DEFUSER`, `NOPRETEND`,
`NOPRINT`, `NOLOG` ...). If the window cannot be opened, plain
requesters and the Shell are used instead.

`UNINSTALL FORCE` also deletes files whose on-disk content no longer
matches what was recorded at install time (normally left in place and
reported as "modified", so a hand-edited config file isn't silently
thrown away). `PRETEND` reports what would happen without changing
anything.

Uninstalling removes the drawers that the installation made, once they are
empty, together with their icons. If an assign still points to such a drawer,
the drawer is taken out of that assign first.

## Build

```
make
```
Output: `out/newinstall.library`, `out/NewInstall` (+ `.exe` copy, `.elf`,
`.map`, `.s` disassembly for each).

Override the toolchain path if the extension version differs:
```
make BARTMAN=/path/to/amiga-debug-x.y.z/bin/linux
```

## Debug

Same two-path pattern as BartTemp:

- **Fast debug loop (F5)** — VS Code + amiga-debug extension, "Amiga 1200"
  launch config. Boots Bartman's minimal template disk, not a real
  Startup-Sequence — `src/cli/main.c` calls `SetPatch QUIET`
  unconditionally at the top of `main()` for this reason. Only debugs the
  CLI (`out/NewInstall`); the library isn't a launchable target on its
  own since it only runs when `OpenLibrary()`'d — debug it by debugging
  whatever opens it.
- **Full-OS integration test** (`make test-boot`) — boots `baseline/` (a
  frozen WB3.1 + SetPatch snapshot, copied from BartTemp's) as DH0 under
  `fs-uae`, this project directory mounted as `NewInstall:`.
  `baseline/S/User-Startup` copies the freshly built
  `out/newinstall.library` into `LIBS:` (OpenLibrary() doesn't search
  arbitrary mounts) and then runs `NewInstall:out/NewInstall.exe VERSION`
  from CLI before `LoadWB`.

## Layout

```
src/lib/    newinstall.library -- all tracking logic lives here
src/cli/    NewInstall CLI -- thin client, calls src/lib/niapi.h only
            (ui.c is the installation window)
support/    CRT0/libc stand-ins + the library's romtag/jump-table asm
docs/       MANIFEST-FORMAT.md (on-disk format), NIAPI.md (library API)
test/       fs-uae boot config, hand-written sample manifests/scripts
```

---

## A Note on Vibecoding

This project was developed through AI-assisted ("vibecoded") collaboration — the architecture, decisions, and direction came from a human; the implementation was written by an AI. Whether that makes the software more or less trustworthy is a fair question. The answer offered here is: judge it by what it does, read the source if you want, and test it thoroughly against your own real-world install scripts before trusting it with anything important.

---

## License

MIT License

Copyright (c) 2026 John Hertell

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
