#include <string.h>
#include "odindebug.h" /* odin: debug channel macros (wine/debug.h needs __WINE__) */
#undef __WINE__ /* odin: msi uses plain COM vtable names */
/*
 * Odin: stubs for the parts of Wine's msi that are not built on Odin
 *  - automation.c (OLE automation "WindowsInstaller.Installer" object)
 *  - script.c (JScript/VBScript custom actions, needs activscp.h engines)
 *  - ODBC driver installation (odbccp32.dll does not exist on Odin)
 *  - installing a package from a URL (URLDownloadToCacheFileW)
 */
#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "msi.h"
#include "msiquery.h"
#include "msipriv.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(msi);

HRESULT create_msiserver(IUnknown *pOuter, LPVOID *ppObj)
{
    FIXME("OLE automation object not supported on Odin\n");
    if (ppObj) *ppObj = NULL;
    return E_NOTIMPL;
}

HRESULT create_session(MSIHANDLE msiHandle, IDispatch *pInstaller, IDispatch **pDispatch)
{
    FIXME("OLE automation session not supported on Odin\n");
    if (pDispatch) *pDispatch = NULL;
    return E_NOTIMPL;
}

HRESULT load_type_info(IDispatch *iface, ITypeInfo **pptinfo, REFIID clsid, LCID lcid)
{
    if (pptinfo) *pptinfo = NULL;
    return E_NOTIMPL;
}

DWORD call_script(MSIHANDLE hPackage, INT type, LPCWSTR script, LPCWSTR function, LPCWSTR action)
{
    FIXME("script custom action %s not supported on Odin\n", debugstr_w(action));
    return ERROR_INSTALL_FAILURE;
}

BOOL WINAPI SQLInstallDriverExW(LPCWSTR lpszDriver, LPCWSTR lpszPathIn, LPWSTR lpszPathOut,
                                WORD cbPathOutMax, WORD *pcbPathOut, WORD fRequest, LPDWORD lpdwUsageCount)
{
    FIXME("ODBC driver %s not installed (no odbccp32 on Odin)\n", debugstr_w(lpszDriver));
    return FALSE;
}

BOOL WINAPI SQLInstallTranslatorExW(LPCWSTR lpszTranslator, LPCWSTR lpszPathIn, LPWSTR lpszPathOut,
                                    WORD cbPathOutMax, WORD *pcbPathOut, WORD fRequest, LPDWORD lpdwUsageCount)
{
    FIXME("ODBC translator %s not installed (no odbccp32 on Odin)\n", debugstr_w(lpszTranslator));
    return FALSE;
}

BOOL WINAPI SQLConfigDataSourceW(HWND hwndParent, WORD fRequest, LPCWSTR lpszDriver, LPCWSTR lpszAttributes)
{
    FIXME("ODBC data source for %s not configured (no odbccp32 on Odin)\n", debugstr_w(lpszDriver));
    return FALSE;
}

HRESULT WINAPI URLDownloadToCacheFileW(LPUNKNOWN pCaller, LPCWSTR szURL, LPWSTR szFileName,
                                       DWORD dwBufLength, DWORD dwReserved, LPVOID pBSC)
{
    FIXME("download of %s not supported on Odin\n", debugstr_w(szURL));
    return E_NOTIMPL;
}

extern VOID WIN32API OdinTraceStrExt(const char *tag, const char *str, DWORD a, DWORD b);

void msi_odin_trace(const char *tag, const unsigned short *str, unsigned long a, unsigned long b)
{
    char buf[100];
    int i = 0;
    if (str)
        for (; str[i] && i < (int)sizeof(buf) - 1; i++)
            buf[i] = (str[i] >= 0x20 && str[i] < 0x80) ? (char)str[i] : '#';
    buf[i] = 0;
    OdinTraceStrExt(tag, buf, a, b);
}
