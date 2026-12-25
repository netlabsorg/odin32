/* $Id: syscolor.cpp,v 1.37 2003-02-11 14:35:57 sandervl Exp $ */

/*
 * Win32 system color API functions for OS/2
 *
 * Copyright 1998 Sander van Leeuwen (ported from Wine)
 * Copyright 1999 Christoph Bratschi
 * Copyright 1999 Achim Hasenmueller
 *
 * WINE:
 * Support for system colors
 *
 * Copyright  David W. Metcalfe, 1993
 * Copyright  Alexandre Julliard, 1994
 * Copyright 1997 Bertho A. Stultiens
 *
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */
#include <stdio.h>
#include <stdlib.h>
#include "user32.h"
#include "syscolor.h"
#include "options.h"
#include "oslibwin.h"
#include <objhandle.h>

#define DBG_LOCALLOG    DBG_syscolor
#include "dbglocal.h"

#define CTLCOLOR_MAX   CTLCOLOR_STATIC

//SvL: Open32 colors are much better than those in the table below
#define NUM_OPEN32_SYSCOLORS 21

#define NUM_SYS_COLORS     (COLOR_GRADIENTINACTIVECAPTION+1)

BOOL USEWINCOLORS = 1;

/* Win98 colors */

static COLORREF SysColors[NUM_SYS_COLORS] =
{
  RGB(198,195,198), //COLOR_SCROLLBAR
  RGB(0,0,0),       //COLOR_BACKGROUND
  RGB(0,0,128),     //COLOR_ACTIVECAPTION
  RGB(128,128,128), //COLOR_INACTIVECAPTION
  RGB(198,195,198), //COLOR_MENU
  RGB(255,255,255), //COLOR_WINDOW
  RGB(0,0,0),       //COLOR_WINDOWFRAME
  RGB(0,0,0),       //COLOR_MENUTEXT
  RGB(0,0,0),       //COLOR_WINDOWTEXT
  RGB(255,255,255), //COLOR_CAPTIONTEXT
  RGB(198,195,198), //COLOR_ACTIVEBORDER
  RGB(198,195,198), //COLOR_INACTIVEBORDER
  RGB(128,128,128), //COLOR_APPWORKSPACE
  RGB(0,0,128),     //COLOR_HIGHLIGHT
  RGB(255,255,255), //COLOR_HIGHLIGHTTEXT
  RGB(198,195,198), //COLOR_BTNFACE
  RGB(128,128,128), //COLOR_BTNSHADOW
  RGB(128,128,128), //COLOR_GRAYTEXT
  RGB(0,0,0),       //COLOR_BTNTEXT
  RGB(198,195,198), //COLOR_INACTIVECAPTIONTEXT
  RGB(255,255,255), //COLOR_BTNHIGHLIGHT
  RGB(0,0,0),       //COLOR_3DDKSHADOW
  RGB(198,195,198), //COLOR_3DLIGHT
  RGB(0,0,0),       //COLOR_INFOTEXT
  RGB(255,255,255), //COLOR_INFOBK
  RGB(198,195,198), //COLOR_ALTERNATEBTNFACE
  RGB(0,0,255),     //COLOR_HOTLIGHT
  RGB(16,136,208),  //COLOR_GRADIENTACTIVECAPTION
//  RGB(16,136,208)   //COLOR_GRADIENTINACTIVECAPTION
  RGB(198,195,198)  //COLOR_GRADIENTINACTIVECAPTION
};

static const char* ColorNames[NUM_SYS_COLORS] =
{
  "SCROLLBAR",
  "COLOR_BACKGROUND",
  "ACTIVECAPTION",
  "INACTIVECAPTION",
  "MENU",
  "WINDOW",
  "WINDOWFRAME",
  "MENUTEXT",
  "WINDOWTEXT",
  "CAPTIONTEXT",
  "ACTIVEBORDER",
  "INACTIVEBORDER",
  "APPWORKSPACE",
  "HIGHLIGHT",
  "HIGHLIGHTTEXT",
  "BTNFACE",
  "BTNSHADOW",
  "GRAYTEXT",
  "BTNTEXT",
  "INACTIVECAPTIONTEXT",
  "BTNHIGHLIGHT",
  "3DDKSHADOW",
  "3DLIGHT",
  "INFOTEXT",
  "INFOBK",
  "ALTERNATEBTNFACE",
  "COLOR_HOTLIGHT",
  "GRADIENTACTIVECAPTION",
  "GRADIENTINACTIVECAPTION"
};

static HPEN   SysColorPens[NUM_SYS_COLORS] = {0};
static HBRUSH SysColorBrushes[NUM_SYS_COLORS] = {0};
static BOOL   fColorInit = FALSE;

#define MAKE_SOLID(color) \
       (PALETTEINDEX(GetNearestPaletteIndex(STOCK_DEFAULT_PALETTE,(color))))

static const WORD wPattern55AA[] =
{
    0x5555, 0xaaaa, 0x5555, 0xaaaa,
    0x5555, 0xaaaa, 0x5555, 0xaaaa
};

static HBRUSH  hPattern55AABrush = 0;
static HBITMAP hPattern55AABitmap = 0;

//Patch 743: the colours can change while the program runs. A program may still
//have the old pens and brushes (selected in a DC, as background of a window
//class), so none is ever deleted. They are kept in a list and used again when
//their colour comes back; so switching to and fro does not eat up objects.
#define MAX_COLOROBJ743   512

typedef struct {
    int      index;                     /* COLOR_xxx, OS2 colours: 1000 + number */
    COLORREF color;
    HPEN     hPen;
    HBRUSH   hBrush;
} COLOROBJ743;

static COLOROBJ743  colorObj[MAX_COLOROBJ743];
static volatile int nColorObj = 0;
static volatile int colorObjLock = 0;

static void GetColorObjects(int index, COLORREF color, HPEN *phPen, HBRUSH *phBrush)
{
    HPEN   hPen = 0;
    HBRUSH hBrush = 0;
    int    i;

    while(__sync_lock_test_and_set(&colorObjLock, 1)) Sleep(1);
    for(i=0;i<nColorObj;i++) {
        if(colorObj[i].index == index && colorObj[i].color == color) {
            hPen   = colorObj[i].hPen;
            hBrush = colorObj[i].hBrush;
            break;
        }
    }
    if(!hBrush) {
        if(phPen) hPen = CreatePen(PS_SOLID, 1, color);
        hBrush = CreateSolidBrush(color);

        // Application can't delete system pens and brushes
        if(hPen) ObjSetHandleFlag(hPen, OBJHANDLE_FLAG_NODELETE, TRUE);
        ObjSetHandleFlag(hBrush, OBJHANDLE_FLAG_NODELETE, TRUE);

        if(hBrush && nColorObj < MAX_COLOROBJ743) {
            colorObj[nColorObj].index  = index;
            colorObj[nColorObj].color  = color;
            colorObj[nColorObj].hPen   = hPen;
            colorObj[nColorObj].hBrush = hBrush;
            nColorObj++;                //last: readers don't use the lock
        }
    }
    __sync_lock_release(&colorObjLock);

    if(phPen) *phPen = hPen;
    *phBrush = hBrush;
}

static void SYSCOLOR_SetColor( int index, COLORREF color )
{
    HPEN   hPen;
    HBRUSH hBrush;

    if (index < 0 || index >= NUM_SYS_COLORS || (SysColors[index] == color && fColorInit)) return;
    GetColorObjects(index, color, &hPen, &hBrush);
    SysColors[index]       = color;
    SysColorPens[index]    = hPen;
    SysColorBrushes[index] = hBrush;
}
//******************************************************************************
//In Windows a system brush keeps its handle and gets the new colour. Here the
//handle changes, so a window class that was registered with GetSysColorBrush
//would keep the old background.
//******************************************************************************
HBRUSH SYSCOLOR_CurrentBrush(HBRUSH hBrush)
{
    int i, n = nColorObj;

    for(i=0;i<n;i++) {
        if(colorObj[i].hBrush == hBrush) {
            int index = colorObj[i].index;
            if(index < NUM_SYS_COLORS && SysColorBrushes[index]) return SysColorBrushes[index];
            break;
        }
    }
    return hBrush;
}
//******************************************************************************
//******************************************************************************
void SYSCOLOR_Load(void)
{
  int i, r, g, b;
  const char * const *p;
  char buffer[100];

  if (PROFILE_GetOdinIniBool(ODINCOLORS,"SaveColors",FALSE))
  {
    for (i = 0,p = ColorNames; i < NUM_SYS_COLORS; i++, p++)
    {
      if (PROFILE_GetOdinIniString(ODINCOLORS,(LPCSTR)*p,"",buffer,sizeof(buffer)))
      {
        if (sscanf(buffer,"%d %d %d",&r,&g,&b) == 3) SysColors[i] = RGB(r,g,b);
      }
    }
  }
}
//******************************************************************************
//******************************************************************************
void SYSCOLOR_Save(void)
{
  INT x;
  const char * const *p;
  char buffer[100];

  if (!fColorInit) return;

  if (PROFILE_GetOdinIniBool(ODINCOLORS,"SaveColors",FALSE))
  {
    for (x = 0,p = ColorNames;x < NUM_SYS_COLORS;x++,p++)
    {
      INT color = SysColors[x];

      sprintf(buffer,"%d %d %d",color & 0xFF,(color & 0xFF00) >> 8,(color & 0xFF0000) >> 16);
      PROFILE_SetOdinIniString(ODINCOLORS,(LPCSTR)*p,(LPCSTR)buffer);
    }
  }
}
//******************************************************************************
//******************************************************************************
//The colours come from Open32. Whether it notices a change in a running program
//is not known. So the matching OS/2 colour is remembered too; where both were
//the same at the start, OS/2 can be asked directly if Open32 stands still.
static const signed char pmColorIndex[NUM_OPEN32_SYSCOLORS] =
{
  PMSYSCLR_SCROLLBAR,           //COLOR_SCROLLBAR
  PMSYSCLR_BACKGROUND,          //COLOR_BACKGROUND
  PMSYSCLR_ACTIVETITLE,         //COLOR_ACTIVECAPTION
  PMSYSCLR_INACTIVETITLE,       //COLOR_INACTIVECAPTION
  PMSYSCLR_MENU,                //COLOR_MENU
  PMSYSCLR_WINDOW,              //COLOR_WINDOW
  PMSYSCLR_WINDOWFRAME,         //COLOR_WINDOWFRAME
  PMSYSCLR_MENUTEXT,            //COLOR_MENUTEXT
  PMSYSCLR_WINDOWTEXT,          //COLOR_WINDOWTEXT
  PMSYSCLR_ACTIVETITLETEXT,     //COLOR_CAPTIONTEXT
  PMSYSCLR_ACTIVEBORDER,        //COLOR_ACTIVEBORDER
  PMSYSCLR_INACTIVEBORDER,      //COLOR_INACTIVEBORDER
  PMSYSCLR_APPWORKSPACE,        //COLOR_APPWORKSPACE
  PMSYSCLR_HILITEBACKGROUND,    //COLOR_HIGHLIGHT
  PMSYSCLR_HILITEFOREGROUND,    //COLOR_HIGHLIGHTTEXT
  PMSYSCLR_BUTTONMIDDLE,        //COLOR_BTNFACE
  PMSYSCLR_BUTTONDARK,          //COLOR_BTNSHADOW
  PMSYSCLR_MENUDISABLEDTEXT,    //COLOR_GRAYTEXT
  PMSYSCLR_MENUTEXT,            //COLOR_BTNTEXT
  PMSYSCLR_INACTIVETITLETEXT,   //COLOR_INACTIVECAPTIONTEXT
  PMSYSCLR_BUTTONLIGHT          //COLOR_BTNHIGHLIGHT
};
static COLORREF lastOpen32[NUM_OPEN32_SYSCOLORS];
static BOOL     fSameAsPM[NUM_OPEN32_SYSCOLORS];
static BOOL     fOpen32Live = FALSE;    /* Open32 has reported a change itself */

static void ReadOpen32Colors()
{
    for(int x=0;x<NUM_OPEN32_SYSCOLORS;x++) {
        lastOpen32[x] = O32_GetSysColor(x);
        fSameAsPM[x]  = (lastOpen32[x] == GetOS2Color(pmColorIndex[x]));
    }
}
//******************************************************************************
//******************************************************************************
void SYSCOLOR_Init(int fOverride)
{
  INT x;

  if(fOverride == -1) {
       USEWINCOLORS = PROFILE_GetOdinIniBool(ODINCOLORS,"UseWinColors",TRUE);
  }
  else USEWINCOLORS = fOverride;

  SYSCOLOR_Load();
  if (USEWINCOLORS)
    for (x = 0;x < NUM_SYS_COLORS;x++) SYSCOLOR_SetColor(x,SysColors[x]);
  else {
    ReadOpen32Colors();
    for (x = 0;x < NUM_SYS_COLORS;x++) {
        if(x < NUM_OPEN32_SYSCOLORS)
                SYSCOLOR_SetColor(x,lastOpen32[x]);
        else    SYSCOLOR_SetColor(x,SysColors[x]);
    }
  }
  fColorInit = TRUE;
}
//******************************************************************************
//******************************************************************************
COLORREF WIN32API GetSysColor(INT nIndex)
{
  if(fColorInit == FALSE)
  {
      SYSCOLOR_Init();
      fColorInit = TRUE;
  }

  if ((nIndex >= 0) && (nIndex < NUM_SYS_COLORS))
  {
       return SysColors[nIndex];
  }
  else return 0;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API ODIN_SetSysColors(INT nChanges, const INT *lpSysColor,
                                const COLORREF *lpColorValues)
{
    int i;

    if(fColorInit == FALSE)
    {
      SYSCOLOR_Init();
      fColorInit = TRUE;
    }

    for(i=0;i<nChanges;i++) {
        SYSCOLOR_SetColor(lpSysColor[i], lpColorValues[i]);
    }
    return TRUE;
}
//******************************************************************************
//******************************************************************************
BOOL WIN32API SetSysColors(INT nChanges, const INT *lpSysColor,
                              const COLORREF *lpColorValues)
{
    ODIN_SetSysColors(nChanges, lpSysColor, lpColorValues);

    /* Send WM_SYSCOLORCHANGE message to all windows */

    SendMessageA( HWND_BROADCAST, WM_SYSCOLORCHANGE, 0, 0 );

    /* Repaint affected portions of all visible windows */

    RedrawWindow( GetDesktopWindow(), NULL, 0,
                RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW | RDW_ALLCHILDREN );
    return TRUE;
}
//******************************************************************************
//******************************************************************************
HBRUSH WIN32API GetSysColorBrush(int nIndex)
{
  if (!fColorInit)
  {
    SYSCOLOR_Init();
    fColorInit = TRUE;
  }
  dprintf(("GetSysColorBrush %d returned %x ", nIndex, ((nIndex >= 0) && (nIndex < NUM_SYS_COLORS)) ? SysColorBrushes[nIndex]:0));
  if( ((nIndex >= 0) && (nIndex < NUM_SYS_COLORS))  )
      return SysColorBrushes[nIndex];

  //TODO: is this still necessary (check in NT)
  dprintf2(("WARNING: Unknown index(%d)", nIndex ));
  return GetStockObject(LTGRAY_BRUSH);
}
//******************************************************************************
HBRUSH OS2SysColorBrush[PMSYSCLR_CSYSCOLORS] = {0};
static COLORREF OS2SysColorValue[PMSYSCLR_CSYSCOLORS];      //patch 743
//******************************************************************************
HBRUSH WIN32API GetOS2ColorBrush(int nIndex)
{
  dprintf(("GetOS2ColorBrush %d", nIndex));
  nIndex += PMSYSCLR_BASE;
  if( ((nIndex < 0) || (nIndex >= PMSYSCLR_CSYSCOLORS))  ) {
      DebugInt3();
      return 0;
  }

  if(OS2SysColorBrush[nIndex]) return OS2SysColorBrush[nIndex];

  ULONG color = OSLibWinQuerySysColor(nIndex-PMSYSCLR_BASE);
  dprintf(("color %x", color));
  HBRUSH hBrush;
  GetColorObjects(1000+nIndex, color, NULL, &hBrush);
  OS2SysColorValue[nIndex] = color;
  OS2SysColorBrush[nIndex] = hBrush;

  return OS2SysColorBrush[nIndex];
}
//******************************************************************************
//Patch 743: OS/2 has told that its colours have changed. With "UseWinColors"
//the colours of the program don't come from OS/2 and stay as they are; the ones
//saved with "SaveColors" are replaced at the start as well, except for the
//colours OS/2 doesn't have.
//******************************************************************************
BOOL SYSCOLOR_Refresh(void)
{
    static volatile int lock = 0;
    BOOL     fChanged = FALSE;
    COLORREF color;
    int      i;

    //No messages are sent in here, so waiting for another thread is safe
    while(__sync_lock_test_and_set(&lock, 1)) Sleep(1);

    if(fColorInit && !USEWINCOLORS)
    {
        COLORREF newOpen32[NUM_OPEN32_SYSCOLORS];

        for(i=0;i<NUM_OPEN32_SYSCOLORS;i++) {
            newOpen32[i] = O32_GetSysColor(i);
            if(newOpen32[i] != lastOpen32[i]) fOpen32Live = TRUE;
        }
        for(i=0;i<NUM_OPEN32_SYSCOLORS;i++) {
            if(!fOpen32Live && fSameAsPM[i])
                 color = GetOS2Color(pmColorIndex[i]);
            else color = newOpen32[i];
            lastOpen32[i] = newOpen32[i];

            if(color != SysColors[i]) {
                SYSCOLOR_SetColor(i, color);
                fChanged = TRUE;
            }
        }
    }
    for(i=0;i<PMSYSCLR_CSYSCOLORS;i++) {
        if(!OS2SysColorBrush[i]) continue;      //not used yet

        color = GetOS2Color(i-PMSYSCLR_BASE);
        if(color != OS2SysColorValue[i]) {
            HBRUSH hBrush;
            GetColorObjects(1000+i, color, NULL, &hBrush);
            OS2SysColorValue[i] = color;
            OS2SysColorBrush[i] = hBrush;
            fChanged = TRUE;
        }
    }
    __sync_lock_release(&lock);
    return fChanged;
}
//******************************************************************************
//******************************************************************************
COLORREF WIN32API GetOS2Color(int nIndex) 
{
  nIndex += PMSYSCLR_BASE;
  if( ((nIndex < 0) || (nIndex >= PMSYSCLR_CSYSCOLORS))  ) {
      DebugInt3();
      return 0;
  }
  return OSLibWinQuerySysColor(nIndex-PMSYSCLR_BASE);
}
/***********************************************************************
 * This function is new to the Wine lib -- it does not exist in
 * Windows. However, it is a natural complement for GetSysColorBrush
 * in the Win32 API and is needed quite a bit inside Wine.
 */
HPEN WIN32API GetSysColorPen(INT index)
{
    if (!fColorInit)
    {
      SYSCOLOR_Init();
      fColorInit = TRUE;
    }

    return ((index >= 0) && (index < NUM_SYS_COLORS)) ? SysColorPens[index]:0;
}
//******************************************************************************
//******************************************************************************
INT SYSCOLOR_GetLastColor(VOID)
{
  return NUM_SYS_COLORS-1;
}
//******************************************************************************
//******************************************************************************
INT SYSCOLOR_GetNumColors(VOID)
{
  return NUM_SYS_COLORS;
}
//******************************************************************************
//******************************************************************************
BOOL SYSCOLOR_GetUseWinColors(VOID)
{
  return USEWINCOLORS;
}
/*********************************************************************
 *      GetPattern55AABrush - doesn't exist in Win32
 */
HBRUSH WIN32API GetPattern55AABrush(void)
{
    if (!hPattern55AABrush)
        hPattern55AABrush = CreatePatternBrush(GetPattern55AABitmap());
    return hPattern55AABrush;
}
/*********************************************************************
 *      GetPattern55AABitmap - doesn't exist in Win32
 */
HBITMAP WIN32API GetPattern55AABitmap(void)
{
    if (!hPattern55AABitmap)
        hPattern55AABitmap = CreateBitmap( 8, 8, 1, 1, wPattern55AA );
    return hPattern55AABitmap;
}
//******************************************************************************
//******************************************************************************
HBRUSH WIN32API GetControlBrush(HWND hwnd, HDC hdc, DWORD ctlType)
{
 HBRUSH bkgBrush = 0;

    if(ctlType <= CTLCOLOR_MAX)
    {
        bkgBrush = (HBRUSH)SendMessageA(GetParent(hwnd), WM_CTLCOLORMSGBOX + ctlType, 
                                        (WPARAM)hdc, (LPARAM)hwnd );

        if(GetObjectType(bkgBrush) != OBJ_BRUSH)
             bkgBrush = DefWindowProcA(hwnd, WM_CTLCOLORMSGBOX + ctlType, hdc, ctlType);
    }
    return bkgBrush;
}
//******************************************************************************
//******************************************************************************
