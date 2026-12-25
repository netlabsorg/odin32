/*
 * DBGHELP: SymFromAddr (the Firefox stack walker); there are no symbols to give.
 */
#include <os2win.h>

extern "C" {

BOOL WINAPI SymFromAddr(HANDLE hProcess, ULONGLONG addr, ULONGLONG *displacement, PVOID symbol)
{
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

/* Patch 347: imported by LibreOffice sal3.dll (backtraces).  There is no
 * symbol engine: initialisation fails, so callers skip symbol lookup. */
BOOL WINAPI SymInitialize(HANDLE hProcess, LPCSTR UserSearchPath, BOOL fInvadeProcess)
{
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

BOOL WINAPI SymRefreshModuleList(HANDLE hProcess)
{
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

/* Patch 659: setup.exe of Office 2010 (its crash handler) */
BOOL WINAPI SymCleanup(HANDLE hProcess)
{
    return TRUE;
}

BOOL WINAPI SymGetSymFromAddr64(HANDLE hProcess, ULONGLONG addr, ULONGLONG *displacement, PVOID symbol)
{
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

BOOL WINAPI SymGetLineFromAddr64(HANDLE hProcess, ULONGLONG addr, DWORD *displacement, PVOID line)
{
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

} // extern "C"
