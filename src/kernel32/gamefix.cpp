/*
 * Odin32: fixes for single games, applied to the EXE image before its
 * entry point runs. Each fix checks the exact code bytes first and does
 * nothing if they differ (other version, other program of the same name).
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */
#define INCL_DOSPROCESS
#define INCL_DOSMISC
#define INCL_DOSMEMMGR
#include <os2wrap.h>    //Odin32 OS/2 api wrappers
#include <stdlib.h>
#include <string.h>
#include "win32type.h"
#include "misc.h"
#include "odintrace.h"

#define DBG_LOCALLOG    DBG_winexebase
#include "dbglocal.h"

/*
 * C&C Red Alert for Windows 95 (RA95.EXE): the map scrolls once per pass of
 * the game's wait loop (ScrollClass::AI, called as often as possible until
 * the next 15 fps tick). On a fast machine the map races, even at the
 * slowest scroll setting. Same fix as in VSBDOS (b132) for the DOS version:
 *  - the probe (distance = _rate[rate]/2, only decides the mouse cursor)
 *    gets a fixed value instead of the table access;
 *  - the real access becomes  xor eax,eax / xchg eax,[esi*4+_rate]: it
 *    consumes the entry, 0 means no scrolling in this pass;
 *  - a thread refills the table 20 times per second.
 * So RA scrolls at a fixed speed, no matter how fast the loop runs.
 * ODIN_RASCROLL=<percent> changes the speed (100 = default, 0 = off).
 */
#define RA_PREFBASE   0x400000UL
#define RA_TAB        0x5E90D0UL      /* _rate[9]                       */
#define RA_PROBE      0x54E6D2UL      /* mov eax,[esi*4+_rate]; mov edx,eax; sar edx,1Fh */
#define RA_REAL       0x54E75BUL      /* mov eax,[esi*4+_rate]; mov [ebp-24h],eax; cmp Debug_Map,0; je */
#define RA_DEBUGMAP   0x649F14UL
#define RA_MS         50UL

static const ULONG aulRaRate[9] = { 0x1C0, 0x180, 0x140, 0x100, 0xC0, 0x80, 0x40, 0x20, 0x10 };
static volatile ULONG *pRaTab = NULL;
static ULONG ulRaPercent = 100;

// committed and readable (whole range in one memory object)
static BOOL MemOk(void *p, ULONG cb)
{
    ULONG cbq = cb, fl = 0;
    if(DosQueryMem(p, &cbq, &fl) != 0) return FALSE;
    if(!(fl & PAG_COMMIT) || !(fl & PAG_READ) || cbq < cb) return FALSE;
    return TRUE;
}

static void Put32(BYTE *q, ULONG v)
{
    q[0] = (BYTE)v; q[1] = (BYTE)(v >> 8); q[2] = (BYTE)(v >> 16); q[3] = (BYTE)(v >> 24);
}

static VOID APIENTRY RaScrollThread(ULONG arg)
{
    ULONG k, v;

    for(;;) {
        DosSleep(RA_MS);
        for(k = 0; k < 9; k++) {
            v = aulRaRate[k] * ulRaPercent / 100;
            if(v < 4)    v = 4;          /* below this Move_Point rounds it away */
            if(v > 0x1C0) v = 0x1C0;
            pRaTab[k] = v;
        }
    }
}

static BOOL FixRedAlert95(ULONG base)
{
    ULONG  delta = base - RA_PREFBASE;
    ULONG  tab   = RA_TAB + delta;
    BYTE  *probe = (BYTE *)(RA_PROBE + delta);
    BYTE  *real  = (BYTE *)(RA_REAL + delta);
    BYTE   abProbe[12] = { 0x8B,0x04,0xB5, 0,0,0,0, 0x89,0xC2,0xC1,0xFA,0x1F };
    BYTE   abReal[19]  = { 0x8B,0x04,0xB5, 0,0,0,0, 0x89,0x45,0xDC, 0x83,0x3D, 0,0,0,0, 0x00, 0x74,0x50 };
    BYTE   abNew[19];
    TID    tid;
    char  *env;
    int    k;

    Put32(abProbe + 3, tab);
    Put32(abReal + 3, tab);
    Put32(abReal + 12, RA_DEBUGMAP + delta);
    if(!MemOk(probe, sizeof(abProbe)) || !MemOk(real, sizeof(abReal)) ||
       !MemOk((void *)tab, sizeof(aulRaRate)))
        return FALSE;
    if(memcmp(probe, abProbe, sizeof(abProbe)) || memcmp(real, abReal, sizeof(abReal)) ||
       memcmp((void *)tab, aulRaRate, sizeof(aulRaRate)))
        return FALSE;

    env = getenv("ODIN_RASCROLL");
    if(env) ulRaPercent = atoi(env);
    if(ulRaPercent == 0) {
        OdinTrace("GAMEFIX-RA95-SCROLL-OFF", NULL, 0, 0);
        return FALSE;
    }
    if(ulRaPercent > 400) ulRaPercent = 400;

    {
        ULONG page = (ULONG)probe & ~0xFFFUL;
        ULONG end  = ((ULONG)real + sizeof(abReal) + 0xFFFUL) & ~0xFFFUL;
        if(DosSetMem((PVOID)page, end - page, PAG_READ | PAG_WRITE | PAG_EXECUTE) != 0)
            return FALSE;
    }

    /* probe: mov eax,40h; nop; nop */
    abNew[0] = 0xB8; Put32(abNew + 1, 0x40); abNew[5] = 0x90; abNew[6] = 0x90;
    memcpy(probe, abNew, 7);

    /* real access: xor eax,eax; xchg eax,[esi*4+_rate]; mov [ebp-24h],eax;
     * jmp to the Debug_Map == 0 path (+55h); nop x5 */
    abNew[0] = 0x31; abNew[1] = 0xC0;
    abNew[2] = 0x87; abNew[3] = 0x04; abNew[4] = 0xB5; Put32(abNew + 5, tab);
    abNew[9] = 0x89; abNew[10] = 0x45; abNew[11] = 0xDC;
    abNew[12] = 0xEB; abNew[13] = 0x55;
    for(k = 14; k < 19; k++) abNew[k] = 0x90;
    memcpy(real, abNew, 19);

    pRaTab = (volatile ULONG *)tab;
    DosCreateThread(&tid, (PFNTHREAD)RaScrollThread, 0, CREATE_READY | STACK_COMMITTED, 16384);
    OdinTrace("GAMEFIX-RA95-SCROLL", NULL, base, ulRaPercent);
    dprintf(("KERNEL32: gamefix: Red Alert 95 scroll speed fixed (%d%%)", ulRaPercent));
    return TRUE;
}

extern "C" BOOL WIN32API SetProcessAffinityMask(HANDLE hProcess, DWORD affmask);

//******************************************************************************
// Run all threads of the game on one CPU.
// Games of the Win95 era expect one CPU: RA95 draws the mouse pointer in a
// timer callback and shares the lock count of the screen buffer with the main
// thread without any locking. With two CPUs both run truly at once and the
// callback copies to a buffer the main thread has just unlocked (NULL) ->
// access violation after a few minutes. The same crash is known on Windows
// multi-core PCs, the fix there is the same (one CPU).
// Not done by default: RA95 on one CPU was far too slow (see the blitter fix
// below instead). ODIN_AFFINITY=<hex mask> sets it for any program.
//******************************************************************************
static void GameFixAffinity(const char *name)
{
    const char *env = getenv("ODIN_AFFINITY");
    DWORD mask = 0;

    if(env && *env)
        mask = strtoul(env, NULL, 16);
    if(mask == 0)
        return;
    SetProcessAffinityMask((HANDLE)-1, mask);
    OdinTrace("GAMEFIX-AFFINITY", NULL, mask, 0);
}

/*
 * RA95: the mouse pointer is drawn from a timer callback (other thread). It
 * shares the lock count of the screen buffer with the main thread without
 * any locking; when the main thread unlocks the buffer at the same moment,
 * the buffer address becomes 0 and the callback copies to/from address 0
 * (access violation in the blitter at 5BF633 after a few minutes). On a
 * Win95 single-CPU PC that window was almost never hit, with two CPUs it is.
 * Running RA on one CPU made it far too slow, so instead both blitters the
 * mouse uses (Buffer_To_Page 5BF518, the masked copy 5BF65D) skip the copy
 * when the buffer address is 0. That frame the pointer is not redrawn,
 * nothing else changes.
 */
static volatile ULONG ulRaBlitSkipped = 0;

static BOOL RaGuardBlit(ULONG site, ULONG bail, BYTE *cave)
{
    static const BYTE abOrig[7] = { 0x8B,0x3F, 0x03,0xF8, 0x8B,0x5E,0x0C };
    BYTE *q = (BYTE *)site;
    BYTE *c = cave;

    if(!MemOk(q, 7) || memcmp(q, abOrig, 7)) return FALSE;

    *c++ = 0x8B; *c++ = 0x3F;                         /* mov  edi,[edi]        */
    *c++ = 0x85; *c++ = 0xFF;                         /* test edi,edi          */
    *c++ = 0x74; *c++ = 0x0A;                         /* jz   skip             */
    *c++ = 0x03; *c++ = 0xF8;                         /* add  edi,eax          */
    *c++ = 0x8B; *c++ = 0x5E; *c++ = 0x0C;            /* mov  ebx,[esi+0Ch]    */
    *c++ = 0xE9; Put32(c, (site + 7) - ((ULONG)c + 4)); c += 4;   /* jmp back */
    *c++ = 0xFF; *c++ = 0x05; Put32(c, (ULONG)&ulRaBlitSkipped); c += 4; /* skip: inc [cnt] */
    *c++ = 0xE9; Put32(c, bail - ((ULONG)c + 4)); c += 4;         /* jmp epilogue */

    {
        ULONG page = site & ~0xFFFUL;
        ULONG end  = (site + 7 + 0xFFFUL) & ~0xFFFUL;
        if(DosSetMem((PVOID)page, end - page, PAG_READ | PAG_WRITE | PAG_EXECUTE) != 0)
            return FALSE;
    }
    q[0] = 0xE9; Put32(q + 1, (ULONG)cave - (site + 5));        /* jmp cave */
    q[5] = 0x90; q[6] = 0x90;
    return TRUE;
}

static void FixRedAlert95Blit(ULONG base)
{
    ULONG delta = base - RA_PREFBASE;
    BYTE *cave  = NULL;
    BOOL  f1, f2;

    if(getenv("ODIN_RABLIT") && atoi(getenv("ODIN_RABLIT")) == 0)
        return;
    if(DosAllocMem((PPVOID)&cave, 4096, PAG_COMMIT | PAG_READ | PAG_WRITE | PAG_EXECUTE) != 0)
        return;
    f1 = RaGuardBlit(0x5BF607UL + delta, 0x5BF655UL + delta, cave);
    f2 = RaGuardBlit(0x5BF74AUL + delta, 0x5BF783UL + delta, cave + 64);
    OdinTrace("GAMEFIX-RA95-BLIT", NULL, f1, f2);
}

//******************************************************************************
// called once for the EXE, before its entry point
//******************************************************************************
/*
 * Patch 735, measuring aid: ODIN_WATCH=<hex address> writes a trace line each
 * time the program gets to this address (the first 20 times): return address,
 * argument, last error and the registers, then the program's own addresses
 * found on the stack. For questions like "which failed call leads to this
 * message". The instruction at the address must be five bytes long and must
 * not contain a relative address: mov eax,[mem32] (A1), mov eax,imm32 (B8) or
 * push imm32 (68). Without ODIN_WATCH nothing is changed.
 */
extern "C" VOID WIN32API SetLastError(DWORD dwError);
extern "C" DWORD WIN32API GetLastError(void);

static ULONG ulWatchBase = 0, ulWatchEnd = 0;

static void __cdecl WatchHit735(ULONG *p)
{
    static int nHits = 0;
    ULONG  err = GetLastError();
    ULONG *s   = p + 9;             /* pushad (8), pushfd (1) */
    int    k, n;

    if(nHits < 20) {
        nHits++;
        OdinTrace("WATCH735", NULL, s[0], s[1]);
        OdinTrace("WATCH735-err", NULL, err, nHits);
        OdinTrace("WATCH735-ax-cx", NULL, p[7], p[6]);
        OdinTrace("WATCH735-dx-bx", NULL, p[5], p[4]);
        OdinTrace("WATCH735-si-di", NULL, p[1], p[0]);
        for(k = 2, n = 0; k < 160 && n < 16; k++) {
            if(s[k] >= ulWatchBase && s[k] < ulWatchEnd) {
                OdinTrace("WATCH735-st", NULL, s[k], k);
                n++;
            }
        }
    }
    SetLastError(err);
}

static void Watch735(ULONG base)
{
    const char *env = getenv("ODIN_WATCH");
    ULONG  addr, cb = 0x1000000, fl = 0;
    BYTE  *q, *c, *cave = NULL;
    volatile BYTE touch;
    unsigned char op;               /* BYTE is a signed char here (737) */

    if(!env || !*env) return;
    addr = strtoul(env, NULL, 16);
    if(addr < base || addr >= base + cb) return;
    q = (BYTE *)addr;

    fl = 0;
    cb = 0x1000;
    if(DosQueryMem((PVOID)(addr & ~0xFFFUL), &cb, &fl) != 0 || (fl & PAG_FREE)) {
        OdinTrace("WATCH735-badaddr", NULL, addr, fl);
        return;
    }
    touch = q[0];                   /* the loader reads pages on first access */
    touch = q[4];
    op = (unsigned char)q[0];
    if(!MemOk(q, 5) || (op != 0xA1 && op != 0xB8 && op != 0x68)) {
        OdinTrace("WATCH735-badcode", NULL, addr, op);
        return;
    }
    if(DosAllocMem((PPVOID)&cave, 4096, PAG_COMMIT | PAG_READ | PAG_WRITE | PAG_EXECUTE) != 0)
        return;

    c = cave;
    *c++ = 0x9C;                                          /* pushfd           */
    *c++ = 0x60;                                          /* pushad           */
    *c++ = 0x8B; *c++ = 0xC4;                             /* mov  eax,esp     */
    *c++ = 0xFC;                                          /* cld              */
    *c++ = 0x50;                                          /* push eax         */
    *c++ = 0xB8; Put32(c, (ULONG)WatchHit735); c += 4;    /* mov  eax,func    */
    *c++ = 0xFF; *c++ = 0xD0;                             /* call eax         */
    *c++ = 0x83; *c++ = 0xC4; *c++ = 0x04;                /* add  esp,4       */
    *c++ = 0x61;                                          /* popad            */
    *c++ = 0x9D;                                          /* popfd            */
    memcpy(c, q, 5); c += 5;                              /* the instruction  */
    *c++ = 0xE9; Put32(c, (addr + 5) - ((ULONG)c + 4));   /* jmp  back        */

    {
        ULONG page = addr & ~0xFFFUL;
        ULONG end  = (addr + 5 + 0xFFFUL) & ~0xFFFUL;
        if(DosSetMem((PVOID)page, end - page, PAG_READ | PAG_WRITE | PAG_EXECUTE) != 0) {
            OdinTrace("WATCH735-noaccess", NULL, addr, 0);
            return;
        }
    }
    ulWatchBase = base;
    ulWatchEnd  = base + 0x1000000;
    q[0] = 0xE9; Put32(q + 1, (ULONG)cave - (addr + 5));
    OdinTrace("WATCH735-set", NULL, addr, (ULONG)cave);
}

void GameFixApply(ULONG base, const char *pszModule)
{
    const char *name = pszModule, *p;

    if(pszModule == NULL || base == 0)
        return;
    for(p = pszModule; *p; p++)
        if(*p == '\\' || *p == '/' || *p == ':')
            name = p + 1;

    GameFixAffinity(name);
    Watch735(base);
    if(!stricmp(name, "RA95.EXE")) {
        FixRedAlert95Blit(base);
        FixRedAlert95(base);
    }
}
