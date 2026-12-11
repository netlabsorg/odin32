/* $Id: palette.cpp,v 1.2 2002-12-29 14:11:02 sandervl Exp $ */

/*
 * DX palette class implementation
 *
 * Copyright 1998 Sander van Leeuwen
 * Copyright 1999 Markus Montkowski
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */

#define _OS2WIN_H
#define FAR

#include <odin.h>
#include <winbase.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <memory.h>

#define CINTERFACE
#include "ddraw2d.h"
#include "clipper.h"
#include "palette.h"
#include "surface.h"

#include <misc.h>
#include "os2palset.h"
#include "os2fsdd.h"
#include "oslibdive.h"
#include <winerror.h>

#undef THIS
#define THIS IDirectDrawPalette*

extern IDirectDrawPaletteVtbl DDrawPaletteTable;

//******************************************************************************
//******************************************************************************
OS2IDirectDrawPalette::OS2IDirectDrawPalette( VOID *lpDirectDraw,
                                              int palsize,
                                              LPPALETTEENTRY lpColorTable,
                                              DWORD dwPalFlags) :
                                              Referenced(0), os2pal(NULL),
                                              lastError(DD_OK), lpDraw(NULL),
                                              fAttachedToPrimary(FALSE)

{
  Vtbl    = DDrawPaletteTable;
  lpVtbl  = &Vtbl;

  lpDraw  = lpDirectDraw;
  ((OS2IDirectDraw*)lpDraw)->ChildAddRef();
  hDive   = ((OS2IDirectDraw*)lpDirectDraw)->GetDiveInstance();
  dwCaps  = dwPalFlags;
  hDiveCC = ((OS2IDirectDraw*)lpDirectDraw)->GetCCDiveInstance();

  dwSize = palsize;
  if(256==dwSize)
    dwCaps |= DDPCAPS_ALLOW256;
  dwCaps &= ~DDPCAPS_VSYNC; // No sync change

  os2pal = (LPPALETTEENTRY)malloc(palsize*sizeof(PALETTEENTRY));
  memcpy((char *)os2pal, (char *)lpColorTable, palsize*sizeof(PALETTEENTRY));

  dprintf(("DDRAW: Init CC PalTable"));
  for(DWORD i=0;i<dwSize;i++)
  {
    aPal16[i] = (lpColorTable[i].peBlue>>3) +
                ((lpColorTable[i].peGreen>>2) <<5) +
                ((lpColorTable[i].peRed>>3) << 11);
    dprintf(( " # %d : RGB=%02X/%02X/%02X => %04X\n",
              i,
              lpColorTable[i].peRed,
              lpColorTable[i].peGreen,
              lpColorTable[i].peBlue,
              aPal16[i]));
    // 0x00RRGGBB = B,G,R,0 in memory: the 24/32 bit desktop layout.
    // Was 0xRRGGBB00 (one byte off -> all colours wrong on 32 bit desktops)
    aPal24[i] = (lpColorTable[i].peBlue) +
                (lpColorTable[i].peGreen<<8) +
                (lpColorTable[i].peRed<<16);
  }
}
//******************************************************************************
//******************************************************************************
OS2IDirectDrawPalette::~OS2IDirectDrawPalette()
{
  if(os2pal)
    free(os2pal);
  ((OS2IDirectDraw*)lpDraw)->ChildRelease();
}
//******************************************************************************
//******************************************************************************
HRESULT WIN32API PalQueryInterface(THIS This, REFIID riid, LPVOID FAR * ppvObj)
{
  dprintf(("DDRAW: OS2IDirectDrawPalette::PalQueryInterface"));

  *ppvObj = NULL;

  if(!IsEqualGUID(riid, &IID_IDirectDrawPalette))
//&& !IsEqualGUID(riid, &IID_IUnknown))
  return E_NOINTERFACE;

  *ppvObj = This;

  PalAddRef(This);
  return(DD_OK);
}
//******************************************************************************
//******************************************************************************
ULONG WIN32API PalAddRef(THIS This)
{
  OS2IDirectDrawPalette *me = (OS2IDirectDrawPalette *)This;

  dprintf(("DDRAW: OS2IDirectDrawPalette::PalAddRef %d", me->Referenced+1));

  return (++me->Referenced);
}
//******************************************************************************
//******************************************************************************
ULONG WIN32API PalRelease(THIS This)
{
  OS2IDirectDrawPalette *me = (OS2IDirectDrawPalette *)This;

  dprintf(("DDRAW: OS2IDirectDrawPalette::PalRelease %d", me->Referenced-1));

  if(me->Referenced)
  {
    me->Referenced--;
    if(me->Referenced == 0)
    {
      delete(me);
      return(0);
    }
    else
      return (me->Referenced);
  }
  else
    return(0);
}
//******************************************************************************
//******************************************************************************
HRESULT WIN32API PalGetCaps(THIS This, LPDWORD lpdwCaps)
{
  OS2IDirectDrawPalette *me = (OS2IDirectDrawPalette *)This;

  dprintf(("DDRAW: OS2IDirectDrawPalette::GetCaps"));

  if(NULL== lpdwCaps)
    return(DDERR_INVALIDPARAMS);

  *lpdwCaps = me->dwCaps;

  if(me->fAttachedToPrimary)
    *lpdwCaps |= DDPCAPS_PRIMARYSURFACE;

  return(DD_OK);
}

//******************************************************************************
//******************************************************************************
HRESULT WIN32API PalGetEntries(THIS This, DWORD dwFlags,
                                      DWORD dwBase,
                                      DWORD dwNumEntries,
                                      LPPALETTEENTRY lpEntries)
{
 OS2IDirectDrawPalette *me = (OS2IDirectDrawPalette *)This;

  dprintf(("DDRAW: OS2IDirectDrawPalette::PalGetEntries"));

  if ((NULL == lpEntries) || (0 != dwFlags) || (dwBase > 0xFFFF) ||
	 ((dwBase + dwNumEntries) > me->dwSize))
	return(DDERR_INVALIDPARAMS);

  memcpy( (char *)lpEntries,
          (char *)(me->os2pal + dwBase),
          dwNumEntries*sizeof(PALETTEENTRY));

  return(DD_OK);
}

//******************************************************************************
//******************************************************************************
HRESULT WIN32API PalInitialize(THIS, LPDIRECTDRAW, DWORD, LPPALETTEENTRY)
{
  dprintf(("DDRAW: OS2IDirectDrawPalette::PalInitialize"));
  return(DDERR_ALREADYINITIALIZED);
}
//******************************************************************************
//******************************************************************************
HRESULT WIN32API PalSetEntries(THIS This, DWORD dwFlags,
                                      DWORD dwBase,
                                      DWORD dwNumEntries,
                                      LPPALETTEENTRY lpNewEntries)
{
 OS2IDirectDrawPalette *me = (OS2IDirectDrawPalette *)This;

  dprintf(("DDRAW: OS2IDirectDrawPalette::PalSetEntries\n"));
  {
    static int nLog = 0;
    if(nLog++ < 30 && lpNewEntries)
      OSLibDDLog("DDRAW: Palette %x SetEntries flags %x base %d count %d primary %d, first=%02x%02x%02x",
                 me, dwFlags, dwBase, dwNumEntries, me->fAttachedToPrimary,
                 lpNewEntries[0].peRed, lpNewEntries[0].peGreen, lpNewEntries[0].peBlue);
  }
  if ((NULL == lpNewEntries) || (0 != dwFlags) || (dwBase > 0xFFFF) ||
      ((dwBase + dwNumEntries) > me->dwSize))
    return(DDERR_INVALIDPARAMS);

  memcpy((char *)(me->os2pal + dwBase),
         (char *)lpNewEntries,
         dwNumEntries*sizeof(PALETTEENTRY));

  dprintf(("DDRAW: Setting up CC Palentries:\n"));
  for(DWORD i=0;i<dwNumEntries;i++)
  {
    me->aPal16[dwBase+i] = (lpNewEntries[i].peBlue>>3) +
                           ((lpNewEntries[i].peGreen>>2) <<5) +
                           ((lpNewEntries[i].peRed>>3) << 11);
    dprintf(( " # %d : RGB=%02X/%02X/%02X => %04X\n",
              dwBase+i,
              lpNewEntries[i].peRed,
              lpNewEntries[i].peGreen,
              lpNewEntries[i].peBlue,
              me->aPal16[dwBase+i]));
    me->aPal24[dwBase+i] = (lpNewEntries[i].peBlue) +
                           (lpNewEntries[i].peGreen<<8) +
                           (lpNewEntries[i].peRed<<16);
  }

  if(((OS2IDirectDraw*)me->lpDraw)->IsDiveBlit())
  {
    // DiveBlit mode: never touch the physical palette, DIVE converts the
    // 8 bit image with the palette on every present.
    OS2IDirectDraw *pDraw = (OS2IDirectDraw*)me->lpDraw;
    if(me->fAttachedToPrimary && pDraw->pPrimSurf)
      ((OS2IDirectDrawSurface*)pDraw->pPrimSurf)->PresentIfPrimary(TRUE);
  }
  else
  if (8==((OS2IDirectDraw*)me->lpDraw)->dCaps.ulDepth)
  {
    if(me->fAttachedToPrimary)
      me->SetPhysPalette();
  }
  else
  {
    if(NULL!=((OS2IDirectDraw*)me->lpDraw)->pPrimSurf)
      ((OS2IDirectDrawSurface*)((OS2IDirectDraw*)me->lpDraw)->pPrimSurf)->ColorConversion(NULL);
  }
  return(DD_OK);
}
//******************************************************************************
//******************************************************************************
void OS2IDirectDrawPalette::SetPhysPalette()
{
	if(lpDraw && ((OS2IDirectDraw*)lpDraw)->IsDiveBlit())
		return;   // the PM palette stays untouched in DiveBlit mode

	// Run appropriate code depening on whether FS DDraw is enabled
	if (bUseFSDD)
		SetSVGAPalette(os2pal);
	else
		OS2SetPhysPalette(os2pal);
}
//******************************************************************************
//******************************************************************************
void OS2IDirectDrawPalette::RestorePhysPalette()
{
  OS2ResetPhysPalette();
}
//******************************************************************************
//******************************************************************************
void OS2IDirectDrawPalette::SetIsPrimary(BOOL fNewVal)
{
  if(fNewVal==fAttachedToPrimary)
    return;
  fAttachedToPrimary = fNewVal;

  /*
  if(fAttachedToPrimary)
  {
    if(NULL!=hDiveCC)
      DiveSetSourcePalette( hDiveCC,
                            0,
                            255,
                            (PBYTE)os2pal);
    else
      SetPhysPalette();
  }
  */
}
//******************************************************************************
//******************************************************************************
IDirectDrawPaletteVtbl DDrawPaletteTable =
{
  PalQueryInterface,
  PalAddRef,
  PalRelease,
  PalGetCaps,
  PalGetEntries,
  PalInitialize,
  PalSetEntries
};
//******************************************************************************
//******************************************************************************
