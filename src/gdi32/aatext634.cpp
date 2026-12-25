/*
 * Patch 634: glyphs with smooth edges
 *
 * LibreOffice lays text out itself and lets GDI draw every glyph once, white on black, into a small
 * 32 bit DIB section (ExtTextOutW with ETO_GLYPH_INDEX; Skia, SkFontHost_win.cpp). GPI only knows hard
 * edges, and FT2LIB draws nothing usable here (patches 366-368). So the outline is taken from the font
 * file, the same one GetFontData reads, and drawn straight into the pixels: smooth, exactly the glyph
 * that was asked for (also those without a character of their own, such as ligatures) and without
 * any PM call. Everything else (other bitmaps, rotated text, unknown fonts) goes the old way.
 * ODIN_AATEXT=0 switches this off.
 */
#include <os2win.h>
#include <stdlib.h>
#include <string.h>
#include "oslibgpi.h"
#include <dcdata.h>
#include "dibsect.h"
#include "glyph634.h"

#define DBG_LOCALLOG    DBG_text
#include "dbglocal.h"

extern "C" VOID WIN32API OdinTraceExt(const char *tag, DWORD a, DWORD b);

BOOL FontFileLock634(HDC hdc, LOGFONTA *lf, const BYTE **data, DWORD *size, BOOL *fakeBold, BOOL *fakeItalic);
void FontFileUnlock634(void);

BOOL AAGlyphOut634(HDC hdc, pDCData pHps, int X, int Y, WORD glyph)
{
    static int  on = -1;
    static LONG t634 = 0;
    DIBSection *dib;
    DIBSECTION  ds;
    LOGFONTA    lf;
    POINT       org;
    G634DEST    dst;
    const BYTE *font;
    DWORD       size, base = 0;
    BOOL        fakeBold, fakeItalic, ok;

    if(on < 0) { const char *e = getenv("ODIN_AATEXT"); on = !(e && *e == '0'); }
    if(!on || DIBSection::getSection() == NULL) return FALSE;
    dib = DIBSection::findHDC(hdc);
    if(!dib || dib->GetDIBSection(sizeof(ds), &ds) != sizeof(ds) || ds.dsBm.bmBitsPixel != 32 ||
       !ds.dsBm.bmBits) return FALSE;

    //left aligned on the baseline, no background, no scaling: position = X, Y + offset
    if((GetTextAlign(hdc) & (TA_BASELINE | TA_CENTER | TA_UPDATECP)) != TA_BASELINE) return FALSE;
    if(GetBkMode(hdc) != TRANSPARENT || GetMapMode(hdc) != MM_TEXT) return FALSE;
    if(!GetViewportOrgEx(hdc, &org)) return FALSE;
    X += org.x;  Y += org.y;
    if(!GetWindowOrgEx(hdc, &org)) return FALSE;
    X -= org.x;  Y -= org.y;
    if(GetGraphicsMode(hdc) == GM_ADVANCED) {
        const float m11 = pHps->xform.eM11, m22 = pHps->xform.eM22;
        if(!(m11 == 0 && m22 == 0)) {           //never set
            if(m11 != 1.0f || m22 != 1.0f || pHps->xform.eM12 != 0 || pHps->xform.eM21 != 0) return FALSE;
            X += (int)pHps->xform.eDx;
            Y += (int)pHps->xform.eDy;
        }
    }

    if(!FontFileLock634(hdc, &lf, &font, &size, &fakeBold, &fakeItalic)) return FALSE;
    ok = !lf.lfEscapement && !lf.lfOrientation && !lf.lfWidth && !lf.lfUnderline && !lf.lfStrikeOut;
    if(ok && memcmp(font, "ttcf", 4) == 0)      //first font of a collection, as in GetFontData
        base = ((DWORD)font[12] << 24) | ((DWORD)font[13] << 16) | ((DWORD)font[14] << 8) | font[15];
    if(ok && base + 12 < size) {
        if(dib->isInvalid()) dib->sync();       //the pixels in memory are the current ones
        dst.bits    = (unsigned char *)ds.dsBm.bmBits;
        dst.width   = ds.dsBm.bmWidth;
        dst.height  = ds.dsBm.bmHeight;
        dst.pitch   = ds.dsBm.bmWidthBytes;
        dst.topDown = dib->isTopDown();
        ok = glyph634Draw(font, base, glyph, lf.lfHeight, fakeBold, fakeItalic,
                          lf.lfQuality != NONANTIALIASED_QUALITY, &dst, X, Y, GetTextColor(hdc));
        if(ok) dib->setDirty();                 //GDI takes them over before it uses the bitmap
    }
    else ok = FALSE;
    FontFileUnlock634();
    if(t634 < 12) {
        t634++;
        OdinTraceExt(ok ? "AA634" : "AA634-no", ((DWORD)glyph << 16) | (lf.lfHeight & 0xFFFF),
                     ((DWORD)(X & 0xFFFF) << 16) | (Y & 0xFFFF));
    }
    return ok;
}
