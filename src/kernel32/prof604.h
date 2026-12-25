/* Patch 604/609 (only with ODIN_STKPROF=1): what are the threads of the browser busy with?
 *
 * The clock of patch 602 cost more than the small functions that it measured and so blamed them. Here
 * Chromium's check function (see guard602.h) only notes in the thread block where it was called from and the
 * frame pointer: six instructions. 30 times a second the sampler (run589.h) looks which threads compute
 * or wait for a processor and writes the chain of callers from there to ODINSTK.LOG.
 * No thread is stopped. 604 did this for two threads, 609 for all. */
extern "C" ULONG g_prof604Base;
ULONG g_prof604Base = 0;
extern "C" ULONG OdinProf609Offset(void);               /* wprocess.cpp */
extern "C" void OdinProf604(void)
{
    const ULONG rvaPtr = 0xD20C1D8, rvaNop = 0x3B74980;
    static volatile LONG once = 0;
    const char *e = getenv("ODIN_STKPROF");
    if(!e || *e != '1' || __sync_lock_test_and_set(&once, 1)) return;
    ULONG off = OdinProf609Offset(), base = (ULONG)GetModuleHandleA("chrome.dll");
    if(!off || !base || *(USHORT *)base != 0x5A4D) { OdinEvent348("PROF604-NO", base, off, 0); return; }
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + *(ULONG *)(base + 0x3C));
    if(nt->OptionalHeader.SizeOfImage != 0xDDD3000) return;
    volatile ULONG *ptr = (volatile ULONG *)(base + rvaPtr);
    if(*ptr != base + rvaNop || *(unsigned char *)(base + rvaNop) != 0xC2) { OdinEvent348("PROF604-OTHER", base, *ptr, 0); return; }
    unsigned char *m = (unsigned char *)VirtualAlloc(NULL, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if(!m) return;
    static const unsigned char code[] = {
        0x50,                           /*  0 push eax */
        0x8b,0x44,0x24,0x04,            /*  1 mov eax,[esp+4]: called from */
        0x64,0xa3,0,0,0,0,              /*  5 mov fs:[off],eax */
        0x64,0x89,0x2d,0,0,0,0,         /* 11 mov fs:[off+4],ebp */
        0x58,                           /* 18 pop eax */
        0xc3};                          /* 19 ret */
    memcpy(m, code, sizeof(code));
    *(ULONG *)(m + 7)  = off;
    *(ULONG *)(m + 14) = off + 4;
    DWORD old = 0, tmp = 0;
    ULONG page = (ULONG)ptr & ~0xFFFUL;
    if(!VirtualProtect((LPVOID)page, 0x1000, PAGE_READWRITE, &old)) return;
    g_prof604Base = base;
    *ptr = (ULONG)m;
    VirtualProtect((LPVOID)page, 0x1000, old, &tmp);
    OdinEvent348("PROF604", base, (ULONG)m, off);
}
