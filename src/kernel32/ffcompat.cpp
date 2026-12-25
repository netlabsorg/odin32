/*
 * KERNEL32 compatibility functions imported by the Mozilla Firefox 160+ binaries
 * (firefox.exe, mozglue.dll, xul.dll, plugin-container.exe, the Microsoft C++
 * runtime).  The Odin32 PE loader stops with the "non-existing api" message box
 * for an import it cannot resolve, so every function must exist; where OS/2 has no
 * equivalent the function reports "not supported" or does nothing.
 *
 * Real implementations: QueueUserWorkItem (a thread per call), SignalObjectAndWait,
 * GetLogicalProcessorInformation (one entry per CPU), ReplaceFileA, GetSystemTimes
 * (zeros), SetCriticalSectionSpinCount.
 * Job objects are faked with an event handle so that firefox.exe's launcher can
 * "create" and "close" one.
 */
#include <os2win.h>
#include <string.h>
#include <stdlib.h>
#include "odintrace.h"

#define FF_NOT_IMPL   ERROR_CALL_NOT_IMPLEMENTED

typedef struct {
    LPTHREAD_START_ROUTINE func;
    PVOID                  ctx;
} FFWORKITEM;

extern "C" void OdinNameThread(const char *name);      /* hangdump.cpp */

static DWORD WINAPI ffWorkItemThread(LPVOID p)
{
    FFWORKITEM item = *(FFWORKITEM *)p;
    OdinNameThread("OdinWorkItem");
    HeapFree(GetProcessHeap(), 0, p);
    return item.func(item.ctx);
}

extern "C" {

/*****************************************************************************
 * Vectored exception handling: Firefox only registers a crash reporting hook.
 *****************************************************************************/
PVOID WINAPI AddVectoredExceptionHandler(ULONG first, PVOID handler)
{
    return handler ? handler : (PVOID)1;
}

ULONG WINAPI RemoveVectoredExceptionHandler(PVOID handle)
{
    return 1;
}

/*****************************************************************************
 * Job objects
 *****************************************************************************/
HANDLE WINAPI CreateJobObjectW(LPSECURITY_ATTRIBUTES sa, LPCWSTR name)
{
    return CreateEventA(NULL, TRUE, FALSE, NULL);
}

BOOL WINAPI SetInformationJobObject(HANDLE job, DWORD infoClass, PVOID info, DWORD cb)
{
    return TRUE;
}

BOOL WINAPI AssignProcessToJobObject(HANDLE job, HANDLE process)
{
    return TRUE;
}

BOOL WINAPI TerminateJobObject(HANDLE job, UINT exitCode)
{
    return TRUE;
}

/*****************************************************************************
 * Console, session, power
 *****************************************************************************/
BOOL WINAPI AttachConsole(DWORD pid)
{
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}

DWORD WINAPI WTSGetActiveConsoleSessionId(void)
{
    return 0;
}

DWORD WINAPI SetThreadExecutionState(DWORD state)
{
    return 0x80000000; /* ES_CONTINUOUS */
}

DWORD WINAPI SetThreadIdealProcessor(HANDLE hThread, DWORD proc)
{
    return 0;
}

BOOL WINAPI SetDllDirectoryW(LPCWSTR path)
{
    return TRUE;
}

/* Patch 666: installer of Java 8 */
BOOL WINAPI SetDllDirectoryA(LPCSTR path)
{
    return TRUE;
}

DWORD WINAPI SetCriticalSectionSpinCount(CRITICAL_SECTION *cs, DWORD spin)
{
    return 0;
}

HANDLE WINAPI CreateMemoryResourceNotification(DWORD type)
{
    return CreateEventA(NULL, TRUE, FALSE, NULL);
}

/*****************************************************************************
 * Timer queues
 *
 * Patch 633: timers of the default queue work. LibreOffice drives its whole scheduler with them
 * (vcl/win/app/saltimer.cxx): without them everything that is due "in n ms" - finishing the first
 * picture of a window, scrolling menus, tooltips, the cursor - waited for the next message by chance,
 * usually a mouse move. One thread serves all timers. Callbacks with WT_EXECUTEINTIMERTHREAD run in
 * it, the others as a work item. Own queues (CreateTimerQueue, only the Microsoft concurrency runtime)
 * are still not supported. ODIN_TIMERQUEUE=0 restores the old behaviour.
 *****************************************************************************/
typedef VOID (WINAPI *TQ633_CALLBACK)(PVOID, BOOLEAN);
BOOL WINAPI QueueUserWorkItem(LPTHREAD_START_ROUTINE func, PVOID ctx, ULONG flags);   /* below */

typedef struct TQ633TIMER {
    struct TQ633TIMER *next;
    TQ633_CALLBACK cb;
    PVOID          param;
    DWORD          due;                   /* GetTickCount() */
    DWORD          period;
    ULONG          flags;
    BOOL           active;                /* will fire (again) */
    BOOL           deleted;               /* out of the list, freed with the last callback */
    int            running;               /* callbacks on their way or running */
    HANDLE         completion;            /* set after the last callback of a deleted timer */
} TQ633TIMER;

#define TQ633_INTIMERTHREAD  0x00000020
#define TQ633_ONLYONCE       0x00000008

static TQ633TIMER      *tq633List = NULL;
static CRITICAL_SECTION tq633Lock;
static volatile LONG    tq633Init = 0;          /* 0 no, 1 in progress, 2 ready, 3 not available */
static HANDLE           tq633Wake = 0;          /* auto reset: the timer thread looks at the list again */
static BOOL             tq633Waiting = FALSE;   /* timer thread waits ... */
static BOOL             tq633Forever = FALSE;   /* ... without a limit */
static DWORD            tq633Until   = 0;       /* ... or until then */

/* under tq633Lock: end of a callback */
static void tq633Done(TQ633TIMER *t)
{
    if(--t->running == 0 && t->deleted) {
        HANDLE completion = t->completion;
        HeapFree(GetProcessHeap(), 0, t);
        if(completion) SetEvent(completion);
    }
}

static DWORD WINAPI tq633Work(LPVOID p)
{
    TQ633TIMER *t = (TQ633TIMER *)p;
    t->cb(t->param, TRUE);
    EnterCriticalSection(&tq633Lock);
    tq633Done(t);
    LeaveCriticalSection(&tq633Lock);
    return 0;
}

static DWORD WINAPI tq633Thread(LPVOID)
{
    OdinNameThread("OdinTimerQueue");
    EnterCriticalSection(&tq633Lock);
    for(;;) {
        DWORD       now  = GetTickCount();
        TQ633TIMER *t, *best = NULL;
        for(t = tq633List; t; t = t->next)
            if(t->active && (!best || (LONG)(t->due - best->due) < 0)) best = t;

        if(best && (LONG)(best->due - now) <= 0) {
            if(best->period && !(best->flags & TQ633_ONLYONCE)) {
                best->due += best->period;
                if((LONG)(best->due - now) <= 0) best->due = now + best->period;    /* fell behind */
            }
            else best->active = FALSE;
            best->running++;
            t = best;
            BOOL inThread = (t->flags & TQ633_INTIMERTHREAD) != 0;
            LeaveCriticalSection(&tq633Lock);
            if(inThread || !QueueUserWorkItem(tq633Work, t, 0))
                tq633Work(t);
            EnterCriticalSection(&tq633Lock);
            continue;
        }
        tq633Forever = (best == NULL);
        tq633Until   = best ? best->due : 0;
        tq633Waiting = TRUE;
        DWORD ms = best ? best->due - now : INFINITE;
        LeaveCriticalSection(&tq633Lock);
        WaitForSingleObject(tq633Wake, ms);
        EnterCriticalSection(&tq633Lock);
        tq633Waiting = FALSE;
    }
    return 0;
}

static BOOL tq633Ready(void)
{
    while(tq633Init != 2) {
        if(tq633Init == 3) return FALSE;
        if(InterlockedCompareExchange((LONG *)&tq633Init, 1, 0) == 0) {
            const char *e = getenv("ODIN_TIMERQUEUE");
            DWORD  tid;
            HANDLE h = 0;
            if(!(e && *e == '0')) {
                InitializeCriticalSection(&tq633Lock);
                tq633Wake = CreateEventA(NULL, FALSE, FALSE, NULL);
                if(tq633Wake) h = CreateThread(NULL, 0x10000, tq633Thread, NULL, 0, &tid);
            }
            if(h) CloseHandle(h);
            tq633Init = h ? 2 : 3;
        }
        else if(tq633Init == 1) Sleep(1);
    }
    return TRUE;
}

/* under tq633Lock: wake the thread if it would sleep past this timer */
static void tq633Kick(TQ633TIMER *t)
{
    if(tq633Waiting && (tq633Forever || (LONG)(t->due - tq633Until) < 0)) {
        tq633Waiting = FALSE;             /* one wake is enough until it waits again */
        SetEvent(tq633Wake);
    }
}

/* under tq633Lock; address of the link to the timer or NULL */
static TQ633TIMER **tq633Find(HANDLE timer)
{
    TQ633TIMER **pp;
    for(pp = &tq633List; *pp; pp = &(*pp)->next)
        if((HANDLE)*pp == timer) return pp;
    return NULL;
}

static void tq633Arm(TQ633TIMER *t, DWORD due, DWORD period)
{
    t->active = (due != INFINITE);
    t->due    = GetTickCount() + (due > 0x7FFFFFFF ? 0x7FFFFFFF : due);
    t->period = period;
    if(t->active) tq633Kick(t);
}

HANDLE WINAPI CreateTimerQueue(void)
{
    SetLastError(FF_NOT_IMPL);
    return NULL;
}

BOOL WINAPI CreateTimerQueueTimer(PHANDLE timer, HANDLE queue, PVOID cb, PVOID param,
                                  DWORD due, DWORD period, ULONG flags)
{
    static int trace = 5;
    TQ633TIMER *t;

    if(queue || !tq633Ready()) { SetLastError(FF_NOT_IMPL); return FALSE; }
    if(!timer || !cb) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    t = (TQ633TIMER *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*t));
    if(!t) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return FALSE; }
    t->cb    = (TQ633_CALLBACK)cb;
    t->param = param;
    t->flags = flags;
    if(trace > 0) { trace--; OdinTrace("TQ633-create", NULL, due, flags); }

    EnterCriticalSection(&tq633Lock);
    t->next   = tq633List;
    tq633List = t;
    *timer    = (HANDLE)t;                /* before the callback can run */
    tq633Arm(t, due, period);
    LeaveCriticalSection(&tq633Lock);
    return TRUE;
}

BOOL WINAPI ChangeTimerQueueTimer(HANDLE queue, HANDLE timer, ULONG due, ULONG period)
{
    TQ633TIMER **pp;

    if(queue || !tq633Ready()) { SetLastError(FF_NOT_IMPL); return FALSE; }
    EnterCriticalSection(&tq633Lock);
    pp = tq633Find(timer);
    if(pp) tq633Arm(*pp, due, period);
    LeaveCriticalSection(&tq633Lock);
    if(!pp) SetLastError(ERROR_INVALID_PARAMETER);
    return pp != NULL;
}

BOOL WINAPI DeleteTimerQueueTimer(HANDLE queue, HANDLE timer, HANDLE completion)
{
    TQ633TIMER **pp, *t;
    HANDLE       hEvent = completion, hWait = 0;
    BOOL         pending = FALSE;

    if(queue || !tq633Ready()) { SetLastError(FF_NOT_IMPL); return FALSE; }
    if(completion == INVALID_HANDLE_VALUE) hEvent = 0;

    EnterCriticalSection(&tq633Lock);
    pp = tq633Find(timer);
    if(!pp) {
        LeaveCriticalSection(&tq633Lock);
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    t   = *pp;
    *pp = t->next;
    t->active = FALSE;
    if(t->running == 0)
        HeapFree(GetProcessHeap(), 0, t);
    else {
        if(completion == INVALID_HANDLE_VALUE) hEvent = hWait = CreateEventA(NULL, TRUE, FALSE, NULL);
        t->completion = hEvent;
        t->deleted    = TRUE;             /* tq633Done frees it */
        hEvent  = 0;
        pending = TRUE;
    }
    LeaveCriticalSection(&tq633Lock);

    if(hEvent) SetEvent(hEvent);          /* nothing was running */
    if(hWait) {                           /* INVALID_HANDLE_VALUE: return after the callback */
        WaitForSingleObject(hWait, INFINITE);
        CloseHandle(hWait);
        pending = FALSE;
    }
    if(pending) { SetLastError(997 /* ERROR_IO_PENDING */); return FALSE; }
    return TRUE;
}

/*****************************************************************************
 * Registered waits (RegisterWaitForSingleObject): one wait thread per
 * registration.  Chromium's ObjectWatcher uses them for every socket, pipe and
 * process event; without them a connect never completes (ERR_TIMED_OUT).
 *****************************************************************************/
typedef VOID (WINAPI *ODIN_WAITORTIMERCALLBACK)(PVOID, BOOLEAN);

extern "C" void OdinNameThread(const char *name);      /* hangdump.cpp: name for the thread census */

struct ODINWAITER;
typedef struct {
    HANDLE                   hObject;
    HANDLE                   hCancel;     /* own thread: manual reset, set by UnregisterWait(Ex) */
    HANDLE                   hThread;
    DWORD                    tid;
    ODIN_WAITORTIMERCALLBACK cb;
    PVOID                    ctx;
    DWORD                    timeout;
    ULONG                    flags;
    LONG                     refs;        /* wait thread + registration */
    struct ODINWAITER       *waiter;      /* pooled: the shared wait thread, else NULL */
    DWORD                    due;         /* pooled with timeout: GetTickCount() when it times out */
    HANDLE                   completion;  /* 383: signal only after worker/list/callback refs drain */
} ODINREGWAIT;

#define ODIN_WT_EXECUTEINWAITTHREAD 0x00000004
#define ODIN_WT_EXECUTEONLYONCE     0x00000008

static int regWaitTrace = 60;

static void regWaitRelease(ODINREGWAIT *w)
{
    if(InterlockedDecrement(&w->refs) == 0) {
        HANDLE completion = w->completion;
        if(w->hCancel) CloseHandle(w->hCancel);
        if(w->hThread) CloseHandle(w->hThread);
        HeapFree(GetProcessHeap(), 0, w);
        if(completion) SetEvent(completion);
    }
}

static DWORD WINAPI regWaitThread(LPVOID p)
{
    ODINREGWAIT *w = (ODINREGWAIT *)p;
    HANDLE       h[2];

    OdinNameThread("OdinRegWait");
    h[0] = w->hCancel;
    h[1] = w->hObject;
    for(;;) {
        DWORD rc = WaitForMultipleObjects(2, h, FALSE, w->timeout);
        if(rc == WAIT_OBJECT_0 || rc == WAIT_FAILED || rc == WAIT_ABANDONED_0)
            break;
        if(WaitForSingleObject(w->hCancel, 0) == WAIT_OBJECT_0)
            break;
        w->cb(w->ctx, (BOOLEAN)(rc == WAIT_TIMEOUT));
        if(w->flags & ODIN_WT_EXECUTEONLYONCE)
            break;
    }
    regWaitRelease(w);
    return 0;
}

/*
 * Shared wait threads for registrations with WT_EXECUTEINWAITTHREAD (Chromium's ObjectWatcher:
 * every socket, pipe and process event). One thread per registration cost 768 KB of the space
 * below 512 MB each; on pages with many connections 130 of them filled it (alias failure, crash).
 * Like Windows, one thread now waits for up to WAITER_MAX objects and runs their callbacks itself.
 * All other registrations keep their own thread (their callbacks may block).
 */
#define WAITER_MAX    30
#define WAITERS_MAX   64

typedef struct ODINWAITER {
    HANDLE       hChange;                 /* auto reset: the list changed */
    DWORD        tid;
    int          n;
    ODINREGWAIT *reg[WAITER_MAX];
    ODINREGWAIT *volatile running;        /* callback running now */
    volatile LONG gen;                    /* +1 each time the wait list is built */
    volatile LONG inWait;                 /* waiting on the handles of list <gen> */
} ODINWAITER;

static ODINWAITER      *waiters[WAITERS_MAX];
static int              nWaiters = 0;
static CRITICAL_SECTION waitLock;
static volatile LONG    waitLockInit = 0;

static void waitLockEnter(void)
{
    if(waitLockInit != 2) {
        if(InterlockedCompareExchange((LONG *)&waitLockInit, 1, 0) == 0) {
            InitializeCriticalSection(&waitLock);
            waitLockInit = 2;
        }
        else while(waitLockInit != 2) Sleep(1);
    }
    EnterCriticalSection(&waitLock);
}

/* under waitLock: 1 if it was in the list (the caller then owns the waiter's reference) */
static int waiterRemove(ODINWAITER *wt, ODINREGWAIT *w)
{
    int i;
    for(i = 0; i < wt->n; i++) {
        if(wt->reg[i] == w) {
            wt->reg[i] = wt->reg[--wt->n];
            return 1;
        }
    }
    return 0;
}

static DWORD WINAPI waiterThread(LPVOID p)
{
    ODINWAITER  *wt = (ODINWAITER *)p;
    HANDLE       h[WAITER_MAX + 1];
    ODINREGWAIT *r[WAITER_MAX];
    int          n, i;

    OdinNameThread("OdinWaitPool");
    for(;;) {
        DWORD timeout = INFINITE, now, rc;
        ODINREGWAIT *w = NULL;
        BOOLEAN timedOut = FALSE;

        waitLockEnter();
        now = GetTickCount();
        wt->gen++;
        wt->inWait = 1;
        h[0] = wt->hChange;
        n = wt->n;
        for(i = 0; i < n; i++) {
            r[i] = wt->reg[i];
            h[i + 1] = r[i]->hObject;
            if(r[i]->timeout != INFINITE) {
                DWORD left = ((LONG)(r[i]->due - now) > 0) ? r[i]->due - now : 0;
                if(left < timeout) timeout = left;
            }
        }
        LeaveCriticalSection(&waitLock);

        rc = WaitForMultipleObjects(n + 1, h, FALSE, timeout);
        /* 382: publish completion only with the list lock held.  An
         * unregister may release its list reference as soon as inWait clears. */
        waitLockEnter();
        wt->inWait = 0;
        if(rc == WAIT_OBJECT_0) { LeaveCriticalSection(&waitLock); continue; }
        if(rc > WAIT_OBJECT_0 && rc <= WAIT_OBJECT_0 + (DWORD)n)
            w = r[rc - WAIT_OBJECT_0 - 1];
        else if(rc >= WAIT_ABANDONED_0 + 1 && rc <= WAIT_ABANDONED_0 + (DWORD)n)
            w = r[rc - WAIT_ABANDONED_0 - 1];
        else if(rc == WAIT_TIMEOUT) {
            now = GetTickCount();
            for(i = 0; i < n; i++) {
                int j;
                for(j = 0; j < wt->n && wt->reg[j] != r[i]; j++) ;
                if(j < wt->n && r[i]->timeout != INFINITE &&
                   (LONG)(r[i]->due - now) <= 0) { w = r[i]; break; }
            }
            timedOut = TRUE;
        }
        else {
            /* 382: Never probe waitable objects with WaitForSingleObject(0)
             * here: a successful probe consumes auto-reset events/semaphore
             * tokens without delivering a callback. Rebuild the wait list.
             * Registered handles must stay valid until unregistration. */
            LeaveCriticalSection(&waitLock);
            Sleep(10);
            continue;
        }
        /* it may have been unregistered meanwhile */
        for(i = 0; w && i < wt->n && wt->reg[i] != w; i++) ;
        if(!w || i == wt->n) { LeaveCriticalSection(&waitLock); continue; }
        if(w->flags & ODIN_WT_EXECUTEONLYONCE) waiterRemove(wt, w);
        else if(w->timeout != INFINITE) w->due = GetTickCount() + w->timeout;
        /* 382: a recurring callback owns a reference independent of its
         * list and registration references (UnregisterWait may run now). */
        const BOOL once = (w->flags & ODIN_WT_EXECUTEONLYONCE) != 0;
        if(!once) InterlockedIncrement(&w->refs);
        wt->running = w;
        LeaveCriticalSection(&waitLock);

        w->cb(w->ctx, timedOut);

        waitLockEnter();
        wt->running = NULL;
        LeaveCriticalSection(&waitLock);
        regWaitRelease(w); /* once: removed list ref; recurring: callback ref */
    }
    return 0;
}

static BOOL waiterAdd(ODINREGWAIT *w)
{
    ODINWAITER *wt = NULL;
    int i;

    waitLockEnter();
    for(i = 0; i < nWaiters; i++)
        if(waiters[i]->n < WAITER_MAX) { wt = waiters[i]; break; }
    if(wt == NULL && nWaiters < WAITERS_MAX) {
        HANDLE th;
        wt = (ODINWAITER *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(ODINWAITER));
        if(wt) wt->hChange = CreateEventA(NULL, FALSE, FALSE, NULL);
        th = (wt && wt->hChange) ? CreateThread(NULL, 0x10000, waiterThread, wt, 0, &wt->tid) : NULL;
        if(th == NULL) {
            if(wt && wt->hChange) CloseHandle(wt->hChange);
            if(wt) HeapFree(GetProcessHeap(), 0, wt);
            wt = NULL;
        }
        else {
            CloseHandle(th);
            waiters[nWaiters++] = wt;
        }
    }
    if(wt == NULL) { LeaveCriticalSection(&waitLock); return FALSE; }
    w->waiter = wt;
    if(w->timeout != INFINITE) w->due = GetTickCount() + w->timeout;
    wt->reg[wt->n++] = w;
    LeaveCriticalSection(&waitLock);
    SetEvent(wt->hChange);
    return TRUE;
}

BOOL WINAPI RegisterWaitForSingleObject(PHANDLE phNewWaitObject, HANDLE hObject,
                                        PVOID Callback, PVOID Context,
                                        ULONG dwMilliseconds, ULONG dwFlags)
{
    ODINREGWAIT *w;

    if(phNewWaitObject == NULL || Callback == NULL) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    w = (ODINREGWAIT *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(ODINREGWAIT));
    if(w == NULL) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    w->hObject = hObject;
    w->cb      = (ODIN_WAITORTIMERCALLBACK)Callback;
    w->ctx     = Context;
    w->timeout = dwMilliseconds;
    w->flags   = dwFlags;
    w->refs    = 2;
    if(regWaitTrace > 0) {
        regWaitTrace--;
        OdinTrace("RegisterWait", "", (DWORD)hObject, dwFlags);
    }
    *phNewWaitObject = (HANDLE)w;
    if((dwFlags & ODIN_WT_EXECUTEINWAITTHREAD) && waiterAdd(w))
        return TRUE;
    w->waiter  = NULL;
    w->hCancel = CreateEventA(NULL, TRUE, FALSE, NULL);
    if(w->hCancel)
        w->hThread = CreateThread(NULL, 0x10000, regWaitThread, w, CREATE_SUSPENDED, &w->tid);
    if(w->hCancel == NULL || w->hThread == NULL) {
        if(w->hCancel) CloseHandle(w->hCancel);
        HeapFree(GetProcessHeap(), 0, w);
        *phNewWaitObject = NULL;
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    /* 608: Chromium's sound output waits like this for the next empty buffer and refills it in the
     * callback. At normal priority the thread had to queue behind the video decoder. */
    if(dwFlags == 0 && dwMilliseconds == INFINITE)
        SetThreadPriority(w->hThread, THREAD_PRIORITY_TIME_CRITICAL);
    ResumeThread(w->hThread);
    return TRUE;
}

BOOL WINAPI UnregisterWaitEx(HANDLE WaitHandle, HANDLE CompletionEvent)
{
    ODINREGWAIT *w = (ODINREGWAIT *)WaitHandle;
    BOOL pending = FALSE;
    const BOOL synchronous = CompletionEvent == INVALID_HANDLE_VALUE;
    DWORD savedError = GetLastError();

    if(w == NULL) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    /* The registration reference keeps w alive until the end of this call.
     * The last reference, not the unregistering thread, signals completion.
     * This avoids waiting for a callback that needs the calling thread. */
    if(CompletionEvent != NULL && !synchronous)
        w->completion = CompletionEvent;
    if(w->waiter) {
        ODINWAITER *wt = w->waiter;
        int had, busy;
        LONG gen;
        waitLockEnter();
        had = waiterRemove(wt, w);
        busy = wt->inWait;
        gen = wt->gen;
        LeaveCriticalSection(&waitLock);
        if(had) {
            SetEvent(wt->hChange);
            /* Preserve the 382 handle/snapshot lifetime barrier. Yield a
             * time slice rather than spinning at the caller's priority. */
            if(busy && GetCurrentThreadId() != wt->tid)
                while(wt->gen == gen && wt->inWait) Sleep(1);
            regWaitRelease(w);
        }
        waitLockEnter();
        pending = wt->running == w;
        LeaveCriticalSection(&waitLock);
        if(synchronous && pending && GetCurrentThreadId() != wt->tid) {
            while(wt->running == w) Sleep(1);
            pending = FALSE;
        }
    }
    else {
        SetEvent(w->hCancel);
        if(synchronous && GetCurrentThreadId() != w->tid) {
            WaitForSingleObject(w->hThread, INFINITE);
        }
        else {
            /* A thread handle is non-consuming when tested. A live worker
             * may still be unwinding or executing its final callback. */
            pending = WaitForSingleObject(w->hThread, 0) != WAIT_OBJECT_0;
        }
    }
    regWaitRelease(w);
    if(pending) {
        SetLastError(ERROR_IO_PENDING);
        return FALSE;
    }
    SetLastError(savedError);
    return TRUE;
}

BOOL WINAPI UnregisterWait(HANDLE wait)
{
    return UnregisterWaitEx(wait, NULL);
}

/*****************************************************************************
 * Work items and synchronisation
 *****************************************************************************/
BOOL WINAPI QueueUserWorkItem(LPTHREAD_START_ROUTINE func, PVOID ctx, ULONG flags)
{
    FFWORKITEM *item;
    HANDLE      h;

    if(func == NULL) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    item = (FFWORKITEM *)HeapAlloc(GetProcessHeap(), 0, sizeof(FFWORKITEM));
    if(item == NULL) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    item->func = func;
    item->ctx  = ctx;
    h = CreateThread(NULL, 0, ffWorkItemThread, item, 0, NULL);
    if(h == NULL) {
        HeapFree(GetProcessHeap(), 0, item);
        return FALSE;
    }
    CloseHandle(h);
    return TRUE;
}

DWORD WINAPI SignalObjectAndWait(HANDLE hSignal, HANDLE hWait, DWORD timeout, BOOL alertable)
{
    if(!SetEvent(hSignal)) {
        if(!ReleaseSemaphore(hSignal, 1, NULL)) {
            if(!ReleaseMutex(hSignal)) {
                SetLastError(ERROR_INVALID_HANDLE);
                return WAIT_FAILED;
            }
        }
    }
    return WaitForSingleObjectEx(hWait, timeout, alertable);
}

/*****************************************************************************
 * System information
 *****************************************************************************/
BOOL WINAPI GetLogicalProcessorInformation(PVOID buffer, PDWORD plen)
{
    SYSTEM_INFO si;
    DWORD       i, n, need;
    DWORD      *p = (DWORD *)buffer;  /* SYSTEM_LOGICAL_PROCESSOR_INFORMATION is 24 bytes */

    if(plen == NULL) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    GetSystemInfo(&si);
    n    = si.dwNumberOfProcessors ? si.dwNumberOfProcessors : 1;
    need = n * 24;
    if(buffer == NULL || *plen < need) {
        *plen = need;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    memset(buffer, 0, need);
    for(i = 0; i < n; i++, p += 6) {
        p[0] = 1u << (i & 31);   /* ProcessorMask */
        p[1] = 0;                /* RelationProcessorCore */
        ((BYTE *)p)[8] = 0;      /* Flags */
    }
    *plen = need;
    return TRUE;
}

BOOL WINAPI GetProcessHandleCount(HANDLE hProcess, PDWORD count)
{
    if(count == NULL) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    *count = 64;
    return TRUE;
}

BOOL WINAPI GetSystemTimes(LPFILETIME idle, LPFILETIME kernel, LPFILETIME user)
{
    if(idle)   memset(idle, 0, sizeof(FILETIME));
    if(kernel) memset(kernel, 0, sizeof(FILETIME));
    if(user)   memset(user, 0, sizeof(FILETIME));
    return TRUE;
}

int WINAPI GetGeoInfoW(DWORD geoId, DWORD geoType, LPWSTR data, int cch, WORD lang)
{
    SetLastError(ERROR_INVALID_PARAMETER);
    return 0;
}

/*****************************************************************************
 * Files
 *****************************************************************************/
BOOL WINAPI ReplaceFileA(LPCSTR replaced, LPCSTR replacement, LPCSTR backup, DWORD flags,
                         PVOID exclude, PVOID reserved)
{
    if(backup != NULL) {
        if(!CopyFileA(replaced, backup, FALSE))
            return FALSE;
    }
    return MoveFileExA(replacement, replaced, MOVEFILE_REPLACE_EXISTING);
}

/*****************************************************************************
 * Table based unwinding (not used on x86): the functions only have to exist
 *****************************************************************************/
PVOID WINAPI RtlLookupFunctionEntry(DWORD pc, PDWORD imageBase, PVOID historyTable)
{
    if(imageBase)
        *imageBase = 0;
    return NULL;
}

PVOID WINAPI RtlPcToFileHeader(PVOID pc, PVOID *base)
{
    MEMORY_BASIC_INFORMATION mbi;

    if(VirtualQuery(pc, &mbi, sizeof(mbi)) == 0) {
        if(base)
            *base = NULL;
        return NULL;
    }
    if(base)
        *base = mbi.AllocationBase;
    return mbi.AllocationBase;
}

VOID WINAPI RtlUnwindEx(PVOID targetFrame, PVOID targetIp, PVOID record, PVOID retValue, PVOID context,
                        PVOID history)
{
}

PVOID WINAPI RtlVirtualUnwind(DWORD type, DWORD imageBase, DWORD pc, PVOID entry, PVOID context,
                              PVOID *handlerData, PDWORD establisher, PVOID ctxPointers)
{
    return NULL;
}

} // extern "C"

/* Waitable timers: an event handle plus a helper thread per SetWaitableTimer call.  A newer
 * SetWaitableTimer or CancelWaitableTimer call (generation counter) stops the older thread.
 * Completion routines are not supported. */
extern "C" {

#define FF_MAXTIMERS 256

static struct { HANDLE h; volatile LONG gen; } ffTimers[FF_MAXTIMERS];
static volatile LONG ffTimerLock = 0;

typedef struct {
    int   idx;
    LONG  gen;
    DWORD due;
    DWORD period;
} FFTIMERARG;

static void ffTimerLockAcquire(void) { while(InterlockedExchange((LPLONG)&ffTimerLock, 1)) Sleep(0); }
static void ffTimerLockRelease(void) { InterlockedExchange((LPLONG)&ffTimerLock, 0); }

static int ffTimerFind(HANDLE h)
{
    int i;
    for(i = 0; i < FF_MAXTIMERS; i++)
        if(ffTimers[i].h == h && h) return i;
    return -1;
}

/* sleeps in slices; returns FALSE when the timer was set again or cancelled meanwhile */
static BOOL ffTimerSleep(int idx, LONG gen, DWORD ms)
{
    while(ms) {
        DWORD slice = ms > 50 ? 50 : ms;
        Sleep(slice);
        ms -= slice;
        if(ffTimers[idx].gen != gen) return FALSE;
    }
    return ffTimers[idx].gen == gen;
}

static DWORD WINAPI ffTimerThread(LPVOID p)
{
    FFTIMERARG a = *(FFTIMERARG *)p;
    HeapFree(GetProcessHeap(), 0, p);
    OdinNameThread("OdinTimer");

    if(!ffTimerSleep(a.idx, a.gen, a.due)) return 0;
    for(;;) {
        SetEvent(ffTimers[a.idx].h);
        if(!a.period) break;
        if(!ffTimerSleep(a.idx, a.gen, a.period)) break;
    }
    return 0;
}

HANDLE FF_CreateWaitableTimer(BOOL manual)
{
    HANDLE h = CreateEventA(NULL, manual, FALSE, NULL);
    int i;

    if(!h) return NULL;
    ffTimerLockAcquire();
    for(i = 0; i < FF_MAXTIMERS; i++)
        if(!ffTimers[i].h) { ffTimers[i].h = h; ffTimers[i].gen = 0; break; }
    ffTimerLockRelease();
    if(i == FF_MAXTIMERS) {
        CloseHandle(h);
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    SetLastError(ERROR_SUCCESS);
    return h;
}

BOOL FF_CancelWaitableTimer(HANDLE h)
{
    int i = ffTimerFind(h);
    if(i < 0) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    InterlockedIncrement((LPLONG)&ffTimers[i].gen);
    return TRUE;
}

BOOL FF_SetWaitableTimer(HANDLE h, const LARGE_INTEGER *when, LONG period, PVOID callback, LPVOID arg, BOOL resume)
{
    int i = ffTimerFind(h);
    FFTIMERARG *a;
    LONGLONG q;
    DWORD due;
    HANDLE th;
    DWORD tid;

    if(i < 0 || !when) {
        SetLastError(i < 0 ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    q = ((LONGLONG)when->HighPart << 32) | when->LowPart;
    if(q < 0) {
        LONGLONG ms = (-q) / 10000;
        due = ms > 0x7FFFFFFE ? 0x7FFFFFFE : (DWORD)ms;
    }
    else {
        FILETIME ft;
        LONGLONG now, ms;
        GetSystemTimeAsFileTime(&ft);
        now = ((LONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
        ms = q > now ? (q - now) / 10000 : 0;
        due = ms > 0x7FFFFFFE ? 0x7FFFFFFE : (DWORD)ms;
    }
    ResetEvent(h);
    a = (FFTIMERARG *)HeapAlloc(GetProcessHeap(), 0, sizeof(*a));
    if(!a) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    a->idx = i;
    a->gen = InterlockedIncrement((LPLONG)&ffTimers[i].gen);
    a->due = due;
    a->period = period > 0 ? (DWORD)period : 0;
    th = CreateThread(NULL, 0, ffTimerThread, a, 0, &tid);
    if(!th) {
        HeapFree(GetProcessHeap(), 0, a);
        return FALSE;
    }
    CloseHandle(th);
    return TRUE;
}

} // extern "C"

/* Windows 8 era memory functions: Firefox read-ahead of xul.dll (without PrefetchVirtualMemory it
 * reads the whole 170 MB library through ReadFile at start-up, which takes minutes) and a precise
 * system time (the system time of OS/2 has the resolution of the timer tick anyway). */
extern "C" {

BOOL WINAPI PrefetchVirtualMemory(HANDLE process, ULONG count, PVOID entries, ULONG flags)
{
    return TRUE;                  /* a hint; the pages are loaded on demand */
}

VOID WINAPI GetSystemTimePreciseAsFileTime(LPFILETIME ft)
{
    GetSystemTimeAsFileTime(ft);
}

//Approximation: process CPU time (100ns units from GetProcessTimes) at an assumed 3 GHz.
BOOL WINAPI QueryProcessCycleTime(HANDLE hProcess, PULONG64 cycles)
{
    FILETIME c, e, k, u;
    ULONG64 t;

    if(!cycles) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    if(!GetProcessTimes(hProcess, &c, &e, &k, &u)) return FALSE;
    t = (((ULONG64)k.dwHighDateTime << 32) | k.dwLowDateTime) + (((ULONG64)u.dwHighDateTime << 32) | u.dwLowDateTime);
    *cycles = t * 300;
    return TRUE;
}

} // extern "C"

/* patch 647: Qt 4 asks at start for LGRPID_ARABIC and LGRPID_HEBREW (support for writing from right to left).
 * flags: 1 = LGRPID_INSTALLED, 2 = LGRPID_SUPPORTED. Installed: the groups 1-6 (Western and Central Europe,
 * Baltic, Greek, Cyrillic, Turkic), supported: all 17 that exist. */
extern "C" BOOL WINAPI IsValidLanguageGroup(DWORD group, DWORD flags)
{
    if(flags == 1) return group >= 1 && group <= 6;
    if(flags == 2) return group >= 1 && group <= 17;
    return FALSE;
}

/* Patch 681: list of languages for messages, asked for by the installer of Java 8. One entry, the language of
 * the user, as a name ("de-DE") or as a number ("0407"), ended by an empty string. cch counts all characters. */
#define MUI681_ID    4
#define MUI681_NAME  8
extern "C" int WINAPI GetUserDefaultLocaleName(LPWSTR name, int cch);
static BOOL Languages681(DWORD flags, PULONG num, LPWSTR buf, PULONG cch)
{
    WCHAR name[88];
    ULONG len = 0, room;
    int   i;

    if(!num || !cch || (flags & (MUI681_ID | MUI681_NAME)) == (MUI681_ID | MUI681_NAME)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    memset(name, 0, sizeof(name));
    if(flags & MUI681_ID) {
        LANGID lang = GetUserDefaultLangID();
        for(i = 0; i < 4; i++) name[i] = "0123456789ABCDEF"[(lang >> (12 - 4*i)) & 15];
    }
    else if(GetUserDefaultLocaleName(name, 85) <= 0) return FALSE;

    while(name[len]) len++;
    len += 2;                                   /* end of the entry and of the list */
    room = *cch;
    *num = 1;
    *cch = len;
    if(!buf) return TRUE;                       /* only the size is wanted */
    if(room < len) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    memcpy(buf, name, len * sizeof(WCHAR));
    return TRUE;
}
extern "C" BOOL WINAPI GetThreadPreferredUILanguages(DWORD flags, PULONG num, LPWSTR buf, PULONG cch)
{
    return Languages681(flags, num, buf, cch);
}
extern "C" BOOL WINAPI GetUserPreferredUILanguages(DWORD flags, PULONG num, LPWSTR buf, PULONG cch)
{
    return Languages681(flags, num, buf, cch);
}
