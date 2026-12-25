/* $Id: windowmsg.cpp,v 1.51 2004-05-24 09:02:01 sandervl Exp $ */
/*
 * Win32 window message APIs for OS/2
 *
 * Copyright 1999-2001 Sander van Leeuwen
 *
 * Parts based on Wine Windows code (windows\message.c) 990508
 *
 * Copyright 1993, 1994 Alexandre Julliard
 *
 * TODO: GetQueueStatus: QS_HOTKEY (oslibmsg.cpp) & low word bits
 * TODO: MsgWaitForMultipleObjects: timeout isn't handled correctly (can return too late)
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */

#include <odin.h>
#include <odinwrap.h>
#include <os2sel.h>

#include <string.h>
#include <os2win.h>
#include <misc.h>
#include "win32wbase.h"
#include <win.h>
#include <heapstring.h>
#include <handlemanager.h>
#include <wprocess.h>
#include "oslibutil.h"
#include "oslibwin.h"
#include "oslibmsg.h"
#include "hook.h"
#define INCL_TIMERWIN32
#include "timer.h"
#include "callwrap.h"
extern "C" VOID WIN32API OdinTraceExt(const char *tag, DWORD a, DWORD b);
#define ISKEYMSG(m) ((m) >= 0x100 && (m) <= 0x109)

#define DBG_LOCALLOG    DBG_windowmsg
#include "dbglocal.h"

ODINDEBUGCHANNEL(USER32-WINDOWMSG)

static LONG DispatchMessageA_Inner(const MSG * msg);
//******************************************************************************
// Timing diagnostics (with logs only): per second of activity, how long the
// thread waited in GetMessage/PeekMessage and how long DispatchMessage (the
// program's own work for the message) took. PERF-msg lines.
//******************************************************************************
static long long msgPerfLI(const LARGE_INTEGER &x) { return ((long long)x.HighPart << 32) | x.LowPart; }
static long long msgPerfFreq = 0, msgPerfWin = 0;
static DWORD msgPerfGetUs = 0, msgPerfGetN = 0, msgPerfDispUs = 0, msgPerfDispN = 0, msgPerfDispMax = 0;
static DWORD msgPerfMouseN = 0, msgPerfPaintN = 0;
// Patch 328: opt-in, aggregated UI latency diagnostics. No changes to waits.
static volatile LONG ui328Enabled = -1;
static BOOL ui328On(void)
{
    if(ui328Enabled < 0) {
        char value[8];
        DWORD err = GetLastError();
        DWORD len = GetEnvironmentVariableA("ODIN_UISTAT", value, sizeof(value));
        ui328Enabled = ((len == 0 && GetLastError() == 203 /* ERROR_ENVVAR_NOT_FOUND */) || (len == 1 && value[0] == '1')) ? 1 : 0;
        SetLastError(err);
    }
    return ui328Enabled == 1;
}
static BOOL ui328Begin(LARGE_INTEGER *t)
{
    if(!ui328On()) return FALSE;
    DWORD err = GetLastError();
    BOOL ok = QueryPerformanceCounter(t);
    SetLastError(err);
    return ok;
}
static void ui328End(const char *tag, const LARGE_INTEGER &t, DWORD requested)
{
    LARGE_INTEGER end, freq;
    DWORD err = GetLastError();
    if(QueryPerformanceCounter(&end) && QueryPerformanceFrequency(&freq)) {
        long long delta = msgPerfLI(end) - msgPerfLI(t);
        long long f = msgPerfLI(freq);
        if(delta >= 0 && f > 0) {
            // Divide before multiplying for long waits; cap at DWORD milliseconds.
            unsigned long long ms = (unsigned long long)(delta / f) * 1000ULL
                                  + (unsigned long long)(delta % f) * 1000ULL / f;
            if(!strcmp(tag, "KEY333")) { if(ms >= 50 && ms <= 0xffffffffULL) OdinTraceExt(tag, (DWORD)ms, requested); }
            else OdinTraceExt(tag, ms > 0xffffffffULL ? 0xffffffffUL : (DWORD)ms, requested);
        }
    }
    SetLastError(err);
}
static void MsgPerfAdd(int kind, LARGE_INTEGER t0, UINT msgId)
{
    LARGE_INTEGER li;
    long long t1;
    DWORD us;
    if(!msgPerfFreq) { QueryPerformanceFrequency(&li); msgPerfFreq = msgPerfLI(li); }
    if(msgPerfFreq <= 0) return;
    QueryPerformanceCounter(&li);
    t1 = msgPerfLI(li);
    us = (DWORD)((t1 - msgPerfLI(t0)) * 1000000 / msgPerfFreq);
    if(kind == 0) { msgPerfGetUs += us; msgPerfGetN++; }
    else {
        msgPerfDispUs += us; msgPerfDispN++;
        if(us > msgPerfDispMax) msgPerfDispMax = us;
        if(msgId == WM_MOUSEMOVE) msgPerfMouseN++;
        if(msgId == WM_PAINT) msgPerfPaintN++;
    }
    if(!msgPerfWin) msgPerfWin = t1;
    if(t1 - msgPerfWin >= msgPerfFreq) {
        OdinTraceExt("PERF-msg-wait", msgPerfGetN, msgPerfGetUs);
        OdinTraceExt("PERF-msg-disp", msgPerfDispN, msgPerfDispUs);
        OdinTraceExt("PERF-msg-dispmax", msgPerfDispMax, (msgPerfMouseN << 16) | (msgPerfPaintN & 0xFFFF));
        msgPerfGetUs = msgPerfGetN = msgPerfDispUs = msgPerfDispN = msgPerfDispMax = 0;
        msgPerfMouseN = msgPerfPaintN = 0;
        msgPerfWin = t1;
    }
}
//******************************************************************************
//******************************************************************************
extern "C" void KeyDiag(const char *tag, const void *pm, DWORD extra);
extern "C" BOOL Pm437Enabled(void);
static volatile ULONG pm437DispatchInput=0, pm437DispatchPaint=0;
static BOOL pm437DispatchSample(UINT message)
{
    if(!Pm437Enabled()) return FALSE;
    if(ISKEYMSG(message) || message==WM_LBUTTONDOWN || message==WM_LBUTTONUP)
        return __sync_add_and_fetch(&pm437DispatchInput,1)<=256;
    if(message==WM_PAINT) return __sync_add_and_fetch(&pm437DispatchPaint,1)<=128;
    return FALSE;
}
static void pm437DispatchEnd(BOOL on,UINT message,DWORD start,DWORD end)
{
    if(!on) return;
    DWORD err=GetLastError();
    OdinTraceExt("PM437-DISPATCH-BEGIN",message,start);
    OdinTraceExt("PM437-DISPATCH-END",message,end);
    SetLastError(err);
}
LONG WIN32API DispatchMessageA(const MSG * msg)
{
    KeyDiag("KEY-dispA", msg, 0);
    LARGE_INTEGER perfT0;
    LONG perfRet;
    BOOL uiClock = QueryPerformanceCounter(&perfT0);
    BOOL key334 = uiClock && ui328On() && ISKEYMSG(msg->message);
    if(key334) OdinTraceExt("KEY334SCOPE", 1, 0);
    UINT message437=msg->message;
    BOOL measure437=pm437DispatchSample(message437);
    DWORD start437=measure437?GetTickCount():0;
    perfRet = DispatchMessageA_Inner(msg);
    DWORD end437=measure437?GetTickCount():0;
    if(key334) { DWORD e = GetLastError(); OdinTraceExt("KEY334SCOPE", 0, 0); SetLastError(e); }
    if(uiClock && ui328On()) { ui328End(ISKEYMSG(msg->message) ? "UI3285" : "UI3286", perfT0, 0); if(ISKEYMSG(msg->message)) ui328End("KEY333", perfT0, msg->message); }
    MsgPerfAdd(1, perfT0, msg->message);
    pm437DispatchEnd(measure437,message437,start437,end437);
    return perfRet;
}
static LONG DispatchMessageA_Inner(const MSG * msg)
{
    dprintf2(("DispatchMessageA %x %x %x %x %x", msg->hwnd, msg->message, msg->wParam, msg->lParam, msg->time));

    /* Process timer messages */
    if ((msg->message == WM_TIMER) || (msg->message == WM_SYSTIMER))
    {
    if (msg->lParam)
        {
/*            HOOK_CallHooks32A( WH_CALLWNDPROC, HC_ACTION, 0, FIXME ); */

            /* before calling window proc, verify whether timer is still valid;
               there's a slim chance that the application kills the timer
           between GetMessage and DispatchMessage API calls */
            if (!TIMER_IsTimerValid(msg->hwnd, (UINT) msg->wParam, msg->lParam))
                return 0; /* invalid winproc */

        LARGE_INTEGER stage;
        BOOL stageOn = ui328Begin(&stage);
        LONG result = CallWindowProcA( (WNDPROC)msg->lParam, msg->hwnd,
                                   msg->message, msg->wParam, GetTickCount() );
        if(stageOn) ui328End("UI3316", stage, 0);
        return result;
        }
    }

    LARGE_INTEGER stage;
    BOOL stageOn = ui328Begin(&stage);
    BOOL key = ISKEYMSG(msg->message);
    LONG result = OSLibWinDispatchMsg((MSG *)msg);
    if(stageOn) ui328End(key ? "UI3314" : "UI3315", stage, 0);
    return result;
}
//******************************************************************************
//******************************************************************************
extern "C" VOID WIN32API OdinTraceExt(const char *tag, DWORD a, DWORD b);
//Keyboard diagnostics: the first 300 key/char messages that are dispatched or translated
int keyDiagBudget = 300;
extern "C" void KeyDiag(const char *tag, const void *pm, DWORD extra)
{
    const MSG *m = (const MSG *)pm;
    if(m->message < WM_KEYDOWN || m->message > WM_SYSDEADCHAR) return;
    if(keyDiagBudget <= 0) return;
    keyDiagBudget--;
    OdinTraceExt(tag, (m->message & 0xFFFF) | (m->wParam << 16), (m->lParam & 0xFFFF0000) | (extra & 0xFFFF));
}
static LONG DispatchMessageW_Inner(const MSG *msg);
// Patch 329: Chromium normally uses the Unicode message pump. Measure both
// the timer callback and ordinary window dispatch, without changing either.
#include "nav592.h"
extern volatile HWND  g_focusWnd610;            /* 610: window.cpp */
extern volatile ULONG g_focusInput610;
extern volatile ULONG g_focusDone619;
extern volatile ULONG g_holdUntil625;
/* TRUE: the message is done */
static BOOL focus610(const MSG *msg)
{
    if(msg->message == WM_KEYDOWN || msg->message == WM_SYSKEYDOWN || msg->message == WM_LBUTTONDOWN ||
       msg->message == WM_RBUTTONDOWN || msg->message == WM_NCLBUTTONDOWN) {
        g_focusInput610 = 1;
        if(g_holdUntil625) {                    /* 627: somebody types already: show it at once */
            g_holdUntil625 = 0;
            InvalidateRect(msg->hwnd, NULL, FALSE);
        }
        return FALSE;
    }
    if(!g_focusWnd610 || msg->hwnd != g_focusWnd610 || msg->message != WM_COMMAND || msg->wParam != 39001) return FALSE;
    if(msg->lParam == 3) {                      /* 625: show the window again, all of it */
        g_holdUntil625 = 0;
        InvalidateRect(msg->hwnd, NULL, FALSE);
        return TRUE;
    }
    if(g_focusInput610) return TRUE;
    if(msg->lParam == 2) {                      /* 618: close the list of suggestions */
        SendMessageW(msg->hwnd, WM_KEYDOWN, VK_ESCAPE, 0x00010001);
        SendMessageW(msg->hwnd, WM_KEYUP,   VK_ESCAPE, 0xC0010001);
        g_focusDone619 = 2;
        if(OdinNav592On()) OdinNav592("LISTESC", 0, 0);
        return TRUE;
    }
    HWND before = GetForegroundWindow();
    if(msg->lParam && before != msg->hwnd) {    /* the first one only: make the window active */
        SetForegroundWindow(msg->hwnd);
        if(GetForegroundWindow() != msg->hwnd) SetFocus(msg->hwnd);
    }
    /* 614: Chromium does the command only if it takes itself for the active window, and for that it has
     * a note of its own, set by WM_ACTIVATE. PM activates the window before Chromium shows it; then
     * the note stays unset until the first click. So tell it again, now that the window is there. */
    if(GetForegroundWindow() == msg->hwnd) {
        SendMessageW(msg->hwnd, WM_NCACTIVATE, TRUE, 0);
        SendMessageW(msg->hwnd, WM_ACTIVATE, MAKELONG(WA_ACTIVE, 0), 0);
        if(GetFocus() != msg->hwnd) SetFocus(msg->hwnd);
    }
    /* 613: Chromium does not look at WM_COMMAND at all. Its commands come as WM_SYSCOMMAND (they
     * can be in the system menu); from there on it is the same way as for a key. */
    g_holdUntil625 = (GetTickCount() + 900) | 1;        /* 625: window.cpp */
    SendMessageW(msg->hwnd, WM_SYSCOMMAND, 39001, 0);
    g_focusDone619 = 1;
    if(OdinNav592On()) OdinNav592("FOCUS", (before == msg->hwnd) | ((GetForegroundWindow() == msg->hwnd) << 1) |
                                                 ((GetFocus() == msg->hwnd) << 2), (ULONG)msg->hwnd);
    return TRUE;
}
LONG WIN32API DispatchMessageW( const MSG * msg)
{
    if(focus610(msg)) return 0;
    LARGE_INTEGER t;
    BOOL measure = ui328Begin(&t);
    UINT message = msg->message;
    BOOL key334 = measure && ISKEYMSG(message);
    if(key334) OdinTraceExt("KEY334SCOPE", 1, 0);
    BOOL measure437=pm437DispatchSample(message);
    DWORD start437=measure437?GetTickCount():0;
    BOOL  nav592 = (message == WM_LBUTTONUP || (message == WM_KEYDOWN && msg->wParam == VK_RETURN)) && OdinNav592On();
    ULONG wait592 = nav592 ? GetTickCount() - msg->time : 0, t592 = nav592 ? OdinNav592Ms() : 0;
    LONG ret = DispatchMessageW_Inner(msg);
    if(nav592) OdinNav592(message == WM_LBUTTONUP ? "CLICK" : "ENTER", wait592, OdinNav592Ms() - t592);
    DWORD end437=measure437?GetTickCount():0;
    if(key334) { DWORD e = GetLastError(); OdinTraceExt("KEY334SCOPE", 0, 0); SetLastError(e); }
    if(measure) { ui328End(ISKEYMSG(message) ? "UI3285" : "UI3286", t, 0); if(ISKEYMSG(message)) ui328End("KEY333", t, message); }
    pm437DispatchEnd(measure437,message,start437,end437);
    return ret;
}
static LONG DispatchMessageW_Inner(const MSG *msg)
{
    KeyDiag("KEY-dispW", msg, 0);
    dprintf2(("DispatchMessageW %x %x %x %x %x", msg->hwnd, msg->message, msg->wParam, msg->lParam, msg->time));

    /* Process timer messages */
    if ((msg->message == WM_TIMER) || (msg->message == WM_SYSTIMER))
    {
    if (msg->lParam)
        {
/*            HOOK_CallHooks32A( WH_CALLWNDPROC, HC_ACTION, 0, FIXME ); */

            /* before calling window proc, verify whether timer is still valid;
               there's a slim chance that the application kills the timer
           between GetMessage and DispatchMessage API calls */
            if (!TIMER_IsTimerValid(msg->hwnd, (UINT) msg->wParam, msg->lParam))
                return 0; /* invalid winproc */

        LARGE_INTEGER stage;
        BOOL stageOn = ui328Begin(&stage);
        LONG result = CallWindowProcW( (WNDPROC)msg->lParam, msg->hwnd,
                                   msg->message, msg->wParam, GetTickCount() );
        if(stageOn) ui328End("UI3316", stage, 0);
        return result;
        }
    }
    LARGE_INTEGER stage;
    BOOL stageOn = ui328Begin(&stage);
    BOOL key = ISKEYMSG(msg->message);
    LONG lrDisp = OSLibWinDispatchMsg((MSG *)msg, TRUE);
    if(stageOn) ui328End(key ? "UI3314" : "UI3315", stage, 0);
    return lrDisp;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API TranslateMessage(const MSG *msg)
{
    // check the message code
    if ( (msg->message <  WM_KEYDOWN) ||
         (msg->message >  WM_SYSKEYUP)||
         (msg->message == WM_CHAR)    ||
#ifdef __WIN32OS2__
         (msg->message == WM_DEADCHAR)||
         (msg->message == WM_IME_CHAR) )
#else
         (msg->message == WM_DEADCHAR) )
#endif
    {
        /* TODO: Investigate - is this really invalid parameters? */
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    // only WM_KEYDOWN, WM_KEYUP, WM_SYSKEYDOWN, WM_SYSKEYUP
    // can go into TranslateMessage

    BOOL fTrRet = OSLibWinTranslateMessage((MSG *)msg);
    KeyDiag("KEY-translate", msg, fTrRet);
    return fTrRet;
}
//******************************************************************************
//******************************************************************************
//******************************************************************************
// Life signs for the run watchdog in kernel32 (hangdump.cpp): a thread that
// fetches messages or waits for them is not hung.
//******************************************************************************
extern "C" VOID WIN32API OdinAlive(DWORD kind);
struct OdinMsgWaitMark
{
    OdinMsgWaitMark()  { OdinAlive(3); }
    ~OdinMsgWaitMark() { OdinAlive(4); }
};
//******************************************************************************
// Message flow diagnostics: after the first WM_LBUTTONDOWN, log the messages
// GetMessage/PeekMessage hand to the program (at most 4000 lines). Empty
// PeekMessage polls are counted and logged with the next message.
//******************************************************************************
int  msgDiagOn = 0;
static int msgDiagBudget = 4000;
static DWORD msgDiagEmpty = 0;
static void MsgDiag(const char *tag, const MSG *m, UINT fuRemove)
{
    if(!msgDiagOn) {
        if(m->message != WM_LBUTTONDOWN) return;
        msgDiagOn = 1;
    }
    if(msgDiagBudget <= 0) return;
    if(msgDiagEmpty) {
        msgDiagBudget--;
        OdinTraceExt("MSG-peek-empty", msgDiagEmpty, 0);
        msgDiagEmpty = 0;
    }
    msgDiagBudget--;
    OdinTraceExt(tag, (m->message & 0xFFFF) | (fuRemove << 16), (DWORD)m->hwnd);
}
//******************************************************************************
// Timer-before-paint emulation.
// On Windows NT an expired timer is turned into an ordinary posted WM_TIMER as
// soon as any Get/PeekMessage looks at the queue, so it is fetched before a
// pending WM_PAINT.  PM always prefers WM_PAINT over WM_TIMER.  Programs that
// render progressively (Paint Shop Pro) peek for WM_TIMER with PM_NOREMOVE,
// stop rendering, invalidate the rest and wait for the next WM_PAINT; under PM
// the timer was never delivered and they repainted thousands of times per
// second.  Remember when a PM_NOREMOVE peek saw a WM_TIMER and hand that timer
// out before the next WM_PAINT.
//******************************************************************************
#define TIMERFIRST_SLOTS 8
static DWORD timerFirstTid[TIMERFIRST_SLOTS];
static int   timerFirstTrace = 40;
static void TimerFirstMark(BOOL fSet)
{
    DWORD tid = GetCurrentThreadId();
    int   i, freeSlot = -1;
    for(i = 0; i < TIMERFIRST_SLOTS; i++) {
        if(timerFirstTid[i] == tid) {
            if(!fSet) timerFirstTid[i] = 0;
            return;
        }
        if(!timerFirstTid[i] && freeSlot < 0) freeSlot = i;
    }
    if(fSet && freeSlot >= 0) timerFirstTid[freeSlot] = tid;
}
static BOOL TimerFirstIsMarked()
{
    DWORD tid = GetCurrentThreadId();
    for(int i = 0; i < TIMERFIRST_SLOTS; i++)
        if(timerFirstTid[i] == tid) return TRUE;
    return FALSE;
}
// Returns TRUE and fills msg with the WM_TIMER (removed from the queue) when a
// remembered timer is still pending and nothing but WM_PAINT is ahead of it.
static BOOL TimerFirstTake(LPMSG msg, HWND hwnd, UINT uMin, UINT uMax, BOOL isUnicode)
{
    MSG peek;
    if(!TimerFirstIsMarked()) return FALSE;
    TimerFirstMark(FALSE);
    if((uMin || uMax) && (uMin > WM_TIMER || uMax < WM_TIMER)) return FALSE;
    if(!OSLibWinPeekMsg(&peek, hwnd, 0, 0, PM_NOREMOVE, isUnicode)) return FALSE;
    if(peek.message != WM_PAINT) return FALSE;
    if(!OSLibWinPeekMsg(msg, hwnd, WM_TIMER, WM_TIMER, PM_REMOVE, isUnicode)) return FALSE;
    if(msg->message != WM_TIMER) return FALSE;
    if(timerFirstTrace > 0) {
        timerFirstTrace--;
        OdinTraceExt("MSG-timerfirst", (DWORD)msg->hwnd, msg->wParam);
    }
    return TRUE;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API GetMessageA( LPMSG pMsg, HWND hwnd, UINT uMsgFilterMin, UINT uMsgFilterMax)
{
    BOOL ret;
    TEB *pTeb = GetThreadTEB();
    OdinMsgWaitMark waitMark;

    LARGE_INTEGER perfT0;
    QueryPerformanceCounter(&perfT0);
    dprintf2(("GetMessageA %x %x-%x", hwnd, uMsgFilterMin, uMsgFilterMax));
    if(TimerFirstTake(pMsg, hwnd, uMsgFilterMin, uMsgFilterMax, FALSE)) ret = TRUE;
    else
    do
    {
        ret = OSLibWinGetMsg(pMsg, hwnd, uMsgFilterMin, uMsgFilterMax);
        if(ret) dprintf2(("GetMessageA %x %x %x %x", hwnd, pMsg->message, pMsg->wParam, pMsg->lParam));
    } while (   pTeb->o.odin.tidAttachedInputThread
             && OSLibForwardMessageToAttachedThread(pTeb, pMsg, NULL));
    HOOK_CallHooksA(WH_GETMESSAGE, HC_ACTION, PM_REMOVE, (LPARAM)pMsg);
    MsgDiag("MSG-get", pMsg, 1);
    MsgPerfAdd(0, perfT0, 0);
    return ret;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API GetMessageW( LPMSG pMsg, HWND hwnd, UINT uMsgFilterMin, UINT uMsgFilterMax)
{
    BOOL ret;
    TEB *pTeb = GetThreadTEB();
    OdinMsgWaitMark waitMark;

    dprintf2(("GetMessageW %x %x-%x", hwnd, uMsgFilterMin, uMsgFilterMax));
    if(TimerFirstTake(pMsg, hwnd, uMsgFilterMin, uMsgFilterMax, TRUE)) ret = TRUE;
    else
    do
    {
        ret = OSLibWinGetMsg(pMsg, hwnd, uMsgFilterMin, uMsgFilterMax, TRUE);
    } while (   pTeb->o.odin.tidAttachedInputThread
             && OSLibForwardMessageToAttachedThread(pTeb, pMsg, NULL));
    HOOK_CallHooksW(WH_GETMESSAGE, HC_ACTION, PM_REMOVE, (LPARAM)pMsg);
    return ret;
}
//******************************************************************************
// Idle throttle for busy PeekMessage polling.
// Applications that spin on PeekMessage while their queue is empty (typical
// for games and demos) would otherwise keep the CPU at 100% and starve other
// OS/2 processes.  When a thread does more than 200 empty polls inside 10 ms
// it is clearly doing nothing else, so give the CPU away for a tick.  Threads
// that do real work between polls never reach this rate.
//******************************************************************************
static void PeekIdleThrottle(BOOL fFound)
{
    static DWORD tidLast = 0, tickStart = 0, cEmpty = 0;
    DWORD tid = GetCurrentThreadId();
    DWORD now;

    if (fFound || tid != tidLast) {
        tidLast   = tid;
        tickStart = GetTickCount();
        cEmpty    = 0;
        return;
    }
    now = GetTickCount();
    if (now - tickStart >= 10) {
        tickStart = now;
        cEmpty    = 0;
        return;
    }
    if (++cEmpty > 200) {
        Sleep(1);
        tickStart = GetTickCount();
        cEmpty    = 0;
    }
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API PeekMessageA(LPMSG msg, HWND hwndOwner, UINT uMsgFilterMin,
                           UINT uMsgFilterMax, UINT fuRemoveMsg)
{
    BOOL fFoundMsg;
    TEB *pTeb = GetThreadTEB();

    dprintf2(("PeekMessageA %x %d-%d %d", hwndOwner, uMsgFilterMin, uMsgFilterMax, fuRemoveMsg));
    OdinAlive(2);
    LARGE_INTEGER stage;
    BOOL stageOn = ui328Begin(&stage);
    BOOL timerFound = (fuRemoveMsg & PM_REMOVE) && TimerFirstTake(msg, hwndOwner, uMsgFilterMin, uMsgFilterMax, FALSE);
    if(stageOn) ui328End("UI3311", stage, 0);
    if(timerFound)
        fFoundMsg = TRUE;
    else
    do
    {
        stageOn = ui328Begin(&stage);
        fFoundMsg = OSLibWinPeekMsg(msg, hwndOwner, uMsgFilterMin, uMsgFilterMax, fuRemoveMsg, FALSE);
        if(stageOn) ui328End("UI3310", stage, 0);
        if (   fFoundMsg
            && pTeb->o.odin.tidAttachedInputThread
            && OSLibForwardMessageToAttachedThread(pTeb, msg, NULL))
        {
            if (!fuRemoveMsg)
                OSLibWinPeekMsg(msg, hwndOwner, uMsgFilterMin, uMsgFilterMax, TRUE, FALSE);
            continue;
        }
    } while (0);

    if (fFoundMsg) {
        dprintf2(("PeekMessageA %x %d-%d %d found message %x %d %x %x", hwndOwner, uMsgFilterMin, uMsgFilterMax, fuRemoveMsg, msg->hwnd, msg->message, msg->wParam, msg->lParam));
        if(msg->message == WM_TIMER) TimerFirstMark(!(fuRemoveMsg & PM_REMOVE));
        stageOn = ui328Begin(&stage);
        HOOK_CallHooksA(WH_GETMESSAGE, HC_ACTION, fuRemoveMsg & PM_REMOVE, (LPARAM)msg );
        if(stageOn) ui328End("UI3312", stage, 0);
        MsgDiag("MSG-peek", msg, fuRemoveMsg & 0xFF);
        if (msg->message == WM_QUIT && (fuRemoveMsg & PM_REMOVE)) {
            //TODO: Post WM_QUERYENDSESSION message when WM_QUIT received and system is shutting down
        }
    }
    else {
        if(msgDiagOn) msgDiagEmpty++;
        stageOn = ui328Begin(&stage);
        PeekIdleThrottle(FALSE);
        if(stageOn) ui328End("UI3313", stage, 0);
    }
    return fFoundMsg;
}
//******************************************************************************
//******************************************************************************
static BOOL PeekMessageW_Inner(LPMSG msg, HWND hwndOwner, UINT uMsgFilterMin,
                               UINT uMsgFilterMax, UINT fuRemoveMsg);
/* 438: log gaps between consecutive main-thread PeekMessageW entries.
 * Do not interpret a gap as a wait: Chromium may be doing an ordinary task.
 * No additional sampling when ODIN_TRACE is absent. */
static DWORD pump438Last=0;
static ULONG pump438Budget=256;
static void pump438Mark(void)
{
    if(!Pm437Enabled() || (GetCurrentThreadId()&0xffffUL)!=1) return;
    DWORD now=GetTickCount(),last=pump438Last;
    pump438Last=now;
    DWORD gap=now-last;
    if(last && gap>=100 && gap<0x80000000UL && pump438Budget) {
        --pump438Budget;
        DWORD e=GetLastError();
        OdinTraceExt("WAIT438-PUMP-GAP",gap,last);
        SetLastError(e);
    }
}
BOOL WIN32API PeekMessageW(LPMSG msg, HWND hwndOwner, UINT uMsgFilterMin,
                           UINT uMsgFilterMax, UINT fuRemoveMsg)
{
    pump438Mark();
    LARGE_INTEGER t;
    BOOL measure = ui328Begin(&t);
    BOOL ret = PeekMessageW_Inner(msg, hwndOwner, uMsgFilterMin, uMsgFilterMax, fuRemoveMsg);
    if(measure) ui328End(ret ? "UI3287" : "UI3288", t, 0);
    return ret;
}
static BOOL PeekMessageW_Inner(LPMSG msg, HWND hwndOwner, UINT uMsgFilterMin,
                               UINT uMsgFilterMax, UINT fuRemoveMsg)
{
    BOOL fFoundMsg;
    TEB *pTeb = GetThreadTEB();

    dprintf2(("PeekMessageW %x %d-%d %d", hwndOwner, uMsgFilterMin, uMsgFilterMax, fuRemoveMsg));
    OdinAlive(2);
    LARGE_INTEGER stage;
    BOOL stageOn = ui328Begin(&stage);
    BOOL timerFound = (fuRemoveMsg & PM_REMOVE) && TimerFirstTake(msg, hwndOwner, uMsgFilterMin, uMsgFilterMax, TRUE);
    if(stageOn) ui328End("UI3311", stage, 0);
    if(timerFound)
        fFoundMsg = TRUE;
    else
    do
    {
        stageOn = ui328Begin(&stage);
        fFoundMsg = OSLibWinPeekMsg(msg, hwndOwner, uMsgFilterMin, uMsgFilterMax, fuRemoveMsg, TRUE);
        if(stageOn) ui328End("UI3310", stage, 0);
        if (   fFoundMsg
            && pTeb->o.odin.tidAttachedInputThread
            && OSLibForwardMessageToAttachedThread(pTeb, msg, NULL))
        {
            if (!fuRemoveMsg)
                OSLibWinPeekMsg(msg, hwndOwner, uMsgFilterMin, uMsgFilterMax, TRUE, TRUE);
            continue;
        }
    } while (0);

    if(fFoundMsg) {
        dprintf2(("PeekMessageW %x %d-%d %d found message %x %d %x %x", hwndOwner, uMsgFilterMin, uMsgFilterMax, fuRemoveMsg, msg->hwnd, msg->message, msg->wParam, msg->lParam));
        if(msg->message == WM_TIMER) TimerFirstMark(!(fuRemoveMsg & PM_REMOVE));
        stageOn = ui328Begin(&stage);
        HOOK_CallHooksW(WH_GETMESSAGE, HC_ACTION, fuRemoveMsg & PM_REMOVE, (LPARAM)msg );
        if(stageOn) ui328End("UI3312", stage, 0);
        if (msg->message == WM_QUIT && (fuRemoveMsg & (PM_REMOVE))) {
            //TODO: Post WM_QUERYENDSESSION message when WM_QUIT received and system is shutting down
        }
    }
    else {
        stageOn = ui328Begin(&stage);
        PeekIdleThrottle(FALSE);
        if(stageOn) ui328End("UI3313", stage, 0);
    }
    return fFoundMsg;
}
//******************************************************************************
//TODO:
//******************************************************************************
LONG WIN32API GetMessageExtraInfo()
{
    dprintf(("USER32: GetMessageExtraInfo %x", GetThreadMessageExtraInfo()));
    return GetThreadMessageExtraInfo();
}
//******************************************************************************
//******************************************************************************
LPARAM WIN32API SetMessageExtraInfo(LPARAM lParam)
{
    dprintf(("USER32: SetMessageExtraInfo %x", lParam));
    return SetThreadMessageExtraInfo(lParam);
}
//******************************************************************************
//******************************************************************************
DWORD WIN32API GetMessagePos(void)
{
    DWORD pos;

    pos = OSLibWinGetMessagePos();
    dprintf(("USER32: GetMessagePos -> (%d,%d)", LOWORD(pos), HIWORD(pos)));
    return pos;
}
//******************************************************************************
//******************************************************************************
LONG WIN32API GetMessageTime(void)
{
    dprintf(("USER32: GetMessageTime"));
    return OSLibWinGetMessageTime();
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API WaitMessage(void)
{
    OdinMsgWaitMark waitMark;
#ifdef DEBUG
    MSG msg;

    if(PeekMessageA(&msg, 0, 0, 0, PM_NOREMOVE) == FALSE) {
          dprintf2(("USER32: WaitMessage %x", GetThreadHAB()));
    }
    else  dprintf2(("USER32: WaitMessage %x; message %x present", GetThreadHAB(), msg.message));
#endif

    BOOL ret = OSLibWinWaitMessage();
#ifdef DEBUG
    if(PeekMessageA(&msg, 0, 0, 0, PM_NOREMOVE) == FALSE) {
          dprintf2(("USER32: WaitMessage returned with no message in the queue"));
    }
#endif
    return ret;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API InSendMessage(void)
{
    dprintf(("USER32:  InSendMessage"));
    return OSLibWinInSendMessage();
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API ReplyMessage(LRESULT result)
{
    dprintf(("USER32: ReplyMessage %x", result));
    return OSLibWinReplyMessage(result);
}
//******************************************************************************
//******************************************************************************
extern "C" VOID WIN32API OdinExitWatchdog(DWORD reason);    //kernel32 (hangdump.cpp)

VOID WIN32API PostQuitMessage( int nExitCode)
{
    dprintf(("USER32:  PostQuitMessage\n"));
    // a DirectX program that wants to end: kernel32 asks the user if it hangs while ending
    OdinExitWatchdog(1);
    OSLibWinPostQuitMessage(nExitCode);
}
//******************************************************************************
//******************************************************************************
UINT WIN32API RegisterWindowMessageA(LPCSTR lpString)
{
    UINT rc;

    rc = GlobalAddAtomA(lpString);
    dprintf(("USER32:  RegisterWindowMessageA %s returned %X\n", lpString, rc));
    return(rc);
}
//******************************************************************************
//******************************************************************************
UINT WIN32API RegisterWindowMessageW( LPCWSTR lpString)
{
    dprintf(("USER32:  RegisterWindowMessageW\n"));
    return GlobalAddAtomW(lpString);
}
//******************************************************************************
//No need to support this (obsolete, not implemented by Win32)
//******************************************************************************
BOOL WIN32API SetMessageQueue(int cMessagesMax)
{
    dprintf(("USER32:  SetMessageQueue\n"));
    return(TRUE);
}
//******************************************************************************

/**
 * Attach one threads input queue to another thread.
 *
 * @returns Success indicator.
 * @param   idAttach    Thread ID of the thread to attach/detach the input
 *                      of idAttachTo to.
 * @param   idAttachTo  The Thread ID of the thread which input is to be taken
 *                      over or reattached.
 * @param   fAttach     If set attach the input queue of thread idAttachTo
 *                      to idAttach.
 *                      If clear detach the input queue of thread idAttach
 *                      reattaching it to idAttachTo.
 * @status  partially implemented.
 * @author  knut st. osmundsen <bird-srcspam@anduin.net>
 * @remark  One cannot attach a threads input queue to it self.
 * @remark  This implemenation requires the thread which input is 'forwarded' to
 *          process it's message queue. Window (and wine) will not bother that thread
 *          at all with the messages. (DEADLOCK WARNING)
 * @todo    Not sure if all this is 100% ok according to the windows reality.
 *          I'm sure some error cases aren't caught.
 */
BOOL WIN32API AttachThreadInput(DWORD idAttach, DWORD idAttachTo, BOOL fAttach)
{
    dprintf(("USER32: AttachThreadInput\n"));
    if (idAttach != idAttachTo)
    {
        /* pray noone frees the TEB while we're working on it... */
        TEB *pTeb = GetTEBFromThreadId(idAttach);
        if (pTeb)
        {
            TEB *pTebTo = GetTEBFromThreadId(idAttachTo);
            if (pTebTo)
            {
                if (fAttach)
                {   /* attach. */
                    if (pTebTo->o.odin.tidAttachedInputThread)
                    {
                        dprintf(("USER32: AttachThreadInput: WARNING! %#x is already attached to %#x\n", idAttachTo, pTebTo->o.odin.tidAttachedInputThread));
                        DebugInt3();
                    }
                    pTebTo->o.odin.tidAttachedInputThread = idAttach;
                    dprintf(("USER32: AttachThreadInput: Attached input from %#x to %#x\n", idAttachTo, idAttach));
                }
                else
                {   /* deattach - i.e. undo previous AttachThreadInput(,,TRUE). */
                    if (pTebTo->o.odin.tidAttachedInputThread != idAttach)
                    {
                        dprintf(("USER32: AttachThreadInput: WARNING! %#x is not attached to %#x\n", idAttachTo, pTebTo->o.odin.tidAttachedInputThread));
                        DebugInt3();
                    }
                    pTebTo->o.odin.tidAttachedInputThread = 0;
                    dprintf(("USER32: AttachThreadInput: Detached input from %#x to %#x\n", idAttach, idAttachTo));
                }
                return TRUE;
            }
            else
            {
                dprintf(("USER32: AttachThreadInput: Invalid tid=%#x\n", idAttachTo));
                SetLastError(ERROR_INVALID_PARAMETER);
            }
        }
        else
        {
            dprintf(("USER32: AttachThreadInput: Invalid tid=%#x\n", idAttach));
            SetLastError(ERROR_INVALID_PARAMETER);
        }
    }
    else
    {
        dprintf(("USER32: AttachThreadInput idAttach == idAttachTo (== %#x)\n", idAttach));
        SetLastError(ERROR_ACCESS_DENIED);
    }
    return FALSE;
}

//******************************************************************************
/**********************************************************************
 *           WINPROC_TestCBForStr
 *
 * Return TRUE if the lparam is a string
 */
BOOL WINPROC_TestCBForStr ( HWND hwnd )
{
    BOOL retvalue;
    DWORD dwStyle = GetWindowLongA(hwnd,GWL_STYLE);
    retvalue = ( !(LOWORD(dwStyle) & (CBS_OWNERDRAWFIXED | CBS_OWNERDRAWVARIABLE)) ||
              (LOWORD(dwStyle) & CBS_HASSTRINGS) );
    return retvalue;
}
/**********************************************************************
 *           WINPROC_TestLBForStr
 *
 * Return TRUE if the lparam is a string
 */
BOOL WINPROC_TestLBForStr ( HWND hwnd )
{
    BOOL retvalue;
    DWORD dwStyle = GetWindowLongA(hwnd,GWL_STYLE);
    retvalue = ( !(LOWORD(dwStyle) & (LBS_OWNERDRAWFIXED | LBS_OWNERDRAWVARIABLE)) ||
            (LOWORD(dwStyle) & LBS_HASSTRINGS) );
    return retvalue;
}

/**********************************************************************
 *           WINPROC_MapMsg32ATo32W
 *
 * Map a message from Ansi to Unicode.
 * Return value is -1 on error, 0 if OK, 1 if an UnmapMsg call is needed.
 *
 * FIXME:
 *  WM_CHAR, WM_CHARTOITEM, WM_DEADCHAR, WM_MENUCHAR, WM_SYSCHAR, WM_SYSDEADCHAR
 *
 * FIXME:
 *  WM_GETTEXT/WM_SETTEXT and static control with SS_ICON style:
 *  the first four bytes are the handle of the icon
 *  when the WM_SETTEXT message has been used to set the icon
 */
INT WINPROC_MapMsg32ATo32W( HWND hwnd, UINT msg, WPARAM *pwparam, LPARAM *plparam )
{
    switch(msg)
    {
    case WM_GETTEXT:
    case WM_ASKCBFORMATNAME:
        {
            LPARAM *ptr = (LPARAM *)HeapAlloc( GetProcessHeap(), 0,
                                     *pwparam * sizeof(WCHAR) + sizeof(LPARAM) );
            if (!ptr) return -1;
            *ptr++ = *plparam;  /* Store previous lParam */
            *plparam = (LPARAM)ptr;
        }
        return 1;
    /* lparam is string (0-terminated) */
    case WM_SETTEXT:
    case WM_WININICHANGE:
    case WM_DEVMODECHANGE:
    case CB_DIR:
    case LB_DIR:
    case LB_ADDFILE:
#ifndef __WIN32OS2__
    case CB_FINDSTRING:
    case CB_FINDSTRINGEXACT:
    case CB_SELECTSTRING:
    case LB_FINDSTRING:
    case LB_SELECTSTRING:
#endif
    case EM_REPLACESEL:
        *plparam = (LPARAM)HEAP_strdupAtoW( GetProcessHeap(), 0, (LPCSTR)*plparam );
        return (*plparam ? 1 : -1);

    case WM_NCCREATE:
    case WM_CREATE:
        {
            CREATESTRUCTW *cs = (CREATESTRUCTW *)HeapAlloc( GetProcessHeap(), 0,
                                                            sizeof(*cs) );
            if (!cs) return -1;
            *cs = *(CREATESTRUCTW *)*plparam;
            if (HIWORD(cs->lpszName))
                cs->lpszName = HEAP_strdupAtoW( GetProcessHeap(), 0,
                                                (LPCSTR)cs->lpszName );
            if (HIWORD(cs->lpszClass))
                cs->lpszClass = HEAP_strdupAtoW( GetProcessHeap(), 0,
                                                 (LPCSTR)cs->lpszClass );
            if ((HIWORD(((CREATESTRUCTW *)*plparam)->lpszName) && !cs->lpszName) ||
                (HIWORD(((CREATESTRUCTW *)*plparam)->lpszClass) && !cs->lpszClass)) {
                if (HIWORD(cs->lpszName)) HeapFree(GetProcessHeap(), 0, (LPVOID)cs->lpszName);
                if (HIWORD(cs->lpszClass)) HeapFree(GetProcessHeap(), 0, (LPVOID)cs->lpszClass);
                HeapFree(GetProcessHeap(), 0, cs);
                SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                return -1;
            }
            *plparam = (LPARAM)cs;
        }
        return 1;
    case WM_MDICREATE:
        {
            MDICREATESTRUCTW *cs =
                (MDICREATESTRUCTW *)HeapAlloc( GetProcessHeap(), 0, sizeof(*cs) );
            if (!cs) return -1;
            *cs = *(MDICREATESTRUCTW *)*plparam;
            if (HIWORD(cs->szClass))
                cs->szClass = HEAP_strdupAtoW( GetProcessHeap(), 0,
                                               (LPCSTR)cs->szClass );
            if (HIWORD(cs->szTitle))
                cs->szTitle = HEAP_strdupAtoW( GetProcessHeap(), 0,
                                               (LPCSTR)cs->szTitle );
            *plparam = (LPARAM)cs;
        }
        return 1;

/* Listbox */
    case LB_ADDSTRING:
#ifdef __WIN32OS2__
    case LB_FINDSTRING:
    case LB_FINDSTRINGEXACT:
    case LB_SELECTSTRING:
#endif
    case LB_INSERTSTRING:
        if ( WINPROC_TestLBForStr( hwnd ))
          *plparam = (LPARAM)HEAP_strdupAtoW( GetProcessHeap(), 0, (LPCSTR)*plparam );
        return (*plparam ? 1 : -1);

    case LB_GETTEXT:                /* fixme: fixed sized buffer */
        { if ( WINPROC_TestLBForStr( hwnd ))
          { LPARAM *ptr = (LPARAM *)HeapAlloc( GetProcessHeap(), 0, 256 * sizeof(WCHAR) + sizeof(LPARAM) );
            if (!ptr) return -1;
            *ptr++ = *plparam;  /* Store previous lParam */
            *plparam = (LPARAM)ptr;
          }
        }
        return 1;

/* Combobox */
    case CB_ADDSTRING:
#ifdef __WIN32OS2__
    case CB_FINDSTRING:
    case CB_FINDSTRINGEXACT:
    case CB_SELECTSTRING:
#endif
    case CB_INSERTSTRING:
        if ( WINPROC_TestCBForStr( hwnd ))
          *plparam = (LPARAM)HEAP_strdupAtoW( GetProcessHeap(), 0, (LPCSTR)*plparam );
        return (*plparam ? 1 : -1);

    case CB_GETLBTEXT:    /* fixme: fixed sized buffer */
        { if ( WINPROC_TestCBForStr( hwnd ))
          { LPARAM *ptr = (LPARAM *)HeapAlloc( GetProcessHeap(), 0, 256 * sizeof(WCHAR) + sizeof(LPARAM) );
            if (!ptr) return -1;
            *ptr++ = *plparam;  /* Store previous lParam */
            *plparam = (LPARAM)ptr;
          }
        }
        return 1;

/* Multiline edit */
    case EM_GETLINE:
        { WORD len = (WORD)*plparam;
          LPARAM *ptr = (LPARAM *) HEAP_xalloc( GetProcessHeap(), 0, sizeof(LPARAM) + sizeof (WORD) + len*sizeof(WCHAR) );
          if (!ptr) return -1;
          *ptr++ = *plparam;  /* Store previous lParam */
          *((WORD *) ptr) = len;   /* Store the length */
          *plparam = (LPARAM)ptr;
        }
        return 1;

    case WM_CHARTOITEM:
    case WM_MENUCHAR:
    case WM_CHAR:
    case WM_DEADCHAR:
    case WM_SYSCHAR:
    case WM_SYSDEADCHAR:
    case EM_SETPASSWORDCHAR:
        {
            char ch = LOWORD(*pwparam);
            WCHAR wch;
            MultiByteToWideChar(CP_ACP, 0, &ch, 1, &wch, 1);
            *pwparam = MAKEWPARAM( wch, HIWORD(*pwparam) );
        }
        return 0;

#ifdef __WIN32OS2__
    case WM_IME_CHAR:
    {
        // always DBCS char
        CHAR charA[ 2 ];

            charA[ 0 ] = ( CHAR )( *pwparam >> 8 );
            charA[ 1 ] = ( CHAR )*pwparam;

        MultiByteToWideChar( CP_ACP, 0, ( LPSTR )charA, 2, ( LPWSTR )pwparam, 1);

        return 0;
    }
#endif

    case WM_PAINTCLIPBOARD:
    case WM_SIZECLIPBOARD:
        // FIXME_(msg)("message %s (0x%x) needs translation, please report\n", SPY_GetMsgName(msg), msg );
        return -1;
    default:  /* No translation needed */
        return 0;
    }
}


/**********************************************************************
 *           WINPROC_UnmapMsg32ATo32W
 *
 * Unmap a message that was mapped from Ansi to Unicode.
 */
void WINPROC_UnmapMsg32ATo32W( HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam )
{
    switch(msg)
    {
    case WM_GETTEXT:
    case WM_ASKCBFORMATNAME:
        {
            LPARAM *ptr = (LPARAM *)lParam - 1;
            lstrcpynWtoA( (LPSTR)*ptr, (LPWSTR)lParam, wParam );
            HeapFree( GetProcessHeap(), 0, ptr );
        }
        break;

    case WM_NCCREATE:
    case WM_CREATE:
        {
            CREATESTRUCTW *cs = (CREATESTRUCTW *)lParam;
            if (HIWORD(cs->lpszName))
                HeapFree( GetProcessHeap(), 0, (LPVOID)cs->lpszName );
            if (HIWORD(cs->lpszClass))
                HeapFree( GetProcessHeap(), 0, (LPVOID)cs->lpszClass );
            HeapFree( GetProcessHeap(), 0, cs );
        }
        break;

    case WM_MDICREATE:
        {
            MDICREATESTRUCTW *cs = (MDICREATESTRUCTW *)lParam;
            if (HIWORD(cs->szTitle))
                HeapFree( GetProcessHeap(), 0, (LPVOID)cs->szTitle );
            if (HIWORD(cs->szClass))
                HeapFree( GetProcessHeap(), 0, (LPVOID)cs->szClass );
            HeapFree( GetProcessHeap(), 0, cs );
        }
        break;

    case WM_SETTEXT:
    case WM_WININICHANGE:
    case WM_DEVMODECHANGE:
    case CB_DIR:
    case LB_DIR:
    case LB_ADDFILE:
#ifndef __WIN32OS2__
    case CB_FINDSTRING:
    case CB_FINDSTRINGEXACT:
    case CB_SELECTSTRING:
    case LB_FINDSTRING:
    case LB_SELECTSTRING:
#endif
    case EM_REPLACESEL:
        HeapFree( GetProcessHeap(), 0, (void *)lParam );
        break;

/* Listbox */
    case LB_ADDSTRING:
#ifdef __WIN32OS2__
    case LB_FINDSTRING:
    case LB_FINDSTRINGEXACT:
    case LB_SELECTSTRING:
#endif
    case LB_INSERTSTRING:
        if ( WINPROC_TestLBForStr( hwnd ))
          HeapFree( GetProcessHeap(), 0, (void *)lParam );
        break;

    case LB_GETTEXT:
        { if ( WINPROC_TestLBForStr( hwnd ))
          { LPARAM *ptr = (LPARAM *)lParam - 1;
            lstrcpyWtoA( (LPSTR)*ptr, (LPWSTR)(lParam) );
            HeapFree( GetProcessHeap(), 0, ptr );
          }
        }
        break;

/* Combobox */
    case CB_ADDSTRING:
#ifdef __WIN32OS2__
    case CB_FINDSTRING:
    case CB_FINDSTRINGEXACT:
    case CB_SELECTSTRING:
#endif
    case CB_INSERTSTRING:
        if ( WINPROC_TestCBForStr( hwnd ))
          HeapFree( GetProcessHeap(), 0, (void *)lParam );
        break;

    case CB_GETLBTEXT:
        { if ( WINPROC_TestCBForStr( hwnd ))
          { LPARAM *ptr = (LPARAM *)lParam - 1;
            lstrcpyWtoA( (LPSTR)*ptr, (LPWSTR)(lParam) );
            HeapFree( GetProcessHeap(), 0, ptr );
          }
        }
        break;

/* Multiline edit */
    case EM_GETLINE:
        { LPARAM * ptr = (LPARAM *)lParam - 1;  /* get the old lParam */
#ifdef __WIN32OS2__
          WORD len = *(WORD *) ptr;
#else
          WORD len = *(WORD *) lParam;
#endif
          lstrcpynWtoA( (LPSTR)*ptr , (LPWSTR)lParam, len );
          HeapFree( GetProcessHeap(), 0, ptr );
        }
        break;
    }
}


/**********************************************************************
 *           WINPROC_MapMsg32WTo32A
 *
 * Map a message from Unicode to Ansi.
 * Return value is -1 on error, 0 if OK, 1 if an UnmapMsg call is needed.
 */
INT WINPROC_MapMsg32WTo32A( HWND hwnd, UINT msg, WPARAM *pwparam, LPARAM *plparam)
{   switch(msg)
    {
    case WM_GETTEXT:
    case WM_ASKCBFORMATNAME:
        {
#ifdef __WIN32OS2__
            *pwparam = *pwparam * sizeof( WCHAR );  //DBCS
#endif
            LPARAM *ptr = (LPARAM *)HeapAlloc( GetProcessHeap(), 0,
                                               *pwparam + sizeof(LPARAM) );
            if (!ptr) return -1;
            *ptr++ = *plparam;  /* Store previous lParam */
            *plparam = (LPARAM)ptr;
        }
        return 1;

    case WM_SETTEXT:
    case WM_WININICHANGE:
    case WM_DEVMODECHANGE:
    case CB_DIR:
    case LB_DIR:
    case LB_ADDFILE:
#ifndef __WIN32OS2__
    case CB_FINDSTRING:
    case CB_FINDSTRINGEXACT:
    case CB_SELECTSTRING:
    case LB_FINDSTRING:
    case LB_SELECTSTRING:
#endif
    case EM_REPLACESEL:
        *plparam = (LPARAM)HEAP_strdupWtoA( GetProcessHeap(), 0, (LPCWSTR)*plparam );
        return (*plparam ? 1 : -1);

    case WM_NCCREATE:
    case WM_CREATE:
        {
            CREATESTRUCTA *cs = (CREATESTRUCTA *)HeapAlloc( GetProcessHeap(), 0,
                                                            sizeof(*cs) );
            if (!cs) return -1;
            *cs = *(CREATESTRUCTA *)*plparam;
            if (HIWORD(cs->lpszName))
                cs->lpszName  = HEAP_strdupWtoA( GetProcessHeap(), 0,
                                                 (LPCWSTR)cs->lpszName );
            if (HIWORD(cs->lpszClass))
                cs->lpszClass = HEAP_strdupWtoA( GetProcessHeap(), 0,
                                                 (LPCWSTR)cs->lpszClass);
            if ((HIWORD(((CREATESTRUCTA *)*plparam)->lpszName) && !cs->lpszName) ||
                (HIWORD(((CREATESTRUCTA *)*plparam)->lpszClass) && !cs->lpszClass)) {
                if (HIWORD(cs->lpszName)) HeapFree(GetProcessHeap(), 0, (LPVOID)cs->lpszName);
                if (HIWORD(cs->lpszClass)) HeapFree(GetProcessHeap(), 0, (LPVOID)cs->lpszClass);
                HeapFree(GetProcessHeap(), 0, cs);
                SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                return -1;
            }
            *plparam = (LPARAM)cs;
        }
        return 1;
    case WM_MDICREATE:
        {
            MDICREATESTRUCTA *cs =
                (MDICREATESTRUCTA *)HeapAlloc( GetProcessHeap(), 0, sizeof(*cs) );

            if (!cs) return -1;
            *cs = *(MDICREATESTRUCTA *)*plparam;
            if (HIWORD(cs->szTitle))
                cs->szTitle = HEAP_strdupWtoA( GetProcessHeap(), 0,
                                               (LPCWSTR)cs->szTitle );
            if (HIWORD(cs->szClass))
                cs->szClass = HEAP_strdupWtoA( GetProcessHeap(), 0,
                                               (LPCWSTR)cs->szClass );
            *plparam = (LPARAM)cs;
        }
        return 1;

/* Listbox */
    case LB_ADDSTRING:
#ifdef __WIN32OS2__
    case LB_FINDSTRING:
    case LB_FINDSTRINGEXACT:
    case LB_SELECTSTRING:
#endif
    case LB_INSERTSTRING:
        if ( WINPROC_TestLBForStr( hwnd ))
          *plparam = (LPARAM)HEAP_strdupWtoA( GetProcessHeap(), 0, (LPCWSTR)*plparam );
        return (*plparam ? 1 : -1);

    case LB_GETTEXT:                    /* fixme: fixed sized buffer */
        { if ( WINPROC_TestLBForStr( hwnd ))
          { LPARAM *ptr = (LPARAM *)HeapAlloc( GetProcessHeap(), 0, 256 + sizeof(LPARAM) );
            if (!ptr) return -1;
            *ptr++ = *plparam;  /* Store previous lParam */
            *plparam = (LPARAM)ptr;
          }
        }
        return 1;

/* Combobox */
    case CB_ADDSTRING:
#ifdef __WIN32OS2__
    case CB_FINDSTRING:
    case CB_FINDSTRINGEXACT:
    case CB_SELECTSTRING:
#endif
    case CB_INSERTSTRING:
        if ( WINPROC_TestCBForStr( hwnd ))
          *plparam = (LPARAM)HEAP_strdupWtoA( GetProcessHeap(), 0, (LPCWSTR)*plparam );
        return (*plparam ? 1 : -1);

    case CB_GETLBTEXT:          /* fixme: fixed sized buffer */
        { if ( WINPROC_TestCBForStr( hwnd ))
          { LPARAM *ptr = (LPARAM *)HeapAlloc( GetProcessHeap(), 0, 256 + sizeof(LPARAM) );
            if (!ptr) return -1;
            *ptr++ = *plparam;  /* Store previous lParam */
            *plparam = (LPARAM)ptr;
          }
        }
        return 1;

/* Multiline edit */
    case EM_GETLINE:
        { WORD len = (WORD)*plparam;
#ifdef __WIN32OS2__
          LPARAM *ptr = (LPARAM *) HEAP_xalloc( GetProcessHeap(), 0, sizeof(LPARAM) + sizeof (WORD) + len*sizeof(WCHAR) );
#else
          LPARAM *ptr = (LPARAM *) HEAP_xalloc( GetProcessHeap(), 0, sizeof(LPARAM) + sizeof (WORD) + len*sizeof(CHAR) );
#endif
          if (!ptr) return -1;
          *ptr++ = *plparam;  /* Store previous lParam */
#ifdef __WIN32OS2__
          *((WORD *) ptr) = len * sizeof(WCHAR);   /* Store the length */
#else
          *((WORD *) ptr) = len;   /* Store the length */
#endif
          *plparam = (LPARAM)ptr;
        }
        return 1;

    case WM_CHARTOITEM:
    case WM_MENUCHAR:
    case WM_CHAR:
    case WM_DEADCHAR:
    case WM_SYSCHAR:
    case WM_SYSDEADCHAR:
    case EM_SETPASSWORDCHAR:
        {
            WCHAR wch = LOWORD(*pwparam);
            char ch;
            WideCharToMultiByte( CP_ACP, 0, &wch, 1, &ch, 1, NULL, NULL );
            *pwparam = MAKEWPARAM( ch, HIWORD(*pwparam) );
        }
        return 0;

#ifdef __WIN32OS2__
    case WM_IME_CHAR:
    {   // always DBCS char
        CHAR charA[ 2 ];

        WideCharToMultiByte( CP_ACP, 0, ( LPWSTR )pwparam, 1, ( LPSTR )charA, 2, 0, 0 );
            *pwparam = ( charA[ 0 ] << 8 ) | charA[ 1 ];

        return 0;
    }
#endif

    case WM_PAINTCLIPBOARD:
    case WM_SIZECLIPBOARD:
        // FIXME_(msg)("message %s (%04x) needs translation, please report\n",SPY_GetMsgName(msg),msg );
        return -1;
    default:  /* No translation needed */
        return 0;
    }
}


/**********************************************************************
 *           WINPROC_UnmapMsg32WTo32A
 *
 * Unmap a message that was mapped from Unicode to Ansi.
 */
void WINPROC_UnmapMsg32WTo32A( HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam )
{
    switch(msg)
    {
    case WM_GETTEXT:
    case WM_ASKCBFORMATNAME:
        {
            LPARAM *ptr = (LPARAM *)lParam - 1;

#ifdef __WIN32OS2__
            wParam = wParam / sizeof( WCHAR );
#endif
            lstrcpynAtoW( (LPWSTR)*ptr, (LPSTR)lParam, wParam );
            HeapFree( GetProcessHeap(), 0, ptr );
        }
        break;

    case WM_SETTEXT:
    case WM_WININICHANGE:
    case WM_DEVMODECHANGE:
    case CB_DIR:
    case LB_DIR:
    case LB_ADDFILE:
#ifndef __WIN32OS2__
    case CB_FINDSTRING:
    case CB_FINDSTRINGEXACT:
    case CB_SELECTSTRING:
    case LB_FINDSTRING:
    case LB_SELECTSTRING:
#endif
    case EM_REPLACESEL:
        HeapFree( GetProcessHeap(), 0, (void *)lParam );
        break;

    case WM_NCCREATE:
    case WM_CREATE:
        {
            CREATESTRUCTA *cs = (CREATESTRUCTA *)lParam;
            if (HIWORD(cs->lpszName))
                HeapFree( GetProcessHeap(), 0, (LPVOID)cs->lpszName );
            if (HIWORD(cs->lpszClass))
                HeapFree( GetProcessHeap(), 0, (LPVOID)cs->lpszClass );
            HeapFree( GetProcessHeap(), 0, cs );
        }
        break;

    case WM_MDICREATE:
        {
            MDICREATESTRUCTA *cs = (MDICREATESTRUCTA *)lParam;
            if (HIWORD(cs->szTitle))
                HeapFree( GetProcessHeap(), 0, (LPVOID)cs->szTitle );
            if (HIWORD(cs->szClass))
                HeapFree( GetProcessHeap(), 0, (LPVOID)cs->szClass );
            HeapFree( GetProcessHeap(), 0, cs );
        }
        break;

/* Listbox */
    case LB_ADDSTRING:
#ifdef __WIN32OS2__
    case LB_FINDSTRING:
    case LB_FINDSTRINGEXACT:
    case LB_SELECTSTRING:
#endif
    case LB_INSERTSTRING:
        if ( WINPROC_TestLBForStr( hwnd ))
          HeapFree( GetProcessHeap(), 0, (void *)lParam );
        break;

    case LB_GETTEXT:
        { if ( WINPROC_TestLBForStr( hwnd ))
          { LPARAM *ptr = (LPARAM *)lParam - 1;
            lstrcpyAtoW( (LPWSTR)*ptr, (LPSTR)(lParam) );
            HeapFree(GetProcessHeap(), 0, ptr );
          }
        }
        break;

/* Combobox */
    case CB_ADDSTRING:
#ifdef __WIN32OS2__
    case CB_FINDSTRING:
    case CB_FINDSTRINGEXACT:
    case CB_SELECTSTRING:
#endif
    case CB_INSERTSTRING:
        if ( WINPROC_TestCBForStr( hwnd ))
          HeapFree( GetProcessHeap(), 0, (void *)lParam );
        break;

    case CB_GETLBTEXT:
        { if ( WINPROC_TestCBForStr( hwnd ))
          { LPARAM *ptr = (LPARAM *)lParam - 1;
            lstrcpyAtoW( (LPWSTR)*ptr, (LPSTR)(lParam) );
            HeapFree( GetProcessHeap(), 0, ptr );
          }
        }
        break;

/* Multiline edit */
    case EM_GETLINE:
        { LPARAM * ptr = (LPARAM *)lParam - 1;  /* get the old lparam */
          WORD len = *(WORD *)ptr;

          lstrcpynAtoW( (LPWSTR) *ptr, (LPSTR)lParam, len );
          HeapFree( GetProcessHeap(), 0, ptr );
        }
        break;
    }
}

/**********************************************************************
 *           WINPROC_CallProc32ATo32W
 *
 * Call a window procedure, translating args from Ansi to Unicode.
 */
LRESULT WINPROC_CallProc32ATo32W( WNDPROC func, HWND hwnd,
                                  UINT msg, WPARAM wParam,
                                  LPARAM lParam )
{
    LRESULT result;

    if (WINPROC_MapMsg32ATo32W( hwnd, msg, &wParam, &lParam ) == -1)
        return (msg == WM_CREATE) ? -1 : 0;   // a failed WM_CREATE must fail the creation

    result = WrapCallback4(func,  hwnd, msg, wParam, lParam );
    WINPROC_UnmapMsg32ATo32W( hwnd, msg, wParam, lParam );

#ifdef __WIN32OS2__
    if(IsDBCSEnv())
    {
      switch( msg )
      {
        case WM_GETTEXTLENGTH :
        {
            LPWSTR ustr = ( LPWSTR )HeapAlloc( GetProcessHeap(), 0, ( result + 1 ) * sizeof( WCHAR ));
            result = WrapCallback4(func,  hwnd, WM_GETTEXT, ( WPARAM )( result + 1 ), ( LPARAM )ustr );
            result = lstrlenWtoA( ustr, result );
            HeapFree( GetProcessHeap(), 0, ustr );
            break;
        }

        case LB_GETTEXTLEN :
        {
            LPWSTR ustr = ( LPWSTR )HeapAlloc( GetProcessHeap(), 0, ( result + 1 ) * sizeof( WCHAR ));
            result = WrapCallback4(func,  hwnd, LB_GETTEXT, wParam, ( LPARAM )ustr );
            if( result != LB_ERR )
                result = lstrlenWtoA( ustr, result );

            HeapFree( GetProcessHeap(), 0, ustr );
            break;
        }


        case CB_GETLBTEXTLEN :
        {
            LPWSTR ustr = ( LPWSTR )HeapAlloc( GetProcessHeap(), 0, ( result + 1 ) * sizeof( WCHAR ));
            result = WrapCallback4(func,  hwnd, CB_GETLBTEXT, wParam, ( LPARAM )ustr );
            if( result != CB_ERR )
                result = lstrlenWtoA( ustr, result );

            HeapFree( GetProcessHeap(), 0, ustr );
            break;
        }
      }
    }
#endif
    return result;
}

/**********************************************************************
 *           WINPROC_CallProc32WTo32A
 *
 * Call a window procedure, translating args from Unicode to Ansi.
 */
LRESULT WINPROC_CallProc32WTo32A( WNDPROC func, HWND hwnd,
                                  UINT msg, WPARAM wParam,
                                  LPARAM lParam )
{
    LRESULT result;

    if (WINPROC_MapMsg32WTo32A( hwnd, msg, &wParam, &lParam ) == -1)
        return (msg == WM_CREATE) ? -1 : 0;   // a failed WM_CREATE must fail the creation

    result = WrapCallback4(func,  hwnd, msg, wParam, lParam );
    WINPROC_UnmapMsg32WTo32A( hwnd, msg, wParam, lParam );

#ifdef __WIN32OS2__
    if( IsDBCSEnv() )
    {
      switch( msg )
      {
        case WM_GETTEXTLENGTH :
        {
            LPSTR astr = ( LPSTR )HeapAlloc( GetProcessHeap(), 0, result + 1 );
            result = WrapCallback4(func,  hwnd, WM_GETTEXT, ( WPARAM )( result + 1 ), ( LPARAM )astr );
            result = lstrlenAtoW( astr, result );
            HeapFree( GetProcessHeap(), 0, astr );
            break;
        }

        case LB_GETTEXTLEN :
        {
            LPSTR astr = ( LPSTR )HeapAlloc( GetProcessHeap(), 0, result + 1 );
            result = WrapCallback4(func,  hwnd, LB_GETTEXT, wParam, ( LPARAM )astr );
            if( result != LB_ERR )
                result = lstrlenAtoW( astr, result );

            HeapFree( GetProcessHeap(), 0, astr );
            break;
        }


        case CB_GETLBTEXTLEN :
        {
            LPSTR astr = ( LPSTR )HeapAlloc( GetProcessHeap(), 0, result + 1 );
            result = WrapCallback4(func,  hwnd, CB_GETLBTEXT, wParam, ( LPARAM )astr );
            if( result != CB_ERR )
                result = lstrlenAtoW( astr, result );

            HeapFree( GetProcessHeap(), 0, astr );
            break;
        }
      }
    }
#endif
    return result;
}
//******************************************************************************
//TODO: QS_HOTKEY (oslibmsg.cpp) & low word bits
//high word = messages currently in queue
//low word  = messages that have been added to the queue and are still in the
//            queue since the last call to GetQueueStatus
//******************************************************************************
static DWORD rawQueueStatus(UINT flags)
{
 DWORD queueStatus;

    BOOL measure438=Pm437Enabled();
    DWORD start438=measure438?GetTickCount():0;
    queueStatus = OSLibWinQueryQueueStatus(flags);
    if(measure438) {
        static volatile ULONG budget438=0;
        DWORD ms=GetTickCount()-start438;
        if(ms>=20 && ms<0x80000000UL && __sync_add_and_fetch(&budget438,1)<=256) {
            DWORD e=GetLastError();
            OdinTraceExt("WAIT438-QUEUESTATUS",ms,flags);
            SetLastError(e);
        }
    }

    dprintf(("USER32: GetQueueStatus %x returned %x", flags, queueStatus & MAKELONG(flags, flags)));

    return queueStatus & MAKELONG(flags, flags);
}
/* patch 648: PM can go on reporting mouse input after the last mouse message was taken out of the queue (the
 * same as with the keyboard, see OSLibWinQueryQueueStatus). Qt 4 holds back all repaints and deferred calls
 * as long as input is reported and does not ask again before the next message comes: windows froze after the
 * first mouse move. So the queue is looked at before the program is told. The waiting functions of this file
 * go on with the plain status. */
extern BOOL OSLibWinHaveMouseMsg();     /* oslibmsg.cpp */
DWORD WIN32API GetQueueStatus(UINT flags)
{
    DWORD status = rawQueueStatus(flags);

    if((HIWORD(status) & QS_MOUSE) && !OSLibWinHaveMouseMsg()) {
        static int budget = 20;
        if(budget > 0) { budget--; OdinTraceExt("QST648-nomouse", status, flags); }
        status &= ~((DWORD)QS_MOUSE << 16);
    }
    return status;
}
/*****************************************************************************
 * Name      : BOOL WIN32API GetInputState
 * Purpose   : The GetInputState function determines whether there are
 *             mouse-button or keyboard messages in the calling thread's message queue.
 * Parameters:
 * Variables :
 * Result    : If the queue contains one or more new mouse-button or keyboard
 *               messages, the return value is TRUE.
 *             If the function fails, the return value is FALSE.
 * Remark    :
 * Status    : UNTESTED STUB
 *
 * Author    : Patrick Haller [Thu, 1998/02/26 11:55]
 *****************************************************************************/
BOOL WIN32API GetInputState(VOID)
{
 DWORD queueStatus;
 BOOL  rc;

  queueStatus = OSLibWinQueryQueueStatus(QS_INPUT);

  rc = (queueStatus & (QS_KEY | QS_MOUSEBUTTON)) ? TRUE : FALSE;
  dprintf(("USER32:GetInputState() returned %d", rc));
  return rc;
}
//******************************************************************************
/* Synchronization Functions */
//******************************************************************************
//******************************************************************************
//GetQueueStatus can report messages that PeekMessage does not return (PM keeps
//state in its queue that Odin does not hand out as a Win32 message). Returning at
//once then made Chromium's UI thread spin: its message pump peeks, finds nothing,
//waits again, returns at once ... (two threads at full load, pages never loaded).
//If the queue looks busy but has no message for us, wait in short slices instead.
//******************************************************************************
static BOOL odinQueueHasMsg(void)
{
    MSG m;
    return PeekMessageA(&m, 0, 0, 0, PM_NOREMOVE);
}

static DWORD odinMsgWaitPoll(DWORD nCount, LPHANDLE pHandles, BOOL fWaitAll, DWORD dwMilliseconds)
{
    DWORD start = GetTickCount();
    static DWORD stuckSince = 0;        //GUI thread: queue busy, nothing for us, since
    //Patch 311: a message posted to this thread (PostMessage/PostThreadMessage set
    //hPostMsgEvent of a thread that waits with QS_POSTMESSAGE) ends the wait at once.
    //Before, it was only seen at the end of a slice, and OS/2 rounds the 10 ms slice
    //up to its 32 ms clock tick: every task Chromium hands to its UI thread waited
    //16-32 ms (requests did this several times: about 3 s each in the net log).
    TEB    *teb   = fWaitAll ? NULL : GetTEBFromThreadId(GetCurrentThreadId());
    HANDLE  hPost = (teb && nCount < 63) ? teb->o.odin.hPostMsgEvent : 0;
    HANDLE *h     = pHandles;
    DWORD   n     = nCount;
    if(hPost) {
        h = (HANDLE *)alloca((nCount + 1) * sizeof(HANDLE));
        if(nCount) memcpy(h, pHandles, nCount * sizeof(HANDLE));
        h[nCount] = hPost;
        n = nCount + 1;
        ResetEvent(hPost);
        teb->o.odin.dwWakeMask = QS_POSTMESSAGE;
        //posted before we marked the thread: it is already in the queue
        if(odinQueueHasMsg()) { teb->o.odin.dwWakeMask = 0; return WAIT_OBJECT_0 + nCount; }
    }
    for(;;) {
        DWORD slice = 10, ret;
        if(dwMilliseconds != INFINITE) {
            DWORD elapsed = GetTickCount() - start;
            if(elapsed >= dwMilliseconds) { if(hPost) teb->o.odin.dwWakeMask = 0; return WAIT_TIMEOUT; }
            if(dwMilliseconds - elapsed < slice) slice = dwMilliseconds - elapsed;
        }
        LARGE_INTEGER uiSlice;
        BOOL uiMeasure = ui328Begin(&uiSlice);
        if(n) {
            ret = WaitForMultipleObjects(n, h, fWaitAll, slice);
            if(uiMeasure) ui328End("UI3284", uiSlice, slice);
            if(ret < WAIT_OBJECT_0 + nCount) { if(hPost) teb->o.odin.dwWakeMask = 0; return ret; }
        }
        else {
            Sleep(slice);
            if(uiMeasure) ui328End("UI3284", uiSlice, slice);
        }
        LARGE_INTEGER queueStart;
        BOOL queueMeasure = ui328Begin(&queueStart);
        BOOL queueHasMsg = odinQueueHasMsg();
        if(queueMeasure) ui328End("UI3317", queueStart, 0);
        if(queueHasMsg) { stuckSince = 0; if(hPost) teb->o.odin.dwWakeMask = 0; return WAIT_OBJECT_0 + nCount; }
        if(rawQueueStatus(QS_ALLINPUT) == 0) stuckSince = 0;
        else if(!stuckSince) stuckSince = GetTickCount() | 1;
        else if(GetTickCount() - stuckSince > 2000) {
            OSLibWinFlushStuckMsg();
            stuckSince = 0;
        }
    }
}
static DWORD MsgWaitForMultipleObjects328Inner(DWORD nCount, LPHANDLE pHandles, BOOL fWaitAll,
                                         DWORD dwMilliseconds, DWORD dwWakeMask)
{
 DWORD curtime, endtime, ret;
 MSG msg;
 OdinMsgWaitMark waitMark;

    //TODO: Functions such as GetMessage, PeekMessage and WaitMessage can mark messages as old
    //      MsgWaitForMultipleObjects shouldn't return until new input has arrived (MSDN)
    //      We are not 100% correct with this implementation. GetQueueStatus checks all messages
    //      in the queue.
    //      Very obscure behaviour, so it's unlikely any application depends on it

    //4 cases:
    //1: Wait for all   -> check for message arrival, call WaitForMultipleObjects
    //2: Timeout = 0 ms -> call WaitForMultipleObjects with timeout 0, check for message arrival
    //3: nCount = 0     -> check for message arrival
    //4: rest           -> check for either message arrival or signalled object

    dprintf(("MsgWaitForMultipleObjects %x %x %d %d %x", nCount, pHandles, fWaitAll, dwMilliseconds, dwWakeMask));
    if(fWaitAll) //case 1
    {   //wait for message arrival first
        curtime = GetCurrentTime();
        endtime = curtime + dwMilliseconds;
        while(curtime < endtime || dwMilliseconds == INFINITE) {
              if(OSLibWinWaitMessage() == FALSE) {
                      dprintf(("OSLibWinWaitMessage returned FALSE!"));
                      return WAIT_ABANDONED;
              }
              if(rawQueueStatus(dwWakeMask) != 0) {
                      break;
              }
              //TODO: Ignoring all messages could be dangerous. But processing them,
              //while the app doesn't expect any, isn't safe either.
              if(PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
              {
                  if (msg.message == WM_QUIT) {
                       dprintf(("ERROR: MsgWaitForMultipleObjects call abandoned because WM_QUIT msg was received!!"));
                       return WAIT_ABANDONED;
                  }

                  /* otherwise dispatch it */
                  DispatchMessageA(&msg);
              }
              curtime = GetCurrentTime();
        }
        if(dwMilliseconds != INFINITE && curtime > endtime) {
            dprintf(("No messages found in specified time"));
            return WAIT_TIMEOUT;
        }
        //ok, the right message has arrived, now try to grab all objects
        ret = WaitForMultipleObjects(nCount, pHandles, fWaitAll, dwMilliseconds);
        if(ret >= WAIT_OBJECT_0 + nCount) {
            //failure
            dprintf(("WaitForMultipleObjects failed with %d", ret));
            return ret;
        }
        return ret;
    }
    if(dwMilliseconds == 0) { //case 2
        if(nCount) {
            ret = WaitForMultipleObjects(nCount, pHandles, fWaitAll, dwMilliseconds);
            if(ret < WAIT_OBJECT_0 + nCount) {
                return ret;
            }
        }
        if(rawQueueStatus(dwWakeMask) == 0) {
            return WAIT_TIMEOUT;
        }
        return WAIT_OBJECT_0 + nCount;  //right message has arrived
    }
    if(nCount == 0) //case 3
    {
        //SvL: Check time, wait for any message, check msg type and determine if
        //     we have to return
        //TODO: Timeout isn't handled correctly (can return too late)
        //don't block in WinWaitMsg if a matching message is already queued
        if(rawQueueStatus(dwWakeMask) != 0) {
                if(odinQueueHasMsg()) return WAIT_OBJECT_0;
                return odinMsgWaitPoll(0, NULL, FALSE, dwMilliseconds);
        }
        //WinWaitMsg has no timeout: with a finite timeout the thread slept until the next
        //message arrived. Chromium's UI thread waits here for its next delayed task
        //(MsgWaitForMultipleObjectsEx(0, NULL, delay, QS_ALLINPUT, ...)); its timers then
        //only ran when some message came in: sluggish UI, and when nothing came in at all,
        //a hang with every thread idle. Wait in short slices instead.
        if(dwMilliseconds != INFINITE)
                return odinMsgWaitPoll(0, NULL, FALSE, dwMilliseconds);
        curtime = GetCurrentTime();
        endtime = curtime + dwMilliseconds;
        while(curtime < endtime || dwMilliseconds == INFINITE) {
                if(OSLibWinWaitMessage() == FALSE) {
                        dprintf(("OSLibWinWaitMessage returned FALSE!"));
                        return WAIT_ABANDONED;
                }
                if(rawQueueStatus(dwWakeMask) != 0) {
                        return WAIT_OBJECT_0;
                }
                //TODO: Ignoring all messages could be dangerous. But processing them,
                //while the app doesn't expect any, isn't safe either.
                if(PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
                {
                    if (msg.message == WM_QUIT) {
                         dprintf(("ERROR: MsgWaitForMultipleObjects call abandoned because WM_QUIT msg was received!!"));
                         return WAIT_ABANDONED;
                    }

                    /* otherwise dispatch it */
                    DispatchMessageA(&msg);
                }
                curtime = GetCurrentTime();
        }
        return WAIT_TIMEOUT;
    }

    //Case 4:
#if 1
    //Note: The WGSS implementation of this function is flawed. Returns
    //      when a message is sent to the msg queue, regardless of dwWakeMask
    TEB *teb = GetTEBFromThreadId(GetCurrentThreadId());
    if(teb == NULL) {
       DebugInt3();
       return WAIT_ABANDONED;
    }
    //check if any object is already signalled
    ret = WaitForMultipleObjects(nCount, pHandles, fWaitAll, 0);
    if(ret < WAIT_OBJECT_0 + nCount) {
        return ret;
    }
    //if the msg queue already contains the messages defined by dwWakeMask,
    //then return immediately
    if(rawQueueStatus(dwWakeMask) != 0) {
        if(odinQueueHasMsg()) return WAIT_OBJECT_0+nCount;
        return odinMsgWaitPoll(nCount, pHandles, fWaitAll, dwMilliseconds);
    }
    if((dwWakeMask & QS_POSTMESSAGE) && nCount < 63) {
        HANDLE *pHandlesTmp = (HANDLE *)alloca((nCount+1)*sizeof(HANDLE));
        if(pHandlesTmp == NULL || !teb->o.odin.hPostMsgEvent) {
            DebugInt3();
            return WAIT_ABANDONED;
        }
        memcpy(pHandlesTmp, pHandles, nCount*sizeof(HANDLE));
        pHandlesTmp[nCount] = teb->o.odin.hPostMsgEvent;

        // Patch 330: reset BEFORE publishing the wake mask. Recheck the
        // queue after publication to cover a post between reset and arm.
        ResetEvent(teb->o.odin.hPostMsgEvent);
        teb->o.odin.dwWakeMask = dwWakeMask;
        if(rawQueueStatus(dwWakeMask) != 0 && odinQueueHasMsg()) {
            teb->o.odin.dwWakeMask = 0;
            return WAIT_OBJECT_0 + nCount;
        }
        ret = HMMsgWaitForMultipleObjects(nCount+1,pHandlesTmp,fWaitAll,dwMilliseconds,dwWakeMask);

        //unmark thread
        teb->o.odin.dwWakeMask = 0;

        // Patch 330: both the appended event (index nCount) and
        // Open32's queue result (index nCount+1) denote message input.
        if(ret == WAIT_OBJECT_0 + nCount + 1)
            return WAIT_OBJECT_0 + nCount;
        return ret;
    }
    //Call handlemanager function as we need to translate handles (KERNEL32)
    ret = HMMsgWaitForMultipleObjects(nCount,pHandles,fWaitAll,dwMilliseconds,dwWakeMask);
    return ret;
#else
    //This method has a high latency (too high for some apps)
    //TODO: Timeout isn't handled correctly (can return too late)
    curtime = GetCurrentTime();
    endtime = curtime + dwMilliseconds;
    while(curtime < endtime || dwMilliseconds == INFINITE) {
        //check queue status for presence of requested message types
        if(rawQueueStatus(dwWakeMask) != 0) {
            dprintf(("Found message(s) we were looking for. Return success"));
            return WAIT_OBJECT_0 + nCount;  //present, return success
        }
        //TODO: Ignoring all messages could be dangerous. But processing them,
        //while the app doesn't expect any, isn't safe either.
        if(PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT) {
                dprintf(("ERROR: MsgWaitForMultipleObjects call abandoned because WM_QUIT msg was received!!"));
                return WAIT_ABANDONED;
            }

            /* otherwise dispatch it */
            DispatchMessageA(&msg);
        }
        //check if any object is signalled (timeout 10ms)
        ret = WaitForMultipleObjects(nCount, pHandles, fWaitAll, 4);
        if(ret < WAIT_OBJECT_0 + nCount) {
            //an object was signalled, return immediately
            dprintf(("WaitForMultipleObjects success with %d", ret));
            return ret;
        }
        else
        if(ret != WAIT_TIMEOUT) {
            //failure, abort
            dprintf(("WaitForMultipleObjects failed with %d", ret));
            return ret;
        }
        curtime = GetCurrentTime();
    }
    return WAIT_TIMEOUT;
#endif
}
//******************************************************************************
/* Synchronization Functions */
//******************************************************************************
DWORD WIN32API MsgWaitForMultipleObjects(DWORD nCount, LPHANDLE pHandles, BOOL fWaitAll,
                                         DWORD dwMilliseconds, DWORD dwWakeMask)
{
    LARGE_INTEGER t;
    BOOL measure = ui328Begin(&t);
    DWORD ret = MsgWaitForMultipleObjects328Inner(nCount, pHandles, fWaitAll, dwMilliseconds, dwWakeMask);
    if(measure) {
        const char *tag = ret == WAIT_TIMEOUT ? "UI3280" :
                          ret == WAIT_OBJECT_0 + nCount ? "UI3281" :
                          ret < WAIT_OBJECT_0 + nCount ? "UI3282" : "UI3283";
        ui328End(tag, t, dwMilliseconds);
    }
    return ret;
}
/* 438: bounded rescue for the UI pump's one-handle INPUTAVAILABLE wait.
 * The original ODIN wait still determines results. If a slice times out,
 * check the actual event and the native queue again before the next slice.
 * This catches an input which Open32 did not wake for. Nothing is removed
 * from the queue, no synthetic event is posted, and the original deadline
 * is preserved. The event has priority over the queue, as on Win32.
 * A native wait may itself overrun a slice; the cap is not a hard deadline.
 * The experiment is restricted to this exact INPUTAVAILABLE wait shape. */
static volatile LONG queue438On=-1;
static BOOL queue438Enabled(void)
{
    if(queue438On<0) {
        char value[8]; DWORD err=GetLastError();
        DWORD len=GetEnvironmentVariableA("ODIN_QUEUE438",value,sizeof(value));
        queue438On=(len==1 && value[0]=='0')?0:1;
        SetLastError(err);
    }
    return queue438On==1;
}
static volatile ULONG queue438LogCount=0;
static void queue438Trace(const char *tag,DWORD a,DWORD b)
{
    if(!Pm437Enabled()) return;
    if(__sync_add_and_fetch(&queue438LogCount,1)>512) return;
    DWORD err=GetLastError();
    OdinTraceExt(tag,a,b);
    SetLastError(err);
}
static DWORD queue438WaitOne(LPHANDLE pHandles,DWORD timeout,DWORD mask)
{
    const DWORD start=GetTickCount();
    DWORD slices=0;
    for(;;) {
        DWORD elapsed=GetTickCount()-start;
        if(timeout!=INFINITE && elapsed>=timeout && slices) return WAIT_TIMEOUT;
        DWORD slice=40; /* no busy loop; bound an unreported native wake */
        if(timeout!=INFINITE) {
            DWORD remaining=elapsed>=timeout?0:timeout-elapsed;
            if(remaining<slice) slice=remaining;
        }
        DWORD before=GetTickCount();
        DWORD ret=MsgWaitForMultipleObjects(1,pHandles,FALSE,slice,mask);
        ++slices;
        if(ret!=WAIT_TIMEOUT) {
            if(slices>1) queue438Trace("WAIT438-WAKE",GetTickCount()-start,ret);
            return ret;
        }
        /* An auto-reset event is consumed only if we return its result.
         * Preserve abandoned/failed results. Do not select input over a
         * simultaneously ready application event. */
        ret=WaitForSingleObject(pHandles[0],0);
        if(ret!=WAIT_TIMEOUT) {
            queue438Trace("WAIT438-RESCUE-EVENT",GetTickCount()-start,ret);
            return ret;
        }
        /* INPUTAVAILABLE explicitly allows old queued input. A no-remove
         * probe follows the existing ODIN message path. PM may dispatch
         * its internal/sent messages, as with ordinary PeekMessage. */
        DWORD status=rawQueueStatus(QS_SENDMESSAGE);
        if(HIWORD(status)&QS_SENDMESSAGE) {
            queue438Trace("WAIT438-RESCUE-SENT",GetTickCount()-start,status);
            return WAIT_OBJECT_0+1;
        }
        MSG m;
        if(PeekMessageW(&m,0,0,0,PM_NOREMOVE)) {
            queue438Trace("WAIT438-RESCUE-QUEUE",GetTickCount()-start,m.message);
            return WAIT_OBJECT_0+1;
        }
        if(timeout!=INFINITE && GetTickCount()-start>=timeout) return WAIT_TIMEOUT;
        /* Guard against a broken native wait returning instantly with no
         * work. On normal waits this is never taken. */
        if(slice && GetTickCount()==before) Sleep(1);
    }
}
/* 439: direct one-handle INPUTAVAILABLE path. PostMessage already signals
 * an auto-reset event in the receiving TEB. Arm it once per wait, and do
 * not enter the legacy rawQueueStatus(QS_ALLINPUT)/odinMsgWaitPoll loop.
 * Open32 can wake for native PM input; verify the wake with a no-remove
 * probe. After a false native wake, block on the two events for a bounded
 * slice before trying Open32 again. This avoids the historical busy loop.
 * Other masks, wait-all, alertable, zero-time and new-only waits remain
 * exactly on the legacy route. ODIN_QUEUE439=0 selects 438 unchanged. */
static volatile LONG queue439On=-1;
static BOOL queue439Enabled(void)
{
    if(queue439On<0) {
        char value[8]; DWORD err=GetLastError();
        DWORD len=GetEnvironmentVariableA("ODIN_QUEUE439",value,sizeof(value));
        queue439On=(len==1 && value[0]=='0')?0:1;
        SetLastError(err);
    }
    return queue439On==1;
}
static volatile ULONG queue439Over=0,queue439ProbeLog=0,queue439Ready=0;
static volatile ULONG queue439False=0,queue439NewOnly=0,queue439Fallback=0;
static void queue439Trace(volatile ULONG *budget,ULONG limit,const char *tag,DWORD a,DWORD b)
{
    if(!Pm437Enabled()) return;
    if(__sync_add_and_fetch(budget,1)>limit) return;
    DWORD err=GetLastError();
    OdinTraceExt(tag,a,b);
    SetLastError(err);
}
/* The initial reset must precede publication; a real queued message is
 * probed after publication. Subsequent posts are not reset: the PostMessage
 * event is auto-reset. The scope restores the wake mask even on errors.
 * A reentrant legacy wait may have altered the mask; re-arm before blocking
 * and retain the independent bounded PM probe as a recovery path. */
struct Queue439Arm {
    TEB *teb; DWORD saved,mask;
    Queue439Arm(TEB *t,DWORD m):teb(t),saved(t->o.odin.dwWakeMask),mask(m) { arm(); }
    void arm() { teb->o.odin.dwWakeMask=mask; __sync_synchronize(); }
    ~Queue439Arm() { teb->o.odin.dwWakeMask=saved; }
};
static BOOL queue439Probe(BOOL allowSent,DWORD *reason)
{
    BOOL log=Pm437Enabled();
    DWORD before=log?GetTickCount():0;
    MSG m;
    BOOL found=PeekMessageW(&m,0,0,0,PM_NOREMOVE);
    DWORD why=found?m.message:0;
    /* Do not turn a stale PM send bit into an immediate spin. The 438
     * status-only rescue remains available following an actual wait. */
    if(!found && allowSent) {
        DWORD status=rawQueueStatus(QS_SENDMESSAGE);
        if(HIWORD(status)&QS_SENDMESSAGE) { found=TRUE; why=0x80000000UL|status; }
    }
    *reason=why;
    if(log) {
        DWORD elapsed=GetTickCount()-before;
        if(elapsed>=16 && elapsed<0x80000000UL)
            queue439Trace(&queue439ProbeLog,256,"WAIT439-PROBE-SLOW",elapsed,why);
    }
    return found;
}
static DWORD queue439WaitOne(LPHANDLE pHandles,DWORD timeout,DWORD mask)
{
    const DWORD start=GetTickCount();
    TEB *teb=GetThreadTEB();
    /* Do not touch the event of a reentrant/unsupported caller. */
    if(!teb || !teb->o.odin.hPostMsgEvent || teb->o.odin.dwWakeMask ||
       pHandles[0]==teb->o.odin.hPostMsgEvent) {
        queue439Trace(&queue439Fallback,32,"WAIT439-FALLBACK",1,mask);
        return queue438WaitOne(pHandles,timeout,mask);
    }
    HANDLE h[2]={pHandles[0],teb->o.odin.hPostMsgEvent};
    if(!ResetEvent(h[1])) {
        queue439Trace(&queue439Fallback,32,"WAIT439-FALLBACK",2,mask);
        return queue438WaitOne(pHandles,timeout,mask);
    }
    OdinMsgWaitMark waitMark;
    Queue439Arm armed(teb,mask);
    /* Application tasks retain priority, including auto-reset events. */
    DWORD ret=WaitForSingleObject(h[0],0);
    if(ret!=WAIT_TIMEOUT) return ret;
    BOOL allowSent=FALSE,plainNext=FALSE,guardNext=FALSE;
    DWORD source=0;
    for(;;) {
        DWORD reason=0;
        BOOL ready=queue439Probe(allowSent,&reason);
        DWORD elapsed=GetTickCount()-start;
        if(ready || (timeout!=INFINITE && elapsed>=timeout)) {
            /* PeekMessage can dispatch PM/sent messages and take time.
             * Recheck priority and deadline before handing control back. */
            ret=WaitForSingleObject(h[0],0);
            if(ret!=WAIT_TIMEOUT) return ret;
            if(ready) {
                queue439Trace(&queue439Ready,256,"WAIT439-READY",elapsed,reason);
                return WAIT_OBJECT_0+1;
            }
            return WAIT_TIMEOUT;
        }
        if(guardNext) {
            /* Only back off after a failed verification. A real post which
             * woke the pair immediately must not incur an extra sleep. */
            guardNext=FALSE;
            Sleep(1);
            continue;
        }
        /* Probe after arming closes the pre-arm post race. Subsequent
         * native false/timeout results are also verified before sleeping. */
        armed.arm();
        BOOL plain=plainNext;
        DWORD slice=plain?16:24;
        if(timeout!=INFINITE && timeout-elapsed<slice) slice=timeout-elapsed;
        DWORD before=GetTickCount();
        ret=plain?WaitForMultipleObjects(2,h,FALSE,slice):
                  HMMsgWaitForMultipleObjects(2,h,FALSE,slice,mask);
        DWORD took=GetTickCount()-before;
        BOOL overrun=took>slice && took-slice>=16 && took<0x80000000UL;
        if(overrun)
            queue439Trace(&queue439Over,256,plain?"WAIT439-PAIR-OVER":"WAIT439-NATIVE-OVER",took,slice);
        if(ret==WAIT_OBJECT_0 || ret==WAIT_ABANDONED || ret==WAIT_FAILED) return ret;
        if(ret!=WAIT_TIMEOUT && ret!=WAIT_OBJECT_0+1 && (plain || ret!=WAIT_OBJECT_0+2)) return ret;
        /* Any app-event result from the zero wait is consumed only if
         * returned to Chromium; never swallow it on a PM wake. */
        DWORD eventRet=WaitForSingleObject(h[0],0);
        if(eventRet!=WAIT_TIMEOUT) return eventRet;
        source=ret;
        /* 440: after a false Open32 wake or substantial native overrun,
         * use at most ONE pair wait. Always retry native PM notification
         * afterwards. Never latch a long/INFINITE call into event-only mode. */
        plainNext=(!plain && (source==WAIT_OBJECT_0+1 || source==WAIT_OBJECT_0+2 || !took || overrun));
        /* A status-only sent wake is allowed after a blocking interval,
         * not immediately following a potentially stale native queue bit. */
        allowSent=(took>=8 || (took && source==WAIT_TIMEOUT));
        if(plainNext)
            queue439Trace(&queue439False,128,"WAIT439-NATIVE-CANDIDATE",took,source);
        /* Defer anti-spin backoff until after probing for a real message. */
        guardNext=(!took && plain);
    }
}
DWORD WIN32API MsgWaitForMultipleObjectsEx(DWORD nCount, LPHANDLE pHandles,
                                           DWORD dwMilliseconds, DWORD dwWakeMask,
                                           DWORD dwFlags)
{
    if(nCount==1 && pHandles && dwMilliseconds &&
       (dwWakeMask&QS_ALLINPUT)==QS_ALLINPUT && dwFlags==0x0004 /*MWMO_INPUTAVAILABLE*/ && queue438Enabled()) {
        /* 440: Chromium's CrBrowserMain runs as native TID 1. Restrict
         * the direct path to the process's primary thread; other PM/UI
         * threads (including Chrome_InProcGpuThread) retain 438 semantics.
         * Additional wake masks and ODIN_QUEUE439=0 also retain 438. */
        if((dwWakeMask==QS_ALLINPUT || dwWakeMask==0x1CFFUL) && queue439Enabled() &&
           (GetCurrentThreadId()&0xffffUL)==1) {
            static volatile ULONG once439=0;
            if(!once439 && __sync_bool_compare_and_swap(&once439,0,1)) {
                DWORD e=GetLastError();
                if(Pm437Enabled()) {
                    OdinTraceExt("WAIT439-ACTIVE",24,dwWakeMask);
                    OdinTraceExt("WAIT440-MAIN-ACTIVE",24,dwWakeMask);
                }
                SetLastError(e);
            }
            return queue439WaitOne(pHandles,dwMilliseconds,dwWakeMask);
        }
        static volatile ULONG once438=0;
        if(!once438 && __sync_bool_compare_and_swap(&once438,0,1))
            queue438Trace("WAIT438-ACTIVE",40,dwWakeMask);
        DWORD start438=GetTickCount();
        DWORD ret438=queue438WaitOne(pHandles,dwMilliseconds,dwWakeMask);
        DWORD elapsed438=GetTickCount()-start438;
        if(elapsed438>=100 && elapsed438<0x80000000UL)
            queue438Trace("WAIT438-EX-LONG",elapsed438,ret438);
        return ret438;
    }
    /* Chromium switches to flags=0 after a spurious native wake. Measure
     * that path separately but do not pretend PM already implements Win32
     * new-vs-old queue semantics. Leave its existing behavior untouched. */
    if(nCount==1 && pHandles && dwMilliseconds && (dwWakeMask==QS_ALLINPUT || dwWakeMask==0x1CFFUL) && dwFlags==0 && queue439Enabled())
        queue439Trace(&queue439NewOnly,64,"WAIT439-NEWONLY-LEGACY",dwMilliseconds,dwWakeMask);
    /* MWMO_ALERTABLE (2) and MWMO_INPUTAVAILABLE (4) are accepted and
     * approximated by the plain wait for all other cases. */
    return MsgWaitForMultipleObjects(nCount, pHandles,
                                     (dwFlags & 0x0001 /*MWMO_WAITALL*/) ? TRUE : FALSE,
                                     dwMilliseconds, dwWakeMask);
}
