/* $Id: palette.cpp,v 1.13 2004-04-14 09:44:14 sandervl Exp $ */

/*
 * GDI32 palette apis
 *
 * Based on Wine code (991031) (objects\palette.c)
 *
 * Copyright 1993,1994 Alexandre Julliard
 * Copyright 1996 Alex Korobka
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */
#include <os2win.h>
#include <stdlib.h>
#include <misc.h>
#include <string.h>
#include "dibsect.h"

#define DBG_LOCALLOG	DBG_palette
#include "dbglocal.h"
#include "gdtrace.h"

static UINT SystemPaletteUse = SYSPAL_STATIC;  /* currently not considered */

/***********************************************************************
 * SetSystemPaletteUse32 [GDI32.335]
 *
 * RETURNS
 *    Success: Previous system palette
 *    Failure: SYSPAL_ERROR
 */
UINT WINAPI SetSystemPaletteUse(
    HDC hdc,  /* [in] Handle of device context */
    UINT use) /* [in] Palette-usage flag */
{
    UINT old = SystemPaletteUse;
    dprintf(("SetSystemPaletteUse: (%04x,%04x): stub\n", hdc, use ));
    SystemPaletteUse = use;
    return old;
}
/***********************************************************************
 * GetSystemPaletteUse32 [GDI32.223]  Gets state of system palette
 *
 * RETURNS
 *    Current state of system palette
 */
UINT WINAPI GetSystemPaletteUse(HDC hdc) /* [in] Handle of device context */
{
    dprintf(("GetSystemPaletteUse %x", hdc));
    return SystemPaletteUse;
}
//******************************************************************************
//******************************************************************************
/* last palette selected into a DC and realized: a DirectDraw game in 8 bit fullscreen
 * that sets its colors only with GDI (Monster Truck Madness) gets them on Windows
 * because there the GDI palette IS the hardware palette; DDRAW asks for it here */
static HDC      hdcLastSel  = 0;
static HPALETTE hpalLastSel = 0;
/* Windows copies the colors into the hardware palette when the palette is
 * realized; the game may delete or change its palette afterwards (Monster
 * Truck Madness): keep a copy like the hardware does */
static PALETTEENTRY aScreenPal[256];
static UINT         cScreenPal = 0;

extern "C" UINT WIN32API OdinGetRealizedPalette(PALETTEENTRY *pEntries)
{
    if(cScreenPal < 256 || !pEntries) return 0;
    memcpy(pEntries, aScreenPal, sizeof(aScreenPal));
    return cScreenPal;
}

UINT WIN32API RealizePalette( HDC hdc)
{
 UINT rc;

    // only a full 256 color palette can be a game's screen palette
    if(hdc == hdcLastSel && hpalLastSel)
    {
        PALETTEENTRY aNew[256];
        if(O32_GetPaletteEntries(hpalLastSel, 0, 256, aNew) >= 256)
        {
            if(cScreenPal < 256 || memcmp(aNew, aScreenPal, sizeof(aNew)) != 0)
            {
                memcpy(aScreenPal, aNew, sizeof(aNew));
                cScreenPal = 256;
                GD_TRACE_FIRST(100) OdinTraceExt("GDI-realizepal-screen", (DWORD)hdc, (DWORD)hpalLastSel);
                {
                    GD_TRACE_FIRST(100) OdinTraceExt("GDI-realizepal-screen-col",
                        (aNew[0].peRed << 16) | (aNew[0].peGreen << 8) | aNew[0].peBlue,
                        (aNew[128].peRed << 16) | (aNew[128].peGreen << 8) | aNew[128].peBlue);
                }
            }
        }
    }

    DIBSECTION_CHECK_IF_DIRTY(hdc);     //patch 644: see SetDIBitsToDevice_ (blit.cpp)
    rc = O32_RealizePalette(hdc);
    {
        GD_TRACE_FIRST(100) OdinTraceExt("GDI-realizepal", (DWORD)hdc, rc);
    }
    dprintf(("GDI32: RealizePalette %x returned %d", hdc, rc));
    if(rc)
    {
        DIBSECTION_MARK_INVALID(hdc);
    }
    return rc;
}
//******************************************************************************
//******************************************************************************
HPALETTE WIN32API CreatePalette( const LOGPALETTE * arg1)
{
  HPALETTE rc;

#ifdef DEBUG
   for(int i=0; i<arg1->palNumEntries;i++)
   {
     	dprintf2(("Index %d : 0x%08X\n",i, *((DWORD*)(&arg1->palPalEntry[i])) ));
   }
#endif
   rc = O32_CreatePalette(arg1);
   {
       GD_TRACE_FIRST(60) {
           OdinTraceExt("GDI-createpal", (DWORD)rc, arg1->palNumEntries);
           if(arg1->palNumEntries > 10)
               OdinTraceExt("GDI-createpal-col", *(DWORD *)&arg1->palPalEntry[0], *(DWORD *)&arg1->palPalEntry[10]);
       }
   }
   dprintf(("GDI32: CreatePalette %x %d returns 0x%08X\n", arg1, arg1->palNumEntries, rc));

   return rc;
}
//******************************************************************************
//******************************************************************************
HPALETTE WIN32API SelectPalette(HDC hdc, HPALETTE hPalette, BOOL bForceBackground)
{
  HPALETTE hPal;

  dprintf(("GDI32: SelectPalette (0x%08X, 0x%08X, 0x%08X)", hdc, hPalette, bForceBackground));
  hPal = O32_SelectPalette(hdc, hPalette, bForceBackground);
  if(hPal) { hdcLastSel = hdc; hpalLastSel = hPalette; }
  {
      GD_TRACE_FIRST(100) OdinTraceExt("GDI-selectpal", (DWORD)hdc, (DWORD)hPalette | (bForceBackground ? 0x80000000 : 0));
  }
  return hPal;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API AnimatePalette( HPALETTE arg1, UINT arg2, UINT arg3, const PALETTEENTRY * arg4)
{
    dprintf(("GDI32: AnimatePalette"));
    return O32_AnimatePalette(arg1, arg2, arg3, arg4);
}
//******************************************************************************
//******************************************************************************
UINT WIN32API GetNearestPaletteIndex( HPALETTE arg1, COLORREF  arg2)
{
    UINT rc;
    dprintf(("GDI32: GetNearestPaletteIndex (0x%08X ,0x%08X) ",arg1,arg2));
    rc = O32_GetNearestPaletteIndex(arg1, arg2);
    dprintf(("Returns %d\n",rc));
    return rc;
}
//******************************************************************************
//******************************************************************************
UINT WIN32API GetPaletteEntries(HPALETTE hPalette, UINT iStart, UINT count, PPALETTEENTRY entries)
{
 UINT rc;

    rc = O32_GetPaletteEntries(hPalette, iStart, count, entries);
    dprintf(("GDI32: GetPaletteEntries %x %d-%d %x returned %d", hPalette, iStart, count, entries, rc));
    return rc;
}
//******************************************************************************
//******************************************************************************
UINT WIN32API GetSystemPaletteEntries( HDC arg1, UINT arg2, UINT arg3, PPALETTEENTRY  arg4)
{
 UINT rc;

    dprintf(("GDI32: GetSystemPaletteEntries start %d nr %d pal ptr %X", arg2, arg3, arg4));
    rc = O32_GetSystemPaletteEntries(arg1, arg2, arg3, arg4);
    dprintf((" GetSystemPaletteEntries returned %d", rc));

    /* On a true color screen Open32 returns the entry numbers instead of colors for the
     * 20 static entries (0..9, 246..255 come back as RGB(0,0,i)). Programs that build an
     * "identity palette" from them (FS95) then show black or blue speckles where the
     * picture uses these colors. Windows gives the standard static colors here. */
    if(arg4 && arg3 && arg1 && GetDeviceCaps(arg1, BITSPIXEL) > 8)
    {
        static const BYTE stat[20][3] = {
            {0,0,0},{128,0,0},{0,128,0},{128,128,0},{0,0,128},{128,0,128},{0,128,128},
            {192,192,192},{192,220,192},{166,202,240},
            {255,251,240},{160,160,164},{128,128,128},{255,0,0},{0,255,0},{255,255,0},
            {0,0,255},{255,0,255},{0,255,255},{255,255,255} };
        UINT i, idx, k;
        for(i = 0; i < arg3 && arg2 + i < 256; i++) {
            idx = arg2 + i;
            if(idx < 10)        k = idx;
            else if(idx >= 246) k = idx - 236;
            else continue;
            arg4[i].peRed   = stat[k][0];
            arg4[i].peGreen = stat[k][1];
            arg4[i].peBlue  = stat[k][2];
            arg4[i].peFlags = 0;
        }
        if(rc == 0) rc = (arg2 + arg3 > 256) ? 256 - arg2 : arg3;
        {
            GD_TRACE_FIRST(10) OdinTraceExt("GDI-syspal-fixed", GD_XY(arg2, arg3), rc);
        }
    }
    return(rc);
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API ResizePalette( HPALETTE arg1, UINT  arg2)
{
    dprintf(("GDI32: ResizePalette\n"));
    return O32_ResizePalette(arg1, arg2);
}
//******************************************************************************
//******************************************************************************
UINT WIN32API SetPaletteEntries( HPALETTE hPalette, UINT arg2, UINT arg3, const PALETTEENTRY * arg4)
{
    dprintf(("GDI32: SetPaletteEntries %x %d-%d %x", hPalette, arg2, arg3, arg4));
    return O32_SetPaletteEntries(hPalette, arg2, arg3, (const PALETTEENTRY *)arg4);
}
//******************************************************************************
//******************************************************************************
HPALETTE WIN32API CreateHalftonePalette(HDC hdc)
{
    int i, r, g, b;
    struct {
	WORD Version;
	WORD NumberOfEntries;
	PALETTEENTRY aEntries[256];
    } Palette = {
	0x300, 256
    };

    dprintf(("GDI32: CreateHalftonePalette %x", hdc));
    GetSystemPaletteEntries(hdc, 0, 256, Palette.aEntries);
    return CreatePalette((LOGPALETTE *)&Palette);

    for (r = 0; r < 6; r++) {
	for (g = 0; g < 6; g++) {
	    for (b = 0; b < 6; b++) {
		i = r + g*6 + b*36 + 10;
		Palette.aEntries[i].peRed = r * 51;
		Palette.aEntries[i].peGreen = g * 51;
		Palette.aEntries[i].peBlue = b * 51;
	    }
	  }
	}
	
    for (i = 216; i < 246; i++) {
	int v = (i - 216) * 8;
	Palette.aEntries[i].peRed = v;
	Palette.aEntries[i].peGreen = v;
	Palette.aEntries[i].peBlue = v;
	}
	
    return CreatePalette((LOGPALETTE *)&Palette);
}
//******************************************************************************
//******************************************************************************
