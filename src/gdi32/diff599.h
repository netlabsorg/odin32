/* Patch 599: ODIN_BLTDIFF=1: bring only what has changed to the window.
 *
 * Chromium hands over one rectangle per picture that encloses everything that has changed. A
 * loading symbol in the tab and another one in the page are enough for the whole window (2 million
 * pixels, 9 ms in GpiDrawBits, up to 37 times a second while a page loads).
 * The buffer with the rows turned round still holds what was drawn last. Compare with it row by
 * row and draw only the bands that differ.
 *
 * For every row it is known which columns of the buffer are really on the screen (span). All of
 * that is forgotten when the window may have lost its contents: user32 counts WM_PAINT, moving,
 * sizing and showing of windows and closed popups (g_paintEpoch599). Only the thread that draws
 * the pictures compares; calls of other threads (restoring what a popup had covered) always draw.
 * Every 2 seconds a full picture is drawn anyway. */
#define DIFF599_BANDS 12
struct Diff599 { void *owner; HWND hwnd; int ox, oy, h; ULONG epoch, tid, same, full; short *span; };
struct Band599 { int x0, y0, x1, y1; };                 /* x1, y1 exclusive; rows of the buffer */
extern "C" VOID WIN32API Sleep(DWORD);
static Diff599      diff599[4];
static volatile LONG diff599Lock = 0;
static volatile ULONG diff599Want = 0, diff599Drawn = 0;
static ULONG held605 = 0, heldMs605 = 0;                /* hold605.h */
extern volatile ULONG *g_paintEpoch599;                 /* blit.cpp, points into user32 */
static int diff599On(void)
{
    static int on = -1;
    if(on < 0) { const char *e = getenv("ODIN_BLTDIFF"); on = (e && *e == '1'); }
    return on && g_paintEpoch599;
}
static void diff599Enter(void) { while(__sync_lock_test_and_set(&diff599Lock, 1)) Sleep(1); }
static void diff599Leave(void) { __sync_lock_release(&diff599Lock); }
static void diff599Clear(Diff599 *d) { memset(d->span, 0, d->h * 2 * sizeof(short)); }
/* the buffer is used for something else, or the bitmap goes away */
static void diff599Forget(void *owner, BOOL gone)
{
    diff599Enter();
    for(int i = 0; i < 4; i++) if(diff599[i].owner == owner) {
        if(gone) { free(diff599[i].span); memset(&diff599[i], 0, sizeof(diff599[i])); }
        else diff599Clear(&diff599[i]);
    }
    diff599Leave();
}
/* dst: turned buffer, src: first row that belongs to buffer row 0 (going up in memory backwards).
 * Copies what is new in [x0,x1) x [y0,y1) and returns the bands to draw, -1: not possible. */
static int diff599Copy(void *owner, HWND hwnd, int ox, int oy, char *dst, const char *src, int pitch, int h,
                       int x0, int y0, int x1, int y1, Band599 *band)
{
    Diff599 *d = NULL;
    int      n = 0, i;
    ULONG    epoch, tid = GetCurrentThreadId() & 0xFFFF, now = GetTickCount();
    BOOL     compare;

    if(h <= 0 || h > 16000 || x1 > 16000) return -1;
    diff599Enter();
    for(i = 0; i < 4 && !d; i++) if(diff599[i].owner == owner) d = &diff599[i];
    for(i = 0; i < 4 && !d; i++) if(!diff599[i].owner) {
        diff599[i].span = (short *)calloc(h, 2 * sizeof(short));
        if(!diff599[i].span) break;
        d = &diff599[i];
        d->owner = owner; d->h = h; d->hwnd = hwnd; d->ox = ox; d->oy = oy; d->tid = tid;
        d->epoch = *g_paintEpoch599; d->full = now;
    }
    if(!d || d->h != h) { diff599Leave(); return -1; }

    epoch = *g_paintEpoch599;
    if(d->hwnd != hwnd || d->ox != ox || d->oy != oy || d->epoch != epoch || now - d->full > 2000) {
        diff599Clear(d);
        d->hwnd = hwnd; d->ox = ox; d->oy = oy; d->epoch = epoch; d->full = now;
    }
    if(d->tid == tid) { if(d->same < 1000) d->same++; }
    else if(d->same > 4) d->same -= 4;                  /* a guest, not the drawing thread */
    else { d->tid = tid; d->same = 0; }
    compare = d->tid == tid && d->same >= 4;

    for(int y = y0; y < y1; y++) {
        const ULONG *s = (const ULONG *)(src - (size_t)y * pitch);
        ULONG       *t = (ULONG *)(dst + (size_t)y * pitch);
        short       *sp = &d->span[y * 2];
        int a = x0, b = x1;
        if(compare && sp[0] <= x0 && sp[1] >= x1) {
            while(a < b && s[a] == t[a]) a++;
            if(a == b) continue;
            while(s[b - 1] == t[b - 1]) b--;
        }
        else if(sp[1] > sp[0] && x0 <= sp[1] && x1 >= sp[0]) {
            if(x0 < sp[0]) sp[0] = (short)x0;
            if(x1 > sp[1]) sp[1] = (short)x1;
        }
        else { sp[0] = (short)x0; sp[1] = (short)x1; }
        memcpy(t + a, s + a, (b - a) * 4);
        Band599 *l = n ? &band[n - 1] : NULL;
        if(l && (y - l->y1 < 24 || n == DIFF599_BANDS)) {
            if(a < l->x0) l->x0 = a;
            if(b > l->x1) l->x1 = b;
            l->y1 = y + 1;
        }
        else { l = &band[n++]; l->x0 = a; l->x1 = b; l->y0 = y; l->y1 = y + 1; }
    }
    diff599Leave();
    diff599Want += (ULONG)(x1 - x0) * (y1 - y0);
    for(i = 0; i < n; i++) diff599Drawn += (ULONG)(band[i].x1 - band[i].x0) * (band[i].y1 - band[i].y0);
    return n;
}
