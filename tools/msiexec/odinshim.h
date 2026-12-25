/* Odin build of Wine's msiexec: replaces wine/debug.h and wine/unicode.h */
#include <windows.h>
#include <winsvc.h>
#ifdef __WIN32OS2__
/* Odin's winsvc.h has the types but not these prototypes; without them gcc
 * uses cdecl names (_SetServiceStatus) and the link against advapi32 fails */
BOOL WINAPI SetServiceStatus(SERVICE_STATUS_HANDLE, LPSERVICE_STATUS);
SERVICE_STATUS_HANDLE WINAPI RegisterServiceCtrlHandlerA(LPCSTR, LPHANDLER_FUNCTION);
BOOL WINAPI StartServiceCtrlDispatcherA(const SERVICE_TABLE_ENTRYA *);
#endif
#define WINE_DEFAULT_DEBUG_CHANNEL(x)
#define WINE_TRACE(...) do {} while (0)
#define WINE_FIXME(...) do {} while (0)
#define WINE_ERR(...) do {} while (0)
#define WINE_WARN(...) do {} while (0)
#define wine_dbgstr_w(x) ((const char *)"(wstr)")
static __inline WCHAR *odin_strchrW(const WCHAR *s, WCHAR c)
{
    do { if (*s == c) return (WCHAR *)s; } while (*s++);
    return 0;
}
#define strchrW odin_strchrW
