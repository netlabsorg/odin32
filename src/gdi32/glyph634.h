/*
 * Patch 634: drawing of one glyph of a TrueType/OpenType font into 32 bit pixels, with smooth edges.
 *
 * Own part, without any Odin or OS/2 calls (aatext634.cpp uses it). The outline comes straight from
 * the font file through stb_truetype.h (Sean Barrett, public domain / MIT, see the end of that file).
 */
#ifndef __GLYPH634_H__
#define __GLYPH634_H__

/* only the font directory, outlines and rasterizer are used: no math library needed */
static int   g634floor(double x) { int i = (int)x; return ((double)i > x) ? i - 1 : i; }
static int   g634ceil(double x)  { int i = (int)x; return ((double)i < x) ? i + 1 : i; }
static float g634abs(float x)    { return x < 0 ? -x : x; }
static double g634sqrt(double x)
{
    double r;
    if(x <= 0) return 0;
    __asm__ ("fsqrt" : "=t" (r) : "0" (x));
    return r;
}
#define STBTT_ifloor(x)   g634floor(x)
#define STBTT_iceil(x)    g634ceil(x)
#define STBTT_sqrt(x)     g634sqrt(x)
#define STBTT_fabs(x)     g634abs((float)(x))
#define STBTT_pow(x,y)    (0.0)          /* distance fields only */
#define STBTT_fmod(x,y)   (0.0)
#define STBTT_cos(x)      (0.0)
#define STBTT_acos(x)     (0.0)
#define STBTT_assert(x)   ((void)0)
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

/* Windows draws smooth text with a gamma of 2.3 and programs like Skia (LibreOffice) take that out
 * again: 255 * (coverage / 255) ^ (1 / 2.3) */
static const unsigned char g634Gamma[256] = {
      0, 23, 31, 37, 42, 46, 50, 53, 57, 60, 62, 65, 68, 70, 72, 74,
     77, 79, 81, 82, 84, 86, 88, 90, 91, 93, 94, 96, 98, 99,101,102,
    103,105,106,108,109,110,111,113,114,115,116,118,119,120,121,122,
    123,124,126,127,128,129,130,131,132,133,134,135,136,137,138,139,
    140,141,142,143,144,144,145,146,147,148,149,150,151,152,152,153,
    154,155,156,157,157,158,159,160,161,161,162,163,164,164,165,166,
    167,168,168,169,170,170,171,172,173,173,174,175,176,176,177,178,
    178,179,180,180,181,182,182,183,184,184,185,186,186,187,188,188,
    189,190,190,191,192,192,193,193,194,195,195,196,196,197,198,198,
    199,200,200,201,201,202,202,203,204,204,205,205,206,207,207,208,
    208,209,209,210,210,211,212,212,213,213,214,214,215,215,216,216,
    217,218,218,219,219,220,220,221,221,222,222,223,223,224,224,225,
    225,226,226,227,227,228,228,229,229,230,230,231,231,232,232,233,
    233,234,234,235,235,236,236,237,237,238,238,239,239,240,240,241,
    241,241,242,242,243,243,244,244,245,245,246,246,247,247,247,248,
    248,249,249,250,250,251,251,251,252,252,253,253,254,254,255,255
};

typedef struct {
    unsigned char *bits;        /* 32 bit pixels B G R x */
    int            width, height;
    int            pitch;       /* bytes per row */
    int            topDown;     /* first row in memory is the top one */
} G634DEST;

/* fontHeight as lfHeight: < 0 size of the em square, > 0 height of the character cell. x, y: position of the
 * origin on the baseline (y down). 0: the font cannot be used. */
static int glyph634Draw(const unsigned char *font, int offset, int glyph, int fontHeight,
                        int fakeBold, int fakeItalic, int smooth,
                        const G634DEST *dst, int x, int y, unsigned long color /* 0x00BBGGRR */)
{
    stbtt_fontinfo  info;
    stbtt_vertex   *v = NULL;
    stbtt__bitmap   bm;
    float           sx, sy;
    int             n, i, row, x0, y0, x1, y1, minX = 0, minY = 0, maxX = 0, maxY = 0;

    if(!stbtt_InitFont(&info, font, offset) || glyph >= info.numGlyphs || fontHeight == 0) return 0;
    if(fontHeight < 0) sx = stbtt_ScaleForMappingEmToPixels(&info, (float)-fontHeight);
    else {
        stbtt_uint32 os2 = stbtt__find_table(info.data, info.fontstart, "OS/2");
        int cell = os2 ? ttUSHORT(info.data + os2 + 74) + ttUSHORT(info.data + os2 + 76) : 0;
        sx = cell > 0 ? (float)fontHeight / cell : stbtt_ScaleForPixelHeight(&info, (float)fontHeight);
    }
    sy = sx;
    if(smooth && fontHeight > -60 && fontHeight < 60) {
        /* small letters end on a whole pixel line: much crisper text */
        int g = stbtt_FindGlyphIndex(&info, 'x'), a, b, c, d;
        if(g && stbtt_GetGlyphBox(&info, g, &a, &b, &c, &d) && d > 0) {
            float h = d * sx;
            int   r = g634floor(h + 0.5);
            if(r >= 3 && r > h * 0.88f && r < h * 1.14f) sy = (float)r / d;
        }
    }

    n = stbtt_GetGlyphShape(&info, glyph, &v);
    if(n <= 0) return 1;                                    /* a space */
    for(i = 0; i < n; i++) {
        int k, m = v[i].type == STBTT_vcubic ? 3 : v[i].type == STBTT_vcurve ? 2 : 1;
        if(fakeItalic) {
            v[i].x = (short)(v[i].x + v[i].y / 5);
            if(m >= 2) v[i].cx  = (short)(v[i].cx + v[i].cy / 5);
            if(m >= 3) v[i].cx1 = (short)(v[i].cx1 + v[i].cy1 / 5);
        }
        for(k = 0; k < m; k++) {
            int px = k == 0 ? v[i].x : k == 1 ? v[i].cx : v[i].cx1;
            int py = k == 0 ? v[i].y : k == 1 ? v[i].cy : v[i].cy1;
            if((i | k) == 0) { minX = maxX = px; minY = maxY = py; }
            if(px < minX) minX = px;
            if(px > maxX) maxX = px;
            if(py < minY) minY = py;
            if(py > maxY) maxY = py;
        }
    }
    x0 = g634floor(minX * sx);   x1 = g634ceil(maxX * sx) + 1;
    y0 = g634floor(-maxY * sy);  y1 = g634ceil(-minY * sy) + 1;
    bm.w = bm.stride = x1 - x0;
    bm.h = y1 - y0;
    if(bm.w <= 0 || bm.h <= 0 || bm.w > 4096 || bm.h > 4096 ||
       (bm.pixels = (unsigned char *)malloc(bm.w * bm.h)) == NULL) {
        stbtt_FreeShape(&info, v);
        return 0;
    }
    memset(bm.pixels, 0, bm.w * bm.h);
    stbtt_Rasterize(&bm, 0.35f, v, n, sx, sy, 0, 0, x0, y0, 1, info.userdata);
    stbtt_FreeShape(&info, v);

    for(row = 0; row < bm.h; row++) {
        const unsigned char *src = bm.pixels + row * bm.stride;
        int dy = y + y0 + row, col;
        unsigned char *line;
        if(dy < 0 || dy >= dst->height) continue;
        line = dst->bits + (dst->topDown ? dy : dst->height - 1 - dy) * dst->pitch;
        for(col = 0; col < bm.w + (fakeBold ? 1 : 0); col++) {
            int dx = x + x0 + col, a = col < bm.w ? src[col] : 0;
            unsigned char *p;
            if(fakeBold && col > 0 && src[col - 1] > a) a = src[col - 1];
            if(!a || dx < 0 || dx >= dst->width) continue;
            a = smooth ? g634Gamma[a] : (a >= 128 ? 255 : 0);
            p = line + dx * 4;
            p[0] = (unsigned char)(p[0] + (((int)((color >> 16) & 255) - p[0]) * a + 127) / 255);
            p[1] = (unsigned char)(p[1] + (((int)((color >> 8) & 255) - p[1]) * a + 127) / 255);
            p[2] = (unsigned char)(p[2] + (((int)(color & 255) - p[2]) * a + 127) / 255);
        }
    }
    free(bm.pixels);
    return 1;
}

#endif
