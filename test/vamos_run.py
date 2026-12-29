#!/usr/bin/env python3
"""NewInstall regression harness under vamos (no emulator window needed).

Builds a throw-away SYS: from test/../baseline (frozen WB3.1 snapshot) plus
the freshly built out/NewInstall, then runs every
test/scripts/*.install through the real m68k binary under vamos, which
auto-acknowledges EasyRequest() dialogs (askbool/askchoice fall back to the
popup path because no custom GUI window can open).  Checks:

  * exit status 0, no interpreter error lines, no vamos CPU faults
  * every "; expect <N>" / '; expect "text"' marker in the script appears
    as an output line, in order
  * the package shows up in LIST and UNINSTALL removes what was created
    (phase4: the startup block is inserted exactly once)

Known vamos (amitools 0.8) gaps met so far: dos.library Info() and the
AssignLock() path crash inside vamos itself (a Python AttributeError /
TypeError, not an Amiga error).  The AssignLock one is a two-line fix in
amitools/vamos/lib/dos/DosList.py (create_assign: clear_assign -> del_assign,
add_assign(name, [path]) -> add_assign(name + ":" + path)); the phase3 lines
using getdiskspace/makeassign are commented out in the vamos copy below.

Usage:
  python3 test/vamos_run.py                 # phase scripts
  python3 test/vamos_run.py --corpus A B..  # also run real Installer scripts
                                            # (paths under /mnt/share/Amiga/Install)
  python3 test/vamos_run.py --keep          # leave test/vamos_sys behind
"""
import os, re, shutil, subprocess, sys, glob

HERE  = os.path.dirname(os.path.abspath(__file__))
ROOT  = os.path.dirname(HERE)
SYS   = os.environ.get("NI_VAMOS_SYS", os.path.join(HERE, "vamos_sys"))
BASE  = os.path.join(ROOT, "baseline")
AMIGA = "/mnt/share/Amiga"
# 68020 (scripts refuse to install on a plain 68000) and 32 MB: real
# installers AllocMem() several hundred KB at once, more than vamos' default
VAMOS = ["vamos", "-q", "-C", "68020", "-m", "32768", "-H", "disable", "-O", "locale.library=mode:off",
         "-V", f"sys:{SYS}", "-V", f"ram:{SYS}/ram", "-V", f"Work:{SYS}/Work", "-V", f"Amiga:{AMIGA}",
         "-a", "LIBS:sys:Libs", "-a", "S:sys:S", "-a", "C:sys:C", "-a", "PROGDIR:sys:C",
         "-a", "DEVS:sys:Devs", "-a", "L:sys:L", "-a", "FONTS:sys:Fonts", "-a", "LOCALE:sys:Locale",
         "-a", "T:sys:T", "-a", "ENVARC:sys:Prefs/Env-Archive", "-a", "ENV:sys:Prefs/Env-Archive"]
FAIL_PAT = re.compile(r"-FAIL|TIMEOUT|Unknown primitive|Cannot open|Parse error|Script error|"
                      r"Illegal|invalid memory|Guru|access violation|Traceback", re.I)

def fresh_sys():
    shutil.rmtree(SYS, ignore_errors=True)
    shutil.copytree(BASE, SYS)
    os.makedirs(os.path.join(SYS, "Libs"), exist_ok=True)
    os.makedirs(os.path.join(SYS, "C"), exist_ok=True)
    shutil.copy(os.path.join(ROOT, "out", "NewInstall"), os.path.join(SYS, "C"))
    shutil.copy(os.path.join(ROOT, "out", "NewInstall"), os.path.join(SYS, "NewInstall"))
    os.makedirs(os.path.join(SYS, "ram"), exist_ok=True)
    os.makedirs(os.path.join(SYS, "Work"), exist_ok=True)   # many scripts default to Work:
    # one directory per script: NewInstall names a package after the
    # script's containing directory (real archives ship a generic
    # "Install"), so siblings in one dir would collide into one package
    for f in glob.glob(os.path.join(HERE, "scripts", "*.install")):
        name = os.path.splitext(os.path.basename(f))[0]
        d = os.path.join(SYS, "scripts", name)
        os.makedirs(d, exist_ok=True)
        text = open(f, encoding="latin-1").read()
        # vamos' dos.library has holes that abort the whole script with a
        # Python AttributeError: Info() (getdiskspace) and AssignLock()
        # (makeassign).  Those lines are commented out in the vamos copy
        # only - they still run in Amiberry/fs-uae.
        text = re.sub(r"^([ \t]*\((?:message \(getdiskspace|makeassign|message \(getassign) .*)$",
                      r"; [vamos: dos call unimplemented] \1", text, flags=re.M)
        open(os.path.join(d, os.path.basename(f)), "w", encoding="latin-1").write(text)

def run(args, cwd=SYS, timeout=300):
    # askoptions/askstring/asknumber fall back to console prompts under
    # vamos (no custom GUI) and read stdin: a stream of Enters = defaults
    r = subprocess.run(VAMOS + ["C/NewInstall"] + args, cwd=cwd, input="\n" * 200,
                       capture_output=True, text=True, encoding="latin-1", timeout=timeout)
    lines = [l for l in (r.stdout + r.stderr).splitlines()]
    # vamos prints auto-acknowledged requesters as "ERROR: -----> EasyRequest"
    lines = [l for l in lines if "-----> EasyRequest" not in l]
    return r.returncode, lines

def expects(script_path):
    out = []
    for l in open(script_path, encoding="latin-1"):
        m = re.search(r";\s*expect\s+(\"[^\"]*\"|-?\d+)(?!\d)", l)
        if m:
            v = m.group(1).strip('"')
            out.append(v)
    return out

def check_expects(exp, lines):
    """each expected value must appear as a whole output line, in order"""
    i, missing = 0, []
    for e in exp:
        while i < len(lines) and lines[i].strip() != e:
            i += 1
        if i == len(lines):
            missing.append(e)
        else:
            i += 1
    return missing

def pkg_names(list_lines):
    names = []
    for l in list_lines:
        if (l.startswith("NAME") or l.startswith("NewInstall") or not l.strip()
                or l.startswith("No packages") or "INTERRUPTED]" in l): continue
        names.append(l.split()[0])
    return names

def clear_records():
    """drop leftover .partial/.aborted records between corpus scripts so one
    script's crash does not colour the next one's LIST"""
    d = os.path.join(SYS, "S", "NewInstall", "packages")
    if os.path.isdir(d):
        for f in os.listdir(d):
            if f.endswith(".partial") or f.endswith(".aborted"):
                os.remove(os.path.join(d, f))

def main():
    keep = "--keep" in sys.argv
    corpus = []
    if "--corpus" in sys.argv:
        corpus = sys.argv[sys.argv.index("--corpus") + 1:]
        corpus = [c for c in corpus if not c.startswith("--")]
    fresh_sys()
    results = []

    scripts = sorted(glob.glob(os.path.join(HERE, "scripts", "*.install")))
    for sp in scripts:
        name = os.path.basename(sp)
        rc, lines = run([f"sys:scripts/{os.path.splitext(name)[0]}/{name}"])
        errs = [l for l in lines if FAIL_PAT.search(l)]
        if any("AttributeError" in l or "vamos failed" in l for l in lines):
            errs = ["VAMOS-LIMIT: vamos itself crashed (see --verbose); not a NewInstall failure"] + \
                   [l for l in errs if "Traceback" not in l and "rc=" not in l]
        # phase3 deliberately provokes one trapped copy failure; the message
        # "Cannot open ..." there is expected -- only count it when it is
        # not followed by "after trap"
        if name.startswith("phase3") and any("after trap" in l for l in lines):
            errs = [e for e in errs if "Cannot open" not in e]
        missing = check_expects(expects(sp), lines)
        if rc != 0 and not name.startswith("phase10_abort"): errs.append(f"rc={rc}")
        results.append((name, errs, missing, lines))

    # phase4: startup block must be present exactly once after the double run
    us = os.path.join(SYS, "S", "User-Startup")
    if os.path.exists(us):
        n = open(us, encoding="latin-1").read().count("Assign PHASE4TEST:")
        if n != 1:
            results.append(("phase4 startup idempotence", [f"'Assign PHASE4TEST:' appears {n}x in S:User-Startup"], [], []))
    else:
        results.append(("phase4 startup idempotence", ["S:User-Startup not created"], [], []))

    # aborted install (phase10): either rolled back on the spot, or kept
    # and flagged - in which case UNINSTALL must be able to clear it
    rc, lines = run(["LIST"])
    flagged = any("INTERRUPTED] phase10_abort" in l for l in lines)
    errs = []
    if flagged:
        rc, ul = run(["UNINSTALL", "phase10_abort"])
        if rc != 0 or any("Failed" in l or re.search(r"Errors: [1-9]", l) for l in ul):
            errs.append("UNINSTALL of the aborted record failed: " + " | ".join(ul[-3:]))
        rc, l2 = run(["LIST"])
        if any("phase10_abort" in l for l in l2):
            errs.append("aborted record still listed after UNINSTALL")
    if os.path.exists(os.path.join(SYS, "AbortTest")):
        errs.append("SYS:AbortTest still exists after abort" + (" + UNINSTALL" if flagged else " (rollback)"))
    results.append((f"abort handling ({'kept, then UNINSTALL' if flagged else 'rolled back'})", errs, [], lines))

    # an aborted install whose user said "No" to the rollback leaves a
    # "<pkg>.manifest.aborted" record with live entries; UNINSTALL must
    # revert those and clear the record.  vamos always answers "Yes" to
    # the requester, so synthesize that record directly.
    if True:
        d = os.path.join(SYS, "KeptAbort"); os.makedirs(d, exist_ok=True)
        open(os.path.join(d, "kept.txt"), "w").write("kept after abort")
        rec = ("PACKAGE=keptabort\nVERSION=\nINSTALLED=2026-09-12 12:00:00\nSCRIPT=sys:none\n"
               "INSTALLEDFROM=sys:\nTRACKING=COMPLETE\nNOTES=\n\n"
               "ENTRY TYPE=DIR PATH=\"SYS:KeptAbort\"\n"
               "ENTRY TYPE=FILE PATH=\"SYS:KeptAbort/kept.txt\" SHARED=NO SIZE=0 CHECKSUM=00000000\n"
               "END\n")
        os.makedirs(os.path.join(SYS, "S", "NewInstall", "packages"), exist_ok=True)
        open(os.path.join(SYS, "S", "NewInstall", "packages", "keptabort.manifest.aborted"), "w").write(rec)
        errs = []
        rc, l1 = run(["LIST"])
        if not any("INTERRUPTED] keptabort" in l for l in l1):
            errs.append("LIST does not flag the aborted record")
        rc, ul = run(["UNINSTALL", "keptabort"])
        if rc != 0 or any("Failed" in l or re.search(r"Errors: [1-9]", l) for l in ul):
            errs.append("UNINSTALL keptabort: " + " | ".join(ul[-3:]))
        if os.path.exists(d):
            errs.append("SYS:KeptAbort still present after UNINSTALL")
        rc, l2 = run(["LIST"])
        if any("keptabort" in l for l in l2):
            errs.append("aborted record still listed after UNINSTALL")
        results.append(("UNINSTALL of a kept aborted record", errs, [], ul))

    # CREATEANSWER: record every ask* answer into an answer file
    if True:
        d = os.path.join(SYS, "rec"); os.makedirs(d, exist_ok=True)
        open(os.path.join(d, "Install"), "w").write(
            '(set a (askchoice (prompt "mode?") (choices "x" "y") (default 0)))\n'
            '(set b (askdir (prompt "where?") (default "SYS:App")))\n'
            '(makedir "SYS:RecTest")\n(complete)\n')
        errs = []
        rc, out = run(["CREATEANSWER", "sys:rec", "ram:rec.answers"])
        af = os.path.join(SYS, "ram", "rec.answers")
        if not os.path.exists(af):
            errs.append("answer file not created")
        else:
            txt = open(af, encoding="latin-1").read()
            if txt.count("ANSWER ") < 2:
                errs.append("expected >=2 ANSWER lines, got: " + repr(txt[:120]))
        run(["UNINSTALL", "rec"])
        results.append(("CREATEANSWER records answers", errs, [], out))

    # drawers: one that was there before is not ours to delete, not even when
    # it is empty; one that we made is, also after installing again.
    if True:
        d = os.path.join(SYS, "drw"); os.makedirs(d, exist_ok=True)
        os.makedirs(os.path.join(SYS, "WasThere", "Empty"), exist_ok=True)
        open(os.path.join(d, "a.txt"), "w").write("a")
        open(os.path.join(d, "Install"), "w").write(
            '(makedir "SYS:Ours")\n(makedir "SYS:WasThere")\n'
            '(copyfiles (source "a.txt") (dest "SYS:WasThere/Empty"))\n'
            '(copyfiles (source "a.txt") (dest "SYS:Ours/Sub"))\n(complete)\n')
        errs = []
        run(["sys:drw/Install"])
        run(["sys:drw/Install"])
        if not os.path.exists(os.path.join(SYS, "WasThere", "Empty", "a.txt")):
            errs.append("nothing was installed")
        rc, ll = run(["LIST"])
        for n in pkg_names(ll):
            if n in ("drw", "Install"):
                rc, out = run(["UNINSTALL", n])
        if not any("Errors: 0" in l for l in out):
            errs.append("UNINSTALL: " + " | ".join(out[-4:]))
        if not os.path.isdir(os.path.join(SYS, "WasThere", "Empty")):
            errs.append("an empty drawer that was there before was deleted")
        if os.path.exists(os.path.join(SYS, "WasThere", "Empty", "a.txt")):
            errs.append("a.txt still there")
        if os.path.exists(os.path.join(SYS, "Ours")):
            errs.append("SYS:Ours, made by the installation, was left behind")
        results.append(("only our own drawers are deleted", errs, [], out))

    # a big package with spaces in its name and in those of its startup lines,
    # and a file that another package has as well
    if True:
        d = os.path.join(SYS, "big"); os.makedirs(os.path.join(d, "many"), exist_ok=True)
        for i in range(700):
            open(os.path.join(d, "many", f"file{i}.txt"), "w").write(str(i))
        for f in ("both.library", "mine.library"):
            open(os.path.join(d, f), "w").write("x")
        us = os.path.join(SYS, "S", "User-Startup")
        old = open(us, encoding="latin-1").read() if os.path.exists(us) else ""
        long = "echo " + "long " * 100
        open(us, "w", encoding="latin-1").write(long + "\n" + old)
        was = open(us, encoding="latin-1").read()
        open(os.path.join(d, "Big"), "w").write(
            '(copyfiles (source "both.library") (dest "LIBS:"))\n'
            '(copyfiles (source "mine.library") (dest "LIBS:"))\n'
            '(copyfiles (source "many") (dest "SYS:BigOut") (all))\n'
            '(startup "Big" (command "echo one\\n"))\n'
            '(startup "Big ASL" (command "echo two\\n"))\n'
            '(set nam "Late")(startup (prompt "x") (nam) (command "echo three\\n"))\n(complete)\n')
        open(os.path.join(d, "Other"), "w").write(
            '(copyfiles (source "both.library") (dest "LIBS:"))\n(complete)\n')
        errs = []
        run(["SCRIPT", "sys:big/Big", "APPNAME", "Big Pack 1.0"])
        run(["SCRIPT", "sys:big/Other", "APPNAME", "Big"])
        now = open(us, encoding="latin-1").read()
        libs = os.path.join(SYS, "Libs") if os.path.isdir(os.path.join(SYS, "Libs")) else os.path.join(SYS, "libs")
        if not os.path.exists(os.path.join(SYS, "BigOut", "file699.txt")): errs.append("not everything was installed")
        if ";BEGIN Big ASL" not in now: errs.append("no startup lines")
        open(os.path.join(SYS, "BigOut.info"), "w").write("icon")   # not in the record
        rc, out = run(["UNINSTALL", "Big Pack 1.0"])
        if os.path.exists(os.path.join(SYS, "BigOut.info")): errs.append("the icon of the drawer was left behind")
        if not any("Errors: 0" in l for l in out): errs.append("UNINSTALL: " + " | ".join(out[-4:]))
        if os.path.exists(os.path.join(SYS, "BigOut")): errs.append("files were left behind")
        if open(us, encoding="latin-1").read() != was: errs.append("S:User-Startup is not what it was")
        if os.path.exists(os.path.join(libs, "mine.library")): errs.append("its own library was kept")
        if not os.path.exists(os.path.join(libs, "both.library")): errs.append("the library of another package was deleted")
        run(["UNINSTALL", "Big"])
        if os.path.exists(os.path.join(libs, "both.library")): errs.append("the last owner did not delete the library")
        results.append(("big package, names with spaces, shared file", errs, [], out))

    # trap, onerror, delete, rename, textfile; and uninstalling puts back what
    # was on the disk before, also after installing a second time
    if True:
        d = os.path.join(SYS, "eng"); os.makedirs(os.path.join(d, "dir", "sub"), exist_ok=True)
        w = os.path.join(SYS, "EngOut"); os.makedirs(w, exist_ok=True)
        put = lambda p, t: open(p, "w").write(t)
        put(os.path.join(d, "a"), "new"); put(os.path.join(d, "dir", "one"), "1")
        put(os.path.join(d, "dir", "two"), "2"); put(os.path.join(d, "dir", "sub", "three"), "3")
        before = {"a": "old a", "conf": "old conf", "was": "old was"}
        for n, t in before.items(): put(os.path.join(w, n), t)
        put(os.path.join(d, "Install"),
            '(set log "")\n(procedure OUT (set log (cat log "[" t "]")))\n'
            '(set t (trap 4 (copyfiles (source "nix") (dest "SYS:EngOut")) (set log "not skipped")))(OUT)\n'
            '(set t (trap 1 (set log (cat log "x"))))(OUT)\n'
            '(set t (trap 4 (trap 4 (makedir "SYS:EngOut/a")) (set log (cat log "y"))))(OUT)\n'
            '(copyfiles (source "a") (dest "SYS:EngOut"))\n'
            '(textfile (dest "SYS:EngOut/conf") (append "one" 2) (include "a") (append "end"))\n'
            '(set t (rename "SYS:EngOut/was" "SYS:EngOut/was.old"))(OUT)\n'
            '(set t (rename "SYS:EngOut/nix" "SYS:EngOut/x"))(OUT)\n'
            '(copyfiles (source "dir") (dest "SYS:EngOut/c") (choices "one" "sub"))\n'
            '(copyfiles (source "dir") (dest "SYS:EngOut/d") (all))\n'
            '(delete "SYS:EngOut/d" (all))\n(delete "SYS:EngOut/c/o#?")\n'
            '(foreach "dir" "#?" (set log (cat log @each-name ";")))\n'
            '(set log (cat log ("%s-%03ld-%lx-%4s|" "s" 7 255 "ab")))\n'
            '(textfile (dest "SYS:EngOut/log") (append log))\n(exit (quiet))\n')
        errs = []
        get = lambda n: open(os.path.join(w, n)).read() if os.path.exists(os.path.join(w, n)) else None
        for turn in ("first", "second"):
            rc, out = run(["sys:eng/Install"])
            want = "[4]x[0]y[0][-1][0]one;two;sub;s-007-FF-  ab|" if turn == "first" else None
            if want and get("log") != want: errs.append("results: " + repr(get("log")))
            if get("a") != "new" or get("conf") != "one2newend": errs.append(turn + ": files not written")
            if get("c/sub/three") != "3" or get("c/one") or get("d/one"): errs.append(turn + ": choices or delete")
        rc, out = run(["UNINSTALL", "eng"])
        if not any("Errors: 0" in l for l in out): errs.append("UNINSTALL: " + " | ".join(out[-4:]))
        now = {n: get(n) for n in os.listdir(w) if os.path.isfile(os.path.join(w, n))}
        if now != before: errs.append("not as before: " + repr(now))
        if os.path.isdir(os.path.join(w, "c")): errs.append("drawer c left behind")
        # an error that is not trapped: onerror, and everything is taken back
        put(os.path.join(d, "Fail"),
            '(onerror (textfile (dest "SYS:onerr") (append "1")) (run "C:NoSuch >NIL:"))\n'
            '(copyfiles (source "a") (dest "SYS:EngOut"))\n(copyfiles (source "nix") (dest "SYS:EngOut"))\n'
            '(textfile (dest "SYS:wenton") (append "1"))\n')
        rc, out = run(["sys:eng/Fail"])
        if os.path.exists(os.path.join(SYS, "wenton")): errs.append("went on after an error")
        if not any("rolled back" in l or "kept what" in l for l in out): errs.append("Fail: " + " | ".join(out[-4:]))
        if any("rolled back" in l for l in out) and get("a") != "old a": errs.append("the old file is not back")
        results.append(("errors, and putting back what was there", errs, [], out))

    # parameters in unusual places, copylib without a version, and what a
    # command that the script runs changes or leaves behind
    if True:
        d = os.path.join(SYS, "par"); os.makedirs(os.path.join(d, "dir", "sub"), exist_ok=True)
        put = lambda p, t: open(p, "w").write(t)
        put(os.path.join(d, "a"), "a"); put(os.path.join(d, "a.info"), "icon")
        put(os.path.join(d, "lib"), "x$VER: lib 1.2 (1.1.2026)"); put(os.path.join(d, "dir", "one"), "1")
        put(os.path.join(d, "dir", "sub", "two"), "2")
        # a library whose version is 0: not the same as one without a version
        L = lambda *n: b"".join(x.to_bytes(4, "big") for x in n)
        code = b"\x4a\xfc" + L(0, 40) + b"\x80\0\x09\0" + L(28, 28, 0) + b"\0\0" + b"zero\0\0\0\0" + b"\0" * 4
        code += b"\0" * (-len(code) % 4)
        open(os.path.join(d, "zero"), "wb").write(L(0x3f3, 0, 1, 0, 0, len(code) // 4, 0x3e9, len(code) // 4) + code + L(0x3f2))
        ss = os.path.join(SYS, "S", "Startup-Sequence")
        had = open(ss, encoding="latin-1").read() if os.path.exists(ss) else None
        put(ss, "old start\n")
        us_was = open(us, encoding="latin-1").read()
        lib = os.path.join(SYS, "Old.lib"); put(lib, "old lib")
        put(os.path.join(d, "Install"),
            '(set log "")\n(procedure P one two (set log (cat log one "," two ";")))\n(P "x" "y")(P "z")\n'
            '(makedir "SYS:ParOut")\n'
            '(copyfiles (source "a") (dest "SYS:ParOut/i1") (if 1 (infos)))\n'
            '(copyfiles (source "a") (dest "SYS:ParOut/i0") (if 0 (infos)))\n'
            '(copyfiles (source "a" (dest "SYS:ParOut/nest") (optional "nofail")))\n'
            '(copyfiles (source "a") (if 0 (dest "SYS:ParOut/no") (dest "SYS:ParOut/els")) ((infos) (newname "neu")))\n'
            '(copyfiles (source "a") (dest "SYS:ParOut") (newname "SYS:ParOut/abs"))\n'
            '(copyfiles (source "a") (dest "") (newname "rel"))\n'
            '(copylib (source "a") (dest "SYS:ParOut"))\n(copylib (source "lib") (dest "SYS:ParOut"))\n(copylib (source "zero") (dest "SYS:ParOut"))\n'
            '(run "C:Copy sys:par/dir SYS:ParOut/cmd ALL >NIL:")\n'
            '(run "C:Copy sys:par/a S:Startup-Sequence >NIL:")\n'
            '(startup "Par" (command "echo par"))\n(run "C:Copy SYS:S/User-Startup SYS:ParOut/us >NIL:")\n'
            '(run "C:Copy sys:par/a SYS:Old.lib >NIL:")\n(run "C:Copy sys:par/a SYS:New.lib >NIL:")\n'
            '(textfile (dest "SYS:ParOut/log") (append log))\n(exit (quiet))\n')
        errs = []
        rc, out = run(["sys:par/Install"])
        # both spellings are one drawer on the Amiga, not here
        w = next((os.path.join(SYS, n) for n in os.listdir(SYS) if n == "ParOut"), d)
        get = lambda n: open(os.path.join(w, n)).read() if os.path.exists(os.path.join(w, n)) else None
        if get("log") != "x,y;z,y;": errs.append("procedure parameters: " + repr(get("log")))
        for n, there in (("i1/a.info", 1), ("i0/a", 1), ("i0/a.info", 0), ("nest/a", 1), ("no", 0),
                         ("els/neu", 1), ("els/neu.info", 1), ("abs", 1), ("a", w == d), ("lib", 1), ("zero", 1)):
            if os.path.exists(os.path.join(w, n)) != bool(there): errs.append(n + (" missing" if there else " is there"))
        ran = open(lib).read() == "a"
        if not ran: errs.append("the commands did not run")
        rc, out = run(["UNINSTALL", "par"])
        if not any("Errors: 0" in l for l in out): errs.append("UNINSTALL: " + " | ".join(out[-4:]))
        if open(ss).read() != "old start\n": errs.append("the old Startup-Sequence is not back")
        if not os.path.exists(us) or open(us, encoding="latin-1").read() != us_was: errs.append("S:User-Startup is not what it was")
        if open(lib).read() != "old lib": errs.append("the file that a command overwrote is not back")
        if os.path.exists(os.path.join(SYS, "New.lib")): errs.append("New.lib left behind")
        if os.path.exists(os.path.join(w, "cmd")): errs.append("what a command unpacked was left behind")
        if os.path.exists(os.path.join(d, 'rel')): errs.append('a file copied to the current drawer was left behind')
        if had is not None: open(ss, "w", encoding="latin-1").write(had)
        results.append(("parameters, and what commands do", errs, [], out))

    # arguments: `?' and wrong ones show the usage and do nothing
    if True:
        errs = []
        good = "sys:scripts/" + "hello/hello.install"
        for args, want in ((["?"], None), (["sys:no-such-script"], "Cannot find script: sys:no-such-script"),
                           (["SCRIPT"], None), (["UNINSTALL"], None),
                           (["UNINSTALL", "MUI", "5.0"], "Wrong argument: 5.0"),
                           ([good, "NONSENSE"], "Wrong argument: NONSENSE")):
            rc, out = run(args)
            if "Usage:" not in out: errs.append(" ".join(args) + ": no usage")
            if want and want not in out: errs.append(" ".join(args) + ": not told what is wrong")
        rc, out = run(["SCRIPT=" + good, "APPNAME=Equals", "NOPRINT"])
        if "Usage:" in out or "Installing Equals..." not in out: errs.append("KEYWORD=value is not understood")
        rc, out = run(["scripts/hello/hello.install", "APPNAME", "Relative", "NOPRINT"])
        rec = os.path.join(SYS, "S", "NewInstall", "packages", "Relative.manifest")
        head = open(rec, encoding="latin-1").read().split("\n\n")[0].lower() if os.path.exists(rec) else ""
        if ":scripts/hello/hello.install" not in head or "installedfrom=\n" in head + "\n":
            errs.append("the record has no full path of the script: " + head.replace("\n", " "))
        rc, out = run(["LIST"])
        if not any(l.startswith("Relative ") and l.lower().endswith(":scripts/hello/hello.install") for l in out):
            errs.append("LIST does not say where it was installed from")
        results.append(("arguments", errs, [], out))

    # directory argument: installer given a DIRECTORY finds the install script
    # inside it (extensionless + looks-like-a-script), skipping decoys.
    if True:
        d = os.path.join(SYS, "arc")
        os.makedirs(d, exist_ok=True)
        open(os.path.join(d, "ReadMe"), "w").write("just a readme, no extension\n")
        open(os.path.join(d, "notes.txt"), "w").write("(has extension, ignore)\n")
        with open(os.path.join(d, "Installer433"), "wb") as x:
            x.write(b"\x00\x00\x03\xf3rest of an executable")   # AmigaDOS binary
        open(os.path.join(d, "Setup-Thing"), "w").write("; setup\n(makedir \"SYS:ArcDir\")\n(complete)\n")
        errs = []
        rc, out = run(["sys:arc"])
        if not any("Using install script:" in l and "Setup-Thing" in l for l in out):
            errs.append("did not pick Setup-Thing: " + " | ".join(out[-4:]))
        rc, ll = run(["LIST"])
        if not any(l.split()[0] == "arc" for l in ll if l.strip() and l[0] not in " N"):
            errs.append("package 'arc' not installed from the directory")
        run(["UNINSTALL", "arc"])
        results.append(("directory argument -> install script", errs, [], out))

    # package cycle
    rc, lines = run(["LIST"])
    names = pkg_names(lines)
    expected_pkgs = {os.path.splitext(os.path.basename(s))[0] for s in scripts} - {"phase10_abort"}
    missing_pkgs = sorted(p for p in expected_pkgs if p not in names)
    if missing_pkgs:
        results.append(("LIST", [f"packages not listed: {missing_pkgs}"], [], lines))
    rc, lines = run(["VERIFY"])
    if rc != 0 or any(FAIL_PAT.search(l) for l in lines):
        results.append(("VERIFY", [l for l in lines if FAIL_PAT.search(l)] or [f"rc={rc}"], [], lines))
    for p in sorted(expected_pkgs):
        rc, lines = run(["UNINSTALL", p])
        errs = [l for l in lines if FAIL_PAT.search(l) or re.search(r"Errors: [1-9]", l)]
        if rc != 0: errs.append(f"rc={rc}")
        if errs: results.append((f"UNINSTALL {p}", errs, [], lines))
    left = [d for d in os.listdir(SYS) if d.startswith("Phase") or d == "HelloWorld"]
    if left:
        results.append(("cleanup after uninstall", [f"still present in SYS: {left}"], [], []))

    # real scripts (smoke: runs to completion, package recorded, uninstalls)
    for c in corpus:
        full = c if c.startswith("/") else os.path.join(AMIGA, "Install", c)
        rel  = os.path.relpath(full, AMIGA)
        print(f"RUN   corpus {rel}", flush=True)
        try:
            rc, lines = run([f"Amiga:{rel}"], timeout=180)
        except subprocess.TimeoutExpired:
            rc, lines = 124, ["TIMEOUT: script did not finish in 180 s (stuck requester or loop?)"]
        errs = [l for l in lines if FAIL_PAT.search(l)]
        if rc != 0: errs.append(f"rc={rc}")
        rc2, ll = run(["LIST"])
        before = set(pkg_names(ll))
        aborted = [l for l in lines if l.startswith("Install aborted:") or "installation aborted" in l]
        exited  = [l for l in lines if l.startswith("Install exited") or l.startswith("Exiting")]
        if before:
            status = f"INSTALLED {sorted(before)}"
        elif aborted:
            status = "ABORTED by script: " + aborted[0][:90]
        elif exited:
            status = "EXITED: " + exited[0][:90]
        else:
            status = "NO PACKAGE RECORDED"
            errs.append("script finished but nothing was installed and no abort/exit was reported")
        results.append((f"corpus {rel} -> {status}", errs, [], lines))
        for p in before:
            run(["UNINSTALL", p])
        clear_records()

    bad = 0
    for name, errs, missing, lines in results:
        ok = not errs and not missing
        bad += 0 if ok else 1
        print(f"{'PASS' if ok else 'FAIL'}  {name}")
        for e in errs:    print(f"        {e[:140]}")
        for m in missing: print(f"        expected output line not found: {m!r}")
        if not ok and lines and "--verbose" in sys.argv:
            for l in lines[-30:]: print("        | " + l[:230])
    print(f"=== {len(results) - bad} passed, {bad} failed")
    if not keep and bad == 0:
        shutil.rmtree(SYS, ignore_errors=True)
    sys.exit(1 if bad else 0)

if __name__ == "__main__":
    main()
