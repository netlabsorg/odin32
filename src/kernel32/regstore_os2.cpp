/*
 * Odin32 eigene Registry: OS/2-Anbindung fuer regstore.h.
 *
 * Datei: <Bootlaufwerk>:\OS2\SYSTEM\ODINREG.DAT (oder ODIN_REGSTORE_FILE).
 * Prozessuebergreifende Sperre: DosSetFileLocks auf Byte 0x7FFFFFF0 (hinter
 * dem Dateiende), prozessintern: rekursiver Mutex.  Nur OS/2-Aufrufe, wie
 * hangdump.cpp.  Die Windows-Seite (registry.cpp) ruft nur die Rs*-Funktionen.
 */
#define INCL_DOSPROCESS
#define INCL_DOSSEMAPHORES
#define INCL_DOSFILEMGR
#define INCL_DOSERRORS
#define INCL_DOSMISC
#include <os2wrap.h>
#include <os2sel.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

/* 487: ODIN_REGHIGH=1 takes the memory of the registry store (every key, value and name of ODINREG.DAT,
 * about 100 MB with the Office registrations) from high memory. With the C runtime's malloc it
 * grew below 512 MB and took the space of the shared arena that aliases need there. */
#define RSH_CLASSES 4097                 /* 548: 16 byte steps up to 64 KB (was 64: most names and values are
                                          * short, that wasted half of the memory), bigger: DosAllocMem */
#define RSH_CHUNK   (8UL * 1024 * 1024)
#define RSH_BIG     0x42494721UL
#define RSH_SMALL   0x534D4C21UL
#ifndef OBJ_ANY
#define OBJ_ANY 0x00000400
#endif
struct rsh_hdr { ULONG size; ULONG tag; };
static volatile int rsh_lock = 0;
static int   rsh_on = -1;
static char *rsh_cur = 0, *rsh_end = 0;
static void *rsh_free[RSH_CLASSES];

static void *rsh_raw(ULONG n)
{
    void *p = 0;
    ULONG fl = PAG_READ | PAG_WRITE | PAG_COMMIT;
    if (DosAllocMem(&p, n, fl | OBJ_ANY) == 0) return p;
    p = 0;
    if (DosAllocMem(&p, n, fl) == 0) return p;
    return 0;
}
static void rsh_enter(void) { for (int i = 0; __sync_lock_test_and_set(&rsh_lock, 1); i++) DosSleep(i < 4 ? 0 : 1); }     /* 558 */
static void rsh_leave(void) { __sync_lock_release(&rsh_lock); }
static int rsh_enabled(void)
{
    if (rsh_on < 0) { const char *e = getenv("ODIN_REGHIGH"); rsh_on = (e && e[0] == '1') ? 1 : 0; }
    return rsh_on;
}
static void *rs_hmalloc(size_t n)
{
    ULONG need, cls;
    rsh_hdr *h = 0;
    if (!rsh_enabled()) return malloc(n);
    need = (ULONG)n + sizeof(rsh_hdr);
    if (need < (ULONG)n) return 0;
    cls = (need + 15) / 16;
    if (cls >= RSH_CLASSES) {
        ULONG tot = (need + 0xFFF) & ~0xFFFUL;
        h = (rsh_hdr *)rsh_raw(tot);
        if (!h) return 0;
        h->size = tot; h->tag = RSH_BIG;
        return h + 1;
    }
    rsh_enter();
    if (rsh_free[cls]) {
        h = (rsh_hdr *)((char *)rsh_free[cls] - sizeof(rsh_hdr));
        rsh_free[cls] = *(void **)(h + 1);
    } else {
        ULONG blk = cls * 16;
        if (!rsh_cur || (ULONG)(rsh_end - rsh_cur) < blk) {
            char *c = (char *)rsh_raw(RSH_CHUNK);
            if (!c) { rsh_leave(); return 0; }
            rsh_cur = c; rsh_end = c + RSH_CHUNK;
        }
        h = (rsh_hdr *)rsh_cur;
        rsh_cur += blk;
        h->size = blk; h->tag = RSH_SMALL;
    }
    rsh_leave();
    return h + 1;
}
static void rs_hfree(void *p)
{
    rsh_hdr *h;
    if (!p) return;
    if (!rsh_enabled()) { free(p); return; }
    h = (rsh_hdr *)p - 1;
    if (h->tag == RSH_BIG) { DosFreeMem(h); return; }
    if (h->tag != RSH_SMALL) return;               /* not ours: leave it */
    rsh_enter();
    *(void **)p = rsh_free[h->size / 16];
    rsh_free[h->size / 16] = p;
    rsh_leave();
}
static void *rs_hcalloc(size_t a, size_t b)
{
    size_t n = a * b;
    void *p;
    if (!rsh_enabled()) return calloc(a, b);
    if (a && n / a != b) return 0;
    p = rs_hmalloc(n);
    if (p) memset(p, 0, n);
    return p;
}
static void *rs_hrealloc(void *p, size_t n)
{
    rsh_hdr *h;
    ULONG have;
    void *q;
    if (!rsh_enabled()) return realloc(p, n);
    if (!p) return rs_hmalloc(n);
    h = (rsh_hdr *)p - 1;
    have = h->size - sizeof(rsh_hdr);
    if (n <= have) return p;
    q = rs_hmalloc(n);
    if (!q) return 0;
    memcpy(q, p, have);
    rs_hfree(p);
    return q;
}
#define RS_MALLOC  rs_hmalloc
#define RS_CALLOC  rs_hcalloc
#define RS_REALLOC rs_hrealloc
#define RS_FREE    rs_hfree

#include "regstore.h"

static HFILE g_hf = 0;
static HMTX  g_hmtx = 0;
static volatile int g_state = 0;        /* 0 neu, 1 Start laeuft, 2 bereit, 3 aus (Fehler) */

static void io_mutex_enter(void *)
{
    DosRequestMutexSem(g_hmtx, SEM_INDEFINITE_WAIT);
}

static void io_mutex_leave(void *)
{
    DosReleaseMutexSem(g_hmtx);
}

static int io_file_lock(void *)
{
    FILELOCK none = { 0, 0 };
    FILELOCK lck  = { 0x7FFFFFF0, 1 };
    return DosSetFileLocks(g_hf, &none, &lck, SEM_INDEFINITE_WAIT, 0) ? 1 : 0;
}

static void io_file_unlock(void *)
{
    FILELOCK none = { 0, 0 };
    FILELOCK unl  = { 0x7FFFFFF0, 1 };
    DosSetFileLocks(g_hf, &unl, &none, 0, 0);
}

static int io_fsize(void *, rs_u32 *size)
{
    ULONG n = 0;
    if (DosSetFilePtr(g_hf, 0, FILE_END, &n)) return 1;
    *size = (rs_u32)n;
    return 0;
}

static ULONG g_rdms548 = 0;
static ULONG ms548(void) { ULONG t = 0; DosQuerySysInfo(QSV_MS_COUNT, QSV_MS_COUNT, &t, sizeof(t)); return t; }

static int io_fread(void *, rs_u32 off, void *buf, rs_u32 len)
{
    ULONG n = 0, got = 0, t0 = ms548();
    if (DosSetFilePtr(g_hf, (LONG)off, FILE_BEGIN, &n)) return 1;
    while (got < len) {
        ULONG r = 0;
        if (DosRead(g_hf, (PVOID)((char *)buf + got), len - got, &r) || r == 0) return 1;
        got += r;
    }
    g_rdms548 += ms548() - t0;
    return 0;
}

static int io_fwrite(void *, rs_u32 off, const void *buf, rs_u32 len)
{
    ULONG n = 0, put = 0;
    if (DosSetFilePtr(g_hf, (LONG)off, FILE_BEGIN, &n)) return 1;
    while (put < len) {
        ULONG w = 0;
        if (DosWrite(g_hf, (PVOID)((char *)buf + put), len - put, &w) || w == 0) return 1;
        put += w;
    }
    return 0;
}

static int io_ftrunc(void *, rs_u32 size)
{
    return DosSetFileSize(g_hf, size) ? 1 : 0;
}

static rs_io g_io = { 0, io_mutex_enter, io_mutex_leave, io_file_lock, io_file_unlock,
                      io_fsize, io_fread, io_fwrite, io_ftrunc };

/* Dateiname: ODIN_REGSTORE_FILE oder <Boot>:\OS2\SYSTEM\ODINREG.DAT */
static void StorePath(char *out, int max)
{
    const char *e = getenv("ODIN_REGSTORE_FILE");
    ULONG boot = 3;
    if (e && *e) {
        strncpy(out, e, max - 1);
        out[max - 1] = 0;
        return;
    }
    DosQuerySysInfo(QSV_BOOT_DRIVE, QSV_BOOT_DRIVE, &boot, sizeof(boot));
    if (boot < 1 || boot > 26) boot = 3;
    sprintf(out, "%c:\\OS2\\SYSTEM\\ODINREG.DAT", (char)('A' + boot - 1));
}

/* 552: ODINREG.DAT is a journal that only ever grew (72 MB for 12 MB of registry). If much of
 * it is outdated and no other process has it open, write a new one and swap the files; the old
 * one stays as ODINREG.BAK. The named semaphore keeps other processes from opening the file
 * while it is being swapped (they would find none and import the old registry again).
 * ODIN_REGCOMPACT=0 switches it off. */
static HMTX g_swap552 = 0;

static int swap_enter(void)
{
    for (int i = 0; i < 5; i++) {
        APIRET rc = 0;
        if (!g_swap552) {
            rc = DosCreateMutexSem((PSZ)"\\SEM32\\ODINREG.SWP", &g_swap552, 0, FALSE);
            if (rc) { g_swap552 = 0; rc = DosOpenMutexSem((PSZ)"\\SEM32\\ODINREG.SWP", &g_swap552); }
            if (rc) { g_swap552 = 0; DosSleep(20); continue; }
        }
        rc = DosRequestMutexSem(g_swap552, 30000);
        if (rc == 0) return 1;
        DosCloseMutexSem(g_swap552);            /* owner died: the semaphore is unusable */
        g_swap552 = 0;
    }
    return 0;
}

static void swap_leave(void)
{
    if (g_swap552) { DosReleaseMutexSem(g_swap552); DosCloseMutexSem(g_swap552); g_swap552 = 0; }
}

static void other_name(char *out, const char *path, const char *ext)
{
    char *p;
    strcpy(out, path);
    p = strrchr(out, '.');
    if (p && !strchr(p, '\\')) *p = 0;
    strcat(out, ext);
}

static int file_size(const char *path, ULONG *size)
{
    HFILE hf = 0;
    ULONG act = 0, n = 0;
    int rc;
    if (DosOpen((PSZ)path, &hf, &act, 0, 0, OPEN_ACTION_OPEN_IF_EXISTS | OPEN_ACTION_FAIL_IF_NEW,
                OPEN_ACCESS_READONLY | OPEN_SHARE_DENYNONE | OPEN_FLAGS_NOINHERIT, NULL)) return 0;
    rc = DosSetFilePtr(hf, 0, FILE_END, &n) == 0;
    DosClose(hf);
    *size = n;
    return rc;
}

static int open_store(const char *path, ULONG share, ULONG action)
{
    ULONG act = 0;
    g_hf = 0;
    if (DosOpen((PSZ)path, &g_hf, &act, 0, FILE_NORMAL, OPEN_ACTION_OPEN_IF_EXISTS | action,
                OPEN_ACCESS_READWRITE | share | OPEN_FLAGS_NOINHERIT, NULL)) { g_hf = 0; return 0; }
    return 1;
}

/* 1 = go on with g_hf, 0 = the store could not be opened again */
static int compact552(const char *path, char *note)
{
    char  fnew[280], fbak[280];
    const char *e = getenv("ODIN_REGCOMPACT");
    ULONG size = 0, act = 0, n = 0, put = 0, t0 = ms548();
    rs_u32 live;
    rs_u8 *buf = 0;
    HFILE hf = 0;
    int   ok = 0;

    if ((e && *e == '0') || rs_g.pos < 2 * 1024 * 1024) return 1;
    live = rs_snapshot(0);
    if (!live || rs_g.pos / 3 < live / 2) return 1;         /* less than a third outdated */
    if (!swap_enter()) return 1;
    other_name(fnew, path, ".NEW");
    other_name(fbak, path, ".BAK");
    DosClose(g_hf);
    if (open_store(path, OPEN_SHARE_DENYREADWRITE, OPEN_ACTION_FAIL_IF_NEW)) {
        /* nobody else has it: take over what was written last, then write the new file */
        if (rs_sync() == RS_OK && io_fsize(0, (rs_u32 *)&size) == 0 && size == rs_g.pos &&
            (live = rs_snapshot(0)) != 0 && (buf = (rs_u8 *)RS_MALLOC(live)) != 0 &&
            rs_snapshot(buf) == live) {
            DosDelete((PSZ)fnew);
            if (DosOpen((PSZ)fnew, &hf, &act, live, FILE_NORMAL, OPEN_ACTION_REPLACE_IF_EXISTS | OPEN_ACTION_CREATE_IF_NEW,
                        OPEN_ACCESS_READWRITE | OPEN_SHARE_DENYREADWRITE | OPEN_FLAGS_NOINHERIT, NULL) == 0) {
                while (put < live) {
                    ULONG c = live - put > 0x100000 ? 0x100000 : live - put;
                    n = 0;
                    if (DosWrite(hf, buf + put, c, &n) || !n) break;
                    put += n;
                }
                ok = put == live && DosResetBuffer(hf) == 0;
                /* read it back before the old file is moved away */
                if (ok && DosSetFilePtr(hf, 0, FILE_BEGIN, &n) == 0) {
                    static UCHAR chk[4096];
                    for (put = 0; ok && put < live; put += n) {
                        n = 0;
                        if (DosRead(hf, chk, sizeof(chk), &n) || !n || put + n > live || memcmp(chk, buf + put, n)) ok = 0;
                    }
                } else ok = 0;
                if (DosClose(hf)) ok = 0;
            }
        }
        if (buf) RS_FREE(buf);
        DosClose(g_hf);
        if (ok && file_size(path, &n) && n == size) {
            DosDelete((PSZ)fbak);
            if (DosMove((PSZ)path, (PSZ)fbak) == 0) {
                if (DosMove((PSZ)fnew, (PSZ)path) == 0) {
                    sprintf(note, "REG552 %lu -> %lu bytes in %lu ms\r\n", (unsigned long)size, (unsigned long)live,
                            (unsigned long)(ms548() - t0));
                    rs_g.pos = live;
                }
                else DosMove((PSZ)fbak, (PSZ)path);
            }
        }
        else ok = 0;
        DosDelete((PSZ)fnew);
    }
    ok = open_store(path, OPEN_SHARE_DENYNONE, OPEN_ACTION_FAIL_IF_NEW);
    swap_leave();
    return ok;
}

extern "C" {

/* Meldet, wie der Start ausging:
 *   0 = Store nicht verfuegbar (Aufrufer bleibt bei Open32)
 *   1 = bereit
 *   2 = bereit, aber leer: der Aufrufer importiert die alte Registry und ruft
 *       danach RsStoreImportDone().  Die Sperre bleibt bis dahin gehalten.
 * Mehrere Threads: nur der erste startet, die anderen warten. */
int RsStoreBegin(void)
{
    for (;;) {
        int s;
        DosEnterCritSec();
        s = g_state;
        if (s == 0) g_state = 1;
        DosExitCritSec();
        if (s == 2) return 1;
        if (s == 3) return 0;
        if (s == 1) { DosSleep(20); continue; }
        break;
    }
    {
        char path[260], fnew[280], note[120];
        ULONG n552 = 0;
        int rc, swp;
        note[0] = 0;
        StorePath(path, sizeof(path));
        if (DosCreateMutexSem(NULL, &g_hmtx, 0, FALSE)) { g_state = 3; return 0; }
        swp = swap_enter();
        other_name(fnew, path, ".NEW");
        if (swp && !file_size(path, &n552) && file_size(fnew, &n552) && n552 >= 16)
            DosMove((PSZ)fnew, (PSZ)path);          /* 552: stopped between the two renames */
        rc = open_store(path, OPEN_SHARE_DENYNONE, OPEN_ACTION_CREATE_IF_NEW);
        if (swp) swap_leave();
        if (!rc) { g_state = 3; return 0; }
        ULONG t548 = ms548();
        rc = rs_init(&g_io);
        t548 = ms548() - t548;
        n552 = rs_g.pos;
        if (rc == RS_OK && !rs_is_fresh() && !compact552(path, note)) { g_state = 3; return 0; }
        {   /* 548: ODIN_TIME543=1 - size of the registry file and the time to load it */
            const char *e = getenv("ODIN_TIME543");
            if (e && *e == '1') {
                char  line[400];
                HFILE hf = 0;
                ULONG a = 0, w = 0;
                sprintf(line, "REG548 file %lu bytes load %lu ms (reading %lu ms) highmem %d\r\n",
                        (unsigned long)n552, (unsigned long)t548, (unsigned long)g_rdms548, rsh_enabled());
                strcat(line, note);
                if (DosOpen((PSZ)"C:\\VAR\\TEMP\\ODINTIME.LOG", &hf, &a, 0, 0, 0x11, 0x41, NULL) == 0) {
                    DosSetFilePtr(hf, 0, FILE_END, &w);
                    DosWrite(hf, line, strlen(line), &w);
                    DosClose(hf);
                }
            }
        }
        if (rc != RS_OK) { g_state = 3; return 0; }
        if (rs_is_fresh()) return 2;        /* g_state bleibt 1 bis RsStoreImportDone */
        g_state = 2;
        return 1;
    }
}

int RsStoreImportDone(int ok)
{
    int rc = RS_OK;
    if (ok) rc = rs_import_done();
    else { /* Import misslungen: Kopf bleibt "unfertig", naechster Start versucht es neu */
        rs_g.fresh = 0;
        rs_leave();
    }
    g_state = (ok && rc == RS_OK) ? 2 : 3;
    return g_state == 2;
}

int RsOpenKey(unsigned long h, const char *sub, unsigned long *out)
{
    rs_u32 o = 0; int rc = rs_open((rs_u32)h, sub, &o);
    if (!rc) *out = o;
    return rc;
}

int RsCreateKey(unsigned long h, const char *sub, const char *cls, unsigned long *out, unsigned long *disp)
{
    rs_u32 o = 0, d = 0; int rc = rs_create((rs_u32)h, sub, cls, &o, &d);
    if (!rc) { *out = o; if (disp) *disp = d; }
    return rc;
}

int RsCloseKey(unsigned long h) { return rs_close((rs_u32)h); }

int RsSetValue(unsigned long h, const char *name, unsigned long type, const unsigned char *data, unsigned long len)
{
    return rs_setvalue((rs_u32)h, name, (rs_u32)type, data, (rs_u32)len);
}

int RsQueryValue(unsigned long h, const char *name, unsigned long *type, unsigned char *data, unsigned long *len)
{
    rs_u32 t = 0, l = len ? (rs_u32)*len : 0; int rc;
    rc = rs_queryvalue((rs_u32)h, name, &t, data, len ? &l : 0);
    if (type && (rc == RS_OK || rc == RS_E_MOREDATA)) *type = t;
    if (len && (rc == RS_OK || rc == RS_E_MOREDATA)) *len = l;
    return rc;
}

int RsDeleteValue(unsigned long h, const char *name) { return rs_deletevalue((rs_u32)h, name); }

int RsDeleteKey(unsigned long h, const char *sub) { return rs_deletekey((rs_u32)h, sub); }

int RsEnumKey(unsigned long h, unsigned long idx, char *name, unsigned long bufsize, unsigned long *outlen,
              char *cls, unsigned long clssize, unsigned long *clslen)
{
    rs_u32 n = 0, cn = 0; int rc;
    rc = rs_enumkey((rs_u32)h, (rs_u32)idx, name, (rs_u32)bufsize, &n, cls, (rs_u32)clssize, &cn);
    if (outlen) *outlen = n;
    if (clslen) *clslen = cn;
    return rc;
}

int RsEnumValue(unsigned long h, unsigned long idx, char *name, unsigned long namesize, unsigned long *namelen,
                unsigned long *type, unsigned char *data, unsigned long *datalen)
{
    rs_u32 nl = 0, t = 0, dl = datalen ? (rs_u32)*datalen : 0; int rc;
    rc = rs_enumvalue((rs_u32)h, (rs_u32)idx, name, (rs_u32)namesize, &nl, &t, data, datalen ? &dl : 0);
    if (namelen) *namelen = nl;
    if (type) *type = t;
    if (datalen) *datalen = dl;
    return rc;
}

int RsQueryInfo(unsigned long h, unsigned long *nsub, unsigned long *maxsub, unsigned long *maxcls,
                unsigned long *nval, unsigned long *maxvname, unsigned long *maxvdata)
{
    rs_u32 a = 0, b = 0, c = 0, d = 0, e = 0, f = 0; int rc;
    rc = rs_queryinfo((rs_u32)h, &a, &b, &c, &d, &e, &f);
    if (rc) return rc;
    if (nsub) *nsub = a; if (maxsub) *maxsub = b; if (maxcls) *maxcls = c;
    if (nval) *nval = d; if (maxvname) *maxvname = e; if (maxvdata) *maxvdata = f;
    return 0;
}

} /* extern "C" */
