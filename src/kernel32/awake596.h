/* Patch 596: ODIN_KEEPAWAKE=<threads>: keep the processors awake while the program is busy.
 *
 * An idle processor is halted. Under VirtualBox it takes long to wake it up again. Measured: 10
 * threads ready to run for seconds while three of four processors were idle. The kernel patch 07
 * ("idlepoll") polls before it halts, but gives up polling when that was in vain a few times.
 * Threads of the idle class, one per processor, loop while threads of this program wake each
 * other up; every other thread takes the processor away from them at once. When the program rests
 * they sleep, and when the processors are needed anyway they get out of the way.
 * Not for real hardware: processors wake up in microseconds there. */
static inline unsigned long long stTsc(void);   /* 597: defined further down in hangdump.cpp */
static volatile ULONG awake596Act = 0;          /* wake-ups, counted in OdinWaitBlock and in timed waits */
static volatile ULONG awake596Until = 0;        /* loop until this time (ms) */
static volatile ULONG awake596Spin = 0, awake596Full = 0, awake596On = 0;
static ULONG          awake596Tid[8];
static ULONG awake596Ms(void)
{
    ULONG t = 0;
    DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &t, sizeof(t));
    return t;
}
static void APIENTRY awake596Loop(ULONG idx)
{
    PTIB ptib; PPIB ppib;
    DosGetInfoBlocks(&ptib, &ppib);
    awake596Tid[idx] = ptib->tib_ptib2->tib2_ultid;
    DosSetPriority(PRTYS_THREAD, PRTYC_IDLETIME, 0, 0);
    for(;;) {
        if(!stTscPerMs || (LONG)(awake596Until - awake596Ms()) <= 0) { DosSleep(40); continue; }
        unsigned long long t0 = stTsc(), slice = stTscPerMs * 4, t;
        do {
            for(volatile int i = 0; i < 2000; i++) ;
            t = stTsc();
        } while(t - t0 < slice);
        if(t - t0 > slice * 3) {                /* somebody else had the processor: not needed now */
            __sync_fetch_and_add(&awake596Full, 1);
            DosSleep(40);
        }
        else {
            __sync_fetch_and_add(&awake596Spin, 4);
            DosSleep(0);
        }
    }
}
static void APIENTRY awake596Control(ULONG)
{
    ULONG last = 0;
    for(;;) {
        DosSleep(100);
        ULONG a = awake596Act;
        if(a - last >= 3) awake596Until = awake596Ms() + 500;
        last = a;
    }
}
static void awake596Start(void)
{
    const char *e = getenv("ODIN_KEEPAWAKE");
    int n = e ? atoi(e) : 0;
    TID tid = 0;
    if(n <= 0) return;
    if(n > 8) n = 8;
    for(int i = 0; i < n; i++) DosCreateThread(&tid, (PFNTHREAD)awake596Loop, i, 0, 32768);
    DosCreateThread(&tid, (PFNTHREAD)awake596Control, 0, 0, 32768);
    awake596On = n;
}
static int awake596Is(ULONG tid)
{
    for(ULONG i = 0; i < awake596On; i++) if(awake596Tid[i] == tid) return 1;
    return 0;
}
