/*
 * USER32 compatibility shims for APIs introduced after Windows 2000.
 * Added so that current Windows programs, which import these functions
 * directly, can be loaded by Odin32 (all imports are resolved at load time).
 *
 *  SetLayeredWindowAttributes   accepted, no effect (PM has no per-window
 *                               alpha / colour key; the window stays opaque)
 *  Add/RemoveClipboardFormatListener
 *                               accepted; WM_CLIPBOARDUPDATE is never sent
 *  GetMenuBarInfo               not implemented, fails with
 *                               ERROR_CALL_NOT_IMPLEMENTED
 */
#include <os2win.h>

extern "C" {

BOOL WINAPI SetLayeredWindowAttributes(HWND hwnd, COLORREF crKey, BYTE bAlpha, DWORD dwFlags)
{
    if(!IsWindow(hwnd)) {
        SetLastError(ERROR_INVALID_WINDOW_HANDLE);
        return FALSE;
    }
    return TRUE;
}

BOOL WINAPI AddClipboardFormatListener(HWND hwnd)
{
    if(!IsWindow(hwnd)) {
        SetLastError(ERROR_INVALID_WINDOW_HANDLE);
        return FALSE;
    }
    return TRUE;
}

BOOL WINAPI RemoveClipboardFormatListener(HWND hwnd)
{
    if(!IsWindow(hwnd)) {
        SetLastError(ERROR_INVALID_WINDOW_HANDLE);
        return FALSE;
    }
    return TRUE;
}

BOOL WINAPI GetMenuBarInfo(HWND hwnd, LONG idObject, LONG idItem, LPVOID pmbi)
{
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

} // extern "C"

/* More Windows 7 era user32 functions that Firefox imports with delay loading (a missing one aborts the
 * program).  Device notifications and touch/gesture input never happen here; the display configuration
 * API reports "not supported". */
extern "C" {

HDEVNOTIFY WINAPI RegisterDeviceNotificationW(HANDLE hRecipient, LPVOID filter, DWORD flags)
{
    return (HDEVNOTIFY)GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, 16);
}

HDEVNOTIFY WINAPI RegisterDeviceNotificationA(HANDLE hRecipient, LPVOID filter, DWORD flags)
{
    return RegisterDeviceNotificationW(hRecipient, filter, flags);
}

BOOL WINAPI UnregisterDeviceNotification(HDEVNOTIFY handle)
{
    if(!handle) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    GlobalFree((HGLOBAL)handle);
    return TRUE;
}

BOOL WINAPI SetProcessDPIAware(void)
{
    return TRUE;
}

BOOL WINAPI RegisterTouchWindow(HWND hwnd, ULONG flags)
{
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

BOOL WINAPI UnregisterTouchWindow(HWND hwnd)
{
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

BOOL WINAPI GetGestureInfo(HANDLE hGestureInfo, LPVOID pGestureInfo)
{
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

BOOL WINAPI SetGestureConfig(HWND hwnd, DWORD reserved, UINT cIDs, LPVOID pGestureConfig, UINT cbSize)
{
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

LONG WINAPI GetDisplayConfigBufferSizes(UINT32 flags, UINT32 *numPathArrayElements, UINT32 *numModeInfoArrayElements)
{
    return ERROR_NOT_SUPPORTED;
}

LONG WINAPI QueryDisplayConfig(UINT32 flags, UINT32 *numPathArrayElements, LPVOID pathArray,
                               UINT32 *numModeInfoArrayElements, LPVOID modeInfoArray, LPVOID currentTopologyId)
{
    return ERROR_NOT_SUPPORTED;
}

BOOL WINAPI GetLastInputInfo(LPVOID plii)
{
    /* LASTINPUTINFO { UINT cbSize; DWORD dwTime; }: report "input just now" */
    if(!plii || *(UINT *)plii != 8) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    ((DWORD *)plii)[1] = GetTickCount();
    return TRUE;
}

/* patch 346: imported by LibreOffice mergedlo.dll */
DWORD WINAPI GetGuiResources(HANDLE hProcess, DWORD uiFlags)
{
    return 0;   /* object count not tracked */
}

BOOL WINAPI AllowSetForegroundWindow(DWORD dwProcessId)
{
    return TRUE;
}

/* patch 348: imported by LibreOffice vclplug_winlo.dll */
BOOL WINAPI GetUpdatedClipboardFormats(PUINT lpuiFormats, UINT cFormats, PUINT pcFormatsOut)
{
    UINT n = 0, fmt = 0;

    if(!pcFormatsOut) {
        SetLastError(ERROR_NOACCESS);
        return FALSE;
    }
    if(!OpenClipboard(NULL)) return FALSE;
    while((fmt = EnumClipboardFormats(fmt)) != 0) {
        if(lpuiFormats && n < cFormats) lpuiFormats[n] = fmt;
        n++;
    }
    CloseClipboard();
    *pcFormatsOut = n;
    if(n > cFormats) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    return TRUE;
}

BOOL WINAPI CloseGestureInfoHandle(HANDLE hGestureInfo)
{
    /* no gesture input: there are no valid gesture handles */
    SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
}

} // extern "C"

/* patch 642: PDF-XChange Viewer (menus, layout) */
extern "C" {

/* No animation: the window is shown or hidden at once and painted. */
BOOL WINAPI AnimateWindow(HWND hwnd, DWORD dwTime, DWORD dwFlags)
{
    const DWORD hide = 0x00010000 /* AW_HIDE */, activate = 0x00020000 /* AW_ACTIVATE */;

    if(!IsWindow(hwnd)) {
        SetLastError(ERROR_INVALID_WINDOW_HANDLE);
        return FALSE;
    }
    /* like Windows: nothing to do is an error */
    if(!!(GetWindowLongA(hwnd, GWL_STYLE) & WS_VISIBLE) == !(dwFlags & hide)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if(dwFlags & hide)
        ShowWindow(hwnd, SW_HIDE);
    else {
        ShowWindow(hwnd, (dwFlags & activate) ? SW_SHOW : SW_SHOWNA);
        UpdateWindow(hwnd);
    }
    return TRUE;
}

static DWORD layout642 = 0;     /* 0 = left to right, 1 = LAYOUT_RTL; only remembered, windows are not mirrored */

BOOL WINAPI GetProcessDefaultLayout(DWORD *pdwDefaultLayout)
{
    if(!pdwDefaultLayout) {
        SetLastError(ERROR_NOACCESS);
        return FALSE;
    }
    *pdwDefaultLayout = layout642;
    return TRUE;
}

BOOL WINAPI SetProcessDefaultLayout(DWORD dwDefaultLayout)
{
    layout642 = dwDefaultLayout;
    return TRUE;
}

} // extern "C"

/* Patch 664: OSETUP.DLL of Office 2010. "Perhaps" is a valid answer: the caller then calls NotifyWinEvent */
extern "C" BOOL WINAPI IsWinEventHookInstalled(DWORD event)
{
    return TRUE;
}
