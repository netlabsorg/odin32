/* $Id: mmapview.cpp,v 1.4 2003-12-29 12:29:20 sandervl Exp $ */

/*
 * Win32 Memory mapped file & view classes
 *
 * Copyright 1999-2003 Sander van Leeuwen (sandervl@xs4all.nl)
 *
 * NOTE: Memory mapping DOES NOT work when kernel-mode code causes
 *       a pagefault in the memory mapped object. (exceptions aren't
 *       dispatched to our exception handler until after the kernel mode
 *       call returns (too late))
 *
 * NOTE: Are apps allowed to change the protection flags of memory mapped pages?
 *       I'm assuming they aren't for now.
 *
 * TODO: Handles returned should be usable by all apis that accept file handles
 * TODO: Sharing memory mapped files between multiple processes
 * TODO: Memory mapped files with views that extend the file (not 100% correct now)
 * TODO: Suspend all threads when a page is committed (possible that another thread
 *       accesses the same memory before the page is read from disk
 * TODO: File maps for new files (must select an initial size)!
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */
#include <os2win.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <win/virtual.h>
#include <odincrt.h>
#include <handlemanager.h>
#include "mmap.h"
#include "oslibdos.h"
#include "oslibmem.h"
extern "C" int Odin381DetailedLogging(void);
extern "C" void OdinAliasFail475(ULONG size, ULONG rc, ULONG kind, ULONG viewaddr);
extern "C" void OdinEvent348(const char *, unsigned long, unsigned long, unsigned long);
extern "C" VOID WIN32API OdinTraceExt(const char *tag, DWORD a, DWORD b);
#include "winimagepeldr.h"
#include <custombuild.h>

#define DBG_LOCALLOG    DBG_mmapview
#include "odintrace.h"
#include "dbglocal.h"

Win32MemMapView *Win32MemMapView::mapviews = NULL;

//******************************************************************************
// Class Win32MemMapView
//
// Memory map view
//
// View parent = memory map that contains the original memory map
// View owner  = duplicate memory map that created this view (can be NULL)
//
//******************************************************************************
//Diagnostics when an alias fails: who uses the address space below 512 MB?
//LOWMEM-use: used / free bytes, LOWMEM-free: largest free block / shared bytes,
//LOWMEM-views: bytes in aliases of map views / number of views
extern "C" void OSLibTraceLowObjects(void);   //oslibmem.cpp
static int lowMemTrace = 3;
void Win32MemMapView::traceLowMem()
{
    ULONG addr = 0x10000, used = 0, freeb = 0, maxfree = 0, shared = 0;
    ULONG aliasBytes = 0, nViews = 0;

    if(lowMemTrace <= 0) return;
    lowMemTrace--;
    while(addr < 0x20000000) {
        DWORD cb = 0x20000000 - addr, fl = 0;
        if(OSLibDosQueryMem((LPVOID)addr, &cb, &fl) || cb == 0) {
            addr += 0x10000;
            continue;
        }
        cb = (cb + 0xFFF) & ~0xFFF;
        if(fl & PAG_FREE) {
            freeb += cb;
            if(cb > maxfree) maxfree = cb;
        }
        else {
            used += cb;
            if(fl & 0x2000) shared += cb;   //PAG_SHARED
        }
        addr += cb;
    }
    DosEnterCriticalSection(&globalmapcritsect);
    for(Win32MemMapView *v = Win32MemMapView::mapviews; v; v = v->next) {
        if((ULONG)v->getViewAddr() < 0x20000000) aliasBytes += v->getSize();
        nViews++;
    }
    DosLeaveCriticalSection(&globalmapcritsect);
    OdinTraceExt("LOWMEM-use", used, freeb);
    OdinTraceExt("LOWMEM-free", maxfree, shared);
    OdinTraceExt("LOWMEM-views", aliasBytes, nViews);
    if(lowMemTrace == 2) OSLibTraceLowObjects();     //once per run
}

//is there already a direct view of this map that overlaps [offset, offset+size)?
BOOL Win32MemMapView::hasDirectView(Win32MemMap *map, ULONG offset, ULONG size)
{
    BOOL found = FALSE;
    DosEnterCriticalSection(&globalmapcritsect);
    for(Win32MemMapView *v = mapviews; v; v = v->next) {
        if(v->fDirectView && v->mParentMap == map &&
           v->mOffset < offset + size && offset < v->mOffset + v->mSize) {
            found = TRUE;
            break;
        }
    }
    DosLeaveCriticalSection(&globalmapcritsect);
    return found;
}

// 372: count identical direct view records. Ordinary Map/Unmap calls are
// serialized by Win32MemMap::mapMutex; the list lock protects traversal.
// Each logical view has its own existing AddRef/AddView and destructor.
static volatile ULONG shared372 = 0;
static volatile ULONG shared378Hits = 0, shared378Pages = 0;
extern "C" void OdinShare378Stats(ULONG *out)
{
    out[0] = shared372; out[1] = shared378Hits; out[2] = shared378Pages;
}
ULONG Win32MemMapView::matchingDirect372(Win32MemMap *map, ULONG offset,
                                        ULONG size, ULONG pid, LPVOID addr)
{
    ULONG n = 0;
    DosEnterCriticalSection(&globalmapcritsect);
    for(Win32MemMapView *v = mapviews; v; v = v->next) {
        if(v->mParentMap == map && v->fDirectView && !v->mOwnerMap &&
           v->mProcessId == pid && v->mOffset == offset && v->mSize == size &&
           v->pMapView == addr &&
           v->mfAccess == (MEMMAP_ACCESS_READ | MEMMAP_ACCESS_WRITE))
            ++n;
    }
    DosLeaveCriticalSection(&globalmapcritsect);
    return n;
}

// Check the native protection of the entire proposed view, not just page one.
static BOOL writable372(LPVOID addr, ULONG size)
{
    ULONG pos = (ULONG)addr, left = size;
    while(left) {
        ULONG cb = left, flags = 0;
        if(OSLibDosQueryMem((LPVOID)pos, &cb, &flags) || !cb ||
           (flags & (PAG_COMMIT | PAG_READ | PAG_WRITE)) !=
                    (PAG_COMMIT | PAG_READ | PAG_WRITE) ||
           (flags & PAG_GUARD)) return FALSE;
        if(cb >= left) return TRUE;
        pos += cb;
        left -= cb;
    }
    return TRUE;
}

/* Patch 607: from which size on a second view of the same memory gets the same address (372).
 * It was 8 MB, the picture of a maximized window. The picture of the page inside that window is
 * a little smaller (1920x1043: 8012928 bytes): each second view of it needed 8 MB below 512 MB,
 * and when they were not there, Chromium crashed. Now 4 MB; and from 1 MB on, if there is no room
 * for a view of its own (small ones never: patch 308). ODIN_SHARE607=0: as before. */
static ULONG share607(BOOL fail)
{
    static int on = -1;
    if(on < 0) { const char *e = getenv("ODIN_SHARE607"); on = !(e && *e == '0'); }
    if(!on) return fail ? 0xFFFFFFFFUL : 8*1024*1024;
    return fail ? 1024*1024 : 4*1024*1024;
}
// Diagnostic only: a protection change is shared by identical-address views.
// Do not suppress a requested protection change or silently claim independence.
void Win32MemMapView::traceSharedProtect372(ULONG addr, ULONG size, ULONG prot)
{
    if(!Odin381DetailedLogging() || !shared372 || !size || addr + size < addr) return;
    ULONG hit = 0;
    DosEnterCriticalSection(&globalmapcritsect);
    for(Win32MemMapView *v = mapviews; v && !hit; v = v->next) {
        ULONG base = (ULONG)v->pMapView;
        if(!v->fDirectView || base < 0x20000000 ||
           addr >= base + v->mSize || base >= addr + size) continue;
        for(Win32MemMapView *w = v->next; w; w = w->next) {
            if(w->pMapView != v->pMapView) break;
            if(w->fDirectView && w->mParentMap == v->mParentMap &&
               w->mSize == v->mSize && w->mOffset == v->mOffset) {
                hit = base;
                break;
            }
        }
    }
    DosLeaveCriticalSection(&globalmapcritsect);
    if(hit) OdinEvent348("HIPROT372", addr, size, prot);
}

//375: inspect VirtualQuery at the exact base of a shared high view.
//No change to the result or protection; keep the map list locked while reading.
void Win32MemMapView::traceSharedQuery375(ULONG addr, ULONG allocationBase, ULONG regionSize)
{
    if(!Odin381DetailedLogging() || !shared372 || addr < 0x20000000 || (addr & 0xFFFF)) return;
    ULONG n = 0, bytes = 0;
    Win32MemMap *parent = NULL;
    DosEnterCriticalSection(&globalmapcritsect);
    for(Win32MemMapView *v = mapviews; v; v = v->next) {
        ULONG base = (ULONG)v->pMapView;
        if(base > addr) break;
        if(base != addr || !v->fDirectView || v->mOwnerMap || v->mOffset ||
           !v->mSize || v->mfAccess != (MEMMAP_ACCESS_READ | MEMMAP_ACCESS_WRITE)) continue;
        if(!n) { parent = v->mParentMap; bytes = v->mSize; }
        if(v->mParentMap == parent && v->mSize == bytes) ++n;
    }
    DosLeaveCriticalSection(&globalmapcritsect);
    if(n > 1) {
        OdinEvent348("VQ375", addr, regionSize, bytes);
        if(allocationBase != addr) OdinEvent348("VQBASE375", addr, allocationBase, regionSize);
    }
}

BOOL Win32MemMapView::hasPoolView(Win32MemMap *map, ULONG offset, ULONG size)
{
    BOOL found = FALSE;
    DosEnterCriticalSection(&globalmapcritsect);
    for(Win32MemMapView *v = mapviews; v; v = v->next) {
        if(v->fPoolView && v->mParentMap == map &&
           v->mOffset < offset + size && offset < v->mOffset + v->mSize) {
            found = TRUE;
            break;
        }
    }
    DosLeaveCriticalSection(&globalmapcritsect);
    return found;
}

//******************************************************************************
//Map pool: MMPOOL_SIZE bytes of committed high memory, with on-demand low segments.
//Maps without file up to MMPOOL_MAXMAP get their memory from it (page granular).
//pgOwner[i] = first page + 1 of the run page i belongs to (0 = free),
//pgRun[first page] = number of pages of the run.
//******************************************************************************
/* statistics for the MEM line of ODINMEM.LOG (hangdump.cpp) */
volatile ULONG g_mmAliasN = 0, g_mmAliasB = 0;     //views with an alias of their own
volatile ULONG g_mmShN    = 0, g_mmShB    = 0;     //named (shared) maps
extern "C" void OdinMmStats(ULONG *v);
static volatile ULONG mm341Fail = 0, mm341Size = 0, mm341Rc = 0;
static volatile ULONG mm344Kind = 0, mm344Access = 0, mm344Pool = 0;
extern "C" void OdinMmFail344(ULONG *v) {
    v[0] = mm344Kind; v[1] = mm344Access; v[2] = mm344Pool;
}
extern "C" void OdinMmFail341(ULONG *v) {
    v[0] = mm341Fail; v[1] = mm341Size; v[2] = mm341Rc;
}

//Patch 309: 64 MB, maps up to 1 MB. Supermium maps most of its shared memory twice
//(writer and reader side in single process mode), mostly tiles of 256 KB: each second
//view got an alias of its own below 512 MB (390 aliases, 136 MB when it ran out of
//memory), and every DosAliasMem costs time. In the pool, the second view is the
//pool's low alias: no alias call, and the low space is a fixed 64 MB.
#define MMPOOL_SIZE    (96*1024*1024)
#define MMPOOL_PAGES   (MMPOOL_SIZE >> 12)
// Patch 344: 96 MiB pool; permit large anonymous mappings.
#define MMPOOL_MAXMAP  (32*1024*1024) /* 348: restore 346 limit */
/* 365: one high arena, three independent on-demand low aliases.
 * Never return the same address for two overlapping views. */
#define MMPOOL_SEG_SIZE (16*1024*1024)
#define MMPOOL_SEG_PAGES (MMPOOL_SEG_SIZE >> 12)
#define MMPOOL_SEGS (MMPOOL_SIZE / MMPOOL_SEG_SIZE)
static char *poolHi = NULL;
static char *poolLo[MMPOOL_SEGS] = {0};
static ULONG poolSegUsed[MMPOOL_SEGS] = {0};
// 376: low alias lifetime follows actual acquired low views, not high backing.
static volatile ULONG pool376Refs[MMPOOL_SEGS] = {0};
static volatile ULONG pool376Drops = 0, pool376DropFail = 0;
extern "C" void OdinPool376Stats(ULONG *v) {
    for(ULONG i = 0; i < MMPOOL_SEGS; ++i) v[i] = pool376Refs[i];
    v[MMPOOL_SEGS] = pool376Drops; v[MMPOOL_SEGS + 1] = pool376DropFail;
}
static volatile ULONG pool365LowBytes = 0, pool365AliasFail = 0;
extern "C" void OdinPool365Stats(ULONG *v) {
    v[0] = pool365LowBytes; v[1] = pool365AliasFail;
}
static int             poolState = 0;          //0 not tried, 1 ready, -1 failed
static volatile unsigned short  pgOwner[MMPOOL_PAGES];
static volatile unsigned short  pgRun[MMPOOL_PAGES];
static volatile int    poolLock = 0;
static ULONG           poolUsed = 0;

static void poolEnter() { for(int i = 0; __sync_lock_test_and_set(&poolLock, 1); i++) Sleep(i < 4 ? 0 : 1); }     // 558
static void poolLeave() { __sync_lock_release(&poolLock); }

/* 377: diagnostic-only records, one slot per 64 KiB of high backing.
 * Collisions/unaligned starts are reported, never change the mapping result.
 * All mutations use the existing pool lock; watchdog never waits for it.
 * Record: low address, requested bytes, map, offset, access, reject mask, born.
 */
#define AUDIT377_SLOTS (MMPOOL_SIZE >> 16)
#define AUDIT377_WORDS 7
static ULONG audit377[AUDIT377_SLOTS][AUDIT377_WORDS];
static ULONG audit377Miss = 0, audit377ReleaseMiss = 0;

extern "C" ULONG OdinPool377Snapshot(ULONG *summary, ULONG *rows)
{
    if(__sync_lock_test_and_set(&poolLock, 1)) return (ULONG)-1;
    ULONG n = 0;
    for(ULONG seg = 0; seg < MMPOOL_SEGS; ++seg) {
        ULONG *v = summary + seg * 7;
        v[0] = (ULONG)poolLo[seg]; v[1] = pool376Refs[seg];
        v[2] = 0; v[3] = 0; v[4] = poolSegUsed[seg] << 12;
        v[5] = 0; v[6] = 0;
        ULONG first = seg * (MMPOOL_SEG_SIZE >> 16);
        ULONG last = first + (MMPOOL_SEG_SIZE >> 16);
        for(ULONG i = first; i < last; ++i) {
            ULONG *r = audit377[i];
            if(!r[0]) continue;
            ++v[2]; v[3] += r[1];
            if(r[5] == 1) { ++v[5]; v[6] += r[1]; }
            if(rows) for(ULONG j = 0; j < AUDIT377_WORDS; ++j)
                rows[n * AUDIT377_WORDS + j] = r[j];
            ++n;
        }
    }
    summary[MMPOOL_SEGS * 7] = audit377Miss; summary[MMPOOL_SEGS * 7 + 1] = audit377ReleaseMiss;
    poolLeave();
    return n;
}

// Must hold poolLock. Preserve alias pointer and accounting on failure.
static BOOL pool376TryDrop(ULONG seg)
{
    if(pool376Refs[seg] || !poolLo[seg]) return FALSE;
    if(OSLibDosFreeMem(poolLo[seg]) != 0) {
        ++pool376DropFail;
        return FALSE;
    }
    poolLo[seg] = NULL;
    pool365LowBytes -= MMPOOL_SEG_SIZE;
    ++pool376Drops;
    return TRUE;
}

LPVOID mmPoolAlloc(ULONG size)
{
    ULONG pages = (size + 0xFFF) >> 12, i, run = 0, start = 0;
    char *p = NULL;

    if(size == 0 || size > MMPOOL_MAXMAP || poolState < 0) return NULL;
    poolEnter();
    if(poolState == 0) {
        LPVOID hi = NULL;
        poolState = -1;
        if(OSLibDosAllocMem(&hi, MMPOOL_SIZE, PAG_READ | PAG_WRITE | PAG_COMMIT) == 0) {
            if((ULONG)hi >= 0x20000000 && !((ULONG)hi & 0xFFFF)) {
                poolHi = (char *)hi; poolState = 1;
            } else OSLibDosFreeMem(hi);
        }
        OdinTraceExt("MMPOOL365-init", (DWORD)poolHi, 0);
    }
    if(poolState == 1) {
        // Pack into already aliased segments first, then occupied unaliased
        // segments, then empty ones. No run may cross a segment boundary.
        for(int pass = 0; pass < 3 && !p; ++pass) {
            for(ULONG seg = 0; seg < MMPOOL_SEGS && !p; ++seg) {
                if(pass == 0 && !poolLo[seg]) continue;
                if(pass == 1 && (poolLo[seg] || !poolSegUsed[seg])) continue;
                if(pass == 2 && (poolLo[seg] || poolSegUsed[seg])) continue;
                ULONG first = seg * MMPOOL_SEG_PAGES;
                ULONG last = first + MMPOOL_SEG_PAGES;
                // 369: Windows views must start at 64 KiB boundaries.
                // Keep actual run length page-granular; do not pad the reported size.
                run = 0; start = MMPOOL_PAGES;
                if(pages >= 512) {
                    for(i = last; i > first;) {
                        --i;
                        if(pgOwner[i]) { run = 0; continue; }
                        ++run;
                        if(run >= pages && !(i & 15)) { start = i; break; }
                    }
                } else {
                    for(i = first; i < last; ++i) {
                        if(pgOwner[i]) { run = 0; continue; }
                        if(!run) {
                            if(i & 15) continue;
                            start = i;
                        }
                        if(++run == pages) break;
                    }
                }
                if(run >= pages && start < MMPOOL_PAGES && !(start & 15)) {
                    pgRun[start] = (unsigned short)pages;
                    for(i = start; i < start + pages; ++i)
                        pgOwner[i] = (unsigned short)(start + 1);
                    poolUsed += pages;
                    poolSegUsed[seg] += pages;
                    p = poolHi + (start << 12);
                }
            }
        }
    }
    poolLeave();
    if(p) memset(p, 0, pages << 12);         //memory of a new map reads as zeros
    else if(poolState == 1) OdinTraceExt("MMPOOL-full", size, poolUsed);
    return p;
}

BOOL mmPoolFree(LPVOID p)
{
    ULONG start, i;
    if(!mmPoolIsHi((ULONG)p)) return FALSE;
    start = ((ULONG)p - (ULONG)poolHi) >> 12;
    poolEnter();
    if(pgOwner[start] == start + 1) {
        ULONG pages = pgRun[start];
        for(i = start; i < start + pages && i < MMPOOL_PAGES; i++) pgOwner[i] = 0;
        pgRun[start] = 0;
        poolUsed -= pages;
        ULONG seg = start / MMPOOL_SEG_PAGES;
        poolSegUsed[seg] -= pages;
        // Retry any failed drop when backing allocations are destroyed.
        // Never free a segment alias with a live low view.
        pool376TryDrop(seg);
    }
    poolLeave();
    return TRUE;
}

BOOL mmPoolIsHi(ULONG addr)
{
    return poolState == 1 && addr >= (ULONG)poolHi && addr < (ULONG)poolHi + MMPOOL_SIZE;
}

static LPVOID mmPoolLo377(LPVOID hi, ULONG size, ULONG mapId,
                         ULONG offset, ULONG access, ULONG reject, ULONG born)
{
    if(!mmPoolIsHi((ULONG)hi)) return NULL;
    ULONG off = (ULONG)hi - (ULONG)poolHi;
    ULONG seg = off / MMPOOL_SEG_SIZE;
    LPVOID result = NULL;
    poolEnter();
    if(!poolLo[seg]) {
        LPVOID lo = NULL;
        DWORD rc = OSLibDosAliasMem(poolHi + seg * MMPOOL_SEG_SIZE,
                                  MMPOOL_SEG_SIZE, &lo, PAG_READ | PAG_WRITE);
        if(!rc && lo && !((ULONG)lo & 0xFFFF)) {
            poolLo[seg] = (char *)lo;
            pool365LowBytes += MMPOOL_SEG_SIZE;
        } else {
            if(!rc && lo) OSLibDosFreeMem(lo);
            ++pool365AliasFail;
        }
    }
    if(poolLo[seg]) {
        result = poolLo[seg] + off % MMPOOL_SEG_SIZE;
        ++pool376Refs[seg];
        ULONG *r = audit377[off >> 16];
        if(r[0] || (off & 0xFFFF)) ++audit377Miss;
        else {
            r[0] = (ULONG)result; r[1] = size; r[2] = mapId;
            r[3] = offset; r[4] = access; r[5] = reject; r[6] = born;
        }
    }
    poolLeave();
    return result;
}

/* Preserve existing internal symbol; normal view construction uses metadata. */
LPVOID mmPoolLo(LPVOID hi)
{
    return mmPoolLo377(hi, 0, 0, 0, 0, 0x80000000UL, 0);
}

// Called once for each successfully acquired pooled low view, after removal
// from mapviews and before releasing the parent mapping reference.
static void mmPool376ReleaseView(LPVOID lo)
{
    ULONG seg, refs = 0, base = 0, dropped = 0, unmatched = 1;
    poolEnter();
    for(seg = 0; seg < MMPOOL_SEGS; ++seg) {
        if(poolLo[seg] && (ULONG)lo >= (ULONG)poolLo[seg] &&
           (ULONG)lo - (ULONG)poolLo[seg] < MMPOOL_SEG_SIZE) {
            if(pool376Refs[seg]) {
                unmatched = 0;
                base = (ULONG)poolLo[seg];
                ULONG off = (ULONG)lo - base + seg * MMPOOL_SEG_SIZE;
                ULONG *r = audit377[off >> 16];
                if(r[0] == (ULONG)lo) r[0] = 0;
                else ++audit377ReleaseMiss;
                refs = --pool376Refs[seg];
                if(!refs) dropped = pool376TryDrop(seg);
            }
            break;
        }
    }
    poolLeave();
    if(unmatched) OdinEvent348("POOLMISS376", (ULONG)lo, seg, 0);
    else if(!refs) OdinEvent348(dropped ? "POOLDROP376" : "POOLKEEP376",
                               seg, base, MMPOOL_SEG_SIZE);
}

//VirtualQuery: translate a segmented low alias into global pool page indices.
BOOL mmPoolQuery(ULONG addr, ULONG *pBase, ULONG *pSize)
{
    ULONG pg = 0, first, seg = 0;
    BOOL low = FALSE, found = FALSE;
    if(poolState != 1) return FALSE;
    poolEnter();
    if(addr >= (ULONG)poolHi && addr < (ULONG)poolHi + MMPOOL_SIZE) {
        pg = (addr - (ULONG)poolHi) >> 12;
        found = TRUE;
    } else {
        for(seg = 0; seg < MMPOOL_SEGS; ++seg) {
            if(poolLo[seg] && addr >= (ULONG)poolLo[seg] &&
               addr - (ULONG)poolLo[seg] < MMPOOL_SEG_SIZE) {
                pg = seg * MMPOOL_SEG_PAGES + ((addr - (ULONG)poolLo[seg]) >> 12);
                low = found = TRUE;
                break;
            }
        }
    }
    if(!found) { poolLeave(); return FALSE; }
    first = pgOwner[pg];
    if(first && first <= MMPOOL_PAGES) {
        --first;
        ULONG pages = pgRun[first];
        if(pages && first <= pg && pages <= MMPOOL_PAGES - first && pg - first < pages) {
            *pBase = low ? (ULONG)poolLo[seg] + ((first - seg * MMPOOL_SEG_PAGES) << 12)
                         : (ULONG)poolHi + (first << 12);
            *pSize = pages << 12;
            poolLeave(); return TRUE;
        }
    }
    *pBase = addr & ~0xFFF; *pSize = 0x1000;
    poolLeave(); return TRUE;
}

//******************************************************************************
//******************************************************************************
//read all pages of [offset, offset+size) of a file map in (see the constructor)
extern "C" ULONG OdinMs553(void);                    // patch 553, oslibdos.cpp
extern "C" void  OdinMark553(const char *tag, const char *name, ULONG start, ULONG minms, ULONG a, ULONG b);
static BOOL directFileLoad(Win32MemMap *map, ULONG viewaddr, ULONG offset, ULONG size)
{
    ULONG start = offset & ~0xFFF, end = offset + size, off;
    ULONG t556 = OdinMs553();
    //Patch 557: chrome.exe maps chrome.dll (229 MB) only to call PrefetchVirtualMemory (a
    //hint, does nothing here) and unmaps it again: 0.9 s of every start for nothing, the
    //loader reads the file afterwards. Read only the first pages of such big files here;
    //the rest comes in when it is touched, as with every other view of a file.
    //ODIN_BIGVIEW=1: read everything at once as before.
    if(size > 128*1024*1024) {
        const char *e = getenv("ODIN_BIGVIEW");
        if(!(e && *e == '1')) end = start + 16 * 4096;
    }
    for(off = start; off < end; off += 16 * 4096) {
        if(!map->commitPage(viewaddr + (off - offset), off, FALSE, 16))
            return FALSE;
    }
    OdinMark553("mapfile", "(view)", t556, 3, size, viewaddr);
    return TRUE;
}

/* Patch 345: cumulative view counts and requested pages, not live usage.
 * image, COW, direct anonymous, direct file, pool, native anonymous,
 * native file, alias failure, duplicate-address fallback. */
static volatile ULONG audit345map[18];
extern "C" void OdinMapAudit345(ULONG *out)
{
    for(int i=0;i<18;i++) out[i]=audit345map[i];
}
static void audit345Map(unsigned k, ULONG size)
{
    __sync_fetch_and_add(&audit345map[k*2],1);
    __sync_fetch_and_add(&audit345map[k*2+1],(size >> 12) + ((size & 4095) != 0));
}
/* 377: static preconditions of 372, not a proof of safe sharing.
 * Dynamic matchingDirect372 and writable372 deliberately not re-run. */
static ULONG pool377Reject(Win32MemMap *map, ULONG offset, ULONG size,
                           ULONG access, Win32MemMap *owner, ULONG pid, LPVOID hi)
{
    ULONG r = 0;
    /* Bit 1 retained as historical 8 MiB classification, not a 378 rejection. */
    if(size < 8*1024*1024) r |= 1;
    if(offset) r |= 2;
    if(owner) r |= 4;
    if(access != (FILE_MAP_READ | FILE_MAP_WRITE)) r |= 8;
    if((ULONG)hi < 0x20000000 || ((ULONG)hi & 0xFFFF)) r |= 16;
    if(size > map->getMapSize() || (ULONG)hi + size <= (ULONG)hi) r |= 32;
    if(map->getFileHandle() != (HANDLE)-1 || map->getMemName()) r |= 64;
    if(map->getProcessId() != pid) r |= 128;
    if((map->getProtFlags() & 0xFF) != PAGE_READWRITE) r |= 256;
    const char *opt = getenv("ODIN_HISHARE372");
    if(!opt || strcmp(opt, "1")) r |= 512;
    return r;
}
Win32MemMapView::Win32MemMapView(Win32MemMap *map, ULONG offset, ULONG size,
                                 ULONG fdwAccess, Win32MemMap *owner)
{
 LPVOID           viewaddr = (LPVOID)((ULONG)map->getMappingAddr()+offset);
 ULONG            accessAttr = 0;
 DWORD            aliasRc = 0;
 ULONG            reuse372 = 0;
 BOOL             reused372 = FALSE;

    errorState      = 0;
    mParentMap      = map;
    mOwnerMap       = NULL;
    pCOWBitmap      = NULL;
    mSize           = size;
    mOffset         = offset;
    mProcessId      = GetCurrentProcessId();
    pShareViewAddr  = NULL;
    fDirectView     = FALSE;
    fPoolView       = FALSE;

    switch(fdwAccess) {
    case FILE_MAP_READ:
        accessAttr  = PAG_READ;
        mfAccess    = MEMMAP_ACCESS_READ;
        break;
    case FILE_MAP_ALL_ACCESS:
    case FILE_MAP_WRITE:
    case FILE_MAP_WRITE|FILE_MAP_READ:
        accessAttr  = (PAG_READ|PAG_WRITE);
        mfAccess    = MEMMAP_ACCESS_READ | MEMMAP_ACCESS_WRITE;
        break;
    case FILE_MAP_COPY:
        accessAttr  = (PAG_READ|PAG_WRITE);
        mfAccess    = MEMMAP_ACCESS_READ | MEMMAP_ACCESS_WRITE | MEMMAP_ACCESS_COPYONWRITE;
        break;
    }
    //Named file mappings from other processes are always shared;
    //map into our address space
    if(map->getMemName() != NULL && map->getProcessId() != mProcessId)
    {
        //shared memory map, so map it into our address space
        if(OSLibDosGetNamedSharedMem((LPVOID *)&viewaddr, map->getMemName()) != OSLIB_NOERROR)
        {
            OdinEvent348("NAMEDFAIL", size, offset, fdwAccess);
            dprintf(("new OSLibDosGetNamedSharedMem FAILED"));
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            errorState = 1;
            return;
        }
        pShareViewAddr = viewaddr;
        viewaddr       = (LPVOID)((char *)viewaddr + mOffset);
    }

    //view == memory mapping for executable images (only used internally)
    if(map->getImage()) {
        audit345Map(0, size);
        pMapView  = map->getMappingAddr();
        pMapView  = (LPVOID)((char *)pMapView + mOffset);
    }
    else {
        if(mfAccess & MEMMAP_ACCESS_COPYONWRITE)
        {
            //A copy on write view is a private copy of the memory map
            //The pages reflect the state of the original map until they are
            //modified.
            //We use guard pages to track access to the COW view.
            pMapView = VirtualAlloc(0, size, MEM_COMMIT, PAGE_READWRITE|PAGE_GUARD);
            if(pMapView == NULL) {
                OdinEvent348("COWFAIL", size, offset, fdwAccess);
                dprintf(("VirtualAlloc FAILED"));
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            errorState = 1;
            return;
        }
            audit345Map(1, size);
        }
        else
        // 372 experimental: only same-process, unnamed, anonymous RW views,
        // identical full requested range at offset zero, aligned high address.
        // Opt-in via dx.cmd for chrome only. Not general Windows semantics.
        if(size >= share607(FALSE) && offset == 0 && !owner &&
           fdwAccess == (FILE_MAP_READ | FILE_MAP_WRITE) &&
           (ULONG)viewaddr >= 0x20000000 && !((ULONG)viewaddr & 0xFFFF) &&
           size <= map->getMapSize() && (ULONG)viewaddr + size > (ULONG)viewaddr &&
           map->getFileHandle() == (HANDLE)-1 && !map->getMemName() &&
           map->getProcessId() == mProcessId && !pShareViewAddr &&
           (map->getProtFlags() & 0xFF) == PAGE_READWRITE &&
           getenv("ODIN_HISHARE372") && !strcmp(getenv("ODIN_HISHARE372"), "1") &&
           (reuse372 = matchingDirect372(map, offset, size, mProcessId, viewaddr)) != 0 &&
           writable372(viewaddr, size))
        {
            pMapView = viewaddr;
            fDirectView = TRUE;
            audit345Map(2, size);
            reused372 = TRUE;
            __sync_fetch_and_add(&shared372, 1);
            __sync_fetch_and_add(&shared378Hits, 1);
            __sync_fetch_and_add(&shared378Pages, (size >> 12) + ((size & 4095) != 0));
        }
        else
        //The first view of a map without file of this process uses the map's
        //memory itself (high memory): aliases must lie below 512 MB, which
        //Supermium fills up (video frames, frame buffers).  Further views of
        //the same map get an alias, so every view has its own address.
        //(File maps keep their alias: a direct view of a file map made
        // Supermium fault on the same page endlessly at start, patch 266.)
        //(Patch 308 gave further views the same address: Supermium aborts at once.
        // Instead the map pool, whose low alias serves the second view, now takes
        // maps up to 1 MB, patch 309.)
        if(map->getFileHandle() == (HANDLE)-1 && pShareViewAddr == NULL &&
           !hasDirectView(map, offset, size))
        {
            pMapView    = viewaddr;
            fDirectView = TRUE;
            audit345Map(2, size);
        }
        else
        //A read only view of a read only file map (Supermium: resources.pak, icudtl.dat,
        //v8 snapshot; 45 MB together) uses the map's memory (high memory) directly
        //instead of an alias below 512 MB. Its pages are read in at once here, so the
        //Patch 343: extend eager read-only direct views to 128 MiB.
        //view never faults (a direct view of a writable file map faulted endlessly on
        //its first page, patch 266).
        if(map->getFileHandle() != (HANDLE)-1 && pShareViewAddr == NULL &&
           map->getMemName() == NULL && fdwAccess == FILE_MAP_READ &&
           (map->getProtFlags() & 0xFF) == PAGE_READONLY &&
           /* 482: up to 320 MiB (chrome.dll, 228 MB): its alias took 228 MB of the low
              shared arena, which is then missing for everything else */
           size > 0 && size <= 320*1024*1024 && !hasDirectView(map, offset, size) &&
           directFileLoad(map, (ULONG)viewaddr, offset, size))
        {
            pMapView    = viewaddr;
            fDirectView = TRUE;
            audit345Map(3, size);
            OdinTraceExt("MMV-direct-file", (DWORD)viewaddr, size);
        }
        else
        //a further view of a pooled map: the pool's low alias gives it its own address
        if(pShareViewAddr == NULL && size && mmPoolIsHi((ULONG)viewaddr) &&
           mmPoolIsHi((ULONG)viewaddr + size - 1) &&
           size <= MMPOOL_SEG_SIZE - (((ULONG)viewaddr - (ULONG)poolHi) % MMPOOL_SEG_SIZE) &&
           !hasPoolView(map, offset, size) &&
           (pMapView = mmPoolLo377(viewaddr, size, (ULONG)map, offset, fdwAccess,
                    pool377Reject(map, offset, size, fdwAccess, owner, mProcessId, viewaddr),
                    GetTickCount())) != NULL)
        {
            fPoolView = TRUE;
            audit345Map(4, size);
        }
        else
        if((aliasRc = OSLibDosAliasMem(viewaddr, size, &pMapView, accessAttr)) != OSLIB_NOERROR) {
            audit345Map(7, size);
            mm341Size = size; mm341Rc = aliasRc;
            mm344Kind = (map->getFileHandle() == (HANDLE)-1 ? 1 : 2) |
                        (map->getMemName() != NULL ? 4 : 0) |
                        (pShareViewAddr != NULL ? 8 : 0) |
                        (mmPoolIsHi((ULONG)viewaddr) ? 16 : 0);
            mm344Access = fdwAccess; mm344Pool = poolUsed;
            __sync_fetch_and_add(&mm341Fail, 1);
            //Aliases must lie below 512 MB, where address space runs out
            //(Supermium: 8 MB frame buffer when the window is maximized).
            //A map without file of this process lives in high memory: use
            //its memory directly as the view.  Such views share the page
            //protection of the map (it is committed read/write).
            OdinEvent348("ALIASFAIL", size, aliasRc, mm344Kind);
            OdinAliasFail475(size, aliasRc, mm344Kind, (ULONG)viewaddr);
            traceLowMem();
            // 476: a read only view of a read only file map above the 128 MiB limit of
            // the direct view branch (chrome.dll, 228 MB) failed to find a contiguous
            // alias below 512 MB, which made Chromium abort.  Last resort: use the map's
            // memory directly, loaded eagerly like the direct views above.
            if(map->getFileHandle() != (HANDLE)-1 && pShareViewAddr == NULL &&
               map->getMemName() == NULL && fdwAccess == FILE_MAP_READ &&
               (map->getProtFlags() & 0xFF) == PAGE_READONLY &&
               size > 128*1024*1024 && size <= 320*1024*1024 &&
               !hasDirectView(map, offset, size) &&
               directFileLoad(map, (ULONG)viewaddr, offset, size))
            {
                pMapView    = viewaddr;
                fDirectView = TRUE;
                audit345Map(3, size);
                OdinEvent348("ALIASFB476", size, (ULONG)viewaddr, offset);
            }
            else
            //Patch 607: a large one like 372 above instead of a failure
            if(size >= share607(TRUE) && offset == 0 && !owner &&
               fdwAccess == (FILE_MAP_READ | FILE_MAP_WRITE) &&
               (ULONG)viewaddr >= 0x20000000 && size <= map->getMapSize() &&
               (ULONG)viewaddr + size > (ULONG)viewaddr &&
               map->getFileHandle() == (HANDLE)-1 && !map->getMemName() &&
               map->getProcessId() == mProcessId && !pShareViewAddr &&
               (map->getProtFlags() & 0xFF) == PAGE_READWRITE &&
               (reuse372 = matchingDirect372(map, offset, size, mProcessId, viewaddr)) != 0 &&
               writable372(viewaddr, size))
            {
                pMapView    = viewaddr;
                fDirectView = TRUE;
                audit345Map(2, size);
                reused372   = TRUE;
                __sync_fetch_and_add(&shared372, 1);
                __sync_fetch_and_add(&shared378Hits, 1);
                __sync_fetch_and_add(&shared378Pages, (size >> 12) + ((size & 4095) != 0));
                OdinEvent348("ALIASFB607", size, (ULONG)viewaddr, aliasRc);
            }
            else {
            // Patch 346: never return an overlapping direct view after alias failure.
            // Windows callers must receive a failure, not a duplicate address.
            if(pShareViewAddr) {
                OSLibDosFreeMem(pShareViewAddr);
                pShareViewAddr = NULL;
            }
            pMapView = NULL;
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            errorState = 1;
            return;
            }
        }
        else {
            audit345Map(map->getFileHandle() == (HANDLE)-1 ? 5 : 6, size);
            // 368: record large individual aliases, including origin and access.
            if(size >= 8*1024*1024)
                OdinEvent348("BIGALIAS368", size, offset,
                    (map->getFileHandle() == (HANDLE)-1 ? 1 : 2) |
                    (map->getMemName() != NULL ? 4 : 0) |
                    (pShareViewAddr != NULL ? 8 : 0) |
                    (mmPoolIsHi((ULONG)viewaddr) ? 16 : 0) |
                    ((fdwAccess & 0xFFFF) << 16));
        }
    }
    //Allocate bitmap for all pages of a COW view to track which pages are
    //shared and which are private (copy on write -> private page)
    if(fdwAccess == FILE_MAP_COPY)
    {
        DWORD nrPages = mSize >> PAGE_SHIFT;
        if(mSize & 0xFFF)
           nrPages++;

        int sizebitmap = nrPages/8 + 1;

        pCOWBitmap = (char *)malloc(sizebitmap);
        if(pCOWBitmap) {
            memset(pCOWBitmap, 0, sizebitmap);
        }
        else DebugInt3();
    }

    dprintf(("Win32MemMapView::Win32MemMapView: created %x (alias for %x), size %d", pMapView, viewaddr, size));
    if(!mParentMap->getImage() && !fDirectView && !fPoolView) {     //own memory (freed in the dtor)
        __sync_fetch_and_add(&g_mmAliasN, 1);
        __sync_fetch_and_add(&g_mmAliasB, (mSize + 0xFFFF) & ~0xFFFF);
    }
    mParentMap->AddRef();
    mParentMap->AddView();

    DosEnterCriticalSection(&globalmapcritsect);
    Win32MemMapView *tmpview = mapviews;

    if(tmpview == NULL || tmpview->getViewAddr() > pMapView) {
        next     = mapviews;
        mapviews = this;
    }
    else {
        while(tmpview->next) {
            if(tmpview->next->getViewAddr() > pMapView) {
                break;
            }
            tmpview = tmpview->next;
        }
        next          = tmpview->next;
        tmpview->next = this;
    }
    DosLeaveCriticalSection(&globalmapcritsect);

    if(reused372) {
        OdinEvent348("HISHARE372", (ULONG)map, (ULONG)pMapView, size);
        OdinEvent348("HIREF372", (ULONG)pMapView, reuse372 + 1, size);
    }
    if(size >= 8*1024*1024 && !map->getImage()) {
        OdinEvent348("VIEW369", (ULONG)map, (ULONG)pMapView, size);
        OdinEvent348("VIEW369INFO", (ULONG)map, offset,
                     (fdwAccess & 0xFFFF) | (fDirectView ? 0x10000 : 0) |
                     (fPoolView ? 0x20000 : 0));
    }
    if(owner) {
        mOwnerMap = owner;
        mOwnerMap->AddRef();
        mOwnerMap->AddView();
    }
}
//******************************************************************************
//******************************************************************************
Win32MemMapView::~Win32MemMapView()
{
    if(errorState != 0)
        return;

    dprintf(("Win32MemMapView dtor: deleting view %x %x", mOffset, mSize));

    if(mSize >= 8*1024*1024 && !mParentMap->getImage())
        OdinEvent348("UNVIEW369", (ULONG)mParentMap, (ULONG)pMapView, mSize);
    if(mfAccess & MEMMAP_ACCESS_WRITE)
        mParentMap->flushView(MMAP_FLUSHVIEW_ALL, mOffset, mSize);

    //Don't free memory for executable image map views (only used internally)
    //nor for direct views (the memory belongs to the map)
    if(!mParentMap->getImage() && !fDirectView && !fPoolView) {
        OSLibDosFreeMem(pMapView);
        __sync_fetch_and_sub(&g_mmAliasN, 1);
        __sync_fetch_and_sub(&g_mmAliasB, (mSize + 0xFFFF) & ~0xFFFF);
    }

    if(pShareViewAddr) {
        OSLibDosFreeMem(pShareViewAddr);
    }
    if(pCOWBitmap) free(pCOWBitmap);

    DosEnterCriticalSection(&globalmapcritsect);
    Win32MemMapView *view = mapviews;

    if(view == this) {
        mapviews = next;
    }
    else {
        while(view->next) {
            if(view->next == this)
                break;
            view = view->next;
        }
        if(view->next) {
                view->next = next;
        }
        else    dprintf(("Win32MemMapView::~Win32MemMapView: map not found!! (%x)", this));
    }
    DosLeaveCriticalSection(&globalmapcritsect);

    if(fPoolView) mmPool376ReleaseView(pMapView);

    if(shared372 && fDirectView && !mOwnerMap && mSize > 0 &&
       mOffset == 0 && (ULONG)pMapView >= 0x20000000 &&
       mfAccess == (MEMMAP_ACCESS_READ | MEMMAP_ACCESS_WRITE)) {
        ULONG remaining = matchingDirect372(mParentMap, mOffset, mSize,
                                             mProcessId, pMapView);
        if(remaining) {
            __sync_fetch_and_sub(&shared372, 1);
            OdinEvent348("HIREMAIN372", (ULONG)pMapView, remaining, mSize);
        }
    }
    mParentMap->RemoveView();
    mParentMap->Release();
    if(mOwnerMap) {
        mOwnerMap->RemoveView();
        mOwnerMap->Release();
    }
}
//******************************************************************************
// Win32MemMapView::markCOWPages
//
// Mark pages as private in the COW page bitmap
//
// Parameters:
//
//   int startpage              - start page
//   int nrpages                - number of pages
//
//
//******************************************************************************
void Win32MemMapView::markCOWPages(int startpage, int nrpages)
{
    int viewpagestart, nrviewpages;

    if(pCOWBitmap == NULL) {
        //not a COW view; ignore
        return;
    }
    //check if this page is part of our view
    viewpagestart = mOffset >> PAGE_SHIFT;
    nrviewpages = mSize >> PAGE_SHIFT;
    if(mSize & 0xFFF)
        nrviewpages++;

    if(startpage < viewpagestart || startpage >= viewpagestart+nrviewpages) {
        return; //outside this view
    }
    if(startpage + nrpages > viewpagestart + nrviewpages) {
        nrpages -= ((startpage + nrpages) - (viewpagestart + nrviewpages));
    }

    for(int i=startpage;i<startpage+nrpages;i++) {
        set_bit(i, pCOWBitmap);
    }
}
//******************************************************************************
// Win32MemMapView::changePageFlags
//
// Change the protection flags of our alias. Called when a range of pages has
// been committed.
//
// Parameters:
//
//   ULONG offset               - offset in memory map (page aligned!)
//   ULONG size                 - size of committed page range
//   PAGEVIEW flags             - page flags
//       PAGEVIEW_READONLY      -> set page flags to readonly
//       PAGEVIEW_VIEW          -> set page flags to view default
//       PAGEVIEW_GUARD         -> set page flags of COW view to GUARD
//
// Returns:
//   TRUE                       - success
//   FALSE                      - failure
//
//******************************************************************************
BOOL Win32MemMapView::changePageFlags(ULONG offset, ULONG size, PAGEVIEW flags)
{
    ULONG accessAttr = 0, rc;

    //offset must be page aligned
    if(offset & 0xFFF) {
        DebugInt3();
        return FALSE;
    }
    //a direct view has no pages of its own
    if(fDirectView || fPoolView) return TRUE;

    if( ( (mfAccess & MEMMAP_ACCESS_COPYONWRITE) && (flags != PAGEVIEW_GUARD)  ) ||
        ( (flags == PAGEVIEW_GUARD) && !(mfAccess & MEMMAP_ACCESS_COPYONWRITE) ) )
    {
        //PAGEVIEW_GUARD only applies to COW views
        //PAGEVIEW_VIEW/READONLY does not apply to COW views
        return TRUE;
    }
    if(mOffset + mSize <= offset || mOffset >= offset + size) {
        return TRUE; //not part of this view
    }
    if(offset < mOffset) {
        size  -= mOffset - offset;
        offset = mOffset;
    }
    if(mOffset + mSize < offset + size) {
        size -= ((offset + size) - (mOffset + mSize));
    }

    if(flags == PAGEVIEW_READONLY) {
        accessAttr = PAG_READ;
    }
    else
    {//use view attributes
        if(mfAccess & MEMMAP_ACCESS_READ) {
            accessAttr |= PAG_READ;
        }
        if(mfAccess & MEMMAP_ACCESS_WRITE) {
            accessAttr |= PAG_WRITE;
        }
        if(flags == PAGEVIEW_GUARD) {
            accessAttr |= PAG_GUARD;
        }
    }

    if(flags == PAGEVIEW_GUARD || (mfAccess & MEMMAP_ACCESS_COPYONWRITE))
    {
        DWORD startpage = (offset - mOffset) >> PAGE_SHIFT;
        DWORD nrPages = size >> PAGE_SHIFT;
        if(size & 0xFFF)
           nrPages++;

        //COW views need special treatment. If we are told to change any flags
        //of the COW pages, then only the shared pages must be changed.
        //So check each page if it is still shared.
        for(int i=startpage;i<startpage+nrPages;i++)
    {
            if(!isCOWPage(i))
            {//page is still shared, so set the guard flag
                rc = OSLibDosSetMem((char *)pMapView+(offset - mOffset), PAGE_SIZE, accessAttr);
                if(rc) {
                    dprintf(("Win32MemMapView::changePageFlags: OSLibDosSetMem %x %x %x failed with %d", (char *)pMapView+(offset - mOffset), size, accessAttr, rc));
                    return FALSE;
                }
            }
            offset += PAGE_SIZE;
        }
    }
    else {
        rc = OSLibDosSetMem((char *)pMapView+(offset - mOffset), size, accessAttr);
        if(rc) {
            dprintf(("Win32MemMapView::changePageFlags: OSLibDosSetMem %x %x %x failed with %d", (char *)pMapView+(offset - mOffset), size, accessAttr, rc));
            return FALSE;
        }
    }
    return TRUE;
}
//******************************************************************************
//******************************************************************************
int Win32MemMapView::findViews(Win32MemMap *map, int nrViews,
                               Win32MemMapView *viewarray[])
{
  int i=0;

  DosEnterCriticalSection(&globalmapcritsect);
  Win32MemMapView *view = mapviews, *nextview;

  if(view != NULL)
  {
      while(view && i < nrViews)
      {
          if(view->getParentMap() == map)
          {
              viewarray[i] = view;
              i++;
          }
          view = view->next;
      }
  }
  DosLeaveCriticalSection(&globalmapcritsect);
  return i;
}
//******************************************************************************
//******************************************************************************
void Win32MemMapView::deleteViews(Win32MemMap *map)
{
  DosEnterCriticalSection(&globalmapcritsect);
  Win32MemMapView *view = mapviews, *nextview;

  if(view != NULL)
  {
      while(view)
      {
          nextview = view->next;
          if(view->getParentMap() == map)
          {
              DosLeaveCriticalSection(&globalmapcritsect);
              delete view;
              DosEnterCriticalSection(&globalmapcritsect);
          }
          view = nextview;
      }
  }
  DosLeaveCriticalSection(&globalmapcritsect);
}
//******************************************************************************
//******************************************************************************
// Win32MemMap::findMapByView
//
// Find the map of the view that contains the specified starting address
// and has the specified access type
//
// Parameters:
//
//   ULONG address              - view address
//   ULONG *offset              - address of ULONG that receives the offset
//                                in the returned memory map
//   ULONG accessType           - access type:
//                                MEMMAP_ACCESS_READ
//                                MEMMAP_ACCESS_WRITE
//                                MEMMAP_ACCESS_EXECUTE
//
// Returns:
//   <> NULL                    - success, address of parent map object
//   NULL                       - failure
//
//******************************************************************************
//******************************************************************************
Win32MemMap *Win32MemMapView::findMapByView(ULONG address,
                                            ULONG *offset,
                                            ULONG accessType)
{
  Win32MemMap *map = NULL;
  ULONG ulOffset;

  if(mapviews == NULL) return NULL;

  DosEnterCriticalSection(&globalmapcritsect);
  Win32MemMapView *view = mapviews;
  ULONG ulViewAddr;

  if(!offset)  offset = &ulOffset;

  *offset = 0;

  if(view != NULL)
  {
    do
    {
      ulViewAddr = (ULONG)view->getViewAddr();

      // if ulViewAddr is > address, we've exhausted
      // the sorted list already and can abort search.
      if(ulViewAddr <= address)
      {
        //Windows maps whole pages: the tail of the last page is accessible too
        if(ulViewAddr + ((view->getSize() + 0xFFF) & ~0xFFF) > address &&
           view->getAccessFlags() >= accessType)
        {
          *offset = view->getOffset() + (address - ulViewAddr);
          goto success;
        }

        // Not found yet, continue search with next map
        view = view->next;
      }
      else
      {
          // list is exhausted, abort loop
          view = NULL;
      }
    }
    while(view);

    //failure if we get here
    view = NULL;
  }
success:
#ifdef DEBUG
  if(view && !view->getParentMap()->isImageMap())
      dprintf(("findMapByView %x %x -> %x off %x",
               address,
               accessType,
               view->getViewAddr(),
               *offset));
#endif

  if(view) {
      //first look at the owner (duplicate map), then the real parent
      map = view->getOwnerMap();
      if(!map) map = view->getParentMap();

      if(map) map->AddRef();
  }

  DosLeaveCriticalSection(&globalmapcritsect);

  return map;
}
//******************************************************************************
// Win32MemMap::findView
//
// Find the view that contains the specified starting address
//
// Parameters:
//
//   LPVOID address             - view address
//
// Returns:
//   <> NULL                    - success, address view object
//   NULL                       - failure
//
//******************************************************************************
void Win32MemMapView::traceViews(ULONG address)
{
  int n = 0;
  DosEnterCriticalSection(&globalmapcritsect);
  for(Win32MemMapView *view = mapviews; view && n < 24; view = view->next, n++) {
      ULONG a = (ULONG)view->getViewAddr();
      if(a + 0x400000 < address || a > address + 0x400000) continue;
      OdinTrace("MMV-view", NULL, a, view->getSize());
      OdinTrace("MMV-view-acc-off", NULL, view->getAccessFlags(), view->getOffset());
      Win32MemMap *m = view->getParentMap();
      if(m) OdinTrace("MMV-view-map", NULL, (ULONG)m->getMappingAddr(), m->getMapSize());
  }
  DosLeaveCriticalSection(&globalmapcritsect);
}
//******************************************************************************
//******************************************************************************
Win32MemMapView *Win32MemMapView::findView(ULONG address)
{
  ULONG ulViewAddr;

  DosEnterCriticalSection(&globalmapcritsect);
  Win32MemMapView *view = mapviews;

  if(view != NULL) {
    while(view) {
        ulViewAddr = (ULONG)view->getViewAddr();
        if(ulViewAddr <= address && ulViewAddr + ((view->getSize() + 0xFFF) & ~0xFFF) > address)
        {
            break;
        }
        view = view->next;
    }
  }
  DosLeaveCriticalSection(&globalmapcritsect);
  return view;
}
//******************************************************************************
//******************************************************************************

//******************************************************************************
//295: TRUE if [addr, addr+cb) lies inside one mapped view with the needed access.
//     Views are committed on demand (guard/readonly pages for dirty tracking), so
//     Open32's IsBadWritePtr/IsBadReadPtr report them as bad, while Windows (which
//     probes the pages) reports them as good.
//******************************************************************************
extern "C" BOOL OdinIsMapViewRange295(ULONG addr, ULONG cb, BOOL fWrite)
{
    Win32MemMapView *view;
    ULONG start, end;

    if(cb == 0 || addr + cb < addr) return FALSE;
    view = Win32MemMapView::findView(addr);
    if(view == NULL) return FALSE;
    if(fWrite && !(view->getAccessFlags() & (MEMMAP_ACCESS_WRITE | MEMMAP_ACCESS_COPYONWRITE)))
        return FALSE;
    start = (ULONG)view->getViewAddr();
    end   = start + ((view->getSize() + 0xFFF) & ~0xFFF);
    return (addr + cb <= end);
}
//******************************************************************************
//statistics: views with alias (count, bytes), named maps (count, bytes), pool pages used
//******************************************************************************
extern "C" void OdinMmStats(ULONG *v)
{
    v[0] = g_mmAliasN; v[1] = g_mmAliasB;
    v[2] = g_mmShN;    v[3] = g_mmShB;
    v[4] = (poolState == 1) ? (ULONG)poolUsed : 0;
}

//******************************************************************************
//528 (diagnostic): the view that contains addr. w: base size offset access
//filehandle mapsize; name: up to 31 characters of the mapping name.
//******************************************************************************
extern "C" int OdinView528(ULONG addr, ULONG *w, char *name)
{
    Win32MemMapView *view = Win32MemMapView::findView(addr);
    name[0] = 0;
    if(view == NULL) return 0;
    w[0] = (ULONG)view->getViewAddr();
    w[1] = view->getSize();
    w[2] = view->getOffset();
    w[3] = view->getAccessFlags();
    w[4] = 0; w[5] = 0;
    Win32MemMap *map = view->getParentMap();
    if(map) {
        const char *n = map->getMemName();
        w[4] = (ULONG)map->getFileHandle();
        w[5] = map->getMapSize();
        if(n) { strncpy(name, n, 31); name[31] = 0; }
    }
    return 1;
}
