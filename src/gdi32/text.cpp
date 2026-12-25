/* $Id: text.cpp,v 1.45 2004-05-07 10:27:50 sandervl Exp $ */

/*
 * GDI32 text apis
 *
 * Based on Wine/ReWind code (objects\text.c, objects\font.c)
 *
 * Copyright 1993, 1994 Alexandre Julliard
 *           1997 Alex Korobka
 *
 * Copyright 1999-2000 Christoph Bratschi
 * Copyright 2002-2003 Innotek Systemberatung GmbH (sandervl@innotek.de)
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */
#include <os2win.h>
#include "paint338.h"

#include <stdlib.h>
#include <stdio.h>
#include <misc.h>
#include <string.h>
#include <float.h>
#include "oslibgpi.h"
#include <dcdata.h>
#include <unicode.h>
#include "dibsect.h"
#include "ft2supp.h"
#include "font.h"
#include <math.h>

#define DBG_LOCALLOG    DBG_text
#include "dbglocal.h"
#include "paint741.h"

#define ELLIPSIS    "..."
#define ELLIPSISLEN 3

//******************************************************************************
//******************************************************************************
CHAR getBrokenDBCS( LPCSTR strA, INT lenA )
{
    int i;

    for( i = 0; i < lenA; i++ )
        if( IsDBCSLeadByte( strA[ i ]))
            i++;

    if( lenA < i ) // terminated at DBCS lead byte
        return strA[ lenA ];

    return 0;
}
//******************************************************************************
//******************************************************************************
UINT WINAPI GetTextCharsetInfo(
    HDC hdc,          /* [in]  Handle to device context */
    LPFONTSIGNATURE fs, /* [out] Pointer to struct to receive data */
    DWORD flags)        /* [in]  Reserved - must be 0 */
{
    HGDIOBJ hFont;
    UINT charSet = DEFAULT_CHARSET;
    LOGFONTW lf;
    CHARSETINFO csinfo;

    dprintf(("GetTextCharsetInfo %x %x %x", hdc, fs, flags));

    hFont = GetCurrentObject(hdc, OBJ_FONT);
    if (hFont == 0)
        return(DEFAULT_CHARSET);
    if ( GetObjectW(hFont, sizeof(LOGFONTW), &lf) != 0 )
        charSet = lf.lfCharSet;

    if (fs != NULL) {
      if (!TranslateCharsetInfo((LPDWORD)charSet, &csinfo, TCI_SRCCHARSET))
           return  (DEFAULT_CHARSET);
      memcpy(fs, &csinfo.fs, sizeof(FONTSIGNATURE));
    }
    return charSet;
}
/***********************************************************************
 * GetTextCharset32 [GDI32.226]  Gets character set for font in DC
 *
 * NOTES
 *    Should it return a UINT32 instead of an INT32?
 *    => YES, as GetTextCharsetInfo returns UINT32
 *
 * RETURNS
 *    Success: Character set identifier
 *    Failure: DEFAULT_CHARSET
 */
UINT WINAPI GetTextCharset(HDC hdc) /* [in] Handle to device context */
{
    /* MSDN docs say this is equivalent */
    return GetTextCharsetInfo(hdc, NULL, 0);
}
//******************************************************************************
// todo: metafile support
//#undef INVERT
//#define INVERT_SETYINVERSION
//******************************************************************************
extern "C" VOID WIN32API OdinTraceExt(const char *tag, DWORD a, DWORD b);

//******************************************************************************
//Patch 366: ExtTextOutW(ETO_GLYPH_INDEX) is drawn as characters.
//
//LibreOffice lays text out itself (HarfBuzz) and draws every glyph with
//ExtTextOutW(..., ETO_GLYPH_INDEX, ...). FT2LIB's glyph-index drawing left
//black blocks on the screen (soff27.log, screenshot), GPI without FT2LIB took
//the glyph numbers as characters (boxes). Here the glyph numbers are turned
//back into characters through the 'cmap' table of the selected font and the
//ordinary character path draws them. A glyph without a character becomes a
//space. ODIN_GLYPHMAP=0 switches this off.
//******************************************************************************
typedef struct {
    HFONT  hFont;
    DWORD  cmapSize;
    char   face[64];
    WCHAR *rev;              //glyph id -> character, 65536 entries
                             //patch 703: 65536 more behind them, character -> glyph id
} GLYPHMAP366;

static GLYPHMAP366 glm366[8];
static int         glm366Next = 0;
static LONG        glm366Busy = 0;

static DWORD be32_366(const BYTE *p) { return ((DWORD)p[0] << 24) | ((DWORD)p[1] << 16) | ((DWORD)p[2] << 8) | p[3]; }
static WORD  be16_366(const BYTE *p) { return (WORD)((p[0] << 8) | p[1]); }

static void cmapFill366(const BYTE *d, DWORD n, WCHAR *rev)
{
    DWORD i, best = 0, bestScore = 0, numTables;

    if(n < 4) return;
    numTables = be16_366(d + 2);
    for(i = 0; i < numTables && 4 + 8 * i + 8 <= n; i++) {
        const BYTE *r = d + 4 + 8 * i;
        WORD  pid = be16_366(r), eid = be16_366(r + 2);
        DWORD off = be32_366(r + 4), score = 0;
        WORD  fmt;
        if(off + 2 > n) continue;
        fmt = be16_366(d + off);
        if(fmt == 12 && ((pid == 3 && eid == 10) || pid == 0)) score = 4;
        else if(fmt == 4 && pid == 3 && eid == 1)              score = 3;
        else if(fmt == 4 && pid == 0)                          score = 2;
        else if(fmt == 4 && pid == 3 && eid == 0)              score = 1;
        if(score > bestScore) { bestScore = score; best = off; }
    }
    if(!bestScore) return;

    if(be16_366(d + best) == 4) {
        const BYTE *t = d + best;
        DWORD segX2, seg, len;
        if(best + 14 > n) return;
        len   = be16_366(t + 2);
        segX2 = be16_366(t + 6);
        if(best + len > n || 16 + 4 * segX2 > len) return;
        for(seg = 0; seg < segX2 / 2; seg++) {
            WORD end   = be16_366(t + 14 + 2 * seg);
            WORD start = be16_366(t + 16 + segX2 + 2 * seg);
            WORD delta = be16_366(t + 16 + 2 * segX2 + 2 * seg);
            DWORD roOff = 16 + 3 * segX2 + 2 * seg;
            WORD ro    = be16_366(t + roOff);
            DWORD c;
            if(start > end) continue;
            for(c = start; c <= end && c != 0xFFFF; c++) {
                WORD g;
                if(ro == 0) g = (WORD)(c + delta);
                else {
                    DWORD gOff = roOff + ro + 2 * (c - start);
                    if(gOff + 2 > len) break;
                    g = be16_366(t + gOff);
                    if(g) g = (WORD)(g + delta);
                }
                if(g && !rev[g]) rev[g] = (WCHAR)c;
                if(g) rev[65536 + c] = (WCHAR)g;
            }
        }
    }
    else {      //format 12
        const BYTE *t = d + best;
        DWORD groups, k;
        if(best + 16 > n) return;
        groups = be32_366(t + 12);
        for(k = 0; k < groups && best + 16 + 12 * k + 12 <= n; k++) {
            DWORD start = be32_366(t + 16 + 12 * k), end = be32_366(t + 20 + 12 * k);
            DWORD g0 = be32_366(t + 24 + 12 * k), c;
            for(c = start; c <= end && c <= 0xFFFF; c++) {
                DWORD g = g0 + (c - start);
                if(g && g < 65536 && !rev[g]) rev[g] = (WCHAR)c;
                if(g && g < 65536) rev[65536 + c] = (WCHAR)g;
            }
        }
    }
}

//returns the reverse map for the font selected in hdc or NULL
static WCHAR *GlyphMap366(HDC hdc)
{
    HFONT hFont = (HFONT)GetCurrentObject(hdc, OBJ_FONT);
    char  face[64];
    DWORD size;
    int   i;
    BYTE *data;
    WCHAR *rev;
    static LONG t366 = 0;

    face[0] = 0;
    GetTextFaceA(hdc, sizeof(face) - 1, face);
    size = GetFontData(hdc, 0x70616D63 /* 'cmap' */, 0, NULL, 0);
    if(size == GDI_ERROR || size == 0 || size > 4 * 1024 * 1024) {
        if(t366 < 20) { t366++; OdinTraceExt("GLM366-nocmap", (DWORD)hFont, size); }
        return NULL;
    }
    for(i = 0; i < 8; i++) {
        if(glm366[i].rev && glm366[i].hFont == hFont && glm366[i].cmapSize == size &&
           !strcmp(glm366[i].face, face))
            return glm366[i].rev;
    }
    data = (BYTE *)malloc(size);
    if(!data) return NULL;
    if(GetFontData(hdc, 0x70616D63, 0, data, size) != size) {
        free(data);
        return NULL;
    }
    rev = (WCHAR *)calloc(2 * 65536, sizeof(WCHAR));
    if(!rev) { free(data); return NULL; }
    cmapFill366(data, size, rev);
    free(data);

    i = glm366Next;
    glm366Next = (glm366Next + 1) & 7;
    if(glm366[i].rev) free(glm366[i].rev);
    glm366[i].rev      = rev;
    glm366[i].hFont    = hFont;
    glm366[i].cmapSize = size;
    strcpy(glm366[i].face, face);
    if(t366 < 20) {
        DWORD k, m = 0;
        for(k = 0; k < 65536; k++) if(rev[k]) m++;
        t366++;
        OdinTraceExt("GLM366-map", size, m);
    }
    return rev;
}

//Patch 702: the characters of n glyphs, 0 where a glyph has none (for the widths, vistacompat.cpp)
extern "C" int OdinGlyphsToChars702(HDC hdc, const unsigned short *glyphs, int n, unsigned short *chars)
{
    WCHAR *rev;
    int    i;

    if(InterlockedExchange(&glm366Busy, 1)) return 0;
    rev = GlyphMap366(hdc);
    if(rev) for(i = 0; i < n; i++) chars[i] = rev[glyphs[i]];
    glm366Busy = 0;
    return rev != NULL;
}
//Patch 703: the glyphs of n characters. A font without a cmap (the bitmap and Type 1 fonts of OS/2) has no numbers
//for its glyphs: the character itself serves as number then, text output draws it the same way.
extern "C" int OdinCharsToGlyphs703(HDC hdc, const unsigned short *chars, int n, unsigned short *glyphs)
{
    WCHAR *rev = NULL;
    int    i, tries;

    for(tries = 0; tries < 200 && InterlockedExchange(&glm366Busy, 1); tries++) Sleep(1);
    if(tries < 200) {
        rev = GlyphMap366(hdc);
        for(i = 0; i < n; i++) glyphs[i] = rev ? rev[65536 + chars[i]] : chars[i];
        glm366Busy = 0;
    }
    else for(i = 0; i < n; i++) glyphs[i] = chars[i];
    return rev != NULL;
}
//maps cbCount glyph ids of src into out; FALSE when the font has no usable cmap
static BOOL GlyphsToChars366(HDC hdc, LPCWSTR src, UINT cbCount, WCHAR *out)
{
    const char *e = getenv("ODIN_GLYPHMAP");
    WCHAR *rev;
    UINT i;
    BOOL ok = FALSE;

    if(e && e[0] == '0') return FALSE;
    if(InterlockedExchange(&glm366Busy, 1)) return FALSE;    //another thread fills the cache
    rev = GlyphMap366(hdc);
    if(rev) {
        for(i = 0; i < cbCount; i++) {
            WCHAR c = rev[(WORD)src[i]];
            out[i] = c ? c : (WCHAR)' ';
        }
        ok = TRUE;
    }
    glm366Busy = 0;
    return ok;
}

//patch 634 (aatext634.cpp): one glyph drawn with smooth edges into a 32 bit DIB section
BOOL AAGlyphOut634(HDC hdc, pDCData pHps, int X, int Y, WORD glyph);

BOOL InternalTextOutAW(HDC hdc,int X,int Y,UINT fuOptions,
                       CONST RECT *lprc, LPCSTR lpszStringA, LPCWSTR lpszStringW,
                       INT cbCount,CONST INT *lpDx,BOOL IsExtTextOut, BOOL fUnicode)
{
  pDCData pHps = (pDCData)OSLibGpiQueryDCData(hdc);
  ULONG flOptions = 0;
  RECTLOS2 pmRect;
  POINTLOS2 ptl;
  LONG hits;
  RECT rect;

  if (!pHps || (cbCount < 0) || (((lpszStringA == NULL && !fUnicode) || (lpszStringW == NULL && fUnicode)) && (cbCount != 0)))
  {
        dprintf(("InternalTextOutA: invalid parameter"));
        OdinTraceExt("TXT195-badparam", (DWORD)hdc, (DWORD)pHps);
        OdinTraceExt("TXT195-badparam2", (DWORD)cbCount, (DWORD)(fUnicode ? (const void*)lpszStringW : (const void*)lpszStringA));
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
  }

  if(cbCount == -1) {
       if(fUnicode)
            cbCount = lstrlenW(lpszStringW);
       else cbCount = lstrlenA(lpszStringA);
  }

  if (cbCount > 512)
  {
        dprintf(("InternalTextOutA: invalid parameter cbCount"));
        OdinTraceExt("TXT195-count", (DWORD)hdc, (DWORD)cbCount);
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
  }
  if(fUnicode && lpszStringW && cbCount == 1 && fuOptions == ETO_GLYPH_INDEX && !lprc && !lpDx &&
     AAGlyphOut634(hdc, pHps, X, Y, lpszStringW[0]))
        return TRUE;
  WCHAR glyphChars366[512];
  if(fUnicode && lpszStringW && cbCount > 0 && (fuOptions & ETO_GLYPH_INDEX) &&
     GlyphsToChars366(hdc, lpszStringW, cbCount, glyphChars366))
  {
        static LONG c366 = 0;
        if(c366 < 30) {
            c366++;
            OdinTraceExt("GLM366-txt", ((DWORD)lpszStringW[0] << 16) | glyphChars366[0], cbCount);
        }
        lpszStringW = glyphChars366;
        fuOptions &= ~ETO_GLYPH_INDEX;
  }
  if (fuOptions & ~((UINT)(ETO_CLIPPED | ETO_OPAQUE | ETO_GLYPH_INDEX)))
  {
        dprintf(("InternalTextOutA: invalid fuOptions"));
        //ETO_GLYPH_INDEX, ETO_RTLLEADING, ETO_NUMERICSLOCAL, ETO_NUMERICSLATIN, ETO_IGNORELANGUAGE, ETO_PDY  are ignored
        return TRUE;
  }

#if defined(INVERT) && !defined(INVERT_SETYINVERSION)
  if(pHps->yInvert > 0) {
     Y = pHps->yInvert - Y;
  }
#endif

#ifdef INVERT_SETYINVERSION
  int oldyinv = GpiQueryYInversion(pHps->hps);
  Y = oldyinv - Y;
#endif

  // When using font association, the height of DBCS and SBCS chars may be different.
  // In this case, background color make stair below chars
  if( IsDBCSEnv() && !lprc && ( GetBkMode( hdc ) & OPAQUE ))
  {
      SIZE   size;
      TEXTMETRICA tmA;

      if( fUnicode )
        GetTextExtentPointW( hdc, lpszStringW, cbCount, &size );
      else
        GetTextExtentPointA( hdc, lpszStringA, cbCount, &size );

      GetTextMetricsA( hdc, &tmA );

      rect.left = X;
      rect.right = X + size.cx;
      rect.top = Y;
      rect.bottom = Y + tmA.tmHeight;

      lprc = &rect;
      fuOptions |= ETO_OPAQUE;
  }

  //CB: add metafile info

  if (lprc)
  {
    if (fuOptions)
    {
      MapWin32ToOS2Rect(*lprc,pmRect);
      if (excludeBottomRightPoint(pHps,(PPOINTLOS2)&pmRect) == 0)
      {
        dprintf(("InternalTextOutA: excludeBottomRightPoint returned 0"));
        return TRUE;
      }
#ifndef INVERT
#ifdef INVERT_SETYINVERSION
      if (oldyinv) {
          int temp       = oldyinv - pmRect.yTop;
          pmRect.yTop    = oldyinv - pmRect.yBottom;
          pmRect.yBottom = temp;
      }
#else
      if (pHps->yInvert > 0) {
          int temp       = pHps->yInvert - pmRect.yTop;
          pmRect.yTop    = pHps->yInvert - pmRect.yBottom;
          pmRect.yBottom = temp;
      }
#endif
#endif

      if (fuOptions & ETO_CLIPPED) flOptions |= CHSOS_CLIP;
      if (fuOptions & ETO_OPAQUE)  flOptions |= CHSOS_OPAQUE;
    }
  }
  else
  {
    if (fuOptions & ~ETO_GLYPH_INDEX)
    {
        dprintf(("InternalTextOutA: ERROR_INVALID_PARAMETER"));
        OdinTraceExt("TXT195-opts-norect", (DWORD)hdc, (DWORD)fuOptions);
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
  }

  if((lpszStringA || lpszStringW) && cbCount) {
      DIBSECTION_CHECK_IF_DIRTY(hdc);
  }

  if (cbCount == 0)
  {
    if (fuOptions & ETO_OPAQUE)
    {
//SvL: This doesn't seem to work (anymore). Look at MFC apps for the missing border
//     between menu & button bar (all white). (e.g. odin app & acrobat reader 4.05)
#if 0
        lpszString = " ";
        cbCount = 1;
        flOptions |= CHSOS_CLIP;
#else
        HBRUSH hbrush = CreateSolidBrush(GetBkColor(hdc));
        HBRUSH oldbrush;

        oldbrush = SelectObject(hdc, hbrush);
        FillRect(hdc, lprc, hbrush);
        SelectObject(hdc, oldbrush);
        DeleteObject(hbrush);

        DIBSECTION_MARK_INVALID(hdc);

        return TRUE;
#endif
    }
    else {
        dprintf(("InternalTextOutA: cbCount == 0"));
        return TRUE;
    }
  }

#ifdef INVERT_SETYINVERSION
  GpiEnableYInversion(pHps->hps, 0);
#endif

  if (lpDx)
    flOptions |= CHSOS_VECTOR;

  if (!getAlignUpdateCP(pHps))
  {
    ptl.x = X;
    ptl.y = Y;

    flOptions |= CHSOS_LEAVEPOS;
  }
  else OSLibGpiQueryCurrentPosition(pHps,&ptl);

  UINT align = GetTextAlign(hdc);

#if 0
  //SvL: This code is broken. TODO: Investigate
  //CB: TA_RIGHT not supported by PM, only TA_CENTER and TA_LEFT
  if ((align & 0x6) == TA_RIGHT)
  {
    BOOL rc;
    PPOINTLOS2 pts = (PPOINTLOS2)malloc((cbCount+1)*sizeof(POINTLOS2));

    rc = OSLibGpiQueryCharStringPosAt(pHps,&ptl,flOptions & CHSOS_VECTOR,cbCount,lpszString,lpDx,pts);
    if(rc) {
        for(int i=0;i<cbCount+1;i++) {
            dprintf(("OSLibGpiQueryCharStringPosAt %d (%d,%d)", pts[i].x, pts[i].y));
        }
        ptl.x -= pts[cbCount].x-pts[0].x;
    }
    free(pts);
  }
#endif

  if (lprc && ((align & 0x18) == TA_BASELINE) && (flOptions & CHSOS_OPAQUE))
  {
    //CB: if TA_BASELINE is set, GPI doesn't fill rect
    //    TA_BOTTOM fills rect
    //Switching the alignment to TA_BOTTOM puts the descender line (instead of the
    //baseline) at Y, which draws all the text about one descent too high (the first
    //line of a Scintilla editor is clipped by its border). Fill the rectangle
    //ourselves and keep the baseline alignment.
    HBRUSH hbrBk  = CreateSolidBrush(GetBkColor(hdc));
    FillRect(hdc, lprc, hbrBk);
    DeleteObject(hbrBk);
    flOptions &= ~CHSOS_OPAQUE;
  }

#ifdef INVERT
  ptl.y += getWorldYDeltaFor1Pixel(pHps);
#else
  ptl.y -= getWorldYDeltaFor1Pixel(pHps);

  int vertAdjust = 0;
  if ((pHps->taMode & 0x18) != TA_TOP)
  {
      vertAdjust = OSLibGpiQueryFontMaxHeight(pHps->hps);
  }
  ptl.y -= vertAdjust;
#endif

  {   //patch 358 (diagnostic): the first calls of text output (options, count, first two characters/glyphs)
      static LONG n358 = 0;
      if(n358 < 60 && cbCount > 0 && (fUnicode ? lpszStringW != NULL : lpszStringA != NULL)) {
          DWORD c0, c1;
          if(fUnicode) { c0 = lpszStringW[0]; c1 = cbCount > 1 ? lpszStringW[1] : 0; }
          else         { c0 = (BYTE)lpszStringA[0]; c1 = cbCount > 1 ? (BYTE)lpszStringA[1] : 0; }
          n358++;
          OdinTraceExt(fUnicode ? "TXT358-W" : "TXT358-A", ((DWORD)fuOptions << 16) | ((DWORD)cbCount & 0xFFFF), (c1 << 16) | c0);
      }
  }

  if(fUnicode)
       hits = FT2Module.Ft2CharStringPosAtW(pHps->hps,&ptl,&pmRect,flOptions,cbCount,lpszStringW,lpDx, fuOptions & ETO_GLYPH_INDEX);
  else
  {
       INT *lpDxNew = NULL;

       // KOMH : OS/2 uses width of lead byte for whole DBCS width and is not concerned about
       //        trail byte, while Win can apportion width between lead byte and trail byte
       if( IsDBCSEnv() && lpDx  )
       {
            int i;

            lpDxNew = ( INT * )malloc(( cbCount + 1 ) * sizeof( INT )); // 1 for broken DBCS char
            for( i = 0; i < cbCount; i++ )
            {
                lpDxNew[ i ] = lpDx[ i ];
                if( IsDBCSLeadByte( lpszStringA[ i ] ))
                {
                    lpDxNew[ i ] += lpDx[ i + 1 ];
                    lpDxNew[ ++i ] = 0; // for the sake of possibility
                }
            }

            lpDx = lpDxNew;
       }

       hits = FT2Module.Ft2CharStringPosAtA(pHps->hps,&ptl,&pmRect,flOptions,cbCount,lpszStringA,lpDx, fuOptions & ETO_GLYPH_INDEX);

       if( lpDxNew )
            free( lpDxNew );
  }

  {   static LONG h358 = 0;
      if(h358 < 40) { h358++; OdinTraceExt("TXT358-hits", (DWORD)hits, (DWORD)cbCount); }
  }

  if(hits == GPIOS_ERROR) {
      dprintf(("InternalTextOutA: OSLibGpiCharStringPosAt returned GPIOS_ERROR"));
      OdinTraceExt("TXT195-gpierr", (DWORD)hdc, (DWORD)cbCount);
      OdinTraceExt("TXT195-gpierr2", (DWORD)pHps->hps, (DWORD)flOptions);
      {
          ULONG e196, l196, m196, c196;
          OSLibGpiTxt196(pHps->hps, &e196, &l196, &m196, &c196);
          OdinTraceExt("TXT196-pmerr", e196, l196);
          OdinTraceExt("TXT196-font", m196, c196);
          OdinTraceExt("TXT196-pos", (DWORD)ptl.x, (DWORD)ptl.y);
          OdinTraceExt("TXT196-opt", (DWORD)fuOptions, (DWORD)GetTextAlign(hdc));
          OdinTraceExt("TXT196-str", fUnicode ? (DWORD)(lpszStringW ? lpszStringW[0] | (lpszStringW[1] << 16) : 0)
                                              : (DWORD)(lpszStringA ? *(const DWORD *)lpszStringA : 0), fUnicode);
          OdinTraceExt("TXT196-menu", (DWORD)(pHps->taMode), (DWORD)lprc);
      }
      //ODIN 201: FT2 returns GPIOS_ERROR although the text is drawn
      //(Papyrus: first TextOutW at start). Treat as success like Windows
      //would for a drawn string; the trace lines above stay for diagnosis.
      SetLastError(ERROR_SUCCESS);
  }

  if (getAlignUpdateCP(pHps))
  {
      OSLibGpiQueryCurrentPosition(pHps,&ptl);
      ptl.y -= getWorldYDeltaFor1Pixel(pHps);
#ifndef INVERT
      ptl.y += vertAdjust;
#endif
      OSLibGpiSetCurrentPosition(pHps,&ptl);
  }

#ifdef INVERT_SETYINVERSION
  GpiEnableYInversion(pHps->hps, oldyinv);
#endif

  DIBSECTION_MARK_INVALID(hdc);

  return TRUE;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API ExtTextOutA(HDC hdc,int X,int Y,UINT fuOptions,CONST RECT *lprc,LPCSTR lpszString,UINT cbCount,CONST INT *lpDx)
{
    if(lprc && (fuOptions & 2)) PAINT741("GP741-textopaque", hdc, lprc->left, lprc->top, lprc->right, lprc->bottom, cbCount);
    Paint338Scope paint338("P3388");
  BOOL  rc;
  SIZE  size;
  int   newy;

  if(lprc)
  {
        dprintf(("GDI32: ExtTextOutA %x %.*s (%d,%d) %x %d %x rect (%d,%d)(%d,%d)", hdc, cbCount, lpszString, X, Y, fuOptions, cbCount, lpDx, lprc->left, lprc->top, lprc->right, lprc->bottom));
  }
  else  dprintf(("GDI32: ExtTextOutA %x %.*s (%d,%d) %x %d %x", hdc, cbCount, lpszString, X, Y, fuOptions, cbCount, lpDx));

  if(lpDx) {
      for(int i=0;i<cbCount;i++) {
          dprintf2(("Inc %d", lpDx[i]));
      }
  }

  rc = InternalTextOutAW(hdc, X, Y, fuOptions, lprc, lpszString, NULL, cbCount, lpDx, TRUE, FALSE);

  return(rc);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API ExtTextOutW(HDC hdc,int X,int Y,UINT fuOptions,CONST RECT *lprc,LPCWSTR lpszString,UINT cbCount,CONST int *lpDx)
{
    if(lprc && (fuOptions & 2)) PAINT741("GP741-textopaque", hdc, lprc->left, lprc->top, lprc->right, lprc->bottom, cbCount);
    Paint338Scope paint338("P3388");
  if(lprc) {
        dprintf(("GDI32: ExtTextOutW %x %.*ls (%d,%d) %x %d %x rect (%d,%d)(%d,%d)", hdc, cbCount, lpszString, X, Y, fuOptions, cbCount, lpDx, lprc->left, lprc->top, lprc->right, lprc->bottom));
  }
  else  dprintf(("GDI32: ExtTextOutW %x %.*ls (%d,%d) %x %d %x", hdc, cbCount, lpszString, X, Y, fuOptions, cbCount, lpDx));

  return InternalTextOutAW(hdc, X, Y, fuOptions, lprc, NULL, lpszString, cbCount, lpDx, TRUE, TRUE);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API TextOutA(HDC hdc,int nXStart,int nYStart,LPCSTR lpszString,int cbString)
{
    Paint338Scope paint338("P3388");
   dprintf(("GDI32: TextOutA %x (%d,%d) %d %.*s", hdc, nXStart, nYStart, cbString, cbString, lpszString));
   return InternalTextOutAW(hdc,nXStart,nYStart,0,NULL,lpszString,NULL,cbString,NULL,FALSE, FALSE);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API TextOutW(HDC hdc,int nXStart,int nYStart,LPCWSTR lpszString,int cbString)
{
    Paint338Scope paint338("P3388");
   dprintf(("GDI32: TextOutW %x (%d,%d) %d %.*ls", hdc, nXStart, nYStart, cbString, cbString, lpszString));
   return InternalTextOutAW(hdc,nXStart,nYStart,0,NULL, NULL, lpszString,cbString,NULL,FALSE, TRUE);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API PolyTextOutA(HDC hdc,POLYTEXTA *pptxt,int cStrings)
{
  dprintf(("GDI32: PolyTextOutA %x %x %d", hdc, pptxt, cStrings));

  for (INT x = 0;x < cStrings;x++)
  {
      BOOL rc;

      rc = ExtTextOutA(hdc,pptxt[x].x,pptxt[x].y,pptxt[x].uiFlags,&pptxt[x].rcl,pptxt[x].lpstr, pptxt[x].n,pptxt[x].pdx);
      if (!rc) return FALSE;
  }

  return TRUE;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API PolyTextOutW(HDC hdc,POLYTEXTW *pptxt,int cStrings)
{
  dprintf(("GDI32: PolyTextOutW %x %x %d", hdc, pptxt, cStrings));

  for (INT x = 0;x < cStrings;x++)
  {
      BOOL rc;

      rc = ExtTextOutW(hdc,pptxt[x].x,pptxt[x].y,pptxt[x].uiFlags,&pptxt[x].rcl, pptxt[x].lpstr,pptxt[x].n,pptxt[x].pdx);
      if (!rc) return FALSE;
  }

  return TRUE;
}
//******************************************************************************
// Note: GetTextExtentPoint behaves differently under certain circumstances
//       compared to GetTextExtentPoint32 (due to bugs).
//       We are treating both as the same thing which is not entirely correct.
//
//******************************************************************************
BOOL WIN32API GetTextExtentPointA(HDC hdc, LPCTSTR lpsz, int cbString,
                                  LPSIZE lpsSize)
{
   BOOL ret = FALSE;
   INT  wlen;
   LPWSTR p;
   CHAR brokenDBCS = 0;

   if( IsDBCSEnv())
      brokenDBCS = getBrokenDBCS( lpsz, cbString );

   if( brokenDBCS )
      cbString--;

   p = FONT_mbtowc(hdc, lpsz, cbString, &wlen, NULL);
   if (p) {
       ret = GetTextExtentPointW( hdc, p, wlen, lpsSize );
       // For broken DBCS. Correct for FIXED WIDTH, but approx. for VARIABLE WIDTH
       if( brokenDBCS )
       {
          TEXTMETRICA tmA;

          GetTextMetricsA( hdc, &tmA );
          lpsSize->cx += tmA.tmAveCharWidth;

          if( cbString == 0 )
            lpsSize->cy = tmA.tmHeight;
       }

       HeapFree( GetProcessHeap(), 0, p );
   }
   else DebugInt3();
   return ret;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API GetTextExtentPointW(HDC    hdc,
                                  LPCWSTR lpString,
                                  int    cbString,
                                  PSIZE  lpSize)
{
   BOOL       rc;
   POINTLOS2  widthHeight = { 0, 0};
   pDCData    pHps = (pDCData)OSLibGpiQueryDCData((HPS)hdc);

   dprintf(("GDI32: GetTextExtentPointW %.*ls", cbString, lpString));
   if(pHps == NULL)
   {
      SetLastError(ERROR_INVALID_HANDLE);
      return FALSE;
   }

   if(lpString == NULL || cbString < 0 || lpSize == NULL)
   {
      SetLastError(ERROR_INVALID_PARAMETER);
      return FALSE;
   }

   lpSize->cx = 0;
   lpSize->cy = 0;

   // Verified with NT4, SP6
   if(cbString == 0)
   {
      dprintf(("!WARNING!: GDI32: GetTextExtentPointW invalid parameter!"));
      SetLastError(ERROR_SUCCESS);
      return TRUE;
   }

   if(pHps->isPrinter)
       ReallySetCharAttrs(pHps);

   if(cbString > 512)
   {
      DWORD cbStringNew;
      SIZE  newSize;

      dprintf(("WARNING: string longer than 512 chars; splitting up"));
      while(cbString) {
         cbStringNew = min(500, cbString);
         rc = GetTextExtentPointW(hdc, lpString, cbStringNew, &newSize);
         if(rc == FALSE) {
             return FALSE;
         }
         lpSize->cx += newSize.cx;
         lpSize->cy  = max(newSize.cy, lpSize->cy);
         lpString    += cbStringNew;
         cbString -= cbStringNew;
      }
      return TRUE;
   }

   rc = FT2Module.Ft2GetTextExtentW(pHps->hps, cbString, lpString, &widthHeight);
   if(rc == FALSE)
   {
      SetLastError(ERROR_INVALID_PARAMETER);    //todo wrong error
      return FALSE;
   }
   lpSize->cx = widthHeight.x;
   lpSize->cy = widthHeight.y;

   if(pHps && pHps->isPrinter && pHps->hdc)
   {//scale for printer dcs
       LONG alArray[2];

       if(OSLibDevQueryCaps(pHps, OSLIB_CAPS_HORIZONTAL_RESOLUTION, 2, &alArray[0]))
           lpSize->cx = lpSize->cx * alArray[0] / alArray[1];
   }

   dprintf(("GDI32: GetTextExtentPointW %x %ls %d returned %d (%d,%d)", hdc, lpString, cbString, rc, lpSize->cx, lpSize->cy));
   SetLastError(ERROR_SUCCESS);
   return TRUE;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API GetTextExtentPoint32A( HDC hdc, LPCSTR lpsz, int cbString, PSIZE  lpSize)
{
    Paint338Scope paint338("P3389");
    return GetTextExtentPointA(hdc, lpsz, cbString, lpSize);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API GetTextExtentPoint32W(HDC hdc, LPCWSTR lpsz, int cbString, PSIZE lpSize)
{
    Paint338Scope paint338("P3389");
    return GetTextExtentPointW(hdc, lpsz, cbString, lpSize);
}

typedef BOOL ( WIN32API *PFN_GETTEXTEXTENTPOINT32 )( HDC, PVOID, INT, LPSIZE );

BOOL InternalGetTextExtentExPointAW(HDC hdc,
                                    PVOID   str,
                                    INT     count,
                                    INT     maxExt,
                                    LPINT   lpnFit,
                                    LPINT   alpDx,
                                    LPSIZE  size,
                                    BOOL    fUnicode)
{
    int i, nFit;
    SIZE tSize;
    BOOL ret = FALSE;

    PFN_GETTEXTEXTENTPOINT32 pfnGetTextExtentPoint32;

    if( fUnicode )
        pfnGetTextExtentPoint32 = ( PFN_GETTEXTEXTENTPOINT32 )GetTextExtentPoint32W;
    else
        pfnGetTextExtentPoint32 = ( PFN_GETTEXTEXTENTPOINT32 )GetTextExtentPoint32A;

    size->cx = size->cy = nFit = i = 0;

    if( lpnFit && !alpDx && count > 0 )
    {
        // Only the number of fitting characters is wanted (DrawText with
        // word wrap asks this for every line): binary search instead of
        // measuring every prefix one by one, which made dialog texts appear
        // line by line. Extents grow with the length.
        int lo = 0, hi = count;
        if( !pfnGetTextExtentPoint32( hdc, str, count, size )) goto done;
        if( size->cx <= maxExt )
            nFit = count;
        else
        {
            while( lo < hi )            // largest n with extent(n) <= maxExt
            {
                int mid = ( lo + hi + 1 ) / 2;
                if( !pfnGetTextExtentPoint32( hdc, str, mid, &tSize )) goto done;
                if( tSize.cx <= maxExt ) lo = mid;
                else                     hi = mid - 1;
            }
            nFit = lo;
        }
        *lpnFit = nFit;
        ret = TRUE;
        goto done;
    }

    if( lpnFit || alpDx )
    {
        for( i = 1; i <= count; i++ )
        {
            if( !pfnGetTextExtentPoint32( hdc, str, i, &tSize )) goto done;

            if( lpnFit && ( maxExt < tSize.cx ))
                break;

            if( alpDx )
                alpDx[ nFit ] = tSize.cx;

            nFit++;
        }
    }

    if(( count > 0 ) && ( i >= count ))
    {
        size->cx = tSize.cx;
        size->cy = tSize.cy; // The height of a font is constant.
    }
    else if( !pfnGetTextExtentPoint32( hdc, str, count, size )) goto done;

    if(lpnFit) *lpnFit = nFit;
    ret = TRUE;

    dprintf(("returning %d %ld x %ld\n",nFit,size->cx,size->cy));

done:
    return ret;
}

//******************************************************************************
//******************************************************************************
BOOL WIN32API GetTextExtentExPointA(HDC hdc,
                                    LPCSTR  str,
                                    int     count,
                                    int     maxExt,
                                    LPINT   lpnFit,
                                    LPINT   alpDx,
                                    LPSIZE  size)
{
    return InternalGetTextExtentExPointAW( hdc, ( PVOID )str, count, maxExt, lpnFit, alpDx, size, FALSE );
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API GetTextExtentExPointW(HDC hdc,
                                    LPCWSTR str,
                                    int     count,
                                    int     maxExt,
                                    LPINT   lpnFit,
                                    LPINT   alpDx,
                                    LPSIZE  size)
{
    return InternalGetTextExtentExPointAW( hdc, ( PVOID )str, count, maxExt, lpnFit, alpDx, size, TRUE );
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API GetCharWidth32A( HDC hdc, UINT iFirstChar, UINT iLastChar, PINT pWidthArray)
{
    BOOL ret = FALSE;

    for (int i = iFirstChar; i <= iLastChar; i++)
    {
        SIZE size;
        CHAR c = i;

        if (GetTextExtentPointA(hdc, &c, 1, &size))
        {
            pWidthArray[i-iFirstChar] = size.cx;
            // at least one character was processed
            ret = TRUE;
        }
        else
        {
            // default value for unprocessed characters
            pWidthArray[i-iFirstChar] = 0;
        }

        dprintf2(("Char 0x%x('%c') -> width %d", i, i<256? i: '.', pWidthArray[i-iFirstChar]));
    }

    return ret;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API GetCharWidth32W(HDC hdc, UINT iFirstChar, UINT iLastChar, PINT pWidthArray)
{
    BOOL ret = FALSE;

    for (int i = iFirstChar; i <= iLastChar; i++)
    {
        SIZE size;
        WCHAR wc = i;

        if (GetTextExtentPointW(hdc, &wc, 1, &size))
        {
            pWidthArray[i-iFirstChar] = size.cx;
            // at least one character was processed
            ret = TRUE;
        }
        else
        {
            // default value for unprocessed characters
            pWidthArray[i-iFirstChar] = 0;
        }

        dprintf2(("Char 0x%x('%c') -> width %d", i, i<256? i: '.', pWidthArray[i-iFirstChar]));
    }

    return ret;
}
//******************************************************************************
// GetStringWidthW
//
// Return the width of each character in the string
//
// Parameters:
//    HDC    hdc            - device context handle
//    LPWSTR lpszString     - unicod string pointer
//    UINT   cbString       - number of valid characters in string
//    PINT   pWidthArray    - array that receives the character width (must be
//                            large enough to contain cbString elements
//
// Returns:
//    FALSE                 - failure
//    TRUE                  - success
//
//******************************************************************************
BOOL WIN32API GetStringWidthW(HDC hdc, LPWSTR lpszString, UINT cbString, PINT pWidthArray)
{
    return FT2Module.Ft2GetStringWidthW(hdc, lpszString, cbString, pWidthArray);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API GetCharWidthFloatA(HDC hdc, UINT iFirstChar, UINT iLastChar, PFLOAT pxBUffer)
{
    dprintf(("ERROR: GDI32: GetCharWidthFloatA, not implemented\n"));
    DebugInt3();
    return(FALSE);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API GetCharWidthFloatW(HDC hdc, UINT iFirstChar, UINT iLastChar, PFLOAT pxBUffer)
{
    dprintf(("ERROR: GDI32: GetCharWidthFloatW, not implemented\n"));
    DebugInt3();
    return(FALSE);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API GetCharABCWidthsA(HDC hdc, UINT firstChar, UINT lastChar, LPABC abc)
{
    if(FT2Module.isEnabled() == FALSE)
    {//fallback method
        return O32_GetCharABCWidths(hdc, firstChar, lastChar, abc);
    }

    INT i, wlen, count = (INT)(lastChar - firstChar + 1);
    LPSTR str;
    LPWSTR wstr;
    BOOL ret = TRUE;

    if(count <= 0) {
        dprintf(("ERROR: Invalid parameter!!"));
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    str = (LPSTR)HeapAlloc(GetProcessHeap(), 0, count);
    for(i = 0; i < count; i++)
    str[i] = (BYTE)(firstChar + i);

    wstr = FONT_mbtowc(hdc, str, count, &wlen, NULL);

    for(i = 0; i < wlen; i++)
    {
    if(!GetCharABCWidthsW(hdc, wstr[i], wstr[i], abc))
    {
        ret = FALSE;
        break;
    }
    abc++;
    }

    HeapFree(GetProcessHeap(), 0, str);
    HeapFree(GetProcessHeap(), 0, wstr);

    return ret;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API GetCharABCWidthsW( HDC hdc, UINT firstChar, UINT lastChar, LPABC abc)
{
    if(FT2Module.isEnabled() == FALSE)
    {//no fallback method (yet)
        DebugInt3();
        return FALSE;
    }

    int i;
    GLYPHMETRICS gm;

    for (i=firstChar;i<=lastChar;i++)
    {
        if(GetGlyphOutlineW(hdc, i, GGO_METRICS, &gm, 0, NULL, NULL) == GDI_ERROR)
        {
            dprintf(("ERROR: GetGlyphOutlineW failed!!"));
            return FALSE;
        }
        abc[i-firstChar].abcA = gm.gmptGlyphOrigin.x;
        abc[i-firstChar].abcB = gm.gmBlackBoxX;
        abc[i-firstChar].abcC = gm.gmCellIncX - gm.gmptGlyphOrigin.x - gm.gmBlackBoxX;
        dprintf2(("GetCharABCWidthsW %d (%d,%d,%d)", i, abc[i-firstChar].abcA, abc[i-firstChar].abcB, abc[i-firstChar].abcC));
    }
    return TRUE;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API GetCharABCWidthsFloatA(HDC hdc, UINT iFirstChar, UINT iLastChar, LPABCFLOAT pxBUffer)
{
    WCHAR wc;
    char  ch;

    if(!hdc || !pxBUffer || iLastChar < iFirstChar || iLastChar > 255) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    for(UINT i = iFirstChar; i <= iLastChar; i++) {
        ch = (char)i;
        if(!MultiByteToWideChar(CP_ACP, 0, &ch, 1, &wc, 1)) wc = (WCHAR)i;
        if(!GetCharABCWidthsFloatW(hdc, wc, wc, &pxBUffer[i - iFirstChar])) return FALSE;
    }
    return TRUE;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API GetCharABCWidthsFloatW(HDC hdc,
                                     UINT iFirstChar,
                                     UINT iLastChar,
                                     LPABCFLOAT pxBUffer)
{
    /* patch 648: was a stub that left the buffer untouched. Qt 4 takes the size of the characters of
     * bitmap fonts (WarpSans) from here and drew no text at all. A bitmap font has no outline: the
     * whole cell counts as B then, A and C are 0, as Windows reports it for its raster fonts. */
    static const MAT2 mat = { {0,1}, {0,0}, {0,0}, {0,1} };

    if(!hdc || !pxBUffer || iLastChar < iFirstChar) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    for(UINT i = iFirstChar; i <= iLastChar; i++) {
        LPABCFLOAT p = &pxBUffer[i - iFirstChar];
        GLYPHMETRICS gm;
        if(FT2Module.isEnabled() && GetGlyphOutlineW(hdc, i, GGO_METRICS, &gm, 0, NULL, &mat) != GDI_ERROR) {
            p->abcfA = (float)gm.gmptGlyphOrigin.x;
            p->abcfB = (float)gm.gmBlackBoxX;
            p->abcfC = (float)((int)gm.gmCellIncX - (int)gm.gmptGlyphOrigin.x - (int)gm.gmBlackBoxX);
        }
        else {
            INT width = 0;
            if(!GetCharWidth32W(hdc, i, i, &width)) width = 0;
            p->abcfA = 0;
            p->abcfB = (float)width;
            p->abcfC = 0;
        }
    }
    return TRUE;
}
//******************************************************************************
//******************************************************************************

