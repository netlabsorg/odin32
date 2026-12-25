/* $Id: dibitmap.cpp,v 1.44 2004-04-13 14:17:17 sandervl Exp $ */

/*
 * GDI32 dib & bitmap code
 *
 * Copyright 1998 Sander van Leeuwen (sandervl@xs4all.nl)
 * Copyright 1998 Patrick Haller
 * Copyright 2002-2003 Innotek Systemberatung GmbH (sandervl@innotek.de)
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */
#include <os2win.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <misc.h>
#include <cpuhlp.h>
#include <winuser32.h>
#include "dibsect.h"
#include "rgbcvt.h"
#include <stats.h>
#include "oslibgpi.h"
#include <objhandle.h>

#define DBG_LOCALLOG    DBG_dibitmap
#include "dbglocal.h"
#include "gdtrace.h"

ULONG CalcBitmapSize(ULONG cBits, LONG cx, LONG cy);

//******************************************************************************
//Patch 740: the functions here change the bitmap header for Open32 and put the old
//values back afterwards. The header belongs to the program and may be read only:
//PowerPoint XP has bitmaps in the code of MSO.DLL and crashed in CreateDIBitmap. So
//work with a copy (header and color table). buf needs BMICOPY740_SIZE bytes.
//Returns the original for unknown headers.
//******************************************************************************
#define BMICOPY740_SIZE  (124 + 256*sizeof(RGBQUAD))
BITMAPINFO *CopyBitmapInfo740(const BITMAPINFO *info, UINT usage, void *buf)
{
    DWORD cbHeader, cbTable = 0;

    if(info == NULL) return NULL;
    cbHeader = info->bmiHeader.biSize;
    if(cbHeader < sizeof(BITMAPINFOHEADER) || cbHeader > 124) {
        return (BITMAPINFO *)info;
    }
    if(info->bmiHeader.biBitCount <= 8) {
        DWORD nColors = 1 << info->bmiHeader.biBitCount;
        if(info->bmiHeader.biClrUsed && info->bmiHeader.biClrUsed < nColors)
            nColors = info->bmiHeader.biClrUsed;
        cbTable = nColors * ((usage == DIB_PAL_COLORS) ? sizeof(WORD) : sizeof(RGBQUAD));
    }
    else
    if(info->bmiHeader.biCompression == BI_BITFIELDS && cbHeader == sizeof(BITMAPINFOHEADER)) {
        cbTable = 3 * sizeof(DWORD);
    }
    memcpy(buf, info, cbHeader + cbTable);
    return (BITMAPINFO *)buf;
}
//******************************************************************************
//******************************************************************************
HBITMAP WIN32API CreateDIBitmap(HDC hdc, const BITMAPINFOHEADER *lpbmih,
                                DWORD fdwInit, const void *lpbInit,
                                const BITMAPINFO *lpbmi, UINT fuUsage)
{
    int iHeight;
    HBITMAP rc;
    DWORD bitfields[3];
    WORD *newbits = NULL;
    DWORD hdrBuf[(124 + 3) / 4];
    DWORD bmiBuf[BMICOPY740_SIZE / 4];

    //patch 740: don't change the header of the program (see CopyBitmapInfo740)
    if(lpbmih->biSize >= sizeof(BITMAPINFOHEADER) && lpbmih->biSize <= sizeof(hdrBuf)) {
        memcpy(hdrBuf, lpbmih, lpbmih->biSize);
        lpbmih = (BITMAPINFOHEADER *)hdrBuf;
    }
    if(lpbmih->biHeight < 0 && lpbmi && lpbmi->bmiHeader.biHeight < 0) {
        BITMAPINFO *pCopy = CopyBitmapInfo740(lpbmi, fuUsage, bmiBuf);
        if(pCopy != lpbmi) {
            pCopy->bmiHeader.biHeight = -pCopy->bmiHeader.biHeight;
            lpbmi = pCopy;
        }
    }

    //TEMPORARY HACK TO PREVENT CRASH IN OPEN32 (WSeB GA)
    iHeight = lpbmih->biHeight;
    if(lpbmih->biHeight < 0)
    {
        dprintf(("GDI32: CreateDIBitmap negative height! (%d,%d)", lpbmih->biWidth, lpbmih->biHeight));
        ((BITMAPINFOHEADER *)lpbmih)->biHeight = -lpbmih->biHeight;

        if(lpbInit && fdwInit == CBM_INIT)
        {
            // upside down
            HBITMAP rc = 0;
            long lLineByte = DIB_GetDIBWidthBytes(lpbmih->biWidth, lpbmih->biBitCount);
            long lHeight   = lpbmih->biHeight;

            newbits = (WORD *)malloc( lLineByte * lHeight );
            if(newbits) {
                unsigned char *pbSrc = (unsigned char *)lpbInit + lLineByte * (lHeight - 1);
                unsigned char *pbDst = (unsigned char *)newbits;
                for(int y = 0; y < lHeight; y++) {
                    memcpy( pbDst, pbSrc, lLineByte );
                    pbDst += lLineByte;
                    pbSrc -= lLineByte;
                }
                rc = CreateDIBitmap(hdc, lpbmih, fdwInit, newbits, lpbmi, fuUsage);
                free( newbits );
            }

            ((BITMAPINFOHEADER *)lpbmih)->biHeight = iHeight;
            return rc;
	}
    }

    //  For some reason, GPI messes up the colors in DIB_PAL_COLORS mode.
    //  Work around it by converting palette indexes to RGB values
    //  (SetDIBitsToDevice works under the same circumstances though)
    if(fuUsage == DIB_PAL_COLORS && lpbmi->bmiHeader.biSize == sizeof(BITMAPINFOHEADER) &&
       lpbmi->bmiHeader.biBitCount <= 8)
    {
      	// workaround for open32 bug.
      	// If syscolors > 256 and wUsage == DIB_PAL_COLORS.

      	int i;
        UINT biClrUsed;
      	USHORT *pColorIndex = (USHORT *)lpbmi->bmiColors;
      	RGBQUAD *pColors;
      	BITMAPINFO *infoLoc;

        biClrUsed = (lpbmi->bmiHeader.biClrUsed) ? lpbmi->bmiHeader.biClrUsed : (1<<lpbmi->bmiHeader.biBitCount);

        pColors = (RGBQUAD *) alloca(biClrUsed * sizeof(RGBQUAD));
        infoLoc = (BITMAPINFO *) alloca(sizeof(BITMAPINFO) + biClrUsed * sizeof(RGBQUAD));

      	memcpy(infoLoc, lpbmi, sizeof(BITMAPINFO));

      	if(GetDIBColorTable(hdc, 0, biClrUsed, pColors) == 0)
        {
            dprintf(("ERROR: StretchDIBits: GetDIBColorTable failed!!"));
            return FALSE;
        }
      	for(i=0;i<biClrUsed;i++, pColorIndex++)
      	{
            infoLoc->bmiColors[i] = pColors[*pColorIndex];
      	}

      	rc = CreateDIBitmap(hdc, lpbmih, fdwInit, lpbInit, (PBITMAPINFO)infoLoc,
                            DIB_RGB_COLORS);

    	return rc;
    }

    // 2000/09/01 PH Netscape 4.7
    // If color depth of lpbhmi is 16 bit and lpbmi is 8 bit,
    // Open32 will crash since it won't allocate any palette color memory,
    // however wants to copy it later on ...
    int biBitCount = lpbmih->biBitCount;

    if (lpbmih->biBitCount != lpbmi->bmiHeader.biBitCount)
    {
        dprintf(("GDI32: CreateDIBitmap: color depths of bitmaps differ! (%d,%d\n", lpbmih->biBitCount,
                lpbmi->bmiHeader.biBitCount));

        ((BITMAPINFOHEADER *)lpbmih)->biBitCount = lpbmi->bmiHeader.biBitCount;
    }

    switch(lpbmih->biBitCount) {
    case 15:
    case 16: //Default if BI_BITFIELDS not set is RGB 555
        bitfields[0] = (lpbmih->biCompression == BI_BITFIELDS) ? *(DWORD *)lpbmi->bmiColors       : DEFAULT_16BPP_RED_MASK;
        bitfields[1] = (lpbmih->biCompression == BI_BITFIELDS) ? *((DWORD *)lpbmi->bmiColors + 1) : DEFAULT_16BPP_GREEN_MASK;
        bitfields[2] = (lpbmih->biCompression == BI_BITFIELDS) ? *((DWORD *)lpbmi->bmiColors + 2) : DEFAULT_16BPP_BLUE_MASK;
        break;
    case 24:
    case 32:
        bitfields[0] = (lpbmih->biCompression == BI_BITFIELDS) ? *(DWORD *)lpbmi->bmiColors       : DEFAULT_24BPP_RED_MASK;
        bitfields[1] = (lpbmih->biCompression == BI_BITFIELDS) ? *((DWORD *)lpbmi->bmiColors + 1) : DEFAULT_24BPP_GREEN_MASK;
        bitfields[2] = (lpbmih->biCompression == BI_BITFIELDS) ? *((DWORD *)lpbmi->bmiColors + 2) : DEFAULT_24BPP_BLUE_MASK;
        break;
    default:
        bitfields[0] = 0;
        bitfields[1] = 0;
        bitfields[2] = 0;
        break;
    }
    if(bitfields[1] == RGB555_GREEN_MASK && lpbInit && fdwInit == CBM_INIT)
    {//RGB 555?
        dprintf(("RGB 555->565 conversion required %x %x %x", bitfields[0], bitfields[1], bitfields[2]));

        int imgsize = CalcBitmapSize(lpbmih->biBitCount, lpbmih->biWidth, lpbmih->biHeight);

        newbits = (WORD *)malloc(imgsize);
        pRGB555to565(newbits, (WORD *)lpbInit, imgsize/sizeof(WORD));

        lpbInit = newbits;
    }

    //Open32 crashes (jump to NULL) or corrupts the heap for 32 bpp sources with initial
    //data (JDK tray icon: 32 bpp BI_BITFIELDS; JDK splash screen). Convert the data to
    //24 bpp in our own buffer and hand plain 24 bpp headers to Open32.
    BYTE             *conv24  = NULL;
    BITMAPINFOHEADER  hdr24;
    BITMAPINFO        bmi24;
    const BITMAPINFOHEADER *useH = lpbmih;
    const BITMAPINFO       *useI = lpbmi;
    const void             *useBits = lpbInit;
    if(lpbInit && fdwInit == CBM_INIT && lpbmi->bmiHeader.biBitCount == 32 &&
       lpbmi->bmiHeader.biWidth && lpbmi->bmiHeader.biHeight)
    {
        int w = abs(lpbmi->bmiHeader.biWidth);
        int h = abs(lpbmi->bmiHeader.biHeight);
        int dstStride = (w*3 + 3) & ~3;
        conv24 = (BYTE *)HeapAlloc(GetProcessHeap(), 0, (DWORD)dstStride * h);
        if(conv24)
        {
            const BYTE *s = (const BYTE *)lpbInit;
            BYTE *dst = conv24;
            for(int y = 0; y < h; y++)
            {
                BYTE *dp = dst;
                for(int x = 0; x < w; x++) { dp[0] = s[0]; dp[1] = s[1]; dp[2] = s[2]; dp += 3; s += 4; }
                dst += dstStride;
            }
            memcpy(&hdr24, lpbmih, sizeof(BITMAPINFOHEADER));
            hdr24.biSize = sizeof(BITMAPINFOHEADER);
            if(hdr24.biBitCount == 32) hdr24.biBitCount = 24;
            hdr24.biCompression = 0; hdr24.biSizeImage = 0; hdr24.biClrUsed = 0;
            memset(&bmi24, 0, sizeof(bmi24));
            memcpy(&bmi24.bmiHeader, &lpbmi->bmiHeader, sizeof(BITMAPINFOHEADER));
            bmi24.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi24.bmiHeader.biBitCount = 24;
            bmi24.bmiHeader.biCompression = 0;
            bmi24.bmiHeader.biSizeImage = 0;
            bmi24.bmiHeader.biClrUsed = 0;
            bmi24.bmiHeader.biHeight = h;     //data is bottom-up here (top-down input was flipped above)
            useH = &hdr24; useI = &bmi24; useBits = conv24;
        }
    }
    rc = O32_CreateDIBitmap(hdc, useH, fdwInit, useBits, useI, fuUsage);
    if(conv24) HeapFree(GetProcessHeap(), 0, conv24);

    dprintf(("GDI32: CreateDIBitmap %x %x %x %x %x returned %x (%d,%d, bps %d)", hdc, lpbmih, fdwInit, lpbInit, fuUsage, rc, lpbmih->biWidth, lpbmih->biHeight, lpbmih->biBitCount));

    if(newbits) free(newbits);

    ((BITMAPINFOHEADER *)lpbmih)->biHeight   = iHeight;
    ((BITMAPINFOHEADER *)lpbmih)->biBitCount = biBitCount;

    if(rc) {
        STATS_CreateDIBitmap(rc, hdc, lpbmih, fdwInit, lpbInit, lpbmi, fuUsage);
        if(bitfields[1] == RGB565_GREEN_MASK) {
            //mark bitmap as RGB565
            dprintf(("RGB565 bitmap"));
            ObjSetHandleFlag(rc, OBJHANDLE_FLAG_BMP_RGB565, TRUE);
        }
    }

    return rc;
}
//******************************************************************************
//******************************************************************************
//Patch 267 (diagnostic): PSP 7 builds a monochrome mask for its disabled toolbar icons;
//trace how its bitmaps are created (requested size, depth of the DC's own bitmap, real
//depth of the result) for small bitmaps
static void Bmp267(const char *tag, HDC hdc, HBITMAP hbm, int w, int h, UINT planes, UINT bpp)
{
    static int cnt267 = 0;
    BITMAP bm, bmDc;

    if(!hbm || h < 10 || h > 40 || w < 10 || w > 400 || cnt267 >= 400)
        return;
    cnt267++;
    bm.bmBitsPixel = 0xFF; bm.bmPlanes = 0xFF; bm.bmWidth = 0;
    bmDc.bmBitsPixel = 0xFF; bmDc.bmPlanes = 0xFF; bmDc.bmWidth = 0;
    GetObjectA(hbm, sizeof(bm), &bm);
    if(hdc)
    {
        HGDIOBJ hbmDc = GetCurrentObject(hdc, OBJ_BITMAP);
        if(hbmDc) GetObjectA(hbmDc, sizeof(bmDc), &bmDc);
    }
    OdinTraceExt(tag, ((DWORD)(WORD)w << 16) | (WORD)h, (DWORD)hbm);
    OdinTraceExt("BMP267-req", (planes << 16) | bpp, (DWORD)hdc);
    OdinTraceExt("BMP267-res", (bm.bmPlanes << 16) | bm.bmBitsPixel, (DWORD)bm.bmWidth);
    OdinTraceExt("BMP267-dc", (bmDc.bmPlanes << 16) | bmDc.bmBitsPixel, ((DWORD)(WORD)bmDc.bmWidth << 16) | (WORD)bmDc.bmHeight);
}
//******************************************************************************
//******************************************************************************
HBITMAP WIN32API CreateCompatibleBitmap( HDC hdc, int nWidth, int nHeight)
{
    HBITMAP hBitmap;
    pDCData pHps;

    dprintf(("GDI32: CreateCompatibleBitmap. HDC = %08x, w:%d, h:%d",hdc, nWidth, nHeight));

    pHps = (pDCData)OSLibGpiQueryDCData((HPS)hdc);
    if(!pHps)
    {
        SetLastError(ERROR_INVALID_HANDLE);
        return 0;
    }

    //Patch 268: on Windows a memory DC starts with a 1x1 monochrome bitmap, so
    //CreateCompatibleBitmap on a fresh memory DC returns a monochrome bitmap (PSP 7 builds the mask
    //of its disabled toolbar icons that way). Open32's default bitmap is 4 bpp, so we got a color
    //bitmap and the DSPDxax blit painted the whole icon background gray.
    //Patch 654: on by default (tested with PSP 7), ODIN_MONOMASK=0 switches it off. Only for the default bitmap
    //with its 4 bpp: a program can also have selected a real 1x1 color bitmap, that one stays the model.
    {
        static int fMonoMask = -1;
        if(fMonoMask < 0)
        {
            const char *szEnv = getenv("ODIN_MONOMASK");
            fMonoMask = !(szEnv && szEnv[0] == '0');
        }
        if(fMonoMask && pHps->isMemoryPS)
        {
            HGDIOBJ hbmDc = GetCurrentObject(hdc, OBJ_BITMAP);
            BITMAP  bmDc;
            bmDc.bmWidth = 0; bmDc.bmHeight = 0;
            if(hbmDc && GetObjectA(hbmDc, sizeof(bmDc), &bmDc) && bmDc.bmWidth == 1 && bmDc.bmHeight == 1 &&
               bmDc.bmBitsPixel <= 4)
            {
                hBitmap = CreateBitmap(nWidth, nHeight, 1, 1, NULL);
                OdinTraceExt("BMP268-mono", ((DWORD)(WORD)nWidth << 16) | (WORD)nHeight, (DWORD)hBitmap);
                if(hBitmap)
                    return hBitmap;
            }
        }
    }
    hBitmap = O32_CreateCompatibleBitmap(hdc, nWidth, nHeight);
    OdinTraceExt("BMP268-mem", pHps->isMemoryPS, (DWORD)hdc);
    Bmp267("BMP267-compat", hdc, hBitmap, nWidth, nHeight, 0, 0);
    if(hBitmap) {
        STATS_CreateCompatibleBitmap(hBitmap,hdc, nWidth, nHeight);
        if(pHps->hwnd == 1) { //1 == HWND_DESKTOP
            dprintf(("Screen compatible bitmap"));
            ObjSetHandleFlag(hBitmap, OBJHANDLE_FLAG_BMP_SCREEN_COMPATIBLE, 1);
        }
    }

    return hBitmap;
}
//******************************************************************************
//CreateDisardableBitmap is obsolete and can be replaced by CreateCompatibleBitmap
//******************************************************************************
HBITMAP WIN32API CreateDiscardableBitmap(HDC hDC, int nWidth, int nHeight)
{
    dprintf(("GDI32: CreateDisardableBitmap"));
    return CreateCompatibleBitmap(hDC, nWidth, nHeight);
}
//******************************************************************************
//******************************************************************************
HBITMAP WIN32API CreateBitmap(int nWidth, int nHeight, UINT cPlanes,
                              UINT cBitsPerPel, const void *lpvBits)
{
    HBITMAP hBitmap;

    hBitmap = O32_CreateBitmap(nWidth, nHeight, cPlanes, cBitsPerPel, lpvBits);
    Bmp267("BMP267-create", 0, hBitmap, nWidth, nHeight, cPlanes, cBitsPerPel);
    if(hBitmap) STATS_CreateBitmap(hBitmap,nWidth, nHeight, cPlanes, cBitsPerPel, lpvBits);
    return(hBitmap);
}
//******************************************************************************
//******************************************************************************
HBITMAP WIN32API CreateBitmapIndirect( const BITMAP *pBitmap)
{
    HBITMAP hBitmap;

    dprintf(("GDI32: CreateBitmapIndirect (%d,%d) bpp %d bits %x", pBitmap->bmWidth, pBitmap->bmHeight, pBitmap->bmBitsPixel, pBitmap->bmBits));
    hBitmap = O32_CreateBitmapIndirect(pBitmap);
    if(hBitmap) STATS_CreateBitmapIndirect(hBitmap, pBitmap);
    return hBitmap;
}
//******************************************************************************
//*********************************************************************************
//Open32 and DIBSection only understand the classic 40 byte BITMAPINFOHEADER.
//BITMAPV4HEADER/BITMAPV5HEADER (used e.g. by Scintilla for alpha bitmaps) carry
//the colour masks inside the header and place the colour table after the
//larger header. Convert such a header to the classic layout in 'buf'
//(BITMAPINFOHEADER followed by up to 256 colour table entries); returns the
//converted BITMAPINFO, or the original pointer if no conversion is needed.
static BITMAPINFO *NormalizeBitmapInfo(BITMAPINFO *pbmi, UINT iUsage, BYTE *buf)
{
    DWORD biSize = pbmi->bmiHeader.biSize;

    if(biSize <= sizeof(BITMAPINFOHEADER) || biSize < sizeof(BITMAPV4HEADER)) {
        return pbmi;
    }
    BITMAPINFOHEADER *pDst = (BITMAPINFOHEADER *)buf;
    memcpy(pDst, &pbmi->bmiHeader, sizeof(BITMAPINFOHEADER));
    pDst->biSize = sizeof(BITMAPINFOHEADER);

    DWORD *pMasks = (DWORD *)(buf + sizeof(BITMAPINFOHEADER));
    if(pbmi->bmiHeader.biCompression == BI_BITFIELDS) {
        BITMAPV4HEADER *pV4 = (BITMAPV4HEADER *)pbmi;
        pMasks[0] = pV4->bV4RedMask;
        pMasks[1] = pV4->bV4GreenMask;
        pMasks[2] = pV4->bV4BlueMask;
    }
    else if(pbmi->bmiHeader.biBitCount <= 8) {
        DWORD nColors = pbmi->bmiHeader.biClrUsed ? pbmi->bmiHeader.biClrUsed : (1 << pbmi->bmiHeader.biBitCount);
        if(nColors > 256) nColors = 256;
        memcpy(pMasks, (BYTE *)pbmi + biSize, nColors * ((iUsage == DIB_PAL_COLORS) ? sizeof(WORD) : sizeof(RGBQUAD)));
    }
    dprintf(("NormalizeBitmapInfo: converted %d byte header", biSize));
    return (BITMAPINFO *)buf;
}
//******************************************************************************
//*********************************************************************************
HBITMAP WIN32API CreateDIBSection( HDC hdc, BITMAPINFO *pbmi, UINT iUsage,
                                   VOID **ppvBits, HANDLE hSection, DWORD dwOffset)
{
    HBITMAP res = 0;
    BOOL    fFlip = 0;
    int     iHeight, iWidth;
    BOOL    fCreateDC = FALSE;
    BYTE    bmiBuf[sizeof(BITMAPINFOHEADER) + 256*sizeof(RGBQUAD)];
    DWORD   copyBuf[BMICOPY740_SIZE / 4];

    dprintf(("GDI32: CreateDIBSection %x %x %x %x %x %d", hdc, pbmi, iUsage, ppvBits, hSection, dwOffset));

    pbmi = NormalizeBitmapInfo(pbmi, iUsage, bmiBuf);
    if((BYTE *)pbmi != bmiBuf) {        //patch 740: work with a copy
        pbmi = CopyBitmapInfo740(pbmi, iUsage, copyBuf);
    }
    {
        GD_TRACE_FIRST(100) {
            OdinTraceExt("GDI-dibsection", (DWORD)hdc, GD_XY(pbmi->bmiHeader.biBitCount, iUsage));
            OdinTraceExt("GDI-dibsection-size", GD_XY(pbmi->bmiHeader.biWidth, pbmi->bmiHeader.biHeight),
                         pbmi->bmiHeader.biClrUsed);
            if(pbmi->bmiHeader.biBitCount <= 8)
            {
                OdinTraceExt("GDI-dibsection-col0", ((DWORD *)pbmi->bmiColors)[0], ((DWORD *)pbmi->bmiColors)[1]);
                if(pbmi->bmiHeader.biBitCount == 8 && (pbmi->bmiHeader.biClrUsed == 0 || pbmi->bmiHeader.biClrUsed > 100))
                    OdinTraceExt("GDI-dibsection-col10", ((DWORD *)pbmi->bmiColors)[10], ((DWORD *)pbmi->bmiColors)[100]);
            }
        }
    }

    //SvL: 13-9-98: StarCraft uses bitmap with negative height
    iWidth = pbmi->bmiHeader.biWidth;
    if(pbmi->bmiHeader.biWidth < 0)
    {
        dprintf(("CreateDIBSection: width %d", pbmi->bmiHeader.biWidth));
        pbmi->bmiHeader.biWidth = -pbmi->bmiHeader.biWidth;
        fFlip = FLIP_HOR;
    }
    iHeight = pbmi->bmiHeader.biHeight;
    if(pbmi->bmiHeader.biHeight < 0)
    {
        dprintf(("CreateDIBSection: height %d", pbmi->bmiHeader.biHeight));
        pbmi->bmiHeader.biHeight = -pbmi->bmiHeader.biHeight;
        fFlip |= FLIP_VERT;
  }

    //SvL: RP7 (update) calls this api with hdc == 0
    if(hdc == 0) {
        hdc = CreateCompatibleDC(0);
        fCreateDC = TRUE;
    }
    res = O32_CreateDIBitmap(hdc, &pbmi->bmiHeader, 0, NULL, pbmi, iUsage);
    if (res)
    {
        char PalSize;
        DIBSection *dsect;

        dsect = new DIBSection((BITMAPINFOHEADER_W *)&pbmi->bmiHeader, (char *)&pbmi->bmiColors, iUsage, hSection, dwOffset, (DWORD)res, fFlip);

        if(dsect != NULL)
        {
            PalSize = dsect->GetBitCount();

            /* DIB_PAL_COLORS: the color "table" holds indices into the DC's palette.
             * (This used to be done for every section created without ppvBits, also
             * for DIB_RGB_COLORS: the section's own colors were replaced by the DC's
             * default palette. FS98 setup: its 256 color picture lost its colors.) */
            if(iUsage == DIB_PAL_COLORS && PalSize <= 8)
            {
                PALETTEENTRY Pal[256], Tab[256];
                UINT     nrcolors, ncols, i;
                HPALETTE hpalCur;
                WORD    *pIdx = (WORD *)pbmi->bmiColors;

                // Now get the current Palette from the DC
                hpalCur  = GetCurrentObject(hdc, OBJ_PAL);
                nrcolors = GetPaletteEntries(hpalCur, 0, 256, Pal);
                ncols    = pbmi->bmiHeader.biClrUsed ? pbmi->bmiHeader.biClrUsed : (1 << PalSize);
                if(ncols > 256) ncols = 256;
                if(nrcolors) {
                    for(i = 0; i < ncols; i++)
                        Tab[i] = Pal[pIdx[i] < nrcolors ? pIdx[i] : 0];
                    dsect->SetDIBColorTable(0, ncols, Tab);
                }
            }

            if(ppvBits!=NULL)
                *ppvBits = dsect->GetDIBObject();

            pbmi->bmiHeader.biWidth = iWidth;
            pbmi->bmiHeader.biHeight = iHeight;

            if(fCreateDC) DeleteDC(hdc);

            STATS_CreateDIBSection(res, hdc, pbmi, iUsage, ppvBits, hSection, dwOffset);

            return(res);
        }
    }
    if(fCreateDC) DeleteDC(hdc);

    /* Error.  */
    if (res)
        DeleteObject(res);
    if(ppvBits) *ppvBits = NULL;

#ifdef DEBUG
    dprintf(("GDI32: CreateDIBSection, error!\n"));
    dprintf(("pbmi->biWidth    %d", pbmi->bmiHeader.biWidth));
    dprintf(("pbmi->biHeight   %d", pbmi->bmiHeader.biHeight));
    dprintf(("pbmi->biBitCount %d", pbmi->bmiHeader.biBitCount));
#endif

    return 0;
}
//******************************************************************************
//******************************************************************************
UINT WIN32API GetDIBColorTable(HDC hdc, UINT uStartIndex, UINT cEntries,
                               RGBQUAD *pColors)
{
    DIBSection *dsect = DIBSection::findHDC(hdc);
    UINT rc;
    int i;

    dprintf(("GetDIBColorTable %x %d->%d %x", hdc, uStartIndex, cEntries, pColors));

    if(dsect)
    {
       return(dsect->GetDIBColorTable(uStartIndex, cEntries, pColors));
    }
    //TODO: Is this correct?????
    //      Wine returns 0 if bitmap selected into dc with bpp > 8
    HPALETTE hpal = GetCurrentObject(hdc, OBJ_PAL);
    rc = O32_GetPaletteEntries(hpal, uStartIndex, cEntries, (PALETTEENTRY *)pColors);
    for(i=0;i<cEntries;i++)
    {
        BYTE tmp;
        tmp = pColors[i].rgbBlue;
        pColors[i].rgbBlue = pColors[i].rgbRed;
        pColors[i].rgbRed = tmp;
        pColors[i].rgbReserved = 0;
    }
    dprintf(("GDI32: GetDIBColorTable returns %d\n", rc));
    return(rc);
}
//******************************************************************************
//******************************************************************************
UINT WIN32API SetDIBColorTable(HDC hdc, UINT uStartIndex, UINT cEntries,
                               RGBQUAD *pColors)
{
    DIBSection *dsect = DIBSection::findHDC(hdc);

    dprintf(("GDI32: SetDIBColorTable %x %d,%d %x", hdc, uStartIndex, cEntries, pColors));
    {
        GD_TRACE_FIRST(100) {
            OdinTraceExt("GDI-setdibcoltab", (DWORD)hdc | (dsect ? 0 : 0x80000000), GD_XY(uStartIndex, cEntries));
            if(pColors && cEntries > 20)
                OdinTraceExt("GDI-setdibcoltab-col", ((DWORD *)pColors)[10], ((DWORD *)pColors)[20]);
        }
    }
    if(dsect)
    {
         return(dsect->SetDIBColorTable(uStartIndex, cEntries, pColors));
    }
    else return(0);
}
//******************************************************************************
//******************************************************************************
LONG WIN32API GetBitmapBits( HBITMAP hBitmap, LONG arg2, PVOID lpvBits)
{
    dprintf(("GDI32: GetBitmapBits %x", hBitmap));

    if(lpvBits)
    {
        DIBSECTION_CHECK_IF_DIRTY_BMP(hBitmap);
    }
    return O32_GetBitmapBits(hBitmap, arg2, lpvBits);
}
//******************************************************************************
//******************************************************************************
LONG WIN32API SetBitmapBits( HBITMAP hBitmap, LONG arg2, const VOID *  arg3)
{
    LONG ret;

    dprintf(("GDI32: SetBitmapBits %x", hBitmap));
    ret = O32_SetBitmapBits(hBitmap, (DWORD)arg2, arg3);
    DIBSECTION_MARK_INVALID_BMP(hBitmap);
    return ret;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API GetBitmapDimensionEx( HBITMAP hBitmap, PSIZE pSize)
{
    dprintf(("GDI32: GetBitmapDimensionEx %x (%d,%d)", hBitmap, pSize->cx, pSize->cy));
    return O32_GetBitmapDimensionEx(hBitmap, pSize);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API SetBitmapDimensionEx( HBITMAP arg1, int arg2, int arg3, PSIZE  arg4)
{
    dprintf(("GDI32: SetBitmapDimensionEx"));
    return O32_SetBitmapDimensionEx(arg1, arg2, arg3, arg4);
}
//******************************************************************************
//Patch 657: PM's bitmaps need not keep the 4th byte (alpha) of 32 bpp data. Chromium makes its custom cursors with
//SetDIBits(0, ...) followed by CreateIconIndirect, which reads the pixels with GetDIBits: the alpha values of the
//last such SetDIBits are kept here (bottom-up) until they have been read once.
//******************************************************************************
#define ALPHA657_MAX 128
static BYTE    alpha657[ALPHA657_MAX*ALPHA657_MAX];
static HBITMAP hbmAlpha657 = 0;
static int     cxAlpha657, cyAlpha657;

static void KeepAlpha657(HBITMAP hBitmap, const BITMAPINFOHEADER *bih, const BYTE *pBits)
{
    int w = bih->biWidth, h = abs(bih->biHeight), x, y;

    hbmAlpha657 = 0;
    if(!pBits || w <= 0 || h <= 0 || w > ALPHA657_MAX || h > ALPHA657_MAX) return;
    for(y = 0; y < h; y++) {
        const BYTE *row = pBits + ((bih->biHeight < 0) ? h - 1 - y : y) * w * 4;
        for(x = 0; x < w; x++) alpha657[y*w + x] = row[x*4 + 3];
    }
    cxAlpha657  = w;
    cyAlpha657  = h;
    hbmAlpha657 = hBitmap;
}
//******************************************************************************
//******************************************************************************
int WIN32API GetDIBits(HDC hdc, HBITMAP hBitmap, UINT uStartScan, UINT cScanLines,
                       void *lpvBits, PBITMAPINFO lpbi, UINT uUsage)
{
    int nrlines;
    pDCData pHps;
    HDC hdcMem;
    DWORD biCompression;

    dprintf(("GDI32: GetDIBits %x %x %d %d %x %x (biBitCount %d) %d", hdc, hBitmap, uStartScan, cScanLines, lpvBits, lpbi, lpbi->bmiHeader.biBitCount, uUsage));

    if(lpvBits)
    {
        DIBSECTION_CHECK_IF_DIRTY_BMP(hBitmap);
    }

    //SvL: WGSS screws up the DC if it's a memory DC
    //     TODO: Fix in WGSS (tries to select another bitmap in the DC which fails)
    pHps = (pDCData)OSLibGpiQueryDCData((HPS)hdc);
    if(!pHps)
    {
        SetLastError(ERROR_INVALID_HANDLE);
        return 0;
    }
    if(pHps->isMemoryPS) {
         hdcMem = CreateCompatibleDC(0);
    }
    else hdcMem = hdc;

    if(lpvBits) {
        biCompression = lpbi->bmiHeader.biCompression;
    }

    //If the app wants bitmap data and upside down, then flip image
    if(lpvBits && lpbi->bmiHeader.biHeight < 0 && (lpbi->bmiHeader.biCompression == BI_RGB ||
       lpbi->bmiHeader.biCompression == BI_BITFIELDS))
    {
        INT rc = -1;
        long lLineByte;
        LONG height = lpbi->bmiHeader.biHeight;

        lpbi->bmiHeader.biHeight = -lpbi->bmiHeader.biHeight;

        lLineByte = DIB_GetDIBWidthBytes(lpbi->bmiHeader.biWidth, lpbi->bmiHeader.biBitCount);

        dprintf(("flip bitmap (negative height)"));
        char *pNewBits = (char *)malloc( lLineByte * cScanLines );
        if(pNewBits) {
            nrlines = O32_GetDIBits(hdcMem, hBitmap, uStartScan, cScanLines, pNewBits, lpbi, uUsage);

            unsigned char *pbSrc = (unsigned char *)pNewBits + lLineByte * (cScanLines - 1);
            unsigned char *pbDst = (unsigned char *)lpvBits;
            for(int y = 0; y < cScanLines; y++) {
                memcpy( pbDst, pbSrc, lLineByte );
                pbDst += lLineByte;
                pbSrc -= lLineByte;
            }
            free(pNewBits);
        }
        else DebugInt3();

        //restore height
        lpbi->bmiHeader.biHeight = height;
    }
    else if (lpbi->bmiHeader.biHeight < 0)
    {
        LONG cySaved = lpbi->bmiHeader.biHeight;
        lpbi->bmiHeader.biHeight = -cySaved;
        nrlines = O32_GetDIBits(hdcMem, hBitmap, uStartScan, cScanLines, lpvBits, lpbi, uUsage);
        lpbi->bmiHeader.biHeight = cySaved;
    }
    else
        nrlines = O32_GetDIBits(hdcMem, hBitmap, uStartScan, cScanLines, lpvBits, lpbi, uUsage);

    if(lpvBits && hbmAlpha657 != 0 && hBitmap == hbmAlpha657 && lpbi->bmiHeader.biBitCount == 32 &&
       lpbi->bmiHeader.biHeight >= 0 && uStartScan == 0 && cScanLines == cyAlpha657 && nrlines > 0)
    {//patch 657
        for(int i657 = 0; i657 < cxAlpha657*cyAlpha657; i657++)
            ((BYTE *)lpvBits)[i657*4 + 3] = alpha657[i657];
        hbmAlpha657 = 0;
    }

    //691: the query without a buffer must return the size of the bits
    if(!lpvBits && nrlines && lpbi->bmiHeader.biSizeImage == 0 && lpbi->bmiHeader.biBitCount != 0) {
        LONG height691 = lpbi->bmiHeader.biHeight;
        if(height691 < 0) height691 = -height691;
        lpbi->bmiHeader.biSizeImage = DIB_GetDIBWidthBytes(lpbi->bmiHeader.biWidth, lpbi->bmiHeader.biBitCount) * height691;
    }

    if(lpvBits) {
        //WGSS always sets it to BI_RGB
        lpbi->bmiHeader.biCompression = biCompression;
    }

    if(pHps->isMemoryPS)
        DeleteDC(hdcMem);

    //Only return bitfields info if the app wants it
    if(lpvBits && lpbi->bmiHeader.biCompression == BI_BITFIELDS) {
        // set proper color masks (only if lpvBits not NULL)
        switch(lpbi->bmiHeader.biBitCount) {
        case 15:
        case 16: //RGB 565
        {
            DWORD dwFlags;

            dwFlags = ObjQueryHandleFlags(hBitmap);
            if(dwFlags & (OBJHANDLE_FLAG_BMP_SCREEN_COMPATIBLE|OBJHANDLE_FLAG_BMP_RGB565)) {
                ((DWORD*)(lpbi->bmiColors))[0] = RGB565_RED_MASK;
                ((DWORD*)(lpbi->bmiColors))[1] = RGB565_GREEN_MASK;
                ((DWORD*)(lpbi->bmiColors))[2] = RGB565_BLUE_MASK;
            }
            else {
                ((DWORD*)(lpbi->bmiColors))[0] = RGB555_RED_MASK;
                ((DWORD*)(lpbi->bmiColors))[1] = RGB555_GREEN_MASK;
                ((DWORD*)(lpbi->bmiColors))[2] = RGB555_BLUE_MASK;
            }
            break;
        }
        case 24:
        case 32:
            ((DWORD*)(lpbi->bmiColors))[0] = DEFAULT_24BPP_RED_MASK;
            ((DWORD*)(lpbi->bmiColors))[1] = DEFAULT_24BPP_GREEN_MASK;
            ((DWORD*)(lpbi->bmiColors))[2] = DEFAULT_24BPP_BLUE_MASK;
            break;
        }
        dprintf(("BI_BITFIELDS: %x %x %x", ((DWORD*)(lpbi->bmiColors))[0], ((DWORD*)(lpbi->bmiColors))[1], ((DWORD*)(lpbi->bmiColors))[2]));
    }
    if(nrlines && lpvBits && lpbi->bmiHeader.biBitCount == 16 && ((DWORD*)(lpbi->bmiColors))[1] == RGB555_GREEN_MASK)
    {//RGB 555?
        dprintf(("RGB 565->555 conversion required"));

        int imgsize = CalcBitmapSize(lpbi->bmiHeader.biBitCount,
                                     lpbi->bmiHeader.biWidth, nrlines);

        pRGB565to555((WORD *)lpvBits, (WORD *)lpvBits, imgsize/sizeof(WORD));
    }

    //WGSS/Open32 returns 1 when querying the bitmap info; must return nr of scanlines
    //(0 signals failure)
    #if 0//XP returns 1 just like Open32 does for the query bitmap info header mode.
    if (lpvBits == NULL)
    {
       if (nrlines != 0)
           nrlines = cScanLines;
       else
           dprintf(("GetDIBits failed!!"));
    }
    #else
    if (!nrlines)
        dprintf(("GetDIBits failed!!"));
    #endif
    return nrlines;
}
//******************************************************************************
//******************************************************************************
void WIN32API ConvertRGB555to565(LPVOID dest, LPVOID src, UINT imgsize)
{
    pRGB555to565((WORD *)dest, (WORD *)src, imgsize/sizeof(WORD));
}
//******************************************************************************
//******************************************************************************
int WIN32API SetDIBits(HDC hdc, HBITMAP hBitmap, UINT startscan, UINT numlines, const VOID *pBits,
                       const BITMAPINFO *pBitmapInfo, UINT usage)
{
    int ret;
    DWORD bitfields[3];
    WORD *newbits = NULL;
    DWORD bmiBuf[BMICOPY740_SIZE / 4];

    pBitmapInfo = CopyBitmapInfo740(pBitmapInfo, usage, bmiBuf);     //patch 740

    dprintf(("GDI32: SetDIBits %x %x %x %x %x %x %x", hdc, hBitmap, startscan, numlines, pBits, pBitmapInfo, usage));
    {
        GD_TRACE_FIRST(100) {
            OdinTraceExt("GDI-setdibits", (DWORD)hBitmap, GD_XY(pBitmapInfo->bmiHeader.biBitCount, usage));
            OdinTraceExt("GDI-setdibits-size", GD_XY(pBitmapInfo->bmiHeader.biWidth, pBitmapInfo->bmiHeader.biHeight), GD_XY(startscan, numlines));
            if(pBitmapInfo->bmiHeader.biBitCount == 8 && (pBitmapInfo->bmiHeader.biClrUsed == 0 || pBitmapInfo->bmiHeader.biClrUsed > 20))
                OdinTraceExt("GDI-setdibits-col", ((DWORD *)pBitmapInfo->bmiColors)[10], ((DWORD *)pBitmapInfo->bmiColors)[20]);
        }
    }

    if(pBitmapInfo->bmiHeader.biBitCount == 8 && DIBSection::getSection() != NULL) {
        DIBSection *dsect = DIBSection::findObj(hBitmap);
        if(dsect) {
            int n = dsect->SetDIBits8(startscan, numlines, pBits, (const BITMAPINFO_W *)pBitmapInfo, usage);
            if(n >= 0) return n;
        }
    }

    //patch 644: see SetDIBitsToDevice_ (blit.cpp); not needed when the whole bitmap is replaced
    if(startscan != 0 || numlines != abs(pBitmapInfo->bmiHeader.biHeight)) {
        DIBSECTION_CHECK_IF_DIRTY_BMP(hBitmap);
    }

    //patch 656: Windows needs no DC for DIB_RGB_COLORS and Chromium passes 0 for its custom cursors. Open32 rejected
    //that, the bitmap stayed empty. 32 bpp data for a DIB section is written into its memory: PM's bitmap need not
    //keep the 4th byte (alpha). Everything else gets a DC.
    if(hdc == 0) {
        const BITMAPINFOHEADER *bih = &pBitmapInfo->bmiHeader;
        DIBSection *dsect = (DIBSection::getSection() != NULL) ? DIBSection::findObj(hBitmap) : NULL;
        int   h = abs(bih->biHeight);

        if(usage == DIB_RGB_COLORS && bih->biBitCount == 32 && bih->biCompression == BI_RGB && startscan == 0 && numlines == h)
            KeepAlpha657(hBitmap, bih, (const BYTE *)pBits);

        if(dsect && pBits && usage == DIB_RGB_COLORS && bih->biBitCount == 32 && bih->biCompression == BI_RGB &&
           dsect->GetBitCount() == 32 && dsect->GetWidth() == bih->biWidth && dsect->GetHeight() == h &&
           startscan == 0 && numlines == h && dsect->GetDIBObject())
        {
            int   stride = bih->biWidth * 4;
            BOOL  flip   = (bih->biHeight < 0) != (dsect->isTopDown() != 0);

            if(dsect->isInvalid()) dsect->sync();
            for(int y = 0; y < h; y++)
                memcpy(dsect->GetDIBObject() + (flip ? h - 1 - y : y) * stride, (const char *)pBits + y * stride, stride);
            dsect->setDirty();
            dsect->flush();
            return h;
        }
        HDC hdcTmp = CreateCompatibleDC(0);
        if(hdcTmp == 0) return 0;
        ret = SetDIBits(hdcTmp, hBitmap, startscan, numlines, pBits, pBitmapInfo, usage);
        DeleteDC(hdcTmp);
        return ret;
    }

    //SvL: Open32's SetDIBits really messes things up for 1 bpp bitmaps, must use SetBitmapBits
    if(pBitmapInfo->bmiHeader.biBitCount == 1 && startscan == 0 && numlines == pBitmapInfo->bmiHeader.biHeight)
    {//WARNING: hack alert!
        int   dibwidth  = DIB_GetDIBWidthBytes(pBitmapInfo->bmiHeader.biWidth, 1);
        int   bmpwidth  = BITMAP_GetWidthBytes(pBitmapInfo->bmiHeader.biWidth, 1);
        char *newpix    = (char *)malloc(dibwidth*pBitmapInfo->bmiHeader.biHeight);
        char *orgpix    = (char *)pBits;
        int   ret;

        dprintf(("Flipping 1bpp bitmap and calling SetBitmapBits (WORKAROUND) (%d -> %d)", dibwidth, bmpwidth));
        newpix += ((pBitmapInfo->bmiHeader.biHeight-1)*bmpwidth);

        //flip bitmap here; SetDIBits assumes origin is left bottom, SetBitmapBits left top
        //SetDIBits assumes DWORD aligned data
        //SetBitmapBits assumes WORD aligned data
        for(int i=0;i<pBitmapInfo->bmiHeader.biHeight;i++) {
            memcpy(newpix, orgpix, bmpwidth);

            newpix -= bmpwidth;
            orgpix += dibwidth;
        }
        newpix += bmpwidth;
        ret = O32_SetBitmapBits(hBitmap, pBitmapInfo->bmiHeader.biSizeImage, newpix);

        DIBSECTION_MARK_INVALID_BMP(hBitmap);

        free(newpix);
        return ret;
    }
#ifdef DEBUG
    if(pBitmapInfo->bmiHeader.biBitCount == 1) {
        dprintf(("ERROR: SetDIBits does NOT work well for 1 bpp bitmaps!!!!!"));
    }
#endif

    switch(pBitmapInfo->bmiHeader.biBitCount) {
    case 15:
    case 16: //Default if BI_BITFIELDS not set is RGB 555
        bitfields[0] = (pBitmapInfo->bmiHeader.biCompression == BI_BITFIELDS) ?  *(DWORD *)pBitmapInfo->bmiColors       : DEFAULT_16BPP_RED_MASK;
        bitfields[1] = (pBitmapInfo->bmiHeader.biCompression == BI_BITFIELDS) ?  *((DWORD *)pBitmapInfo->bmiColors + 1) : DEFAULT_16BPP_GREEN_MASK;
        bitfields[2] = (pBitmapInfo->bmiHeader.biCompression == BI_BITFIELDS) ?  *((DWORD *)pBitmapInfo->bmiColors + 2) : DEFAULT_16BPP_BLUE_MASK;
        break;

    case 24:
    case 32:
        bitfields[0] = (pBitmapInfo->bmiHeader.biCompression == BI_BITFIELDS) ?  *(DWORD *)pBitmapInfo->bmiColors       : DEFAULT_24BPP_RED_MASK;
        bitfields[1] = (pBitmapInfo->bmiHeader.biCompression == BI_BITFIELDS) ?  *((DWORD *)pBitmapInfo->bmiColors + 1) : DEFAULT_24BPP_GREEN_MASK;
        bitfields[2] = (pBitmapInfo->bmiHeader.biCompression == BI_BITFIELDS) ?  *((DWORD *)pBitmapInfo->bmiColors + 2) : DEFAULT_24BPP_BLUE_MASK;
        break;
    default:
        bitfields[0] = 0;
        bitfields[1] = 0;
        bitfields[2] = 0;
        break;
    }
    if(pBits && bitfields[1] == RGB555_GREEN_MASK)
    {//RGB 555?
        dprintf(("RGB 555->565 conversion required %x %x %x", bitfields[0], bitfields[1], bitfields[2]));

        int imgsize = CalcBitmapSize(pBitmapInfo->bmiHeader.biBitCount,
                                     pBitmapInfo->bmiHeader.biWidth, numlines);

        newbits = (WORD *)malloc(imgsize);
        pRGB555to565(newbits, (WORD *)pBits, imgsize/sizeof(WORD));
        pBits = newbits;
    }

    //If upside down, reverse scanlines and call SetDIBits again
    if(pBitmapInfo->bmiHeader.biHeight < 0 && (pBitmapInfo->bmiHeader.biCompression == BI_RGB ||
       pBitmapInfo->bmiHeader.biCompression == BI_BITFIELDS))
    {
        // upside down
        INT rc = -1;
        long lLineByte;

        ((BITMAPINFO *)pBitmapInfo)->bmiHeader.biHeight = -pBitmapInfo->bmiHeader.biHeight;

        lLineByte = DIB_GetDIBWidthBytes(pBitmapInfo->bmiHeader.biWidth, pBitmapInfo->bmiHeader.biBitCount);

        dprintf(("Reverse bitmap (negative height)"));
        char *pNewBits = (char *)malloc( lLineByte * numlines );
        if(pNewBits) {
            unsigned char *pbSrc = (unsigned char *)pBits + lLineByte * (numlines - 1);
            unsigned char *pbDst = (unsigned char *)pNewBits;
            for(int y = 0; y < numlines; y++) {
                memcpy( pbDst, pbSrc, lLineByte );
                pbDst += lLineByte;
                pbSrc -= lLineByte;
            }
            ret = O32_SetDIBits(hdc, hBitmap, startscan, numlines, pNewBits, pBitmapInfo, usage);
            free(pNewBits);
        }
        else DebugInt3();

        ((BITMAPINFO *)pBitmapInfo)->bmiHeader.biHeight = -pBitmapInfo->bmiHeader.biHeight;
    }
    else {
        ret = O32_SetDIBits(hdc, hBitmap, startscan, numlines, pBits, pBitmapInfo, usage);
    }
    if(newbits) free(newbits);

    DIBSECTION_MARK_INVALID_BMP(hBitmap);

    return ret;
}
//******************************************************************************
//******************************************************************************
