/*
 * pdh - performance data helper for Odin32.
 * OS/2 has no Windows performance counters. Queries can be opened and closed,
 * every counter is reported as not existing. Needed to load Supermium's
 * PDXG.DLL (imports PdhAddCounterW), which ANGLE (libglesv2.dll) depends on.
 */
#include <os2win.h>

#define PDH_CSTATUS_NO_OBJECT   ((LONG)0xC0000BB8L)
#define PDH_NO_DATA             ((LONG)0x800007D5L)
#define PDH_INVALID_ARGUMENT    ((LONG)0xC0000BBDL)
#define PDH_INVALID_HANDLE      ((LONG)0xC0000BBCL)
#define PDH_QUERY_HANDLE        ((HANDLE)0x5044480F)

extern "C" {

static LONG pdhOpen(HANDLE *phQuery)
{
    if(!phQuery) return PDH_INVALID_ARGUMENT;
    *phQuery = PDH_QUERY_HANDLE;
    return ERROR_SUCCESS;
}

LONG WINAPI PdhOpenQueryW(LPCWSTR src, DWORD data, HANDLE *phQuery)     { return pdhOpen(phQuery); }
LONG WINAPI PdhOpenQueryA(LPCSTR src, DWORD data, HANDLE *phQuery)      { return pdhOpen(phQuery); }

static LONG pdhAdd(HANDLE hQuery, HANDLE *phCounter)
{
    if(phCounter) *phCounter = NULL;
    if(hQuery != PDH_QUERY_HANDLE) return PDH_INVALID_HANDLE;
    return PDH_CSTATUS_NO_OBJECT;
}

LONG WINAPI PdhAddCounterW(HANDLE q, LPCWSTR path, DWORD user, HANDLE *c)        { return pdhAdd(q, c); }
LONG WINAPI PdhAddCounterA(HANDLE q, LPCSTR path, DWORD user, HANDLE *c)         { return pdhAdd(q, c); }
LONG WINAPI PdhAddEnglishCounterW(HANDLE q, LPCWSTR path, DWORD user, HANDLE *c) { return pdhAdd(q, c); }
LONG WINAPI PdhAddEnglishCounterA(HANDLE q, LPCSTR path, DWORD user, HANDLE *c)  { return pdhAdd(q, c); }

LONG WINAPI PdhCollectQueryData(HANDLE q)
{
    return (q == PDH_QUERY_HANDLE) ? PDH_NO_DATA : PDH_INVALID_HANDLE;
}

LONG WINAPI PdhGetFormattedCounterValue(HANDLE c, DWORD fmt, LPDWORD type, LPVOID value)
{
    if(type) *type = 0;
    return PDH_INVALID_HANDLE;
}

LONG WINAPI PdhGetRawCounterValue(HANDLE c, LPDWORD type, LPVOID value)
{
    if(type) *type = 0;
    return PDH_INVALID_HANDLE;
}

LONG WINAPI PdhRemoveCounter(HANDLE c)          { return PDH_INVALID_HANDLE; }

LONG WINAPI PdhCloseQuery(HANDLE q)
{
    return (q == PDH_QUERY_HANDLE) ? ERROR_SUCCESS : PDH_INVALID_HANDLE;
}

LONG WINAPI PdhValidatePathW(LPCWSTR path)      { return PDH_CSTATUS_NO_OBJECT; }
LONG WINAPI PdhValidatePathA(LPCSTR path)       { return PDH_CSTATUS_NO_OBJECT; }

LONG WINAPI PdhLookupPerfNameByIndexW(LPCWSTR machine, DWORD idx, LPWSTR buf, LPDWORD size)
{
    return PDH_CSTATUS_NO_OBJECT;
}
LONG WINAPI PdhLookupPerfNameByIndexA(LPCSTR machine, DWORD idx, LPSTR buf, LPDWORD size)
{
    return PDH_CSTATUS_NO_OBJECT;
}

} // extern "C"
