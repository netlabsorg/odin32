/* Patch 560: decommitted pages are kept for a while (ODIN_DECOMMITCACHE=2).
 *
 * Measured with Supermium (patch 559): 190000 pages decommitted in two minutes, 66 us each
 * (every page costs an interrupt to the other processors); more than half of them were
 * committed again within 5 seconds, but in other shapes than they had been decommitted.
 *
 * VirtualFree(MEM_DECOMMIT) only marks the pages (one stamp per page). VirtualAlloc(MEM_COMMIT)
 * clears marked pages and hands them out again without the kernel. A thread of its own
 * really decommits what was not wanted for PC_AGE, or the oldest above PC_CAP pages.
 *
 * stamp: 0 = not ours, PC_BUSY = being decommitted right now (without the lock), otherwise
 * the time of the decommit in 64 ms units. Whoever meets a busy page waits.
 * 606: this thread took 40 to 70 % of a processor while a page was loading, and every page that it
 * gives back interrupts all the others. With 1.5 GB of memory and more keep three times as much and
 * for 30 seconds: a load is over by then, and more of the pages are used again. pcKeep() decides;
 * ODIN_PAGEKEEP=0: as before.
 *
 * Needs: PC_ENTER PC_LEAVE PC_NOW() PC_SLEEP(ms) PC_DECOMMIT(addr,size) (0 = ok)
 *        PC_COMMIT(addr,size) (0 = ok)
 *        PC_QUERY(addr,&size) (1 = committed read/write, 0 = not committed, -1 = anything else)
 */
#define PC_PAGES  0x100000
#define PC_BUSY   0xFFFF
#define PC_RING   65536
#define PC_CAP    16384                 /* 64 MB (566: also holds whole blocks) */
#define PC_AGE    78                    /* 5 seconds */
#define PC_CAP606 49152                 /* 192 MB */
#define PC_AGE606 469                   /* 30 seconds */
#define PC_MAXN   256                   /* 1 MB per call */

typedef unsigned short pc_u16;
typedef unsigned long  pc_ul;
typedef struct { unsigned page, n; pc_u16 t; } PCENT;

static volatile pc_u16 *pcStamp = 0;    /* PC_PAGES entries, zeroed */
static PCENT *pcRing = 0;               /* 606: allocated together with pcStamp */
static unsigned pcCap = PC_CAP, pcMaxAge = PC_AGE;
static volatile pc_ul pcGone606 = 0;    /* pages really decommitted by the thread */
static void pcKeep(void) { pcCap = PC_CAP606; pcMaxAge = PC_AGE606; }
static unsigned pcHead = 0, pcTail = 0; /* free running */
static volatile unsigned pcCount = 0;   /* pages with a stamp (busy ones included) */

static inline pc_u16 pcTime(void)
{
    return (pc_u16)(((PC_NOW() >> 6) % 65000) + 1);
}
static inline unsigned pcAge(pc_u16 now, pc_u16 t)
{
    return now >= t ? now - t : now + 65000 - t;
}
/* lock held on entry and exit */
static void pcWaitBusy(unsigned page, unsigned n)
{
    unsigned i = 0;
    while(i < n) {
        if(pcStamp[page + i] == PC_BUSY) { PC_LEAVE(); PC_SLEEP(1); PC_ENTER(); i = 0; }
        else i++;
    }
}
/* really decommit the marked pages of a range; lock held, nothing busy in it */
static void pcFlushLocked(unsigned page, unsigned n)
{
    unsigned i = 0, a;
    while(i < n) {
        if(!pcStamp[page + i]) { i++; continue; }
        for(a = i; i < n && pcStamp[page + i]; i++) { pcStamp[page + i] = 0; pcCount--; }
        PC_DECOMMIT((pc_ul)(page + a) << 12, (pc_ul)(i - a) << 12);
    }
}
static int pcRange(pc_ul addr, pc_ul size, unsigned *page, unsigned *n)
{
    if(!pcStamp || !size) return 0;
    *page = (unsigned)(addr >> 12);
    *n    = (unsigned)(((addr & 0xFFF) + size + 0xFFF) >> 12);
    if(*n > PC_PAGES || *page >= PC_PAGES || *page + *n > PC_PAGES) return 0;
    return 1;
}
/* other calls that change the range: back to the real state first */
static void pcFlush(pc_ul addr, pc_ul size)
{
    unsigned page, n;
    if(!pcCount || !pcRange(addr, size, &page, &n)) return;
    PC_ENTER();
    pcWaitBusy(page, n);
    pcFlushLocked(page, n);
    PC_LEAVE();
}
/* the range is about to be released: only forget it */
static void pcForget(pc_ul addr, pc_ul size)
{
    unsigned page, n, i;
    if(!pcCount || !pcRange(addr, size, &page, &n)) return;
    PC_ENTER();
    pcWaitBusy(page, n);
    for(i = 0; i < n; i++) if(pcStamp[page + i]) { pcStamp[page + i] = 0; pcCount--; }
    PC_LEAVE();
}
/* MEM_DECOMMIT. 1 = done, 0 = the caller has to do it (nothing in the range is marked then) */
static int pcFree(pc_ul addr, pc_ul size)
{
    unsigned page, n, i;
    int ok = 1;
    if((addr & 0xFFF) || (size & 0xFFF) || !pcRange(addr, size, &page, &n)) { pcFlush(addr, size); return 0; }
    PC_ENTER();
    pcWaitBusy(page, n);
    if(n > PC_MAXN || pcCount > pcCap + PC_CAP || pcHead - pcTail >= PC_RING) ok = 0;
    pc_u16 now = pcTime();
    for(i = 0; ok && i < n; ) {
        pc_ul cb = (pc_ul)(n - i) << 12;
        int st = PC_QUERY((pc_ul)(page + i) << 12, &cb);
        unsigned k = (unsigned)(cb >> 12);
        if(st < 0 || !k) { ok = 0; break; }
        if(k > n - i) k = n - i;
        while(k--) {
            if(st) {
                if(!pcStamp[page + i]) pcCount++;
                pcStamp[page + i] = now;
            }
            i++;
        }
    }
    if(ok) {
        PCENT *e = &pcRing[pcHead % PC_RING];
        e->page = page; e->n = n; e->t = now;
        pcHead++;
    }
    else pcFlushLocked(page, n);
    PC_LEAVE();
    return ok;
}
/* 566: a whole block goes back: mark all its pages. 1 = done (every page is marked or
 * not committed), 0 = the caller has to forget the block and free it as usual */
static int pcFreeBlock(pc_ul addr, pc_ul size)
{
    if(!pcStamp || (addr & 0xFFF) || (size & 0xFFF)) return 0;
    while(size) {
        pc_ul cb = size > ((pc_ul)PC_MAXN << 12) ? ((pc_ul)PC_MAXN << 12) : size;
        if(!pcFree(addr, cb)) return 0;
        addr += cb; size -= cb;
    }
    return 1;
}
/* MEM_COMMIT read/write. 1 = done, 0 = the caller has to commit the range as usual */
static int pcCommit(pc_ul addr, pc_ul size)
{
    unsigned page, n, i, a, hit = 0, runs = 0, run[32][2];
    unsigned gaps = 0, gap[32][2];      /* 566: what is missing is committed here */
    if(!pcCount || !pcRange(addr, size, &page, &n)) return 0;
    PC_ENTER();
    pcWaitBusy(page, n);
    for(i = 0; i < n; ) {
        if(!pcStamp[page + i]) {
            for(a = i; i < n && !pcStamp[page + i]; i++) ;
            if(gaps < 32) { gap[gaps][0] = page + a; gap[gaps][1] = i - a; }
            gaps++;
            continue;
        }
        for(a = i; i < n && pcStamp[page + i]; i++) { pcStamp[page + i] = 0; pcCount--; hit++; }
        if(runs < 32) { run[runs][0] = page + a; run[runs][1] = i - a; runs++; }
        else memset((void *)((pc_ul)(page + a) << 12), 0, (size_t)(i - a) << 12);
    }
    PC_LEAVE();
    for(i = 0; i < runs; i++) memset((void *)((pc_ul)run[i][0] << 12), 0, (size_t)run[i][1] << 12);
    if(!hit || gaps > 32) return 0;
    for(i = 0; i < gaps; i++)
        if(PC_COMMIT((pc_ul)gap[i][0] << 12, (pc_ul)gap[i][1] << 12)) return 0;
    return 1;
}
/* 567: PartitionAlloc commits its 16 KB areas page by page while it holds its global lock
 * (42000 calls in 230 s, 100 us each). Commit the rest of the area in the same call and mark
 * it, so the next commits find the pages here. 1 = done, 0 = the caller has to commit. */
#define PC_AHEAD  0x4000
static volatile unsigned pcAheadN = 0, pcAheadPages = 0;
static int pcCommitAhead(pc_ul addr, pc_ul size)
{
    pc_ul end = (addr + PC_AHEAD) & ~(pc_ul)(PC_AHEAD - 1), cb;
    unsigned page, n, i;
    int ok = 0;
    if(!pcStamp || (addr & 0xFFF) || (size & 0xFFF) || !size || addr + size >= end) return 0;
    if(!pcRange(addr, end - addr, &page, &n)) return 0;
    PC_ENTER();
    pcWaitBusy(page, n);
    cb = end - addr;
    if(pcHead - pcTail < PC_RING && pcCount < pcCap && PC_QUERY(addr, &cb) == 0 && cb > size) {
        if(cb > end - addr) cb = end - addr;
        if(!PC_COMMIT(addr, cb)) {
            PCENT *e = &pcRing[pcHead % PC_RING];
            pc_u16 now = pcTime();
            e->page = page + (unsigned)(size >> 12); e->n = (unsigned)((cb - size) >> 12); e->t = now;
            for(i = 0; i < e->n; i++) { pcStamp[e->page + i] = now; pcCount++; }
            pcHead++;
            pcAheadN++; pcAheadPages += e->n;
            ok = 1;
        }
    }
    PC_LEAVE();
    return ok;
}
/* the thread: called again and again */
static void pcWork(void)
{
    PC_ENTER();
    while(pcTail != pcHead) {
        PCENT e = pcRing[pcTail % PC_RING];
        pc_u16 now = pcTime();
        int over = pcCount > pcCap;
        if(!over && pcAge(now, e.t) < pcMaxAge) break;
        pcTail++;
        for(unsigned i = 0; i < e.n; ) {
            unsigned a = i;
            /* only pages that were not used and freed again since (same stamp) */
            while(i < e.n && i - a < 16 && pcStamp[e.page + i] == e.t) { pcStamp[e.page + i] = PC_BUSY; i++; }
            if(i == a) { i++; continue; }
            PC_LEAVE();
            pc_ul ad = (pc_ul)(e.page + a) << 12;
            unsigned k, m = i - a;
            pcGone606 += m;
            if(PC_DECOMMIT(ad, (pc_ul)m << 12))
                for(k = 0; k < m; k++)          /* cannot stay as it is: a commit must see zeros */
                    if(PC_DECOMMIT(ad + (k << 12), 0x1000)) memset((void *)(ad + (k << 12)), 0, 0x1000);
            PC_ENTER();
            for(k = 0; k < m; k++) { pcStamp[e.page + a + k] = 0; pcCount--; }
        }
    }
    PC_LEAVE();
}
