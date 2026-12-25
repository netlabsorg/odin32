/* Patch 611 (only with ODIN_APITIME=1): how long is Chromium in which function of kernel32?
 *
 * While the page is still white, the thread of the disk cache is the busiest one, and it is inside of system
 * calls. Here the entries of Chromium's import table for 26 functions lead through a clock; the
 * functions themselves stay as they are, and other modules are not affected.
 * Report: VZI lines of ODINVIZ.LOG (run589.h), per thread and function: calls, us, the longest one. */
#define API611_N   26
#define API611_TID 128
struct Api611 { volatile ULONG n, max; unsigned long long t; };
static Api611 api611[API611_TID][API611_N];
static void  *api611Orig[API611_N];
extern "C" const char *const g_api611Name[API611_N];
const char *const g_api611Name[API611_N] = {
    "CloseHandle",
    "CreateFileMappingW",
    "CreateFileW",
    "DeleteFileW",
    "FindFirstFileExW",
    "FlushFileBuffers",
    "FlushViewOfFile",
    "GetFileAttributesExW",
    "GetFileAttributesW",
    "GetFileInformationByHandle",
    "GetFileSizeEx",
    "GetFileType",
    "MapViewOfFile",
    "MoveFileExW",
    "ReadFile",
    "SetEndOfFile",
    "SetFileInformationByHandle",
    "SetFilePointerEx",
    "UnmapViewOfFile",
    "WriteFile",
    "VirtualAlloc",
    "VirtualFree",
    "VirtualProtect",
    "VirtualQuery",
    "CreateThread",
    "LoadLibraryExW",
};
static inline unsigned long long api611Tsc(void)
{
    ULONG lo, hi;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    return ((unsigned long long)hi << 32) | lo;
}
static void api611Add(int i, unsigned long long t0)
{
    unsigned long long d = api611Tsc() - t0;
    ULONG tid = OdinCurrentTid();
    if(tid >= API611_TID || d > 0x4000000000ULL) return;     /* also a clock that went back */
    Api611 *a = &api611[tid][i];
    a->n++; a->t += d;
    if((ULONG)(d >> 8) > a->max) a->max = (ULONG)(d >> 8);
}
static ULONG __stdcall api611_0(ULONG a)     /* CloseHandle */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG))api611Orig[0])(a);
    api611Add(0, t0);
    return r;
}
static ULONG __stdcall api611_1(ULONG a, ULONG b, ULONG c, ULONG d, ULONG e, ULONG f)     /* CreateFileMappingW */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG, ULONG, ULONG, ULONG, ULONG, ULONG))api611Orig[1])(a, b, c, d, e, f);
    api611Add(1, t0);
    return r;
}
static ULONG __stdcall api611_2(ULONG a, ULONG b, ULONG c, ULONG d, ULONG e, ULONG f, ULONG g)     /* CreateFileW */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG, ULONG, ULONG, ULONG, ULONG, ULONG, ULONG))api611Orig[2])(a, b, c, d, e, f, g);
    api611Add(2, t0);
    return r;
}
static ULONG __stdcall api611_3(ULONG a)     /* DeleteFileW */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG))api611Orig[3])(a);
    api611Add(3, t0);
    return r;
}
static ULONG __stdcall api611_4(ULONG a, ULONG b, ULONG c, ULONG d, ULONG e, ULONG f)     /* FindFirstFileExW */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG, ULONG, ULONG, ULONG, ULONG, ULONG))api611Orig[4])(a, b, c, d, e, f);
    api611Add(4, t0);
    return r;
}
static ULONG __stdcall api611_5(ULONG a)     /* FlushFileBuffers */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG))api611Orig[5])(a);
    api611Add(5, t0);
    return r;
}
static ULONG __stdcall api611_6(ULONG a, ULONG b)     /* FlushViewOfFile */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG, ULONG))api611Orig[6])(a, b);
    api611Add(6, t0);
    return r;
}
static ULONG __stdcall api611_7(ULONG a, ULONG b, ULONG c)     /* GetFileAttributesExW */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG, ULONG, ULONG))api611Orig[7])(a, b, c);
    api611Add(7, t0);
    return r;
}
static ULONG __stdcall api611_8(ULONG a)     /* GetFileAttributesW */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG))api611Orig[8])(a);
    api611Add(8, t0);
    return r;
}
static ULONG __stdcall api611_9(ULONG a, ULONG b)     /* GetFileInformationByHandle */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG, ULONG))api611Orig[9])(a, b);
    api611Add(9, t0);
    return r;
}
static ULONG __stdcall api611_10(ULONG a, ULONG b)     /* GetFileSizeEx */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG, ULONG))api611Orig[10])(a, b);
    api611Add(10, t0);
    return r;
}
static ULONG __stdcall api611_11(ULONG a)     /* GetFileType */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG))api611Orig[11])(a);
    api611Add(11, t0);
    return r;
}
static ULONG __stdcall api611_12(ULONG a, ULONG b, ULONG c, ULONG d, ULONG e)     /* MapViewOfFile */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG, ULONG, ULONG, ULONG, ULONG))api611Orig[12])(a, b, c, d, e);
    api611Add(12, t0);
    return r;
}
static ULONG __stdcall api611_13(ULONG a, ULONG b, ULONG c)     /* MoveFileExW */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG, ULONG, ULONG))api611Orig[13])(a, b, c);
    api611Add(13, t0);
    return r;
}
static ULONG __stdcall api611_14(ULONG a, ULONG b, ULONG c, ULONG d, ULONG e)     /* ReadFile */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG, ULONG, ULONG, ULONG, ULONG))api611Orig[14])(a, b, c, d, e);
    api611Add(14, t0);
    return r;
}
static ULONG __stdcall api611_15(ULONG a)     /* SetEndOfFile */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG))api611Orig[15])(a);
    api611Add(15, t0);
    return r;
}
static ULONG __stdcall api611_16(ULONG a, ULONG b, ULONG c, ULONG d)     /* SetFileInformationByHandle */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG, ULONG, ULONG, ULONG))api611Orig[16])(a, b, c, d);
    api611Add(16, t0);
    return r;
}
static ULONG __stdcall api611_17(ULONG a, ULONG b, ULONG c, ULONG d, ULONG e)     /* SetFilePointerEx */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG, ULONG, ULONG, ULONG, ULONG))api611Orig[17])(a, b, c, d, e);
    api611Add(17, t0);
    return r;
}
static ULONG __stdcall api611_18(ULONG a)     /* UnmapViewOfFile */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG))api611Orig[18])(a);
    api611Add(18, t0);
    return r;
}
static ULONG __stdcall api611_19(ULONG a, ULONG b, ULONG c, ULONG d, ULONG e)     /* WriteFile */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG, ULONG, ULONG, ULONG, ULONG))api611Orig[19])(a, b, c, d, e);
    api611Add(19, t0);
    return r;
}
static ULONG __stdcall api611_20(ULONG a, ULONG b, ULONG c, ULONG d)     /* VirtualAlloc */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG, ULONG, ULONG, ULONG))api611Orig[20])(a, b, c, d);
    api611Add(20, t0);
    return r;
}
static ULONG __stdcall api611_21(ULONG a, ULONG b, ULONG c)     /* VirtualFree */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG, ULONG, ULONG))api611Orig[21])(a, b, c);
    api611Add(21, t0);
    return r;
}
static ULONG __stdcall api611_22(ULONG a, ULONG b, ULONG c, ULONG d)     /* VirtualProtect */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG, ULONG, ULONG, ULONG))api611Orig[22])(a, b, c, d);
    api611Add(22, t0);
    return r;
}
static ULONG __stdcall api611_23(ULONG a, ULONG b, ULONG c)     /* VirtualQuery */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG, ULONG, ULONG))api611Orig[23])(a, b, c);
    api611Add(23, t0);
    return r;
}
static ULONG __stdcall api611_24(ULONG a, ULONG b, ULONG c, ULONG d, ULONG e, ULONG f)     /* CreateThread */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG, ULONG, ULONG, ULONG, ULONG, ULONG))api611Orig[24])(a, b, c, d, e, f);
    api611Add(24, t0);
    return r;
}
static ULONG __stdcall api611_25(ULONG a, ULONG b, ULONG c)     /* LoadLibraryExW */
{
    unsigned long long t0 = api611Tsc();
    ULONG r = ((ULONG (__stdcall *)(ULONG, ULONG, ULONG))api611Orig[25])(a, b, c);
    api611Add(25, t0);
    return r;
}
static const struct { ULONG rva; void *fn; } api611Tab[API611_N] = {
    {0xD212180, (void *)api611_0},
    {0xD2121A8, (void *)api611_1},
    {0xD2121AC, (void *)api611_2},
    {0xD2121F4, (void *)api611_3},
    {0xD21223C, (void *)api611_4},
    {0xD21226C, (void *)api611_5},
    {0xD212270, (void *)api611_6},
    {0xD21230C, (void *)api611_7},
    {0xD212310, (void *)api611_8},
    {0xD212314, (void *)api611_9},
    {0xD212320, (void *)api611_10},
    {0xD212328, (void *)api611_11},
    {0xD212550, (void *)api611_12},
    {0xD212560, (void *)api611_13},
    {0xD2125D0, (void *)api611_14},
    {0xD212628, (void *)api611_15},
    {0xD212644, (void *)api611_16},
    {0xD21264C, (void *)api611_17},
    {0xD2126DC, (void *)api611_18},
    {0xD212740, (void *)api611_19},
    {0xD2126F4, (void *)api611_20},
    {0xD2126FC, (void *)api611_21},
    {0xD212708, (void *)api611_22},
    {0xD212710, (void *)api611_23},
    {0xD2121D8, (void *)api611_24},
    {0xD212528, (void *)api611_25},
};
/* since the last call: one thread and function; FALSE at the end */
extern "C" int OdinApi611Get(ULONG tid, int i, ULONG *n, ULONG *max, unsigned long long *t)
{
    static ULONG n0[API611_TID][API611_N];
    static unsigned long long t0[API611_TID][API611_N];
    if(tid >= API611_TID || i >= API611_N || !api611Orig[0]) return 0;
    Api611 *a = &api611[tid][i];
    ULONG cn = a->n; unsigned long long ct = a->t;
    *n = cn - n0[tid][i]; *t = ct - t0[tid][i]; *max = a->max;
    n0[tid][i] = cn; t0[tid][i] = ct; a->max = 0;
    return 1;
}
extern "C" void OdinApi611(void)
{
    static volatile LONG once = 0;
    const char *e = getenv("ODIN_APITIME");
    if(!e || *e != '1' || __sync_lock_test_and_set(&once, 1)) return;
    ULONG base = (ULONG)GetModuleHandleA("chrome.dll");
    if(!base || *(USHORT *)base != 0x5A4D) return;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + *(ULONG *)(base + 0x3C));
    if(nt->OptionalHeader.SizeOfImage != 0xDDD3000) return;
    DWORD old = 0, tmp = 0;
    ULONG page = (base + 0xD212180) & ~0xFFFUL;
    int   i;
    for(i = 0; i < API611_N; i++) {             /* all of them must lead to a place outside of Chromium */
        ULONG p = *(ULONG *)(base + api611Tab[i].rva);
        if(p < 0x10000 || p - base < 0xDDD3000) { OdinEvent348("API611-OTHER", base, i, p); return; }
        api611Orig[i] = (void *)p;
    }
    if(!VirtualProtect((LPVOID)page, 0x1000, PAGE_READWRITE, &old)) { api611Orig[0] = 0; return; }
    for(i = 0; i < API611_N; i++) *(volatile ULONG *)(base + api611Tab[i].rva) = (ULONG)api611Tab[i].fn;
    VirtualProtect((LPVOID)page, 0x1000, old, &tmp);
    OdinEvent348("API611", base, API611_N, 0);
}
