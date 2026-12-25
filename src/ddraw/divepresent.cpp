/*
 * DirectDraw DIVE blit presentation (Win32 side)
 *
 * ODIN.INI:
 *   [DirectDraw]
 *   DiveBlit=1            render into system memory and show the primary
 *                         surface with DiveBlitImage (also switched on
 *                         automatically if DIVE gives no frame buffer)
 *   DiveBlitInterval=16   minimum milliseconds between two presents caused
 *                         by Blt/BltFast to the primary (0 = every call);
 *                         Flip and Unlock always present
 *   DiveBlitThread=1      DiveBlitImage runs on an own thread
 *   DiveBlitSwapRB=1      use BGR3/BGR4 for 24/32 bpp if red and blue
 *                         come out swapped
 *
 * How it works: the DirectDraw object pretends the screen has the mode the
 * game asked for (dCaps is set to the virtual screen, just like the old SVGA
 * fullscreen code did after a real mode switch). The primary surface then
 * takes the "direct access" path, but its frame buffer is our memory. Every
 * change to the primary (Unlock, Blt, Flip, ReleaseDC, palette) ends in
 * OS2IDirectDrawSurface::PresentIfPrimary, which hands the image to DIVE.
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */
#define _OS2WIN_H
#define FAR

#include <odin.h>
#include <winbase.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <memory.h>

#define CINTERFACE
#include "ddraw2d.h"
#include "clipper.h"
#include "palette.h"
#include "surface.h"
#include "surfacehlp.h"
#include <misc.h>
#include <winerror.h>

#include "oslibdive.h"

extern FOURCC SupportedFourCCs[];

//******************************************************************************
// Allocate (or replace) the system memory screen the game draws into and
// make dCaps describe it.
//******************************************************************************
BOOL OS2IDirectDraw::AllocVirtualScreen(int width, int height, int bpp)
{
  char  *pNew, *pNewReal;
  DWORD  pitch;

  if(bpp == 15) bpp = 16;
  if(bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32)
  {
    dprintf(("DDRAW: AllocVirtualScreen: unsupported depth %d", bpp));
    return FALSE;
  }
  if(width <= 0 || height <= 0)
    return FALSE;

  if(pVirtScreenReal && width == virtWidth && height == virtHeight && bpp == virtBpp)
  {
    memset(pFrameBuffer, 0, height * dCaps.ulScanLineBytes);
    return TRUE;
  }

  pitch    = ((width * (bpp / 8)) + 3) & ~3;
  pNewReal = (char *)malloc(height * pitch + 32);
  if(pNewReal == NULL)
    return FALSE;
  pNew = (char *)(((ULONG)pNewReal + 15) & ~15);
  memset(pNew, 0, height * pitch);

  // The DIVE image buffers wrap the old memory: drop them first
  OSLibDivePresentReset(pPresentCtx);

  if(pVirtScreenReal)
  {
    // A primary surface may still point into the old memory (Windows would
    // mark it lost, we have no lost-surface handling): keep it alive until
    // the DirectDraw object goes away.
    if(HasPrimarySurface() && nOldVirtScreens < (int)(sizeof(apOldVirtScreens)/sizeof(apOldVirtScreens[0])))
      apOldVirtScreens[nOldVirtScreens++] = pVirtScreenReal;
    else
      free(pVirtScreenReal);
  }

  pVirtScreenReal = pNewReal;
  pFrameBuffer    = pNew;
  virtWidth       = width;
  virtHeight      = height;
  virtBpp         = bpp;

  // From now on DirectDraw believes this is the screen
  dCaps.ulHorizontalResolution = width;
  dCaps.ulVerticalResolution   = height;
  dCaps.ulDepth                = bpp;
  dCaps.ulScanLineBytes        = pitch;
  dCaps.fccColorEncoding       = SupportedFourCCs[bpp >> 3];

  dprintf(("DDRAW: virtual screen %dx%dx%d pitch %d at %x", width, height, bpp, pitch, pNew));
  return TRUE;
}
//******************************************************************************
//******************************************************************************
void OS2IDirectDraw::FreeVirtualScreen()
{
  if(pPresentCtx)
  {
    OSLibDivePresentDestroy(pPresentCtx);
    pPresentCtx = NULL;
  }
  if(pVirtScreenReal)
  {
    free(pVirtScreenReal);
    pVirtScreenReal = NULL;
  }
  while(nOldVirtScreens > 0)
    free(apOldVirtScreens[--nOldVirtScreens]);

  if(fDiveBlit)
    pFrameBuffer = NULL;
}
//******************************************************************************
//******************************************************************************
void OS2IDirectDraw::PresentPrimary(char *pBits, DWORD pitch, DWORD width, DWORD height,
                                    DWORD bpp, LPPALETTEENTRY pPal, HWND hwndClipper,
                                    BOOL fForce)
{
  static PALETTEENTRY aDefPal[256];
  static BOOL         fDefPalInit = FALSE;
  BOOL  fFullscreen;
  HWND  hwnd;

  if(!fDiveBlit || pPresentCtx == NULL)
    return;

  // Exclusive mode: the whole surface goes into the game window (scaled if
  // the window has another size). Normal mode: the primary is the desktop,
  // show the part under the window of the clipper (or the cooperative window).
  fFullscreen = (dwCoopMode & DDSCL_FULLSCREEN) != 0 || (fModeSet && hwndClient);
  if(fFullscreen)
    hwnd = hwndClient;
  else
    hwnd = hwndClipper ? hwndClipper : hwndClient;

  if(hwnd == 0)
    return;

  if(bpp == 8 && pPal == NULL)
  {
    if(!fDefPalInit)
    {
      for(int i = 0; i < 256; i++)
      {
        aDefPal[i].peRed   = DefaultPalette[i*3];
        aDefPal[i].peGreen = DefaultPalette[i*3+1];
        aDefPal[i].peBlue  = DefaultPalette[i*3+2];
        aDefPal[i].peFlags = 0;
      }
      fDefPalInit = TRUE;
    }
    pPal = aDefPal;
  }

  OSLibDivePresent(pPresentCtx, (unsigned long)hwnd, fFullscreen,
                   pBits, pitch, width, height, bpp,
                   (const unsigned char *)pPal, fForce);
}
//******************************************************************************
// Called after every operation that changed this surface's pixels.
//******************************************************************************
extern "C" VOID WIN32API OdinAlive(DWORD kind);     //kernel32 (hangdump.cpp)
extern "C" UINT WIN32API OdinGetRealizedPalette(PALETTEENTRY *pEntries);  //gdi32 (palette.cpp)

void OS2IDirectDrawSurface::PresentIfPrimary(BOOL fForce)
{
  LPPALETTEENTRY pPal = NULL;
  HWND           hwndClip = 0;

  // life sign for the run watchdog: the program changed what is on screen
  OdinAlive(1);

  if(lpDraw == NULL || !lpDraw->IsDiveBlit() || !IsPrimary())
    return;
  if(pFrameBuffer == NULL)
    return;

  if(lpPalette && lpPalette->GetSize() >= 256)
    pPal = lpPalette->GetEntries();
  else if(DDSurfaceDesc.ddpfPixelFormat.dwRGBBitCount == 8)
  {
    // no DirectDraw palette on the primary: on Windows the screen then shows the
    // colors of the GDI palette the game realized (in 8 bit modes the GDI palette
    // is the hardware palette). Monster Truck Madness sets its race colors so.
    static PALETTEENTRY aGdiPal[256];
    if(OdinGetRealizedPalette(aGdiPal) >= 256)
      pPal = aGdiPal;
  }

  {
    static void *lastPal = (void*)-1;
    if(DDSurfaceDesc.ddpfPixelFormat.dwRGBBitCount == 8 && (void*)(lpPalette ? (void*)lpPalette : (void*)pPal) != lastPal)
    {
      lastPal = (void*)(lpPalette ? (void*)lpPalette : (void*)pPal);
      if(pPal)
        OSLibDDLog("DDRAW: present uses palette %x: 0=%02x%02x%02x 10=%02x%02x%02x 128=%02x%02x%02x",
                   lpPalette, pPal[0].peRed, pPal[0].peGreen, pPal[0].peBlue,
                   pPal[10].peRed, pPal[10].peGreen, pPal[10].peBlue,
                   pPal[128].peRed, pPal[128].peGreen, pPal[128].peBlue);
      else
        OSLibDDLog("DDRAW: present: primary has NO palette -> default palette");
      if(!lpPalette && pPal)
        OSLibDDLog("DDRAW: present: no DirectDraw palette -> GDI realized palette");
    }
  }
  if(lpClipper)
    hwndClip = lpClipper->GetClipWindow();

  lpDraw->PresentPrimary(pFrameBuffer, dwPitchFB,
                         DDSurfaceDesc.dwWidth, DDSurfaceDesc.dwHeight,
                         DDSurfaceDesc.ddpfPixelFormat.dwRGBBitCount,
                         pPal, hwndClip, fForce);
}
//******************************************************************************
// DDRAW_LOG statistics (every 5 seconds): count and time per kind of call
//******************************************************************************
typedef struct { void *surf; ULONG w, h, caps; ULONG n[DDSA_COUNT]; LONG maxBottom; } DDSURFACT;
static DDSURFACT ddsa[160];
static int       ddsaUsed = 0;

void DDSurfAct(void *surf, int kind, ULONG w, ULONG h, ULONG caps, LONG lockBottom)
{
  int i;
  if(surf == NULL || kind < 0 || kind >= DDSA_COUNT || !OSLibDDLogOn())
    return;
  for(i = 0; i < ddsaUsed; i++)
    if(ddsa[i].surf == surf) break;
  if(i == ddsaUsed)
  {
    if(ddsaUsed >= 160) return;
    memset(&ddsa[i], 0, sizeof(ddsa[i]));
    ddsa[i].surf = surf;
    ddsaUsed++;
  }
  ddsa[i].w = w; ddsa[i].h = h; ddsa[i].caps = caps;
  ddsa[i].n[kind]++;
  if(lockBottom > ddsa[i].maxBottom) ddsa[i].maxBottom = lockBottom;
}

static void DDSurfActDump()
{
  int i, j;
  // drop surfaces without activity, so new ones find a free slot
  for(i = j = 0; i < ddsaUsed; i++)
  {
    DDSURFACT *a = &ddsa[i];
    if(a->n[DDSA_LOCK] + a->n[DDSA_BLTDST] + a->n[DDSA_BLTSRC] + a->n[DDSA_GETDC] + a->n[DDSA_FAIL] == 0)
      continue;
    if(i != j) ddsa[j] = *a;
    j++;
  }
  ddsaUsed = j;
  for(i = 0; i < ddsaUsed; i++)
  {
    DDSURFACT *a = &ddsa[i];
    OSLibDDLog("DDRAW:   surf %x %lux%lu caps %lx: lock %lu (max bottom %ld), blt dst %lu, blt src %lu, getdc %lu, FAILED %lu",
               a->surf, a->w, a->h, a->caps, a->n[DDSA_LOCK], a->maxBottom, a->n[DDSA_BLTDST],
               a->n[DDSA_BLTSRC], a->n[DDSA_GETDC], a->n[DDSA_FAIL]);
    memset(a->n, 0, sizeof(a->n));
    a->maxBottom = 0;
  }
}
static long long  ddstFreq = 0, ddstStart = 0;
static ULONG    ddstCount[DDST_COUNT];
static long long  ddstTime[DDST_COUNT];

long long DDStatNow()
{
  LARGE_INTEGER li;
  if(ddstFreq == 0) {
    if(!QueryPerformanceFrequency(&li))
      return 0;
    ddstFreq = ((long long)li.HighPart << 32) | li.LowPart;
    if(ddstFreq == 0)
      return 0;
  }
  QueryPerformanceCounter(&li);
  return ((long long)li.HighPart << 32) | li.LowPart;
}

void DDStatAdd(int what, long long tStart)
{
  static const char *names[DDST_COUNT] = { "Blt", "Blt->primary", "BltFast", "BltFast->primary",
                                           "GetDC", "GDI drawing (DC held)", "ReleaseDC", "Lock", "Flip" };
  long long now = DDStatNow();
  if(now == 0 || what < 0 || what >= DDST_COUNT)
    return;
  ddstCount[what]++;
  if(tStart) ddstTime[what] += now - tStart;
  if(ddstStart == 0) { ddstStart = now; return; }
  if(now - ddstStart < 5 * ddstFreq)
    return;
  {
    char  line[600];
    int   n = 0, i;
    long long span = now - ddstStart;
    n += sprintf(line + n, "DDRAW stats %lu ms:", (ULONG)(span * 1000 / ddstFreq));
    for(i = 0; i < DDST_COUNT; i++) {
      if(ddstCount[i] == 0) continue;
      n += sprintf(line + n, " %s %lu x %lu ms (%lu%%);", names[i], ddstCount[i],
                   (ULONG)(ddstTime[i] * 1000 / ddstFreq), (ULONG)(ddstTime[i] * 100 / span));
    }
    OSLibDDLog("%s", line);
    DDSurfActDump();
  }
  memset(ddstCount, 0, sizeof(ddstCount));
  memset(ddstTime, 0, sizeof(ddstTime));
  ddstStart = now;
}
