/* Patch 605 (with ODIN_BLTDIFF=1; ODIN_SLOWFRAME=0: off): fewer pictures while hardly anything changes.
 *
 * Measured (patch 604): YouTube's start page keeps Chromium drawing the whole window up to 59 times a
 * second for a small moving thing somewhere; 1 to 2 % of the pixels differ from picture to picture.
 * The drawing thread is busy 80 to 95 % of the time with that, while the page still loads.
 * Only here it is known that nothing much changes. So if several such pictures follow each other
 * quickly, let the thread sleep after the picture has been shown: at most 25 pictures a second for
 * very small changes, 30 for small ones. Chromium leaves out the pictures in between by itself.
 * Scrolling and videos change more and are not held; neither is a single picture after a pause.
 * The first picture of a bigger change can be late once, by 40 ms at most. */
static void hold605(void *owner, ULONG area, ULONG drawn)
{
    static int   on = -1, quiet = 0;
    static void *last = NULL;
    static ULONG freq = 0;                              /* ticks per ms */
    static unsigned long long prev = 0;
    DIBQWORD q;
    if(on < 0) { const char *e = getenv("ODIN_SLOWFRAME"); on = !(e && *e == '0'); }
    if(!on || area < 500000) return;
    if(!freq) {
        if(!QueryPerformanceFrequency(&q) || q.hi || q.lo < 1000) { on = 0; return; }
        freq = q.lo / 1000;
    }
    if(owner != last) { last = owner; quiet = 0; }
    if(drawn >= area / 100 * 6) quiet = 0;
    else if(quiet < 1000) quiet++;
    if(!QueryPerformanceCounter(&q)) return;
    unsigned long long now = ((unsigned long long)(ULONG)q.hi << 32) | q.lo;
    ULONG gap = drawn < area / 100 * 2 ? 40 : 33;
    if(quiet > 4 && now > prev) {
        unsigned long long ms = (now - prev) / freq;
        if(ms + 1 < gap) {
            Sleep(gap - (ULONG)ms);
            held605++; heldMs605 += gap - (ULONG)ms;
            if(QueryPerformanceCounter(&q)) now = ((unsigned long long)(ULONG)q.hi << 32) | q.lo;
        }
    }
    prev = now;
}
