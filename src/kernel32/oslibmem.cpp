/* $Id: oslibmem.cpp,v 1.7 2003-03-27 14:00:53 sandervl Exp $ */
/*
 * Wrappers for OS/2 Dos* API
 *
 * Copyright 1998-2002 Sander van Leeuwen (sandervl@xs4all.nl)
 * Copyright 2000 knut st. osmundsen (knut.stange.osmundsen@mynd.no)
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */



/*******************************************************************************
*   Header Files                                                               *
*******************************************************************************/
#define INCL_BASE
#define INCL_DOSEXCEPTIONS
#define INCL_DOSMEMMGR
#define INCL_DOSPROCESS
#define INCL_DOSFILEMGR
#define INCL_DOSERRORS
#define INCL_DOSDEVIOCTL
#define INCL_DOSDEVICES
#define INCL_DOSSEMAPHORES
#define INCL_NPIPES
#include <os2wrap.h>                     //Odin32 OS/2 api wrappers
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <win32api.h>
#include <winconst.h>
#include <win/winioctl.h>
#include <dbglog.h>
#include <vmutex.h>
#include "initterm.h"
#include "oslibdos.h"
#include "oslibmem.h"
#include "dosqss.h"
#include "win32k.h"
#include "exceptstackdump.h"

#define DBG_LOCALLOG    DBG_oslibmem
#include "dbglocal.h"

#include <_ras.h>

#ifdef RAS
RAS_TRACK_HANDLE rthVirtual = 0;

void rasInitVirtual (void)
{
    RasRegisterObjectTracking (&rthVirtual, "Virtual* memory allocation",
                               0, RAS_TRACK_FLAG_MEMORY | RAS_TRACK_FLAG_LOG_OBJECTS_AT_EXIT,
                               NULL, NULL);
}
#endif

/* 387: retain native return codes; track progress without file I/O. */
extern "C" ULONG Odin387MemBegin(ULONG addr, ULONG size, ULONG flags);
extern "C" void Odin387MemEnd(ULONG tid, ULONG rc);
extern "C" void Odin397MemResult(ULONG tid, ULONG site, ULONG size, ULONG flags, ULONG rc);
extern "C" ULONG OdinFree401Begin(ULONG site);
extern "C" void OdinFree401End(ULONG tid, ULONG rc);
/* 565: the page cache (560) must forget the pages of every block that goes away.
 * It used to happen in VirtualFree only. File views and mappings are freed without
 * it; a page marked there was decommitted seconds later under its next owner.
 * addr: start of a native object. */
extern "C" ULONG OdinPc560Count(void);
extern "C" void  OdinPc560Forget(ULONG addr, ULONG size);
extern "C" int   OdinPc560Commit(ULONG addr, ULONG size);
extern "C" int   OdinPc566Block(ULONG addr, ULONG size);
static void forgetObject565(ULONG addr)
{
    if(!addr || !OdinPc560Count()) return;
    ULONG total=0;
    while(total<0x40000000UL) {
        ULONG cb=0x40000000UL-total, fl=0;
        if(DosQueryMem((PVOID)(addr+total),&cb,&fl) || !cb || (fl&PAG_FREE)) break;
        if(total && (fl&PAG_BASE)) break;       /* next object */
        total+=(cb+0xFFF)&~0xFFFUL;
    }
    if(total) OdinPc560Forget(addr,total);
}
static APIRET trackedDosFreeMem401(PVOID addr, ULONG site)
{
    if(site!=2 && site!=3) forgetObject565((ULONG)addr);    /* 2, 3: never handed out */
    ULONG token=OdinFree401Begin(site);
    APIRET rc=DosFreeMem(addr);
    if(token) OdinFree401End(token,rc);
    return rc;
}
static APIRET trackedDosSetMem387(PVOID addr, ULONG size, ULONG flags, ULONG site)
{
    ULONG token=Odin387MemBegin((ULONG)addr,size,flags);
    APIRET rc=DosSetMem(addr,size,flags);
    Odin387MemEnd(token,rc);
    if(token) Odin397MemResult(token,site,size,flags,rc);
    return rc;
}

typedef struct _VirtAllocRec {
  ULONG baseaddr;
  ULONG size;
  ULONG attr;
  ULONG native380; // native base of a padded private allocation
  ULONG extent380;

  struct _VirtAllocRec *next;
} VirtAllocRec;

static VirtAllocRec         *allocrecords  = NULL;
static CRITICAL_SECTION_OS2  alloccritsect = {0};
/* 412: active native records, advisory totals. */
static volatile ULONG padding412[3];
/* 419: live padded records by requested size/protection, no new reservations. */
static volatile ULONG padClass419[15];
extern "C" void OdinPadClass419(ULONG *out)
{
    for(int i=0;i<15;i++) out[i]=padClass419[i];
}
static volatile ULONG trim414[13]; /* three routes x (try, fit, fallback, cleanupFail), plus avoided 4K pages */
static volatile LONG trim414Enabled=1;
extern "C" void OdinTrim414Init(void)
{
    const char *v=getenv("ODIN_TRIM414");
    trim414Enabled=!(v && v[0]=='0' && !v[1]);
}
extern "C" ULONG OdinTrim414Stats(ULONG *out)
{
    for(int i=0;i<13;i++) out[i]=trim414[i];
    return trim414Enabled;
}
/* Read-only hint from the current allocation before VirtualFree. This is
 * never proof of ownership after release. The native allocator must return
 * a new object containing the requested window. */
extern "C" void OdinTrim414Backing(ULONG base, ULONG size, ULONG *raw, ULONG *extent)
{
    *raw=0; *extent=0;
    if(!trim414Enabled) return;
    DosEnterCriticalSection(&alloccritsect);
    for(VirtAllocRec *r=allocrecords;r && r->baseaddr<=base;r=r->next) {
        if(r->baseaddr==base && r->size==size && r->native380 &&
           r->native380<=base && r->extent380>=size &&
           base-r->native380<=r->extent380-size) {
            *raw=r->native380; *extent=r->extent380; break;
        }
    }
    DosLeaveCriticalSection(&alloccritsect);
}
extern "C" void OdinPadding412(ULONG *out)
{
    for(int i=0;i<3;i++) out[i]=padding412[i];
}
static void padding412Change(VirtAllocRec *r,BOOL added)
{
    if(!r || !r->native380 || r->extent380<r->size) return;
    ULONG v[3]={1,r->size,r->extent380};
    ULONG group=r->size==0x40000UL ? 0 : r->size==0x100000UL ? 1 :
                r->size==0x200000UL ? 2 : (r->attr&PAG_COMMIT) ? 3 : 4;
    for(int i=0;i<3;i++) {
        if(added) {
            __sync_fetch_and_add(&padding412[i],v[i]);
            __sync_fetch_and_add(&padClass419[group*3+i],v[i]);
        } else {
            __sync_fetch_and_sub(&padding412[i],v[i]);
            __sync_fetch_and_sub(&padClass419[group*3+i],v[i]);
        }
    }
}

//******************************************************************************
//******************************************************************************
static BOOL addAllocRec380(ULONG baseaddr, ULONG size, ULONG attr, ULONG native380, ULONG extent380)
{
    VirtAllocRec *rec, *tmp;

    rec = (VirtAllocRec *)malloc(sizeof(VirtAllocRec));
    if(!rec) {
        return FALSE;
    }
    rec->baseaddr = baseaddr;
    rec->size     = size;
    rec->attr     = attr;
    rec->native380 = native380;
    rec->extent380 = extent380;

    DosEnterCriticalSection(&alloccritsect);
    if(!allocrecords || allocrecords->baseaddr > baseaddr) {
        rec->next     = allocrecords;
        allocrecords  = rec;
    }
    else {
        tmp = allocrecords;
        while(tmp->next) {
            if(tmp->next->baseaddr > baseaddr) {
                break;
            }
            tmp = tmp->next;
        }

        rec->next = tmp->next;
        tmp->next = rec;
    }
    padding412Change(rec,TRUE);
    DosLeaveCriticalSection(&alloccritsect);
    return TRUE;
}
void AddAllocRec(ULONG baseaddr, ULONG size, ULONG attr)
{
    if(!addAllocRec380(baseaddr, size, attr, 0, 0)) DebugInt3();
}
//******************************************************************************
//******************************************************************************
void FreeAllocRec(ULONG baseaddr)
{
    VirtAllocRec *rec = NULL, *tmp;

    if(!allocrecords) {
        DebugInt3();
        return;
    }

    DosEnterCriticalSection(&alloccritsect);
    if(allocrecords->baseaddr == baseaddr) {
        rec          = allocrecords;
        allocrecords = allocrecords->next;
    }
    else {
        tmp = allocrecords;
        while(tmp->next) {
            if(tmp->next->baseaddr == baseaddr) {
                break;
            }
            tmp = tmp->next;
        }
        if(tmp->next) {
             rec = tmp->next;
             tmp->next = tmp->next->next;
        }
        else dprintf(("ERROR: FreeAllocRec: allocation not found!! (%x)", baseaddr));
    }
    padding412Change(rec,FALSE);
    DosLeaveCriticalSection(&alloccritsect);
    if(rec) free(rec);
}
//******************************************************************************
//******************************************************************************
BOOL FindAllocRec(ULONG addr, ULONG *lpBase, ULONG *lpSize, ULONG *lpAttr)
{
    VirtAllocRec *rec = NULL;

    DosEnterCriticalSection(&alloccritsect);
    rec = allocrecords;
    while(rec) {
        if(rec->baseaddr <= addr && rec->baseaddr + rec->size > addr) {
            *lpBase = rec->baseaddr;
            *lpSize = rec->size;
            *lpAttr = rec->attr;
            break; //found it
        }
        if(rec->baseaddr > addr) {
            //sorted list, so no need to search any further
            rec = NULL;
            break;
        }
        rec = rec->next;
    }
    DosLeaveCriticalSection(&alloccritsect);
    return (rec != NULL);
}
//******************************************************************************
//TODO: Check if this works for code aliases...
//NOTE: DosAliasMem fails if the address isn't page aligned
//******************************************************************************
extern "C" VOID WIN32API OdinTraceExt(const char *tag, DWORD a, DWORD b);
extern "C" void OdinEvent348(const char *, unsigned long, unsigned long, unsigned long);
// One diagnostic row per exceptional alias path, capped per process.
static volatile ULONG alias415Count[5];
static void alias415Log(ULONG kind, const char *tag, ULONG cb, ULONG x, ULONG y)
{
    if(__sync_fetch_and_add(&alias415Count[kind],1)<16)
        OdinEvent348(tag,cb,x,y);
}
DWORD OSLibDosAliasMem(LPVOID pb, ULONG cb, LPVOID *ppbAlias, ULONG fl)
{
    DWORD rc;
    DWORD attr;
    DWORD size;

    if(!ppbAlias || !cb || cb > 0xFFFFF000UL) return 87;
    *ppbAlias = NULL;

    cb = (cb-1) & ~0xfff;
    cb+= PAGE_SIZE;

    //Measure where aliases go (QSV_MAXSHMEM = largest free block in the
    //shared arena below 512 MB, which the whole system needs: when it runs
    //out, PM and the WPS stop working). Keep 32 MB of it for the system.
    static int nShmTrace = 20;
    ULONG shmBefore = 0, shmAfter = 0;
    DosQuerySysInfo(QSV_MAXSHMEM, QSV_MAXSHMEM, &shmBefore, sizeof(shmBefore));
    // 370: a released alias may leave a reusable hole below the arena
    // boundary. Test reuse instead of rejecting solely on the preflight
    // largest-block estimate. Keep the system reserve, and undo the trial
    // before publishing the view if the measured reserve falls below it.
    // 479: ODIN_SHMRESERVE=<MB> (8..64) changes the reserve; default stays 32 MB
    static ULONG reserve479 = 0;
    if(!reserve479) {
        const char *e479 = getenv("ODIN_SHMRESERVE");
        ULONG mb = e479 ? (ULONG)atoi(e479) : 32;
        if(mb < 8 || mb > 64) mb = 32;
        reserve479 = mb * 1024UL * 1024;
    }
    // 488: ODIN_SMALLFLOOR=<MB> (1..16): aliases up to 1 MB keep only this much of the arena
    // for the system, not the whole reserve. With the reserve in force, every alias (also
    // 256 KB ones) was denied as soon as the largest free block was below 32 MB, so Chromium
    // got MAPERR371 for small shared-memory views and pages stayed incomplete.
    static ULONG small488 = (ULONG)-1;
    if(small488 == (ULONG)-1) {
        const char *e488 = getenv("ODIN_SMALLFLOOR");
        ULONG mb = e488 ? (ULONG)atoi(e488) : 0;
        small488 = (mb >= 1 && mb <= 16) ? mb * 1024UL * 1024 : 0;
    }
    const ULONG reserve = (small488 && cb <= 0x100000UL && small488 < reserve479) ? small488 : reserve479;
    BOOL trial = shmBefore && (shmBefore < reserve || cb > shmBefore - reserve);
    if(trial && (shmBefore < reserve || cb > shmBefore)) {
        alias415Log(0,"DENY415",cb,shmBefore,reserve);
        OdinTraceExt("MMV-alias-shmlow", shmBefore, cb);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    rc = DosAliasMem(pb, cb, ppbAlias, 2);
    if(rc) alias415Log(1,"NATIVE415",cb,rc,shmBefore);
    else if(!trial && cb>=0x100000UL) {
        ULONG after415=0;
        if(!DosQuerySysInfo(QSV_MAXSHMEM,QSV_MAXSHMEM,&after415,sizeof(after415)) &&
           shmBefore>after415 && shmBefore-after415>=0x100000UL)
            alias415Log(2,"DROP415",cb,shmBefore,after415);
    }
    if(trial) {
        ULONG after = 0;
        DWORD qr = DosQuerySysInfo(QSV_MAXSHMEM, QSV_MAXSHMEM, &after, sizeof(after));
        if(rc) {
            OdinEvent348("REUSE370FAIL", cb, rc, shmBefore);
        } else if(qr || after < reserve) {
            DWORD fr = trackedDosFreeMem401(*ppbAlias,1);
            OdinEvent348("REUSE370UNDO", cb, after, fr);
            *ppbAlias = NULL;
            return ERROR_NOT_ENOUGH_MEMORY;
        } else {
            OdinEvent348("REUSE370OK", cb, shmBefore, after);
        }
    }
    if(nShmTrace > 0) {
        nShmTrace--;
        DosQuerySysInfo(QSV_MAXSHMEM, QSV_MAXSHMEM, &shmAfter, sizeof(shmAfter));
        OdinTraceExt("MMV-alias-shm", shmBefore, shmAfter);
        OdinTraceExt("MMV-alias-at", rc ? 0 : (DWORD)*ppbAlias, cb);
    }
    if(rc) {
        //MapViewOfFile fails with this; log source, size and OS/2 error
        OdinTraceExt("MMV-alias-fail", (DWORD)pb, cb);
        OdinTraceExt("MMV-alias-rc", rc, 0);
        dprintf(("!ERROR!: OSLibDosAliasMem: DosAliasMem %x %x returned %d", pb, cb, rc));
        return rc;
    }
    //Now try to change the protection flags of all pages in the aliased range
    DWORD pAlias = (DWORD)*ppbAlias;

    while(pAlias < (DWORD)*ppbAlias + cb)
    {
        size = (DWORD)*ppbAlias + cb - pAlias;
        rc = DosQueryMem((PVOID)pAlias, &size, &attr);
        if(!rc && !size) rc = 87;
        if(rc != NO_ERROR) {
            alias415Log(3,"QUERY415",cb,rc,shmBefore);
            dprintf(("!ERROR!: OSLibDosAliasMem: DosQueryMem %x returned %d", pAlias, rc));
            trackedDosFreeMem401(*ppbAlias,1);
            *ppbAlias = NULL;
            return rc;
        }
        if(size > (DWORD)*ppbAlias + cb - pAlias)
            size = (DWORD)*ppbAlias + cb - pAlias;
        //Don't bother if the pages are not committed. DosSetMem will return
        //ERROR_ACCESS_DENIED.
        if(attr & PAG_COMMIT) {
            rc = trackedDosSetMem387((PVOID)pAlias, size, fl, 1);
            if(rc) {
                alias415Log(4,"SET415",cb,rc,shmBefore);
                dprintf(("!ERROR!: OSLibDosAliasMem: DosSetMem %x %x return %d", *ppbAlias, size, rc));
                trackedDosFreeMem401(*ppbAlias,1);
                *ppbAlias = NULL;
                return rc;
            }
        }
        pAlias += size;
    }
    AddAllocRec((ULONG)*ppbAlias, cb, fl);
    return 0;
}

//***************************************************************************
//Allocation memory at address helper
//***************************************************************************
#define OBJ_LOCSPECIFIC         0x00001000UL

/*
 * Reserve cbReq bytes at exactly *ppvReq (page aligned).
 *
 * OS/2 has no "allocate at address" API without Win32k, so we exploit that the
 * allocator hands out the lowest free area that is big enough: get a block; if
 * it lies below the wanted address keep it as filler (or, when it covers the
 * wanted address, give it back and fill only the gap in front of it), until a
 * block comes back at the wanted address. The fillers are freed afterwards.
 * Fails when something else occupies the range.
 */
#define ALLOCAT_MAX_FILLERS  256

/* 381: count fixed high reservations and avoided native filler searches. */
static volatile ULONG fixed381[5]; /* attempts, occupied, native calls, success, failure */
extern "C" void OdinFixed381Stats(ULONG *out)
{
    for(int i=0;i<5;i++) out[i]=fixed381[i];
}

/* 402: avoid the filler search whenever a native query positively shows
 * occupation in the requested range. Unknown query outcomes keep the
 * established fallback. No negative cache and no change to the requested VA. */
static volatile ULONG fixed402[9]; /* request, occupied, unknown, free, native, success, failure, recheck, budget */
/* 403: the old fallback can consume hundreds of native operations per call.
 * Limit the work in this diagnostic build. Still return only an allocation
 * at the exact requested address, and release all temporary fillers. */
static volatile ULONG fixed403[8]; /* reserve, commit, low, high, small, large, short-limit hits, success */
static volatile LONG fixed403Limit=0;
static int fixed403Budget(void)
{
    LONG limit=fixed403Limit;
    if(!limit) {
        const char *legacy=getenv("ODIN_FIXED403_LEGACY");
        limit=(legacy && !strcmp(legacy,"1")) ? ALLOCAT_MAX_FILLERS : 32;
        __sync_val_compare_and_swap(&fixed403Limit,0,limit);
        limit=fixed403Limit;
    }
    return (int)limit;
}
extern "C" void OdinFixed403Stats(ULONG *out)
{
    out[0]=(ULONG)fixed403Limit;
    for(int i=0;i<8;i++) out[i+1]=fixed403[i];
}
extern "C" void OdinFixed402Stats(ULONG *out)
{
    for(int i=0;i<9;i++) out[i]=fixed402[i];
}
/* 404: avoid physically committing disposable search fillers for ordinary
 * large high-arena read/write allocations. Commit only the owned exact
 * reservation. Track the existing extended allocator's fixed route too. */
static volatile ULONG fixed404[10]; /* staged, attempts, exact, commitOk,
    commitFail, exTried, exUnavailable, exUnsupported, exOk, exFail */
extern "C" void OdinFixed404Stats(ULONG *out)
{
    for(int i=0;i<10;i++) out[i]=fixed404[i];
}
static int fixed402Range(ULONG pos, ULONG left)
{
    if(!left || pos>0xffffffffUL-(left-1)) return -1;
    for(int j=0;j<32 && left;++j) {
        ULONG span=left, attr=0;
        if(DosQueryMem((PVOID)pos,&span,&attr) || !span) return -1;
        if(!(attr & PAG_FREE)) return 1;
        if(span>=left) return 0;
        if((span & 0xfffUL) || pos>0xffffffffUL-span) return -1;
        pos+=span; left-=span;
    }
    return -1;
}
int allocAtAddress(PVOID *ppvReq, ULONG cbReq, ULONG fReq)
{
    PVOID           apvFillers[ALLOCAT_MAX_FILLERS];
    int             cFillers = 0;
    PVOID           pvReq = *ppvReq;
    int             rcRet = ERROR_NOT_ENOUGH_MEMORY;
    ULONG           fl;
    int             i;

    dprintf(("allocAtAddress pvReq=%p cbReq=%lu fReq=%#lx", pvReq, cbReq, fReq));

    //memory below 512MB comes from the low arena, the rest from high memory
    fl = fReq & ~OBJ_LOCSPECIFIC;
    if ((ULONG)pvReq < 0x20000000 /*512MB*/)
        fl &= ~OBJ_ANY;
    else
        fl |= OBJ_ANY;
    cbReq = (cbReq + 0xfff) & ~0xfff;

    /* Preserve 381's subset counters, but extend the positive occupation
     * test to every fixed allocation handled by this native fallback. */
    const BOOL fast381 = (ULONG)pvReq >= 0x20000000UL &&
        !((ULONG)pvReq & 0x1fffffUL) && cbReq == 0x200000UL &&
        !(fl & PAG_COMMIT);
    const int limit403=fixed403Budget();
    __sync_fetch_and_add(&fixed402[0],1);
    __sync_fetch_and_add(&fixed403[(fl & PAG_COMMIT)?1:0],1);
    __sync_fetch_and_add(&fixed403[(ULONG)pvReq>=0x20000000UL?3:2],1);
    if(cbReq<=0x10000UL) __sync_fetch_and_add(&fixed403[4],1);
    if(cbReq>=0x200000UL) __sync_fetch_and_add(&fixed403[5],1);
    if(fast381) __sync_fetch_and_add(&fixed381[0],1);
    int check402=fixed402Range((ULONG)pvReq,cbReq);
    if(check402==1) {
        __sync_fetch_and_add(&fixed402[1],1);
        __sync_fetch_and_add(&fixed402[6],1);
        if(fast381) {
            __sync_fetch_and_add(&fixed381[1],1);
            __sync_fetch_and_add(&fixed381[4],1);
        }
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    __sync_fetch_and_add(&fixed402[check402<0 ? 2 : 3],1);

    const BOOL staged404 = (ULONG)pvReq >= 0x20000000UL &&
        cbReq >= 0x200000UL &&
        fl == (OBJ_ANY | PAG_READ | PAG_WRITE | PAG_COMMIT);
    const ULONG searchFlags404 = staged404 ? (fl & ~PAG_COMMIT) : fl;
    if(staged404) __sync_fetch_and_add(&fixed404[0],1);

    int reachedLimit403=0;
    for (i = 0; i < limit403; i++)
    {
        /* Other threads can acquire the requested region during the search.
         * Stop on confirmed occupation, never on a failed native query. */
        if(i && !(i & 31) && fixed402Range((ULONG)pvReq,cbReq)==1) {
            __sync_fetch_and_add(&fixed402[7],1);
            break;
        }
        PVOID pvNew = NULL;
        if(fast381) __sync_fetch_and_add(&fixed381[2],1);
        __sync_fetch_and_add(&fixed402[4],1);
        if(staged404) __sync_fetch_and_add(&fixed404[1],1);
        int   rc = DosAllocMem(&pvNew, cbReq, searchFlags404);

        if (rc)
            break;

        if (pvNew == pvReq)                     //got it
        {
            if(staged404) {
                __sync_fetch_and_add(&fixed404[2],1);
                rcRet = trackedDosSetMem387(pvNew, cbReq,
                            PAG_READ | PAG_WRITE | PAG_COMMIT, 2);
                if(rcRet) {
                    __sync_fetch_and_add(&fixed404[4],1);
                    trackedDosFreeMem401(pvNew,2);
                    break;
                }
                __sync_fetch_and_add(&fixed404[3],1);
            }
            rcRet = 0;
            break;
        }
        if ((char *)pvNew > (char *)pvReq)      //passed the wanted address: it is taken
        {
            trackedDosFreeMem401(pvNew,2);
            break;
        }

        if ((char *)pvNew + cbReq > (char *)pvReq)
        {
            //the block spans the wanted address: fill just the gap in front of it
            ULONG cbGap = (ULONG)pvReq - (ULONG)pvNew;
            PVOID pvGap = NULL;

            trackedDosFreeMem401(pvNew,2);
            if(fast381) __sync_fetch_and_add(&fixed381[2],1);
            __sync_fetch_and_add(&fixed402[4],1);
            if (DosAllocMem(&pvGap, cbGap, fl & ~PAG_COMMIT))
                break;
            /* Concurrent allocation can move the gap filler. Never keep a
             * filler that reaches into the requested range. */
            if((ULONG)pvGap >= (ULONG)pvReq ||
               cbGap > (ULONG)pvReq-(ULONG)pvGap) {
                trackedDosFreeMem401(pvGap,2);
                break;
            }
            apvFillers[cFillers++] = pvGap;
        }
        else
        {
            //entirely below the wanted address: keep as filler
            apvFillers[cFillers++] = pvNew;
        }
        if (cFillers >= limit403 - 1) {
            reachedLimit403=1;
            break;
        }
    }

    //give the fillers back (also on failure)
    while (cFillers-- > 0)
        trackedDosFreeMem401(apvFillers[cFillers],2);

    if(i>=limit403 || reachedLimit403) {
        __sync_fetch_and_add(&fixed402[8],1);
        if(limit403 < ALLOCAT_MAX_FILLERS) __sync_fetch_and_add(&fixed403[6],1);
    }
    if(!rcRet) __sync_fetch_and_add(&fixed403[7],1);
    __sync_fetch_and_add(&fixed402[rcRet ? 6 : 5],1);
    if(fast381) __sync_fetch_and_add(&fixed381[rcRet ? 4 : 3],1);
    return rcRet;
}

//******************************************************************************
//Allocate memory aligned at 64kb boundary
//******************************************************************************
/* Patch 345: cumulative successful request counts and 4 KiB pages.
 * Categories: high, forced-low, fixed-low, other-low, failed. */
static volatile ULONG audit345alloc[10];
extern "C" void OdinAllocAudit345(ULONG *out)
{
    for(int i=0;i<10;i++) out[i]=audit345alloc[i];
}
static void audit345Alloc(DWORD rc, LPVOID addr, DWORD size, DWORD flags, BOOL low)
{
    unsigned k = rc ? 4 : ((ULONG)addr >= 0x20000000UL ? 0 :
                 (low ? 1 : ((flags & OBJ_LOCSPECIFIC) ? 2 : 3)));
    __sync_fetch_and_add(&audit345alloc[k*2],1);
    __sync_fetch_and_add(&audit345alloc[k*2+1],(size >> 12) + ((size & 4095) != 0));
}
/* 414: one bounded smaller native reservation before the established wide
 * fallback. No previously published address is modified. Only uncommitted
 * native objects owned by this invocation are considered. */
/* 519: with ODIN_SPLITPAD=1 the gap in front of an aligned block is no longer
 * part of the block. A filler of that size is held only while the block is
 * allocated behind it, then freed, so smaller allocations can use the gap.
 * (The logs showed about 220 MB of address space lost in such gaps when
 * Chromium ran out of memory.) 0 = done, 1 = not possible, nothing held,
 * 2 = a free failed. */
/* 521: arena for the 2 MiB superpage reservations (ODIN_ARENA=1). OS/2 gives
 * an aligned 2 MiB block mostly only together with up to 2 MiB of padding. One
 * arena holds ARENA521_SLOTS aligned slots and pays the padding once. A freed
 * slot is decommitted and reused; to Windows code it is free memory.
 * 522: ODIN_ARENA=2 adds a second pool for the committed 256 KiB blocks. */
#define ARENA521_SLOTS 64               /* array size */
#define ARENA521_MAX   128
#define ARENA521_SLOT  0x200000UL
#define ARENA522_SLOT  0x40000UL
#define POOL521(size)  ((size)==ARENA521_SLOT ? 0 : 1)
enum { SLOT521_FREE=0, SLOT521_USED, SLOT521_BUSY, SLOT521_DEAD };
typedef struct {
    ULONG raw, first;                   /* object, first aligned slot */
    ULONG slot, slots, bytes;           /* slot size, slot count, object size */
    unsigned char state[ARENA521_SLOTS];
    unsigned char len[ARENA521_SLOTS];  /* slots of the allocation starting here */
} Arena521;
static Arena521 arena521[ARENA521_MAX]; /* guarded by alloccritsect */
/* per pool: on, arenas, used slots, anonymous, fixed, frees, dead, noArena */
static volatile ULONG stat521[2][8];
extern "C" void OdinArena521Stats(ULONG pool, ULONG *out)
{
    for(int i=0;i<8;i++) out[i]=stat521[pool&1][i];
}
static int arenaOn521(void)
{
    static int on=-1;
    if(on<0) {
        const char *e=getenv("ODIN_ARENA");
        on=(e && (*e=='1' || *e=='2')) ? *e-'0' : 0;
        stat521[0][0]=on; stat521[1][0]=(on==2);
    }
    return on;
}
static Arena521 *arenaFind521(ULONG addr)
{
    for(int i=0;i<ARENA521_MAX;i++)
        if(arena521[i].raw && addr>=arena521[i].raw &&
           addr-arena521[i].raw<arena521[i].bytes) return &arena521[i];
    return NULL;
}
static BOOL arenaEmpty521(Arena521 *a)
{
    for(ULONG i=0;i<a->slots;i++) if(a->state[i]!=SLOT521_FREE) return FALSE;
    return TRUE;
}
/* 1: inside an arena but not allocated as far as Windows is concerned */
static int arenaHole521(ULONG addr)
{
    int hole=0;
    if(!arenaOn521()) return 0;
    DosEnterCriticalSection(&alloccritsect);
    Arena521 *a=arenaFind521(addr);
    if(a) {
        hole = addr<a->first ||
               (addr-a->first)/a->slot>=a->slots ||
               a->state[(addr-a->first)/a->slot]!=SLOT521_USED;
    }
    DosLeaveCriticalSection(&alloccritsect);
    return hole;
}
/* takes free slots; the caller adds the record. alloccritsect is held. */
static void arenaMark521(Arena521 *a, ULONG slot, ULONG n)
{
    for(ULONG k=0;k<n;k++) a->state[slot+k]=SLOT521_USED;
    a->len[slot]=(unsigned char)n;
    stat521[POOL521(a->slot)][2]+=n;
}
static BOOL arenaRecord521(ULONG base, ULONG size, ULONG flags)
{
    if(!addAllocRec380(base,size,flags,0,0)) return FALSE;
    audit345Alloc(0,(LPVOID)base,size,flags,FALSE);
    RasAddObject(rthVirtual,base,NULL,size);
    return TRUE;
}
/* gives slots back without a record (failed allocation or finished free) */
static void arenaRelease521(Arena521 *a, ULONG slot, ULONG n, int state)
{
    DosEnterCriticalSection(&alloccritsect);
    for(ULONG k=0;k<n;k++) a->state[slot+k]=(unsigned char)state;
    ULONG pool=POOL521(a->slot);
    stat521[pool][2]-=n;
    if(state==SLOT521_DEAD) stat521[pool][6]+=n;
    else if(arenaEmpty521(a)) {
        /* keep at most one empty arena per pool */
        for(int i=0;i<ARENA521_MAX;i++) {
            if(&arena521[i]==a || !arena521[i].raw || arena521[i].slot!=a->slot ||
               !arenaEmpty521(&arena521[i])) continue;
            if(!trackedDosFreeMem401((PVOID)a->raw,6)) { a->raw=0; --stat521[pool][1]; }
            break;
        }
    }
    DosLeaveCriticalSection(&alloccritsect);
}
extern "C" BOOL OdinBan564Hit(ULONG base, ULONG size);     /* super564.h */
/* 566: commit a slot that may still hold marked pages of its last owner */
static APIRET commitSlot566(ULONG addr, ULONG size, ULONG flags)
{
    if(!OdinPc560Count()) return trackedDosSetMem387((PVOID)addr,size,flags,2);
    if(OdinPc560Commit(addr,size)) return 0;
    for(ULONG p=addr, end=addr+size; p<end; ) {
        ULONG cb=end-p, fl=0;
        APIRET rc=DosQueryMem((PVOID)p,&cb,&fl);
        if(rc || !cb) return rc ? rc : ERROR_INVALID_ADDRESS;
        cb=(cb+0xFFF)&~0xFFFUL;
        if(cb>end-p) cb=end-p;
        if(!(fl&PAG_COMMIT) && (rc=trackedDosSetMem387((PVOID)p,cb,flags,2))!=0) return rc;
        p+=cb;
    }
    return 0;
}
/* anonymous reservation of one slot; 0 = not from the arena */
static ULONG arenaTake521(ULONG size, ULONG flags, const ULONG *avoid, ULONG count)
{
    ULONG base=0, slot=0, pool=POOL521(size);
    Arena521 *a=NULL;
    if(arenaOn521()<(int)pool+1) return 0;
    DosEnterCriticalSection(&alloccritsect);
    for(int i=0;i<ARENA521_MAX && !base;i++) {
        if(!arena521[i].raw || arena521[i].slot!=size) continue;
        for(ULONG s=0;s<arena521[i].slots;s++) {
            ULONG p=arena521[i].first+s*size, k;
            if(arena521[i].state[s]!=SLOT521_FREE) continue;
            for(k=0;k<count && avoid[k]!=p;k++) ;
            if(k<count) continue;
            if(count && OdinBan564Hit(p,size)) continue;    /* 564 */
            a=&arena521[i]; slot=s; base=p;
            break;
        }
    }
    if(!base) {
        /* 32 MiB of 2 MiB slots, 16 MiB of 256 KiB slots */
        const ULONG slots=pool ? 64 : 16, bytes=slots*size+size;     /* 594: 4 KB boundaries */
        for(int i=0;i<ARENA521_MAX;i++) {
            if(arena521[i].raw) continue;
            PVOID raw=NULL;
            if(DosAllocMem(&raw,bytes,flags|OBJ_ANY)) break;
            if((ULONG)raw<0x20000000UL) { trackedDosFreeMem401(raw,3); break; }
            a=&arena521[i];
            memset(a,0,sizeof(*a));
            a->raw=(ULONG)raw;
            a->first=((ULONG)raw+size-1)&~(size-1);
            a->slot=size; a->slots=slots; a->bytes=bytes;
            slot=0;
            if(count) {     /* 564: not an area the program has refused */
                while(slot<slots && OdinBan564Hit(a->first+slot*size,size)) ++slot;
                if(slot==slots) slot=0;
            }
            base=a->first+slot*size;
            ++stat521[pool][1];
            break;
        }
        if(!base) ++stat521[pool][7];
    }
    if(base) arenaMark521(a,slot,1);
    DosLeaveCriticalSection(&alloccritsect);
    if(base && !arenaRecord521(base,size,flags)) {
        arenaRelease521(a,slot,1,SLOT521_FREE);
        return 0;
    }
    if(base) __sync_fetch_and_add(&stat521[pool][3],1);
    return base;
}
static int arenaFree521(ULONG addr);
/* reservation at an address that lies in free slots of an arena */
extern "C" BOOL OdinArena521Claim(ULONG addr, ULONG size, BOOL commit)
{
    ULONG slot=0, n=0, pool=0;
    BOOL ok=FALSE;
    if(!arenaOn521() || !size) return FALSE;
    DosEnterCriticalSection(&alloccritsect);
    Arena521 *a=arenaFind521(addr);
    if(a && addr>=a->first && !(addr&(a->slot-1)) && !(size&(a->slot-1))) {
        slot=(addr-a->first)/a->slot;
        n=size/a->slot;
        pool=POOL521(a->slot);
        if(n<=a->slots && slot+n<=a->slots) {
            ULONG k;
            for(k=0;k<n && a->state[slot+k]==SLOT521_FREE;k++) ;
            if(k==n) { arenaMark521(a,slot,n); ok=TRUE; }
        }
    }
    DosLeaveCriticalSection(&alloccritsect);
    if(!ok) return FALSE;
    ULONG attr=PAG_READ|PAG_WRITE|(commit ? PAG_COMMIT : 0);
    if(!arenaRecord521(addr,size,attr)) {
        arenaRelease521(a,slot,n,SLOT521_FREE);
        return FALSE;
    }
    if(commit && commitSlot566(addr,size,attr)) {
        arenaFree521(addr);
        return FALSE;
    }
    __sync_fetch_and_add(&stat521[pool][4],1);
    return TRUE;
}
/* -1: not arena memory, else the result of the release */
static int arenaFree521(ULONG addr)
{
    ULONG slot=0, n=0, size=0;
    if(!arenaOn521()) return -1;
    DosEnterCriticalSection(&alloccritsect);
    Arena521 *a=arenaFind521(addr);
    if(!a) { DosLeaveCriticalSection(&alloccritsect); return -1; }
    size=a->slot;
    if(addr>=a->first && !(addr&(size-1))) {
        slot=(addr-a->first)/size;
        if(slot<a->slots && a->state[slot]==SLOT521_USED) n=a->len[slot];
    }
    for(ULONG k=0;k<n;k++) a->state[slot+k]=SLOT521_BUSY;
    if(n) a->len[slot]=0;
    DosLeaveCriticalSection(&alloccritsect);
    if(!n) return ERROR_INVALID_PARAMETER;
    BOOL kept=OdinPc566Block(addr,n*size);                  /* 566: keep the pages for the next owner */
    if(!kept && OdinPc560Count()) OdinPc560Forget(addr,n*size);     /* 565: these slots only */
    FreeAllocRec(addr);
    RasRemoveObject(rthVirtual,addr);
    int state=SLOT521_FREE;
    for(ULONG p=addr, end=addr+n*size; !kept && p<end; ) {
        ULONG cb=end-p, fl=0;
        if(DosQueryMem((PVOID)p,&cb,&fl) || !cb) { state=SLOT521_DEAD; break; }
        cb=(cb+0xFFF)&~0xFFFUL;
        if(cb>end-p) cb=end-p;
        if((fl&PAG_COMMIT) && trackedDosSetMem387((PVOID)p,cb,PAG_DECOMMIT,3)) {
            state=SLOT521_DEAD; break;   /* e.g. aliased: never reuse */
        }
        p+=cb;
    }
    arenaRelease521(a,slot,n,state);
    __sync_fetch_and_add(&stat521[POOL521(size)][5],1);
    return 0;
}

/* 520: one filler is not enough: first fit puts it into any earlier hole that
 * is large enough, and the block stays where it was. So first plug the holes
 * below the block's address (large fillers first), then put the gap filler
 * there. All fillers are freed before returning. */
#define SPLIT520_MAX 96
static volatile ULONG split520[6];  /* on, tries, fit, miss, freeFail, fillers */
extern "C" void OdinSplit520Stats(ULONG *out)
{
    for(int i=0;i<6;i++) out[i]=split520[i];
}
static int split519(PVOID *out, ULONG size, ULONG pad, ULONG flags,
                    ULONG alignment, ULONG target)
{
    static int on519 = -1;
    if(on519 < 0) {
        const char *e = getenv("ODIN_SPLITPAD");
        on519 = (e && *e == '1');
        split520[0] = on519;
    }
    if(!on519 || !pad || (pad & 0xffffUL)) return 1;
    __sync_fetch_and_add(&split520[1],1);
    PVOID fill[SPLIT520_MAX], blk=NULL;
    int n=0, result=1;
    for(int pass=0; pass<4 && result==1; pass++) {
        blk=NULL;
        if(DosAllocMem(&blk,size,flags)) break;
        ULONG a=(ULONG)blk;
        if(a>=0x20000000UL && (target ? a==target : !(a&(alignment-1)))) {
            result=0; break;
        }
        if(trackedDosFreeMem401(blk,3)) { result=2; break; }
        ULONG gap=(target ? target : ((a+alignment-1)&~(alignment-1))) - a;
        if(a<0x20000000UL || !gap || gap>=0x1000000UL || (gap&0xffffUL)) break;
        ULONG f=size>gap+0x10000UL ? size-0x10000UL : gap;
        while(n<SPLIT520_MAX-1) {
            PVOID p=NULL;
            if(!DosAllocMem(&p,f,flags & ~PAG_COMMIT)) {
                if((ULONG)p<a) { fill[n++]=p; continue; }
                if(trackedDosFreeMem401(p,3)) { result=2; break; }
            }
            if(f==gap) break;
            f=((f+0x10000UL)/2)&~0xffffUL;
            if(f<gap) f=gap;
        }
        if(result!=1 || n>=SPLIT520_MAX-1) break;
        fill[n]=NULL;
        if(DosAllocMem(&fill[n],gap,flags & ~PAG_COMMIT)) break;
        ++n;
    }
    __sync_fetch_and_add(&split520[5],n);
    while(n>0)
        if(trackedDosFreeMem401(fill[--n],3)) {
            __sync_fetch_and_add(&split520[4],1);
            if(result==1) result=2;
        }
    if(result==0) *out=blk;
    __sync_fetch_and_add(&split520[result==0 ? 2 : 3],1);
    return result;
}
/* 519: extent is updated when the block was taken without its gap */
static int trim414Trial(PVOID *out, ULONG size, ULONG &extent, ULONG wide,
                        ULONG flags, ULONG alignment, ULONG target, ULONG route)
{
    *out=NULL;
    if(!trim414Enabled || !size || extent<size || wide<extent ||
       wide-extent<0x10000UL || (extent&0xfffUL)) return 1;
    __sync_fetch_and_add(&trim414[route*4],1);
    int split=split519(out,size,extent-size,flags,alignment,target);
    if(split==0) {
        extent=size;
        __sync_fetch_and_add(&trim414[route*4+1],1);
        __sync_fetch_and_add(&trim414[12],(wide-extent)>>12);
        return 0;
    }
    if(split==2) {
        __sync_fetch_and_add(&trim414[route*4+3],1); return 2;
    }
    PVOID raw=NULL;
    if(DosAllocMem(&raw,extent,flags)) {
        __sync_fetch_and_add(&trim414[route*4+2],1); return 1;
    }
    ULONG start=(ULONG)raw;
    ULONG base=target ? target : ((start+alignment-1)&~(alignment-1));
    if(start>=0x20000000UL && start<=0xffffffffUL-extent &&
       base>=start && base-start<0x200000UL && base-start<=extent-size &&
       !(base&(alignment-1))) {
        *out=raw;
        __sync_fetch_and_add(&trim414[route*4+1],1);
        __sync_fetch_and_add(&trim414[12],(wide-extent)>>12);
        return 0;
    }
    if(trackedDosFreeMem401(raw,3)) {
        __sync_fetch_and_add(&trim414[route*4+3],1); return 2;
    }
    __sync_fetch_and_add(&trim414[route*4+2],1);
    return 1;
}
#include "blockpool566.h"
#include "super564.h"
/* 380: return a naturally aligned 2 MiB anonymous reservation to avoid
 * PartitionAlloc's release/reacquire alignment retry. Keep the native object
 * alive; never claim an address we did not reserve. No committed padding. */
static volatile ULONG align380[4]; // attempts, exact, padded, fallback
extern "C" void OdinAlign380Stats(ULONG *out)
{
    for(int i=0;i<4;i++) out[i]=align380[i];
}
/* 568: opt-in 2 MiB reservation via tested WIN32K 564 D7/15.
 * Return 0=owned; 1=not attempted / safely released; 2=ambiguous.
 * No retry/fallback after an ambiguous allocating call. */
extern "C" int OdinW32k568Reserve(LPVOID *out, DWORD flags, ULONG *step, ULONG *detail, ULONG *raw390, ULONG *span390, ULONG *attr390, ULONG *rc390)
{
    const char *enabled=getenv("ODIN_W32K568");
    HFILE h=0; HMTX m=0; ULONG action=0,pl=0,dl=0,parm[2],data[6],n,attr=0,i,base;
    APIRET rc,freeRc; int result=2;
    *step=1; *detail=0; *raw390=0; *span390=0; *attr390=0; *rc390=0;
    if(!enabled || strcmp(enabled,"1")) return 1;
    rc=DosOpen((PSZ)"\\DEV\\W528A$",&h,&action,0,FILE_NORMAL,
        OPEN_ACTION_OPEN_IF_EXISTS|OPEN_ACTION_FAIL_IF_NEW,
        OPEN_ACCESS_READONLY|OPEN_SHARE_DENYNONE|OPEN_FLAGS_FAIL_ON_ERROR,NULL);
    if(rc) { *step=2; *detail=rc; return 1; }
    rc=DosDevIOCtl(h,0xd7,17,NULL,0,&pl,NULL,0,&dl);
    if(rc) { *step=3; *detail=rc; DosClose(h); return 1; }
    rc=DosCreateMutexSem((PSZ)"\\SEM32\\W32KMEM564_RESERVE",&m,DC_SEM_SHARED,FALSE);
    if(rc) rc=DosOpenMutexSem((PSZ)"\\SEM32\\W32KMEM564_RESERVE",&m);
    if(rc) { *step=4; *detail=rc; DosClose(h); return 1; }
    rc=DosRequestMutexSem(m,10000UL);
    if(rc) { *step=5; *detail=rc; DosCloseMutexSem(m); DosClose(h); return 1; }
    parm[0]=0x56400001UL; parm[1]=0x3f0000UL;
    for(i=0;i<6;i++) data[i]=0xabcdef01UL;
    pl=8; dl=16;
    rc=DosDevIOCtl(h,0xd7,15,parm,pl,&pl,&data[1],dl,&dl);
    *step=6; *detail=rc;
    if(rc || data[0]!=0xabcdef01UL || data[5]!=0xabcdef01UL ||
       parm[0]!=0x56400001UL || parm[1]!=0x3f0000UL ||
       data[1]!=0x56400004UL || data[3]!=0x3f0000UL || data[4]!=564 ||
       data[2]<0x20000000UL || data[2]>0x7fc10000UL || (data[2]&0xffffUL)) goto finish568;
    n=0x3f0000UL;
    rc=DosQueryMem((PVOID)data[2],&n,&attr);
    *step=7; *detail=rc ? rc : attr;
    *raw390=data[2]; *span390=n; *attr390=attr; *rc390=rc;
    if(rc || n<0x3f0000UL || !(attr&PAG_BASE) || (attr&(PAG_FREE|PAG_COMMIT))) goto finish568;
    /* Reserve enough 64 KiB-aligned space to fit one 2 MiB-aligned window. */
    base=(data[2]+0x1fffffUL)&~0x1fffffUL;
    if(base<data[2] || base-data[2]>0x1f0000UL) goto finish568;
    if(!addAllocRec380(base,0x200000UL,flags,data[2],0x3f0000UL)) {
        *step=9; *detail=0;
        freeRc=trackedDosFreeMem401((PVOID)data[2],3);
        if(freeRc) *detail=freeRc;
        result=freeRc?2:1;
        goto finish568;
    }
    *out=(LPVOID)base;
    audit345Alloc(0,*out,0x200000UL,flags,FALSE);
    RasAddObject(rthVirtual,base,NULL,0x200000UL);
    result=0; *step=10; *detail=base;
finish568:
    DosReleaseMutexSem(m);
    DosCloseMutexSem(m);
    DosClose(h);
    return result;
}
/* 416: counters for native aligned-reservation outcomes. Only report
 * outcomes of calls already performed by the 414 allocator. */
static volatile ULONG native416[8];
extern "C" void OdinNative416Stats(ULONG *out)
{
    for(int i=0;i<8;i++) out[i]=native416[i];
}
static volatile ULONG rot426[6]; // series, held, alternate, fallback, nativeFail, cleanupFail
extern "C" void OdinRotate426Stats(ULONG *out)
{
    for(int i=0;i<6;i++) out[i]=rot426[i];
}
static BOOL rejected426(ULONG base,const ULONG *avoid,ULONG count)
{
    for(ULONG i=0;i<count;i++) if(avoid[i]==base) return TRUE;
    return FALSE;
}
/* Hold only fresh native, reserve-only objects during this one call.
 * They are not visible as Windows allocations. Keep the original as a
 * valid fallback, and release every other object before publishing. */
static BOOL diversify426(PVOID *raw,ULONG *extent,ULONG *base,DWORD flags,
                         const ULONG *avoid,ULONG count)
{
    const ULONG size=0x200000UL, mask=size-1;
    if(!count || (flags&PAG_COMMIT)) return TRUE;
    if(count>8) count=8;
    __sync_fetch_and_add(&rot426[0],1);
    if(!rejected426(*base,avoid,count)) return TRUE;
    PVOID held[8]; ULONG spans[8], bases[8], n=0;
    BOOL ok=TRUE, alternate=FALSE;
    while(n<count && rejected426(*base,avoid,count)) {
        held[n]=*raw; spans[n]=*extent; bases[n]=*base; ++n;
        __sync_fetch_and_add(&rot426[1],1);
        *raw=NULL;
        *extent=2*size-0x1000UL;
        APIRET rc=DosAllocMem(raw,*extent,flags|OBJ_ANY);
        if(rc) {
            __sync_fetch_and_add(&rot426[4],1);
            *raw=NULL; break;
        }
        *base=((ULONG)*raw+mask)&~mask;
        if((ULONG)*raw<0x20000000UL || *base<(ULONG)*raw ||
           *base>0xffffffffUL-size || *base-(ULONG)*raw>*extent-size) {
            if(trackedDosFreeMem401(*raw,3)) ok=FALSE;
            *raw=NULL; break;
        }
        if(!rejected426(*base,avoid,count)) { alternate=TRUE; break; }
    }
    if(!alternate) {
        __sync_fetch_and_add(&rot426[3],1);
        if(*raw && trackedDosFreeMem401(*raw,3)) ok=FALSE;
        *raw=held[0]; *extent=spans[0]; *base=bases[0];
    }
    for(ULONG i=alternate?0:1;i<n;i++)
        if(trackedDosFreeMem401(held[i],3)) ok=FALSE;
    if(!ok) {
        __sync_fetch_and_add(&rot426[5],1);
        if(*raw) trackedDosFreeMem401(*raw,3);
        *raw=NULL; return FALSE;
    }
    if(alternate) __sync_fetch_and_add(&rot426[2],1);
    return TRUE;
}
extern "C" DWORD OdinAlign380Reserve(LPVOID *out, DWORD flags, BOOL *ambiguous414,
                                      const ULONG *avoid426, ULONG count426)
{
    *ambiguous414=FALSE;
    const ULONG size=0x200000UL, mask=size-1;
    PVOID raw=NULL;
    ULONG extent=size, base;
    APIRET rc;
    __sync_fetch_and_add(&align380[0],1);
    base=arenaTake521(ARENA521_SLOT,flags,avoid426,count426);
    if(base) {
        *out=(LPVOID)base;
        __sync_fetch_and_add(&align380[1],1);
        return 0;
    }
    rc=DosAllocMem(&raw,extent,flags | OBJ_ANY);
    if(rc) __sync_fetch_and_add(&native416[0],1);
    else if((ULONG)raw<0x20000000UL) __sync_fetch_and_add(&native416[1],1);
    else if((ULONG)raw&mask) __sync_fetch_and_add(&native416[2],1);
    else __sync_fetch_and_add(&native416[3],1);
    if(!rc && ((ULONG)raw < 0x20000000UL || ((ULONG)raw & mask))) {
        ULONG first=(ULONG)raw;
        rc=trackedDosFreeMem401(raw,3);
        if(rc) { *ambiguous414=TRUE; __sync_fetch_and_add(&align380[3],1); return rc; }
        raw=NULL;
        extent=size+mask-0xfff; // previous 413 fallback
        ULONG tight=size+((-first)&mask);
        int tr=first>=0x20000000UL ?
            trim414Trial(&raw,size,tight,extent,flags|OBJ_ANY,size,0,0) : 1;
        if(tr==2) { *ambiguous414=TRUE; __sync_fetch_and_add(&align380[3],1); return ERROR_NOT_ENOUGH_MEMORY; }
        if(!tr) { extent=tight; rc=0; }
        else {
            rc=DosAllocMem(&raw,extent,flags | OBJ_ANY);
            __sync_fetch_and_add(&native416[rc ? 4 : 5],1);
        }
    }
    if(rc) { __sync_fetch_and_add(&align380[3],1); return rc; }
    base=((ULONG)raw+mask)&~mask;
    if((ULONG)raw < 0x20000000UL || base < (ULONG)raw ||
       base > 0xffffffffUL-size || base-(ULONG)raw > extent-size) {
        __sync_fetch_and_add(&native416[6],1);
        if(trackedDosFreeMem401(raw,3)) *ambiguous414=TRUE;
        __sync_fetch_and_add(&align380[3],1);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    if(!diversify426(&raw,&extent,&base,flags,avoid426,count426)) {
        *ambiguous414=TRUE;
        __sync_fetch_and_add(&align380[3],1);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    if(!addAllocRec380(base,size,flags,(ULONG)raw,extent)) {
        __sync_fetch_and_add(&native416[6],1);
        if(trackedDosFreeMem401(raw,3)) *ambiguous414=TRUE;
        __sync_fetch_and_add(&align380[3],1);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    *out=(LPVOID)base;
    audit345Alloc(0,*out,size,flags,FALSE);
    RasAddObject(rthVirtual,base,NULL,size);
    __sync_fetch_and_add(&native416[7],1);
    __sync_fetch_and_add(&align380[extent==size ? 1 : 2],1);
    return 0;
}

/* 405: the renderer repeats successful anonymous committed allocations of
 * 256 KiB/1 MiB alongside failed fixed requests. Test natural alignment
 * of these anonymous RW blocks using only ordinary private reservations.
 * Padding is never committed, and the 380 record owns the native object.
 * Return TRUE only if handled (success or cleanup error).
 * Return FALSE for a clean fallback to the original allocator. */
static volatile ULONG align405[10]; /* size256K, size1M, eligible, natural,
    padded, success, reserveFail, commitFail, recordFail, cleanupFail */
extern "C" void OdinAlign405Stats(ULONG *out)
{
    for(int i=0;i<10;i++) out[i]=align405[i];
}
extern "C" BOOL OdinAlign405Commit(LPVOID *out, DWORD size, DWORD flags, DWORD *result)
{
    if(size != 0x40000UL && size != 0x100000UL) return FALSE;
    __sync_fetch_and_add(&align405[size == 0x40000UL ? 0 : 1],1);
    if(flags != (PAG_READ | PAG_WRITE | PAG_COMMIT)) return FALSE;
    const ULONG mask=size-1;
    const ULONG reserveFlags=(flags & ~PAG_COMMIT) | OBJ_ANY;
    PVOID raw=NULL;
    ULONG extent=size, base;
    APIRET rc;
    __sync_fetch_and_add(&align405[2],1);
    if(size==ARENA522_SLOT && (base=arenaTake521(size,reserveFlags,NULL,0))!=0) {
        if(!commitSlot566(base,size,flags)) {
            *out=(LPVOID)base;
            *result=0;
            __sync_fetch_and_add(&align405[3],1);
            __sync_fetch_and_add(&align405[5],1);
            return TRUE;
        }
        arenaFree521(base);
        base=0;
    }
    rc=DosAllocMem(&raw,extent,reserveFlags);
    if(rc) {
        __sync_fetch_and_add(&align405[6],1);
        return FALSE;
    }
    if((ULONG)raw < 0x20000000UL || ((ULONG)raw & mask)) {
        ULONG first=(ULONG)raw;
        const BOOL low = first < 0x20000000UL;
        rc=trackedDosFreeMem401(raw,3);
        if(rc) {
            __sync_fetch_and_add(&align405[9],1);
            *result=rc; return TRUE;
        }
        if(low) return FALSE;
        raw=NULL;
        extent=size+mask-0xfffUL;
        ULONG tight=size+((-first)&mask);
        int tr=trim414Trial(&raw,size,tight,extent,reserveFlags,size,0,1);
        if(tr==2) {
            __sync_fetch_and_add(&align405[9],1);
            *result=ERROR_NOT_ENOUGH_MEMORY; return TRUE;
        }
        if(!tr) { extent=tight; rc=0; }
        else rc=DosAllocMem(&raw,extent,reserveFlags);
        if(rc) {
            __sync_fetch_and_add(&align405[6],1);
            return FALSE;
        }
    }
    base=((ULONG)raw+mask)&~mask;
    if((ULONG)raw >= 0x20000000UL && base >= (ULONG)raw &&
       base <= 0xffffffffUL-size && base-(ULONG)raw <= extent-size) {
        rc=trackedDosSetMem387((PVOID)base,size,flags,2);
        if(rc) __sync_fetch_and_add(&align405[7],1);
        else if(addAllocRec380(base,size,flags,(ULONG)raw,extent)) {
            *out=(LPVOID)base;
            *result=0;
            audit345Alloc(0,*out,size,flags,FALSE);
            RasAddObject(rthVirtual,base,NULL,size);
            __sync_fetch_and_add(&align405[extent==size ? 3 : 4],1);
            __sync_fetch_and_add(&align405[5],1);
            return TRUE;
        } else __sync_fetch_and_add(&align405[8],1);
    }
    rc=trackedDosFreeMem401(raw,3);
    if(rc) {
        __sync_fetch_and_add(&align405[9],1);
        *result=rc;
        return TRUE;
    }
    return FALSE;
}

/* Returns -1 for clean fallback to 412, 0 for handled success, and 6
 * for ambiguous native cleanup. All eligibility checks remain in match412. */
extern "C" int OdinTrim414Fixed(ULONG target, ULONG size, ULONG alignment,
                                 BOOL reserveOnly, BOOL executable,
                                 ULONG oldRaw, ULONG oldExtent)
{
    if(!trim414Enabled || !oldRaw || !size || oldRaw<0x20000000UL ||
       oldRaw>target || oldExtent<size || target-oldRaw>=0x200000UL || target-oldRaw>oldExtent-size ||
       target>0xffffffffUL-size || (reserveOnly && executable)) return -1;
    ULONG tight=size+(target-oldRaw);
    ULONG rw=PAG_READ|PAG_WRITE|(executable ? PAG_EXECUTE : 0);
    PVOID raw=NULL;
    int tr=trim414Trial(&raw,size,tight,oldExtent,rw|OBJ_ANY,alignment,target,2);
    if(tr) return tr==2 ? 6 : -1;
    ULONG attr=reserveOnly ? rw : (rw|PAG_COMMIT);
    if((reserveOnly || !trackedDosSetMem387((PVOID)target,size,rw|PAG_COMMIT,2)) &&
       addAllocRec380(target,size,attr,(ULONG)raw,tight)) {
        audit345Alloc(0,(LPVOID)target,size,attr|OBJ_LOCSPECIFIC,FALSE);
        RasAddObject(rthVirtual,target,NULL,size);
        return 0;
    }
    if(trackedDosFreeMem401(raw,3)) {
        __sync_fetch_and_add(&trim414[11],1); return 6;
    }
    __sync_fetch_and_add(&trim414[10],1);
    return -1;
}
/* 417: narrowly scoped, opt-in low aligned reservation replay.
 * No filler search, no commit, no use of previously freed ownership.
 * QSV values are largest available blocks, not total free space. */
static volatile LONG low417Enabled=0;
static volatile ULONG low417[7];
static volatile ULONG tight418[5]; /* attempts, fits, clean misses, avoided pages, floor rejects */
extern "C" void OdinTight418Stats(ULONG *out) { for(int i=0;i<5;i++) out[i]=tight418[i]; }
extern "C" void OdinLow417Init(void)
{
    const char *v=getenv("ODIN_LOW417");
    low417Enabled=(v && v[0]=='1' && !v[1]);
}
extern "C" BOOL OdinLow417Enabled(void) { return low417Enabled!=0; }
extern "C" void OdinLow417Stats(ULONG *out)
{
    for(int i=0;i<7;i++) out[i]=low417[i];
}
static BOOL low417Room(ULONG extra)
{
    ULONG pr=0, sh=0;
    const ULONG floor=32UL*1024*1024; /* 418: retain 415 pressure reserve */
    return !DosQuerySysInfo(QSV_MAXPRMEM,QSV_MAXPRMEM,&pr,sizeof(pr)) &&
           !DosQuerySysInfo(QSV_MAXSHMEM,QSV_MAXSHMEM,&sh,sizeof(sh)) &&
           pr>=floor+extra && sh>=floor+extra;
}
extern "C" int OdinRetry417Low(ULONG target, ULONG size, ULONG extent, ULONG oldBase)
{
    if(!low417Enabled || size!=0x200000UL || extent!=0x3f0000UL ||
       target<0x10000UL || target>0x20000000UL-size ||
       (target&0x1fffffUL)) return 1;
    __sync_fetch_and_add(&low417[0],1);
    // 418: one tighter native reservation first, then the existing wide
    // path only if the smaller trial did not fit and was safely released.
    const ULONG rw=PAG_READ|PAG_WRITE;
    PVOID raw=NULL;
    if(oldBase>=0x10000UL && oldBase<=target && target-oldBase<=extent-size) {
        ULONG tight=size+(target-oldBase);
        if(tight<extent && !(tight&0xfffUL)) {
            if(low417Room(tight)) {
                __sync_fetch_and_add(&tight418[0],1);
                if(!DosAllocMem(&raw,tight,rw)) {
                    ULONG start=(ULONG)raw;
                    if(start>=0x10000UL && start<=0x20000000UL-tight &&
                       start<=target && target-start<=tight-size && low417Room(0) &&
                       addAllocRec380(target,size,rw,start,tight)) {
                        audit345Alloc(0,(LPVOID)target,size,rw|OBJ_LOCSPECIFIC,TRUE);
                        RasAddObject(rthVirtual,target,NULL,size);
                        __sync_fetch_and_add(&tight418[1],1);
                        __sync_fetch_and_add(&tight418[3],(extent-tight)>>12);
                        __sync_fetch_and_add(&low417[1],1);
                        return 0;
                    }
                    if(trackedDosFreeMem401(raw,3)) {
                        __sync_fetch_and_add(&low417[6],1); return 6;
                    }
                    raw=NULL;
                }
                __sync_fetch_and_add(&tight418[2],1);
            } else __sync_fetch_and_add(&tight418[4],1);
        }
    }
    if(!low417Room(extent)) {
        __sync_fetch_and_add(&low417[2],1); return 2;
    }
    if(DosAllocMem(&raw,extent,rw)) {
        __sync_fetch_and_add(&low417[3],1); return 3;
    }
    const ULONG start=(ULONG)raw;
    int reason=4;
    if(start>=0x10000UL && start<=0x20000000UL-extent &&
       start<=target && target-start<=extent-size) {
        if(!low417Room(0)) reason=2;
        else if(!addAllocRec380(target,size,rw,start,extent)) reason=5;
        else {
            audit345Alloc(0,(LPVOID)target,size,rw|OBJ_LOCSPECIFIC,TRUE);
            RasAddObject(rthVirtual,target,NULL,size);
            __sync_fetch_and_add(&low417[1],1);
            return 0;
        }
    }
    __sync_fetch_and_add(&low417[reason],1);
    if(trackedDosFreeMem401(raw,3)) {
        __sync_fetch_and_add(&low417[6],1); return 6;
    }
    return reason;
}
/* 412: retry with the previous anonymous extent. Never use a stale
 * address as proof of ownership. Only a fresh private object counts. */
extern "C" int OdinRetry412(ULONG target, ULONG size, ULONG extent, BOOL reserveOnly, BOOL executable)
{
    if(reserveOnly && executable) return 1;
    if(extent<=size || extent-size>0x1f0000UL) return 1;
    const ULONG pad=extent-size;
    const ULONG alignment=pad+0x10000UL;
    if(alignment<0x20000UL || (alignment&(alignment-1))) return 1;
    if(target<0x20000000UL || (target&(pad+0xffffUL)) || !size ||
       size>0x7fc00000UL || (size&0xffffUL) ||
       extent!=size+pad || target>0xffffffffUL-size) return 1;
    // Match the existing Win32 protection translation for these exact
    // request types. Only the requested span receives committed pages.
    const ULONG rw=PAG_READ|PAG_WRITE|(executable ? PAG_EXECUTE : 0);
    const ULONG original412=extent;
    PVOID raw=NULL;
    if(DosAllocMem(&raw,extent,rw|OBJ_ANY)) return 2;
    ULONG start=(ULONG)raw;
    // Keep every direct hit. The ordinary anonymous path reserves an
    // extra 64 KiB after a misaligned first result. Replay that geometry
    // only on a miss, and record the full actual backing extent.
    if(start>target || target-start>extent-size || start<0x20000000UL) {
        static volatile ULONG samples412;
        ULONG first412=start;
        BOOL trace412=__sync_fetch_and_add(&samples412,1)<16;
        if(start&0xffffUL) {
            if(trackedDosFreeMem401(raw,3)) return 6;
            extent+=0x10000UL;
            raw=NULL;
            if(DosAllocMem(&raw,extent,rw|OBJ_ANY)) return 2;
            start=(ULONG)raw;
        }
        if(trace412) {
            OdinTraceExt("RAW412-first-target",first412,target);
            OdinTraceExt("RAW412-standard-extent",start,extent);
        }
    }
    // Replay OdinAlign405Commit's padded allocation on a remaining miss.
    // Always release the previous object first. Only use fresh owned pages.
    if(!reserveOnly && !executable && (original412==0x40000UL || original412==0x100000UL) &&
       (start<0x20000000UL || start>target || target-start>extent-size)) {
        if(trackedDosFreeMem401(raw,3)) return 6;
        extent=original412*2-0x1000UL;
        raw=NULL;
        if(DosAllocMem(&raw,extent,rw|OBJ_ANY)) return 2;
        start=(ULONG)raw;
        static volatile ULONG replay412;
        if(__sync_fetch_and_add(&replay412,1)<16) {
            OdinTraceExt("PAD412-base-extent",start,extent);
            OdinTraceExt("PAD412-target-size",target,size);
        }
    }
    int reason=3;
    if(start>=0x20000000UL && start<=target && target-start<=extent-size &&
       start<=0xffffffffUL-extent) {
        const ULONG attr=reserveOnly ? rw : (rw|PAG_COMMIT);
        if(!reserveOnly && trackedDosSetMem387((PVOID)target,size,rw|PAG_COMMIT,2)) reason=4;
        else if(!addAllocRec380(target,size,attr,start,extent)) reason=5;
        else {
            audit345Alloc(0,(LPVOID)target,size,attr|OBJ_LOCSPECIFIC,FALSE);
            RasAddObject(rthVirtual,target,NULL,size);
            return 0;
        }
    }
    return trackedDosFreeMem401(raw,3) ? 6 : reason;
}

/* 523: when high memory is full, VirtualAlloc gets memory below 512 MB and eats
 * the arena that the whole system (PM, WPS) needs for shared memory.
 * ODIN_LOWFLOOR=<MB> (8..256) refuses such an allocation while the largest free
 * shared block below 512 MB is smaller than that. */
static volatile ULONG floor523[3];  /* floor MB, low results, refused */
extern "C" void OdinFloor523Stats(ULONG *out)
{
    for(int i=0;i<3;i++) out[i]=floor523[i];
}
static BOOL lowRefused523(PVOID addr)
{
    static int mb=-1;
    if(mb<0) {
        const char *e=getenv("ODIN_LOWFLOOR");
        int v=e ? atoi(e) : 0;
        mb=(v>=8 && v<=256) ? v : 0;
        floor523[0]=mb;
    }
    if((ULONG)addr>=0x20000000UL) return FALSE;
    __sync_fetch_and_add(&floor523[1],1);
    ULONG sh=0;
    if(!mb || DosQuerySysInfo(QSV_MAXSHMEM,QSV_MAXSHMEM,&sh,sizeof(sh)) ||
       sh>=(ULONG)mb*1024UL*1024UL) return FALSE;
    __sync_fetch_and_add(&floor523[2],1);
    return TRUE;
}
/* 526 (diagnostic): what OS/2 can give right after a failed VirtualAlloc.
 * w: largest free high private, high shared, low private, low shared; rc and
 * address of a test reservation of the same size; low results refused by 523. */
#ifndef QSV_MAXHPRMEM
#define QSV_MAXHPRMEM 27
#endif
#ifndef QSV_MAXHSHMEM
#define QSV_MAXHSHMEM 28
#endif
extern "C" void OdinProbe526(ULONG size, ULONG *w)
{
    static const ULONG q[4]={QSV_MAXHPRMEM,QSV_MAXHSHMEM,QSV_MAXPRMEM,QSV_MAXSHMEM};
    for(int i=0;i<4;i++)
        if(DosQuerySysInfo(q[i],q[i],&w[i],sizeof(w[i]))) w[i]=0xFFFFFFFFUL;
    PVOID p=NULL;
    w[4]=DosAllocMem(&p,(size+0x1FFFFUL)&~0xFFFFUL,PAG_READ|OBJ_ANY);
    w[5]=w[4] ? 0 : (ULONG)p;
    if(!w[4]) DosFreeMem(p);
    w[6]=floor523[2];
}
DWORD OSLibDosAllocMem(LPVOID *lplpMemAddr, DWORD cbSize, DWORD flFlags, BOOL fLowMemory)
{
    PVOID   pvMemAddr;
    DWORD   offset;
    APIRET  rc;
    BOOL    fMemFlags = flAllocMem;
    PVOID   native523 = NULL;           /* 523: base of the aligned object */

    //Override low/high memory flag if necessary
    if(fLowMemory) {
        fMemFlags = 0;
    }

    /*
     * Let's try use the extended DosAllocMem API of Win32k.sys.
     */
    const BOOL fixedRoute404 = (flFlags & OBJ_LOCSPECIFIC) != 0;
    if (libWin32kInstalled())
    {
        if(fixedRoute404) __sync_fetch_and_add(&fixed404[5],1);
        rc = DosAllocMemEx(lplpMemAddr, cbSize, flFlags | fMemFlags | OBJ_ALIGN64K);
        if(fixedRoute404) {
            unsigned k404 = rc == ERROR_NOT_SUPPORTED ? 7 : (rc ? 9 : 8);
            __sync_fetch_and_add(&fixed404[k404],1);
        }
#ifdef RAS
        if (rc == NO_ERROR)
        {
            RasAddObject (rthVirtual, (ULONG)*lplpMemAddr, NULL, cbSize);
        }
#endif
        if (rc != ERROR_NOT_SUPPORTED) { /* Win32k result */
            audit345Alloc(rc, rc ? NULL : *lplpMemAddr, cbSize, flFlags, fLowMemory);
            return rc;
        }
    }
    else if(fixedRoute404) __sync_fetch_and_add(&fixed404[6],1);

    /*
     * If no or old Win32k fall back to old method.
     */

    if (flFlags & OBJ_LOCSPECIFIC)
    {
        pvMemAddr = *lplpMemAddr;                       //the wanted address
        rc = allocAtAddress(&pvMemAddr, cbSize, (flFlags & ~OBJ_LOCSPECIFIC) | fMemFlags);
    } else
    {
        rc = DosAllocMem(&pvMemAddr, cbSize, flFlags | fMemFlags);
    }
    if(rc) {
        dprintf(("!ERROR!: DosAllocMem failed with rc %d", rc));
        audit345Alloc(rc, NULL, cbSize, flFlags, fLowMemory);
        return rc;
    }
    // already 64k aligned ?
    if((ULONG) pvMemAddr & 0xFFFF)
    {
        ULONG addr64kb;

        //free misaligned allocated memory
        trackedDosFreeMem401(pvMemAddr,4);

        //Allocate 64kb more so we can round the address to a 64kb aligned value
        rc = DosAllocMem((PPVOID)&addr64kb, cbSize + 64*1024,  (flFlags & ~PAG_COMMIT) | fMemFlags);
        if(rc) {
            dprintf(("!ERROR!: DosAllocMem failed with rc %d", rc));
            audit345Alloc(rc, NULL, cbSize, flFlags, fLowMemory);
            return rc;
        }

        native523 = (PVOID)addr64kb;
        PVOID baseAddr = (PVOID)addr64kb; // sunlover20040613: save returned address for a possible Free on failure

        dprintf(("Allocate aligned memory %x -> %x", addr64kb, (addr64kb + 0xFFFF) & ~0xFFFF));

        if(addr64kb & 0xFFFF) {
            addr64kb         = (addr64kb + 0xFFFF) & ~0xFFFF;
        }
        pvMemAddr = (PVOID)addr64kb;

        //and set the correct page flags for the request range
        if((flFlags & ~PAG_COMMIT) != flFlags) {
            rc = trackedDosSetMem387(pvMemAddr, cbSize, flFlags, 2);
            if(rc) {
                dprintf(("!ERROR!: DosSetMem failed with rc %d", rc));
                trackedDosFreeMem401(baseAddr,5); // sunlover20040613: Free allocated memory
                audit345Alloc(rc, NULL, cbSize, flFlags, fLowMemory);
                return rc;
            }
        }
    }

    if(!rc && !fLowMemory && lowRefused523(pvMemAddr)) {
        if(!native523) native523 = pvMemAddr;
        trackedDosFreeMem401(native523,5);
        audit345Alloc(ERROR_NOT_ENOUGH_MEMORY, NULL, cbSize, flFlags, fLowMemory);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    if(!rc) {
        *lplpMemAddr = pvMemAddr;
        AddAllocRec((ULONG)pvMemAddr, cbSize, flFlags);
        RasAddObject (rthVirtual, (ULONG)*lplpMemAddr, NULL, cbSize);
    }
    audit345Alloc(rc, rc ? NULL : *lplpMemAddr, cbSize, flFlags, fLowMemory);
    return rc;
}
//******************************************************************************
//Locate the base page of a memory allocation (the page with the PAG_BASE attribute)
//******************************************************************************
//******************************************************************************
//Tells VirtualQuery where a VirtualAlloc'ed range really ends. Aligning to 64kb
//makes us allocate more OS/2 memory than was asked for; Windows reports exactly
//the requested range (HotSpot checks this when it releases a reservation).
//Returns 1 if addr is inside a recorded range (*lpEnd = end of the range),
//2 if addr is the first byte after a recorded range (alignment filler follows),
//0 otherwise.
//******************************************************************************
int OSLibDosQueryAllocEnd(ULONG addr, ULONG *lpEnd)
{
    VirtAllocRec *rec;
    int           ret = 0;

    if(arenaHole521(addr)) return 2;    // 521: free slot of an arena
    DosEnterCriticalSection(&alloccritsect);
    for(rec = allocrecords; rec; rec = rec->next) {
        if(rec->native380 && addr >= rec->native380 &&
           addr-rec->native380 < rec->extent380 &&
           (addr < rec->baseaddr || addr-rec->baseaddr >= rec->size)) {
            ret=2; break; // hidden native padding, not a Windows allocation
        }
        if(rec->baseaddr > addr)
            break;                              //sorted list
        if(addr < rec->baseaddr + rec->size) {
            *lpEnd = rec->baseaddr + rec->size;
            ret = 1;
            break;
        }
        if(addr == rec->baseaddr + rec->size) {
            ret = 2;
        }
    }
    DosLeaveCriticalSection(&alloccritsect);
    return ret;
}
//******************************************************************************
//******************************************************************************
PVOID OSLibDosFindMemBase(LPVOID lpMemAddr, DWORD *lpAttr)
{
    ULONG  ulAttr, ulSize, ulAddr, ulBase;
    APIRET rc;
    VirtAllocRec *allocrec;

    *lpAttr = 0;

    if(FindAllocRec((ULONG)lpMemAddr, &ulBase, &ulSize, lpAttr) == TRUE) {
        return (PVOID)ulBase;
    }

    ulSize = PAGE_SIZE;
    rc = DosQueryMem(lpMemAddr, &ulSize, &ulAttr);
    if(rc != NO_ERROR) {
        dprintf(("!ERROR!: OSLibDosFindMemBase: DosQueryMem %x failed with rc %d", lpMemAddr, rc));
        return lpMemAddr;
    }
    if(!(ulAttr & PAG_BASE)) {
        //Not the base of the initial allocation (can happen due to alignment) or app
        //passing address inside memory allocation range.
        //Search back for the base: walking back page by page took one DosQueryMem per
        //page, up to tens of thousands inside a big reservation (Chromium calls
        //VirtualQuery all the time; one core stayed busy). Instead look at growing
        //windows below the address and walk each forward by runs of pages with equal
        //attributes (DosQueryMem reports the length of the run): a few calls each.
        ULONG lo = (DWORD)lpMemAddr & ~0xFFF, stride = 0x100000, found = 0;

        while(!found) {
            ULONG x = (lo > 0x10000 + stride) ? lo - stride : 0x10000;
            ULONG a = x, lastBase = 0;
            BOOL  fGap = FALSE;

            if(x >= lo) break;
            while(a < lo) {
                ULONG sz = lo - a, at = 0;
                if(DosQueryMem((PVOID)a, &sz, &at) != NO_ERROR || sz == 0) {
                    sz = PAGE_SIZE; at = PAG_FREE;
                }
                if(at & PAG_FREE)      { lastBase = 0; fGap = TRUE; }
                else if(at & PAG_BASE) { lastBase = a; fGap = FALSE; sz = PAGE_SIZE; }
                a += (sz + 0xFFF) & ~0xFFF;
            }
            if(lastBase) { found = lastBase; break; }
            if(fGap) break;                     //free space right below: no base found
            if(x <= 0x10000) break;
            lo = x;
            stride <<= 1;
        }
        if(!found) {
            dprintf(("!ERROR!: OSLibDosFindMemBase: no base below %x", lpMemAddr));
            return NULL;
        }
        ulAddr = found;
        //Memory below the 512 MB boundary is always aligned at 64kb and VirtualAlloc only
        //returns high memory (if OS/2 version supports it)
        //If it is above the 512 MB boundary, then we must make sure the right base address
        //is returned. VirtualAlloc allocates extra memory to make sure it can return addresses
        //aligned at 64kb. If extra pages are needed, then the allocation base is inside
        //the filler region. In that case we must return the next 64kb address as base.
        if(ulAddr > MEM_TILED_CEILING) {
            ulAddr = (ulAddr + 0xFFFF) & ~0xFFFF;
        }
        lpMemAddr = (PVOID)ulAddr;
    }
    return lpMemAddr;
}
//******************************************************************************
//******************************************************************************
DWORD OSLibDosFreeMem(LPVOID lpMemAddr)
{
    ULONG  ulAttr, ulSize, ulAddr;
    APIRET rc;

    // 380: native base may be almost 2 MiB below the Windows base.
    // Do not run the legacy 64 KiB backward scan on these records.
    int rc521=arenaFree521((ULONG)lpMemAddr);
    if(rc521>=0) return rc521;

    VirtAllocRec *ar380, *prev380=NULL;
    DosEnterCriticalSection(&alloccritsect);
    for(ar380=allocrecords; ar380; prev380=ar380, ar380=ar380->next) {
        if(ar380->native380 && (ULONG)lpMemAddr >= ar380->native380 &&
           (ULONG)lpMemAddr-ar380->native380 < ar380->extent380) {
            if((ULONG)lpMemAddr != ar380->baseaddr) {
                DosLeaveCriticalSection(&alloccritsect);
                return ERROR_INVALID_PARAMETER;
            }
            if(poolWants566(ar380)) {
                if(prev380) prev380->next=ar380->next;
                else allocrecords=ar380->next;
                padding412Change(ar380,FALSE);
                DosLeaveCriticalSection(&alloccritsect);
                RasRemoveObject(rthVirtual,(ULONG)lpMemAddr);
                rc=poolPut566(ar380->baseaddr,ar380->native380,ar380->extent380);
                free(ar380);
                return rc;
            }
            rc=trackedDosFreeMem401((PVOID)ar380->native380,6);
            if(!rc) {
                if(prev380) prev380->next=ar380->next;
                else allocrecords=ar380->next;
                padding412Change(ar380,FALSE);
            }
            DosLeaveCriticalSection(&alloccritsect);
            if(!rc) { RasRemoveObject(rthVirtual,(ULONG)lpMemAddr); free(ar380); }
            return rc;
        }
        // A record's hidden prefix is at most 2 MiB before its public base.
        if(ar380->baseaddr > (ULONG)lpMemAddr &&
           ar380->baseaddr-(ULONG)lpMemAddr >= 0x200000UL) break;
    }
    DosLeaveCriticalSection(&alloccritsect);

    ulAddr = (DWORD)lpMemAddr & ~0xFFF;
    ulSize = 0x1000;

    //Find base within previous 64kb (alignment can add filler pages)
    int i;
    for(i=0;i<16;i++) {
        rc = DosQueryMem((PVOID)ulAddr, &ulSize, &ulAttr);
        if(rc != NO_ERROR) {
            dprintf(("!ERROR!: OSLibDosFreeMem: DosQueryMem %x failed with rc %d", lpMemAddr, rc));
            i = 16; //fail
            break;
        }
        if(ulAttr & PAG_BASE) {
            break;
        }
        ulAddr -= PAGE_SIZE;
    }
    if(i == 16) {
        //oh, oh. didn't find base; shouldn't happen!!
        dprintf(("!ERROR!: OSLibDosFreeMem: Unable to find base of %x", lpMemAddr));
        DebugInt3();
        return ERROR_INVALID_PARAMETER;
    }
    FreeAllocRec((ULONG)lpMemAddr);

    RasRemoveObject (rthVirtual, (ULONG)lpMemAddr);

    return trackedDosFreeMem401((PVOID)ulAddr,7);
}
//******************************************************************************
//NOTE: If name == NULL, allocated gettable unnamed shared memory
//OS/2 returns error 123 (invalid name) if the shared memory name includes
//colons. We need to replace them with underscores.
//******************************************************************************
DWORD OSLibDosAllocSharedMem(LPVOID *lplpMemAddr, DWORD size, DWORD flags, LPSTR name)
{
    APIRET rc;
    char  *sharedmemname = NULL, *tmp;

    if(name) {
         sharedmemname = (char *)malloc(strlen(name) + 16);
         strcpy(sharedmemname, "\\SHAREMEM\\");
         strcat(sharedmemname, name);
    }
    else flags |= OBJ_GETTABLE;

    //SvL: Colons are unacceptable in shared memory names (for whatever reason)
    tmp = sharedmemname;
    while(*tmp != 0) {
        if(*tmp == ':') {
            *tmp = '_';
        }
        tmp++;
    }

    rc = DosAllocSharedMem(lplpMemAddr, sharedmemname, size, flags);
    if(name) {
        free(sharedmemname);
    }
    return rc;
}
//******************************************************************************
//NOTE: If name == NULL, assume gettable unnamed shared memory
//******************************************************************************
DWORD OSLibDosGetNamedSharedMem(LPVOID *lplpMemAddr, LPSTR name)
{
    APIRET rc;
    char  *sharedmemname = NULL, *tmp;

    if(name) {
        sharedmemname = (char *)malloc(strlen(name) + 16);
        strcpy(sharedmemname, "\\SHAREMEM\\");
        strcat(sharedmemname, name);

        //SvL: Colons are unacceptable in shared memory names (for whatever reason)
        tmp = sharedmemname;
        while(*tmp != 0) {
            if(*tmp == ':') {
                *tmp = '_';
            }
            tmp++;
        }
        rc = DosGetNamedSharedMem(lplpMemAddr, sharedmemname, PAG_READ|PAG_WRITE);
        if(name) {
                free(sharedmemname);
        }
    }
    else  rc = DosGetSharedMem((LPVOID)*(DWORD *)lplpMemAddr, PAG_READ|PAG_WRITE);

    return rc;
}
//******************************************************************************
//******************************************************************************
DWORD OSLibDosQueryMem(LPVOID lpMemAddr, DWORD *lpRangeSize, DWORD *lpAttr)
{
    return DosQueryMem(lpMemAddr, lpRangeSize, lpAttr);
}
//******************************************************************************
//******************************************************************************
DWORD OSLibDosSetMem(LPVOID lpMemAddr, DWORD size, DWORD flags)
{
    APIRET rc;

    rc = trackedDosSetMem387(lpMemAddr, size, flags, 3);
    switch(rc) {
    case ERROR_INVALID_ADDRESS:
        return OSLIB_ERROR_INVALID_ADDRESS;
    case ERROR_ACCESS_DENIED:
        return OSLIB_ERROR_ACCESS_DENIED;
    default:
        return rc;
    }
}
//******************************************************************************
//******************************************************************************
//******************************************************************************
// Diagnostics (MapViewOfFile alias failed): the 16 largest private memory
// objects below 512 MB, with the module they belong to (DLL data objects).
// LOWMEM-obj: base address, size | (flags >> 8 in the low byte)
// LOWMEM-mod: module name of that object (if any)
// LOWMEM-sizes: number of objects of 768 KB (thread stacks) / bytes in objects < 1 MB
//******************************************************************************
void OdinTrace(const char *tag, const char *str, unsigned long a, unsigned long b);
extern "C" void OSLibTraceLowObjects(void)
{
    #define NTOP 16
    ULONG topBase[NTOP], topSize[NTOP], topFlags[NTOP];
    ULONG addr = 0x10000, objBase = 0, objSize = 0, objFlags = 0;
    ULONG nStacks = 0, smallBytes = 0;
    int   i;

    memset(topSize, 0, sizeof(topSize));
    while(addr <= 0x20000000) {
        ULONG cb = 0x20000000 - addr, fl = 0;
        BOOL  end = (addr >= 0x20000000);
        if(!end && (DosQueryMem((PVOID)addr, &cb, &fl) != 0 || cb == 0)) {
            cb = 0x10000; fl = PAG_FREE;
        }
        cb = (cb + 0xFFF) & ~0xFFF;
        if(end || (fl & PAG_FREE) || (fl & PAG_BASE)) {
            //close the current object
            if(objSize && !(objFlags & PAG_SHARED)) {
                if(objSize == 0xC0000) nStacks++;
                if(objSize < 0x100000) smallBytes += objSize;
                int m = 0;
                for(i = 1; i < NTOP; i++) if(topSize[i] < topSize[m]) m = i;
                if(objSize > topSize[m]) {
                    topBase[m] = objBase; topSize[m] = objSize; topFlags[m] = objFlags;
                }
            }
            objSize = 0;
            if(end) break;
            if(!(fl & PAG_FREE)) { objBase = addr; objSize = cb; objFlags = fl; }
        }
        else if(objSize) objSize += cb;
        addr += cb;
    }
    OdinTraceExt("LOWMEM-sizes", nStacks, smallBytes);
    for(i = 0; i < NTOP; i++) {
        HMODULE hmod; ULONG obj = 0, off = 0; char name[64];
        if(!topSize[i]) continue;
        OdinTraceExt("LOWMEM-obj", topBase[i], (topSize[i] & ~0xFF) | ((topFlags[i] >> 8) & 0xFF));
        name[0] = 0;
        if(DosQueryModFromEIP(&hmod, &obj, sizeof(name), name, &off, topBase[i]) == 0 && name[0])
            OdinTrace("LOWMEM-mod", name, topBase[i], obj);
    }
}
//******************************************************************************
//Patch 560: keep decommitted pages for a while, see pagecache560.h
//******************************************************************************
static VMutex pcMutex560;
static ULONG pcNow560(void)
{
    ULONG t = 0;
    DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &t, sizeof(t));
    return t;
}
static int pcQuery560(unsigned long addr, unsigned long *size)
{
    DWORD cb = *size, fl = 0;
    if(OSLibDosQueryMem((LPVOID)addr, &cb, &fl) || !cb || (fl & (PAG_FREE | PAG_SHARED))) return -1;
    *size = (cb + 0xFFF) & ~0xFFF;
    if(!(fl & PAG_COMMIT)) return 0;
    return (fl & (PAG_READ | PAG_WRITE | PAG_GUARD)) == (PAG_READ | PAG_WRITE) ? 1 : -1;
}
#define PC_ENTER()       pcMutex560.enter()
#define PC_LEAVE()       pcMutex560.leave()
#define PC_NOW()         pcNow560()
#define PC_SLEEP(ms)     DosSleep(ms)
#define PC_DECOMMIT(a,s) OSLibDosSetMem((LPVOID)(a), (s), PAG_DECOMMIT)
#define PC_COMMIT(a,s)   OSLibDosSetMem((LPVOID)(a), (s), PAG_COMMIT | PAG_READ | PAG_WRITE)
#define PC_QUERY(a,p)    pcQuery560((a), (p))
#include "pagecache560.h"

//Patch 606: what the thread does, for ODINVIZ.LOG (run589.h); all since the start
static ULONG pcBlocks606 = 0;
static unsigned long long pcTscBlk606 = 0, pcTscPag606 = 0;
static inline unsigned long long pcTsc606(void)
{
    ULONG lo, hi;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    return ((unsigned long long)hi << 32) | lo;
}
extern "C" void OdinPc606Stats(ULONG *kept, ULONG *pages, ULONG *blocks, unsigned long long *tscPages, unsigned long long *tscBlocks)
{
    *kept = pcCount; *pages = pcGone606; *blocks = pcBlocks606; *tscPages = pcTscPag606; *tscBlocks = pcTscBlk606;
}
static void APIENTRY pcThread560(ULONG)
{
    for(;;) {
        DosSleep(250);
        unsigned long long t0 = pcTsc606();
        ULONG n = OdinPool566Purge(FALSE);
        unsigned long long t1 = pcTsc606();
        pcWork();
        pcBlocks606 += n; pcTscBlk606 += t1 - t0; pcTscPag606 += pcTsc606() - t1;
    }
}
#ifndef QSV_TOTPHYSMEM
#define QSV_TOTPHYSMEM 17
#endif
extern "C" int OdinPc560Init(void)
{
    static volatile LONG started = 0;
    PVOID p = NULL;
    TID   tid = 0;
    ULONG phys = 0;
    const char *e = getenv("ODIN_PAGEKEEP");
    if(!__sync_bool_compare_and_swap(&started, 0, 1)) return pcStamp != 0;
    if(DosAllocMem(&p, PC_PAGES * sizeof(pc_u16) + PC_RING * sizeof(PCENT), PAG_READ | PAG_WRITE | PAG_COMMIT | 0x400 /*OBJ_ANY*/)) return 0;
    pcRing = (PCENT *)((char *)p + PC_PAGES * sizeof(pc_u16));
    //Patch 606: enough memory to keep more?
    if(!(e && *e == '0') && !DosQuerySysInfo(QSV_TOTPHYSMEM, QSV_TOTPHYSMEM, &phys, sizeof(phys)) && phys >= 0x60000000UL) {
        pcKeep();
        poolAge606 = 15000;
    }
    if(DosCreateThread(&tid, (PFNTHREAD)pcThread560, 0, 0, 65536)) { DosFreeMem(p); return 0; }
    pcStamp = (volatile pc_u16 *)p;
    return 1;
}
extern "C" int  OdinPc560Free(ULONG addr, ULONG size)   { return pcFree(addr, size); }
extern "C" int  OdinPc560Commit(ULONG addr, ULONG size) { return pcCommit(addr, size); }
extern "C" void OdinPc560Flush(ULONG addr, ULONG size)  { pcFlush(addr, size); }
extern "C" void OdinPc560Forget(ULONG addr, ULONG size) { pcForget(addr, size); }
extern "C" ULONG OdinPc560Count(void)                   { return pcCount; }
extern "C" int  OdinPc566Block(ULONG addr, ULONG size)  { return pcFreeBlock(addr, size); }
extern "C" int  OdinPc567Ahead(ULONG addr, ULONG size)  { return pcCommitAhead(addr, size); }
extern "C" ULONG OdinPc567Count(ULONG *pages)           { *pages = pcAheadPages; return pcAheadN; }
//******************************************************************************
//Patch 570 (only with ODIN_STALL): who has the memory above 512 MB? Every minute (it takes 0.2 to 2.5 s).
//HM: free bytes, largest free run, number of free runs, objects
//HO: per owner: objects, bytes, committed bytes, bytes in front of aligned blocks
//HF: free runs by size, HT: the largest objects
//******************************************************************************
#ifndef QSV_VIRTUALADDRESSLIMIT
#define QSV_VIRTUALADDRESSLIMIT 30
#endif
static const char *const hmName570[7]={"shared","arena2M","arena256K","block","kept","valloc","other"};
static int hmOwner570(ULONG base, ULONG *pad)
{
    int k=6;
    *pad=0;
    DosEnterCriticalSection(&alloccritsect);
    Arena521 *a=arenaFind521(base);
    if(a) k=a->slot==ARENA521_SLOT ? 1 : 2;
    for(int i=0;k==6 && i<poolN566;i++) if(pool566[i].raw==base) { k=4; *pad=pool566[i].base-base; }
    for(VirtAllocRec *r=allocrecords;k==6 && r;r=r->next) {
        if(r->native380 ? r->native380==base : (r->baseaddr>=base && r->baseaddr-base<0x10000UL)) {
            k=r->native380 ? 3 : 5;
            *pad=r->baseaddr-base;
        }
        else if(r->baseaddr>base && r->baseaddr-base>=0x4000000UL) break;
    }
    DosLeaveCriticalSection(&alloccritsect);
    return k;
}
extern "C" int OdinHighMap570(char *out, ULONG now, int room)
{
    enum { TOP=14 };
    static ULONG last=0;
    ULONG own[7][4], freeSize[6][2], top[TOP][4], limit=0, addr=0x20000000UL;
    ULONG base=0, size=0, com=0, fl0=0, objs=0, freeAll=0, freeMax=0, freeN=0, run=0;
    int i, n=0;

    if(room<3500 || (last && now-last<60000)) return 0;
    last=now;
    if(DosQuerySysInfo(QSV_VIRTUALADDRESSLIMIT,QSV_VIRTUALADDRESSLIMIT,&limit,sizeof(limit)) || limit<=512) return 0;
    limit=limit>=4095 ? 0xfff00000UL : limit<<20;
    memset(own,0,sizeof(own)); memset(freeSize,0,sizeof(freeSize)); memset(top,0,sizeof(top));
    for(;;) {
        ULONG cb=limit-addr, fl=PAG_FREE;
        BOOL end=addr>=limit;
        if(!end) {
            if(DosQueryMem((PVOID)addr,&cb,&fl) || !cb) { cb=0x10000; fl=PAG_FREE; }
            cb=(cb+0xFFF)&~0xFFFUL;
            if(cb>limit-addr) cb=limit-addr;
        }
        if(size && (end || (fl&(PAG_FREE|PAG_BASE)))) {     /* object complete */
            ULONG pad=0;
            int k=(fl0&PAG_SHARED) ? 0 : hmOwner570(base,&pad);
            own[k][0]++; own[k][1]+=size; own[k][2]+=com; own[k][3]+=pad;
            ++objs;
            int m=0;
            for(i=1;i<TOP;i++) if(top[i][1]<top[m][1]) m=i;
            if(size>top[m][1]) { top[m][0]=base; top[m][1]=size; top[m][2]=com; top[m][3]=k; }
            size=0;
        }
        if(run && (end || !(fl&PAG_FREE))) {                /* free run complete */
            int c=run<0x100000 ? 0 : run<0x200000 ? 1 : run<0x400000 ? 2 : run<0x1000000 ? 3 : run<0x4000000 ? 4 : 5;
            freeSize[c][0]++; freeSize[c][1]+=run;
            freeAll+=run; ++freeN;
            if(run>freeMax) freeMax=run;
            run=0;
        }
        if(end) break;
        if(fl&PAG_FREE) run+=cb;
        else {
            if(!size) { base=addr; com=0; fl0=fl; }
            size+=cb;
            if(fl&PAG_COMMIT) com+=cb;
        }
        addr+=cb;
    }
    n+=sprintf(out+n,"HM570 %lu limit %lx free %lx largest %lx runs %lu objects %lu ms %lu\r\n",(unsigned long)now,
               (unsigned long)limit,(unsigned long)freeAll,(unsigned long)freeMax,(unsigned long)freeN,(unsigned long)objs,
               (unsigned long)(poolNow566()-now));
    for(i=0;i<7;i++)
        n+=sprintf(out+n,"HO570 %lu %s n %lu bytes %lx committed %lx pad %lx\r\n",(unsigned long)now,hmName570[i],
                   (unsigned long)own[i][0],(unsigned long)own[i][1],(unsigned long)own[i][2],(unsigned long)own[i][3]);
    n+=sprintf(out+n,"HF570 %lu <1M %lu/%lx <2M %lu/%lx <4M %lu/%lx <16M %lu/%lx <64M %lu/%lx more %lu/%lx\r\n",(unsigned long)now,
               (unsigned long)freeSize[0][0],(unsigned long)freeSize[0][1],(unsigned long)freeSize[1][0],(unsigned long)freeSize[1][1],
               (unsigned long)freeSize[2][0],(unsigned long)freeSize[2][1],(unsigned long)freeSize[3][0],(unsigned long)freeSize[3][1],
               (unsigned long)freeSize[4][0],(unsigned long)freeSize[4][1],(unsigned long)freeSize[5][0],(unsigned long)freeSize[5][1]);
    for(i=0;i<TOP;i++) if(top[i][1])
        n+=sprintf(out+n,"HT570 %lu at %lx size %lx committed %lx %s\r\n",(unsigned long)now,(unsigned long)top[i][0],
                   (unsigned long)top[i][1],(unsigned long)top[i][2],hmName570[top[i][3]]);
    return n;
}
