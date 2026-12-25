/* $Id: critsection.cpp,v 1.10 2003-08-01 16:25:47 sandervl Exp $ */
/*
 * Win32 critical sections
 *
 *
 *
 * Copyright 1998 Alexandre Julliard (991031 Port)
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */

#include <os2win.h>
#include "odintrace.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <dbglog.h>
#include <debugtools.h>
#include <odinwrap.h>
#include <wprocess.h>
extern void OdinRawTrace(const char *tag, const char *str, unsigned long a, unsigned long b);
extern "C" unsigned long OdinCS455Enabled(void);
extern "C" void OdinCS455Record(unsigned long hit);

/* 455: bounded optimistic spin only without queued waiters (LockCount
 * == 0) and with a different owner. No waiter count change or semaphore
 * consumption. Stop when another contender registers. Legacy fallback. */
static BOOL cs455Spin(CRITICAL_SECTION *crit)
{
    volatile LONG *count455=&crit->LockCount;
    if(*count455!=0 || !OdinCS455Enabled()) return FALSE;
    DWORD tid=ODIN_GetCurrentThreadId();
    if(!crit->OwningThread || crit->OwningThread==tid) return FALSE;
    ULONG limit=(ULONG)crit->Reserved;
    if(!limit) limit=128;
    if(limit>256) limit=256;
    for(ULONG i=0;i<limit;++i) {
        LONG count=*count455;
        if(count==-1) {
            if(InterlockedCompareExchange(&crit->LockCount,0,-1)==-1) {
                crit->OwningThread=tid;crit->RecursionCount=1;
                OdinCS455Record(1);return TRUE;
            }
        } else if(count!=0) break;
        __asm__ __volatile__("pause" ::: "memory");
    }
    OdinCS455Record(0);return FALSE;
}


#define DBG_LOCALLOG	DBG_critsection
#include "dbglocal.h"

DECLARE_DEBUG_CHANNEL(relay)

#ifdef DEBUG

#include "heapshared.h"
#include <vmutex.h>

typedef struct _CritSectDebug
{
    struct _CritSectDebug *next;
    struct _CritSectDebug *prev;
    CRITICAL_SECTION *ThisSect;
    HANDLE CreatingThread;
    LONG EnteredCount;
} CritSectDebug;

CritSectDebug *csfirst = NULL;
CritSectDebug *cslast = NULL;
ULONG ulCritSectCount = 0;

VMutex csmutex;

void printCriticalSectionStatistic (void)
{
    ULONG leakedSectionsCount = 0;
    CritSectDebug *iter = csfirst;

    while (iter)
    {
        dprintf(("%d: Section %p, created by thread %8.8X, entered %d\n", leakedSectionsCount, iter->ThisSect, iter->CreatingThread, iter->EnteredCount));
        leakedSectionsCount++;

        CritSectDebug *next = iter->next;
        _sfree(iter);
        iter = next;
    }

    dprintf(("Total leaked sections %d, section count is %d\n", leakedSectionsCount, ulCritSectCount));
}

static CritSectDebug *checkCritSectDebug (void *DebugInfo)
{
    if (!DebugInfo)
        return NULL;

    CritSectDebug *iter = csfirst;

    while (iter)
    {
        if (iter == DebugInfo)
        {
            break;
        }

        iter = iter->next;
    }

    if (!iter)
    {
        dprintf(("DebugInfo is not in our list: %p!!!\n", DebugInfo));
    }

    return iter;
}

static void InitializeDebugInfo (CRITICAL_SECTION *crit)
{
    csmutex.enter();
    if (checkCritSectDebug (crit->DebugInfo) != NULL)
    {
        dprintf(("InitializeDebugInfo already initialized: DebugInfo %p", crit->DebugInfo));
    }
    else
    {
        CritSectDebug *pdbg = (CritSectDebug *)_smalloc(sizeof (CritSectDebug));
        if (!pdbg)
        {
            dprintf(("InitializeDebugInfo failed to allocate debug info!!!"));
        }
        else
        {
            dprintf(("InitializeDebugInfo DebugInfo: %p", pdbg));
            pdbg->ThisSect = crit;
            pdbg->CreatingThread = ODIN_GetCurrentThreadId();
            pdbg->EnteredCount = 0;

            pdbg->next = NULL;
            pdbg->prev = cslast;
            if (cslast)
            {
                cslast->next = pdbg;
            }

            cslast = pdbg;

            if (!csfirst)
            {
                csfirst = pdbg;
            }
        }

        crit->DebugInfo = pdbg;

        ulCritSectCount++;
    }

    csmutex.leave();
}

static void DeleteDebugInfo (CRITICAL_SECTION *crit)
{
    csmutex.enter();

    CritSectDebug *pdbg = checkCritSectDebug (crit->DebugInfo);

    if (pdbg)
    {
        dprintf(("Deleting critical section with DebugInfo == %p\n", pdbg));

        if (pdbg->next)
        {
            pdbg->next->prev = pdbg->prev;
        }
        else
        {
            cslast = pdbg->prev;
        }

        if (pdbg->prev)
        {
            pdbg->prev->next = pdbg->next;
        }
        else
        {
            csfirst = pdbg->next;
        }

        _sfree (pdbg);

        ulCritSectCount--;

        crit->DebugInfo = NULL;
    }

    csmutex.leave();
}

static void DebugEnterCritSect (CRITICAL_SECTION *crit)
{
    csmutex.enter();

    CritSectDebug *pdbg = checkCritSectDebug (crit->DebugInfo);

    if (!pdbg)
    {
        InitializeDebugInfo (crit);
        pdbg = checkCritSectDebug (crit->DebugInfo);
    }

    if (pdbg)
    {
        pdbg->EnteredCount++;
    }

    csmutex.leave();
}

static void DebugLeaveCritSect (CRITICAL_SECTION *crit)
{
    csmutex.enter();

    CritSectDebug *pdbg = checkCritSectDebug (crit->DebugInfo);

    if (pdbg)
    {
        pdbg->EnteredCount--;
    }

    csmutex.leave();
}
#else
#define InitializeDebugInfo(a)
#define DeleteDebugInfo(a)
#define DebugEnterCritSect(a)
#define DebugLeaveCritSect(a)
#endif



/***********************************************************************
 *           get_semaphore (allocate semaphore only when needed)
 *           Assign the semaphore atomically
 */
static inline HANDLE get_semaphore (CRITICAL_SECTION *crit)
{
    HANDLE ret = crit->LockSemaphore;

    if (!ret)
    {
        HANDLE sem = CreateSemaphoreA (NULL, 0, 1, NULL);

        if (sem)
        {
            ret = InterlockedCompareExchange ((PLONG)&crit->LockSemaphore, sem, NULL);

            if (ret)
            {
                // semaphore already assigned
                CloseHandle (sem);
            }
            else
            {
                ret = sem;
            }
        }
    }

    return ret;
}

extern "C" {

/***********************************************************************
 *           InitializeCriticalSection   (KERNEL32.472) (NTDLL.406)
 */
void WINAPI InitializeCriticalSection( CRITICAL_SECTION *crit )
{
    dprintf(("InitializeCriticalSection %x", crit));

    InitializeDebugInfo (crit);

    crit->LockCount      = -1;
    crit->RecursionCount = 0;
    crit->OwningThread   = 0;
    crit->LockSemaphore  = 0;
    crit->Reserved       = 0;
}

/***********************************************************************
 *           InitializeCriticalSectionAndSpinCount   (NTDLL.@)
 * The InitializeCriticalSectionAndSpinCount (KERNEL32) function is
 * available on NT4SP3 or later, and Win98 or later.
 * I am assuming that this is the correct definition given the MSDN
 * docs for the kernel32 functions.
 */
BOOL WINAPI InitializeCriticalSectionAndSpinCount( CRITICAL_SECTION *crit, DWORD spincount )
{
    if (spincount) dprintf(("critsection=%p: spincount=%ld not supported\n", crit, spincount));
    InitializeCriticalSection( crit );
    crit->Reserved = spincount;
    return TRUE;
}

/***********************************************************************
 *           DeleteCriticalSection   (KERNEL32.185) (NTDLL.327)
 */
void WINAPI DeleteCriticalSection( CRITICAL_SECTION *crit )
{
    dprintf(("DeleteCriticalSection %x", crit));

    DeleteDebugInfo (crit);

        if (crit->RecursionCount)  /* Should not happen */
            dprintf(("Deleting owned critical section (%p)\n", crit ));

        crit->LockCount      = -1;
        crit->RecursionCount = 0;
        crit->OwningThread   = 0;
    if (crit->LockSemaphore) CloseHandle( crit->LockSemaphore );
        crit->LockSemaphore  = 0;
    crit->Reserved       = 0;
}


/***********************************************************************
 *           EnterCriticalSection   (KERNEL32.195) (NTDLL.344)
 */
#include "stall516.h"

/* 518: Windows-like (unfair) critical sections, only with ODIN_CSUNFAIR=1.
 * The default code hands the section to a sleeping waiter: until that thread
 * has woken up nobody can use it, and a busy section turns into a convoy.
 * Here leaving frees the section at once; one waiter is woken and competes.
 * LockCount (as in Windows Vista and later):
 *   bit 0     1 = free
 *   bit 1     1 = no woken waiter is on its way
 *   bits 2..  complement of the number of sleeping waiters
 * -1 is still "free, nobody waiting". The mode is fixed for the whole process. */
/* CS518-BEGIN */
static int csUnfairState = -1;
static inline BOOL csUnfair(void)
{
    if(csUnfairState < 0) {
        const char *p = getenv("ODIN_CSUNFAIR");
        csUnfairState = (p && *p == '1');
    }
    return csUnfairState;
}

static inline BOOL cs518TryLock(CRITICAL_SECTION *crit)
{
    volatile LONG *cnt = &crit->LockCount;
    for(;;) {
        LONG old = *cnt;
        if(!(old & 1)) return FALSE;
        if(InterlockedCompareExchange(&crit->LockCount, old & ~1, old) == old) return TRUE;
    }
}

/* one wake-up token; Windows waits for ever, so only log long waits */
static void cs518Sleep(CRITICAL_SECTION *crit)
{
    for(;;) {
        HANDLE sem = get_semaphore(crit);
        DWORD res = WaitForSingleObject(sem, 60000L);
        if(res == STATUS_WAIT_0) return;
        if(res == WAIT_TIMEOUT) {
            OdinRawTrace("CS-LONGWAIT", "", (unsigned long)crit, (unsigned long)crit->OwningThread);
            continue;
        }
        RaiseException(EXCEPTION_CRITICAL_SECTION_WAIT, 0, 1, (DWORD *)&crit);
    }
}

static void cs518LockSlow(CRITICAL_SECTION *crit)
{
    volatile LONG *cnt = &crit->LockCount;
    for(;;) {
        LONG old = *cnt;
        if(old & 1) {
            if(InterlockedCompareExchange(&crit->LockCount, old & ~1, old) == old) return;
            continue;
        }
        if(InterlockedCompareExchange(&crit->LockCount, old - 4, old) != old) continue;

        for(;;) {                       /* registered as a sleeping waiter */
            cs518Sleep(crit);
            LONG cur, next;
            do {                        /* awake: take it or register again */
                cur = *cnt;
                next = cur | 2;
                if(cur & 1) next &= ~1;
                else        next -= 4;
            } while(InterlockedCompareExchange(&crit->LockCount, next, cur) != cur);
            if(cur & 1) return;
        }
    }
}

static void cs518Unlock(CRITICAL_SECTION *crit)
{
    volatile LONG *cnt = &crit->LockCount;
    LONG old, next;
    BOOL wake;
    do {
        old = *cnt;
        next = old | 1;
        wake = (old | 3) != -1 && (old & 2);
        if(wake) next = (next & ~2) + 4;
    } while(InterlockedCompareExchange(&crit->LockCount, next, old) != old);
    if(wake) ReleaseSemaphore(get_semaphore(crit), 1, NULL);
}

static void cs518Enter(CRITICAL_SECTION *crit, ULONG caller)
{
    DWORD tid = ODIN_GetCurrentThreadId();
    if(crit->OwningThread == tid) {
        crit->RecursionCount++;
        return;
    }
    BOOL got = cs518TryLock(crit);
    if(!got && OdinCS455Enabled()) {
        ULONG limit = (ULONG)crit->Reserved;
        if(!limit) limit = 128;
        if(limit > 256) limit = 256;
        for(ULONG i = 0; i < limit && !got; ++i) {
            __asm__ __volatile__("pause" ::: "memory");
            got = cs518TryLock(crit);
        }
        OdinCS455Record(got ? 1 : 0);
    }
    if(!got) {
        unsigned long stall = OdinStallBegin();
        unsigned long stallOwner = stall ? OdinHoldOwner(crit) : 0;
        cs518LockSlow(crit);
        if(stall) OdinStallEnd(1, stall, (unsigned long)crit, caller, stallOwner);
    }
    crit->OwningThread   = tid;
    crit->RecursionCount = 1;
    OdinHoldAcquired(1, crit, caller);
}
/* CS518-END */

void WINAPI EnterCriticalSection( CRITICAL_SECTION *crit )
{
    dprintf2(("EnterCriticalSection %x", crit));

#if 0
    /* bird: this is bullcrap, memset(&MyCritSect, 0, sizeof(MyCritSect)) doesn't work in w2k (at least not here).
     * besides this isn't safe. The leave code first sets owner=0 then decrements the lock, heavens knows what
     * will happen if the thread is preemted there...
     */
    // check for uninitialized critical section created with memset (, 0, )
    if (crit->LockCount != -1 && crit->OwningThread == 0)
    {
        dprintf(("Uninitialized section!!!"));
        __interrupt(3);
        InitializeCriticalSection (crit);
    }
#endif

    DebugEnterCritSect (crit);

    if(csUnfair()) {                    /* 518 */
        cs518Enter(crit, (ULONG)__builtin_return_address(0));
        return;
    }

    if(cs455Spin(crit)) {
        OdinHoldAcquired(1, crit, (ULONG)__builtin_return_address(0));
        return;
    }
    if (InterlockedIncrement (&crit->LockCount))
    {
        if (crit->OwningThread == ODIN_GetCurrentThreadId())
        {
            crit->RecursionCount++;
            return;
        }

        /* Now wait for it */
        unsigned long stall = OdinStallBegin();
        unsigned long stallOwner = stall ? OdinHoldOwner(crit) : 0;
        for (;;)
        {
            HANDLE sem = get_semaphore (crit);
            DWORD res = WaitForSingleObject (sem, 5000L);

            if (res == WAIT_TIMEOUT)
            {
                dprintf(("Critical section %p wait timed out, retrying (60 sec)\n", crit));
                res = WaitForSingleObject (sem, 60000L);
                if (res == WAIT_TIMEOUT && TRACE_ON(relay))
                {
                    dprintf(("Critical section %p wait timed out, retrying (5 min)\n", crit));
                    res = WaitForSingleObject (sem, 300000L);
                }
            }

            if (res == STATUS_WAIT_0) break;

            if (res == WAIT_TIMEOUT)
            {
                /* Windows waits forever (the deadlock exception is off by default);
                 * log the owner so a hang dump can be matched against it */
                OdinRawTrace("CS-LONGWAIT", "", (unsigned long)crit, (unsigned long)crit->OwningThread);
                continue;
            }

#if 0
            EXCEPTION_RECORD rec;

            rec.ExceptionCode    = EXCEPTION_CRITICAL_SECTION_WAIT;
            rec.ExceptionFlags   = 0;
            rec.ExceptionRecord  = NULL;
            rec.ExceptionAddress = RaiseException;  /* sic */
            rec.NumberParameters = 1;
            rec.ExceptionInformation[0] = (DWORD)crit;
            RtlRaiseException( &rec );
#endif
            dprintf(("ERROR: EnterCritSection: WaitForSingleObject returned %d -> RaiseException", res));
            RaiseException(EXCEPTION_CRITICAL_SECTION_WAIT, 0, 1, (DWORD *)&crit);
        }
        if(stall) OdinStallEnd(1, stall, (unsigned long)crit,
                               (unsigned long)__builtin_return_address(0), stallOwner);
    }

    crit->OwningThread   = ODIN_GetCurrentThreadId();
    crit->RecursionCount = 1;
    OdinHoldAcquired(1, crit, (ULONG)__builtin_return_address(0));
}


/***********************************************************************
 *           TryEnterCriticalSection   (KERNEL32.898) (NTDLL.969)
 */
BOOL WINAPI TryEnterCriticalSection( CRITICAL_SECTION *crit )
{
    BOOL ret = FALSE;

    dprintf2(("TryEnterCriticalSection %x", crit));

    if (csUnfair())                     /* 518 */
    {
        if (crit->OwningThread == ODIN_GetCurrentThreadId())
        {
            crit->RecursionCount++;
            ret = TRUE;
        }
        else if (cs518TryLock(crit))
        {
            crit->OwningThread   = ODIN_GetCurrentThreadId();
            crit->RecursionCount = 1;
            OdinHoldAcquired(1, crit, (ULONG)__builtin_return_address(0));
            ret = TRUE;
        }
    }
    else if (InterlockedCompareExchange (&crit->LockCount, 0, -1) == -1)
    {
        // LockCount was successfully changed from -1 to 0 and we own the section now
        crit->OwningThread   = ODIN_GetCurrentThreadId();
        crit->RecursionCount = 1;
        OdinHoldAcquired(1, crit, (ULONG)__builtin_return_address(0));
        ret = TRUE;
    }
    else
    {
        if (crit->OwningThread == ODIN_GetCurrentThreadId())
        {
            InterlockedIncrement (&crit->LockCount);
            crit->RecursionCount++;
            ret = TRUE;
        }
    }

    if (ret)  DebugEnterCritSect (crit);

    return ret;
}


/***********************************************************************
 *           LeaveCriticalSection   (KERNEL32.494) (NTDLL.426)
 */
void WINAPI LeaveCriticalSection( CRITICAL_SECTION *crit )
{
    dprintf2(("LeaveCriticalSection %x", crit));

    DebugLeaveCritSect (crit);

    /*
     * Wine and Windows don't check if the caller is the owner.
     * We leave this check in for debugging since odin32 may use this
     * internally and it's good to know if we mess up.
     */
#ifdef DEBUG
    if (crit->OwningThread != ODIN_GetCurrentThreadId())
    {
        dprintf(("LeaveCriticalSection: Not owner!! OwningThread=%d CurThread=%d\n", crit->OwningThread, ODIN_GetCurrentThreadId()));
        DebugInt3();
        return;
    }
#endif

    if (csUnfair())                     /* 518: recursion does not touch LockCount */
    {
        if (--crit->RecursionCount) return;
        OdinHoldRelease(crit);
        crit->OwningThread = 0;
        cs518Unlock(crit);
        return;
    }

    if (--crit->RecursionCount)
    {
        InterlockedDecrement(&crit->LockCount);
        return;
    }

    OdinHoldRelease(crit);
    crit->OwningThread = 0;

    if (InterlockedDecrement( &crit->LockCount ) >= 0)
    {
        /* Someone is waiting */
        HANDLE sem = get_semaphore (crit);
        ReleaseSemaphore (sem, 1, NULL);
    }
}


/***********************************************************************
 *           MakeCriticalSectionGlobal   (KERNEL32.515)
 */
void WINAPI MakeCriticalSectionGlobal( CRITICAL_SECTION *crit )
{
    dprintf(("MakeCriticalSectionGlobal %x", crit));

    HANDLE sem = get_semaphore(crit);

    crit->LockSemaphore = ConvertToGlobalHandle (sem);
}


/***********************************************************************
 *           ReinitializeCriticalSection   (KERNEL32.581)
 */
void WINAPI ReinitializeCriticalSection( CRITICAL_SECTION *crit )
{
    dprintf(("ReinitializeCriticalSection %x", crit));

    if (!crit->LockSemaphore)
    {
        InitializeCriticalSection (crit);
    }
}


/***********************************************************************
 *           UninitializeCriticalSection   (KERNEL32.703)
 */
void WINAPI UninitializeCriticalSection( CRITICAL_SECTION *crit )
{
    dprintf(("UninitializeCriticalSection %x", crit));
    DeleteCriticalSection (crit);
}

} // extern "C"

