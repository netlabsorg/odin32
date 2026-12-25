/*
 * Patch 629: HTTPAPI (HTTP server of Windows), as far as LibreOffice 26 imports it.
 *
 * LibreOffice (uui/source/iahndl-oauth2-win.cxx, in mergedlo.dll) starts a small server on localhost
 * while the user logs in to Google Drive or OneDrive in the browser. It calls HttpInitialize first
 * and gives up cleanly when that fails; everything else is here so that the DLL can be loaded.
 *
 * kernel32/windllbase.cpp (mapApiSet) leads static imports of HTTPAPI here.
 */
#include <os2win.h>

#define HTTP629_ERR  ERROR_NOT_SUPPORTED
typedef unsigned long long ID629;        /* HTTP_..._ID, 8 bytes on the stack */

extern "C" {

/* version: HTTPAPI_VERSION, two USHORTs by value = 4 bytes */
ULONG WIN32API HttpInitialize(ULONG version, ULONG flags, LPVOID reserved)               { return HTTP629_ERR; }
ULONG WIN32API HttpTerminate(ULONG flags, LPVOID reserved)                               { return NO_ERROR; }
ULONG WIN32API HttpCreateServerSession(ULONG version, ID629 *session, ULONG reserved)    { return HTTP629_ERR; }
ULONG WIN32API HttpCreateUrlGroup(ID629 session, ID629 *group, ULONG reserved)           { return HTTP629_ERR; }
ULONG WIN32API HttpCreateRequestQueue(ULONG version, LPCWSTR name, LPVOID sec, ULONG flags, HANDLE *queue)
{ return HTTP629_ERR; }
ULONG WIN32API HttpSetUrlGroupProperty(ID629 group, ULONG prop, LPVOID info, ULONG len)  { return HTTP629_ERR; }
ULONG WIN32API HttpAddUrlToUrlGroup(ID629 group, LPCWSTR url, ID629 context, ULONG reserved)
{ return HTTP629_ERR; }
ULONG WIN32API HttpRemoveUrlFromUrlGroup(ID629 group, LPCWSTR url, ULONG flags)          { return HTTP629_ERR; }
ULONG WIN32API HttpShutdownRequestQueue(HANDLE queue)                                    { return HTTP629_ERR; }
ULONG WIN32API HttpReceiveHttpRequest(HANDLE queue, ID629 id, ULONG flags, LPVOID request, ULONG len,
                                      ULONG *got, LPVOID overlapped)                     { return HTTP629_ERR; }
ULONG WIN32API HttpSendHttpResponse(HANDLE queue, ID629 id, ULONG flags, LPVOID response, LPVOID cache,
                                    ULONG *sent, LPVOID res1, ULONG res2, LPVOID overlapped, LPVOID log)
{ return HTTP629_ERR; }

} // extern "C"
