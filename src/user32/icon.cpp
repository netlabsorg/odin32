/* $Id: icon.cpp,v 1.15 2003-02-24 17:02:43 sandervl Exp $ */

/*
 * Win32 icon conversion functions for OS/2
 *
 * Copyright 1998 Sander van Leeuwen
 *
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */
#define INCL_GPIBITMAPS
#define INCL_BITMAPFILEFORMAT
#define INCL_DOSFILEMGR          /* File Manager values      */
#define INCL_DOSERRORS           /* DOS Error values         */
#define INCL_DOSPROCESS          /* DOS Process values       */
#define INCL_DOSMISC             /* DOS Miscellanous values  */
#define INCL_WIN
#include <os2wrap.h>	//Odin32 OS/2 api wrappers
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <string.h>
#ifndef __EMX__
#include <iostream.h>
#endif

#include <win32api.h>
#include <win32type.h>
#include "dib.h"
#include <winicon.h>
#include <misc.h>

#define DBG_LOCALLOG	DBG_icon
#include "dbglocal.h"

#define DIB_RGB_COLORS_W   0
#define DIB_PAL_COLORS_W   1
#define CBM_INIT_W         4


extern "C" VOID WIN32API OdinTraceExt(const char *tag, DWORD a, DWORD b);   // kernel32
extern "C" BOOL WIN32API IsBadReadPtr(const void *lp, UINT cb);             // kernel32
//******************************************************************************
//******************************************************************************
ULONG QueryConvertedIconSize(WINBITMAPINFOHEADER *bmpHdr, int size, BOOL fResizeTo40x40 = FALSE)
{
 int bwsize, colorsize, rgbsize, iconsize;

  if(fResizeTo40x40) {
      bwsize    = DIB_GetDIBImageBytes(40, 40, 1);
      colorsize = DIB_GetDIBImageBytes(40, 40, bmpHdr->biBitCount);
  }
  else {
      bwsize    = DIB_GetDIBImageBytes(bmpHdr->biWidth, (bmpHdr->biHeight/2), 1);
      colorsize = DIB_GetDIBImageBytes(bmpHdr->biWidth, (bmpHdr->biHeight/2), bmpHdr->biBitCount);
  }

  if(bmpHdr->biBitCount <= 8)
        rgbsize = (1<<bmpHdr->biBitCount)*sizeof(RGB2);
  else  rgbsize = 0;

  // (biSizeImage is not needed here; don't write into the resource: it may
  //  be read-only, e.g. the icon of a program a setup creates a link to)
  //bitmapfileheader for AndXor mask + 2 RGB structs + bitmapfileheader
  //for color bitmap + RGB structs for all the colors
  //SvL, 3-3-98: 2*bwsize
  iconsize = 2*sizeof(BITMAPFILEHEADER2) + 2*sizeof(RGB2) +
             rgbsize + 2*bwsize + colorsize;

  return iconsize;
}
//******************************************************************************
//NOTE: offsetBits is the value added to the offBits bitmap structure members
//      (handy for converting icon groups)
//******************************************************************************
void *ConvertIcon(WINBITMAPINFOHEADER *bmpHdr, int size, int *os2size, int offsetBits,
                  BOOL fResizeTo40x40 = FALSE)
{
 RGBQUAD *rgb;
 RGB2    *os2rgb;
 int bwsize, i, colorsize, rgbsize, iconsize, orgbwsize, orgcolorsize;
 BITMAPFILEHEADER2 *iconhdr;
 BITMAPFILEHEADER2 *iconhdr2;
 char *pAnd, *pXor;

  if(fResizeTo40x40) {
      orgbwsize    = DIB_GetDIBImageBytes(bmpHdr->biWidth, (bmpHdr->biHeight/2), 1);
      orgcolorsize = DIB_GetDIBImageBytes(bmpHdr->biWidth, (bmpHdr->biHeight/2), bmpHdr->biBitCount);
      bwsize       = DIB_GetDIBImageBytes(40, 40, 1);
      colorsize    = DIB_GetDIBImageBytes(40, 40, bmpHdr->biBitCount);
  }
  else {
      bwsize    = DIB_GetDIBImageBytes(bmpHdr->biWidth, (bmpHdr->biHeight/2), 1);
      colorsize = DIB_GetDIBImageBytes(bmpHdr->biWidth, (bmpHdr->biHeight/2), bmpHdr->biBitCount);
  }
  //SvL: 28-09-'98: only for <= 8
  if(bmpHdr->biBitCount <= 8)
        rgbsize = (1<<bmpHdr->biBitCount)*sizeof(RGB2);
  else  rgbsize = 0;

  dprintf(("Icon size    : %d", bmpHdr->biSizeImage));
  dprintf(("Icon Width   : %d", bmpHdr->biWidth));
  //height for both the XOR and AND bitmap (color & BW)
  dprintf(("Height       : %d", bmpHdr->biHeight));
  dprintf(("Icon Bitcount: %d", bmpHdr->biBitCount));
  dprintf(("Icon Compress: %d", bmpHdr->biCompression));

  //bitmapfileheader for AndXor mask + 2 RGB structs + bitmapfileheader
  //for color bitmap + RGB structs for all the colors
  //SvL, 3-3-98: 2*bwsize
  iconsize = 2*sizeof(BITMAPFILEHEADER2) + 2*sizeof(RGB2) +
             rgbsize + 2*bwsize + colorsize;

  iconhdr  = (BITMAPFILEHEADER2 *)malloc(iconsize);
  memset(iconhdr, 0, iconsize);
  iconhdr->usType        = BFT_COLORICON;
  iconhdr->cbSize        = sizeof(BITMAPFILEHEADER2);
  iconhdr->xHotspot      = 0;
  iconhdr->yHotspot      = 0;
  iconhdr->offBits       = 2*sizeof(BITMAPFILEHEADER2) +
                           2*sizeof(RGB2) + rgbsize + offsetBits;
  iconhdr->bmp2.cbFix    = sizeof(BITMAPINFOHEADER2);
  if(fResizeTo40x40) {
      iconhdr->bmp2.cx   = (USHORT)40;
      iconhdr->bmp2.cy   = (USHORT)80;
  }
  else {
      iconhdr->bmp2.cx   = (USHORT)bmpHdr->biWidth;
      iconhdr->bmp2.cy   = (USHORT)bmpHdr->biHeight;
  }
  iconhdr->bmp2.cPlanes  = 1;
  iconhdr->bmp2.cBitCount= 1;
  iconhdr->bmp2.cbImage  = 2*bwsize;
  iconhdr->bmp2.cclrUsed = 2;
  iconhdr->bmp2.cclrImportant = 2;
  iconhdr->bmp2.ulCompression   = BCA_UNCOMP;
  iconhdr->bmp2.ulColorEncoding = BCE_RGB;
  os2rgb                 = (RGB2 *)(iconhdr+1);
  memset(os2rgb, 0, sizeof(RGB2));
  memset(os2rgb+1, 0xff, sizeof(RGB)); //not reserved byte!
  iconhdr2               = (BITMAPFILEHEADER2 *)(os2rgb+2);
  iconhdr2->usType       = BFT_COLORICON;
  iconhdr2->cbSize       = sizeof(BITMAPFILEHEADER2);
  iconhdr2->xHotspot     = 0;
  iconhdr2->yHotspot     = 0;
  iconhdr2->offBits      = 2*sizeof(BITMAPFILEHEADER2) +
                           2*sizeof(RGB2) + rgbsize + 2*bwsize + offsetBits;
  iconhdr2->bmp2.cbFix   = sizeof(BITMAPINFOHEADER2);
  if(fResizeTo40x40) {
      iconhdr2->bmp2.cx  = (USHORT)40;
      iconhdr2->bmp2.cy  = (USHORT)40;
  }
  else {
      iconhdr2->bmp2.cx  = (USHORT)bmpHdr->biWidth;
      iconhdr2->bmp2.cy  = (USHORT)(bmpHdr->biHeight/2);
  }
  iconhdr2->bmp2.cPlanes = bmpHdr->biPlanes;
  iconhdr2->bmp2.cBitCount= bmpHdr->biBitCount;
  iconhdr2->bmp2.cbImage  = colorsize;
  iconhdr2->bmp2.cclrUsed = bmpHdr->biClrUsed;
  iconhdr2->bmp2.cclrImportant = bmpHdr->biClrImportant;
  iconhdr2->bmp2.ulCompression   = BCA_UNCOMP;
  iconhdr2->bmp2.ulColorEncoding = BCE_RGB;
  os2rgb                 = (RGB2 *)(iconhdr2+1);
  rgb                    = (RGBQUAD *)(bmpHdr+1);
  if(bmpHdr->biBitCount <= 8) {
        for(i=0;i<(1<<bmpHdr->biBitCount);i++) {
                os2rgb->bRed   = rgb->red;
                os2rgb->bBlue  = rgb->blue;
                os2rgb->bGreen = rgb->green;
                os2rgb++;
                rgb++;
        }
  }

  if(fResizeTo40x40) 
  {
      BYTE *src, *dest;
      int linesizesrc, linesizedest;

      pXor = (char *)os2rgb;
      pAnd = (char *)os2rgb + bwsize;

      if ((size - (bmpHdr->biSize + rgbsize + orgcolorsize + orgbwsize)) == orgbwsize) 
      {//this means an AND and XOR mask is present (interleaved; and/xor)
        char *q;
        int i, linesize;

        //TODO:
        dprintf(("TODO: icon conversion not correct"));
        linesize = DIB_GetDIBWidthBytes(bmpHdr->biWidth, 1);
        q = (char *)rgb + orgcolorsize;
        for (i = 0; i < bmpHdr->biHeight/2; i++) {
          memcpy (pAnd, q, linesize);
          pAnd += linesize;
          q += linesize;

          memcpy (pXor, q, linesize);
          pXor += linesize;
          q += linesize;
        }
      } 
      else {
     	linesizesrc  = DIB_GetDIBWidthBytes(bmpHdr->biWidth, 1);
     	linesizedest = DIB_GetDIBWidthBytes(40, 1);

        src  = (BYTE *)rgb + orgcolorsize;
        dest = (BYTE *)pAnd + 4*linesizedest; //skip 4 lines
        memset((char *)pAnd, 0xFF, bwsize);
        for (i = 0; i < bmpHdr->biHeight/2; i++) {
            for(int j=0;j<linesizesrc;j++) {
                //must skip 4 pixels (4 bits)
                dest[j]   = (dest[j] & 0xF0) | ((src[j] >> 4));
                dest[j+1] = (dest[j+1] & 0x0F) | ((src[j] & 0xF) << 4);
            }
            dest += linesizedest;
            src  += linesizesrc;
        }
        memset (pXor, 0, bwsize);
      }
      linesizesrc  = DIB_GetDIBWidthBytes(32, bmpHdr->biBitCount);
      linesizedest = DIB_GetDIBWidthBytes(40, bmpHdr->biBitCount);
      int skipsize = (4*bmpHdr->biBitCount)/8; //must skip 4 pixels
      src  = (BYTE *)rgb;
      dest = (BYTE *)os2rgb+2*bwsize + 4*linesizedest; //skip 4 rows

      for (i = 0; i < 32; i++) {
          memcpy(dest+skipsize, src, linesizesrc);
          dest += linesizedest;
          src  += linesizesrc;
      }
  }
  else {
      pXor = (char *)os2rgb;
      pAnd = (char *)os2rgb + bwsize;

      if ((size - (bmpHdr->biSize + rgbsize + colorsize + bwsize)) == bwsize) 
      {//this means an AND and XOR mask is present (interleaved; and/xor)
        char *q;
        int i, linesize;

        linesize = DIB_GetDIBWidthBytes(bmpHdr->biWidth, 1);
        q = (char *)rgb + orgcolorsize;
        for (i = 0; i < bmpHdr->biHeight/2; i++) {
          memcpy (pAnd, q, linesize);
          pAnd += linesize;
          q += linesize;

          memcpy (pXor, q, linesize);
          pXor += linesize;
          q += linesize;
        }
      } 
      else {
        memcpy (pAnd, (char *)rgb + colorsize, bwsize);
        memset (pXor, 0, bwsize);
      }
      memcpy((char *)os2rgb+2*bwsize, (char *)rgb, colorsize);
  }
  *os2size = iconsize;
  return (void *)iconhdr;
}

//******************************************************************************
// A Windows DIB icon of size bytes we can convert?
//******************************************************************************
static BOOL IconDIBValid(WINBITMAPINFOHEADER *bmp, int size)
{
  if(bmp == NULL || size < (int)sizeof(WINBITMAPINFOHEADER)) return FALSE;
  if(bmp->biSize < sizeof(WINBITMAPINFOHEADER) || bmp->biWidth <= 0 || bmp->biWidth > 256 ||
     bmp->biHeight <= 0 || bmp->biHeight > 512 || bmp->biCompression != 0 ||
     (bmp->biBitCount != 1 && bmp->biBitCount != 4 && bmp->biBitCount != 8 &&
      bmp->biBitCount != 16 && bmp->biBitCount != 24 && bmp->biBitCount != 32))
      return FALSE;
  if(DIB_GetDIBImageBytes(bmp->biWidth, bmp->biHeight/2, bmp->biBitCount) +
     DIB_GetDIBImageBytes(bmp->biWidth, bmp->biHeight/2, 1) +
     (int)bmp->biSize > size + 4)
      return FALSE;
  return TRUE;
}
//******************************************************************************
// An icon resource we can convert? (Windows DIB icon, sane size and depth,
// completely inside the resource.) Broken or PNG icons are skipped.
//******************************************************************************
static WINBITMAPINFOHEADER *IconResource(HINSTANCE hInstance, WORD id, int *pSize)
{
  HRSRC  hRes = FindResourceA(hInstance, (LPCSTR)(ULONG)id, (LPSTR)NTRT_ICON);
  HGLOBAL hGlob;
  WINBITMAPINFOHEADER *bmp;
  int    size;

  if(hRes == NULL) return NULL;
  size = SizeofResource(hInstance, hRes);
  hGlob = LoadResource(hInstance, hRes);
  if(hGlob == NULL) return NULL;
  bmp = (WINBITMAPINFOHEADER *)LockResource(hGlob);
  if(bmp == NULL || size < (int)sizeof(WINBITMAPINFOHEADER)) return NULL;
  if(IsBadReadPtr(bmp, size)) {
      OdinTraceExt("ICO-badptr", (DWORD)bmp, (DWORD)size);
      return NULL;
  }
  if(bmp->biSize < sizeof(WINBITMAPINFOHEADER) || bmp->biWidth <= 0 || bmp->biWidth > 256 ||
     bmp->biHeight <= 0 || bmp->biHeight > 512 || bmp->biCompression != 0 ||
     (bmp->biBitCount != 1 && bmp->biBitCount != 4 && bmp->biBitCount != 8 &&
      bmp->biBitCount != 16 && bmp->biBitCount != 24 && bmp->biBitCount != 32))
  {
      dprintf(("ConvertIconGroup: icon %d skipped (not a supported icon)", id));
      return NULL;
  }
  if(DIB_GetDIBImageBytes(bmp->biWidth, bmp->biHeight/2, bmp->biBitCount) +
     DIB_GetDIBImageBytes(bmp->biWidth, bmp->biHeight/2, 1) +
     (int)bmp->biSize > size + 4)
  {
      dprintf(("ConvertIconGroup: icon %d skipped (resource too small)", id));
      return NULL;
  }
  *pSize = size;
  return bmp;
}

extern "C" {

//******************************************************************************
//******************************************************************************
void * WIN32API ConvertIconGroup(void *hdr, HINSTANCE hInstance, DWORD *ressize)
{
 IconHeader *ihdr = (IconHeader *)hdr;
 ResourceDirectory *rdir = (ResourceDirectory *)(ihdr + 1);
 int i, groupsize = 0, os2iconsize;
 BITMAPARRAYFILEHEADER2 *bafh, *orgbafh;
 WINBITMAPINFOHEADER    *iconhdr;
 void                   *os2icon;
 HRSRC                   hRes;
 int                     nricons = 0;

  OdinTraceExt("ICO-group", (DWORD)hdr, (DWORD)hInstance);
  if(hdr == NULL || IsBadReadPtr(hdr, sizeof(IconHeader)) ||
     IsBadReadPtr(hdr, sizeof(IconHeader) + ihdr->wCount * sizeof(ResourceDirectory)))
  {
      OdinTraceExt("ICO-group-bad", (DWORD)hdr, 0);
      *ressize = 0;
      return NULL;
  }
  dprintf(("Icon Group type :%d", ihdr->wType));
  dprintf(("Icon Group count:%d", ihdr->wCount));
  for(i=0;i<ihdr->wCount;i++) {
        dprintf2(("Icon    : %d", rdir->wNameOrdinal));
        dprintf2(("Width   : %d", (int)rdir->bWidth));
        dprintf2(("Height  : %d", (int)rdir->bHeight));
        dprintf2(("Colors  : %d", (int)rdir->bColorCount));
        dprintf2(("Bits    : %d", rdir->wBitCount));
        dprintf2(("ResBytes: %d", rdir->lBytesInRes));
        int icoSize;
        WINBITMAPINFOHEADER *ico = IconResource(hInstance, rdir->wNameOrdinal, &icoSize);
        if(ico == NULL) {
            rdir++;
            continue;
        }
        groupsize += QueryConvertedIconSize(ico, icoSize);
        //add centered icon if size is 32x32
        if(rdir->bWidth == 32 && rdir->bHeight == 32 && rdir->wBitCount >= 4 &&
           ico->biWidth == 32 && ico->biHeight == 64)
        {
            groupsize += QueryConvertedIconSize(ico, icoSize, TRUE);
            //extra pixels
            groupsize += (40*8 + 8*32)*rdir->wBitCount/8;
            nricons++;
        }
        nricons++;
        rdir++;
  }
  groupsize = groupsize+nricons*(sizeof(BITMAPARRAYFILEHEADER2) - sizeof(BITMAPFILEHEADER2));
  bafh    = (BITMAPARRAYFILEHEADER2 *)malloc(groupsize);
  memset(bafh, 0, groupsize);
  orgbafh = bafh;

  rdir = (ResourceDirectory *)(ihdr + 1);
  for(i=0;i<ihdr->wCount;i++) {
        bafh->usType    = BFT_BITMAPARRAY;
        bafh->cbSize    = sizeof(BITMAPARRAYFILEHEADER2);
        bafh->cxDisplay = 0;
        bafh->cyDisplay = 0;
        int icoSize2 = 0;
	iconhdr = IconResource(hInstance, rdir->wNameOrdinal, &icoSize2);
        if(iconhdr == NULL) {
                dprintf(("Can't find icon!"));
                rdir++;
                continue;
        }
	os2icon = ConvertIcon(iconhdr, icoSize2, &os2iconsize, (ULONG)bafh - (ULONG)orgbafh + sizeof(BITMAPARRAYFILEHEADER2)-sizeof(BITMAPFILEHEADER2));
        if(os2icon == NULL) {
                dprintf(("Can't convert icon!"));
                rdir++;
                continue;
        }

        if(rdir->bWidth == 32 && rdir->bHeight == 32 && rdir->wBitCount >= 4 &&
           iconhdr->biWidth == 32 && iconhdr->biHeight == 64)
        {
                //add 40x40 icon by centering 32x32 icon in 40x40 grid
                //(resize is really ugly)
               	bafh->offNext = (ULONG)&bafh->bfh2 - (ULONG)orgbafh + os2iconsize;
	        memcpy((char *)&bafh->bfh2, os2icon, os2iconsize);
		free(os2icon);

	        bafh = (BITMAPARRAYFILEHEADER2 *)((ULONG)&bafh->bfh2 + os2iconsize);

                os2icon = ConvertIcon(iconhdr, icoSize2, &os2iconsize, (ULONG)bafh - (ULONG)orgbafh + sizeof(BITMAPARRAYFILEHEADER2)-sizeof(BITMAPFILEHEADER2), TRUE);
        	if(os2icon == NULL) {
                	dprintf(("Can't convert icon!"));
	                rdir++;
	                continue;
	        }
        }

        if(i != ihdr->wCount -1) {
                bafh->offNext = (ULONG)&bafh->bfh2 - (ULONG)orgbafh + os2iconsize;
        }
        else    bafh->offNext = 0;

        memcpy((char *)&bafh->bfh2, os2icon, os2iconsize);
	free(os2icon);

        bafh = (BITMAPARRAYFILEHEADER2 *)((ULONG)&bafh->bfh2 + os2iconsize);

        rdir++;
  }
  *ressize = groupsize;
  return (void *)orgbafh;
}
//******************************************************************************
//******************************************************************************
void *WIN32API ConvertIconGroupIndirect(void *lpIconData, DWORD iconsize,
                                        DWORD *ressize)
{
 ICONDIR *ihdr = (ICONDIR *)lpIconData;
 ICONDIRENTRY *rdir = (ICONDIRENTRY *)(ihdr + 1);
 int i, groupsize = 0, os2iconsize;
 BITMAPARRAYFILEHEADER2 *bafh, *orgbafh;
 WINBITMAPINFOHEADER    *iconhdr;
 void                   *os2icon;
 int                     nricons = 0;
 void                   *winicon;

  // Is this really an .ICO file? (setups create links to AVI files and the
  // like; FS95 crashed converting a 14 MB video as icon)
  if(lpIconData == NULL || iconsize < sizeof(ICONDIR) || ihdr->idReserved != 0 ||
     ihdr->idType != 1 || ihdr->idCount == 0 || ihdr->idCount > 64 ||
     sizeof(ICONDIR) + ihdr->idCount * sizeof(ICONDIRENTRY) > iconsize)
  {
      dprintf(("ConvertIconGroupIndirect: not an icon file"));
      *ressize = 0;
      return NULL;
  }
  for(i=0;i<ihdr->idCount;i++) {
      if(rdir[i].dwImageOffset >= iconsize || rdir[i].dwBytesInRes > iconsize - rdir[i].dwImageOffset ||
         !IconDIBValid((WINBITMAPINFOHEADER *)((char *)lpIconData + rdir[i].dwImageOffset), rdir[i].dwBytesInRes))
      {
          dprintf(("ConvertIconGroupIndirect: icon %d invalid", i));
          *ressize = 0;
          return NULL;
      }
  }
  dprintf(("Icon Group type :%d", ihdr->idType));
  dprintf(("Icon Group count:%d", ihdr->idCount));
  for(i=0;i<ihdr->idCount;i++) {
        dprintf2(("Icon    : %x", rdir->dwImageOffset));
        dprintf2(("Width   : %d", (int)rdir->bWidth));
        dprintf2(("Height  : %d", (int)rdir->bHeight));
        dprintf2(("Colors  : %d", (int)rdir->bColorCount));
        dprintf2(("Bits    : %d", rdir->wBitCount));
        dprintf2(("ResBytes: %d", rdir->dwBytesInRes));

        winicon = (char *)lpIconData + rdir->dwImageOffset;
        groupsize += QueryConvertedIconSize((WINBITMAPINFOHEADER *)winicon,
                                            rdir->dwBytesInRes);
        //add centered icon if size is 32x32
        if(rdir->bWidth == 32 && rdir->bHeight == 32 && rdir->wBitCount >= 4) 
        {
            groupsize += QueryConvertedIconSize((WINBITMAPINFOHEADER *)winicon,
                                                rdir->dwBytesInRes, TRUE);
            //extra pixels
            groupsize += (40*8 + 8*32)*rdir->wBitCount/8;
            nricons++;
        }
        nricons++;
        rdir++;
  }
  groupsize = groupsize+nricons*(sizeof(BITMAPARRAYFILEHEADER2) - sizeof(BITMAPFILEHEADER2));
  bafh    = (BITMAPARRAYFILEHEADER2 *)malloc(groupsize);
  memset(bafh, 0, groupsize);
  orgbafh = bafh;

  rdir = (ICONDIRENTRY *)(ihdr + 1);
  for(i=0;i<ihdr->idCount;i++) {
        bafh->usType    = BFT_BITMAPARRAY;
        bafh->cbSize    = sizeof(BITMAPARRAYFILEHEADER2);
        bafh->cxDisplay = 0;
        bafh->cyDisplay = 0;

        winicon = (char *)lpIconData + rdir->dwImageOffset;
	iconhdr = (WINBITMAPINFOHEADER *)winicon;

	os2icon = ConvertIcon(iconhdr, rdir->dwBytesInRes, &os2iconsize, (ULONG)bafh - (ULONG)orgbafh + sizeof(BITMAPARRAYFILEHEADER2)-sizeof(BITMAPFILEHEADER2));
        if(os2icon == NULL) {
                dprintf(("Can't convert icon!"));
                rdir++;
                continue;
        }

        if(rdir->bWidth == 32 && rdir->bHeight == 32 && rdir->wBitCount >= 4 &&
           iconhdr->biWidth == 32 && iconhdr->biHeight == 64)
        {
                //add 40x40 icon by centering 32x32 icon in 40x40 grid
                //(resize is really ugly)
               	bafh->offNext = (ULONG)&bafh->bfh2 - (ULONG)orgbafh + os2iconsize;
	        memcpy((char *)&bafh->bfh2, os2icon, os2iconsize);
		free(os2icon);

	        bafh = (BITMAPARRAYFILEHEADER2 *)((ULONG)&bafh->bfh2 + os2iconsize);

                os2icon = ConvertIcon(iconhdr, rdir->dwBytesInRes, &os2iconsize, (ULONG)bafh - (ULONG)orgbafh + sizeof(BITMAPARRAYFILEHEADER2)-sizeof(BITMAPFILEHEADER2), TRUE);
        	if(os2icon == NULL) {
                	dprintf(("Can't convert icon!"));
	                rdir++;
	                continue;
	        }
        }

        if(i != ihdr->idCount -1) {
                bafh->offNext = (ULONG)&bafh->bfh2 - (ULONG)orgbafh + os2iconsize;
        }
        else    bafh->offNext = 0;

        memcpy((char *)&bafh->bfh2, os2icon, os2iconsize);
	free(os2icon);

        bafh = (BITMAPARRAYFILEHEADER2 *)((ULONG)&bafh->bfh2 + os2iconsize);

        rdir++;
  }
  *ressize = groupsize;
  return (void *)orgbafh;
}
//******************************************************************************
//******************************************************************************

} // extern "C"
