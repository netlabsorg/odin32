/* $Id: dibsect.cpp,v 1.69 2004-02-16 16:53:32 sandervl Exp $ */

/*
 * GDI32 DIB sections
 *
 * Copyright 1998-2000 Sander van Leeuwen (sandervl@xs4all.nl)
 * Copyright 1998 Patrick Haller
 * Copyright 2002-2003 Innotek Systemberatung GmbH (sandervl@innotek.de)
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 * Basic GPI object and bitmap data synchronization:
 *
 * - CreateDIBSection:
 *      register a memory range for exception notification
 *      set to read/commit during creation
 *
 * - if(exception)
 *      if(invalid)
 *         sync and set to commit/read, clear invalid flag
 *      if(write violation) 
 *         make as dirty and set range to read/write
 *
 * - before GDI operation
 *       if(dirty) 
 *           flush (set bitmap bits), clear dirty flag, set range to readonly
 *
 * - after GDI operation
 *       set invalid flag, set range to invalid
 *
 * - GdiFlush: 
 *       NOP
 *
 * Should probably detect partial changes to avoid having to sync the entire
 * DIB section each time something minor changes.
 *
 * Might get a little bit more complicated when the application gives us a memory
 * mapped file handle. (although we can change the protection flags of aliased pages)
 *
 */
#define  INCL_GPI
#define  INCL_DEV
#define  INCL_DOSFILEMGR
#define  INCL_WIN
#include <os2wrap.h>  //Odin32 OS/2 api wrappers
#include <stdlib.h>
#include <string.h>
#include <win32type.h>
#include <misc.h>
#include <win32api.h>
#include <winconst.h>
#include <winuser32.h>
#include <dcdata.h>
#include "dibsect.h"
static void diff599Forget(void *owner, BOOL gone);        /* 600: diff599.h, included further down */
#include "oslibgpi.h"
#include "rgbcvt.h"
#include <memmap.h>
#include <win/options.h>

#define DBG_LOCALLOG  DBG_dibsect
#include "dbglocal.h"

extern "C" VOID WIN32API OdinTraceExt(const char *tag, DWORD a, DWORD b);

/* diagnosis (ODIN_TRACE set): the first few large 8 bit DIB sections drawn to the screen
   are written as .BMP files next to the trace file (DIBDUMP1.BMP ...), exactly as they
   are handed to PM: color table + pixel rows (bottom-up). */
static void dibDumpBmp(BITMAPINFO2 *hdr, PVOID bits, ULONG widthBytes)
{
    static int    n = 0;
    const char   *tr = getenv("ODIN_TRACE");
    char          name[300], *p, *slash;
    ULONG         hf;
    ULONG         act, wr, cbBits, ncol, i;
    unsigned char fh[14], ih[40], q[4];

    if(!getenv("ODIN_DIBDUMP")) return;     //diagnosis only, on request
    if(!tr || n >= 60 || hdr->cBitCount != 8 || hdr->cx < 100 || hdr->cx > 640 || hdr->cy < 16) return;
    n++;
    strncpy(name, tr, 260); name[260] = 0;
    slash = NULL;
    for(p = name; *p; p++) if(*p == '\\' || *p == '/' || *p == ':') slash = p;
    p = slash ? slash + 1 : name;
    strcpy(p, "DIBD");
    p += 4; *p++ = (char)('0' + n / 10); *p++ = (char)('0' + n % 10); strcpy(p, ".BMP");

    ncol   = 256;
    cbBits = widthBytes * hdr->cy;
    memset(fh, 0, sizeof(fh)); memset(ih, 0, sizeof(ih));
    fh[0] = 'B'; fh[1] = 'M';
    *(ULONG *)(fh + 2)  = 14 + 40 + ncol * 4 + cbBits;
    *(ULONG *)(fh + 10) = 14 + 40 + ncol * 4;
    *(ULONG *)(ih + 0)  = 40;
    *(LONG  *)(ih + 4)  = hdr->cx;
    *(LONG  *)(ih + 8)  = hdr->cy;
    *(USHORT *)(ih + 12) = 1;
    *(USHORT *)(ih + 14) = 8;
    *(ULONG *)(ih + 20) = cbBits;
    *(ULONG *)(ih + 32) = ncol;

    if(DosOpen((PSZ)name, (PHFILE)&hf, &act, 0, FILE_NORMAL, OPEN_ACTION_CREATE_IF_NEW | OPEN_ACTION_REPLACE_IF_EXISTS,
               OPEN_ACCESS_WRITEONLY | OPEN_SHARE_DENYWRITE, NULL) != 0) return;
    DosWrite((HFILE)hf, fh, 14, &wr);
    DosWrite((HFILE)hf, ih, 40, &wr);
    for(i = 0; i < ncol; i++) {
        q[0] = hdr->argbColor[i].bBlue; q[1] = hdr->argbColor[i].bGreen;
        q[2] = hdr->argbColor[i].bRed;  q[3] = 0;
        DosWrite((HFILE)hf, q, 4, &wr);
    }
    DosWrite((HFILE)hf, bits, cbBits, &wr);
    DosClose((HFILE)hf);
    OdinTraceExt("GDI-dibdump", n, ((ULONG)hdr->cx << 16) | hdr->cy);
}

static BOOL WIN32API DIBExceptionNotify(LPVOID lpBase, ULONG offset, BOOL fWriteAccess, 
                                        DWORD dwSize, DWORD dwUserData);


//******************************************************************************
//ODIN.INI [ODINSYSTEM] DIBAlwaysMapped=1 (default): the DIB section bits are
//always committed read/write, like on Windows. Without it Odin write-protects
//them to detect changes; the first write then raises an exception, which kills
//programs that use ESP as a general register in their rasterizers
//(FS95 HG2D.DLL: SYS3171 with ESP=32AB0000). Costs a flush/sync around GDI
//calls on DIB section DCs; DIBAlwaysMapped=0 restores the old tracking.
//******************************************************************************
static BOOL DIBAlwaysMapped()
{
    static int mode = -1;
    if(mode < 0) mode = PROFILE_GetOdinIniInt(ODINSYSTEM_SECTION, "DIBAlwaysMapped", 1) ? 1 : 0;
    return mode;
}
//******************************************************************************
//******************************************************************************
DIBSection::DIBSection(BITMAPINFOHEADER_W *pbmi, char *pColors, DWORD iUsage, DWORD hSection, DWORD dwOffset, HBITMAP hBitmap, int fFlip)
                : bmpBits(NULL), pOS2bmp(NULL), next(NULL), bmpBitsDblBuffer(NULL),
                  hdc(0), hwndParent(0), fDirty(FALSE), fInvalid(FALSE), dwSize(0)
{
 int  palsize=0;

  bmpsize = pbmi->biWidth;
  /* @@@PH 98/06/07 -- high-color bitmaps don't have palette */

  this->fFlip = fFlip;
  os2bmphdrsize = sizeof(BITMAPINFO2);

  switch(pbmi->biBitCount)
  {
        case 1:
            bmpsize = ((bmpsize + 31) & ~31) / 8;
            palsize = ((1 << pbmi->biBitCount))*sizeof(RGB2);
            os2bmphdrsize += palsize;
            break;
        case 4:
            bmpsize = ((bmpsize + 7) & ~7) / 2;
            palsize = ((1 << pbmi->biBitCount))*sizeof(RGB2);
            os2bmphdrsize += palsize;
            break;
        case 8:
            palsize = ((1 << pbmi->biBitCount))*sizeof(RGB2);
            os2bmphdrsize += palsize;
            bmpsize = (bmpsize + 3) & ~3;
            break;
        case 16:
            bmpsize *= 2;
            bmpsize = (bmpsize + 3) & ~3;
            break;
        case 24:
            bmpsize *= 3;
            bmpsize = (bmpsize + 3) & ~3;
            break;
        case 32:
            bmpsize *= 4;
            break;
        default:
            dprintf(("Unsupported nr of bits %d", pbmi->biBitCount));
            DebugInt3();
            break;
   }

   this->hSection = hSection;
   this->dwOffset = dwOffset;
   if(hSection) {
        bmpBits = (char *)MapViewOfFile(hSection, FILE_MAP_ALL_ACCESS_W, 0, dwOffset, bmpsize*pbmi->biHeight - dwOffset);
        if(!bmpBits) {
            dprintf(("Dibsection: mapViewOfFile %x failed!", hSection));
            DebugInt3();
        }
   }
   if(!bmpBits) {
        //Win9x apps (e.g. FS95) read a little past the end of a DIB section;
        //Windows tolerates that (the memory behind it is mapped), so give the
        //bits at least 64 KB of zeroed slack behind the bitmap, rounded to 64 KB
        //(DosAllocMem reserves 64 KB granules anyway). The whole allocation is
        //registered and commit-tracked, so reads and writes there are harmless.
        DWORD cbBits  = bmpsize*pbmi->biHeight;
        DWORD cbAlloc = (cbBits + 0x10000 + 0xFFFF) & ~0xFFFF;
        APIRET rc = DosAllocMem((PPVOID)&bmpBits, cbAlloc,
                                DIBAlwaysMapped() ? (PAG_READ|PAG_WRITE|PAG_COMMIT) : (PAG_READ|PAG_COMMIT));
        if(DIBAlwaysMapped()) fDirty = TRUE;
        if(rc) {
            dprintf(("DosAllocMem failed with %d", rc));
            DebugInt3();
        }
        if(MMAP_RegisterMemoryRange(DIBExceptionNotify, bmpBits, cbAlloc, hBitmap) == FALSE) 
        {
            dprintf(("MMAP_RegisterMemoryRange failed!!"));
            DebugInt3();
        }
        dwSize = cbAlloc;
   }
   else memset(bmpBits, 0, bmpsize*pbmi->biHeight);

   pOS2bmp = (BITMAPINFO2 *)malloc(os2bmphdrsize);

   memset(pOS2bmp, /* set header + palette entries to zero */
          0,
          os2bmphdrsize);

   pOS2bmp->cbFix         = sizeof(BITMAPINFO2) - sizeof(RGB2);
   pOS2bmp->cx            = pbmi->biWidth;
   pOS2bmp->cy            = pbmi->biHeight;
   pOS2bmp->cPlanes       = pbmi->biPlanes;
   pOS2bmp->cBitCount     = pbmi->biBitCount;
   pOS2bmp->ulCompression = pbmi->biCompression; //same as OS/2 (uncompressed, rle8, rle4)
   //SvL: Ignore BI_BITFIELDS_W type (GpiDrawBits fails otherwise)
   if(pOS2bmp->ulCompression == BI_BITFIELDS_W) {
        pOS2bmp->ulCompression = 0;
   }
   pOS2bmp->cbImage       = pbmi->biSizeImage;
   dprintf(("hBitmap                %x", hBitmap));
   dprintf(("pOS2bmp->cx            %d\n", pOS2bmp->cx));
   dprintf(("pOS2bmp->cy            %d\n", pOS2bmp->cy));
   dprintf(("pOS2bmp->cPlanes       %d\n", pOS2bmp->cPlanes));
   dprintf(("pOS2bmp->cBitCount     %d\n", pOS2bmp->cBitCount));
   dprintf(("pOS2bmp->ulCompression %d\n", pOS2bmp->ulCompression));
   dprintf(("pOS2bmp->cbImage       %d\n", pOS2bmp->cbImage));
   dprintf(("Bits at %x, size %d",bmpBits, bmpsize*pbmi->biHeight));

   // clear DIBSECTION structure
   memset(&dibinfo, 0, sizeof(dibinfo));

   // copy BITMAPINFOHEADER data into DIBSECTION structure
   memcpy(&dibinfo.dsBmih, pbmi, sizeof(*pbmi));
   dibinfo.dsBm.bmType      = 0;
   dibinfo.dsBm.bmWidth     = pbmi->biWidth;
   dibinfo.dsBm.bmHeight    = pbmi->biHeight;
   dibinfo.dsBm.bmWidthBytes= bmpsize;
   dibinfo.dsBm.bmPlanes    = pbmi->biPlanes;
   dibinfo.dsBm.bmBitsPixel = pbmi->biBitCount;
   dibinfo.dsBm.bmBits      = bmpBits;

   dibinfo.dshSection       = hSection;
   dibinfo.dsOffset         = dwOffset;

   if(iUsage == DIB_PAL_COLORS || pbmi->biBitCount <= 8)
   {
        dibinfo.dsBitfields[0] = dibinfo.dsBitfields[1] = dibinfo.dsBitfields[2] = 0;
        if(palsize) {
            SetDIBColorTable(0, (pbmi->biClrUsed) ? pbmi->biClrUsed : (1 << pbmi->biBitCount), (RGBQUAD *)(pbmi+1));
        }
   }
   else {
        switch(pbmi->biBitCount)
        {
           case 16:
                dibinfo.dsBitfields[0] = (pbmi->biCompression == BI_BITFIELDS_W) ? *(DWORD *)pColors : 0x7c00;
                dibinfo.dsBitfields[1] = (pbmi->biCompression == BI_BITFIELDS_W) ? *((DWORD *)pColors + 1) : 0x03e0;
                dibinfo.dsBitfields[2] = (pbmi->biCompression == BI_BITFIELDS_W) ? *((DWORD *)pColors + 2) : 0x001f;
                break;

           case 24:
           case 32:
                dibinfo.dsBitfields[0] = (pbmi->biCompression == BI_BITFIELDS_W) ? *(DWORD *)pColors       : 0xff0000;
                dibinfo.dsBitfields[1] = (pbmi->biCompression == BI_BITFIELDS_W) ? *((DWORD *)pColors + 1) : 0x00ff00;
                dibinfo.dsBitfields[2] = (pbmi->biCompression == BI_BITFIELDS_W) ? *((DWORD *)pColors + 2) : 0x0000ff;
                if(dibinfo.dsBitfields[0] != 0xff0000 && dibinfo.dsBitfields[1] != 0xff00 && dibinfo.dsBitfields[2] != 0xff) {
                    dprintf(("DIBSection: unsupported bitfields for 32 bits bitmap!!"));
                }
                break;
        }
        dprintf(("BI_BITFIELDS_W %x %x %x", dibinfo.dsBitfields[0], dibinfo.dsBitfields[1], dibinfo.dsBitfields[2]));
   }
   //double buffer for rgb 555 dib sections (for conversion) or flipped sections
   if(dibinfo.dsBitfields[1] == 0x03e0 || (fFlip & FLIP_VERT)) {
        DosAllocMem((PPVOID)&bmpBitsDblBuffer, bmpsize*pbmi->biHeight, PAG_READ|PAG_WRITE|PAG_COMMIT);
   }

   this->hBitmap = hBitmap;
   this->iUsage = iUsage;

   lock();
   if(section == NULL)
   {
     dprintf(("section was NULL\n"));
     section = this;
   }
   else
   {
     DIBSection *dsect = section;
     dprintf2(("Increment section starting at %08X\n",dsect));

     while ( (dsect->next != this) &&
             (dsect->next != NULL) )
     {
////       dprintf2(("Increment section to %08X\n",dsect->next));
       dsect = dsect->next;
     }
     dsect->next = this;
   }
   unlock();
}
//******************************************************************************
//******************************************************************************
DIBSection::~DIBSection()
{
   dprintf(("Delete DIBSection %x", hBitmap));

   if(hSection) {
       UnmapViewOfFile(bmpBits);
   }
   else 
   {
       if(MMAP_UnregisterMemoryRange(bmpBits) == FALSE) 
       {
           dprintf(("MMAP_UnregisterMemoryRange failed!!"));
           DebugInt3();
       }
       if(bmpBits)
           DosFreeMem(bmpBits);
   }

   if(bmpBitsDblBuffer) {
       diff599Forget(this, TRUE);
       DosFreeMem(bmpBitsDblBuffer);
   }

   if(pOS2bmp)
       free(pOS2bmp);

   lock();
   if(section == this)
   {
       section = this->next;
   }
   else
   {
       DIBSection *dsect = section;

       while(dsect->next != this)
       {
           dsect = dsect->next;
       }
       dsect->next = this->next;
   }
   unlock();
}
//******************************************************************************
//******************************************************************************
int DIBSection::SetDIBColorTable(int startIdx, int cEntries, RGBQUAD *rgb)
{
 int i, end;

  dprintf(("SetDIBColorTable %d %d %x", startIdx, cEntries, rgb));

  if(pOS2bmp->cBitCount > 8) {
      dprintf(("DIBSection::SetDIBColorTable: bpp > 8; ignore"));
      return 0;
  }

  end = startIdx + cEntries;
  if(end > (1 << pOS2bmp->cBitCount)) {
      end = (1 << pOS2bmp->cBitCount);
      cEntries = end - startIdx;
  }

  memcpy(&pOS2bmp->argbColor[startIdx], rgb, cEntries*sizeof(RGB2));
  {
      static int cnt = 0;
      if(cnt++ < 40) OdinTraceExt("GDI-dibcoltab-rgb", (DWORD)hBitmap,
                                  (startIdx << 16) | (cEntries & 0xFFFF));
      if(cnt < 40 && startIdx == 0 && cEntries > 10)
          OdinTraceExt("GDI-dibcoltab-rgb-col", *(DWORD *)&pOS2bmp->argbColor[1], *(DWORD *)&pOS2bmp->argbColor[10]);
  }

  for(i=startIdx;i<end;i++)
  {
    pOS2bmp->argbColor[i].fcOptions = 0;
    dprintf2(("Index %d : 0x%08X\n",i, *((ULONG*)(&pOS2bmp->argbColor[i])) ));
  }
  return(cEntries);
}
//******************************************************************************
//******************************************************************************
int DIBSection::SetDIBColorTable(int startIdx, int cEntries, PALETTEENTRY *palentry)
{
 int i, end;

  if(pOS2bmp->cBitCount > 8) {
      dprintf(("DIBSection::SetDIBColorTable: bpp > 8; ignore"));
      return 0;
  }

  end = startIdx + cEntries;
  if(end > (1 << pOS2bmp->cBitCount)) {
      end = (1 << pOS2bmp->cBitCount);
  }
  {
      static int cnt = 0;
      if(cnt++ < 40) OdinTraceExt("GDI-dibcoltab-pal", (DWORD)hBitmap,
                                  (startIdx << 16) | ((end - startIdx) & 0xFFFF));
  }
  for(i=startIdx;i<end;i++)
  {
    pOS2bmp->argbColor[i].fcOptions = 0;
    pOS2bmp->argbColor[i].bBlue  = palentry[i].peBlue;
    pOS2bmp->argbColor[i].bGreen = palentry[i].peGreen;
    pOS2bmp->argbColor[i].bRed   = palentry[i].peRed;
    dprintf2(("Index %d : 0x%08X\n",i, *((ULONG*)(&pOS2bmp->argbColor[i])) ));
  }

  return end - startIdx;
}
//******************************************************************************
//******************************************************************************
int DIBSection::GetDIBColorTable(int startIdx, int cEntries, RGBQUAD *rgb)
{
  int i, end = startIdx + cEntries;

  if(pOS2bmp->cBitCount > 8) {
      dprintf(("DIBSection::GetDIBColorTable: bpp > 8 -> return 0"));
      return 0;
  }
  if(end > (1 << pOS2bmp->cBitCount)) {
      end = (1 << pOS2bmp->cBitCount);
      dprintf(("DIBSection::GetDIBColorTable: %d->%d", startIdx, end));
  }
  memcpy(rgb, &pOS2bmp->argbColor[startIdx], cEntries*sizeof(RGBQUAD));

  for(i=0;i<cEntries;i++) {
    rgb[i].rgbReserved = 0;
  }

  return end - startIdx;
}
//******************************************************************************
//******************************************************************************
//Timing of slow blits (diagnostics): where does the time of a blit go?
//Uses the Win32 performance counter of KERNEL32 (DosTmrQueryTime directly
//kept Supermium from showing its window).
typedef struct { ULONG lo; LONG hi; } DIBQWORD;
extern "C" BOOL WIN32API QueryPerformanceCounter(DIBQWORD *);
extern "C" BOOL WIN32API QueryPerformanceFrequency(DIBQWORD *);
static ULONG dibTmrFreq = 0;
extern volatile ULONG *g_holdUntil625;                  /* 625: blit.cpp */
#include "diff599.h"
#include "blt591.h"
static ULONG dibTmrUs(void)
{
    if(!blt591On()) return 0;   //timing diagnostics switched off (591: only with ODIN_VIZSTAT=1)
    DIBQWORD q;
    if(!dibTmrFreq) {
        if(!QueryPerformanceFrequency(&q) || q.hi) return 0;
        dibTmrFreq = q.lo;
    }
    if(!dibTmrFreq || !QueryPerformanceCounter(&q)) return 0;
    unsigned long long t = ((unsigned long long)(ULONG)q.hi << 32) | q.lo;
    return (ULONG)((t / dibTmrFreq) * 1000000ULL + (t % dibTmrFreq) * 1000000ULL / dibTmrFreq);
}
#include "hold605.h"
static int   dibSlowTrace = 300;

//******************************************************************************
//Patch 554: the display driver removes a software mouse pointer from the screen while
//it draws below it. With one big blit (video, scrolling) the pointer was gone for the
//whole copy and flickered. Draw everything around the pointer first and the small
//square below it last and separately, so it is only gone for that moment.
//Returns FALSE if the pointer is not in the way: the caller draws as before.
//ODIN_CURSPLIT=0 switches it off.
//******************************************************************************
static BOOL drawAroundPointer554(HPS hps, HWND hwnd, PVOID bits, BITMAPINFO2 *bmp, POINTL *pt, ULONG mode, LONG *result)
{
  static int  fOn = -1;
  static LONG cxPtr = 0, cyPtr = 0;
  POINTL ptl, dev[2], p[4];
  LONG   x0, y0, x1, y1, a0, b0, a1, b1, rc = GPI_OK;
  LONG   box[5][4];
  int    i;

  if(fOn < 0) {
      const char *e = getenv("ODIN_CURSPLIT");
      cxPtr = WinQuerySysValue(HWND_DESKTOP, SV_CXPOINTER);
      cyPtr = WinQuerySysValue(HWND_DESKTOP, SV_CYPOINTER);
      if(cxPtr < 16 || cxPtr > 128) cxPtr = 32;
      if(cyPtr < 16 || cyPtr > 128) cyPtr = 32;
      fOn = !(e && *e == '0');
  }
  if(!fOn) return FALSE;

  x0 = pt[0].x; y0 = pt[0].y; x1 = pt[1].x; y1 = pt[1].y;           //inclusive
  if(x1 - x0 < 3*cxPtr && y1 - y0 < 3*cyPtr) return FALSE;          //small anyway
  if(!WinQueryPointerPos(HWND_DESKTOP, &ptl)) return FALSE;
  if(!WinMapWindowPoints(HWND_DESKTOP, hwnd, &ptl, 1)) return FALSE;

  //the pointer in the coordinates of this presentation space (only a shift is supported)
  dev[0] = pt[0]; dev[1] = pt[1];
  if(!GpiConvert(hps, CVTC_WORLD, CVTC_DEVICE, 2, dev)) return FALSE;
  if(dev[1].x - dev[0].x != x1 - x0 || dev[1].y - dev[0].y != y1 - y0) return FALSE;
  ptl.x -= dev[0].x - x0;
  ptl.y -= dev[0].y - y0;

  a0 = ptl.x - cxPtr; a1 = ptl.x + cxPtr;                           //the hot spot can be anywhere in it
  b0 = ptl.y - cyPtr; b1 = ptl.y + cyPtr;
  if(a0 < x0) a0 = x0;
  if(b0 < y0) b0 = y0;
  if(a1 > x1) a1 = x1;
  if(b1 > y1) b1 = y1;
  if(a0 > a1 || b0 > b1) return FALSE;                              //pointer is elsewhere

  box[0][0] = x0;     box[0][1] = y0;     box[0][2] = x1;     box[0][3] = b0 - 1;   //below
  box[1][0] = x0;     box[1][1] = b1 + 1; box[1][2] = x1;     box[1][3] = y1;       //above
  box[2][0] = x0;     box[2][1] = b0;     box[2][2] = a0 - 1; box[2][3] = b1;       //left
  box[3][0] = a1 + 1; box[3][1] = b0;     box[3][2] = x1;     box[3][3] = b1;       //right
  box[4][0] = a0;     box[4][1] = b0;     box[4][2] = a1;     box[4][3] = b1;       //pointer
  for(i = 0; i < 5; i++) {
      LONG r;
      if(box[i][0] > box[i][2] || box[i][1] > box[i][3]) continue;
      p[0].x = box[i][0]; p[0].y = box[i][1];
      p[1].x = box[i][2]; p[1].y = box[i][3];
      p[2].x = pt[2].x + (p[0].x - x0);     p[2].y = pt[2].y + (p[0].y - y0);
      p[3].x = pt[2].x + (p[1].x - x0) + 1; p[3].y = pt[2].y + (p[1].y - y0) + 1;
      r = GpiDrawBits(hps, bits, bmp, 4, p, 0xCC, mode);
      if(r != GPI_OK) rc = r;
  }
  *result = rc;
  return TRUE;
}
BOOL DIBSection::BitBlt(HDC hdcDest, int nXdest, int nYdest, int nDestWidth,
                        int nDestHeight, int nXsrc, int nYsrc,
                        int nSrcWidth, int nSrcHeight, DWORD Rop)
{
  ULONG tStart = dibTmrUs();
  ULONG dibT1 = tStart, dibT2 = tStart;
 HPS    hps = (HPS)hdcDest;
 POINTL point[4];
 LONG   rc, hdcHeight, hdcWidth;
 PVOID  bitmapBits = NULL;
 int    oldyinversion = 0;
 BOOL   fRestoryYInversion = FALSE, fFrameWindowDC = FALSE;
 HWND   hwndDest;
 pDCData pHps;

  pHps = (pDCData)OSLibGpiQueryDCData((HPS)hdcDest);
  if(!pHps)
  {
        SetLastError(ERROR_INVALID_HANDLE_W);
        return FALSE;
  }

  hwndDest = WindowFromDC(hdcDest); //could return desktop window, so check that
  if(hwndDest && pHps->hwnd && !pHps->isClient) {
        fFrameWindowDC = TRUE;
  }

  dprintf(("DIBSection::BitBlt %x %X (hps %x) %x to(%d,%d)(%d,%d) from (%d,%d)(%d,%d) rop %x flip %x",
          hBitmap, hdcDest, hps, hwndDest, nXdest, nYdest, nDestWidth, nDestHeight,
          nXsrc, nYsrc, nSrcWidth, nSrcHeight, Rop, fFlip));

  //shortcut; better to sync it here instead of in the exception handler
  //(pages touched inside PMGPI)
  if(isInvalid()) {
      sync();
  }

  /* 8 bit DIB section -> 8 bit DIB section, plain copy: done in memory, as Windows does.
   * Through PM (draw into the target's PM bitmap, then read it back) the picture came
   * out sheared and with wrong colors (FS95 "Show this screen at startup" line). */
  if(Rop == 0xCC0020 && pOS2bmp->cBitCount == 8 &&
     nSrcWidth == nDestWidth && nSrcHeight == nDestHeight && nDestWidth > 0 && nDestHeight > 0)
  {
      DIBSection *dst = findHDC(hdcDest);
      POINT vp, wp;
      if(dst && dst != this && dst->pOS2bmp && dst->pOS2bmp->cBitCount == 8 &&
         GetMapMode(hdcDest) == 1 /*MM_TEXT*/ &&
         GetViewportOrgEx(hdcDest, &vp) && GetWindowOrgEx(hdcDest, &wp) &&
         vp.x == 0 && vp.y == 0 && wp.x == 0 && wp.y == 0)
      {
          int  sx = nXsrc, sy = nYsrc, dx = nXdest, dy = nYdest, w = nDestWidth, h = nDestHeight;
          int  sw = pOS2bmp->cx, sh = pOS2bmp->cy, dw = dst->pOS2bmp->cx, dh = dst->pOS2bmp->cy;
          int  sStride = dibinfo.dsBm.bmWidthBytes, dStride = dst->dibinfo.dsBm.bmWidthBytes;
          BYTE xlat[256];
          int  same = 1, i, j, y;

          /* clip to both bitmaps */
          if(sx < 0) { dx -= sx; w += sx; sx = 0; }
          if(sy < 0) { dy -= sy; h += sy; sy = 0; }
          if(dx < 0) { sx -= dx; w += dx; dx = 0; }
          if(dy < 0) { sy -= dy; h += dy; dy = 0; }
          if(sx + w > sw) w = sw - sx;
          if(sy + h > sh) h = sh - sy;
          if(dx + w > dw) w = dw - dx;
          if(dy + h > dh) h = dh - dy;
          if(w <= 0 || h <= 0) { SetLastError(ERROR_SUCCESS_W); return TRUE; }

          if(dst->isInvalid()) dst->sync();

          /* different color tables: map each index to the nearest color of the target */
          for(i = 0; i < 256; i++) {
              RGB2 *a = &pOS2bmp->argbColor[i];
              RGB2 *b = &dst->pOS2bmp->argbColor[i];
              if(a->bRed != b->bRed || a->bGreen != b->bGreen || a->bBlue != b->bBlue) { same = 0; break; }
          }
          for(i = 0; i < 256; i++) {
              if(same) { xlat[i] = (BYTE)i; continue; }
              RGB2 *a = &pOS2bmp->argbColor[i];
              long best = 0x7FFFFFFF; int bi = 0;
              for(j = 0; j < 256; j++) {
                  RGB2 *b = &dst->pOS2bmp->argbColor[j];
                  long dr = a->bRed - b->bRed, dg = a->bGreen - b->bGreen, db = a->bBlue - b->bBlue;
                  long d = dr*dr + dg*dg + db*db;
                  if(d < best) { best = d; bi = j; if(d == 0) break; }
              }
              xlat[i] = (BYTE)bi;
          }

          if(!DIBAlwaysMapped())
              DosSetMem(dst->bmpBits, dst->dwSize, PAG_READ | PAG_WRITE);
          for(y = 0; y < h; y++) {
              BYTE *ps = (BYTE *)bmpBits + ((fFlip & FLIP_VERT) ? (sy + y) : (sh - 1 - (sy + y))) * sStride + sx;
              BYTE *pd = (BYTE *)dst->bmpBits + ((dst->fFlip & FLIP_VERT) ? (dy + y) : (dh - 1 - (dy + y))) * dStride + dx;
              if(same) memcpy(pd, ps, w);
              else for(i = 0; i < w; i++) pd[i] = xlat[ps[i]];
          }
          /* bring the target's PM bitmap up to date now: the caller marks the target
             invalid after every blit, which reads the PM bitmap back into the bits */
          dst->fDirty = TRUE;
          dst->flush();
          {
              static int cnt = 0;
              if(cnt++ < 20) OdinTraceExt("GDI-dib2dib", ((DWORD)w << 16) | h, same);
          }
          SetLastError(ERROR_SUCCESS_W);
          return TRUE;
      }
  }

  //Windows clips the source rectangle to the bitmap; GpiDrawBits does not and
  //reads (or writes) past the end of the bits if it is not clipped here
  if(nSrcWidth > 0 && nSrcHeight > 0 && nDestWidth > 0 && nDestHeight > 0)
  {
      int  cxBmp = pOS2bmp->cx, cyBmp = pOS2bmp->cy;
      int  origSW = nSrcWidth, origSH = nSrcHeight, origDW = nDestWidth, origDH = nDestHeight;

      if(nXsrc < 0) {
          int d  = -nXsrc;
          int dd = (int)((long long)d * origDW / origSW);
          nXdest += dd; nDestWidth -= dd; nSrcWidth -= d; nXsrc = 0;
      }
      if(nXsrc + nSrcWidth > cxBmp) {
          int over = nXsrc + nSrcWidth - cxBmp;
          int dd   = (int)((long long)over * origDW / origSW);
          nDestWidth -= dd; nSrcWidth -= over;
      }
      if(nYsrc < 0) {
          int d  = -nYsrc;
          int dd = (int)((long long)d * origDH / origSH);
          nYdest += dd; nDestHeight -= dd; nSrcHeight -= d; nYsrc = 0;
      }
      if(nYsrc + nSrcHeight > cyBmp) {
          int over = nYsrc + nSrcHeight - cyBmp;
          int dd   = (int)((long long)over * origDH / origSH);
          nDestHeight -= dd; nSrcHeight -= over;
      }
      if(nSrcWidth <= 0 || nSrcHeight <= 0 || nDestWidth <= 0 || nDestHeight <= 0) {
          SetLastError(ERROR_SUCCESS_W);
          return TRUE;          //nothing of the source bitmap is visible
      }
  }

  //Patch 625: no picture for a moment (user32, window.cpp); the window is drawn anew afterwards
  if(hwndDest && g_holdUntil625 && *g_holdUntil625 && pOS2bmp->cBitCount == 32 &&
     (LONG)(*g_holdUntil625 - GetTickCount()) > 0) {
      SetLastError(ERROR_SUCCESS_W);
      return TRUE;
  }
  if(hwndDest) {
        RECT rect;

        if(fFrameWindowDC) {
              GetWindowRect(hwndDest, &rect);
        }
        else  GetClientRect(hwndDest, &rect);
        hdcHeight = rect.bottom - rect.top;
        hdcWidth  = rect.right - rect.left;
        dprintf(("DIBSection::BitBlt hdc size (%d,%d) (WINDOW)", hdcWidth, hdcHeight));
  }
  else {
        hdcHeight = pHps->bitmapHeight;
        hdcWidth  = pHps->bitmapWidth;
        dprintf(("DIBSection::BitBlt hdc size (%d,%d) (BMP)", hdcWidth, hdcHeight));
  }

  //Don't clip destination size to destination DC size
  //This messes up the two bitmaps in the opening window of Opera 6
  //(choice between MDI & SDI interface)

  //win32 coordinates are relative to left top, OS/2 expects left bottom
  //source rectangle is non-inclusive (top, right not included)
  //destination rectangle is incl.-inclusive (everything included)

  point[0].x = nXdest;
  point[1].x = nXdest + nDestWidth - 1;
#ifdef INVERT
  point[0].y = hdcHeight - nYdest - nDestHeight;
  point[1].y = hdcHeight - nYdest - 1;
#else
  point[0].y = nYdest;
  point[1].y = nYdest + nDestHeight - 1;
#endif

  //target rectangle is inclusive-inclusive
  point[2].x = nXsrc;
  point[3].x = nXsrc + nSrcWidth;
#ifdef INVERT
  point[2].y = pOS2bmp->cy - nYsrc - nSrcHeight;
  point[3].y = pOS2bmp->cy - nYsrc;
#else
  point[2].y = nYsrc;
  point[3].y = nYsrc + nSrcHeight;
#endif

#ifdef INVERT
  oldyinversion = GpiQueryYInversion(hps);
  if(oldyinversion != 0) {
        POINT viewpt, winpt;

        GetViewportOrgEx(hps, &viewpt);
        GetWindowOrgEx(hps, &winpt);

        dprintf(("Viewport origin (%d,%d)", viewpt.x, viewpt.y));
        dprintf(("Windows  origin (%d,%d)", winpt.x, winpt.y));
        
        /* By resetting y inversion to 0, we must take the new windows
         * origin into account. The default matrix set up for the origin
         * depends on y inversion. Therefor we must add the y origin value,
         * multiplied by two, to the top & bottom coordinates 
         */
        point[0].y -= winpt.y*2;
        point[1].y -= winpt.y*2;

        /* By resetting y inversion to 0, we must take the new viewport
         * origin into account. The default matrix set up for the origin
         * depends on y inversion. Therefor we must subtract the y origin value,
         * multiplied by two, from the top & bottom coordinates 
         */
        point[0].y -= viewpt.y*2;
        point[1].y -= viewpt.y*2;

        GpiEnableYInversion(hps, 0);
        fRestoryYInversion = TRUE;
  }
#else
  dprintf(("Sync destination dibsection: hdc y inversion = %d", GpiQueryYInversion(hdc)));
#endif

  dprintf(("DIBSection::BitBlt (%d,%d)(%d,%d) from (%d,%d)(%d,%d) dim (%d,%d)(%d,%d)", point[0].x, point[0].y,
           point[1].x, point[1].y, point[2].x, point[2].y, point[3].x, point[3].y,
           nDestWidth, nDestHeight, nSrcWidth, nSrcHeight));

#ifdef DEBUG
  RECTL rcltemp;
  GreGetDCOrigin(hps, (PPOINTL)&rcltemp);
  dprintf(("origin (%d,%d) yinv %d", rcltemp.xLeft, rcltemp.yBottom, oldyinversion));
#endif

  if(fFlip & FLIP_HOR)
  {
      ULONG x;
      x = point[0].x;
      point[0].x = point[1].x;
      point[1].x = x;
  }

  ULONG os2mode, winmode;

  os2mode = BBO_OR;
  winmode = GetStretchBltMode(hdcDest);
  switch(winmode) {
  case BLACKONWHITE_W:
        os2mode = BBO_AND;
        break;
  case WHITEONBLACK_W:
  case HALFTONE_W: //TODO:
        os2mode = BBO_OR;
        break;
  case COLORONCOLOR_W:
        os2mode = BBO_IGNORE;
        break;
  }
  Band599 band599[DIFF599_BANDS];
  int     nBands599 = -1;
  dibT1 = dibTmrUs();   //before the flip copy
#ifndef INVERT
  if(!(fFlip & FLIP_VERT)) {
#else
  if(fFlip & FLIP_VERT) {
#endif
        //manually reverse bitmap data
        //Patch 554: only the rows that are drawn. Every small update of a Chromium window
        //(top-down DIB section of the whole window) copied the complete picture here.
        //Patch 599: only what differs from the last picture (diff599.h)
        if(diff599On() && hwndDest && !fFrameWindowDC && pHps->hwnd && (Rop >> 16) == 0xCC && pOS2bmp->cBitCount == 32 &&
           !(fFlip & FLIP_HOR) && nSrcWidth == nDestWidth && nSrcHeight == nDestHeight && point[2].x >= 0 && point[2].y >= 0 &&
           point[3].x > point[2].x && point[3].x <= pOS2bmp->cx && point[3].y > point[2].y && point[3].y <= pOS2bmp->cy)
        {
            nBands599 = diff599Copy(this, hwndDest, point[0].x - point[2].x, point[0].y - point[2].y, bmpBitsDblBuffer,
                                    bmpBits + (pOS2bmp->cy-1)*dibinfo.dsBm.bmWidthBytes, dibinfo.dsBm.bmWidthBytes, pOS2bmp->cy,
                                    point[2].x, point[2].y, point[3].x, point[3].y, band599);
        }
        int firstrow = 0, lastrow = pOS2bmp->cy;
        if(nBands599 >= 0) lastrow = 0;                 //copied already
        else if(diff599On()) diff599Forget(this, FALSE);
        if(nBands599 < 0)
        if(pOS2bmp->cBitCount > 8 && dibinfo.dsBitfields[1] != 0x3E0 && point[3].y > point[2].y) {
            if(point[2].y - 1 > firstrow) firstrow = point[2].y - 1;
            if(point[3].y + 1 < lastrow)  lastrow  = point[3].y + 1;
        }
        char *src = bmpBits + (pOS2bmp->cy-1-firstrow)*dibinfo.dsBm.bmWidthBytes;
        char *dst = bmpBitsDblBuffer + firstrow*dibinfo.dsBm.bmWidthBytes;
        for(int i=firstrow;i<lastrow;i++) {
            memcpy(dst, src, dibinfo.dsBm.bmWidthBytes);
            dst += dibinfo.dsBm.bmWidthBytes;
            src -= dibinfo.dsBm.bmWidthBytes;
        }
        bitmapBits = bmpBitsDblBuffer;
  }
  else  bitmapBits = bmpBits;

  dibT2 = dibTmrUs();   //after the flip copy

  //Translate ROP
  Rop = Rop >> 16;

  /* 8 bit (and less) DIB sections on a true color screen: the colors of the DIB's own
   * color table are what Windows shows. A logical palette selected into the target
   * (FS95 selects its 256 color palette) makes PM map the bitmap through that palette,
   * which turns gray stone textures into colored noise. So draw without it. */
  HPAL hpalSaved = NULLHANDLE;
  if(pOS2bmp->cBitCount <= 8)
  {
      static LONG lScreenBits = 0;
      if(lScreenBits == 0) {
          ULONG hdcDev = (ULONG)GpiQueryDevice(hps);
          LONG  bits = 0;
          if(hdcDev && hdcDev != (ULONG)HDC_ERROR &&
             DevQueryCaps((HDC)hdcDev, CAPS_COLOR_BITCOUNT, 1, &bits) && bits > 0)
              lScreenBits = bits;
      }
      HPAL hpal = GpiQueryPalette(hps);
      {
          static int cnt = 0;
          if(cnt++ < 20) {
              OdinTraceExt("GDI-dibblt-pal", (DWORD)hpal, (lScreenBits << 16) | pOS2bmp->cBitCount);
          }
      }
      if(lScreenBits > 8 && hpal != NULLHANDLE && hpal != (HPAL)PAL_ERROR) {
          GpiSelectPalette(hps, NULLHANDLE);
          hpalSaved = hpal;
      }
  }

  //SvL: Optimize this.. (don't convert entire bitmap if only a part will be blitted to the dc)
  if(dibinfo.dsBitfields[1] == 0x3E0) {//RGB 555?
        dprintf(("DIBSection::BitBlt; convert rgb 555 to 565 (old y inv. = %d)", oldyinversion));

        if(bmpBitsDblBuffer == NULL)
            DebugInt3();

        // PH 2000/10/01 - Fix for Beyond Compare 1.9d
        // Note: according to documentation, cmImage can be zero for
        // RGB- / non-compressed bitmaps.
        int iLength = pOS2bmp->cbImage;
        if (iLength == 0)
            iLength = pOS2bmp->cx * pOS2bmp->cy * (pOS2bmp->cBitCount >> 3);

        if (iLength > 0)
        {
            pRGB555to565((WORD *)bmpBitsDblBuffer, (WORD *)bitmapBits, iLength/sizeof(WORD));
        }
        else
        {
            dprintf(("GDI32: DIBSect::BitBlt: WARNING! zero-length bitmap! %08xh", pOS2bmp));
        }
        rc = GpiDrawBits(hps, bmpBitsDblBuffer, pOS2bmp, 4, &point[0], Rop, os2mode);
  }
  else {
	dibDumpBmp(pOS2bmp, bitmapBits, dibinfo.dsBm.bmWidthBytes);
	{
	    static int cnt = 0;
	    if(cnt < 200 && pOS2bmp->cx < 1000) {
	        cnt++;
	        OdinTraceExt("GDI-dibblt", (DWORD)hdcDest | (DIBSection::findHDC(hdcDest) ? 0x80000000 : 0),
	                     ((DWORD)nXdest << 16) | (nYdest & 0xFFFF));
	        OdinTraceExt("GDI-dibblt-dc", ((DWORD)hdcWidth << 16) | (hdcHeight & 0xFFFF),
	                     ((DWORD)point[0].y << 16) | ((oldyinversion & 0x7FFF) | (hwndDest ? 0x8000 : 0)));
	        OdinTraceExt("GDI-dibblt-src", ((DWORD)nXsrc << 16) | (nYsrc & 0xFFFF),
	                     ((DWORD)pOS2bmp->cx << 16) | (pOS2bmp->cy & 0xFFFF) );
	    }
	}
	if(nBands599 >= 0) {    //599
	    rc = GPI_OK;
	    for(int b = 0; b < nBands599; b++) {
	        POINTL p[4];
	        LONG   r = GPI_OK;
	        p[2].x = band599[b].x0;  p[2].y = band599[b].y0;
	        p[3].x = band599[b].x1;  p[3].y = band599[b].y1;
	        p[0].x = p[2].x + (point[0].x - point[2].x);  p[0].y = p[2].y + (point[0].y - point[2].y);
	        p[1].x = p[0].x + (p[3].x - p[2].x) - 1;      p[1].y = p[0].y + (p[3].y - p[2].y) - 1;
	        if(!drawAroundPointer554(hps, pHps->hwnd, bitmapBits, pOS2bmp, p, os2mode, &r))
	            r = GpiDrawBits(hps, bitmapBits, pOS2bmp, 4, p, Rop, os2mode);
	        if(r != GPI_OK) rc = r;
	    }
	    if(rc != GPI_OK) diff599Forget(this, FALSE);
	}
	else
	//Patch 554: 1:1 copy to a window - see drawAroundPointer554
	if(!(hwndDest && !fFrameWindowDC && pHps->hwnd && Rop == 0xCC && pOS2bmp->cBitCount > 8 && !(fFlip & FLIP_HOR) &&
	     nSrcWidth == nDestWidth && nSrcHeight == nDestHeight &&
	     drawAroundPointer554(hps, pHps->hwnd, bitmapBits, pOS2bmp, &point[0], os2mode, &rc)))
	rc = GpiDrawBits(hps, bitmapBits, pOS2bmp, 4, &point[0], Rop, os2mode);
  }
  if(hpalSaved != NULLHANDLE) GpiSelectPalette(hps, hpalSaved);
  {
      ULONG tEnd = dibTmrUs();
      if(hwndDest && blt591On() && pOS2bmp->cBitCount == 32 && nDestWidth > 0 && nDestHeight > 0)
      {
          blt591Note((ULONG)nDestWidth * nDestHeight, tStart, dibT1, dibT2, tEnd);
          DIBQWORD q592;
          if(dibTmrFreq && QueryPerformanceCounter(&q592)) {
              unsigned long long t592 = ((unsigned long long)(ULONG)q592.hi << 32) | q592.lo;
              pic592Note(bmpBits, dibinfo.dsBm.bmWidthBytes, pOS2bmp->cx, pOS2bmp->cy, (fFlip & FLIP_VERT) != 0,
                         nXsrc, nYsrc, nDestWidth, nDestHeight,
                         (ULONG)(t592 / dibTmrFreq * 1000 + t592 % dibTmrFreq * 1000 / dibTmrFreq));
          }
      }
      if(dibSlowTrace > 0 && tEnd - tStart >= 30000) {
          dibSlowTrace--;
          //setup (ms) | flip copy (ms) << 16 ; GpiDrawBits (ms) | width/height
          OdinTraceExt("PERF-dib", ((dibT1 - tStart) / 1000) | (((dibT2 - dibT1) / 1000) << 16),
                       ((tEnd - dibT2) / 1000) | ((ULONG)pOS2bmp->cx << 16));
      }
  }
  if(rc == GPI_OK) {
#ifdef INVERT
        //restore old y inversion height
        if(fRestoryYInversion) GpiEnableYInversion(hps, oldyinversion);
#endif
        if(nBands599 >= 0) {    //Patch 605: hold605.h
            ULONG drawn605 = 0;
            for(int b = 0; b < nBands599; b++)
                drawn605 += (ULONG)(band599[b].x1 - band599[b].x0) * (band599[b].y1 - band599[b].y0);
            hold605(this, (ULONG)(point[3].x - point[2].x) * (point[3].y - point[2].y), drawn605);
        }
        SetLastError(ERROR_SUCCESS_W);

        return(TRUE);
  }
#ifdef INVERT
  if(fRestoryYInversion) GpiEnableYInversion(hps, oldyinversion);
#endif

  dprintf(("DIBSection::BitBlt %X (%d,%d) (%d,%d) to (%d,%d) (%d,%d) returned %d\n", hps, point[0].x, point[0].y, point[1].x, point[1].y, point[2].x, point[2].y, point[3].x, point[3].y, rc));
  dprintf(("WinGetLastError returned %X\n", WinGetLastError(WinQueryAnchorBlock(hwndDest)) & 0xFFFF));
  return(FALSE);
}
//******************************************************************************
//******************************************************************************
void DIBSection::sync(HDC hdc, DWORD nYdest, DWORD nDestHeight, BOOL orgYInversion)
{
 APIRET rc;
 char  *destBuf;

  dprintf(("Sync destination dibsection %x (%x) (%d,%d) flip %d", hBitmap, hdc, nYdest, nDestHeight, fFlip));
  {
      static int cnt = 0;
      if(cnt++ < 100)
          OdinTraceExt("GDI-dibsync", (DWORD)hdc | ((DWORD)fFlip << 28),
                       ((DWORD)nYdest << 16) | (nDestHeight & 0xFFFF));
  }

  BITMAPINFO2 *tmphdr = (BITMAPINFO2 *)malloc(os2bmphdrsize);
  memcpy(tmphdr, pOS2bmp, os2bmphdrsize);

#ifdef INVERT
  int oldyinversion = 0;
  if(orgYInversion == TRUE) {
      oldyinversion = GpiQueryYInversion(hdc);
      dprintf(("Sync destination dibsection: hdc y inversion = %d", oldyinversion));
      if(oldyinversion != 0) {
#ifdef DEBUG
          POINT point;
          GetViewportOrgEx(hdc, &point);
          dprintf(("Viewport origin (%d,%d)", point.x, point.y));
#endif
          GpiEnableYInversion(hdc, 0);
      }
  }
#else
  dprintf(("Sync destination dibsection: hdc y inversion = %d", GpiQueryYInversion(hdc)));
#endif

#ifndef INVERT
  if(!(fFlip & FLIP_VERT)) {
#else
  if(fFlip & FLIP_VERT) {
#endif
        //origin is top left, so no y conversion is necessary
        destBuf = bmpBitsDblBuffer + nYdest*dibinfo.dsBm.bmWidthBytes;
        if(diff599On()) diff599Forget(this, FALSE);     //599

        //SvL: cbImage can be too small for compressed images; GpiQueryBitmapBits
        //     will fail in that case (CoolEdit 2000). Perhaps because the returned
        //     compressed image is larger than the original.
        //     Use uncompressed size instead
        //     NOTE: The correct size will be returned by GpiQueryBitmapBits
        tmphdr->cbImage = dibinfo.dsBm.bmHeight*dibinfo.dsBm.bmWidthBytes;

#ifdef INVERT
        int dest = dibinfo.dsBm.bmHeight - nYdest - nDestHeight;
#else
        int dest = nYdest;
#endif
        rc = GpiQueryBitmapBits(hdc, dest, nDestHeight, destBuf,
                                tmphdr);
        if(rc == GPI_ALTERROR) {
            dprintf(("ERROR: GpiQueryBitmapBits failed with %x", WinGetLastError(0)));
        }

        //manually reverse bitmap data
        char *src = destBuf;
        char *dst = GetDIBObject() + (nYdest+nDestHeight-1)*dibinfo.dsBm.bmWidthBytes;
        for(int i=0;i<nDestHeight;i++) {
            memcpy(dst, src, dibinfo.dsBm.bmWidthBytes);
            dst -= dibinfo.dsBm.bmWidthBytes;
            src += dibinfo.dsBm.bmWidthBytes;
        }
  }
  else {
        //SvL: cbImage can be too small for compressed images; GpiQueryBitmapBits
        //     will fail in that case (CoolEdit 2000). Perhaps because the returned
        //     compressed image is larger than the original.
        //     Use uncompressed size instead
        //     NOTE: The correct size will be returned by GpiQueryBitmapBits
        tmphdr->cbImage = dibinfo.dsBm.bmHeight*dibinfo.dsBm.bmWidthBytes;

        //origin is bottom left, nYdest is based on top left coordinate system
#ifdef INVERT
        int dest = dibinfo.dsBm.bmHeight - nYdest - nDestHeight;
#else
        int dest = nYdest;
#endif

        destBuf = GetDIBObject() + dest*dibinfo.dsBm.bmWidthBytes;

        rc = GpiQueryBitmapBits(hdc, dest, nDestHeight, destBuf,
                                tmphdr);
        if(rc == GPI_ALTERROR) {
            dprintf(("ERROR: GpiQueryBitmapBits failed with %x", WinGetLastError(0)));
        }
#ifdef DEBUG_PALETTE
        if(rc != GPI_ALTERROR && tmphdr->cBitCount <= 8) {
            for(int i=0;i<(1<<tmphdr->cBitCount);i++)
            {
                dprintf2(("Index %d : 0x%08X\n",i, *((ULONG*)(&tmphdr->argbColor[i])) ));
            }
        }
#endif
  }
  if(pOS2bmp->cBitCount == 8 && rc != GPI_ALTERROR) {
      /* GpiQueryBitmapBits returns indices into a color table of its own (written into
       * tmphdr). A Windows DIB keeps its color table: map the indices back to it instead
       * of taking PM's table (that changed the DIB's colors after every GDI call: black
       * or noisy backgrounds in FS95's own drawn controls). */
      BYTE xlat[256];
      int  same = 1, i, j;
      for(i = 0; i < 256; i++) {
          RGB2 *a = &tmphdr->argbColor[i], *b = &pOS2bmp->argbColor[i];
          if(a->bRed != b->bRed || a->bGreen != b->bGreen || a->bBlue != b->bBlue) { same = 0; break; }
      }
      if(!same) {
          for(i = 0; i < 256; i++) {
              RGB2 *a = &tmphdr->argbColor[i];
              long best = 0x7FFFFFFF; int bi = 0;
              for(j = 0; j < 256; j++) {
                  RGB2 *b = &pOS2bmp->argbColor[j];
                  long dr = a->bRed - b->bRed, dg = a->bGreen - b->bGreen, db = a->bBlue - b->bBlue;
                  long d = dr*dr + dg*dg + db*db;
                  if(d < best) { best = d; bi = j; if(d == 0) break; }
              }
              xlat[i] = (BYTE)bi;
          }
          int firstRow = (fFlip & FLIP_VERT) ? (int)nYdest : (int)(dibinfo.dsBm.bmHeight - nYdest - nDestHeight);
          BYTE *p = (BYTE *)GetDIBObject() + firstRow * dibinfo.dsBm.bmWidthBytes;
          ULONG n = nDestHeight * dibinfo.dsBm.bmWidthBytes;
          for(ULONG k = 0; k < n; k++) p[k] = xlat[p[k]];
      }
      {
          static int cnt = 0;
          if(cnt++ < 20) OdinTraceExt("GDI-dibsync-remap", same, nDestHeight);
      }
  }
  else {
      if(pOS2bmp->cBitCount <= 8) {
          static int cnt = 0;
          if(cnt++ < 20) OdinTraceExt("GDI-dibsync-tablecopy", (DWORD)hBitmap, rc);
      }
      memcpy(pOS2bmp, tmphdr, os2bmphdrsize);
  }

  if(dibinfo.dsBitfields[1] == 0x3E0) {//RGB 555?
      dprintf(("DIBSection::sync: convert RGB 565 to RGB 555"));

      destBuf = GetDIBObject() + nYdest*dibinfo.dsBm.bmWidthBytes;

      pRGB565to555((WORD *)destBuf, (WORD *)destBuf, (nDestHeight*dibinfo.dsBm.bmWidthBytes)/sizeof(WORD));
  }

  free(tmphdr);
  if(rc != nDestHeight) {
      static int cnt643 = 0;    //patch 643 (diagnosis): picture and bits of the program differ from here on
      if(cnt643++ < 40) OdinTraceExt("GDI-dibbits-fail", rc, nDestHeight);
      dprintf(("!WARNING!: GpiQueryBitmapBits returned %d instead of %d scanlines", rc, nDestHeight));
  }

#ifdef INVERT
  if(oldyinversion) GpiEnableYInversion(hdc, oldyinversion);
#endif

}
//******************************************************************************
//******************************************************************************
void DIBSection::flush(HDC hdc, DWORD nYdest, DWORD nDestHeight, BOOL orgYInversion)
{
 APIRET rc;
 char  *destBuf;

  dprintf(("flush destination dibsection %x (%x) (%d,%d) flip %d", hBitmap, hdc, nYdest, nDestHeight, fFlip));

#ifdef INVERT
  int oldyinversion = 0;
  if(orgYInversion == TRUE) {
      oldyinversion = GpiQueryYInversion(hdc);
      dprintf(("Flush destination dibsection: hdc y inversion = %d", oldyinversion));
      if(oldyinversion != 0) {
#ifdef DEBUG
          POINT point;
          GetViewportOrgEx(hdc, &point);
          dprintf(("Viewport origin (%d,%d)", point.x, point.y));
#endif
          GpiEnableYInversion(hdc, 0);
      }
  }
#else
  dprintf(("flush destination dibsection: hdc y inversion = %d", GpiQueryYInversion(hdc)));
#endif

#ifndef INVERT
  if(!(fFlip & FLIP_VERT)) {
#else
  if(fFlip & FLIP_VERT) {
#endif
        //origin is top left, so no y conversion is necessary
        destBuf = bmpBitsDblBuffer + nYdest*dibinfo.dsBm.bmWidthBytes;
        if(diff599On()) diff599Forget(this, FALSE);     //599

        //SvL: cbImage can be too small for compressed images; GpiQueryBitmapBits
        //     will fail in that case (CoolEdit 2000). Perhaps because the returned
        //     compressed image is larger than the original.
        //     Use uncompressed size instead
        //     NOTE: The correct size will be returned by GpiQueryBitmapBits
        pOS2bmp->cbImage = dibinfo.dsBm.bmHeight*dibinfo.dsBm.bmWidthBytes;

        //manually reverse bitmap data
        char *src = GetDIBObject() + (nYdest+nDestHeight-1)*dibinfo.dsBm.bmWidthBytes;
        char *dst = destBuf;
        for(int i=0;i<nDestHeight;i++) {
            memcpy(dst, src, dibinfo.dsBm.bmWidthBytes);
            dst += dibinfo.dsBm.bmWidthBytes;
            src -= dibinfo.dsBm.bmWidthBytes;
        }

        if(dibinfo.dsBitfields[1] == 0x3E0) {//RGB 555?
            dprintf(("DIBSection::flush: convert RGB 555 to RGB 565"));

            pRGB555to565((WORD *)destBuf, (WORD *)destBuf, (nDestHeight*dibinfo.dsBm.bmWidthBytes)/sizeof(WORD));
        }

#ifdef INVERT
        int dest = dibinfo.dsBm.bmHeight - nYdest - nDestHeight;
#else
        int dest = nYdest;
#endif
        rc = GpiSetBitmapBits(hdc, dest, nDestHeight, destBuf,
                              pOS2bmp);
        if(rc == GPI_ALTERROR) {
            dprintf(("ERROR: GpiQueryBitmapBits failed with %x", WinGetLastError(0)));
        }

  }
  else {
        //SvL: cbImage can be too small for compressed images; GpiQueryBitmapBits
        //     will fail in that case (CoolEdit 2000). Perhaps because the returned
        //     compressed image is larger than the original.
        //     Use uncompressed size instead
        //     NOTE: The correct size will be returned by GpiQueryBitmapBits
        pOS2bmp->cbImage = dibinfo.dsBm.bmHeight*dibinfo.dsBm.bmWidthBytes;

        //origin is bottom left, nYdest is based on top left coordinate system
#ifdef INVERT
        int dest = dibinfo.dsBm.bmHeight - nYdest - nDestHeight;
#else
        int dest = nYdest;
#endif

        destBuf = GetDIBObject() + dest*dibinfo.dsBm.bmWidthBytes;

        if(dibinfo.dsBitfields[1] == 0x3E0) {//RGB 555?
            dprintf(("DIBSection::flush: convert RGB 555 to RGB 565"));

            pRGB555to565((WORD *)bmpBitsDblBuffer, (WORD *)destBuf, (nDestHeight*dibinfo.dsBm.bmWidthBytes)/sizeof(WORD));
            destBuf = bmpBitsDblBuffer;
        }

        rc = GpiSetBitmapBits(hdc, dest, nDestHeight, destBuf,
                              pOS2bmp);
        if(rc == GPI_ALTERROR) {
            dprintf(("ERROR: GpiQueryBitmapBits failed with %x", WinGetLastError(0)));
        }
#ifdef DEBUG_PALETTE
        if(rc != GPI_ALTERROR && pOS2bmp->cBitCount <= 8) {
            for(int i=0;i<(1<<pOS2bmp->cBitCount);i++)
            {
                dprintf2(("Index %d : 0x%08X\n",i, *((ULONG*)(&pOS2bmp->argbColor[i])) ));
            }
        }
#endif
  }
  if(rc != nDestHeight) {
      static int cnt643 = 0;    //patch 643 (diagnosis): picture and bits of the program differ from here on
      if(cnt643++ < 40) OdinTraceExt("GDI-dibbits-fail", rc, nDestHeight);
      dprintf(("!WARNING!: GpiQueryBitmapBits returned %d instead of %d scanlines", rc, nDestHeight));
  }

#ifdef INVERT
  if(oldyinversion) GpiEnableYInversion(hdc, oldyinversion);
#endif

}
//******************************************************************************
//Mark the DIB section as invalid; a subsequent read or write access must
//cause a pagefault
//******************************************************************************
void DIBSection::setInvalid()
{
    if(DIBAlwaysMapped()) {
        //keep the bits mapped: copy the GDI result back right away
        fInvalid = TRUE;
        sync();
        return;
    }
    if(!fInvalid) {
        dprintf(("DIBSection::setInvalid %x (%x)", GetBitmapHandle(), GetDIBObject()));
        APIRET rc = DosSetMem(bmpBits, dwSize, PAG_DECOMMIT);
        if(rc) {
            dprintf(("DIBSection::setInvalid: DosSetMem failed with %d!!", rc));
            DebugInt3();
        }
        fInvalid = TRUE;
    }
}
//******************************************************************************
// SetDIBits with 8 bit data into an 8 bit DIB section: Windows writes the DIB
// bits, mapping the source colors to the section's color table. Through PM the
// data went into the 8 bit PM bitmap, which maps the colors to PM's default
// palette, and came back from there: posterized pictures (FS98 setup screen).
// Returns -1 when the call is not handled here.
//******************************************************************************
int DIBSection::SetDIBits8(UINT startscan, UINT numlines, const void *pBits,
                           const BITMAPINFO_W *pbmi, UINT usage)
{
    const BITMAPINFOHEADER_W *bih = &pbmi->bmiHeader;
    int   H = dibinfo.dsBm.bmHeight, W = dibinfo.dsBm.bmWidth;
    int   stride = dibinfo.dsBm.bmWidthBytes;
    int   srcH = bih->biHeight < 0 ? -bih->biHeight : bih->biHeight;
    int   srcStride, nColors, i, j;
    BYTE  xlat[256];
    UINT  y;

    if(pOS2bmp == NULL || pOS2bmp->cBitCount != 8 || pBits == NULL ||
       bih->biBitCount != 8 || bih->biCompression != BI_RGB_W || usage != 0 /*DIB_RGB_COLORS*/ ||
       bih->biWidth != W || srcH != H || (fFlip & FLIP_HOR))
        return -1;
    if(bih->biHeight < 0 && (startscan != 0 || (int)numlines != srcH))
        return -1;
    if((int)(startscan + numlines) > H)
        numlines = (startscan < (UINT)H) ? H - startscan : 0;
    if(numlines == 0)
        return 0;

    nColors = bih->biClrUsed ? bih->biClrUsed : 256;
    if(nColors > 256) nColors = 256;
    for(i = 0; i < 256; i++) {
        if(i >= nColors) { xlat[i] = 0; continue; }
        const RGBQUAD *a = &pbmi->bmiColors[i];
        RGB2 *b = &pOS2bmp->argbColor[i];
        if(a->rgbRed == b->bRed && a->rgbGreen == b->bGreen && a->rgbBlue == b->bBlue) {
            xlat[i] = (BYTE)i;
            continue;
        }
        long best = 0x7FFFFFFF; int bi = 0;
        for(j = 0; j < 256; j++) {
            b = &pOS2bmp->argbColor[j];
            long dr = a->rgbRed - b->bRed, dg = a->rgbGreen - b->bGreen, db = a->rgbBlue - b->bBlue;
            long d = dr*dr + dg*dg + db*db;
            if(d < best) { best = d; bi = j; if(d == 0) break; }
        }
        xlat[i] = (BYTE)bi;
    }

    {
        static int cnt = 0;
        if(cnt++ < 20) {
            OdinTraceExt("GDI-setdibits-dib-tab", *(DWORD *)&pOS2bmp->argbColor[1], *(DWORD *)&pOS2bmp->argbColor[10]);
            OdinTraceExt("GDI-setdibits-dib-src", *(DWORD *)&pbmi->bmiColors[1], *(DWORD *)&pbmi->bmiColors[10]);
        }
    }
    if(isInvalid()) sync();
    if(!DIBAlwaysMapped())
        DosSetMem(bmpBits, dwSize, PAG_READ | PAG_WRITE);

    srcStride = ((W * 8 + 31) / 32) * 4;
    for(y = 0; y < numlines; y++) {
        // scanline k counted from the bottom of the picture
        int   k   = (bih->biHeight < 0) ? (H - 1 - (int)y) : (int)(startscan + y);
        int   top = H - 1 - k;                               // row from the top
        BYTE *ps  = (BYTE *)pBits + y * srcStride;
        BYTE *pd  = (BYTE *)bmpBits + ((fFlip & FLIP_VERT) ? top : k) * stride;
        for(i = 0; i < W; i++) pd[i] = xlat[ps[i]];
    }
    fDirty = TRUE;
    flush();
    {
        static int cnt = 0;
        if(cnt++ < 20) OdinTraceExt("GDI-setdibits-dib", ((DWORD)W << 16) | numlines, nColors);
    }
    return numlines;
}
//******************************************************************************
//******************************************************************************
void DIBSection::flush()
{ 
    if(pOS2bmp == NULL) {
        DebugInt3();
        return;
    }
    if(hdc == 0) {
         HBITMAP hOldBmp;
         HDC hdcFlush = CreateCompatibleDC(0);

         hOldBmp = SelectObject(hdcFlush, hBitmap);
         flush(hdcFlush, 0, pOS2bmp->cy); 

         SelectObject(hdcFlush, hOldBmp);
         DeleteDC(hdcFlush);
    }
    else flush(hdc, 0, pOS2bmp->cy); 

    if(DIBAlwaysMapped()) return;   //stays read/write and dirty

    APIRET rc = DosSetMem(bmpBits, dwSize, PAG_READ);
    if(rc) {
        dprintf(("DIBSection::flush: DosSetMem failed with %d!!", rc));
        DebugInt3();
    }
    fDirty = FALSE;
}
//******************************************************************************
//******************************************************************************
void DIBSection::sync() 
{ 
    if(pOS2bmp == NULL) {
        DebugInt3();
        return;
    }
    APIRET rc = DosSetMem(bmpBits, dwSize, PAG_COMMIT|PAG_READ|PAG_WRITE);
    if(rc) {
        //might already be committed
        rc = DosSetMem(bmpBits, dwSize, PAG_READ|PAG_WRITE);
        if(rc) {
            dprintf(("DIBSection::sync: DosSetMem failed with %d!!", rc));
            DebugInt3();
        }
    }
    if(hdc == 0) {
         HBITMAP hOldBmp;
         HDC hdcFlush = CreateCompatibleDC(0);

         hOldBmp = SelectObject(hdcFlush, hBitmap);
         sync(hdcFlush, 0, pOS2bmp->cy); 

         SelectObject(hdcFlush, hOldBmp);
         DeleteDC(hdcFlush);
    }
    else sync(hdc, 0, pOS2bmp->cy); 
   
    fInvalid = FALSE;

    if(DIBAlwaysMapped()) return;   //stays read/write and dirty

    //Set bitmap memory to readonly again to detect updates
    rc = DosSetMem(bmpBits, dwSize, PAG_READ);
    if(rc) {
        dprintf(("DosSetMem failed with %d!!", rc));
        DebugInt3();
    }
}
//******************************************************************************
//******************************************************************************
void DIBSection::syncAll()
{
  if (!section)
      return;

  lock();
  DIBSection *dsect = section;

  do
  {
      if(dsect->isDirty() && dsect->isInvalid()) {
          DebugInt3();
      }
      if(dsect->isInvalid())
      {
          dsect->sync();
      }
      dsect = dsect->next;
  }
  while(dsect);

  unlock();

  return;
}
//******************************************************************************
//manual sync if no stretching and bpp is the same
//WARNING: this also assumes the colortables are the same
//******************************************************************************
void DIBSection::sync(DWORD xDst, DWORD yDst, DWORD widthDst, DWORD heightDst, PVOID bits)
{
 char *srcbuf, *destbuf;
 int  linesize;

   srcbuf  = (char *)bits + dibinfo.dsBm.bmWidthBytes*yDst +
                    (xDst*dibinfo.dsBm.bmWidthBytes)/pOS2bmp->cx;
   destbuf = (char *)GetDIBObject() + dibinfo.dsBm.bmWidthBytes*yDst +
                    (xDst*dibinfo.dsBm.bmWidthBytes)/pOS2bmp->cx;
   linesize = (widthDst*dibinfo.dsBm.bmWidthBytes)/pOS2bmp->cx;
   for(int i=0;i<heightDst;i++) {
        memcpy(destbuf, srcbuf, linesize);
        destbuf += dibinfo.dsBm.bmWidthBytes;
        srcbuf  += linesize;
   }
}
//******************************************************************************
//******************************************************************************
void DIBSection::SelectDIBObject(HDC hdc)
{
  this->hdc  = hdc;
  hwndParent = WindowFromDC(hdc);
  dprintf(("SelectDIBObject %x into %x hwndParent = %x", hBitmap, hdc, hwndParent));
}
//******************************************************************************
//******************************************************************************
DIBSection *DIBSection::findObj(HBITMAP hBitmap)
{
  // PH 2001-08-18 shortcut for performance optimization
  if (!section)
      return NULL;

  lock();
  DIBSection *dsect = section;

  do
  {
    if(dsect->hBitmap == hBitmap)
    {
        unlock();
        return(dsect);
    }
    dsect = dsect->next;
  }
  while(dsect);

  unlock();
  return(NULL);
}
//******************************************************************************
//A bitmap can only be selected into one DC, so this works.
//******************************************************************************
DIBSection *DIBSection::findHDC(HDC hdc)
{
  // PH 2001-08-18 shortcut for performance optimization
  if (!section)
      return NULL;
  
  lock();
  DIBSection *dsect = section;
  
  do
  {
        if(dsect->hdc == hdc)
        {
            unlock();
            return(dsect);
        }
        dsect = dsect->next;
  }
  while(dsect);

  unlock();   
  return(NULL);
}
//******************************************************************************
//******************************************************************************
void DIBSection::deleteSection(HBITMAP hBitmap)
{
 DIBSection *dsect = findObj(hBitmap);

  if(dsect)
        delete dsect;
}
//******************************************************************************
//******************************************************************************
//Patch 693: see MonoFromDib693 in blit.cpp. Rows of 'out' from top to bottom, 16 bit aligned.
//******************************************************************************
BOOL DIBSection::MonoBits693(int x, int y, int w, int h, DWORD color, void *bits)
{
    typedef unsigned char U8;                           //695: BYTE is a signed char here (OS/2 headers)
    U8  *out = (U8 *)bits;
    int  bpp = pOS2bmp->cBitCount, cxBmp = pOS2bmp->cx, cyBmp = pOS2bmp->cy, i, j;
    int  stride = ((w + 15) / 16) * 2;
    U8   r = (U8)color, g = (U8)(color >> 8), b = (U8)(color >> 16);
    U8   hit[256];

    if(bpp != 4 && bpp != 8 && bpp != 24 && bpp != 32) return FALSE;
    if(dibinfo.dsBitfields[0] && dibinfo.dsBitfields[0] != 0xff0000) return FALSE;
    if((fFlip & FLIP_HOR) || x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > cxBmp || y + h > cyBmp) return FALSE;
    if(isInvalid()) sync();

    if(bpp <= 8) {
        for(i = 0; i < (1 << bpp); i++) {
            RGB2 *c = &pOS2bmp->argbColor[i];
            hit[i] = (U8)c->bRed == r && (U8)c->bGreen == g && (U8)c->bBlue == b;
        }
    }
    memset(out, 0, stride * h);
    for(j = 0; j < h; j++) {
        int   row = (fFlip & FLIP_VERT) ? (y + j) : (cyBmp - 1 - (y + j));
        U8   *s   = (U8 *)bmpBits + row * dibinfo.dsBm.bmWidthBytes;
        U8   *d   = out + j * stride;
        for(i = 0; i < w; i++) {
            int  px = x + i;
            BOOL f;
            if(bpp == 32)      { U8 *p = s + px*4; f = p[0] == b && p[1] == g && p[2] == r; }
            else if(bpp == 24) { U8 *p = s + px*3; f = p[0] == b && p[1] == g && p[2] == r; }
            else if(bpp == 8)  f = hit[s[px]];
            else               f = hit[(px & 1) ? (s[px / 2] & 15) : (s[px / 2] >> 4)];
            if(f) d[i / 8] |= 0x80 >> (i & 7);
        }
    }
    return TRUE;
}
//******************************************************************************
//******************************************************************************
int DIBSection::GetDIBSection(int iSize, void *lpBuffer)
{
 DIBSECTION *pDIBSection = (DIBSECTION *)lpBuffer;
 LPBITMAP_W  dsBm        = (LPBITMAP_W)lpBuffer;

  dprintf2(("GetDIBSection %x %d %x", hBitmap, iSize, lpBuffer));
  if(iSize == sizeof(DIBSECTION))
  {
        memcpy(pDIBSection, &dibinfo, sizeof(dibinfo));
        //691: Windows tells the size of the bits even if CreateDIBSection got a header without it (allowed for
        //uncompressed bitmaps). SWT (Eclipse) copies as many bytes as it reads here.
        if(pDIBSection->dsBmih.biSizeImage == 0) {
            LONG height691 = dibinfo.dsBm.bmHeight;
            pDIBSection->dsBmih.biSizeImage = bmpsize * (height691 < 0 ? -height691 : height691);
        }
        return sizeof(DIBSECTION);
  }
  else
  if(iSize == sizeof(BITMAP_W))
  {
        memcpy(dsBm, &dibinfo.dsBm, sizeof(dibinfo.dsBm));
        return sizeof(BITMAP_W);
  }
  return 0;

}
//******************************************************************************
//******************************************************************************
int  DIBSection::GetBitCount()
{
   if(pOS2bmp == NULL)
     return 0;
   else
     return pOS2bmp->cBitCount;
}
//******************************************************************************
//******************************************************************************
int DIBSection::GetHeight()
{
   if(pOS2bmp == NULL)
     return 0;
   else
     return pOS2bmp->cy;
}
//******************************************************************************
//******************************************************************************
int DIBSection::GetWidth()
{
   if(pOS2bmp == NULL)
     return 0;
   else
     return pOS2bmp->cx;
}
//******************************************************************************
//******************************************************************************
void DIBSection::initDIBSection() 
{
    InitializeCriticalSection(&dibcritsect);
}
//******************************************************************************
//******************************************************************************
DIBSection      *DIBSection::section = NULL;
CRITICAL_SECTION DIBSection::dibcritsect;


//******************************************************************************
//******************************************************************************
static BOOL WIN32API DIBExceptionNotify(LPVOID lpBase, ULONG offset, BOOL fWriteAccess, 
                                        DWORD dwSize, DWORD dwUserData)
{
    DIBSection *dsect;
    HBITMAP hBitmap = (HBITMAP)dwUserData;

    dprintf(("DIBExceptionNotify %x %x %d %d %x", lpBase, offset, fWriteAccess, dwSize, dwUserData));

    dsect = DIBSection::findObj(hBitmap);
    if(dsect == NULL) {
        dprintf(("dib section not found!!"));
        DebugInt3();
        return FALSE;
    }
    if(dsect->isInvalid()) 
    {//implies read or write to reserved pages
        //synchronize bitmap memory and bitmap object
        dsect->sync();
    }
    else
    if(!fWriteAccess) {
        ULONG  ulMemFlags = 0;
        ULONG  ulMemCommit = PAG_COMMIT;
        ULONG  ulMemSize  = dwSize;
        APIRET rc = DosQueryMem(lpBase, &ulMemSize, &ulMemFlags);
        if(rc) {
            dprintf(("DosQueryMem failed with %d!!", rc));
            DebugInt3();
            return FALSE;
        }
        dprintf(("DosQueryMem size %d, flags %x", ulMemSize, ulMemFlags));
        // YD cannot commit memory two times!
        if ((ulMemFlags & PAG_COMMIT) == PAG_COMMIT)
            ulMemCommit = 0;
        rc = DosSetMem(lpBase, dwSize, PAG_READ|ulMemCommit);
        if(rc) {
            dprintf(("DosSetMem failed with %d!!", rc));
            DebugInt3();
            return FALSE;
        }
    }

    if(fWriteAccess) {
        APIRET rc = DosSetMem(lpBase, dwSize, PAG_READ|PAG_WRITE);
        if(rc) {
            dprintf(("DosSetMem failed with %d!!", rc));
            DebugInt3();
            return FALSE;
        }
        dsect->setDirty();
    }


    return TRUE;
}
//******************************************************************************
//******************************************************************************
