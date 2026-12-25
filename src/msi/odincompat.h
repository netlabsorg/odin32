/*
 * Odin compatibility definitions for the Wine 1.0 msi port.
 * Odin's Win32 headers predate the 64-bit "Ptr" names and a few newer
 * headers (odbcinst.h, urlmon.h downloads); the missing bits are here.
 */
#ifndef __ODIN_MSI_COMPAT_H
#define __ODIN_MSI_COMPAT_H

#include <windef.h>
#include <winbase.h>
#include <objbase.h>

#ifndef GWLP_WNDPROC
#define GWLP_WNDPROC        GWL_WNDPROC
#endif
#ifndef GWLP_USERDATA
#define GWLP_USERDATA       GWL_USERDATA
#endif
#ifndef GWLP_HINSTANCE
#define GWLP_HINSTANCE      GWL_HINSTANCE
#endif
#ifndef GWLP_ID
#define GWLP_ID             GWL_ID
#endif
#ifndef SetWindowLongPtrW
#define SetWindowLongPtrW   SetWindowLongW
#define GetWindowLongPtrW   GetWindowLongW
#define SetWindowLongPtrA   SetWindowLongA
#define GetWindowLongPtrA   GetWindowLongA
#endif

#ifndef WC_BUTTONW
static const WCHAR WC_BUTTONW[]   = {'B','u','t','t','o','n',0};
#endif
#ifndef WC_COMBOBOXW
static const WCHAR WC_COMBOBOXW[] = {'C','o','m','b','o','B','o','x',0};
#endif
#ifndef WC_LISTBOXW
static const WCHAR WC_LISTBOXW[]  = {'L','i','s','t','B','o','x',0};
#endif

#ifndef IS_INTRESOURCE
#define IS_INTRESOURCE(x)   ((((DWORD)(x)) >> 16) == 0)
#endif

/* shlobj.h of Odin has no SHGetFolderPathW prototype (exported by shell32) */
HRESULT WINAPI SHGetFolderPathW(HWND,int,HANDLE,DWORD,LPWSTR);

/* only used in debug output of a disabled exception handler */
#ifndef GetExceptionCode
#define GetExceptionCode() 0
#endif

/* odbcinst.h (ODBC driver/translator/data source installation): stubs in odinstubs.c */
#define ODBC_INSTALL_COMPLETE   2
#define ODBC_ADD_DSN            1
#define ODBC_ADD_SYS_DSN        4
BOOL WINAPI SQLInstallDriverExW(LPCWSTR,LPCWSTR,LPWSTR,WORD,WORD*,WORD,LPDWORD);
BOOL WINAPI SQLInstallTranslatorExW(LPCWSTR,LPCWSTR,LPWSTR,WORD,WORD*,WORD,LPDWORD);
BOOL WINAPI SQLConfigDataSourceW(HWND,WORD,LPCWSTR,LPCWSTR);

/* urlmon.h: package download from URL, stub in odinstubs.c */
HRESULT WINAPI URLDownloadToCacheFileW(LPUNKNOWN,LPCWSTR,LPWSTR,DWORD,DWORD,LPVOID);

/* kernel32 GlobalMemoryStatusEx (exported by Odin, not declared in its headers) */
#ifndef __ODIN_MEMORYSTATUSEX
#define __ODIN_MEMORYSTATUSEX
typedef struct _ODIN_MEMORYSTATUSEX {
    DWORD     dwLength;
    DWORD     dwMemoryLoad;
    ULONGLONG ullTotalPhys;
    ULONGLONG ullAvailPhys;
    ULONGLONG ullTotalPageFile;
    ULONGLONG ullAvailPageFile;
    ULONGLONG ullTotalVirtual;
    ULONGLONG ullAvailVirtual;
    ULONGLONG ullAvailExtendedVirtual;
} MEMORYSTATUSEX, *LPMEMORYSTATUSEX;
BOOL WINAPI GlobalMemoryStatusEx(LPMEMORYSTATUSEX);
#endif

/* propvarutil.h (suminfo.c loads PropVariantChangeType from propsys.dll at run time) */
typedef const PROPVARIANT *REFPROPVARIANT;
typedef int PROPVAR_CHANGE_FLAGS;

/* automation.c / script.c (OLE automation object, JScript/VBScript custom actions)
 * are not built; the entry points they provide are stubs in odinstubs.c */

#endif
