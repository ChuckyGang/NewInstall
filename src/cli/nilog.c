/* nilog.c -- per-run transcript log, see nilog.h. */
#include <exec/types.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include "nilog.h"

static BPTR  logFH = 0;
static char  logPath[200];
static BOOL  consoleOn = TRUE;

/* ds_Days (days since 1978-01-01) -> y/m/d, no leap-second fuss needed */
static VOID DaysToYMD(ULONG days, ULONG *y, ULONG *m, ULONG *d)
{
	static const UBYTE mdays[12] = { 31,28,31,30,31,30,31,31,30,31,30,31 };
	ULONG year = 1978, month = 0;
	for (;;) {
		BOOL leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
		ULONG len = leap ? 366 : 365;
		if (days < len) break;
		days -= len; year++;
	}
	for (;;) {
		BOOL leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
		ULONG len = mdays[month] + ((month == 1 && leap) ? 1 : 0);
		if (days < len) break;
		days -= len; month++;
	}
	*y = year; *m = month + 1; *d = days + 1;
}

static VOID PutNum(char *out, ULONG *pos, ULONG v, ULONG width)
{
	char tmp[12]; ULONG n = 0, i;
	do { tmp[n++] = (char)('0' + v % 10); v /= 10; } while (v);
	while (n < width) tmp[n++] = '0';
	for (i = 0; i < n; i++) out[(*pos)++] = tmp[n - 1 - i];
}

BOOL NILogOpen(STRPTR tag)
{
	struct DateStamp ds;
	ULONG y, m, d, hh, mm, ss, pos = 0, i;
	BPTR dir;
	STRPTR p;

	if (logFH) NILogClose();

	dir = CreateDir((STRPTR)NI_LOG_DIR);   /* fails harmlessly if it exists */
	if (dir) UnLock(dir);

	DateStamp(&ds);
	DaysToYMD((ULONG)ds.ds_Days, &y, &m, &d);
	hh = (ULONG)ds.ds_Minute / 60; mm = (ULONG)ds.ds_Minute % 60; ss = (ULONG)ds.ds_Tick / TICKS_PER_SECOND;

	for (p = (STRPTR)NI_LOG_DIR; *p && pos < sizeof(logPath) - 40; p++) logPath[pos++] = *p;
	logPath[pos++] = '/';
	/* 10 characters: with the date it is a name of 30, the most there can be */
	for (p = tag, i = 0; *p && i < 10; p++, i++) {
		char c = *p;
		if (c == '/' || c == ':') c = '_';       /* keep it a plain file name */
		logPath[pos++] = c;
	}
	logPath[pos++] = '-';
	PutNum(logPath, &pos, y, 4); PutNum(logPath, &pos, m, 2); PutNum(logPath, &pos, d, 2);
	logPath[pos++] = '-';
	PutNum(logPath, &pos, hh, 2); PutNum(logPath, &pos, mm, 2); PutNum(logPath, &pos, ss, 2);
	for (p = (STRPTR)".log", i = 0; p[i]; i++) logPath[pos++] = p[i];
	logPath[pos] = '\0';

	logFH = Open((STRPTR)logPath, MODE_NEWFILE);
	return logFH != 0;
}

VOID NILogClose(VOID)
{
	if (logFH) { Close(logFH); logFH = 0; }
}

VOID NILogNone(VOID)
{
	if (!logFH) return;
	NILogClose();
	DeleteFile((STRPTR)logPath);
}

VOID NILogPrinter(VOID)
{
	static const char prt[] = "PRT:";
	ULONG i;
	NILogNone();
	logFH = Open((STRPTR)prt, MODE_NEWFILE);
	for (i = 0; i < sizeof(prt); i++) logPath[i] = prt[i];
}

VOID NILogConsole(BOOL on) { consoleOn = on; }
BOOL NILogConsoleOn(VOID)  { return consoleOn; }

STRPTR NILogPath(VOID)
{
	return logFH ? (STRPTR)logPath : NULL;
}

/* m68k passes the variadic arguments on the stack right after `fmt`, which
 * is exactly the array VFPrintf() wants (the classic AmigaOS idiom). */
VOID NILogPrintf(STRPTR fmt, ...)
{
	APTR args = (APTR)((ULONG)&fmt + sizeof(fmt));
	BPTR out = Output();
	if (out && consoleOn) { VFPrintf(out, fmt, args); }
	if (logFH) { VFPrintf(logFH, fmt, args); Flush(logFH); }
}

VOID NILogOnly(STRPTR fmt, ...)
{
	APTR args = (APTR)((ULONG)&fmt + sizeof(fmt));
	if (logFH) { VFPrintf(logFH, fmt, args); Flush(logFH); }
}
