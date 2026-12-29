/* The installed software in a window: what NewInstall shows when it is started
 * from Workbench without a script. */
#include <exec/types.h>
#include <exec/memory.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "../lib/niapi.h"
#include "ui.h"

extern BOOL UninstallPackage(STRPTR pkgName, ULONG flags, struct NIUninstallReport *report);

#define MAX_PACKAGES 500
#define MAX_LISTED   1800       /* files in the info text */

struct Pkg {
	struct Pkg *next;
	char name[NI_MAX_NAME];
	char line[NI_MAX_NAME + 24];    /* as shown: name, tab, date */
	UBYTE state;                    /* below */
};
#define ST_COMPLETE 0
#define ST_ABORTED  1
#define ST_CRASHED  2
#define ST_RUNNING  3

/* A text that is cut off when its buffer is full. */
struct Text { char *buf; ULONG size, len; };

static VOID Add(struct Text *t, STRPTR s)
{
	while (*s && t->len + 1 < t->size) t->buf[t->len++] = *s++;
	t->buf[t->len] = '\0';
}

static VOID AddNum(struct Text *t, ULONG v)
{
	char d[12]; UWORD n = sizeof(d) - 1;
	d[n] = '\0';
	do { d[--n] = (char)('0' + v % 10); v /= 10; } while (v);
	Add(t, (STRPTR)d + n);
}

/* "1 file", "5 files" */
static VOID AddCount(struct Text *t, ULONG v, STRPTR one, STRPTR more)
{
	AddNum(t, v);
	Add(t, (STRPTR)" ");
	Add(t, v == 1 ? one : more);
}

static VOID AddField(struct Text *t, STRPTR name, STRPTR value)
{
	if (!value[0]) return;
	Add(t, name); Add(t, value); Add(t, (STRPTR)"\n");
}

static BOOL SameName(STRPTR a, STRPTR b)
{
	for (;; a++, b++) {
		char x = *a, y = *b;
		if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
		if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
		if (x != y) return FALSE;
		if (!x) return TRUE;
	}
}

static VOID AddPkg(struct Pkg **list, UWORD *n, STRPTR name, STRPTR note, UBYTE state)
{
	struct Pkg *p;
	struct Text t;
	if (*n >= MAX_PACKAGES || !(p = AllocVec(sizeof(struct Pkg), MEMF_ANY | MEMF_CLEAR))) return;
	t.buf = p->name; t.size = sizeof(p->name); t.len = 0;
	Add(&t, name);
	t.buf = p->line; t.size = sizeof(p->line); t.len = 0;
	Add(&t, name); Add(&t, (STRPTR)"\t"); Add(&t, note);
	p->state = state;
	p->next = *list;
	*list = p;
	(*n)++;
}

static VOID FreePkgs(struct Pkg *p)
{
	struct Pkg *nx;
	for (; p; p = nx) { nx = p->next; FreeVec(p); }
}

static struct Pkg *ReadPkgs(UWORD *n)
{
	static struct NIPackageInfo info;
	struct NIIncompleteInfo inc;
	struct Pkg *list = NULL, *p;
	STRPTR name;
	APTR iter;

	*n = 0;
	if ((iter = NI_OpenPackageList()) != NULL) {
		while ((name = NI_NextPackageName(iter)) != NULL)
			if (NI_GetPackageInfo(name, &info)) {
				info.Installed[10] = '\0';           /* the date will do */
				AddPkg(&list, n, name, (STRPTR)info.Installed, ST_COMPLETE);
			}
		NI_ClosePackageList(iter);
	}
	if ((iter = NI_OpenIncompleteList()) != NULL) {
		while (NI_NextIncomplete(iter, &inc)) {
			/* uninstalling by name takes the finished one first */
			for (p = list; p && !SameName((STRPTR)p->name, (STRPTR)inc.Name); p = p->next) ;
			if (!p) AddPkg(&list, n, (STRPTR)inc.Name, inc.Running ? (STRPTR)"installing now" : (STRPTR)"not finished",
				inc.Running ? ST_RUNNING : inc.Status == NI_INCOMPLETE_ABORTED ? ST_ABORTED : ST_CRASHED);
		}
		NI_CloseIncompleteList(iter);
	}
	return list;
}

static VOID ShowInfo(struct Pkg *pkg)
{
	static struct NIPackageInfo info;
	static struct NIFileEntry e;
	static char small[400];
	struct Text t;
	ULONG files = 0, dirs = 0, others = 0, kb = 0, bytes = 0, need = 1200, listed = 0;
	UWORD pass;
	APTR iter;

	t.buf = small; t.size = sizeof(small); t.len = 0;
	if (pkg->state != ST_COMPLETE || !NI_GetPackageInfo((STRPTR)pkg->name, &info)) {
		Add(&t, (STRPTR)"This installation was not finished.\n\n");
		Add(&t, pkg->state == ST_ABORTED ?
			(STRPTR)"It was aborted, and what had been installed by then was kept. "
			"\"Uninstall...\" removes it." :
			pkg->state == ST_RUNNING ? (STRPTR)"It is going on right now." :
			(STRPTR)"The computer was reset or crashed while it was going on. "
			"\"Uninstall...\" rolls it back: what had been installed by then is removed.");
		UI_ShowText((STRPTR)pkg->name, (STRPTR)small);
		return;
	}

	UI_Wait((STRPTR)"Reading the list of files...");
	for (pass = 0; pass < 2; pass++) {
		if (!(iter = NI_OpenPackageFiles((STRPTR)pkg->name))) break;
		while (NI_NextPackageFile(iter, &e)) {
			ULONG len = 0;
			if (pass == 0) {
				while (e.Path[len]) len++;
				need += len + 4;
				for (len = 0; e.From[len]; len++) ;
				if (len) need += len + 30;
				if (e.Type == NI_ENTRY_FILE) {
					files++;
					kb += e.Size / 1024;
					bytes += e.Size % 1024;
				} else if (e.Type == NI_ENTRY_DIR) dirs++;
				else others++;
			} else if (e.Type == NI_ENTRY_FILE || e.Type == NI_ENTRY_DIR) {
				if (++listed > MAX_LISTED) continue;
				Add(&t, (STRPTR)e.Path);
				Add(&t, e.Type == NI_ENTRY_DIR ? (STRPTR)" (drawer)\n" : (STRPTR)"\n");
			}
		}
		NI_ClosePackageFiles(iter);
		if (pass) break;

		need += dirs * 10 + sizeof(info);
		t.buf = AllocVec(need, MEMF_ANY);
		if (!t.buf) { t.buf = small; t.size = sizeof(small); }
		else t.size = need;
		t.len = 0;
		AddField(&t, (STRPTR)"Version: ", (STRPTR)info.Version);
		AddField(&t, (STRPTR)"Installed: ", (STRPTR)info.Installed);
		AddField(&t, (STRPTR)"Installed from: ", (STRPTR)info.Script);
		Add(&t, (STRPTR)"Contains: ");
		AddCount(&t, files, (STRPTR)"file", (STRPTR)"files");
		Add(&t, (STRPTR)" (");
		AddNum(&t, kb + (bytes + 1023) / 1024);
		Add(&t, (STRPTR)" KB), ");
		AddCount(&t, dirs, (STRPTR)"drawer", (STRPTR)"drawers");
		if (others) {
			Add(&t, (STRPTR)", ");
			AddCount(&t, others, (STRPTR)"other change", (STRPTR)"other changes");
		}
		Add(&t, (STRPTR)"\n");
		if (info.Tracking == NI_TRACKING_PARTIAL)
			Add(&t, (STRPTR)"\nThe script also ran other programs. What those changed is not known, "
				"and is not undone by uninstalling.\n");
		/* startup lines, assigns and tooltypes, before the long list */
		if (others && (iter = NI_OpenPackageFiles((STRPTR)pkg->name)) != NULL) {
			Add(&t, (STRPTR)"\nOther changes:\n");
			while (NI_NextPackageFile(iter, &e)) {
				if (e.Type == NI_ENTRY_STARTUP) AddField(&t, (STRPTR)"Lines in S:User-Startup: ", (STRPTR)e.Name);
				if (e.Type == NI_ENTRY_ASSIGN) AddField(&t, (STRPTR)"Assign: ", (STRPTR)e.Name);
				if (e.Type == NI_ENTRY_REPLACED) AddField(&t, (STRPTR)"Replaced, will be put back: ", (STRPTR)e.Path);
				if (e.Type == NI_ENTRY_RENAME) AddField(&t, (STRPTR)"Renamed, will be undone: ", (STRPTR)e.From);
				if (e.Type == NI_ENTRY_TOOLTYPE) AddField(&t, (STRPTR)"Icon settings: ", (STRPTR)e.Path);
			}
			NI_ClosePackageFiles(iter);
		}
		Add(&t, (STRPTR)"\nFiles and drawers:\n");
	}
	if (listed > MAX_LISTED) {
		t.len = t.len + 40 < t.size ? t.len : t.size - 40;
		Add(&t, (STRPTR)"... and ");
		AddNum(&t, listed - MAX_LISTED);
		Add(&t, (STRPTR)" more");
	}
	UI_ShowText((STRPTR)pkg->name, (STRPTR)t.buf);
	if (t.buf != small) FreeVec(t.buf);
}

static BOOL RemovePkg(struct Pkg *pkg)
{
	static char buf[600];
	struct NIUninstallReport r;
	struct Text t;

	t.buf = buf; t.size = sizeof(buf); t.len = 0;
	if (pkg->state == ST_RUNNING) {
		UI_Notice((STRPTR)"Sorry...", (STRPTR)"This software is being installed right now.");
		return FALSE;
	}
	if (pkg->state == ST_CRASHED) {
		Add(&t, (STRPTR)"The installation of\n");
		Add(&t, (STRPTR)pkg->name);
		Add(&t, (STRPTR)"\nwas interrupted by a reset or a crash.\n\nDo you want to roll it back?");
		if (!UI_YesNo((STRPTR)"Please confirm...", (STRPTR)buf)) return FALSE;
		UI_Wait((STRPTR)"Rolling back...\n\nPlease wait.");
		NI_RollbackIncompleteByName((STRPTR)pkg->name);
		return TRUE;                    /* gone from the list */
	}
	Add(&t, (STRPTR)"Do you want to uninstall\n");
	Add(&t, (STRPTR)pkg->name);
	Add(&t, (STRPTR)"?\n\nFiles that other software needs, and files that were changed since, are kept.");
	if (!UI_YesNo((STRPTR)"Please confirm...", (STRPTR)buf)) return FALSE;

	t.len = 0;
	Add(&t, (STRPTR)"Uninstalling ");
	Add(&t, (STRPTR)pkg->name);
	Add(&t, (STRPTR)"...\n\nPlease wait.");
	UI_Wait((STRPTR)buf);

	if (!UninstallPackage((STRPTR)pkg->name, 0, &r)) {
		UI_Notice((STRPTR)"Sorry... an Error Has Occurred!", (STRPTR)"It could not be uninstalled.");
		return FALSE;
	}
	t.len = 0;
	Add(&t, (STRPTR)pkg->name);
	Add(&t, (STRPTR)"\n\nRemoved: ");
	AddNum(&t, r.FilesRemoved);
	if (r.FilesKept) { Add(&t, (STRPTR)"\nKept, still in use: "); AddNum(&t, r.FilesKept); }
	if (r.FilesModified) { Add(&t, (STRPTR)"\nKept, changed since: "); AddNum(&t, r.FilesModified); }
	if (r.Errors) {
		Add(&t, (STRPTR)"\nCould not be removed: "); AddNum(&t, r.Errors);
		Add(&t, (STRPTR)"\n\nThe newest log in S:NewInstall/logs says which.");
	}
	UI_Notice((STRPTR)"Uninstalled", (STRPTR)buf);
	return TRUE;
}

/* FALSE if there is no window to show it in. */
BOOL CmdManage(VOID)
{
	struct Pkg *list = NULL, *p;
	STRPTR *lines;
	UWORD n = 0, i;
	LONG picked = 0, what = UI_ABORT;
	BOOL stale = TRUE;

	if (!UI_Open((STRPTR)"Installed Software")) return FALSE;
	do {
		if (stale) {
			UI_Wait((STRPTR)"Looking for installed software...");
			FreePkgs(list);
			list = ReadPkgs(&n);
			picked = 0;
			stale = FALSE;
		}
		lines = AllocVec((n + 1) * sizeof(STRPTR), MEMF_ANY);
		if (!lines) break;
		for (p = list, i = 0; p; p = p->next) lines[i++] = (STRPTR)p->line;
		what = UI_PickPackage(n ? (STRPTR)"This software was installed with NewInstall." :
			(STRPTR)"No software has been installed with NewInstall yet.\n\n"
			"To install something, double-click the installation icon that came with it.",
			lines, n, &picked);
		FreeVec(lines);
		for (p = list, i = 0; p && i < (UWORD)picked; p = p->next) i++;
		if (what == UI_INFO && p) ShowInfo(p);
		if (what == UI_REMOVE && p) stale = RemovePkg(p);
	} while (what != UI_ABORT && what != UI_FAILED);
	FreePkgs(list);
	UI_Close();
	return TRUE;
}
