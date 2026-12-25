/*
 * gpcore699.cpp - a small real GDI+ (patch 699), included by gdiplus.cpp
 *
 * SWT (Eclipse) draws everything with smooth edges, gradients and transparency through swt-gdip-win32-*.dll,
 * e.g. the tabs of its views. This file does what SWT needs: paths, clipping, transforms, solid, gradient, texture
 * and hatch brushes, pens, images and text. Curves are filled by an own scan converter with 8 lines per
 * pixel; everything ends up in the HDC with ordinary GDI calls.
 *
 * Only programs that come through swt-gdip get it (see GdiplusStartup). For all others GDI+ stays "not
 * implemented" as before, they have their own way without it.
 */

typedef float REAL;
typedef struct { REAL X, Y; } GPF;
typedef struct { INT X, Y; } GPI;
typedef struct { REAL X, Y, W, H; } GRF;
typedef struct { INT X, Y, W, H; } GRI;

#define GP_OK           0
#define GP_ERROR        1
#define GP_INVALID      2
#define GP_NOMEM        3

static int gpOn = 0;                    /* started by SWT */
#define GP_ENTER()      if(!gpOn) return GP_NOTIMPLEMENTED

/* ---- small helpers, no C library needed ------------------------------------------------------- */
static void *gpNew(DWORD n)     { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n ? n : 1); }
static void  gpDel(void *p)     { if(p) HeapFree(GetProcessHeap(), 0, p); }
static void  gpCpy(void *d, const void *s, DWORD n) { BYTE *a = (BYTE *)d; const BYTE *b = (const BYTE *)s; while(n--) *a++ = *b++; }
static void  gpZero(void *d, DWORD n) { DWORD *a = (DWORD *)d; DWORD k = n / 4; while(k--) *a++ = 0; BYTE *b = (BYTE *)a; n &= 3; while(n--) *b++ = 0; }
static double gpSqrt(double x)  { double r; __asm__ __volatile__("fsqrt" : "=t"(r) : "0"(x)); return r; }
static double gpSin(double x)   { double r; __asm__ __volatile__("fsin" : "=t"(r) : "0"(x)); return r; }
static double gpCos(double x)   { double r; __asm__ __volatile__("fcos" : "=t"(r) : "0"(x)); return r; }
static double gpAtan2(double y, double x) { double r; __asm__ __volatile__("fpatan" : "=t"(r) : "0"(x), "u"(y) : "st(1)"); return r; }
static double gpTan(double x)   { return gpSin(x) / gpCos(x); }
static double gpAbs(double x)   { return x < 0 ? -x : x; }
static int gpFloor(double x)
{
    if(x > 1000000000.0) x = 1000000000.0;
    if(!(x > -1000000000.0)) x = -1000000000.0;
    int i = (int)x;
    return (i > x) ? i - 1 : i;
}
static int gpCeil(double x)     { return -gpFloor(-x); }
static int gpRound(double x)    { return gpFloor(x + 0.5); }
static int gpMin(int a, int b)  { return a < b ? a : b; }
static int gpMax(int a, int b)  { return a > b ? a : b; }
#define GP_PI 3.14159265358979323846

/* ---- objects ---------------------------------------------------------------------------------- */
typedef struct { REAL m[6]; } GMX;

typedef struct {
    GPF  *pt;
    BYTE *ty;
    int   n, max, fill;                 /* fill: 0 alternate, 1 winding */
    BOOL  open;                         /* the next line joins the last point */
} GPATH;

typedef struct {
    int    w, h, format;
    DWORD *px;
    BOOL   own;
} GBMP;

typedef struct { BOOL useMatrix; REAL cm[5][5]; int wrap; } GATTR;

#define BR_SOLID    0
#define BR_HATCH    1
#define BR_TEXTURE  2
#define BR_LINEAR   4
typedef struct {
    int    type;
    DWORD  color, color2;
    int    wrap;                        /* 0 tile, 1 flip x, 2 flip y, 3 flip xy, 4 clamp */
    GMX    mx;
    GPF    p1, p2;
    int    nStops;
    DWORD *stopColor;
    REAL  *stopPos;
    GBMP  *bmp;                         /* own copy */
} GBRUSH;

typedef struct {
    GBRUSH *brush;
    REAL    width, miter, dashOffset;
    int     join, cap1, cap2, dashCap, dash, nDash;
    REAL   *pattern;
} GPEN;

typedef struct { HRGN h; BOOL infinite; } GRGN;

typedef struct { WCHAR name[32]; } GFAM;
typedef struct { LOGFONTW lf; REAL size; int unit, style; HFONT hf; } GFONT;
typedef struct { DWORD flags; int hotkey; int align, lineAlign, trimming; } GFMT;

typedef struct tagGSTATE {
    GMX   world;
    HRGN  clip;                         /* pixels of the target, 0: none */
    int   smooth, offset, interp, hint, compMode;
    DWORD id;
    struct tagGSTATE *next;
} GSTATE;

typedef struct {
    HDC     hdc;
    GBMP   *bmp;
    GSTATE  s;
    GSTATE *stack;
    DWORD   nextId;
} GGFX;

/* ---- matrices (row vectors: a * b does a first) ------------------------------------------------- */
static GMX mxMake(REAL a, REAL b, REAL c, REAL d, REAL e, REAL f)
{ GMX r; r.m[0] = a; r.m[1] = b; r.m[2] = c; r.m[3] = d; r.m[4] = e; r.m[5] = f; return r; }
static GMX mxId()                       { return mxMake(1, 0, 0, 1, 0, 0); }
static GMX mxMul(const GMX &a, const GMX &b)
{
    return mxMake(a.m[0] * b.m[0] + a.m[1] * b.m[2],          a.m[0] * b.m[1] + a.m[1] * b.m[3],
                  a.m[2] * b.m[0] + a.m[3] * b.m[2],          a.m[2] * b.m[1] + a.m[3] * b.m[3],
                  a.m[4] * b.m[0] + a.m[5] * b.m[2] + b.m[4], a.m[4] * b.m[1] + a.m[5] * b.m[3] + b.m[5]);
}
static BOOL mxInv(GMX &a)
{
    double det = (double)a.m[0] * a.m[3] - (double)a.m[1] * a.m[2];
    if(gpAbs(det) < 1e-12) return FALSE;
    GMX r = mxMake((REAL)(a.m[3] / det), (REAL)(-a.m[1] / det), (REAL)(-a.m[2] / det), (REAL)(a.m[0] / det), 0, 0);
    r.m[4] = -(a.m[4] * r.m[0] + a.m[5] * r.m[2]);
    r.m[5] = -(a.m[4] * r.m[1] + a.m[5] * r.m[3]);
    a = r;
    return TRUE;
}
static void mxPut(GMX *m, const GMX &t, int order) { *m = order ? mxMul(*m, t) : mxMul(t, *m); }
static GPF  mxPt(const GMX &m, double x, double y)
{ GPF p; p.X = (REAL)(x * m.m[0] + y * m.m[2] + m.m[4]); p.Y = (REAL)(x * m.m[1] + y * m.m[3] + m.m[5]); return p; }
static BOOL mxOnlyMoves(const GMX &m)
{ return gpAbs(m.m[0] - 1) < 1e-4 && gpAbs(m.m[3] - 1) < 1e-4 && gpAbs(m.m[1]) < 1e-4 && gpAbs(m.m[2]) < 1e-4; }
static double mxScaleOf(const GMX &m)   { return gpSqrt(gpAbs((double)m.m[0] * m.m[3] - (double)m.m[1] * m.m[2])); }

/* ---- paths ------------------------------------------------------------------------------------ */
static BOOL paAdd(GPATH *p, REAL x, REAL y, int type)
{
    if(p->n == p->max) {
        int   m = p->max ? p->max * 2 : 32;
        GPF  *a = (GPF *)gpNew(m * sizeof(GPF));
        BYTE *b = (BYTE *)gpNew(m);
        if(!a || !b) { gpDel(a); gpDel(b); return FALSE; }
        gpCpy(a, p->pt, p->n * sizeof(GPF)); gpCpy(b, p->ty, p->n);
        gpDel(p->pt); gpDel(p->ty);
        p->pt = a; p->ty = b; p->max = m;
    }
    p->pt[p->n].X = x; p->pt[p->n].Y = y; p->ty[p->n] = (BYTE)type;
    p->n++;
    return TRUE;
}
static void paFree(GPATH *p)            { gpDel(p->pt); gpDel(p->ty); p->pt = NULL; p->ty = NULL; p->n = p->max = 0; }
/* first point of a new piece: joined with a line if the figure is open */
static void paBegin(GPATH *p, REAL x, REAL y)
{
    if(p->open && p->n) {
        if(p->pt[p->n - 1].X != x || p->pt[p->n - 1].Y != y) paAdd(p, x, y, 1);
    }
    else paAdd(p, x, y, 0);
    p->open = TRUE;
}
static void paClose(GPATH *p)           { if(p->n) p->ty[p->n - 1] |= 0x80; p->open = FALSE; }
static void paRect(GPATH *p, REAL x, REAL y, REAL w, REAL h)
{ paAdd(p, x, y, 0); paAdd(p, x + w, y, 1); paAdd(p, x + w, y + h, 1); paAdd(p, x, y + h, 1); paClose(p); }
/* angle of the ellipse for an angle as seen (GDI+ measures on the real shape) */
static double paAngle(double deg, double rx, double ry)
{
    double a = deg * GP_PI / 180.0, full = gpFloor(deg / 360.0) * 2 * GP_PI, t;
    if(rx == ry || rx <= 0 || ry <= 0) return a;
    t = gpAtan2(gpSin(a) * rx, gpCos(a) * ry);
    if(t < 0) t += 2 * GP_PI;
    if(t > 2 * GP_PI - 1e-9 && a - full < 0.1) t = 0;
    return t + full;
}
static void paArc(GPATH *p, REAL x, REAL y, REAL w, REAL h, REAL start, REAL sweep, BOOL begin)
{
    double rx = w / 2, ry = h / 2, cx = x + rx, cy = y + ry, a0, a1, da, k;
    int    i, n;
    if(sweep > 360) sweep = 360;
    if(sweep < -360) sweep = -360;
    a0 = paAngle(start, rx, ry);
    a1 = (gpAbs(sweep) >= 360) ? a0 + (sweep > 0 ? 2 : -2) * GP_PI : paAngle(start + sweep, rx, ry);
    n = gpCeil(gpAbs(a1 - a0) / (GP_PI / 2) - 1e-6);
    if(n < 1) n = 1;
    da = (a1 - a0) / n;
    k = 4.0 / 3.0 * gpTan(da / 4);
    if(begin) paBegin(p, (REAL)(cx + rx * gpCos(a0)), (REAL)(cy + ry * gpSin(a0)));
    for(i = 0; i < n; i++) {
        double b0 = a0 + i * da, b1 = b0 + da;
        double c0 = gpCos(b0), s0 = gpSin(b0), c1 = gpCos(b1), s1 = gpSin(b1);
        paAdd(p, (REAL)(cx + rx * (c0 - k * s0)), (REAL)(cy + ry * (s0 + k * c0)), 3);
        paAdd(p, (REAL)(cx + rx * (c1 + k * s1)), (REAL)(cy + ry * (s1 - k * c1)), 3);
        paAdd(p, (REAL)(cx + rx * c1), (REAL)(cy + ry * s1), 3);
    }
}
static void paEllipse(GPATH *p, REAL x, REAL y, REAL w, REAL h)
{ p->open = FALSE; paArc(p, x, y, w, h, 0, 360, TRUE); paClose(p); }
static void paPie(GPATH *p, REAL x, REAL y, REAL w, REAL h, REAL a, REAL s)
{ p->open = FALSE; paBegin(p, x + w / 2, y + h / 2); paArc(p, x, y, w, h, a, s, TRUE); paClose(p); }

/* a copy with lines only, transformed */
static void paFlatten(const GPATH *s, const GMX &m, GPATH *d)
{
    int i, k;
    gpZero(d, sizeof(*d));
    d->fill = s->fill;
    for(i = 0; i < s->n; i++) {
        GPF p = mxPt(m, s->pt[i].X, s->pt[i].Y);
        if((s->ty[i] & 7) == 3 && i > 0 && i + 2 < s->n) {
            GPF a = mxPt(m, s->pt[i - 1].X, s->pt[i - 1].Y), c = mxPt(m, s->pt[i + 1].X, s->pt[i + 1].Y),
                e = mxPt(m, s->pt[i + 2].X, s->pt[i + 2].Y);
            double len = gpAbs(p.X - a.X) + gpAbs(p.Y - a.Y) + gpAbs(c.X - p.X) + gpAbs(c.Y - p.Y) + gpAbs(e.X - c.X) + gpAbs(e.Y - c.Y);
            int    n = gpMin(64, gpMax(4, (int)(gpSqrt(len) * 1.5) + 1));
            for(k = 1; k <= n; k++) {
                double t = (double)k / n, u = 1 - t;
                double b0 = u * u * u, b1 = 3 * u * u * t, b2 = 3 * u * t * t, b3 = t * t * t;
                paAdd(d, (REAL)(b0 * a.X + b1 * p.X + b2 * c.X + b3 * e.X), (REAL)(b0 * a.Y + b1 * p.Y + b2 * c.Y + b3 * e.Y),
                      (k == n) ? (1 | (s->ty[i + 2] & 0x80)) : 1);
            }
            i += 2;
        }
        else paAdd(d, p.X, p.Y, ((s->ty[i] & 7) ? 1 : 0) | (s->ty[i] & 0x80));
    }
}

/* ---- scan conversion --------------------------------------------------------------------------- */
typedef struct { REAL x0, y0, x1, y1; int dir; } GEDGE;       /* y0 < y1 */
typedef struct { GEDGE *e; int n, max; } GEDGES;

static void edAdd(GEDGES *l, REAL xa, REAL ya, REAL xb, REAL yb)
{
    GEDGE *e;
    if(ya == yb) return;
    if(l->n == l->max) {
        int m = l->max ? l->max * 2 : 64;
        e = (GEDGE *)gpNew(m * sizeof(GEDGE));
        if(!e) return;
        gpCpy(e, l->e, l->n * sizeof(GEDGE));
        gpDel(l->e);
        l->e = e; l->max = m;
    }
    e = &l->e[l->n++];
    if(ya < yb) { e->x0 = xa; e->y0 = ya; e->x1 = xb; e->y1 = yb; e->dir = 1; }
    else        { e->x0 = xb; e->y0 = yb; e->x1 = xa; e->y1 = ya; e->dir = -1; }
}
static void edFromFlat(GEDGES *l, const GPATH *f)
{
    int i, start = 0;
    for(i = 0; i < f->n; i++) {
        if((f->ty[i] & 7) == 0) start = i;
        else edAdd(l, f->pt[i - 1].X, f->pt[i - 1].Y, f->pt[i].X, f->pt[i].Y);
        if(i + 1 == f->n || (f->ty[i + 1] & 7) == 0)        /* filled figures are always closed */
            if(i > start) edAdd(l, f->pt[i].X, f->pt[i].Y, f->pt[start].X, f->pt[start].Y);
    }
}
static void edSort(GEDGES *l)
{
    int gap, i, j;
    for(gap = l->n / 2; gap > 0; gap /= 2)
        for(i = gap; i < l->n; i++) {
            GEDGE t = l->e[i];
            for(j = i; j >= gap && l->e[j - gap].y0 > t.y0; j -= gap) l->e[j] = l->e[j - gap];
            l->e[j] = t;
        }
}
static BOOL edBounds(const GEDGES *l, RECT *r)
{
    REAL x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    int  i;
    if(!l->n) return FALSE;
    for(i = 0; i < l->n; i++) {
        const GEDGE *e = &l->e[i];
        if(e->x0 < x0) x0 = e->x0;
        if(e->x1 < x0) x0 = e->x1;
        if(e->x0 > x1) x1 = e->x0;
        if(e->x1 > x1) x1 = e->x1;
        if(e->y0 < y0) y0 = e->y0;
        if(e->y1 > y1) y1 = e->y1;
    }
    r->left = gpFloor(x0); r->top = gpFloor(y0); r->right = gpCeil(x1); r->bottom = gpCeil(y1);
    return TRUE;
}
/* mask: one byte per pixel, 0..255 */
static void edMask(GEDGES *l, int winding, BOOL aa, const RECT *rc, BYTE *mask)
{
    int    w = rc->right - rc->left, h = rc->bottom - rc->top, row, s, i, k, first = 0, subs = aa ? 8 : 1;
    double *xs = (double *)gpNew((l->n + 1) * sizeof(double));
    int    *ds = (int *)gpNew((l->n + 1) * sizeof(int));
    int    *acc = (int *)gpNew((w + 2) * sizeof(int));

    if(!xs || !ds || !acc) { gpDel(xs); gpDel(ds); gpDel(acc); return; }
    edSort(l);
    for(row = 0; row < h; row++) {
        BYTE *m = mask + row * w;
        BOOL  any = FALSE;
        for(s = 0; s < subs; s++) {
            double y = rc->top + row + (s + 0.5) / subs;
            int    n = 0, wind = 0;
            while(first < l->n && l->e[first].y1 <= rc->top + row) first++;
            for(i = first; i < l->n; i++) {
                const GEDGE *e = &l->e[i];
                double x;
                if(e->y0 > y) break;
                if(e->y1 <= y) continue;
                x = e->x0 + (y - e->y0) * (e->x1 - e->x0) / (e->y1 - e->y0) - rc->left;
                for(k = n; k > 0 && xs[k - 1] > x; k--) { xs[k] = xs[k - 1]; ds[k] = ds[k - 1]; }
                xs[k] = x; ds[k] = e->dir; n++;
            }
            for(i = 0; i + 1 < n; i++) {
                double a, b;
                wind += ds[i];
                if(winding ? (wind == 0) : !((i + 1) & 1)) continue;
                a = xs[i]; b = xs[i + 1];
                if(a < 0) a = 0;
                if(b > w) b = w;
                if(b <= a) continue;
                any = TRUE;
                if(!aa) {
                    int ia = gpCeil(a - 0.5), ib = gpCeil(b - 0.5);
                    for(; ia < ib; ia++) acc[ia] = 2048;
                }
                else {
                    int ia = (int)a, ib = (int)b;
                    if(ia == ib) acc[ia] += (int)((b - a) * 256);
                    else {
                        acc[ia] += (int)((ia + 1 - a) * 256);
                        for(k = ia + 1; k < ib; k++) acc[k] += 256;
                        acc[ib] += (int)((b - ib) * 256);
                    }
                }
            }
        }
        if(any) for(i = 0; i < w; i++) {
            int v = acc[i] / 8;
            m[i] = (BYTE)(v > 255 ? 255 : v);
            acc[i] = 0;
        }
        acc[w] = 0;
    }
    gpDel(xs); gpDel(ds); gpDel(acc);
}

/* ---- paint: the color of a pixel -------------------------------------------------------------- */
typedef struct {
    int     type;                       /* BR_xxx */
    DWORD   color, color2;
    const GBRUSH *b;
    const GBMP   *bmp;
    const GATTR  *attr;
    GMX     inv;                        /* target pixel -> brush */
    int     wrap, smoothScale;          /* number of samples each way, 0: nearest */
    int     sx, sy, sw, sh;             /* used part of the bitmap */
    BOOL    opaque;
} GPAINT;

static DWORD mixARGB(DWORD a, DWORD b, double t)
{
    /* weighted with the alpha, so that the color of a transparent end does not shine through */
    double aa = (a >> 24) * (1 - t), ab = (b >> 24) * t, al = aa + ab;
    DWORD  r;
    int    i;
    if(al <= 0) return 0;
    r = (DWORD)(gpRound(al) & 255) << 24;
    for(i = 0; i < 24; i += 8)
        r |= (DWORD)(gpRound((((a >> i) & 255) * aa + ((b >> i) & 255) * ab) / al) & 255) << i;
    return r;
}
static int wrapAt(int v, int n, int wrap, BOOL flip, BOOL *out)
{
    int k;
    if(v >= 0 && v < n) return v;
    if(wrap == 4) { *out = TRUE; return 0; }
    k = v / n;
    if(v < 0 && v % n) k--;
    v -= k * n;
    return (flip && (k & 1)) ? n - 1 - v : v;
}
static DWORD bmpAt(const GPAINT *p, int x, int y)
{
    BOOL  out = FALSE;
    x = wrapAt(x - p->sx, p->sw, p->wrap, p->wrap & 1, &out);
    y = wrapAt(y - p->sy, p->sh, p->wrap, p->wrap & 2, &out);
    if(out) return 0;
    x += p->sx; y += p->sy;
    if(x < 0 || y < 0 || x >= p->bmp->w || y >= p->bmp->h) return 0;
    return p->bmp->px[y * p->bmp->w + x];
}
static DWORD attrColor(const GATTR *a, DWORD c)
{
    REAL  v[5], r;
    DWORD out = 0;
    int   i, j;
    static const int sh[4] = { 16, 8, 0, 24 };
    for(i = 0; i < 4; i++) v[i] = (REAL)((c >> sh[i]) & 255);
    v[4] = 255;
    for(j = 0; j < 4; j++) {
        r = 0;
        for(i = 0; i < 5; i++) r += v[i] * a->cm[i][j];
        out |= (DWORD)gpMax(0, gpMin(255, gpRound(r))) << sh[j];
    }
    return out;
}
static DWORD paintAt(const GPAINT *p, int x, int y)
{
    if(p->type == BR_SOLID) return p->color;
    if(p->type == BR_HATCH) return ((x ^ y) & 1) ? p->color : p->color2;
    if(p->type == BR_LINEAR) {
        const GBRUSH *b = p->b;
        GPF    q = mxPt(p->inv, x + 0.5, y + 0.5);
        double dx = b->p2.X - b->p1.X, dy = b->p2.Y - b->p1.Y, l = dx * dx + dy * dy, t;
        t = l > 0 ? ((q.X - b->p1.X) * dx + (q.Y - b->p1.Y) * dy) / l : 0;
        int k = gpFloor(t);
        t -= k;
        if((b->wrap == 1 || b->wrap == 3) && (k & 1)) t = 1 - t;
        if(b->nStops >= 2) {
            int i;
            for(i = 1; i < b->nStops - 1 && t > b->stopPos[i]; i++) ;
            double d = b->stopPos[i] - b->stopPos[i - 1];
            t = d > 0 ? (t - b->stopPos[i - 1]) / d : 1;
            if(t < 0) t = 0;
            if(t > 1) t = 1;
            return mixARGB(b->stopColor[i - 1], b->stopColor[i], t);
        }
        return mixARGB(p->color, p->color2, t);
    }
    /* bitmap */
    DWORD c;
    if(!p->smoothScale) {
        GPF q = mxPt(p->inv, x + 0.5, y + 0.5);
        c = bmpAt(p, gpFloor(q.X), gpFloor(q.Y));
    }
    else {
        /* samples spread over the pixel, each one bilinear */
        int  n = p->smoothScale, i, j, k;
        double sum[4] = { 0, 0, 0, 0 };
        for(j = 0; j < n; j++) for(i = 0; i < n; i++) {
            GPF    q = mxPt(p->inv, x + (i + 0.5) / n, y + (j + 0.5) / n);
            double fx = q.X - 0.5, fy = q.Y - 0.5;
            int    x0 = gpFloor(fx), y0 = gpFloor(fy);
            fx -= x0; fy -= y0;
            for(k = 0; k < 4; k++) {
                double wt = ((k & 1) ? fx : 1 - fx) * ((k & 2) ? fy : 1 - fy);
                if(wt <= 0) continue;
                int   xx = x0 + (k & 1), yy = y0 + (k >> 1);
                /* the border repeats itself, no dark seam */
                if(p->wrap != 0) {
                    xx = gpMax(p->sx, gpMin(p->sx + p->sw - 1, xx));
                    yy = gpMax(p->sy, gpMin(p->sy + p->sh - 1, yy));
                }
                DWORD d = bmpAt(p, xx, yy);
                double al = (d >> 24) * wt;
                sum[3] += al;
                sum[2] += ((d >> 16) & 255) * al;
                sum[1] += ((d >> 8) & 255) * al;
                sum[0] += (d & 255) * al;
            }
        }
        if(sum[3] <= 0) return 0;
        c = ((DWORD)gpMin(255, gpRound(sum[3] / (n * n))) << 24) | ((DWORD)gpMin(255, gpRound(sum[2] / sum[3])) << 16) |
            ((DWORD)gpMin(255, gpRound(sum[1] / sum[3])) << 8) | (DWORD)gpMin(255, gpRound(sum[0] / sum[3]));
    }
    if(p->attr && p->attr->useMatrix) c = attrColor(p->attr, c);
    return c;
}
static BOOL bmpOpaque(const GBMP *b)
{
    int i, n = b->w * b->h;
    for(i = 0; i < n; i++) if((b->px[i] >> 24) != 255) return FALSE;
    return TRUE;
}
static BOOL paintFromBrush(GPAINT *p, const GBRUSH *b, const GMX &world, double off)
{
    int i;
    gpZero(p, sizeof(*p));
    p->type = b->type; p->b = b; p->color = b->color; p->color2 = b->color2; p->wrap = b->wrap;
    p->opaque = (b->color >> 24) == 255 && (b->type == BR_SOLID || (b->color2 >> 24) == 255);
    if(b->type == BR_LINEAR && b->nStops >= 2) {
        p->opaque = TRUE;
        for(i = 0; i < b->nStops; i++) if((b->stopColor[i] >> 24) != 255) p->opaque = FALSE;
    }
    if(b->type == BR_LINEAR || b->type == BR_TEXTURE) {
        p->inv = mxMul(b->mx, mxMul(world, mxMake(1, 0, 0, 1, (REAL)off, (REAL)off)));
        if(!mxInv(p->inv)) return FALSE;
    }
    if(b->type == BR_TEXTURE) {
        p->bmp = b->bmp; p->sw = b->bmp->w; p->sh = b->bmp->h;
        p->opaque = FALSE;
    }
    return TRUE;
}

/* ---- putting it on the target ------------------------------------------------------------------ */
static CRITICAL_SECTION gpLock;
static HDC     gpWorkDC  = 0;
static HBITMAP gpWorkBmp = 0;
static DWORD  *gpWork    = NULL;
static int     gpWorkW = 0, gpWorkH = 0;

static BOOL workNeed(int w, int h)
{
    BITMAPINFO bi;
    void      *bits = NULL;
    HBITMAP    hbm;

    if(gpWork && w <= gpWorkW && h <= gpWorkH) return TRUE;
    w = (gpMax(w, gpWorkW) + 63) & ~63;
    h = (gpMax(h, gpWorkH) + 63) & ~63;
    if(!gpWorkDC) gpWorkDC = CreateCompatibleDC(0);
    if(!gpWorkDC) return FALSE;
    gpZero(&bi, sizeof(bi));
    bi.bmiHeader.biSize     = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth    = w;
    bi.bmiHeader.biHeight   = -h;
    bi.bmiHeader.biPlanes   = 1;
    bi.bmiHeader.biBitCount = 32;
    hbm = CreateDIBSection(gpWorkDC, &bi, DIB_RGB_COLORS, &bits, 0, 0);
    if(!hbm || !bits) return FALSE;
    SelectObject(gpWorkDC, hbm);
    if(gpWorkBmp) DeleteObject(gpWorkBmp);
    gpWorkBmp = hbm; gpWork = (DWORD *)bits; gpWorkW = w; gpWorkH = h;
    return TRUE;
}
/* the clip region of the graphics is added to that of the DC while something is drawn with GDI */
static HRGN clipOn(GGFX *g, BOOL *had)
{
    HRGN  old = 0, own;
    POINT pt;
    if(!g->s.clip) return 0;
    old = CreateRectRgn(0, 0, 0, 0);
    *had = GetClipRgn(g->hdc, old) == 1;
    own = CreateRectRgn(0, 0, 0, 0);
    CombineRgn(own, g->s.clip, 0, RGN_COPY);
    pt.x = pt.y = 0;
    LPtoDP(g->hdc, &pt, 1);
    if(pt.x || pt.y) OffsetRgn(own, pt.x, pt.y);
    if(*had) CombineRgn(own, own, old, RGN_AND);
    SelectClipRgn(g->hdc, own);
    DeleteObject(own);
    return old;
}
static void clipOff(GGFX *g, HRGN old, BOOL had)
{
    if(!old) return;
    SelectClipRgn(g->hdc, had ? old : 0);
    DeleteObject(old);
}
static void targetBox(GGFX *g, RECT *r)
{
    RECT c;
    if(g->bmp) { r->left = r->top = 0; r->right = g->bmp->w; r->bottom = g->bmp->h; }
    else if(!GetClipBox(g->hdc, r)) { r->left = r->top = -16000; r->right = r->bottom = 16000; }
    if(g->s.clip) {
        GetRgnBox(g->s.clip, &c);
        r->left = gpMax(r->left, c.left); r->top = gpMax(r->top, c.top);
        r->right = gpMin(r->right, c.right); r->bottom = gpMin(r->bottom, c.bottom);
    }
}
static void clipMask(HRGN rgn, const RECT *rc, BYTE *mask)
{
    int      w = rc->right - rc->left, h = rc->bottom - rc->top, x, y;
    DWORD    n = GetRegionData(rgn, 0, NULL), i;
    RGNDATA *d = n ? (RGNDATA *)gpNew(n) : NULL;
    BYTE    *in = (BYTE *)gpNew(w * h);

    if(d && in && GetRegionData(rgn, n, d)) {
        RECT *r = (RECT *)d->Buffer;
        for(i = 0; i < d->rdh.nCount; i++, r++)
            for(y = gpMax(r->top, rc->top); y < gpMin(r->bottom, rc->bottom); y++)
                for(x = gpMax(r->left, rc->left); x < gpMin(r->right, rc->right); x++)
                    in[(y - rc->top) * w + x - rc->left] = 1;
    }
    if(in) for(x = 0; x < w * h; x++) if(!in[x]) mask[x] = 0;
    gpDel(d); gpDel(in);
}
static DWORD blend(DWORD d, DWORD s, int cover, BOOL dstAlpha, BOOL copy)
{
    DWORD a = ((s >> 24) * cover + 127) / 255, r;
    if(copy && cover == 255) return s;
    if(a == 0) return d;
    if(!dstAlpha || (d >> 24) == 255) {
        DWORD k = 255 - a;
        r  = ((((s >> 16) & 255) * a + ((d >> 16) & 255) * k + 127) / 255) << 16;
        r |= ((((s >> 8) & 255) * a + ((d >> 8) & 255) * k + 127) / 255) << 8;
        r |= ((s & 255) * a + (d & 255) * k + 127) / 255;
        return r | 0xFF000000;
    }
    DWORD da = (d >> 24) * (255 - a) / 255, oa = a + da;
    if(!oa) return 0;
    r  = ((((s >> 16) & 255) * a + ((d >> 16) & 255) * da) / oa) << 16;
    r |= ((((s >> 8) & 255) * a + ((d >> 8) & 255) * da) / oa) << 8;
    r |= ((s & 255) * a + (d & 255) * da) / oa;
    return r | (oa << 24);
}
/* mask NULL: every pixel of the rectangle */
static int compose(GGFX *g, const RECT *rc, BYTE *mask, const GPAINT *p)
{
    int w = rc->right - rc->left, h = rc->bottom - rc->top, x, y;

    if(w <= 0 || h <= 0) return GP_OK;
    if(g->bmp) {
        BYTE *own = NULL;
        BOOL  al = (g->bmp->format & 0x40000) != 0;
        if(g->s.clip) {
            if(!mask) {
                mask = own = (BYTE *)gpNew(w * h);
                if(!own) return GP_NOMEM;
                for(x = 0; x < w * h; x++) own[x] = 255;
            }
            clipMask(g->s.clip, rc, mask);
        }
        for(y = 0; y < h; y++) {
            DWORD *d = g->bmp->px + (rc->top + y) * g->bmp->w + rc->left;
            for(x = 0; x < w; x++) {
                int c = mask ? mask[y * w + x] : 255;
                if(c) d[x] = blend(d[x], paintAt(p, rc->left + x, rc->top + y), c, al, g->s.compMode == 1);
            }
        }
        gpDel(own);
        return GP_OK;
    }
    EnterCriticalSection(&gpLock);
    if(!workNeed(w, h)) { LeaveCriticalSection(&gpLock); return GP_NOMEM; }
    if(mask || !p->opaque) BitBlt(gpWorkDC, 0, 0, w, h, g->hdc, rc->left, rc->top, SRCCOPY);
    GdiFlush();
    for(y = 0; y < h; y++) {
        DWORD *d = gpWork + y * gpWorkW;
        for(x = 0; x < w; x++) {
            int c = mask ? mask[y * w + x] : 255;
            if(c) d[x] = blend(d[x], paintAt(p, rc->left + x, rc->top + y), c, FALSE, FALSE);
        }
    }
    BOOL had = FALSE;
    HRGN old = clipOn(g, &had);
    BitBlt(g->hdc, rc->left, rc->top, w, h, gpWorkDC, 0, 0, SRCCOPY);
    clipOff(g, old, had);
    LeaveCriticalSection(&gpLock);
    return GP_OK;
}
static BOOL isAA(const GGFX *g)         { return g->s.smooth == 2 || g->s.smooth >= 4; }
static double pixOff(const GGFX *g)     { return (g->s.offset == 2 || g->s.offset == 4) ? 0 : 0.5; }
static GMX toPixels(const GGFX *g)      { double o = pixOff(g); return mxMul(g->s.world, mxMake(1, 0, 0, 1, (REAL)o, (REAL)o)); }

static int fillEdges(GGFX *g, GEDGES *l, int winding, BOOL aa, const GPAINT *p)
{
    RECT  r, c;
    BYTE *mask;
    int   ret;
    if(!edBounds(l, &r)) return GP_OK;
    targetBox(g, &c);
    r.left = gpMax(r.left, c.left); r.top = gpMax(r.top, c.top);
    r.right = gpMin(r.right, c.right); r.bottom = gpMin(r.bottom, c.bottom);
    if(r.left >= r.right || r.top >= r.bottom) return GP_OK;
    mask = (BYTE *)gpNew((r.right - r.left) * (r.bottom - r.top));
    if(!mask) return GP_NOMEM;
    edMask(l, winding, aa, &r, mask);
    ret = compose(g, &r, mask, p);
    gpDel(mask);
    return ret;
}
static int fillPath(GGFX *g, const GPATH *path, const GBRUSH *b)
{
    GPAINT p;
    GPATH  f;
    GEDGES l = { NULL, 0, 0 };
    int    ret;
    if(!path->n) return GP_OK;
    if(!paintFromBrush(&p, b, g->s.world, pixOff(g))) return GP_OK;
    paFlatten(path, toPixels(g), &f);
    edFromFlat(&l, &f);
    ret = fillEdges(g, &l, path->fill, isAA(g), &p);
    gpDel(l.e); paFree(&f);
    return ret;
}
static int fillRect(GGFX *g, const GBRUSH *b, REAL x, REAL y, REAL w, REAL h)
{
    int    ret;
    if(w <= 0 || h <= 0) return GP_OK;
    if(mxOnlyMoves(g->s.world)) {
        double fx = x + g->s.world.m[4], fy = y + g->s.world.m[5];
        BOOL   whole = gpAbs(fx - gpRound(fx)) < 0.01 && gpAbs(fy - gpRound(fy)) < 0.01 &&
                       gpAbs(w - gpRound(w)) < 0.01 && gpAbs(h - gpRound(h)) < 0.01;
        if(whole && (pixOff(g) == 0 || !isAA(g))) {
            RECT   r, c;
            GPAINT p;
            r.left = gpRound(fx); r.top = gpRound(fy); r.right = r.left + gpRound(w); r.bottom = r.top + gpRound(h);
            targetBox(g, &c);
            r.left = gpMax(r.left, c.left); r.top = gpMax(r.top, c.top);
            r.right = gpMin(r.right, c.right); r.bottom = gpMin(r.bottom, c.bottom);
            if(r.left >= r.right || r.top >= r.bottom) return GP_OK;
            if(!paintFromBrush(&p, b, g->s.world, pixOff(g))) return GP_OK;
            if(g->hdc && !g->bmp && p.type == BR_SOLID && p.opaque) {
                BOOL    had = FALSE;
                HRGN    old = clipOn(g, &had);
                HBRUSH  hb = CreateSolidBrush(((p.color >> 16) & 255) | (p.color & 0xFF00) | ((p.color & 255) << 16));
                HGDIOBJ ho = SelectObject(g->hdc, hb);
                PatBlt(g->hdc, r.left, r.top, r.right - r.left, r.bottom - r.top, PATCOPY);
                SelectObject(g->hdc, ho);
                DeleteObject(hb);
                clipOff(g, old, had);
                return GP_OK;
            }
            return compose(g, &r, NULL, &p);
        }
    }
    GPATH p;
    gpZero(&p, sizeof(p));
    paRect(&p, x, y, w, h);
    ret = fillPath(g, &p, b);
    paFree(&p);
    return ret;
}

/* ---- lines -------------------------------------------------------------------------------------- */
/* adds a convex piece of a line; all pieces turn the same way, so that they add up */
static void piece(GEDGES *l, const GMX &m, const GPF *q, int n)
{
    GPF    t[34];
    double area = 0;
    int    i;
    for(i = 0; i < n; i++) t[i] = mxPt(m, q[i].X, q[i].Y);
    for(i = 0; i < n; i++) { const GPF &a = t[i], &b = t[(i + 1) % n]; area += (double)a.X * b.Y - (double)b.X * a.Y; }
    for(i = 0; i < n; i++) {
        const GPF &a = t[i], &b = t[(i + 1) % n];
        if(area >= 0) edAdd(l, a.X, a.Y, b.X, b.Y);
        else          edAdd(l, b.X, b.Y, a.X, a.Y);
    }
}
static GPF pf(double x, double y)       { GPF p; p.X = (REAL)x; p.Y = (REAL)y; return p; }
static void roundPiece(GEDGES *l, const GMX &m, GPF c, double hw)
{
    GPF q[24];
    int i;
    for(i = 0; i < 24; i++) q[i] = pf(c.X + hw * gpCos(i * GP_PI / 12), c.Y + hw * gpSin(i * GP_PI / 12));
    piece(l, m, q, 24);
}
static void strokeLine(GEDGES *l, const GMX &m, const GPF *p, int n, BOOL closed, double hw, int join, double miter, int cap1, int cap2)
{
    int i, segs = closed ? n : n - 1;
    if(n == 1) {
        if(cap1 == 2) roundPiece(l, m, p[0], hw);
        return;
    }
    for(i = 0; i < segs; i++) {
        GPF    a = p[i], b = p[(i + 1) % n], q[4];
        double dx = b.X - a.X, dy = b.Y - a.Y, len = gpSqrt(dx * dx + dy * dy);
        if(len < 1e-6) continue;
        dx = dx / len * hw; dy = dy / len * hw;
        if(!closed && i == 0 && cap1 == 1)        { a.X -= (REAL)dx; a.Y -= (REAL)dy; }
        if(!closed && i == segs - 1 && cap2 == 1) { b.X += (REAL)dx; b.Y += (REAL)dy; }
        q[0] = pf(a.X - dy, a.Y + dx); q[1] = pf(b.X - dy, b.Y + dx); q[2] = pf(b.X + dy, b.Y - dx); q[3] = pf(a.X + dy, a.Y - dx);
        piece(l, m, q, 4);
        if(i + 1 < segs || closed) {              /* corner at the end of this segment */
            GPF    c = p[(i + 1) % n], d = p[(i + 2) % n], t[4];
            double ex = d.X - c.X, ey = d.Y - c.Y, el = gpSqrt(ex * ex + ey * ey), cr, dt;
            if(el < 1e-6) continue;
            ex = ex / el * hw; ey = ey / el * hw;
            cr = dx * ey - dy * ex; dt = dx * ex + dy * ey;
            if(gpAbs(cr) < 1e-9 * hw * hw && dt > 0) continue;
            if(join == 2) { roundPiece(l, m, c, hw); continue; }
            double s = cr > 0 ? 1 : -1;           /* outer side */
            t[0] = c;
            t[1] = pf(c.X + s * dy, c.Y - s * dx);
            t[2] = pf(c.X + s * ey, c.Y - s * ex);
            double co = dt / (hw * hw), half = (1 + co) / 2;        /* cos of half the turn, squared */
            if(join != 1 && half > 1e-6 && 1 / half <= miter * miter) {
                double mx = (t[1].X + t[2].X) / 2 - c.X, my = (t[1].Y + t[2].Y) / 2 - c.Y;
                t[3] = t[2];
                t[2] = pf(c.X + mx / half, c.Y + my / half);
                piece(l, m, t, 4);
            }
            else piece(l, m, t, 3);
        }
    }
    if(!closed) {
        if(cap1 == 2) roundPiece(l, m, p[0], hw);
        if(cap2 == 2) roundPiece(l, m, p[n - 1], hw);
    }
}
/* one pixel wide without smooth edges: both ends included, as GDI+ does it */
typedef struct { RECT box; BYTE *mask; BOOL measure, dash; } GTHIN;
static void thinDot(GTHIN *t, int x, int y)
{
    if(t->measure) {
        if(x < t->box.left) t->box.left = x;
        if(y < t->box.top) t->box.top = y;
        if(x >= t->box.right) t->box.right = x + 1;
        if(y >= t->box.bottom) t->box.bottom = y + 1;
    }
    else if(x >= t->box.left && x < t->box.right && y >= t->box.top && y < t->box.bottom)
        t->mask[(y - t->box.top) * (t->box.right - t->box.left) + x - t->box.left] = 255;
}
static void thinLine(GTHIN *t, GPF a, GPF b, BOOL noEnd)
{
    int x0 = gpFloor(a.X), y0 = gpFloor(a.Y), x1 = gpFloor(b.X), y1 = gpFloor(b.Y);
    if(t->measure) { thinDot(t, x0, y0); thinDot(t, x1, y1); return; }
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1, sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx - dy, guard = 0;
    for(;;) {
        if(!(noEnd && x0 == x1 && y0 == y1)) thinDot(t, x0, y0);
        if((x0 == x1 && y0 == y1) || ++guard > 40000) break;
        int e2 = 2 * e;
        if(e2 > -dy) { e -= dy; x0 += sx; }
        if(e2 < dx)  { e += dx; y0 += sy; }
    }
}
static void strokeOut(GEDGES *l, GTHIN *t, const GMX &m, const GPF *p, int n, BOOL closed, double hw, const GPEN *pen, int c1, int c2)
{
    int i;
    if(!t) { strokeLine(l, m, p, n, closed, hw, pen->join, pen->miter, c1, c2); return; }
    for(i = 0; i < (closed ? n : n - 1); i++) {
        const GPF &a = p[i], &b = p[(i + 1) % n];
        thinLine(t, mxPt(m, a.X, a.Y), mxPt(m, b.X, b.Y), t->dash && i == n - 2);      /* the gap starts there */
    }
}
/* the lines of a path (flat, in units of the program) with dashes and ends */
static void strokeFlat(const GPATH *f, const GPEN *pen, const GMX &m, double hw, GEDGES *l, GTHIN *t)
{
    static const REAL dDash[2] = { 3, 1 }, dDot[2] = { 1, 1 }, dDD[4] = { 3, 1, 1, 1 }, dDDD[6] = { 3, 1, 1, 1, 1, 1 };
    const REAL *pat = NULL;
    int i, j, nPat = 0;
    switch(pen->dash) {
    case 1: pat = dDash; nPat = 2; break;
    case 2: pat = dDot;  nPat = 2; break;
    case 3: pat = dDD;   nPat = 4; break;
    case 4: pat = dDDD;  nPat = 6; break;
    case 5: pat = pen->pattern; nPat = pen->nDash; break;
    }
    double unit = gpMax(1, 0) * (pen->width > 0 ? pen->width : 1), sum = 0;
    for(i = 0; i < nPat; i++) sum += pat[i] * unit;
    if(sum <= 0.01) nPat = 0;
    if(t) t->dash = nPat > 0;

    GPF *buf = (GPF *)gpNew((f->n + 4) * sizeof(GPF));
    if(!buf) return;
    for(i = 0; i < f->n; i = j) {
        int n = 0, k;
        for(j = i; j < f->n && (j == i || (f->ty[j] & 7)); j++)
            if(!n || buf[n - 1].X != f->pt[j].X || buf[n - 1].Y != f->pt[j].Y) buf[n++] = f->pt[j];
        BOOL closed = (f->ty[j - 1] & 0x80) != 0;
        if(closed && n > 1 && buf[n - 1].X == buf[0].X && buf[n - 1].Y == buf[0].Y) n--;
        if(n < 2) closed = FALSE;
        if(!nPat) { strokeOut(l, t, m, buf, n, closed, hw, pen, pen->cap1, pen->cap2); continue; }

        if(closed) buf[n++] = buf[0];
        GPF   *out = (GPF *)gpNew((n + 2) * sizeof(GPF));
        double left, pos = pen->dashOffset * unit;
        int    idx = 0, no = 0, guard = 0;
        BOOL   on;
        if(!out) break;
        pos -= gpFloor(pos / sum) * sum;
        while(pos >= pat[idx] * unit && guard++ < 1000) { pos -= pat[idx] * unit; idx = (idx + 1) % nPat; }
        left = pat[idx] * unit - pos;
        on = !(idx & 1);
        if(on) out[no++] = buf[0];
        for(k = 0, guard = 0; k + 1 < n; k++) {
            GPF    a = buf[k], b = buf[k + 1];
            double dx = b.X - a.X, dy = b.Y - a.Y, len = gpSqrt(dx * dx + dy * dy), at = 0;
            if(len <= 0) continue;
            while(len - at > left && guard++ < 20000) {
                at += left;
                GPF c = pf(a.X + dx * at / len, a.Y + dy * at / len);
                if(on) { out[no++] = c; strokeOut(l, t, m, out, no, FALSE, hw, pen, pen->dashCap, pen->dashCap); no = 0; }
                else   { no = 0; out[no++] = c; }
                on = !on;
                idx = (idx + 1) % nPat;
                left = pat[idx] * unit;
            }
            left -= len - at;
            if(on) out[no++] = b;
        }
        if(on && no > 1) strokeOut(l, t, m, out, no, FALSE, hw, pen, pen->dashCap, pen->dashCap);
        gpDel(out);
    }
    gpDel(buf);
}
/* a flat path in the units of the program, fine enough for the scale of the target */
static void flatForPen(const GPATH *path, const GMX &world, GPATH *f)
{
    double s = mxScaleOf(world);
    if(s < 0.01) s = 1;
    GMX up = mxMake((REAL)s, 0, 0, (REAL)s, 0, 0);
    paFlatten(path, up, f);
    for(int i = 0; i < f->n; i++) { f->pt[i].X = (REAL)(f->pt[i].X / s); f->pt[i].Y = (REAL)(f->pt[i].Y / s); }
}
static double penHalf(const GPEN *pen, const GMX &world)
{
    double s = mxScaleOf(world), w = pen->width;
    if(s < 0.0001) s = 1;
    if(w * s < 1) w = 1 / s;
    return w / 2;
}
static int drawPath(GGFX *g, const GPEN *pen, const GPATH *path)
{
    GPATH  f;
    GPAINT p;
    GEDGES l = { NULL, 0, 0 };
    GMX    m = toPixels(g);
    double hw = penHalf(pen, g->s.world);
    int    ret = GP_OK;

    if(!path->n) return GP_OK;
    if(!paintFromBrush(&p, pen->brush, g->s.world, pixOff(g))) return GP_OK;
    flatForPen(path, g->s.world, &f);
    if(!isAA(g) && hw * 2 * mxScaleOf(g->s.world) < 1.5) {
        GTHIN t;
        RECT  c;
        t.measure = TRUE; t.mask = NULL;
        t.box.left = t.box.top = 0x7FFFFFFF; t.box.right = t.box.bottom = -0x7FFFFFFF;
        strokeFlat(&f, pen, m, hw, &l, &t);
        targetBox(g, &c);
        t.box.left = gpMax(t.box.left, c.left); t.box.top = gpMax(t.box.top, c.top);
        t.box.right = gpMin(t.box.right, c.right); t.box.bottom = gpMin(t.box.bottom, c.bottom);
        if(t.box.left < t.box.right && t.box.top < t.box.bottom) {
            t.mask = (BYTE *)gpNew((t.box.right - t.box.left) * (t.box.bottom - t.box.top));
            t.measure = FALSE;
            if(t.mask) {
                strokeFlat(&f, pen, m, hw, &l, &t);
                ret = compose(g, &t.box, t.mask, &p);
            }
            else ret = GP_NOMEM;
            gpDel(t.mask);
        }
    }
    else {
        strokeFlat(&f, pen, m, hw, &l, NULL);
        ret = fillEdges(g, &l, 1, isAA(g), &p);
    }
    gpDel(l.e); paFree(&f);
    return ret;
}
/* pixels of a path as a region */
static HRGN pathRgn(const GPATH *path, const GMX &m)
{
    GPATH  f;
    GEDGES l = { NULL, 0, 0 };
    RECT   r;
    HRGN   ret = 0;
    paFlatten(path, m, &f);
    edFromFlat(&l, &f);
    if(edBounds(&l, &r)) {
        r.left = gpMax(r.left, -16000); r.top = gpMax(r.top, -16000); r.right = gpMin(r.right, 16000); r.bottom = gpMin(r.bottom, 16000);
        int   w = r.right - r.left, h = r.bottom - r.top, x, y, n = 0, max = 0, prev = 0, start;
        BYTE *mask = (w > 0 && h > 0 && w * h < 64000000) ? (BYTE *)gpNew(w * h) : NULL;
        if(mask) {
            RGNDATA *d;
            RECT    *q;
            edMask(&l, path->fill, FALSE, &r, mask);
            for(y = 0; y < h; y++) for(x = 0; x < w; x++) if(mask[y * w + x] && (x == 0 || !mask[y * w + x - 1])) max++;
            d = (RGNDATA *)gpNew(sizeof(RGNDATAHEADER) + (max + 1) * sizeof(RECT));
            if(d && max) {
                q = (RECT *)d->Buffer;
                for(y = 0; y < h; y++) {
                    start = n;
                    for(x = 0; x < w; x++) if(mask[y * w + x]) {
                        int x0 = x;
                        while(x < w && mask[y * w + x]) x++;
                        q[n].left = r.left + x0; q[n].right = r.left + x; q[n].top = r.top + y; q[n].bottom = r.top + y + 1;
                        n++;
                    }
                    /* same as the line above: make those higher instead */
                    if(n - start == start - prev && n > start) {
                        BOOL same = TRUE;
                        int  k;
                        for(k = 0; k < n - start; k++)
                            if(q[prev + k].left != q[start + k].left || q[prev + k].right != q[start + k].right || q[prev + k].bottom != r.top + y) same = FALSE;
                        if(same) { for(k = 0; k < n - start; k++) q[prev + k].bottom++; n = start; continue; }
                    }
                    prev = start;
                }
                d->rdh.dwSize = sizeof(RGNDATAHEADER); d->rdh.iType = RDH_RECTANGLES; d->rdh.nCount = n;
                d->rdh.nRgnSize = n * sizeof(RECT); d->rdh.rcBound = r;
                ret = ExtCreateRegion(NULL, sizeof(RGNDATAHEADER) + n * sizeof(RECT), d);
            }
            gpDel(d); gpDel(mask);
        }
    }
    gpDel(l.e); paFree(&f);
    return ret ? ret : CreateRectRgn(0, 0, 0, 0);
}
/* takes over r */
static int clipWith(GGFX *g, HRGN r, BOOL infinite, int mode)
{
    if(infinite) {
        if(r) DeleteObject(r);
        if(mode == 0 || mode == 2) { if(g->s.clip) DeleteObject(g->s.clip); g->s.clip = 0; }
        return GP_OK;
    }
    if(!g->s.clip) {
        if(mode == 2) { DeleteObject(r); return GP_OK; }
        if(mode >= 3) {                          /* all without r */
            HRGN all = CreateRectRgn(-16000, -16000, 16000, 16000);
            CombineRgn(all, all, r, RGN_DIFF);
            DeleteObject(r);
            r = all;
        }
        g->s.clip = r;
        return GP_OK;
    }
    switch(mode) {
    case 1: CombineRgn(r, g->s.clip, r, RGN_AND); break;
    case 2: CombineRgn(r, g->s.clip, r, RGN_OR); break;
    case 3: CombineRgn(r, g->s.clip, r, RGN_XOR); break;
    case 4: CombineRgn(r, g->s.clip, r, RGN_DIFF); break;
    case 5: CombineRgn(r, r, g->s.clip, RGN_DIFF); break;
    }
    DeleteObject(g->s.clip);
    g->s.clip = r;
    return GP_OK;
}

/* ---- images ------------------------------------------------------------------------------------ */
static int drawImage(GGFX *g, const GBMP *b, REAL dx, REAL dy, REAL dw, REAL dh, REAL sx, REAL sy, REAL sw, REAL sh, const GATTR *attr)
{
    GPAINT p;
    GPATH  f, path;
    GEDGES l = { NULL, 0, 0 };
    int    ret;
    double ax, ay;

    if(dw == 0 || dh == 0 || sw == 0 || sh == 0) return GP_OK;
    gpZero(&p, sizeof(p));
    p.type = BR_TEXTURE; p.bmp = b; p.attr = attr; p.wrap = 3;
    p.sx = gpFloor(sx); p.sy = gpFloor(sy); p.sw = gpMax(1, gpCeil(sx + sw) - p.sx); p.sh = gpMax(1, gpCeil(sy + sh) - p.sy);
    p.inv = mxMul(mxMul(mxMake(dw / sw, 0, 0, dh / sh, dx - sx * dw / sw, dy - sy * dh / sh), g->s.world), mxId());
    if(!mxInv(p.inv)) return GP_OK;
    ax = gpAbs(p.inv.m[0]) + gpAbs(p.inv.m[2]); ay = gpAbs(p.inv.m[1]) + gpAbs(p.inv.m[3]);
    if(g->s.interp != 5 && !(gpAbs(ax - 1) < 0.001 && gpAbs(ay - 1) < 0.001 && gpAbs(p.inv.m[2]) < 0.001 &&
       gpAbs(p.inv.m[4] - gpRound(p.inv.m[4])) < 0.01 && gpAbs(p.inv.m[5] - gpRound(p.inv.m[5])) < 0.01))
        p.smoothScale = gpMax(1, gpMin(8, gpCeil((ax > ay ? ax : ay) - 0.01)));
    p.opaque = !attr && b->w * b->h < 4000000 && bmpOpaque(b);
    gpZero(&path, sizeof(path));
    paRect(&path, dx, dy, dw, dh);
    paFlatten(&path, g->s.world, &f);
    edFromFlat(&l, &f);
    ret = fillEdges(g, &l, 1, FALSE, &p);
    gpDel(l.e); paFree(&f); paFree(&path);
    return ret;
}
static GBMP *bmpNew(int w, int h, int format)
{
    GBMP *b;
    if(w <= 0 || h <= 0 || w > 32000 || h > 32000) return NULL;
    b = (GBMP *)gpNew(sizeof(GBMP));
    if(!b) return NULL;
    b->w = w; b->h = h; b->format = format; b->own = TRUE;
    b->px = (DWORD *)gpNew(w * h * 4);
    if(!b->px) { gpDel(b); return NULL; }
    return b;
}
static void bmpFree(GBMP *b)            { if(b) { if(b->own) gpDel(b->px); gpDel(b); } }
static GBMP *bmpPart(const GBMP *s, int x, int y, int w, int h)
{
    GBMP *b = bmpNew(w, h, s->format);
    int   i, j;
    if(b) for(j = 0; j < h; j++) for(i = 0; i < w; i++)
        if(x + i >= 0 && x + i < s->w && y + j >= 0 && y + j < s->h) b->px[j * w + i] = s->px[(y + j) * s->w + x + i];
    return b;
}
static BOOL bitsOf(HBITMAP hbm, int w, int h, DWORD *px)
{
    BITMAPINFO bi;
    HDC  hdc = CreateCompatibleDC(0);
    BOOL ret;
    gpZero(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    ret = GetDIBits(hdc, hbm, 0, h, px, &bi, DIB_RGB_COLORS) != 0;
    DeleteDC(hdc);
    return ret;
}

/* ---- text -------------------------------------------------------------------------------------- */
static HFONT fontFor(GFONT *f, double scale, double angle, BOOL *temp)
{
    *temp = FALSE;
    if(gpAbs(scale - 1) < 0.01 && gpAbs(angle) < 0.001) {
        if(!f->hf) f->hf = CreateFontIndirectW(&f->lf);
        return f->hf;
    }
    LOGFONTW lf = f->lf;
    lf.lfHeight = gpRound(lf.lfHeight * scale);
    if(!lf.lfHeight) lf.lfHeight = -1;
    lf.lfWidth = gpRound(lf.lfWidth * scale);
    lf.lfEscapement = lf.lfOrientation = gpRound(-angle * 1800 / GP_PI);
    *temp = TRUE;
    return CreateFontIndirectW(&lf);
}
/* n glyphs or characters; x, y: upper left corner in units of the program; dx may be NULL */
static int drawText(GGFX *g, GFONT *font, const GBRUSH *b, const WCHAR *s, int n, UINT opt, REAL x, REAL y, const REAL *adv)
{
    GPAINT  p;
    double  scale = mxScaleOf(g->s.world), angle = gpAtan2(g->s.world.m[1], g->s.world.m[0]);
    BOOL    temp;
    HFONT   hf;
    GPF     at = mxPt(g->s.world, x, y);
    int     i, done, px = gpRound(at.X), py = gpRound(at.Y);
    INT     dx[256];

    if(n <= 0) return GP_OK;
    if(!paintFromBrush(&p, b, g->s.world, pixOff(g))) return GP_OK;
    hf = fontFor(font, scale, angle, &temp);
    if(!hf) return GP_ERROR;
    if(g->hdc && !g->bmp && p.type == BR_SOLID && p.opaque) {
        BOOL     had = FALSE;
        HRGN     old = clipOn(g, &had);
        HGDIOBJ  hOld = SelectObject(g->hdc, hf);
        COLORREF c = SetTextColor(g->hdc, ((p.color >> 16) & 255) | (p.color & 0xFF00) | ((p.color & 255) << 16));
        int      bk = SetBkMode(g->hdc, TRANSPARENT);
        UINT     al = SetTextAlign(g->hdc, TA_LEFT | TA_TOP);
        for(i = 0; i < n; i += done) {
            double run = 0;
            int    k, last = 0;
            done = gpMin(256, n - i);
            if(adv) for(k = 0; k < done; k++) { int e; run += adv[i + k] * scale; e = gpRound(run); dx[k] = e - last; last = e; }
            ExtTextOutW(g->hdc, px, py, opt, NULL, s + i, done, adv ? dx : NULL);
            px += last;
        }
        SetTextAlign(g->hdc, al); SetBkMode(g->hdc, bk); SetTextColor(g->hdc, c);
        SelectObject(g->hdc, hOld);
        clipOff(g, old, had);
        if(temp) DeleteObject(hf);
        return GP_OK;
    }
    /* transparent or colored text: white on black first, that is the mask */
    RECT  r, c;
    SIZE  sz;
    BYTE *mask;
    int   ret = GP_OK, w, h, k, last = 0;
    double run = 0;
    n = gpMin(n, 256);
    EnterCriticalSection(&gpLock);
    if(!workNeed(16, 16)) { LeaveCriticalSection(&gpLock); if(temp) DeleteObject(hf); return GP_NOMEM; }
    HGDIOBJ hOld = SelectObject(gpWorkDC, hf);
    sz.cx = sz.cy = 0;
    GetTextExtentPoint32W(gpWorkDC, s, n, &sz);
    if(adv) {
        for(k = 0; k < n; k++) { int e; run += adv[k] * scale; e = gpRound(run); dx[k] = e - last; last = e; }
        TEXTMETRICW tm;
        GetTextMetricsW(gpWorkDC, &tm);
        sz.cx = last + tm.tmMaxCharWidth; sz.cy = tm.tmHeight;
    }
    SelectObject(gpWorkDC, hOld);
    k = gpAbs(angle) > 0.001 ? sz.cx + sz.cy : 0;
    r.left = px - 2 - k; r.top = py - 2 - k; r.right = px + sz.cx + 4 + k; r.bottom = py + sz.cy + 2 + k;
    targetBox(g, &c);
    r.left = gpMax(r.left, c.left); r.top = gpMax(r.top, c.top); r.right = gpMin(r.right, c.right); r.bottom = gpMin(r.bottom, c.bottom);
    w = r.right - r.left; h = r.bottom - r.top;
    if(w > 0 && h > 0 && workNeed(w, h) && (mask = (BYTE *)gpNew(w * h)) != NULL) {
        int xx, yy;
        PatBlt(gpWorkDC, 0, 0, w, h, BLACKNESS);
        hOld = SelectObject(gpWorkDC, hf);
        SetTextColor(gpWorkDC, 0xFFFFFF); SetBkMode(gpWorkDC, TRANSPARENT);
        ExtTextOutW(gpWorkDC, px - r.left, py - r.top, opt, NULL, s, n, adv ? dx : NULL);
        SelectObject(gpWorkDC, hOld);
        GdiFlush();
        for(yy = 0; yy < h; yy++) for(xx = 0; xx < w; xx++) mask[yy * w + xx] = (BYTE)(gpWork[yy * gpWorkW + xx] >> 8);
        ret = compose(g, &r, mask, &p);
        gpDel(mask);
    }
    LeaveCriticalSection(&gpLock);
    if(temp) DeleteObject(hf);
    return ret;
}

/* ================================================================================================
 * the functions of the DLL
 * ================================================================================================ */
extern "C" {

VOID WINAPI OdinTraceExt(const char *tag, DWORD a, DWORD b);

BOOL WINAPI GetModuleHandleExA(DWORD flags, LPCSTR name, HMODULE *mod);

/* Is it SWT that calls? Patch 701: asks kernel32 for the module of the caller; the search for the start of the
 * module in memory (patch 699) did not find it. */
static BOOL nameIsSwt(HMODULE mod)
{
    static const char want[] = "swt-gdip";
    char name[MAX_PATH];
    int  j, k;
    name[0] = 0;
    GetModuleFileNameA(mod, name, sizeof(name) - 1);
    name[sizeof(name) - 1] = 0;
    for(k = 0; name[k]; k++) if(name[k] >= 'A' && name[k] <= 'Z') name[k] += 32;
    for(k = 0; name[k]; k++) {
        for(j = 0; want[j] && name[k + j] == want[j]; j++) ;
        if(!want[j]) return TRUE;
    }
    return FALSE;
}
static BOOL calledBySwt(void *ret)
{
    HMODULE mod = 0;
    BOOL    found = GetModuleHandleExA(4 | 2 /* by address, no reference */, (LPCSTR)ret, &mod);
    int     v;

    OdinTraceExt("GDIP701-caller", (DWORD)ret, (DWORD)mod);
    if(found && mod && nameIsSwt(mod)) return TRUE;
    if(!GetModuleHandleA("jvm.dll")) return FALSE;
    /* second way: the library of SWT is loaded in this program (swt-gdip-win32-3044.dll ... -4999.dll) */
    for(v = 3000; v < 5000; v++) {
        char name[] = "swt-gdip-win32-0000.dll";
        name[15] = (char)('0' + v / 1000); name[16] = (char)('0' + v / 100 % 10);
        name[17] = (char)('0' + v / 10 % 10); name[18] = (char)('0' + v % 10);
        if(GetModuleHandleA(name)) { OdinTraceExt("GDIP701-loaded", v, 0); return TRUE; }
    }
    return FALSE;
}
INT WINAPI GdiplusStartup(ULONG *token, LPVOID input, LPVOID output)
{
    if(token) *token = 0;
#ifndef GP_TEST
    if(!gpOn && !calledBySwt(__builtin_return_address(0))) return GP_NOTIMPLEMENTED;
#endif
    if(!gpOn) {
        InitializeCriticalSection(&gpLock);
        gpOn = 1;
        OdinTraceExt("GDIP699-on", 0, 0);
    }
    if(token) *token = 0x699;
    return GP_OK;
}

/* ---- graphics ---- */
static GGFX *gfxNew(HDC hdc, GBMP *b)
{
    GGFX *g = (GGFX *)gpNew(sizeof(GGFX));
    if(g) { g->hdc = hdc; g->bmp = b; g->s.world = mxId(); g->nextId = 1; }
    return g;
}
INT WINAPI GdipCreateFromHDC(HDC hdc, GGFX **g)
{ GP_ENTER(); if(!g) return GP_INVALID; *g = NULL; if(!hdc) return GP_INVALID; *g = gfxNew(hdc, NULL); return *g ? GP_OK : GP_NOMEM; }
INT WINAPI GdipGetImageGraphicsContext(GBMP *b, GGFX **g)
{ GP_ENTER(); if(!b || !g) return GP_INVALID; *g = gfxNew(0, b); return *g ? GP_OK : GP_NOMEM; }
static void stateFree(GSTATE *s)        { if(s->clip) DeleteObject(s->clip); gpDel(s); }
INT WINAPI GdipDeleteGraphics(GGFX *g)
{
    GP_ENTER(); if(!g) return GP_INVALID;
    while(g->stack) { GSTATE *s = g->stack; g->stack = s->next; stateFree(s); }
    if(g->s.clip) DeleteObject(g->s.clip);
    gpDel(g);
    return GP_OK;
}
INT WINAPI GdipFlush(GGFX *g, INT how)  { GP_ENTER(); GdiFlush(); return GP_OK; }
INT WINAPI GdipGetDC(GGFX *g, HDC *hdc) { GP_ENTER(); if(!g || !hdc) return GP_INVALID; *hdc = g->hdc; return g->hdc ? GP_OK : GP_ERROR; }
INT WINAPI GdipReleaseDC(GGFX *g, HDC hdc) { GP_ENTER(); return GP_OK; }
INT WINAPI GdipSaveGraphics(GGFX *g, DWORD *id)
{
    GP_ENTER(); if(!g || !id) return GP_INVALID;
    GSTATE *s = (GSTATE *)gpNew(sizeof(GSTATE));
    if(!s) return GP_NOMEM;
    *s = g->s;
    if(g->s.clip) { s->clip = CreateRectRgn(0, 0, 0, 0); CombineRgn(s->clip, g->s.clip, 0, RGN_COPY); }
    *id = s->id = g->nextId++;
    s->next = g->stack; g->stack = s;
    return GP_OK;
}
INT WINAPI GdipRestoreGraphics(GGFX *g, DWORD id)
{
    GSTATE *s;
    GP_ENTER(); if(!g) return GP_INVALID;
    for(s = g->stack; s && s->id != id; s = s->next) ;
    if(!s) return GP_OK;
    while(g->stack != s) { GSTATE *t = g->stack; g->stack = t->next; stateFree(t); }
    g->stack = s->next;
    if(g->s.clip) DeleteObject(g->s.clip);
    g->s = *s; g->s.next = NULL;
    gpDel(s);
    return GP_OK;
}
#define GFX_SET(fn, field) INT WINAPI fn(GGFX *g, INT v) { GP_ENTER(); if(!g) return GP_INVALID; g->s.field = v; return GP_OK; }
#define GFX_GET(fn, field) INT WINAPI fn(GGFX *g, INT *v) { GP_ENTER(); if(!g || !v) return GP_INVALID; *v = g->s.field; return GP_OK; }
GFX_SET(GdipSetSmoothingMode, smooth)
INT WINAPI GdipGetSmoothingMode(GGFX *g, INT *v)
{ GP_ENTER(); if(!g || !v) return GP_INVALID; *v = isAA(g) ? 4 : (g->s.smooth == 0 ? 0 : 3); return GP_OK; }
GFX_SET(GdipSetPixelOffsetMode, offset)
GFX_GET(GdipGetPixelOffsetMode, offset)
GFX_SET(GdipSetInterpolationMode, interp)
INT WINAPI GdipGetInterpolationMode(GGFX *g, INT *v)
{ GP_ENTER(); if(!g || !v) return GP_INVALID; *v = g->s.interp <= 1 ? 3 : (g->s.interp == 2 ? 7 : g->s.interp); return GP_OK; }
GFX_SET(GdipSetTextRenderingHint, hint)
GFX_GET(GdipGetTextRenderingHint, hint)
GFX_SET(GdipSetCompositingMode, compMode)
GFX_GET(GdipGetCompositingMode, compMode)
INT WINAPI GdipSetCompositingQuality(GGFX *g, INT v) { GP_ENTER(); return GP_OK; }
INT WINAPI GdipSetPageUnit(GGFX *g, INT v)           { GP_ENTER(); return (v == 2 || v == 0 || v == 1) ? GP_OK : GP_NOTIMPLEMENTED; }
INT WINAPI GdipSetWorldTransform(GGFX *g, GMX *m)    { GP_ENTER(); if(!g || !m) return GP_INVALID; g->s.world = *m; return GP_OK; }
INT WINAPI GdipGetWorldTransform(GGFX *g, GMX *m)    { GP_ENTER(); if(!g || !m) return GP_INVALID; *m = g->s.world; return GP_OK; }
INT WINAPI GdipResetWorldTransform(GGFX *g)          { GP_ENTER(); if(!g) return GP_INVALID; g->s.world = mxId(); return GP_OK; }
INT WINAPI GdipTranslateWorldTransform(GGFX *g, REAL x, REAL y, INT o)
{ GP_ENTER(); if(!g) return GP_INVALID; mxPut(&g->s.world, mxMake(1, 0, 0, 1, x, y), o); return GP_OK; }
INT WINAPI GdipScaleWorldTransform(GGFX *g, REAL x, REAL y, INT o)
{ GP_ENTER(); if(!g) return GP_INVALID; mxPut(&g->s.world, mxMake(x, 0, 0, y, 0, 0), o); return GP_OK; }

INT WINAPI GdipRotateWorldTransform(GGFX *g, REAL deg, INT o)
{
    GP_ENTER(); if(!g) return GP_INVALID;
    double a = deg * GP_PI / 180;
    mxPut(&g->s.world, mxMake((REAL)gpCos(a), (REAL)gpSin(a), (REAL)-gpSin(a), (REAL)gpCos(a), 0, 0), o);
    return GP_OK;
}
INT WINAPI GdipMultiplyWorldTransform(GGFX *g, const GMX *m, INT o)
{ GP_ENTER(); if(!g || !m) return GP_INVALID; GMX t = *m; mxPut(&g->s.world, t, o); return GP_OK; }

/* ---- clipping ---- */
INT WINAPI GdipResetClip(GGFX *g)       { GP_ENTER(); if(!g) return GP_INVALID; return clipWith(g, 0, TRUE, 0); }
INT WINAPI GdipSetClipRect(GGFX *g, REAL x, REAL y, REAL w, REAL h, INT mode)
{
    GP_ENTER(); if(!g) return GP_INVALID;
    GMX m = g->s.world;
    if(gpAbs(m.m[1]) < 1e-4 && gpAbs(m.m[2]) < 1e-4) {
        GPF a = mxPt(m, x, y), b = mxPt(m, x + w, y + h);
        int l = gpRound(a.X), t = gpRound(a.Y), r = gpRound(b.X), u = gpRound(b.Y);
        return clipWith(g, CreateRectRgn(gpMin(l, r), gpMin(t, u), gpMax(l, r), gpMax(t, u)), FALSE, mode);
    }
    GPATH p;
    gpZero(&p, sizeof(p));
    paRect(&p, x, y, w, h);
    HRGN r = pathRgn(&p, m);
    paFree(&p);
    return clipWith(g, r, FALSE, mode);
}
INT WINAPI GdipSetClipRectI(GGFX *g, INT x, INT y, INT w, INT h, INT mode)
{ return GdipSetClipRect(g, (REAL)x, (REAL)y, (REAL)w, (REAL)h, mode); }
INT WINAPI GdipSetClipPath(GGFX *g, GPATH *p, INT mode)
{ GP_ENTER(); if(!g || !p) return GP_INVALID; return clipWith(g, pathRgn(p, g->s.world), FALSE, mode); }
INT WINAPI GdipSetClipHrgn(GGFX *g, HRGN h, INT mode)
{
    GP_ENTER(); if(!g) return GP_INVALID;
    HRGN r = CreateRectRgn(0, 0, 0, 0);
    CombineRgn(r, h, 0, RGN_COPY);
    return clipWith(g, r, FALSE, mode);
}
static HRGN rgnMoved(HRGN h, const GMX &m)
{
    HRGN  r = 0;
    if(mxOnlyMoves(m)) {
        r = CreateRectRgn(0, 0, 0, 0);
        CombineRgn(r, h, 0, RGN_COPY);
        if(gpRound(m.m[4]) || gpRound(m.m[5])) OffsetRgn(r, gpRound(m.m[4]), gpRound(m.m[5]));
        return r;
    }
    /* scaled or turned: rectangle by rectangle */
    DWORD    n = GetRegionData(h, 0, NULL), i;
    RGNDATA *d = n ? (RGNDATA *)gpNew(n) : NULL;
    GPATH    p;
    gpZero(&p, sizeof(p)); p.fill = 1;
    if(d && GetRegionData(h, n, d)) {
        RECT *q = (RECT *)d->Buffer;
        for(i = 0; i < d->rdh.nCount; i++) paRect(&p, (REAL)q[i].left, (REAL)q[i].top, (REAL)(q[i].right - q[i].left), (REAL)(q[i].bottom - q[i].top));
    }
    gpDel(d);
    r = pathRgn(&p, m);
    paFree(&p);
    return r;
}
INT WINAPI GdipSetClipRegion(GGFX *g, GRGN *r, INT mode)
{
    GP_ENTER(); if(!g || !r) return GP_INVALID;
    if(r->infinite) return clipWith(g, 0, TRUE, mode);
    return clipWith(g, rgnMoved(r->h, g->s.world), FALSE, mode);
}
INT WINAPI GdipGetClip(GGFX *g, GRGN *r)
{
    GP_ENTER(); if(!g || !r) return GP_INVALID;
    if(r->h) DeleteObject(r->h);
    r->h = 0; r->infinite = TRUE;
    if(g->s.clip) {
        GMX m = g->s.world;
        if(!mxInv(m)) return GP_ERROR;
        r->h = rgnMoved(g->s.clip, m); r->infinite = FALSE;
    }
    return GP_OK;
}
static void boxToWorld(GGFX *g, const RECT *r, GRF *o)
{
    GMX m = g->s.world;
    GPF q[4];
    REAL x0, y0, x1, y1;
    if(!mxInv(m)) m = mxId();
    q[0] = mxPt(m, r->left, r->top); q[1] = mxPt(m, r->right, r->top); q[2] = mxPt(m, r->right, r->bottom); q[3] = mxPt(m, r->left, r->bottom);
    x0 = x1 = q[0].X; y0 = y1 = q[0].Y;
    for(int i = 1; i < 4; i++) {
        if(q[i].X < x0) x0 = q[i].X;
        if(q[i].X > x1) x1 = q[i].X;
        if(q[i].Y < y0) y0 = q[i].Y;
        if(q[i].Y > y1) y1 = q[i].Y;
    }
    o->X = x0; o->Y = y0; o->W = x1 - x0; o->H = y1 - y0;
}
INT WINAPI GdipGetVisibleClipBounds(GGFX *g, GRF *o)
{ RECT r; GP_ENTER(); if(!g || !o) return GP_INVALID; targetBox(g, &r); boxToWorld(g, &r, o); return GP_OK; }
INT WINAPI GdipGetVisibleClipBoundsI(GGFX *g, GRI *o)
{
    GRF f;
    INT s = GdipGetVisibleClipBounds(g, &f);
    if(s == GP_OK) { o->X = gpFloor(f.X + 0.001); o->Y = gpFloor(f.Y + 0.001); o->W = gpCeil(f.X + f.W - 0.001) - o->X; o->H = gpCeil(f.Y + f.H - 0.001) - o->Y; }
    return s;
}
INT WINAPI GdipGetClipBounds(GGFX *g, GRF *o)
{
    GP_ENTER(); if(!g || !o) return GP_INVALID;
    if(!g->s.clip) { o->X = o->Y = -4194304; o->W = o->H = 8388608; return GP_OK; }
    RECT r;
    GetRgnBox(g->s.clip, &r);
    boxToWorld(g, &r, o);
    return GP_OK;
}
INT WINAPI GdipGetClipBoundsI(GGFX *g, GRI *o)
{
    GRF f;
    INT s = GdipGetClipBounds(g, &f);
    if(s == GP_OK) { o->X = gpRound(f.X); o->Y = gpRound(f.Y); o->W = gpRound(f.W); o->H = gpRound(f.H); }
    return s;
}

/* ---- regions ---- */
static INT rgnNew(HRGN h, BOOL inf, GRGN **o)
{
    if(!o) return GP_INVALID;
    *o = (GRGN *)gpNew(sizeof(GRGN));
    if(!*o) { if(h) DeleteObject(h); return GP_NOMEM; }
    (*o)->h = h; (*o)->infinite = inf;
    return GP_OK;
}
INT WINAPI GdipCreateRegion(GRGN **o)   { GP_ENTER(); return rgnNew(0, TRUE, o); }
INT WINAPI GdipCreateRegionHrgn(HRGN h, GRGN **o)
{
    GP_ENTER();
    HRGN r = CreateRectRgn(0, 0, 0, 0);
    CombineRgn(r, h, 0, RGN_COPY);
    return rgnNew(r, FALSE, o);
}
INT WINAPI GdipCreateRegionPath(GPATH *p, GRGN **o) { GP_ENTER(); if(!p) return GP_INVALID; return rgnNew(pathRgn(p, mxId()), FALSE, o); }
INT WINAPI GdipDeleteRegion(GRGN *r)    { GP_ENTER(); if(!r) return GP_INVALID; if(r->h) DeleteObject(r->h); gpDel(r); return GP_OK; }
INT WINAPI GdipIsInfiniteRegion(GRGN *r, GGFX *g, BOOL *o) { GP_ENTER(); if(!r || !o) return GP_INVALID; *o = r->infinite; return GP_OK; }
INT WINAPI GdipGetRegionHRgn(GRGN *r, GGFX *g, HRGN *o)
{
    GP_ENTER(); if(!r || !o) return GP_INVALID;
    *o = r->infinite ? 0 : rgnMoved(r->h, g ? g->s.world : mxId());
    return GP_OK;
}

/* ---- matrices ---- */
INT WINAPI GdipCreateMatrix(GMX **o)    { GP_ENTER(); if(!o) return GP_INVALID; *o = (GMX *)gpNew(sizeof(GMX)); if(!*o) return GP_NOMEM; **o = mxId(); return GP_OK; }
INT WINAPI GdipCreateMatrix2(REAL a, REAL b, REAL c, REAL d, REAL e, REAL f, GMX **o)
{ GP_ENTER(); if(!o) return GP_INVALID; *o = (GMX *)gpNew(sizeof(GMX)); if(!*o) return GP_NOMEM; **o = mxMake(a, b, c, d, e, f); return GP_OK; }
INT WINAPI GdipCloneMatrix(GMX *m, GMX **o)
{ GP_ENTER(); if(!m || !o) return GP_INVALID; *o = (GMX *)gpNew(sizeof(GMX)); if(!*o) return GP_NOMEM; **o = *m; return GP_OK; }
INT WINAPI GdipDeleteMatrix(GMX *m)     { GP_ENTER(); gpDel(m); return GP_OK; }
INT WINAPI GdipSetMatrixElements(GMX *m, REAL a, REAL b, REAL c, REAL d, REAL e, REAL f)
{ GP_ENTER(); if(!m) return GP_INVALID; *m = mxMake(a, b, c, d, e, f); return GP_OK; }
INT WINAPI GdipGetMatrixElements(GMX *m, REAL *o) { GP_ENTER(); if(!m || !o) return GP_INVALID; gpCpy(o, m->m, 24); return GP_OK; }
INT WINAPI GdipMultiplyMatrix(GMX *m, GMX *t, INT o) { GP_ENTER(); if(!m || !t) return GP_INVALID; GMX c = *t; mxPut(m, c, o); return GP_OK; }
INT WINAPI GdipTranslateMatrix(GMX *m, REAL x, REAL y, INT o) { GP_ENTER(); if(!m) return GP_INVALID; mxPut(m, mxMake(1, 0, 0, 1, x, y), o); return GP_OK; }
INT WINAPI GdipScaleMatrix(GMX *m, REAL x, REAL y, INT o)     { GP_ENTER(); if(!m) return GP_INVALID; mxPut(m, mxMake(x, 0, 0, y, 0, 0), o); return GP_OK; }
INT WINAPI GdipShearMatrix(GMX *m, REAL x, REAL y, INT o)     { GP_ENTER(); if(!m) return GP_INVALID; mxPut(m, mxMake(1, y, x, 1, 0, 0), o); return GP_OK; }
INT WINAPI GdipRotateMatrix(GMX *m, REAL deg, INT o)
{
    GP_ENTER(); if(!m) return GP_INVALID;
    double a = deg * GP_PI / 180;
    mxPut(m, mxMake((REAL)gpCos(a), (REAL)gpSin(a), (REAL)-gpSin(a), (REAL)gpCos(a), 0, 0), o);
    return GP_OK;
}
INT WINAPI GdipInvertMatrix(GMX *m)     { GP_ENTER(); if(!m) return GP_INVALID; return mxInv(*m) ? GP_OK : GP_INVALID; }
INT WINAPI GdipIsMatrixIdentity(GMX *m, BOOL *o)
{ GP_ENTER(); if(!m || !o) return GP_INVALID; *o = mxOnlyMoves(*m) && gpAbs(m->m[4]) < 1e-4 && gpAbs(m->m[5]) < 1e-4; return GP_OK; }
INT WINAPI GdipTransformMatrixPoints(GMX *m, GPF *p, INT n)
{ GP_ENTER(); if(!m || !p) return GP_INVALID; while(n-- > 0) { *p = mxPt(*m, p->X, p->Y); p++; } return GP_OK; }
INT WINAPI GdipVectorTransformMatrixPoints(GMX *m, GPF *p, INT n)
{ GP_ENTER(); if(!m || !p) return GP_INVALID; GMX t = *m; t.m[4] = t.m[5] = 0; while(n-- > 0) { *p = mxPt(t, p->X, p->Y); p++; } return GP_OK; }

/* ---- paths ---- */
INT WINAPI GdipCreatePath(INT fill, GPATH **o)
{ GP_ENTER(); if(!o) return GP_INVALID; *o = (GPATH *)gpNew(sizeof(GPATH)); if(!*o) return GP_NOMEM; (*o)->fill = fill; return GP_OK; }
INT WINAPI GdipClonePath(GPATH *p, GPATH **o)
{
    GP_ENTER(); if(!p || !o) return GP_INVALID;
    *o = (GPATH *)gpNew(sizeof(GPATH));
    if(!*o) return GP_NOMEM;
    for(int i = 0; i < p->n; i++) paAdd(*o, p->pt[i].X, p->pt[i].Y, p->ty[i]);
    (*o)->fill = p->fill; (*o)->open = p->open;
    return GP_OK;
}
INT WINAPI GdipDeletePath(GPATH *p)     { GP_ENTER(); if(!p) return GP_INVALID; paFree(p); gpDel(p); return GP_OK; }
INT WINAPI GdipResetPath(GPATH *p)      { GP_ENTER(); if(!p) return GP_INVALID; p->n = 0; p->open = FALSE; return GP_OK; }
INT WINAPI GdipSetPathFillMode(GPATH *p, INT f) { GP_ENTER(); if(!p) return GP_INVALID; p->fill = f; return GP_OK; }
INT WINAPI GdipStartPathFigure(GPATH *p){ GP_ENTER(); if(!p) return GP_INVALID; p->open = FALSE; return GP_OK; }
INT WINAPI GdipClosePathFigure(GPATH *p){ GP_ENTER(); if(!p) return GP_INVALID; paClose(p); return GP_OK; }
INT WINAPI GdipAddPathLine(GPATH *p, REAL x1, REAL y1, REAL x2, REAL y2)
{ GP_ENTER(); if(!p) return GP_INVALID; paBegin(p, x1, y1); paAdd(p, x2, y2, 1); return GP_OK; }
INT WINAPI GdipAddPathLineI(GPATH *p, INT x1, INT y1, INT x2, INT y2) { return GdipAddPathLine(p, (REAL)x1, (REAL)y1, (REAL)x2, (REAL)y2); }
INT WINAPI GdipAddPathArc(GPATH *p, REAL x, REAL y, REAL w, REAL h, REAL a, REAL s)
{ GP_ENTER(); if(!p) return GP_INVALID; paArc(p, x, y, w, h, a, s, TRUE); return GP_OK; }
INT WINAPI GdipAddPathBezier(GPATH *p, REAL x1, REAL y1, REAL x2, REAL y2, REAL x3, REAL y3, REAL x4, REAL y4)
{ GP_ENTER(); if(!p) return GP_INVALID; paBegin(p, x1, y1); paAdd(p, x2, y2, 3); paAdd(p, x3, y3, 3); paAdd(p, x4, y4, 3); return GP_OK; }
INT WINAPI GdipAddPathRectangle(GPATH *p, REAL x, REAL y, REAL w, REAL h) { GP_ENTER(); if(!p) return GP_INVALID; paRect(p, x, y, w, h); return GP_OK; }
INT WINAPI GdipAddPathRectangleI(GPATH *p, INT x, INT y, INT w, INT h)    { return GdipAddPathRectangle(p, (REAL)x, (REAL)y, (REAL)w, (REAL)h); }
INT WINAPI GdipAddPathEllipse(GPATH *p, REAL x, REAL y, REAL w, REAL h)   { GP_ENTER(); if(!p) return GP_INVALID; paEllipse(p, x, y, w, h); return GP_OK; }
INT WINAPI GdipAddPathArcI(GPATH *p, INT x, INT y, INT w, INT h, REAL a, REAL s) { return GdipAddPathArc(p, (REAL)x, (REAL)y, (REAL)w, (REAL)h, a, s); }
INT WINAPI GdipAddPathBezierI(GPATH *p, INT x1, INT y1, INT x2, INT y2, INT x3, INT y3, INT x4, INT y4)
{ return GdipAddPathBezier(p, (REAL)x1, (REAL)y1, (REAL)x2, (REAL)y2, (REAL)x3, (REAL)y3, (REAL)x4, (REAL)y4); }
INT WINAPI GdipAddPathEllipseI(GPATH *p, INT x, INT y, INT w, INT h) { return GdipAddPathEllipse(p, (REAL)x, (REAL)y, (REAL)w, (REAL)h); }
INT WINAPI GdipAddPathPath(GPATH *p, const GPATH *q, BOOL connect)
{
    GP_ENTER(); if(!p || !q) return GP_INVALID;
    int i = 0;
    if(!q->n) return GP_OK;
    if(connect && p->open) { paBegin(p, q->pt[0].X, q->pt[0].Y); i = 1; }
    for(; i < q->n; i++) paAdd(p, q->pt[i].X, q->pt[i].Y, q->ty[i]);
    p->open = !(q->ty[q->n - 1] & 0x80);
    return GP_OK;
}
INT WINAPI GdipGetPointCount(GPATH *p, INT *n) { GP_ENTER(); if(!p || !n) return GP_INVALID; *n = p->n; return GP_OK; }
INT WINAPI GdipGetPathPoints(GPATH *p, GPF *o, INT n) { GP_ENTER(); if(!p || !o || n < p->n) return GP_INVALID; gpCpy(o, p->pt, p->n * sizeof(GPF)); return GP_OK; }
INT WINAPI GdipGetPathTypes(GPATH *p, BYTE *o, INT n) { GP_ENTER(); if(!p || !o || n < p->n) return GP_INVALID; gpCpy(o, p->ty, p->n); return GP_OK; }
INT WINAPI GdipGetPathLastPoint(GPATH *p, GPF *o) { GP_ENTER(); if(!p || !o || !p->n) return GP_INVALID; *o = p->pt[p->n - 1]; return GP_OK; }
INT WINAPI GdipTransformPath(GPATH *p, GMX *m)
{ GP_ENTER(); if(!p) return GP_INVALID; if(m) for(int i = 0; i < p->n; i++) p->pt[i] = mxPt(*m, p->pt[i].X, p->pt[i].Y); return GP_OK; }
INT WINAPI GdipFlattenPath(GPATH *p, GMX *m, REAL flat)
{
    GPATH f;
    GP_ENTER(); if(!p) return GP_INVALID;
    paFlatten(p, m ? *m : mxId(), &f);
    f.open = p->open;
    paFree(p);
    *p = f;
    return GP_OK;
}
INT WINAPI GdipGetPathWorldBounds(GPATH *p, GRF *o, const GMX *m, const GPEN *pen)
{
    GP_ENTER(); if(!p || !o) return GP_INVALID;
    REAL x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    for(int i = 0; i < p->n; i++) {
        GPF q = m ? mxPt(*m, p->pt[i].X, p->pt[i].Y) : p->pt[i];
        if(!i || q.X < x0) x0 = q.X;
        if(!i || q.Y < y0) y0 = q.Y;
        if(!i || q.X > x1) x1 = q.X;
        if(!i || q.Y > y1) y1 = q.Y;
    }
    if(pen && p->n) { REAL hw = pen->width / 2; x0 -= hw; y0 -= hw; x1 += hw; y1 += hw; }
    o->X = x0; o->Y = y0; o->W = x1 - x0; o->H = y1 - y0;
    return GP_OK;
}
static BOOL edInside(const GEDGES *l, int winding, double x, double y)
{
    int i, n = 0, wd = 0;
    for(i = 0; i < l->n; i++) {
        const GEDGE *e = &l->e[i];
        if(e->y0 > y || e->y1 <= y) continue;
        if(e->x0 + (y - e->y0) * (e->x1 - e->x0) / (e->y1 - e->y0) > x) { n++; wd += e->dir; }
    }
    return winding ? wd != 0 : (n & 1);
}
INT WINAPI GdipIsVisiblePathPoint(GPATH *p, REAL x, REAL y, GGFX *g, BOOL *o)
{
    GPATH  f;
    GEDGES l = { NULL, 0, 0 };
    GP_ENTER(); if(!p || !o) return GP_INVALID;
    paFlatten(p, mxId(), &f); edFromFlat(&l, &f);
    *o = edInside(&l, p->fill, x, y);
    gpDel(l.e); paFree(&f);
    return GP_OK;
}
INT WINAPI GdipIsOutlineVisiblePathPoint(GPATH *p, REAL x, REAL y, GPEN *pen, GGFX *g, BOOL *o)
{
    GPATH  f;
    GEDGES l = { NULL, 0, 0 };
    GP_ENTER(); if(!p || !pen || !o) return GP_INVALID;
    paFlatten(p, mxId(), &f);
    strokeFlat(&f, pen, mxId(), penHalf(pen, mxId()), &l, NULL);
    *o = edInside(&l, 1, x, y);
    gpDel(l.e); paFree(&f);
    return GP_OK;
}
/* the outlines of characters are not available here; a path without text is better than an error in SWT */
INT WINAPI GdipAddPathString(GPATH *p, LPCWSTR s, INT n, GFAM *f, INT style, REAL em, GRF *r, GFMT *fmt) { GP_ENTER(); return GP_OK; }

/* ---- brushes ---- */
static GBRUSH *brNew(int type) { GBRUSH *b = (GBRUSH *)gpNew(sizeof(GBRUSH)); if(b) { b->type = type; b->mx = mxId(); } return b; }
INT WINAPI GdipCreateSolidFill(DWORD c, GBRUSH **o)
{ GP_ENTER(); if(!o) return GP_INVALID; *o = brNew(BR_SOLID); if(!*o) return GP_NOMEM; (*o)->color = c; return GP_OK; }
INT WINAPI GdipSetSolidFillColor(GBRUSH *b, DWORD c)  { GP_ENTER(); if(!b) return GP_INVALID; b->color = c; return GP_OK; }
INT WINAPI GdipGetSolidFillColor(GBRUSH *b, DWORD *c) { GP_ENTER(); if(!b || !c) return GP_INVALID; *c = b->color; return GP_OK; }
INT WINAPI GdipCreateHatchBrush(INT style, DWORD fg, DWORD bk, GBRUSH **o)
{ GP_ENTER(); if(!o) return GP_INVALID; *o = brNew(BR_HATCH); if(!*o) return GP_NOMEM; (*o)->color = fg; (*o)->color2 = bk; return GP_OK; }
INT WINAPI GdipCreateLineBrush(const GPF *a, const GPF *b, DWORD c1, DWORD c2, INT wrap, GBRUSH **o)
{
    GP_ENTER(); if(!a || !b || !o) return GP_INVALID;
    *o = brNew(BR_LINEAR); if(!*o) return GP_NOMEM;
    (*o)->p1 = *a; (*o)->p2 = *b; (*o)->color = c1; (*o)->color2 = c2; (*o)->wrap = wrap;
    return GP_OK;
}
INT WINAPI GdipCreateLineBrushI(const GPI *a, const GPI *b, DWORD c1, DWORD c2, INT wrap, GBRUSH **o)
{ GP_ENTER(); if(!a || !b) return GP_INVALID; GPF p = pf(a->X, a->Y), q = pf(b->X, b->Y); return GdipCreateLineBrush(&p, &q, c1, c2, wrap, o); }
INT WINAPI GdipSetLinePresetBlend(GBRUSH *b, const DWORD *c, const REAL *pos, INT n)
{
    GP_ENTER(); if(!b || b->type != BR_LINEAR || !c || !pos || n < 2) return GP_INVALID;
    DWORD *cc = (DWORD *)gpNew(n * 4);
    REAL  *pp = (REAL *)gpNew(n * sizeof(REAL));
    if(!cc || !pp) { gpDel(cc); gpDel(pp); return GP_NOMEM; }
    gpCpy(cc, c, n * 4); gpCpy(pp, pos, n * sizeof(REAL));
    gpDel(b->stopColor); gpDel(b->stopPos);
    b->stopColor = cc; b->stopPos = pp; b->nStops = n;
    return GP_OK;
}
INT WINAPI GdipSetLineWrapMode(GBRUSH *b, INT w)          { GP_ENTER(); if(!b) return GP_INVALID; b->wrap = w; return GP_OK; }
static INT brReset(GBRUSH *b)                             { GP_ENTER(); if(!b) return GP_INVALID; b->mx = mxId(); return GP_OK; }
static INT brPut(GBRUSH *b, const GMX &m, INT o)          { GP_ENTER(); if(!b) return GP_INVALID; mxPut(&b->mx, m, o); return GP_OK; }
INT WINAPI GdipResetLineTransform(GBRUSH *b)              { return brReset(b); }
INT WINAPI GdipTranslateLineTransform(GBRUSH *b, REAL x, REAL y, INT o) { return brPut(b, mxMake(1, 0, 0, 1, x, y), o); }
INT WINAPI GdipScaleLineTransform(GBRUSH *b, REAL x, REAL y, INT o)     { return brPut(b, mxMake(x, 0, 0, y, 0, 0), o); }
INT WINAPI GdipCreateTexture2(GBMP *s, INT wrap, REAL x, REAL y, REAL w, REAL h, GBRUSH **o)
{
    GP_ENTER(); if(!s || !o) return GP_INVALID;
    *o = brNew(BR_TEXTURE); if(!*o) return GP_NOMEM;
    (*o)->bmp = bmpPart(s, gpFloor(x), gpFloor(y), gpRound(w), gpRound(h)); (*o)->wrap = wrap;
    if(!(*o)->bmp) { gpDel(*o); *o = NULL; return GP_NOMEM; }
    return GP_OK;
}
INT WINAPI GdipCreateTexture(GBMP *s, INT wrap, GBRUSH **o) { GP_ENTER(); if(!s) return GP_INVALID; return GdipCreateTexture2(s, wrap, 0, 0, (REAL)s->w, (REAL)s->h, o); }
INT WINAPI GdipCreateTexture2I(GBMP *s, INT wrap, INT x, INT y, INT w, INT h, GBRUSH **o) { return GdipCreateTexture2(s, wrap, (REAL)x, (REAL)y, (REAL)w, (REAL)h, o); }
INT WINAPI GdipSetTextureTransform(GBRUSH *b, const GMX *m) { GP_ENTER(); if(!b || !m) return GP_INVALID; b->mx = *m; return GP_OK; }
INT WINAPI GdipResetTextureTransform(GBRUSH *b)           { return brReset(b); }
INT WINAPI GdipTranslateTextureTransform(GBRUSH *b, REAL x, REAL y, INT o) { return brPut(b, mxMake(1, 0, 0, 1, x, y), o); }
INT WINAPI GdipScaleTextureTransform(GBRUSH *b, REAL x, REAL y, INT o)     { return brPut(b, mxMake(x, 0, 0, y, 0, 0), o); }
INT WINAPI GdipGetBrushType(GBRUSH *b, INT *t)            { GP_ENTER(); if(!b || !t) return GP_INVALID; *t = b->type; return GP_OK; }
static void brFree(GBRUSH *b)                             { if(b) { gpDel(b->stopColor); gpDel(b->stopPos); bmpFree(b->bmp); gpDel(b); } }
static GBRUSH *brCopy(const GBRUSH *s)
{
    GBRUSH *b = brNew(s->type);
    if(!b) return NULL;
    *b = *s;
    b->stopColor = NULL; b->stopPos = NULL; b->bmp = NULL; b->nStops = 0;
    if(s->nStops) GdipSetLinePresetBlend(b, s->stopColor, s->stopPos, s->nStops);
    if(s->bmp) { b->bmp = bmpPart(s->bmp, 0, 0, s->bmp->w, s->bmp->h); if(!b->bmp) { brFree(b); return NULL; } }
    return b;
}
INT WINAPI GdipCloneBrush(GBRUSH *b, GBRUSH **o)          { GP_ENTER(); if(!b || !o) return GP_INVALID; *o = brCopy(b); return *o ? GP_OK : GP_NOMEM; }
INT WINAPI GdipDeleteBrush(GBRUSH *b)                     { GP_ENTER(); if(!b) return GP_INVALID; brFree(b); return GP_OK; }

/* ---- pens ---- */
INT WINAPI GdipCreatePen2(GBRUSH *b, REAL w, INT unit, GPEN **o)
{
    GP_ENTER(); if(!b || !o) return GP_INVALID;
    GPEN *p = (GPEN *)gpNew(sizeof(GPEN));
    if(!p) return GP_NOMEM;
    p->brush = brCopy(b); p->width = w; p->miter = 10;
    if(!p->brush) { gpDel(p); return GP_NOMEM; }
    *o = p;
    return GP_OK;
}
INT WINAPI GdipCreatePen1(DWORD c, REAL w, INT unit, GPEN **o)
{ GBRUSH b; GP_ENTER(); gpZero(&b, sizeof(b)); b.mx = mxId(); b.color = c; return GdipCreatePen2(&b, w, unit, o); }
INT WINAPI GdipDeletePen(GPEN *p)                         { GP_ENTER(); if(!p) return GP_INVALID; brFree(p->brush); gpDel(p->pattern); gpDel(p); return GP_OK; }
INT WINAPI GdipSetPenBrushFill(GPEN *p, GBRUSH *b)
{ GP_ENTER(); if(!p || !b) return GP_INVALID; GBRUSH *n = brCopy(b); if(!n) return GP_NOMEM; brFree(p->brush); p->brush = n; return GP_OK; }
INT WINAPI GdipGetPenBrushFill(GPEN *p, GBRUSH **o)       { GP_ENTER(); if(!p || !o) return GP_INVALID; *o = brCopy(p->brush); return *o ? GP_OK : GP_NOMEM; }
INT WINAPI GdipSetPenWidth(GPEN *p, REAL w)               { GP_ENTER(); if(!p) return GP_INVALID; p->width = w; return GP_OK; }
INT WINAPI GdipSetPenMiterLimit(GPEN *p, REAL m)          { GP_ENTER(); if(!p) return GP_INVALID; p->miter = m < 1 ? 1 : m; return GP_OK; }
INT WINAPI GdipSetPenLineJoin(GPEN *p, INT j)             { GP_ENTER(); if(!p) return GP_INVALID; p->join = j; return GP_OK; }
INT WINAPI GdipSetPenLineCap197819(GPEN *p, INT a, INT b, INT d) { GP_ENTER(); if(!p) return GP_INVALID; p->cap1 = a; p->cap2 = b; p->dashCap = d; return GP_OK; }
INT WINAPI GdipSetPenDashStyle(GPEN *p, INT d)            { GP_ENTER(); if(!p) return GP_INVALID; p->dash = d; return GP_OK; }
INT WINAPI GdipSetPenDashOffset(GPEN *p, REAL d)          { GP_ENTER(); if(!p) return GP_INVALID; p->dashOffset = d; return GP_OK; }
INT WINAPI GdipSetPenDashArray(GPEN *p, const REAL *d, INT n)
{
    GP_ENTER(); if(!p || !d || n <= 0) return GP_INVALID;
    REAL *c = (REAL *)gpNew(n * sizeof(REAL));
    if(!c) return GP_NOMEM;
    gpCpy(c, d, n * sizeof(REAL));
    gpDel(p->pattern);
    p->pattern = c; p->nDash = n; p->dash = 5;
    return GP_OK;
}

/* ---- drawing ---- */
INT WINAPI GdipFillPath(GGFX *g, GBRUSH *b, GPATH *p)     { GP_ENTER(); if(!g || !b || !p) return GP_INVALID; return fillPath(g, p, b); }
INT WINAPI GdipDrawPath(GGFX *g, GPEN *pen, GPATH *p)     { GP_ENTER(); if(!g || !pen || !p) return GP_INVALID; return drawPath(g, pen, p); }
INT WINAPI GdipFillRectangle(GGFX *g, GBRUSH *b, REAL x, REAL y, REAL w, REAL h) { GP_ENTER(); if(!g || !b) return GP_INVALID; return fillRect(g, b, x, y, w, h); }
INT WINAPI GdipFillRectangleI(GGFX *g, GBRUSH *b, INT x, INT y, INT w, INT h) { return GdipFillRectangle(g, b, (REAL)x, (REAL)y, (REAL)w, (REAL)h); }
INT WINAPI GdipGraphicsClear(GGFX *g, DWORD c)
{
    GBRUSH b; RECT r; GPAINT p;
    GP_ENTER(); if(!g) return GP_INVALID;
    gpZero(&b, sizeof(b)); b.color = c;
    paintFromBrush(&p, &b, mxId(), 0);
    targetBox(g, &r);
    int old = g->s.compMode, ret;
    g->s.compMode = 1;
    ret = compose(g, &r, NULL, &p);
    g->s.compMode = old;
    return ret;
}
static INT oneShot(GGFX *g, GPEN *pen, GBRUSH *b, GPATH *p, int fill)
{ INT r; p->fill = fill; r = pen ? drawPath(g, pen, p) : fillPath(g, p, b); paFree(p); return r; }
#define SHOT(cond) GPATH p; GP_ENTER(); if(!g || !(cond)) return GP_INVALID; gpZero(&p, sizeof(p))
INT WINAPI GdipDrawLine(GGFX *g, GPEN *pen, REAL x1, REAL y1, REAL x2, REAL y2)
{ SHOT(pen); paAdd(&p, x1, y1, 0); paAdd(&p, x2, y2, 1); return oneShot(g, pen, NULL, &p, 0); }
INT WINAPI GdipDrawLineI(GGFX *g, GPEN *pen, INT x1, INT y1, INT x2, INT y2) { return GdipDrawLine(g, pen, (REAL)x1, (REAL)y1, (REAL)x2, (REAL)y2); }
INT WINAPI GdipDrawLines(GGFX *g, GPEN *pen, const GPF *q, INT n)
{ SHOT(pen && q); for(int i = 0; i < n; i++) paAdd(&p, q[i].X, q[i].Y, i ? 1 : 0); return oneShot(g, pen, NULL, &p, 0); }
INT WINAPI GdipDrawLinesI(GGFX *g, GPEN *pen, const GPI *q, INT n)
{ SHOT(pen && q); for(int i = 0; i < n; i++) paAdd(&p, (REAL)q[i].X, (REAL)q[i].Y, i ? 1 : 0); return oneShot(g, pen, NULL, &p, 0); }
INT WINAPI GdipDrawPolygon(GGFX *g, GPEN *pen, const GPF *q, INT n)
{ SHOT(pen && q); for(int i = 0; i < n; i++) paAdd(&p, q[i].X, q[i].Y, i ? 1 : 0); paClose(&p); return oneShot(g, pen, NULL, &p, 0); }
INT WINAPI GdipDrawPolygonI(GGFX *g, GPEN *pen, const GPI *q, INT n)
{ SHOT(pen && q); for(int i = 0; i < n; i++) paAdd(&p, (REAL)q[i].X, (REAL)q[i].Y, i ? 1 : 0); paClose(&p); return oneShot(g, pen, NULL, &p, 0); }
INT WINAPI GdipFillPolygon(GGFX *g, GBRUSH *b, const GPF *q, INT n, INT fill)
{ SHOT(b && q); for(int i = 0; i < n; i++) paAdd(&p, q[i].X, q[i].Y, i ? 1 : 0); paClose(&p); return oneShot(g, NULL, b, &p, fill); }
INT WINAPI GdipFillPolygonI(GGFX *g, GBRUSH *b, const GPI *q, INT n, INT fill)
{ SHOT(b && q); for(int i = 0; i < n; i++) paAdd(&p, (REAL)q[i].X, (REAL)q[i].Y, i ? 1 : 0); paClose(&p); return oneShot(g, NULL, b, &p, fill); }
INT WINAPI GdipDrawRectangle(GGFX *g, GPEN *pen, REAL x, REAL y, REAL w, REAL h) { SHOT(pen); paRect(&p, x, y, w, h); return oneShot(g, pen, NULL, &p, 0); }
INT WINAPI GdipDrawRectangleI(GGFX *g, GPEN *pen, INT x, INT y, INT w, INT h)    { return GdipDrawRectangle(g, pen, (REAL)x, (REAL)y, (REAL)w, (REAL)h); }
INT WINAPI GdipDrawEllipse(GGFX *g, GPEN *pen, REAL x, REAL y, REAL w, REAL h)   { SHOT(pen); paEllipse(&p, x, y, w, h); return oneShot(g, pen, NULL, &p, 0); }
INT WINAPI GdipDrawEllipseI(GGFX *g, GPEN *pen, INT x, INT y, INT w, INT h)      { return GdipDrawEllipse(g, pen, (REAL)x, (REAL)y, (REAL)w, (REAL)h); }
INT WINAPI GdipFillEllipse(GGFX *g, GBRUSH *b, REAL x, REAL y, REAL w, REAL h)   { SHOT(b); paEllipse(&p, x, y, w, h); return oneShot(g, NULL, b, &p, 0); }
INT WINAPI GdipFillEllipseI(GGFX *g, GBRUSH *b, INT x, INT y, INT w, INT h)      { return GdipFillEllipse(g, b, (REAL)x, (REAL)y, (REAL)w, (REAL)h); }
INT WINAPI GdipDrawArc(GGFX *g, GPEN *pen, REAL x, REAL y, REAL w, REAL h, REAL a, REAL s) { SHOT(pen); paArc(&p, x, y, w, h, a, s, TRUE); return oneShot(g, pen, NULL, &p, 0); }
INT WINAPI GdipDrawArcI(GGFX *g, GPEN *pen, INT x, INT y, INT w, INT h, REAL a, REAL s)    { return GdipDrawArc(g, pen, (REAL)x, (REAL)y, (REAL)w, (REAL)h, a, s); }
INT WINAPI GdipFillPie(GGFX *g, GBRUSH *b, REAL x, REAL y, REAL w, REAL h, REAL a, REAL s) { SHOT(b); paPie(&p, x, y, w, h, a, s); return oneShot(g, NULL, b, &p, 0); }
INT WINAPI GdipFillPieI(GGFX *g, GBRUSH *b, INT x, INT y, INT w, INT h, REAL a, REAL s)    { return GdipFillPie(g, b, (REAL)x, (REAL)y, (REAL)w, (REAL)h, a, s); }

/* ---- images ---- */
INT WINAPI GdipCreateBitmapFromScan0(INT w, INT h, INT stride, INT format, BYTE *scan0, GBMP **o)
{
    GP_ENTER(); if(!o) return GP_INVALID;
    *o = NULL;
    int bpp = (format >> 8) & 255, x, y;
    if(bpp != 32 && bpp != 24) return GP_NOTIMPLEMENTED;
    if(scan0 && bpp == 32 && stride == w * 4 && format == 0x26200A) {       /* works on the memory of the program */
        GBMP *b = (GBMP *)gpNew(sizeof(GBMP));
        if(!b) return GP_NOMEM;
        b->w = w; b->h = h; b->format = format; b->px = (DWORD *)scan0;
        *o = b;
        return GP_OK;
    }
    GBMP *b = bmpNew(w, h, format);
    if(!b) return GP_NOMEM;
    if(scan0) for(y = 0; y < h; y++) for(x = 0; x < w; x++) {
        BYTE *s = scan0 + y * stride + x * bpp / 8;
        b->px[y * w + x] = s[0] | (s[1] << 8) | (s[2] << 16) | ((bpp == 32 && (format & 0x40000)) ? ((DWORD)s[3] << 24) : 0xFF000000);
    }
    else if(!(format & 0x40000)) for(x = 0; x < w * h; x++) b->px[x] = 0xFF000000;
    *o = b;
    return GP_OK;
}
INT WINAPI GdipCreateBitmapFromHBITMAP(HBITMAP hbm, HANDLE pal, GBMP **o)
{
    BITMAP bm;
    GP_ENTER(); if(!o) return GP_INVALID;
    *o = NULL;
    gpZero(&bm, sizeof(bm));
    if(!GetObjectA(hbm, sizeof(bm), &bm) || !bm.bmWidth) return GP_INVALID;
    if(bm.bmHeight < 0) bm.bmHeight = -bm.bmHeight;
    GBMP *b = bmpNew(bm.bmWidth, bm.bmHeight, 0x22009);
    if(!b) return GP_NOMEM;
    if(!bitsOf(hbm, b->w, b->h, b->px)) { bmpFree(b); return GP_ERROR; }
    for(int i = 0; i < b->w * b->h; i++) b->px[i] |= 0xFF000000;
    *o = b;
    return GP_OK;
}
INT WINAPI GdipCreateBitmapFromHICON(HICON hi, GBMP **o)
{
    ICONINFO ii;
    BITMAP   bm;
    GBMP    *b = NULL;
    GP_ENTER(); if(!o) return GP_INVALID;
    *o = NULL;
    gpZero(&ii, sizeof(ii)); gpZero(&bm, sizeof(bm));
    if(!GetIconInfo(hi, &ii)) return GP_INVALID;
    if(GetObjectA(ii.hbmColor ? ii.hbmColor : ii.hbmMask, sizeof(bm), &bm)) {
        int w = bm.bmWidth, h = ii.hbmColor ? bm.bmHeight : bm.bmHeight / 2, i, n = w * h;
        BOOL alpha = FALSE;
        b = bmpNew(w, h, 0x26200A);
        DWORD *m = (DWORD *)gpNew(w * bm.bmHeight * 4);
        if(b && m && bitsOf(ii.hbmMask, w, bm.bmHeight, m)) {
            if(ii.hbmColor) bitsOf(ii.hbmColor, w, h, b->px); else gpCpy(b->px, m + n, n * 4);
            for(i = 0; i < n; i++) if(b->px[i] >> 24) alpha = TRUE;
            if(!alpha) for(i = 0; i < n; i++) b->px[i] = (m[i] & 0xFFFFFF) ? 0 : (b->px[i] | 0xFF000000);
        }
        gpDel(m);
    }
    if(ii.hbmColor) DeleteObject(ii.hbmColor);
    if(ii.hbmMask) DeleteObject(ii.hbmMask);
    *o = b;
    return b ? GP_OK : GP_ERROR;
}
INT WINAPI GdipDisposeImage(GBMP *b)                      { GP_ENTER(); if(!b) return GP_INVALID; bmpFree(b); return GP_OK; }
INT WINAPI GdipCloneImage(GBMP *b, GBMP **o)              { GP_ENTER(); if(!b || !o) return GP_INVALID; *o = bmpPart(b, 0, 0, b->w, b->h); return *o ? GP_OK : GP_NOMEM; }
INT WINAPI GdipGetImageWidth(GBMP *b, UINT *v)            { GP_ENTER(); if(!b || !v) return GP_INVALID; *v = b->w; return GP_OK; }
INT WINAPI GdipGetImageHeight(GBMP *b, UINT *v)           { GP_ENTER(); if(!b || !v) return GP_INVALID; *v = b->h; return GP_OK; }
INT WINAPI GdipGetImagePixelFormat(GBMP *b, INT *v)       { GP_ENTER(); if(!b || !v) return GP_INVALID; *v = b->format; return GP_OK; }
INT WINAPI GdipGetImagePaletteSize(GBMP *b, INT *v)       { GP_ENTER(); if(!b || !v) return GP_INVALID; *v = 0; return GP_OK; }
typedef struct { UINT w, h; INT stride, format; void *scan0; UINT reserved; } GDATA;
INT WINAPI GdipBitmapLockBits(GBMP *b, const GRI *r, UINT flags, INT format, GDATA *d)
{
    GP_ENTER(); if(!b || !d) return GP_INVALID;
    if(((format >> 8) & 255) != 32) return GP_NOTIMPLEMENTED;
    int x = r ? r->X : 0, y = r ? r->Y : 0;
    d->w = r ? r->W : b->w; d->h = r ? r->H : b->h;
    d->stride = b->w * 4; d->format = format; d->scan0 = b->px + y * b->w + x; d->reserved = 0;
    return GP_OK;
}
INT WINAPI GdipBitmapUnlockBits(GBMP *b, GDATA *d)        { GP_ENTER(); return b ? GP_OK : GP_INVALID; }
INT WINAPI GdipBitmapGetPixel(GBMP *b, INT x, INT y, DWORD *c)
{ GP_ENTER(); if(!b || !c || x < 0 || y < 0 || x >= b->w || y >= b->h) return GP_INVALID; *c = b->px[y * b->w + x]; return GP_OK; }
INT WINAPI GdipBitmapSetPixel(GBMP *b, INT x, INT y, DWORD c)
{ GP_ENTER(); if(!b || x < 0 || y < 0 || x >= b->w || y >= b->h) return GP_INVALID; b->px[y * b->w + x] = c; return GP_OK; }
INT WINAPI GdipCreateImageAttributes(GATTR **o)           { GP_ENTER(); if(!o) return GP_INVALID; *o = (GATTR *)gpNew(sizeof(GATTR)); return *o ? GP_OK : GP_NOMEM; }
INT WINAPI GdipDisposeImageAttributes(GATTR *a)           { GP_ENTER(); gpDel(a); return GP_OK; }
INT WINAPI GdipSetImageAttributesWrapMode(GATTR *a, INT w, DWORD c, BOOL clamp) { GP_ENTER(); if(!a) return GP_INVALID; a->wrap = w; return GP_OK; }
INT WINAPI GdipSetImageAttributesColorMatrix(GATTR *a, INT type, BOOL on, const REAL *m, const REAL *gray, INT flags)
{ GP_ENTER(); if(!a) return GP_INVALID; a->useMatrix = on && m; if(m) gpCpy(a->cm, m, sizeof(a->cm)); return GP_OK; }
INT WINAPI GdipDrawImageRectRect(GGFX *g, GBMP *b, REAL dx, REAL dy, REAL dw, REAL dh, REAL sx, REAL sy, REAL sw, REAL sh, INT unit, const GATTR *a, LPVOID cb, LPVOID data)
{ GP_ENTER(); if(!g || !b) return GP_INVALID; return drawImage(g, b, dx, dy, dw, dh, sx, sy, sw, sh, (a && a->useMatrix) ? a : NULL); }
INT WINAPI GdipDrawImageRectRectI(GGFX *g, GBMP *b, INT dx, INT dy, INT dw, INT dh, INT sx, INT sy, INT sw, INT sh, INT unit, const GATTR *a, LPVOID cb, LPVOID data)
{ return GdipDrawImageRectRect(g, b, (REAL)dx, (REAL)dy, (REAL)dw, (REAL)dh, (REAL)sx, (REAL)sy, (REAL)sw, (REAL)sh, unit, a, cb, data); }
INT WINAPI GdipDrawImage(GGFX *g, GBMP *b, REAL x, REAL y)
{ GP_ENTER(); if(!g || !b) return GP_INVALID; return drawImage(g, b, x, y, (REAL)b->w, (REAL)b->h, 0, 0, (REAL)b->w, (REAL)b->h, NULL); }
INT WINAPI GdipDrawImageI(GGFX *g, GBMP *b, INT x, INT y) { return GdipDrawImage(g, b, (REAL)x, (REAL)y); }
INT WINAPI GdipDrawImageRect(GGFX *g, GBMP *b, REAL x, REAL y, REAL w, REAL h)
{ GP_ENTER(); if(!g || !b) return GP_INVALID; return drawImage(g, b, x, y, w, h, 0, 0, (REAL)b->w, (REAL)b->h, NULL); }
INT WINAPI GdipDrawImageRectI(GGFX *g, GBMP *b, INT x, INT y, INT w, INT h) { return GdipDrawImageRect(g, b, (REAL)x, (REAL)y, (REAL)w, (REAL)h); }

/* ---- fonts and text ---- */
INT WINAPI GdipCreateFontFromLogfontW(HDC hdc, const LOGFONTW *lf, GFONT **o)
{
    GP_ENTER(); if(!lf || !o) return GP_INVALID;
    GFONT *f = (GFONT *)gpNew(sizeof(GFONT));
    if(!f) return GP_NOMEM;
    f->lf = *lf;
    f->unit = 0;
    f->size = (REAL)(lf->lfHeight < 0 ? -lf->lfHeight : lf->lfHeight);
    f->style = (lf->lfWeight >= 600 ? 1 : 0) | (lf->lfItalic ? 2 : 0) | (lf->lfUnderline ? 4 : 0) | (lf->lfStrikeOut ? 8 : 0);
    if(lf->lfHeight >= 0 && hdc) {                        /* a cell height: get the size of the letters */
        HFONT h = CreateFontIndirectW(lf);
        TEXTMETRICW tm;
        HGDIOBJ old = SelectObject(hdc, h);
        if(GetTextMetricsW(hdc, &tm)) f->size = (REAL)(tm.tmHeight - tm.tmInternalLeading);
        SelectObject(hdc, old);
        DeleteObject(h);
    }
    *o = f;
    return GP_OK;
}
INT WINAPI GdipCreateFontFromLogfontA(HDC hdc, const LOGFONTA *a, GFONT **o)
{
    LOGFONTW w;
    GP_ENTER(); if(!a) return GP_INVALID;
    gpZero(&w, sizeof(w));
    gpCpy(&w, a, (DWORD)((BYTE *)a->lfFaceName - (BYTE *)a));
    MultiByteToWideChar(0 /* CP_ACP */, 0, a->lfFaceName, -1, w.lfFaceName, 32);
    return GdipCreateFontFromLogfontW(hdc, &w, o);
}
INT WINAPI GdipCreateFontFromDC(HDC hdc, GFONT **o)
{
    LOGFONTW w;
    GP_ENTER();
    gpZero(&w, sizeof(w));
    if(!GetObjectW(GetCurrentObject(hdc, OBJ_FONT), sizeof(w), &w)) return GP_INVALID;
    return GdipCreateFontFromLogfontW(hdc, &w, o);
}
INT WINAPI GdipCreateFontFamilyFromName(LPCWSTR name, LPVOID coll, GFAM **o)
{
    GP_ENTER(); if(!name || !o) return GP_INVALID;
    *o = (GFAM *)gpNew(sizeof(GFAM));
    if(!*o) return GP_NOMEM;
    for(int i = 0; i < 31 && name[i]; i++) (*o)->name[i] = name[i];
    return GP_OK;
}
INT WINAPI GdipDeleteFontFamily(GFAM *f)                  { GP_ENTER(); gpDel(f); return GP_OK; }
INT WINAPI GdipGetFamilyName(const GFAM *f, LPWSTR name, WORD lang) { GP_ENTER(); if(!f || !name) return GP_INVALID; gpCpy(name, f->name, sizeof(f->name)); return GP_OK; }
INT WINAPI GdipCreateFont(const GFAM *f, REAL em, INT style, INT unit, GFONT **o)
{
    LOGFONTW w;
    GP_ENTER(); if(!f || !o) return GP_INVALID;
    double px = em;
    if(unit == 3) px = em * 96 / 72;
    gpZero(&w, sizeof(w));
    w.lfHeight = -gpMax(1, gpRound(px)); w.lfWeight = (style & 1) ? 700 : 400; w.lfItalic = (style & 2) != 0;
    w.lfUnderline = (style & 4) != 0; w.lfStrikeOut = (style & 8) != 0; w.lfCharSet = DEFAULT_CHARSET;
    gpCpy(w.lfFaceName, f->name, sizeof(f->name));
    INT s = GdipCreateFontFromLogfontW(0, &w, o);
    if(s == GP_OK) { (*o)->size = em; (*o)->unit = unit; }
    return s;
}
INT WINAPI GdipDeleteFont(GFONT *f)                       { GP_ENTER(); if(!f) return GP_INVALID; if(f->hf) DeleteObject(f->hf); gpDel(f); return GP_OK; }
INT WINAPI GdipGetFontSize(GFONT *f, REAL *v)             { GP_ENTER(); if(!f || !v) return GP_INVALID; *v = f->size; return GP_OK; }
INT WINAPI GdipGetFontStyle(GFONT *f, INT *v)             { GP_ENTER(); if(!f || !v) return GP_INVALID; *v = f->style; return GP_OK; }
INT WINAPI GdipGetFontUnit(GFONT *f, INT *v)              { GP_ENTER(); if(!f || !v) return GP_INVALID; *v = f->unit; return GP_OK; }
INT WINAPI GdipGetFamily(GFONT *f, GFAM **o)              { GP_ENTER(); if(!f) return GP_INVALID; return GdipCreateFontFamilyFromName(f->lf.lfFaceName, NULL, o); }
INT WINAPI GdipGetLogFontW(GFONT *f, GGFX *g, LOGFONTW *o){ GP_ENTER(); if(!f || !o) return GP_INVALID; *o = f->lf; return GP_OK; }

static void textMetricsOf(GFONT *f, const WCHAR *s, int n, BOOL glyphs, SIZE *sz, TEXTMETRICW *tm)
{
    BOOL temp;
    EnterCriticalSection(&gpLock);
    if(!gpWorkDC) workNeed(16, 16);
    HGDIOBJ old = SelectObject(gpWorkDC, fontFor(f, 1, 0, &temp));
    sz->cx = sz->cy = 0;
    GetTextMetricsW(gpWorkDC, tm);
    if(n > 0) {
        if(glyphs) GetTextExtentPointI(gpWorkDC, (LPWORD)s, n, sz);
        else GetTextExtentPoint32W(gpWorkDC, s, n, sz);
    }
    SelectObject(gpWorkDC, old);
    LeaveCriticalSection(&gpLock);
}
/* positions: base line of every glyph */
INT WINAPI GdipDrawDriverString(GGFX *g, const WORD *text, INT n, GFONT *f, GBRUSH *b, const GPF *pos, INT flags, const GMX *m)
{
    SIZE        sz;
    TEXTMETRICW tm;
    REAL        adv[256];
    int         i, k, c, ret = GP_OK;
    GP_ENTER(); if(!g || !text || !f || !b || !pos) return GP_INVALID;
    if(n < 0) for(n = 0; text[n]; n++) ;
    textMetricsOf(f, NULL, 0, FALSE, &sz, &tm);
    for(i = 0; i < n && ret == GP_OK; i += c) {
        /* one run as long as the base line stays the same */
        for(c = 1; i + c < n && c < 255 && gpAbs(pos[i + c].Y - pos[i].Y) < 0.01; c++) ;
        for(k = 0; k < c; k++) adv[k] = (i + k + 1 < n && k + 1 < c) ? pos[i + k + 1].X - pos[i + k].X : 0;
        ret = drawText(g, f, b, (const WCHAR *)text + i, c, (flags & 1) ? 0 : ETO_GLYPH_INDEX, pos[i].X, pos[i].Y - tm.tmAscent, adv);
    }
    return ret;
}
INT WINAPI GdipMeasureDriverString(GGFX *g, const WORD *text, INT n, GFONT *f, const GPF *pos, INT flags, const GMX *m, GRF *o)
{
    SIZE        sz;
    TEXTMETRICW tm;
    REAL        x0, x1, y0, y1;
    int         i;
    GP_ENTER(); if(!text || !f || !pos || !o) return GP_INVALID;
    if(n < 0) for(n = 0; text[n]; n++) ;
    o->X = o->Y = o->W = o->H = 0;
    if(!n) return GP_OK;
    textMetricsOf(f, (const WCHAR *)text + n - 1, 1, !(flags & 1), &sz, &tm);
    if(sz.cx <= 0) sz.cx = tm.tmAveCharWidth;
    x0 = x1 = pos[0].X; y0 = y1 = pos[0].Y;
    for(i = 1; i < n; i++) {
        if(pos[i].X < x0) x0 = pos[i].X;
        if(pos[i].X > x1) x1 = pos[i].X;
        if(pos[i].Y < y0) y0 = pos[i].Y;
        if(pos[i].Y > y1) y1 = pos[i].Y;
    }
    o->X = x0; o->Y = y0 - tm.tmAscent; o->W = x1 - x0 + sz.cx; o->H = y1 - y0 + tm.tmHeight;
    return GP_OK;
}
INT WINAPI GdipMeasureString(GGFX *g, LPCWSTR s, INT n, GFONT *f, const GRF *lay, GFMT *fmt, GRF *o, INT *chars, INT *lines)
{
    SIZE        sz;
    TEXTMETRICW tm;
    int         i, start = 0, cnt = 0;
    GP_ENTER(); if(!s || !f || !lay || !o) return GP_INVALID;
    if(n < 0) n = lstrlenW(s);
    o->X = lay->X; o->Y = lay->Y; o->W = o->H = 0;
    for(i = 0; i <= n; i++) if(i == n || s[i] == '\n') {
        int e = (i > start && s[i - 1] == '\r') ? i - 1 : i;
        if(i == n && i == start && cnt) break;
        textMetricsOf(f, s + start, e - start, FALSE, &sz, &tm);
        if(sz.cx > o->W) o->W = (REAL)sz.cx;
        o->H += tm.tmHeight;
        cnt++; start = i + 1;
    }
    if(chars) *chars = n;
    if(lines) *lines = cnt;
    return GP_OK;
}
INT WINAPI GdipDrawString(GGFX *g, LPCWSTR s, INT n, GFONT *f, const GRF *lay, GFMT *fmt, GBRUSH *b)
{
    SIZE        sz;
    TEXTMETRICW tm;
    int         i, start = 0, ret = GP_OK;
    REAL        y;
    GP_ENTER(); if(!g || !s || !f || !lay || !b) return GP_INVALID;
    if(n < 0) n = lstrlenW(s);
    y = lay->Y;
    for(i = 0; i <= n && ret == GP_OK; i++) if(i == n || s[i] == '\n') {
        int e = (i > start && s[i - 1] == '\r') ? i - 1 : i;
        textMetricsOf(f, NULL, 0, FALSE, &sz, &tm);
        ret = drawText(g, f, b, s + start, e - start, 0, lay->X, y, NULL);
        y += tm.tmHeight; start = i + 1;
    }
    return ret;
}
static GFMT gpTypographic = { 0x6004, 0, 0, 0, 0 }, gpDefault = { 0, 0, 0, 0, 0 };
INT WINAPI GdipStringFormatGetGenericTypographic(GFMT **o) { GP_ENTER(); if(!o) return GP_INVALID; *o = &gpTypographic; return GP_OK; }
INT WINAPI GdipStringFormatGetGenericDefault(GFMT **o)     { GP_ENTER(); if(!o) return GP_INVALID; *o = &gpDefault; return GP_OK; }
INT WINAPI GdipCloneStringFormat(const GFMT *f, GFMT **o)  { GP_ENTER(); if(!f || !o) return GP_INVALID; *o = (GFMT *)gpNew(sizeof(GFMT)); if(!*o) return GP_NOMEM; **o = *f; return GP_OK; }
INT WINAPI GdipDeleteStringFormat(GFMT *f)                 { GP_ENTER(); if(f != &gpTypographic && f != &gpDefault) gpDel(f); return GP_OK; }
INT WINAPI GdipSetStringFormatFlags(GFMT *f, INT v)        { GP_ENTER(); if(!f) return GP_INVALID; f->flags = v; return GP_OK; }
INT WINAPI GdipGetStringFormatFlags(GFMT *f, INT *v)       { GP_ENTER(); if(!f || !v) return GP_INVALID; *v = f->flags; return GP_OK; }
INT WINAPI GdipSetStringFormatHotkeyPrefix(GFMT *f, INT v) { GP_ENTER(); if(!f) return GP_INVALID; f->hotkey = v; return GP_OK; }
INT WINAPI GdipSetStringFormatTabStops(GFMT *f, REAL first, INT n, const REAL *t) { GP_ENTER(); return f ? GP_OK : GP_INVALID; }
/* private fonts: an empty list, names are found among the fonts of the system */
INT WINAPI GdipNewPrivateFontCollection(LPVOID *o)         { GP_ENTER(); if(!o) return GP_INVALID; *o = gpNew(16); return *o ? GP_OK : GP_NOMEM; }
INT WINAPI GdipDeletePrivateFontCollection(LPVOID *o)      { GP_ENTER(); if(o) { gpDel(*o); *o = NULL; } return GP_OK; }
INT WINAPI GdipPrivateAddFontFile(LPVOID c, LPCWSTR name)  { GP_ENTER(); return AddFontResourceW(name) ? GP_OK : 10; }

}   /* extern "C" */
