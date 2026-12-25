/*
 * Lightweight API trace for release builds of Odin32 (the normal dprintf
 * logging only exists in DEBUG builds, which do not build with GCC 9.2 yet).
 *
 * Enabled by setting the environment variable ODIN_TRACE to a file name.  One
 * line per event is appended to that file:
 *      <tag> <string> <hex> <hex>
 * The file is opened, appended to and closed for every line (slow but robust
 * across crashes).  Uses only OS/2 file calls and own formatting, so it is safe
 * to call while the Win32 TIB (FS) is active.
 */
#include <os2win.h>
#include <string.h>
#include <stdlib.h>
#include "oslibdos.h"
#include <thread.h>
#include <wprocess.h>
#include "odintrace.h"
extern BOOL fExeStarted;

static volatile int fFsBusy = 0;     //>0: inside tracing code, FS checks are suppressed
static int  fTraceInit = 0;
static char szTraceFile[260];
static char szTraceOnly[1000];     //ODIN_TRACE_ONLY=tag1,tag2: log only lines whose tag starts with one of these
static int  iTraceTid = -1;        //ODIN_TRACE_TID=<hex>: every tag is logged for this OS/2 thread id

extern "C" void OdinHangDumpStart(void);
extern "C" void OdinExitListStart(void);    //hangdump.cpp

extern "C" int OdinTraceExeBase(char *out, int cb);  //hangdump.cpp
static void traceInit(void)
{
    USHORT sel = RestoreOS2FS();
    const char *p = getenv("ODIN_TRACE");
    szTraceFile[0] = 0;
    if(p) {
        strncpy(szTraceFile, p, sizeof(szTraceFile) - 1);
        szTraceFile[sizeof(szTraceFile) - 1] = 0;
    }
    szTraceOnly[0] = 0;
    p = getenv("ODIN_TRACE_ONLY");
    if(p) {
        strncpy(szTraceOnly, p, sizeof(szTraceOnly) - 1);
        szTraceOnly[sizeof(szTraceOnly) - 1] = 0;
    }
    p = getenv("ODIN_TRACE_TID");
    if(p && *p) iTraceTid = (int)strtoul(p, NULL, 16);
    // ODIN_TRACE_OWNER=<program> (set by dx.cmd): other programs started from
    // it (Acrobat 5 starts AOM.EXE) write <program>.log next to it instead of
    // mixing their lines into the owner's file
    {
        const char *owner = getenv("ODIN_TRACE_OWNER");
        char base[64];
        if(szTraceFile[0] && owner && *owner &&
           OdinTraceExeBase(base, sizeof(base) - 5) && stricmp(base, owner))
        {
            char *slash = strrchr(szTraceFile, '\\');
            char *dir = slash ? slash + 1 : szTraceFile;
            if((dir - szTraceFile) + strlen(base) + 5 < sizeof(szTraceFile)) {
                static char envTrace[300];
                strcpy(dir, base);
                strcat(dir, ".log");
                // hang dump and exit list read ODIN_TRACE themselves
                strcpy(envTrace, "ODIN_TRACE=");
                strncat(envTrace, szTraceFile, sizeof(envTrace) - 12);
                putenv(envTrace);
            }
        }
    }
    SetFS(sel);
    fTraceInit = 1;
    if(szTraceFile[0])
        OdinExitListStart();
    OdinHangDumpStart();        /* checks ODIN_HANGDUMP / ODIN_PROFILE itself; the profiler also runs without logs */
}

extern "C" unsigned long OdinCurrentTid(void);      //hangdump.cpp
extern "C++" void OdinTraceLockAcquire(void);
extern "C++" void OdinTraceLockRelease(void);

static DWORD hTraceFile = 0;
static void OdinTraceInner(const char *tag, const char *str, DWORD a, DWORD b)
{
    char  buf[400];
    int   n = 0, i, j;
    DWORD wr, v[2], h;

    if(!fTraceInit) traceInit();
    if(!szTraceFile[0]) return;

    while(*tag && n < 60) buf[n++] = *tag++;
    buf[n++] = ' ';
    if(str) {
        for(i = 0; str[i] && n < 330; i++) buf[n++] = str[i];
    }
    v[0] = a; v[1] = b;
    buf[n++] = ' '; buf[n++] = 't'; buf[n++] = '=';
    {   DWORD tk = GetTickCount();
        for(j = 7; j >= 0; j--) buf[n++] = "0123456789ABCDEF"[(tk >> (j * 4)) & 15];
    }
    for(i = 0; i < 2; i++) {
        buf[n++] = ' ';
        for(j = 7; j >= 0; j--) buf[n++] = "0123456789ABCDEF"[(v[i] >> (j * 4)) & 15];
    }
    {   //OS/2 thread id of the caller
        DWORD tidT = OdinCurrentTid();
        buf[n++] = ' '; buf[n++] = '#';
        buf[n++] = "0123456789ABCDEF"[(tidT >> 4) & 15];
        buf[n++] = "0123456789ABCDEF"[tidT & 15];
        {   /* process id, so that traces of parent and child processes can be told apart */
            DWORD pid = GetCurrentProcessId();
            buf[n++] = 'p';
            for(j = 3; j >= 0; j--) buf[n++] = "0123456789ABCDEF"[(pid >> (j * 4)) & 15];
        }
    }
    buf[n++] = 13; buf[n++] = 10;

    OdinTraceLockAcquire();
    // Keep the file open: opening and closing it for every line made runs
    // with logs several times slower. Each line still goes to the file
    // system right away (no buffering here), so nothing is lost on a crash.
    if(hTraceFile == 0 || hTraceFile == (DWORD)-1) {
        hTraceFile = OSLibDosCreateFile(szTraceFile, 0x40000000 /*GENERIC_WRITE*/, 3 /*share r/w*/, NULL,
                                        4 /*OPEN_ALWAYS*/, 0x80 /*NORMAL*/, 0);
        if(hTraceFile == 0 || hTraceFile == (DWORD)-1) { hTraceFile = 0; OdinTraceLockRelease(); return; }
    }
    h = hTraceFile;
    OSLibDosSetFilePtr(h, 0, 2 /*FILE_END*/);    //other threads/processes may append too
    if(!OSLibDosWrite(h, buf, n, &wr)) {
        //handle gone bad (e.g. file deleted): reopen once
        OSLibDosClose(h);
        hTraceFile = OSLibDosCreateFile(szTraceFile, 0x40000000, 3, NULL, 4, 0x80, 0);
        if(hTraceFile == 0 || hTraceFile == (DWORD)-1) hTraceFile = 0;
        else {
            OSLibDosSetFilePtr(hTraceFile, 0, 2);
            OSLibDosWrite(hTraceFile, buf, n, &wr);
        }
    }
    OdinTraceLockRelease();
}

void OdinTrace(const char *tag, const char *str, DWORD a, DWORD b)
{
    TEB  *teb;
    DWORD err = 0;

    if(!fTraceInit) traceInit();
    if(!szTraceFile[0]) return;
    if(szTraceOnly[0]) {                  /* tag filter */
        const char *q = szTraceOnly;
        int fMatch = 0;
        while(*q && !fMatch) {
            const char *s = tag;
            while(*q && *q != ',' && *s && *q == *s) { q++; s++; }
            if(*q == ',' || *q == 0) fMatch = 1;
            while(*q && *q != ',') q++;
            if(*q == ',') q++;
        }
        if(!fMatch && !(iTraceTid >= 0 && (int)OdinCurrentTid() == iTraceTid)) return;
    }
    teb = GetThreadTEB();                 /* tracing must not change the Win32 last error */
    if(teb) err = O32_GetLastError();
    fFsBusy++;
    OdinTraceInner(tag, str, a, b);
    fFsBusy--;
    if(teb) O32_SetLastError(err);
}

void OdinTraceW(const char *tag, const WCHAR *wstr, DWORD a, DWORD b)
{
    char tmp[200];
    int  i;

    for(i = 0; wstr && wstr[i] && i < 190; i++) {
        tmp[i] = (wstr[i] < 128) ? (char)wstr[i] : '?';
    }
    tmp[i] = 0;
    OdinTrace(tag, tmp, a, b);
}
extern "C" void OdinUI328Record(unsigned long tid, unsigned long kind, unsigned long ms, unsigned long requested);
extern "C" void OdinPaint338Record(ULONG, ULONG, ULONG, ULONG);
extern "C" void OdinKey333(ULONG, ULONG, ULONG);
extern "C" void OdinKey334Scope(ULONG, ULONG);
extern "C" VOID WIN32API OdinTraceExt(const char *tag, DWORD a, DWORD b)
{
    if(tag && !strcmp(tag, "S339")) {
        if(a >= 50) {
            TEB *teb = GetThreadTEB();
            if(teb && teb->o.odin.threadId != 0xffffffffUL)
                OdinKey333(teb->o.odin.threadId & 0xffff, a, b);
        }
        return;
    }
    if(tag && !strncmp(tag, "P338", 4) && tag[4] && !tag[5]) {
        unsigned long k = tag[4] == 'A' ? 10 : (unsigned long)(tag[4] - '0');
        TEB *teb = GetThreadTEB();
        if(k < 11 && teb && teb->o.odin.threadId != 0xffffffffUL)
            OdinPaint338Record(teb->o.odin.threadId & 0xffff, k, a, b);
        return;
    }
    if(tag && !strncmp(tag, "NET334", 6) && tag[6] >= '0' && tag[6] <= '4' && !tag[7]) {
        TEB *teb = GetThreadTEB();
        if(teb && teb->o.odin.threadId != 0xffffffffUL)
            OdinUI328Record(teb->o.odin.threadId & 0xffff, 30 + tag[6] - '0', a, b);
        return;
    }
    if(tag && !strcmp(tag, "KEY334SCOPE")) {
        TEB *teb = GetThreadTEB();
        if(teb && teb->o.odin.threadId != 0xffffffffUL) OdinKey334Scope(teb->o.odin.threadId & 0xffff, a);
        return;
    }
    if(tag && !strcmp(tag, "KEY333")) {
        TEB *teb = GetThreadTEB();
        if(teb && teb->o.odin.threadId != 0xffffffffUL) OdinKey333(teb->o.odin.threadId & 0xffff, a, b);
        return;
    }
    // Reserved internal aggregate tags: no file I/O in the calling UI thread.
    if(tag && !strncmp(tag, "UI328", 5) && tag[5] >= '0' && tag[5] <= '8' && !tag[6]) {
        TEB *teb = GetThreadTEB();
        if(teb && teb->o.odin.threadId != 0xffffffffUL)
            OdinUI328Record(teb->o.odin.threadId & 0xffff, tag[5] - '0', a, b);
        return;
    }
    // Patch 331: additional user32 stages, indexed into the same statistics.
    if(tag && !strncmp(tag, "UI331", 5) && tag[5] >= '0' && tag[5] <= '7' && !tag[6]) {
        TEB *teb = GetThreadTEB();
        if(teb && teb->o.odin.threadId != 0xffffffffUL) {
            unsigned long kind = tag[5] == '7' ? 22 : 9 + tag[5] - '0';
            OdinUI328Record(teb->o.odin.threadId & 0xffff, kind, a, b);
        }
        return;
    }
    OdinTrace(tag, NULL, a, b);
}
extern "C" VOID WIN32API OdinTraceStrExt(const char *tag, const char *str, DWORD a, DWORD b)
{
    OdinTrace(tag, str, a, b);
}

//Logs (at most 60 times) when the FS selector is not the thread's Win32 TIB, i.e. an
//earlier call returned to Win32 code with the OS/2 TIB still loaded.
void OdinFSCheck(const char *where, DWORD ra)
{
    static int cnt = 0;
    static int fBusy = 0;
    TEB *teb;

    if(!fExeStarted || fBusy) return;     //too early: no TEB yet
    if(!fTraceInit) traceInit();
    if(!szTraceFile[0] || cnt > 60) return;
    fBusy = 1;
    teb = GetThreadTEB();
    if(teb && GetFS() != (USHORT)teb->teb_sel) {
        cnt++;
        OdinTrace(where, NULL, GetFS(), ra);
    }
    fBusy = 0;
}

extern "C" VOID WIN32API OdinFSCheckExt(const char *where, DWORD ra)
{
    OdinFSCheck(where, ra);
}

//---- FS tracking via -finstrument-functions (diagnostic) ---------------------------
static volatile int fFsArmed = 0;
static volatile int cFsLogged = 0;

extern "C" VOID WIN32API __attribute__((no_instrument_function)) OdinFSArmExt(DWORD on)
{
    DWORD w32, os2; USHORT sel = GetFS();
    __asm__ __volatile__("movl %%fs:0x2c, %0" : "=r"(w32));
    RestoreOS2FS();
    __asm__ __volatile__("movl %%fs:0x2c, %0" : "=r"(os2));
    SetFS(sel);
    OdinTrace("TLSPTR-win32-os2", NULL, w32, os2);
    fFsArmed = on;
}

extern "C" VOID WIN32API __attribute__((no_instrument_function)) OdinFSInstrExt(DWORD kind, DWORD fn, DWORD cs)
{
    TEB *teb;
    char fsstr[16];
    USHORT fs;
    int i;

    if(!fFsArmed || fFsBusy || !fExeStarted || cFsLogged > 6000) return;
    fFsBusy++;
    teb = GetThreadTEB();
    fs = GetFS();
    cFsLogged++;
    for(i = 0; i < 4; i++) fsstr[i] = "0123456789ABCDEF"[(fs >> ((3 - i) * 4)) & 15];
    fsstr[4] = (teb && fs != (USHORT)teb->teb_sel) ? '!' : ' ';
    fsstr[5] = 0;
    OdinTrace(kind ? "FSI-E" : "FSI-X", fsstr, fn, cs);
    fFsBusy--;
}

extern "C" void __attribute__((no_instrument_function)) __cyg_profile_func_enter(void *fn, void *cs)
{
    OdinFSInstrExt(1, (DWORD)fn, (DWORD)cs);
}

extern "C" void __attribute__((no_instrument_function)) __cyg_profile_func_exit(void *fn, void *cs)
{
    OdinFSInstrExt(0, (DWORD)fn, (DWORD)cs);
}
