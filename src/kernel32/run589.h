/* Patch 589 (only with ODIN_VIZSTAT=1): which threads really compute?
 * DosQuerySysState's times are charged by the clock tick of one processor, they do not show the
 * load of the others. Its thread state does: look at the states of our own threads about 30
 * times a second and count who is running or ready. Nothing is stopped.
 * VZR: samples, sum of running, sum of ready, us per query. VZRT: per thread. */
struct Run589 { volatile ULONG run, ready; };
static Run589 run589[THRN_MAX];
static volatile ULONG run589N = 0, run589Run = 0, run589Ready = 0, run589Us = 0;
static char run589Buf[256 * 1024];
/* 604/609: prof604.h (virtual.cpp). One line per sample: thread, ms, r(unning)/w(aits for a processor), then the
 * place of the last indirect call and its callers; relative to chrome.dll, others with x */
extern "C" ULONG g_prof604Base;
extern "C" int   OdinProf609Walk(ULONG tid, ULONG *out, int most);      /* wprocess.cpp */
extern "C" int __stdcall QueryPerformanceCounter(unsigned long long *);
extern "C" int __stdcall QueryPerformanceFrequency(unsigned long long *);
static ULONG qpc609(void)                               /* ms, as in ODINNAV.LOG and ODINPIC.LOG */
{
    static unsigned long long f = 0;
    unsigned long long c = 0;
    if(!f) { if(!QueryPerformanceFrequency(&f) || f < 1000) f = 1; }
    if(f == 1 || !QueryPerformanceCounter(&c)) return 0;
    return (ULONG)(c / f * 1000 + c % f * 1000 / f);
}
static char  prof604Buf[65536];
static ULONG prof604Len = 0;
static void prof604Flush(void)
{
    HFILE hf;
    ULONG act, at, wr;
    if(!prof604Len) return;
    if(DosOpen((PSZ)"C:\\VAR\\TEMP\\ODINSTK.LOG", &hf, &act, 0, 0, OPEN_ACTION_OPEN_IF_EXISTS | OPEN_ACTION_CREATE_IF_NEW,
               OPEN_ACCESS_WRITEONLY | OPEN_SHARE_DENYNONE, NULL) == 0) {
        DosSetFilePtr(hf, 0, FILE_END, &at);
        DosWrite(hf, prof604Buf, prof604Len, &wr);
        DosClose(hf);
    }
    prof604Len = 0;
}
static void prof604Adr(ULONG a)
{
    ULONG d = a - g_prof604Base;
    if(d < 0xDDD3000) prof604Len += stlFmt(prof604Buf + prof604Len, " %lx", (unsigned long)d);
    else              prof604Len += stlFmt(prof604Buf + prof604Len, " x%lx", (unsigned long)a);
}
static void prof604Sample(ULONG tid, ULONG state, ULONG ms)
{
    ULONG a[32];
    int   n = OdinProf609Walk(tid, a, 32);
    if(!n) return;
    prof604Len += stlFmt(prof604Buf + prof604Len, "%lu %lu %s", (unsigned long)tid, (unsigned long)ms, state == 5 ? "r" : "w");
    for(int i = 0; i < n; i++) prof604Adr(a[i]);
    prof604Len += stlFmt(prof604Buf + prof604Len, "\r\n");
    if(prof604Len > sizeof(prof604Buf) - 1024) prof604Flush();
}
static void APIENTRY run589Thread(ULONG)
{
    PTIB ptib; PPIB ppib;
    DosGetInfoBlocks(&ptib, &ppib);
    ULONG pid = ppib->pib_ulpid, self = ptib->tib_ptib2->tib2_ultid;
    ULONG low = (ULONG)run589Buf, high = low + sizeof(run589Buf);
    /* above the others, or it would only be asked when a processor is free */
    DosSetPriority(PRTYS_THREAD, PRTYC_TIMECRITICAL, 0, 0);
    for(;;) {
        DosSleep(25);
        unsigned long long t0 = stTsc();
        if(DosQuerySysState(0x01, 0, pid, 0, run589Buf, sizeof(run589Buf)) != 0) continue;
        ULONG us = stTscPerMs ? (ULONG)((stTsc() - t0) * 1000 / stTscPerMs) : 0;
        PROFQSPREC *pr = ((PROFQSPTRREC *)run589Buf)->pProcRec;
        if((ULONG)pr < low || (ULONG)pr > high - sizeof(PROFQSPREC) || pr->pid != (USHORT)pid) continue;
        PROFQSTREC *t = pr->pThrdRec;
        if((ULONG)t < low || (ULONG)t > high || (ULONG)pr->cTCB * sizeof(PROFQSTREC) > high - (ULONG)t) continue;
        for(ULONG i = 0; i < pr->cTCB; i++, t++) {
            if(t->tid == self || t->tid >= THRN_MAX || awake596Is(t->tid)) continue;
            if(t->state == 5)      { run589[t->tid].run++;   run589Run++; }     /* running */
            else if(t->state == 1) { run589[t->tid].ready++; run589Ready++; }   /* waits for a processor */
        }
        run589Us += us;
        run589N++;
        if(g_prof604Base) {
            static ULONG last = 0;
            ULONG now = qpc609();
            t = pr->pThrdRec;
            for(ULONG i = 0; i < pr->cTCB; i++, t++)
                if(t->state == 5 || t->state == 1) prof604Sample(t->tid, t->state, now);
            if(now - last > 5000) { last = now; prof604Flush(); }
        }
    }
}
/* 602: guard602.h (virtual.cpp) */
struct G602 { ULONG site, n, max, next; unsigned long long t; };
extern "C" G602 *OdinGuard602Swap(ULONG *base, ULONG *lost);
static int guard602Text(char *out)
{
    ULONG base = 0, lost = 0;
    int   n = 0, i, k;
    G602 *t = OdinGuard602Swap(&base, &lost);
    unsigned long long all = 0;
    if(!t || !stTscPerMs) return 0;
    for(i = 0; i < 4096; i++) all += t[i].t;
    n += stlFmt(out + n, "VZGA ms %lu lost %lu\r\n", (unsigned long)(all / stTscPerMs), (unsigned long)lost);
    for(k = 0; k < 48; k++) {
        G602 *b = &t[0];
        for(i = 1; i < 4096; i++) if(t[i].t > b->t) b = &t[i];
        if(!b->t) break;
        n += stlFmt(out + n, "VZG %lx n %lu us %lu max %lu to %lx\r\n", (unsigned long)(b->site - base), (unsigned long)b->n,
                    (unsigned long)(b->t * 1000 / stTscPerMs), (unsigned long)((unsigned long long)b->max * 1000 / stTscPerMs),
                    (unsigned long)(b->next - base));
        b->t = 0;
    }
    return n;
}
/* 603: copy603.h (virtual.cpp): all since the start; then the programs that still run in the original */
struct Prog603 { ULONG n, calls, fn[14]; unsigned long long pix; };
extern "C" Prog603 *OdinCopy603Stat(ULONG *base, ULONG *calls, unsigned long long *pix);
static int copy603Text(char *out)
{
    ULONG base = 0, calls = 0, used = 0;
    unsigned long long pix = 0;
    int   n = 0;
    Prog603 *p = OdinCopy603Stat(&base, &calls, &pix);
    if(!p) return 0;
    n += stlFmt(out + n, "VZC copied %lu kpix %lu\r\n", (unsigned long)calls, (unsigned long)(pix / 1000));
    for(int k = 0; k < 10; k++) {
        int best = -1;
        for(int i = 0; i < 32; i++) if(!(used & (1UL << i)) && p[i].calls && (best < 0 || p[i].pix > p[best].pix)) best = i;
        if(best < 0) break;
        used |= 1UL << best;
        n += stlFmt(out + n, "VZP n %lu kpix %lu", (unsigned long)p[best].calls, (unsigned long)(p[best].pix / 1000));
        for(ULONG i = 0; i < p[best].n && i < 14; i++) n += stlFmt(out + n, " %lx", (unsigned long)(p[best].fn[i] - base));
        n += stlFmt(out + n, "\r\n");
    }
    return n;
}
/* 606: the thread that gives pages back (oslibmem.cpp): pages kept now; since the last report pages and blocks
 * given back and the time for each */
extern "C" void OdinPc606Stats(ULONG *kept, ULONG *pages, ULONG *blocks, unsigned long long *tscPages, unsigned long long *tscBlocks);
static int pc606Text(char *out)
{
    static ULONG p0 = 0, b0 = 0;
    static unsigned long long tp0 = 0, tb0 = 0;
    ULONG kept = 0, p = 0, b = 0;
    unsigned long long tp = 0, tb = 0;
    int   n;
    if(!stTscPerMs) return 0;
    OdinPc606Stats(&kept, &p, &b, &tp, &tb);
    n = stlFmt(out, "VZD kept %lu pages %lu ms %lu blocks %lu ms %lu\r\n", (unsigned long)kept, (unsigned long)(p - p0),
               (unsigned long)((tp - tp0) / stTscPerMs), (unsigned long)(b - b0), (unsigned long)((tb - tb0) / stTscPerMs));
    p0 = p; b0 = b; tp0 = tp; tb0 = tb;
    return n;
}
/* 608: hmnpipe.cpp; all since the start */
extern volatile ULONG g_pipe608[5];
/* 611: api611.h (virtual.cpp), the 24 largest of the last interval */
extern "C" int OdinApi611Get(ULONG tid, int i, ULONG *n, ULONG *max, unsigned long long *t);
extern "C" const char *const g_api611Name[];
static int api611Text(char *out)
{
    struct T { ULONG tid, n, max; int i; unsigned long long t; };
    static T top[24];
    int n = 0, used = 0, k;
    if(!stTscPerMs) return 0;
    for(ULONG tid = 1; tid < 128; tid++)
        for(int i = 0; ; i++) {
            T e;
            if(!OdinApi611Get(tid, i, &e.n, &e.max, &e.t)) { if(!i) return 0; break; }
            if(!e.n) continue;
            e.tid = tid; e.i = i;
            for(k = used; k > 0 && top[k - 1].t < e.t; k--) if(k < 24) top[k] = top[k - 1];
            if(k < 24) { top[k] = e; if(used < 24) used++; }
        }
    for(k = 0; k < used; k++)
        n += stlFmt(out + n, "VZI tid %lu %s n %lu us %lu max %lu %.20s\r\n", (unsigned long)top[k].tid, g_api611Name[top[k].i],
                    (unsigned long)top[k].n, (unsigned long)(top[k].t * 1000 / stTscPerMs),
                    (unsigned long)((unsigned long long)top[k].max * 256000 / stTscPerMs), g_thrName[top[k].tid]);
    return n;
}
static int run589Text(char *out)
{
    static ULONG v[THRN_MAX][2];
    int n = 0, i, k;
    ULONG cnt = __sync_lock_test_and_set(&run589N, 0), us = __sync_lock_test_and_set(&run589Us, 0);
    n += stlFmt(out + n, "VZR samples %lu run %lu ready %lu us %lu\r\n", (unsigned long)cnt,
                (unsigned long)__sync_lock_test_and_set(&run589Run, 0),
                (unsigned long)__sync_lock_test_and_set(&run589Ready, 0), (unsigned long)(cnt ? us / cnt : 0));
    if(awake596On)                              /* 596: ms looped by all, how often in the way, wake-ups so far */
        n += stlFmt(out + n, "VZK spin %lu full %lu act %lu\r\n", (unsigned long)__sync_lock_test_and_set(&awake596Spin, 0),
                    (unsigned long)__sync_lock_test_and_set(&awake596Full, 0), (unsigned long)awake596Act);
    for(i = 0; i < THRN_MAX; i++) {
        v[i][0] = __sync_lock_test_and_set(&run589[i].run, 0);
        v[i][1] = __sync_lock_test_and_set(&run589[i].ready, 0);
    }
    for(k = 0; k < 24; k++) {
        int best = 0;
        for(i = 1; i < THRN_MAX; i++) if(v[i][0] + v[i][1] > v[best][0] + v[best][1]) best = i;
        if(!best) break;
        n += stlFmt(out + n, "VZRT tid %lu run %lu ready %lu %.24s\r\n", (unsigned long)best, (unsigned long)v[best][0],
                    (unsigned long)v[best][1], g_thrName[best]);
        v[best][0] = v[best][1] = 0;
    }
    n += guard602Text(out + n);
    n += copy603Text(out + n);
    n += pc606Text(out + n);
    n += api611Text(out + n);
    {   ULONG tick = 0;                         /* both clocks at the same moment */
        DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &tick, sizeof(tick));
        n += stlFmt(out + n, "VZQ qpc %lu tick %lu\r\n", (unsigned long)qpc609(), (unsigned long)tick);
    }
    n += stlFmt(out + n, "VZU cancel %lu takeover %lu lost %lu blocked %lu late %lu\r\n", (unsigned long)g_pipe608[0],
                (unsigned long)g_pipe608[1], (unsigned long)g_pipe608[2], (unsigned long)g_pipe608[3], (unsigned long)g_pipe608[4]);
    return n;
}
