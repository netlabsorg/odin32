/*
 * Patch 540: Mojo pipes in shared memory (ODIN_XPROC=1).  Included by oslibdos.cpp.
 *
 * OS/2 cannot give an open pipe to a process that is already running; Chromium
 * does that all the time.  Such a pipe is a named shared memory block with one
 * ring buffer per direction, so any process can open either end by name.
 * End 0 is the server (CreateNamedPipe), end 1 the client (CreateFile);
 * end n reads ring n and writes ring 1-n.  An end is gone when no living
 * process holds it any more; its data can still be read then.
 *
 * Handles look like 0x58gggsss (generation, slot) - never an OS/2 file handle.
 */
#include "oslibmem.h"

#define XP_RING     0x20000UL
#define XP_MASK     (XP_RING-1)
#define XP_SIZE     (0x1000UL + 2*XP_RING)
#define XP_HOLDERS  12
#define XP_SLOTS    512
#define XP_IS(h)    (((h) & 0xFF000000UL) == 0x58000000UL)
#define XP_TICK     250

typedef struct {
    volatile ULONG lock;
    volatile ULONG opened[2];
    struct { volatile ULONG head, tail; } ring[2];      /* written, read (running counters) */
    struct { volatile ULONG pid, count; } holder[2][XP_HOLDERS];
} XpHdr;

typedef struct {
    XpHdr *hdr;
    HEV    data[2];         /* something to read in ring n (or a change) */
    HEV    space[2];        /* ring n is no longer full */
    ULONG  refs;
    char   name[24];
} XpPipe;

static struct { XpPipe *p; int end; ULONG id; } xpSlot[XP_SLOTS];
static volatile int   xpLock;
static volatile ULONG xpGen;

static void xpEnter() { while(__sync_lock_test_and_set(&xpLock, 1)) DosSleep(1); }
static void xpLeave() { __sync_lock_release(&xpLock); }

static void xpHdrEnter(XpHdr *h)
{
    /* a process that died in here must not stop the others */
    for(int i = 0; __sync_lock_test_and_set(&h->lock, 1) && i < 2000; i++) DosSleep(1);
}
static void xpHdrLeave(XpHdr *h) { __sync_lock_release(&h->lock); }

static ULONG xpPid()
{
    PTIB ptib; PPIB ppib;
    DosGetInfoBlocks(&ptib, &ppib);
    return ppib->pib_ulpid;
}

static BOOL xpHold(XpHdr *h, int end, int delta)
{
    ULONG pid = xpPid();
    int   i, pass, slot = -1;

    xpHdrEnter(h);
    for(pass = 0; pass < 2 && slot < 0; pass++) {
        for(i = 0; i < XP_HOLDERS; i++)
            if(h->holder[end][i].count && h->holder[end][i].pid == pid) slot = i;
        for(i = 0; slot < 0 && delta > 0 && i < XP_HOLDERS; i++)
            if(!h->holder[end][i].count) slot = i;
        for(i = 0; slot < 0 && delta > 0 && i < XP_HOLDERS; i++)
            if(DosVerifyPidTid(h->holder[end][i].pid, 1)) h->holder[end][i].count = 0;
    }
    if(slot >= 0) {
        h->holder[end][slot].pid = pid;
        h->holder[end][slot].count += delta;
        if(delta > 0) h->opened[end] = 1;
    }
    xpHdrLeave(h);
    return slot >= 0;
}

/* 1: end was there and nobody holds it now */
static int xpGone(XpHdr *h, int end, BOOL verify)
{
    if(!h->opened[end]) return 0;
    for(int i = 0; i < XP_HOLDERS; i++)
        if(h->holder[end][i].count &&
           (!verify || DosVerifyPidTid(h->holder[end][i].pid, 1) == 0)) return 0;
    return 1;
}

static BOOL xpSem(const char *name, int n, HEV *phev)
{
    char s[48];
    HEV  hev = 0;
    sprintf(s, "\\SEM32\\%s_%d", name, n);
    APIRET rc = DosCreateEventSem((PSZ)s, &hev, 0, FALSE);
    if(rc) { hev = 0; rc = DosOpenEventSem((PSZ)s, &hev); }
    *phev = hev;
    return rc == 0;
}

/* caller holds xpLock */
static void xpDrop(XpPipe *p)
{
    if(--p->refs) return;
    for(int i = 0; i < 2; i++) {
        if(p->data[i])  DosCloseEventSem(p->data[i]);
        if(p->space[i]) DosCloseEventSem(p->space[i]);
    }
    if(p->hdr) OSLibDosFreeMem(p->hdr);
    free(p);
}

/* caller holds xpLock; the pipe gets one more reference and a handle */
static ULONG xpNewSlot(XpPipe *p, int end)
{
    for(int i = 1; i < XP_SLOTS; i++) {
        if(xpSlot[i].p) continue;
        if(!xpHold(p->hdr, end, 1)) return 0;
        p->refs++;
        xpSlot[i].p   = p;
        xpSlot[i].end = end;
        xpSlot[i].id  = 0x58000000UL | ((++xpGen & 0xFFF) << 9) | i;
        return xpSlot[i].id;
    }
    return 0;
}

/* handle -> pipe; keeps the pipe alive until xpPut */
static XpPipe *xpGet(ULONG h, int *end)
{
    XpPipe *p = NULL;
    int     i = h & (XP_SLOTS-1);
    xpEnter();
    if(XP_IS(h) && xpSlot[i].p && xpSlot[i].id == h) {
        p = xpSlot[i].p;
        if(end) *end = xpSlot[i].end;
        p->refs++;
    }
    xpLeave();
    return p;
}
static void xpPut(XpPipe *p) { xpEnter(); xpDrop(p); xpLeave(); }
static BOOL xpValid(ULONG h)
{
    int i = h & (XP_SLOTS-1);
    return xpSlot[i].p && xpSlot[i].id == h;
}

/* open one end of the pipe with this internal name; 0 = failed */
extern "C" ULONG OdinXpOpenEnd540(const char *name, int end, BOOL create)
{
    XpPipe *p = NULL;
    LPVOID  mem = NULL;
    ULONG   id = 0;

    xpEnter();
    for(int i = 1; i < XP_SLOTS && !p; i++)
        if(xpSlot[i].p && !strcmp(xpSlot[i].p->name, name)) p = xpSlot[i].p;
    if(p) p->refs++;
    else if((p = (XpPipe *)calloc(1, sizeof(XpPipe))) != NULL) {
        APIRET rc;
        p->refs = 1;
        strncpy(p->name, name, sizeof(p->name)-1);
        if(create) {
            rc = OSLibDosAllocSharedMem(&mem, XP_SIZE, 0x413, (LPSTR)name);
            if(rc) rc = OSLibDosAllocSharedMem(&mem, XP_SIZE, 0x013, (LPSTR)name);
        }
        else rc = OSLibDosGetNamedSharedMem(&mem, (LPSTR)name);
        if(rc) mem = NULL;
        p->hdr = (XpHdr *)mem;
        if(!mem || !xpSem(name, 0, &p->data[0]) || !xpSem(name, 1, &p->data[1]) ||
           !xpSem(name, 2, &p->space[0]) || !xpSem(name, 3, &p->space[1])) {
            xpDrop(p);
            p = NULL;
        }
    }
    if(p) {
        id = xpNewSlot(p, end);
        xpDrop(p);
    }
    xpLeave();
    return id;
}

/* the internal name of a Windows pipe name: same name, same result everywhere */
static void xpName(const char *winname, char *out)
{
    ULONG a = 2166136261UL, b = 5381;
    for(; *winname; winname++) {
        UCHAR c = (UCHAR)*winname;
        if(c >= 'A' && c <= 'Z') c += 32;
        a = (a ^ c) * 16777619UL;
        b = b * 33 + c;
    }
    sprintf(out, "ODINP_%08X%08X", (unsigned)a, (unsigned)b);
}

extern "C" ULONG OdinXpCreate540(const char *winname)
{
    char name[32];
    xpName(winname, name);
    ULONG h = OdinXpOpenEnd540(name, 0, TRUE);
    if(!h) SetLastError(ERROR_NOT_ENOUGH_MEMORY_W);
    return h;
}

extern "C" ULONG OdinXpClient540(const char *winname)
{
    char name[32];
    int  end;
    xpName(winname, name);
    ULONG h = OdinXpOpenEnd540(name, 1, FALSE);
    if(!h) SetLastError(ERROR_FILE_NOT_FOUND_W);
    return h;
}

/* what somebody else needs to open the same end; 0 = not such a handle */
extern "C" int OdinXpInfo540(ULONG h, char *name, ULONG *end)
{
    int     e;
    XpPipe *p = xpGet(h, &e);
    if(!p) return 0;
    strcpy(name, p->name);
    *end = e;
    xpPut(p);
    return 1;
}

static void xpWakeAll(XpPipe *p)
{
    for(int i = 0; i < 2; i++) {
        DosPostEventSem(p->data[i]);
        DosPostEventSem(p->space[i]);
    }
}

extern "C" void OdinXpWake540(ULONG h)
{
    XpPipe *p = xpGet(h, NULL);
    if(p) { xpWakeAll(p); xpPut(p); }
}

static BOOL xpClose(ULONG h)
{
    int     end;
    XpPipe *p = xpGet(h, &end);
    if(!p) { SetLastError(ERROR_INVALID_HANDLE_W); return FALSE; }
    xpEnter();
    int i = h & (XP_SLOTS-1);
    if(xpSlot[i].p == p && xpSlot[i].id == h) {
        xpSlot[i].p = NULL;
        xpHold(p->hdr, end, -1);
        xpDrop(p);
    }
    xpLeave();
    xpWakeAll(p);
    xpPut(p);
    SetLastError(0);
    return TRUE;
}

static ULONG xpDup(ULONG h)
{
    ULONG   id = 0;
    int     end;
    XpPipe *p = xpGet(h, &end);
    if(!p) return 0;
    xpEnter();
    id = xpNewSlot(p, end);
    xpDrop(p);
    xpLeave();
    return id;
}

/* state as DosPeekNPipe has it: 2 listening, 3 connected, 4 closing */
static ULONG xpAvail(ULONG h, ULONG *avail, ULONG *state)
{
    int     end;
    XpPipe *p = xpGet(h, &end);
    *avail = 0; *state = 1;
    if(!p) return ERROR_INVALID_HANDLE_W;
    int gone = xpGone(p->hdr, 1-end, FALSE);
    __sync_synchronize();
    *avail = p->hdr->ring[end].head - p->hdr->ring[end].tail;
    *state = !p->hdr->opened[1-end] ? 2 : gone ? 4 : 3;
    xpPut(p);
    return 0;
}

/* 1 data is there, 0 nothing yet after ms, -1 other end or handle gone */
extern "C" int OdinXpWait540(ULONG h, ULONG ms)
{
    int     end, r = 0;
    ULONG   n;
    XpPipe *p = xpGet(h, &end);
    if(!p) return -1;
    XpHdr *hdr = p->hdr;
    for(int pass = 0; pass < 2; pass++) {
        if(!pass) DosResetEventSem(p->data[end], &n);
        int gone = xpGone(hdr, 1-end, pass);
        __sync_synchronize();                   /* data written before the close counts */
        if(hdr->ring[end].head != hdr->ring[end].tail) { r = 1; break; }
        if(gone || !xpValid(h)) { r = -1; break; }
        if(!pass) DosWaitEventSem(p->data[end], ms);
    }
    xpPut(p);
    return r;
}

static BOOL xpRead(ULONG h, LPVOID buffer, ULONG size, ULONG *done)
{
    int r;
    *done = 0;
    while((r = OdinXpWait540(h, XP_TICK)) == 0) ;
    int     end;
    XpPipe *p = r > 0 ? xpGet(h, &end) : NULL;
    if(!p) { SetLastError(ERROR_BROKEN_PIPE_W); return FALSE; }

    volatile ULONG *head = &p->hdr->ring[end].head, *tail = &p->hdr->ring[end].tail;
    UCHAR *base = (UCHAR *)p->hdr + 0x1000 + end*XP_RING;
    ULONG  t = *tail, n = *head - t;
    __sync_synchronize();
    if(n > size) n = size;
    ULONG first = XP_RING - (t & XP_MASK);
    if(first > n) first = n;
    memcpy(buffer, base + (t & XP_MASK), first);
    memcpy((UCHAR *)buffer + first, base, n - first);
    __sync_synchronize();
    *tail = t + n;
    __sync_synchronize();
    *done = n;
    /* the writer waits only on a full ring; it may have filled up meanwhile */
    if(*head - t == XP_RING) DosPostEventSem(p->space[end]);
    xpPut(p);
    SetLastError(0);
    return TRUE;
}

static BOOL xpWrite(ULONG h, const void *buffer, ULONG size, ULONG *done)
{
    int     end;
    BOOL    verify = FALSE;
    XpPipe *p = xpGet(h, &end);
    *done = 0;
    if(!p) { SetLastError(ERROR_INVALID_HANDLE_W); return FALSE; }

    int    r = 1-end;
    volatile ULONG *head = &p->hdr->ring[r].head, *tail = &p->hdr->ring[r].tail;
    UCHAR *base = (UCHAR *)p->hdr + 0x1000 + r*XP_RING;
    while(*done < size) {
        if(xpGone(p->hdr, r, verify) || !xpValid(h)) {
            xpPut(p);
            SetLastError(ERROR_BROKEN_PIPE_W);
            return FALSE;
        }
        verify = FALSE;
        ULONG w = *head, n = XP_RING - (w - *tail);
        if(!n) {
            ULONG c;
            DosResetEventSem(p->space[r], &c);
            __sync_synchronize();
            if(w - *tail == XP_RING)
                verify = DosWaitEventSem(p->space[r], XP_TICK) != 0;
            continue;
        }
        if(n > size - *done) n = size - *done;
        ULONG first = XP_RING - (w & XP_MASK);
        if(first > n) first = n;
        memcpy(base + (w & XP_MASK), (const UCHAR *)buffer + *done, first);
        memcpy(base, (const UCHAR *)buffer + *done + first, n - first);
        __sync_synchronize();
        *head = w + n;
        *done += n;
        DosPostEventSem(p->data[r]);
    }
    xpPut(p);
    SetLastError(0);
    return TRUE;
}
