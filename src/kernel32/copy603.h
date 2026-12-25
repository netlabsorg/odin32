/* Patch 603: plain copies in Supermium's software compositor (ODIN_COPYFAST=0: off).
 *
 * Measured (patch 602): the compositor thread spends nearly all of its time in seven small functions
 * of Skia's raster pipeline: seed, translate, gather, swap red/blue, clamp, swap red/blue, store.
 * For a plain shift that is a copy, eight pixels at a time, each one fetched on its own,
 * with an indirect call per step. Skia starts such a program through a pointer in its data
 * (start_pipeline of the 8 bit variant). Look at the program there: if it is exactly this one and
 * every pixel lies inside the source, copy the rows, otherwise call the original.
 *
 * program: pairs of (function, context). gather context: pixels, stride, width and height as float;
 * store context: pixels, stride; translate context: two floats. */
typedef void (* Start603)(ULONG x0, ULONG y0, ULONG x1, ULONG y1, ULONG *prog, void *patch, ULONG npatch, unsigned char *tail);
static ULONG    fSeed603, fTrans603, fGather603, fSwap603, fClamp603, fStore603, fRet603, base603;
static Start603 start603Orig;
static int      stat603 = 0;
static unsigned long long copied603 = 0;                /* pixels */
static ULONG    copies603 = 0;
struct Prog603 { ULONG n, calls, fn[14]; unsigned long long pix; };       /* ODIN_VIZSTAT=1: what else is run */
static Prog603  prog603[32];

/* The nearest pixel for x + 0.5 + t is x + floor(t + 0.5), the same for the whole row, unless t + 0.5 is
 * so close to a whole number that the rounding of the original decides; then it has to do it itself. */
static int shift603(const ULONG *p, int *out)
{
    float t, f;
    int   i;
    if((*p & 0x7FFFFFFF) > 0x47000000) return 0;                     /* 32768, also NaN and infinity */
    memcpy(&t, p, 4);
    f = t + 65536.5f;
    i = (int)f;
    f -= (float)i;
    if(f < 0.0625f || f > 0.9375f) return 0;
    *out = i - 65536;
    return 1;
}
static int copy603(ULONG x0, ULONG y0, ULONG x1, ULONG y1, const ULONG *p)
{
    static const ULONG none[2] = {0, 0};
    int   ix, iy, w, h, odd = 0;
    const ULONG *t = none, *g, *s;
    if(p[0] != fSeed603) return 0;
    p += 2;
    if(p[0] == fTrans603) { t = (const ULONG *)p[1]; p += 2; }
    if(p[0] != fGather603) return 0;
    g = (const ULONG *)p[1];
    p += 2;
    /* the values come from bytes: clamping to 255 does nothing, swapping twice neither */
    for(; p[0] == fSwap603 || p[0] == fClamp603; p += 2) if(p[0] == fSwap603) odd ^= 1;
    if(odd || p[0] != fStore603 || p[2] != fRet603) return 0;
    s = (const ULONG *)p[1];
    if(!shift603(t, &ix) || !shift603(t + 1, &iy)) return 0;
    {
        float fw, fh;
        if(g[2] < 0x3F800000 || g[2] > 0x47800000 || g[3] < 0x3F800000 || g[3] > 0x47800000) return 0;  /* 1..65536 */
        memcpy(&fw, g + 2, 4); memcpy(&fh, g + 3, 4);
        w = (int)fw; h = (int)fh;
    }
    if(x1 > 65536 || y1 > 65536 || x0 >= x1 || y0 >= y1) return 0;
    if((int)x0 + ix < 0 || (int)x1 + ix > w || (int)y0 + iy < 0 || (int)y1 + iy > h) return 0;
    {
        LONG         ss = (LONG)g[1], ds = (LONG)s[1];
        const ULONG *src = (const ULONG *)g[0] + ((LONG)y0 + iy) * ss + ((LONG)x0 + ix);
        ULONG       *dst = (ULONG *)s[0] + (LONG)y0 * ds + (LONG)x0;
        ULONG        n = (x1 - x0) * 4;
        for(ULONG y = y0; y < y1; y++, src += ss, dst += ds) memcpy(dst, src, n);
    }
    return 1;
}
static void note603(const ULONG *p, ULONG pix)
{
    ULONG n = 0;
    while(n < 14 && p[n * 2] && p[n * 2] != fRet603) n++;
    for(int i = 0; i < 32; i++) {
        Prog603 *q = &prog603[i];
        if(!q->calls) { for(ULONG k = 0; k < n; k++) q->fn[k] = p[k * 2]; q->n = n; }
        else {
            if(q->n != n) continue;
            ULONG k = 0;
            while(k < n && q->fn[k] == p[k * 2]) k++;
            if(k < n) continue;
        }
        q->calls++; q->pix += pix;
        return;
    }
}
extern "C" void OdinStart603(ULONG x0, ULONG y0, ULONG x1, ULONG y1, ULONG *prog, void *patch, ULONG npatch, unsigned char *tail)
{
    ULONG pix = x1 > x0 && y1 > y0 ? (x1 - x0) * (y1 - y0) : 0;
    if(pix && copy603(x0, y0, x1, y1, prog)) {
        if(tail && ((x1 - x0) & 7)) *tail = 0xFF;       /* as the original leaves it */
        if(stat603) { copied603 += pix; copies603++; }
        return;
    }
    if(stat603) note603(prog, pix);
    start603Orig(x0, y0, x1, y1, prog, patch, npatch, tail);
}
/* for ODINVIZ.LOG (run589.h) */
extern "C" Prog603 *OdinCopy603Stat(ULONG *base, ULONG *calls, unsigned long long *pix)
{
    if(!start603Orig || !stat603) return 0;
    *base = base603; *calls = copies603; *pix = copied603;
    return prog603;
}
static void copy603Install(ULONG base)
{
    static const unsigned char sigStart[16] = {0x55,0x89,0xe5,0x53,0x57,0x56,0x83,0xe4,0xf0,0x81,0xec,0x80,0x00,0x00,0x00,0x8b};
    const ULONG rvaPtr = 0xD223C88, rvaStart = 0x3F17CA0;
    const char *e = getenv("ODIN_COPYFAST"), *v = getenv("ODIN_VIZSTAT");
    volatile ULONG *ptr = (volatile ULONG *)(base + rvaPtr);
    ULONG page = (ULONG)ptr & ~0xFFFUL;
    DWORD old = 0, tmp = 0, cb = 0x1000, fl = 0;
    int   done = 0;
    if(e && *e == '0') return;
    if(*ptr != base + rvaStart || memcmp((void *)(base + rvaStart), sigStart, sizeof(sigStart))) {
        OdinEvent348("COPY603-OTHER", base, *ptr, 0);   /* a variant for another processor */
        return;
    }
    base603      = base;
    fSeed603     = base + 0x3F11CE0;
    fTrans603    = base + 0x3F15B60;
    fGather603   = base + 0x3F12B70;
    fSwap603     = base + 0x3EF9FB0;
    fClamp603    = base + 0x3F11750;
    fStore603    = base + 0x3F12A90;
    fRet603      = base + 0x3BDC710;
    start603Orig = (Start603)(base + rvaStart);
    stat603      = v && *v == '1';
    if(VirtualProtect((LPVOID)page, 0x1000, PAGE_READWRITE, &old)) {
        if(!OSLibDosQueryMem((LPVOID)page, &cb, &fl) && (fl & PAG_COMMIT) && (fl & PAG_WRITE)) {
            *ptr = (ULONG)OdinStart603;
            done = 1;
        }
        VirtualProtect((LPVOID)page, 0x1000, old, &tmp);
    }
    OdinEvent348("COPY603", base, done, (ULONG)ptr);
}
