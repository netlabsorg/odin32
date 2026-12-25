/* Patch 591 (only with ODIN_VIZSTAT=1): what does it cost to bring Chromium's pictures to the
 * window? Z:\ODINBLT.LOG, every 5 s and per thread, only 32 bit blits to a window:
 * n: blits, kpix: 1000 pixels, big: blits of more than 300000 pixels,
 * us in the preparation, in the copy that turns the rows round, in GpiDrawBits; the longest one. */
extern "C" HANDLE WIN32API CreateFileA(const char *, DWORD, DWORD, void *, DWORD, DWORD, HANDLE);
extern "C" DWORD  WIN32API SetFilePointer(HANDLE, LONG, LONG *, DWORD);
extern "C" BOOL   WIN32API WriteFile(HANDLE, const void *, DWORD, DWORD *, void *);
struct Blt591 { ULONG tid, t0, n, pix, big, prep, flip, draw, most; };
static Blt591 blt591[16];
static int blt591On(void)
{
    static int on = -1;
    if(on < 0) { const char *e = getenv("ODIN_VIZSTAT"); on = (e && *e == '1'); }
    return on;
}
static ULONG blt591Num(char *b, ULONG n, const char *name, ULONG v)
{
    char d[12]; int k = 0;
    while(*name) b[n++] = *name++;
    b[n++] = ' ';
    do { d[k++] = (char)('0' + v % 10); v /= 10; } while(v);
    while(k) b[n++] = d[--k];
    b[n++] = ' ';
    return n;
}
static void blt591Note(ULONG pixels, ULONG t0, ULONG t1, ULONG t2, ULONG t3)
{
    Blt591 *s = NULL;
    ULONG tid = GetCurrentThreadId() & 0xFFFF, now = GetTickCount(), i;
    for(i = 0; i < 16; i++) {                   /* only the thread itself writes its line */
        if(blt591[i].tid == tid) { s = &blt591[i]; break; }
        if(!blt591[i].tid && __sync_bool_compare_and_swap(&blt591[i].tid, 0, tid)) {
            s = &blt591[i]; s->t0 = now; break;
        }
    }
    if(!s) return;
    s->n++; s->pix += pixels; if(pixels > 300000) s->big++;
    s->prep += t1 - t0; s->flip += t2 - t1; s->draw += t3 - t2;
    if(t3 - t0 > s->most) s->most = t3 - t0;
    if(now - s->t0 < 5000) return;
    char b[320]; ULONG n = 0; DWORD wr = 0; HANDLE hf;
    n = blt591Num(b, n, "BLT tick", now);  n = blt591Num(b, n, "wall", now - s->t0);
    n = blt591Num(b, n, "tid", tid);       n = blt591Num(b, n, "n", s->n);
    n = blt591Num(b, n, "kpix", s->pix / 1000); n = blt591Num(b, n, "big", s->big);
    n = blt591Num(b, n, "prep", s->prep);  n = blt591Num(b, n, "flip", s->flip);
    n = blt591Num(b, n, "draw", s->draw);  n = blt591Num(b, n, "most", s->most);
    /* 599: 1000 pixels that Chromium wanted, that were drawn; losses of the window contents so far */
    n = blt591Num(b, n, "want", diff599Want / 1000);  n = blt591Num(b, n, "drawn", diff599Drawn / 1000);
    n = blt591Num(b, n, "epoch", g_paintEpoch599 ? *g_paintEpoch599 : 0);
    n = blt591Num(b, n, "held", held605);  n = blt591Num(b, n, "heldms", heldMs605);    /* 605 */
    held605 = heldMs605 = 0;
    diff599Want = diff599Drawn = 0;
    b[n++] = 13; b[n++] = 10;
    s->t0 = now; s->n = s->pix = s->big = s->prep = s->flip = s->draw = s->most = 0;
    hf = CreateFileA("C:\\VAR\\TEMP\\ODINBLT.LOG", 0x40000000 /*GENERIC_WRITE*/, 3 /*share*/, NULL, 4 /*OPEN_ALWAYS*/, 0x80, 0);
    if(hf == (HANDLE)-1) return;
    SetFilePointer(hf, 0, NULL, 2 /*FILE_END*/);
    WriteFile(hf, b, n, &wr, NULL);
    CloseHandle(hf);
}

/* Patch 592: PIC lines in Z:\ODINPIC.LOG: a blit of more than 100000 pixels after which at least
 * 8 % of the drawn area looks different: time (QueryPerformanceCounter ms, as in ODINNAV.LOG and
 * the netlog), per cent changed, position and size. A grid of points of the picture is compared. */
static void pic592Note(const char *bits, ULONG pitch, int bw, int bh, int topdown, int x, int y, int w, int h, ULONG ms)
{
    static ULONG grid[64][96];
    static volatile LONG busy = 0;
    static char  b[4096];
    static ULONG n = 0, lastFlush = 0;
    ULONG seen = 0, diff = 0;
    if(bw < 200 || bh < 200 || (ULONG)w * h < 100000) return;
    if(__sync_lock_test_and_set(&busy, 1)) return;
    for(int gy = 0; gy < 64; gy++) {
        int py = (int)(((long long)gy * 2 + 1) * bh / 128);
        if(py < y || py >= y + h) continue;
        const ULONG *row = (const ULONG *)(bits + (size_t)(topdown ? py : bh - 1 - py) * pitch);
        for(int gx = 0; gx < 96; gx++) {
            int px = (int)(((long long)gx * 2 + 1) * bw / 192);
            if(px < x || px >= x + w) continue;
            ULONG v = row[px] & 0xFFFFFF;
            seen++;
            if(v != grid[gy][gx]) { grid[gy][gx] = v; diff++; }
        }
    }
    if(seen && diff * 100 >= seen * 8) {
        n = blt591Num(b, n, "PIC", ms); n = blt591Num(b, n, "pct", diff * 100 / seen);
        n = blt591Num(b, n, "x", x); n = blt591Num(b, n, "y", y);
        n = blt591Num(b, n, "w", w); n = blt591Num(b, n, "h", h);
        b[n++] = 13; b[n++] = 10;
    }
    if(n > sizeof(b) - 200 || (n && ms - lastFlush > 1000)) {
        DWORD wr = 0;
        HANDLE hf = CreateFileA("C:\\VAR\\TEMP\\ODINPIC.LOG", 0x40000000, 3, NULL, 4, 0x80, 0);
        if(hf != (HANDLE)-1) {
            SetFilePointer(hf, 0, NULL, 2);
            WriteFile(hf, b, n, &wr, NULL);
            CloseHandle(hf);
        }
        n = 0; lastFlush = ms;
    }
    __sync_lock_release(&busy);
}
