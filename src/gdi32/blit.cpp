/* $Id: blit.cpp,v 1.51 2004-03-24 16:55:35 sandervl Exp $ */

/*
 * GDI32 blit code
 *
 * Copyright 1998 Sander van Leeuwen (sandervl@xs4all.nl)
 * Copyright 1998 Patrick Haller
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */
#include <stdio.h>
#include <os2win.h>
#include "paint338.h"

#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <cpuhlp.h>
#include <winuser32.h>
#include <dbglog.h>
#include "oslibgpi.h"
#include <dcdata.h>
#include "dibsect.h"
volatile ULONG *g_paintEpoch599 = NULL;         /* 599 */
volatile ULONG *g_holdUntil625  = NULL;         /* 625: dibsect.cpp */
#include "rgbcvt.h"

#define DBG_LOCALLOG	DBG_blit
#include "dbglocal.h"
#include "paint741.h"
#include "gdtrace.h"

static ULONG QueryPaletteSize(BITMAPINFOHEADER *pBHdr);
ULONG CalcBitmapSize(ULONG cBits, LONG cx, LONG cy);

#ifdef DEBUG
void dumpBitmapBytes (char *name, int width, int height, char *bits)
{
    int i;
    char buf[4096];
    char *p = &buf[0];
    
    dprintf(("%s:\n", name));
    
    for (i = 0; i < width * height; i++)
    {
        if (i % width == 0)
        {
             if (i > 0)
             {
                 dprintf(("%s\n", buf));
                 p = &buf[0];
             }
             
             sprintf(p, "%2.2d:", i / width);
             p += strlen (p);
        }
        
        sprintf(p, " %2.2x", bits[i]);
        p += strlen (p);
    }
    
    dprintf(("%s\n", buf));
}
#else
#define dumpBitmapBytes(a, b, c)
#endif
//******************************************************************************
// Timing diagnostics: how much time per second goes into the blits (with logs
// only). One PERF-gdi line per second of activity: calls, total and maximum
// microseconds.
//******************************************************************************
static long long perfLI(const LARGE_INTEGER &x) { return ((long long)x.HighPart << 32) | x.LowPart; }
static long long perfFreq = 0, perfWinStart = 0;
static DWORD perfCalls = 0, perfTotalUs = 0, perfMaxUs = 0;
struct GdiPerfScope
{
    LARGE_INTEGER t0;
    GdiPerfScope()  { QueryPerformanceCounter(&t0); }
    ~GdiPerfScope()
    {
        LARGE_INTEGER li;
        long long t1;
        DWORD us;
        if(!perfFreq) { QueryPerformanceFrequency(&li); perfFreq = perfLI(li); }
        if(perfFreq <= 0) return;
        QueryPerformanceCounter(&li);
        t1 = perfLI(li);
        us = (DWORD)((t1 - perfLI(t0)) * 1000000 / perfFreq);
        perfCalls++;
        perfTotalUs += us;
        if(us > perfMaxUs) perfMaxUs = us;
        if(!perfWinStart) perfWinStart = t1;
        if(t1 - perfWinStart >= perfFreq) {
            OdinTraceExt("PERF-gdi", perfCalls, perfTotalUs);
            OdinTraceExt("PERF-gdi-max", perfMaxUs, 0);
            perfCalls = perfTotalUs = perfMaxUs = 0;
            perfWinStart = t1;
        }
    }
};
static DWORD perfNowUs(void)
{
    return 0;   //timing diagnostics switched off
#if 0
    LARGE_INTEGER li;
    if(!perfFreq) { QueryPerformanceFrequency(&li); perfFreq = perfLI(li); }
    if(perfFreq <= 0) return 0;
    QueryPerformanceCounter(&li);
    long long t = perfLI(li);
    return (DWORD)((t / perfFreq) * 1000000LL + (t % perfFreq) * 1000000LL / perfFreq);
#endif
}
static int perfBltTrace = 300;
//******************************************************************************
//Patch 643: DIBSection::BitBlt takes the source position in pixels of the bitmap, the
//program gives it in coordinates of the source DC. They differ when the program moved the
//origin of that DC, as it does to draw only a part of a window into a small DIB section
//(PDF-XChange Viewer: origin (-69,-1), then BitBlt from (69,1)). Without this the picture
//was shifted and cut at the right by that much, or not drawn at all.
//******************************************************************************
static void sourceToPixels643(HDC hdcSrc, int *px, int *py)
{
    POINT vp, wp;

    if(GetMapMode(hdcSrc) != MM_TEXT) return;
    if(!GetViewportOrgEx(hdcSrc, &vp) || !GetWindowOrgEx(hdcSrc, &wp)) return;
    if(vp.x == wp.x && vp.y == wp.y) return;
    {
        GD_TRACE_FIRST(100) OdinTraceExt("GDI-srcorg", GD_XY(*px, *py), GD_XY(vp.x - wp.x, vp.y - wp.y));
    }
    *px += vp.x - wp.x;
    *py += vp.y - wp.y;
}
//******************************************************************************
//Patch 693: copying a color picture into a monochrome bitmap makes a mask on Windows: every pixel that has
//the background color of the source DC becomes 1, all others 0. PM takes the nearest of black and white
//for DIB sections instead, so a mask made for any other color than white was wrong (the red around the
//buttons of Eclipse, its color for "transparent").
//******************************************************************************
static BOOL MonoFromDib693(DIBSection *dsect, HDC hdcDest, int xDest, int yDest, int w, int h, HDC hdcSrc, int x, int y)
{
    pDCData pHps = (pDCData)OSLibGpiQueryDCData((HPS)hdcDest);
    HGDIOBJ hbmDest;
    BITMAP  bm;
    BYTE   *bits;
    BOOL    ret = FALSE;

    if(!pHps || !pHps->isMemoryPS || w <= 0 || h <= 0 || w > 4096 || h > 4096) return FALSE;
    if(DIBSection::findHDC(hdcDest)) return FALSE;
    hbmDest = GetCurrentObject(hdcDest, OBJ_BITMAP);
    bm.bmBitsPixel = 0; bm.bmPlanes = 0;
    if(!hbmDest || !GetObjectA(hbmDest, sizeof(bm), &bm) || bm.bmBitsPixel != 1 || bm.bmPlanes != 1) return FALSE;

    bits = (BYTE *)malloc(((w + 15) / 16) * 2 * h);
    if(!bits) return FALSE;
    if(dsect->MonoBits693(x, y, w, h, GetBkColor(hdcSrc), bits)) {
        HBITMAP hbm = CreateBitmap(w, h, 1, 1, bits);
        HDC     hdc = CreateCompatibleDC(0);
        if(hbm && hdc) {
            HGDIOBJ hOld = SelectObject(hdc, hbm);
            ret = O32_BitBlt(hdcDest, xDest, yDest, w, h, hdc, 0, 0, SRCCOPY);
            SelectObject(hdc, hOld);
            GD_TRACE_FIRST(20) OdinTraceExt("GDI-mono693", GD_XY(w, h), GetBkColor(hdcSrc));
        }
        if(hdc) DeleteDC(hdc);
        if(hbm) DeleteObject(hbm);
    }
    free(bits);
    return ret;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API StretchBlt(HDC hdcDest, int nXOriginDest, int nYOriginDest,
                         int nWidthDest, int nHeightDest,
                         HDC hdcSrc, int nXOriginSrc, int nYOriginSrc,
                         int nWidthSrc, int nHeightSrc, DWORD dwRop)
{
    PAINT741("GP741-stretchblt", hdcDest, nXOriginDest, nYOriginDest, nWidthDest, nHeightDest, dwRop);
    Paint338Scope paint338("P3381", paint338Area(nWidthDest,nHeightDest));
    GdiPerfScope perfScope;
    BOOL rc;

    dprintf(("GDI32: StretchBlt Dest: %x (%d, %d) size (%d, %d) ROP %x",
             hdcDest, nXOriginDest, nYOriginDest, nWidthDest, nHeightDest, dwRop));
    dprintf(("GDI32: StretchBlt Src : %x (%d, %d) size (%d, %d)\n",
             hdcSrc, nXOriginSrc, nYOriginSrc, nWidthSrc, nHeightSrc));

    SetLastError(ERROR_SUCCESS);
    /* target is a DIB section whose bits the program (or a memory copy) changed:
       bring its PM bitmap up to date first, or the result is drawn on old content */
    DIBSECTION_CHECK_IF_DIRTY(hdcDest);
    {
        GD_TRACE_FIRST(300) {
            OdinTraceExt("GDI-stretch", (DWORD)hdcDest, (DWORD)hdcSrc);
            OdinTraceExt("GDI-stretch-dst", GD_XY(nXOriginDest, nYOriginDest), GD_XY(nWidthDest, nHeightDest));
            OdinTraceExt("GDI-stretch-src", GD_XY(nXOriginSrc, nYOriginSrc), GD_XY(nWidthSrc, nHeightSrc));
        }
    }
    if(DIBSection::getSection() != NULL)
    {
        DIBSection *dsect = DIBSection::findHDC(hdcSrc);
        if(dsect)
        {
            sourceToPixels643(hdcSrc, &nXOriginSrc, &nYOriginSrc);
            rc  = dsect->BitBlt(hdcDest, nXOriginDest, nYOriginDest, nWidthDest, nHeightDest,
                                nXOriginSrc, nYOriginSrc, nWidthSrc, nHeightSrc, dwRop);
            goto blitdone;
        }
    }
    rc = O32_StretchBlt(hdcDest, nXOriginDest, nYOriginDest, nWidthDest, nHeightDest, hdcSrc, nXOriginSrc, nYOriginSrc, nWidthSrc, nHeightSrc, dwRop);

blitdone:
    DIBSECTION_MARK_INVALID(hdcDest);

    if(rc == FALSE) {
        dprintf(("!WARNING!: GDI32: StretchBlt returned FALSE; last error %x", rc, GetLastError()));
        {   //ODIN 202: Papyrus "StretchBlt() error 5: Access denied"
            OdinTraceExt("STR202-fail", (DWORD)hdcDest, (DWORD)hdcSrc);
            OdinTraceExt("STR202-err", GetLastError(), dwRop);
            OdinTraceExt("STR202-dst", ((DWORD)(WORD)nXOriginDest << 16) | (WORD)nYOriginDest, ((DWORD)(WORD)nWidthDest << 16) | (WORD)nHeightDest);
            OdinTraceExt("STR202-src", ((DWORD)(WORD)nXOriginSrc << 16) | (WORD)nYOriginSrc, ((DWORD)(WORD)nWidthSrc << 16) | (WORD)nHeightSrc);
            OdinTraceExt("STR202-dib", (DWORD)DIBSection::findHDC(hdcSrc), (DWORD)DIBSection::findHDC(hdcDest));
        }
    }
    return rc;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API BitBlt(HDC hdcDest, 
                     int nXDest, 
                     int nYDest,
                     int nWidth,
                     int nHeight,
                     HDC hdcSrc, 
                     int nXSrc,
                     int nYSrc,
                     DWORD  dwRop)
{
    PAINT741("GP741-bitblt", hdcDest, nXDest, nYDest, nWidth, nHeight, dwRop);
    /* ODIN_HL_BACKGROUND_SCALE_04: optional Half-Life background experiment. */
    if (getenv("ODIN_HL_BG_SCALE") && nXDest == 0 && nYDest == 0 &&
        nWidth == 640 && nHeight == 480 && dwRop == SRCCOPY) {
        typedef HWND (WIN32API *hl_wfromdc_t)(HDC);
        typedef int (WIN32API *hl_class_t)(HWND, char *, int);
        typedef BOOL (WIN32API *hl_rect_t)(HWND, RECT *);
        HMODULE hl_user = GetModuleHandleA("USER32");
        hl_wfromdc_t hl_wfromdc = hl_user ? (hl_wfromdc_t)GetProcAddress(hl_user, "WindowFromDC") : NULL;
        hl_class_t hl_class = hl_user ? (hl_class_t)GetProcAddress(hl_user, "GetClassNameA") : NULL;
        hl_rect_t hl_rect = hl_user ? (hl_rect_t)GetProcAddress(hl_user, "GetClientRect") : NULL;
        HWND hl_win = hl_wfromdc ? hl_wfromdc(hdcDest) : 0;
        char hl_name[64]; RECT hl_area;
        hl_name[0] = 0;
        if (hl_win && hl_class && hl_rect && hl_class(hl_win, hl_name, sizeof(hl_name)) &&
            !stricmp(hl_name, "Half-Life") && hl_rect(hl_win, &hl_area)) {
            int hl_w = hl_area.right - hl_area.left, hl_h = hl_area.bottom - hl_area.top;
            if (hl_w > 640 && hl_h > 480) {
                BOOL hl_rc = StretchBlt(hdcDest, 0, 0, hl_w, hl_h, hdcSrc,
                                         nXSrc, nYSrc, nWidth, nHeight, dwRop);
                OdinTraceExt("HL04-bg-scale", (DWORD)hl_w, (DWORD)hl_h);
                OdinTraceExt("HL04-bg-result", (DWORD)hl_rc, (DWORD)hl_win);
                return hl_rc;
            }
        }
    }
    Paint338Scope paint338("P3380", paint338Area(nWidth,nHeight));
    GdiPerfScope perfScope;
    BOOL rc;

#ifdef DEBUG
    POINT point1, point2;
    GetViewportOrgEx(hdcDest, &point1);
    GetViewportOrgEx(hdcSrc, &point2);
    dprintf(("BitBlt: Viewport origin dest (%d,%d) src (%d,%d)", point1.x, point1.y, point2.x, point2.y));
#endif

    SetLastError(ERROR_SUCCESS);
    DWORD tB0 = perfNowUs(), tB1, tB2;
    int   bltPath = 0;
    DIBSECTION_CHECK_IF_DIRTY(hdcDest);    //see StretchBlt
    tB1 = perfNowUs();
    {
        GD_TRACE_FIRST(3000) {
            OdinTraceExt("GDI-bitblt", (DWORD)hdcDest, (DWORD)hdcSrc);
            OdinTraceExt("GDI-bitblt-xy", GD_XY(nXDest, nYDest), GD_XY(nWidth, nHeight));
            OdinTraceExt("GDI-bitblt-src", GD_XY(nXSrc, nYSrc), dwRop);
        }
    }
    if(DIBSection::getSection() != NULL) 
    {
        DIBSection *dsect = DIBSection::findHDC(hdcSrc);
        if(dsect) 
        {
            bltPath = 1;
            int xPix = nXSrc, yPix = nYSrc;     //nXSrc, nYSrc are needed again below
            sourceToPixels643(hdcSrc, &xPix, &yPix);
            if(dwRop == SRCCOPY && MonoFromDib693(dsect, hdcDest, nXDest, nYDest, nWidth, nHeight, hdcSrc, xPix, yPix))
                rc = TRUE;
            else
            rc = dsect->BitBlt(hdcDest, nXDest, nYDest, nWidth, nHeight, xPix, yPix, nWidth, nHeight, dwRop);
            goto blitdone;
        }
    }
    dprintf(("GDI32: BitBlt to hdc %X from hdc %x (%d,%d) to (%d,%d), (%d,%d) rop %X\n", 
             hdcDest, hdcSrc, nXSrc, nYSrc, nXDest, nYDest, nWidth, nHeight, dwRop));

    bltPath = 2;
    //Patch 266 (diagnostic, widens 263: the 16x15 mask blits were not traced): PSP 7 builds a mask for its disabled toolbar icons with
    //SRCCOPY/SRCAND/SRCPAINT/DSna blits (16..40 px) and then draws with the ternary rops
    //DSPDxax (E20746) and PSDPxax (B8074A); trace bitmap depths and pixels around them
    {
        static int rop263cnt = 0;
        BOOL fTern = (dwRop == 0x00E20746 || dwRop == 0x00B8074A);
        BOOL fMask = ((dwRop == SRCCOPY || dwRop == 0x008800C6 || dwRop == 0x00EE0086 || dwRop == 0x00220326) &&
                      nWidth >= 14 && nHeight >= 14 && nWidth <= 40 && nHeight <= 40);
        if((fTern || fMask) && rop263cnt < 500)
        {
            HGDIOBJ hbmS = GetCurrentObject(hdcSrc,  OBJ_BITMAP);
            HGDIOBJ hbmD = GetCurrentObject(hdcDest, OBJ_BITMAP);
            BITMAP bmS, bmD;
            bmS.bmBitsPixel = 0xFF; bmS.bmWidth = 0; bmD.bmBitsPixel = 0xFF; bmD.bmWidth = 0;
            if(hbmS) GetObjectA(hbmS, sizeof(bmS), &bmS);
            if(hbmD) GetObjectA(hbmD, sizeof(bmD), &bmD);
            rop263cnt++;
            OdinTraceExt("ROP263-op", dwRop, ((DWORD)nWidth << 16) | (WORD)nHeight);
            OdinTraceExt("ROP263-hdc", (DWORD)hdcDest, (DWORD)hdcSrc);
            OdinTraceExt("ROP263-xy", ((DWORD)(WORD)nXDest << 16) | (WORD)nYDest, ((DWORD)(WORD)nXSrc << 16) | (WORD)nYSrc);
            OdinTraceExt("ROP263-bpp", (bmS.bmBitsPixel << 16) | bmD.bmBitsPixel, (bmS.bmWidth << 16) | (WORD)bmD.bmWidth);
            OdinTraceExt("ROP263-col", GetBkColor(hdcDest), GetTextColor(hdcDest));
            if(fTern)
            {
                HGDIOBJ hbr = GetCurrentObject(hdcDest, OBJ_BRUSH);
                LOGBRUSH lb; lb.lbColor = 0xDEAD; lb.lbStyle = 0xFF;
                if(hbr) GetObjectA(hbr, sizeof(lb), &lb);
                OdinTraceExt("ROP263-brush", lb.lbColor, lb.lbStyle);
            }
            OdinTraceExt("ROP263-src", GetPixel(hdcSrc, nXSrc, nYSrc), GetPixel(hdcSrc, nXSrc + nWidth / 2, nYSrc + nHeight / 2));
            OdinTraceExt("ROP263-src2", GetPixel(hdcSrc, nXSrc + nWidth - 1, nYSrc + nHeight - 1), GetPixel(hdcSrc, nXSrc + 3, nYSrc + nHeight / 2));
            OdinTraceExt("ROP263-src3", GetPixel(hdcSrc, nXSrc + nWidth / 2, nYSrc + 2), GetPixel(hdcSrc, nXSrc + nWidth / 2, nYSrc + nHeight - 3));
            OdinTraceExt("ROP263-dst-before", GetPixel(hdcDest, nXDest, nYDest), GetPixel(hdcDest, nXDest + nWidth / 2, nYDest + nHeight / 2));
            rc = O32_BitBlt(hdcDest, nXDest, nYDest, nWidth, nHeight, hdcSrc, nXSrc, nYSrc, dwRop);
            OdinTraceExt("ROP263-dst-after", GetPixel(hdcDest, nXDest, nYDest), GetPixel(hdcDest, nXDest + nWidth / 2, nYDest + nHeight / 2));
            OdinTraceExt("ROP263-dst2", GetPixel(hdcDest, nXDest + nWidth - 1, nYDest + nHeight - 1), GetPixel(hdcDest, nXDest + 3, nYDest + nHeight / 2));
            OdinTraceExt("ROP263-dst3", GetPixel(hdcDest, nXDest + nWidth / 2, nYDest + 2), GetPixel(hdcDest, nXDest + nWidth / 2, nYDest + nHeight - 3));
            goto blitdone;
        }
    }
    rc = O32_BitBlt(hdcDest, nXDest, nYDest, nWidth, nHeight, hdcSrc, nXSrc, nYSrc, dwRop);

blitdone:
    tB2 = perfNowUs();
    DIBSECTION_MARK_INVALID(hdcDest);
    //Tell USER32 about full window blits from a memory DC (Chromium's software
    //output): it keeps them as backing store to repaint what closed popups uncover.
    if(rc && dwRop == SRCCOPY && nXDest == 0 && nYDest == 0 && nWidth >= 200 && nHeight >= 200)
    {
        typedef VOID (WIN32API *PFN_NOTEBLIT)(HDC, int, int, int, int, HDC, int, int);
        static PFN_NOTEBLIT pfnNoteBlit = NULL;
        static int          fResolved   = 0;
        if(!fResolved) {
            HMODULE hUser = GetModuleHandleA("USER32");
            if(hUser) {
                pfnNoteBlit = (PFN_NOTEBLIT)GetProcAddress(hUser, "OdinNoteWindowBlit");
                //Patch 599: this call only fetches the address of a counter (diff599.h)
                if(pfnNoteBlit) pfnNoteBlit(0, 599, 0, 0, 0, (HDC)&g_paintEpoch599, 0, 0);
                if(pfnNoteBlit) pfnNoteBlit(0, 625, 0, 0, 0, (HDC)&g_holdUntil625, 0, 0);
            }
            OdinTraceExt("GDI-note-resolve", (DWORD)hUser, (DWORD)pfnNoteBlit);
            fResolved = 1;
        }
        if(pfnNoteBlit) pfnNoteBlit(hdcDest, nXDest, nYDest, nWidth, nHeight, hdcSrc, nXSrc, nYSrc);
    }
    {
        DWORD tB3 = perfNowUs();
        if(perfBltTrace > 0 && tB3 - tB0 >= 30000) {
            perfBltTrace--;
            //dirty check ms | path << 16 ; blit ms | mark-invalid ms << 16
            OdinTraceExt("PERF-blt", ((tB1 - tB0) / 1000) | (bltPath << 16),
                         ((tB2 - tB1) / 1000) | (((tB3 - tB2) / 1000) << 16));
        }
    }
    return rc;
}
//******************************************************************************
//******************************************************************************
static INT SetDIBitsToDevice_(HDC hdc, INT xDest, INT yDest, DWORD cx,
                               DWORD cy, INT xSrc, INT ySrc,
                               UINT startscan, UINT lines, LPCVOID bits,
                               const BITMAPINFO *info, UINT coloruse)
{
    INT result, imgsize, palsize;
    char *ptr;
    ULONG compression = 0, bmpsize;
    WORD *newbits = NULL;
    DWORD bitfields[3];

    dprintf(("GDI32: SetDIBitsToDevice hdc:%X xDest:%d yDest:%d, cx:%d, cy:%d, xSrc:%d, ySrc:%d, startscan:%d, lines:%d \nGDI32: bits 0x%X, info 0x%X, coloruse %d",
              hdc, xDest, yDest, cx, cy, xSrc, ySrc, startscan, lines, (LPVOID) bits, (PBITMAPINFO)info, coloruse));

    //SvL: RP7's bitmap size is not correct; fix it here or else
    //     the blit is messed up in Open32
    imgsize = CalcBitmapSize(info->bmiHeader.biBitCount,
                             info->bmiHeader.biWidth, info->bmiHeader.biHeight);
    bmpsize = info->bmiHeader.biSizeImage;
    if(info->bmiHeader.biCompression == 0 && info->bmiHeader.biSizeImage && 
       info->bmiHeader.biSizeImage < imgsize)
    {
	((BITMAPINFO *)info)->bmiHeader.biSizeImage = imgsize;
    }

    switch(info->bmiHeader.biBitCount) {
    case 15:
    case 16: //Default if BI_BITFIELDS not set is RGB 555
        bitfields[0] = (info->bmiHeader.biCompression == BI_BITFIELDS) ? *(DWORD *)info->bmiColors       : DEFAULT_16BPP_RED_MASK;
        bitfields[1] = (info->bmiHeader.biCompression == BI_BITFIELDS) ? *((DWORD *)info->bmiColors + 1) : DEFAULT_16BPP_GREEN_MASK;
        bitfields[2] = (info->bmiHeader.biCompression == BI_BITFIELDS) ? *((DWORD *)info->bmiColors + 2) : DEFAULT_16BPP_BLUE_MASK;
        break;

    case 24:
    case 32:
        bitfields[0] = (info->bmiHeader.biCompression == BI_BITFIELDS) ? *(DWORD *)info->bmiColors       : DEFAULT_24BPP_RED_MASK;
        bitfields[1] = (info->bmiHeader.biCompression == BI_BITFIELDS) ? *((DWORD *)info->bmiColors + 1) : DEFAULT_24BPP_GREEN_MASK;
        bitfields[2] = (info->bmiHeader.biCompression == BI_BITFIELDS) ? *((DWORD *)info->bmiColors + 2) : DEFAULT_24BPP_BLUE_MASK;
        break;
    default:
        bitfields[0] = 0;
        bitfields[1] = 0;
        bitfields[2] = 0;
        break;
    }

    // GPI will crash when the app accidentally specifies PAL indexes with
    // high bpp bitmap data
    if(coloruse == DIB_PAL_COLORS && info->bmiHeader.biBitCount >= 15) {
        dprintf(("WARNING: DIB_PAL_COLORS can't be used for high color bitmaps!!"));
        coloruse = DIB_RGB_COLORS;
    }

    if(bitfields[1] == 0x3E0) 
    {//RGB 555?
        dprintf(("RGB 555->565 conversion required %x %x %x", bitfields[0], bitfields[1], bitfields[2]));

        newbits = (WORD *)malloc(imgsize);
        pRGB555to565(newbits, (WORD *)bits, imgsize/sizeof(WORD));
        bits = newbits;
        dprintf(("RGB 555->565 new bits %x", newbits));
    }

    //SvL: Ignore BI_BITFIELDS type (SetDIBitsToDevice fails otherwise)
    if(info->bmiHeader.biCompression == BI_BITFIELDS) {
        ((BITMAPINFO *)info)->bmiHeader.biCompression = 0;
        compression = BI_BITFIELDS;
    }
    if(startscan != 0 || lines != info->bmiHeader.biHeight) {
        dprintf(("WARNING: SetDIBitsToDevice startscan != 0 || lines != info->bmiHeader.biHeight"));
        dprintf(("info bmp (%d,%d)", info->bmiHeader.biWidth, info->bmiHeader.biHeight));
    }

    //Patch 644: hdc may be a DIB section into which the program has written pixels itself. Hand
    //them to the PM bitmap before drawing; DIBSECTION_MARK_INVALID below copies that back and
    //otherwise wiped them out (PDF-XChange Viewer: black menus and tool bars whose first item
    //has an icon).
    DIBSECTION_CHECK_IF_DIRTY(hdc);

    result = O32_StretchDIBits(hdc, xDest, yDest, cx, cy, xSrc, ySrc,
                             cx, cy, (void *)bits,
                             (PBITMAPINFO)info, coloruse, SRCCOPY);

    //Open32 always returns height of bitmap (regardless of how many scanlines were copied)
    if(result != info->bmiHeader.biHeight) {
	    dprintf(("SetDIBitsToDevice failed with rc %x", result));
    }
    else 
    {
	result = info->bmiHeader.biHeight;

        DIBSECTION_MARK_INVALID(hdc);
    }
    dprintf(("GDI32: SetDIBitsToDevice hdc:%X xDest:%d yDest:%d, cx:%d, cy:%d, xSrc:%d, ySrc:%d, startscan:%d, lines:%d \nGDI32: bits 0x%X, info 0x%X, coloruse %d returned %d",
              hdc, xDest, yDest, cx, cy, xSrc, ySrc, startscan, lines, (LPVOID) bits, (PBITMAPINFO)info, coloruse, result));
    dprintf(("GDI32: SetDIBitsToDevice %d %d %d %d %x %d", info->bmiHeader.biWidth, info->bmiHeader.biHeight, info->bmiHeader.biPlanes, info->bmiHeader.biBitCount, info->bmiHeader.biCompression, info->bmiHeader.biSizeImage));

    if(compression == BI_BITFIELDS) {
        ((BITMAPINFO *)info)->bmiHeader.biCompression = BI_BITFIELDS;
    }
    if(newbits) free(newbits);

    ((BITMAPINFO *)info)->bmiHeader.biSizeImage = bmpsize;
    return result;
}
//******************************************************************************
//******************************************************************************
//Patch 740: copy of header and color table, the one of the program may be read only
//(dibitmap.cpp)
#define BMICOPY740_SIZE  (124 + 256*sizeof(RGBQUAD))
BITMAPINFO *CopyBitmapInfo740(const BITMAPINFO *info, UINT usage, void *buf);

//always extract actual bits to be drawn and construct new bitmap before 
//calling O32_* API if only part of bitmap is drawn
INT WIN32API SetDIBitsToDevice(HDC hdc, INT xDest, INT yDest, DWORD cx,
                               DWORD cy, INT xSrc, INT ySrc,
                               UINT startscan, UINT lines, LPCVOID bits,
                               const BITMAPINFO *info, UINT coloruse)
{
    PAINT741("GP741-setdib", hdc, xDest, yDest, cx, cy, 0);
    Paint338Scope paint338("P3382", paint338Area(cx,cy));
    GdiPerfScope perfScope;
    INT   height, width;
    INT   rc = 0;
    char *newBits = NULL;
    DWORD bmiBuf[BMICOPY740_SIZE / 4];

    // save a copy of header as it will be changed probably
    BITMAPINFOHEADER originalHeader = info->bmiHeader;
    
    SetLastError(ERROR_SUCCESS);

    if(info == NULL) {
        goto invalid_parameter;
    }
    info = CopyBitmapInfo740(info, coloruse, bmiBuf);
    
    dprintf(("BITMAP: (%d,%d) %d bpp %d bytes",
             info->bmiHeader.biWidth, info->bmiHeader.biHeight, info->bmiHeader.biBitCount, info->bmiHeader.biSizeImage));
    
    height = info->bmiHeader.biHeight;
    width  = info->bmiHeader.biWidth;
    {
        GD_TRACE_FIRST(200) {
            OdinTraceExt("GDI-setdibdev", (DWORD)hdc, GD_XY(info->bmiHeader.biBitCount, coloruse));
            OdinTraceExt("GDI-setdibdev-xy", GD_XY(xDest, yDest), GD_XY(cx, cy));
            OdinTraceExt("GDI-setdibdev-bmp", GD_XY(width, height), GD_XY(startscan, lines));
        }
    }

    if (height < 0) height = -height;

    if (!lines || (startscan >= height)) {
        goto invalid_parameter;
    }

    if (startscan + lines > height) lines = height - startscan;

    if (ySrc < startscan) { cy -= startscan - ySrc; ySrc = startscan; }
    else if (ySrc >= startscan + lines) goto invalid_parameter;

    if (xSrc >= width) goto invalid_parameter;

    if (ySrc + cy >= startscan + lines) cy = startscan + lines - ySrc;

    if (xSrc + cx >= width) cx = width - xSrc;

    if (!cx || !cy) goto invalid_parameter;

    // check if new bitmap must be created
    if (xSrc == 0 && ySrc == 0 && startscan == 0 && lines == height &&
        cx == width && cy == height && info->bmiHeader.biHeight > 0)
    {
        // bitmap is ok and can be drawn directly
    }
    else
    {
        // create new bits if we know the bits format
        if (info->bmiHeader.biCompression == BI_RGB ||
            info->bmiHeader.biCompression == BI_BITFIELDS) 
        {
            // not zero if bpp < 8 and starting on an uneven pixel
            UINT xOffset = (xSrc * info->bmiHeader.biBitCount) % 8;

            // compute size of memory buffer
            UINT lBytesPerLineOrig = DIB_GetDIBWidthBytes (info->bmiHeader.biWidth, info->bmiHeader.biBitCount);
            UINT lBytesToCopyInLine = DIB_GetDIBWidthBytes (cx + xOffset, info->bmiHeader.biBitCount);
            
            newBits = (char *)malloc (lBytesToCopyInLine * cy);
            
            if (newBits)
            {
                // copy bits to new buffer
                int i;

                char *pNewBits = (char *)newBits;
                              
                if (info->bmiHeader.biHeight > 0)
                {
                    // starting pointer
                    char *pBits = (char *)bits +                           // origin
                                  (ySrc - startscan) * lBytesPerLineOrig + // y offset
                                  (xSrc * info->bmiHeader.biBitCount) / 8; // x offset
               
                    for (i = 0; i < cy; i++)
                    {
                        memcpy (pNewBits, pBits, lBytesToCopyInLine);
                        pBits += lBytesPerLineOrig;
                        pNewBits += lBytesToCopyInLine;
                    }
                }
                else
                {
                    // starting pointer
                    char *pBits = (char *)bits +                           // origin
                                  (lines - 1 - (ySrc - startscan)) * lBytesPerLineOrig + // y offset
                                  (xSrc * info->bmiHeader.biBitCount) / 8; // x offset

                    for (i = 0; i < cy; i++)
                    {
                        memcpy (pNewBits, pBits, lBytesToCopyInLine);
                        pBits    -= lBytesPerLineOrig;
                        pNewBits += lBytesToCopyInLine;
                    }
                }
                
                // newBits contain partial bitmap, correct the header
                // todo bitcount < 8
                ((BITMAPINFO *)info)->bmiHeader.biWidth  = cx + xOffset;
                ((BITMAPINFO *)info)->bmiHeader.biHeight = cy;
                ((BITMAPINFO *)info)->bmiHeader.biSizeImage = lBytesToCopyInLine * cy;
                
                ySrc = startscan = 0;
                xSrc = xOffset;
                lines = cy;
                dprintf(("Converted BITMAP: (%d,%d) %d bytes xSrc %d ySrc %d",
                         info->bmiHeader.biWidth, info->bmiHeader.biHeight, info->bmiHeader.biSizeImage, xSrc, ySrc));
            }
        }
    }
    
    // draw  bits
    rc = SetDIBitsToDevice_( hdc, xDest, yDest, 
                             cx, cy, xSrc, ySrc, startscan, lines, 
                             newBits? newBits: bits, info, coloruse );
    
    if (newBits)
    {
        // restore original header
        *(BITMAPINFOHEADER *)&info->bmiHeader = originalHeader;
        free (newBits);
    }
    
    return rc;

invalid_parameter:
    SetLastError(ERROR_INVALID_PARAMETER);
    return 0;
}
//******************************************************************************
//Patch 694: pattern brushes larger than 8x8. PM uses only 8x8 pixels of a bitmap as pattern; Windows since NT
//all of it. SWT (Eclipse) paints background pictures this way, e.g. the start picture: it became black.
//So keep a copy of the bitmap with the brush (CreatePatternBrush, DeleteObject) and draw the tiles in PatBlt.
//******************************************************************************
typedef struct { HBRUSH hBrush; HBITMAP hbm; int cx, cy; } BIGPATTERN694;
#define MAX_BIGPATTERN694 64
static BIGPATTERN694 bigPattern694[MAX_BIGPATTERN694];
static volatile int  nBigPattern694 = 0;
static volatile int  lockPattern694 = 0;

void BigPatternAdd694(HBRUSH hBrush, HBITMAP hBitmap)
{
    BITMAP  bm;
    HDC     hdcScreen, hdcSrc, hdcDst;
    HBITMAP hbm;
    int     i;

    bm.bmWidth = bm.bmHeight = 0; bm.bmBitsPixel = 0;
    if(!hBrush || !GetObjectA(hBitmap, sizeof(bm), &bm) || (bm.bmWidth <= 8 && bm.bmHeight <= 8) ||
       bm.bmWidth <= 0 || bm.bmHeight <= 0 || bm.bmBitsPixel <= 1) return;

    hdcScreen = GetDC(0);
    hdcSrc = CreateCompatibleDC(hdcScreen);
    hdcDst = CreateCompatibleDC(hdcScreen);
    hbm    = CreateCompatibleBitmap(hdcScreen, bm.bmWidth, bm.bmHeight);
    ReleaseDC(0, hdcScreen);
    if(hdcSrc && hdcDst && hbm) {
        HGDIOBJ hOldSrc = SelectObject(hdcSrc, hBitmap), hOldDst = SelectObject(hdcDst, hbm);
        if(hOldSrc && BitBlt(hdcDst, 0, 0, bm.bmWidth, bm.bmHeight, hdcSrc, 0, 0, SRCCOPY)) {
            SelectObject(hdcDst, hOldDst);
            while(__sync_lock_test_and_set(&lockPattern694, 1)) Sleep(0);
            for(i = 0; i < MAX_BIGPATTERN694; i++) if(!bigPattern694[i].hBrush) {
                bigPattern694[i].hBrush = hBrush; bigPattern694[i].hbm = hbm;
                bigPattern694[i].cx = bm.bmWidth; bigPattern694[i].cy = bm.bmHeight;
                nBigPattern694++;
                hbm = 0;
                break;
            }
            __sync_lock_release(&lockPattern694);
        }
        else SelectObject(hdcDst, hOldDst);
        if(hOldSrc) SelectObject(hdcSrc, hOldSrc);
    }
    if(hdcSrc) DeleteDC(hdcSrc);
    if(hdcDst) DeleteDC(hdcDst);
    if(hbm) DeleteObject(hbm);
}
//DeleteObject was called for a brush (or anything else)
void BigPatternDelete694(HANDLE hObj)
{
    HBITMAP hbm = 0;
    int     i;

    if(!nBigPattern694 || !hObj) return;
    while(__sync_lock_test_and_set(&lockPattern694, 1)) Sleep(0);
    for(i = 0; i < MAX_BIGPATTERN694; i++) if(bigPattern694[i].hBrush == (HBRUSH)hObj) {
        hbm = bigPattern694[i].hbm;
        memset(&bigPattern694[i], 0, sizeof(bigPattern694[i]));
        nBigPattern694--;
        break;
    }
    __sync_lock_release(&lockPattern694);
    if(hbm) DeleteObject(hbm);
}
static BOOL BigPatternBlt694(HDC hdc, int x, int y, int w, int h)
{
    BIGPATTERN694 p;
    HBRUSH hBrush;
    HDC    hdcMem;
    POINT  org, vp, wp;
    int    i, tx, ty, sx0, sy0;
    BOOL   ret = TRUE;

    if(!nBigPattern694 || w <= 0 || h <= 0 || GetMapMode(hdc) != MM_TEXT) return FALSE;
    hBrush = (HBRUSH)GetCurrentObject(hdc, OBJ_BRUSH);
    if(!hBrush) return FALSE;
    while(__sync_lock_test_and_set(&lockPattern694, 1)) Sleep(0);
    for(i = 0; i < MAX_BIGPATTERN694; i++) if(bigPattern694[i].hBrush == hBrush) { p = bigPattern694[i]; break; }
    __sync_lock_release(&lockPattern694);
    if(i == MAX_BIGPATTERN694) return FALSE;

    org.x = org.y = vp.x = vp.y = wp.x = wp.y = 0;
    GetBrushOrgEx(hdc, &org);
    GetViewportOrgEx(hdc, &vp);
    GetWindowOrgEx(hdc, &wp);
    hdcMem = CreateCompatibleDC(hdc);
    if(!hdcMem) return FALSE;
    HGDIOBJ hOld = SelectObject(hdcMem, p.hbm);
    if(!hOld) { DeleteDC(hdcMem); return FALSE; }       //in use by another thread

    //the origin of the pattern is given in pixels of the device
    sx0 = (x + vp.x - wp.x - org.x) % p.cx; if(sx0 < 0) sx0 += p.cx;
    sy0 = (y + vp.y - wp.y - org.y) % p.cy; if(sy0 < 0) sy0 += p.cy;
    for(ty = 0; ty < h; ) {
        int sy = (sy0 + ty) % p.cy, ch = min(p.cy - sy, h - ty);
        for(tx = 0; tx < w; ) {
            int sx = (sx0 + tx) % p.cx, cw = min(p.cx - sx, w - tx);
            if(!BitBlt(hdc, x + tx, y + ty, cw, ch, hdcMem, sx, sy, SRCCOPY)) ret = FALSE;
            tx += cw;
        }
        ty += ch;
    }
    SelectObject(hdcMem, hOld);
    DeleteDC(hdcMem);
    GD_TRACE_FIRST(20) {
        OdinTraceExt("GDI-pat694", GD_XY(p.cx, p.cy), GD_XY(org.x, org.y));
        OdinTraceExt("GDI-pat694-at", GD_XY(x, y), GD_XY(w, h));
    }
    return ret;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API PatBlt(HDC hdc,int nXLeft,int nYLeft,int nWidth,int nHeight,DWORD dwRop)
{
    PAINT741("GP741-patblt", hdc, nXLeft, nYLeft, nWidth, nHeight, dwRop);
    if(dwRop == PATCOPY && BigPatternBlt694(hdc, nXLeft, nYLeft, nWidth, nHeight)) return TRUE;

    DIBSECTION_CHECK_IF_DIRTY(hdc);        //see StretchBlt
    BOOL rc;

    dprintf(("PatBlt %x (%d,%d)(%d,%d) %x", hdc, nXLeft,nYLeft,nWidth,nHeight, dwRop));
    //CB: Open32 bug: negative width/height not supported!
    if (nWidth < 0)
    {
        nXLeft += nWidth+1;
        nWidth = -nWidth;
    }
    if (nHeight < 0)
    {
        nYLeft += nHeight+1;
        nHeight = -nHeight;
    }
    rc = O32_PatBlt(hdc,nXLeft,nYLeft,nWidth,nHeight,dwRop);
    if(rc) {
        DIBSECTION_MARK_INVALID(hdc);
    }
    return(rc);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API MaskBlt( HDC hdcDest, int arg2, int arg3, int arg4, int arg5, HDC hdcSrc, int arg7, int arg8, HBITMAP arg9, int arg10, int arg11, DWORD  arg12)
{
    BOOL ret;

    DIBSECTION_CHECK_IF_DIRTY(hdcSrc);
    DIBSECTION_CHECK_IF_DIRTY(hdcDest);

    ret = O32_MaskBlt(hdcDest, arg2, arg3, arg4, arg5, hdcSrc, arg7, arg8, arg9, arg10, arg11, arg12);
    if(ret) {
        DIBSECTION_MARK_INVALID(hdcDest);
    }
    return ret;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API PlgBlt(HDC hdcDest, CONST POINT *lpPoint, HDC hdcSrc, int nXSrc,
                     int nYSrc, int nWidth, int nHeight, HBITMAP hbmMask,
                     int xMast, int yMask)
{
    dprintf(("GDI32: PlgBlt, not implemented\n"));
    return(FALSE);
}
//******************************************************************************
//******************************************************************************
static INT StretchDIBits_(HDC hdc, INT xDst, INT yDst, INT widthDst,
                           INT heightDst, INT xSrc, INT ySrc, INT widthSrc,
                           INT heightSrc, const void *bits,
                           const BITMAPINFO *info, UINT wUsage, DWORD dwRop )
{
    {
        GD_TRACE_FIRST(200) {
            OdinTraceExt("GDI-stretchdib", (DWORD)hdc, GD_XY(info->bmiHeader.biBitCount, wUsage));
            OdinTraceExt("GDI-stretchdib-dst", GD_XY(xDst, yDst), GD_XY(widthDst, heightDst));
            OdinTraceExt("GDI-stretchdib-src", GD_XY(widthSrc, heightSrc), dwRop);
        }
    }
    INT rc;
    DWORD bitfields[3], compression = 0;
    WORD *newbits = NULL;

    dprintf(("GDI32: StretchDIBits %x to (%d,%d) (%d,%d) from (%d,%d) (%d,%d), %x %x %x %x", hdc, xDst, yDst, widthDst, heightDst, xSrc, ySrc, widthSrc, heightSrc, bits, info, wUsage, dwRop));

    if(info->bmiHeader.biBitCount == 1) {
        dprintf(("WARNING: StretchDIBits does NOT work correctly for 1 bpp bitmaps!!"));
    }
#if 0
    // SvL: I'm not sure what this was supposed to fix, but it breaks one
    //      application here
    //      SetDIBitsToDevice works with palette indexes, so this should not
    //      be necessary (anymore)
    if(wUsage == DIB_PAL_COLORS && info->bmiHeader.biSize == sizeof(BITMAPINFOHEADER))
    {
      	// workaround for open32 bug.
      	// If syscolors > 256 and wUsage == DIB_PAL_COLORS.

      	int i;
        UINT biClrUsed;
      	USHORT *pColorIndex = (USHORT *)info->bmiColors;
      	RGBQUAD *pColors;
      	BITMAPINFO *infoLoc;

        biClrUsed = (info->bmiHeader.biClrUsed) ? info->bmiHeader.biClrUsed : (1<<info->bmiHeader.biBitCount);

        pColors = (RGBQUAD *) alloca(biClrUsed * sizeof(RGBQUAD));
        infoLoc = (BITMAPINFO *) alloca(sizeof(BITMAPINFO) + biClrUsed * sizeof(RGBQUAD));

      	memcpy(infoLoc, info, sizeof(BITMAPINFO));

      	if(GetDIBColorTable(hdc, 0, biClrUsed, pColors) == 0) 
        {
            dprintf(("ERROR: StretchDIBits: GetDIBColorTable failed!!"));
            return FALSE;
        }
      	for(i=0;i<biClrUsed;i++, pColorIndex++)
      	{
            infoLoc->bmiColors[i] = pColors[*pColorIndex];
      	}

      	rc = O32_StretchDIBits(hdc, xDst, yDst, widthDst, heightDst, xSrc, ySrc,
                               widthSrc, heightSrc, (void *)bits,
                               (PBITMAPINFO)infoLoc, DIB_RGB_COLORS, dwRop);

        //Open32 always returns height of bitmap (regardless of how many scanlines were copied)
      	if(rc != heightSrc && rc != infoLoc->bmiHeader.biHeight) {
	    dprintf(("StretchDIBits failed with rc %x", rc));
      	}
        else {
	    rc = heightSrc;

            DIBSECTION_MARK_INVALID(hdc);
        }
    
    	return rc;
    }
#endif
    switch(info->bmiHeader.biBitCount) {
    case 15:
    case 16: //Default if BI_BITFIELDS not set is RGB 555
        bitfields[0] = (info->bmiHeader.biCompression == BI_BITFIELDS) ? *(DWORD *)info->bmiColors       : DEFAULT_16BPP_RED_MASK;
        bitfields[1] = (info->bmiHeader.biCompression == BI_BITFIELDS) ? *((DWORD *)info->bmiColors + 1) : DEFAULT_16BPP_GREEN_MASK;
        bitfields[2] = (info->bmiHeader.biCompression == BI_BITFIELDS) ? *((DWORD *)info->bmiColors + 2) : DEFAULT_16BPP_BLUE_MASK;
        break;
    case 24:
    case 32:
        bitfields[0] = (info->bmiHeader.biCompression == BI_BITFIELDS) ? *(DWORD *)info->bmiColors       : DEFAULT_24BPP_RED_MASK;
        bitfields[1] = (info->bmiHeader.biCompression == BI_BITFIELDS) ? *((DWORD *)info->bmiColors + 1) : DEFAULT_24BPP_GREEN_MASK;
        bitfields[2] = (info->bmiHeader.biCompression == BI_BITFIELDS) ? *((DWORD *)info->bmiColors + 2) : DEFAULT_24BPP_BLUE_MASK;
        break;
    default:
        bitfields[0] = 0;
        bitfields[1] = 0;
        bitfields[2] = 0;
        break;
    }

    // GPI will crash when the app accidentally specifies PAL indexes with
    // high bpp bitmap data
    if(wUsage == DIB_PAL_COLORS && info->bmiHeader.biBitCount >= 15) {
        dprintf(("WARNING: DIB_PAL_COLORS can't be used for high color bitmaps!!"));
        wUsage = DIB_RGB_COLORS;
    }

    if(bitfields[1] == RGB555_GREEN_MASK) 
    {//RGB 555?
        dprintf(("RGB 555->565 conversion required %x %x %x", bitfields[0], bitfields[1], bitfields[2]));

        ULONG imgsize = CalcBitmapSize(info->bmiHeader.biBitCount,
                                     abs(info->bmiHeader.biWidth), heightSrc);
        ULONG offset = CalcBitmapSize(info->bmiHeader.biBitCount,
                                     abs(info->bmiHeader.biWidth), ySrc)/sizeof(WORD);
        newbits = (WORD *) HeapAlloc(GetProcessHeap(), 0, imgsize);

        //we still convert too much
        pRGB555to565(newbits, (WORD *)bits+offset, imgsize/sizeof(WORD));
        bits = newbits;

        ySrc = 0;
    }
    //SvL: Ignore BI_BITFIELDS type (StretchDIBits fails otherwise)
    if(info->bmiHeader.biCompression == BI_BITFIELDS) {
        ((BITMAPINFO *)info)->bmiHeader.biCompression = 0;
        compression = BI_BITFIELDS;
    }

    DIBSECTION_CHECK_IF_DIRTY(hdc);     //patch 644: see SetDIBitsToDevice_ (blit.cpp)
    //Open32's StretchDIBits corrupts the heap for 32 bpp sources (seen with the JDK
    //splash screen). Convert to 24 bpp in our own buffer instead.
    BYTE       *conv24  = NULL;
    BITMAPINFO  bmi24;
    const BITMAPINFO *useInfo = info;
    const void       *useBits = bits;
    if(info->bmiHeader.biBitCount == 32 && bits && info->bmiHeader.biWidth && info->bmiHeader.biHeight)
    {
        int w = abs(info->bmiHeader.biWidth);
        int h = abs(info->bmiHeader.biHeight);
        int dstStride = (w*3 + 3) & ~3;
        conv24 = (BYTE *)HeapAlloc(GetProcessHeap(), 0, (DWORD)dstStride * h);
        if(conv24) {
            const BYTE *s = (const BYTE *)bits;
            BYTE *dst = conv24;
            for(int y=0; y<h; y++) {
                BYTE *dp = dst;
                for(int x=0; x<w; x++) {
                    dp[0] = s[0]; dp[1] = s[1]; dp[2] = s[2];
                    dp += 3; s += 4;
                }
                dst += dstStride;
            }
            memset(&bmi24, 0, sizeof(bmi24));
            memcpy(&bmi24.bmiHeader, &info->bmiHeader, sizeof(BITMAPINFOHEADER));
            bmi24.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
            bmi24.bmiHeader.biBitCount    = 24;
            bmi24.bmiHeader.biCompression = 0;
            bmi24.bmiHeader.biSizeImage   = 0;
            bmi24.bmiHeader.biClrUsed     = 0;
            useInfo = &bmi24;
            useBits = conv24;
        }
    }

    rc = O32_StretchDIBits(hdc, xDst, yDst, widthDst, heightDst, xSrc, ySrc,
                           widthSrc, heightSrc, (void *)useBits,
                           (PBITMAPINFO)useInfo, wUsage, dwRop);
    if(conv24) HeapFree(GetProcessHeap(), 0, conv24);

    if(compression == BI_BITFIELDS) {
        ((BITMAPINFO *)info)->bmiHeader.biCompression = BI_BITFIELDS;
    }
    if(newbits) HeapFree(GetProcessHeap(), 0, newbits);

    //Open32 always returns height of bitmap (regardless of how many scanlines were copied)
    if(rc != heightSrc && rc != info->bmiHeader.biHeight) {
	    dprintf(("StretchDIBits failed with rc %x", rc));
    }
    else 
    {
	    rc = heightSrc;

            DIBSECTION_MARK_INVALID(hdc);
    }

    return rc;
}
//******************************************************************************
//******************************************************************************
INT WIN32API StretchDIBits(HDC hdc, INT xDst, INT yDst, INT widthDst,
                           INT heightDst, INT xSrc, INT ySrc, INT widthSrc,
                           INT heightSrc, const void *bits,
                           const BITMAPINFO *info, UINT wUsage, DWORD dwRop )
{
    PAINT741("GP741-stretchdib", hdc, xDst, yDst, widthDst, heightDst, dwRop);
    Paint338Scope paint338("P3383", paint338Area(widthDst,heightDst));
    GdiPerfScope perfScope;
    DWORD bmiBuf[BMICOPY740_SIZE / 4];

    info = CopyBitmapInfo740(info, wUsage, bmiBuf);
    if(info->bmiHeader.biHeight < 0) {
        // upside down
        INT rc = 0;
        BITMAPINFO newInfo;
        newInfo.bmiHeader = info->bmiHeader;
        long lLineByte = ((newInfo.bmiHeader.biWidth * (info->bmiHeader.biBitCount == 15 ? 16 : info->bmiHeader.biBitCount) + 31) / 32) * 4;
        long lHeight   = -newInfo.bmiHeader.biHeight;
        newInfo.bmiHeader.biHeight = -newInfo.bmiHeader.biHeight;

        ((BITMAPINFO *)info)->bmiHeader.biHeight = -info->bmiHeader.biHeight;

        char *newBits = (char *)malloc( lLineByte * lHeight );
        if(newBits) {
            unsigned char *pbSrc = (unsigned char *)bits + lLineByte * (lHeight - 1);
            unsigned char *pbDst = (unsigned char *)newBits;
            for(int y = 0; y < lHeight; y++) {
                memcpy( pbDst, pbSrc, lLineByte );
                pbDst += lLineByte;
                pbSrc -= lLineByte;
            }
            rc = StretchDIBits_(hdc, xDst, yDst, widthDst, heightDst, xSrc, ySrc, widthSrc, heightSrc, newBits, info, wUsage, dwRop);
            free( newBits );
        }

        ((BITMAPINFO *)info)->bmiHeader.biHeight = -info->bmiHeader.biHeight;
        return rc;
    } else {
        return StretchDIBits_(hdc, xDst, yDst, widthDst, heightDst, xSrc, ySrc, widthSrc, heightSrc, bits, info, wUsage, dwRop);
    }
}
//******************************************************************************
//******************************************************************************
int WIN32API SetStretchBltMode( HDC arg1, int  arg2)
{
#ifdef DEBUG
    if(DIBSection::getSection() != NULL)
    {
        DIBSection *dsect = DIBSection::findHDC(arg1);
        if(dsect)
        {
            dprintf(("       - DC is DIBSection\n"));
        }
    }
#endif

    //Windows semantics: returns the PREVIOUS stretch mode (never 0 on success,
    //the default mode of a new DC is BLACKONWHITE) and supports HALFTONE.
    //Open32 only knows BLACKONWHITE/WHITEONBLACK/COLORONCOLOR, returns 0 for
    //HALFTONE and may return 0 if no mode has been set on the DC yet.
    //Applications (e.g. Papyrus) treat a return value of 0 as failure.
    int oldMode, o32Mode = arg2;

    if(arg2 < BLACKONWHITE || arg2 > MAXSTRETCHBLTMODE) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    if(arg2 == HALFTONE) {
        o32Mode = COLORONCOLOR;   //closest thing Open32 offers
    }
    oldMode = O32_SetStretchBltMode(arg1, o32Mode);
    if(oldMode == 0) {
        //Either the call really failed (bad DC) or there was no previous mode.
        //If the new mode is now active the call succeeded.
        if(O32_GetStretchBltMode(arg1) != o32Mode) {
            SetLastError(ERROR_INVALID_HANDLE);
            return 0;
        }
        oldMode = BLACKONWHITE;   //Windows default for a new DC
    }
    SetLastError(ERROR_SUCCESS);
    return oldMode;
}
//******************************************************************************
//******************************************************************************
int WIN32API GetStretchBltMode( HDC arg1)
{
    return O32_GetStretchBltMode(arg1);
}
//******************************************************************************
//******************************************************************************
static ULONG QueryPaletteSize(BITMAPINFOHEADER *pBHdr)
{
        ULONG cbPalette;

        switch (pBHdr->biBitCount)
        {
                case 1:
                case 4:
                case 8:
                        cbPalette = (1 << pBHdr->biBitCount) * sizeof(RGBQUAD);
                        break;

                case 16:
                case 24:
                case 32:
                        cbPalette = 0;
                        break;

                default:
                        dprintf(("QueryPaletteSize: error pBHdr->biBitCount = %d", pBHdr->biBitCount));
                        cbPalette = -1;
        }

   return cbPalette;
}
//******************************************************************************
//******************************************************************************
ULONG CalcBitmapSize(ULONG cBits, LONG cx, LONG cy)
{
        ULONG alignment;
        ULONG factor;
        BOOL flag = TRUE;       //true: '*'     false: '/'

        cy = cy < 0 ? -cy : cy;

        switch(cBits)
        {
                case 1:
                        factor = 8;
                        flag = FALSE;
                        break;

                case 4:
                        factor = 2;
                        flag = FALSE;
                        break;

                case 8:
                        factor = 1;
                        break;

                case 16:
                        factor = 2;
                        break;

                case 24:
                        factor = 3;
                        break;

                case 32:
                        return cx*cy*4;

                default:
                        return 0;
        }

        if (flag)
                alignment = (cx = (cx*factor)) % 4;
        else
                alignment = (cx = ((cx+factor-1)/factor)) % 4;

        if (alignment != 0)
                cx += 4 - alignment;

        return cx*cy;
}
//******************************************************************************
//******************************************************************************
