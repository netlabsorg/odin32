/* Patch 566: freed large blocks are kept for a few seconds.
 *
 * Measured with Supermium (nw.de, apple.com): 4800 releases in 230 s, 3.8 ms each, 18 s in
 * total, most of it in the renderer main thread and in Viz. Freeing costs an interrupt to
 * the other processors for every page, and the next block of the same size has to fault
 * all its pages in again.
 *
 * A released block of the 564 kind (reservation, 1 MiB or more, 2 MiB aligned) keeps its
 * native object. Its pages are marked in the page cache (560), so a commit clears them
 * before they are used again. The page cache thread frees what nobody wanted for 4 s.

 * 606: with 1.5 GB of memory and more for 15 s (see pagecache560.h).
 * Off without the page cache (ODIN_DECOMMITCACHE=2). */
#define POOL566_MAX   64
#define POOL566_BYTES 0x8000000UL       /* 128 MB of address space */
#define POOL566_AGE   4000
static ULONG          poolAge606=POOL566_AGE;
static struct { ULONG base, raw, extent, ms; } pool566[POOL566_MAX];
static int            poolN566=0;       /* guarded by alloccritsect */
static ULONG          poolBytes566=0;
static volatile ULONG poolStat566[4];   /* put, take, full, purged */
static ULONG poolNow566(void)
{
    ULONG t=0;
    DosQuerySysInfo(QSV_MS_COUNT,QSV_MS_COUNT,&t,sizeof(t));
    return t;
}
extern "C" void OdinPool566Stats(ULONG *out)
{
    for(int i=0;i<4;i++) out[i]=poolStat566[i];
    out[4]=poolBytes566;
}
static BOOL poolWants566(VirtAllocRec *r)
{
    return r->size>=0x100000UL && !(r->attr&PAG_COMMIT) && !(r->baseaddr&0x1fffffUL) &&
           r->extent380<=0x2000000UL && r->native380+r->extent380>=r->baseaddr+r->size;
}
/* the block belongs to nobody any more: keep it or free it; returns the result of the free */
static APIRET poolPut566(ULONG base, ULONG raw, ULONG extent)
{
    BOOL room;
    DosEnterCriticalSection(&alloccritsect);
    room=poolN566<POOL566_MAX && poolBytes566+extent<=POOL566_BYTES;
    DosLeaveCriticalSection(&alloccritsect);
    if(room && OdinPc566Block(base,raw+extent-base)) {
        ULONG now=poolNow566();
        DosEnterCriticalSection(&alloccritsect);
        room=poolN566<POOL566_MAX;
        if(room) {
            pool566[poolN566].base=base; pool566[poolN566].raw=raw;
            pool566[poolN566].extent=extent; pool566[poolN566].ms=now;
            ++poolN566;
            poolBytes566+=extent;
        }
        DosLeaveCriticalSection(&alloccritsect);
        if(room) { __sync_fetch_and_add(&poolStat566[0],1); return 0; }
    }
    __sync_fetch_and_add(&poolStat566[2],1);
    return trackedDosFreeMem401((PVOID)raw,6);
}
/* lock held */
static void poolDrop566(int i)
{
    poolBytes566-=pool566[i].extent;
    pool566[i]=pool566[--poolN566];
}
/* the smallest kept block that fits without wasting more than a quarter */
static BOOL poolTake566(ULONG *base, PVOID *raw, ULONG *extent, ULONG size, BOOL avoid)
{
    int best=-1; ULONG bestSpan=0;
    if(!poolN566) return FALSE;
    DosEnterCriticalSection(&alloccritsect);
    for(int i=0;i<poolN566;i++) {
        ULONG span=pool566[i].raw+pool566[i].extent-pool566[i].base;
        if(span<size || span-size>size/4) continue;
        if(best>=0 && span>=bestSpan) continue;
        if(avoid && OdinBan564Hit(pool566[i].base,size)) continue;
        best=i; bestSpan=span;
    }
    if(best>=0) {
        *base=pool566[best].base; *raw=(PVOID)pool566[best].raw; *extent=pool566[best].extent;
        poolDrop566(best);
    }
    DosLeaveCriticalSection(&alloccritsect);
    if(best<0) return FALSE;
    __sync_fetch_and_add(&poolStat566[1],1);
    return TRUE;
}
/* frees old blocks, or all of them; returns how many */
extern "C" ULONG OdinPool566Purge(BOOL all)
{
    ULONG n=0;
    if(!poolN566) return 0;
    ULONG now=poolNow566();
    for(;;) {
        ULONG raw=0;
        DosEnterCriticalSection(&alloccritsect);
        for(int i=0;i<poolN566;i++)
            if(all || now-pool566[i].ms>=poolAge606) { raw=pool566[i].raw; poolDrop566(i); break; }
        DosLeaveCriticalSection(&alloccritsect);
        if(!raw) break;
        trackedDosFreeMem401((PVOID)raw,6);
        ++n;
    }
    __sync_fetch_and_add(&poolStat566[3],n);
    return n;
}
