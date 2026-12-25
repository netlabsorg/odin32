/* $Id: uxtheme.cpp,v 1.1 2002-04-10 18:35:18 bird Exp $
 *
 * UxTheme.DLL Stubs - just to stop some app from loading the stupid dll.
 *
 * Copyright (c) 2002 knut st. osmundsen (bird@anduin.net)
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */


/*******************************************************************************
*   Defined Constants And Macros                                               *
*******************************************************************************/


/*******************************************************************************
*   Header Files                                                               *
*******************************************************************************/
#include <os2win.h>
#include <winnls.h>
#include <string.h>

#include <wingdi.h>
#include <commctrl.h>

#define DBG_LOCALLOG    DBG_uxtheme
#include "dbglocal.h"


/*******************************************************************************
*   Defined Constants And Macros                                               *
*******************************************************************************/
#define MAX_INTLIST_COUNT   10

/*******************************************************************************
*   Structures and Typedefs                                                    *
*******************************************************************************/
typedef HANDLE HTHEME;

typedef enum
{
    PO_STATE = 0,                       /* Property was found in the state section. */
    PO_PART = 1,                        /* Property was found in the part section. */
    PO_CLASS = 2,                       /* Property was found in the class section. */
    PO_GLOBAL = 3,                      /* Property was found in the list of global variables. */
    PO_NOTFOUND = 4                     /* Property was not found. */
} PROPERTYORIGIN;


typedef enum
{
    TS_MIN,                             /* Receives the minimum size of a visual style part. */
    TS_TRUE,                            /* Receives the size of the visual style part that will best fit the available space. */
    TS_DRAW                             /* Receives the size that the theme manager uses to draw a part. */
} THEMESIZE, THEME_SIZE;


typedef struct _INTLIST
{
    int  iValueCount;                   /* Number of values in the list.*/
    int  iValues[MAX_INTLIST_COUNT];    /* List of integers. The constant MAX_INTLIST_COUNT, by definition, is equal to 10. */
} INTLIST, *PINTLIST;


typedef struct _MARGINS
{
    int  cxLeftWidth;
    int  cxRightWidth;
    int  cyTopHeight;
    int  cyBottomHeight;
} MARGINS, *PMARGINS;



/*******************************************************************************
*   Functions Prototypes                                                       *
*******************************************************************************/
extern "C" {
/*
 * We doesn't have any headers for these yet.
 */
HRESULT WIN32API CloseThemeData(
    HTHEME          hTheme
);

HRESULT WIN32API DrawThemeBackground(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    const RECT*     pRect,
    const RECT*     pClipRect
);

HRESULT WIN32API DrawThemeEdge(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    const RECT*     pDestRect,
    UINT            uEdge,
    UINT            uFlags,
    RECT*           pContentRect
);

HRESULT WIN32API DrawThemeIcon(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    const RECT*     pRect,
    HIMAGELIST      himl,
    int             iImageIndex
);

HRESULT WIN32API DrawThemeParentBackground(
    HWND            hwnd,
    HDC             hdc,
    RECT*           prc
);

HRESULT WIN32API DrawThemeText(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    LPCWSTR         pszText,
    int             iCharCount,
    DWORD           dwTextFlags,
    DWORD           dwTextFlags2,
    const RECT*     pRect
);

HRESULT WIN32API EnableThemeDialogTexture(
    HWND            hwnd,
    DWORD           dwFlags
);

HRESULT WIN32API EnableTheming(
    BOOL            fEnable
);

HRESULT WIN32API GetCurrentThemeName(
    LPWSTR          pszThemeFileName,
    int             dwMaxNameChars,
    LPWSTR          pszColorBuff,
    int             cchMaxColorChars,
    LPWSTR          pszSizeBuff,
    int             cchMaxSizeChars
);

DWORD WIN32API GetThemeAppProperties(VOID);

HRESULT WIN32API GetThemeBackgroundContentRect(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    const RECT*     pBoundingRect,
    RECT*           pContentRect
);

HRESULT WIN32API GetThemeBackgroundExtent(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    const RECT*     pContentRect,
    RECT*           pExtentRect
);

HRESULT WIN32API GetThemeBackgroundRegion(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    const RECT*     pRect,
    HRGN*           pRegion
);

HRESULT WIN32API GetThemeBool(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    BOOL*           pfVal
);

HRESULT WIN32API GetThemeColor(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    COLORREF*       pColor
);

HRESULT WIN32API GetThemeDocumentationProperty(
    LPCWSTR         pszThemeName,
    LPCWSTR         pszPropertyName,
    LPWSTR          pszValueBuff,
    int             cchMaxValChars
);

HRESULT WIN32API GetThemeEnumValue(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    int*            piVal
);

HRESULT WIN32API GetThemeFilename(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    LPWSTR          pszThemeFilename,
    int             cchMaxBuffChars
);

HRESULT WIN32API GetThemeFont(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    LOGFONTW*       pFont
);

HRESULT WIN32API GetThemeInt(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    int*            piVal
);

HRESULT WIN32API GetThemeIntList(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    INTLIST*        pIntList
);

HRESULT WIN32API GetThemeMargins(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    RECT*           prc,
    MARGINS*        pMargins
);

HRESULT WIN32API GetThemeMetric(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    int*            piVal
);

HRESULT WIN32API GetThemePartSize(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    RECT*           prc,
    THEMESIZE       eSize,
    SIZE*           psz
);

HRESULT WIN32API GetThemePosition(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    POINT*          pPoint
);

HRESULT WIN32API GetThemePropertyOrigin(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    PROPERTYORIGIN* pOrigin
);

HRESULT WIN32API GetThemeRect(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    RECT*           pRect
);

HRESULT WIN32API GetThemeString(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    LPWSTR          pszBuff,
    int             cchMaxBuffChars
);

BOOL WIN32API GetThemeSysBool(
    HTHEME          hTheme,
    int             iBoolID
);

COLORREF WIN32API GetThemeSysColor(
    HTHEME          hTheme,
    int             iColorID
);

HBRUSH WIN32API GetThemeSysColorBrush(
    HTHEME          hTheme,
    int             iColorID
);

HRESULT WIN32API GetThemeSysFont(
    HTHEME          hTheme,
    int             iFontID,
    LOGFONTW*       plf
);

HRESULT WIN32API GetThemeSysInt(
    HTHEME          hTheme,
    int             iIntID,
    int*            piValue
);

int WIN32API GetThemeSysSize(
    HTHEME          hTheme,
    int             iSizeID
);

HRESULT WIN32API GetThemeSysString(
    HTHEME          hTheme,
    int             iStringID,
    LPWSTR          pszStringBuff,
    int             cchMaxStringChars
);

HRESULT WIN32API GetThemeTextExtent(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    LPCWSTR         pszText,
    int             iCharCount,
    DWORD           dwTextFlags,
    const RECT*     pBoundingRect,
    RECT*           pExtentRect
);

HRESULT WIN32API GetThemeTextMetrics(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    TEXTMETRICW*     ptm
);

HTHEME WIN32API GetWindowTheme(
    HWND            hWnd
);

HRESULT WIN32API HitTestThemeBackground(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    DWORD           dwOptions,
    const RECT*     pRect,
    HRGN            hrgn,
    POINT           ptTest,
    WORD*           pwHitTestCode
);

BOOL WIN32API IsAppThemed(VOID);

BOOL WIN32API IsThemeActive(VOID);

BOOL WIN32API IsThemeBackgroundPartiallyTransparent(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId
);

BOOL WIN32API IsThemeDialogTextureEnabled(VOID);

BOOL WIN32API IsThemePartDefined(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId
);

HTHEME WIN32API OpenThemeData(
    HWND            hwnd,
    LPCWSTR         pszClassList
);

VOID WIN32API SetThemeAppProperties(
    DWORD           dwFlags
);

HRESULT WIN32API SetWindowTheme(
    HWND            hwnd,
    LPCWSTR         pszSubAppName,
    LPCWSTR         pszSubIdList
);

}


/**
 *
 * @returns
 * @param   hTheme
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API CloseThemeData(
    HTHEME          hTheme
)
{
    dprintf(("UXTHEME: %s(%x) - stub\n",  __FUNCTION__, hTheme));
    return S_OK;
}


/*
 * Patch 635: push buttons of LibreOffice, in the current colours.
 * Without a theme LibreOffice paints a flat button (start window) with whatever fill colour the
 * window has at that moment, normally white (vcl/source/window/decoview.cxx, ImplDrawButton): white
 * text on white with dark system colours. With a theme for buttons it leaves flat buttons alone and lets
 * the theme draw the others. So there is a theme with exactly one part, the push button; check boxes
 * and the like answer "not drawn" and LibreOffice paints them itself as before.
 */
static char themeClass631 = 0;          // first letter of the class opened last
static BOOL darkMode631 = FALSE;        // LibreOffice runs in dark mode (it asked for the colours)

#define THEME_BUTTON635   ((HTHEME)0x00630635)
#define BUTTON635_PUSH    1             // BP_PUSHBUTTON; states 1 normal, 2 hot, 3 pressed, 4 disabled, 5 default

/*
 * Patch 639: menu bar and tool bars of LibreOffice with dark colours. Without a theme they get a gradient
 * from the dialog colour to nearly white, whatever the colours are (vcl, StyleSettings::GetFaceGradientColor):
 * light text on light ground. With dark colours, and only then, there are also themes for "Rebar" (ground
 * of menu bar and tool bars: dialog colour) and "Toolbar" (its buttons).
 */
#define THEME_BAR639      ((HTHEME)0x00639001)
#define THEME_TOOL639     ((HTHEME)0x00639002)
#define TOOL639_BUTTON    1             // TP_BUTTON; states 1 normal, 2 hot, 3 pressed, 4 disabled, 5 checked, 6 hot+checked

static BOOL isLibreOffice631(void);     // below

static BOOL isTheme635(HTHEME h) { return h == THEME_BUTTON635 || h == THEME_BAR639 || h == THEME_TOOL639; }

static BOOL isClass635(LPCWSTR list, const char *name)
{
    int i;
    for(i = 0; name[i] && list[i] == (WCHAR)name[i]; i++) ;
    return !name[i] && !list[i];
}

static int brightness639(COLORREF c)
{
    return (GetRValue(c) * 30 + GetGValue(c) * 59 + GetBValue(c) * 11) / 100;
}
static BOOL darkColors639(void)
{
    int face = brightness639(GetSysColor(COLOR_BTNFACE));
    return darkMode631 || (face < 110 && face < brightness639(GetSysColor(COLOR_BTNTEXT)));
}

static BYTE mix635(BYTE a, BYTE b, int percent) { return (BYTE)(a + ((int)b - a) * percent / 100); }
static COLORREF mixColor635(COLORREF a, COLORREF b, int percent)
{
    return RGB(mix635(GetRValue(a), GetRValue(b), percent), mix635(GetGValue(a), GetGValue(b), percent),
               mix635(GetBValue(a), GetBValue(b), percent));
}
static void fill635(HDC hdc, int l, int t, int r, int b, HBRUSH brush)
{
    RECT rc;
    if(r <= l || b <= t) return;
    rc.left = l; rc.top = t; rc.right = r; rc.bottom = b;
    FillRect(hdc, &rc, brush);
}

static void drawPushButton635(HDC hdc, int iStateId, const RECT *prc)
{
    const int l = prc->left, t = prc->top, r = prc->right, b = prc->bottom;
    COLORREF face = darkMode631 ? RGB(0x33, 0x33, 0x33) : GetSysColor(COLOR_BTNFACE);
    COLORREF text = darkMode631 ? RGB(0xF0, 0xF0, 0xF0) : GetSysColor(COLOR_BTNTEXT);
    COLORREF mark = GetSysColor(COLOR_HIGHLIGHT);
    COLORREF frame;
    HBRUSH   brush;

    if(r - l < 3 || b - t < 3) return;
    //the text colour is always the far end of the scale: works for light and dark colours alike
    if(iStateId == 2)      face = mixColor635(face, text, 8);
    else if(iStateId == 3) face = mixColor635(face, text, 20);
    frame = mixColor635(face, text, iStateId == 4 ? 15 : 40);
    if(iStateId == 5)      frame = mixColor635(mark, text, 25);

    brush = CreateSolidBrush(frame);    //frame without the corner points
    fill635(hdc, l + 1, t, r - 1, t + 1, brush);
    fill635(hdc, l + 1, b - 1, r - 1, b, brush);
    fill635(hdc, l, t + 1, l + 1, b - 1, brush);
    fill635(hdc, r - 1, t + 1, r, b - 1, brush);
    DeleteObject(brush);
    brush = CreateSolidBrush(face);
    fill635(hdc, l + 1, t + 1, r - 1, b - 1, brush);
    DeleteObject(brush);
}

/**
 *
 * @returns
 * @param   hTheme
 * @param   hdc
 * @param   iPartId
 * @param   iStateId
 * @param   pRect
 * @param   pClipRect
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API DrawThemeBackground(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    const RECT*     pRect,
    const RECT*     pClipRect
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             hdc,
             iPartId,
             iStateId,
             pRect,
             pClipRect));
    if(hTheme == THEME_BUTTON635) {
        if(iPartId != BUTTON635_PUSH || !pRect) return E_NOTIMPL;
        drawPushButton635(hdc, iStateId, pRect);
    }
    else if(hTheme == THEME_BAR639) {
        HBRUSH brush;
        if(!pRect) return E_NOTIMPL;
        brush = CreateSolidBrush(darkMode631 ? RGB(0x20, 0x20, 0x20) : GetSysColor(COLOR_BTNFACE));
        fill635(hdc, pRect->left, pRect->top, pRect->right, pRect->bottom, brush);
        DeleteObject(brush);
    }
    else if(hTheme == THEME_TOOL639) {
        if(iPartId != TOOL639_BUTTON || !pRect) return E_NOTIMPL;
        if(iStateId != 1)
            drawPushButton635(hdc, (iStateId == 2 || iStateId == 4) ? 2 : 3, pRect);
    }
    return S_OK;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   hdc
 * @param   iPartId
 * @param   iStateId
 * @param   pDestRect
 * @param   uEdge
 * @param   uFlags
 * @param   pContentRect
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API DrawThemeEdge(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    const RECT*     pDestRect,
    UINT            uEdge,
    UINT            uFlags,
    RECT*           pContentRect
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             hdc,
             iPartId,
             iStateId,
             pDestRect,
             uEdge,
             uFlags,
             pContentRect));
    return S_OK;
}




/**
 *
 * @returns
 * @param   hTheme
 * @param   hdc
 * @param   iPartId
 * @param   iStateId
 * @param   pRect
 * @param   himl
 * @param   iImageIndex
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API DrawThemeIcon(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    const RECT*     pRect,
    HIMAGELIST      himl,
    int             iImageIndex
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             hdc,
             iPartId,
             iStateId,
             pRect,
             himl,
             iImageIndex));
    return S_OK;
}


/**
 *
 * @returns
 * @param   hwnd
 * @param   hdc
 * @param   prc
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API    DrawThemeParentBackground(
    HWND            hwnd,
    HDC             hdc,
    RECT*           prc
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x) - stub\n",
             __FUNCTION__,
             hwnd,
             hdc,
             prc));
    return S_OK;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   hdc
 * @param   iPartId
 * @param   iStateId
 * @param   pszText
 * @param   iCharCount
 * @param   dwTextFlags
 * @param   dwTextFlags2
 * @param   pRect
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API DrawThemeText(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    LPCWSTR         pszText,
    int             iCharCount,
    DWORD           dwTextFlags,
    DWORD           dwTextFlags2,
    const RECT*     pRect
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             hdc,
             iPartId,
             iStateId,
             pszText,
             iCharCount,
             dwTextFlags,
             dwTextFlags2,
             pRect));
    return S_OK;
}


/**
 *
 * @returns
 * @param   hwnd
 * @param   dwFlags
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API    EnableThemeDialogTexture(
    HWND            hwnd,
    DWORD           dwFlags
)
{
    dprintf(("UXTHEME: %s(%x,%x) - stub\n",
             __FUNCTION__,
             hwnd,
             dwFlags));
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   fEnable
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API EnableTheming(
    BOOL            fEnable
)
{
    dprintf(("UXTHEME: %s(%x) - stub\n",
             __FUNCTION__,
             fEnable));
    return S_OK;
}


/**
 *
 * @returns
 * @param   pszThemeFileName
 * @param   dwMaxNameChars
 * @param   pszColorBuff
 * @param   cchMaxColorChars
 * @param   pszSizeBuff
 * @param   cchMaxSizeChars
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetCurrentThemeName(
    LPWSTR          pszThemeFileName,
    int             dwMaxNameChars,
    LPWSTR          pszColorBuff,
    int             cchMaxColorChars,
    LPWSTR          pszSizeBuff,
    int             cchMaxSizeChars
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             pszThemeFileName,
             dwMaxNameChars,
             pszColorBuff,
             cchMaxColorChars,
             pszSizeBuff,
             cchMaxSizeChars));
    return S_FALSE;
}


/**
 *
 * @returns
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
DWORD WIN32API GetThemeAppProperties(VOID)
{
    dprintf(("UXTHEME: %s() - stub\n", __FUNCTION__));
    return 0;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   hdc
 * @param   iPartId
 * @param   iStateId
 * @param   pBoundingRect
 * @param   pContentRect
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemeBackgroundContentRect(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    const RECT*     pBoundingRect,
    RECT*           pContentRect
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             hdc,
             iPartId,
             iStateId,
             pBoundingRect,
             pContentRect));
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   hdc
 * @param   iPartId
 * @param   iStateId
 * @param   pContentRect
 * @param   pExtentRect
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemeBackgroundExtent(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    const RECT*     pContentRect,
    RECT*           pExtentRect
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             hdc,
             iPartId,
             iStateId,
             pContentRect,
             pExtentRect));
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   hdc
 * @param   iPartId
 * @param   iStateId
 * @param   pRect
 * @param   pRegion
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemeBackgroundRegion(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    const RECT*     pRect,
    HRGN*           pRegion
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             hdc,
             iPartId,
             iStateId,
             pRect,
             pRegion));
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   iPartId
 * @param   iStateId
 * @param   iPropId
 * @param   pfVal
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemeBool(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    BOOL*           pfVal
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             iPartId,
             iStateId,
             iPropId,
             pfVal));
    return S_FALSE;
}


/*
 * Patch 631: dark colours for LibreOffice.
 * LibreOffice in dark mode takes its window colours from the Windows theme (vcl/win/window/salframe.cxx,
 * UpdateSettings: OpenThemeData + GetThemeColor) and uses whatever is returned without a check. It does
 * so only in dark mode. There is still no theme here (except the push button, patch 635) and IsThemeActive is
 * FALSE, so LibreOffice goes on drawing the controls itself, just with these colours.
 */

static BOOL isLibreOffice631(void)
{
    static int is = -1;
    if(is < 0) {
        static const char bin[] = "\\soffice.bin";
        char exe[300];
        int  n = (int)GetModuleFileNameA(NULL, exe, sizeof(exe) - 1), l = sizeof(bin) - 1;
        is = 0;
        if(n > l && n < (int)sizeof(exe)) {
            is = 1;
            for(int i = 0; i < l && is; i++) {
                char c = exe[n - l + i];
                if(c >= 'A' && c <= 'Z') c += 32;
                if(c != bin[i]) is = 0;
            }
        }
    }
    return is;
}

static COLORREF darkColor631(int iPropId)
{
    switch(iPropId) {
    case 3802:                          // TMT_FILLCOLOR: windows and dialogs, inactive tabs (Toolbar)
        return themeClass631 == 'T' ? RGB(0x33, 0x33, 0x33) : RGB(0x20, 0x20, 0x20);
    case 3803:                          // TMT_TEXTCOLOR
        return RGB(0xF0, 0xF0, 0xF0);
    }
    if(iPropId < 3800)                  // TMT_DKSHADOW3D
        return RGB(0x10, 0x10, 0x10);
    return RGB(0x58, 0x58, 0x58);       // TMT_SHADOWCOLOR
}

/**
 *
 * @returns
 * @param   hTheme
 * @param   iPartId
 * @param   iStateId
 * @param   iPropId
 * @param   pColor
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemeColor(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    COLORREF*       pColor
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             iPartId,
             iStateId,
             iPropId,
             pColor));
    if(!pColor)
        return E_POINTER;
    if(isLibreOffice631()) {
        darkMode631 = TRUE;
        *pColor = darkColor631(iPropId);
        return S_OK;
    }
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   pszThemeName
 * @param   pszPropertyName
 * @param   pszValueBuff
 * @param   cchMaxValChars
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemeDocumentationProperty(
    LPCWSTR         pszThemeName,
    LPCWSTR         pszPropertyName,
    LPWSTR          pszValueBuff,
    int             cchMaxValChars
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             pszThemeName,
             pszPropertyName,
             pszValueBuff,
             cchMaxValChars));
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   iPartId
 * @param   iStateId
 * @param   iPropId
 * @param   piVal
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemeEnumValue(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    int*            piVal
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             iPartId,
             iStateId,
             iPropId,
             piVal));
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   iPartId
 * @param   iStateId
 * @param   iPropId
 * @param   pszThemeFilename
 * @param   cchMaxBuffChars
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemeFilename(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    LPWSTR          pszThemeFilename,
    int             cchMaxBuffChars
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             iPartId,
             iStateId,
             iPropId,
             pszThemeFilename,
             cchMaxBuffChars));
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   hdc
 * @param   iPartId
 * @param   iStateId
 * @param   iPropId
 * @param   pFont
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemeFont(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    LOGFONTW*       pFont
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             hdc,
             iPartId,
             iStateId,
             iPropId,
             pFont));
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   iPartId
 * @param   iStateId
 * @param   iPropId
 * @param   piVal
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemeInt(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    int*            piVal
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             iPartId,
             iStateId,
             iPropId,
             piVal));
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   iPartId
 * @param   iStateId
 * @param   iPropId
 * @param   pIntList
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemeIntList(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    INTLIST*        pIntList
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             iPartId,
             iStateId,
             iPropId,
             pIntList));
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   hdc
 * @param   iPartId
 * @param   iStateId
 * @param   iPropId
 * @param   prc
 * @param   pMargins
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemeMargins(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    RECT*           prc,
    MARGINS*        pMargins
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             hdc,
             iPartId,
             iStateId,
             iPropId,
             prc,
             pMargins));
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   hdc
 * @param   iPartId
 * @param   iStateId
 * @param   iPropId
 * @param   piVal
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemeMetric(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    int*            piVal
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             hdc,
             iPartId,
             iStateId,
             iPropId,
             piVal));
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   hdc
 * @param   iPartId
 * @param   iStateId
 * @param   prc
 * @param   eSize
 * @param   psz
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemePartSize(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    RECT*           prc,
    THEMESIZE       eSize,
    SIZE*           psz
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             hdc,
             iPartId,
             iStateId,
             prc,
             eSize,
             psz));
    if(isTheme635(hTheme)) return E_NOTIMPL;        //patch 639: S_FALSE counts as success, psz is not set
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   iPartId
 * @param   iStateId
 * @param   iPropId
 * @param   pPoint
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemePosition(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    POINT*          pPoint
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             iPartId,
             iStateId,
             iPropId,
             pPoint));
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   iPartId
 * @param   iStateId
 * @param   iPropId
 * @param   pOrigin
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemePropertyOrigin(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    PROPERTYORIGIN* pOrigin
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             iPartId,
             iStateId,
             iPropId,
             pOrigin));
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   iPartId
 * @param   iStateId
 * @param   iPropId
 * @param   pRect
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemeRect(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    RECT*           pRect
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             iPartId,
             iStateId,
             iPropId,
             pRect));
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   iPartId
 * @param   iStateId
 * @param   iPropId
 * @param   pszBuff
 * @param   cchMaxBuffChars
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemeString(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId,
    int             iPropId,
    LPWSTR          pszBuff,
    int             cchMaxBuffChars
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             iPartId,
             iStateId,
             iPropId,
             pszBuff,
             cchMaxBuffChars));
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   iBoolID
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
BOOL WIN32API GetThemeSysBool(
    HTHEME          hTheme,
    int             iBoolID
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             iBoolID));
    return FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   iColorID
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
COLORREF WIN32API GetThemeSysColor(
    HTHEME          hTheme,
    int             iColorID
)
{
    dprintf(("UXTHEME: %s(%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             iColorID));
    return 0;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   iColorID
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HBRUSH WIN32API GetThemeSysColorBrush(
    HTHEME          hTheme,
    int             iColorID
)
{
    dprintf(("UXTHEME: %s(%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             iColorID));
    return NULL;
}



/**
 *
 * @returns
 * @param   hTheme
 * @param   iFontID
 * @param   plf
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemeSysFont(
    HTHEME          hTheme,
    int             iFontID,
    LOGFONTW*       plf
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             iFontID,
             plf));
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   iIntID
 * @param   piValue
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemeSysInt(
    HTHEME          hTheme,
    int             iIntID,
    int*            piValue
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             iIntID,
             piValue));
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   iSizeID
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
int WIN32API GetThemeSysSize(
    HTHEME          hTheme,
    int             iSizeID
)
{
    dprintf(("UXTHEME: %s(%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             iSizeID));
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   iStringID
 * @param   pszStringBuff
 * @param   cchMaxStringChars
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemeSysString(
    HTHEME          hTheme,
    int             iStringID,
    LPWSTR          pszStringBuff,
    int             cchMaxStringChars
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             iStringID,
             pszStringBuff,
             cchMaxStringChars));
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   hdc
 * @param   iPartId
 * @param   iStateId
 * @param   pszText
 * @param   iCharCount
 * @param   dwTextFlags
 * @param   pBoundingRect
 * @param   pExtentRect
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemeTextExtent(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    LPCWSTR         pszText,
    int             iCharCount,
    DWORD           dwTextFlags,
    const RECT*     pBoundingRect,
    RECT*           pExtentRect
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             hdc,
             iPartId,
             iStateId,
             pszText,
             iCharCount,
             dwTextFlags,
             pBoundingRect,
             pExtentRect));
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   hdc
 * @param   iPartId
 * @param   iStateId
 * @param   ptm
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API GetThemeTextMetrics(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    TEXTMETRICW*    ptm
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             hdc,
             iPartId,
             iStateId,
             ptm ));
    return S_FALSE;
}


/**
 *
 * @returns
 * @param   hWnd
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HTHEME WIN32API GetWindowTheme(
    HWND            hWnd
)
{
    dprintf(("UXTHEME: %s(%x) - stub\n",
             __FUNCTION__,
             hWnd));
    return NULL;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   hdc
 * @param   iPartId
 * @param   iStateId
 * @param   dwOptions
 * @param   pRect
 * @param   hrgn
 * @param   ptTest
 * @param   pwHitTestCode
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API HitTestThemeBackground(
    HTHEME          hTheme,
    HDC             hdc,
    int             iPartId,
    int             iStateId,
    DWORD           dwOptions,
    const RECT*     pRect,
    HRGN            hrgn,
    POINT           ptTest,
    WORD*           pwHitTestCode
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x,%x,%x,%x,%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             hdc,
             iPartId,
             iStateId,
             dwOptions,
             pRect,
             hrgn,
             ptTest,
             pwHitTestCode));
    return S_OK;
}


/**
 *
 * @returns
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
BOOL WIN32API IsAppThemed(VOID)
{
    dprintf(("UXTHEME: %s() - stub\n", __FUNCTION__));
    return FALSE;
}


/**
 *
 * @returns
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 * @remark
 */
BOOL WIN32API IsThemeActive(VOID)
{
    dprintf(("UXTHEME: %s() - stub\n", __FUNCTION__));
    return FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   iPartId
 * @param   iStateId
 * @status  stub.
 * @author  knut st. osmundsen (bird@anduin.net)
 */
BOOL WIN32API IsThemeBackgroundPartiallyTransparent(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             iPartId,
             iStateId));
    return FALSE;
}

/**
 *
 * @returns
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
BOOL WIN32API IsThemeDialogTextureEnabled(VOID)
{
    dprintf(("UXTHEME: %s() - stub\n", __FUNCTION__));
    return FALSE;
}


/**
 *
 * @returns
 * @param   hTheme
 * @param   iPartId
 * @param   iStateId
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
BOOL WIN32API IsThemePartDefined(
    HTHEME          hTheme,
    int             iPartId,
    int             iStateId
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x) - stub\n",
             __FUNCTION__,
             hTheme,
             iPartId,
             iStateId));
    if(hTheme == THEME_BUTTON635) return iPartId == BUTTON635_PUSH;
    return FALSE;
}


/**
 *
 * @returns
 * @param   hwnd
 * @param   pszClassList
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HTHEME OpenThemeData(
    HWND            hwnd,
    LPCWSTR         pszClassList
)
{
    dprintf(("UXTHEME: %s(%x, %x) - stub - returns NULL\n",
             __FUNCTION__,
             hwnd,
             pszClassList));
    themeClass631 = (pszClassList && pszClassList[0] < 128) ? (char)pszClassList[0] : 0;
    if(pszClassList && isLibreOffice631()) {
        if(isClass635(pszClassList, "Button")) return THEME_BUTTON635;      //patch 635
        if(darkColors639()) {                                               //patch 639
            if(isClass635(pszClassList, "Rebar"))   return THEME_BAR639;
            if(isClass635(pszClassList, "Toolbar")) return THEME_TOOL639;
        }
    }
    return NULL;
}


/**
 *
 * @returns
 * @param   dwFlags
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
VOID WIN32API SetThemeAppProperties(
    DWORD           dwFlags
)
{
    dprintf(("UXTHEME: %s(%x) - stub\n",
             __FUNCTION__,
             dwFlags));
}


/**
 *
 * @returns
 * @param   hwnd
 * @param   pszSubAppName
 * @param   pszSubIdList
 * @status  stub
 * @author  knut st. osmundsen (bird@anduin.net)
 */
HRESULT WIN32API SetWindowTheme(
    HWND            hwnd,
    LPCWSTR         pszSubAppName,
    LPCWSTR         pszSubIdList
)
{
    dprintf(("UXTHEME: %s(%x,%x,%x) - stub\n",
             __FUNCTION__,
             hwnd,
             pszSubAppName,
             pszSubIdList));
    return S_FALSE;
}
