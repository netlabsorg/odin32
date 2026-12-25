/*
 * winhttp - WinHTTP stub.  Java asks it for the proxy configuration; every
 * call reports that no WinHTTP session can be opened, which makes callers fall
 * back to a direct connection.
 */
#include <os2win.h>

extern "C" {

PVOID WINAPI WinHttpOpen(LPCWSTR agent, DWORD access, LPCWSTR proxy, LPCWSTR bypass, DWORD flags)
{
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return NULL;
}

/* No proxy, no automatic detection: a direct connection. Chromium treats a
 * failure here as "detect the proxy automatically" (WPAD) and then spent about
 * 20 seconds on lookups that run into the void before every new site. */
typedef struct {
    BOOL   fAutoDetect;
    LPWSTR lpszAutoConfigUrl;
    LPWSTR lpszProxy;
    LPWSTR lpszProxyBypass;
} ODIN_WINHTTP_IE_PROXY_CONFIG;

BOOL WINAPI WinHttpGetIEProxyConfigForCurrentUser(PVOID config)
{
    ODIN_WINHTTP_IE_PROXY_CONFIG *c = (ODIN_WINHTTP_IE_PROXY_CONFIG *)config;
    if(c == NULL) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    c->fAutoDetect       = FALSE;
    c->lpszAutoConfigUrl = NULL;
    c->lpszProxy         = NULL;
    c->lpszProxyBypass   = NULL;
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI WinHttpGetProxyForUrl(PVOID session, LPCWSTR url, PVOID options, PVOID proxyInfo)
{
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

BOOL WINAPI WinHttpCloseHandle(PVOID h)
{
    return TRUE;
}

} // extern "C"
