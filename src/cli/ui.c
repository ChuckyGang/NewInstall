/* ui.c -- the installation window, see ui.h.
 *
 * Every position is worked out from the font height, the way the original's
 * window turned out to be laid out when measured in several fonts:
 * buttons are font + 5 high in rows one pixel apart, counted from the bottom
 * edge; text starts right under the title bar with one pixel between lines.
 *
 * Only plain Intuition gadgets are used, so this runs on V37. */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <intuition/intuition.h>
#include <intuition/screens.h>
#include <intuition/sghooks.h>
#include <graphics/gfxbase.h>
#include <graphics/text.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <workbench/workbench.h>
#include <proto/icon.h>

#include "ui.h"
#include "../lib/niapi.h"
#include "../version.h"

/* File scope, not static: the inline library calls refer to these symbols. */
struct IntuitionBase *IntuitionBase;
struct GfxBase *GfxBase;

#define RAW_ESC  0x45
#define RAW_HELP 0x5F

#define ID_LINE    1     /* list area */
#define ID_SLIDER    2
#define ID_UP      3
#define ID_DOWN    4
#define ID_STR1    5
#define ID_STR2    6
#define ID_PROCEED 10
#define ID_ABORT   11
#define ID_HELP    12
#define ID_SKIP    13
#define ID_NO      14
#define ID_PARENT  15
#define ID_DRIVES  16
#define ID_MAKEDIR 17
#define ID_CHANGE    18
#define ID_ABOUT   19
#define ID_BACK    20
#define ID_MORE    21
#define ID_INFO    22
#define ID_REMOVE  23
#define ID_ITEM    100   /* + index */

#define MAX_ITEMS  32
#define PAGE_GADS  (MAX_ITEMS + 10)
#define MAX_LINES  2000

struct Frame {
	WORD hi[10], lo[10];
	struct Border b[4];      /* normal hi/lo, pressed hi/lo */
};

struct Btn {
	struct Gadget g;
	struct Frame f;
	struct IntuiText label;
	WORD arrow[22];
	struct Border arrowB;
};

struct Page {
	struct Btn *btn[PAGE_GADS];
	UWORD n;
	struct Gadget *first, *last;
	struct Requester *req;
};

struct Line { STRPTR s; UWORD len; };

static struct Window *win;
static struct Screen *scr;
static struct DrawInfo *dri;
static struct TextFont *font, *ownFont, *labelFont;
static struct TextAttr fontAttr;
static struct RastPort *rp;              /* window, or the open requester */
static WORD W, H, fh, borT, bh;
static UBYTE penText, penHi, penLo, penFill, penHiText, penBack, penFillText;

static struct NIEnv *uiEnv;
static char appNameBuf[80];
/* Shows at a glance that this is not the original Installer. */
#define TITLE_MARK "New Installer: "
static char titleBase[NI_MAX_PATH];
static char titleBuf[2][NI_MAX_PATH + 48];
static UBYTE titleWhich;
static LONG percent;
static BOOL abortAsked;

static struct Page page;                 /* the current page of the window */
static struct Line lines[MAX_LINES];

/* --- small helpers ----------------------------------------------------- */

static ULONG SLen(STRPTR s) { ULONG n = 0; while (s[n]) n++; return n; }

static ULONG Put(char *out, ULONG pos, ULONG size, STRPTR s)
{
	while (*s && pos < size - 1) out[pos++] = *s++;
	out[pos] = '\0';
	return pos;
}

static ULONG PutNum(char *out, ULONG pos, ULONG size, LONG v)
{
	char t[12]; UWORD n = 0; ULONG u = v < 0 ? (ULONG)-v : (ULONG)v;
	do { t[n++] = (char)('0' + u % 10); u /= 10; } while (u);
	if (v < 0) t[n++] = '-';
	while (n && pos < size - 1) out[pos++] = t[--n];
	out[pos] = '\0';
	return pos;
}

static UBYTE Lower(UBYTE c)
{
	if ((c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7)) return (UBYTE)(c + 32);
	return c;
}

static LONG CmpCI(STRPTR a, STRPTR b)
{
	for (;; a++, b++) {
		LONG d = (LONG)Lower((UBYTE)*a) - (LONG)Lower((UBYTE)*b);
		if (d || !*a) return d;
	}
}

static APTR NoRequests(VOID)
{
	struct Process *me = (struct Process *)FindTask(NULL);
	APTR old = me->pr_WindowPtr;
	me->pr_WindowPtr = (APTR)-1L;
	return old;
}

static VOID Requests(APTR old)
{
	((struct Process *)FindTask(NULL))->pr_WindowPtr = old;
}

static WORD Max(WORD a, WORD b) { return a > b ? a : b; }

/* --- places ------------------------------------------------------------ */

static WORD RowY(WORD row)  { return (WORD)(H - 3 - bh - row * (bh + 1)); }
static WORD W2(VOID)        { return (WORD)((W - 20) / 2); }
static WORD X2(WORD i)      { return (WORD)(i ? W - 8 - W2() : 8); }
static WORD W3(VOID)        { return (WORD)((W - 22) / 3); }
static WORD X3(WORD i)      { return (WORD)(8 + i * (W3() + 3)); }
static WORD XMid(VOID)      { return (WORD)((W - W2()) / 2); }
static WORD TopY(VOID)      { return (WORD)(borT + 1); }

/* requester inside the window */
static WORD ReqX(VOID)      { return 24; }
static WORD ReqY(VOID)      { return (WORD)((8 * fh + 16) / 5); }
static WORD ReqW(VOID)      { return (WORD)(W - 48); }
static WORD ReqH(VOID)      { return (WORD)((74 * fh + 88) / 5); }
static WORD ReqBtnY(VOID)   { return (WORD)(ReqH() - 2 - bh); }
static WORD ReqBtnW(VOID)   { return (WORD)((ReqW() - 12) / 2); }

/* --- drawing ----------------------------------------------------------- */

static VOID Bevel(WORD x, WORD y, WORD w, WORD h, BOOL recessed)
{
	WORD r = (WORD)(x + w - 1), b = (WORD)(y + h - 1);
	SetAPen(rp, recessed ? penLo : penHi);
	RectFill(rp, x, y, r - 1, y);
	RectFill(rp, x, y, x, b);
	RectFill(rp, x + 1, y, x + 1, b - 1);
	SetAPen(rp, recessed ? penHi : penLo);
	RectFill(rp, r, y, r, b);
	RectFill(rp, r - 1, y + 1, r - 1, b);
	RectFill(rp, x + 1, b, r, b);
}

static VOID Erase(WORD x, WORD y, WORD w, WORD h)
{
	if (w <= 0 || h <= 0) return;
	SetAPen(rp, penBack);
	RectFill(rp, x, y, x + w - 1, y + h - 1);
}

static VOID PutText(STRPTR s, LONG len, WORD x, WORD y, UBYTE pen)
{
	SetAPen(rp, pen);
	SetDrMd(rp, JAM1);
	Move(rp, x, y + rp->Font->tf_Baseline);
	Text(rp, (CONST_STRPTR)s, len);
}

/* Break text into lines no wider than maxw, at spaces where possible. */
static UWORD Wrap(STRPTR s, WORD maxw, UWORD maxLines)
{
	UWORD n = 0;
	while (*s && n < maxLines) {
		STRPTR p = s, good = NULL;
		for (;;) {
			STRPTR e = p;
			while (*e == ' ') e++;
			while (*e && *e != ' ' && *e != '\n') e++;
			if (TextLength(rp, (CONST_STRPTR)s, e - s) > maxw) break;
			good = p = e;
			if (!*e || *e == '\n') break;
		}
		if (!good) {     /* one word wider than the line */
			good = s;
			while (*good && *good != '\n' && TextLength(rp, (CONST_STRPTR)s, good + 1 - s) <= maxw) good++;
			if (good == s && *s && *s != '\n') good++;
		}
		lines[n].s = s;
		lines[n].len = (UWORD)(good - s);
		while (lines[n].len && s[lines[n].len - 1] == ' ') lines[n].len--;
		n++;
		if (*good == '\n') s = good + 1;
		else { s = good; while (*s == ' ') s++; if (*s == '\n') s++; }
	}
	return n;
}

/* Centred text in the box x/w; returns the y below the last line. */
static WORD Centred(STRPTR s, WORD x, WORD w, WORD y, WORD limit, BOOL bold)
{
	UWORD i, n;
	if (bold) SetSoftStyle(rp, FSF_BOLD, FSF_BOLD);
	n = Wrap(s, (WORD)(w - 24), MAX_LINES);
	for (i = 0; i < n && y + fh <= limit; i++) {
		WORD l = (WORD)TextLength(rp, (CONST_STRPTR)lines[i].s, lines[i].len);
		if (lines[i].len) PutText(lines[i].s, lines[i].len, (WORD)(x + (w - l) / 2), y, penText);
		y += fh + 1;
	}
	if (bold) SetSoftStyle(rp, 0, FSF_BOLD);
	return y;
}

static WORD Prompt(STRPTR s, WORD limit)
{
	return Centred(s ? s : (STRPTR)"", 0, W, TopY(), limit, FALSE);
}

/* --- title ------------------------------------------------------------- */

static VOID SetTitle(BOOL busy)
{
	char *t;
	ULONG p;
	titleWhich ^= 1;
	t = titleBuf[titleWhich];
	p = Put(t, 0, sizeof(titleBuf[0]), (STRPTR)titleBase);
	if (percent >= 0) {
		p = Put(t, p, sizeof(titleBuf[0]), (STRPTR)" (");
		p = PutNum(t, p, sizeof(titleBuf[0]), percent);
		p = Put(t, p, sizeof(titleBuf[0]), (STRPTR)"% done)");
	}
	if (busy) Put(t, p, sizeof(titleBuf[0]), (STRPTR)" - Press 'Esc' to Abort");
	SetWindowTitles(win, (STRPTR)t, (STRPTR)-1L);
}

static BOOL isBusy;
static VOID Busy(BOOL busy) { isBusy = busy; SetTitle(busy); }

/* --- gadgets ----------------------------------------------------------- */

static VOID MakeFrame(struct Frame *f, WORD w, WORD h)
{
	WORD *p = f->hi;
	UWORD i;
	p[0] = w - 2; p[1] = 0;  p[2] = 0; p[3] = 0;  p[4] = 0; p[5] = h - 1;
	p[6] = 1; p[7] = h - 2;  p[8] = 1; p[9] = 1;
	p = f->lo;
	p[0] = 1; p[1] = h - 1;  p[2] = w - 1; p[3] = h - 1;  p[4] = w - 1; p[5] = 0;
	p[6] = w - 2; p[7] = 1;  p[8] = w - 2; p[9] = h - 2;
	for (i = 0; i < 4; i++) {
		f->b[i].LeftEdge = f->b[i].TopEdge = 0;
		f->b[i].BackPen = 0;
		f->b[i].DrawMode = JAM1;
		f->b[i].Count = 5;
		f->b[i].XY = (i & 1) ? f->lo : f->hi;
		f->b[i].FrontPen = (i == 0 || i == 3) ? penHi : penLo;
		f->b[i].NextBorder = (i & 1) ? NULL : &f->b[i + 1];
	}
}

static struct Btn *NewGad(struct Page *pg, UWORD id, WORD x, WORD y, WORD w, WORD h, ULONG extra)
{
	struct Btn *b;
	if (pg->n >= PAGE_GADS) return NULL;
	b = AllocVec(sizeof(struct Btn) + extra, MEMF_PUBLIC | MEMF_CLEAR);
	if (!b) return NULL;
	b->g.LeftEdge = x; b->g.TopEdge = y; b->g.Width = w; b->g.Height = h;
	b->g.GadgetID = id;
	b->g.GadgetType = GTYP_BOOLGADGET;
	b->g.Flags = GFLG_GADGHNONE;
	b->g.Activation = GACT_RELVERIFY;
	if (pg->last) pg->last->NextGadget = &b->g; else pg->first = &b->g;
	pg->last = &b->g;
	pg->btn[pg->n++] = b;
	return b;
}

static VOID AddButton(struct Page *pg, UWORD id, WORD x, WORD y, WORD w, STRPTR text, BOOL off)
{
	struct Btn *b = NewGad(pg, id, x, y, w, bh, 0);
	LONG len = (LONG)SLen(text);
	if (!b) return;
	MakeFrame(&b->f, w, bh);
	b->g.Flags = GFLG_GADGHIMAGE | (off ? GFLG_DISABLED : 0);
	b->g.GadgetRender = &b->f.b[0];
	b->g.SelectRender = &b->f.b[2];
	b->label.FrontPen = penText;
	b->label.DrawMode = JAM1;
	b->label.ITextFont = &fontAttr;
	b->label.IText = (UBYTE *)text;
	b->label.LeftEdge = (WORD)((w - (WORD)TextLength(rp, (CONST_STRPTR)text, len)) / 2);
	b->label.TopEdge = 3;
	b->g.GadgetText = &b->label;
}

static VOID AddArrow(struct Page *pg, UWORD id, WORD x, WORD y, BOOL down)
{
	struct Btn *b = NewGad(pg, id, x, y, 24, 11, 0);
	WORD i, *p;
	if (!b) return;
	MakeFrame(&b->f, 24, 11);
	b->g.Flags = GFLG_GADGHIMAGE;
	b->g.Activation = GACT_RELVERIFY | GACT_IMMEDIATE;
	b->g.GadgetRender = &b->f.b[0];
	b->g.SelectRender = &b->f.b[2];
	/* one zigzag line, widening by a pixel on each side per row */
	p = b->arrow;
	for (i = 0; i < 5; i++) {
		WORD row = (WORD)(down ? 7 - i : 3 + i), l = (WORD)(11 - i), r = (WORD)(12 + i);
		*p++ = (i & 1) ? r : l; *p++ = row;
		*p++ = (i & 1) ? l : r; *p++ = row;
	}
	b->arrowB.FrontPen = penText;
	b->arrowB.DrawMode = JAM1;
	b->arrowB.Count = 10;
	b->arrowB.XY = b->arrow;
	b->f.b[1].NextBorder = &b->arrowB;
	b->f.b[3].NextBorder = &b->arrowB;
}

struct StrExtra { struct StringInfo si; struct StringExtend sx; };
struct PropExtra { struct PropInfo pi; struct Image im; };

/* x/y/w = the outer frame, bh high; the caller draws it with StrFrame(). */
static struct Btn *AddString(struct Page *pg, UWORD id, WORD x, WORD y, WORD w, char *buf, UWORD size)
{
	struct Btn *b = NewGad(pg, id, (WORD)(x + 4), (WORD)(y + 2), (WORD)(w - 8), (WORD)(bh - 4),
		sizeof(struct StrExtra));
	struct StrExtra *e;
	if (!b) return NULL;
	e = (struct StrExtra *)(b + 1);
	b->g.Flags = GFLG_GADGHCOMP | GFLG_STRINGEXTEND;
	b->g.Activation = GACT_RELVERIFY | GACT_STRINGCENTER;
	b->g.GadgetType = GTYP_STRGADGET;
	b->g.SpecialInfo = &e->si;
	e->si.Buffer = (UBYTE *)buf;
	e->si.MaxChars = size;
	e->si.Extension = &e->sx;
	e->sx.Font = font;
	e->sx.Pens[0] = e->sx.ActivePens[0] = penText;
	e->sx.Pens[1] = e->sx.ActivePens[1] = penBack;
	return b;
}

static VOID StrFrame(WORD x, WORD y, WORD w)
{
	Bevel(x, y, w, bh, FALSE);
	Bevel((WORD)(x + 2), (WORD)(y + 1), (WORD)(w - 4), (WORD)(bh - 2), TRUE);
}

/* Messages still queued may point at the gadgets about to be freed; a second
 * click of an impatient double-click must not answer the next page either. */
static VOID PageFree(struct Page *pg)
{
	struct Message *m;
	UWORD i;
	if (pg->first && !pg->req) RemoveGList(win, pg->first, pg->n);
	while ((m = GetMsg(win->UserPort)) != NULL) ReplyMsg(m);
	for (i = 0; i < pg->n; i++) FreeVec(pg->btn[i]);
	pg->n = 0;
	pg->first = pg->last = NULL;
}

static VOID CopyBoxClose(VOID);
static VOID CopyBoxIdleClose(VOID);

/* Start a new page in the window. */
static VOID PageNew(VOID)
{
	CopyBoxClose();
	PageFree(&page);
	Erase(win->BorderLeft, borT, (WORD)(W - win->BorderLeft - win->BorderRight),
		(WORD)(H - borT - win->BorderBottom));
}

static VOID PageShow(VOID)
{
	if (page.first) {
		AddGList(win, page.first, (UWORD)-1, page.n, NULL);
		RefreshGList(page.first, win, NULL, page.n);
	}
	Busy(FALSE);
}

/* The answered page stays, greyed out, while the script works on. */
static VOID PageDone(VOID)
{
	UWORD i;
	if (page.first) {
		RemoveGList(win, page.first, page.n);
		for (i = 0; i < page.n; i++) page.btn[i]->g.Flags |= GFLG_DISABLED;
		AddGList(win, page.first, (UWORD)-1, page.n, NULL);
		RefreshGList(page.first, win, NULL, page.n);
	}
	Busy(TRUE);
}

/* --- events ------------------------------------------------------------ */

struct Ev { UWORD id; BOOL down; WORD y; };

/* Turns one message into an event; FALSE if it is of no interest. */
static BOOL NextEvent(struct Ev *ev)
{
	struct IntuiMessage *m;
	while ((m = (struct IntuiMessage *)GetMsg(win->UserPort)) != NULL) {
		ULONG cls = m->Class;
		UWORD code = m->Code;
		struct Gadget *g = (struct Gadget *)m->IAddress;
		ev->y = m->MouseY;
		ReplyMsg((struct Message *)m);
		ev->down = FALSE;
		switch (cls) {
		case IDCMP_GADGETDOWN: ev->down = TRUE; ev->id = g->GadgetID; return TRUE;
		case IDCMP_GADGETUP:   ev->id = g->GadgetID; return TRUE;
		case IDCMP_MOUSEMOVE:  ev->id = ID_SLIDER; return TRUE;
		case IDCMP_INTUITICKS: ev->id = 0; return TRUE;
		case IDCMP_RAWKEY:
			if (code == RAW_ESC)  { ev->id = ID_ABORT; return TRUE; }
			if (code == RAW_HELP) { ev->id = ID_HELP; return TRUE; }
			break;
		}
	}
	return FALSE;
}

static VOID WaitEvent(struct Ev *ev)
{
	while (!NextEvent(ev)) WaitPort(win->UserPort);
}

static BOOL HasGad(struct Page *pg, UWORD id)
{
	UWORD i;
	for (i = 0; i < pg->n; i++)
		if (pg->btn[i]->g.GadgetID == id && !(pg->btn[i]->g.Flags & GFLG_DISABLED)) return TRUE;
	return FALSE;
}

/* --- requesters in the window ------------------------------------------ */

struct ReqBox { struct Requester r; struct Page pg; struct RastPort *oldRp; BOOL up; };

static VOID ReqInit(struct ReqBox *q)
{
	UBYTE *p = (UBYTE *)q;
	ULONG i;
	for (i = 0; i < sizeof(*q); i++) p[i] = 0;
	InitRequester(&q->r);
	q->r.Flags = NOISYREQ;      /* Esc works here as well */
	q->pg.req = &q->r;
}

static BOOL ReqShow(struct ReqBox *q)
{
	UWORD i;
	for (i = 0; i < q->pg.n; i++) q->pg.btn[i]->g.GadgetType |= GTYP_REQGADGET;
	q->r.LeftEdge = ReqX(); q->r.TopEdge = ReqY();
	q->r.Width = ReqW();    q->r.Height = ReqH();
	q->r.ReqGadget = q->pg.first;
	q->r.BackFill = penBack;
	q->oldRp = rp;
	q->up = Request(&q->r, win);
	if (!q->up) return FALSE;
	rp = q->r.ReqLayer->rp;
	SetFont(rp, font);
	Bevel(0, 0, ReqW(), ReqH(), FALSE);
	return TRUE;
}

static VOID ReqEnd(struct ReqBox *q)
{
	if (q->up) { EndRequest(&q->r, win); rp = q->oldRp; q->up = FALSE; }
	PageFree(&q->pg);
}

static VOID ReqText(STRPTR heading, STRPTR text)
{
	WORD y = Centred(heading, 0, ReqW(), 2, ReqBtnY(), TRUE);
	if (text) Centred(text, 0, ReqW(), (WORD)(y + fh + 1), ReqBtnY(), FALSE);
}

BOOL UI_YesNo(STRPTR heading, STRPTR text)
{
	static struct ReqBox q;
	struct Ev ev;
	BOOL busy = isBusy, yes = FALSE;
	WORD w = ReqBtnW();

	if (!win) return FALSE;
	CopyBoxIdleClose();
	ReqInit(&q);
	AddButton(&q.pg, ID_PROCEED, 4, ReqBtnY(), w, (STRPTR)"Yes", FALSE);
	AddButton(&q.pg, ID_NO, (WORD)(8 + w), ReqBtnY(), w, (STRPTR)"No", FALSE);
	if (ReqShow(&q)) {
		ReqText(heading, text);
		if (busy) Busy(FALSE);
		do WaitEvent(&ev); while (ev.id != ID_PROCEED && ev.id != ID_NO);
		yes = ev.id == ID_PROCEED;
	}
	ReqEnd(&q);
	if (busy) Busy(TRUE);
	return yes;
}

VOID UI_Notice(STRPTR heading, STRPTR text)
{
	static struct ReqBox q;
	struct Ev ev;
	BOOL busy = isBusy;

	if (!win) return;
	CopyBoxIdleClose();
	ReqInit(&q);
	AddButton(&q.pg, ID_PROCEED, (WORD)((ReqW() - ReqBtnW()) / 2), ReqBtnY(), ReqBtnW(), (STRPTR)"Proceed", FALSE);
	if (ReqShow(&q)) {
		ReqText(heading, text);
		if (busy) Busy(FALSE);
		do WaitEvent(&ev); while (ev.id != ID_PROCEED);
	}
	ReqEnd(&q);
	if (busy) Busy(TRUE);
}

static BOOL ConfirmAbort(VOID)
{
	return UI_YesNo((STRPTR)"Please confirm...", (STRPTR)"Are you sure you want to abort?");
}

/* --- help -------------------------------------------------------------- */

/* Shows text page by page; the caller redraws its own page afterwards. */
static VOID TextScreen(STRPTR head, STRPTR text, STRPTR leave)
{
	struct Ev ev;
	WORD boxT, boxH, perPage, y, w = (WORD)((W3() - 2) / 2);
	UWORD total, first = 0, i;
	boxT = (WORD)(TopY() + fh + 1);
	boxH = (WORD)(RowY(0) - 2 - boxT);
	perPage = (WORD)((boxH - 2) / (fh + 1));
	for (;;) {
		PageNew();
		Centred(head, 0, W, TopY(), boxT, FALSE);
		Bevel(8, boxT, (WORD)(W - 16), boxH, TRUE);
		total = Wrap(text, (WORD)(W - 24), MAX_LINES);
		y = (WORD)(boxT + 1 + (boxH - 2 - perPage * (fh + 1)) / 2);
		for (i = first; i < total && i < first + perPage; i++, y += fh + 1)
			if (lines[i].len) PutText(lines[i].s, lines[i].len, 12, y, penText);
		AddButton(&page, ID_BACK, 8, RowY(0), w, (STRPTR)"Back", first == 0);
		AddButton(&page, ID_ABORT, XMid(), RowY(0), W2(), leave, FALSE);
		AddButton(&page, ID_MORE, (WORD)(W - 8 - w), RowY(0), w, (STRPTR)"More", first + perPage >= total);
		PageShow();
		do WaitEvent(&ev); while (ev.id != ID_BACK && ev.id != ID_ABORT && ev.id != ID_MORE);
		if (ev.id == ID_ABORT) return;
		if (ev.id == ID_BACK) first = first >= perPage ? (UWORD)(first - perPage) : 0;
		else if (first + perPage < total) first += perPage;
	}
}

static VOID HelpScreen(STRPTR subject, STRPTR text)
{
	char head[96];
	Put(head, Put(head, 0, sizeof(head), (STRPTR)"Help with "), sizeof(head), subject);
	if (!text || !text[0]) text = (STRPTR)"There is no help for this step.";
	TextScreen((STRPTR)head, text, (STRPTR)"Exit from Help");
}

VOID UI_ShowText(STRPTR heading, STRPTR text)
{
	if (win) TextScreen(heading, text, (STRPTR)"Back to List");
}

/* --- standard buttons and the shared event step ------------------------- */

static STRPTR AbortLabel(VOID)
{
	STRPTR s = uiEnv ? EnvGet(uiEnv, (STRPTR)"@abort-button") : NULL;
	return (s && s[0]) ? s : (STRPTR)"Abort Install";
}

/* Proceed | Abort, Help centred below. */
static VOID StdButtons(VOID)
{
	AddButton(&page, ID_PROCEED, X2(0), RowY(1), W2(), (STRPTR)"Proceed", FALSE);
	AddButton(&page, ID_ABORT, X2(1), RowY(1), W2(), AbortLabel(), FALSE);
	AddButton(&page, ID_HELP, XMid(), RowY(0), W2(), (STRPTR)"Help...", FALSE);
}

#define ST_EVENT  0   /* ev is for the caller */
#define ST_REDRAW 1   /* help was shown, draw the page again */
#define ST_ABORT  2

static UWORD Step(struct Ev *ev, STRPTR subject, STRPTR help)
{
	for (;;) {
		WaitEvent(ev);
		if (ev->id == ID_ABORT && !ev->down) {
			if (!HasGad(&page, ID_ABORT)) continue;
			if (ConfirmAbort()) { abortAsked = TRUE; PageDone(); return ST_ABORT; }
			continue;
		}
		if (ev->id == ID_HELP && !ev->down) {
			if (!HasGad(&page, ID_HELP)) continue;
			HelpScreen(subject, help);
			return ST_REDRAW;
		}
		return ST_EVENT;
	}
}

/* --- radio buttons and checkboxes --------------------------------------- */

static VOID DrawRadio(WORD x, WORD y, BOOL on)
{
	UBYTE a = on ? penLo : penHi, b = on ? penHi : penLo;
	Erase(x, y, 16, 9);
	SetAPen(rp, a);
	RectFill(rp, x + 2, y, x + 13, y);
	RectFill(rp, x + 1, y + 1, x + 2, y + 1);
	RectFill(rp, x, y + 2, x + 1, y + 6);
	RectFill(rp, x + 1, y + 7, x + 2, y + 7);
	SetAPen(rp, b);
	RectFill(rp, x + 13, y + 1, x + 14, y + 1);
	RectFill(rp, x + 14, y + 2, x + 15, y + 6);
	RectFill(rp, x + 13, y + 7, x + 14, y + 7);
	RectFill(rp, x + 2, y + 8, x + 13, y + 8);
	if (on) {
		SetAPen(rp, penFill);
		RectFill(rp, x + 5, y + 2, x + 10, y + 6);
		RectFill(rp, x + 4, y + 3, x + 11, y + 5);
	}
}

/* as high as the font, but at least 11 */
static WORD CheckH(VOID) { return Max(fh, 11); }

static VOID DrawCheck(WORD x, WORD y, BOOL on)
{
	static const UBYTE mark[][3] = {   /* row, from, to */
		{ 2, 14, 16 }, { 3, 13, 14 }, { 4, 12, 13 }, { 5, 4, 6 }, { 5, 11, 12 },
		{ 6, 5, 7 }, { 6, 10, 11 }, { 7, 6, 10 }, { 8, 7, 9 } };
	UWORD i;
	Erase(x, y, 21, CheckH());
	Bevel(x, y, 21, CheckH(), FALSE);
	if (!on) return;
	y += (CheckH() - 11) / 2;
	SetAPen(rp, penText);
	for (i = 0; i < sizeof(mark) / 3; i++)
		RectFill(rp, x + mark[i][1], y + mark[i][0], x + mark[i][2], y + mark[i][0]);
}

/* An "<ESC>[2p" in front of a choice asks for the window's own font. */
static STRPTR ChoiceText(STRPTR s, struct TextFont *def, struct TextFont **f)
{
	*f = def;
	if (s[0] == 27 && s[1] == '[' && s[2] == '2' && s[3] == 'p') { *f = font; return s + 4; }
	return s;
}

static WORD ItemPitch(BOOL check) { return Max((WORD)(fh + 1), check ? 12 : 10); }

/* Lays the items out in as many equal columns as needed between y0 and y0+h
 * (a drawn box) and adds a gadget for each.  wide: extra label width.
 * Choices from a script come in the system font (labelFont), our own not.
 * An empty label is a hidden choice: not shown, and the others close up, but
 * it has its share in the number of rows and the column widths, as in the
 * original. */
static VOID AddItems(STRPTR *labels, UWORD n, BOOL check, WORD y0, WORD h, WORD wide,
	struct TextFont *itemFont, WORD *ix, WORD *iy)
{
	WORD pitch = ItemPitch(check), imgH = check ? CheckH() : 9, imgW = check ? 21 : 16;
	WORD rows = (WORD)((h - 2) / pitch), cols, c, x, y, sum = 0, gap, colW[MAX_ITEMS];
	UWORD i, at;

	if (rows < 1) rows = 1;
	cols = (WORD)((n + rows - 1) / rows);
	if (cols < 1) cols = 1;
	rows = (WORD)((n + cols - 1) / cols);
	for (c = 0; c < cols; c++) colW[c] = 0;
	for (i = 0; i < n; i++) {
		struct TextFont *f;
		STRPTR t = ChoiceText(labels[i], itemFont, &f);
		SetFont(rp, f);
		c = (WORD)(i / rows);
		colW[c] = Max(colW[c], (WORD)(24 + wide + TextLength(rp, (CONST_STRPTR)t, SLen(t))));
	}
	for (c = 0; c < cols; c++) sum += colW[c];
	gap = (WORD)((W - 24 - sum) / (cols + 1));
	if (gap < 0) gap = 0;
	x = (WORD)(12 + gap);
	y0 = (WORD)(y0 + (h - rows * pitch) / 2 + 1);
	for (i = 0, c = 0, at = 0; i < n; i++) {
		struct TextFont *f;
		STRPTR t = ChoiceText(labels[i], itemFont, &f);
		if (!labels[i][0]) continue;
		if (at && at % rows == 0) { x += colW[c++] + gap; }
		y = (WORD)(y0 + (at++ % rows) * pitch);
		ix[i] = x;
		iy[i] = (WORD)(y + (pitch - imgH) / 2);
		SetFont(rp, f);
		PutText(t, SLen(t), (WORD)(x + 24), (WORD)(y + (pitch - 1 - f->tf_YSize) / 2), penText);
		NewGad(&page, (UWORD)(ID_ITEM + i), ix[i], iy[i], imgW, imgH, 0);
	}
	SetFont(rp, font);
}

/* A prompt that leaves no room for its page is shown on its own first. */
static LONG LongPrompt(STRPTR prompt, WORD limit)
{
	if (!prompt || Wrap(prompt, (WORD)(W - 24), MAX_LINES) * (fh + 1) <= limit - TopY()) return UI_OK;
	return UI_Message(prompt, NULL);
}

/* --- startup screens ---------------------------------------------------- */

static const char levelHelp[] =
	"An installation can run at one of three levels.\n\n"
	"NOVICE is for those who want the installation to look after itself. "
	"The script picks sensible answers wherever it can.\n\n"
	"INTERMEDIATE lets you decide the things that matter most, such as which "
	"drawer the software goes into.\n\n"
	"EXPERT lets you decide, and asks you to confirm, as much as the script "
	"allows.\n\n"
	"Press \"Abort Install\", or the Esc key, to stop at any time. You are then "
	"offered to have everything that was installed so far removed again.\n\n"
	"A record of what was installed is kept, so the software can be removed "
	"later with NewInstall UNINSTALL.";

static const char aboutText[] =
	"NewInstall runs Installer scripts. It is a free replacement for the "
	"original Installer, written from scratch.\n\n"
	"It keeps a record of every file it installs, so that software can be "
	"uninstalled again.\n\n"
	"https://github.com/ChuckyGang/NewInstall\n\n";

static VOID AboutScreen(STRPTR leave)
{
	static char about[640];
	ULONG p = Put(about, 0, sizeof(about), (STRPTR)NEWINSTALL_VERTITLE);
	p = Put(about, p, sizeof(about), (STRPTR)"\nBuilt ");
	p = Put(about, p, sizeof(about), (STRPTR)NewInstall_BuildStamp);
	p = Put(about, p, sizeof(about), (STRPTR)"\n\n");
	Put(about, p, sizeof(about), (STRPTR)aboutText);
	TextScreen((STRPTR)"About NewInstall", (STRPTR)about, leave);
}

LONG UI_AskLevel(STRPTR welcome, LONG minLevel, LONG *level)
{
	static STRPTR names[3] = {
		(STRPTR)"Novice User  - All Actions Automatic",
		(STRPTR)"Intermediate User - Limited Manual Control",
		(STRPTR)"Expert User  - Must Confirm all actions" };
	WORD ix[3], iy[3], boxH, boxT;
	char text[320];
	ULONG p;
	LONG i;
	struct Ev ev;

	if (!win) return UI_FAILED;
	if (minLevel < 0 || minLevel > 2) minLevel = 0;
	if (welcome && LongPrompt(welcome, (WORD)(RowY(1) - 7 * fh - 7)) != UI_OK) return UI_ABORT;
	if (*level < minLevel) *level = minLevel;
	if (!welcome || !welcome[0]) {
		p = Put(text, 0, sizeof(text), (STRPTR)"Welcome to the ");
		p = Put(text, p, sizeof(text), (STRPTR)appNameBuf);
		Put(text, p, sizeof(text), (STRPTR)" installation utility. Please indicate how the "
			"installation should proceed (based upon your knowledge of the Amiga computer).");
		welcome = (STRPTR)text;
	}
	for (;;) {
		UWORD st;
		PageNew();
		/* heading and box halfway between the text and the buttons */
		boxH = (WORD)(6 * fh + 4);
		boxT = Prompt(welcome, (WORD)(RowY(1) - boxH - fh - 3));
		boxT = (WORD)(boxT + (RowY(1) - boxT - boxH - fh - 3) / 2 + fh + 1);
		Centred((STRPTR)"Set Installation Mode", 0, W, (WORD)(boxT - fh - 1), boxT, TRUE);
		Bevel(8, boxT, (WORD)(W - 16), boxH, FALSE);
		AddItems(&names[minLevel], (UWORD)(3 - minLevel), FALSE, boxT, boxH,
			(WORD)(2 * TextLength(rp, (CONST_STRPTR)" ", 1)), font, &ix[minLevel], &iy[minLevel]);
		for (i = minLevel; i < 3; i++) DrawRadio(ix[i], iy[i], i == *level);
		AddButton(&page, ID_PROCEED, X2(0), RowY(1), W2(), (STRPTR)"Proceed With Install", FALSE);
		AddButton(&page, ID_ABORT, X2(1), RowY(1), W2(), AbortLabel(), FALSE);
		AddButton(&page, ID_ABOUT, X2(0), RowY(0), W2(), (STRPTR)"About...", FALSE);
		AddButton(&page, ID_HELP, X2(1), RowY(0), W2(), (STRPTR)"Help...", FALSE);
		PageShow();
		while ((st = Step(&ev, (STRPTR)"Installation Mode", (STRPTR)levelHelp)) == ST_EVENT) {
			if (ev.id == ID_PROCEED) { PageDone(); return UI_OK; }
			if (ev.id == ID_ABOUT) {
				AboutScreen((STRPTR)"Exit from Help");
				break;
			}
			if (ev.id >= ID_ITEM && ev.id < ID_ITEM + 3 && !ev.down) {
				*level = minLevel + ev.id - ID_ITEM;
				for (i = minLevel; i < 3; i++) DrawRadio(ix[i], iy[i], i == *level);
			}
		}
		if (st == ST_ABORT) return UI_ABORT;
	}
}

static const char optionsHelp[] =
	"PRETEND TO INSTALL goes through the installation with all its questions, "
	"but does not change anything on your disks. Use it to see what an "
	"installation is going to ask.\n\n"
	"INSTALL FOR REAL does the actual installation.\n\n"
	"The log lists every question, your answer to it, and what was done. It can "
	"go to a file or to the printer, or be left out.";

LONG UI_AskOptions(BOOL allowPretend, BOOL allowPrinter,
	LONG *pretend, LONG *logTo)
{
	static STRPTR real[2] = { (STRPTR)"Install for Real", (STRPTR)"Pretend to Install" };
	static STRPTR logs[3] = { (STRPTR)"Printer", (STRPTR)"Log File", (STRPTR)"None" };
	STRPTR lab[3];
	UBYTE val[3];
	UWORD nlog = 0, i, st, firstLog;
	WORD ix[2], iy[2], lx[3], ly[3], y, h, step;
	struct Ev ev;

	if (!win) return UI_FAILED;
	if (allowPrinter) { lab[nlog] = logs[0]; val[nlog++] = UI_LOG_PRINTER; }
	lab[nlog] = logs[1]; val[nlog++] = UI_LOG_FILE;
	lab[nlog] = logs[2]; val[nlog++] = UI_LOG_NONE;

	for (;;) {
		PageNew();
		step = (WORD)(ItemPitch(FALSE) + fh - 4);
		y = (WORD)((9 * fh + 18) / 5);
		firstLog = 0;
		if (allowPretend) {
			h = (WORD)(2 * step);
			Centred((STRPTR)"Installation Options", 0, W, y, RowY(1), TRUE);
			y += fh + 1;
			Bevel(8, y, (WORD)(W - 16), h, FALSE);
			AddItems(real, 2, FALSE, (WORD)(y - 1), h, 0, font, ix, iy);
			firstLog = 2;
			y += h + (2 * fh + 24) / 5;
		}
		h = (WORD)(nlog * step);
		Centred((STRPTR)"Log all actions to:", 0, W, y, RowY(1), TRUE);
		y += fh + 1;
		Bevel(8, y, (WORD)(W - 16), h, FALSE);
		{
			UWORD before = page.n;
			AddItems(lab, nlog, FALSE, (WORD)(y - 1), h, 0, font, lx, ly);
			for (i = before; i < page.n; i++) page.btn[i]->g.GadgetID += firstLog;
		}
		StdButtons();
		PageShow();
		for (;;) {
			if (allowPretend) for (i = 0; i < 2; i++) DrawRadio(ix[i], iy[i], i == (UWORD)*pretend);
			for (i = 0; i < nlog; i++) DrawRadio(lx[i], ly[i], val[i] == *logTo);
			do st = Step(&ev, (STRPTR)"Installation Options", (STRPTR)optionsHelp);
			while (st == ST_EVENT && ev.id != ID_PROCEED && ev.id < ID_ITEM);
			if (st != ST_EVENT) break;
			if (ev.id == ID_PROCEED) { PageDone(); return UI_OK; }
			i = (UWORD)(ev.id - ID_ITEM);
			if (i < firstLog) *pretend = i;
			else if (i - firstLog < nlog) *logTo = val[i - firstLog];
		}
		if (st == ST_ABORT) return UI_ABORT;
	}
}

/* --- simple pages -------------------------------------------------------- */

/* Text that needs more than one page is shown a page at a time. */
LONG UI_Message(STRPTR text, STRPTR help)
{
	struct Ev ev;
	UWORD st;
	if (!win) return UI_FAILED;
	for (;;) {
		WORD row = help ? 1 : 0;
		WORD room = (WORD)((RowY(row) - TopY()) / (fh + 1));
		UWORD total = Wrap(text, (WORD)(W - 24), MAX_LINES);
		if (total > room) {
			/* too long for the window: cut at the last line that fits */
			STRPTR rest = lines[room].s;
			STRPTR cut = lines[room - 1].s + lines[room - 1].len;
			char keep = *cut;
			LONG r;
			*cut = '\0';
			r = UI_Message(text, help);
			*cut = keep;
			if (r != UI_OK) return r;
			while (*rest == '\n') rest++;
			text = rest;
			if (!*text) return UI_OK;
			continue;
		}
		PageNew();
		Prompt(text, RowY(row));
		if (help) StdButtons();
		else {
			AddButton(&page, ID_PROCEED, X2(0), RowY(0), W2(), (STRPTR)"Proceed", FALSE);
			AddButton(&page, ID_ABORT, X2(1), RowY(0), W2(), AbortLabel(), FALSE);
		}
		PageShow();
		while ((st = Step(&ev, (STRPTR)"Message", help)) == ST_EVENT)
			if (ev.id == ID_PROCEED) { PageDone(); return UI_OK; }
		if (st == ST_ABORT) return UI_ABORT;
	}
}

LONG UI_Confirm(STRPTR text, STRPTR help, STRPTR proceedLabel)
{
	struct Ev ev;
	UWORD st;
	if (!win) return UI_FAILED;
	for (;;) {
		PageNew();
		Prompt(text, RowY(1));
		AddButton(&page, ID_PROCEED, X2(0), RowY(1), W2(), proceedLabel, FALSE);
		AddButton(&page, ID_SKIP, X2(1), RowY(1), W2(), (STRPTR)"Skip This Part", FALSE);
		AddButton(&page, ID_HELP, X2(0), RowY(0), W2(), (STRPTR)"Help...", FALSE);
		AddButton(&page, ID_ABORT, X2(1), RowY(0), W2(), AbortLabel(), FALSE);
		PageShow();
		while ((st = Step(&ev, (STRPTR)"This Step", help)) == ST_EVENT) {
			if (ev.id == ID_PROCEED) { PageDone(); return UI_OK; }
			if (ev.id == ID_SKIP) { PageDone(); return UI_SKIP; }
		}
		if (st == ST_ABORT) return UI_ABORT;
	}
}

LONG UI_AskBool(STRPTR prompt, STRPTR help, STRPTR yes, STRPTR no, BOOL *result)
{
	struct Ev ev;
	UWORD st;
	if (!win) return UI_FAILED;
	for (;;) {
		PageNew();
		Prompt(prompt, RowY(1));
		AddButton(&page, ID_PROCEED, X2(0), RowY(1), W2(), yes, FALSE);
		AddButton(&page, ID_NO, X2(1), RowY(1), W2(), no, FALSE);
		AddButton(&page, ID_HELP, X2(0), RowY(0), W2(), (STRPTR)"Help...", FALSE);
		AddButton(&page, ID_ABORT, X2(1), RowY(0), W2(), AbortLabel(), FALSE);
		PageShow();
		while ((st = Step(&ev, (STRPTR)"This Question", help)) == ST_EVENT)
			if (ev.id == ID_PROCEED || ev.id == ID_NO) {
				*result = ev.id == ID_PROCEED;
				PageDone();
				return UI_OK;
			}
		if (st == ST_ABORT) return UI_ABORT;
	}
}

LONG UI_AskChoice(STRPTR prompt, STRPTR help, STRPTR *labels, UWORD n, BOOL multi, LONG *value)
{
	WORD ix[MAX_ITEMS], iy[MAX_ITEMS], y;
	struct Ev ev;
	UWORD st, i;
	if (!win || n > MAX_ITEMS) return UI_FAILED;
	if (LongPrompt(prompt, (WORD)(RowY(1) - 3 * ItemPitch(multi))) != UI_OK) return UI_ABORT;
	for (;;) {
		PageNew();
		y = Prompt(prompt, (WORD)(RowY(1) - 3 * ItemPitch(multi)));
		Bevel(8, y, (WORD)(W - 16), (WORD)(RowY(1) - 2 - y), FALSE);
		AddItems(labels, n, multi, y, (WORD)(RowY(1) - 2 - y), 0, labelFont, ix, iy);
		for (i = 0; i < n; i++) {
			if (!labels[i][0]) continue;
			if (multi) DrawCheck(ix[i], iy[i], (*value >> i) & 1);
			else DrawRadio(ix[i], iy[i], i == (UWORD)*value);
		}
		StdButtons();
		PageShow();
		while ((st = Step(&ev, multi ? (STRPTR)"Option Selection" : (STRPTR)"Choice Selection", help)) == ST_EVENT) {
			if (ev.id == ID_PROCEED) { PageDone(); return UI_OK; }
			if (ev.id < ID_ITEM || ev.id >= ID_ITEM + n || ev.down) continue;
			i = (UWORD)(ev.id - ID_ITEM);
			if (multi) {
				*value ^= 1L << i;
				DrawCheck(ix[i], iy[i], (*value >> i) & 1);
			} else {
				DrawRadio(ix[*value], iy[*value], FALSE);
				*value = i;
				DrawRadio(ix[i], iy[i], TRUE);
			}
		}
		if (st == ST_ABORT) return UI_ABORT;
	}
}

LONG UI_AskString(STRPTR prompt, STRPTR help, STRPTR rangeText, char *buf, UWORD bufSize)
{
	struct Ev ev;
	UWORD st;
	WORD y;
	if (!win) return UI_FAILED;
	if (LongPrompt(prompt, (WORD)(RowY(1) - 2 * bh - 4)) != UI_OK) return UI_ABORT;
	for (;;) {
		struct Btn *s;
		PageNew();
		y = Prompt(prompt, (WORD)(RowY(1) - 2 * bh - 4));
		y = (WORD)((y + RowY(1)) / 2 - (fh + 1));
		StrFrame(8, y, (WORD)(W - 16));
		if (rangeText) Centred(rangeText, 0, W, (WORD)(y + bh + 2), RowY(1), FALSE);
		s = AddString(&page, ID_STR1, 8, y, (WORD)(W - 16), buf, bufSize);
		StdButtons();
		PageShow();
		if (s) ActivateGadget(&s->g, win, NULL);
		while ((st = Step(&ev, (STRPTR)"Text Entry", help)) == ST_EVENT)
			if (ev.id == ID_PROCEED) { PageDone(); return UI_OK; }
		if (st == ST_ABORT) return UI_ABORT;
	}
}

LONG UI_AskDisk(STRPTR prompt, STRPTR help, BOOL wrongDisk)
{
	struct Ev ev;
	UWORD st;
	WORD y;
	if (!win) return UI_FAILED;
	for (;;) {
		PageNew();
		y = Prompt(prompt, (WORD)(RowY(1) - 2 * (fh + 1)));
		if (wrongDisk) {
			y = (WORD)((y + RowY(1)) / 2 - (fh + 1));
			Centred((STRPTR)"Please insert correct disk to continue!", 0, W, y, RowY(1), TRUE);
		}
		StdButtons();
		PageShow();
		while ((st = Step(&ev, (STRPTR)"Disk Insertion", help)) == ST_EVENT)
			if (ev.id == ID_PROCEED) { PageDone(); return UI_OK; }
		if (st == ST_ABORT) return UI_ABORT;
	}
}

VOID UI_Final(STRPTR text)
{
	struct Ev ev;
	if (!win) return;
	PageNew();
	Prompt(text, RowY(0));
	AddButton(&page, ID_PROCEED, XMid(), RowY(0), W2(), (STRPTR)"Proceed", FALSE);
	PageShow();
	do WaitEvent(&ev); while (ev.id != ID_PROCEED);
	PageDone();
}

VOID UI_Working(STRPTR text)
{
	WORD y;
	if (!win) return;
	PageNew();
	y = Prompt((STRPTR)"Working on installation...", RowY(0));
	if (text && text[0]) Centred(text, 0, W, (WORD)(y + fh + 1), RowY(0), FALSE);
	Busy(TRUE);
}

/* --- drawer and file lists ----------------------------------------------- */

#define ENT_FILE   0
#define ENT_DRAWER 1
#define ENT_DEVICE 2
#define ENT_ASSIGN 3
#define ENT_PACKAGE 4      /* name, tab, what to show at the right */

struct Entry { struct Entry *next; UWORD idx; UBYTE type; char name[1]; };

struct List_ {
	struct Entry *all, **tab;
	LONG n, top;
	WORD y, h, rows;           /* the framed box, and lines in it */
	struct Btn *prop;
	struct Entry *sel;         /* shown as selected; may be NULL */
};

static VOID ListFree(struct List_ *l)
{
	struct Entry *e, *nx;
	for (e = l->all; e; e = nx) { nx = e->next; FreeVec(e); }
	if (l->tab) FreeVec(l->tab);
	l->all = NULL; l->tab = NULL; l->n = l->top = 0; l->sel = NULL;
}

static VOID ListAdd(struct List_ *l, UBYTE type, STRPTR a, STRPTR b)
{
	ULONG size = SLen(a) + SLen(b) + 1;
	struct Entry *e = AllocVec(sizeof(struct Entry) + size, MEMF_ANY);
	if (!e) return;
	e->type = type;
	e->idx = (UWORD)l->n;
	Put(e->name, Put(e->name, 0, size, a), size, b);
	e->next = l->all; l->all = e; l->n++;
}

static VOID ListSort(struct List_ *l)
{
	struct Entry *e;
	LONG i = 0, j, gap;
	if (l->tab) { FreeVec(l->tab); l->tab = NULL; }
	if (!l->n) return;
	l->tab = AllocVec(l->n * sizeof(struct Entry *), MEMF_ANY);
	if (!l->tab) { l->n = 0; return; }
	for (e = l->all; e; e = e->next) l->tab[i++] = e;
	for (gap = l->n / 2; gap > 0; gap /= 2)
		for (i = gap; i < l->n; i++) {
			e = l->tab[i];
			for (j = i; j >= gap; j -= gap) {
				struct Entry *o = l->tab[j - gap];
				LONG d = (LONG)o->type - (LONG)e->type;
				if (!d) d = CmpCI((STRPTR)o->name, (STRPTR)e->name);
				if (d <= 0) break;
				l->tab[j] = o;
			}
			l->tab[j] = e;
		}
}

/* Lists path, or its nearest parent that exists when it does not (yet). */
static BOOL IsIcon(STRPTR name)
{
	ULONG n = SLen(name);
	return n >= 5 && CmpCI(name + n - 5, (STRPTR)".info") == 0;
}

static VOID ListDrawer(struct List_ *l, STRPTR path, BOOL files)
{
	char p[NI_MAX_PATH];
	BPTR lock;
	struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, NULL);
	APTR old = NoRequests();

	ListFree(l);
	Put(p, 0, sizeof(p), path);
	while (!(lock = Lock((STRPTR)p, ACCESS_READ))) {
		LONG k = (LONG)SLen((STRPTR)p);
		if (!k || p[k - 1] == ':') break;
		if (p[k - 1] == '/') k--;
		while (k > 0 && p[k - 1] != '/' && p[k - 1] != ':') k--;
		if (k > 0 && p[k - 1] == '/') k--;
		p[k] = '\0';
	}
	if (lock) {
		if (fib && Examine(lock, fib) && fib->fib_DirEntryType > 0)
			while (ExNext(lock, fib)) {
				BOOL dir = fib->fib_DirEntryType > 0;
				/* icons are left out, as they go with their files */
				if (dir || (files && !IsIcon((STRPTR)fib->fib_FileName)))
					ListAdd(l, dir ? ENT_DRAWER : ENT_FILE, (STRPTR)fib->fib_FileName, (STRPTR)"");
			}
		UnLock(lock);
	}
	Requests(old);
	if (fib) FreeDosObject(DOS_FIB, fib);
	ListSort(l);
}

static VOID BStr(char *out, ULONG size, BPTR b)
{
	UBYTE *s = (UBYTE *)BADDR(b);
	ULONG i, n = s ? s[0] : 0;
	if (n > size - 2) n = size - 2;
	for (i = 0; i < n; i++) out[i] = s[i + 1];
	out[n++] = ':';
	out[n] = '\0';
}

/* Devices that have a volume in them, then the assigns. */
static VOID ListDrives(struct List_ *l)
{
	ULONG fl = LDF_DEVICES | LDF_VOLUMES | LDF_ASSIGNS | LDF_READ;
	struct DosList *head = LockDosList(fl), *d = head, *v;

	ListFree(l);
	while ((d = NextDosEntry(d, LDF_DEVICES | LDF_ASSIGNS)) != NULL) {
		char name[40], vol[48];
		BStr(name, sizeof(name), d->dol_Name);
		if (d->dol_Type != DLT_DEVICE) { ListAdd(l, ENT_ASSIGN, (STRPTR)name, (STRPTR)""); continue; }
		if (!d->dol_Task) continue;
		for (v = head; (v = NextDosEntry(v, LDF_VOLUMES)) != NULL; )
			if (v->dol_Task == d->dol_Task) {
				vol[0] = vol[1] = ' ';
				BStr(vol + 2, sizeof(vol) - 2, v->dol_Name);
				ListAdd(l, ENT_DEVICE, (STRPTR)name, (STRPTR)vol);
				break;
			}
	}
	UnLockDosList(fl);
	ListSort(l);
}

static VOID PackageLine(struct Entry *e, WORD y, BOOL sel)
{
	STRPTR name = (STRPTR)e->name, note = name;
	LONG nl, tl;
	WORD noteW, room;
	UBYTE pen = sel ? penFillText : penText;

	while (*note && *note != '\t') note++;
	nl = note - name;
	if (*note) note++;
	tl = (LONG)SLen(note);
	noteW = (WORD)TextLength(rp, (CONST_STRPTR)note, tl);
	room = (WORD)(W - 60 - noteW);
	if (sel) { SetAPen(rp, penFill); RectFill(rp, 10, y, W - 39, y + fh); }
	while (nl && TextLength(rp, (CONST_STRPTR)name, nl) > room) nl--;
	PutText(name, nl, 14, y, pen);
	PutText(note, tl, (WORD)(W - 42 - noteW), y, pen);
}

static VOID ListDraw(struct List_ *l)
{
	WORD i, y = (WORD)(l->y + 3);
	WORD maxw = (WORD)(W - 44 - 12);
	for (i = 0; i < l->rows; i++, y += fh + 1) {
		Erase(10, y, (WORD)(W - 48), (WORD)(fh + 1));
		if (l->top + i < l->n) {
			struct Entry *e = l->tab[l->top + i];
			STRPTR tag = e->type == ENT_DRAWER ? (STRPTR)"<DRW> " : e->type == ENT_ASSIGN ? (STRPTR)"<ASN> " : (STRPTR)"";
			WORD x = 14, tl = (WORD)TextLength(rp, (CONST_STRPTR)tag, SLen(tag));
			LONG len = (LONG)SLen((STRPTR)e->name);
			if (e->type == ENT_PACKAGE) { PackageLine(e, y, e == l->sel); continue; }
			if (*tag) PutText(tag, SLen(tag), x, y, penHiText);
			while (len && TextLength(rp, (CONST_STRPTR)e->name, len) > maxw - tl) len--;
			PutText((STRPTR)e->name, len, (WORD)(x + tl), y, penText);
		}
	}
}

static VOID ListKnob(struct List_ *l)
{
	struct PropExtra *pe;
	LONG hidden = l->n - l->rows;
	ULONG body = MAXBODY, pot = 0;
	if (!l->prop) return;
	pe = (struct PropExtra *)(l->prop + 1);
	if (hidden > 0) {
		body = (ULONG)l->rows * MAXBODY / (ULONG)l->n;
		pot = (ULONG)l->top * MAXPOT / (ULONG)hidden;
	}
	NewModifyProp(&l->prop->g, win, NULL, pe->pi.Flags, 0, (UWORD)pot, MAXBODY, (UWORD)body, 1);
}

static VOID ListScroll(struct List_ *l, LONG top, BOOL knob)
{
	if (top > l->n - l->rows) top = l->n - l->rows;
	if (top < 0) top = 0;
	if (top == l->top) return;
	l->top = top;
	ListDraw(l);
	if (knob) ListKnob(l);
}

static VOID ListFromKnob(struct List_ *l)
{
	struct PropExtra *pe = (struct PropExtra *)(l->prop + 1);
	LONG hidden = l->n - l->rows;
	if (hidden > 0)
		ListScroll(l, (LONG)(((ULONG)pe->pi.VertPot * (ULONG)hidden + MAXPOT / 2) / MAXPOT), FALSE);
}

/* The least a list needs above its label: two lines, and the two arrows. */
static WORD ListMinH(VOID) { return Max((WORD)(2 * (fh + 1) + 4), 24); }

/* Box from y to (not including) bottom, with slider and arrows. */
static VOID ListPlace(struct List_ *l, WORD y, WORD bottom)
{
	WORD x = (WORD)(W - 32);
	struct Btn *b;
	struct PropExtra *pe;

	l->y = y; l->h = (WORD)(bottom - y);
	l->rows = (WORD)((l->h - 2) / (fh + 1));
	Bevel(8, y, (WORD)(W - 44), l->h, FALSE);
	if (l->h >= 24) Bevel(x, y, 24, (WORD)(l->h - 22), FALSE);
	b = NewGad(&page, ID_LINE, 10, (WORD)(y + 1), (WORD)(W - 48), (WORD)(l->h - 2), 0);
	if (b) b->g.Activation = GACT_RELVERIFY | GACT_IMMEDIATE;
	b = l->h < 30 ? NULL : NewGad(&page, ID_SLIDER, (WORD)(x + 4), (WORD)(y + 2), 16, (WORD)(l->h - 26), sizeof(struct PropExtra));
	l->prop = b;
	if (b) {
		pe = (struct PropExtra *)(b + 1);
		b->g.GadgetType = GTYP_PROPGADGET;
		b->g.Flags = GFLG_GADGIMAGE;
		b->g.Activation = GACT_RELVERIFY | GACT_IMMEDIATE | GACT_FOLLOWMOUSE;
		b->g.GadgetRender = &pe->im;
		b->g.SpecialInfo = &pe->pi;
		pe->pi.Flags = AUTOKNOB | FREEVERT | PROPNEWLOOK | PROPBORDERLESS;
		pe->pi.HorizBody = pe->pi.VertBody = MAXBODY;
	}
	AddArrow(&page, ID_UP, x, (WORD)(bottom - 22), FALSE);
	AddArrow(&page, ID_DOWN, x, (WORD)(bottom - 11), TRUE);
}

/* Slider, arrows: TRUE if the event was one of the list's own. */
static BOOL ListEvent(struct List_ *l, struct Ev *ev, WORD *held)
{
	switch (ev->id) {
	case ID_SLIDER:
		if (l->prop) ListFromKnob(l);
		return TRUE;
	case ID_UP: case ID_DOWN:
		*held = ev->down ? (ev->id == ID_UP ? -1 : 1) : 0;
		if (ev->down) ListScroll(l, l->top + *held, TRUE);
		return TRUE;
	case 0:
		if (*held) ListScroll(l, l->top + *held, TRUE);
		return TRUE;
	}
	return FALSE;
}

/* the entry on the clicked line, or NULL */
static struct Entry *ListHit(struct List_ *l, struct Ev *ev)
{
	WORD row = (WORD)((ev->y - l->y - 3) / (fh + 1));
	if (ev->y < l->y + 3 || row >= l->rows || l->top + row >= l->n) return NULL;
	return l->tab[l->top + row];
}

static VOID RealName(char *path, UWORD size)
{
	char real[NI_MAX_PATH];
	APTR old = NoRequests();
	BPTR lock = Lock((STRPTR)path, ACCESS_READ);
	if (lock) {
		if (NameFromLock(lock, (STRPTR)real, sizeof(real))) Put(path, 0, size, (STRPTR)real);
		UnLock(lock);
	}
	Requests(old);
}

static VOID EnterEntry(struct Entry *e, char *path, UWORD size)
{
	if (e->type == ENT_DRAWER) {
		AddPart((STRPTR)path, (STRPTR)e->name, size);
		RealName(path, size);
	} else {
		ULONG i;
		for (i = 0; e->name[i] && e->name[i] != ':' && i < size - 2u; i++) path[i] = e->name[i];
		path[i++] = ':';
		path[i] = '\0';
		if (e->type == ENT_DEVICE) RealName(path, size);
	}
}

static VOID GoParent(char *path, UWORD size)
{
	APTR old = NoRequests();
	BPTR lock = Lock((STRPTR)path, ACCESS_READ), up;
	if (lock) {
		up = ParentDir(lock);
		UnLock(lock);
		if (up) {
			char real[NI_MAX_PATH];
			if (NameFromLock(up, (STRPTR)real, sizeof(real))) Put(path, 0, size, (STRPTR)real);
			UnLock(up);
		}
	} else {       /* not there yet: cut the last part off */
		LONG k = (LONG)SLen((STRPTR)path);
		if (k && path[k - 1] == '/') k--;
		while (k > 0 && path[k - 1] != '/' && path[k - 1] != ':') k--;
		if (k > 0 && path[k - 1] == '/') k--;
		if (k > 0) path[k] = '\0';
	}
	Requests(old);
}

/* Change the text of a string gadget on the current page. */
static VOID SetString(struct Btn *b, char *buf, STRPTR text, UWORD size)
{
	struct StringInfo *si;
	if (!b) { Put(buf, 0, size, text); return; }
	RemoveGadget(win, &b->g);
	if (text != (STRPTR)buf) Put(buf, 0, size, text);
	si = (struct StringInfo *)b->g.SpecialInfo;
	si->BufferPos = si->DispPos = 0;
	AddGadget(win, &b->g, (UWORD)-1);
	RefreshGList(&b->g, win, NULL, 1);
}

static BOOL MakeDrawerIcon(STRPTR path);

static char madeDrawer[NI_MAX_PATH];     /* the last one, by its full name */

BOOL UI_MadeDrawer(STRPTR fullName)
{
	return madeDrawer[0] && CmpCI((STRPTR)madeDrawer, fullName) == 0;
}

/* The "Make New Drawer..." requester; TRUE if path now names a new drawer. */
static BOOL MakeDrawer(char *path, UWORD size)
{
	static struct ReqBox q;
	static char name[NI_MAX_PATH];
	struct Ev ev;
	struct Btn *s, *c;
	STRPTR lab = (STRPTR)"Create icon for drawer";
	BOOL icon = TRUE, ok = FALSE;
	WORD w = ReqBtnW(), sy, cx, cy, tw;

	Put(name, 0, sizeof(name), (STRPTR)path);
	ReqInit(&q);
	sy = (WORD)(ReqBtnY() - 2 * fh - 7);
	cy = (WORD)((27 * fh + 114) / 5);
	tw = (WORD)TextLength(rp, (CONST_STRPTR)lab, SLen(lab));
	cx = (WORD)((ReqW() - 24 - tw) / 2);
	c = NewGad(&q.pg, ID_ITEM, cx, cy, 21, CheckH(), 0);
	s = AddString(&q.pg, ID_STR1, 4, sy, (WORD)(ReqW() - 8), name, sizeof(name));
	AddButton(&q.pg, ID_PROCEED, 4, ReqBtnY(), w, (STRPTR)"Proceed", FALSE);
	AddButton(&q.pg, ID_ABORT, (WORD)(8 + w), ReqBtnY(), w, (STRPTR)"Cancel", FALSE);
	if (c && s && ReqShow(&q)) {
		ReqText((STRPTR)"Make New Drawer...",
			(STRPTR)"Enter the complete pathname of the new drawer you wish to make. An icon "
			"for the new drawer will also be created unless you select otherwise.");
		DrawCheck(cx, cy, icon);
		PutText(lab, SLen(lab), (WORD)(cx + 24), (WORD)(cy + (CheckH() - fh) / 2), penText);
		Centred((STRPTR)"Enter the Complete Path of New Directory:", 0, ReqW(), (WORD)(sy - fh - 1), sy, TRUE);
		StrFrame(4, sy, (WORD)(ReqW() - 8));
		RefreshGList(&s->g, win, &q.r, 1);
		ActivateGadget(&s->g, win, &q.r);
		for (;;) {
			WaitEvent(&ev);
			if (ev.id == ID_ABORT) break;
			if (ev.id == ID_ITEM && !ev.down) { icon = !icon; DrawCheck(cx, cy, icon); }
			if (ev.id == ID_PROCEED) {
				APTR old = NoRequests();
				BPTR lock = CreateDir((STRPTR)name);
				Requests(old);
				if (lock) {
					UnLock(lock);
					if (icon) MakeDrawerIcon((STRPTR)name);
					Put(madeDrawer, 0, sizeof(madeDrawer), (STRPTR)name);
					RealName(madeDrawer, sizeof(madeDrawer));
					Put(path, 0, size, (STRPTR)name);
					ok = TRUE;
					break;
				}
				UI_Notice((STRPTR)"Sorry... an Error Has Occurred!",
					(STRPTR)"The drawer could not be made. Check that the path is right, that the "
					"disk is not write protected, and that there is no drawer with that name already.");
			}
		}
	}
	ReqEnd(&q);
	return ok;
}

static BOOL MakeDrawerIcon(STRPTR path)
{
	struct Library *IconBase = OpenLibrary((STRPTR)"icon.library", 37);
	struct DiskObject *o;
	BOOL ok = FALSE;
	if (!IconBase) return FALSE;
	o = GetDefDiskObject(WBDRAWER);
	if (o) { ok = PutDiskObject(path, o); FreeDiskObject(o); }
	CloseLibrary(IconBase);
	return ok;
}

static LONG AskDirPage(STRPTR prompt, STRPTR help, char *path, UWORD size, BOOL canCancel)
{
	static struct List_ l;
	static char buf[NI_MAX_PATH];
	struct Ev ev;
	UWORD st;
	WORD held = 0;
	BOOL drives = FALSE;
	LONG result = UI_ABORT;

	if (LongPrompt(prompt, (WORD)(RowY(3) - fh - 1 - ListMinH())) != UI_OK) return UI_ABORT;
	Put(buf, 0, sizeof(buf), (STRPTR)path);
	for (;;) {
		struct Btn *s;
		WORD y, label = (WORD)(RowY(3) - fh - 1);
		PageNew();
		y = Prompt(prompt, (WORD)(label - ListMinH()));
		ListPlace(&l, y, (WORD)(label - 2));
		Centred((STRPTR)"Selected Drawer", 0, W, label, RowY(3), TRUE);
		StrFrame(8, RowY(3), (WORD)(W - 16));
		s = AddString(&page, ID_STR1, 8, RowY(3), (WORD)(W - 16), buf, sizeof(buf));
		AddButton(&page, ID_PROCEED, X3(0), RowY(2), W3(), (STRPTR)"Proceed", FALSE);
		AddButton(&page, ID_PARENT, X3(1), RowY(2), W3(), (STRPTR)"Parent Drawer", FALSE);
		AddButton(&page, ID_DRIVES, X3(2), RowY(2), W3(), (STRPTR)"Show Drives", FALSE);
		AddButton(&page, ID_MAKEDIR, X2(0), RowY(1), W2(), (STRPTR)"Make New Drawer...", FALSE);
		AddButton(&page, canCancel ? ID_NO : ID_ABORT, X2(1), RowY(1), W2(),
			canCancel ? (STRPTR)"Cancel" : AbortLabel(), FALSE);
		AddButton(&page, ID_HELP, XMid(), RowY(0), W2(), (STRPTR)"Help...", FALSE);
		PageShow();
		if (drives) ListDrives(&l); else ListDrawer(&l, (STRPTR)buf, FALSE);
		ListDraw(&l);
		ListKnob(&l);
		if (s) ActivateGadget(&s->g, win, NULL);

		while ((st = Step(&ev, (STRPTR)"Select Drawer", help)) == ST_EVENT) {
			BOOL rescan = FALSE;
			if (ListEvent(&l, &ev, &held)) continue;
			switch (ev.id) {
			case ID_LINE:
				if (ev.down) {
					struct Entry *e = ListHit(&l, &ev);
					if (!e) break;
					EnterEntry(e, buf, sizeof(buf));
					drives = FALSE; rescan = TRUE;
				}
				break;
			case ID_STR1:   drives = FALSE; rescan = TRUE; break;
			case ID_PARENT: if (!drives) GoParent(buf, sizeof(buf)); drives = FALSE; rescan = TRUE; break;
			case ID_DRIVES: drives = TRUE; rescan = TRUE; break;
			case ID_MAKEDIR:
				if (MakeDrawer(buf, sizeof(buf))) { drives = FALSE; rescan = TRUE; }
				break;
			case ID_NO:
				result = UI_SKIP;
				goto out;
			case ID_PROCEED:
				if (!buf[0]) break;
				Put(path, 0, size, (STRPTR)buf);
				result = UI_OK;
				goto out;
			}
			if (rescan) {
				SetString(s, buf, (STRPTR)buf, sizeof(buf));
				if (drives) ListDrives(&l); else ListDrawer(&l, (STRPTR)buf, FALSE);
				ListDraw(&l);
				ListKnob(&l);
			}
		}
		if (st == ST_ABORT) break;
	}
out:
	ListFree(&l);
	if (result != UI_ABORT) PageDone();
	return result;
}

LONG UI_AskDir(STRPTR prompt, STRPTR help, char *path, UWORD pathSize)
{
	return win ? AskDirPage(prompt, help, path, pathSize, FALSE) : UI_FAILED;
}

LONG UI_AskFile(STRPTR prompt, STRPTR help, char *path, UWORD pathSize)
{
	static struct List_ l;
	static char dir[NI_MAX_PATH], file[110];
	struct Ev ev;
	UWORD st;
	WORD held = 0;
	BOOL drives = FALSE;
	LONG result = UI_ABORT;

	if (!win) return UI_FAILED;
	if (LongPrompt(prompt, (WORD)(RowY(2) - bh - 1 - 2 * (fh + 1) - ListMinH())) != UI_OK) return UI_ABORT;
	{       /* a default naming a file preselects it */
		struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, NULL);
		APTR old = NoRequests();
		BPTR lock = Lock((STRPTR)path, ACCESS_READ);
		BOOL isDir = !path[0];
		if (lock) {
			if (fib && Examine(lock, fib)) isDir = fib->fib_DirEntryType > 0;
			UnLock(lock);
		}
		Requests(old);
		if (fib) FreeDosObject(DOS_FIB, fib);
		Put(dir, 0, sizeof(dir), (STRPTR)path);
		file[0] = '\0';
		if (!isDir) {
			STRPTR f = FilePart((STRPTR)dir);
			Put(file, 0, sizeof(file), f);
			*(char *)PathPart((STRPTR)dir) = '\0';
		}
	}
	for (;;) {
		struct Btn *sd, *sf;
		WORD y, lab2 = (WORD)(RowY(2) - fh - 1), y1 = (WORD)(lab2 - bh - 1), lab1 = (WORD)(y1 - fh - 1);
		PageNew();
		y = Prompt(prompt, (WORD)(lab1 - ListMinH()));
		ListPlace(&l, y, (WORD)(lab1 - 2));
		Centred((STRPTR)"Current Drawer", 0, W, lab1, y1, TRUE);
		StrFrame(8, y1, (WORD)(W - 16));
		Centred((STRPTR)"Selected File", 0, W, lab2, RowY(2), TRUE);
		StrFrame(8, RowY(2), (WORD)(W - 16));
		sd = AddString(&page, ID_STR1, 8, y1, (WORD)(W - 16), dir, sizeof(dir));
		sf = AddString(&page, ID_STR2, 8, RowY(2), (WORD)(W - 16), file, sizeof(file));
		AddButton(&page, ID_PROCEED, X3(0), RowY(1), W3(), (STRPTR)"Proceed", FALSE);
		AddButton(&page, ID_PARENT, X3(1), RowY(1), W3(), (STRPTR)"Parent Drawer", FALSE);
		AddButton(&page, ID_DRIVES, X3(2), RowY(1), W3(), (STRPTR)"Show Drives", FALSE);
		AddButton(&page, ID_HELP, X2(0), RowY(0), W2(), (STRPTR)"Help...", FALSE);
		AddButton(&page, ID_ABORT, X2(1), RowY(0), W2(), AbortLabel(), FALSE);
		PageShow();
		if (drives) ListDrives(&l); else ListDrawer(&l, (STRPTR)dir, TRUE);
		ListDraw(&l);
		ListKnob(&l);
		if (sf) ActivateGadget(&sf->g, win, NULL);

		while ((st = Step(&ev, (STRPTR)"Select File", help)) == ST_EVENT) {
			BOOL rescan = FALSE;
			if (ListEvent(&l, &ev, &held)) continue;
			switch (ev.id) {
			case ID_LINE:
				if (ev.down) {
					struct Entry *e = ListHit(&l, &ev);
					if (!e) break;
					if (e->type == ENT_FILE) SetString(sf, file, (STRPTR)e->name, sizeof(file));
					else { EnterEntry(e, dir, sizeof(dir)); drives = FALSE; rescan = TRUE; }
				}
				break;
			case ID_STR1:   drives = FALSE; rescan = TRUE; break;
			case ID_PARENT: if (!drives) GoParent(dir, sizeof(dir)); drives = FALSE; rescan = TRUE; break;
			case ID_DRIVES: drives = TRUE; rescan = TRUE; break;
			case ID_PROCEED:
				Put(path, 0, pathSize, (STRPTR)dir);
				if (file[0]) AddPart((STRPTR)path, (STRPTR)file, pathSize);
				result = UI_OK;
				goto out;
			}
			if (rescan) {
				SetString(sd, dir, (STRPTR)dir, sizeof(dir));
				if (drives) ListDrives(&l); else ListDrawer(&l, (STRPTR)dir, TRUE);
				ListDraw(&l);
				ListKnob(&l);
			}
		}
		if (st == ST_ABORT) break;
	}
out:
	ListFree(&l);
	if (result != UI_ABORT) PageDone();
	return result;
}

/* --- installed software ---------------------------------------------------- */

VOID UI_Wait(STRPTR text)
{
	if (!win) return;
	PageNew();
	Prompt(text, RowY(0));
	PageShow();
}

LONG UI_PickPackage(STRPTR prompt, STRPTR *names, UWORD n, LONG *picked)
{
	static struct List_ l;
	struct Ev ev;
	WORD held = 0;
	UWORD i;
	LONG result = -1;

	if (!win) return UI_FAILED;
	ListFree(&l);
	for (i = 0; i < n; i++) ListAdd(&l, ENT_PACKAGE, names[i], (STRPTR)"");
	ListSort(&l);
	if (l.n) l.sel = l.tab[0];
	for (i = 0; i < l.n; i++) if (l.tab[i]->idx == (UWORD)*picked) l.sel = l.tab[i];
	while (result < 0) {
		WORD y;
		PageNew();
		y = Prompt(prompt, (WORD)(RowY(1) - 2 - ListMinH()));
		ListPlace(&l, (WORD)(y + 2), (WORD)(RowY(1) - 3));
		AddButton(&page, ID_INFO, X2(0), RowY(1), W2(), (STRPTR)"Info...", !l.sel);
		AddButton(&page, ID_REMOVE, X2(1), RowY(1), W2(), (STRPTR)"Uninstall...", !l.sel);
		AddButton(&page, ID_ABOUT, X2(0), RowY(0), W2(), (STRPTR)"About...", FALSE);
		AddButton(&page, ID_ABORT, X2(1), RowY(0), W2(), (STRPTR)"Quit", FALSE);
		PageShow();
		for (i = 0; i < l.n && l.tab[i] != l.sel; i++) ;
		if (i < l.n && (i < l.top || i >= l.top + l.rows)) l.top = i;
		if (l.top > l.n - l.rows) l.top = l.n - l.rows;
		if (l.top < 0) l.top = 0;
		ListDraw(&l);
		ListKnob(&l);
		for (;;) {
			WaitEvent(&ev);
			if (ListEvent(&l, &ev, &held)) continue;
			if (ev.id == ID_LINE && ev.down) {
				struct Entry *e = ListHit(&l, &ev);
				if (e && e != l.sel) { l.sel = e; ListDraw(&l); }
			}
			if (ev.id == ID_ABOUT) { AboutScreen((STRPTR)"Back to List"); break; }
			if (ev.id == ID_INFO) { result = UI_INFO; break; }
			if (ev.id == ID_REMOVE) { result = UI_REMOVE; break; }
			if (ev.id == ID_ABORT) { result = UI_ABORT; break; }
		}
	}
	if (l.sel) *picked = l.sel->idx;
	ListFree(&l);
	return result;
}

/* --- copying -------------------------------------------------------------- */

static LONG ConfirmCopyPage(STRPTR prompt, STRPTR help, STRPTR *names, UBYTE *selected, UWORD n,
	char *dest, UWORD destSize, UWORD *shownOut)
{
	static char buf[NI_MAX_PATH];
	WORD ix[MAX_ITEMS], iy[MAX_ITEMS];
	struct Ev ev;
	UWORD st, i, shown;

	if (!win) return UI_FAILED;
	if (LongPrompt(prompt, (WORD)(RowY(3) - fh - 37)) != UI_OK) return UI_ABORT;
	Put(buf, 0, sizeof(buf), (STRPTR)dest);
	for (;;) {
		struct Btn *s;
		WORD y, h, label = (WORD)(RowY(3) - fh - 1);
		PageNew();
		y = Prompt(prompt, (WORD)(label - 3 * 12));
		h = (WORD)(label - 2 - y);
		Bevel(8, y, (WORD)(W - 16), h, FALSE);
		shown = (UWORD)(3 * ((h - 2) / ItemPitch(TRUE)));
		if (shown > n) shown = n;
		if (shown > MAX_ITEMS) shown = MAX_ITEMS;
		*shownOut = shown;
		AddItems(names, shown, TRUE, y, h, 0, font, ix, iy);
		for (i = 0; i < shown; i++) DrawCheck(ix[i], iy[i], selected[i]);
		Centred((STRPTR)"Destination Drawer to Copy to:", 0, W, label, RowY(3), TRUE);
		StrFrame(8, RowY(3), (WORD)(W - 16));
		s = AddString(&page, ID_STR1, 8, RowY(3), (WORD)(W - 16), buf, sizeof(buf));
		AddButton(&page, ID_PROCEED, X2(0), RowY(2), W2(), (STRPTR)"Proceed with Copy", FALSE);
		AddButton(&page, ID_SKIP, X2(1), RowY(2), W2(), (STRPTR)"Skip This Part", FALSE);
		AddButton(&page, ID_CHANGE, X2(0), RowY(1), W2(), (STRPTR)"Change Destination", FALSE);
		AddButton(&page, ID_ABORT, X2(1), RowY(1), W2(), AbortLabel(), FALSE);
		AddButton(&page, ID_HELP, XMid(), RowY(0), W2(), (STRPTR)"Help...", FALSE);
		PageShow();
		if (s) ActivateGadget(&s->g, win, NULL);
		while ((st = Step(&ev, (STRPTR)"Copying Files", help)) == ST_EVENT) {
			if (ev.id >= ID_ITEM && ev.id < ID_ITEM + shown && !ev.down) {
				i = (UWORD)(ev.id - ID_ITEM);
				selected[i] = !selected[i];
				DrawCheck(ix[i], iy[i], selected[i]);
			}
			if (ev.id == ID_SKIP) { PageDone(); return UI_SKIP; }
			if (ev.id == ID_PROCEED && buf[0]) {
				Put(dest, 0, destSize, (STRPTR)buf);
				PageDone();
				return UI_OK;
			}
			if (ev.id == ID_CHANGE) {
				AskDirPage((STRPTR)"Select New Destination Drawer", help, buf, sizeof(buf), TRUE);
				break;
			}
		}
		if (st == ST_ABORT) return UI_ABORT;
	}
}

/* As many pages as the names need. */
LONG UI_ConfirmCopy(STRPTR prompt, STRPTR help, STRPTR *names, UBYTE *selected, UWORD n,
	char *dest, UWORD destSize)
{
	UWORD at = 0, shown = 0;
	LONG r;
	do {
		r = ConfirmCopyPage(prompt, help, names + at, selected + at, (UWORD)(n - at), dest, destSize, &shown);
		at += shown;
	} while (r == UI_OK && shown && at < n);
	return r;
}

static struct {
	struct ReqBox q;
	BOOL on, busy;              /* the box is up; a copy is going on */
	ULONG total, done, cur, curDone;
	WORD drawn, drawerY;
	char drawer[NI_MAX_PATH];   /* as shown */
} cp;

static WORD BarX(VOID) { return 62; }
static WORD BarY(VOID) { return (WORD)(10 * fh + 4); }
static WORD BarW(VOID) { return (WORD)(ReqW() - 124); }

/* a * w / total without overflowing 32 bits */
static WORD Part(ULONG a, WORD w)
{
	ULONG t = cp.total;
	while (t > 0x3FFFFFUL) { t >>= 1; a >>= 1; }
	if (!t) return 0;
	if (a > t) a = t;
	return (WORD)(a * (ULONG)w / t);
}

/* Finished files in the fill colour, what the current one adds in white. */
static VOID DrawBar(BOOL all)
{
	WORD x = (WORD)(BarX() + 2), y = (WORD)(BarY() + 1), h = (WORD)(fh + 1), w = (WORD)(BarW() - 4);
	WORD a = Part(cp.done, w), b = Part(cp.done + cp.curDone, w);
	if (!all && b == cp.drawn) return;
	if (all && a) { SetAPen(rp, penFill); RectFill(rp, x, y, x + a - 1, y + h - 1); }
	if (b > a) { SetAPen(rp, penHi); RectFill(rp, x + a, y, x + b - 1, y + h - 1); }
	cp.drawn = b;
}

VOID UI_CopyBegin(ULONG totalBytes)
{
	if (!win || cp.busy) return;
	cp.busy = TRUE;
	cp.total = totalBytes;
	cp.done = cp.cur = cp.curDone = 0;
	cp.drawn = 0;
	if (cp.on) {                /* still up from the previous statement */
		Erase((WORD)(BarX() + 2), (WORD)(BarY() + 1), (WORD)(BarW() - 4), (WORD)(fh + 1));
		return;
	}
	cp.drawer[0] = '\0';
	ReqInit(&cp.q);
	AddButton(&cp.q.pg, ID_ABORT, (WORD)((ReqW() - ReqBtnW()) / 2), ReqBtnY(), ReqBtnW(), AbortLabel(), FALSE);
	if (!ReqShow(&cp.q)) { ReqEnd(&cp.q); return; }
	cp.on = TRUE;
	Bevel(BarX(), BarY(), BarW(), (WORD)(fh + 3), TRUE);
	Busy(TRUE);
}

VOID UI_CopyFile(STRPTR name, STRPTR drawer, ULONG size)
{
	WORD y = (WORD)(2 + fh + 1), nameY;
	char path[NI_MAX_PATH];
	if (!cp.on) return;
	cp.done += cp.cur;
	cp.cur = size;
	cp.curDone = 0;
	Put(path, 0, sizeof(path), drawer);
	RealName(path, sizeof(path));
	/* the same drawer again: only the name changes, so nothing else blinks */
	if (cp.drawer[0] && CmpCI((STRPTR)cp.drawer, (STRPTR)path) == 0) {
		nameY = (WORD)(y + fh + 1);
		Erase(2, nameY, (WORD)(ReqW() - 4), (WORD)(cp.drawerY - nameY));
		if (Centred(name, 0, ReqW(), nameY, cp.drawerY, FALSE) <= cp.drawerY) {
			DrawBar(TRUE);
			return;
		}
	}
	Erase(2, y, (WORD)(ReqW() - 4), (WORD)(BarY() - y));
	y = Centred((STRPTR)"Copying file:", 0, ReqW(), y, BarY(), TRUE);
	y = Centred(name, 0, ReqW(), y, BarY(), FALSE);
	cp.drawerY = y;
	y = Centred((STRPTR)"To drawer:", 0, ReqW(), (WORD)(y + fh + 1), BarY(), TRUE);
	Centred((STRPTR)path, 0, ReqW(), y, BarY(), FALSE);
	Put(cp.drawer, 0, sizeof(cp.drawer), (STRPTR)path);
	DrawBar(TRUE);
}

BOOL UI_CopyTick(ULONG bytes)
{
	if (cp.on) { cp.curDone += bytes; DrawBar(FALSE); }
	return UI_Poll();
}

/* The box stays up: scripts often copy one file per statement, and closing
 * and opening it every time flickers.  The next page takes it away. */
VOID UI_CopyEnd(VOID) { cp.busy = FALSE; }

static VOID CopyBoxClose(VOID)
{
	cp.busy = FALSE;
	if (!cp.on) return;
	ReqEnd(&cp.q);
	cp.on = FALSE;
}

static VOID CopyBoxIdleClose(VOID) { if (!cp.busy) CopyBoxClose(); }

/* While the script is working: has the user asked to stop? */
BOOL UI_Poll(VOID)
{
	struct Ev ev;
	if (!win) return TRUE;
	while (!abortAsked && NextEvent(&ev))
		if (ev.id == ID_ABORT && ConfirmAbort()) abortAsked = TRUE;
	return !abortAsked;
}

/* --- opening and closing --------------------------------------------------- */

BOOL UI_IsOpen(VOID) { return win != NULL; }
VOID UI_SetEnv(struct NIEnv *env) { uiEnv = env; }
VOID UI_SetApp(STRPTR name) { Put(appNameBuf, 0, sizeof(appNameBuf), name); }

VOID UI_SetPercent(LONG pct)
{
	percent = pct;
	if (win) SetTitle(isBusy);
}

VOID UI_Close(VOID)
{
	struct Message *m;
	if (win) {
		CopyBoxClose();
		PageFree(&page);
		while ((m = GetMsg(win->UserPort)) != NULL) ReplyMsg(m);
		CloseWindow(win);
		win = NULL;
	}
	if (dri) { FreeScreenDrawInfo(scr, dri); dri = NULL; }
	if (scr) { UnlockPubScreen(NULL, scr); scr = NULL; }
	if (ownFont) { CloseFont(ownFont); ownFont = NULL; }
	if (GfxBase) { CloseLibrary((struct Library *)GfxBase); GfxBase = NULL; }
	if (IntuitionBase) { CloseLibrary((struct Library *)IntuitionBase); IntuitionBase = NULL; }
	uiEnv = NULL;
}

static VOID Measure(VOID)
{
	WORD cols = (font->tf_Flags & FPF_PROPORTIONAL) ? 62 : 56;
	fh = font->tf_YSize;
	bh = (WORD)(fh + 5);
	W = (WORD)(cols * Max(font->tf_XSize, 8));
	H = (WORD)(borT + 16 * fh + 20);
}

BOOL UI_Open(STRPTR title)
{
	percent = -1;
	abortAsked = FALSE;
	Put(titleBase, Put(titleBase, 0, sizeof(titleBase), (STRPTR)TITLE_MARK),
	    sizeof(titleBase), title);
	appNameBuf[0] = '\0';

	IntuitionBase = (struct IntuitionBase *)OpenLibrary((STRPTR)"intuition.library", 37);
	GfxBase = (struct GfxBase *)OpenLibrary((STRPTR)"graphics.library", 37);
	if (IntuitionBase && GfxBase) scr = LockPubScreen(NULL);
	if (scr) dri = GetScreenDrawInfo(scr);
	if (!dri) { UI_Close(); return FALSE; }

	penText   = (UBYTE)dri->dri_Pens[TEXTPEN];
	penHi     = (UBYTE)dri->dri_Pens[SHINEPEN];
	penLo     = (UBYTE)dri->dri_Pens[SHADOWPEN];
	penFill   = (UBYTE)dri->dri_Pens[FILLPEN];
	penHiText = (UBYTE)dri->dri_Pens[HIGHLIGHTTEXTPEN];
	penBack   = (UBYTE)dri->dri_Pens[BACKGROUNDPEN];
	penFillText = (UBYTE)dri->dri_Pens[FILLTEXTPEN];

	labelFont = GfxBase->DefaultFont;
	font = dri->dri_Font;
	fontAttr = *scr->Font;
	borT = (WORD)(scr->WBorTop + scr->Font->ta_YSize + 1);
	Measure();
	if (W > scr->Width || H > scr->Height) {
		static const char topaz[] = "topaz.font";
		fontAttr.ta_Name = (STRPTR)topaz;
		fontAttr.ta_YSize = 8;
		fontAttr.ta_Style = FS_NORMAL;
		fontAttr.ta_Flags = FPF_ROMFONT;
		ownFont = OpenFont(&fontAttr);
		if (!ownFont) { UI_Close(); return FALSE; }
		font = labelFont = ownFont;
		Measure();
	}
	if (labelFont->tf_YSize > fh) labelFont = font;   /* would not fit the line pitch */

	{
		struct TagItem wt[] = {
			{ WA_Left,         (ULONG)Max(0, (WORD)((scr->Width - W) / 2)) },
			{ WA_Top,          (ULONG)Max(0, (WORD)((scr->Height - H) / 2)) },
			{ WA_Width,        (ULONG)W },
			{ WA_Height,       (ULONG)H },
			{ WA_Title,        (ULONG)titleBase },
			{ WA_PubScreen,    (ULONG)scr },
			{ WA_DragBar,      TRUE },
			{ WA_DepthGadget,  TRUE },
			{ WA_Activate,     TRUE },
			{ WA_SmartRefresh, TRUE },
			{ WA_NoCareRefresh, TRUE },
			{ WA_IDCMP,        IDCMP_GADGETUP | IDCMP_GADGETDOWN | IDCMP_RAWKEY |
			                   IDCMP_MOUSEMOVE | IDCMP_INTUITICKS },
			{ TAG_DONE, 0 }
		};
		win = OpenWindowTagList(NULL, wt);
	}
	if (!win) { UI_Close(); return FALSE; }
	rp = win->RPort;
	SetFont(rp, font);
	Busy(TRUE);
	return TRUE;
}
