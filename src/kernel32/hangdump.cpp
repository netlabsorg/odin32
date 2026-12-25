/*
 * Hang diagnosis for Win32 programs running under Odin: ODIN_HANGDUMP=<seconds>.
 *
 * Together with ODIN_TRACE=<file>: a helper thread wakes up after the given number of
 * seconds and writes, for every thread of the process, the instruction pointer and a
 * few return addresses (HANG-t<tid> and HANG-ra lines) to the trace file.  It repeats
 * the dump every 10 seconds, three times.  Only OS/2 native calls are used.
 */
#define INCL_DOSPROCESS
#define INCL_DOSSESMGR         /* DosQueryAppType (patch 715) */
#define INCL_DOSSEMAPHORES
#define INCL_DOSEXCEPTIONS
#define INCL_DOSMEMMGR
#define INCL_DOSFILEMGR
#define INCL_DOSMODULEMGR
#define INCL_DOSERRORS
#define INCL_DOSMISC
#define INCL_DOSDEVIOCTL
#define INCL_DOSDEVICES
#define INCL_DOSPROFILE         /* DosQuerySysState (Toolkit 4.5) */
#define INCL_WIN
#include <os2wrap.h>
#include <os2sel.h>
#include <string.h>
#include <stdlib.h>
#include "iocp444.h"

/* serializes writes to the ODIN_TRACE file between threads (bounded spin: the owner may be suspended) */
volatile int g_odinTraceLock = 0;
volatile int g_odinTraceNoLock = 0;      /* set while threads are being suspended for a dump: the lock owner may be one of them */
void OdinTraceLockAcquire(void)
{
    int i;
    if(g_odinTraceNoLock) return;
    for(i = 0; i < 1500; i++) {
        if(!__sync_lock_test_and_set(&g_odinTraceLock, 1)) return;
        DosSleep(i < 20 ? 0 : 1);
    }
}
void OdinTraceLockRelease(void)
{
    __sync_lock_release(&g_odinTraceLock);
}

/* a hang dump of a run without ODIN_TRACE goes here */
static const char *g_rawTraceAlt = NULL;

void OdinRawTrace(const char *tag, const char *str, unsigned long a, unsigned long b)
{
    /* plain OS/2 file write: this thread has no Win32 TIB, so the normal OdinTrace cannot be used */
    const char *fn = getenv("ODIN_TRACE");
    char buf[96];
    if(!fn || !*fn) fn = g_rawTraceAlt;      /* hang dump without ODIN_TRACE */
    HFILE hf;
    ULONG act, n = 0, wr, i;
    if(!fn) return;
    if(tag[0] == 'T' && tag[1] == 'E' && tag[2] == 'R' && getenv("ODIN_NOTERMTRACE")) return;
    while(*tag && n < 40) buf[n++] = *tag++;
    buf[n++] = ' ';
    if(str) while(*str && n < 260) buf[n++] = *str++;
    buf[n++] = ' ';
    for(i = 0; i < 2; i++) {
        unsigned long v = i ? b : a;
        int j;
        for(j = 7; j >= 0; j--) buf[n++] = "0123456789ABCDEF"[(v >> (j * 4)) & 15];
        buf[n++] = ' ';
    }
    buf[n++] = 13; buf[n++] = 10;
    OdinTraceLockAcquire();
    if(DosOpen((PSZ)fn, &hf, &act, 0, 0, OPEN_ACTION_OPEN_IF_EXISTS | OPEN_ACTION_CREATE_IF_NEW,
               OPEN_ACCESS_WRITEONLY | OPEN_SHARE_DENYNONE, NULL) == 0) {
        DosSetFilePtr(hf, 0, FILE_END, &wr);
        DosWrite(hf, buf, n, &wr);
        DosClose(hf);
    }
    {
        OdinTraceLockRelease();
    }
}

/* 511: append one line to the ODIN_SLOWIO log (caller: HandleManager.cpp) */
extern "C" void OdinSlowIoWrite(const char *path, const char *line, unsigned long len)
{
    HFILE hf;
    ULONG act, wr;
    OdinTraceLockAcquire();
    if(DosOpen((PSZ)path, &hf, &act, 0, 0, OPEN_ACTION_OPEN_IF_EXISTS | OPEN_ACTION_CREATE_IF_NEW,
               OPEN_ACCESS_WRITEONLY | OPEN_SHARE_DENYNONE, NULL) == 0) {
        DosSetFilePtr(hf, 0, FILE_END, &wr);
        DosWrite(hf, (PVOID)line, len, &wr);
        DosClose(hf);
    }
    OdinTraceLockRelease();
}

extern "C" { extern char odin390Type[6][96], odin390Msg[6][112]; extern unsigned long odin390Eip[6]; }
extern "C" { extern char odin389Name[4][260]; extern unsigned long odin389Err[4], odin389Acc[4]; }
extern "C" int OdinPeModOfAddr(ULONG addr, char *out, int max, ULONG *poff);
extern "C" void OdinPeModList(void (*cb)(const char *name, ULONG base, ULONG size));
static void hangModCb(const char *name, ULONG base, ULONG size) { OdinRawTrace("HANG-mod", name, base, size); }

/* "MODULE+offset" of an address (empty when it is in no module) */
static void hangModName(ULONG addr, char *out)
{
    HMODULE hmod;
    ULONG obj = 0, off = 0, n = 0;
    char name[40];
    int j;
    out[0] = 0;
    if(DosQueryModFromEIP(&hmod, &obj, sizeof(name), name, &off, (PVOID)addr) != 0 || off == 0xffffffffUL) return;
    {   char *p = name, *base = name;
        for(; *p; p++) if(*p == 0x5c) base = p + 1;
        while(*base && n < 24) out[n++] = *base++;
    }
    out[n++] = 0x2b;
    {                           /* object number as DosQueryModFromEIP reports it */
        out[n++] = 'o';
        out[n++] = (char)('0' + (obj % 10));
        out[n++] = ':';
    }
    for(j = 7; j >= 0; j--) out[n++] = "0123456789ABCDEF"[(off >> (j * 4)) & 15];
    out[n] = 0;
}

/* 472: like hangModName, but names an address in a PE-loaded DLL (chrome.dll) as
 * <dll>+<offset from its base>. Takes the DLL list lock: never call it while other
 * threads are suspended (profiler sampling, hang dump rounds). */
static void hangModNamePe(ULONG addr, char *out)
{
    ULONG off = 0, n;
    int j;
    hangModName(addr, out);
    if(out[0] || addr < 0x10000) return;
    if(!OdinPeModOfAddr(addr, out, 25, &off)) { out[0] = 0; return; }
    n = strlen(out);
    out[n++] = 0x2b;
    for(j = 7; j >= 0; j--) out[n++] = "0123456789ABCDEF"[(off >> (j * 4)) & 15];
    out[n] = 0;
}

static int hangReadable(ULONG addr)
{
    ULONG size = 4, flags = 0;
    if(addr < 0x10000) return 0;
    if(DosQueryMem((PVOID)addr, &size, &flags) != 0) return 0;
    return (flags & PAG_READ) && (flags & PAG_COMMIT) && size >= 4;
}

/* one dump of all other threads: EIP, module and a few return addresses.
   Nothing that can block (file I/O, DosQueryModFromEIP) runs while a thread is suspended:
   the suspended thread may hold the file system or loader semaphore, and the dump then
   hung for good with that thread frozen. Raw values are collected first, written after resume. */
#define HD_MAXT  160
#define HD_FR    10
typedef struct { ULONG tid, eip, esp, qrc, n; ULONG ra[HD_FR], fp[HD_FR]; } HDREC;
static HDREC hdRec[HD_MAXT];

static void hangDumpRound(TID self)
{
    int tid, f, cnt = 0, i;
    CONTEXTRECORD ctx;
    char tag[16];

    for(tid = 1; tid < 256 && cnt < HD_MAXT; tid++) {
        if((TID)tid == self) continue;
        APIRET src = DosSuspendThread(tid);
        if(src != 0) continue;
        HDREC *r = &hdRec[cnt++];
        memset(r, 0, sizeof(*r));
        r->tid = tid;
        memset(&ctx, 0, sizeof(ctx));
        ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
        r->qrc = DosQueryThreadContext(tid, 1, &ctx);
        if(r->qrc == 0) {
            ULONG ebp = ctx.ctx_RegEbp;
            r->eip = ctx.ctx_RegEip; r->esp = ctx.ctx_RegEsp;
            for(f = 0; f < HD_FR && hangReadable(ebp) && hangReadable(ebp + 4); f++) {
                ULONG ra = ((ULONG *)ebp)[1], next = ((ULONG *)ebp)[0];
                r->ra[f] = ra; r->fp[f] = ebp; r->n = f + 1;
                if(next <= ebp) break;
                ebp = next;
            }
        }
        DosResumeThread(tid);
    }
    for(i = 0; i < cnt; i++) {
        HDREC *r = &hdRec[i];
        if(r->qrc != 0) { OdinRawTrace("HANG-nocontext", NULL, r->tid, r->qrc); continue; }
        tag[0] = 'H'; tag[1] = 'A'; tag[2] = 'N'; tag[3] = 'G'; tag[4] = '-'; tag[5] = 't';
        tag[6] = (char)('0' + (r->tid / 100) % 10); tag[7] = (char)('0' + (r->tid / 10) % 10);
        tag[8] = (char)('0' + r->tid % 10); tag[9] = 0;
        {   char mn[48]; hangModName(r->eip, mn); OdinRawTrace(tag, mn, r->eip, r->esp); }
        for(f = 0; f < (int)r->n; f++) {
            char mn[48];
            hangModName(r->ra[f], mn);
            OdinRawTrace("HANG-ra", mn, r->ra[f], r->fp[f]);
        }
    }
}

/* 377: sample the main thread (tid 1) once a second into the trace file (ODIN_TRACE; ODIN_MAINSAMP=0 turns it off).
 * Shows where the main thread is while the program looks hung: MS377 <os2 module> <eip> <ms>, then, when the
 * place changed (or every 5th sample), MS377-pe (PE module + offset of eip), MS377-ra (EBP chain) and MS377-st
 * (code addresses found in the first 768 bytes of the stack: works for code without frame pointers).
 * The thread is only suspended while raw values are collected; everything that can block runs after the resume. */
#define MS377_ST 192
typedef struct { ULONG eip, esp, ebp, qrc, nra, nst; ULONG ra[HD_FR], st[MS377_ST]; } MS377REC;
static MS377REC ms377Rec;
static void ms377Pe(const char *tag, ULONG addr)
{
    char pn[40]; ULONG poff;
    if(OdinPeModOfAddr(addr, pn, sizeof(pn), &poff)) OdinRawTrace(tag, pn, poff, addr);
}
static void APIENTRY mainSamp377(ULONG count)
{
    ULONG i, lastEip = 0xFFFFFFFF;
    DosSleep(1500);
    for(i = 0; i < count; i++, DosSleep(1000)) {
        MS377REC *r = &ms377Rec;
        CONTEXTRECORD ctx;
        ULONG ms = 0, f, k, full;
        char mn[48];
        memset(r, 0, sizeof(*r));
        if(DosSuspendThread(1) != 0) { OdinRawTrace("MS377-gone", NULL, i, 0); break; }
        memset(&ctx, 0, sizeof(ctx));
        ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
        r->qrc = DosQueryThreadContext(1, 1, &ctx);
        if(r->qrc == 0) {
            ULONG ebp = ctx.ctx_RegEbp, sz = 4096, fl = 0;
            r->eip = ctx.ctx_RegEip; r->esp = ctx.ctx_RegEsp; r->ebp = ebp;
            for(f = 0; f < HD_FR && hangReadable(ebp) && hangReadable(ebp + 4); f++) {
                ULONG ra = ((ULONG *)ebp)[1], next = ((ULONG *)ebp)[0];
                r->ra[f] = ra; r->nra = f + 1;
                if(next <= ebp) break;
                ebp = next;
            }
            if(r->esp >= 0x10000 && DosQueryMem((PVOID)r->esp, &sz, &fl) == 0 && (fl & PAG_READ) && (fl & PAG_COMMIT)) {
                ULONG n = sz / 4;
                if(n > 192) n = 192;
                for(k = 0; k < n; k++) {
                    ULONG v = ((ULONG *)r->esp)[k];
                    if(v >= 0x10000 && v < 0x60000000) r->st[r->nst++] = v;
                }
            }
        }
        DosResumeThread(1);
        DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &ms, sizeof(ms));
        if(r->qrc != 0) { OdinRawTrace("MS377-nocontext", NULL, i, r->qrc); continue; }
        hangModName(r->eip, mn);
        full = (r->eip != lastEip) || (i % 5 == 0);
        lastEip = r->eip;
        OdinRawTrace("MS377", mn, r->eip, ms);
        if(!full) continue;
        OdinRawTrace("MS377-esp", NULL, r->esp, r->ebp);
        ms377Pe("MS377-pe", r->eip);
        for(f = 0; f < r->nra; f++) { hangModName(r->ra[f], mn); OdinRawTrace("MS377-ra", mn, r->ra[f], f); ms377Pe("MS377-pe", r->ra[f]); }
        {   ULONG shown = 0;
            for(k = 0; k < r->nst && shown < 14; k++) {
                char pn[40]; ULONG poff;
                if(OdinPeModOfAddr(r->st[k], pn, sizeof(pn), &poff)) { OdinRawTrace("MS377-st", pn, poff, k); shown++; }
            }
        }
    }
}

/* last resort: whatever the dump thread does, the process ends */
static void APIENTRY hangKillThread(ULONG secs)
{
    DosSleep(secs * 1000);
    DosExit(EXIT_PROCESS, 97);
}

#define HD_TRIGGER "C:\\VAR\\TEMP\\HANGDUMP"

static int hangTriggerExists(void)
{
    FILESTATUS3 fs;
    return DosQueryPathInfo((PSZ)HD_TRIGGER, FIL_STANDARD, &fs, sizeof(fs)) == 0;
}

/* ODIN_HANGDUMP=<secs>: dump after <secs>, or at once when the file C:\VAR\TEMP\HANGDUMP
   appears (e.g. "echo x > C:\VAR\TEMP\HANGDUMP" in another window while the program hangs).
   3 rounds 3 s apart, then the process ends; 20 s later it is killed in any case. */
static void hangDumpNow(TID self);
static void APIENTRY hangDumpThread(ULONG secs)
{
    PTIB ptib;
    PPIB ppib;
    TID  self;
    ULONG waited = 0;

    DosGetInfoBlocks(&ptib, &ppib);
    self = ptib->tib_ptib2->tib2_ultid;
    DosDelete((PSZ)HD_TRIGGER);
    while(waited < secs * 1000) {
        DosSleep(500);
        waited += 500;
        if(hangTriggerExists()) { OdinRawTrace("HANG-trigger", NULL, waited, 0); break; }
    }
    hangDumpNow(self);
}

/* 3 dump rounds 3 s apart, then the process ends (killed after 20 s in any case) */
static void hangDumpNow(TID self)
{
    TID kt;
    int round;
    DosDelete((PSZ)HD_TRIGGER);
    {   const char *t = getenv("ODIN_TRACE");
        if(!t || !*t) g_rawTraceAlt = "C:\\VAR\\TEMP\\ODINHANG.LOG";
    }
    DosCreateThread(&kt, (PFNTHREAD)hangKillThread, 20, 0, 16384);
    g_odinTraceNoLock = 1;
    for(round = 0; round < 3; round++) {
        hangDumpRound(self);
        OdinRawTrace("HANG-round", NULL, round, 0);
        DosSleep(3000);
    }
    /* a test run with ODIN_HANGDUMP set must not leave a hung process behind */
    OdinRawTrace("HANG-exit", NULL, 0, 0);
    DosExit(EXIT_PROCESS, 99);
}

/*
 * Watchdogs for DirectX programs (only processes that loaded DDRAW or DSOUND). Only OS/2 native calls
 * (these threads have no Win32 TIB).
 *
 * Exit watchdog (ODIN_EXITWAIT=<seconds>, default 8, 0 = off): armed when the program says it wants
 * to end (PostQuitMessage in user32, ExitProcess here). If the process is still there after the given
 * time, a message box asks whether to end it now or to keep waiting. A hang inside the OS/2 exit list
 * processing is not covered: DosExit has ended the watchdog thread by then.
 *
 * Run watchdog (ODIN_HANGWAIT=<seconds>, default 15, 0 = off): armed by the first frame the program
 * shows (ddraw). The program's main thread (the one that shows the frames) counts as alive while it
 * shows frames, fetches window messages or waits for messages (GetMessage/WaitMessage, e.g. while
 * the program is in the background). If none of that happens for the given time, the same message
 * box asks.
 *
 * Nobody answering the box for 60 seconds ends the program, too.
 */
extern "C" unsigned long OdinCurrentTid(void);
static volatile int   g_exitWdStarted = 0;
static volatile ULONG g_exitWdReason  = 0;
static volatile ULONG g_wdAskOpen     = 0;      /* number of the question being shown, 0 = none open */
static volatile ULONG g_wdAskCount    = 0;

static volatile int   g_runWdStarted  = 0;
static volatile ULONG g_aliveCount    = 0;
static volatile LONG  g_waitDepth     = 0;
static volatile ULONG g_mainTid       = 0;

extern "C" void * __stdcall GetModuleHandleA(const char *name);     //kernel32 (Win32 API)

/* called from Win32 threads only (PostQuitMessage, ExitProcess): the Win32 module list knows
   whether the program loaded DirectDraw or DirectSound */
static int wdIsDirectXProgram(void)
{
    return GetModuleHandleA("DDRAW.DLL") != 0 || GetModuleHandleA("DSOUND.DLL") != 0;
}

static int wdSeconds(const char *var, int def)
{
    const char *p = getenv(var);
    return p ? atoi(p) : def;
}

static void APIENTRY wdDeadman(ULONG ask)
{
    DosSleep(60000);
    if(g_wdAskOpen == ask) {
        OdinRawTrace("WD-noanswer-kill", NULL, ask, 0);
        DosExit(EXIT_PROCESS, 98);
    }
}

static volatile ULONG g_wdBoxTid = 0;

/* run watchdog: if the program draws again while the question is open (it was only slow), the
   question closes by itself, as if "No" had been clicked */
static void APIENTRY wdAutoClose(ULONG ask)
{
    ULONG last = g_aliveCount, good = 0;
    PID   mypid, pid;
    TID   tid;
    PTIB  ptib;
    PPIB  ppib;
    HENUM he;
    HWND  hwnd;

    DosGetInfoBlocks(&ptib, &ppib);
    mypid = ppib->pib_ulpid;
    while(g_wdAskOpen == ask) {
        DosSleep(500);
        if(g_aliveCount != last) good++; else good = 0;
        last = g_aliveCount;
        if(good < 6) continue;                          /* alive for 3 s in a row */
        he = WinBeginEnumWindows(HWND_DESKTOP);
        while((hwnd = WinGetNextWindow(he)) != NULLHANDLE) {
            if(WinQueryWindowProcess(hwnd, &pid, &tid) && pid == mypid && tid == g_wdBoxTid) {
                OdinRawTrace("WD-autoclose", NULL, ask, 0);
                WinPostMsg(hwnd, WM_COMMAND, MPFROMSHORT(MBID_NO), MPFROM2SHORT(CMDSRC_PUSHBUTTON, TRUE));
            }
        }
        WinEndEnumWindows(he);
        return;
    }
}

static void wdDump(TID self)
{
    if(getenv("ODIN_TRACE")) {
        g_odinTraceNoLock = 1;
        hangDumpRound(self);
        g_odinTraceNoLock = 0;
    }
}

/* shows the question in the calling (OS/2) thread; returns only if the user wants to keep waiting */
static void wdAsk(const char *tagkind, const char *text)
{
    static volatile int busy = 0;
    HAB   hab;
    HMQ   hmq = 0;
    TID   tid;
    ULONG ask, r;
    LONG  shown = 0;

    /* one question at a time (exit and run watchdog) */
    while(__sync_lock_test_and_set(&busy, 1)) DosSleep(200);

    hab = WinInitialize(0);
    if(hab) hmq = WinCreateMsgQueue(hab, 0);
    if(!hmq) {
        OdinRawTrace("WD-nopm-kill", tagkind, 0, 0);
        DosExit(EXIT_PROCESS, 98);
    }
    /* the game may have hidden the (system wide) pointer */
    while(WinQuerySysValue(HWND_DESKTOP, SV_POINTERLEVEL) > 0 && shown < 256) {
        WinShowPointer(HWND_DESKTOP, TRUE);
        shown++;
    }
    ask = ++g_wdAskCount;
    g_wdAskOpen = ask;
    DosCreateThread(&tid, (PFNTHREAD)wdDeadman, ask, 0, 32768);
    if(tagkind[0] == 'r') {
        PTIB ptib;
        PPIB ppib;
        DosGetInfoBlocks(&ptib, &ppib);
        g_wdBoxTid = ptib->tib_ptib2->tib2_ultid;
        DosCreateThread(&tid, (PFNTHREAD)wdAutoClose, ask, 0, 32768);
    }
    r = WinMessageBox(HWND_DESKTOP, HWND_DESKTOP, (PCSZ)text, (PCSZ)"Odin", 0,
                      MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON1 | MB_SYSTEMMODAL | MB_MOVEABLE);
    g_wdAskOpen = 0;
    if(r != MBID_NO) {
        PTIB ptib;
        PPIB ppib;
        OdinRawTrace("WD-kill", tagkind, r, ask);
        /* where the threads hang, for the log; only now: suspending them disturbs a program that
           was only slow (e.g. a game measuring the CPU speed) */
        DosGetInfoBlocks(&ptib, &ppib);
        wdDump(ptib->tib_ptib2->tib2_ultid);
        DosExit(EXIT_PROCESS, 98);
    }
    OdinRawTrace("WD-wait", tagkind, ask, shown);
    while(shown-- > 0) WinShowPointer(HWND_DESKTOP, FALSE);
    WinDestroyMsgQueue(hmq);
    WinTerminate(hab);
    __sync_lock_release(&busy);
}

static void APIENTRY exitWdThread(ULONG secs)
{
    PTIB ptib;
    PPIB ppib;

    DosGetInfoBlocks(&ptib, &ppib);
    /* games may spin at high priority while they hang */
    DosSetPriority(PRTYS_THREAD, PRTYC_TIMECRITICAL, 0, 0);
    DosSleep(secs * 1000);
    for(;;) {
        OdinRawTrace("EXITWD-timeout", NULL, g_exitWdReason, secs);
        wdAsk("exit", "The program does not respond while closing.\n\n"
                      "End it now?\n\n"
                      "Yes = end the program\nNo = keep waiting");
        DosSleep(10000);
    }
}

static void APIENTRY runWdThread(ULONG secs)
{
    PTIB  ptib;
    PPIB  ppib;
    ULONG last = g_aliveCount, still = 0;

    DosGetInfoBlocks(&ptib, &ppib);
    DosSetPriority(PRTYS_THREAD, PRTYC_TIMECRITICAL, 0, 0);
    for(;;) {
        DosSleep(1000);
        if(g_exitWdStarted) return;                     /* the exit watchdog takes over */
        if(g_aliveCount != last || g_waitDepth > 0) {
            last  = g_aliveCount;
            still = 0;
            continue;
        }
        if(++still < secs) continue;
        OdinRawTrace("RUNWD-timeout", NULL, g_mainTid, secs);
        wdAsk("run", "The program does not respond.\n\n"
                     "End it now?\n\n"
                     "Yes = end the program\nNo = keep waiting");
        last  = g_aliveCount;
        still = 0;
    }
}

extern "C" void __stdcall OdinExitWatchdog(unsigned long reason)
{
    TID tid;
    int secs;

    if(!wdIsDirectXProgram()) {
        OdinRawTrace("EXITWD-nodx", NULL, reason, 0);
        return;
    }
    secs = wdSeconds("ODIN_EXITWAIT", 8);
    if(secs <= 0) return;
    if(__sync_lock_test_and_set(&g_exitWdStarted, 1)) {
        OdinRawTrace("EXITWD-again", NULL, reason, 0);
        return;
    }
    g_exitWdReason = reason;
    OdinRawTrace("EXITWD-armed", NULL, reason, secs);
    DosCreateThread(&tid, (PFNTHREAD)exitWdThread, (ULONG)secs, 0, 65536);
}

/*
 * Input watchdog (diagnostic, only with ODIN_TRACE; ODIN_SIQWAIT=<ms>, default 2000, 0 = off).
 * OS/2 has one input queue for all PM programs: a Win32 program whose window thread stops fetching
 * messages (long work in the UI thread is harmless on Windows, where only its own window freezes)
 * can block mouse and keyboard for the whole desktop. The first thread that fetches window messages
 * counts as the GUI thread. If it neither fetches nor waits for messages for the given time, the log
 * gets SIQ-block with a dump of where the threads are, and SIQ-resume with the duration once it
 * fetches messages again. Only OS/2 native calls.
 */
static volatile ULONG g_guiTid       = 0;
static volatile ULONG g_guiAlive     = 0;
static volatile LONG  g_guiWaitDepth = 0;
static volatile int   g_siqStarted   = 0;

static void APIENTRY siqWdThread(ULONG ms)
{
    PTIB  ptib;
    PPIB  ppib;
    TID   self;
    ULONG last = g_guiAlive, still = 0, blocked = 0, dumps = 0, t0 = 0, t1;
    const ULONG step = 250;

    DosGetInfoBlocks(&ptib, &ppib);
    self = ptib->tib_ptib2->tib2_ultid;
    DosSetPriority(PRTYS_THREAD, PRTYC_TIMECRITICAL, 0, 0);
    for(;;) {
        DosSleep(step);
        if(g_guiAlive != last || g_guiWaitDepth > 0) {
            if(blocked) {
                DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &t1, sizeof(t1));
                OdinRawTrace("SIQ-resume", NULL, g_guiTid, t1 - t0);
                blocked = 0;
            }
            last  = g_guiAlive;
            still = 0;
            continue;
        }
        still += step;
        if(blocked || still < ms) continue;
        blocked = 1;
        DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &t0, sizeof(t0));
        t0 -= still;
        {   const char *t = getenv("ODIN_TRACE");
            if(!t || !*t) g_rawTraceAlt = "C:\\VAR\\TEMP\\ODINHANG.LOG";
        }
        OdinRawTrace("SIQ-block", NULL, g_guiTid, still);
        {   ULONG pr = 0, sh = 0;
            DosQuerySysInfo(QSV_MAXPRMEM, QSV_MAXPRMEM, &pr, sizeof(pr));
            DosQuerySysInfo(QSV_MAXSHMEM, QSV_MAXSHMEM, &sh, sizeof(sh));
            OdinRawTrace("SIQ-mem", NULL, pr, sh);
        }
        if(dumps < (ULONG)(getenv("ODIN_TRACE") ? 10 : 3)) {               /* where it hangs; a few times per run is enough */
            dumps++;
            g_odinTraceNoLock = 1;
            hangDumpRound(self);
            g_odinTraceNoLock = 0;
        }
    }
}

static void siqNote(ULONG tid, unsigned long kind)
{
    if(!g_guiTid) {
        const char *p;
        int ms;
        TID t;
        if(kind == 1) return;
        if(__sync_lock_test_and_set(&g_siqStarted, 1)) return;
        g_guiTid = tid;
        {   /* called from Win32 threads: the C library wants the OS/2 FS */
            unsigned short sel = RestoreOS2FS();
            /* with ODIN_TRACE: 2 s; without: 15 s, the dump then goes to ODINHANG.LOG */
            p  = getenv("ODIN_SIQWAIT");
            ms = p ? atoi(p) : (getenv("ODIN_TRACE") ? 2000 : 15000);
            if(ms > 0 && !getenv("ODIN_NOWATCH")) {
                OdinRawTrace("SIQ-armed", NULL, tid, ms);
                DosCreateThread(&t, (PFNTHREAD)siqWdThread, (ULONG)ms, 0, 65536);
            }
            SetFS(sel);
        }
        return;
    }
    if(tid != g_guiTid) return;
    switch(kind) {
    case 3:  __sync_fetch_and_add(&g_guiWaitDepth, 1); g_guiAlive++; break;
    case 4:  if(g_guiWaitDepth > 0) __sync_fetch_and_sub(&g_guiWaitDepth, 1); g_guiAlive++; break;
    case 2:  g_guiAlive++; break;
    }
}

/*
 * Breakpoint tracer (development): ODIN_BPX=<entry>[,<entry>...], up to 16 entries in the program's
 * code. An entry is  <hex addr>[:<len>][?<hex ebp offset>]
 *   addr   address of an instruction; when the GUI thread first fetches a window message an INT3
 *          is written there
 *   len    length of that instruction in bytes. With it the breakpoint stays armed: on a hit the
 *          original byte is put back and a temporary INT3 goes to addr+len; when that one is hit,
 *          its byte is restored and the INT3 at addr is written again (no single-step needed).
 *          Without len the breakpoint fires once. The instruction must not be a jump.
 *   ?off   range check: logs BPX-cond when eax < 0 or eax > the dword at ebp-off (array index
 *          against a size kept in a local variable), up to 200 times
 * The first 4 hits of each entry log registers, stack words and the locals ebp-0xE0..ebp-0x14
 * (BPX lines). Every hit goes into a ring of the last 24 hits per entry; the rings are written
 * (BPX-ring lines, oldest first) when an access violation happens near one of the addresses.
 * Only OS/2 native calls; nothing else changes, the program runs on.
 */
#define BPX_MAX  16
#define BPX_RING 24
typedef struct { ULONG eax, ecx, edx, ebx, esi, edi, at0, at4; } BPXREC;
static ULONG          bpxAddr[BPX_MAX];
static ULONG          bpxLen[BPX_MAX];
static ULONG          bpxChk[BPX_MAX];
static unsigned char  bpxOrig[BPX_MAX];
static int            bpxHits[BPX_MAX];
static int            bpxCond[BPX_MAX];
static BPXREC         bpxRing[BPX_MAX][BPX_RING];
static int            bpxCount = 0;
static volatile int   bpxArmed = 0;
static volatile int   bpxDumped = 0;
/* pending temporary breakpoints (one per thread slot) */
static volatile ULONG bpxTmpTid[8], bpxTmpAddr[8], bpxTmpIdx[8];
static unsigned char  bpxTmpOrig[8];

static int bpxWrite(ULONG addr, unsigned char val)
{
    ULONG page = addr & ~0xFFFUL, size = 0x1000, flags = 0;
    volatile unsigned char probe;
    if(DosQueryMem((PVOID)page, &size, &flags) != 0) return 0;
    probe = *(volatile unsigned char *)addr;   /* demand-loaded image page: let Odin load it */
    (void)probe;
    size = 0x1000;
    if(DosQueryMem((PVOID)page, &size, &flags) != 0 || !(flags & PAG_COMMIT)) return 0;
    if(!(flags & PAG_WRITE))
        if(DosSetMem((PVOID)page, 0x1000, (flags & (PAG_READ|PAG_EXECUTE)) | PAG_WRITE) != 0) return 0;
    *(volatile unsigned char *)addr = val;
    return 1;
}

static void bpxArm(void)
{
    const char *p;
    unsigned short sel;
    int i;
    if(__sync_lock_test_and_set(&bpxArmed, 1)) return;
    sel = RestoreOS2FS();
    p = getenv("ODIN_BPX");
    while(p && *p && bpxCount < BPX_MAX) {
        char *end;
        ULONG a = strtoul(p, &end, 16);
        if(end == p) break;
        bpxAddr[bpxCount] = a;
        bpxLen[bpxCount]  = 0;
        bpxChk[bpxCount]  = 0;
        p = end;
        if(*p == ':') { bpxLen[bpxCount] = strtoul(p + 1, &end, 10); p = end; }
        if(*p == '?') {
            p++;
            if(*p == '-') p++;
            bpxChk[bpxCount] = strtoul(p, &end, 16); p = end;
        }
        if(bpxLen[bpxCount] > 15) bpxLen[bpxCount] = 0;
        bpxCount++;
        while(*p == ',' || *p == ' ' || *p == ';') p++;
    }
    for(i = 0; i < bpxCount; i++) {
        bpxOrig[i] = *(volatile unsigned char *)bpxAddr[i];
        if(bpxWrite(bpxAddr[i], 0xCC))
            OdinRawTrace("BPX-armed", NULL, bpxAddr[i], (bpxLen[i] << 16) | bpxOrig[i]);
        else {
            OdinRawTrace("BPX-armfail", NULL, bpxAddr[i], 0);
            bpxAddr[i] = 0;
        }
    }
    SetFS(sel);
}

static ULONG bpxRead(ULONG a)
{
    ULONG size = 4, flags = 0;
    if(DosQueryMem((PVOID)(a & ~0xFFFUL), &size, &flags) != 0) return 0xDEADDEAD;
    if(!(flags & PAG_COMMIT) || !(flags & PAG_READ)) return 0xDEADDEAD;
    if((a & 0xFFF) > 0xFFC) return 0xDEADDEAD;
    return *(ULONG *)a;
}

/* writes the hit rings when a fault happens within 64 KB of a breakpoint address (once) */
extern "C" void OdinBpxDump(ULONG eip)
{
    int i, k, isNear = 0;
    if(!bpxCount || bpxDumped) return;
    for(i = 0; i < bpxCount; i++) {
        ULONG a = bpxAddr[i];
        if(a && eip + 0x10000 > a && eip < a + 0x10000) isNear = 1;
    }
    if(!isNear) return;
    bpxDumped = 1;
    for(i = 0; i < bpxCount; i++) {
        int n = bpxHits[i] < BPX_RING ? bpxHits[i] : BPX_RING;
        OdinRawTrace("BPX-ring", NULL, bpxAddr[i], bpxHits[i]);
        for(k = bpxHits[i] - n; k < bpxHits[i]; k++) {
            BPXREC *r = &bpxRing[i][k % BPX_RING];
            OdinRawTrace("BPX-ring-eax-ecx", NULL, r->eax, r->ecx);
            OdinRawTrace("BPX-ring-edx-ebx", NULL, r->edx, r->ebx);
            OdinRawTrace("BPX-ring-esi-edi", NULL, r->esi, r->edi);
            OdinRawTrace("BPX-ring-at-eax", NULL, r->at0, r->at4);
        }
    }
}

/* called from the exception handler; returns 1 if the exception was ours (continue execution) */
extern "C" int OdinBpxHandle(ULONG num, PCONTEXTRECORD ctx)
{
    int i, s;
    ULONG tid, hit;
    if(!bpxCount || !ctx) return 0;
    if(num != XCPT_BREAKPOINT) return 0;
    tid = OdinCurrentTid();
    hit = ctx->ctx_RegEip - 1;              /* INT3 leaves eip behind the 0xCC */

    /* temporary breakpoint behind an instruction: restore it, arm the real one again */
    for(s = 0; s < 8; s++) {
        if(bpxTmpAddr[s] && bpxTmpAddr[s] == hit) {
            i = bpxTmpIdx[s];
            bpxWrite(hit, bpxTmpOrig[s]);
            bpxTmpAddr[s] = 0;
            bpxTmpTid[s]  = 0;
            if(bpxAddr[i]) bpxWrite(bpxAddr[i], 0xCC);
            ctx->ctx_RegEip = hit;
            return 1;
        }
    }

    for(i = 0; i < bpxCount; i++) {
        ULONG esp = ctx->ctx_RegEsp, ebp = ctx->ctx_RegEbp, eax = ctx->ctx_RegEax;
        BPXREC *r;
        if(!bpxAddr[i] || hit != bpxAddr[i]) continue;

        r = &bpxRing[i][bpxHits[i] % BPX_RING];
        r->eax = eax;                r->ecx = ctx->ctx_RegEcx;
        r->edx = ctx->ctx_RegEdx;    r->ebx = ctx->ctx_RegEbx;
        r->esi = ctx->ctx_RegEsi;    r->edi = ctx->ctx_RegEdi;
        r->at0 = bpxRead(eax);       r->at4 = bpxRead(eax + 4);

        if(bpxChk[i] && bpxCond[i] < 200) {
            ULONG lim = bpxRead(ebp - bpxChk[i]);
            if((long)eax < 0 || (long)eax > (long)lim) {
                bpxCond[i]++;
                OdinRawTrace("BPX-cond", NULL, bpxAddr[i], bpxHits[i]);
                OdinRawTrace("BPX-cond-eax-lim", NULL, eax, lim);
                OdinRawTrace("BPX-cond-ecx-edx", NULL, ctx->ctx_RegEcx, ctx->ctx_RegEdx);
                OdinRawTrace("BPX-cond-esi-edi", NULL, ctx->ctx_RegEsi, ctx->ctx_RegEdi);
            }
        }
        if(bpxHits[i] < 4) {
            int k;
            OdinRawTrace("BPX", NULL, bpxAddr[i], tid);
            OdinRawTrace("BPX-eax-ecx", NULL, eax, ctx->ctx_RegEcx);
            OdinRawTrace("BPX-edx-ebx", NULL, ctx->ctx_RegEdx, ctx->ctx_RegEbx);
            OdinRawTrace("BPX-esi-edi", NULL, ctx->ctx_RegEsi, ctx->ctx_RegEdi);
            OdinRawTrace("BPX-esp-ebp", NULL, esp, ebp);
            OdinRawTrace("BPX-stk0", NULL, bpxRead(esp), bpxRead(esp + 4));
            OdinRawTrace("BPX-stk8", NULL, bpxRead(esp + 8), bpxRead(esp + 12));
            OdinRawTrace("BPX-arg8", NULL, bpxRead(ebp + 8), bpxRead(ebp + 12));
            OdinRawTrace("BPX-at-eax", NULL, bpxRead(eax), bpxRead(eax + 4));
            OdinRawTrace("BPX-at-ecx", NULL, bpxRead(ctx->ctx_RegEcx), bpxRead(ctx->ctx_RegEcx + 4));
            OdinRawTrace("BPX-at-esi", NULL, bpxRead(ctx->ctx_RegEsi), bpxRead(ctx->ctx_RegEsi + 4));
            OdinRawTrace("BPX-at-edi", NULL, bpxRead(ctx->ctx_RegEdi), bpxRead(ctx->ctx_RegEdi + 4));
            /* caller chain: BPX-frame <return address> <frame pointer> */
            {   ULONG fp = ebp; int f;
                for(f = 0; f < 10 && fp && fp != 0xDEADDEAD; f++) {
                    ULONG ret = bpxRead(fp + 4);
                    OdinRawTrace("BPX-frame", NULL, ret, fp);
                    if(ret == 0xDEADDEAD) break;
                    fp = bpxRead(fp);
                }
            }
            /* what the first two arguments point to: BPX-parg <arg index*0x100 + offset> <dword> */
            {   int a;
                for(a = 0; a < 2; a++) {
                    ULONG pa = bpxRead(ebp + 8 + a * 4);
                    if(pa < 0x10000 || pa == 0xDEADDEAD) continue;
                    for(k = 0; k < 0x30; k += 4)
                        OdinRawTrace("BPX-parg", NULL, (a << 8) | k, bpxRead(pa + k));
                }
            }
            /* locals: BPX-loc <offset below ebp> <dword> */
            for(k = 0xE0; k >= 0x14; k -= 4)
                OdinRawTrace("BPX-loc", NULL, k, bpxRead(ebp - k));
        }
        bpxHits[i]++;

        /* put the original byte back and run the instruction */
        bpxWrite(bpxAddr[i], bpxOrig[i]);
        ctx->ctx_RegEip = bpxAddr[i];
        if(bpxLen[i]) {
            ULONG next = bpxAddr[i] + bpxLen[i];
            for(s = 0; s < 8; s++) {
                if(!bpxTmpAddr[s]) {
                    bpxTmpOrig[s] = *(volatile unsigned char *)next;
                    if(bpxWrite(next, 0xCC)) {
                        bpxTmpTid[s] = tid; bpxTmpIdx[s] = i; bpxTmpAddr[s] = next;
                    }
                    break;
                }
            }
            if(s == 8) bpxAddr[i] = 0;         /* no slot: leave this breakpoint off */
        }
        else bpxAddr[i] = 0;                   /* one-shot */
        return 1;
    }
    return 0;
}

/*
 * Life signs for the run watchdog:
 *   1 = ddraw shows a frame (arms the watchdog; the calling thread becomes the main thread)
 *   2 = the thread fetched or peeked a window message
 *   3 = the thread starts waiting for a window message, 4 = the wait is over
 * Only the main thread counts.
 */
extern "C" void __stdcall OdinAlive(unsigned long kind)
{
    ULONG tid = OdinCurrentTid();

    if(!bpxArmed && kind != 1) bpxArm();
    siqNote(tid, kind);
    if(kind == 1 && !g_runWdStarted) {
        int secs = wdSeconds("ODIN_HANGWAIT", 15);
        TID t;
        g_mainTid = tid;
        if(secs > 0 && !__sync_lock_test_and_set(&g_runWdStarted, 1)) {
            OdinRawTrace("RUNWD-armed", NULL, tid, secs);
            DosCreateThread(&t, (PFNTHREAD)runWdThread, (ULONG)secs, 0, 65536);
        }
    }
    if(tid != g_mainTid) return;
    switch(kind) {
    case 3:  __sync_fetch_and_add(&g_waitDepth, 1); g_aliveCount++; break;
    case 4:  if(g_waitDepth > 0) __sync_fetch_and_sub(&g_waitDepth, 1); break;
    default: g_aliveCount++; break;
    }
}

/*
 * Sampling profiler (development): ODIN_PROFILE=<delay seconds>.
 * After the delay a helper thread samples the main thread (TID 1) every
 * timer tick for ODIN_PROFILE_SECS seconds (default 20): it counts the
 * instruction pointer (16 byte buckets) and, once per sample, every return
 * address of the EBP chain (inclusive time). The top entries go to
 * ODIN_PROFILE_OUT (default Z:\prof.log). Works without ODIN_TRACE, so a
 * run without logs can be measured. Only OS/2 native calls.
 */
#define PROF_SLOTS 4096
typedef struct { ULONG addr; ULONG cnt; } PROFENT;
static PROFENT profEip[PROF_SLOTS];
static PROFENT profRa[PROF_SLOTS];

static void profAdd(PROFENT *tab, ULONG addr)
{
    ULONG h = (addr * 2654435761UL) >> 20;
    int i;
    for(i = 0; i < PROF_SLOTS; i++) {
        PROFENT *e = &tab[(h + i) & (PROF_SLOTS - 1)];
        if(e->addr == addr) { e->cnt++; return; }
        if(e->addr == 0)    { e->addr = addr; e->cnt = 1; return; }
    }
}

static void profHex(char *buf, ULONG *pn, ULONG v)
{
    int j;
    for(j = 7; j >= 0; j--) buf[(*pn)++] = "0123456789ABCDEF"[(v >> (j * 4)) & 15];
}

static void profDec(char *buf, ULONG *pn, ULONG v)
{
    char tmp[12];
    int k = 0;
    do { tmp[k++] = (char)('0' + v % 10); v /= 10; } while(v && k < 11);
    while(k) buf[(*pn)++] = tmp[--k];
}

static void profWriteTop(HFILE hf, const char *title, PROFENT *tab, ULONG total)
{
    char buf[128];
    ULONG n, wr;
    int   k, i;
    const char *t;

    n = 0;
    for(t = title; *t; t++) buf[n++] = *t;
    buf[n++] = 13; buf[n++] = 10;
    DosWrite(hf, buf, n, &wr);
    for(k = 0; k < 50; k++) {
        int best = -1;
        for(i = 0; i < PROF_SLOTS; i++)
            if(tab[i].cnt && (best < 0 || tab[i].cnt > tab[best].cnt)) best = i;
        if(best < 0) break;
        n = 0;
        profDec(buf, &n, tab[best].cnt);
        buf[n++] = ' ';
        profDec(buf, &n, total ? tab[best].cnt * 100 / total : 0);
        buf[n++] = '%'; buf[n++] = ' ';
        profHex(buf, &n, tab[best].addr);
        buf[n++] = ' ';
        {   char mn[48]; int j;
            hangModNamePe(tab[best].addr, mn);
            for(j = 0; mn[j] && n < 120; j++) buf[n++] = mn[j];
        }
        buf[n++] = 13; buf[n++] = 10;
        DosWrite(hf, buf, n, &wr);
        tab[best].cnt = 0;
    }
}

/* readable check with a small page cache (the profiler checks many stack values) */
static ULONG profPageOk[32];
static int   profPageNext = 0;
static int profReadable(ULONG addr)
{
    ULONG page = addr & ~0xFFF;
    int i;
    if(addr < 0x10000 || addr >= 0x80000000) return 0;
    for(i = 0; i < 32; i++) if(profPageOk[i] == page) return 1;
    if(!hangReadable(page)) return 0;
    profPageOk[profPageNext] = page;
    profPageNext = (profPageNext + 1) & 31;
    return 1;
}

/* does addr look like a return address (preceded by a call instruction)? */
static int profIsRet(ULONG v)
{
    const unsigned char *b;
    if(v < 0x10006 || !profReadable(v - 6) || !profReadable(v - 1)) return 0;
    b = (const unsigned char *)v;
    if(b[-5] == 0xE8) return 1;                                   /* call rel32 */
    if(b[-2] == 0xFF && (b[-1] & 0x38) == 0x10) return 1;          /* call reg / [reg] */
    if(b[-3] == 0xFF && (b[-2] & 0x38) == 0x10) return 1;          /* call [reg+d8] */
    if(b[-6] == 0xFF && (b[-5] & 0x38) == 0x10) return 1;          /* call [d32] / [reg+d32] */
    return 0;
}

#define PROF_MAXTID 255
/* a thread that sits in one of these modules is waiting (message queue, semaphore,
   socket), not computing: such samples are only counted per thread */
static int profIsWait(ULONG eip)
{
    char mn[48];
    if(eip < 0x20000) return 1;                 /* 16 bit kernel entry thunks */
    hangModName(eip, mn);
    if(!strncmp(mn, "KERNEL32+o1:", 12)) return 1;   /* 496: libwrap stubs (_DosWaitEventSem, _DosSleep) */
    if(!strncmp(mn, "WGSS50+", 7) || !strncmp(mn, "PMMERGE+", 8) ||
       !strncmp(mn, "DOSCALL1+", 9) || !strncmp(mn, "TCPIP32+", 8) ||
       !strncmp(mn, "SO32DLL+", 8))
        return 1;
    return 0;
}
/* CPU time per thread (DosQuerySysState): the sampling above cannot tell a thread that is
 * blocked in the kernel from one that spends its time in kernel calls (memory management
 * in a VM is expensive); the kernel's own counters can. Layout as in the toolkit's
 * qsPtrRec/qsPrec/qsTrec. */
#ifndef QS_PROCESS
APIRET APIENTRY DosQuerySysState(ULONG EntityList, ULONG EntityLevel, PID pid,
                                 TID tid, PVOID pDataBuf, ULONG cbBuf);
#endif
typedef struct { ULONG RecType; USHORT tid, slot; ULONG sleepid, priority, systime, usertime;
                 UCHAR state, pad; USHORT pad2; } PROFQSTREC;
typedef struct { ULONG RecType; PROFQSTREC *pThrdRec; USHORT pid, ppid; ULONG type, stat, sgid;
                 USHORT hMte, cTCB; } PROFQSPREC;
typedef struct { PVOID pGlobalRec; PROFQSPREC *pProcRec; } PROFQSPTRREC;
static ULONG profSys0[PROF_MAXTID + 1], profUsr0[PROF_MAXTID + 1];
static ULONG profSys1[PROF_MAXTID + 1], profUsr1[PROF_MAXTID + 1];
static char  profQsBuf[256 * 1024];

static void profCpuSnap(ULONG pid, ULONG *sys, ULONG *usr)
{
    PROFQSPTRREC *ptr = (PROFQSPTRREC *)profQsBuf;
    PROFQSPREC   *pr;
    int i;
    memset(sys, 0, sizeof(ULONG) * (PROF_MAXTID + 1));
    memset(usr, 0, sizeof(ULONG) * (PROF_MAXTID + 1));
    if(DosQuerySysState(0x01 /*QS_PROCESS*/, 0, pid, 0, profQsBuf, sizeof(profQsBuf)) != 0) return;
    pr = ptr->pProcRec;
    if(!pr || !pr->pThrdRec) return;
    for(i = 0; i < pr->cTCB; i++) {
        PROFQSTREC *t = &pr->pThrdRec[i];
        if(t->tid <= PROF_MAXTID) { sys[t->tid] = t->systime; usr[t->tid] = t->usertime; }
    }
}

#define THRN_MAX 1024
#define THRN_LEN 28
static char g_thrName[THRN_MAX][THRN_LEN];

static void APIENTRY waitSnapThread(ULONG);
static void APIENTRY profThread(ULONG delay)
{
    const char *p   = getenv("ODIN_PROFILE_SECS");
    const char *out = getenv("ODIN_PROFILE_OUT");
    ULONG secs = (p && atoi(p) > 0) ? (ULONG)atoi(p) : 20;
    ULONG start, now, total = 0;
    static ULONG perTid[PROF_MAXTID + 1], busyTid[PROF_MAXTID + 1];
    CONTEXTRECORD ctx;
    HFILE hf;
    ULONG act;
    PTIB ptib;
    PPIB ppib;
    TID self;
    int tid;

    memset(perTid, 0, sizeof(perTid));
    memset(busyTid, 0, sizeof(busyTid));
    DosGetInfoBlocks(&ptib, &ppib);
    self = ptib->tib_ptib2->tib2_ultid;
    if(!out || !*out) out = "C:\\VAR\\TEMP\\prof.log";
    DosSleep(delay * 1000);
    /* measuring starts now */
    DosSetPriority(PRTYS_THREAD, PRTYC_TIMECRITICAL, 0, 0);
    profCpuSnap(ppib->pib_ulpid, profSys0, profUsr0);
    DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &start, sizeof(start));
    for(;;) {
        DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &now, sizeof(now));
        if(now - start >= secs * 1000) break;
        DosSleep(1);
        total++;
        for(tid = 1; tid <= PROF_MAXTID; tid++) {
            if((TID)tid == self) continue;
            if(DosSuspendThread(tid) != 0) continue;
            memset(&ctx, 0, sizeof(ctx));
            ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
            if(DosQueryThreadContext(tid, 1, &ctx) == 0) {
                ULONG esp = ctx.ctx_RegEsp, k;
                int found = 0;
                perTid[tid]++;
                if(profIsWait(ctx.ctx_RegEip)) {
                    DosResumeThread(tid);
                    continue;
                }
                busyTid[tid]++;
                /* busy samples only; 16 byte buckets of all threads together */
                profAdd(profEip, ctx.ctx_RegEip & ~0xF);
                /* first return addresses on the stack (works without EBP frames) */
                for(k = 0; k < 160 && found < 6; k++) {
                    ULONG a = esp + k * 4, v;
                    if(!profReadable(a)) break;
                    v = *(ULONG *)a;
                    if(profIsRet(v)) {
                        profAdd(profRa, v & ~0xF);
                        found++;
                    }
                }
            }
            DosResumeThread(tid);
        }
    }
    /* measuring done */
    profCpuSnap(ppib->pib_ulpid, profSys1, profUsr1);
    if(DosOpen((PSZ)out, &hf, &act, 0, 0, OPEN_ACTION_REPLACE_IF_EXISTS | OPEN_ACTION_CREATE_IF_NEW,
               OPEN_ACCESS_WRITEONLY | OPEN_SHARE_DENYNONE, NULL) == 0) {
        char buf[96];
        ULONG n = 0, wr;
        const char *t = "PROF ticks=";
        for(; *t; t++) buf[n++] = *t;
        profDec(buf, &n, total);
        buf[n++] = ' '; buf[n++] = 'm'; buf[n++] = 's'; buf[n++] = '=';
        profDec(buf, &n, secs * 1000);
        buf[n++] = 13; buf[n++] = 10;
        DosWrite(hf, buf, n, &wr);
        for(tid = 1; tid <= PROF_MAXTID; tid++) {
            if(!perTid[tid]) continue;
            n = 0;
            t = "thread ";
            for(; *t; t++) buf[n++] = *t;
            profDec(buf, &n, tid);
            buf[n++] = ':'; buf[n++] = ' ';
            profDec(buf, &n, perTid[tid]);
            buf[n++] = ' '; buf[n++] = 'b'; buf[n++] = 'u'; buf[n++] = 's'; buf[n++] = 'y'; buf[n++] = ' ';
            profDec(buf, &n, busyTid[tid]);
            /* kernel / user CPU time of the thread during the measurement (kernel units) */
            buf[n++] = ' '; buf[n++] = 's'; buf[n++] = 'y'; buf[n++] = 's'; buf[n++] = ' ';
            profDec(buf, &n, profSys1[tid] - profSys0[tid]);
            buf[n++] = ' '; buf[n++] = 'u'; buf[n++] = 's'; buf[n++] = 'r'; buf[n++] = ' ';
            profDec(buf, &n, profUsr1[tid] - profUsr0[tid]);
            if(tid < THRN_MAX && g_thrName[tid][0]) {      /* Chrome's thread name */
                const char *q = g_thrName[tid];
                buf[n++] = ' ';
                while(*q && n < sizeof(buf) - 3) buf[n++] = *q++;
            }
            buf[n++] = 13; buf[n++] = 10;
            DosWrite(hf, buf, n, &wr);
        }
        profWriteTop(hf, "== EIP of busy samples (16 byte buckets, all threads) ==", profEip, total);
        profWriteTop(hf, "== stack return addresses of busy samples ==", profRa, total);
        DosClose(hf);
    }
}

/*
 * Patch 572: what do the threads do while a video plays? (ODIN_VIDPROF=1, Z:\\ODINVID.LOG)
 * Starts by itself 15 s after the first decoder thread (CodecWorker, dav1d-worker) got its
 * name, measures 20 s, and once more 20 s later. Every 5 ms the threads that used the most CPU time
 * in the last second are stopped for a moment: instruction pointer (table E) and the first
 * two return addresses on the stack (table R), per thread.
 */
#define VP_SLOTS 16384
#define VP_TOP   12
typedef struct { ULONG tid, a, b, cnt; } VPENT;
static ULONG vpLost;
static void vpAdd(VPENT *tab, ULONG tid, ULONG a, ULONG b)
{
    ULONG h = ((a ^ (b << 7) ^ (tid << 20)) * 2654435761UL) >> 18;
    int i;
    for(i = 0; i < 64; i++) {
        VPENT *e = &tab[(h + i) & (VP_SLOTS - 1)];
        if(!e->cnt) { e->tid = tid; e->a = a; e->b = b; e->cnt = 1; return; }
        if(e->tid == tid && e->a == a && e->b == b) { e->cnt++; return; }
    }
    vpLost++;
}
static ULONG vpPage[64];
static int   vpPageNext = 0;
/* like profReadable, but also above 2 GB, where the shared Odin dlls are */
static int vpReadable(ULONG addr)
{
    ULONG page = addr & ~0xFFFUL;
    int i;
    if(addr < 0x10000 || addr >= 0xC0000000UL) return 0;
    for(i = 0; i < 64; i++) if(vpPage[i] == page) return 1;
    if(!hangReadable(page)) return 0;
    vpPage[vpPageNext] = page;
    vpPageNext = (vpPageNext + 1) & 63;
    return 1;
}
static int vpIsRet(ULONG v)
{
    const unsigned char *b = (const unsigned char *)v;
    if(v < 0x10006 || !vpReadable(v - 6) || !vpReadable(v - 1)) return 0;
    if(b[-5] == 0xE8) return 1;
    if(b[-2] == 0xFF && (b[-1] & 0x38) == 0x10) return 1;
    if(b[-3] == 0xFF && (b[-2] & 0x38) == 0x10) return 1;
    if(b[-6] == 0xFF && (b[-5] & 0x38) == 0x10) return 1;
    return 0;
}
static int vpDecoding(void)
{
    int i;
    for(i = 1; i < THRN_MAX; i++)
        if(!strncmp(g_thrName[i], "CodecWorker", 11) || !strncmp(g_thrName[i], "dav1d", 5)) return 1;
    return 0;
}
static char  vpBuf[8192];
static ULONG vpN;
static void vpFlush(HFILE hf)
{
    ULONG wr;
    if(vpN) DosWrite(hf, vpBuf, vpN, &wr);
    vpN = 0;
}
static void vpStr(const char *s) { while(*s && vpN < sizeof(vpBuf) - 4) vpBuf[vpN++] = *s++; }
static void vpNum(ULONG v)       { vpBuf[vpN++] = ' '; profDec(vpBuf, &vpN, v); }
static void vpAddr(ULONG a)
{
    char mn[64];
    vpBuf[vpN++] = ' '; profHex(vpBuf, &vpN, a); vpBuf[vpN++] = ' ';
    mn[0] = 0;
    if(a) hangModNamePe(a, mn);
    vpStr(mn[0] ? mn : "?");
}
static void vpEnd(HFILE hf)
{
    vpBuf[vpN++] = 13; vpBuf[vpN++] = 10;
    if(vpN > sizeof(vpBuf) - 512) vpFlush(hf);
}
static void APIENTRY vidProfThread(ULONG)
{
    static ULONG sys0[PROF_MAXTID + 1], usr0[PROF_MAXTID + 1], sysA[PROF_MAXTID + 1], usrA[PROF_MAXTID + 1];
    static ULONG sysB[PROF_MAXTID + 1], usrB[PROF_MAXTID + 1], seen[PROF_MAXTID + 1];
    CONTEXTRECORD ctx;
    VPENT *te = NULL, *tr;
    PTIB ptib;
    PPIB ppib;
    TID  self;
    ULONG start, now, last, ticks, pid, act, at;
    int  tops[VP_TOP], nTops, run, i, k, tid;
    HFILE hf;

    DosGetInfoBlocks(&ptib, &ppib);
    self = ptib->tib_ptib2->tib2_ultid;
    pid  = ppib->pib_ulpid;
    if(DosAllocMem((PVOID *)&te, 2 * VP_SLOTS * sizeof(VPENT), PAG_READ | PAG_WRITE | PAG_COMMIT)) return;
    tr = te + VP_SLOTS;
    while(!vpDecoding()) DosSleep(1000);
    DosSleep(15000);
    DosSetPriority(PRTYS_THREAD, PRTYC_TIMECRITICAL, 0, 0);
    for(run = 1; run <= 2; run++) {
        memset(te, 0, 2 * VP_SLOTS * sizeof(VPENT));
        memset(seen, 0, sizeof(seen));
        vpLost = 0; ticks = 0;
        profCpuSnap(pid, sys0, usr0);
        memcpy(sysA, sys0, sizeof(sys0)); memcpy(usrA, usr0, sizeof(usr0));
        DosSleep(1000);
        nTops = 0;
        DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &start, sizeof(start));
        last = start - 1000;
        for(;;) {
            DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &now, sizeof(now));
            if(now - start >= 20000) break;
            if(now - last >= 1000) {                /* the busiest threads of the last second */
                last = now;
                profCpuSnap(pid, sysB, usrB);
                nTops = 0;
                for(k = 0; k < VP_TOP; k++) {
                    int best = 0; ULONG bv = 0;
                    for(tid = 1; tid <= PROF_MAXTID; tid++) {
                        ULONG d = sysB[tid] + usrB[tid] - sysA[tid] - usrA[tid];
                        if((TID)tid == self || (LONG)d <= 0) continue;
                        for(i = 0; i < nTops && tops[i] != tid; i++) ;
                        if(i == nTops && d > bv) { best = tid; bv = d; }
                    }
                    if(!best) break;
                    tops[nTops++] = best;
                }
                memcpy(sysA, sysB, sizeof(sysA)); memcpy(usrA, usrB, sizeof(usrA));
            }
            DosSleep(5);
            ticks++;
            for(k = 0; k < nTops; k++) {
                tid = tops[k];
                if(DosSuspendThread(tid) != 0) continue;
                memset(&ctx, 0, sizeof(ctx));
                ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
                if(DosQueryThreadContext(tid, 1, &ctx) == 0) {
                    ULONG ra[2], f = 0, j;
                    ra[0] = ra[1] = 0;
                    for(j = 0; j < 160 && f < 2; j++) {
                        ULONG a = ctx.ctx_RegEsp + j * 4, v;
                        if(!vpReadable(a)) break;
                        v = *(ULONG *)a;
                        if(vpIsRet(v)) ra[f++] = v;
                    }
                    DosResumeThread(tid);
                    seen[tid]++;
                    vpAdd(te, tid, ctx.ctx_RegEip & ~0xFUL, 0);
                    vpAdd(tr, tid, ra[0], ra[1]);
                }
                else DosResumeThread(tid);
            }
        }
        profCpuSnap(pid, sysB, usrB);
        if(DosOpen((PSZ)"C:\\VAR\\TEMP\\ODINVID.LOG", &hf, &act, 0, 0, OPEN_ACTION_OPEN_IF_EXISTS | OPEN_ACTION_CREATE_IF_NEW,
                   OPEN_ACCESS_WRITEONLY | OPEN_SHARE_DENYNONE, NULL) == 0) {
            DosSetFilePtr(hf, 0, FILE_END, &at);
            vpN = 0;
            vpStr("VPRUN"); vpNum(run); vpNum(now - start); vpNum(ticks); vpNum(vpLost); vpEnd(hf);
            for(tid = 1; tid <= PROF_MAXTID; tid++) {   /* samples, kernel time, user time */
                ULONG s = sysB[tid] - sys0[tid], u = usrB[tid] - usr0[tid];
                if(!seen[tid] && !s && !u) continue;
                vpStr("VPT"); vpNum(run); vpNum(tid); vpNum(seen[tid]); vpNum(s); vpNum(u);
                vpBuf[vpN++] = ' ';
                vpStr(g_thrName[tid][0] ? g_thrName[tid] : "-"); vpEnd(hf);
            }
            for(i = 0; i < VP_SLOTS; i++) if(te[i].cnt) {
                vpStr("VPE"); vpNum(run); vpNum(te[i].tid); vpNum(te[i].cnt); vpAddr(te[i].a); vpEnd(hf);
            }
            for(i = 0; i < VP_SLOTS; i++) if(tr[i].cnt > 1) {
                vpStr("VPR"); vpNum(run); vpNum(tr[i].tid); vpNum(tr[i].cnt); vpAddr(tr[i].a); vpAddr(tr[i].b); vpEnd(hf);
            }
            vpFlush(hf);
            DosClose(hf);
        }
        DosSleep(20000);
    }
    DosFreeMem(te);
}

/* Patch 575: ODIN_VIZSTAT=1, Z:\\ODINVIZ.LOG, every 5 s: scaled pixels (scale573.h) and CPU time of the
 * threads. Reads counters only. */
struct Viz575 { ULONG w, h, dx, calls, pixels, seen; volatile ULONG tid; ULONG pad; };
extern "C" Viz575 g_viz575[1024];
extern "C" volatile ULONG g_viz575Epoch, g_viz575Lost;
struct Viz578 { ULONG lastY, draws, same, top, cks, tLo, tHi, g[6], pad[3]; };   /* scale573.h */
extern "C" Viz578 g_viz578[1024];
static int stlFmt(char *out, const char *f, ...);       /* below; there is no stdio.h here */
/* 580: real load per CPU, late timeouts, time from wake-up to running (all below) */
static volatile int viz580 = 0;
static int viz580Text(char *out, ULONG pid, ULONG stamp);
static int run589Text(char *out);                       /* 589: run589.h */
static void APIENTRY run589Thread(ULONG);
static void APIENTRY vizStatThread(ULONG)
{
    static ULONG sum[1024][2];
    static Viz578 fr[1024];
    static ULONG s0[PROF_MAXTID + 1], u0[PROF_MAXTID + 1], s1[PROF_MAXTID + 1], u1[PROF_MAXTID + 1];
    static char b[28672];
    PTIB ptib; PPIB ppib;
    ULONG t0 = 0, t1 = 0, act, at, wr;
    HFILE hf;
    int i, k;
    DosGetInfoBlocks(&ptib, &ppib);
    memset(sum, 0, sizeof(sum));
    viz580Text(b, ppib->pib_ulpid, 0);                  /* first values */
    viz580 = 1;
    profCpuSnap(ppib->pib_ulpid, s0, u0);
    DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &t0, sizeof(t0));
    for(;;) {
        DosSleep(5000);
        profCpuSnap(ppib->pib_ulpid, s1, u1);
        DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &t1, sizeof(t1));
        int n = stlFmt(b, "VZ %lu span %lu\r\n", (unsigned long)t1, (unsigned long)(t1 - t0));
        /* calls and pixels of this interval; the counters start again (a call that comes in between
         * may get lost, that does not matter) */
        ULONG all = 0, lost = g_viz575Lost;
        for(i = 0; i < 1024; i++) {
            Viz575 *r = &g_viz575[i];
            sum[i][0] = sum[i][1] = 0;
            Viz578 *f = &g_viz578[i];                   /* 578: drawings of this interval */
            fr[i] = *f;
            if(f->draws) { f->draws = f->same = f->top = 0; memset(f->g, 0, sizeof(f->g)); }
            if(!r->tid || r->tid == 0xffffffffUL || !r->calls) continue;
            sum[i][0] = r->calls; sum[i][1] = r->pixels;
            r->calls = 0; r->pixels = 0;
            all += sum[i][1];
        }
        g_viz575Epoch++;
        n += stlFmt(b + n, "VZA pixels %lu lost %lu\r\n", (unsigned long)all, (unsigned long)lost);
        for(k = 0; k < 24; k++) {                       /* the largest */
            int best = -1;
            for(i = 0; i < 1024; i++) if(sum[i][1] && (best < 0 || sum[i][1] > sum[best][1])) best = i;
            if(best < 0) break;
            Viz575 *r = &g_viz575[best];
            n += stlFmt(b + n, "VZS src %lux%lu step %lx tid %lu calls %lu pixels %lu %.20s\r\n", (unsigned long)r->w,
                        (unsigned long)r->h, (unsigned long)r->dx, (unsigned long)r->tid, (unsigned long)sum[best][0],
                        (unsigned long)sum[best][1], r->tid < THRN_MAX ? g_thrName[r->tid] : "");
            Viz578 *f = &fr[best];
            if(f->draws)
                n += stlFmt(b + n, "VZF src %lux%lu draws %lu same %lu top %lu ms <8 %lu <16 %lu <24 %lu <36 %lu <50 %lu more %lu\r\n",
                            (unsigned long)r->w, (unsigned long)r->h, (unsigned long)f->draws, (unsigned long)f->same,
                            (unsigned long)f->top, (unsigned long)f->g[0], (unsigned long)f->g[1], (unsigned long)f->g[2],
                            (unsigned long)f->g[3], (unsigned long)f->g[4], (unsigned long)f->g[5]);
            sum[best][1] = 0;
        }
        for(k = 0; k < 14; k++) {
            int best = 0; ULONG bv = 0;
            for(i = 1; i <= PROF_MAXTID; i++) {
                ULONG d = s1[i] + u1[i] - s0[i] - u0[i];
                if((LONG)d > 0 && d > bv) { best = i; bv = d; }
            }
            if(!best) break;
            n += stlFmt(b + n, "VZT tid %lu sys %lu usr %lu %.24s\r\n", (unsigned long)best, (unsigned long)(s1[best] - s0[best]),
                         (unsigned long)(u1[best] - u0[best]), g_thrName[best]);
            s0[best] = s1[best]; u0[best] = u1[best];
        }
        n += viz580Text(b + n, ppib->pib_ulpid, t1);
        n += run589Text(b + n);
        memcpy(s0, s1, sizeof(s0)); memcpy(u0, u1, sizeof(u0));
        t0 = t1;
        if(DosOpen((PSZ)"C:\\VAR\\TEMP\\ODINVIZ.LOG", &hf, &act, 0, 0, OPEN_ACTION_OPEN_IF_EXISTS | OPEN_ACTION_CREATE_IF_NEW,
                   OPEN_ACCESS_WRITEONLY | OPEN_SHARE_DENYNONE, NULL) == 0) {
            DosSetFilePtr(hf, 0, FILE_END, &at);
            DosWrite(hf, b, n, &wr);
            DosClose(hf);
        }
    }
}

/*
 * Fiber stack watch (ODIN_TRACE and ODIN_STACKWATCH=1): a helper thread looks at the threads every 20 ms. When one
 * runs on a fiber stack (fiber.cpp) and has less than 512 KB of it left, the return addresses on its
 * stack are logged once: STK-seq (the innermost 60, in order) and STK-top (the most frequent ones; an
 * endless recursion shows up as a few addresses with high counts). OS/2 ends a process that runs off a
 * fiber stack without any Win32 exception, so this is the only trace of it.
 */
extern "C" int OdinFiberStackOf(unsigned long esp, unsigned long *low, unsigned long *top);   /* fiber.cpp */
#define STK_SLOTS 1024
static PROFENT stkTab[STK_SLOTS];

static void stkAdd(ULONG addr)
{
    ULONG h = (addr * 2654435761UL) >> 22;
    int i;
    for(i = 0; i < STK_SLOTS; i++) {
        PROFENT *e = &stkTab[(h + i) & (STK_SLOTS - 1)];
        if(e->addr == addr) { e->cnt++; return; }
        if(e->addr == 0)    { e->addr = addr; e->cnt = 1; return; }
    }
}

static void stkDump(int tid, ULONG esp, ULONG eip, ULONG low, ULONG top)
{
    char  mn[48];
    ULONG a, end, v;
    int   seq = 0, k, i;

    OdinRawTrace("STK-low", NULL, (ULONG)tid, esp - low);
    hangModName(eip, mn);
    OdinRawTrace("STK-eip", mn, eip, esp);
    memset(stkTab, 0, sizeof(stkTab));
    end = esp + 1024*1024;
    if(end > top) end = top;
    for(a = esp; a + 4 <= end; a += 4) {
        if(!profReadable(a)) break;
        v = *(ULONG *)a;
        if(!profIsRet(v)) continue;
        if(seq < 60) {
            hangModName(v, mn);
            OdinRawTrace("STK-seq", mn, v, a - esp);
            seq++;
        }
        stkAdd(v);
    }
    for(k = 0; k < 35; k++) {
        int best = -1;
        for(i = 0; i < STK_SLOTS; i++)
            if(stkTab[i].cnt && (best < 0 || stkTab[i].cnt > stkTab[best].cnt)) best = i;
        if(best < 0) break;
        hangModName(stkTab[best].addr, mn);
        OdinRawTrace("STK-top", mn, stkTab[best].addr, stkTab[best].cnt);
        stkTab[best].cnt = 0;
    }
}

static void APIENTRY stkWatchThread(ULONG ms)
{
    CONTEXTRECORD ctx;
    PTIB ptib;
    PPIB ppib;
    TID  self;
    int  tid, dumped = 0;

    DosGetInfoBlocks(&ptib, &ppib);
    self = ptib->tib_ptib2->tib2_ultid;
    while(!dumped) {
        DosSleep(ms);
        for(tid = 1; tid <= PROF_MAXTID && !dumped; tid++) {
            ULONG low, top;
            if((TID)tid == self) continue;
            if(DosSuspendThread(tid) != 0) continue;
            memset(&ctx, 0, sizeof(ctx));
            ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
            if(DosQueryThreadContext(tid, 1, &ctx) == 0 &&
               OdinFiberStackOf(ctx.ctx_RegEsp, &low, &top) &&
               ctx.ctx_RegEsp - low < 512*1024)
            {
                stkDump(tid, ctx.ctx_RegEsp, ctx.ctx_RegEip, low, top);
                dumped = 1;
            }
            DosResumeThread(tid);
        }
    }
}

/* Crash note, also without ODIN_TRACE: the first real faults of a process (not the demand
 * paging ones) as one line each in Z:\ODINCRASH.LOG, with the module of the fault
 * address and the free shared memory below 512 MB (QSV_MAXSHMEM: an exhausted low arena is
 * the usual cause of Supermium's deliberate crashes). */
#ifndef QSV_MAXSHMEM
#define QSV_MAXSHMEM 22
#endif
extern "C" void OdinAllocAudit345(ULONG *out);
extern "C" void OdinMapAudit345(ULONG *out);
static void crashHex(char *buf, ULONG *n, unsigned long v)
{
    int j;
    for(j = 7; j >= 0; j--) buf[(*n)++] = "0123456789ABCDEF"[(v >> (j * 4)) & 15];
    buf[(*n)++] = ' ';
}
#define CRASH_LOG "C:\\VAR\\TEMP\\ODINCRASH.LOG"
#define MEM_LOG   "C:\\VAR\\TEMP\\ODINMEM.LOG"
/* Set once at startup, before watchdog and normal application activity. */
static volatile LONG log378Level = 1;
/* Focus mode trims diagnostic traffic; memory allocator and OOM capture stay
 * identical to 412. Set ODIN_FOCUS413=0 for the previous logging policy. */
static volatile LONG focus413 = 1;
/* Performance measurements are independent of the memory-debug focus mode. */
static volatile LONG perf423 = 1;
/* 425: narrowly scoped, disable with ODIN_LATENCY425=0. Only use spare
 * capacity when every CPU has headroom in a recent valid native sample. */
static volatile LONG latency425=1;
static volatile LONG latency427=1;
/* 441: enable only the additional VideoFrameCompositor fast path.
 * Compositor diagnostics remain enabled independently for A/B comparisons. */
static volatile LONG latency441=1;
/* 442: 0 legacy; 1 one-object multi-wait; 2 sliced single-wait control.
 * These modes are independent of log level, and the 0 mode still records
 * signal/wait diagnostics when logging is enabled. */
static volatile ULONG wait442Mode=1;
/* 430: native CPU gate independent of log level, and quicker startup sampling. */
static volatile LONG latency430=1;
static volatile ULONG task453=0;
static volatile ULONG cs455=0,wake455=0;
static volatile ULONG cs455Try=0,cs455Hit=0,cs455Fallback=0;
static volatile ULONG wake455Fast=0,wake455Legacy=0,wake455ResetFail=0;
extern "C" unsigned long OdinCS455Enabled(void) { return cs455; }
extern "C" void OdinCS455Record(ULONG hit) {
    if(!task453) return;
    __sync_fetch_and_add(&cs455Try,1);
    if(hit) __sync_fetch_and_add(&cs455Hit,1);
    else __sync_fetch_and_add(&cs455Fallback,1);
}

extern "C" unsigned long OdinTask453Enabled(void) { return task453; }
static volatile ULONG dispatch453[6];
static ULONG key334Depth, key334WaitDepth;
struct Key454Scope {
    unsigned long long start;
    ULONG stage[59],calls[59],outerWait,outerCount,keyedWait,keyedCount;
};
static Key454Scope key454;
struct Key454Row {
    ULONG endTscMs,duration,pm,pmCalls,gdi,gdiCalls,send,sendCalls,wait,waitCalls,keyed,keyedCalls;
    ULONG stages[11];
};
static Key454Row key454Rows[128];
static volatile ULONG key454Write=0,key454Read=0,key454Dropped=0;

static ULONG cpu443=2;
static ULONG iocp444=1;
extern "C" const char *OdinMap443Marker(void);
static ULONG start430Ms=0;
static volatile ULONG idle425Pm=0, idle425MinPm=0, idle425Stamp=0;

extern "C" int Odin381DetailedLogging(void) { return log378Level == 2 && !focus413; }
/* Patch 348: immediate, independent native event log. No Win32 heap or trace lock.
 * Open with deny-write to serialize appends across processes. Bounded retries.
 * All numeric fields are hex. a/b/c meanings depend on tag.
 */
extern "C" int Odin355CaptureEvent(const char *, ULONG, ULONG, ULONG);
static void memFail341(const char *fn, ULONG ms);   /* 492: also at the OOM exit */
/* 412: bounded metadata-only ring, no heap, no file I/O on hot path. */
#define RES412_GROUPS 64
#define RES412_ROWS 64
struct Res412Row { ULONG seq, tid, op, caller, addr, size, flags, protect, result, err, route; };
struct Res412Group {
    volatile LONG lock;
    ULONG head, count;
    Res412Row rows[RES412_ROWS];
};
static Res412Group res412[RES412_GROUPS];
extern "C" void Odin412ReserveRecord(ULONG tid, ULONG op, ULONG caller,
    ULONG addr, ULONG size, ULONG flags, ULONG protect, ULONG result,
    ULONG err, ULONG route)
{
    if(!tid) return;
    Res412Group *g=&res412[tid&(RES412_GROUPS-1)];
    if(__sync_lock_test_and_set(&g->lock,1)) return;
    ULONG seq=g->head++;
    if(g->count<RES412_ROWS) ++g->count;
    Res412Row *r=&g->rows[seq&(RES412_ROWS-1)];
    r->seq=seq; r->tid=tid; r->op=op; r->caller=caller; r->addr=addr;
    r->size=size; r->flags=flags; r->protect=protect; r->result=result;
    r->err=err; r->route=route;
    __sync_lock_release(&g->lock);
}
extern "C" void OdinPadding412(ULONG *out);
extern "C" void OdinPadClass419(ULONG *out);
extern "C" void OdinSplit520Stats(ULONG *out);
extern "C" void OdinArena521Stats(ULONG pool, ULONG *out);
extern "C" void OdinFloor523Stats(ULONG *out);
static void oom412Dump(HFILE hf, ULONG pid, ULONG tid, ULONG ms)
{
    char b[256]; ULONG n=0, wr=0, i, v[3];
    const char *q;
    OdinPadding412(v);
    for(q="OOM412-PADDING pid tid ms records requested backing ";*q;) b[n++]=*q++;
    crashHex(b,&n,pid); crashHex(b,&n,tid); crashHex(b,&n,ms);
    for(i=0;i<3;i++) crashHex(b,&n,v[i]);
    b[n++]=13; b[n++]=10; DosWrite(hf,b,n,&wr);
    ULONG c419[15]; OdinPadClass419(c419);
    for(ULONG k419=0;k419<5;k419++) {
        n=0;
        for(q="PADCLASS419 pid tid ms class records requested backing ";*q;) b[n++]=*q++;
        crashHex(b,&n,pid); crashHex(b,&n,tid); crashHex(b,&n,ms); crashHex(b,&n,k419);
        for(i=0;i<3;i++) crashHex(b,&n,c419[k419*3+i]);
        b[n++]=13; b[n++]=10; DosWrite(hf,b,n,&wr);
    }
    Res412Group *g=&res412[tid&(RES412_GROUPS-1)];
    Res412Row copy[RES412_ROWS];
    ULONG count=0;
    if(!__sync_lock_test_and_set(&g->lock,1)) {
        ULONG first=g->head-g->count;
        for(i=0;i<g->count;i++) {
            Res412Row *r=&g->rows[(first+i)&(RES412_ROWS-1)];
            if(r->tid==tid) copy[count++]=*r;
        }
        __sync_lock_release(&g->lock);
    }
    n=0;
    for(q="OOM412-BEGIN pid tid ms rows ";*q;) b[n++]=*q++;
    crashHex(b,&n,pid); crashHex(b,&n,tid); crashHex(b,&n,ms); crashHex(b,&n,count);
    b[n++]=13; b[n++]=10; DosWrite(hf,b,n,&wr);
    for(i=0;i<count;i++) {
        Res412Row *r=&copy[i];
        n=0;
        for(q="OOM412-VA seq tid op caller addr size flags prot result err route ";*q;) b[n++]=*q++;
        ULONG a[]={r->seq,r->tid,r->op,r->caller,r->addr,r->size,r->flags,
                   r->protect,r->result,r->err,r->route};
        for(ULONG j=0;j<sizeof(a)/sizeof(a[0]);j++) crashHex(b,&n,a[j]);
        b[n++]=13; b[n++]=10; DosWrite(hf,b,n,&wr);
    }
}
/* 394: always-on in-memory ring for map events; no file I/O, survives
 * events swallowed on the experimental high stack (Odin355CaptureEvent). */
static const char * volatile odin394Tag[16];
static volatile ULONG odin394A[16], odin394B[16], odin394C[16], odin394Idx;
extern "C" void Odin394Note(const char *tag, ULONG a, ULONG b, ULONG c)
{
    ULONG q = __sync_fetch_and_add(&odin394Idx, 1) & 15;
    odin394A[q]=a; odin394B[q]=b; odin394C[q]=c; odin394Tag[q]=tag;
}
extern "C" void OdinEvent348(const char *tag, unsigned long a,
                             unsigned long b, unsigned long c)
{
    if(log378Level < 2 &&
       (!strcmp(tag,"HIPROT372") || !strcmp(tag,"VQBASE375") ||
        !strcmp(tag,"HISHARE372") || !strcmp(tag,"HIREF372") ||
        !strcmp(tag,"HIREMAIN372") || !strcmp(tag,"VQ375") ||
        !strcmp(tag,"VIEW369") || !strcmp(tag,"VIEW369INFO") ||
        !strcmp(tag,"UNVIEW369"))) return;   /* 480: BIGALIAS368 (aliases >= 8 MB) is always logged */
    if(!strncmp(tag,"MMAP",4) || !strncmp(tag,"CFM",3) || !strncmp(tag,"MAPERR",6))
        Odin394Note(tag,a,b,c);
    if(Odin355CaptureEvent(tag,a,b,c)) return;
    /* Suppress only known routine, high-frequency event rows. Capture events
     * above, unexpected tags, pool drops and termination remain untouched. */
    if(focus413 &&
       (!strcmp(tag,"HS351_REQ") || !strcmp(tag,"HS351_ENTRY") ||
        !strcmp(tag,"HS351_RETURN") || !strcmp(tag,"HS351_EXIT") ||
        !strcmp(tag,"STACKREQ") || !strcmp(tag,"STACK") ||
        !strcmp(tag,"MAPARGS371") || !strcmp(tag,"MAPCALL371"))) return;
    unsigned short sel = RestoreOS2FS();
    PTIB tib = NULL; PPIB pib = NULL;
    ULONG n = 0, ms = 0, shm = 0, act, wr, i;
    HFILE hf;
    char buf[192];
    const char *p;
    if(DosGetInfoBlocks(&tib, &pib) == 0 && tib && pib && tib->tib_ptib2) {
        DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &ms, sizeof(ms));
        DosQuerySysInfo(QSV_MAXSHMEM, QSV_MAXSHMEM, &shm, sizeof(shm));
        for(p="EVENT348 "; *p;) buf[n++]=*p++;
        for(p=tag; *p && n<40;) buf[n++]=*p++;
        buf[n++]=' ';
        for(p="pid tid ms a b c shfree "; *p;) buf[n++]=*p++;
        crashHex(buf,&n,pib->pib_ulpid);
        crashHex(buf,&n,tib->tib_ptib2->tib2_ultid);
        crashHex(buf,&n,ms);
        crashHex(buf,&n,a); crashHex(buf,&n,b); crashHex(buf,&n,c);
        crashHex(buf,&n,shm);
        buf[n++]=13; buf[n++]=10;
        for(i=0; i<5; ++i) {
            if(DosOpen((PSZ)"C:\\VAR\\TEMP\\ODINEND.LOG", &hf, &act, 0, 0,
                       OPEN_ACTION_OPEN_IF_EXISTS | OPEN_ACTION_CREATE_IF_NEW,
                       OPEN_ACCESS_WRITEONLY | OPEN_SHARE_DENYWRITE, NULL)==0) {
                if(DosSetFilePtr(hf,0,FILE_END,&wr)==0) {
                    DosWrite(hf,buf,n,&wr);
                    if(!strcmp(tag,"TERMINATE")) {
                        /* Best effort only, no PE loader lock or stack walk.
                         * Reuse the open event log; the original event is
                         * already written even if native symbol lookup fails. */
                        char mn[48]; ULONG tid=tib->tib_ptib2->tib2_ultid;
                        hangModName(c,mn);
                        n=0;
                        for(p="TERM381 pid tid ms caller exit module thread ";*p;) buf[n++]=*p++;
                        crashHex(buf,&n,pib->pib_ulpid); crashHex(buf,&n,tid);
                        crashHex(buf,&n,ms); crashHex(buf,&n,c); crashHex(buf,&n,b);
                        for(p=mn[0]?mn:"?";*p && n<145;) buf[n++]=*p++;
                        buf[n++]=' ';
                        if(tid<THRN_MAX) {
                            for(ULONG k=0;k<THRN_LEN && g_thrName[tid][k] && n<187;++k)
                                buf[n++]=g_thrName[tid][k];
                        }
                        buf[n++]=13; buf[n++]=10; DosWrite(hf,buf,n,&wr);
                        if(b==0xffff7001UL) { oom412Dump(hf,pib->pib_ulpid,tid,ms); memFail341("C:\\VAR\\TEMP\\ODINCRASH.LOG",ms); }
                    }
                    /* Patch 388: exit code 3 (abort) without trace: scan the stack for
                     * values that point into loaded PE modules, always on. */
                    if(!strcmp(tag,"EXIT") && a==3) {
                        for(ULONG q=0; q<6; ++q) if(odin390Type[q][0]) {
                            n=0;
                            for(p="ABORT390 cxx-throw eip type msg ";*p;) buf[n++]=*p++;
                            crashHex(buf,&n,odin390Eip[q]);
                            for(const char *z=odin390Type[q]; *z && n<150;) buf[n++]=*z++;
                            buf[n++]=' ';
                            for(const char *z=odin390Msg[q]; *z && n<190;) buf[n++]=*z++;
                            buf[n++]=13; buf[n++]=10; DosWrite(hf,buf,n,&wr);
                        }
                        for(ULONG q=0; q<16; ++q) {
                            ULONG r=(odin394Idx+q)&15;
                            if(!odin394Tag[r]) continue;
                            n=0;
                            for(p="ABORT394 ";*p;) buf[n++]=*p++;
                            for(p=odin394Tag[r];*p && n<60;) buf[n++]=*p++;
                            buf[n++]=' ';
                            crashHex(buf,&n,odin394A[r]); crashHex(buf,&n,odin394B[r]); crashHex(buf,&n,odin394C[r]);
                            buf[n++]=13; buf[n++]=10; DosWrite(hf,buf,n,&wr);
                        }
                        for(ULONG q=0; q<4; ++q) if(odin389Name[q][0]) {
                            n=0;
                            for(p="ABORT389 failed-open err access ";*p;) buf[n++]=*p++;
                            crashHex(buf,&n,odin389Err[q]); crashHex(buf,&n,odin389Acc[q]);
                            for(const char *z=odin389Name[q]; *z && n<185;) buf[n++]=*z++;
                            buf[n++]=13; buf[n++]=10; DosWrite(hf,buf,n,&wr);
                        }
                        ULONG hi=(ULONG)tib->tib_pstacklimit;
                        ULONG *sp=(ULONG*)__builtin_frame_address(0);
                        int shown=0;
                        for(ULONG k=0; k<6000 && (ULONG)(sp+k+1)<hi && shown<48; ++k) {
                            char pn[40]; ULONG poff=0;
                            if(sp[k]>0x10000 && OdinPeModOfAddr(sp[k], pn, sizeof(pn), &poff)) {
                                n=0;
                                for(p="ABORT388 slot addr module off ";*p;) buf[n++]=*p++;
                                crashHex(buf,&n,k); crashHex(buf,&n,sp[k]); crashHex(buf,&n,poff);
                                for(p=pn;*p && n<185;) buf[n++]=*p++;
                                buf[n++]=13; buf[n++]=10; DosWrite(hf,buf,n,&wr);
                                shown++;
                            }
                        }
                    }
                }
                DosClose(hf);
                break;
            }
            DosSleep(1);
        }
    }
    SetFS(sel);
}

static void crashCensus(const char *fn);
static void crashWrite(const char *fn, const char *buf, ULONG n);
extern "C" void OdinMmFail341(ULONG *v);
extern "C" void OdinMmFail344(ULONG *v);
extern "C" void OdinVaFail341(ULONG *v);
extern "C" void OdinProbe526(ULONG size, ULONG *w);
extern "C" ULONG OdinVaRing526(ULONG idx, ULONG *out);
/* 527: also written for plain crashes (null pointer after a failed allocation) */
static void dump526(const char *fn)
{
    char buf[200]; ULONG n; const char *p;
    {   /* last failures without a wanted address */
        ULONG t = OdinVaRing526(0xFFFFFFFFUL, 0), q, w[16];
        n = 0; for(p = "OOM526 total "; *p; ) buf[n++] = *p++;
        crashHex(buf, &n, t);
        buf[n++] = 13; buf[n++] = 10; crashWrite(fn, buf, n);
        for(q = 0; q < 4; q++) {
            if(!OdinVaRing526(q, w)) continue;
            n = 0; for(p = "OOM526 seq size flags prot err rc tid hpriv hsh lpriv lsh prc paddr refused "; *p; ) buf[n++] = *p++;
            crashWrite(fn, buf, n);
            n = 0; for(ULONG j = 0; j < 14; j++) crashHex(buf, &n, w[j]);
            buf[n++] = 13; buf[n++] = 10; crashWrite(fn, buf, n);
        }
    }
    {   /* what is free right now, failures or not */
        ULONG w[16];
        OdinProbe526(0x100000, w);
        n = 0; for(p = "NOW527 hpriv hsh lpriv lsh prc paddr refused "; *p; ) buf[n++] = *p++;
        for(ULONG j = 0; j < 7; j++) crashHex(buf, &n, w[j]);
        buf[n++] = 13; buf[n++] = 10; crashWrite(fn, buf, n);
    }
}
static void memFail341(const char *fn, ULONG ms)
{
    char b[256]; ULONG n = 0, v[9];
    const char *p = "FAIL341 ms ";
    while(*p) b[n++] = *p++;
    crashHex(b,&n,ms);
    OdinMmFail341(v); OdinVaFail341(v+3);
    for(p = "alias count size rc "; *p;) b[n++] = *p++;
    for(int i=0;i<3;i++) crashHex(b,&n,v[i]);
    for(p = "va count size rc "; *p;) b[n++] = *p++;
    for(int i=3;i<6;i++) crashHex(b,&n,v[i]);
    OdinMmFail344(v+6);
    for(p = " map344 kind access pool "; *p;) b[n++] = *p++;
    for(int i=6;i<9;i++) crashHex(b,&n,v[i]);
    b[n++] = 13; b[n++] = 10;
    crashWrite(fn,b,n);
    dump526(fn);
}
/* 475: who asks for a big view that cannot be aliased: callers (PE module + offset) from the stack */
extern "C" void OdinAliasFail475(ULONG size, ULONG rc, ULONG kind, ULONG viewaddr)
{
    static volatile ULONG cnt = 0;
    if(size < 0x1000000 || __sync_fetch_and_add(&cnt, 1) >= 24) return;
    unsigned short sel = RestoreOS2FS();
    char b[200]; ULONG n = 0, ms = 0, ulim = 0, shown = 0;
    PTIB tib = NULL; PPIB pib = NULL;
    const char *p;
    DosGetInfoBlocks(&tib, &pib);
    DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &ms, sizeof(ms));
    for(p = "ALIAS475 ms "; *p;) b[n++] = *p++;
    crashHex(b, &n, ms);
    for(p = "tid "; *p;) b[n++] = *p++;
    crashHex(b, &n, tib ? tib->tib_ptib2->tib2_ultid : 0);
    for(p = "size rc kind viewaddr "; *p;) b[n++] = *p++;
    crashHex(b, &n, size); crashHex(b, &n, rc); crashHex(b, &n, kind); crashHex(b, &n, viewaddr);
    b[n++] = 13; b[n++] = 10;
    crashWrite(CRASH_LOG, b, n);
    if(tib) ulim = (ULONG)tib->tib_pstacklimit;
    ULONG *sp = (ULONG*)__builtin_frame_address(0);
    for(ULONG k = 0; k < 4000 && (ULONG)(sp + k + 1) < ulim && shown < 12; ++k) {
        char pn[40]; ULONG poff = 0;
        if(sp[k] > 0x10000 && OdinPeModOfAddr(sp[k], pn, sizeof(pn), &poff)) {
            n = 0;
            for(p = "ALIAS475-st slot addr off "; *p;) b[n++] = *p++;
            crashHex(b, &n, k); crashHex(b, &n, sp[k]); crashHex(b, &n, poff);
            for(p = pn; *p && n < 185;) b[n++] = *p++;
            b[n++] = 13; b[n++] = 10;
            crashWrite(CRASH_LOG, b, n);
            shown++;
        }
    }
    SetFS(sel);
}
extern "C" ULONG Odin363Freeze(void);
extern "C" ULONG Odin363Frozen(ULONG,ULONG *);
extern "C" void Odin363Header(ULONG *);
static void hs363Dump(void)
{
    char b[200]; ULONG n=0,v[10]; const char *q;
    Odin363Header(v);
    for(q="HS363 SNAP seq phase count ";*q;) b[n++]=*q++;
    for(ULONG j=0;j<3;++j) crashHex(b,&n,v[j]);
    b[n++]=13; b[n++]=10; crashWrite(CRASH_LOG,b,n);
    for(ULONG i=0;i<64 && Odin363Frozen(i,v);++i) {
        n=0; for(q="HS363 BR seq bridge stage fn tag rc fs bad native win ";*q;) b[n++]=*q++;
        for(ULONG j=0;j<10;++j) crashHex(b,&n,v[j]);
        b[n++]=13; b[n++]=10; crashWrite(CRASH_LOG,b,n);
    }
}
extern "C" ULONG OdinVaRing494(ULONG idx, ULONG *out);
extern "C" void OdinUnhNote(unsigned long code, unsigned long eip, unsigned long info0, unsigned long info1, unsigned long flt)
{
    static volatile int cnt = 0;
    char  buf[200], mn[48];
    const char *p;
    ULONG n = 0, ms = 0;
    PTIB  ptib;
    PPIB  ppib;

    if(__sync_fetch_and_add(&cnt, 1) >= 12) return;
    DosGetInfoBlocks(&ptib, &ppib);
    DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &ms, sizeof(ms));
    hangModName(eip, mn);
    for(p = "UNH493 pid "; *p; ) buf[n++] = *p++;
    crashHex(buf, &n, ppib->pib_ulpid);
    for(p = "tid "; *p; ) buf[n++] = *p++;
    crashHex(buf, &n, ptib->tib_ptib2->tib2_ultid);
    for(p = "ms "; *p; ) buf[n++] = *p++;
    crashHex(buf, &n, ms);
    for(p = "code "; *p; ) buf[n++] = *p++;
    crashHex(buf, &n, code);
    for(p = "eip "; *p; ) buf[n++] = *p++;
    crashHex(buf, &n, eip);
    for(p = mn; *p && n < 120; ) buf[n++] = *p++;
    buf[n++] = ' ';
    for(p = "info "; *p; ) buf[n++] = *p++;
    crashHex(buf, &n, info0);
    crashHex(buf, &n, info1);
    for(p = "flt "; *p; ) buf[n++] = *p++;
    crashHex(buf, &n, flt);
    buf[n++] = 13; buf[n++] = 10;
    crashWrite(CRASH_LOG, buf, n);
    {   /* 494: last failed VirtualAlloc calls */
        ULONG t = OdinVaRing494(0xFFFFFFFFUL, 0), q, w[8];
        n = 0; for(p = "VAF494 total "; *p; ) buf[n++] = *p++;
        crashHex(buf, &n, t);
        buf[n++] = 13; buf[n++] = 10; crashWrite(CRASH_LOG, buf, n);
        for(q = 0; q < 8; q++) {
            if(!OdinVaRing494(q, w)) continue;
            n = 0; for(p = "VAF494 addr size flags prot err tid caller "; *p; ) buf[n++] = *p++;
            for(ULONG j = 0; j < 7; j++) crashHex(buf, &n, w[j]);
            buf[n++] = 13; buf[n++] = 10; crashWrite(CRASH_LOG, buf, n);
        }
    }
}
extern "C" int OdinView528(ULONG addr, ULONG *w, char *name);
extern "C" ULONG OdinMapRing528(ULONG back, ULONG *w);
/* 528 (diagnostic): what is (or was) at the address an access violation hit */
static void fault528(const char *fn, ULONG addr)
{
    char buf[220], mn[48], name[32]; const char *p; ULONG n, w[9], v[6];
    ULONG size = 0x1000, fl = 0;
    APIRET rc = DosQueryMem((PVOID)(addr & ~0xFFFUL), &size, &fl);
    hangModNamePe(addr, mn);
    n = 0; for(p = "FAULT528 addr qrc size flags "; *p; ) buf[n++] = *p++;
    crashHex(buf, &n, addr); crashHex(buf, &n, rc); crashHex(buf, &n, size); crashHex(buf, &n, fl);
    for(p = mn; *p && n < 200; ) buf[n++] = *p++;
    buf[n++] = 13; buf[n++] = 10; crashWrite(fn, buf, n);
    if(OdinView528(addr, v, name)) {
        n = 0; for(p = "VIEW528 base size offset access file mapsize "; *p; ) buf[n++] = *p++;
        for(int i = 0; i < 6; i++) crashHex(buf, &n, v[i]);
        for(p = name; *p; ) buf[n++] = *p++;
        buf[n++] = 13; buf[n++] = 10; crashWrite(fn, buf, n);
    }
    ULONG total = OdinMapRing528(0, 0);
    n = 0; for(p = "MAP528 total "; *p; ) buf[n++] = *p++;
    crashHex(buf, &n, total);
    for(p = "(seq kind addr size offset access handle err caller)"; *p; ) buf[n++] = *p++;
    buf[n++] = 13; buf[n++] = 10; crashWrite(fn, buf, n);
    for(ULONG back = 0; back < 256; back++) {
        if(!OdinMapRing528(back, w)) continue;
        /* the newest 24, and every older one whose range holds the address */
        BOOL hit = w[2] && addr >= w[2] && addr - w[2] < (w[3] ? w[3] : 0x1000);
        if(back >= 24 && !hit) continue;
        n = 0; for(p = hit ? "MAP528 HIT " : "MAP528 "; *p; ) buf[n++] = *p++;
        for(int i = 0; i < 9; i++) crashHex(buf, &n, w[i]);
        buf[n++] = 13; buf[n++] = 10; crashWrite(fn, buf, n);
    }
}
extern "C" void OdinCrashNote(unsigned long code, unsigned long eip, unsigned long info0, unsigned long info1)
{
    static volatile int cnt = 0;
    char  buf[200], mn[48];
    const char *p;
    ULONG n = 0, shm = 0, ms = 0;
    PTIB  ptib;
    PPIB  ppib;

    if(__sync_fetch_and_add(&cnt, 1) >= 8) return;
    if(Odin363Freeze()) hs363Dump();
    DosGetInfoBlocks(&ptib, &ppib);
    DosQuerySysInfo(QSV_MAXSHMEM, QSV_MAXSHMEM, &shm, sizeof(shm));
    DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &ms, sizeof(ms));
    hangModNamePe(eip, mn);
    for(p = "CRASH pid "; *p; ) buf[n++] = *p++;
    crashHex(buf, &n, ppib->pib_ulpid);
    for(p = "tid "; *p; ) buf[n++] = *p++;
    crashHex(buf, &n, ptib->tib_ptib2->tib2_ultid);
    for(p = "ms "; *p; ) buf[n++] = *p++;
    crashHex(buf, &n, ms);
    for(p = "code "; *p; ) buf[n++] = *p++;
    crashHex(buf, &n, code);
    for(p = "eip "; *p; ) buf[n++] = *p++;
    crashHex(buf, &n, eip);
    for(p = mn; *p && n < 120; ) buf[n++] = *p++;
    buf[n++] = ' ';
    for(p = "info "; *p; ) buf[n++] = *p++;
    crashHex(buf, &n, info0);
    crashHex(buf, &n, info1);
    for(p = "shmfree "; *p; ) buf[n++] = *p++;
    crashHex(buf, &n, shm);
    buf[n++] = 13; buf[n++] = 10;
    crashWrite(CRASH_LOG, buf, n);
    /* 477: which process is this? program name and arguments of the OS/2 info block */
    {   char cb[232]; ULONG cn = 0; const char *cp = (const char *)ppib->pib_pchcmd; int z = 0;
        for(p = "CMD477 pid "; *p; ) cb[cn++] = *p++;
        crashHex(cb, &cn, ppib->pib_ulpid);
        if(cp) for(ULONG k = 0; k < 190 && z < 2; ++k) {
            char c = cp[k];
            if(!c) { z++; cb[cn++] = 0x20; continue; }
            z = 0; cb[cn++] = (c < 0x20) ? 0x3f : c;
        }
        cb[cn++] = 13; cb[cn++] = 10;
        crashWrite(CRASH_LOG, cb, cn);
    }
    if(code == 0xC0000005UL) fault528(CRASH_LOG, info1);
    memFail341(CRASH_LOG, ms);
    if(shm < 48 * 1024 * 1024) crashCensus(CRASH_LOG);
}

/* Crash-only native context logging. Do not dereference the faulting stack or EIP. */
extern "C" void Odin353Snapshot(ULONG *out);
extern "C" void Odin355EventSnapshot(ULONG *out);
/* HS364: bounded executable-page samples around the fault and callers.
 * Do not follow arbitrary pointers or cross a page boundary. */
static void hs364Code(ULONG address, ULONG kind)
{
    if(address<0x10000UL || address>=0xFFFFF000UL) return;
    ULONG page=address&~0xfffUL;
    ULONG start=(address&~15UL);
    if(start>=page+64) start-=64; else start=page;
    ULONG end=start+128;
    if(end>page+4096) end=page+4096;
    char b[200];
    for(ULONG a=start;a<end;a+=16) {
        ULONG cb=16,fl=0,n=0;
        if(DosQueryMem((PVOID)a,&cb,&fl) || cb<16 ||
           (fl&(PAG_READ|PAG_COMMIT))!=(PAG_READ|PAG_COMMIT) || (fl&PAG_GUARD)) break;
        const char *q="HS364 CODE kind target base words ";
        while(*q) b[n++]=*q++;
        crashHex(b,&n,kind); crashHex(b,&n,address); crashHex(b,&n,a);
        for(ULONG j=0;j<4;++j) crashHex(b,&n,((volatile ULONG *)a)[j]);
        b[n++]=13; b[n++]=10; crashWrite(CRASH_LOG,b,n);
    }
}
extern "C" void OdinCrashContext337(PCONTEXTRECORD ctx)
{
    static volatile int seen = 0;
    if(!ctx || __sync_fetch_and_add(&seen, 1) >= 4) return;
    char buf[320]; ULONG n = 0, ms = 0;
    PTIB tib; PPIB pib;
    if(DosGetInfoBlocks(&tib, &pib) != 0) return;
    DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &ms, sizeof(ms));
    const char *q = "CTX337 pid tid ms flags eip esp ebp eax ebx ecx edx esi edi eflags cs ss ds es fs gs ";
    while(*q) buf[n++] = *q++;
    ULONG v[] = {pib->pib_ulpid, tib->tib_ptib2->tib2_ultid, ms,
        ctx->ContextFlags, ctx->ctx_RegEip, ctx->ctx_RegEsp, ctx->ctx_RegEbp,
        ctx->ctx_RegEax, ctx->ctx_RegEbx, ctx->ctx_RegEcx, ctx->ctx_RegEdx,
        ctx->ctx_RegEsi, ctx->ctx_RegEdi, ctx->ctx_EFlags, ctx->ctx_SegCs,
        ctx->ctx_SegSs, ctx->ctx_SegDs, ctx->ctx_SegEs, ctx->ctx_SegFs, ctx->ctx_SegGs};
    for(ULONG i=0; i<sizeof(v)/sizeof(v[0]); ++i) crashHex(buf,&n,v[i]);
    buf[n++] = 13; buf[n++] = 10;
    crashWrite(CRASH_LOG,buf,n);
    if(ctx->ctx_SegCs==0x5b && ctx->ctx_RegEip>=0x10000UL) {
        ULONG address=ctx->ctx_RegEip&~15UL, cb=16,fl=0;
        if(!DosQueryMem((PVOID)address,&cb,&fl) && cb>=16 &&
           (fl&(PAG_READ|PAG_COMMIT))==(PAG_READ|PAG_COMMIT) && !(fl&PAG_GUARD)) {
            n=0; for(q="HS363 CODE base eip words ";*q;) buf[n++]=*q++;
            crashHex(buf,&n,address); crashHex(buf,&n,ctx->ctx_RegEip);
            for(ULONG j=0;j<4;++j) crashHex(buf,&n,((volatile ULONG *)address)[j]);
            buf[n++]=13; buf[n++]=10; crashWrite(CRASH_LOG,buf,n);
        }
    }
    /* 374: bounded diagnostics for the normal flat native stack. */
    if(ctx->ctx_SegCs==0x5b && ctx->ctx_SegSs==0x53) {
        ULONG lo=(ULONG)tib->tib_pstacklimit, hi=(ULONG)tib->tib_pstack;
        ULONG sp=ctx->ctx_RegEsp, bp=ctx->ctx_RegEbp;
        if(lo>hi) { ULONG tmp=lo; lo=hi; hi=tmp; }
        n=0; for(q="TRAP374 STACK lo hi sp bp ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,lo); crashHex(buf,&n,hi);
        crashHex(buf,&n,sp); crashHex(buf,&n,bp);
        buf[n++]=13; buf[n++]=10; crashWrite(CRASH_LOG,buf,n);
        hs364Code(ctx->ctx_RegEip,0);
        if(lo>=0x10000UL && hi>lo+8 && sp>=lo && sp<hi) {
#include "rc459.inc"

            ULONG a=sp&~3UL;
            if(a>=lo) for(ULONG i=0;i<32 && a<=hi-4;++i,a+=4) {
                ULONG cb=4,fl=0;
                if(DosQueryMem((PVOID)a,&cb,&fl) || cb<4 ||
                   (fl&(PAG_READ|PAG_COMMIT))!=(PAG_READ|PAG_COMMIT) || (fl&PAG_GUARD)) break;
                n=0; for(q="TRAP374 WORD ";*q;) buf[n++]=*q++;
                crashHex(buf,&n,a); crashHex(buf,&n,*(volatile ULONG *)a);
                buf[n++]=13; buf[n++]=10; crashWrite(CRASH_LOG,buf,n);
            }
            for(ULONG i=0;i<16 && bp>=sp && bp<=hi-8 && !(bp&3);++i) {
                ULONG cb=8,fl=0;
                if(DosQueryMem((PVOID)bp,&cb,&fl) || cb<8 ||
                   (fl&(PAG_READ|PAG_COMMIT))!=(PAG_READ|PAG_COMMIT) || (fl&PAG_GUARD)) break;
                ULONG next=((volatile ULONG *)bp)[0], ret=((volatile ULONG *)bp)[1];
                n=0; for(q="TRAP374 FRAME bp next ret ";*q;) buf[n++]=*q++;
                crashHex(buf,&n,bp); crashHex(buf,&n,next); crashHex(buf,&n,ret);
                buf[n++]=13; buf[n++]=10; crashWrite(CRASH_LOG,buf,n);
                if(i<6) hs364Code(ret,i+1);
                if(next<=bp || next>hi-8) break;
                bp=next;
            }
        }
    }
    ULONG hs[8];
    Odin353Snapshot(hs);
    n=0;
    for(q="HS353 phase addr tid base top nativeesp bridges active "; *q;) buf[n++]=*q++;
    for(ULONG j=0;j<8;++j) crashHex(buf,&n,hs[j]);
    buf[n++]=13; buf[n++]=10;
    crashWrite(CRASH_LOG,buf,n);
    ULONG ev355[6];
    Odin355EventSnapshot(ev355);
    n=0;
    for(q="HS355 EVENTS count taglo taghi a b c ";*q;) buf[n++]=*q++;
    for(ULONG j=0;j<6;++j) crashHex(buf,&n,ev355[j]);
    buf[n++]=13; buf[n++]=10; crashWrite(CRASH_LOG,buf,n);
    /* 354: only inspect our own still-active committed high-stack object,
       and only for the faulting worker. Never dereference the 16-bit SS alias.
       Raw words are candidates, not a verified call stack. */
    if(hs[7] && (hs[2]&0xffffUL)==tib->tib_ptib2->tib2_ultid &&
       (hs[2]>>16)==pib->pib_ulpid && hs[3]>=0x20000000UL &&
       hs[4]>hs[3] && hs[4]-hs[3]==0x100000UL &&
       ctx->ctx_RegEbp>=hs[3] && ctx->ctx_RegEbp<hs[4]) {
        ULONG bp=ctx->ctx_RegEbp;
        ULONG tile=bp&0xffff0000UL;
        ULONG reconstructed=tile|(ctx->ctx_RegEsp&0xffffUL);
        ULONG alias=((ctx->ctx_SegSs&0xffffUL)>>3)<<16;
        n=0;
        for(q="HS354 TILE bp reconstructed aliasbase ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,bp); crashHex(buf,&n,reconstructed); crashHex(buf,&n,alias);
        buf[n++]=13; buf[n++]=10; crashWrite(CRASH_LOG,buf,n);
        ULONG start=bp>hs[3]+1024 ? bp-1024 : hs[3];
        if(reconstructed>=hs[3] && reconstructed<start && start-reconstructed<=2048)
            start=reconstructed;
        start &= ~3UL;
        ULONG end=start+4096;
        if(end>hs[4]) end=hs[4];
        for(ULONG a=start;a<end;) {
            ULONG cb=32, fl=0;
            if(DosQueryMem((PVOID)a,&cb,&fl) ||
               (fl&(PAG_READ|PAG_COMMIT))!=(PAG_READ|PAG_COMMIT) ||
               (fl&PAG_GUARD) || cb<4) break;
            ULONG words=cb/4; if(words>8) words=8;
            if(words>(end-a)/4) words=(end-a)/4;
            if(!words) break;
            n=0; for(q="HS354 WORDS ";*q;) buf[n++]=*q++;
            crashHex(buf,&n,a);
            for(ULONG j=0;j<words;++j) crashHex(buf,&n,((volatile ULONG *)a)[j]);
            buf[n++]=13; buf[n++]=10; crashWrite(CRASH_LOG,buf,n);
            a+=words*4;
        }
        if(ctx->ctx_SegCs==0x5b) hs364Code(ctx->ctx_RegEip,0);
        /* Follow only increasing, aligned frame links within this object. */
        for(int i=0;i<24 && bp>=hs[3] && bp<=hs[4]-8 && !(bp&3);++i) {
            ULONG cb=8,fl=0;
            if(DosQueryMem((PVOID)bp,&cb,&fl) || cb<8 ||
               (fl&(PAG_READ|PAG_COMMIT))!=(PAG_READ|PAG_COMMIT) || (fl&PAG_GUARD)) break;
            ULONG next=((volatile ULONG *)bp)[0], ret=((volatile ULONG *)bp)[1];
            n=0; for(q="HS354 FRAME bp next ret ";*q;) buf[n++]=*q++;
            crashHex(buf,&n,bp); crashHex(buf,&n,next); crashHex(buf,&n,ret);
            buf[n++]=13; buf[n++]=10; crashWrite(CRASH_LOG,buf,n);
            if(ctx->ctx_SegCs==0x5b && i<6 && next>bp && next<=hs[4]-8 && !(next&3))
                hs364Code(ret,(ULONG)i+1);
            if(next<=bp || next>hs[4]-8) break;
            bp=next;
        }
    }
}

/* who fills the space below 512 MB: private objects of this process by size */
/*
 * Thread names: Chrome names its threads with SetThreadDescription (always for the calling
 * thread). The census lists the names of the living threads, trailing digits removed, with
 * their number ("THREADS ThreadPoolForegroundWorker*40 ..."), to see who makes so many threads.
 * A thread id that is reused keeps the old name until the new thread names itself.
 */

extern "C" void OdinScale573(void);             /* scale573.h (virtual.cpp) */
extern "C" void OdinAudio584(void);             /* audio584.h (virtual.cpp) */
extern "C" void OdinProf604(void);              /* prof604.h (virtual.cpp) */
extern "C" void OdinApi611(void);               /* api611.h (virtual.cpp) */
extern "C" long __stdcall SetThreadDescription(void *hThread, const unsigned short *name)
{
    ULONG tid = OdinCurrentTid();
    int i;
    if(tid >= THRN_MAX || !name) return 0;
    for(i = 0; i < THRN_LEN - 1 && name[i]; i++)
        g_thrName[tid][i] = (name[i] >= 0x20 && name[i] < 0x7f) ? (char)name[i] : '?';
    g_thrName[tid][i] = 0;
    if(!strncmp(g_thrName[tid], "VizCompositorThread", 19)) OdinScale573();     /* 573 */
    if(!strcmp(g_thrName[tid], "AudioThread")) OdinAudio584();                  /* 584 */
    if(!strncmp(g_thrName[tid], "VizCompositorThread", 19)) { OdinProf604(); OdinApi611(); }   /* 604, 611 */
    return 0;                                   /* S_OK */
}

/* name for Odin's own helper threads (plain ASCII, calling thread) */
extern "C" void OdinNameThread(const char *name)
{
    ULONG tid = OdinCurrentTid();
    int i;
    if(tid >= THRN_MAX || !name) return;
    for(i = 0; i < THRN_LEN - 1 && name[i]; i++) g_thrName[tid][i] = name[i];
    g_thrName[tid][i] = 0;
}

static void thrCensus(const char *fn)
{
    static char  grp[48][THRN_LEN];
    static ULONG cnt[48];
    int   nGrp = 0, i, k;
    PTIB  ptib;
    PPIB  ppib;
    char  buf[240];
    ULONG n = 0;
    const char *p;

    DosGetInfoBlocks(&ptib, &ppib);
    for(i = 1; i < THRN_MAX; i++) {
        char nm[THRN_LEN];
        int  l;
        if(DosVerifyPidTid(ppib->pib_ulpid, i) != 0) continue;
        for(l = 0; l < THRN_LEN - 1 && g_thrName[i][l]; l++) nm[l] = g_thrName[i][l];
        while(l > 0 && ((nm[l - 1] >= '0' && nm[l - 1] <= '9') || nm[l - 1] == ' ')) l--;
        if(!l) { strcpy(nm, "-"); l = 1; }
        nm[l] = 0;
        for(k = 0; k < nGrp && strcmp(grp[k], nm); k++) ;
        if(k == nGrp) { if(nGrp == 48) continue; strcpy(grp[nGrp], nm); cnt[nGrp++] = 0; }
        cnt[k]++;
    }
    for(p = "THREADS "; *p; ) buf[n++] = *p++;
    for(i = 0; i < nGrp; i++) {
        int best = -1;
        for(k = 0; k < nGrp; k++) if(cnt[k] && (best < 0 || cnt[k] > cnt[best])) best = k;
        if(best < 0) break;
        if(n > 190) {
            buf[n++] = 13; buf[n++] = 10; crashWrite(fn, buf, n);
            n = 0;
            for(p = "THREADS "; *p; ) buf[n++] = *p++;
        }
        for(p = grp[best]; *p; ) buf[n++] = *p++;
        buf[n++] = '*';
        {   ULONG v = cnt[best]; char d[8]; int m = 0;
            do { d[m++] = (char)('0' + v % 10); v /= 10; } while(v);
            while(m) buf[n++] = d[--m];
        }
        buf[n++] = ' ';
        cnt[best] = 0;
    }
    buf[n++] = 13; buf[n++] = 10;
    crashWrite(fn, buf, n);
}

static void crashCensus(const char *fn)
{
    static ULONG szTab[48], cntTab[48];
    int   nTab = 0, i, k;
    ULONG addr = 0x10000, priv = 0, shr = 0, freeb = 0, top = 0;
    ULONG objStart = 0, objSize = 0, objShared = 0;
    /* 386: what the many 64 KB private objects are: key = committed 4K pages <<16 | first page flags */
    static ULONG k64[16], c64[16], s64[16];
    int   n64 = 0;
    ULONG objCommit = 0, objFl = 0;
    static ULONG big481[24][8]; int nBig481 = 0;
    ULONG dump486[2][2] = {{0,0},{0,0}}; int nDump486 = 0;   /* 486: contents of private objects >= 32 MB */   /* 481: private objects >= 4 MB below 512 MB */
    char  buf[400];
    ULONG n = 0;
    const char *p;

    for(;;) {
        ULONG cb = 0x20000000 - addr, fl = 0;
        BOOL  fEnd = (addr >= 0x20000000);
        if(!fEnd && DosQueryMem((PVOID)addr, &cb, &fl) != 0) { cb = 0x1000; fl = PAG_FREE; }
        if(fEnd || (fl & PAG_FREE) || (fl & PAG_BASE)) {
            if(objSize) {                       /* finish the previous object */
                if(objShared) shr += objSize;
                else {
                    priv += objSize;
                    if(objSize >= 0x400000 && nBig481 < 24) {
                        big481[nBig481][0] = objStart; big481[nBig481][1] = objSize;
                        big481[nBig481][2] = objCommit << 12; big481[nBig481][3] = objFl;
                        /* 483: what is inside? first dwords and how many of up to 256 sampled pages are non-zero */
                        big481[nBig481][4] = big481[nBig481][5] = big481[nBig481][6] = big481[nBig481][7] = 0;
                        if(objCommit && (objCommit << 12) == objSize && (objFl & PAG_COMMIT) && (objFl & PAG_READ) && !(objFl & PAG_GUARD)) {
                            ULONG *w = (ULONG *)objStart, nz = 0, ns = 0, step = (objSize >> 12) / 256;
                            if(!step) step = 1;
                            big481[nBig481][4] = w[0]; big481[nBig481][5] = w[1];
                            for(ULONG pg = 0; pg < (objSize >> 12) && ns < 256; pg += step, ns++)
                                if(*(ULONG *)(objStart + (pg << 12))) nz++;
                            big481[nBig481][6] = nz; big481[nBig481][7] = ns;
                        }
                        nBig481++;
                        if(objSize >= 0x2000000 && (objCommit << 12) == objSize && nDump486 < 2) {
                            dump486[nDump486][0] = objStart; dump486[nDump486][1] = objSize; nDump486++;
                        }
                    }
                    if(objStart + objSize > top) top = objStart + objSize;
                    for(k = 0; k < nTab && szTab[k] != objSize; k++) ;
                    if(k == nTab && nTab < 48) { szTab[nTab] = objSize; cntTab[nTab++] = 0; }
                    if(k < nTab) cntTab[k]++;
                    if(objSize == 0x10000) {
                        ULONG key = (objCommit << 16) | (objFl & 0xFFFF), sig = 0;
                        if(objCommit && (objFl & PAG_COMMIT) && (objFl & PAG_READ) && !(objFl & PAG_GUARD))
                            sig = *(ULONG *)objStart;
                        for(k = 0; k < n64 && k64[k] != key; k++) ;
                        if(k == n64 && n64 < 16) { k64[n64] = key; c64[n64] = 0; s64[n64++] = sig; }
                        if(k < n64) c64[k]++;
                    }
                }
                objSize = 0;
            }
            if(fEnd) break;
            if(fl & PAG_FREE) { freeb += cb; addr += (cb + 0xFFF) & ~0xFFF; continue; }
            objStart = addr; objShared = fl & PAG_SHARED;
            objCommit = 0; objFl = fl;
        }
        if(fl & PAG_COMMIT) objCommit += ((cb + 0xFFF) & ~0xFFF) >> 12;
        objSize += (cb + 0xFFF) & ~0xFFF;
        addr    += (cb + 0xFFF) & ~0xFFF;
    }
    for(p = "LOW priv "; *p; ) buf[n++] = *p++;
    crashHex(buf, &n, priv);
    for(p = "shared "; *p; ) buf[n++] = *p++;
    crashHex(buf, &n, shr);
    for(p = "free "; *p; ) buf[n++] = *p++;
    crashHex(buf, &n, freeb);
    for(p = "privtop "; *p; ) buf[n++] = *p++;
    crashHex(buf, &n, top);
    buf[n++] = 13; buf[n++] = 10;
    crashWrite(fn, buf, n);
    /* the 12 sizes that take the most space: size count */
    n = 0;
    for(p = "SIZES "; *p; ) buf[n++] = *p++;
    for(i = 0; i < 12; i++) {
        int best = -1;
        for(k = 0; k < nTab; k++)
            if(cntTab[k] && (best < 0 || szTab[k] * cntTab[k] > szTab[best] * cntTab[best])) best = k;
        if(best < 0) break;
        crashHex(buf, &n, szTab[best]);
        buf[n - 1] = '*';
        crashHex(buf, &n, cntTab[best]);
        cntTab[best] = 0;
    }
    buf[n++] = 13; buf[n++] = 10;
    crashWrite(fn, buf, n);
    for(k = 0; k < nDump486; k++) {
        static const ULONG offs[4] = {0, 0x1000, 0x10000, 0x100000};
        for(i = 0; i < 4; i++) {
            ULONG *w = (ULONG *)(dump486[k][0] + offs[i]);
            n = 0;
            for(p = "BIGDUMP486 addr "; *p; ) buf[n++] = *p++;
            crashHex(buf, &n, dump486[k][0] + offs[i]);
            for(int j = 0; j < 24; j++) crashHex(buf, &n, w[j]);
            buf[n++] = 13; buf[n++] = 10;
            crashWrite(fn, buf, n);
        }
    }
    for(k = 0; k < nBig481; k++) {
        n = 0;
        for(p = "BIG481 addr size committed flags dw0 dw1 nonzero sampled "; *p; ) buf[n++] = *p++;
        for(i = 0; i < 8; i++) crashHex(buf, &n, big481[k][i]);
        buf[n++] = 13; buf[n++] = 10;
        crashWrite(fn, buf, n);
    }
    n = 0;
    for(p = "LOW64-386 pages<<16|flags*count:firstdword "; *p; ) buf[n++] = *p++;
    for(k = 0; k < n64 && n < sizeof(buf) - 40; k++) {
        crashHex(buf, &n, k64[k]); buf[n - 1] = '*';
        crashHex(buf, &n, c64[k]); buf[n - 1] = ':';
        crashHex(buf, &n, s64[k]);
    }
    buf[n++] = 13; buf[n++] = 10;
    crashWrite(fn, buf, n);
    thrCensus(fn);
}

/* HS360: do not let crash reporting itself enter a tiled file API
 * on the experimental high stack. Keep the low-stack path unchanged. */
extern "C" int Odin356TryLow(ULONG (*fn)(void *),void *arg,ULONG *result);
struct HS360WriteArgs { const char *fn; const char *buf; ULONG n; };
static void crashWriteNative(const char *fn, const char *buf, ULONG n);
static ULONG hs360WriteLow(void *arg)
{
    HS360WriteArgs *a=(HS360WriteArgs *)arg;
    char path[260], data[1024];
    ULONG i=0;
    while(i<sizeof(path)-1 && a->fn[i]) { path[i]=a->fn[i]; ++i; }
    if(a->fn[i] || a->n>sizeof(data)) return 87;
    path[i]=0;
    memcpy(data,a->buf,a->n);
    USHORT sel=RestoreOS2FS();
    crashWriteNative(path,data,a->n);
    SetFS(sel);
    return 0;
}
static void crashWrite(const char *fn, const char *buf, ULONG n)
{
    volatile ULONG marker=0;
    ULONG hs[8];
    Odin353Snapshot(hs);
    if(hs[7] && (ULONG)&marker>=hs[3] && (ULONG)&marker<hs[4]) {
        HS360WriteArgs a;
        ULONG result=0;
        a.fn=fn; a.buf=buf; a.n=n;
        /* Never fall back to unsafe native I/O on the high stack. */
        Odin356TryLow(hs360WriteLow,&a,&result);
        return;
    }
    crashWriteNative(fn,buf,n);
}
static void crashWriteNative(const char *fn, const char *buf, ULONG n)
{
    HFILE hf;
    ULONG act, wr;
    if(DosOpen((PSZ)fn, &hf, &act, 0, 0,
               OPEN_ACTION_OPEN_IF_EXISTS | OPEN_ACTION_CREATE_IF_NEW,
               OPEN_ACCESS_WRITEONLY | OPEN_SHARE_DENYNONE, NULL) == 0) {
        DosSetFilePtr(hf, 0, FILE_END, &wr);
        DosWrite(hf, buf, n, &wr);
        DosClose(hf);
    }
}

/*
 * Memory below 512 MB (always on, ODIN_NOWATCH=1 turns it off).
 *
 * OdinLowMemAdjust (from GlobalMemoryStatus): when the free space below 512 MB gets short, the free
 * RAM is reported as low, so a program with a memory pressure monitor (Chrome) frees what it can.
 *   level 1 (moderate): less than LOWMEM_MOD free -> 700 MB free RAM reported, load 90 %
 *   level 2 (critical): less than LOWMEM_CRIT free -> 100 MB free RAM reported, load 97 %
 *
 * Watch thread: every 5 s one MEM line in Z:\ODINMEM.LOG when something changed (free space
 * by 4 MB or more, the level, or every 5 minutes):
 *   MEM ms <ms> free <maxprmem> shfree <maxshmem> thr <threads> lvl <level> gms <GlobalMemoryStatus calls>
 * On entering level 2: two beeps and a LOW/SIZES census in ODINMEM.LOG (at most 3 times per run).
 * Every second it also looks for C:\VAR\TEMP\HANGDUMP: if it appears, a hang dump is written to
 * Z:\ODINHANG.LOG and the process ends (as with ODIN_HANGDUMP, which is no longer needed).
 */
#define LOWMEM_MOD   (96 * 1024 * 1024)
#define LOWMEM_CRIT  (56 * 1024 * 1024)
static volatile ULONG g_gmsCalls = 0;

static volatile LONG pressure415=0;
static int lowMemLevel(ULONG pr, ULONG sh)
{
    ULONG low = pr < sh ? pr : sh;
    // Earlier advisory pressure for shared memory only. Keep the low
    // private thresholds and actual alias floor unchanged.
    if(pressure415 && sh) {
        if(sh < 80UL*1024*1024) return 2;
        if(sh < 128UL*1024*1024 && low >= LOWMEM_CRIT) return 1;
    }
    return low < LOWMEM_CRIT ? 2 : low < LOWMEM_MOD ? 1 : 0;
}

extern "C" void OdinPool365Stats(ULONG *v);
extern "C" void OdinPool376Stats(ULONG *v);
extern "C" ULONG OdinPool377Snapshot(ULONG *summary, ULONG *rows);
/* Watchdog-only buffers: no allocation or file I/O under poolLock. */
static ULONG pool377Rows[1536 * 7];
static char pool377Text[8192];
static void pool377Dump(ULONG ms, ULONG pid)
{
    ULONG summary[44], n = 0;
    ULONG count = OdinPool377Snapshot(summary, log378Level == 2 && !focus413 ? pool377Rows : NULL);
    const char *q;
    if(count == (ULONG)-1) {
        for(q="POOL377 BUSY pid ms "; *q;) pool377Text[n++]=*q++;
        crashHex(pool377Text,&n,pid); crashHex(pool377Text,&n,ms);
        pool377Text[n++]=13; pool377Text[n++]=10;
        crashWrite(MEM_LOG,pool377Text,n); return;
    }
    for(ULONG seg=0; seg<6; ++seg) {
        for(q="POOL377 pid ms seg base refs tracked bytes backing legacySmallOnly legacySmallBytes "; *q;)
            pool377Text[n++]=*q++;
        crashHex(pool377Text,&n,pid); crashHex(pool377Text,&n,ms);
        crashHex(pool377Text,&n,seg);
        for(ULONG j=0;j<7;++j) crashHex(pool377Text,&n,summary[seg*7+j]);
        pool377Text[n++]=13; pool377Text[n++]=10;
    }
    for(q="POOL377TOTAL pid ms rows miss releaseMiss "; *q;) pool377Text[n++]=*q++;
    crashHex(pool377Text,&n,pid); crashHex(pool377Text,&n,ms);
    crashHex(pool377Text,&n,count); crashHex(pool377Text,&n,summary[42]);
    crashHex(pool377Text,&n,summary[43]);
    pool377Text[n++]=13; pool377Text[n++]=10;
    for(ULONG i=0;log378Level == 2 && !focus413 && i<count;++i) {
        if(n > sizeof(pool377Text)-256) { crashWrite(MEM_LOG,pool377Text,n); n=0; }
        for(q="LOWVIEW377 pid ms addr bytes map offset access reject born "; *q;)
            pool377Text[n++]=*q++;
        crashHex(pool377Text,&n,pid); crashHex(pool377Text,&n,ms);
        for(ULONG j=0;j<7;++j) crashHex(pool377Text,&n,pool377Rows[i*7+j]);
        pool377Text[n++]=13; pool377Text[n++]=10;
    }
    for(q="POOL377END pid ms rows "; *q;) pool377Text[n++]=*q++;
    crashHex(pool377Text,&n,pid); crashHex(pool377Text,&n,ms);
    crashHex(pool377Text,&n,count);
    pool377Text[n++]=13; pool377Text[n++]=10;
    crashWrite(MEM_LOG,pool377Text,n);
}
extern "C" void OdinShare378Stats(ULONG *out);
extern "C" void OdinMmStats(ULONG *v);     /* mmapview.cpp */

/* Patch 314: call statistics, written as a STAT line to ODINMEM.LOG every 10 s
 * (counts of the last 10 s):
 *   STAT ms <ms> wt <timed waits 1..50 ms> wto <of them timed out> wov <overshoot ms of those>
 *        sl <Sleep 1..50 ms> slov <overshoot ms> va <VirtualAlloc> vf <VirtualFree>
 *        vq <VirtualQuery> exc <exceptions seen by the handler>
 * Overshoot: how much longer than asked a timed out wait or a Sleep lasted (OS/2 rounds
 * up to its clock tick). */
extern "C" {
volatile ULONG g_stWait = 0, g_stWaitTo = 0, g_stWaitOvUs = 0;
volatile ULONG g_stSleep = 0, g_stSleepOvUs = 0;
volatile ULONG g_stVa = 0, g_stVf = 0, g_stVq = 0, g_stExc = 0;
volatile ULONG g_stDccHit = 0, g_stDccPut = 0;      /* decommit cache (virtual.cpp) */
}
/* 379: bounded, sampled allocation audit. Process-local table; a contended
 * sample is discarded, never waited for. Watchdog copies and clears it under
 * the same try-lock, then formats outside the lock. Addresses are examples,
 * not keys: retries may use a different address every time. */
extern "C" {
volatile ULONG g_va379Probe = 0, g_va379Deny = 0;
}
struct VA379Row {
    ULONG count, op, tid, caller, size, flags, protect, err, ok, addr, result;
};
#define VA379_SLOTS 128
static VA379Row va379Rows[VA379_SLOTS], va379Copy[VA379_SLOTS];
static volatile LONG va379Lock = 0;
static volatile ULONG va379Dropped = 0;
extern "C" int Odin379SampleEnabled(void) { return log378Level != 0; }
extern "C" void Odin379Record(ULONG op, ULONG caller, ULONG addr, ULONG size,
                               ULONG flags, ULONG protect, ULONG result, ULONG err)
{
    ULONG tid = OdinCurrentTid(), ok = result != 0;
    if(!tid) return;
    if(__sync_lock_test_and_set(&va379Lock, 1)) {
        __sync_fetch_and_add(&va379Dropped, 1); return;
    }
    ULONG h = ((caller >> 4) ^ (size >> 12) ^ size ^ flags ^ (tid * 31) ^
               (op * 17) ^ protect ^ err ^ ok) & (VA379_SLOTS - 1);
    for(ULONG i = 0; i < VA379_SLOTS; ++i) {
        VA379Row *r = &va379Rows[(h+i) & (VA379_SLOTS-1)];
        if(!r->count || (r->op == op && r->tid == tid && r->caller == caller &&
           r->size == size && r->flags == flags && r->protect == protect &&
           r->err == err && r->ok == ok)) {
            r->op=op; r->tid=tid; r->caller=caller; r->size=size;
            r->flags=flags; r->protect=protect; r->err=err; r->ok=ok;
            r->addr=addr; r->result=result; ++r->count;
            __sync_lock_release(&va379Lock); return;
        }
    }
    __sync_lock_release(&va379Lock);
    __sync_fetch_and_add(&va379Dropped, 1);
}
extern "C" void OdinAlign380Stats(ULONG *out);
extern "C" void OdinFixed381Stats(ULONG *out);
extern "C" void OdinFixed402Stats(ULONG *out);
extern "C" void OdinFixed403Stats(ULONG *out);
extern "C" void OdinFixed404Stats(ULONG *out);
extern "C" void OdinAlign405Stats(ULONG *out);
extern "C" void OdinStats412(ULONG *out);
extern "C" void OdinSuper416Stats(ULONG *out);
extern "C" void OdinLow417Init(void);
extern "C" void OdinLow417Stats(ULONG *out);
extern "C" void OdinTight418Stats(ULONG *out);
extern "C" ULONG OdinLowStop417(void);
extern "C" BOOL OdinLow417Enabled(void);
extern "C" void OdinNative416Stats(ULONG *out);
extern "C" void OdinRotate426Stats(ULONG *out);
extern "C" ULONG OdinTrim414Stats(ULONG *out);
extern "C" void OdinTrim414Init(void);
static void va379Dump(ULONG ms, ULONG pid, ULONG va, ULONG vf, ULONG wt)
{
    static ULONG lastProbe = 0, lastDeny = 0, lastDrop = 0;
    if(__sync_lock_test_and_set(&va379Lock, 1)) return;
    memcpy(va379Copy, va379Rows, sizeof(va379Rows));
    memset(va379Rows, 0, sizeof(va379Rows));
    __sync_lock_release(&va379Lock);
    ULONG probe=g_va379Probe, deny=g_va379Deny, drop=va379Dropped;
    ULONG dp=probe-lastProbe, dd=deny-lastDeny, dl=drop-lastDrop;
    lastProbe=probe; lastDeny=deny; lastDrop=drop;
    {   // one line only when alignment counters change
        static ULONG prev[4]; ULONG now[4];
        OdinAlign380Stats(now);
        if(memcmp(prev,now,sizeof(now))) {
            char b[180]; ULONG n=0; const char *q;
            for(q="ALIGN380 ms pid try exact padded fallback ";*q;) b[n++]=*q++;
            crashHex(b,&n,ms); crashHex(b,&n,pid);
            for(ULONG i=0;i<4;i++) crashHex(b,&n,now[i]-prev[i]);
            memcpy(prev,now,sizeof(now));
            b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
        }
    }
    {   /* Fixed reservation cost, cumulative deltas, no per-call I/O. */
        static ULONG prev[5]; ULONG now[5];
        OdinFixed381Stats(now);
        if(memcmp(prev,now,sizeof(now))) {
            char b[200]; ULONG n=0; const char *q;
            for(q="FIXED381 ms pid try occupied native success fail ";*q;) b[n++]=*q++;
            crashHex(b,&n,ms); crashHex(b,&n,pid);
            for(ULONG i=0;i<5;i++) crashHex(b,&n,now[i]-prev[i]);
            memcpy(prev,now,sizeof(now));
            b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
        }
    }
    {
        static ULONG prev[9]; ULONG now[9];
        OdinFixed402Stats(now);
        if(memcmp(prev,now,sizeof(now))) {
            char b[256]; ULONG n=0; const char *q;
            for(q="FIXED402 ms pid requests occupied unknown free native success failure recheck budget ";*q;) b[n++]=*q++;
            crashHex(b,&n,ms); crashHex(b,&n,pid);
            for(ULONG i=0;i<9;i++) crashHex(b,&n,now[i]-prev[i]);
            memcpy(prev,now,sizeof(now));
            b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
        }
    }
    {
        static ULONG prev[9]; ULONG now[9];
        OdinFixed403Stats(now);
        if(memcmp(prev,now,sizeof(now))) {
            char b[256]; ULONG n=0; const char *q;
            for(q="FIXED403 ms pid limit reserve commit low high small64K large2M shortLimit success ";*q;) b[n++]=*q++;
            crashHex(b,&n,ms); crashHex(b,&n,pid);
            crashHex(b,&n,now[0]);
            for(ULONG i=1;i<9;i++) crashHex(b,&n,now[i]-prev[i]);
            memcpy(prev,now,sizeof(now));
            b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
        }
    }
    {
        static ULONG prev[10]; ULONG now[10];
        OdinFixed404Stats(now);
        if(memcmp(prev,now,sizeof(now))) {
            char b[384]; ULONG n=0; const char *q;
            for(q="FIXED404 ms pid staged attempts exact commitOk commitFail exTried exUnavailable exUnsupported exOk exFail ";*q;) b[n++]=*q++;
            crashHex(b,&n,ms); crashHex(b,&n,pid);
            for(ULONG i=0;i<10;i++) crashHex(b,&n,now[i]-prev[i]);
            memcpy(prev,now,sizeof(now));
            b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
        }
    }
    {
        static ULONG prev[10]; ULONG now[10];
        OdinAlign405Stats(now);
        if(memcmp(prev,now,sizeof(now))) {
            char b[384]; ULONG n=0; const char *q;
            for(q="ALIGN405 ms pid size256K size1M eligible natural padded success reserveFail commitFail recordFail cleanupFail ";*q;) b[n++]=*q++;
            crashHex(b,&n,ms); crashHex(b,&n,pid);
            for(ULONG i=0;i<10;i++) crashHex(b,&n,now[i]-prev[i]);
            memcpy(prev,now,sizeof(now));
            b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
        }
    }
    {
        static ULONG prev[13]; ULONG now[13];
        ULONG enabled=OdinTrim414Stats(now);
        if(memcmp(prev,now,sizeof(now))) {
            char b[384]; ULONG n=0; const char *q;
            for(q="TRIM414 ms pid enabled a2M_try fit fallback cleanup aRW_try fit fallback cleanup fixed_try fit fallback cleanup avoided4k ";*q;) b[n++]=*q++;
            crashHex(b,&n,ms); crashHex(b,&n,pid); crashHex(b,&n,enabled);
            for(ULONG i=0;i<13;i++) crashHex(b,&n,now[i]-prev[i]);
            memcpy(prev,now,sizeof(now));
            b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
        }
    }
    {
        static ULONG prev[5]; ULONG now[5];
        OdinTight418Stats(now);
        if(memcmp(prev,now,sizeof(now))) {
            char b[256]; ULONG n=0; const char *q;
            for(q="TIGHT418 ms pid try fit miss avoided4k floor ";*q;) b[n++]=*q++;
            crashHex(b,&n,ms); crashHex(b,&n,pid);
            for(ULONG i=0;i<5;i++) crashHex(b,&n,now[i]-prev[i]);
            memcpy(prev,now,sizeof(now));
            b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
        }
    }
    {
        static ULONG prev[8]; ULONG now[8];
        OdinLow417Stats(now); now[7]=OdinLowStop417();
        if(memcmp(prev,now,sizeof(now))) {
            char b[256]; ULONG n=0; const char *q;
            for(q="LOWRETRY417 ms pid try ok floor nativeFail miss recordFail cleanupFail stop ";*q;) b[n++]=*q++;
            crashHex(b,&n,ms); crashHex(b,&n,pid);
            for(ULONG i=0;i<8;i++) crashHex(b,&n,now[i]-prev[i]);
            memcpy(prev,now,sizeof(now));
            b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
        }
    }
    {
        static ULONG prev[20]; ULONG now[20];
        OdinSuper416Stats(now);
        OdinNative416Stats(now+12);
        if(memcmp(prev,now,sizeof(now))) {
            char b[512]; ULONG n=0; const char *q;
            for(q="RES416 ms pid anon_try fail highAligned other low_try fail exact other high_try fail exact other native_firstFail low misaligned exact wideFail wideOK reject published ";*q;) b[n++]=*q++;
            crashHex(b,&n,ms); crashHex(b,&n,pid);
            for(ULONG i=0;i<20;i++) crashHex(b,&n,now[i]-prev[i]);
            memcpy(prev,now,sizeof(now));
            b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
        }
    }
    {
        static ULONG prev[6]; ULONG now[6];
        OdinRotate426Stats(now);
        if(memcmp(prev,now,sizeof(now))) {
            char b[256]; ULONG n=0; const char *q;
            for(q="ROT426 ms pid series held alternate fallback nativeFail cleanupFail ";*q;) b[n++]=*q++;
            crashHex(b,&n,ms); crashHex(b,&n,pid);
            for(ULONG i=0;i<6;i++) crashHex(b,&n,now[i]-prev[i]);
            memcpy(prev,now,sizeof(now));
            b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
        }
    }
    {
        static ULONG prev[15]; ULONG now[15];
        OdinStats412(now);
        if(memcmp(prev,now,sizeof(now))) {
            char b[384]; ULONG n=0; const char *q;
            for(q="RETRY412 ms pid success invalid reserveFail miss commitFail recordFail cleanupFail anon released resOK resFail a128OK a128Fail execOK execFail ";*q;) b[n++]=*q++;
            crashHex(b,&n,ms); crashHex(b,&n,pid);
            for(ULONG i=0;i<15;i++) crashHex(b,&n,now[i]-prev[i]);
            memcpy(prev,now,sizeof(now));
            b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
        }
    }
    /* The observed renderer loop is already visible at ~1000 calls/10s. */
    if(log378Level != 2 && va < 1000 && dd < 100) return;
    char buf[300]; ULONG n=0; const char *q;
    for(q="LOOP379 ms pid va vf wt probe deny dropped stride "; *q;) buf[n++]=*q++;
    ULONG head[]={ms,pid,va,vf,wt,dp,dd,dl,31};
    for(ULONG i=0;i<sizeof(head)/sizeof(head[0]);++i) crashHex(buf,&n,head[i]);
    buf[n++]=13; buf[n++]=10; crashWrite(MEM_LOG,buf,n);
    for(ULONG op=0; op<2; ++op) for(ULONG rank=0; rank<6; ++rank) {
        ULONG best=VA379_SLOTS;
        for(ULONG i=0;i<VA379_SLOTS;++i)
            if(va379Copy[i].op==op && va379Copy[i].count &&
               (best==VA379_SLOTS || va379Copy[i].count>va379Copy[best].count)) best=i;
        if(best==VA379_SLOTS) break;
        VA379Row *r=&va379Copy[best]; n=0;
        for(q="VA379 ms pid op tid samples caller size flags prot ok err addr result "; *q;) buf[n++]=*q++;
        ULONG v[]={ms,pid,op,r->tid,r->count,r->caller,r->size,r->flags,r->protect,
                   r->ok,r->err,r->addr,r->result};
        for(ULONG i=0;i<sizeof(v)/sizeof(v[0]);++i) crashHex(buf,&n,v[i]);
        if(r->tid<THRN_MAX) for(q=g_thrName[r->tid]; *q && n<260;) { char c=*q++; buf[n++]=c==' '?'_':c; }
        buf[n++]=13; buf[n++]=10; crashWrite(MEM_LOG,buf,n);
        r->count=0;
    }
}
// Patch 328: per-thread, per-kind interval statistics; no locks or I/O on UI path.
// kinds: 0 timeout, 1 message, 2 object, 3 other return, 4 poll slice,
//        5 keyboard dispatch, 6 other dispatch. Durations in milliseconds.
struct UI328Stat {
    volatile ULONG count, total, maximum, requested, finite, over, bins[5];
};
static UI328Stat ui328Stats[THRN_MAX][59];
/* Queried only by the diagnostic watchdog after each statistics interval. */
static ULONG ui395Completed[THRN_MAX];
/* 394: compact mode must retain fast completions on the browser/renderer
 * path. A long idle wait is not the same thing as a hung message pump.
 * Keep using the existing counters; do not change synchronization. */
/* 441: exact named compositor roles, not generic worker threads. */
static int comp441Target(ULONG tid)
{
    if(!tid || tid>=THRN_MAX) return 0;
    const char *nm=g_thrName[tid];
    return !strcmp(nm,"VideoFrameCompositor") ||
           !strcmp(nm,"Compositor") || !strcmp(nm,"VizCompositorThread");
}
static int ui394Target(ULONG tid)
{
    if(tid == 1) return 1;
    const char *nm = g_thrName[tid];
    return !strcmp(nm, "Chrome_InProcRendererThread") ||
           !strcmp(nm, "CrRendererMain") ||
           !strcmp(nm, "Chrome_IOThread") ||
           !strcmp(nm, "Chrome_ChildIOThread") ||
           !strcmp(nm, "Chrome_InProcGpuThread") ||
           !strcmp(nm, "VizCompositorThread") ||
           !strcmp(nm, "Compositor") ||
           !strcmp(nm, "VideoFrameCompositor");
}
extern "C" void OdinUI328Record(unsigned long tid, unsigned long kind,
                                unsigned long ms, unsigned long requested)
{
    if(task453 && tid==1 && key334Depth && key454.start && kind<59) {
        key454.stage[kind]+=ms;
        ++key454.calls[kind];
    }
    if(task453 && tid==1 && (kind==5 || kind==6)) {
        ULONG i=kind==5?0:3;
        ++dispatch453[i]; dispatch453[i+1]+=ms;
        if(ms>=50) ++dispatch453[i+2];
    }
    if(!tid || tid >= THRN_MAX || kind >= 59 || !log378Level) return;
    /* The stall detector only needs target completion counts. Avoid the
     * timing histogram and non-target statistics in focus mode. */
    if(focus413 && !perf423) {
        if(ui394Target(tid))
            __sync_fetch_and_add(&ui328Stats[tid][kind].count, 1);
        return;
    }
    if(focus413 && !ui394Target(tid)) return;
    /* Compact: keep main-thread activity and slow calls elsewhere. */
    if(log378Level == 1 && ms < 100 && !ui394Target(tid)) return;
    UI328Stat *p = &ui328Stats[tid][kind];
    __sync_fetch_and_add(&p->total, ms);
    ULONG old = p->maximum;
    while(ms > old) {
        ULONG seen = __sync_val_compare_and_swap(&p->maximum, old, ms);
        if(seen == old) break;
        old = seen;
    }
    if((kind <= 4 || (kind >= 16 && kind <= 19) || kind == 24 || kind == 25 || kind == 26 || (kind >= 30 && kind <= 32)) && requested != 0xffffffffUL) {
        __sync_fetch_and_add(&p->finite, 1);
        __sync_fetch_and_add(&p->requested, requested);
        if((kind == 0 || kind == 4 || kind == 16 || kind == 18 || kind == 25 || kind == 31) && ms > requested)
            __sync_fetch_and_add(&p->over, ms - requested);
    }
    if(kind >= 37) __sync_fetch_and_add(&p->requested, requested);
    unsigned int bin = ms < 2 ? 0 : ms < 10 ? 1 : ms < 32 ? 2 : ms < 100 ? 3 : 4;
    __sync_fetch_and_add(&p->bins[bin], 1);
    __sync_fetch_and_add(&p->count, 1);
}
static ULONG ui328Take(volatile ULONG *p)
{
    return __sync_lock_test_and_set(p, 0);
}
static void ui328Dump(ULONG stamp, ULONG pid)
{
    static char batch[8192];
    ULONG used = 0;
    static const char *names[59] = {"timeout", "message", "object", "other", "poll", "key", "dispatch", "peekhit", "peekempty",
        "pmpeek", "timerpeek", "gethook", "throttle", "keypm", "otherpm", "timercallback",
        "singleto", "singlewake", "multito", "multiwake", "pmsent", "pmnosent", "queuecheck", "eventwake", "iocpget", "iocptimeout", "iocperror", "iocppost", "iocplock", "keywait", "netready", "nettimeout", "neterror", "netsend", "netrecv", "iocpsignal", "iocpsigfail", "bitblt", "stretchblt", "setdib", "stretchdib", "beginpaint", "endpaint", "invalidate", "updatewindow", "textout", "textextent", "sendmessage", "key_bitblt", "key_stretchblt", "key_setdib", "key_stretchdib", "key_beginpaint", "key_endpaint", "key_invalidate", "key_updatewindow", "key_textout", "key_textextent", "key_sendmessage"};
    for(ULONG tid = 1; tid < THRN_MAX; tid++) {
        ULONG completed = 0;
        for(ULONG k = 0; k < 59; k++) {
        UI328Stat *p = &ui328Stats[tid][k];
        if(!p->count) continue;
        ULONG v[11], n = 0;
        char buf[300];
        const char *q;
        v[0] = ui328Take(&p->count); v[1] = ui328Take(&p->total);
        completed += v[0];
        v[2] = ui328Take(&p->maximum); v[3] = ui328Take(&p->finite);
        v[4] = ui328Take(&p->requested); v[5] = ui328Take(&p->over);
        for(ULONG j = 0; j < 5; j++) v[6+j] = ui328Take(&p->bins[j]);
        if(focus413 && !perf423) continue;
        if(log378Level == 1 && !ui394Target(tid) &&
           (v[2] < 100 || (tid != 1 && v[2] < 500))) continue;
        for(q = (perf423 ? "UI423 ms pid tid " : (k < 9 ? "UI328 ms " : (k < 23 ? "UI331 ms " : (k < 24 ? "UI332 ms " : (k < 35 ? "UI334 ms " : (k < 37 ? "UI336 ms " : "UI338 ms ")))))); *q;) buf[n++] = *q++;
        crashHex(buf, &n, stamp);
        if(perf423) crashHex(buf, &n, pid);
        crashHex(buf, &n, tid);
        for(q = g_thrName[tid]; *q && n < 100;) { char c = *q++; buf[n++] = c == ' ' ? '_' : c; }
        buf[n++] = ' ';
        for(q = names[k]; *q;) buf[n++] = *q++;
        buf[n++] = ' ';
        for(ULONG j = 0; j < 11; j++) crashHex(buf, &n, v[j]);
        buf[n++] = 13; buf[n++] = 10;
        if(used + n > sizeof(batch)) { crashWrite(MEM_LOG, batch, used); used = 0; }
        memcpy(batch + used, buf, n); used += n;
        }
        /* Always report named target rows, even with no completed calls.
         * Counts are instrumentation completions, not CPU utilization. */
        ui395Completed[tid] = completed;
        if(ui394Target(tid)) {
            char b[180]; ULONG n = 0; const char *q;
            for(q = "UI394-ACTIVITY ms tid completed name "; *q;) b[n++] = *q++;
            crashHex(b, &n, stamp); crashHex(b, &n, tid);
            crashHex(b, &n, completed);
            for(q = g_thrName[tid]; *q && n < 160;) {
                char c = *q++; b[n++] = c == ' ' ? '_' : c;
            }
            b[n++] = 13; b[n++] = 10;
            if(used + n > sizeof(batch)) { crashWrite(MEM_LOG, batch, used); used = 0; }
            memcpy(batch + used, b, n); used += n;
        }
    }
    if(used) crashWrite(MEM_LOG, batch, used);
}
static unsigned long long stTscPerMs = 0;
/* per thread: timed out short waits and the ms they asked for (STATT line) */
#define STT_MAX 1024
static volatile ULONG g_stTidN[STT_MAX], g_stTidMs[STT_MAX];
/* Separate short wait/sleep attributed totals: cumulative 32-bit counters,
 * read by the watcher only. Modulo subtraction handles wrap between samples. */
struct Short423 { volatile ULONG count, req, actual, over, slow, max; };
static Short423 short423[STT_MAX][2];

/* 448: one producer per TID. Snapshots skip in-flight writes, never wait.
 * Cumulative microseconds modulo 2^32. No native calls or logging in record. */
static int diag448=0;
struct Wait448 { volatile ULONG seq,calls,req,actual,late4,late16,late30,maxLate; };
static Wait448 samples448[STT_MAX][5];
static void record448(ULONG tid, int kind, ULONG ms, ULONG us)
{
    if(!tid || tid>=STT_MAX || !ms || ms>50) return;
    ULONG bin=kind?4:(ms<=5?0:ms<=12?1:ms<=25?2:3);
    Wait448 *p=&samples448[tid][bin];
    ULONG want=1000UL*ms, late=us>want?us-want:0;
    ++p->seq; __asm__ __volatile__("" ::: "memory");
    ++p->calls; p->req+=want; p->actual+=us;
    if(late>=4000) ++p->late4;
    if(late>=16000) ++p->late16;
    if(late>=30000) ++p->late30;
    if(late>p->maxLate) p->maxLate=late;
    __asm__ __volatile__("" ::: "memory"); ++p->seq;
}
static void dump448(ULONG stamp,ULONG pid)
{
    static ULONG last[STT_MAX][5];
    static char batch[8192]; ULONG used=0;
    for(ULONG tid=1;tid<STT_MAX;++tid) for(ULONG bin=0;bin<5;++bin) {
        Wait448 *p=&samples448[tid][bin]; ULONG seq=p->seq;
        if((seq&1) || seq==last[tid][bin]) continue;
        __asm__ __volatile__("" ::: "memory");
        ULONG v[]={stamp,pid,tid,bin,p->calls,p->req,p->actual,p->late4,p->late16,p->late30,p->maxLate};
        __asm__ __volatile__("" ::: "memory");
        if(seq!=p->seq) continue;
        last[tid][bin]=seq;
        char b[320]; ULONG n=0;
        const char *q="WAIT448 ms pid tid bin count reqUs actualUs late4 late16 late30 maxLateUs name ";
        while(*q) b[n++]=*q++;
        for(ULONG j=0;j<sizeof(v)/sizeof(v[0]);++j) crashHex(b,&n,v[j]);
        for(q=g_thrName[tid];*q && n<sizeof(b)-3;) { char c=*q++; b[n++]=c==' '?'_':c; }
        b[n++]=13; b[n++]=10;
        if(used+n>sizeof(batch)) {crashWrite(MEM_LOG,batch,used);used=0;}
        memcpy(batch+used,b,n);used+=n;
    }
    if(used) crashWrite(MEM_LOG,batch,used);
}
#include "awake596.h"
static void short423Record(ULONG tid, int kind, ULONG ms, ULONG us)
{
    if(awake596On) awake596Act++;               /* 596 */
    if(!perf423 || !tid || tid>=STT_MAX) return;
    Short423 *p=&short423[tid][kind ? 1 : 0];
    ULONG req=ms*1000UL, over=us>req ? us-req : 0;
    __sync_fetch_and_add(&p->count,1);
    __sync_fetch_and_add(&p->req,req);
    __sync_fetch_and_add(&p->actual,us);
    __sync_fetch_and_add(&p->over,over);
    if(over>=16000UL) __sync_fetch_and_add(&p->slow,1);
    ULONG old=p->max;
    while(over>old) {
        ULONG seen=__sync_val_compare_and_swap(&p->max,old,over);
        if(seen==old) break;
        old=seen;
    }
}
static void short423Dump(ULONG stamp, ULONG pid)
{
    static ULONG prev[STT_MAX][2][5];
    for(ULONG tid=1;tid<STT_MAX;++tid) for(ULONG kind=0;kind<2;++kind) {
        Short423 *p=&short423[tid][kind];
        ULONG now[5]={p->count,p->req,p->actual,p->over,p->slow}, d[5];
        for(ULONG i=0;i<5;++i) { d[i]=now[i]-prev[tid][kind][i]; prev[tid][kind][i]=now[i]; }
        ULONG max=__sync_lock_test_and_set(&p->max,0);
        if(!d[0] && !max) continue;
        if(!ui394Target(tid) && d[3]<100000UL && max<50000UL) continue;
        char b[256]; ULONG n=0; const char *q;
        for(q="TIME423 ms pid tid kind count reqUs actualUs overUs over16 maxOverUs name ";*q;) b[n++]=*q++;
        crashHex(b,&n,stamp); crashHex(b,&n,pid); crashHex(b,&n,tid); crashHex(b,&n,kind);
        for(ULONG i=0;i<5;++i) crashHex(b,&n,d[i]);
        crashHex(b,&n,max);
        for(q=g_thrName[tid];*q && n<sizeof(b)-3;) { char c=*q++; b[n++]=c==' '?'_':c; }
        b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
    }
}
static inline unsigned long long stTsc(void)
{
    ULONG lo, hi;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    return ((unsigned long long)hi << 32) | lo;
}
/* Patch 331: opt-in kernel timings using the already calibrated diagnostic TSC.
 * Do not change wait semantics or invoke Win32 time APIs inside the wait path. */
extern "C" unsigned long long OdinUI331Begin(void)
{
    static volatile LONG enabled = -1;
    if(!stTscPerMs || !log378Level) return 0;
    if(enabled < 0) {
        unsigned short sel = RestoreOS2FS();
        const char *v = getenv("ODIN_UISTAT");
        enabled = (!v || (v[0] == '1' && !v[1])) ? 1 : 0;
        SetFS(sel);
    }
    return enabled == 1 ? stTsc() : 0;
}
extern "C" void OdinUI331End(unsigned long long start, unsigned long kind,
                              unsigned long requested)
{
    if(!start || !stTscPerMs) return;
    unsigned long long end = stTsc();
    if(end < start) return;
    unsigned long long ms = (end - start) / stTscPerMs;
    OdinUI328Record(OdinCurrentTid(), kind,
                    ms > 0xffffffffULL ? 0xffffffffUL : (ULONG)ms, requested);
}
/* 334: only the main GUI thread writes this dispatch context. No locks. */

static void key454Finish(void)
{
    if(!key454.start || !stTscPerMs) return;
    unsigned long long now=stTsc();
    if(now<key454.start) {key454.start=0;return;}
    unsigned long long d=(now-key454.start)/stTscPerMs;
    key454.start=0;
    if(d<16 || d>0xffffffffULL) return;
    if(key454Write-key454Read>=128) {++key454Dropped;return;}
    Key454Row *row=&key454Rows[key454Write&127];
    row->endTscMs=(ULONG)(now/stTscPerMs);row->duration=(ULONG)d;
    row->pm=key454.stage[13];row->pmCalls=key454.calls[13];
    row->gdi=row->gdiCalls=0;
    for(ULONG i=48;i<58;++i) {
        row->gdi+=key454.stage[i];row->gdiCalls+=key454.calls[i];
    }
    row->send=key454.stage[58];row->sendCalls=key454.calls[58];
    row->wait=key454.outerWait;row->waitCalls=key454.outerCount;
    row->keyed=key454.keyedWait;row->keyedCalls=key454.keyedCount;
    for(ULONG i=0;i<11;++i) row->stages[i]=key454.stage[48+i];
    __sync_synchronize();++key454Write;
}
static void key454Dump(ULONG stamp,ULONG pid)
{
    for(ULONG k=0;k<128 && key454Read!=key454Write;++k) {
        __sync_synchronize();
        Key454Row v=key454Rows[key454Read&127];
        __sync_synchronize();++key454Read;
        ULONG a[]={stamp,pid,v.endTscMs,v.duration,v.pm,v.pmCalls,v.gdi,v.gdiCalls,
            v.send,v.sendCalls,v.wait,v.waitCalls,v.keyed,v.keyedCalls,key454Dropped};
        char b[512];ULONG n=0;
        const char *q="KEY454 ms pid endTscMs durationMs pmMs pmCalls gdiMs gdiCalls sendMs sendCalls waitMs waitCalls keyedMs keyedCalls dropped bitblt stretchblt setdib stretchdib beginpaint endpaint invalidate updatewindow textout textextent sendmessage ";
        while(*q) b[n++]=*q++;
        for(ULONG j=0;j<sizeof(a)/sizeof(a[0]);++j) crashHex(b,&n,a[j]);
        for(ULONG j=0;j<11;++j) crashHex(b,&n,v.stages[j]);
        b[n++]=13;b[n++]=10;crashWrite(MEM_LOG,b,n);
    }
}
extern "C" void OdinKey334Scope(ULONG tid, ULONG enter)
{
    if(tid != 1) return;
    if(enter) {
        if(!key334Depth) {
            key334WaitDepth=0;
            if(task453 && stTscPerMs) {
                memset(&key454,0,sizeof(key454));
                key454.start=stTsc();
            }
        }
        ++key334Depth;
    } else if(key334Depth && !--key334Depth) {
        key334WaitDepth=0;
        if(task453) key454Finish();
    }
}
/* 338: separate calls within keyboard dispatch from all other calls. */
extern "C" void OdinPaint338Record(ULONG tid, ULONG kind, ULONG ms, ULONG area)
{
    if(kind >= 11) return;
    OdinUI328Record(tid, 37 + kind + ((tid == 1 && key334Depth) ? 11 : 0), ms, area);
}
extern "C" ULONG OdinKey334WaitBegin(void)
{
    if(OdinCurrentTid() != 1 || !key334Depth) return 0;
    ++key334WaitDepth;
    return 1;
}
extern "C" void OdinKey334WaitEnd(ULONG token, unsigned long long start)
{
    if(!token || !key334WaitDepth) return;
    if(!--key334WaitDepth) OdinUI331End(start, 29, 0);
}
/* Patch 332: optional short PM polling on the primary GUI thread only.
 * Do not turn every Odin worker's automatically created queue into a 25 ms poller. */
extern "C" int OdinGUI25Enabled(void)
{
    static volatile LONG enabled = -1;
    if(enabled < 0) {
        unsigned short sel = RestoreOS2FS();
        const char *v = getenv("ODIN_GUI25");
        enabled = (!v || (v[0] == '1' && !v[1])) ? 1 : 0;
        SetFS(sel);
    }
    return enabled == 1;
}

/* An outer wait per thread. One writer (the waiting thread), one observer.
 * Publish with an odd/even sequence; the observer never suspends the writer.
 * No I/O in the measured call. Nested waits leave the outer record intact. */
struct Wait332 {
    volatile ULONG seq, active, kind, object, count, requested, type, caller;
    volatile unsigned long long start;
};
static Wait332 wait332[THRN_MAX];
static int wait332Target(ULONG tid)
{
    return tid == 1 || !strncmp(g_thrName[tid], "Chrome_InProcRendererThread", 27) ||
           comp441Target(tid);
}
extern "C" unsigned long OdinWait332Begin(unsigned long long start, ULONG kind,
                         ULONG object, ULONG count, ULONG requested, ULONG type, ULONG caller)
{
    if(!start) return 0;
    ULONG tid = OdinCurrentTid();
    if(!tid || tid >= THRN_MAX || !wait332Target(tid)) return 0;
    Wait332 *p = &wait332[tid];
    if(p->active) return 0;
    __sync_fetch_and_add(&p->seq, 1);
    p->kind = kind; p->object = object; p->count = count;
    p->requested = requested; p->type = type; p->caller = caller; p->start = start; p->active = 1;
    __sync_fetch_and_add(&p->seq, 1);
    return tid;
}
/* 333: bounded best-effort event history. Never wait for diagnostic locks.
 * No event name dereference, no handle-manager calls, no file I/O here. */
struct Event333 { volatile ULONG busy, handle, creates, sets, resets, flags;
    ULONG createTid, setTid, resetTid, createPC, setPC, resetPC;
    unsigned long long created, setAt, resetAt; };
static Event333 events333[4096];
static Event333 *event333Slot(ULONG h) { return &events333[(h ^ (h >> 12)) & 4095]; }
extern "C" void OdinEvent333(ULONG h, ULONG op, ULONG flags, ULONG pc)
{
    unsigned long long now = OdinUI331Begin();
    if(!now || !h) return;
    ULONG tid = OdinCurrentTid();
    if(!tid || tid >= THRN_MAX) return;
    Event333 *p = event333Slot(h);
    if(__sync_lock_test_and_set(&p->busy, 1)) return;
    if(p->handle != h || op == 1) {
        p->handle = h; p->creates = p->sets = p->resets = 0;
        p->flags = 0xffffffffUL;
        p->createTid = p->setTid = p->resetTid = 0;
        p->createPC = p->setPC = p->resetPC = 0;
        p->created = p->setAt = p->resetAt = 0;
    }
    if(op == 1) { p->creates++; p->flags = flags; p->createTid = tid; p->createPC = pc; p->created = now; }
    if(op == 2) { p->sets++; p->setTid = tid; p->setPC = pc; p->setAt = now; }
    if(op == 3) { p->resets++; p->resetTid = tid; p->resetPC = pc; p->resetAt = now; }
    __sync_lock_release(&p->busy);
}
extern "C" int OdinWait333Target(void)
{
    ULONG tid = OdinCurrentTid();
    return tid && tid < THRN_MAX && wait332Target(tid);
}
/* Slow dispatch records: bounded ring, drop rather than block. */
struct Key333 { ULONG tid, ms, msg, eventStamp; };
static Key333 keys333[128];
static volatile ULONG key333Busy, key333Read, key333Write, key333Dropped;
extern "C" void OdinKey333(ULONG tid, ULONG ms, ULONG msg)
{
    if((!log378Level && !(task453 && tid==1)) || ms < 50 || !tid || tid >= THRN_MAX) return;
    ULONG eventStamp=0;
    { unsigned short sel=RestoreOS2FS();
      DosQuerySysInfo(QSV_MS_COUNT,QSV_MS_COUNT,&eventStamp,sizeof(eventStamp));
      SetFS(sel); }
    if(__sync_lock_test_and_set(&key333Busy, 1)) { __sync_fetch_and_add(&key333Dropped, 1); return; }
    if(key333Write - key333Read >= 128) __sync_fetch_and_add(&key333Dropped, 1);
    else { Key333 *p = &keys333[key333Write++ & 127]; p->tid = tid; p->ms = ms; p->msg = msg; p->eventStamp=eventStamp; }
    __sync_lock_release(&key333Busy);
}
static void key333Dump(ULONG stamp)
{
    for(int i = 0; i < 128; i++) {
        if(__sync_lock_test_and_set(&key333Busy, 1)) return;
        if(key333Read == key333Write) { __sync_lock_release(&key333Busy); break; }
        Key333 k = keys333[key333Read++ & 127];
        __sync_lock_release(&key333Busy);
        char buf[128]; ULONG n = 0; const char *q;
        for(q = ((k.msg & 0x80000000UL) ? "SEND339 ms " : "KEY333 ms "); *q;) buf[n++] = *q++;
        crashHex(buf, &n, stamp); crashHex(buf, &n, k.tid); crashHex(buf, &n, k.ms); crashHex(buf, &n, k.msg);
        buf[n++] = 13; buf[n++] = 10; crashWrite(MEM_LOG, buf, n);
        n=0;
        for(q="KEY432 eventMs dumpMs tid durationMs message ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,k.eventStamp); crashHex(buf,&n,stamp);
        crashHex(buf,&n,k.tid); crashHex(buf,&n,k.ms); crashHex(buf,&n,k.msg);
        buf[n++]=13; buf[n++]=10; crashWrite(MEM_LOG,buf,n);
    }
}
static void event333Dump(ULONG stamp, ULONG object, ULONG caller, unsigned long long now)
{
    Event333 *p = event333Slot(object);
    if(__sync_lock_test_and_set(&p->busy, 1)) return;
    if(p->handle != object) { __sync_lock_release(&p->busy); return; }
    ULONG a[13] = {p->flags,p->creates,p->sets,p->resets,p->createTid,p->createPC,p->setTid,p->setPC,p->resetTid,p->resetPC,0xffffffffUL,0xffffffffUL,0xffffffffUL};
    if(stTscPerMs) {
        if(p->created && now >= p->created) a[10] = (ULONG)((now-p->created)/stTscPerMs);
        if(p->setAt && now >= p->setAt) a[11] = (ULONG)((now-p->setAt)/stTscPerMs);
        if(p->resetAt && now >= p->resetAt) a[12] = (ULONG)((now-p->resetAt)/stTscPerMs);
    }
    __sync_lock_release(&p->busy);
    char buf[256]; ULONG n = 0; const char *q;
    for(q = "EVENT333 ms "; *q;) buf[n++] = *q++;
    crashHex(buf, &n, stamp); crashHex(buf, &n, object); crashHex(buf, &n, caller);
    for(int i=0;i<13;i++) crashHex(buf,&n,a[i]);
    buf[n++] = 13; buf[n++] = 10; crashWrite(MEM_LOG,buf,n);
}
/* Best-effort correlation with the last successful SetEvent for the same
 * Win32 handle. Hash collisions, reused handles and aliased handles are possible. */
struct Signal332 {
    volatile ULONG busy, handle, tid;
    volatile unsigned long long when;
};
static Signal332 signal332[1024];
static Signal332 *signal332Slot(ULONG h) { return &signal332[(h ^ (h >> 10)) & 1023]; }
extern "C" void OdinSignal332(ULONG handle)
{
    unsigned long long t = task453 && stTscPerMs ? stTsc() : OdinUI331Begin();
    if(!t) return;
    Signal332 *p = signal332Slot(handle);
    if(__sync_lock_test_and_set(&p->busy, 1)) return;
    p->handle = handle; p->tid = OdinCurrentTid(); p->when = t;
    __sync_lock_release(&p->busy);
}
/* Only match an observed successful SetEvent on exactly this event handle
 * during this wait. This is diagnostic correlation, not an assertion of causality.
 * SetEvent's returning thread may be scheduled after the awakened waiter. */
static ULONG wait332Signal(ULONG object, unsigned long long start,
                           unsigned long long now, ULONG *age)
{
    ULONG tid = 0;
    Signal332 *q = signal332Slot(object);
    if(!__sync_lock_test_and_set(&q->busy, 1)) {
        if(q->handle == object && q->when >= start && q->when <= now && stTscPerMs) {
            tid = q->tid;
            *age = (ULONG)((now - q->when) / stTscPerMs);
        }
        __sync_lock_release(&q->busy);
    }
    return tid;
}
/* 442: per-native-thread wait phases and a bounded signal history. The
 * alternative path does not depend on these records. All logging occurs in
 * the watcher; losing a diagnostic sample never alters a Win32 result. */
struct Wait442Rec {
    volatile ULONG seq,active,recording,handle,type,requested,pm,mode,phase,slice,lastResult;
    volatile ULONG calls,completed,waits,timeouts,probes,hits,pmcalls,pmsent,backoff,maxWait,maxPM;
    volatile unsigned long long start,phaseStart;
};
static Wait442Rec wait442[THRN_MAX];
struct Signal442Rec {
    volatile ULONG busy,handle,type,serial,op,amount,sender,result;
    volatile unsigned long long before,after;
};
static Signal442Rec signal442[1024];
static Signal442Rec *signal442Slot(ULONG h) { return &signal442[(h^(h>>10))&1023]; }
static BOOL diag442(void) { return (log378Level || cpu443==2) && perf423 && stTscPerMs; }
static ULONG dur442(unsigned long long begin,unsigned long long end)
{
    if(!begin || end<begin || !stTscPerMs) return 0xffffffffUL;
    unsigned long long ms=(end-begin)/stTscPerMs;
    return ms<0xffffffffULL?(ULONG)ms:0xffffffffUL;
}
/* Private keyed waits (SRW locks / condition variables). Capture a timestamp
 * before the post while holding the existing bucket lock. Read it under that
 * lock in OdinWaitBlock. The interval includes post, scheduling and relock. */
struct Keyed453 {
    volatile ULONG seq,active,req,done,woken,notWoken,prePosted,late16,late50;
    volatile ULONG lastDelay,maxDelay,worstTscMs,lastWaitMs;
    volatile ULONG phaseCount,phaseSeq,phaseEnd,phaseTotal,phasePost,phaseWake,phaseLock,phaseReset,
                   phaseSender,phaseWaitRC,phasePostRC,phaseNativeCalled,phaseCaller,phaseWakeBeforePostEnd;
    volatile unsigned long long begin;
};
static Keyed453 keyed453[THRN_MAX];
static void keyed453Begin(ULONG tid,ULONG ms)
{
    Keyed453 *f=&keyed453[tid];
    ++f->seq; __asm__ __volatile__("" ::: "memory");
    f->req=ms; f->begin=stTsc(); f->active=1;
    __asm__ __volatile__("" ::: "memory"); ++f->seq;
}
static void keyed453End(ULONG tid,int woken,unsigned long long posted,unsigned long long returned,unsigned long long postEnd,unsigned long long nativeEnd,
                        unsigned long long resetEnd,ULONG sender,ULONG waitRC,ULONG postRC,ULONG called,ULONG caller)
{
    Keyed453 *f=&keyed453[tid];
    ++f->seq; __asm__ __volatile__("" ::: "memory");
    ++f->done; f->active=0; f->lastWaitMs=dur442(f->begin,returned);
    if(tid==1 && key334Depth && key454.start && f->lastWaitMs!=0xffffffffUL) {
        key454.keyedWait+=f->lastWaitMs;++key454.keyedCount;
    }
    if(!woken) ++f->notWoken;
    else {
        ++f->woken;
        if(posted && posted<f->begin) ++f->prePosted;
        else if(posted && returned>=posted) {
            ULONG d=dur442(posted,returned);
            if(d!=0xffffffffUL) {
                f->lastDelay=d;
                if(d>=16) {
                    ++f->phaseCount;
                    if(d>=f->maxDelay) {
                        ++f->phaseSeq;
                        f->phaseEnd=(ULONG)(returned/stTscPerMs);f->phaseTotal=d;
                        /* Fast wake path never accesses the node after posting.
                         * The exact post-return time is unavailable in this mode. */
                        f->phasePost=postEnd?dur442(posted,postEnd):0xffffffffUL;
                        f->phaseWake=postEnd?(nativeEnd>=postEnd?dur442(postEnd,nativeEnd):0):0xffffffffUL;
                        f->phaseWakeBeforePostEnd=postEnd?(ULONG)(nativeEnd<postEnd):0xffffffffUL;
                        f->phaseLock=dur442(nativeEnd,returned);
                        f->phaseReset=dur442(returned,resetEnd);
                        f->phaseSender=sender;f->phaseWaitRC=waitRC;f->phasePostRC=postRC;
                        f->phaseNativeCalled=called;f->phaseCaller=caller;
                    }
                }
                if(d>=16) ++f->late16;
                if(d>=50) ++f->late50;
                if(d>f->maxDelay) {f->maxDelay=d;f->worstTscMs=(ULONG)(returned/stTscPerMs);}
            }
        }
    }
    __asm__ __volatile__("" ::: "memory"); ++f->seq;
}
static void keyed453Dump(ULONG stamp,ULONG pid,unsigned long long now)
{
    static ULONG seen[THRN_MAX],phaseSeen[THRN_MAX]; static char batch[8192]; ULONG used=0;
    for(ULONG i=1;i<THRN_MAX;i++) {
        Keyed453 *f=&keyed453[i]; ULONG seq=f->seq;
        if(!seq || (seq&1) || (seen[i]==seq && !f->active)) continue;
        __asm__ __volatile__("" ::: "memory");
        ULONG active=f->active;
        ULONG v[]={stamp,pid,i,active,f->req,active?dur442(f->begin,now):0,
            f->done,f->woken,f->notWoken,f->prePosted,f->late16,f->late50,
            f->lastDelay,f->maxDelay,f->worstTscMs,f->lastWaitMs};
        __asm__ __volatile__("" ::: "memory");
        ULONG phase=f->phaseSeq;
        ULONG pv[]={stamp,pid,i,f->phaseCount,phase,f->phaseEnd,f->phaseTotal,f->phasePost,
            f->phaseWake,f->phaseLock,f->phaseReset,f->phaseSender,f->phaseWaitRC,f->phasePostRC,
            f->phaseNativeCalled,f->phaseCaller,f->phaseWakeBeforePostEnd};
        if(seq!=f->seq) continue;
        seen[i]=seq;
        if(phase && phaseSeen[i]!=phase) {
            phaseSeen[i]=phase;
            if(sizeof(batch)-used<512) {crashWrite(MEM_LOG,batch,used);used=0;}
            const char *q="WAKE454 ms pid tid slowCount phaseSeq endTscMs totalMs postMs afterPostMs relockMs resetMs sender waitRC postRC nativeCalled caller wakeBeforePostEnd ";
            while(*q) batch[used++]=*q++;
            for(ULONG j=0;j<sizeof(pv)/sizeof(pv[0]);++j) crashHex(batch,&used,pv[j]);
            batch[used++]=13;batch[used++]=10;
        }
        if(sizeof(batch)-used<512) {crashWrite(MEM_LOG,batch,used);used=0;}
        const char *q="KEYED453 ms pid tid active reqMs activeMs done woken notWoken prePosted late16 late50 lastDelayMs maxDelayMs worstTscMs lastWaitMs ";
        while(*q) batch[used++]=*q++;
        for(ULONG j=0;j<sizeof(v)/sizeof(v[0]);j++) crashHex(batch,&used,v[j]);
        batch[used++]=13; batch[used++]=10;
    }
    if(used) crashWrite(MEM_LOG,batch,used);
}
/* 453: outer nonzero kernel waits. One producer per native thread, snapshot
 * from the existing watchdog. No file IO, new locks or allocations in waits.
 * SetEvent correlation is best effort, not proof of the wake's cause. */
struct Flow453 {
    volatile ULONG seq,active,winTid,kind,object,requested,caller;
    volatile unsigned long long begin;
    volatile ULONG done,signaled,timeouts,other,late16,lateTotal,matched,match16;
    volatile ULONG lastResult,lastDuration,lastSender,lastAge,lastSlowEnd,lastSlowReq,lastSlowResult,lastSlowMs;
};
static Flow453 flow453[THRN_MAX];
extern "C" ULONG OdinFlow453Begin(ULONG kind,ULONG object,ULONG ms,ULONG caller,ULONG winTid)
{
    if(!task453 || !ms || !stTscPerMs) return 0;
    ULONG tid=winTid & 0xffffUL;
    if(!tid || tid>=THRN_MAX) return 0;
    Flow453 *f=&flow453[tid];
    if(f->active) return 0;
    ++f->seq; __asm__ __volatile__("" ::: "memory");
    f->winTid=winTid; f->kind=kind; f->object=object;
    f->requested=ms; f->caller=caller; f->begin=stTsc(); f->active=1;
    __asm__ __volatile__("" ::: "memory"); ++f->seq;
    return tid;
}
extern "C" void OdinFlow453End(ULONG tid,ULONG result)
{
    if(!tid || tid>=THRN_MAX) return;
    Flow453 *f=&flow453[tid];
    if(!f->active) return;
    unsigned long long end=stTsc(),start=f->begin;
    ULONG duration=dur442(start,end),sender=0,age=0xffffffffUL;
    if(tid==1 && key334Depth && key454.start && duration!=0xffffffffUL) {
        key454.outerWait+=duration;++key454.outerCount;
    }
    if(result==0 && f->kind<=2 && duration!=0xffffffffUL)
        sender=wait332Signal(f->object,start,end,&age);
    ++f->seq; __asm__ __volatile__("" ::: "memory");
    ++f->done;
    f->lastDuration=duration; f->lastResult=result;
    if(result==0x102UL) {
        ++f->timeouts;
        if(duration!=0xffffffffUL && duration>f->requested) {
            ULONG excess=duration-f->requested;
            f->lateTotal+=excess;
            if(excess>=16) ++f->late16;
        }
    } else if(result<64) ++f->signaled;
    else ++f->other;
    if(sender) {
        ++f->matched; f->lastSender=sender; f->lastAge=age;
        if(age>=16) ++f->match16;
    }
    if(duration!=0xffffffffUL && (duration>=100 || (sender && age>=16) ||
        (result==0x102UL && duration>f->requested && duration-f->requested>=16))) {
        f->lastSlowEnd=(ULONG)(end/stTscPerMs); f->lastSlowReq=f->requested;
        f->lastSlowResult=result; f->lastSlowMs=duration;
    }
    f->active=0;
    __asm__ __volatile__("" ::: "memory"); ++f->seq;
}
extern "C" void OdinClock453(ULONG *out);
static void flow453Dump(ULONG stamp,ULONG pid)
{
    static char batch[8192];
    static ULONG seen[THRN_MAX];
    ULONG used=0,n=0; const char *q;
    ULONG clock[10]={stamp,pid,0,0,0,0,0,0,0,0};
    OdinClock453(clock+2);
    unsigned long long now=stTsc();
    clock[7]=(ULONG)(now>>32); clock[8]=(ULONG)now; clock[9]=(ULONG)stTscPerMs;
    for(q="CLOCK453 ms pid mode qpcHi qpcLo freqHi freqLo tscHi tscLo ticksPerMs ";*q;) batch[used++]=*q++;
    for(ULONG j=0;j<10;j++) crashHex(batch,&used,clock[j]);
    batch[used++]=13; batch[used++]=10;
    for(q="DISPATCH453 ms pid keyCount keyMs key50 otherCount otherMs other50 ";*q;) batch[used++]=*q++;
    crashHex(batch,&used,stamp); crashHex(batch,&used,pid);
    for(ULONG j=0;j<6;j++) crashHex(batch,&used,dispatch453[j]);
    batch[used++]=13; batch[used++]=10;
    for(q="CS455 ms pid enabled attempts acquired fallback ";*q;) batch[used++]=*q++;
    crashHex(batch,&used,stamp);crashHex(batch,&used,pid);crashHex(batch,&used,cs455);
    crashHex(batch,&used,cs455Try);crashHex(batch,&used,cs455Hit);crashHex(batch,&used,cs455Fallback);
    batch[used++]=13;batch[used++]=10;
    for(q="WAKE455 ms pid enabled fast legacy resetFail ";*q;) batch[used++]=*q++;
    crashHex(batch,&used,stamp);crashHex(batch,&used,pid);crashHex(batch,&used,wake455);
    crashHex(batch,&used,wake455Fast);crashHex(batch,&used,wake455Legacy);crashHex(batch,&used,wake455ResetFail);
    batch[used++]=13;batch[used++]=10;
    keyed453Dump(stamp,pid,now);
    key454Dump(stamp,pid);
    if(!log378Level) key333Dump(stamp);
    for(ULONG tid=1;tid<THRN_MAX;tid++) {
        Flow453 *f=&flow453[tid]; ULONG seq=f->seq;
        if(!seq || (seq&1) || (seen[tid]==seq && !f->active)) continue;
        __asm__ __volatile__("" ::: "memory");
        ULONG active=f->active;
        ULONG v[]={stamp,pid,tid,f->winTid,active,f->kind,f->object,f->requested,
            active?dur442(f->begin,now):0,f->caller,f->done,f->signaled,f->timeouts,
            f->other,f->late16,f->lateTotal,f->matched,f->match16,f->lastSender,
            f->lastAge,f->lastResult,f->lastDuration,f->lastSlowEnd,f->lastSlowReq,
            f->lastSlowResult,f->lastSlowMs};
        __asm__ __volatile__("" ::: "memory");
        if(seq!=f->seq) continue;
        seen[tid]=seq;
        char b[640]; n=0;
        for(q="FLOW453 ms pid tid winTid active kind handle reqMs activeMs caller done signaled timeouts other late16 lateTotalMs matched match16 lastSender lastAgeMs result durationMs slowTscMs slowReq slowResult slowMs name ";*q;) b[n++]=*q++;
        for(ULONG j=0;j<sizeof(v)/sizeof(v[0]);j++) crashHex(b,&n,v[j]);
        const char *nm=g_thrName[tid]; if(!*nm) nm="-";
        for(q=nm;*q && n<sizeof(b)-3;) {char c=*q++;b[n++]=c==' '?'_':c;}
        b[n++]=13;b[n++]=10;
        if(used+n>sizeof(batch)) {crashWrite(MEM_LOG,batch,used);used=0;}
        memcpy(batch+used,b,n);used+=n;
    }
    if(used) crashWrite(MEM_LOG,batch,used);
}
static void signal442Watch(ULONG h,ULONG type)
{
    Signal442Rec *p=signal442Slot(h);
    if(__sync_lock_test_and_set(&p->busy,1)) return;
    if(p->handle!=h || p->type!=type) {
        p->handle=h; p->type=type;
        /* Do not recycle serial on a collision/reuse of the slot. */
        p->op=p->amount=p->sender=0; p->result=0xffffffffUL;
        p->before=p->after=0;
    }
    __sync_lock_release(&p->busy);
}
extern "C" ULONG OdinSignal442Begin(ULONG handle,ULONG op,ULONG amount)
{
    if(!log378Level || !diag442() || !handle) return 0;
    Signal442Rec *p=signal442Slot(handle);
    if(p->handle!=handle || __sync_lock_test_and_set(&p->busy,1)) return 0;
    ULONG serial=0;
    if(p->handle==handle && p->type==(op==4?9UL:7UL)) {
        serial=++p->serial; if(!serial) serial=++p->serial;
        p->op=op; p->amount=amount; p->sender=OdinCurrentTid();
        p->result=0xffffffffUL; p->after=0; p->before=stTsc();
    }
    __sync_lock_release(&p->busy);
    return serial;
}
extern "C" void OdinSignal442End(ULONG handle,ULONG serial,ULONG result)
{
    if(!serial) return;
    Signal442Rec *p=signal442Slot(handle);
    if(__sync_lock_test_and_set(&p->busy,1)) return;
    if(p->handle==handle && p->serial==serial && p->before) {
        p->result=result; p->after=stTsc();
    }
    __sync_lock_release(&p->busy);
}
extern "C" ULONG OdinWait442Target(void)
{
    if(!wait442Mode && !diag442()) return 0;
    ULONG tid=OdinCurrentTid();
    return comp441Target(tid)?tid:0;
}
extern "C" ULONG OdinWait442Mode(void) { return wait442Mode; }
extern "C" ULONG OdinWait442Enter(ULONG tid,ULONG handle,ULONG type,ULONG requested,ULONG pm)
{
    if(!comp441Target(tid) || (type!=7 && type!=9) || requested<=12) return 0;
    Wait442Rec *p=&wait442[tid];
    if(p->active) return 0; /* reentrant sent-message dispatch keeps its legacy wait */
    if(!diag442()) { p->recording=0; p->active=1; return tid; }
    if(log378Level) signal442Watch(handle,type);
    __sync_fetch_and_add(&p->seq,1);
    p->active=1; p->recording=1; p->handle=handle; p->type=type; p->requested=requested; p->pm=pm;
    p->mode=wait442Mode; p->phase=p->slice=0; p->lastResult=0xffffffffUL;
    p->start=stTsc(); p->phaseStart=0; p->calls++;
    __sync_fetch_and_add(&p->seq,1);
    return tid;
}
extern "C" void OdinWait442Phase(ULONG tid,ULONG phase,ULONG slice)
{
    if(!tid || tid>=THRN_MAX) return;
    Wait442Rec *p=&wait442[tid];
    if(!p->recording) return;
    __sync_fetch_and_add(&p->seq,1);
    p->phase=phase; p->slice=slice; p->phaseStart=stTsc();
    __sync_fetch_and_add(&p->seq,1);
}
extern "C" void OdinWait442StepEnd(ULONG tid,ULONG result)
{
    if(!tid || tid>=THRN_MAX) return;
    Wait442Rec *p=&wait442[tid];
    if(!p->recording) return;
    ULONG elapsed=dur442(p->phaseStart,stTsc());
    __sync_fetch_and_add(&p->seq,1);
    if(p->phase==1 || p->phase==4) {
        p->waits++; if(result==0x102) p->timeouts++;
        if(elapsed!=0xffffffffUL && elapsed>p->maxWait) p->maxWait=elapsed;
    } else if(p->phase==2) {
        p->probes++; if(result==0) p->hits++;
    } else if(p->phase==3) {
        p->pmcalls++; if(result) p->pmsent++;
        if(elapsed!=0xffffffffUL && elapsed>p->maxPM) p->maxPM=elapsed;
    } else if(p->phase==6) p->backoff++;
    p->phase=0; p->phaseStart=0; p->lastResult=result;
    __sync_fetch_and_add(&p->seq,1);
}
extern "C" void OdinWait442Leave(ULONG tid,ULONG result)
{
    if(!tid || tid>=THRN_MAX) return;
    Wait442Rec *p=&wait442[tid];
    if(!p->recording) { p->active=0; return; }
    __sync_fetch_and_add(&p->seq,1);
    p->active=0; p->recording=0; p->phase=0; p->phaseStart=0; p->lastResult=result; p->completed++;
    __sync_fetch_and_add(&p->seq,1);
}
/* Snapshot one observed event/semaphore signal. Reused/aliased Win32 handles
 * and hash collisions can obscure earlier operations; op/result and ages
 * describe the latest matching observation, not a proof of signal delivery. */
static void signal442Sample(ULONG stamp,ULONG pid,ULONG tid,ULONG h,ULONG type,
                            unsigned long long start,unsigned long long now)
{
    Signal442Rec *p=signal442Slot(h);
    if(__sync_lock_test_and_set(&p->busy,1)) return;
    if(p->handle!=h || p->type!=type || !p->before) { __sync_lock_release(&p->busy); return; }
    ULONG a[]={stamp,pid,tid,h,type,p->serial,p->op,p->amount,p->sender,p->result,
               dur442(p->before,now),dur442(p->after,now),dur442(p->before,p->after),
               (ULONG)(p->before>=start),(ULONG)(p->after && p->after>=start)};
    __sync_lock_release(&p->busy);
    char b[384]; ULONG n=0;
    const char *q="SIGNAL442 ms pid waiter handle type serial op amount sender result beginAgeMs endAgeMs durationMs beganDuringWait endedDuringWait ";
    while(*q) b[n++]=*q++;
    for(ULONG i=0;i<sizeof(a)/sizeof(a[0]);++i) crashHex(b,&n,a[i]);
    b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
}
static void wait442Sample(ULONG stamp,ULONG pid,ULONG tid)
{
    if(!diag442() || !comp441Target(tid)) return;
    Wait442Rec *p=&wait442[tid]; ULONG seq=p->seq;
    if(!seq || (seq&1)) return;
    __sync_synchronize();
    ULONG a[]={stamp,pid,tid,p->active,p->handle,p->type,p->mode,p->requested,p->pm,p->phase,p->slice,
               p->lastResult,p->calls,p->completed,p->waits,p->timeouts,p->probes,p->hits,
               p->pmcalls,p->pmsent,p->backoff,p->maxWait,p->maxPM};
    unsigned long long start=p->start, phaseStart=p->phaseStart;
    __sync_synchronize();
    if(seq!=p->seq) return;
    unsigned long long now=stTsc();
    char b[640]; ULONG n=0;
    const char *q="WAIT442 ms pid tid active handle type mode requestedMs pm phase sliceMs lastResult calls completed waits timeouts probes hits pmCalls pmSent backoff maxWaitMs maxPMMs elapsedMs phaseMs name ";
    while(*q) b[n++]=*q++;
    for(ULONG i=0;i<sizeof(a)/sizeof(a[0]);++i) crashHex(b,&n,a[i]);
    crashHex(b,&n,a[3]?dur442(start,now):0);
    crashHex(b,&n,a[3] && a[9]?dur442(phaseStart,now):0);
    for(q=g_thrName[tid];*q && n<sizeof(b)-3;) { char c=*q++; b[n++]=c==' '?'_':c; }
    b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
    if(a[3] && log378Level) signal442Sample(stamp,pid,tid,a[4],a[5],start,now);
}
/* 434: bounded completion trace for the renderer's single-event waits.
 * Store only timing, result and signal correlation; no memory or input data.
 * The watcher writes the file. Producers never block on a diagnostic lock. */
struct Wait434Rec {
    ULONG tid, object, requested, elapsed, result, sender, age, caller, endMs;
};
static Wait434Rec wait434Ring[128];
static volatile ULONG wait434Busy, wait434Read, wait434Write, wait434Dropped;
static void wait434Record(ULONG tid, ULONG object, ULONG requested, ULONG elapsed,
                          ULONG result, ULONG sender, ULONG age, ULONG caller)
{
    ULONG endMs=0;
    { unsigned short sel=RestoreOS2FS();
      DosQuerySysInfo(QSV_MS_COUNT,QSV_MS_COUNT,&endMs,sizeof(endMs));
      SetFS(sel); }
    if(__sync_lock_test_and_set(&wait434Busy,1)) {
        __sync_fetch_and_add(&wait434Dropped,1); return;
    }
    if(wait434Write-wait434Read>=128) __sync_fetch_and_add(&wait434Dropped,1);
    else {
        Wait434Rec *p=&wait434Ring[wait434Write++ & 127];
        p->tid=tid; p->object=object; p->requested=requested; p->elapsed=elapsed;
        p->result=result; p->sender=sender; p->age=age; p->caller=caller;
        p->endMs=endMs;
    }
    __sync_lock_release(&wait434Busy);
}
static void wait434Dump(ULONG stamp, ULONG pid)
{
    for(ULONG i=0;i<128;++i) {
        if(__sync_lock_test_and_set(&wait434Busy,1)) return;
        if(wait434Read==wait434Write) { __sync_lock_release(&wait434Busy); break; }
        Wait434Rec v=wait434Ring[wait434Read++ & 127];
        __sync_lock_release(&wait434Busy);
        char b[256]; ULONG n=0; const char *q="WAIT434 ms pid tid handle requestedMs elapsedMs result sender signalAgeMs caller endMs ";
        while(*q) b[n++]=*q++;
        ULONG a[]={stamp,pid,v.tid,v.object,v.requested,v.elapsed,v.result,v.sender,
                   v.age,v.caller,v.endMs};
        for(ULONG j=0;j<sizeof(a)/sizeof(a[0]);++j) crashHex(b,&n,a[j]);
        b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
    }
    ULONG dropped=__sync_lock_test_and_set(&wait434Dropped,0);
    if(dropped) {
        char b[96]; ULONG n=0; const char *q="WAIT434-DROP ms pid count ";
        while(*q) b[n++]=*q++;
        crashHex(b,&n,stamp); crashHex(b,&n,pid); crashHex(b,&n,dropped);
        b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
    }
}
extern "C" void OdinWait332End(ULONG tid, ULONG result)
{
    if(!tid || tid >= THRN_MAX) return;
    Wait332 *p = &wait332[tid];
    ULONG kind = p->kind, object = p->object, type = p->type;
    unsigned long long start = p->start, now = stTsc();
    __sync_fetch_and_add(&p->seq, 1);
    p->active = 0;
    __sync_fetch_and_add(&p->seq, 1);
    /* WAIT_OBJECT_0 == 0; HMTYPE_EVENTSEM == 7 (hmhandle.h). */
    if(kind <= 2 && type == 7 && now >= start && stTscPerMs) {
        ULONG age=0xffffffffUL, sender=0;
        int renderer=!strncmp(g_thrName[tid],"Chrome_InProcRendererThread",27);
        int compositor=comp441Target(tid);
        if(result==0 || renderer || compositor) sender=wait332Signal(object,start,now,&age);
        if(result==0 && sender) OdinUI328Record(tid,23,age,0);
        unsigned long long elapsed=(now-start)/stTscPerMs;
        /* Preserve the original renderer threshold. Compositor short
         * timeout statistics are in TIME423, not the per-event ring. */
        const int notable=elapsed>=250 || (sender && age>=25) ||
                          (result!=0 && result!=0x102);
        if((renderer || compositor) && log378Level && elapsed<=0xffffffffULL &&
           (notable || (renderer && result==0x102 && p->requested>=50)))
            wait434Record(tid,object,p->requested,(ULONG)elapsed,result,sender,age,p->caller);
    }
}
/* WAIT332 fields after timestamp, tid and name:
 * kind (1/2 single/Ex, 3/4 multi/Ex), object (handle or array address), count,
 * type (HMTYPE for single; waitAll flag for multi), requested, elapsed,
 * last matched SetEvent sender tid (0 if none), signal age (ffffffff if none).
 * All numeric fields hexadecimal, durations milliseconds. */
static void wait332Dump(ULONG stamp, ULONG minAge=250)
{
    if(!stTscPerMs) return;
    for(ULONG tid = 1; tid < THRN_MAX; tid++) {
        Wait332 *p = &wait332[tid];
        ULONG seq = p->seq;
        if((seq & 1) || !p->active) continue;
        __sync_synchronize();
        ULONG kind = p->kind, object = p->object, count = p->count;
        ULONG requested = p->requested, type = p->type, caller = p->caller;
        unsigned long long start = p->start, now = stTsc();
        __sync_synchronize();
        if(seq != p->seq || now < start || !start) continue;
        unsigned long long elapsed = (now - start) / stTscPerMs;
        if(elapsed < minAge || elapsed > 0xffffffffULL) continue;
        ULONG sigtid = 0, sigage = 0xffffffffUL;
        if(kind <= 2 && type == 7)
            sigtid = wait332Signal(object, start, now, &sigage);
        char buf[300]; ULONG n = 0; const char *q;
        for(q = "WAIT332 ms "; *q;) buf[n++] = *q++;
        crashHex(buf, &n, stamp); crashHex(buf, &n, tid);
        for(q = g_thrName[tid][0] ? g_thrName[tid] : "?"; *q && n < 100;) { char c = *q++; buf[n++] = c == ' ' ? '_' : c; }
        buf[n++] = ' ';
        crashHex(buf, &n, kind); crashHex(buf, &n, object);
        crashHex(buf, &n, count); crashHex(buf, &n, type);
        crashHex(buf, &n, requested); crashHex(buf, &n, (ULONG)elapsed);
        crashHex(buf, &n, sigtid); crashHex(buf, &n, sigage);
        crashHex(buf, &n, caller);
        buf[n++] = 13; buf[n++] = 10;
        crashWrite(MEM_LOG, buf, n);
        if(kind <= 2 && type == 7) event333Dump(stamp, object, caller, now);
    }
    key333Dump(stamp);
}
/* 433: sample registered waits with the existing coherent record reader.
 * In focus mode do not suspend threads for automatic samples. */
static void wait433Sample(ULONG stamp, ULONG pid, ULONG manual)
{
    char b[128]; ULONG n=0; const char *q="WAIT433 ms pid manual ";
    while(*q) b[n++]=*q++;
    crashHex(b,&n,stamp); crashHex(b,&n,pid); crashHex(b,&n,manual);
    b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
    wait332Dump(stamp,manual ? 0 : 250);
}
/* 386: nonfatal, bounded live context capture. No loader calls, diagnostic
 * locks or file writes while the target is suspended. Raw stack words are
 * candidates, not a verified call chain. Manual marker also works when the
 * renderer never registered its name or is outside the instrumented waits. */
static void live386Line(ULONG stamp, ULONG pid, ULONG tid, const char *tag,
                       const ULONG *v, ULONG count)
{
    char b[384]; ULONG n=0; const char *q;
    for(q=tag; *q;) b[n++]=*q++;
    crashHex(b,&n,stamp); crashHex(b,&n,pid); crashHex(b,&n,tid);
    for(ULONG i=0;i<THRN_LEN && g_thrName[tid][i];i++)
        b[n++]=g_thrName[tid][i]==' ' ? '_' : g_thrName[tid][i];
    b[n++]=' ';
    for(ULONG i=0;i<count;i++) crashHex(b,&n,v[i]);
    b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
}
/* 387: native memory call progress, only main/renderer, no I/O on hot path.
 * Single writer per TID, read while target is suspended. */
struct Mem387Rec { volatile ULONG calls, done, addr, size, flags, rc; };
/* 397: site-specific counters, written by the measured thread only.
 * Site 1 alias setup, 2 allocation+commit, 3 OSLibDosSetMem. */
struct Mem397Site { volatile ULONG done, failed, pages4k, other, lastSize, lastFlags, lastRC; };
static Mem397Site mem397Site[THRN_MAX][4];
static Mem387Rec mem387[THRN_MAX];
extern "C" ULONG Odin387MemBegin(ULONG addr, ULONG size, ULONG flags)
{
    if(!log378Level) return 0;
    ULONG tid=OdinCurrentTid();
    if(!tid || tid>=THRN_MAX || !wait332Target(tid)) return 0;
    Mem387Rec *r=&mem387[tid];
    r->addr=addr; r->size=size; r->flags=flags;
    __sync_synchronize(); r->calls++;
    return tid;
}
extern "C" void Odin387MemEnd(ULONG tid, ULONG rc)
{
    if(!tid) return;
    Mem387Rec *r=&mem387[tid];
    r->rc=rc; __sync_synchronize(); r->done++;
}
extern "C" void Odin397MemResult(ULONG tid, ULONG site, ULONG size, ULONG flags, ULONG rc)
{
    if(!tid || tid>=THRN_MAX || !site || site>3) return;
    Mem397Site *r=&mem397Site[tid][site];
    r->lastSize=size; r->lastFlags=flags; r->lastRC=rc;
    if(rc) ++r->failed;
    if(size==4096) ++r->pages4k; else ++r->other;
    __sync_synchronize(); ++r->done;
}
struct Anon398Stat { volatile ULONG calls, failed, size70000, lastSize, lastRC; };
static Anon398Stat anon398[THRN_MAX];
extern "C" void Odin398AnonCommit(ULONG size, ULONG rc)
{
    if(!log378Level) return;
    ULONG tid=OdinCurrentTid();
    if(!tid || tid>=THRN_MAX || !wait332Target(tid)) return;
    Anon398Stat *r=&anon398[tid];
    r->lastSize=size; r->lastRC=rc;
    if(rc) ++r->failed;
    if(size==0x70000UL) ++r->size70000;
    __sync_synchronize(); ++r->calls;
}
static void anon398Dump(ULONG stamp, ULONG pid, ULONG tid)
{
    static ULONG prev[THRN_MAX][3];
    Anon398Stat *r=&anon398[tid];
    ULONG now[]={r->calls,r->failed,r->size70000};
    ULONG d[3];
    for(ULONG i=0;i<3;i++){ d[i]=now[i]-prev[tid][i]; prev[tid][i]=now[i]; }
    if(!d[0] && !d[1] && !d[2]) return;
    char b[200]; ULONG n=0; const char *q;
    for(q="VA398-ANON ms pid tid calls failed size70000 lastSize lastRC ";*q;) b[n++]=*q++;
    ULONG a[]={stamp,pid,tid,d[0],d[1],d[2],r->lastSize,r->lastRC};
    for(ULONG i=0;i<sizeof(a)/sizeof(a[0]);i++) crashHex(b,&n,a[i]);
    b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
}
static void mem397Dump(ULONG stamp, ULONG pid, ULONG tid)
{
    static ULONG prev[THRN_MAX][4][4];
    for(ULONG site=1;site<=3;site++) {
        Mem397Site *r=&mem397Site[tid][site];
        ULONG now[]={r->done,r->failed,r->pages4k,r->other};
        ULONG d[4];
        for(ULONG i=0;i<4;i++){ d[i]=now[i]-prev[tid][site][i]; prev[tid][site][i]=now[i]; }
        if(!d[0] && !d[1] && !d[2] && !d[3]) continue;
        char b[256]; ULONG n=0; const char *q;
        for(q="MEM397-SITE ms pid tid site done failed page4k other lastSize lastFlags lastRC ";*q;) b[n++]=*q++;
        ULONG a[]={stamp,pid,tid,site,d[0],d[1],d[2],d[3],r->lastSize,r->lastFlags,r->lastRC};
        for(ULONG i=0;i<sizeof(a)/sizeof(a[0]);i++) crashHex(b,&n,a[i]);
        b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
    }
}
/* 401: native free timing, grouped by source site. Do not change any
 * lifetime, locking or allocation semantics. Only browser/renderer threads. */
#define FREE401_SITES 8
struct Free401Site { volatile ULONG calls, done, failed, totalMs, slow, lastRC, maxMs; };
struct Free401Rec {
    volatile ULONG seq, active;
    volatile unsigned long long started;
    Free401Site site[FREE401_SITES];
};
static Free401Rec free401[THRN_MAX];
extern "C" ULONG OdinFree401Begin(ULONG site)
{
    if(!log378Level || !stTscPerMs || !site || site>=FREE401_SITES) return 0;
    ULONG tid=OdinCurrentTid();
    if(!tid || tid>=THRN_MAX || !wait332Target(tid)) return 0;
    Free401Rec *r=&free401[tid];
    if(r->active) return 0;
    __sync_fetch_and_add(&r->seq,1);
    r->started=stTsc(); r->active=site;
    ++r->site[site].calls;
    __sync_fetch_and_add(&r->seq,1);
    return tid;
}
extern "C" void OdinFree401End(ULONG tid, ULONG rc)
{
    if(!tid || tid>=THRN_MAX) return;
    Free401Rec *r=&free401[tid];
    ULONG site=r->active;
    if(!site || site>=FREE401_SITES) return;
    unsigned long long now=stTsc(), start=r->started;
    ULONG ms=now>=start && stTscPerMs ? (ULONG)((now-start)/stTscPerMs) : 0;
    Free401Site *p=&r->site[site];
    __sync_fetch_and_add(&r->seq,1);
    r->active=0; r->started=0;
    ++p->done; if(rc) ++p->failed; p->totalMs+=ms;
    if(ms>=100) ++p->slow;
    p->lastRC=rc;
    ULONG old=p->maxMs;
    while(ms>old) {
        ULONG seen=__sync_val_compare_and_swap(&p->maxMs,old,ms);
        if(seen==old) break;
        old=seen;
    }
    __sync_fetch_and_add(&r->seq,1);
}
static void free401Dump(ULONG stamp, ULONG pid, ULONG tid)
{
    static ULONG prev[THRN_MAX][FREE401_SITES][5];
    Free401Rec *r=&free401[tid];
    ULONG seq=r->seq;
    __sync_synchronize();
    ULONG active=r->active;
    unsigned long long start=r->started, now=stTsc();
    __sync_synchronize();
    if(!(seq&1) && seq==r->seq && active && start && now>=start && stTscPerMs) {
        char b[160]; ULONG n=0; const char *q;
        for(q="FREE401-ACTIVE ms pid tid site elapsed ";*q;) b[n++]=*q++;
        ULONG a[]={stamp,pid,tid,active,(ULONG)((now-start)/stTscPerMs)};
        for(ULONG i=0;i<sizeof(a)/sizeof(a[0]);i++) crashHex(b,&n,a[i]);
        b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
    }
    for(ULONG site=1;site<FREE401_SITES;site++) {
        Free401Site *p=&r->site[site];
        ULONG val[]={p->calls,p->done,p->failed,p->totalMs,p->slow}, d[5];
        for(ULONG i=0;i<5;i++){ d[i]=val[i]-prev[tid][site][i]; prev[tid][site][i]=val[i]; }
        if(!d[0] && !d[1] && !d[2] && !d[3] && !d[4]) continue;
        ULONG maxMs=__sync_lock_test_and_set(&p->maxMs,0);
        char b[256]; ULONG n=0; const char *q;
        for(q="FREE401-SITE ms pid tid site calls done failed totalMs slow maxMs lastRC ";*q;) b[n++]=*q++;
        ULONG a[]={stamp,pid,tid,site,d[0],d[1],d[2],d[3],d[4],maxMs,p->lastRC};
        for(ULONG i=0;i<sizeof(a)/sizeof(a[0]);i++) crashHex(b,&n,a[i]);
        b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
    }
}
static void live387Module(ULONG stamp, ULONG pid, ULONG tid, ULONG addr)
{
    if(addr<0x10000UL) return;
    char name[48], b[256]; ULONG n=0, off=0, obj=0; HMODULE mod=0;
    memset(name,0,sizeof(name));
    ULONG rc=DosQueryModFromEIP(&mod,&obj,sizeof(name)-1,name,&off,(PVOID)addr);
    const char *q="MOD387 ms pid tid addr rc module object offset name ";
    while(*q) b[n++]=*q++;
    crashHex(b,&n,stamp); crashHex(b,&n,pid); crashHex(b,&n,tid);
    crashHex(b,&n,addr); crashHex(b,&n,rc); crashHex(b,&n,mod);
    crashHex(b,&n,obj); crashHex(b,&n,off);
    if(!rc) for(q=name;*q && n<sizeof(b)-3;) b[n++]=*q++;
    b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
}
static void live386Capture(ULONG stamp, ULONG pid, ULONG tid, int stack)
{
    CONTEXTRECORD ctx;
    ULONG v[5], words[16], count=0, mem[6]={0};
    int target=wait332Target(tid);
    ULONG rc=DosSuspendThread(tid);
    v[0]=rc; v[1]=v[2]=v[3]=v[4]=0;
    if(!rc) {
        memset(&ctx,0,sizeof(ctx));
        ctx.ContextFlags=CONTEXT_CONTROL | CONTEXT_INTEGER;
        v[1]=DosQueryThreadContext(tid,1,&ctx);
        if(!v[1]) {
            v[2]=ctx.ctx_RegEip; v[3]=ctx.ctx_RegEsp; v[4]=ctx.ctx_RegEbp;
            if(target) {
                Mem387Rec *r=&mem387[tid];
                mem[0]=r->calls; mem[1]=r->done; mem[2]=r->addr;
                mem[3]=r->size; mem[4]=r->flags; mem[5]=r->rc;
            }
            if(stack && v[3]>=0x10000UL && v[3]<=0xffffffbfUL) {
                ULONG bytes=sizeof(words), flags=0;
                if(DosQueryMem((PVOID)v[3],&bytes,&flags)==0 &&
                    (flags & PAG_READ) && (flags & PAG_COMMIT) && !(flags & PAG_GUARD)) {
                    count=bytes/sizeof(ULONG);
                    if(count>16) count=16;
                    for(ULONG i=0;i<count;i++) words[i]=((volatile ULONG *)v[3])[i];
                }
            }
        }
        rc=DosResumeThread(tid);
        live386Line(stamp,pid,tid,"LIVE386 resume ",&rc,1);
    }
    live386Line(stamp,pid,tid,"LIVE386 context suspendRC queryRC eip esp ebp ",v,5);
    if(count) live386Line(stamp,pid,tid,"LIVE386 rawstack ",words,count);
    if(target && !v[0] && !v[1] && !rc) {
        live386Line(stamp,pid,tid,"MEM387 calls done addr size flags lastRC ",mem,6);
        live387Module(stamp,pid,tid,v[2]);
        /* Native stack candidates only; not a verified call chain. */
        for(ULONG i=0;i<count;i++) if(words[i]>=0xA0000000UL) {
            int duplicate=words[i]==v[2];
            for(ULONG j=0;j<i;j++) if(words[j]==words[i]) duplicate=1;
            if(!duplicate) live387Module(stamp,pid,tid,words[i]);
        }
    }
}
/* 395: observe the renderer's native thread state and cumulative CPU counters
 * without suspending it. The optional existing live-context mode performs
 * at most two additional samples, without raw stack collection, after two
 * successive quiet statistics intervals. Zero completions alone is not a hang. */
struct Cpu395Prev { ULONG valid, slot, sys, usr, quiet, memDone, memQuiet; };
static Cpu395Prev cpu395Prev[THRN_MAX];
static char cpu395Buf[256 * 1024];
static void cpu395Dump(ULONG stamp, ULONG pid, TID self, int automatic)
{
    static ULONG extraSamples = 0;
    ULONG low = (ULONG)cpu395Buf, high = low + sizeof(cpu395Buf);
    PROFQSPTRREC *ptr = (PROFQSPTRREC *)cpu395Buf;
    PROFQSPREC *pr = NULL;
    ULONG rc = DosQuerySysState(0x01, 0, pid, 0, cpu395Buf, sizeof(cpu395Buf));
    if(!rc) {
        ULONG a = (ULONG)ptr->pProcRec;
        if(a < low || a > high - sizeof(PROFQSPREC)) rc = 0xffffffffUL;
        else {
            pr = ptr->pProcRec;
            ULONG t = (ULONG)pr->pThrdRec;
            ULONG bytes = (ULONG)pr->cTCB * sizeof(PROFQSTREC);
            if(pr->pid != (USHORT)pid || t < low || t > high ||
               bytes > high - t) rc = 0xffffffffUL;
        }
    }
    {
        char b[120]; ULONG n = 0; const char *q;
        for(q = "CPU395-QUERY ms pid rc "; *q;) b[n++] = *q++;
        crashHex(b,&n,stamp); crashHex(b,&n,pid); crashHex(b,&n,rc);
        b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
    }
    if(rc) {
        memset(cpu395Prev,0,sizeof(cpu395Prev));
        return;
    }
    for(ULONG tid=1; tid<THRN_MAX; ++tid) {
        Cpu395Prev *prev=&cpu395Prev[tid];
        if(!ui394Target(tid)) { prev->valid=0; prev->quiet=0; prev->memQuiet=0; continue; }
        PROFQSTREC *t=NULL;
        for(ULONG i=0; i<pr->cTCB; ++i)
            if(pr->pThrdRec[i].tid==tid) { t=&pr->pThrdRec[i]; break; }
        ULONG valid = t && prev->valid && prev->slot==t->slot;
        ULONG ds=valid ? t->systime-prev->sys : 0;
        ULONG du=valid ? t->usertime-prev->usr : 0;
        int renderer = !strcmp(g_thrName[tid],"Chrome_InProcRendererThread") ||
                       !strcmp(g_thrName[tid],"CrRendererMain");
        ULONG memDone=mem387[tid].done;
        ULONG memDelta=valid ? memDone-prev->memDone : 0;
        if(t) {
            prev->quiet = valid && !ui395Completed[tid] ? prev->quiet+1 : 0;
            prev->memQuiet = valid && !memDelta ? prev->memQuiet+1 : 0;
            prev->valid=1; prev->slot=t->slot;
            prev->sys=t->systime; prev->usr=t->usertime;
            prev->memDone=memDone;
        } else { prev->valid=0; prev->quiet=0; prev->memQuiet=0; }
        char b[300]; ULONG n=0; const char *q;
        for(q="CPU395-STATE ms pid tid present slot state sys user deltaValid dSys dUser completed quiet nativeMemCalls nativeMemDone name "; *q;) b[n++]=*q++;
        ULONG vals[]={stamp,pid,tid,t?1UL:0UL,t?(ULONG)t->slot:0UL,
                      t?(ULONG)t->state:0UL,t?t->systime:0UL,t?t->usertime:0UL,
                      valid,ds,du,ui395Completed[tid],prev->quiet,
                      mem387[tid].calls,mem387[tid].done};
        for(ULONG i=0;i<sizeof(vals)/sizeof(vals[0]);++i) crashHex(b,&n,vals[i]);
        for(q=g_thrName[tid];*q && n<sizeof(b)-3;) { char c=*q++; b[n++]=c==' '?'_':c; }
        b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
        /* 396: the renderer can be outside the monitored waits while its
         * DosSetMem counter advances. Track native completion deltas separately. */
        if(renderer || tid==1) {
            mem397Dump(stamp,pid,tid);
            anon398Dump(stamp,pid,tid);
            free401Dump(stamp,pid,tid);
            n=0;
            for(q="CPU396-DETAIL ms pid tid present sleepid priority memDeltaValid memDelta memQuiet lastMemFlags lastMemRC ";*q;) b[n++]=*q++;
            ULONG detail[]={stamp,pid,tid,t?1UL:0UL,t?t->sleepid:0UL,
                            t?t->priority:0UL,valid,memDelta,prev->memQuiet,
                            mem387[tid].flags,mem387[tid].rc};
            for(ULONG i=0;i<sizeof(detail)/sizeof(detail[0]);++i) crashHex(b,&n,detail[i]);
            b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
        }
        /* First sample when UI goes quiet; second when the native memory calls
         * also go quiet, or after a bounded additional observation period.
         * No raw stack capture. Explicit ODIN_LIVE386=0 disables this mode. */
        static ULONG lastSample=0;
        ULONG verify397=0xffffffffUL;
        int eligible397=renderer && t && tid!=self && prev->quiet>=2 &&
           extraSamples<2 &&
           (!extraSamples || (stamp-lastSample>=20000UL &&
                              (prev->memQuiet>=2 || prev->quiet>=10)));
        if(eligible397) {
            if(automatic) verify397=DosVerifyPidTid(pid,tid);
            n=0;
            for(q="CPU397-GATE ms pid tid auto verifyRC quiet samples ";*q;) b[n++]=*q++;
            ULONG gate[]={stamp,pid,tid,(ULONG)automatic,verify397,prev->quiet,extraSamples};
            for(ULONG i=0;i<sizeof(gate)/sizeof(gate[0]);i++) crashHex(b,&n,gate[i]);
            b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
        }
        if(eligible397 && automatic && verify397==0) {
            ++extraSamples; lastSample=stamp;
            n=0;
            for(q="CPU396-SAMPLE ms pid tid index ";*q;) b[n++]=*q++;
            crashHex(b,&n,stamp); crashHex(b,&n,pid);
            crashHex(b,&n,tid); crashHex(b,&n,extraSamples);
            b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
            live386Capture(stamp,pid,tid,0);
        }
    }
}
/* 423: correlate real CPU idle/busy/interrupt counters with native thread
 * scheduler snapshots, without suspending any threads or changing priorities.
 * DosPerfSysCall CMD_KI_RDCNT, ordinal 976 in DOSCALL1, returns 8 ULONGs per CPU.
 * Percentages are per mille, computed from deltas, not assumed clock units. */
typedef APIRET (APIENTRY *Perf423Proc)(ULONG,ULONG,ULONG,ULONG);
struct Perf423Cpu { ULONG v[8]; };
static unsigned long long perf423Value(const Perf423Cpu &p, ULONG i)
{
    return ((unsigned long long)p.v[i+1]<<32)|p.v[i];
}
/* 424: resolve against the actual OS/2 system module. A queried module
 * handle was rejected (rc 6) in 423, so acquire a loader reference first.
 * DOSCALLS is the internal module name used by native libraries; DOSCALL1
 * is the normal file/library alias. Keep the successful reference until exit. */
static Perf423Proc perf424Resolve(ULONG stamp, ULONG pid, ULONG *lastRC, int report)
{
    static const char *names[]={"DOSCALLS","DOSCALL1"};
    for(ULONG i=0;i<sizeof(names)/sizeof(names[0]);++i) {
        char error[256]={0}; HMODULE mod=0; PFN proc=NULL;
        ULONG loadRC=DosLoadModule(error,sizeof(error),(PSZ)names[i],&mod);
        ULONG ordRC=0xffffffffUL, nameRC=0xffffffffUL;
        if(!loadRC) {
            ordRC=DosQueryProcAddr(mod,976,NULL,&proc);
            if(ordRC || !proc) {
                proc=NULL;
                nameRC=DosQueryProcAddr(mod,0,(PSZ)"DosPerfSysCall",&proc);
                if(nameRC) proc=NULL;
            }
        }
        char b[256]; ULONG n=0; const char *q;
        for(q="SYS424-LOAD ms pid candidate loadRC handle ordRC nameRC resolved ";*q;) b[n++]=*q++;
        ULONG a[]={stamp,pid,i,loadRC,(ULONG)mod,ordRC,nameRC,proc?1UL:0UL};
        for(ULONG k=0;k<sizeof(a)/sizeof(a[0]);++k) crashHex(b,&n,a[k]);
        b[n++]=13; b[n++]=10; if(report) crashWrite(MEM_LOG,b,n);
        if(!loadRC && proc) { *lastRC=0; return (Perf423Proc)proc; }
        *lastRC=loadRC?loadRC:(nameRC?nameRC:(ordRC?ordRC:0xffffffffUL));
        if(!loadRC && mod) DosFreeModule(mod);
    }
    return NULL;
}
static void perf423System(ULONG stamp, ULONG pid, int report)
{
    static Perf423Proc fn=NULL;
    static ULONG cpus=0, init=0, valid=0, prevStamp=0;
    static Perf423Cpu prev[64], now[64];
    ULONG rc=0;
    if(!init) {
        init=1;
        ULONG infoRC=DosQuerySysInfo(26,26,&cpus,sizeof(cpus));
        rc=infoRC;
        if(!rc && (!cpus || cpus>64)) rc=0xffffffffUL;
        if(!rc) fn=perf424Resolve(stamp,pid,&rc,report);
        char b[128]; ULONG n=0; const char *q;
        for(q="SYS424-INIT ms pid infoRC resolveRC cpus ";*q;) b[n++]=*q++;
        crashHex(b,&n,stamp); crashHex(b,&n,pid); crashHex(b,&n,infoRC);
        crashHex(b,&n,rc); crashHex(b,&n,cpus);
        b[n++]=13; b[n++]=10; if(report) crashWrite(MEM_LOG,b,n);
    }
    if(!fn) return;
    memset(now,0,sizeof(now));
    rc=fn(0x63,(ULONG)now,0,0);
    if(!valid) {
        char b[120]; ULONG n=0; const char *q;
        for(q="SYS424-FIRST ms pid rc cpus ";*q;) b[n++]=*q++;
        crashHex(b,&n,stamp); crashHex(b,&n,pid); crashHex(b,&n,rc); crashHex(b,&n,cpus);
        b[n++]=13; b[n++]=10; if(report) crashWrite(MEM_LOG,b,n);
    }
    if(rc) {
        char b[100]; ULONG n=0; const char *q;
        for(q="SYS424-ERROR ms pid rc ";*q;) b[n++]=*q++;
        crashHex(b,&n,stamp); crashHex(b,&n,pid); crashHex(b,&n,rc);
        b[n++]=13; b[n++]=10; if(report) crashWrite(MEM_LOG,b,n);
        valid=0; idle425Pm=0; idle425MinPm=0; fn=NULL; return;
    }
    static char batch[8192]; ULONG used=0;
    ULONG idleSum425=0, idleMin425=1000, valid425=0;
    if(valid) for(ULONG c=0;c<cpus;++c) {
        unsigned long long d[4]; int ok=1;
        for(ULONG k=0;k<4;++k) {
            unsigned long long a=perf423Value(now[c],k*2), b=perf423Value(prev[c],k*2);
            if(a<b) ok=0;
            d[k]=a-b;
        }
        if(!d[0] || d[1]>d[0] || d[2]>d[0] || d[3]>d[0]) ok=0;
        ULONG v[3]={0,0,0};
        if(ok) {
            for(ULONG k=0;k<3;++k) v[k]=(ULONG)(1000.0*(double)d[k+1]/(double)d[0]);
            idleSum425+=v[0]; if(v[0]<idleMin425) idleMin425=v[0]; ++valid425;
        }
        char b[180]; ULONG n=0; const char *q;
        for(q="SYS424 ms pid cpu intervalMs valid idlePm busyPm intrPm ";*q;) b[n++]=*q++;
        ULONG a[]={stamp,pid,c,stamp-prevStamp,(ULONG)ok,v[0],v[1],v[2]};
        for(ULONG k=0;k<sizeof(a)/sizeof(a[0]);++k) crashHex(b,&n,a[k]);
        b[n++]=13; b[n++]=10;
        if(report) {
            if(used+n>sizeof(batch)) { crashWrite(MEM_LOG,batch,used); used=0; }
            memcpy(batch+used,b,n); used+=n;
        }
    }
    if(report && used) crashWrite(MEM_LOG,batch,used);
    if(latency430) { idle425Stamp=0; __sync_synchronize(); }
    if(valid && valid425==cpus && stamp-prevStamp<=5000UL) {
        idle425Pm=idleSum425/cpus; idle425MinPm=idleMin425;
    } else { idle425Pm=0; idle425MinPm=0; }
    __sync_synchronize();
    idle425Stamp=stamp;
    memcpy(prev,now,sizeof(prev)); prevStamp=stamp; valid=1;
}
/* 441: sample a currently live compositor at the same timestamp as its
 * THREAD423 CPU row, even after the initial WAIT433 sampling window ends.
 * Only the watcher writes logs. The producer's existing sequence protects
 * the complete wait snapshot; skip a racing snapshot, never stall the task.
 * active=0 means no registered nonzero Win32 wait, not "thread is running".
 * For multi waits object is the array address, not an event handle.
 * signal correlation applies only to a single HMTYPE_EVENTSEM (7). */
static void comp441Sample(ULONG stamp,ULONG pid,ULONG tid)
{
    if(!comp441Target(tid)) return;
    Wait332 *p=&wait332[tid]; ULONG seq=p->seq;
    if(seq&1) return;
    __sync_synchronize();
    ULONG active=p->active,kind=p->kind,object=p->object,count=p->count;
    ULONG type=p->type,requested=p->requested,caller=p->caller;
    unsigned long long start=p->start;
    __sync_synchronize();
    if(seq!=p->seq) return;
    ULONG elapsed=0,sender=0,age=0xffffffffUL;
    if(active) {
        unsigned long long now=stTsc();
        if(!start || !stTscPerMs || now<start ||
           (now-start)/stTscPerMs>0xffffffffULL) return;
        elapsed=(ULONG)((now-start)/stTscPerMs);
        if(kind<=2 && type==7)
            sender=wait332Signal(object,start,now,&age);
    } else kind=object=count=type=requested=caller=0;
    char b[384]; ULONG n=0;
    const char *q="WAIT441-COMP ms pid tid active kind object count type requestedMs elapsedMs sender signalAgeMs caller name ";
    while(*q) b[n++]=*q++;
    ULONG a[]={stamp,pid,tid,active,kind,object,count,type,requested,elapsed,sender,age,caller};
    for(ULONG i=0;i<sizeof(a)/sizeof(a[0]);++i) crashHex(b,&n,a[i]);
    for(q=g_thrName[tid];*q && n<sizeof(b)-3;) { char c=*q++; b[n++]=c==' '?'_':c; }
    b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
}
struct Perf423Thread { ULONG valid, slot, sys, usr; };
static Perf423Thread perf423Prev[THRN_MAX];
static void perf423Threads(ULONG stamp, ULONG pid)
{
    /* The existing 10 s CPU395 reader and this reader execute on the SAME
     * watcher thread. Share its validated query buffer, not its baselines. */
    static ULONG prevStamp=0;
    ULONG low=(ULONG)cpu395Buf, high=low+sizeof(cpu395Buf);
    ULONG rc=DosQuerySysState(0x01,0,pid,0,cpu395Buf,sizeof(cpu395Buf));
    PROFQSPREC *pr=NULL;
    if(!rc) {
        ULONG a=(ULONG)((PROFQSPTRREC*)cpu395Buf)->pProcRec;
        if(a<low || a>high-sizeof(PROFQSPREC)) rc=0xffffffffUL;
        else {
            pr=(PROFQSPREC*)a;
            ULONG t=(ULONG)pr->pThrdRec, cb=(ULONG)pr->cTCB*sizeof(PROFQSTREC);
            if(pr->pid!=(USHORT)pid || t<low || t>high || cb>high-t) rc=0xffffffffUL;
        }
    }
    if(rc) {
        memset(perf423Prev,0,sizeof(perf423Prev)); prevStamp=0;
        char b[100]; ULONG n=0; const char *q;
        for(q="THREAD423-ERROR ms pid rc ";*q;) b[n++]=*q++;
        crashHex(b,&n,stamp); crashHex(b,&n,pid); crashHex(b,&n,rc);
        b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n); return;
    }
    static UCHAR seen[THRN_MAX]; memset(seen,0,sizeof(seen));
    static char batch[8192]; ULONG used=0;
    for(ULONG i=0;i<pr->cTCB;++i) {
        PROFQSTREC *t=&pr->pThrdRec[i]; ULONG tid=t->tid;
        if(!tid || tid>=THRN_MAX) continue;
        const char *nm=g_thrName[tid];
        if(!task453 && !ui394Target(tid) && !(cpu443==2 &&
           (!strcmp(nm,"AudioThread") || !strcmp(nm,"AudioOutputDevice") ||
            !strcmp(nm,"NetworkService") || !strcmp(nm,"ThreadPoolServiceThread")))) continue;
        seen[tid]=1; Perf423Thread *p=&perf423Prev[tid];
        if(log378Level) comp441Sample(stamp,pid,tid);
        if(log378Level || cpu443==2) wait442Sample(stamp,pid,tid);
        ULONG valid=p->valid && p->slot==t->slot && t->systime>=p->sys && t->usertime>=p->usr;
        ULONG ds=valid?t->systime-p->sys:0, du=valid?t->usertime-p->usr:0;
        p->valid=1; p->slot=t->slot; p->sys=t->systime; p->usr=t->usertime;
        char b[256]; ULONG n=0; const char *q;
        for(q="THREAD423 ms pid tid intervalMs valid state priority sleepid dSys dUser name ";*q;) b[n++]=*q++;
        ULONG a[]={stamp,pid,tid,prevStamp?stamp-prevStamp:0,valid,t->state,t->priority,t->sleepid,ds,du};
        for(ULONG k=0;k<sizeof(a)/sizeof(a[0]);++k) crashHex(b,&n,a[k]);
        for(q=g_thrName[tid];*q && n<sizeof(b)-3;) { char c=*q++; b[n++]=c==' '?'_':c; }
        b[n++]=13; b[n++]=10;
        if(used+n>sizeof(batch)) { crashWrite(MEM_LOG,batch,used); used=0; }
        memcpy(batch+used,b,n); used+=n;
    }
    if(used) crashWrite(MEM_LOG,batch,used);
    for(ULONG tid=1;tid<THRN_MAX;++tid) if(!seen[tid]) perf423Prev[tid].valid=0;
    prevStamp=stamp;
}
/* Optional external phase marker: one ASCII digit, written by PERF424.CMD.
 * Do not touch the marker; its contents persist until the next test stage. */
static void perf424Phase(ULONG stamp, ULONG pid)
{
    static ULONG previous=0xffffffffUL;
    HFILE hf=0; ULONG action=0, got=0, phase=0;
    char c=0;
    ULONG rc=DosOpen((PSZ)"C:\\VAR\\TEMP\\ODINPERF424.MRK",&hf,&action,0,0,
               OPEN_ACTION_OPEN_IF_EXISTS,OPEN_ACCESS_READONLY|OPEN_SHARE_DENYNONE,NULL);
    if(!rc) {
        if(!DosRead(hf,&c,1,&got) && got==1 && c>='1' && c<='4') phase=(ULONG)(c-'0');
        DosClose(hf);
        if(!got) return; /* possible concurrent rewrite: try next time */
    } else if(rc!=2 && rc!=3) return; /* sharing or I/O error is not a phase change */
    if(phase==previous) return;
    previous=phase;
    char b[120]; ULONG n=0; const char *q;
    for(q="PHASE424 ms pid phase ";*q;) b[n++]=*q++;
    crashHex(b,&n,stamp); crashHex(b,&n,pid); crashHex(b,&n,phase);
    b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
}
static void perf423Sample(ULONG stamp, ULONG pid)
{
    /* Only the browser process supplies the system-wide CPU counters. */
    int chrome=0;
    for(ULONG tid=1;tid<THRN_MAX;++tid)
        if(g_thrName[tid][0] && (ui394Target(tid) || !strncmp(g_thrName[tid],"Cr",2))) { chrome=1; break; }
    if(!chrome) return;
    if(!strcmp(g_thrName[1],"CrBrowserMain")) {
        perf424Phase(stamp,pid);
        if(!latency430 && !cpu443) perf423System(stamp,pid,1);
    }
    perf423Threads(stamp,pid);
}
/* 400: explicit user-requested snapshot of this process only. No raw stack.
 * A separate marker works even if the automatic live386 option is disabled. */
static void live400Manual(ULONG stamp, ULONG pid, TID self)
{
    ULONG n=0, matched=0, taken=0;
    char b[180]; const char *q;
    for(q="CPU400-MANUAL begin ms pid ";*q;) b[n++]=*q++;
    crashHex(b,&n,stamp); crashHex(b,&n,pid);
    b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
    for(ULONG tid=1;tid<THRN_MAX && matched<4;tid++) {
        if(tid==self || (tid!=1 &&
           strcmp(g_thrName[tid],"Chrome_InProcRendererThread") &&
           strcmp(g_thrName[tid],"CrRendererMain"))) continue;
        ++matched;
        ULONG verify=DosVerifyPidTid(pid,tid);
        n=0;
        for(q="CPU400-MANUAL target ms pid tid verifyRC name ";*q;) b[n++]=*q++;
        crashHex(b,&n,stamp); crashHex(b,&n,pid);
        crashHex(b,&n,tid); crashHex(b,&n,verify);
        for(q=g_thrName[tid];*q && n<sizeof(b)-3;) { char c=*q++; b[n++]=c==' '?'_':c; }
        b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
        if(verify) continue;
        ++taken;
        free401Dump(stamp,pid,tid);
        live386Capture(stamp,pid,tid,1);
    }
    n=0;
    for(q="CPU400-MANUAL end ms pid matched sampled ";*q;) b[n++]=*q++;
    crashHex(b,&n,stamp); crashHex(b,&n,pid);
    crashHex(b,&n,matched); crashHex(b,&n,taken);
    b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
}
static void live386Poll(ULONG stamp, ULONG pid, TID self, int manual, int automatic)
{
    static ULONG lastAuto=0, autoCount=0;
    ULONG count=0;
    if(manual) {
        /* Named threads and main first; then unnamed threads. Limit work per marker. */
        for(int pass=0;pass<2;pass++)
            for(ULONG tid=1;tid<THRN_MAX && count<128;tid++) {
                if(tid==self || ((tid==1 || g_thrName[tid][0]) ? 0 : 1)!=pass) continue;
                if(DosVerifyPidTid(pid,tid)!=0) continue;
                live386Capture(stamp,pid,tid,1); count++;
            }
        live386Line(stamp,pid,0,"LIVE386 manual-end ",&count,1);
        return;
    }
    if(!automatic || !stTscPerMs || autoCount>=3 ||
        (autoCount && stamp-lastAuto<60000UL)) return;
    for(ULONG tid=1;tid<THRN_MAX;tid++) {
        if(tid==self || strncmp(g_thrName[tid],"Chrome_InProcRendererThread",27)) continue;
        Wait332 *p=&wait332[tid];
        ULONG seq=p->seq;
        if((seq&1) || !p->active) continue;
        __sync_synchronize();
        unsigned long long start=p->start, now=stTsc();
        __sync_synchronize();
        if(seq!=p->seq || !start || now<start || (now-start)/stTscPerMs<15000ULL) continue;
        if(DosVerifyPidTid(pid,tid)!=0) continue;
        lastAuto=stamp; autoCount++;
        live386Capture(stamp,pid,tid,1);
        break;
    }
}

/* 440: progress of marked small SyncSocket operations, including cases
 * where normal chrome.log tracing was disabled or exhausted its 64 samples.
 * Per-native-thread single writer and nonblocking odd/even snapshot.
 * No payload, no timestamps or file I/O in the measured read/write path.
 * The watcher's pendingMs is a LOWER BOUND (time since first observation
 * of the same in-flight operation), not the true blocking duration. */
struct Pipe440Rec {
    volatile ULONG seq,active,handle,requested,reads,writes,shorts,errors,lastRC,lastDone;
};
static Pipe440Rec pipe440[THRN_MAX];
static volatile LONG pipe440Enabled=1;
extern "C" ULONG OdinPipe440Begin(ULONG handle,ULONG size,ULONG writing)
{
    if((!log378Level && cpu443!=2) || !perf423 || !pipe440Enabled) return 0;
    ULONG tid=OdinCurrentTid();
    if(!tid || tid>=THRN_MAX) return 0;
    if(!log378Level && strcmp(g_thrName[tid],"AudioOutputDevice")) return 0;
    Pipe440Rec *p=&pipe440[tid];
    /* DosRead/DosWrite do not call the application. If a thread ID is
     * recycled, overwrite the old active record rather than lose telemetry. */
    __sync_fetch_and_add(&p->seq,1);
    p->handle=handle; p->requested=size; p->active=writing?2:1;
    __sync_fetch_and_add(&p->seq,1);
    return tid;
}
extern "C" void OdinPipe440End(ULONG token,ULONG rc,ULONG done)
{
    if(!token || token>=THRN_MAX) return;
    Pipe440Rec *p=&pipe440[token];
    __sync_fetch_and_add(&p->seq,1);
    if(p->active==1) p->reads++;
    else if(p->active==2) p->writes++;
    if(rc) p->errors++;
    if(done!=p->requested) p->shorts++;
    p->lastRC=rc; p->lastDone=done; p->active=0;
    __sync_fetch_and_add(&p->seq,1);
}
/* Called from the existing 2s watch tick, not from either pipe endpoint.
 * Completed counts are cumulative per TID. Inactive unchanged rows are
 * suppressed. An outstanding read/write is repeated so it can be timed. */
static BOOL pipe440Dump(ULONG stamp,ULONG pid)
{
    if(!pipe440Enabled) return FALSE;
    static ULONG previous[THRN_MAX],since[THRN_MAX];
    BOOL seen=FALSE;
    for(ULONG tid=1;tid<THRN_MAX;++tid) {
        Pipe440Rec *p=&pipe440[tid]; ULONG seq=p->seq;
        if(!seq || (seq&1)) continue;
        __sync_synchronize();
        ULONG active=p->active,handle=p->handle,req=p->requested;
        ULONG reads=p->reads,writes=p->writes,shorts=p->shorts,errors=p->errors,rc=p->lastRC,done=p->lastDone;
        __sync_synchronize();
        if(seq!=p->seq) continue;
        seen=TRUE;
        BOOL changed=(seq!=previous[tid]);
        if(changed) { previous[tid]=seq; since[tid]=stamp; }
        if(!active && !changed) continue;
        ULONG age=active?stamp-since[tid]:0;
        char b[320]; ULONG n=0;
        const char *q="PIPE440 ms pid tid handle active request reads writes short errors lastRC lastDone pendingMinMs name ";
        while(*q) b[n++]=*q++;
        ULONG values[]={stamp,pid,tid,handle,active,req,reads,writes,shorts,errors,rc,done,age};
        for(ULONG i=0;i<sizeof(values)/sizeof(values[0]);++i) crashHex(b,&n,values[i]);
        for(q=g_thrName[tid];*q && n<sizeof(b)-3;) { char c=*q++; b[n++]=c==' '?'_':c; }
        b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
    }
    return seen;
}
/* IOCP444: bounded observer; samples on the existing watchdog only.
 * A nonempty stable head across samples is evidence of queued work.
 * Clock subtraction for age at dequeue uses the same Win32 tick source.
 * pendingMin uses only native watcher timestamps and is a lower bound. */
static void iocp444Dump(ULONG stamp,ULONG pid)
{
    enum { CAP=32 };
    static Iocp444Stats rows[CAP];
    struct Head444 { ULONG serial,head,first; };
    static Head444 prev[CAP], next[CAP];
    static ULONG previousCount=0, misses=0;
    ULONG more=0,n=OdinIocp444Snapshot(rows,CAP,&more);
    if(n==0xffffffffUL) { ++misses; return; }
    if(!n) { previousCount=0; return; }
    static char batch[8192]; ULONG used=0;
    for(ULONG i=0;i<n;++i) {
        Iocp444Stats *a=&rows[i];
        ULONG first=stamp;
        if(a->headSeq) for(ULONG j=0;j<previousCount;++j) {
            if(prev[j].serial==a->serial && prev[j].head==a->headSeq) {
                first=prev[j].first; break;
            }
        }
        next[i].serial=a->serial; next[i].head=a->headSeq; next[i].first=first;
        char b[720]; ULONG k=0;
        const char *q="IOCP444 ms pid portId handle users depth peakDepth headSeq pendingMinMs posts fileCompletions dequeues failedIO signalFail timeouts timeoutQueued emptyWake waitErrors ageSumMs ageMaxMs ageLastMs age0to1 age2to15 age16to63 age64to249 age250plus publishMaxMs waitSuccessMaxMs waitTimeoutMaxMs consumerTid producerTid observerMiss more consumerName ";
        while(*q) b[k++]=*q++;
        ULONG v[]={stamp,pid,a->serial,a->handle,a->users,a->depth,a->peakDepth,a->headSeq,
          a->headSeq?stamp-first:0,a->posts,a->files,a->dequeues,a->failedIO,a->signalFail,
          a->timeouts,a->timeoutQueued,a->emptyWake,a->waitErrors,a->ageSum,a->ageMax,a->ageLast,
          a->age0to1,a->age2to15,a->age16to63,a->age64to249,a->age250plus,a->publishMax,
          a->waitSuccessMax,a->waitTimeoutMax,a->consumerTid,a->producerTid,misses,more};
        for(ULONG j=0;j<sizeof(v)/sizeof(v[0]);++j) crashHex(b,&k,v[j]);
        const char *nm=(a->consumerTid && a->consumerTid<THRN_MAX)?g_thrName[a->consumerTid]:"";
        if(!*nm) nm="-";
        for(q=nm;*q && k<sizeof(b)-3;) { char c=*q++; b[k++]=c==' '?'_':c; }
        b[k++]=13; b[k++]=10;
        if(used+k>sizeof(batch)) { crashWrite(MEM_LOG,batch,used); used=0; }
        memcpy(batch+used,b,k); used+=k;
    }
    if(used) crashWrite(MEM_LOG,batch,used);
    memcpy(prev,next,n*sizeof(Head444)); previousCount=n;
}
/* start of a timed wait / sleep: returns a stamp (0 = not measured) */
extern "C" unsigned long long OdinStWaitBegin(unsigned long ms)
{
    if(ms == 0 || ms > 50 || stTscPerMs == 0) return 0;
    return stTsc();
}
/* end: kind 0 wait (timedOut says if it timed out), 1 sleep */
extern "C" void OdinStWaitEnd(unsigned long long t0, unsigned long ms, int kind, int timedOut)
{
    unsigned long long us;
    if(!t0 || !stTscPerMs) return;
    unsigned long long end=stTsc();
    if(end<t0 || (end-t0)/stTscPerMs>60000ULL) return;
    us = (end - t0) * 1000 / stTscPerMs;
    if(diag448 && (kind || timedOut)) record448(OdinCurrentTid(),kind,ms,(ULONG)us);
    if(perf423 && (kind || timedOut))
        short423Record(OdinCurrentTid(),kind,ms,(ULONG)us);
    if(kind) {
        __sync_fetch_and_add(&g_stSleep, 1);
        if(us > ms * 1000ULL) __sync_fetch_and_add(&g_stSleepOvUs, (ULONG)(us - ms * 1000ULL));
        return;
    }
    __sync_fetch_and_add(&g_stWait, 1);
    if(timedOut) {
        PTIB ptib; PPIB ppib;
        ULONG tid;
        DosGetInfoBlocks(&ptib, &ppib);
        tid = ptib->tib_ptib2->tib2_ultid;
        if(tid < STT_MAX) {
            __sync_fetch_and_add(&g_stTidN[tid], 1);
            __sync_fetch_and_add(&g_stTidMs[tid], ms);
        }
        __sync_fetch_and_add(&g_stWaitTo, 1);
        if(us > ms * 1000ULL) __sync_fetch_and_add(&g_stWaitOvUs, (ULONG)(us - ms * 1000ULL));
    }
}
/*
 * Patch 317: short timed waits with the high resolution timer (TIMER0.SYS).
 * OS/2 rounds every timed wait up to its clock tick (31.25 ms): Chromium's renderer
 * waits ~7 ms for its next task about 30 times a second and got ~30 ms each time
 * (frames, animations and JavaScript timers ran at a quarter of their speed).
 * A wait of 1..30 ms now checks its object, then blocks 1 ms in TIMER0$, until the
 * object is signalled or the time is up. Only with ODIN_HRT=1 (patch 318).
 */
static HFILE hrtFile = 0;
static int   hrtState = 0;           /* 0 not tried, 1 ok, -1 not available */
static volatile LONG hrtLock = 0;

static int hrtOpen(void)
{
    if(hrtState) return hrtState;
    if(!stTscPerMs) return -1;          /* not calibrated yet: try again later */
    for(int i558=0; __sync_lock_test_and_set(&hrtLock, 1); ++i558) DosSleep(i558<4 ? 0 : 1);     /* 558 */
    if(!hrtState) {
        const char *e = getenv("ODIN_HRT");
        ULONG action = 0, res = 1, len = sizeof(res);
        hrtState = -1;
        /* patch 318: only with ODIN_HRT=1. In the VM the 1 ms TIMER0 resolution
         * upset the whole system (clock ran wild, keyboard repeated, PM stalled). */
        if((e && *e == '1') &&
           DosOpen((PSZ)"TIMER0$ ", &hrtFile, &action, 0, 0, OPEN_ACTION_OPEN_IF_EXISTS,
                   OPEN_SHARE_DENYNONE | OPEN_ACCESS_READWRITE, NULL) == 0) {
            DosDevIOCtl(hrtFile, 0x80, 0x02, &res, sizeof(res), &len, NULL, 0, NULL);
            hrtState = 1;
        }
    }
    __sync_lock_release(&hrtLock);
    return hrtState;
}

/* 582: for about 5 seconds, just when a video started, TIMER0$ came back at once (10 to 40 us) to
 * all threads and reported success: Sleep(1) became an endless loop, 70000 calls of one thread,
 * all CPUs busy. A block that ends before 0.1 ms is repeated; after the third time the thread
 * really sleeps. */
static volatile ULONG hrtCalls582 = 0, hrtFast582 = 0, hrtSlept582 = 0;
static int hrtBlock(unsigned long ms)
{
    __sync_fetch_and_add(&hrtCalls582, 1);
    for(int i = 0; i < 3; i++) {
        ULONG arg = ms, len = sizeof(arg);
        unsigned long long t0 = stTsc(), t1;
        if(DosDevIOCtl(hrtFile, 0x80, 0x05, &arg, sizeof(arg), &len, NULL, 0, NULL) != 0) return 0;
        t1 = stTsc();
        if(t1 < t0 || t1 - t0 >= stTscPerMs / 10) return 1;
        __sync_fetch_and_add(&hrtFast582, 1);
    }
    __sync_fetch_and_add(&hrtSlept582, 1);
    DosSleep(1);
    return 1;
}

/* Wait up to ms (1..30): poll(ctx) != 0 ends the wait (object signalled).
 * Returns 1 = ended by poll, 0 = timed out, -1 = not handled (use the normal wait). */
static int spinWait(unsigned long ms, int (*poll)(void *), void *ctx);   /* below */
/* 425: an A/B experiment for 1..12 ms waits and Sleep(1), with a hard
 * per-thread 60 ms/second reservation plus observed wall time accounting.
 * No global timer changes; no elevated priorities; no new native handles.
 * Poll at most ~4x/ms and yield at least once per ms. Unhandled requests
 * fall through to the existing native wait implementation. */
struct Lat425 { ULONG window, used; volatile ULONG count, signaled, timeout,
                 slept, gate, budget, aborts, actualMs; };
static Lat425 lat425[THRN_MAX];
static int lat425Target(ULONG tid)
{
    if(!tid || tid>=THRN_MAX) return 0;
    const char *n=g_thrName[tid];
    return (tid==1 && !strcmp(n,"CrBrowserMain")) ||
           !strcmp(n,"Chrome_InProcRendererThread") || !strcmp(n,"CrRendererMain") ||
           !strcmp(n,"Compositor") ||
           (latency441 && !strcmp(n,"VideoFrameCompositor")) ||
           (latency427 && (!strcmp(n,"Chrome_IOThread") ||
                           !strcmp(n,"VizCompositorThread")));
}
/* 427: Allow more short waits only when measured host/guest CPU slack
 * is available, and include the particularly delayed browser IO thread.
 * This is a per-thread wall-time ceiling, not a new global timer. */
static ULONG lat427Budget(ULONG idle,ULONG minIdle,BOOL enabled)
{
    if(!enabled) return idle>=650 && minIdle>=300 ? 60 : 0;
    if(idle<550 || minIdle<250) return 0;
    if(idle>=750 && minIdle>=450) return 120;
    if(idle>=650 && minIdle>=300) return 100;
    return 80;
}
/* 451: fixed 128 ms windows. Default 32 ms. Optional 48/64 ms when
 * the last system sample reports slack, including the busiest core.
 * Fixed windows. A stale contender cannot roll back the current window.
 * Reserve the entire timeout up front. Optional 450 credit on an early signal. */
static int fast449=0;
static volatile ULONG window449=0, admitted449=0, denied449=0, charged449=0;
static int adaptive451=0;
/* 452: increase only the shared allowance when all cores have substantial
 * slack. Keep the existing process restriction, deadlines and fallback. */
static int boost452=0;
static volatile ULONG cap80_452=0, cap96_452=0;
static volatile ULONG up451=0, render451=0, miss451=0;
static ULONG limit451(ULONG idle,ULONG least)
{
    if(!adaptive451) return 32;
    if(boost452 && idle>=880 && least>=750) return 96;
    if(boost452 && idle>=850 && least>=600) return 80;
    if(idle>=850 && least>=550) return 64;
    if(idle>=750 && least>=400) return 48;
    return 32;
}
static int reserve449(ULONG stamp,ULONG ms,ULONG cap=32)
{
    ULONG base=stamp & ~127UL;
    for(int tries=0; tries<4; ++tries) {
        ULONG old=window449, used=old & 127UL;
        if((old & ~127UL)!=base) {
            if(old && (ULONG)(base-(old & ~127UL))>0x7fffffffUL) return 0;
            used=0;
        }
        if(used>=cap || ms>cap-used) return 0;
        if(__sync_bool_compare_and_swap(&window449,old,base|(used+ms))) return 1;
    }
    return 0;
}
/* Credit unused whole milliseconds only to the original window.
 * Keep at least one ms per admission. Never block on a contested reservation. */
static int credit450=0;
static volatile ULONG early450=0, returned450=0, skipped450=0;
static ULONG refund450(ULONG stamp,ULONG ms,ULONG elapsed)
{
    if(!elapsed) elapsed=1;
    if(elapsed>=ms) return 0;
    ULONG amount=ms-elapsed;
    for(int k=0;k<4;++k) {
        ULONG old=window449;
        if((old & ~127UL)!=(stamp & ~127UL) || (old & 127UL)<ms) break;
        if(__sync_bool_compare_and_swap(&window449,old,old-amount)) return amount;
    }
    return 0;
}
static int target449(ULONG tid,ULONG ms)
{
    if(!fast449 || !tid || tid>=THRN_MAX || !ms || ms>20) return 0;
    const char *nm=g_thrName[tid];
    if(!strcmp(nm,"DedicatedWorker thread") || !strcmp(nm,"DedicatedWorker_thread")) return 1;
    return ms>12 && (!strcmp(nm,"CrBrowserMain") || !strcmp(nm,"Chrome_InProcRendererThread") ||
                     !strcmp(nm,"CrRendererMain") || !strcmp(nm,"Compositor") ||
                     !strcmp(nm,"VizCompositorThread"));
}
static int lat425Try(ULONG ms, int (*poll)(void *), void *ctx)
{
    if(!latency425 || !stTscPerMs || !ms || ms>(fast449?20UL:12UL) || (!poll && ms!=1)) return -1;
    ULONG tid=OdinCurrentTid();
    int extra449=poll && target449(tid,ms);
    if(!extra449 && (ms>12 || !lat425Target(tid))) return -1;
    Lat425 *p=&lat425[tid]; ULONG stamp=0;
    if(DosQuerySysInfo(QSV_MS_COUNT,QSV_MS_COUNT,&stamp,sizeof(stamp))) return -1;
    ULONG ts=idle425Stamp; __sync_synchronize();
    ULONG idle451=idle425Pm, least451=idle425MinPm;
    ULONG budget=lat427Budget(idle451,least451,latency427);
    ULONG cap451=limit451(idle451,least451);
    if(!fast449 || !latency430 || stamp-ts>3000UL || strcmp(g_thrName[1],"CrBrowserMain")) cap451=32;
    /* Standalone renderer processes share the same CPUs. Keep a smaller
     * per-thread allowance there rather than multiplying the browser budget. */
    if(latency430 && strcmp(g_thrName[1],"CrBrowserMain") && budget>40) budget=40;
    if(!ts || stamp-ts>(latency430 ? 3000UL : 5000UL) || !budget ||
       (latency430 && ts!=idle425Stamp)) {
        __sync_fetch_and_add(&p->gate,1); return -1;
    }
    int spill451=0;
    if(!extra449) {
        if(!p->window || stamp-p->window>=1000UL) { p->window=stamp; p->used=0; }
        if(p->used>=budget || ms>budget-p->used) {
            __sync_fetch_and_add(&p->budget,1);
            /* Only exhausted renderer waits can borrow the shared allowance.
             * Never extend Sleep or a wait on an unrelated worker. */
            if(cap451<=32 || !poll || ms>12 ||
               (strcmp(g_thrName[tid],"Chrome_InProcRendererThread") &&
                strcmp(g_thrName[tid],"CrRendererMain"))) return -1;
            extra449=spill451=1;
        }
    }
    if(extra449) {
        if(!reserve449(stamp,ms,cap451)) {
            if(spill451) __sync_fetch_and_add(&miss451,1);
            __sync_fetch_and_add(&denied449,1); return -1;
        }
        if(spill451) __sync_fetch_and_add(&render451,1);
        if(cap451>32) __sync_fetch_and_add(&up451,1);
        if(cap451==80) __sync_fetch_and_add(&cap80_452,1);
        if(cap451==96) __sync_fetch_and_add(&cap96_452,1);
        __sync_fetch_and_add(&admitted449,1);
        __sync_fetch_and_add(&charged449,ms);
    }
    unsigned long long rate=stTscPerMs, start=stTsc(), end=start+rate*ms;
    unsigned long long nextPoll=start, nextYield=start, prev=start, t=start;
    ULONG loops=0; int result=-1;
    __sync_fetch_and_add(&p->count,1);
    /* Even if the TSC is unreliable, leave a finite upper bound on this loop. */
    for(;loops<2000000UL;++loops) {
        t=stTsc();
        if(t<prev) break;
        prev=t;
        if(t>=nextPoll || t>=end) {
            if(poll && poll(ctx)) { result=1; break; }
            if(t>=end) { result=0; break; }
            nextPoll=t+(rate/4 ? rate/4 : 1);
        }
        if(t>=nextYield) {
            nextYield=t+rate;
            DosSleep(0);
        } else __asm__ __volatile__("pause");
    }
    ULONG elapsed=ms;
    if(t>=start && (t-start)/rate<1000ULL)
       elapsed=(ULONG)((t-start+rate-1)/rate);
    if(extra449 && result==1) {
        /* Sample AFTER the poll, which may have been preempted. */
        unsigned long long finished=stTsc();
        if(finished>=t && finished>=start && finished<end) {
            ULONG spent=(ULONG)((finished-start+rate-1)/rate);
            if(!spent) spent=1;
            if(spent<ms) {
                __sync_fetch_and_add(&early450,1);
                if(credit450) {
                    ULONG credit=refund450(stamp,ms,spent);
                    if(credit) __sync_fetch_and_add(&returned450,credit);
                    else __sync_fetch_and_add(&skipped450,1);
                }
            }
        }
    }
    if(elapsed<ms) elapsed=ms; /* preserve legacy LAT425 accounting */
    if(!extra449) p->used+=elapsed;
    __sync_fetch_and_add(&p->actualMs,elapsed);
    if(result<0) __sync_fetch_and_add(&p->aborts,1);
    else if(!poll) __sync_fetch_and_add(&p->slept,1);
    else if(result) __sync_fetch_and_add(&p->signaled,1);
    else __sync_fetch_and_add(&p->timeout,1);
    return result;
}
static void lat425Dump(ULONG stamp, ULONG pid)
{
    for(ULONG tid=1;tid<THRN_MAX;++tid) {
        Lat425 *p=&lat425[tid]; ULONG v[]={__sync_lock_test_and_set(&p->count,0),
         __sync_lock_test_and_set(&p->signaled,0),__sync_lock_test_and_set(&p->timeout,0),
         __sync_lock_test_and_set(&p->slept,0),__sync_lock_test_and_set(&p->gate,0),
         __sync_lock_test_and_set(&p->budget,0),__sync_lock_test_and_set(&p->aborts,0),
         __sync_lock_test_and_set(&p->actualMs,0)};
        if(!(v[0]||v[4]||v[5])) continue;
        char b[280]; ULONG n=0; const char *q;
        for(q="LAT425 ms pid tid tried signal timeout sleep gate budget abort chargedMs idlePm minIdlePm name ";*q;) b[n++]=*q++;
        crashHex(b,&n,stamp); crashHex(b,&n,pid); crashHex(b,&n,tid);
        for(ULONG i=0;i<sizeof(v)/sizeof(v[0]);++i) crashHex(b,&n,v[i]);
        crashHex(b,&n,idle425Pm); crashHex(b,&n,idle425MinPm);
        for(q=g_thrName[tid];*q && n<sizeof(b)-3;) { char c=*q++; b[n++]=c==' '?'_':c; }
        b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
    }
}
extern "C" int OdinHrtWait(unsigned long ms, int (*poll)(void *), void *ctx)
{
    unsigned long long end;
    if(ms == 0 || ms > 30 || hrtOpen() != 1) {
        int fast=lat425Try(ms,poll,ctx);
        if(fast>=0) return fast;
        return spinWait(ms,poll,ctx);
    }
    end = stTsc() + ms * stTscPerMs;
    for(;;) {
        if(poll(ctx)) return 1;
        if((long long)(end - stTsc()) <= 0) return 0;
        if(!hrtBlock(1)) return poll(ctx) ? 1 : (DosSleep(1), 0);
    }
}

/*
 * Patch 319: short timed waits (1..16 ms) without TIMER0. OS/2 ends a timed wait only at
 * its 31.25 ms clock tick: Chromium's renderer asks for ~7 ms about 30 times a second and
 * got ~30 ms. Such a wait now checks its object every ~25 us (yielding the CPU in between)
 * until it is signalled or the time is up. Only the waiting thread is affected, nothing in
 * the system is changed. Each thread may spend at most 150 ms per second like this (when
 * idle the renderer keeps asking); beyond that, and for longer waits, the normal wait is
 * used. Only with ODIN_SPIN=1 (patch 320).
 */
#define SPIN_MAXTID   1024
#define SPIN_BUDGETUS 150000
static ULONG spinWin[SPIN_MAXTID], spinUsed[SPIN_MAXTID];
static int   spinState = 0;               /* 0 unknown, 1 on, -1 off */

static int spinWait(unsigned long ms, int (*poll)(void *), void *ctx)
{
    PTIB ptib; PPIB ppib;
    ULONG tid, now = 0;
    unsigned long long t0, end, nextPoll, us;
    int r = 0;

    if(spinState == 0) {
        /* patch 320: only with ODIN_SPIN=1. In the VM the spinning thread took the
         * CPU from lower priority threads (XCenter clock skipped, host audio dropped)
         * and the browser did not feel smoother. */
        const char *e = getenv("ODIN_SPIN");
        spinState = (e && *e == '1') ? 1 : -1;
    }
    if(spinState < 0 || ms == 0 || ms > 16 || !stTscPerMs) return -1;
    DosGetInfoBlocks(&ptib, &ppib);
    tid = ptib->tib_ptib2->tib2_ultid;
    if(tid >= SPIN_MAXTID) return -1;
    DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &now, sizeof(now));
    if(now - spinWin[tid] >= 1000) { spinWin[tid] = now; spinUsed[tid] = 0; }
    if(spinUsed[tid] + ms * 1000 > SPIN_BUDGETUS) return -1;

    t0  = stTsc();
    end = t0 + ms * stTscPerMs;
    for(;;) {
        if(poll(ctx)) { r = 1; break; }
        if((long long)(end - stTsc()) <= 0) { r = 0; break; }
        DosSleep(0);                                  /* let other threads run */
        nextPoll = stTsc() + stTscPerMs / 40;         /* ~25 us */
        while((long long)(nextPoll - stTsc()) > 0 && (long long)(end - stTsc()) > 0)
            __asm__ __volatile__("pause");
    }
    us = (stTsc() - t0) * 1000 / stTscPerMs;
    spinUsed[tid] += (ULONG)us;
    return r;
}

/* Sleep 1..30 ms precisely; 0 = not handled */
extern "C" int OdinHrtSleep(unsigned long ms)
{
    if(ms == 0 || ms > 30 || hrtOpen() != 1)
        return lat425Try(ms,NULL,NULL)>=0 ? 1 : 0;
    return hrtBlock(ms);
}

static void stCalibrate(void)
{
    ULONG a = 0, b = 0;
    unsigned long long t0, t1;
    DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &a, sizeof(a));
    do DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &b, sizeof(b)); while(b == a);
    t0 = stTsc(); a = b;
    DosSleep(200);
    DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &b, sizeof(b));
    t1 = stTsc();
    if(b > a) stTscPerMs = (t1 - t0) / (b - a);
}
extern "C" unsigned long OdinLowMemAdjust(unsigned long maxpr, unsigned long maxsh,
                                          unsigned long avail, unsigned long *load)
{
    static int off = -1;
    int lvl;
    g_gmsCalls++;
    if(off < 0) {
        unsigned short sel = RestoreOS2FS();     /* called from Win32 threads */
        off = getenv("ODIN_NOWATCH") ? 1 : 0;
        SetFS(sel);
    }
    if(off) return avail;
    lvl = lowMemLevel(maxpr, maxsh);
    if(lvl == 2) {
        if(avail > 100 * 1024 * 1024) avail = 100 * 1024 * 1024;
        if(*load < 97) *load = 97;
    } else if(lvl == 1) {
        if(avail > 700 * 1024 * 1024) avail = 700 * 1024 * 1024;
        if(*load < 90) *load = 90;
    }
    return avail;
}

static ULONG memThreadCount(void)
{
    PTIB ptib;
    PPIB ppib;
    ULONG tid, n = 0;
    DosGetInfoBlocks(&ptib, &ppib);
    for(tid = 1; tid <= 1024; tid++)
        if(DosVerifyPidTid(ppib->pib_ulpid, tid) == 0) n++;
    return n;
}

extern "C" ULONG OdinProc437Stats(ULONG *out);
extern "C" void OdinProc437Configure(ULONG enabled);
static void proc437Dump(ULONG ms, ULONG pid)
{
    ULONG v[10]; ULONG enabled=OdinProc437Stats(v);
    char row[320]; ULONG n=0; const char *q;
    for(q="PROC437 ms pid enabled attempts found notFound traceSelected plainSamples plainMs plainMax traceSamples traceMs traceMax ";*q;) row[n++]=*q++;
    crashHex(row,&n,ms); crashHex(row,&n,pid); crashHex(row,&n,enabled);
    for(ULONG i=0;i<10;++i) crashHex(row,&n,v[i]);
    row[n++]=13; row[n++]=10; crashWrite(MEM_LOG,row,n);
}
extern "C" ULONG OdinLoader436Stats(ULONG *out);
extern "C" void OdinLoader436Configure(ULONG enabled);
static void loader436Dump(ULONG ms, ULONG pid)
{
    ULONG v[18]; ULONG enabled=OdinLoader436Stats(v);
    for(ULONG module=0;module<2;++module) {
        char row[320]; ULONG n=0; const char *q;
        for(q="LOADER436 ms pid enabled module calls fail samples hits totalMs maxMs lockMs lockMaxMs slow ";*q;) row[n++]=*q++;
        crashHex(row,&n,ms); crashHex(row,&n,pid);
        crashHex(row,&n,enabled); crashHex(row,&n,module);
        for(ULONG i=0;i<9;++i) crashHex(row,&n,v[module*9+i]);
        row[n++]=13; row[n++]=10; crashWrite(MEM_LOG,row,n);
    }
}
static void APIENTRY memWatchThread(ULONG trigger)
{
    PTIB  ptib;
    PPIB  ppib;
    TID   self;
    ULONG tick = 0, lastLow = 0, lastMs = 0, censuses = 0;
    int   lastLvl = -1;

    DosGetInfoBlocks(&ptib, &ppib);
    self = ptib->tib_ptib2->tib2_ultid;
    if(trigger) DosDelete((PSZ)HD_TRIGGER);
    stCalibrate();
    const char *auto386=getenv("ODIN_LIVE386");
    int liveAuto=auto386 && auto386[0]=='1' && !auto386[1];
    /* Targeted renderer snapshot is on by default for this diagnostic patch;
     * preserve the old opt-in policy for all other live386 paths. */
    int target396=!focus413 && (!auto386 || !*auto386 || liveAuto);
    { ULONG ms = 0, n = 0; char b[80]; const char *q = "CLOCK334 start ms ";
      DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &ms, sizeof(ms));
      while(*q) b[n++] = *q++; crashHex(b, &n, ms);
      b[n++] = 13; b[n++] = 10; crashWrite(MEM_LOG, b, n); }
    for(;;) {
        DosSleep(1000);
        tick++;
        if(log378Level && focus413) {
            ULONG keyMs=0;
            if(!DosQuerySysInfo(QSV_MS_COUNT,QSV_MS_COUNT,&keyMs,sizeof(keyMs))) {
                key333Dump(keyMs);
                wait434Dump(keyMs,ppib->pib_ulpid);
            }
        }
        /* No log dependency for the gate. Sample quickly during startup,
         * then every two ticks as before. Report system counters only from
         * the browser, to avoid duplicate statistics from renderer processes. */
        int browser430=!strcmp(g_thrName[1],"CrBrowserMain");
        int renderer430=!strcmp(g_thrName[1],"CrRendererMain");
        if(((cpu443 && browser430) ||
            (latency430 && (latency425 || (log378Level && perf423 && browser430)) &&
             (browser430 || renderer430))) &&
           ((browser430 && tick<=12) || tick%2==0)) {
            ULONG ms=0;
            if(!DosQuerySysInfo(QSV_MS_COUNT,QSV_MS_COUNT,&ms,sizeof(ms)))
                perf423System(ms,ppib->pib_ulpid,browser430 && (log378Level || cpu443));
        }
        if(diag448 && (browser430 || renderer430) && tick%2==0) {
            ULONG now448=0;
            if(!DosQuerySysInfo(QSV_MS_COUNT,QSV_MS_COUNT,&now448,sizeof(now448)))
            {
                dump448(now448,ppib->pib_ulpid);
                if(fast449) {
                    char row[320]; ULONG n449=0;
                    const char *label="FAST452 ms pid admitted denied reservedMs early creditedMs skipped highCap rendererExtra rendererDenied cap80 cap96 ";
                    while(*label) row[n449++]=*label++;
                    crashHex(row,&n449,now448); crashHex(row,&n449,ppib->pib_ulpid);
                    crashHex(row,&n449,admitted449); crashHex(row,&n449,denied449);
                    crashHex(row,&n449,charged449);
                    crashHex(row,&n449,early450); crashHex(row,&n449,returned450);
                    crashHex(row,&n449,skipped450);
                    crashHex(row,&n449,up451); crashHex(row,&n449,render451);
                    crashHex(row,&n449,miss451);
                    crashHex(row,&n449,cap80_452); crashHex(row,&n449,cap96_452);
                    row[n449++]=13; row[n449++]=10; crashWrite(MEM_LOG,row,n449);
                }
            }
        }
        if((browser430 || renderer430) && tick%2==0 &&
           (task453 || iocp444 || (!log378Level && cpu443==2))) {
            ULONG ms=0;
            if(!DosQuerySysInfo(QSV_MS_COUNT,QSV_MS_COUNT,&ms,sizeof(ms))) {
                if(iocp444) iocp444Dump(ms,ppib->pib_ulpid);
                if(task453) flow453Dump(ms,ppib->pib_ulpid);
                if(!log378Level && (task453 || cpu443==2)) {
                    perf423Threads(ms,ppib->pib_ulpid);
                    pipe440Dump(ms,ppib->pib_ulpid);
                }
            }
        }
        if(log378Level && perf423 && tick%2==0) {
            ULONG ms=0; DosQuerySysInfo(QSV_MS_COUNT,QSV_MS_COUNT,&ms,sizeof(ms));
            BOOL media440=pipe440Dump(ms,ppib->pib_ulpid);
            if(focus413 && browser430 && (tick<=80 || (media440 && tick%10==0)))
                wait433Sample(ms,ppib->pib_ulpid,0);
            perf423Sample(ms,ppib->pib_ulpid);
            if(browser430 && (tick<=16 || tick%10==0)) {
                loader436Dump(ms,ppib->pib_ulpid);
                proc437Dump(ms,ppib->pib_ulpid);
            }
            if(latency430 && browser430 && tick<=12) {
                char row[180]; ULONG n=0; const char *q;
                for(q="START430 ms pid sinceOdinMs idlePm minIdlePm ageMs ";*q;) row[n++]=*q++;
                ULONG stamp=idle425Stamp;
                ULONG a[]={ms,ppib->pib_ulpid,ms-start430Ms,idle425Pm,idle425MinPm,
                           stamp ? ms-stamp : 0xffffffffUL};
                for(ULONG i=0;i<sizeof(a)/sizeof(a[0]);++i) crashHex(row,&n,a[i]);
                row[n++]=13; row[n++]=10; crashWrite(MEM_LOG,row,n);
                /* Existing counters, finer early reporting; avoid double dump at tick 10. */
                if(tick%10) {
                    short423Dump(ms,ppib->pib_ulpid);
                    if(latency425) lat425Dump(ms,ppib->pib_ulpid);
                }
            }
            if(focus413) key333Dump(ms);
        }
        if(log378Level && tick % 10 == 1) {
            ULONG ms = 0;
            DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &ms, sizeof(ms));
            pool377Dump(ms, ppib->pib_ulpid);
        }
        if(!focus413 && log378Level == 2 && tick%5==1) {
            ULONG hs[8], n=0; char b[160];
            Odin353Snapshot(hs);
            if(hs[7]) {
                const char *q="HS360 WATCH tick phase addr tid base top nativeesp bridges active ";
                while(*q) b[n++]=*q++;
                crashHex(b,&n,tick);
                for(ULONG i=0;i<8;i++) crashHex(b,&n,hs[i]);
                b[n++]=13; b[n++]=10; crashWrite(MEM_LOG,b,n);
            }
        }
        { ULONG ms = 0; DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &ms, sizeof(ms));
          if(!focus413 && (log378Level == 2 || (log378Level == 1 && tick % 5 == 0))) wait332Dump(ms);
          /* Explicit targeted capture; only the watcher consumes the marker. */
          FILESTATUS3 marker;
          int renderer400=0;
          for(ULONG t400=1;t400<THRN_MAX;++t400)
              if(!strcmp(g_thrName[t400],"Chrome_InProcRendererThread") ||
                 !strcmp(g_thrName[t400],"CrRendererMain")) { renderer400=1; break; }
          if(renderer400 && DosQueryPathInfo((PSZ)"C:\\VAR\\TEMP\\ODIN400.MRK", FIL_STANDARD, &marker, sizeof(marker)) == 0) {
              /* Separate file from the legacy full-thread marker. */
              if(DosDelete((PSZ)"C:\\VAR\\TEMP\\ODIN400.MRK") == 0) {
                  /* Unknown applications must not consume the marker or be
                   * sampled: this feature is for a registered renderer only. */
                  wait434Dump(ms,ppib->pib_ulpid);
                  wait433Sample(ms,ppib->pib_ulpid,1);
                  live400Manual(ms,ppib->pib_ulpid,self);
              }
          }
          /* User marker: create Z:\\ODINWAIT.MRK when the warning is visible. */
          if(DosQueryPathInfo((PSZ)"C:\\VAR\\TEMP\\ODINWAIT.MRK", FIL_STANDARD, &marker, sizeof(marker)) == 0) {
              if(DosDelete((PSZ)"C:\\VAR\\TEMP\\ODINWAIT.MRK") == 0) {
                  char b[80]; ULONG n = 0; const char *q = "MARK334 warning ms ";
                  while(*q) b[n++] = *q++;
                  crashHex(b, &n, ms); b[n++] = 13; b[n++] = 10;
                  crashWrite(MEM_LOG, b, n);
                  wait332Dump(ms);
                  live386Poll(ms,ppib->pib_ulpid,self,1,0);
              }
          }
          if(!focus413 && log378Level && tick % 5 == 0) live386Poll(ms,ppib->pib_ulpid,self,0,liveAuto);
        }
        if(log378Level && tick % 10 == 0) {
            static ULONG p[11];
            ULONG c[11], d[11], ms = 0, n = 0, i;
            char buf[200];
            const char *p0;
            static const char *nm[11] = { "wt ", "wto ", "wov ", "sl ", "slov ", "va ", "vf ", "vq ", "exc ", "dcp ", "dch " };
            c[0] = g_stWait; c[1] = g_stWaitTo; c[2] = g_stWaitOvUs / 1000;
            c[3] = g_stSleep; c[4] = g_stSleepOvUs / 1000;
            c[5] = g_stVa; c[6] = g_stVf; c[7] = g_stVq; c[8] = g_stExc;
            c[9] = g_stDccPut; c[10] = g_stDccHit;
            for(i = 0; i < 11; i++) { d[i] = c[i] - p[i]; p[i] = c[i]; }
            DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &ms, sizeof(ms));
            for(p0 = "STAT ms "; *p0; ) buf[n++] = *p0++;
            crashHex(buf, &n, ms);
            for(i = 0; i < 11; i++) {
                for(p0 = nm[i]; *p0; ) buf[n++] = *p0++;
                crashHex(buf, &n, d[i]);
            }
            buf[n++] = 13; buf[n++] = 10;
            crashWrite(MEM_LOG, buf, n);
            va379Dump(ms, ppib->pib_ulpid, d[5], d[6], d[0]);
            ui328Dump(ms,ppib->pib_ulpid);
            if(perf423) short423Dump(ms,ppib->pib_ulpid);
            if(latency425) lat425Dump(ms,ppib->pib_ulpid);
            cpu395Dump(ms, ppib->pib_ulpid, self, target396);
            /* STATT: the 5 threads with most timed out short waits in these 10 s:
             * name (or tid) count average-asked-ms */
            if(!focus413 && log378Level == 2) {
                static ULONG pn[STT_MAX], pms[STT_MAX];
                static ULONG dn[STT_MAX], dms[STT_MAX];
                ULONG k, t, best;
                char  lb[400];
                ULONG m = 0;
                for(t = 0; t < STT_MAX; t++) {
                    ULONG cn = g_stTidN[t], cm = g_stTidMs[t];
                    dn[t] = cn - pn[t]; dms[t] = cm - pms[t]; pn[t] = cn; pms[t] = cm;
                }
                for(p0 = "STATT "; *p0; ) lb[m++] = *p0++;
                for(k = 0; k < 5; k++) {
                    best = 0;
                    for(t = 1; t < STT_MAX; t++) if(dn[t] > dn[best]) best = t;
                    if(!best || !dn[best]) break;
                    if(best < THRN_MAX && g_thrName[best][0]) {
                        for(p0 = g_thrName[best]; *p0 && m < 360; ) lb[m++] = (*p0 == ' ') ? '_' : *p0, p0++;
                        lb[m++] = ' ';
                    }
                    crashHex(lb, &m, best);
                    crashHex(lb, &m, dn[best]);
                    crashHex(lb, &m, dms[best] / dn[best]);
                    dn[best] = 0;
                }
                lb[m++] = 13; lb[m++] = 10;
                crashWrite(MEM_LOG, lb, m);
            }
        }
        if(trigger && hangTriggerExists()) {
            const char *t = getenv("ODIN_TRACE");
            if(!t || !*t) g_rawTraceAlt = "C:\\VAR\\TEMP\\ODINHANG.LOG";
            OdinRawTrace("HANG-trigger", NULL, tick, 0);
            hangDumpNow(self);          /* does not return */
        }
        /* Every 30 s a snapshot of where all threads are, in Z:\ODINSNAP.LOG (replaced
         * each time). After a hang that takes PM down with it (no way to type the trigger, only
         * a reboot), the last snapshot shows the hang. Not with ODIN_TRACE (it has its own). */
        // 340: isolate possible interference from periodic thread suspension.
        const char *snap340 = getenv("ODIN_AUTOSNAP");
        if(tick % 30 == 0 && g_rawTraceAlt == NULL && snap340 && snap340[0] == '1' && !snap340[1]) {
            const char *t = getenv("ODIN_TRACE");
            if(!t || !*t) {
                static const char *snap = "C:\\VAR\\TEMP\\ODINSNAP.LOG";
                ULONG ms = 0;
                DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &ms, sizeof(ms));
                DosDelete((PSZ)snap);
                g_rawTraceAlt = snap;
                OdinRawTrace("SNAP", NULL, ms, memThreadCount());
                g_odinTraceNoLock = 1;
                hangDumpRound(self);
                g_odinTraceNoLock = 0;
                if(g_rawTraceAlt == snap) g_rawTraceAlt = NULL;
            }
        }
        if(pressure415 && log378Level) {
            static ULONG prev415=0, stamp415=0;
            ULONG sh415=0, ms415=0;
            if(!DosQuerySysInfo(QSV_MAXSHMEM,QSV_MAXSHMEM,&sh415,sizeof(sh415))) {
                DosQuerySysInfo(QSV_MS_COUNT,QSV_MS_COUNT,&ms415,sizeof(ms415));
                ULONG delta415=prev415>sh415 ? prev415-sh415 : sh415-prev415;
                if(!stamp415 || delta415>=0x400000UL ||
                   (sh415<0x5000000UL && ms415-stamp415>=5000UL)) {
                    char row[128]; ULONG len=0; const char *q;
                    for(q="LOW415 ms pid prevShared shared ";*q;) row[len++]=*q++;
                    crashHex(row,&len,ms415); crashHex(row,&len,ppib->pib_ulpid);
                    crashHex(row,&len,prev415); crashHex(row,&len,sh415);
                    row[len++]=13; row[len++]=10; crashWrite(MEM_LOG,row,len);
                    prev415=sh415; stamp415=ms415;
                }
            }
        }
        if(tick % 5) continue;
        {
            ULONG pr = 0, sh = 0, ms = 0, low, d;
            int   lvl;
            DosQuerySysInfo(QSV_MAXPRMEM, QSV_MAXPRMEM, &pr, sizeof(pr));
            DosQuerySysInfo(QSV_MAXSHMEM, QSV_MAXSHMEM, &sh, sizeof(sh));
            DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &ms, sizeof(ms));
            low = pr < sh ? pr : sh;
            lvl = lowMemLevel(pr, sh);
            d   = low > lastLow ? low - lastLow : lastLow - low;
            if((log378Level && (lvl != lastLvl || (pressure415 && low < LOWMEM_CRIT && lastLow >= LOWMEM_CRIT) || d >= 4 * 1024 * 1024 || ms - lastMs >= (log378Level == 2 ? 10000UL : 30000UL))) ||
               (!log378Level && lvl == 2 && lastLvl != 2)) {
                char buf[256];
                ULONG n = 0, mm[5];
                const char *p;
                for(p = "MEM ms "; *p; ) buf[n++] = *p++;
                crashHex(buf, &n, ms);
                for(p = "free "; *p; ) buf[n++] = *p++;
                crashHex(buf, &n, pr);
                for(p = "shfree "; *p; ) buf[n++] = *p++;
                crashHex(buf, &n, sh);
                for(p = "thr "; *p; ) buf[n++] = *p++;
                crashHex(buf, &n, log378Level == 2 ? memThreadCount() : 0);
                for(p = "lvl "; *p; ) buf[n++] = *p++;
                buf[n++] = (char)('0' + lvl); buf[n++] = ' ';
                for(p = "gms "; *p; ) buf[n++] = *p++;
                crashHex(buf, &n, g_gmsCalls);
                /* memory maps: views with own alias (count bytes), named maps (count bytes),
                 * map pool pages used */
                OdinMmStats(mm);
                for(p = "alias "; *p; ) buf[n++] = *p++;
                crashHex(buf, &n, mm[0]);
                crashHex(buf, &n, mm[1]);
                for(p = "named "; *p; ) buf[n++] = *p++;
                crashHex(buf, &n, mm[2]);
                crashHex(buf, &n, mm[3]);
                for(p = "pool "; *p; ) buf[n++] = *p++;
                crashHex(buf, &n, mm[4]);
                { ULONG pv[2]; OdinPool365Stats(pv);
                  for(p="poollow "; *p;) buf[n++]=*p++;
                  crashHex(buf,&n,pv[0]);
                  for(p="poolfail "; *p;) buf[n++]=*p++;
                  crashHex(buf,&n,pv[1]); }
                buf[n++] = 13; buf[n++] = 10;
                crashWrite(MEM_LOG, buf, n);
                { // High private/shared maxima from the same process.
#ifndef QSV_MAXHPRMEM
#define QSV_MAXHPRMEM 27
#endif
#ifndef QSV_MAXHSHMEM
#define QSV_MAXHSHMEM 28
#endif
                    ULONG p412[3];
                    OdinPadding412(p412);
                    n=0;
                    for(p="PADLIVE412 ms records requested backing ";*p;) buf[n++]=*p++;
                    crashHex(buf,&n,ms);
                    for(int i=0;i<3;i++) crashHex(buf,&n,p412[i]);
                    buf[n++]=13; buf[n++]=10; crashWrite(MEM_LOG,buf,n);
                    ULONG s520[6];
                    OdinSplit520Stats(s520);
                    n=0;
                    for(p="SPLIT520 ms on tries fit miss freefail fillers ";*p;) buf[n++]=*p++;
                    crashHex(buf,&n,ms);
                    for(int i=0;i<6;i++) crashHex(buf,&n,s520[i]);
                    buf[n++]=13; buf[n++]=10; crashWrite(MEM_LOG,buf,n);
                    ULONG s521[8];
                    for(ULONG pool=0;pool<2;pool++) {
                        OdinArena521Stats(pool,s521);
                        n=0;
                        for(p=pool ? "ARENA522" : "ARENA521";*p;) buf[n++]=*p++;
                        for(p=" ms on arenas used anon fixed frees dead noarena ";*p;) buf[n++]=*p++;
                        crashHex(buf,&n,ms);
                        for(int i=0;i<8;i++) crashHex(buf,&n,s521[i]);
                        buf[n++]=13; buf[n++]=10; crashWrite(MEM_LOG,buf,n);
                    }
                    ULONG f523[3];
                    OdinFloor523Stats(f523);
                    n=0;
                    for(p="LOWFLOOR523 ms mb lowresults refused ";*p;) buf[n++]=*p++;
                    crashHex(buf,&n,ms);
                    for(int i=0;i<3;i++) crashHex(buf,&n,f523[i]);
                    buf[n++]=13; buf[n++]=10; crashWrite(MEM_LOG,buf,n);
                    ULONG hp=0, hs=0;
                    APIRET rp=DosQuerySysInfo(QSV_MAXHPRMEM,QSV_MAXHPRMEM,&hp,sizeof(hp));
                    APIRET rs=DosQuerySysInfo(QSV_MAXHSHMEM,QSV_MAXHSHMEM,&hs,sizeof(hs));
                    n=0;
                    for(p="HIGH412 ms private shared privateRC sharedRC "; *p;) buf[n++]=*p++;
                    crashHex(buf,&n,ms); crashHex(buf,&n,hp); crashHex(buf,&n,hs);
                    crashHex(buf,&n,rp); crashHex(buf,&n,rs);
                    buf[n++]=13; buf[n++]=10;
                    crashWrite(MEM_LOG,buf,n);
                }
                { /* active low views per pool segment, drops, failed drops */
                    ULONG pv[8]; OdinPool376Stats(pv);
                    n=0;
                    for(p="POOL376 ms "; *p;) buf[n++]=*p++;
                    crashHex(buf,&n,ms);
                    for(int i=0;i<8;i++) crashHex(buf,&n,pv[i]);
                    buf[n++]=13; buf[n++]=10;
                    crashWrite(MEM_LOG,buf,n);
                }
                if(!focus413 && log378Level == 2) { /* cumulative counts/pages, in category order */
                    ULONG av[18];
                    OdinAllocAudit345(av);
                    n=0;
                    for(p="ALLOC345 ms "; *p;) buf[n++]=*p++;
                    crashHex(buf,&n,ms);
                    for(int i=0;i<10;i++) crashHex(buf,&n,av[i]);
                    buf[n++]=13; buf[n++]=10;
                    crashWrite(MEM_LOG,buf,n);
                    OdinMapAudit345(av);
                    n=0;
                    for(p="MAP345 ms "; *p;) buf[n++]=*p++;
                    crashHex(buf,&n,ms);
                    for(int i=0;i<18;i++) crashHex(buf,&n,av[i]);
                    buf[n++]=13; buf[n++]=10;
                    crashWrite(MEM_LOG,buf,n);
                }
                { ULONG sv[3], av[18];
                  OdinShare378Stats(sv); OdinMapAudit345(av);
                  n=0;
                  for(p="SHARE378 ms active hits pages direct lowpool aliasAnon aliasFile fail "; *p;) buf[n++]=*p++;
                  crashHex(buf,&n,ms);
                  for(int i=0;i<3;i++) crashHex(buf,&n,sv[i]);
                  crashHex(buf,&n,av[4]); crashHex(buf,&n,av[8]);
                  crashHex(buf,&n,av[10]); crashHex(buf,&n,av[12]); crashHex(buf,&n,av[14]);
                  buf[n++]=13; buf[n++]=10; crashWrite(MEM_LOG,buf,n);
                }
                if(lvl == 2 && censuses < 3 && (pressure415 ? (low < LOWMEM_CRIT && (!lastMs || lastLow >= LOWMEM_CRIT)) : lastLvl != 2)) {
                    censuses++;
                    /* no beeps: the VM has no sound */
                    crashCensus(MEM_LOG);
                }
                lastLow = low; lastLvl = lvl; lastMs = ms;
            } else if(!log378Level) lastLvl = lvl;
        }
    }
}

extern "C" const char *OdinQpc435Marker(void);
extern "C" void OdinHangDumpStart(void)
{
    const char *proc437=getenv("ODIN_PROC437");
    OdinProc437Configure(!(proc437 && !strcmp(proc437,"0")));
    const char *load436=getenv("ODIN_LOADER436");
    OdinLoader436Configure(!(load436 && !strcmp(load436,"0")));
    const char *opt415=getenv("ODIN_PRESSURE415");
    pressure415=opt415 && !strcmp(opt415,"1");
    OdinTrim414Init();
    OdinLow417Init();
    const char *p = getenv("ODIN_HANGDUMP");
    TID tid;
    int hd = (p && atoi(p) > 0);
    const char *level = getenv("ODIN_LOGLEVEL");
    if(level && level[0] >= '0' && level[0] <= '2' && !level[1])
        log378Level = level[0] - '0';
    const char *pipe440Cfg=getenv("ODIN_PIPE440");
    pipe440Enabled=!(pipe440Cfg && !strcmp(pipe440Cfg,"0"));
    const char *perf = getenv("ODIN_PERF423");
    perf423 = !(perf && !strcmp(perf,"0"));
    const char *lat=getenv("ODIN_LATENCY425");
    latency425=perf423 && !(lat && !strcmp(lat,"0"));
    const char *lat427=getenv("ODIN_LATENCY427");
    latency427=latency425 && !(lat427 && !strcmp(lat427,"0"));
    const char *lat441=getenv("ODIN_LATENCY441");
    latency441=latency425 && !(lat441 && !strcmp(lat441,"0"));
    const char *wait442Cfg=getenv("ODIN_WAIT442");
    wait442Mode=wait442Cfg && !strcmp(wait442Cfg,"0")?0:
                wait442Cfg && !strcmp(wait442Cfg,"2")?2:1;
    const char *cfgCS455=getenv("ODIN_CS455");
    const char *cfgWake455=getenv("ODIN_WAKE455");
    cs455=cfgCS455 && !strcmp(cfgCS455,"1");
    wake455=cfgWake455 && !strcmp(cfgWake455,"1");
    const char *cfg453=getenv("ODIN_TASK453");
    task453=cfg453 && !strcmp(cfg453,"1");
    const char *cfg452=getenv("ODIN_BOOST452");
    boost452=cfg452 && !strcmp(cfg452,"1");
    const char *cfg451=getenv("ODIN_ADAPT451");
    adaptive451=cfg451 && !strcmp(cfg451,"1");
    const char *cfg450=getenv("ODIN_CREDIT450");
    credit450=cfg450 && !strcmp(cfg450,"1");
    const char *cfg449=getenv("ODIN_FAST449");
    fast449=cfg449 && !strcmp(cfg449,"1");
    const char *cfg448=getenv("ODIN_WAIT448");
    diag448=cfg448 && !strcmp(cfg448,"1");
    const char *cpu443Cfg=getenv("ODIN_CPU443");
    cpu443=cpu443Cfg && !strcmp(cpu443Cfg,"0")?0:
           cpu443Cfg && !strcmp(cpu443Cfg,"1")?1:2;
    const char *iocp444Cfg=getenv("ODIN_IOCP444");
    iocp444=OdinIocp444Configure(!(iocp444Cfg && !strcmp(iocp444Cfg,"0")));
    const char *lat430=getenv("ODIN_LATENCY430");
    latency430=!(lat430 && !strcmp(lat430,"0"));
    DosQuerySysInfo(QSV_MS_COUNT,QSV_MS_COUNT,&start430Ms,sizeof(start430Ms));
    const char *focus = getenv("ODIN_FOCUS413");
    focus413 = (log378Level != 2);
    if(focus && focus[0] == '0' && !focus[1]) focus413 = 0;
    if(focus && focus[0] == '1' && !focus[1]) focus413 = 1;
    if(hd)
        DosCreateThread(&tid, (PFNTHREAD)hangDumpThread, (ULONG)atoi(p), 0, 65536);
    if(!getenv("ODIN_NOWATCH")) {
        char buf[768];
        ULONG n = 0;
        PTIB ptib;
        PPIB ppib;
        const char *q;
        DosGetInfoBlocks(&ptib, &ppib);
        for(q = "START pid "; *q; ) buf[n++] = *q++;
        crashHex(buf, &n, ppib->pib_ulpid);
        buf[n++] = 13; buf[n++] = 10;
        crashWrite(MEM_LOG, buf, n);
        n = 0;
        for(q = "PATCH455 min=0 level "; *q;) buf[n++] = *q++;
        crashHex(buf, &n, log378Level);
        for(q = " gui25 "; *q;) buf[n++] = *q++;
        crashHex(buf, &n, OdinGUI25Enabled());
        for(q = " hishare "; *q;) buf[n++] = *q++;
        q = getenv("ODIN_HISHARE372");
        crashHex(buf, &n, (q && q[0] == '1' && q[1] == 0) ? 1 : 0);
        for(q = " FOCUS413 enabled "; *q;) buf[n++] = *q++;
        crashHex(buf, &n, focus413);
        ULONG tr414[13];
        for(q = " TRIM414 enabled "; *q;) buf[n++] = *q++;
        crashHex(buf, &n, OdinTrim414Stats(tr414));
        for(q=" PRESSURE415 ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,pressure415);
        for(q=" PERF423 ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,perf423);
        for(q=" LATENCY425 ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,latency425);
        for(q=" LATENCY427 ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,latency427);
        for(q=" LATENCY430 ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,latency430);
        for(q=OdinQpc435Marker();*q;) buf[n++]=*q++;
        ULONG loadStats436[18];
        for(q=" LOADER436 ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,OdinLoader436Stats(loadStats436));
        ULONG procStats437[10];
        for(q=" PROC437 ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,OdinProc437Stats(procStats437));
        const char *queue438=getenv("ODIN_QUEUE438");
        for(q=" QUEUE438 ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,!(queue438 && !strcmp(queue438,"0")));
        const char *queue439=getenv("ODIN_QUEUE439");
        for(q=" QUEUE439 ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,!(queue438 && !strcmp(queue438,"0")) && !(queue439 && !strcmp(queue439,"0")));
        for(q=" QUEUE440 main-only ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,!(queue438 && !strcmp(queue438,"0")) && !(queue439 && !strcmp(queue439,"0")));
        for(q=" PIPE440 ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,pipe440Enabled);
        for(q=" LATENCY441 ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,latency441);
        for(q=" WAIT442MODE ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,wait442Mode);
        for(q=" CPU443 ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,cpu443);
        buf[n++]=32;
        for(q=OdinMap443Marker();*q;) buf[n++]=*q++;
        for(q=" IOCP444 ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,iocp444);
        for(q=" FAST449 ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,fast449);
        for(q=" CREDIT450 ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,credit450);
        for(q=" ADAPT451 ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,adaptive451);
        for(q=" BOOST452 ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,boost452);
        for(q=" TASK453 ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,task453);
        for(q=" CS455 ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,cs455);
        for(q=" WAKE455 ";*q;) buf[n++]=*q++;
        crashHex(buf,&n,wake455);
        buf[n++] = 13; buf[n++] = 10;
        crashWrite(MEM_LOG, buf, n);
        /* the trigger file is watched here unless ODIN_HANGDUMP's own thread does it */
        DosCreateThread(&tid, (PFNTHREAD)memWatchThread, hd ? 0 : 1, 0, 32768);
    }

    {   const char *ms377 = getenv("ODIN_MAINSAMP");
        if(getenv("ODIN_TRACE") && !(ms377 && !strcmp(ms377, "0")))
            DosCreateThread(&tid, (PFNTHREAD)mainSamp377, 240, 0, 32768);
    }

    if(getenv("ODIN_WAITSNAP"))
        DosCreateThread(&tid, (PFNTHREAD)waitSnapThread, 0, 0, 65536);
    p = getenv("ODIN_PROFILE");
    if(p && atoi(p) > 0)
        DosCreateThread(&tid, (PFNTHREAD)profThread, (ULONG)atoi(p), 0, 65536);
    /* 575: ODIN_VIDPROF (572) is not started any more: it stops threads, and one that held a
     * lock of PM took the whole desktop with it */
    awake596Start();
    {   const char *vz = getenv("ODIN_VIZSTAT");
        if(vz && *vz == '1') {
            DosCreateThread(&tid, (PFNTHREAD)vizStatThread, 0, 0, 65536);
            DosCreateThread(&tid, (PFNTHREAD)run589Thread, 0, 0, 65536);
        }
    }
    /* suspends the threads every 20 ms: only on request (ODIN_STACKWATCH=1), it was
     * suspected of hanging the program while it loads DLLs */
    if(getenv("ODIN_TRACE") && getenv("ODIN_STACKWATCH"))
        DosCreateThread(&tid, (PFNTHREAD)stkWatchThread, 20, 0, 65536);
}

/* Called from the exception handler for XCPT_PROCESS_TERMINATE / XCPT_ASYNC_PROCESS_TERMINATE: logs the
 * thread, the exception code and the call chain of the (first few) threads that see the process end, to find
 * out who ended it. */
extern "C" void OdinTermDump(ULONG code, ULONG eip, ULONG ebp, ULONG info0)
{
    static volatile LONG cnt = 0;
    PTIB ptib;
    PPIB ppib;
    char mn[48];
    int f;

    if(!getenv("ODIN_TRACE") || cnt >= 3) return;
    DosGetInfoBlocks(&ptib, &ppib);
    if(code != 0xC0010001) {                            /* async: only note which thread ended the process */
        OdinRawTrace("TERMDUMP-async", NULL, ptib->tib_ptib2->tib2_ultid, info0);
        return;
    }
    cnt++;
    DosGetInfoBlocks(&ptib, &ppib);
    hangModName(eip, mn);
    OdinRawTrace("TERMDUMP", mn, code, info0);
    OdinRawTrace("TERMDUMP-tid", NULL, ptib->tib_ptib2->tib2_ultid, 0);
    OdinRawTrace("TERMDUMP-eip", mn, eip, ebp);
    {   /* printable text found in the stack above the terminating frame (panic / assert messages) */
        ULONG a = ebp, end = ebp + 0x800, n = 0;
        while(a < end && n < 16) {
            ULONG s = a;
            char buf[72];
            int len = 0;
            while(a < end && hangReadable(a) && ((unsigned char *)a)[0] >= 0x20 && ((unsigned char *)a)[0] < 0x7f) { if(len < 70) buf[len++] = ((char *)a)[0]; a++; }
            if(len >= 10) { buf[len] = 0; OdinRawTrace("TERMDUMP-str", buf, s, len); n++; }
            a++;
        }
    }
    for(f = 0; f < 12 && hangReadable(ebp) && hangReadable(ebp + 4); f++) {
        ULONG ra = ((ULONG *)ebp)[1], next = ((ULONG *)ebp)[0];
        hangModName(ra, mn);
        {   char pn[40]; ULONG poff;
            if(OdinPeModOfAddr(ra, pn, sizeof(pn), &poff)) { OdinRawTrace("TERMDUMP-pe", pn, poff, ra); }
        }
        OdinRawTrace("TERMDUMP-ra", mn, ra, ebp);
        if(next <= ebp) break;
        ebp = next;
    }
}

/* exit list routine: runs in the thread that ends the process, so it tells which thread did it */
static void APIENTRY hangExitList(ULONG reason)
{
    PTIB ptib;
    PPIB ppib;
    DosGetInfoBlocks(&ptib, &ppib);
    OdinRawTrace("EXITLIST", NULL, ptib->tib_ptib2->tib2_ultid, reason);
    DosExitList(EXLST_EXIT, (PFNEXITLIST)hangExitList);
}

/* 290/293: probe exit lists between the Odin modules (lower order code runs first:
 * USER32 9A, GDI32 9B, KERNEL32 9C, WGSS50 9D, ODINCRT 9E, FT2LIB 9F, ours FF).
 * The last probe that shows up tells which module's cleanup hangs the process. */
static void APIENTRY hangProbe9A(ULONG reason)
{
    OdinRawTrace("EXLP-9A-user32", NULL, reason, 0);
    DosExitList(EXLST_EXIT, (PFNEXITLIST)hangProbe9A);
}
static void APIENTRY hangProbe9B(ULONG reason)
{
    OdinRawTrace("EXLP-9B-gdi32", NULL, reason, 0);
    DosExitList(EXLST_EXIT, (PFNEXITLIST)hangProbe9B);
}
static void APIENTRY hangProbe9C(ULONG reason)
{
    OdinRawTrace("EXLP-9C-kernel32", NULL, reason, 0);
    DosExitList(EXLST_EXIT, (PFNEXITLIST)hangProbe9C);
}
static void APIENTRY hangProbe9D(ULONG reason)
{
    OdinRawTrace("EXLP-9D-wgss50", NULL, reason, 0);
    DosExitList(EXLST_EXIT, (PFNEXITLIST)hangProbe9D);
}
static void APIENTRY hangProbe9E(ULONG reason)
{
    OdinRawTrace("EXLP-9E-odincrt", NULL, reason, 0);
    DosExitList(EXLST_EXIT, (PFNEXITLIST)hangProbe9E);
}
static void APIENTRY hangProbe9F(ULONG reason)
{
    OdinRawTrace("EXLP-9F-ft2lib", NULL, reason, 0);
    DosExitList(EXLST_EXIT, (PFNEXITLIST)hangProbe9F);
}

extern "C" void OdinExitListStart(void)
{
    if(getenv("ODIN_TRACE")) {
        DosExitList(EXLST_ADD | 0x00009A00, (PFNEXITLIST)hangProbe9A);
        DosExitList(EXLST_ADD | 0x00009B00, (PFNEXITLIST)hangProbe9B);
        DosExitList(EXLST_ADD | 0x00009C00, (PFNEXITLIST)hangProbe9C);
        DosExitList(EXLST_ADD | 0x00009D00, (PFNEXITLIST)hangProbe9D);
        DosExitList(EXLST_ADD | 0x00009E00, (PFNEXITLIST)hangProbe9E);
        DosExitList(EXLST_ADD | 0x00009F00, (PFNEXITLIST)hangProbe9F);
        DosExitList(EXLST_ADD | 0x0000FF00, (PFNEXITLIST)hangExitList);
    }
}

/* Base name (lower case, no path, no extension) of the Win32 program this pe.exe runs:
 * the first word after the loader name in the OS/2 command line. */
extern "C" int OdinTraceExeBase(char *out, int cb)
{
    PTIB ptib;
    PPIB ppib;
    const char *p, *start, *end, *dot;
    int n;

    out[0] = 0;
    if(DosGetInfoBlocks(&ptib, &ppib) || !ppib->pib_pchcmd)
        return 0;
    p = ppib->pib_pchcmd;
    p += strlen(p) + 1;                                 /* arguments of pe.exe */
    while(*p == ' ' || *p == '\t') p++;
    if(*p == '"') { start = ++p; while(*p && *p != '"') p++; }
    else          { start = p;   while(*p && *p != ' ' && *p != '\t') p++; }
    end = p;
    for(p = start; p < end; p++)
        if(*p == '\\' || *p == '/' || *p == ':') start = p + 1;
    dot = NULL;
    for(p = start; p < end; p++) if(*p == '.') dot = p;
    if(dot) end = dot;
    n = end - start;
    if(n <= 0 || n >= cb) return 0;
    for(int i = 0; i < n; i++) {
        char c = start[i];
        out[i] = (c >= 'A' && c <= 'Z') ? c + 32 : c;
    }
    out[n] = 0;
    return n;
}

/* 1 if an OS/2 process with this id exists (its thread 1 lives as long as the process) */
extern "C" int OdinPidAlive(unsigned long pid)
{
    if(pid == 0) return 0;
    return DosVerifyPidTid((PID)pid, 1) == 0;
}

/* OS/2 thread id of the calling thread (for the trace lines) */
extern "C" unsigned long OdinCurrentTid(void)
{
    PTIB ptib;
    PPIB ppib;
    if(DosGetInfoBlocks(&ptib, &ppib) != 0 || !ptib || !ptib->tib_ptib2) return 0;
    return ptib->tib_ptib2->tib2_ultid;
}

/*
 * (formerly odinwait.cpp) Blocking waits keyed by an address, for the SRW locks and condition variables
 * in vistacompat.cpp (Windows' "keyed events"). Only OS/2 calls.
 *
 * Before, SRW locks spun with Sleep(0)/Sleep(1) and condition variables polled
 * with Sleep(1). Sleep(1) lasts one timer tick under OS/2 (about 32 ms), so
 * every hand-over between two Chromium threads (task posted -> worker wakes up,
 * lock contended) cost up to 32 ms: pages built slowly although the CPUs were
 * mostly idle.
 *
 * Every thread has one event semaphore (it waits for one thing at a time). A
 * waiting thread puts its node into the list of the bucket its key hashes to and
 * blocks on its semaphore; a wake takes nodes with that key out of the list and
 * posts their semaphores. The bucket lists are guarded by small spin locks.
 */
/* 580: from the wake-up of a thread (SRW lock, condition variable) until it runs again */
struct Lat580 { volatile ULONG n, us, b[6], max; };     /* <0.1, <0.5, <2, <8, <32 ms, more */
static Lat580 lat580[THRN_MAX];
static void lat580Record(ULONG tid, unsigned long long post)
{
    unsigned long long now = stTsc();
    if(!tid || tid >= THRN_MAX || !post || now < post || !stTscPerMs) return;
    unsigned long long d = (now - post) * 1000 / stTscPerMs;
    ULONG us = d > 100000000ULL ? 100000000UL : (ULONG)d;
    Lat580 *l = &lat580[tid];                           /* only the thread itself writes */
    l->n++; l->us += us;
    l->b[us < 100 ? 0 : us < 500 ? 1 : us < 2000 ? 2 : us < 8000 ? 3 : us < 32000 ? 4 : 5]++;
    if(us > l->max) l->max = us;
}
#define OW_THREADS  4096
#define OW_BUCKETS  256

typedef struct OWNODE {
    volatile void  *key;
    HEV             hev;
    volatile int    woken;
    struct OWNODE  *next;
    unsigned long long posted453,postEnd454;
    ULONG sender454,postRC454;
    ULONG resetOK455;
    unsigned long long regTsc;          /* 498: when and how the thread registered (ODIN_WAITSNAP) */
    ULONG regKind;                      /* 1 = SRW lock acquire (check word), 0 = condition variable */
    unsigned long long post580;         /* 580: when the wake-up was sent */
} OWNODE;

static OWNODE        owNode[OW_THREADS];
static OWNODE       *owHead[OW_BUCKETS];
static volatile int  owLock[OW_BUCKETS];

static inline unsigned owBucket(volatile void *key)
{
    unsigned long k = (unsigned long)key;
    return (unsigned)((k >> 2) ^ (k >> 10)) & (OW_BUCKETS - 1);
}

/* 558: DosSleep(0) only gives the CPU to threads of the same or a higher priority. When
 * the holder had been preempted (e.g. by the thread it had just posted) and threads of a
 * higher priority were spinning here, it did not run again before OS/2 raises starved
 * threads (MAXWAIT, 1 second): the whole program stood still for a second, again and
 * again. After a short while really sleep, so that every thread gets its turn. */
static inline void owLockB(unsigned b)
{
    int spins = 0;
    while(__sync_lock_test_and_set(&owLock[b], 1)) {
        do {
            if(++spins <= 400) __asm__ __volatile__("pause");
            else DosSleep(spins <= 404 ? 0 : 1);
        } while(owLock[b]);
    }
}

static inline void owUnlockB(unsigned b)
{
    __sync_lock_release(&owLock[b]);
}

static OWNODE *owSelf(void)
{
    unsigned long tid = OdinCurrentTid();
    OWNODE *n;
    if(tid >= OW_THREADS) tid = 0;          /* should not happen; slot 0 is unused otherwise */
    n = &owNode[tid];
    if(!n->hev) {
        if(DosCreateEventSem(NULL, &n->hev, 0, FALSE) != 0) n->hev=0;
        else n->resetOK455=1;
    }
    return n;
}

/* under the bucket lock */
static void owUnlink(unsigned b, OWNODE *n)
{
    OWNODE **pp = &owHead[b];
    while(*pp) {
        if(*pp == n) { *pp = n->next; return; }
        pp = &(*pp)->next;
    }
}

/* 515: the wake side takes the first matching node of the list. Inserting at
 * the head therefore woke the NEWEST waiter first and older ones starved for
 * seconds on a busy SRW lock. An SRW waiter now joins at the tail; one that was
 * woken and lost the lock again goes back to the head and keeps its turn.
 * ODIN_SRWLIFO=1 restores the old order. Condition variables are unchanged. */
static int owLifo(void)
{
    static int lifo = -1;
    if(lifo < 0) {
        const char *p = getenv("ODIN_SRWLIFO");
        lifo = p && p[0] == '1';
    }
    return lifo;
}

static void *owRegister(volatile void *key, volatile long *check, long val, int tail)
{
    OWNODE  *n = owSelf();
    unsigned b = owBucket(key);
    if(!n->hev) return NULL;
    owLockB(b);
    if(check && *check != val) { owUnlockB(b); return NULL; }
    if(task453) {n->posted453=0;n->postEnd454=0;n->sender454=0;n->postRC454=0;}
    n->key   = key;
    n->woken = 0;
    n->regTsc = stTsc();
    n->regKind = check ? 1 : 0;
    n->post580 = 0;
    if(tail) {
        OWNODE **pp = &owHead[b];
        while(*pp) pp = &(*pp)->next;
        n->next = 0;
        *pp = n;
    } else {
        n->next  = owHead[b];
        owHead[b] = n;
    }
    owUnlockB(b);
    return n;
}

/* Register the calling thread as waiting for key. If check is given, only when
 * *check == val (checked under the bucket lock; else returns NULL). */
extern "C" void *OdinWaitRegister(volatile void *key, volatile long *check, long val)
{
    return owRegister(key, check, val, check && !owLifo());
}

/* 515: for a waiter that has already had its turn once */
extern "C" void *OdinWaitRegisterFront(volatile void *key, volatile long *check, long val)
{
    return owRegister(key, check, val, 0);
}

/* Block until woken or ms passed (0xFFFFFFFF = forever). 0 = woken, 1 = timeout. */
extern "C" int OdinWaitBlock(void *node, unsigned long ms)
{
    OWNODE  *n = (OWNODE *)node;
    unsigned b = owBucket(n->key);
    ULONG    cnt;
    int      woken;
    ULONG slot453=task453 && ms && stTscPerMs ? (ULONG)(n-owNode) : 0;
    if(slot453>=THRN_MAX) slot453=0;
    if(slot453) keyed453Begin(slot453,ms);

    ULONG called454=0,waitRC454=0;
    ULONG start558=0,now558=0,left558=ms;
    if(ms!=0xFFFFFFFF && ms) DosQuerySysInfo(QSV_MS_COUNT,QSV_MS_COUNT,&start558,sizeof(start558));
    while(!n->woken) {
        called454=1;
        waitRC454=DosWaitEventSem(n->hev, ms == 0xFFFFFFFF ? SEM_INDEFINITE_WAIT : left558);
        if(waitRC454 || n->woken) break;
        /* 558: the wake side posts after it has released the bucket, so the post of an
         * earlier wait can arrive late (that wait had timed out or had seen woken
         * already). Clear it and go on waiting. A real wake sets woken before it posts. */
        DosResetEventSem(n->hev, &cnt);
        if(ms!=0xFFFFFFFF) {
            if(ms) DosQuerySysInfo(QSV_MS_COUNT,QSV_MS_COUNT,&now558,sizeof(now558));
            if(now558-start558>=ms) break;
            left558=ms-(now558-start558);
        }
    }
    unsigned long long nativeEnd454=slot453?stTsc():0;
    if(awake596On && called454) awake596Act++;  /* 596 */
    if(viz580 && called454 && !waitRC454 && n->woken) lat580Record((ULONG)(n-owNode),n->post580);
    /* 455: successful native wait on our private, reset semaphore
     * proves the signal was delivered. Wake removed the node before
     * posting and in this mode never accesses it after the post starts.
     * Preposted, timed-out, failed or uncertain reset paths remain locked. */
    BOOL fast455=FALSE;
    if(wake455 && called454 && !waitRC454 && n->resetOK455) {
        __sync_synchronize();
        if(n->woken) fast455=TRUE;
    }
    if(!fast455) owLockB(b);
    woken = n->woken;
    unsigned long long returned453=slot453?stTsc():0;
    unsigned long long posted453=slot453?n->posted453:0;
    unsigned long long postEnd454=slot453?n->postEnd454:0;
    ULONG sender454=slot453?n->sender454:0,postRC454=slot453?n->postRC454:0;
    if(!fast455) {
        if(!woken) owUnlink(b, n);
        owUnlockB(b);
    }
    /* The node was detached before signal, or by the timeout path. */
    ULONG rc455=DosResetEventSem(n->hev, &cnt);
    if(wake455) {
        n->resetOK455=(rc455==0 || rc455==ERROR_ALREADY_RESET);
        if(task453) {
            if(fast455) __sync_fetch_and_add(&wake455Fast,1);
            else __sync_fetch_and_add(&wake455Legacy,1);
            if(!n->resetOK455) __sync_fetch_and_add(&wake455ResetFail,1);
        }
    }
    if(slot453) keyed453End(slot453,woken,posted453,returned453,postEnd454,nativeEnd454,
                            stTsc(),sender454,waitRC454,postRC454,called454,(ULONG)__builtin_return_address(0));
    return woken ? 0 : 1;
}

/* Wake up to count waiters for key (count < 0: all). */
extern "C" void OdinWaitWake(volatile void *key, int count)
{
    unsigned b = owBucket(key);
    OWNODE **pp;
    ULONG sender454=task453?OdinCurrentTid():0;
    HEV   post558[16];                  /* 558: posted after the bucket is free again */
    int   npost558=0, more558;
again558:
    more558=0;

    /* Always under the bucket lock. A quick unlocked look at the list lost wake-ups:
     * an SRW waiter could check the lock word (still 2) and be about to enter the list
     * while the releaser set the word to 0 and saw an empty list; the waiter then slept
     * for ever (everything idle, a complete hang right after the start). */
    owLockB(b);
    pp = &owHead[b];
    while(*pp && count != 0) {
        OWNODE *n = *pp;
        if(n->key == key) {
            if(wake455 && npost558==16) { more558=1; break; }
            *pp = n->next;
            HEV hev558=n->hev;
            if(viz580) { n->post580=stTsc(); __sync_synchronize(); }    /* before woken is set */
            if(!wake455) n->woken = 1;
            if(wake455) {
                /* Snapshot before posting. Successful waiter can reset
                 * after delivery. No later node reads/writes. */
                if(task453) {
                    n->sender454=sender454;n->posted453=stTsc();
                    n->postRC454=0xffffffffUL;n->postEnd454=0;
                }
                __sync_synchronize();
                n->woken = 1;           /* from here on the node belongs to the waiter */
                post558[npost558++]=hev558;
            } else if(task453) {
                n->sender454=sender454;n->posted453=stTsc();
                n->postRC454=DosPostEventSem(n->hev);
                n->postEnd454=stTsc();
            } else DosPostEventSem(n->hev);
            if(count > 0) count--;
        }
        else pp = &n->next;
    }
    owUnlockB(b);
    for(int i558=0; i558<npost558; ++i558) DosPostEventSem(post558[i558]);
    npost558=0;
    if(more558) goto again558;
}

/* 498: ODIN_WAITSNAP=1: while Z:\WAITSNAP exists (create it with "echo x > Z:\WAITSNAP" while the
 * program hangs) every thread that sleeps in an SRW lock or condition variable is written to
 * Z:\ODINWAIT.LOG: tid, name, kind (1 SRW, 0 CV), key address, word at the key, ms waiting,
 * and the first return addresses of its stack. The file is deleted after each dump. */
/* 499: what each thread is waiting for in WaitForSingleObject/MultipleObjects (set by kobjects.cpp) */
struct CurWait499 { ULONG kind, h[4], cnt, timeout, ra; unsigned long long tsc; };
static CurWait499 curWait499[THRN_MAX];
extern "C" void OdinCurWaitSet(ULONG kind, ULONG h, ULONG cnt, ULONG timeout, ULONG ra, const void *hs)
{
    ULONG tid = OdinCurrentTid(), i;
    if(tid >= THRN_MAX) return;
    CurWait499 *c = &curWait499[tid];
    c->kind = 0;
    c->cnt = cnt; c->timeout = timeout; c->ra = ra;
    c->h[0] = c->h[1] = c->h[2] = c->h[3] = 0;
    if(hs) { for(i = 0; i < cnt && i < 4; i++) c->h[i] = ((const ULONG *)hs)[i]; }
    else c->h[0] = h;
    c->tsc = stTsc();
    c->kind = kind;
}
extern "C" void OdinCurWaitClear(void)
{
    ULONG tid = OdinCurrentTid();
    if(tid < THRN_MAX) curWait499[tid].kind = 0;
}
extern "C" ULONG OdinHandleType499(ULONG h);
extern "C" void OdinThreadInfo501(ULONG h, ULONG *out);
extern "C" ULONG OdinPipe503Busy(ULONG tid);

static void APIENTRY waitSnapThread(ULONG)
{
    FILESTATUS3 fs;
    for(;;) {
        DosSleep(500);
        if(DosQueryPathInfo((PSZ)"C:\\VAR\\TEMP\\WAITSNAP", FIL_STANDARD, &fs, sizeof(fs)) != 0) continue;
        DosDelete((PSZ)"C:\\VAR\\TEMP\\WAITSNAP");
        OWNODE *list[160]; ULONG cnt = 0, bi;
        for(bi = 0; bi < OW_BUCKETS; bi++) {
            owLockB(bi);
            for(OWNODE *n = owHead[bi]; n && cnt < 160; n = n->next) list[cnt++] = n;
            owUnlockB(bi);
        }
        ULONG nowMs = 0;
        DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &nowMs, sizeof(nowMs));
        unsigned long long nowTsc = stTsc();
        {   char b[64]; ULONG n = 0; const char *q = "WAITSNAP498 ms count ";
            while(*q) b[n++] = *q++;
            crashHex(b, &n, nowMs); crashHex(b, &n, cnt);
            b[n++] = 13; b[n++] = 10; crashWrite("C:\\VAR\\TEMP\\ODINWAIT.LOG", b, n); }
        for(ULONG i = 0; i < cnt; i++) {
            OWNODE *w = list[i];
            ULONG tid = (ULONG)(w - owNode);
            char b[480]; ULONG n = 0;
            const char *q = "WAIT498 tid kind key word ageMs ";
            while(*q) b[n++] = *q++;
            crashHex(b, &n, tid); crashHex(b, &n, w->regKind);
            crashHex(b, &n, (ULONG)w->key);
            crashHex(b, &n, profReadable((ULONG)w->key) ? *(volatile ULONG *)w->key : 0xDEADDEAD);
            crashHex(b, &n, stTscPerMs ? (ULONG)((nowTsc - w->regTsc) / stTscPerMs) : 0);
            if(tid < THRN_MAX) { for(ULONG k = 0; k < THRN_LEN && g_thrName[tid][k] && n < 120; k++) b[n++] = g_thrName[tid][k] == ' ' ? '_' : g_thrName[tid][k]; }
            b[n++] = ' ';
            if(tid && DosSuspendThread(tid) == 0) {
                CONTEXTRECORD ctx; ULONG found = 0, k;
                memset(&ctx, 0, sizeof(ctx));
                ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
                if(DosQueryThreadContext(tid, 1, &ctx) == 0) {
                    ULONG esp = ctx.ctx_RegEsp;
                    for(k = 0; k < 400 && found < 6; k++) {
                        ULONG a = esp + k * 4, v;
                        if(!profReadable(a)) break;
                        v = *(ULONG *)a;
                        if(profIsRet(v)) {
                            char mn[48]; ULONG j;
                            hangModNamePe(v, mn);
                            for(j = 0; mn[j] && n < 440; j++) b[n++] = mn[j];
                            b[n++] = ' ';
                            found++;
                        }
                    }
                }
                DosResumeThread(tid);
            }
            b[n++] = 13; b[n++] = 10;
            crashWrite("C:\\VAR\\TEMP\\ODINWAIT.LOG", b, n);
        }
        for(ULONG tid = 1; tid < THRN_MAX; tid++) {
            CurWait499 *c = &curWait499[tid];
            if(!c->kind) continue;
            CurWait499 cp = *c;
            if(!cp.kind) continue;
            char b[400]; ULONG n = 0, k;
            const char *q = "CW499 tid kind cnt timeoutMs ageMs (handle type)x4 caller ";
            while(*q) b[n++] = *q++;
            crashHex(b, &n, tid); crashHex(b, &n, cp.kind); crashHex(b, &n, cp.cnt); crashHex(b, &n, cp.timeout);
            crashHex(b, &n, stTscPerMs ? (ULONG)((nowTsc - cp.tsc) / stTscPerMs) : 0);
            for(k = 0; k < 4; k++) {
                crashHex(b, &n, cp.h[k]);
                crashHex(b, &n, cp.h[k] ? OdinHandleType499(cp.h[k]) : 0);
            }
            for(k = 0; k < 4; k++) {            /* 501: thread handles: state dup native exitcode */
                if(cp.h[k] && OdinHandleType499(cp.h[k]) == 5) {
                    ULONG ti[4];
                    const char *t5 = "T5 ";
                    while(*t5) b[n++] = *t5++;
                    OdinThreadInfo501(cp.h[k], ti);
                    for(ULONG j = 0; j < 4; j++) crashHex(b, &n, ti[j]);
                }
            }
            {   char mn[48]; ULONG j;
                hangModNamePe(cp.ra, mn);
                for(j = 0; mn[j] && n < 300; j++) b[n++] = mn[j];
                b[n++] = ' ';
                if(tid < THRN_MAX) { for(j = 0; j < THRN_LEN && g_thrName[tid][j] && n < 370; j++) b[n++] = g_thrName[tid][j] == ' ' ? '_' : g_thrName[tid][j]; }
            }
            b[n++] = 13; b[n++] = 10;
            crashWrite("C:\\VAR\\TEMP\\ODINWAIT.LOG", b, n);
        }
        {   /* 502: threads that are in none of the lists above: where do they stand? */
            static char seen[256];
            PTIB pt; PPIB pp;
            ULONG self, t;
            DosGetInfoBlocks(&pt, &pp);
            self = pt->tib_ptib2->tib2_ultid;
            memset(seen, 0, sizeof(seen));
            for(ULONG i = 0; i < cnt; i++) { ULONG x = (ULONG)(list[i] - owNode); if(x < 256) seen[x] = 1; }
            for(t = 1; t < 256; t++) if(curWait499[t].kind) seen[t] = 1;
            for(t = 1; t < 256; t++) {
                if(seen[t] || t == self) continue;
                if(DosSuspendThread(t) != 0) continue;
                CONTEXTRECORD ctx; ULONG found = 0, k;
                char b[480]; ULONG n = 0;
                const char *q = "TH502 tid eip sys ";
                while(*q) b[n++] = *q++;
                memset(&ctx, 0, sizeof(ctx));
                ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
                if(DosQueryThreadContext(t, 1, &ctx) == 0) {
                    ULONG esp = ctx.ctx_RegEsp;
                    char mn[48]; ULONG j;
                    crashHex(b, &n, t); crashHex(b, &n, ctx.ctx_RegEip);
                    {   const char *p5 = "P503 "; while(*p5) b[n++] = *p5++;
                        crashHex(b, &n, OdinPipe503Busy(t)); }
                    hangModNamePe(ctx.ctx_RegEip, mn);
                    for(j = 0; mn[j] && n < 120; j++) b[n++] = mn[j];
                    b[n++] = ' ';
                    if(t < THRN_MAX) { for(j = 0; j < THRN_LEN && g_thrName[t][j] && n < 160; j++) b[n++] = g_thrName[t][j] == ' ' ? '_' : g_thrName[t][j]; }
                    b[n++] = ' ';
                    for(k = 0; k < 400 && found < 8; k++) {
                        ULONG a2 = esp + k * 4, v;
                        if(!profReadable(a2)) break;
                        v = *(ULONG *)a2;
                        if(profIsRet(v)) {
                            hangModNamePe(v, mn);
                            for(j = 0; mn[j] && n < 440; j++) b[n++] = mn[j];
                            b[n++] = ' ';
                            found++;
                        }
                    }
                    DosResumeThread(t);
                    b[n++] = 13; b[n++] = 10;
                    crashWrite("C:\\VAR\\TEMP\\ODINWAIT.LOG", b, n);
                } else DosResumeThread(t);
            }
        }
    }
}

/*****************************************************************************
 * Patch 514/516: ODIN_STALL=<logfile>, where do threads lose wall clock time?
 * T lines:    totals per thread and category, about once a second
 * S lines:    totals per lock call site (waits, and holds of 5 ms or more)
 * LONG lines: a lock wait of 100 ms or more (and any call of 100 ms or more on
 *             a thread that has touched the cookie database)
 * HOLD lines: a lock held 50 ms or more, with what its owner did meanwhile
 * ST lines:   return addresses found on the stack of the LONG/HOLD line before
 * The hooks only fill memory; a thread of its own formats and writes, so that
 * no file is written while a measured lock is held. Times are milliseconds
 * since boot (netlog time base).
 *****************************************************************************/
#include "stall516.h"

#define STL_TIDS    256
#define STL_CATS    20
#define STL_SITES   192
#define STL_HOLDERS 4096
#define STL_EVENTS  256
#define STL_STACK   160
#define STL_ACTS    5           /* srw, cs, wait, memory, file */

static const char *stlName[STL_CATS] = { "srw", "cs", "open", "read", "write", "close",
    "seteof", "flush", "lock", "ck-open", "ck-read", "ck-write", "ck-other", "ck-lock",
    "wait", "valloc", "vfree", "vprot", "hold-srw", "hold-cs" };

struct StlCell   { ULONG n, ticks, max, first, last; };
struct StlSite   { ULONG caller, cat, n, ticks, max, obj, owner; };
struct StlHolder { volatile ULONG lock; ULONG tid, caller, start, cat;
                   ULONG n[STL_ACTS], us[STL_ACTS]; };
struct StlEvent  { ULONG isHold, now, tid, cat, us, obj, caller, owner;
                   ULONG n[STL_ACTS], act[STL_ACTS], nstack, stack[STL_STACK]; };

static int           stlState = -1;
static char          stlPath[260];
static volatile LONG stlLock = 0, stlStarted = 0;
static StlCell       stlCell[STL_TIDS][STL_CATS], stlCellOut[STL_TIDS][STL_CATS];
static StlSite       stlSite[STL_SITES], stlSiteOut[STL_SITES];
static StlHolder     stlHold[STL_HOLDERS];
static StlEvent      stlEv[STL_EVENTS];
static ULONG         stlEvHead = 0, stlEvTail = 0, stlLost = 0;
static ULONG         stlActN[STL_TIDS][STL_ACTS], stlActUs[STL_TIDS][STL_ACTS];
static unsigned char stlCkThread[STL_TIDS];

static ULONG stlTid(void)
{
    PTIB tib = 0;
    PPIB pib = 0;
    DosGetInfoBlocks(&tib, &pib);
    return (tib && tib->tib_ptib2) ? tib->tib_ptib2->tib2_ultid : 0;
}

/* microseconds from the calibrated time stamp counter (wraps every 71 min) */
static ULONG stlNow(void)
{
    return (ULONG)(stTsc() * 1000 / stTscPerMs);
}

static void stlTake(void)
{
    for(int i558=0; __sync_lock_test_and_set(&stlLock, 1); ++i558) DosSleep(i558<4 ? 0 : 1);     /* 558 */
}
static void stlGive(void)
{
    __sync_lock_release(&stlLock);
}

/* The writer is a plain OS/2 thread: no C runtime there. Knows %lu, %08lx,
 * %s and %.Ns, which is all that is used below. */
static int stlFmt(char *out, const char *f, ...)
{
    __builtin_va_list ap;
    char *o = out;
    __builtin_va_start(ap, f);
    while(*f) {
        if(*f != '%') { *o++ = *f++; continue; }
        ++f;
        int prec = -1;
        if(*f == '.') for(prec = 0, ++f; *f >= '0' && *f <= '9'; ++f) prec = prec * 10 + (*f - '0');
        if(*f == 's') {
            const char *s = __builtin_va_arg(ap, const char *);
            while(*s && prec != 0) { *o++ = *s++; --prec; }
            ++f;
            continue;
        }
        int hex = 0, width = 0;
        if(*f == '0') { hex = 1; while(*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0'); }
        if(*f == 'l') ++f;
        if(*f == 'x') hex = 1;
        ULONG v = __builtin_va_arg(ap, ULONG), base = hex ? 16 : 10;
        char d[12];
        int n = 0;
        do { d[n++] = "0123456789abcdef"[v % base]; v /= base; } while(v);
        while(n < width && n < (int)sizeof(d)) d[n++] = '0';
        while(n) *o++ = d[--n];
        ++f;
    }
    *o = 0;
    __builtin_va_end(ap);
    return (int)(o - out);
}

static void stlWhere(ULONG addr, char *out)
{
    hangModName(addr, out);
    if(!out[0]) hangModNamePe(addr, out);
    if(!out[0]) strcpy(out, "?");
}

#define STL_FLUSH() if(used > sizeof(out) - 600) { OdinSlowIoWrite(stlPath, out, used); used = 0; }
static char stlOut[16384];
#define out stlOut

static void stlWriteEvents(void)
{
    static StlEvent e;
    ULONG used = 0;
    char where[96];

    for(;;) {
        stlTake();
        if(stlEvTail == stlEvHead) { stlGive(); break; }
        memcpy(&e, &stlEv[stlEvTail % STL_EVENTS], sizeof(e));
        stlEvTail++;
        stlGive();

        const char *nm = (e.tid < THRN_MAX && *g_thrName[e.tid]) ? g_thrName[e.tid] : "-";
        if(e.isHold) {
            stlWhere(e.caller, where);
            used += stlFmt(out + used, "HOLD %lu tid %lu %s %lu ms obj %08lx at %s %.40s | inside",
                            (unsigned long)e.now, (unsigned long)e.tid, stlName[e.cat],
                            (unsigned long)(e.us / 1000), (unsigned long)e.obj, where, nm);
            static const char *act[STL_ACTS] = { "srw", "cs", "wait", "mem", "file" };
            for(int a = 0; a < STL_ACTS; a++)
                used += stlFmt(out + used, " %s %lu/%lu", act[a],
                                (unsigned long)e.n[a], (unsigned long)e.act[a]);
            used += stlFmt(out + used, "\r\n");
        } else {
            strcpy(where, "-");
            if(e.caller) stlWhere(e.caller, where);
            used += stlFmt(out + used, "LONG %lu tid %lu %s %lu ms obj %08lx owner %lu at %s %.40s\r\n",
                            (unsigned long)e.now, (unsigned long)e.tid, stlName[e.cat],
                            (unsigned long)(e.us / 1000), (unsigned long)e.obj,
                            (unsigned long)e.owner, where, nm);
        }
        /* only addresses inside Windows (PE) modules are of interest here */
        ULONG found = 0;
        for(ULONG k = 0; k < e.nstack && found < 14; k++) {
            if(e.stack[k] < 0x10000) continue;
            where[0] = 0;
            hangModNamePe(e.stack[k], where);
            if(!where[0]) continue;
            used += stlFmt(out + used, "%s %s", found ? "" : "ST", where);
            found++;
        }
        if(found) used += stlFmt(out + used, "\r\n");
        STL_FLUSH();
    }
    if(used) OdinSlowIoWrite(stlPath, out, used);
}

extern "C" int OdinVf559Text(char *text, ULONG now);          /* 559, virtual.cpp */
extern "C" int OdinVt562Text(char *text, ULONG now, int room); /* 562, virtual.cpp */
extern "C" int OdinHighMap570(char *text, ULONG now, int room);    /* 570, oslibmem.cpp */
static void stlDump(ULONG now, ULONG span)
{
    ULONG used = 0, i, c;
    char where[96];

    stlTake();
    memcpy(stlCellOut, stlCell, sizeof(stlCell));
    memcpy(stlSiteOut, stlSite, sizeof(stlSite));
    memset(stlCell, 0, sizeof(stlCell));
    memset(stlSite, 0, sizeof(stlSite));
    stlGive();

    used += stlFmt(out + used, "DUMP %lu span %lu lost %lu\r\n",
                    (unsigned long)now, (unsigned long)span, (unsigned long)stlLost);
    used += stlFmt(out + used, "DCC %lu put %lu hit %lu\r\n", (unsigned long)now,
                    (unsigned long)g_stDccPut, (unsigned long)g_stDccHit);
    used += OdinVf559Text(out + used, now);
    used += OdinVt562Text(out + used, now, 4000);
    used += OdinHighMap570(out + used, now, 4000);
    for(i = 0; i < STL_TIDS; i++)
        for(c = 0; c < STL_CATS; c++) {
            StlCell *e = &stlCellOut[i][c];
            if(!e->n) continue;
            /* calls below 1 ms in total would only bloat the log */
            if(((c >= 2 && c <= 8) || c >= 14) && e->ticks < 1000) continue;
            const char *nm = (i < THRN_MAX && *g_thrName[i]) ? g_thrName[i] : "-";
            used += stlFmt(out + used, "T %lu tid %lu %s n %lu us %lu maxus %lu first %lu last %lu %.40s\r\n",
                            (unsigned long)now, (unsigned long)i, stlName[c], (unsigned long)e->n,
                            (unsigned long)e->ticks, (unsigned long)e->max,
                            (unsigned long)e->first, (unsigned long)e->last, nm);
            STL_FLUSH();
        }
    for(i = 0; i < STL_SITES; i++) {
        StlSite *s = &stlSiteOut[i];
        if(!s->n || s->ticks < 1000) continue;
        stlWhere(s->caller, where);
        used += stlFmt(out + used, "S %lu %s at %s n %lu us %lu maxus %lu obj %08lx owner %lu\r\n",
                        (unsigned long)now, stlName[s->cat], where, (unsigned long)s->n,
                        (unsigned long)s->ticks, (unsigned long)s->max,
                        (unsigned long)s->obj, (unsigned long)s->owner);
        STL_FLUSH();
    }
    if(used) OdinSlowIoWrite(stlPath, out, used);
}
#undef out
#undef STL_FLUSH

static void APIENTRY stlWriter(ULONG arg)
{
    ULONG last = 0, now = 0;
    DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &last, sizeof(last));
    for(;;) {
        DosSleep(250);
        stlWriteEvents();
        DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &now, sizeof(now));
        if(now - last >= 1000) { stlDump(now, now - last); last = now; }
    }
}

/* 0 = switched off, otherwise the start stamp to hand to OdinStallEnd */
extern "C" ULONG OdinStallBegin(void)
{
    if(stlState < 0) {
        const char *p = getenv("ODIN_STALL");
        int on = 0;
        if(p && *p && strlen(p) < sizeof(stlPath)) {
            strcpy(stlPath, p);
            on = 1;
        }
        stlState = on;
    }
    /* the counter is calibrated by the watcher thread shortly after start */
    if(!stlState || !stTscPerMs) return 0;
    if(!stlStarted && __sync_bool_compare_and_swap(&stlStarted, 0, 1)) {
        TID t = 0;
        DosCreateThread(&t, (PFNTHREAD)stlWriter, 0, 0, 65536);
    }
    return stlNow() | 1;
}

/* under stlLock: a free event record with the caller's stack, or NULL */
static StlEvent *stlNewEvent(void)
{
    PTIB tib = 0;
    PPIB pib = 0;
    ULONG here = 0, top, *sp = &here;
    if(stlEvHead - stlEvTail >= STL_EVENTS) { stlLost++; return 0; }
    StlEvent *e = &stlEv[stlEvHead % STL_EVENTS];
    memset(e, 0, sizeof(*e));
    DosGetInfoBlocks(&tib, &pib);
    top = tib ? (ULONG)tib->tib_pstacklimit : 0;
    if(top > (ULONG)sp && top - (ULONG)sp < 0x1000000UL) {
        ULONG words = (top - (ULONG)sp) / 4;
        if(words > STL_STACK) words = STL_STACK;
        memcpy(e->stack, sp, words * 4);
        e->nstack = words;
    }
    return e;
}

static int stlAct(int cat)
{
    if(cat <= 1) return cat;
    if(cat == STALL_WAIT) return 2;
    if(cat >= STALL_VALLOC && cat <= STALL_VPROTECT) return 3;
    if(cat >= 2 && cat <= 13) return 4;
    return -1;
}

/* under stlLock */
static void stlAccount(int cat, ULONG tid, ULONG ticks, ULONG now, ULONG obj,
                       ULONG caller, ULONG owner)
{
    ULONG i;
    if(tid < STL_TIDS) {
        StlCell *e = &stlCell[tid][cat];
        if(!e->n) e->first = now;
        e->n++;
        e->ticks += ticks;
        if(ticks > e->max) e->max = ticks;
        e->last = now;
    }
    if(!caller) return;
    for(i = 0; i < STL_SITES; i++) {
        StlSite *s = &stlSite[i];
        if(s->n && (s->caller != caller || s->cat != (ULONG)cat)) continue;
        s->caller = caller; s->cat = cat; s->n++; s->ticks += ticks;
        if(ticks >= s->max) { s->max = ticks; s->obj = obj; s->owner = owner; }
        return;
    }
    stlLost++;
}

extern "C" void OdinStallEnd(int cat, ULONG start, ULONG obj, ULONG caller, ULONG owner)
{
    if(!start || cat < 0 || cat >= STL_CATS) return;
    ULONG ticks = stlNow() - start;
    ULONG now = 0;
    DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &now, sizeof(now));
    if((long)ticks < 0) ticks = 0;             /* start was forced odd */
    ULONG tid = stlTid();
    int isLock = cat <= 1, a = stlAct(cat);

    stlTake();
    stlAccount(cat, tid, ticks, now, obj, isLock ? caller : 0, owner);
    if(tid < STL_TIDS) {
        if(a >= 0) { stlActN[tid][a]++; stlActUs[tid][a] += ticks; }
        if(cat >= 9 && cat <= 13) stlCkThread[tid] = 1;
    }
    if(ticks >= 100000 && (isLock || (tid < STL_TIDS && stlCkThread[tid]))) {
        StlEvent *e = stlNewEvent();
        if(e) {
            e->now = now; e->tid = tid; e->cat = cat; e->us = ticks;
            e->obj = obj; e->caller = caller; e->owner = owner;
            stlEvHead++;
        }
    }
    stlGive();
}

static ULONG stlSlot(const volatile void *lock)
{
    ULONG k = (ULONG)lock;
    return ((k >> 2) ^ (k >> 14)) & (STL_HOLDERS - 1);
}

/* the lock has just been taken */
extern "C" void OdinHoldAcquired(int isCs, const volatile void *lock, ULONG caller)
{
    if(!stlState || !OdinStallBegin()) return;
    ULONG tid = stlTid();
    StlHolder *h = &stlHold[stlSlot(lock)];
    if(tid >= STL_TIDS) return;
    if(h->lock == (ULONG)lock && h->tid == tid) return;   /* recursive entry */
    h->lock = 0;
    h->tid = tid; h->caller = caller; h->cat = isCs ? 19 : 18;
    for(int a = 0; a < STL_ACTS; a++) { h->n[a] = stlActN[tid][a]; h->us[a] = stlActUs[tid][a]; }
    h->start = stlNow();
    h->lock = (ULONG)lock;
}

/* thread id of the recorded owner, 0 = not known */
extern "C" ULONG OdinHoldOwner(const volatile void *lock)
{
    if(stlState <= 0) return 0;
    StlHolder *h = &stlHold[stlSlot(lock)];
    return h->lock == (ULONG)lock ? h->tid : 0;
}

/* the lock is about to be released by its owner */
extern "C" void OdinHoldRelease(const volatile void *lock)
{
    if(stlState <= 0 || !stTscPerMs) return;
    StlHolder *h = &stlHold[stlSlot(lock)];
    if(h->lock != (ULONG)lock) return;
    ULONG tid = stlTid();
    if(h->tid != tid || tid >= STL_TIDS) return;
    ULONG ticks = stlNow() - h->start;
    h->lock = 0;
    if((long)ticks < 0 || ticks < 5000) return;

    ULONG now = 0;
    DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &now, sizeof(now));
    stlTake();
    stlAccount(h->cat, tid, ticks, now, (ULONG)lock, h->caller, tid);
    if(ticks >= 50000) {
        StlEvent *e = stlNewEvent();
        if(e) {
            e->isHold = 1;
            e->now = now; e->tid = tid; e->cat = h->cat; e->us = ticks;
            e->obj = (ULONG)lock; e->caller = h->caller;
            for(int a = 0; a < STL_ACTS; a++) {
                e->n[a] = stlActN[tid][a] - h->n[a];
                e->act[a] = (stlActUs[tid][a] - h->us[a]) / 1000;
            }
            stlEvHead++;
        }
    }
    stlGive();
}

/* Patch 580: lines for ODINVIZ.LOG.
 * VZC: per CPU, per mille of the time: idle, busy, interrupts. DosQuerySysState (VZT lines) counts the
 *      idle time as kernel time of the thread that waited last, so it cannot tell the load.
 * VZL: threads that were woken: count, total and buckets of the time until they ran.
 * VZW: waits (kind 0) and sleeps (kind 1) of up to 50 ms that ended by their timeout: asked, real, 16 ms late. */
static int viz580Text(char *out, ULONG pid, ULONG stamp)
{
    static Perf423Proc fn = NULL;
    static ULONG cpus = 0, rc = 0;
    static Perf423Cpu p0[64], p1[64];
    static Lat580 l0[THRN_MAX];
    static ULONG w0[STT_MAX][2][5], wd[STT_MAX][2][5];
    static ULONG ld[THRN_MAX][8];
    int n = 0, i, k, j;
    if(!stamp) {
        if(DosQuerySysInfo(26, 26, &cpus, sizeof(cpus)) || cpus > 64) cpus = 0;
        if(cpus) fn = perf424Resolve(0, pid, &rc, 0);
    }
    if(fn) {
        memset(p1, 0, sizeof(p1));
        rc = fn(0x63, (ULONG)p1, 0, 0);
        if(rc) { n += stlFmt(out + n, "VZC error %lu\r\n", (unsigned long)rc); fn = NULL; }
        else if(stamp) for(i = 0; i < (int)cpus; i++) {
            unsigned long long d[4];
            for(k = 0; k < 4; k++) d[k] = perf423Value(p1[i], k * 2) - perf423Value(p0[i], k * 2);
            if(!d[0] || d[1] > d[0] || d[2] > d[0] || d[3] > d[0]) n += stlFmt(out + n, "VZC cpu %lu bad\r\n", (unsigned long)i);
            else n += stlFmt(out + n, "VZC cpu %lu idle %lu busy %lu intr %lu\r\n", (unsigned long)i,
                             (unsigned long)(1000.0 * (double)d[1] / (double)d[0]), (unsigned long)(1000.0 * (double)d[2] / (double)d[0]),
                             (unsigned long)(1000.0 * (double)d[3] / (double)d[0]));
        }
        memcpy(p0, p1, sizeof(p0));
    }
    else if(!stamp) n += stlFmt(out + n, "VZC no counter, rc %lu\r\n", (unsigned long)rc);
    for(i = 1; i < THRN_MAX; i++) {
        Lat580 v = *(Lat580 *)&lat580[i];
        ld[i][0] = v.n - l0[i].n; ld[i][1] = v.us - l0[i].us;
        for(j = 0; j < 6; j++) ld[i][2 + j] = v.b[j] - l0[i].b[j];
        l0[i] = v;
    }
    for(i = 1; i < STT_MAX; i++) for(k = 0; k < 2; k++) {
        Short423 *p = &short423[i][k];
        ULONG v[5] = { p->count, p->req, p->actual, p->over, p->slow };
        for(j = 0; j < 5; j++) { wd[i][k][j] = v[j] - w0[i][k][j]; w0[i][k][j] = v[j]; }
    }
    if(!stamp) return 0;
    if(hrtCalls582)
        n += stlFmt(out + n, "VZH calls %lu fast %lu slept %lu\r\n",         /* 582, since the last report */
                    (unsigned long)__sync_lock_test_and_set(&hrtCalls582, 0), (unsigned long)__sync_lock_test_and_set(&hrtFast582, 0),
                    (unsigned long)__sync_lock_test_and_set(&hrtSlept582, 0));
    for(k = 0; k < 16; k++) {
        int best = 0;
        for(i = 1; i < THRN_MAX; i++) if(ld[i][0] && (!best || ld[i][1] > ld[best][1])) best = i;
        if(!best) break;
        ULONG *v = ld[best];
        n += stlFmt(out + n, "VZL tid %lu n %lu us %lu b %lu %lu %lu %lu %lu %lu max %lu %.24s\r\n", (unsigned long)best,
                    (unsigned long)v[0], (unsigned long)v[1], (unsigned long)v[2], (unsigned long)v[3], (unsigned long)v[4],
                    (unsigned long)v[5], (unsigned long)v[6], (unsigned long)v[7], (unsigned long)l0[best].max, g_thrName[best]);
        lat580[best].max = 0;
        v[0] = 0;
    }
    for(k = 0; k < 16; k++) {
        int best = 0, bk = 0;
        for(i = 1; i < STT_MAX; i++) for(j = 0; j < 2; j++)
            if(wd[i][j][0] && (!best || wd[i][j][3] > wd[best][bk][3])) { best = i; bk = j; }
        if(!best) break;
        ULONG *v = wd[best][bk];
        n += stlFmt(out + n, "VZW tid %lu kind %lu n %lu asked %lu real %lu late %lu over16 %lu %.24s\r\n", (unsigned long)best,
                    (unsigned long)bk, (unsigned long)v[0], (unsigned long)v[1], (unsigned long)v[2], (unsigned long)v[3],
                    (unsigned long)v[4], best < THRN_MAX ? g_thrName[best] : "");
        v[0] = 0;
    }
    return n;
}

#include "run589.h"

/* Patch 712: starts an OS/2 command line program without a window (detached), for CreateProcess with CREATE_NO_WINDOW
 * or DETACHED_PROCESS (wprocess.cpp). Open32 started a session with a black window, and the caller waited for its end
 * for ever: Eclipse asks "bash" for git and blocked the whole desktop.
 * hStd: OS/2 file handles for stdin, stdout and stderr, 0 = leave it. Returns the process number, 0 = not possible
 * (then nothing has happened, the caller goes the old way). *err = OS/2 error, 0 = not a program for this. */
static volatile int g_bgLock712 = 0;

extern "C" unsigned long OdinStartDetached712(const char *exe, const char *args, const char *env, const char *cwd,
                                              const unsigned long *hStd, unsigned long *err)
{
    ULONG  type = 0, lenArgs, lenEnv = 0, mode[3], newMode, disk = 0, map, cb;
    HFILE  save[3], target;
    char  *mem = NULL, *pArgs, *pEnv = NULL, *pExe, *p, fail[64];
    char   oldDir[CCHMAXPATH + 4];
    BOOL   dirSet = FALSE;
    RESULTCODES res = { 0, 0 };
    APIRET rc;
    int    i;

    *err = 0;
    for(i = 0; i < 3; i++) if(hStd[i] > 0xFFFF) return 0;       /* no OS/2 file handle */
    lenArgs = strlen(exe) + 1 + strlen(args) + 2;
    if(env) { while(env[lenEnv]) lenEnv += strlen(env + lenEnv) + 1; lenEnv++; }
    if(DosAllocMem((PPVOID)&mem, lenArgs + lenEnv + 2 * CCHMAXPATH + 16, PAG_COMMIT | PAG_READ | PAG_WRITE)) return 0;
    pExe = mem;                                                 /* low memory for the OS/2 calls */
    strncpy(pExe, exe, CCHMAXPATH - 1);
    pArgs = mem + CCHMAXPATH;
    strcpy(pArgs, exe);
    strcpy(pArgs + strlen(exe) + 1, args);                      /* memory is zeroed: ends with two zeros */
    if(lenEnv) { pEnv = pArgs + lenArgs + 1; memcpy(pEnv, env, lenEnv); }

    /* 32 bit, text mode or "runs in a window", no DLL, no driver, no DOS or Windows program */
    if(DosQueryAppType((PSZ)pExe, &type) || (type & 0x07) == 3 /* FAPPTYP_WINDOWAPI */ ||
       (type & 0x7F0 /* FAPPTYP_DLL, DOS, PHYSDRV, VIRTDRV, PROTDLL, WINDOWSREAL, WINDOWSPROT */)) {
        DosFreeMem(mem);
        return 0;
    }

    while(__sync_lock_test_and_set(&g_bgLock712, 1)) DosSleep(1);

    if(cwd && cwd[0] && cwd[1] == ':' && !DosQueryCurrentDisk(&disk, &map)) {
        cb = CCHMAXPATH;
        oldDir[0] = (char)('A' + disk - 1); oldDir[1] = ':'; oldDir[2] = '\\';
        if(!DosQueryCurrentDir(disk, (PBYTE)oldDir + 3, &cb)) {
            p = pArgs + lenArgs + 1 + lenEnv + 1;
            strncpy(p, cwd, CCHMAXPATH - 1);
            if(!DosSetDefaultDisk((p[0] & 0xDF) - 'A' + 1)) {
                DosSetCurrentDir((PSZ)p);
                dirSet = TRUE;
            }
        }
    }

    for(i = 0; i < 3; i++) {
        save[i] = (HFILE)-1;
        if(!hStd[i] || hStd[i] == (ULONG)i) continue;
        /* the child must not hold a second handle of the pipe, otherwise the end of it is never seen */
        if(DosQueryFHState(hStd[i], &mode[i])) mode[i] = 0xFFFFFFFF;
        else DosSetFHState(hStd[i], (mode[i] & 0x7080) | OPEN_FLAGS_NOINHERIT);
        if(DosDupHandle(i, &save[i])) save[i] = (HFILE)-2;      /* was not open */
        else if(!DosQueryFHState(save[i], &newMode)) DosSetFHState(save[i], (newMode & 0x7080) | OPEN_FLAGS_NOINHERIT);
    }
    for(i = 0; i < 3; i++) {
        if(save[i] == (HFILE)-1) continue;
        target = i;
        if(!DosDupHandle(hStd[i], &target) && !DosQueryFHState(i, &newMode))
            DosSetFHState(i, newMode & 0x7080 & ~OPEN_FLAGS_NOINHERIT);
    }

    rc = DosExecPgm(fail, sizeof(fail), EXEC_BACKGROUND, (PSZ)pArgs, (PSZ)pEnv, &res, (PSZ)pExe);

    for(i = 0; i < 3; i++) {
        if(save[i] == (HFILE)-1) continue;
        if(save[i] == (HFILE)-2) DosClose(i);
        else {
            target = i;
            DosDupHandle(save[i], &target);
            if(!DosQueryFHState(i, &newMode)) DosSetFHState(i, newMode & 0x7080 & ~OPEN_FLAGS_NOINHERIT);
            DosClose(save[i]);
        }
        if(mode[i] != 0xFFFFFFFF) DosSetFHState(hStd[i], mode[i] & 0x7080);
    }
    if(dirSet) {
        DosSetDefaultDisk(disk);
        DosSetCurrentDir((PSZ)oldDir);
    }
    __sync_lock_release(&g_bgLock712);
    DosFreeMem(mem);
    *err = rc;
    return rc ? 0 : res.codeTerminate;
}
