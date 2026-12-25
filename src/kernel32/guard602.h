/* Patch 602 (only with ODIN_VIZGUARD=1): where does the compositor thread spend its time in chrome.dll?
 *
 * Before every indirect call (367000 places) Chromium calls a check function through a pointer; it is
 * empty here (ret). Let the pointer lead to a clock for this one thread: the time since the last
 * such call belongs to the code behind the last place. No thread is stopped.
 * Report: VZG lines of ODINVIZ.LOG (run589.h). */
struct G602 { ULONG site, n, max, next; unsigned long long t; };
#define G602_SIZE 4096
static G602           g602Tab[2][G602_SIZE];
static volatile ULONG g602Cur=0, g602Lost=0, g602Lo=0xffffffffUL, g602Hi=0, g602Base=0, g602Orig=0;
static ULONG          g602Last=0;
static unsigned long long g602T=0;
static inline unsigned long long g602Tsc(void)
{
    ULONG lo, hi;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    return ((unsigned long long)hi<<32)|lo;
}
/* integer registers only: the caller's SSE registers may hold arguments */
extern "C" void OdinGuard602Hit(ULONG site)
{
    unsigned long long now=g602Tsc(), d=now-g602T;
    ULONG last=g602Last;
    if(last && d<0x100000000ULL) {
        G602 *t=g602Tab[g602Cur];
        ULONG h=(last*2654435761UL)>>20;            /* 12 bits */
        for(int i=0;i<16;i++,h=(h+1)&(G602_SIZE-1)) {
            G602 *e=&t[h];
            if(!e->site) e->site=last;
            if(e->site!=last) continue;
            e->n++; e->t+=d;
            if((ULONG)d>e->max) { e->max=(ULONG)d; e->next=site; }
            goto done;
        }
        g602Lost++;
    }
done:
    g602Last=site;
    g602T=g602Tsc();                                /* our own time does not count */
}
/* the table of the last interval, and the other one empty for the next */
extern "C" G602 *OdinGuard602Swap(ULONG *base, ULONG *lost)
{
    if(!g602Hi) return 0;
    ULONG old=g602Cur, neu=old^1;
    memset(g602Tab[neu],0,sizeof(g602Tab[neu]));
    g602Cur=neu;
    Sleep(1);                                       /* a call that is still in the old one */
    *base=g602Base; *lost=g602Lost; g602Lost=0;
    return g602Tab[old];
}
static void guard602Start(ULONG base)
{
    const char *e=getenv("ODIN_VIZGUARD");
    const ULONG rvaPtr=0xD20C1D8, rvaNop=0x3B74980;
    if(!e || *e!='1') return;
    volatile ULONG *ptr=(volatile ULONG *)(base+rvaPtr);
    if(*ptr!=base+rvaNop || *(unsigned char *)(base+rvaNop)!=0xC2) { OdinEvent348("GUARD602-OTHER",base,*ptr,0); return; }
    unsigned char *m=(unsigned char *)VirtualAlloc(NULL,0x1000,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE);
    if(!m) return;
    static const unsigned char code[]={
        0x3b,0x25,0,0,0,0,              /*  0 cmp esp,[g602Lo] */
        0x72,0x1a,                      /*  6 jb out */
        0x3b,0x25,0,0,0,0,              /*  8 cmp esp,[g602Hi] */
        0x77,0x12,                      /* 14 ja out */
        0x60,0x9c,0xfc,                 /* 16 pushad; pushfd; cld */
        0xff,0x74,0x24,0x24,            /* 19 push the return address */
        0xe8,0,0,0,0,                   /* 23 call OdinGuard602Hit */
        0x83,0xc4,0x04,                 /* 28 add esp,4 */
        0x9d,0x61,0x90,                 /* 31 popfd; popad */
        0xc3};                          /* 34 out: ret, as the empty function */
    memcpy(m,code,sizeof(code));
    *(ULONG *)(m+2)=(ULONG)&g602Lo;
    *(ULONG *)(m+10)=(ULONG)&g602Hi;
    *(ULONG *)(m+24)=(ULONG)OdinGuard602Hit-((ULONG)m+28);
    DWORD old=0,tmp=0;
    if(!VirtualProtect((LPVOID)((ULONG)ptr&~0xFFFUL),0x1000,PAGE_READWRITE,&old)) { VirtualFree(m,0,MEM_RELEASE); return; }
    g602Base=base; g602Orig=*ptr;
    ULONG here=(ULONG)&old;                         /* this is the compositor thread */
    g602Lo=here-0x80000UL;
    g602Hi=here+0x8000UL;
    *ptr=(ULONG)m;
    VirtualProtect((LPVOID)((ULONG)ptr&~0xFFFUL),0x1000,old,&tmp);
    OdinEvent348("GUARD602-ON",base,(ULONG)m,here);
}
