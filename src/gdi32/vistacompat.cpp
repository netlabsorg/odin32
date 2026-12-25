/*
 * GDI32: GdiAlphaBlend (the engine behind MSIMG32!AlphaBlend).
 *
 * Software implementation on 32 bpp top-down DIB sections: the source and
 * destination rectangles are copied into temporary DIBs (stretching the source
 * to the destination size), blended per pixel, and copied back.  Only
 * BlendOp AC_SRC_OVER is defined by Windows.  A constant alpha of 255 without
 * per-pixel alpha degenerates to a plain (stretch) blit.
 *
 * LIMITATION: per-pixel alpha (AC_SRC_ALPHA) relies on the 32 bpp DIB
 * section keeping the alpha byte when blitted from the source DC.
 */
#include <os2win.h>
#include <string.h>

static HBITMAP vc_make_dib(HDC hdcRef, int w, int h, DWORD **ppBits)
{
    BITMAPINFO bmi;
    void *bits = NULL;

    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = w;
    bmi.bmiHeader.biHeight      = -h;           //top-down
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    HBITMAP hbm = CreateDIBSection(hdcRef, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    *ppBits = (DWORD *)bits;
    return hbm;
}

extern "C" BOOL WINAPI GdiAlphaBlend(HDC hdcDst, int xDst, int yDst, int wDst, int hDst,
                                     HDC hdcSrc, int xSrc, int ySrc, int wSrc, int hSrc,
                                     DWORD blendFunction)
{
    BYTE op    = (BYTE)(blendFunction);
    BYTE flags = (BYTE)(blendFunction >> 8);
    BYTE sca   = (BYTE)(blendFunction >> 16);
    BYTE fmt   = (BYTE)(blendFunction >> 24);   //AC_SRC_ALPHA = 1

    if(op != 0 || flags != 0 || (fmt & ~1) != 0 || wDst <= 0 || hDst <= 0 || wSrc <= 0 || hSrc <= 0) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if(sca == 255 && fmt == 0) {
        return StretchBlt(hdcDst, xDst, yDst, wDst, hDst, hdcSrc, xSrc, ySrc, wSrc, hSrc, SRCCOPY);
    }
    if(sca == 0 && fmt == 0) {
        return TRUE;                            //fully transparent: nothing to draw
    }

    DWORD  *pSrc = NULL, *pDst = NULL;
    HDC     hdcS = CreateCompatibleDC(hdcDst), hdcD = CreateCompatibleDC(hdcDst);
    HBITMAP hbmS = vc_make_dib(hdcDst, wDst, hDst, &pSrc);
    HBITMAP hbmD = vc_make_dib(hdcDst, wDst, hDst, &pDst);
    BOOL    ok   = FALSE;

    if(hdcS && hdcD && hbmS && hbmD && pSrc && pDst) {
        HGDIOBJ oldS = SelectObject(hdcS, hbmS);
        HGDIOBJ oldD = SelectObject(hdcD, hbmD);

        StretchBlt(hdcS, 0, 0, wDst, hDst, hdcSrc, xSrc, ySrc, wSrc, hSrc, SRCCOPY);
        BitBlt(hdcD, 0, 0, wDst, hDst, hdcDst, xDst, yDst, SRCCOPY);
        GdiFlush();

        for(int i = 0; i < wDst * hDst; i++) {
            DWORD s = pSrc[i], d = pDst[i];
            DWORD a = (fmt & 1) ? ((s >> 24) & 0xFF) : 255;
            DWORD sr = (s >> 16) & 0xFF, sg = (s >> 8) & 0xFF, sb = s & 0xFF;

            if(fmt & 1) {                               //source is premultiplied
                a  = (a  * sca + 127) / 255;
                sr = (sr * sca + 127) / 255;
                sg = (sg * sca + 127) / 255;
                sb = (sb * sca + 127) / 255;
            }
            else {
                a  = sca;
                sr = (sr * a + 127) / 255;
                sg = (sg * a + 127) / 255;
                sb = (sb * a + 127) / 255;
            }
            DWORD ia = 255 - a;
            DWORD dr = (((d >> 16) & 0xFF) * ia + 127) / 255 + sr;
            DWORD dg = (((d >> 8) & 0xFF) * ia + 127) / 255 + sg;
            DWORD db = ((d & 0xFF) * ia + 127) / 255 + sb;
            pDst[i] = ((dr > 255 ? 255 : dr) << 16) | ((dg > 255 ? 255 : dg) << 8) | (db > 255 ? 255 : db);
        }
        ok = BitBlt(hdcDst, xDst, yDst, wDst, hDst, hdcD, 0, 0, SRCCOPY);
        SelectObject(hdcS, oldS);
        SelectObject(hdcD, oldD);
    }
    if(hbmS) DeleteObject(hbmS);
    if(hbmD) DeleteObject(hbmD);
    if(hdcS) DeleteDC(hdcS);
    if(hdcD) DeleteDC(hdcD);
    return ok;
}

/*****************************************************************************
 * SetDCBrushColor: Windows 7 and later.  The colour is applied to the DC's current
 * brush as a solid brush when the DC brush stock object is selected; here only the
 * previous colour is reported.
 *****************************************************************************/
extern "C" COLORREF WINAPI SetDCBrushColor(HDC hdc, COLORREF color)
{
    return 0x00FFFFFF;      /* the default DC brush colour is white */
}

/*****************************************************************************
 * Patch 343: functions LibreOffice's Skia (skialo.dll) imports that Odin's
 * gdi32 did not have.  FONTSUB.DLL and USP10.DLL do not exist under Odin;
 * the loader maps their static imports to gdi32 (kernel32 windllbase.cpp).
 *****************************************************************************/
extern "C" VOID WIN32API OdinTraceExt(const char *tag, DWORD a, DWORD b);

#define P343_E_INVALIDARG   0x80070057
#define P343_E_OUTOFMEMORY  0x8007000E
#define P343_E_PENDING      0x8000000A
#define P343_ERR_GENERIC    1000    //fontsub.h ERR_GENERIC

//FONTSUB: font subsetting is not available; callers get an error and keep
//the complete font.  17 parameters (the USHORTs are passed as dwords).
extern "C" ULONG WINAPI CreateFontPackage(const unsigned char *puchSrcBuffer, ULONG ulSrcBufferSize,
        unsigned char **ppuchFontPackageBuffer, ULONG *pulFontPackageBufferSize,
        ULONG *pulBytesWritten, ULONG usFlag, ULONG usTTCIndex, ULONG usSubsetFormat,
        ULONG usSubsetLanguage, ULONG usSubsetPlatform, ULONG usSubsetEncoding,
        const USHORT *pusSubsetKeepList, ULONG usSubsetListCount,
        void *lpfnAllocate, void *lpfnReAllocate, void *lpfnFree, void *lpvReserved)
{
    OdinTraceExt("FNT343-createpackage", ulSrcBufferSize, usSubsetListCount);
    if(pulBytesWritten) *pulBytesWritten = 0;
    return P343_ERR_GENERIC;
}

//GetFontUnicodeRanges: not available, 0 is the documented failure value
extern "C" DWORD WINAPI GetFontUnicodeRanges(HDC hdc, void *lpgs)
{
    OdinTraceExt("FNT343-unicoderanges", (DWORD)hdc, (DWORD)lpgs);
    return 0;
}

//Fonts from memory are not supported by Odin's font engine yet
extern "C" HANDLE WINAPI AddFontMemResourceEx(PVOID pbFont, DWORD cbFont, PVOID pdv, DWORD *pcFonts)
{
    OdinTraceExt("FNT343-addmem", cbFont, 0);
    if(pcFonts) *pcFonts = 0;
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return 0;
}

extern "C" BOOL WINAPI RemoveFontMemResourceEx(HANDLE fh)
{
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
}

/*
 * Patch 702: the metrics of n glyphs (pgi NULL: from giFirst on). Text given as glyph numbers is drawn through
 * the characters of the glyphs (patch 366), so the widths come from there too. A glyph that has no character
 * and that FT2LIB does not know either gets the width 0: USP10 asks for 64 glyphs at once, one failure among them
 * left the whole text without widths and all letters on top of each other (links and the editor of Eclipse).
 */
extern "C" int OdinGlyphsToChars702(HDC hdc, const unsigned short *glyphs, int n, unsigned short *chars);   //text.cpp

static void GlyphMetrics702(HDC hdc, UINT giFirst, const WORD *pgi, UINT n, GLYPHMETRICS *gm)
{
    MAT2 mat = { {0,1}, {0,0}, {0,0}, {0,1} };
    unsigned short glyph[64], ch[64];
    UINT i, k, c;
    static int nTrace = 0;

    for(i = 0; i < n; i += c) {
        c = (n - i > 64) ? 64 : n - i;
        for(k = 0; k < c; k++) glyph[k] = (unsigned short)(pgi ? pgi[i + k] : giFirst + i + k);
        BOOL fMap = OdinGlyphsToChars702(hdc, glyph, c, ch);
        if(!fMap) memset(ch, 0, sizeof(ch));
        for(k = 0; k < c; k++) {
            GLYPHMETRICS *g = &gm[i + k];
            BOOL ok = FALSE;
            memset(g, 0, sizeof(*g));
            if(ch[k]) ok = GetGlyphOutlineW(hdc, ch[k], GGO_METRICS, g, 0, NULL, &mat) != GDI_ERROR;
            if(!ok)   ok = GetGlyphOutlineW(hdc, glyph[k], GGO_METRICS | GGO_GLYPH_INDEX, g, 0, NULL, &mat) != GDI_ERROR;
            if(!ok) {
                //patch 703: no FT2LIB, no outlines at all. GPI knows the widths of the characters; without a cmap
                //the glyph is the character (OdinCharsToGlyphs703).
                WCHAR wc = fMap ? ch[k] : glyph[k];
                SIZE  sz;
                memset(g, 0, sizeof(*g));
                if(wc >= 0x20 && GetTextExtentPoint32W(hdc, &wc, 1, &sz)) {
                    g->gmCellIncX  = (short)sz.cx;
                    g->gmBlackBoxX = sz.cx;
                    g->gmBlackBoxY = sz.cy;
                    ok = TRUE;
                }
            }
            if(nTrace < 40 && (ch[k] == 'e' || ch[k] == 'M' || !ok)) {
                nTrace++;
                OdinTraceExt("GLW702", ((DWORD)glyph[k] << 16) | ch[k], ((DWORD)ok << 16) | (WORD)g->gmCellIncX);
            }
        }
    }
}

//GetTextExtentPointI: sum of the advance widths of the glyphs, height of the font
extern "C" BOOL WINAPI GetTextExtentPointI(HDC hdc, const WORD *pgiIn, INT cgi, LPSIZE lpSize)
{
    TEXTMETRICW tm;
    GLYPHMETRICS gm[64];
    LONG cx = 0;
    int i;

    if(!hdc || !lpSize || (cgi && !pgiIn)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    for(i = 0; i < cgi; i++) {
        if(!(i & 63)) GlyphMetrics702(hdc, 0, pgiIn + i, cgi - i > 64 ? 64 : cgi - i, gm);
        cx += gm[i & 63].gmCellIncX;
    }
    if(!GetTextMetricsW(hdc, &tm))
        return FALSE;
    lpSize->cx = cx;
    lpSize->cy = tm.tmHeight;
    return TRUE;
}

/*****************************************************************************
 * Minimal Uniscribe (USP10) for simple scripts: one item for the whole string,
 * one glyph per character (GetGlyphIndicesW), no reordering.  Skia only uses
 * it for characters GetGlyphIndicesW did not map.
 *****************************************************************************/
typedef struct { WORD wBits; WORD wState; } P343_SCRIPT_ANALYSIS;    //SCRIPT_ANALYSIS (eScript... + SCRIPT_STATE)
typedef struct { int iCharPos; P343_SCRIPT_ANALYSIS a; } P343_SCRIPT_ITEM;

extern "C" LONG WINAPI ScriptItemize(const WCHAR *pwcInChars, int cInChars, int cMaxItems,
        const void *psControl, const void *psState, P343_SCRIPT_ITEM *pItems, int *pcItems)
{
    OdinTraceExt("USP343-itemize", cInChars, cMaxItems);
    if(!pwcInChars || cInChars <= 0 || !pItems || cMaxItems < 1)
        return P343_E_INVALIDARG;
    if(cMaxItems < 2)
        return P343_E_OUTOFMEMORY;
    memset(pItems, 0, 2 * sizeof(P343_SCRIPT_ITEM));
    pItems[0].iCharPos = 0;
    pItems[1].iCharPos = cInChars;      //terminating item
    if(pcItems) *pcItems = 1;
    return 0;   //S_OK
}

extern "C" LONG WINAPI ScriptShape(HDC hdc, void **psc, const WCHAR *pwcChars, int cChars,
        int cMaxGlyphs, P343_SCRIPT_ANALYSIS *psa, WORD *pwOutGlyphs, WORD *pwLogClust,
        WORD *psva, int *pcGlyphs)
{
    int i;

    OdinTraceExt("USP343-shape", (DWORD)hdc, cChars);
    if(!pwcChars || cChars <= 0 || !pwOutGlyphs || !pwLogClust || !psva || !pcGlyphs)
        return P343_E_INVALIDARG;
    if(cMaxGlyphs < cChars)
        return P343_E_OUTOFMEMORY;
    if(!hdc)
        return P343_E_PENDING;          //caller retries with a DC
    if(GetGlyphIndicesW(hdc, pwcChars, cChars, pwOutGlyphs, 0) == GDI_ERROR)
        return P343_E_INVALIDARG;
    for(i = 0; i < cChars; i++) {
        pwLogClust[i] = (WORD)i;
        psva[i] = 0x0010;               //fClusterStart
    }
    *pcGlyphs = cChars;
    if(psc && !*psc) *psc = (void *)1;  //non-NULL cache handle, nothing allocated
    return 0;
}

extern "C" LONG WINAPI ScriptFreeCache(void **psc)
{
    if(psc) *psc = NULL;
    return 0;
}

/*****************************************************************************
 * Patch 348: imported by LibreOffice vclplug_winlo.dll
 *****************************************************************************/
/* FR_PRIVATE / FR_NOT_ENUM are not supported: the font is added for the
 * process like AddFontResourceW does */
extern "C" INT WINAPI AddFontResourceExW(LPCWSTR lpszFilename, DWORD fl, PVOID pdv)
{
    return AddFontResourceW(lpszFilename);
}

extern "C" BOOL WINAPI RemoveFontResourceExW(LPCWSTR lpFileName, DWORD fl, PVOID pdv)
{
    return RemoveFontResourceW(lpFileName);
}

/* Rectangle gradients are drawn in 1-pixel bands; triangles are filled
 * with the average colour of their three vertices. */
static COLORREF vc348_mix(const TRIVERTEX *a, const TRIVERTEX *b, LONG pos, LONG len)
{
    LONG r, g, bl;
    if(len <= 0) len = 1;
    r  = a->Red   + ((LONG)b->Red   - (LONG)a->Red)   * pos / len;
    g  = a->Green + ((LONG)b->Green - (LONG)a->Green) * pos / len;
    bl = a->Blue  + ((LONG)b->Blue  - (LONG)a->Blue)  * pos / len;
    return RGB(r >> 8, g >> 8, bl >> 8);
}

extern "C" BOOL WINAPI GdiGradientFill(HDC hdc, PTRIVERTEX pVertex, ULONG nVertex,
                                      PVOID pMesh, ULONG nMesh, ULONG ulMode)
{
    ULONG i;
    LONG  p;

    if(!hdc || !pVertex || !pMesh) return FALSE;
    {
        static int cnt643 = 0;      //patch 643 (diagnosis)
        if(nVertex > 1 && cnt643++ < 100) {
            OdinTraceExt("GDI-gradient", (DWORD)hdc, (ulMode << 16) | (nMesh & 0xFFFF));
            OdinTraceExt("GDI-gradient-xy", ((DWORD)pVertex[0].x << 16) | (pVertex[0].y & 0xFFFF),
                         ((DWORD)pVertex[1].x << 16) | (pVertex[1].y & 0xFFFF));
            OdinTraceExt("GDI-gradient-col", ((DWORD)pVertex[0].Red << 16) | pVertex[0].Green,
                         ((DWORD)pVertex[1].Red << 16) | pVertex[1].Green);
        }
    }
    if(ulMode == GRADIENT_FILL_RECT_H || ulMode == GRADIENT_FILL_RECT_V) {
        PGRADIENT_RECT rc = (PGRADIENT_RECT)pMesh;
        for(i = 0; i < nMesh; i++) {
            TRIVERTEX *v1, *v2, *t;
            LONG len;
            if(rc[i].UpperLeft >= nVertex || rc[i].LowerRight >= nVertex) return FALSE;
            v1 = &pVertex[rc[i].UpperLeft];
            v2 = &pVertex[rc[i].LowerRight];
            if(ulMode == GRADIENT_FILL_RECT_H ? v1->x > v2->x : v1->y > v2->y) { t = v1; v1 = v2; v2 = t; }
            len = (ulMode == GRADIENT_FILL_RECT_H) ? v2->x - v1->x : v2->y - v1->y;
            for(p = 0; p < len; p++) {
                RECT   r;
                HBRUSH hbr = CreateSolidBrush(vc348_mix(v1, v2, p, len));
                if(ulMode == GRADIENT_FILL_RECT_H) {
                    r.left = v1->x + p; r.right = r.left + 1;
                    r.top = (v1->y < v2->y ? v1->y : v2->y); r.bottom = (v1->y > v2->y ? v1->y : v2->y);
                }
                else {
                    r.top = v1->y + p; r.bottom = r.top + 1;
                    r.left = (v1->x < v2->x ? v1->x : v2->x); r.right = (v1->x > v2->x ? v1->x : v2->x);
                }
                FillRect(hdc, &r, hbr);
                DeleteObject(hbr);
            }
        }
        return TRUE;
    }
    if(ulMode == 2) {                               /* GRADIENT_FILL_TRIANGLE */
        PGRADIENT_TRIANGLE tri = (PGRADIENT_TRIANGLE)pMesh;
        for(i = 0; i < nMesh; i++) {
            POINT   pt[3];
            ULONG   idx[3], k;
            LONG    r = 0, g = 0, b = 0;
            HBRUSH  hbr, oldbr;
            HPEN    oldpen;
            idx[0] = tri[i].Vertex1; idx[1] = tri[i].Vertex2; idx[2] = tri[i].Vertex3;
            for(k = 0; k < 3; k++) {
                if(idx[k] >= nVertex) return FALSE;
                pt[k].x = pVertex[idx[k]].x; pt[k].y = pVertex[idx[k]].y;
                r += pVertex[idx[k]].Red; g += pVertex[idx[k]].Green; b += pVertex[idx[k]].Blue;
            }
            hbr = CreateSolidBrush(RGB((r / 3) >> 8, (g / 3) >> 8, (b / 3) >> 8));
            oldbr = (HBRUSH)SelectObject(hdc, hbr);
            oldpen = (HPEN)SelectObject(hdc, GetStockObject(NULL_PEN));
            Polygon(hdc, pt, 3);
            SelectObject(hdc, oldpen);
            SelectObject(hdc, oldbr);
            DeleteObject(hbr);
        }
        return TRUE;
    }
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
}

/*****************************************************************************
 * Patch 664: imported by OSETUP.DLL of Office 2010
 *****************************************************************************/
//no mirrored (right to left) DCs
extern "C" DWORD WINAPI GetLayout(HDC hdc)                  { return 0; }
extern "C" DWORD WINAPI SetLayout(HDC hdc, DWORD layout)    { return 0; }

//the defaults, see SetDCBrushColor
extern "C" COLORREF WINAPI GetDCBrushColor(HDC hdc)         { return 0x00FFFFFF; }
extern "C" COLORREF WINAPI GetDCPenColor(HDC hdc)           { return 0; }
extern "C" COLORREF WINAPI SetDCPenColor(HDC hdc, COLORREF color) { return 0; }

extern "C" BOOL WINAPI ColorCorrectPalette(HDC hdc, HPALETTE hpal, DWORD first, DWORD count)
{
    return TRUE;                    //no color management: nothing to correct
}

extern "C" BOOL WINAPI GetCharWidthI(HDC hdc, UINT giFirst, UINT cgi, WORD *pgi, INT *width)
{
    GLYPHMETRICS gm[64];
    if(!width) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    for(UINT i = 0; i < cgi; i++) {
        if(!(i & 63)) GlyphMetrics702(hdc, giFirst + i, pgi ? pgi + i : NULL, cgi - i > 64 ? 64 : cgi - i, gm);
        width[i] = gm[i & 63].gmCellIncX;
    }
    return TRUE;
}

extern "C" BOOL WINAPI GetCharABCWidthsI(HDC hdc, UINT giFirst, UINT cgi, WORD *pgi, LPABC abc)
{
    GLYPHMETRICS gm[64];
    if(!abc) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    for(UINT i = 0; i < cgi; i++) {
        if(!(i & 63)) GlyphMetrics702(hdc, giFirst + i, pgi ? pgi + i : NULL, cgi - i > 64 ? 64 : cgi - i, gm);
        GLYPHMETRICS *g = &gm[i & 63];
        abc[i].abcA = g->gmptGlyphOrigin.x;
        abc[i].abcB = g->gmBlackBoxX;
        abc[i].abcC = g->gmCellIncX - g->gmptGlyphOrigin.x - (int)g->gmBlackBoxX;
    }
    return TRUE;
}

extern "C" BOOL WINAPI GetTextExtentExPointI(HDC hdc, const WORD *pgi, INT cgi, INT maxExtent, INT *fit, INT *dx, LPSIZE size)
{
    GLYPHMETRICS gm[64];
    TEXTMETRICW  tm;
    INT  i, cx = 0, n = 0;

    if(!size || cgi < 0 || (cgi && !pgi)) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    for(i = 0; i < cgi; i++) {
        if(!(i & 63)) GlyphMetrics702(hdc, 0, pgi + i, cgi - i > 64 ? 64 : cgi - i, gm);
        cx += gm[i & 63].gmCellIncX;
        if(!fit || cx <= maxExtent) {
            if(dx) dx[i] = cx;
            n = i + 1;
        }
    }
    if(!GetTextMetricsW(hdc, &tm)) return FALSE;
    if(fit) *fit = n;
    size->cx = cx;
    size->cy = tm.tmHeight;
    return TRUE;
}
